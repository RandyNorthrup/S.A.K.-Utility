// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_subagent_child_calls.h"

#include "sak/ai/ai_tool_call_router.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/logger.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QThread>
#include <QThreadPool>

#include <chrono>
#include <condition_variable>
#include <expected>
#include <optional>
#include <string>
#include <utility>

namespace sak::ai {

/// One child call between the waiting worker and the runner's thread. The worker reads done and
/// the output under the mutex; the runner's thread finishes it once, from its settlement or from
/// a refusal before run(). The connection is touched on the runner's thread only.
struct AiSubagentChildCallState {
    std::mutex mutex;
    std::condition_variable changed;
    bool done{false};
    /// Finished by the runner's settlement (false: refused before the runner accepted it).
    bool settled{false};
    QString output_json;
    QMetaObject::Connection connection;

    void finish(const QString& json, bool by_runner) {
        {
            const std::scoped_lock lock(mutex);
            if (done) {
                sak::logError(
                    "A sub-agent's tool call ended a second time; the second end was "
                    "dropped");
                return;
            }
            done = true;
            settled = by_runner;
            output_json = json;
        }
        changed.notify_all();
    }
};

namespace {

/// How long the waiting worker sleeps before it reads the stop and the clock again.
constexpr auto kChildPollSlice = std::chrono::milliseconds(50);

constexpr QLatin1StringView kCommandToolRefusal{
    "Command tools are not available to a sub-agent's own tool calls"};
constexpr QLatin1StringView kOrchestrationRefusal{
    "A sub-agent cannot delegate to another sub-agent or launch a workflow"};
constexpr QLatin1StringView kOffListRefusal{"Tool '%1' is not one a sub-agent may call"};
constexpr QLatin1StringView kStoppedBeforeRunner{
    "The sub-agent's tool call was stopped before the tool runner took it"};
constexpr QLatin1StringView kRunnerUnavailable{"The sub-agent's tool runner is not available"};
constexpr QLatin1StringView kRunnerGone{
    "The sub-agent's tool runner went away before its tool call settled"};
constexpr QLatin1StringView kRunnerThreadRefusal{
    "A sub-agent's tool call cannot wait on the thread its tool runner lives on"};
constexpr QLatin1StringView kAskRefusal{
    "'%1' needs the user's approval, which a sub-agent's tool call cannot ask for; the overseer "
    "can run it itself"};
constexpr QLatin1StringView kJudgeDenied{"The permission judge refused the sub-agent's tool call"};
constexpr QLatin1StringView kStopOverran{
    "The sub-agent's tool call did not settle within %1 ms of being stopped"};
constexpr QLatin1StringView kDeadlineReason{
    "the sub-agent's time limit ran out while this tool was running"};
constexpr QLatin1StringView kStoppedReason{"the sub-agent was stopped while this tool was running"};
/// What a token reads when it was canceled without a reason of its own.
constexpr QLatin1StringView kTokenDefaultReason{"cancelled"};

QString normalizedToolName(const QString& name) {
    return name.trimmed().toLower();
}

QString errorJson(const QString& tool_name, const QString& message) {
    QJsonObject payload{{QStringLiteral("error"), message}};
    if (!tool_name.isEmpty()) {
        payload.insert(QStringLiteral("tool"), tool_name);
    }
    return QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

AiSubagentToolOutput outputFor(const AiSubagentToolCall& call, const QString& output_json) {
    AiSubagentToolOutput output;
    output.call_id = call.call_id;
    output.output_json = output_json;
    return output;
}

/// Lends the waiting worker's pool slot back while it waits: the spawning call's worker and the
/// child call's own worker share the global pool, and a parent blocked on its child must never
/// be what keeps the child from starting (a pool of one or two threads on a small VM).
class PoolSlotLent {
public:
    PoolSlotLent() { QThreadPool::globalInstance()->releaseThread(); }
    ~PoolSlotLent() { QThreadPool::globalInstance()->reserveThread(); }
    PoolSlotLent(const PoolSlotLent&) = delete;
    PoolSlotLent& operator=(const PoolSlotLent&) = delete;
    PoolSlotLent(PoolSlotLent&&) = delete;
    PoolSlotLent& operator=(PoolSlotLent&&) = delete;
};

/// The judge's verdict on one prepared child call, as a refusal; empty when it may run. A call
/// the judge would ask about is refused: there is nobody a sub-agent's call can ask.
QString judgedRefusal(const AiToolPreparation& preparation,
                      const AiToolCallContext& context,
                      bool lease_manager_available) {
    if (!preparation.refusal.isEmpty()) {
        return preparation.refusal;
    }
    AiPermissionSessionState state;
    state.unattended_confirmed = context.unattended_confirmed;
    state.lease_manager_available = lease_manager_available;
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(preparation.query, context.access_mode, state);
    switch (judgement.verdict) {
    case AiPermissionVerdict::Allow:
        return {};
    case AiPermissionVerdict::Ask:
        return QString(kAskRefusal).arg(preparation.query.tool_name);
    case AiPermissionVerdict::Deny:
        break;
    }
    return judgement.reason.trimmed().isEmpty() ? QString(kJudgeDenied) : judgement.reason;
}

/// On the runner's thread: prepares and judges @p request, then runs it and finishes @p child
/// from its one settlement, or finishes @p child with the refusal when it may not run.
void startChildOnRunner(IAiToolRunner& runner,
                        const AiToolRunRequest& request,
                        bool lease_manager_available,
                        const std::shared_ptr<AiSubagentChildCallState>& child) {
    Q_ASSERT(QThread::currentThread() == runner.thread());
    const QString refusal = request.context.cancellationRequested()
                                ? QString(kStoppedBeforeRunner)
                                : judgedRefusal(runner.prepare(request.call, request.context),
                                                request.context,
                                                lease_manager_available);
    if (!refusal.isEmpty()) {
        child->finish(errorJson(request.call.name, refusal), false);
        return;
    }
    const QString call_id = request.call.call_id;
    // Only this call's settlement ends it: the runner settles other calls on the same signal.
    child->connection = QObject::connect(&runner,
                                         &IAiToolRunner::settled,
                                         &runner,
                                         [child, call_id](const AiToolSettlement& settlement) {
                                             if (settlement.call.call_id != call_id) {
                                                 return;
                                             }
                                             QObject::disconnect(child->connection);
                                             child->finish(settlement.output.output, true);
                                         });
    const std::expected<void, AiToolRunRefusal> accepted = runner.run(request);
    if (!accepted) {
        QObject::disconnect(child->connection);
        child->finish(errorJson(request.call.name, aiToolRunRefusalText(accepted.error())), false);
    }
}

}  // namespace

QSet<QString> aiSubagentChildToolNames() {
    return {
        QStringLiteral("sak_session_search"),
        QStringLiteral("sak_skill"),
        QStringLiteral("sak_package_manager"),
        QStringLiteral("sak_offline_downloader"),
        QStringLiteral("sak_provider_gateway"),
    };
}

QString aiSubagentStructuralRefusal(const QString& tool_name) {
    const AiToolCallKind kind = AiToolCallRouter::kindForName(tool_name);
    if (AiToolCallRouter::isCommandTool(kind)) {
        return {kCommandToolRefusal};
    }
    if (kind == AiToolCallKind::DelegateSubagent || kind == AiToolCallKind::RunWorkflow) {
        return {kOrchestrationRefusal};
    }
    const QString normalized = normalizedToolName(tool_name);
    if (normalized.isEmpty() || !aiSubagentChildToolNames().contains(normalized)) {
        return QString(kOffListRefusal).arg(tool_name);
    }
    return {};
}

// ======================================================================
// AiToolRunnerLink
// ======================================================================

AiToolRunnerLink::AiToolRunnerLink(IAiToolRunner* runner) : m_state(std::make_shared<State>()) {
    if (runner == nullptr) {
        return;
    }
    m_state->runner = runner;
    // Emitted by ~QObject on the runner's thread. A post() holding the lock first has queued an
    // event that ~QObject then removes with the runner's other posted events.
    m_destroyed = QObject::connect(runner, &QObject::destroyed, [state = m_state] {
        const std::scoped_lock lock(state->mutex);
        state->runner = nullptr;
    });
}

AiToolRunnerLink::~AiToolRunnerLink() {
    QObject::disconnect(m_destroyed);
}

bool AiToolRunnerLink::post(std::function<void(IAiToolRunner& runner)> work) const {
    const std::scoped_lock lock(m_state->mutex);
    IAiToolRunner* runner = m_state->runner;
    if (runner == nullptr) {
        return false;
    }
    return QMetaObject::invokeMethod(
        runner, [runner, work = std::move(work)] { work(*runner); }, Qt::QueuedConnection);
}

bool AiToolRunnerLink::isLinked() const {
    const std::scoped_lock lock(m_state->mutex);
    return m_state->runner != nullptr;
}

bool AiToolRunnerLink::onRunnerThread() const {
    const std::scoped_lock lock(m_state->mutex);
    return m_state->runner != nullptr && m_state->runner->thread() == QThread::currentThread();
}

// ======================================================================
// AiSubagentChildCallExecutor
// ======================================================================

AiSubagentChildCallExecutor::AiSubagentChildCallExecutor(
    std::shared_ptr<const AiToolRunnerLink> link, AiSubagentChildScope scope)
    : m_link(std::move(link)), m_scope(std::move(scope)) {}

AiSubagentToolOutput AiSubagentChildCallExecutor::executeToolCall(const AiSubagentTask& /*task*/,
                                                                  const AiSubagentToolCall& call,
                                                                  const CancellationToken& token) {
    // The task's user request and clamped policy are the scope's context already.
    if (token.isValid() && token.isCancellationRequested()) {
        return outputFor(call, errorJson(call.name, QString(kStoppedBeforeRunner)));
    }
    if (const QString refusal = aiSubagentStructuralRefusal(call.name); !refusal.isEmpty()) {
        return outputFor(call, errorJson(call.name, refusal));
    }
    if (!m_link || m_link->onRunnerThread()) {
        return outputFor(call,
                         errorJson(call.name,
                                   QString(m_link ? kRunnerThreadRefusal : kRunnerUnavailable)));
    }
    const AiToolRunRequest request = requestFor(call, token);
    const auto child = std::make_shared<AiSubagentChildCallState>();
    const bool posted = m_link->post([request,
                                      lease_manager_available = m_scope.lease_manager_available,
                                      child](IAiToolRunner& runner) {
        startChildOnRunner(runner, request, lease_manager_available, child);
    });
    if (!posted) {
        return outputFor(call, errorJson(call.name, QString(kRunnerUnavailable)));
    }
    noteParent(QStringLiteral("Sub-agent tool call started: %1").arg(call.name));
    const QString output_json = awaitChild(child, request, token);
    noteParent(QStringLiteral("Sub-agent tool call finished: %1").arg(call.name));
    return outputFor(call, output_json);
}

void AiSubagentChildCallExecutor::noteParent(const QString& text) const {
    if (m_scope.parent_report.note) {
        m_scope.parent_report.note(text);
    }
}

AiToolRunRequest AiSubagentChildCallExecutor::requestFor(const AiSubagentToolCall& call,
                                                         const CancellationToken& token) {
    ++m_sequence;
    AiToolRunRequest request;
    // The runner's id is the sub-agent's own, never the model's: a model may repeat an id, and a
    // runner refuses an id it has already settled.
    request.call.call_id = QStringLiteral("%1_tool_%2").arg(m_scope.task_id).arg(m_sequence);
    request.call.name = call.name;
    request.call.arguments_json = call.arguments_json;
    // The sub-agent's calls have no transcript rows of their own; the id names the call.
    request.item_id = request.call.call_id;
    request.context = m_scope.context;
    request.context.cancel_token = token;
    return request;
}

bool AiSubagentChildCallExecutor::stopRequested(const CancellationToken& token) const {
    return (token.isValid() && token.isCancellationRequested()) || m_scope.deadline.hasExpired();
}

QString AiSubagentChildCallExecutor::stopReason(const CancellationToken& token) {
    if (!token.isValid() || !token.isCancellationRequested()) {
        return {kDeadlineReason};
    }
    const QString reason = token.cancelReason().trimmed();
    return reason.isEmpty() || reason == kTokenDefaultReason ? QString(kStoppedReason) : reason;
}

bool AiSubagentChildCallExecutor::stopChild(const QString& runner_call_id,
                                            const QString& reason) const {
    return m_link->post([runner_call_id, reason](IAiToolRunner& runner) {
        // False when the call already settled or never ran (refused before run()): either way it
        // has finished, or is about to, through its own path.
        (void)runner.cancel(runner_call_id, reason);
    });
}

QString AiSubagentChildCallExecutor::awaitChild(
    const std::shared_ptr<AiSubagentChildCallState>& child,
    const AiToolRunRequest& request,
    const CancellationToken& token) {
    const PoolSlotLent lent;
    std::optional<QDeadlineTimer> grace;
    std::unique_lock lock(child->mutex);
    while (!child->done) {
        if (!grace && stopRequested(token)) {
            lock.unlock();
            grace = QDeadlineTimer(m_scope.stop_grace_ms);
            if (!stopChild(request.call.call_id, stopReason(token))) {
                child->finish(errorJson(request.call.name, QString(kRunnerUnavailable)), false);
            }
            lock.lock();
            continue;
        }
        if (!m_link->isLinked()) {
            // The runner was destroyed with the call in flight: nothing will settle it now.
            ++m_abandoned_calls;
            return errorJson(request.call.name, QString(kRunnerGone));
        }
        if (grace && grace->hasExpired()) {
            ++m_abandoned_calls;
            sak::logError("A sub-agent's tool call '{}' did not settle within {} ms of its stop",
                          request.call.call_id.toStdString(),
                          std::to_string(m_scope.stop_grace_ms));
            return errorJson(request.call.name, QString(kStopOverran).arg(m_scope.stop_grace_ms));
        }
        child->changed.wait_for(lock, kChildPollSlice);
    }
    if (child->settled) {
        ++m_settled_calls;
    }
    return child->output_json;
}

}  // namespace sak::ai
