// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_flow_tool_handler.h"

#include "sak/ai/agent/ai_chat_run_events.h"
#include "sak/ai/ai_cancellation_token.h"
#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai/ai_tool_error.h"
#include "sak/logger.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QList>
#include <QThreadPool>
#include <QUuid>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace sak::ai {

/// One workflow call between the waiting worker and the runner's thread. The worker reads done
/// and the result under the mutex; the hub finishes it exactly once, on the runner's thread, after
/// taking the call out of its open calls (or before ever opening it).
struct AiFlowCallState {
    std::mutex mutex;
    std::condition_variable changed;
    bool done{false};
    QJsonObject tool_result;

    void finish(const QJsonObject& result) {
        {
            const std::scoped_lock lock(mutex);
            Q_ASSERT(!done);
            done = true;
            tool_result = result;
        }
        changed.notify_all();
    }
};

namespace {

constexpr QLatin1StringView kRunToolName{"run_workflow"};
constexpr QLatin1StringView kStepToolName{"flow_step"};
/// The policy operations the two tools are judged as.
constexpr QLatin1StringView kRunOperation{"run"};
constexpr QLatin1StringView kStepOperation{"step"};

/// How long the waiting worker sleeps before it reads the stop and the runner again.
constexpr auto kFlowPollSlice = std::chrono::milliseconds(50);

constexpr QLatin1StringView kNoRuns{"Workflows are not available to this chat's tools"};
constexpr QLatin1StringView kNoRunner{"The workflow tools have no tool runner to run on"};
constexpr QLatin1StringView kNoChat{"A workflow can only run in an open chat"};
constexpr QLatin1StringView kAccessModeRefusal{
    "A workflow runs on this PC, which the chat's access mode does not allow"};
constexpr QLatin1StringView kWorkflowIdRequired{"run_workflow requires a non-empty 'workflow_id'"};
constexpr QLatin1StringView kInputValuesShape{
    "run_workflow's 'input_values' must be a JSON object, or one encoded as a string"};
constexpr QLatin1StringView kRunIdRequired{"flow_step requires the 'run_id' of the waiting run"};
constexpr QLatin1StringView kNodeIdRequired{"flow_step requires the 'node_id' of the open step"};
constexpr QLatin1StringView kChoiceRequired{"flow_step requires a non-empty 'choice'"};
constexpr QLatin1StringView kRunnerThreadRefusal{
    "A workflow call cannot wait on the thread its workflow runs live on"};
constexpr QLatin1StringView kRunnerUnavailable{
    "The workflow tools' runner went away before the call could start"};
constexpr QLatin1StringView kRunnerGone{
    "The workflow tools' runner went away before the workflow call finished"};
constexpr QLatin1StringView kRunnerGoneOnStop{
    "The workflow tools' runner went away while the workflow call was being stopped"};
constexpr QLatin1StringView kStopOverran{
    "The workflow tools did not take the stop of the workflow call within %1 ms"};
constexpr QLatin1StringView kFamilyClosed{"The workflow tools were shut down"};
constexpr QLatin1StringView kStoppedBeforeStart{
    "The workflow call was stopped before the Workflows engine took it"};
constexpr QLatin1StringView kTooManyRuns{
    "%1 workflow runs are open already; no more can start until one ends"};
constexpr QLatin1StringView kStoppedFallback{"The workflow stopped"};
constexpr QLatin1StringView kWaitingWithoutStep{
    "The workflow said it waits for the AI but named no step"};
/// What the runs are told when the family itself goes away.
constexpr QLatin1StringView kFamilyGoneReason{"the chat's workflow tools were shut down"};
/// What a token reads when it was canceled without a reason of its own.
constexpr QLatin1StringView kTokenDefaultReason{"cancelled"};

constexpr QLatin1StringView kStateWaiting{"waiting_for_ai"};
constexpr QLatin1StringView kStateFinished{"finished"};
constexpr QLatin1StringView kStateStopped{"stopped"};

QString normalizedToolName(const QString& name) {
    return name.trimmed().toLower();
}

bool isStepTool(const QString& tool_name) {
    return normalizedToolName(tool_name) == kStepToolName;
}

QString trimmedArgument(const QJsonObject& arguments, const char* key) {
    return arguments.value(QLatin1StringView(key)).toString().trimmed();
}

/// The model's input values: an object, or (the schema's form) one encoded as a string. None
/// given is no values; a required input left out is asked for by the run.
std::expected<QJsonObject, QString> inputsOf(const QJsonObject& arguments) {
    const QJsonValue value = arguments.value(QStringLiteral("input_values"));
    if (value.isUndefined() || value.isNull()) {
        return QJsonObject{};
    }
    if (value.isObject()) {
        return value.toObject();
    }
    if (!value.isString()) {
        return std::unexpected(QString(kInputValuesShape));
    }
    const QString text = value.toString().trimmed();
    if (text.isEmpty()) {
        return QJsonObject{};
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(text.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::unexpected(QString(kInputValuesShape));
    }
    return document.object();
}

QString runArgumentsRefusal(const QJsonObject& arguments) {
    if (trimmedArgument(arguments, "workflow_id").isEmpty()) {
        return {kWorkflowIdRequired};
    }
    const auto inputs = inputsOf(arguments);
    return inputs ? QString() : inputs.error();
}

QString stepArgumentsRefusal(const QJsonObject& arguments) {
    if (trimmedArgument(arguments, "run_id").isEmpty()) {
        return {kRunIdRequired};
    }
    if (trimmedArgument(arguments, "node_id").isEmpty()) {
        return {kNodeIdRequired};
    }
    if (trimmedArgument(arguments, "choice").isEmpty()) {
        return {kChoiceRequired};
    }
    return {};
}

QString newId(QLatin1StringView prefix) {
    return QStringLiteral("%1_%2").arg(prefix, QUuid::createUuid().toString(QUuid::WithoutBraces));
}

flow::FlowRunMode runModeFor(AiAccessMode access_mode) {
    return access_mode == AiAccessMode::UnattendedFullAccess ? flow::FlowRunMode::Unattended
                                                             : flow::FlowRunMode::Assisted;
}

flow::FlowChatRunRequest runRequestFor(const QJsonObject& arguments,
                                       const AiToolCallContext& context) {
    flow::FlowChatRunRequest request;
    request.chat_id = context.session_id;
    // The family's own ids, never the model's: a model may repeat a call id. The run's item is a
    // NEW id, never the run_workflow tool call row's (the chat started that row already).
    request.call_id = newId(QLatin1StringView("flowcall"));
    request.item_id = newId(QLatin1StringView("workflow"));
    request.flow_id = trimmedArgument(arguments, "workflow_id");
    // Checked by refusalFor() before the call gets here.
    request.inputs = inputsOf(arguments).value();
    request.mode = runModeFor(context.access_mode);
    // INTENT: the user's own request for the turn, never anything the model wrote.
    request.user_message = context.user_message;
    return request;
}

flow::FlowChatStepRequest stepRequestFor(const QJsonObject& arguments,
                                         const AiToolCallContext& context) {
    flow::FlowChatStepRequest request;
    request.chat_id = context.session_id;
    request.call_id = newId(QLatin1StringView("flowcall"));
    request.run_id = trimmedArgument(arguments, "run_id");
    request.node_id = trimmedArgument(arguments, "node_id");
    request.choice = trimmedArgument(arguments, "choice");
    request.text = arguments.value(QStringLiteral("text")).toString();
    return request;
}

QString stopReasonOf(const AiToolCallContext& context) {
    const QString reason = context.cancel_token.cancelReason().trimmed();
    return reason.isEmpty() || reason == kTokenDefaultReason ? QString(kAiToolInterruptedByStop)
                                                             : reason;
}

QJsonObject openStepJson(const flow::FlowChatOpenStep& step) {
    return QJsonObject{
        {QStringLiteral("node_id"), step.node_id},
        {QStringLiteral("kind"), step.kind},
        {QStringLiteral("title"), step.title},
        {QStringLiteral("text"), step.text},
        {QStringLiteral("choices"), QJsonArray::fromStringList(step.choices)},
    };
}

/// The tool output of a call the harness settled itself: interrupted, with the reason.
QJsonObject abandonedJson(const QString& reason) {
    QJsonObject result = toolError(reason);
    result.insert(QStringLiteral("interrupted"), true);
    return result;
}

/// Lends the waiting worker's pool slot back while it waits: a run's own actions run on workers
/// of the same global pool, and a call blocked on its run must never be what keeps that run's
/// actions from starting (a pool of one or two threads on a small VM).
class PoolSlotLent {
public:
    PoolSlotLent() { QThreadPool::globalInstance()->releaseThread(); }
    ~PoolSlotLent() { QThreadPool::globalInstance()->reserveThread(); }
    PoolSlotLent(const PoolSlotLent&) = delete;
    PoolSlotLent& operator=(const PoolSlotLent&) = delete;
    PoolSlotLent(PoolSlotLent&&) = delete;
    PoolSlotLent& operator=(PoolSlotLent&&) = delete;
};

QJsonObject flowStepTool() {
    const auto parameter = [](const QString& description) {
        return QJsonObject{
            {QStringLiteral("type"), QStringLiteral("string")},
            {QStringLiteral("description"), description},
        };
    };
    QJsonObject properties;
    properties.insert(QStringLiteral("run_id"),
                      parameter(QStringLiteral("The run_id the waiting run reported.")));
    properties.insert(QStringLiteral("node_id"),
                      parameter(QStringLiteral("The node_id of the step the run waits on.")));
    properties.insert(QStringLiteral("choice"),
                      parameter(QStringLiteral(
                          "Your answer: one of the open step's choices (done or skip for a plain "
                          "step, pass or fail for a check, one of a decision's choices).")));
    properties.insert(QStringLiteral("text"),
                      parameter(QStringLiteral(
                          "The evidence for your answer, the reason for a skip, or the value the "
                          "step asks for. Use an empty string when the step needs none.")));
    const QJsonObject parameters{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), properties},
        {
            QStringLiteral("required"),
            QJsonArray{
                QStringLiteral("run_id"),
                QStringLiteral("node_id"),
                QStringLiteral("choice"),
                QStringLiteral("text"),
            },
        },
        {QStringLiteral("additionalProperties"), false},
    };
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("name"), QString(kStepToolName)},
        {
            QStringLiteral("description"),
            QStringLiteral("Answer the step a workflow run waits on (its open_step), after you did "
                           "what the step asks. The run then goes on and reports its next state."),
        },
        {QStringLiteral("parameters"), parameters},
        {QStringLiteral("strict"), true},
    };
}

}  // namespace

// ======================================================================
// Result mapping and the tool definitions
// ======================================================================

QString aiFlowRefusalCodeName(flow::FlowChatRefusalCode code) {
    using Code = flow::FlowChatRefusalCode;
    switch (code) {
    case Code::UnknownFlow:
        return QStringLiteral("unknown_flow");
    case Code::FlowNotRunnable:
        return QStringLiteral("flow_not_runnable");
    case Code::UnknownRun:
        return QStringLiteral("unknown_run");
    case Code::CallAlreadyOpen:
        return QStringLiteral("call_already_open");
    case Code::NotWaitingForAi:
        return QStringLiteral("not_waiting_for_ai");
    case Code::AnswerNotOffered:
        return QStringLiteral("answer_not_offered");
    case Code::UnknownQuestion:
        return QStringLiteral("unknown_question");
    case Code::ChatClosed:
        return QStringLiteral("chat_closed");
    }
    return QStringLiteral("refused");
}

QJsonObject aiFlowRefusalJson(const flow::FlowChatRefusal& refusal) {
    const QString code = aiFlowRefusalCodeName(refusal.code);
    const QString message =
        refusal.message.trimmed().isEmpty()
            ? QStringLiteral("The Workflows engine refused the call (%1)").arg(code)
            : refusal.message;
    QJsonObject result = toolError(message);
    result.insert(QStringLiteral("refusal_code"), code);
    return result;
}

QJsonObject aiFlowCallResultJson(const flow::FlowChatCallResult& result) {
    QJsonObject out = result.output;
    out.insert(QStringLiteral("run_id"), result.run_id);
    switch (result.state) {
    case flow::FlowChatRunState::WaitingForAi:
        if (!result.open_step) {
            QJsonObject failure = toolError(QString(kWaitingWithoutStep));
            failure.insert(QStringLiteral("run_id"), result.run_id);
            return failure;
        }
        out.insert(QStringLiteral("success"), true);
        out.insert(QStringLiteral("state"), QString(kStateWaiting));
        out.insert(QStringLiteral("open_step"), openStepJson(*result.open_step));
        return out;
    case flow::FlowChatRunState::Finished:
        out.insert(QStringLiteral("success"), true);
        out.insert(QStringLiteral("state"), QString(kStateFinished));
        return out;
    case flow::FlowChatRunState::Stopped:
        break;
    }
    out.insert(QStringLiteral("success"), false);
    out.insert(QStringLiteral("state"), QString(kStateStopped));
    out.insert(QStringLiteral("stopped"), true);
    out.insert(QStringLiteral("error_message"),
               result.reason.trimmed().isEmpty() ? QString(kStoppedFallback) : result.reason);
    return out;
}

QJsonArray aiFlowToolDefinitions() {
    QJsonArray tools;
    // run_workflow keeps its one definition, the local tools' own.
    const QJsonArray local = localToolDefinitions();
    for (const auto& tool : local) {
        if (tool.toObject().value(QStringLiteral("name")).toString() == kRunToolName) {
            tools.append(tool);
        }
    }
    tools.append(flowStepTool());
    return tools;
}

// ======================================================================
// AiFlowChatHub
// ======================================================================

/// Everything here runs on the runner's thread (the runs' own), except close() from a destructor
/// on another thread, which is logged and does nothing else.
class AiFlowChatHub {
public:
    AiFlowChatHub(flow::IFlowChatRuns* runs, IAiChatRunEvents* chat_runs, int run_sinks_max)
        : m_runs(runs), m_chat_runs(chat_runs), m_run_sinks_max(run_sinks_max) {}

    void startRun(const flow::FlowChatRunRequest& request,
                  const CancellationToken& token,
                  const std::shared_ptr<AiFlowCallState>& call);
    void startStep(const flow::FlowChatStepRequest& request,
                   const CancellationToken& token,
                   const std::shared_ptr<AiFlowCallState>& call);
    /// The harness settled the open call @p call_id itself: callAbandoned() exactly once, the
    /// call returns interrupted. Nothing when the call already finished (its finish won).
    void abandon(const QString& call_id, const QString& reason);
    /// The family goes away: on its thread, every open call is abandoned and every chat with a
    /// live run is canceled.
    void close(bool on_runner_thread);
    [[nodiscard]] qsizetype violations() const { return m_violations.load(); }

private:
    class RunSink;
    struct OpenCall {
        QString chat_id;
        std::shared_ptr<AiFlowCallState> state;
        /// The run's sink; null for a step of a run this family does not know (refused by the
        /// runs, or a contract break counted when accepted).
        std::shared_ptr<RunSink> sink;
    };

    [[nodiscard]] QString refusalBeforeStart(const CancellationToken& token) const;
    void deliverEvent(RunSink& sink, const AiAgentEvent& event);
    void deliverFinish(RunSink& sink, const flow::FlowChatCallResult& result);
    void endRun(RunSink& sink);
    void purgeEndedRuns();
    void abandonCall(const QString& call_id, const QString& reason);
    void violation(std::string_view what, const QString& call_id);

    flow::IFlowChatRuns* m_runs{nullptr};
    IAiChatRunEvents* m_chat_runs{nullptr};
    int m_run_sinks_max{kAiFlowRunSinksMax};
    /// Every run's sink, kept until its run ends (and then until the next start, never freed
    /// inside one of its own callbacks).
    QList<std::shared_ptr<RunSink>> m_sinks;
    QHash<QString, std::shared_ptr<RunSink>> m_by_run_id;
    QHash<QString, OpenCall> m_open;
    std::atomic_bool m_closed{false};
    std::atomic<qsizetype> m_violations{0};
};

/// One run's sink: its events go to its chat under the call open on it, its finishes to the
/// hub's open calls.
class AiFlowChatHub::RunSink final : public flow::IFlowChatSink {
public:
    RunSink(AiFlowChatHub* hub, QString chat) : chat_id(std::move(chat)), m_hub(hub) {}

    void postEvent(const AiAgentEvent& event) override { m_hub->deliverEvent(*this, event); }
    void callFinished(const flow::FlowChatCallResult& result) override {
        m_hub->deliverFinish(*this, result);
    }

    QString chat_id;
    /// The run_workflow or flow_step call open on the run; empty between calls.
    QString open_call;
    /// Learned from the run's first finish.
    QString run_id;
    /// The run finished, stopped or was abandoned: nothing more is taken from it.
    bool ended{false};

private:
    AiFlowChatHub* m_hub;
};

QString AiFlowChatHub::refusalBeforeStart(const CancellationToken& token) const {
    if (m_closed.load() || m_runs == nullptr) {
        return {kFamilyClosed};
    }
    if (token.isValid() && token.isCancellationRequested()) {
        return {kStoppedBeforeStart};
    }
    return {};
}

void AiFlowChatHub::purgeEndedRuns() {
    m_sinks.removeIf([](const std::shared_ptr<RunSink>& sink) { return sink->ended; });
}

void AiFlowChatHub::startRun(const flow::FlowChatRunRequest& request,
                             const CancellationToken& token,
                             const std::shared_ptr<AiFlowCallState>& call) {
    if (const QString refusal = refusalBeforeStart(token); !refusal.isEmpty()) {
        call->finish(toolError(refusal));
        return;
    }
    purgeEndedRuns();
    if (m_sinks.size() >= m_run_sinks_max) {
        call->finish(toolError(QString(kTooManyRuns).arg(m_run_sinks_max)));
        return;
    }
    const auto sink = std::make_shared<RunSink>(this, request.chat_id);
    // Opened before runFlow(), so an event or a finish is always matched to its call.
    sink->open_call = request.call_id;
    m_sinks.append(sink);
    m_open.insert(request.call_id,
                  OpenCall{.chat_id = request.chat_id, .state = call, .sink = sink});
    const std::expected<void, flow::FlowChatRefusal> accepted = m_runs->runFlow(request,
                                                                                sink.get());
    if (!accepted) {
        m_open.remove(request.call_id);
        sink->open_call.clear();
        sink->ended = true;
        call->finish(aiFlowRefusalJson(accepted.error()));
    }
}

void AiFlowChatHub::startStep(const flow::FlowChatStepRequest& request,
                              const CancellationToken& token,
                              const std::shared_ptr<AiFlowCallState>& call) {
    if (const QString refusal = refusalBeforeStart(token); !refusal.isEmpty()) {
        call->finish(toolError(refusal));
        return;
    }
    const std::shared_ptr<RunSink> sink = m_by_run_id.value(request.run_id);
    // The step's call is the one open on its run from here (an engine may post at once); a
    // refusal puts the run back as it was.
    const QString previous_call = sink ? sink->open_call : QString();
    if (sink) {
        sink->open_call = request.call_id;
    }
    m_open.insert(request.call_id,
                  OpenCall{.chat_id = request.chat_id, .state = call, .sink = sink});
    const std::expected<void, flow::FlowChatRefusal> accepted = m_runs->flowStep(request);
    if (!accepted) {
        m_open.remove(request.call_id);
        if (sink) {
            sink->open_call = previous_call;
        }
        call->finish(aiFlowRefusalJson(accepted.error()));
        return;
    }
    if (!sink) {
        violation("The Workflows engine took a step of run '{}', which this family never started",
                  request.run_id);
    }
}

void AiFlowChatHub::deliverEvent(RunSink& sink, const AiAgentEvent& event) {
    if (sink.ended || sink.open_call.isEmpty()) {
        violation("Dropped an event of a workflow run of chat '{}' with no call open on it",
                  sink.chat_id);
        return;
    }
    if (m_chat_runs == nullptr) {
        sak::logError("A workflow event of chat '{}' had no chat route and was dropped",
                      sink.chat_id.toStdString());
        return;
    }
    m_chat_runs->postRunEvent(sink.chat_id, sink.open_call, event);
}

void AiFlowChatHub::endRun(RunSink& sink) {
    sink.ended = true;
    sink.open_call.clear();
    if (!sink.run_id.isEmpty()) {
        m_by_run_id.remove(sink.run_id);
    }
}

void AiFlowChatHub::deliverFinish(RunSink& sink, const flow::FlowChatCallResult& result) {
    const auto open_call = m_open.find(result.call_id);
    if (open_call == m_open.end()) {
        violation("Dropped a second, abandoned or unknown finish of workflow call '{}'",
                  result.call_id);
        return;
    }
    if (open_call->sink.get() != &sink || open_call->chat_id != sink.chat_id ||
        result.chat_id != sink.chat_id) {
        violation("Dropped a finish of workflow call '{}' from another run or chat",
                  result.call_id);
        return;
    }
    if (result.state == flow::FlowChatRunState::WaitingForAi && !result.open_step) {
        violation("Workflow call '{}' waits for the AI on no step", result.call_id);
    }
    if (sink.run_id.isEmpty() && !result.run_id.isEmpty()) {
        sink.run_id = result.run_id;
        m_by_run_id.insert(result.run_id, open_call->sink);
    }
    const std::shared_ptr<AiFlowCallState> state = open_call->state;
    m_open.erase(open_call);
    sink.open_call.clear();
    if (result.state != flow::FlowChatRunState::WaitingForAi) {
        endRun(sink);
    }
    state->finish(aiFlowCallResultJson(result));
}

void AiFlowChatHub::abandon(const QString& call_id, const QString& reason) {
    if (m_closed.load()) {
        return;
    }
    abandonCall(call_id, reason);
}

void AiFlowChatHub::abandonCall(const QString& call_id, const QString& reason) {
    const auto open_call = m_open.find(call_id);
    if (open_call == m_open.end()) {
        return;  // finished first: that finish stands
    }
    const OpenCall call = std::move(open_call.value());
    m_open.erase(open_call);
    if (call.sink) {
        endRun(*call.sink);
    }
    // Exactly once per call: the call is out of the open calls before the runs hear of it.
    if (m_runs != nullptr) {
        m_runs->callAbandoned(call.chat_id, call_id, reason);
    }
    call.state->finish(abandonedJson(reason));
}

void AiFlowChatHub::close(bool on_runner_thread) {
    m_closed.store(true);
    if (!on_runner_thread) {
        if (!m_open.isEmpty() || !m_sinks.isEmpty()) {
            sak::logError(
                "The workflow tools went away off their runner's thread with {} open calls; their "
                "runs were not stopped",
                std::to_string(m_open.size()));
        }
        return;
    }
    const QList<QString> open_calls = m_open.keys();
    for (const QString& call_id : open_calls) {
        abandonCall(call_id, QString(kFamilyGoneReason));
    }
    // A run that waits for the AI has no open call; its chat is canceled so no run keeps a sink
    // that is about to go.
    QList<QString> chats;
    for (const std::shared_ptr<RunSink>& sink : std::as_const(m_sinks)) {
        if (!sink->ended && !chats.contains(sink->chat_id)) {
            chats.append(sink->chat_id);
        }
        endRun(*sink);
    }
    if (m_runs != nullptr) {
        for (const QString& chat_id : std::as_const(chats)) {
            m_runs->cancelChat(chat_id, QString(kFamilyGoneReason));
        }
    }
}

void AiFlowChatHub::violation(std::string_view what, const QString& call_id) {
    ++m_violations;
    sak::logError(what, call_id.toStdString());
}

// ======================================================================
// AiFlowToolHandler
// ======================================================================

AiFlowToolHandler::AiFlowToolHandler(Services services)
    : m_services(std::move(services))
    , m_link(std::make_shared<const AiToolRunnerLink>(m_services.runner))
    , m_hub(std::make_shared<AiFlowChatHub>(
          m_services.runs, m_services.chat_runs, m_services.run_sinks_max)) {}

AiFlowToolHandler::~AiFlowToolHandler() {
    try {
        m_hub->close(m_link->onRunnerThread());
    } catch (const std::exception& error) {
        sak::logError("Workflow tools: closing the family at teardown failed: {}", error.what());
    } catch (...) {
        sak::logError(
            "Workflow tools: closing the family at teardown failed (non-standard exception)");
    }
}

QStringList AiFlowToolHandler::toolNames() const {
    return {QString(kRunToolName), QString(kStepToolName)};
}

AiToolCallRequest AiFlowToolHandler::policyRequest(const QString& tool_name,
                                                   const QJsonObject& /*arguments*/) const {
    // No command preview: a run's actions are each judged when the run takes them.
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = isStepTool(tool_name) ? QString(kStepOperation) : QString(kRunOperation);
    return request;
}

QString AiFlowToolHandler::refusalFor(const QString& tool_name,
                                      const QJsonObject& arguments,
                                      const AiToolCallContext& context) const {
    if (m_services.runs == nullptr) {
        return {kNoRuns};
    }
    if (!m_link->isLinked()) {
        return {kNoRunner};
    }
    if (context.session_id.trimmed().isEmpty()) {
        return {kNoChat};
    }
    if (!aiAccessModeAllowsLocalExecution(context.access_mode)) {
        return {kAccessModeRefusal};
    }
    return isStepTool(tool_name) ? stepArgumentsRefusal(arguments) : runArgumentsRefusal(arguments);
}

void AiFlowToolHandler::prepare(const QString& tool_name,
                                const QJsonObject& arguments,
                                const AiToolCallContext& context,
                                AiToolPreparation* preparation) const {
    preparation->refusal = refusalFor(tool_name, arguments, context);
}

QJsonObject AiFlowToolHandler::execute(const QString& tool_name,
                                       const AiToolCallContext& context,
                                       const QJsonObject& arguments,
                                       const AiToolPolicyDecision& /*decision*/) const {
    // Checked again: a caller may run a family without its runner's prepare().
    if (const QString refusal = refusalFor(tool_name, arguments, context); !refusal.isEmpty()) {
        return toolError(refusal);
    }
    if (m_link->onRunnerThread()) {
        return toolError(QString(kRunnerThreadRefusal));
    }
    const auto call = std::make_shared<AiFlowCallState>();
    const CancellationToken token = context.cancel_token;
    QString call_id;
    bool posted = false;
    if (isStepTool(tool_name)) {
        const flow::FlowChatStepRequest request = stepRequestFor(arguments, context);
        call_id = request.call_id;
        posted = m_link->post([hub = m_hub, request, token, call](IAiToolRunner& /*runner*/) {
            hub->startStep(request, token, call);
        });
    } else {
        const flow::FlowChatRunRequest request = runRequestFor(arguments, context);
        call_id = request.call_id;
        posted = m_link->post([hub = m_hub, request, token, call](IAiToolRunner& /*runner*/) {
            hub->startRun(request, token, call);
        });
    }
    if (!posted) {
        return toolError(QString(kRunnerUnavailable));
    }
    return awaitFinish(call, call_id, context);
}

QJsonObject AiFlowToolHandler::awaitFinish(const std::shared_ptr<AiFlowCallState>& call,
                                           const QString& call_id,
                                           const AiToolCallContext& context) const {
    const PoolSlotLent lent;
    const std::function<bool()> stop_requested = context.cancelCheck();
    std::optional<QDeadlineTimer> grace;
    std::unique_lock lock(call->mutex);
    while (!call->done) {
        if (!grace && stop_requested()) {
            lock.unlock();
            grace = QDeadlineTimer(m_services.stop_grace_ms);
            // The harness settles this call itself: the runs' thread abandons it exactly once
            // (or keeps the finish that got there first), and finishes the call either way.
            const bool posted = m_link->post(
                [hub = m_hub, call_id, reason = stopReasonOf(context)](IAiToolRunner& /*runner*/) {
                    hub->abandon(call_id, reason);
                });
            lock.lock();
            if (!posted) {
                return toolError(QString(kRunnerGoneOnStop));
            }
            continue;
        }
        if (!m_link->isLinked()) {
            // The runner was destroyed with the call open: nothing will finish it now.
            return toolError(QString(kRunnerGone));
        }
        if (grace && grace->hasExpired()) {
            sak::logError("The stop of workflow call '{}' was not taken within {} ms",
                          call_id.toStdString(),
                          std::to_string(m_services.stop_grace_ms));
            return toolError(QString(kStopOverran).arg(m_services.stop_grace_ms));
        }
        call->changed.wait_for(lock, kFlowPollSlice);
    }
    return call->tool_result;
}

qsizetype AiFlowToolHandler::contractViolations() const {
    return m_hub->violations();
}

}  // namespace sak::ai
