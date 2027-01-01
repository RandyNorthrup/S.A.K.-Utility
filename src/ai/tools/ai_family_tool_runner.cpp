// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_family_tool_runner.h"

#include "sak/ai/ai_tool_call_context.h"
#include "sak/ai/ai_tool_call_router.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/ai/tools/ai_tool_runner.h"
#include "sak/hosted_job_thread.h"
#include "sak/logger.h"

#include <QJsonDocument>
#include <QMetaObject>
#include <QtConcurrent>

#include <exception>
#include <utility>

namespace sak::ai {

namespace {

/// The model-facing error of a call whose tool no family answers to (the router's own words).
constexpr QLatin1StringView kUnknownToolError{"Unknown function"};
/// What a call's token reads when it was canceled without a reason of its own.
constexpr QLatin1StringView kTokenDefaultReason{"cancelled"};
/// What stops a running call's worker when the runner itself goes away.
constexpr QLatin1StringView kRunnerDestroyedReason{"the tool runner was shut down"};

QString normalizedToolName(const QString& tool_name) {
    return tool_name.trimmed().toLower();
}

QString compactJson(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QJsonObject outcomeMetadata(const AiToolDispatcher::DispatchOutcome& outcome) {
    return QJsonObject{
        {QStringLiteral("policy_allowed"), outcome.policy_decision.allowed},
        {QStringLiteral("requires_lease"), outcome.policy_decision.requires_lease},
        {QStringLiteral("risky_change"), outcome.policy_decision.risky_change},
        {QStringLiteral("dispatched"), outcome.dispatched},
        {QStringLiteral("handler_missing"), outcome.handler_missing},
        {QStringLiteral("lease_denied"), outcome.lease_denied},
        {QStringLiteral("availability_denied"), outcome.availability_denied},
        {QStringLiteral("health_suppressed"), outcome.health_suppressed},
        {QStringLiteral("lease_release_failed"), outcome.lease_release_failed},
        {QStringLiteral("health_key"), outcome.health_key},
        {QStringLiteral("latency_ms"), static_cast<double>(outcome.latency_ms)},
    };
}

QString resultErrorOf(const QJsonObject& result) {
    const QString error = result.value(QStringLiteral("error_message")).toString().trimmed();
    return error.isEmpty() ? result.value(QStringLiteral("error")).toString().trimmed() : error;
}

/// The settlement of a worker that ran its call through the dispatcher to the end.
void fillRanSettlement(const AiToolDispatcher::DispatchOutcome& outcome,
                       AiToolSettlement* settlement) {
    const QJsonObject& result = outcome.result;
    settlement->output.output = compactJson(result);
    settlement->visible_output = settlement->output.output;
    settlement->metadata = outcomeMetadata(outcome);
    if (result.value(QStringLiteral("exit_code")).isDouble()) {
        settlement->exit_code = result.value(QStringLiteral("exit_code")).toInteger();
    }
    settlement->elevated = result.value(QStringLiteral("elevated")).toBool(false);
    if (!outcome.dispatched) {
        // Refused at run time by a gate in front of the family: policy, lease, health,
        // availability or a missing handler. The family never ran.
        settlement->kind = AiToolSettlementKind::Error;
        settlement->failure_reason = resultErrorOf(result);
        return;
    }
    settlement->kind = AiToolSettlementKind::Output;
    settlement->tool_reported_failure = !result.value(QStringLiteral("success")).toBool(false);
    if (settlement->tool_reported_failure) {
        settlement->failure_reason = resultErrorOf(result);
    }
}

}  // namespace

AiFamilyToolRunner::AiFamilyToolRunner(QObject* parent)
    : IAiToolRunner(parent)
    , m_dispatcher(std::make_shared<AiToolDispatcher>())
    , m_report_gate(std::make_shared<sak::HostedJobGate>()) {}

AiFamilyToolRunner::~AiFamilyToolRunner() {
    // A destructor must not throw: only the gate's mutex and an allocation (the log text, the
    // stop reason) can fail here, and a failure is logged instead of leaving the destructor.
    try {
        // Nothing a worker reports may reach this object once it is going away; a report
        // already inside the gate is waited for (it only posts an event).
        m_report_gate->close();
        if (!m_calls.isEmpty()) {
            sak::logWarning("AI tool runner destroyed with {} calls in flight; they are stopped",
                            std::to_string(m_calls.size()));
        }
        for (const Call& call : std::as_const(m_calls)) {
            call.token.cancel(QString(kRunnerDestroyedReason));
        }
    } catch (const std::exception& error) {
        sak::logError("AI tool runner: stopping its calls at teardown failed: {}", error.what());
    } catch (...) {
        sak::logError(
            "AI tool runner: stopping its calls at teardown failed (non-standard "
            "exception)");
    }
}

bool AiFamilyToolRunner::addHandler(const std::shared_ptr<const IAiToolFamilyHandler>& handler) {
    if (!handler || m_ran_once) {
        sak::logError("AI tool runner refused a handler: {}",
                      handler ? std::string("a call has already run") : std::string("it is null"));
        return false;
    }
    const QStringList names = handler->toolNames();
    for (const QString& name : names) {
        if (normalizedToolName(name).isEmpty() || m_handlers.contains(normalizedToolName(name))) {
            sak::logError("AI tool runner refused a handler: tool name '{}' is empty or taken",
                          name.toStdString());
            return false;
        }
    }
    for (const QString& name : names) {
        m_handlers.insert(normalizedToolName(name), handler);
        // The dispatcher holds the family by shared ownership: a worker still running when the
        // runner goes away keeps its family alive.
        m_dispatcher->registerHandler(name,
                                      [handler, name](const AiToolCallContext& context,
                                                      const QJsonObject& arguments,
                                                      const AiToolPolicyDecision& decision) {
                                          return handler->execute(
                                              name, context, arguments, decision);
                                      });
    }
    return true;
}

void AiFamilyToolRunner::setLeaseManager(AiLeaseManager* manager) {
    m_dispatcher->setLeaseManager(manager);
}

bool AiFamilyToolRunner::hasLeaseManager() const {
    return m_dispatcher->hasLeaseManager();
}

void AiFamilyToolRunner::setHealthLedger(AiToolHealthLedger* ledger) {
    m_dispatcher->setHealthLedger(ledger);
}

bool AiFamilyToolRunner::hasTool(const QString& tool_name) const {
    return m_handlers.contains(normalizedToolName(tool_name));
}

std::shared_ptr<const IAiToolFamilyHandler> AiFamilyToolRunner::handlerFor(
    const QString& tool_name) const {
    return m_handlers.value(normalizedToolName(tool_name));
}

AiToolCallRequest AiFamilyToolRunner::policyRequestFor(const IAiToolFamilyHandler& handler,
                                                       const QString& tool_name,
                                                       const QJsonObject& arguments,
                                                       const AiToolCallContext& context,
                                                       bool human_confirmed) const {
    AiToolCallRequest request = handler.policyRequest(tool_name, arguments);
    request.tool_name = tool_name;
    request.user_message = context.user_message;
    request.host_elevated = m_host_elevated;
    request.human_confirmed = human_confirmed;
    return request;
}

void AiFamilyToolRunner::fillFromPolicy(const AiToolCallRequest& policy_request,
                                        const AiToolCallContext& context,
                                        AiToolPreparation* preparation) const {
    const auto tool_class = AiPermissionEngine::toolClassFor(policy_request.tool_name,
                                                             policy_request.operation);
    if (!tool_class) {
        preparation->refusal = QString(kUnknownToolError);
        return;
    }
    AiPermissionQuery& query = preparation->query;
    query.tool_name = policy_request.tool_name;
    query.tool_class = *tool_class;
    query.policy_decision = evaluateToolPolicy(context.session_policy, policy_request);
    query.needs_elevation = policy_request.requires_admin && !m_host_elevated;
    // Changes the PC: it needs a mutating lease, or its class edits the PC or runs a command; the
    // family's prepare() adds a write outside the app's data folder. A network read (a fetch into
    // the chat's own artifacts) and a spawn (whose own calls are each judged and settled) do
    // not. Only a read-class call that holds no lease overlaps others.
    preparation->mutating = query.policy_decision.requires_lease ||
                            *tool_class == AiToolClass::Edit || *tool_class == AiToolClass::Shell;
    preparation->parallel_read = *tool_class == AiToolClass::Read &&
                                 !query.policy_decision.requires_lease;
    preparation->subject.kind = QStringLiteral("tool");
    preparation->subject.tool_name = policy_request.tool_name;
    if (!policy_request.command_preview.isEmpty()) {
        preparation->subject.command = policy_request.command_preview;
    }
}

AiToolPreparation AiFamilyToolRunner::prepare(const OpenAIFunctionCall& call,
                                              const AiToolCallContext& context) const {
    AiToolPreparation preparation;
    const auto handler = handlerFor(call.name);
    if (!handler) {
        preparation.refusal = QString(kUnknownToolError);
        return preparation;
    }
    const AiToolCallRouter::ParsedArguments parsed = AiToolCallRouter::parseArguments(call);
    if (!parsed.ok) {
        preparation.refusal = parsed.error_message;
        return preparation;
    }
    const AiToolCallRequest policy_request =
        policyRequestFor(*handler, call.name, parsed.arguments, context, false);
    fillFromPolicy(policy_request, context, &preparation);
    if (!preparation.refusal.isEmpty()) {
        return preparation;
    }
    handler->prepare(call.name, parsed.arguments, context, &preparation);
    return preparation;
}

AiToolCallReport AiFamilyToolRunner::reportFor(const QString& call_id) {
    // Workers report from their own threads. Each report posts an event to this runner through
    // the gate, which the destructor closes first, so none reaches a runner that is gone.
    const std::shared_ptr<sak::HostedJobGate> gate = m_report_gate;
    AiToolCallReport report;
    report.output = [this, gate, call_id](const QString& text) {
        gate->run([this, &call_id, &text] {
            QMetaObject::invokeMethod(
                this,
                [this, call_id, text] { Q_EMIT outputDelta(call_id, text); },
                Qt::QueuedConnection);
        });
    };
    report.note = [this, gate, call_id](const QString& text) {
        gate->run([this, &call_id, &text] {
            QMetaObject::invokeMethod(
                this,
                [this, call_id, text] { (void)reportNote(call_id, text); },
                Qt::QueuedConnection);
        });
    };
    report.artifact_written = [this, gate, call_id](const QString& path) {
        gate->run([this, &call_id, &path] {
            QMetaObject::invokeMethod(
                this,
                [this, call_id, path] { Q_EMIT artifactWritten(call_id, path); },
                Qt::QueuedConnection);
        });
    };
    return report;
}

void AiFamilyToolRunner::settleUnstartable(const AiToolRunRequest& request, const QString& reason) {
    AiToolSettlement settlement = aiToolRefusedSettlement(request, reason);
    settle(std::move(settlement));
}

void AiFamilyToolRunner::start(const AiToolRunRequest& request) {
    m_ran_once = true;
    const auto handler = handlerFor(request.call.name);
    if (!handler) {
        settleUnstartable(request, QString(kUnknownToolError));
        return;
    }
    const AiToolCallRouter::ParsedArguments parsed = AiToolCallRouter::parseArguments(request.call);
    if (!parsed.ok) {
        settleUnstartable(request, parsed.error_message);
        return;
    }
    Call call;
    call.request = request;
    const QString token_id = QStringLiteral("tool_call_%1").arg(request.call.call_id);
    call.token = request.context.cancel_token.isValid()
                     ? request.context.cancel_token.createChild(token_id)
                     : CancellationToken::createRoot(token_id);
    AiToolCallContext context = request.context;
    context.cancel_token = call.token;
    context.report = reportFor(request.call.call_id);
    const AiToolCallRequest policy_request = policyRequestFor(
        *handler, request.call.name, parsed.arguments, context, request.human_confirmed);
    AiToolPreparation preparation;
    fillFromPolicy(policy_request, context, &preparation);
    call.mutating = preparation.mutating;
    call.timer.start();

    auto work = [dispatcher = m_dispatcher,
                 policy = context.session_policy,
                 policy_request,
                 arguments = parsed.arguments,
                 context] {
        WorkResult work_result;
        if (context.cancellationRequested()) {
            return work_result;
        }
        work_result.began = true;
        try {
            work_result.outcome = dispatcher->dispatch(policy, policy_request, arguments, context);
        } catch (const std::exception& error) {
            work_result.thrown = QString::fromUtf8(error.what());
        } catch (...) {
            // The dispatcher converts a family's throw itself; this catches only what escaped
            // its own gates, so the call still settles instead of taking the process down.
            work_result.thrown = QStringLiteral("a non-standard exception");
        }
        return work_result;
    };
    call.watcher = new QFutureWatcher<WorkResult>(this);
    const QString call_id = request.call.call_id;
    connect(call.watcher, &QFutureWatcher<WorkResult>::finished, this, [this, call_id] {
        onWorkFinished(call_id);
    });
    QFutureWatcher<WorkResult>* watcher = call.watcher;
    m_calls.insert(call_id, std::move(call));
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}

bool AiFamilyToolRunner::cancel(const QString& call_id, const QString& reason) {
    const auto found = m_calls.find(call_id);
    if (found == m_calls.end() || found->stopping) {
        return false;
    }
    found->stopping = true;
    found->stop_reason = reason;
    found->token.cancel(reason);
    return true;
}

qsizetype AiFamilyToolRunner::cancelAll(const QString& reason) {
    qsizetype stopped = 0;
    const QList<QString> call_ids = m_calls.keys();
    for (const QString& call_id : call_ids) {
        if (cancel(call_id, reason)) {
            ++stopped;
        }
    }
    return stopped;
}

void AiFamilyToolRunner::onWorkFinished(const QString& call_id) {
    const auto found = m_calls.find(call_id);
    if (found == m_calls.end()) {
        return;
    }
    const Call call = std::move(found.value());
    m_calls.erase(found);
    const WorkResult work = call.watcher->result();
    call.watcher->deleteLater();
    settle(settlementFor(call, work));
}

QString AiFamilyToolRunner::stopReasonOf(const Call& call, bool began) {
    if (!call.stop_reason.trimmed().isEmpty()) {
        return call.stop_reason;
    }
    QString token_reason = call.token.cancelReason().trimmed();
    if (!token_reason.isEmpty() && token_reason != kTokenDefaultReason) {
        return token_reason;
    }
    return began ? QString(kAiToolInterruptedByStop) : QString(kAiToolCancelledByStop);
}

AiToolSettlement AiFamilyToolRunner::settlementFor(const Call& call, const WorkResult& work) {
    AiToolSettlement settlement;
    settlement.call = call.request.call;
    settlement.item_id = call.request.item_id;
    settlement.turn_id = call.request.turn_id;
    settlement.mutating = call.mutating;
    settlement.started = work.began;
    settlement.duration_ms = call.timer.elapsed();
    settlement.output.call_id = call.request.call.call_id;
    if (!work.began) {
        const QString reason = stopReasonOf(call, false);
        settlement.kind = AiToolSettlementKind::Cancelled;
        settlement.failure_reason = reason;
        settlement.output = aiToolErrorOutput(call.request.call,
                                              reason,
                                              QJsonObject{{QStringLiteral("cancelled"), true}});
        return settlement;
    }
    if (!work.thrown.isEmpty()) {
        const QString reason =
            QStringLiteral("The tool runner's worker failed: %1").arg(work.thrown);
        sak::logError("AI tool '{}' failed in the runner: {}",
                      call.request.call.name.toStdString(),
                      work.thrown.toStdString());
        settlement.kind = AiToolSettlementKind::Error;
        settlement.failure_reason = reason;
        settlement.output = aiToolErrorOutput(call.request.call, reason);
        return settlement;
    }
    fillRanSettlement(work.outcome, &settlement);
    // Begun means the family was dispatched: a call a gate in front of it refused (policy,
    // lease, health, availability, no handler) never began executing, so a change log must not
    // record it as an attempted change.
    settlement.started = work.outcome.dispatched;
    if (call.token.isCancellationRequested() && work.outcome.dispatched) {
        // Stopped while it ran: what it got done is kept for the model beside the reason.
        const QString reason = stopReasonOf(call, true);
        settlement.kind = AiToolSettlementKind::Interrupted;
        settlement.failure_reason = reason;
        settlement.tool_reported_failure = false;
        settlement.output =
            aiToolErrorOutput(call.request.call,
                              reason,
                              QJsonObject{
                                  {QStringLiteral("interrupted"), true},
                                  {QStringLiteral("partial_result"), work.outcome.result},
                              });
    }
    return settlement;
}

}  // namespace sak::ai
