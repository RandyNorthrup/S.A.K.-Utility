// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_command_tool_handler.h"

#include "sak/ai/ai_command_tool_planner.h"
#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_tool_error.h"
#include "sak/elevation_broker.h"
#include "sak/hosted_job_thread.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <stop_token>
#include <string_view>
#include <thread>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kRunPowerShell{"run_powershell"};

/// The smallest output budget a caller may ask a command for.
constexpr double kMinRequestedOutputBytes = static_cast<double>(sak::kBytesPerKB);

/// The plan of one call. timeout_seconds and requires_admin stay optional as the broker reads
/// them (the broker's default timeout; requires_admin false, so nothing is elevated unless the
/// call says so), and a field the shell does not use (a Workflows step's "operation") is not
/// read. A caller may set max_output_bytes: a positive integer, clamped to between 1 KiB and
/// the broker's ceiling; any other value refuses the call.
AiCommandToolPlan planFor(const QString& tool_name,
                          const QJsonObject& arguments,
                          AiToolPolicy policy) {
    AiCommandToolPlanner::Options options;
    const QJsonValue requested = arguments.value(QStringLiteral("max_output_bytes"));
    if (!requested.isUndefined() && !requested.isNull()) {
        const double raw = requested.isDouble() ? requested.toDouble() : -1.0;
        if (!std::isfinite(raw) || std::trunc(raw) != raw || raw < 1.0) {
            AiCommandToolPlan refused =
                AiCommandToolPlanner::buildPlan(tool_name, arguments, policy);
            refused.guard_block_error =
                QStringLiteral("max_output_bytes must be a positive whole number of bytes");
            refused.policy_decision = AiToolPolicyDecision{};
            return refused;
        }
        options.max_output_bytes = static_cast<int>(std::clamp(
            raw, kMinRequestedOutputBytes, static_cast<double>(kAiCommandOutputBytesCeiling)));
    }
    return AiCommandToolPlanner::buildPlan(tool_name, arguments, policy, options);
}
constexpr QLatin1StringView kRunCmd{"run_cmd"};
constexpr QLatin1StringView kRunProcess{"run_process"};
/// The elevated helper's task that runs one PowerShell command as administrator.
constexpr QLatin1StringView kElevatedPowerShellTask{"RunPowerShell"};
/// What the UAC context names as the reason for the helper.
constexpr QLatin1StringView kElevatedPowerShellReason{"AI Assistant PowerShell command"};
/// Command ids are the prefix and a zero-padded decimal sequence ("tool_cmd_001").
constexpr int kCommandIdWidth = 3;
constexpr int kCommandIdBase = 10;
/// How often a standard command's job looks at the call's cancel check.
constexpr int kCommandCancelPollMs = 150;
/// After a Stop, how long a standard command's job has to report the command's own result
/// (canceled, with the output it wrote) before it is abandoned and contained. The broker's kill
/// is immediate; this only bounds the report on a loaded machine, where the shared 5 s grace was
/// seen to run out first (the result, and the output in it, was then lost).
constexpr int kCommandStopGraceMs = 10'000;
/// Past the command's own timeout (which the broker enforces itself), how long its job has to
/// report before it is asked to stop and, after its stop grace, reported and contained.
constexpr int kCommandOverrunGraceMs = 30'000;
/// How often an elevated command's Stop relay looks at the call's cancel check.
constexpr std::chrono::milliseconds kElevatedCancelPoll{50};
/// After a Stop, how often the relay asks the helper again: a Stop during the UAC prompt finds
/// no task to cancel yet, and the task the prompt then starts must still be stopped.
constexpr qint64 kElevatedCancelResendMs = 1000;

/// What a standard command's job writes for the waiting caller, shared with the job.
struct StandardRun {
    AiCommandResult result;
    bool finished{false};
    /// Characters streamed through the call's report sink so far (job thread only).
    qsizetype streamed_chars{0};
    bool stream_capped{false};
};

QString nextCommandId() {
    // Process-wide, so two handlers (the chat's and a sub-agent's) never hand out one id twice.
    static std::atomic<quint64> next_sequence{1};
    return QStringLiteral("%1%2")
        .arg(QString(AiCommandToolHandler::kCommandIdPrefix))
        .arg(next_sequence.fetch_add(1), kCommandIdWidth, kCommandIdBase, QLatin1Char('0'));
}

/// Streams one stdout or stderr chunk through the call's report sink, redacted, until the call's
/// streaming cap; then one marker. Runs on the job's thread.
void streamChunk(StandardRun* run,
                 const std::shared_ptr<HostedJobGate>& gate,
                 const AiToolCallContext& context,
                 const QString& chunk) {
    if (run->stream_capped || chunk.isEmpty()) {
        return;
    }
    // Redact before cutting, so the cut can never leave half of a secret readable.
    QString text = CredentialStore::redactSecrets(chunk);
    const qsizetype room = AiCommandToolHandler::kMaxStreamedOutputChars - run->streamed_chars;
    if (text.size() > room) {
        text.truncate(room);
        text += QStringLiteral("\n...[command output streaming stopped at %1 characters]\n")
                    .arg(AiCommandToolHandler::kMaxStreamedOutputChars);
        run->stream_capped = true;
    }
    run->streamed_chars += text.size();
    // Through the gate: once the caller stopped waiting, whoever receives the call's reports may
    // be gone.
    gate->run([&context, &text] { context.reportOutput(text); });
}

void connectStreaming(const ExecutionBroker* broker,
                      const QObject* job_context,
                      const std::shared_ptr<StandardRun>& run,
                      const std::shared_ptr<HostedJobGate>& gate,
                      const AiToolCallContext& context) {
    const auto stream = [run, gate, context](const QString& /*command_id*/, const QString& chunk) {
        streamChunk(run.get(), gate, context, chunk);
    };
    QObject::connect(broker, &ExecutionBroker::stdoutChunk, job_context, stream);
    QObject::connect(broker, &ExecutionBroker::stderrChunk, job_context, stream);
}

void connectCancelPolling(ExecutionBroker* broker,
                          QObject* job_context,
                          const std::function<bool()>& should_cancel) {
    auto* cancel_timer = new QTimer(job_context);
    cancel_timer->setInterval(kCommandCancelPollMs);
    // The call's own token, read on the job's thread. The broker's cancel kills the command's
    // Job, so everything the command started ends with it.
    QObject::connect(cancel_timer, &QTimer::timeout, job_context, [broker, should_cancel] {
        if (should_cancel() && broker->isRunning()) {
            broker->cancel();
        }
    });
    cancel_timer->start();
}

/// Starts the shell @p tool_name names. The planner accepted only the three exact names.
void startByTool(ExecutionBroker* broker,
                 const QString& tool_name,
                 const AiCommandRequest& request,
                 const QString& command_id) {
    // A start that is refused still reports through finished, on the job's event loop.
    if (tool_name == kRunPowerShell) {
        (void)broker->startPowerShell(request, command_id);
        return;
    }
    if (tool_name == kRunCmd) {
        (void)broker->startCmd(request, command_id);
        return;
    }
    (void)broker->startProcess(request, command_id);
}

/// The command's own timeout as the broker clamps it, in milliseconds.
int commandTimeoutMs(const AiCommandRequest& request) {
    return std::clamp(request.timeout_seconds,
                      kAiCommandMinTimeoutSeconds,
                      kAiCommandMaxTimeoutSeconds) *
           kMillisecondsPerSecond;
}

/// Asks the elevated helper to cancel this call's task for as long as @p stop is not requested
/// and the call's Stop is. Runs on its own thread beside the blocking executeTask.
void relayStopToElevatedTask(const std::stop_token& stop,
                             ElevationBroker* elevation,
                             const std::function<bool()>& should_cancel) {
    QElapsedTimer since_cancel;
    while (!stop.stop_requested()) {
        const bool resend_due = !since_cancel.isValid() ||
                                since_cancel.hasExpired(kElevatedCancelResendMs);
        if (resend_due && should_cancel()) {
            // Thread-safe by contract (ElevationBroker), and a no-op while no task is current.
            elevation->cancelCurrentTask();
            since_cancel.start();
        }
        std::this_thread::sleep_for(kElevatedCancelPoll);
    }
}

AiCommandResult elevatedResultFromReply(const ElevatedTaskResult& reply) {
    const QJsonObject& data = reply.data;
    AiCommandResult result;
    result.started = data.value(QStringLiteral("started")).toBool(false);
    result.cancelled = data.value(QStringLiteral("cancelled")).toBool(false);
    result.timed_out = data.value(QStringLiteral("timed_out")).toBool(false);
    result.elevated = data.value(QStringLiteral("elevated")).toBool(true);
    result.exit_code = data.value(QStringLiteral("exit_code")).toInt(-1);
    result.exit_status = data.value(QStringLiteral("exit_status")).toInt(0);
    result.duration_ms = static_cast<qint64>(data.value(QStringLiteral("duration_ms")).toDouble(0));
    result.stdout_text = data.value(QStringLiteral("stdout")).toString();
    result.stderr_text = data.value(QStringLiteral("stderr")).toString();
    result.error_message = data.value(QStringLiteral("error_message")).toString();
    if (!reply.success && result.error_message.isEmpty()) {
        result.error_message =
            reply.error_message.isEmpty()
                ? QStringLiteral("The elevated PowerShell task failed without saying why")
                : reply.error_message;
    }
    return result;
}

/// The refusal of an administrator call when no elevated helper is set.
QJsonObject noElevationRefusal(const QString& tool_name) {
    const QString message = QStringLiteral(
        "No elevated helper is connected to the command tools, so an administrator command "
        "cannot run");
    sak::logError("AI command tool '{}' refused an administrator call: {}",
                  tool_name.toStdString(),
                  message.toStdString());
    QJsonObject refusal = toolError(message);
    refusal.insert(QStringLiteral("elevated"), true);
    return refusal;
}

}  // namespace

AiCommandToolHandler::AiCommandToolHandler(Services services) : m_services(std::move(services)) {}

QStringList AiCommandToolHandler::toolNames() const {
    return {QString(kRunPowerShell), QString(kRunCmd), QString(kRunProcess)};
}

AiToolCallRequest AiCommandToolHandler::policyRequest(const QString& tool_name,
                                                      const QJsonObject& arguments) const {
    // The plan's policy request does not depend on the policy the plan is built under; the
    // runner evaluates it under the call's own session policy.
    return planFor(tool_name, arguments, AiToolPolicy::NoLocalExecution).policy_request;
}

void AiCommandToolHandler::prepare(const QString& tool_name,
                                   const QJsonObject& arguments,
                                   const AiToolCallContext& context,
                                   AiToolPreparation* preparation) const {
    const AiCommandToolPlan plan = planFor(tool_name, arguments, context.session_policy);
    // The runner's policy decision stays as it is: it was evaluated on this plan's own policy
    // request and already carries catastrophic_change.
    AiPermissionQuery& query = preparation->query;
    query.guard_block_error = plan.guard_block_error;
    query.guard_approval_reason = plan.guard_approval_reason;
    query.obfuscated = commandLooksObfuscated(plan.policy_request.command_preview);
    // The provenance check hashes the exact text the shell runs: the request's own command, the
    // value execute() hands the broker (PowerShell -Command, cmd /c, the elevated task's
    // payload), never a preview. A direct process launch has no single command text and gets
    // none, so no provenance can be honored for it.
    if (tool_name == kRunPowerShell || tool_name == kRunCmd) {
        query.command_text = plan.request.command;
    }
    preparation->subject.kind = QStringLiteral("command");
    // display_preview, never preview: this string is rendered to the approver.
    preparation->subject.command = plan.display_preview;
    preparation->subject.tool_name = tool_name;
    if (!plan.guard_block_error.isEmpty()) {
        preparation->refusal = plan.guard_block_error;
        sak::logWarning("AI command tool '{}' call refused before it was judged: {}",
                        tool_name.toStdString(),
                        plan.guard_block_error.toStdString());
    }
}

QJsonObject AiCommandToolHandler::execute(const QString& tool_name,
                                          const AiToolCallContext& context,
                                          const QJsonObject& arguments,
                                          const AiToolPolicyDecision& /*decision*/) const {
    // Judged and approved before the runner started it: nothing here asks. The plan is built
    // again from the call's own arguments, so what runs is exactly what was judged.
    const AiCommandToolPlan plan = planFor(tool_name, arguments, context.session_policy);
    if (!plan.guard_block_error.isEmpty()) {
        sak::logError("AI command tool '{}' refused a call at run time: {}",
                      tool_name.toStdString(),
                      plan.guard_block_error.toStdString());
        return toolError(plan.guard_block_error);
    }
    // The chat path's rule: an administrator call always goes to the elevated helper. The
    // planner already refused one for cmd.exe and a direct process, which have no elevated route.
    const bool elevated = plan.request.requires_admin;
    if (elevated && m_services.elevation == nullptr) {
        return noElevationRefusal(tool_name);
    }
    const QString command_id = nextCommandId();
    const QString admin_suffix = elevated ? QStringLiteral(" *ADMIN*") : QString();
    context.reportNote(QStringLiteral("Running %1%2 tool call %3")
                           .arg(plan.shell_label, admin_suffix, command_id));
    sak::logInfo("{}",
                 CredentialStore::redactSecrets(
                     QStringLiteral("[%1 %2%3] $ %4")
                         .arg(command_id, plan.shell_label, admin_suffix, plan.display_preview))
                     .toStdString());
    const AiCommandResult result = elevated
                                       ? runElevated(plan.request, command_id, context)
                                       : runStandard(tool_name, plan.request, command_id, context);
    QJsonObject result_json = resultJson(command_id, plan.preview, result);
    if (m_services.record_command) {
        m_services.record_command(context, plan.preview, result_json);
    }
    return result_json;
}

QJsonObject AiCommandToolHandler::resultJson(const QString& command_id,
                                             const QString& preview,
                                             const AiCommandResult& result) {
    QJsonObject result_json = result.toJson();
    // The call succeeded when the command ran to its end: started, not canceled, not timed out,
    // and a normal exit (exit_status 0 is QProcess::NormalExit; a crash can report exit code 0).
    // A nonzero exit code is the command's own answer, reported in exit_code for the model to
    // read, not a failure of the tool: counted as one, it would mark the row failed and let a few
    // ordinary nonzero exits trip the tool's health backoff, which the chat path never did.
    result_json.insert(QStringLiteral("success"),
                       result.started && !result.cancelled && !result.timed_out &&
                           result.exit_status == 0);
    result_json.insert(QStringLiteral("command_id"), command_id);
    if (!preview.isEmpty()) {
        result_json.insert(QStringLiteral("preview"),
                           CredentialStore::redactSecrets(preview.left(kResultPreviewMaxChars)));
    }
    return result_json;
}

AiCommandResult AiCommandToolHandler::runElevatedPowerShell(ElevationBroker& elevation,
                                                            const AiCommandRequest& request) {
    QJsonObject payload;
    payload.insert(QStringLiteral("command"), request.command);
    payload.insert(QStringLiteral("timeout_seconds"), request.timeout_seconds);
    payload.insert(QStringLiteral("max_output_bytes"), request.max_output_bytes);
    const auto reply = elevation.executeTask(QString(kElevatedPowerShellTask),
                                             QString(kElevatedPowerShellReason),
                                             payload);
    if (!reply) {
        const std::string_view code = to_string(reply.error());
        AiCommandResult result;
        result.elevated = true;
        result.error_message =
            QStringLiteral("The elevated PowerShell helper could not run the command: %1")
                .arg(QString::fromUtf8(code.data(), static_cast<qsizetype>(code.size())));
        sak::logError("AI command tool's elevated PowerShell failed: {}",
                      result.error_message.toStdString());
        return result;
    }
    return elevatedResultFromReply(*reply);
}

AiCommandResult AiCommandToolHandler::runStandard(const QString& tool_name,
                                                  const AiCommandRequest& request,
                                                  const QString& command_id,
                                                  const AiToolCallContext& context) {
    const auto run = std::make_shared<StandardRun>();
    // The job reports the command's output through the call's context; the gate stops that the
    // moment this caller stops waiting.
    const auto gate = std::make_shared<HostedJobGate>();
    const std::function<bool()> should_cancel = context.cancelCheck();
    // The broker lives on the job's thread, so nothing on this thread ever touches it. It ends
    // the command at its own timeout and the job polls the call's token, so the job normally
    // reports long before its budget; past it, it is asked to stop and contained.
    const HostedJobEnd end = runHostedJob(
        [run, gate, should_cancel, tool_name, request, command_id, context](
            QObject* job_context, const HostedJobDone& done) {
            auto* broker = new ExecutionBroker(job_context);
            connectStreaming(broker, job_context, run, gate, context);
            QObject::connect(broker,
                             &ExecutionBroker::finished,
                             job_context,
                             [run, done](const QString&, const AiCommandResult& result) {
                                 run->result = result;
                                 run->finished = true;
                                 done();
                             });
            connectCancelPolling(broker, job_context, should_cancel);
            startByTool(broker, tool_name, request, command_id);
        },
        run,
        {
            .budget_ms = hostedJobBudget(commandTimeoutMs(request), kCommandOverrunGraceMs),
            .should_cancel = should_cancel,
            .request_stop = nullptr,
            .stop_grace_ms = kCommandStopGraceMs,
            .what = QStringLiteral("AI command tool %1 (%2)").arg(command_id, tool_name),
            .gate = gate,
        });
    if (end != HostedJobEnd::Finished) {
        AiCommandResult abandoned;
        abandoned.cancelled = should_cancel();
        abandoned.error_message =
            abandoned.cancelled
                ? QStringLiteral("The command tool call was stopped but did not end in time")
                : QStringLiteral("The command tool call did not finish within its timeout");
        sak::logError("AI command tool {} was abandoned: {}",
                      command_id.toStdString(),
                      abandoned.error_message.toStdString());
        return abandoned;
    }
    if (!run->finished) {
        run->result.error_message = QStringLiteral("The command tool call did not report its end");
        sak::logError("AI command tool {} ended without a result", command_id.toStdString());
    }
    return run->result;
}

AiCommandResult AiCommandToolHandler::runElevated(const AiCommandRequest& request,
                                                  const QString& command_id,
                                                  const AiToolCallContext& context) const {
    ElevationBroker* const elevation = m_services.elevation;
    Q_ASSERT(elevation != nullptr);
    // While the helper runs this command, a last release of the session's hold waits for it.
    // cppcheck-suppress unreadVariable ; an RAII guard: its lifetime marks the elevated task
    const std::unique_ptr<AiElevationHolds::TaskScope> task_scope =
        m_services.elevation_holds ? m_services.elevation_holds->beginTask() : nullptr;
    // The helper call blocks this worker until the command ends (the helper enforces the
    // command's timeout), so the call settles only once its work has stopped. A Stop reaches the
    // helper from a thread of its own; it ends with this scope.
    std::jthread stop_relay(
        [elevation, should_cancel = context.cancelCheck()](const std::stop_token& stop) {
            relayStopToElevatedTask(stop, elevation, should_cancel);
        });
    // The broker's elevated route caps the output and marks the result elevated, as it does for
    // the chat path. With an elevated runner set, it runs the helper call inside
    // startPowerShell and reports finished before it returns, so it needs no event loop here.
    ExecutionBroker broker;
    broker.setElevatedRunner([elevation](const AiCommandRequest& elevated_request) {
        return runElevatedPowerShell(*elevation, elevated_request);
    });
    AiCommandResult result;
    bool finished = false;
    QObject::connect(
        &broker,
        &ExecutionBroker::finished,
        &broker,
        [&result, &finished](const QString&, const AiCommandResult& finished_result) {
            result = finished_result;
            finished = true;
        },
        Qt::DirectConnection);
    (void)broker.startPowerShell(request, command_id);
    stop_relay.request_stop();
    if (!finished) {
        result.elevated = true;
        result.error_message =
            QStringLiteral("The elevated command tool call was refused before the helper ran it");
        sak::logError("AI command tool {} did not reach the elevated helper",
                      command_id.toStdString());
    }
    return result;
}

}  // namespace sak::ai
