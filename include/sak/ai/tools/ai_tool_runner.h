// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_transcript_item.h"
#include "sak/ai/ai_harness_constants.h"
#include "sak/ai/ai_tool_call_context.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/openai_response_types.h"
#include "sak/logger.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QThread>

#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

/// @file ai_tool_runner.h
/// @brief The AI harness's tool runner contract (phase H3): the one place a judged tool call
/// runs, and the guarantee the turn engine (H4) and the Workflows engine build on. Every call the
/// runner accepts settles EXACTLY ONCE, as one of four outcomes: its output, an error, cancelled
/// (it never started) or interrupted (it was running when it was stopped). The model therefore
/// always gets one output per call id, so a response's calls never dangle (D1).
///
/// The contract, which @ref IAiToolRunner enforces for every implementation:
///   - prepare() comes first, on the caller's thread, and is quick and changes nothing: it reads
///     the call the way its tool family does (the command plan, the app action's descriptor, the
///     package change) and returns what the permission judge and the approval card need
///     (@ref AiToolPreparation). A call prepare() refuses is never run; the caller settles it.
///   - run() returns at once. It never asks the user anything: the call arrives judged, and
///     approved where it needed approval (the approval service runs before run()). A refused run()
///     (@ref AiToolRunRefusal) is not accepted and never settles; the caller settles that call
///     itself with @ref aiToolRefusedSettlement.
///   - settled() is always delivered later from the runner thread's event loop, never inside
///     run(), cancel() or cancelAll(), so a slot may call run() again without re-entrancy.
///   - Settlement observers (@ref IAiToolSettlementObserver) see each settlement first, in the
///     order they were added, and then settled() is emitted: a change log records every call
///     before the engine reacts to it.
///   - cancel() settles a call that has not started as Cancelled, and stops a running one (its
///     cancel token is raised and a contained process tree is killed). A running call settles
///     Interrupted only once its work has actually stopped, so nothing it started is still
///     changing the PC after its settlement.
///   - A second settlement of one call, or a settlement of a call the runner never accepted, is a
///     contract violation: it is logged, counted (@ref IAiToolRunner::contractViolations) and
///     dropped, never delivered.
///
/// One runner holds at most @ref kAiMaxParallelReadCalls calls at once: up to that many
/// read-class calls in parallel, or one call that changes the PC. Scheduling (which calls overlap,
/// in what order) is the caller's; the runner runs what it is given.
///
/// Thread: an IAiToolRunner lives on one thread (the GUI thread in the app) and every public
/// method is called there. Its handlers do their blocking work on workers through the existing
/// runners and hand results back by queued signal. The owner calls cancelAll() and waits for
/// idle() before it destroys a runner with calls in flight.

namespace sak::ai {

/// How one tool call ended. Each maps to one transcript item status
/// (@ref aiToolSettlementItemStatus).
enum class AiToolSettlementKind : std::uint8_t {
    /// The tool ran to its end and its result is the output: completed, or failed when the tool
    /// itself reported a failure (@ref AiToolSettlement::tool_reported_failure).
    Output,
    /// The runner could not run the call or it failed outside the tool's own result: invalid
    /// arguments, an unknown tool, a refusal at run time (policy, lease, health, availability),
    /// the handler threw, or no worker was free. Failed.
    Error,
    /// The call never started: Stop, a new chat, or its batch ended first. Cancelled.
    Cancelled,
    /// The call was running when it was stopped; its work was stopped before this settled.
    /// Interrupted.
    Interrupted,
};

/// Why run() did not accept a call. A refused call never settles through the runner.
enum class AiToolRunRefusal : std::uint8_t {
    EmptyCallId,
    /// A call with this id is in flight on this runner.
    CallAlreadyInFlight,
    /// A call with this id already settled on this runner (a replayed id).
    CallAlreadySettled,
    /// @ref kAiMaxParallelReadCalls calls are already in flight.
    TooManyInFlight,
};

/// The model-facing reason of a call that never started because the user stopped the turn (the
/// reference harness's own words).
inline constexpr QLatin1StringView kAiToolCancelledByStop{"cancelled: the user stopped the turn"};
/// The model-facing reason of a call that was running when the user stopped the turn.
inline constexpr QLatin1StringView kAiToolInterruptedByStop{
    "interrupted: the user stopped the turn while the tool was running"};

/// What prepare() learned about one call before it is judged.
struct AiToolPreparation {
    /// Why the call cannot run at all (invalid arguments, an unknown tool, a guard's hard block);
    /// empty when it may be judged. A refused call is settled with aiToolRefusedSettlement.
    QString refusal;
    /// What the permission judge reads (AiPermissionEngine::judge): the tool class, the policy
    /// decision with catastrophic_change, the guard's reasons, obfuscation, desktop control and
    /// whether the call leads to a UAC prompt.
    AiPermissionQuery query;
    /// What an approval card or the native dialog shows about the call.
    AiApprovalSubject subject;
    /// The call changes the PC (its settlement's @ref AiToolSettlement::mutating).
    bool mutating{false};
    /// The call can overlap other read-class calls (a read-class tool that holds no lease).
    bool parallel_read{false};
};

/// One judged tool call, as the caller hands it to the runner.
struct AiToolRunRequest {
    /// The model's call, verbatim (its id, name and argument JSON).
    OpenAIFunctionCall call;
    /// The transcript row of the call.
    QString item_id;
    std::optional<QString> turn_id;
    /// What the call runs with, captured when it was judged: the chat, the access mode, the
    /// policy ceiling, the cancel route and the user's request.
    AiToolCallContext context;
    /// The user confirmed this catastrophic step on a native dialog
    /// (@ref AiApprovalOutcome::human_confirmed); the policy then allows it.
    bool human_confirmed{false};
};

/// How one call ended: what the model gets, what the transcript shows, what a change log records.
struct AiToolSettlement {
    /// The call as it was run (its id is the settlement's key).
    OpenAIFunctionCall call;
    QString item_id;
    std::optional<QString> turn_id;
    AiToolSettlementKind kind{AiToolSettlementKind::Error};
    /// What the model gets for this call: its call_id is the call's and its text is never empty.
    OpenAIFunctionOutput output;
    /// The transcript-visible result text (the item's visible output); may be empty.
    QString visible_output;
    /// One line on why the call failed, was cancelled or was interrupted; empty for a clean
    /// Output.
    QString failure_reason;
    /// Output only: the tool ran and its own result reports a failure (success false).
    bool tool_reported_failure{false};
    /// The call is of a kind that changes the PC: it needs a mutating lease, its tool class edits
    /// the PC or runs a command, or it writes anywhere outside the app's own data folder (a
    /// chosen output folder, judged by the family's prepare() as the write judges it). A network
    /// read into the chat's artifacts and a spawn (whose own calls are judged and settled each)
    /// are not. Set whatever the outcome, so a change log can tell what was attempted.
    bool mutating{false};
    /// The call began executing (a Cancelled call never did; every other kind may have).
    bool started{false};
    /// The call ran with administrator rights.
    bool elevated{false};
    std::optional<qint64> exit_code;
    qint64 duration_ms{0};
    /// The trace metadata of the call (redacted by the trace store on write).
    QJsonObject metadata;
};

/// The transcript item status of a settlement (@ref kAiItemStatusCompleted and its siblings).
[[nodiscard]] inline QString aiToolSettlementItemStatus(const AiToolSettlement& settlement) {
    switch (settlement.kind) {
    case AiToolSettlementKind::Output:
        return settlement.tool_reported_failure ? QString(kAiItemStatusFailed)
                                                : QString(kAiItemStatusCompleted);
    case AiToolSettlementKind::Error:
        return {kAiItemStatusFailed};
    case AiToolSettlementKind::Cancelled:
        return {kAiItemStatusCancelled};
    case AiToolSettlementKind::Interrupted:
        return {kAiItemStatusInterrupted};
    }
    return {kAiItemStatusFailed};
}

/// The fixed text of each run() refusal; every refusal has its own.
[[nodiscard]] inline QString aiToolRunRefusalText(AiToolRunRefusal refusal) {
    switch (refusal) {
    case AiToolRunRefusal::EmptyCallId:
        return QStringLiteral("the tool call has no call id");
    case AiToolRunRefusal::CallAlreadyInFlight:
        return QStringLiteral("a tool call with this call id is already running");
    case AiToolRunRefusal::CallAlreadySettled:
        return QStringLiteral("a tool call with this call id has already finished");
    case AiToolRunRefusal::TooManyInFlight:
        return QStringLiteral("too many tool calls are already running");
    }
    return QStringLiteral("the tool call was refused");
}

/// The model-facing error output of a call: {"error": reason} plus @p extra, compact JSON, in the
/// shape the tool router has always used (AiToolCallRouter::errorOutput).
[[nodiscard]] inline OpenAIFunctionOutput aiToolErrorOutput(const OpenAIFunctionCall& call,
                                                            const QString& reason,
                                                            const QJsonObject& extra = {}) {
    QJsonObject body = extra;
    body.insert(QStringLiteral("error"), reason);
    OpenAIFunctionOutput output;
    output.call_id = call.call_id;
    output.output = QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact));
    return output;
}

/// The settlement of a call the caller never hands to a runner: one stopped before it started
/// (Stop, a new chat, an incomplete response, a batch that ended), settled Cancelled.
[[nodiscard]] inline AiToolSettlement aiToolCancelledSettlement(const AiToolRunRequest& request,
                                                                const QString& reason) {
    AiToolSettlement settlement;
    settlement.call = request.call;
    settlement.item_id = request.item_id;
    settlement.turn_id = request.turn_id;
    settlement.kind = AiToolSettlementKind::Cancelled;
    settlement.output =
        aiToolErrorOutput(request.call, reason, QJsonObject{{QStringLiteral("cancelled"), true}});
    settlement.failure_reason = reason;
    return settlement;
}

/// The settlement of a call that is refused without running: denied by the permission judge,
/// refused by run(), or over a cap. Settled Error.
[[nodiscard]] inline AiToolSettlement aiToolRefusedSettlement(const AiToolRunRequest& request,
                                                              const QString& reason) {
    AiToolSettlement settlement;
    settlement.call = request.call;
    settlement.item_id = request.item_id;
    settlement.turn_id = request.turn_id;
    settlement.kind = AiToolSettlementKind::Error;
    settlement.output = aiToolErrorOutput(request.call, reason);
    settlement.failure_reason = reason;
    return settlement;
}

/// Sees every settlement of a runner before its settled() signal, on the runner's thread: the
/// Workflows change log records each call (and whether it changed the PC) here.
class IAiToolSettlementObserver {
public:
    IAiToolSettlementObserver() = default;
    virtual ~IAiToolSettlementObserver() = default;
    IAiToolSettlementObserver(const IAiToolSettlementObserver&) = delete;
    IAiToolSettlementObserver& operator=(const IAiToolSettlementObserver&) = delete;
    IAiToolSettlementObserver(IAiToolSettlementObserver&&) = delete;
    IAiToolSettlementObserver& operator=(IAiToolSettlementObserver&&) = delete;

    /// One call settled. Called exactly once per call, before the runner's settled() signal.
    virtual void toolCallSettled(const AiToolSettlement& settlement) = 0;
};

/// The tool runner: the contract above, with its exactly-once accounting done here so no
/// implementation can break it. An implementation supplies start(), cancel() and cancelAll(), and
/// reports each call's end through settle().
class IAiToolRunner : public QObject {
    Q_OBJECT

public:
    explicit IAiToolRunner(QObject* parent = nullptr) : QObject(parent) {}
    ~IAiToolRunner() override = default;
    IAiToolRunner(const IAiToolRunner&) = delete;
    IAiToolRunner& operator=(const IAiToolRunner&) = delete;
    IAiToolRunner(IAiToolRunner&&) = delete;
    IAiToolRunner& operator=(IAiToolRunner&&) = delete;

    /// Reads @p call for the judge and the card; quick, changes nothing, never asks anyone.
    [[nodiscard]] virtual AiToolPreparation prepare(const OpenAIFunctionCall& call,
                                                    const AiToolCallContext& context) const = 0;

    /// Starts @p request and returns at once. Accepted: settled() follows exactly once, later.
    /// Refused: nothing follows, and the caller settles the call (aiToolRefusedSettlement).
    [[nodiscard]] std::expected<void, AiToolRunRefusal> run(const AiToolRunRequest& request) {
        Q_ASSERT(QThread::currentThread() == thread());
        const QString& call_id = request.call.call_id;
        if (call_id.isEmpty()) {
            return std::unexpected(AiToolRunRefusal::EmptyCallId);
        }
        if (m_running.contains(call_id) || m_delivering.contains(call_id)) {
            return std::unexpected(AiToolRunRefusal::CallAlreadyInFlight);
        }
        if (m_settled_ids.contains(call_id)) {
            return std::unexpected(AiToolRunRefusal::CallAlreadySettled);
        }
        if (inFlightCount() >= kAiMaxParallelReadCalls) {
            return std::unexpected(AiToolRunRefusal::TooManyInFlight);
        }
        m_running.insert(call_id);
        start(request);
        return {};
    }

    /// Stops the call with @p call_id: settled Cancelled when it had not started, else stopped
    /// and settled Interrupted once its work has stopped; @p reason is the model-facing reason.
    /// False when no call with that id is running (unknown, or already settling).
    virtual bool cancel(const QString& call_id, const QString& reason) = 0;
    /// Stops every running call, each settling exactly once as cancel() says. Returns how many.
    virtual qsizetype cancelAll(const QString& reason) = 0;

    /// Calls accepted and not yet delivered as settled.
    [[nodiscard]] qsizetype inFlightCount() const { return m_running.size() + m_delivering.size(); }
    /// True while the call with @p call_id is accepted and its settlement not yet delivered.
    [[nodiscard]] bool isInFlight(const QString& call_id) const {
        return m_running.contains(call_id) || m_delivering.contains(call_id);
    }
    /// Settlements refused as a second or unknown settlement of a call; zero for a correct runner.
    [[nodiscard]] qsizetype contractViolations() const { return m_contract_violations; }

    /// Adds @p observer (not owned; it must outlive the runner or be removed first).
    void addSettlementObserver(IAiToolSettlementObserver* observer) {
        if (observer != nullptr && !m_observers.contains(observer)) {
            m_observers.append(observer);
        }
    }
    void removeSettlementObserver(IAiToolSettlementObserver* observer) {
        m_observers.removeAll(observer);
    }

Q_SIGNALS:
    /// Streamed output of a running call (a command's stdout and stderr), in order.
    void outputDelta(const QString& call_id, const QString& text);
    /// A one-line progress note of a running call, for its transcript item (delegate_subagent:
    /// one note when a child call starts and one when it settles). Emitted only through
    /// reportNote(), so only between run() and the call's settle(), never after it.
    void noteReported(const QString& call_id, const QString& text);
    /// One call settled: exactly once per accepted call, after every observer saw it.
    void settled(const sak::ai::AiToolSettlement& settlement);
    /// No call is in flight any more.
    void idle();

protected:
    /// Begins the accepted @p request. May call settle() at once (delivery is still queued).
    virtual void start(const AiToolRunRequest& request) = 0;

    /// True while the call with @p call_id was accepted and has not been settled yet.
    [[nodiscard]] bool isRunning(const QString& call_id) const {
        return m_running.contains(call_id);
    }

    /// Emits noteReported() for the running call @p call_id, on the runner's thread. A note for a
    /// call that is not running (unknown, or already settled) is dropped: false.
    bool reportNote(const QString& call_id, const QString& text) {
        Q_ASSERT(QThread::currentThread() == thread());
        if (!m_running.contains(call_id)) {
            return false;
        }
        Q_EMIT noteReported(call_id, text);
        return true;
    }

    /// Reports how a running call ended; delivered to observers and settled() from the event
    /// loop. A second or unknown settlement is a contract violation: logged, counted, dropped.
    /// An output that is empty or names another call id is replaced by an error output.
    void settle(AiToolSettlement settlement) {
        Q_ASSERT(QThread::currentThread() == thread());
        const QString call_id = settlement.call.call_id;
        if (!m_running.remove(call_id)) {
            ++m_contract_violations;
            sak::logError("AI tool runner dropped a second or unknown settlement of call '{}'",
                          call_id.toStdString());
            return;
        }
        if (settlement.output.call_id != call_id || settlement.output.output.isEmpty()) {
            ++m_contract_violations;
            sak::logError("AI tool runner replaced a settlement output that did not fit call '{}'",
                          call_id.toStdString());
            settlement.output = aiToolErrorOutput(
                settlement.call, QStringLiteral("the tool finished without an output"));
        }
        m_delivering.insert(call_id);
        QMetaObject::invokeMethod(
            this,
            [this, delivered = std::move(settlement)] { deliver(delivered); },
            Qt::QueuedConnection);
    }

private:
    void deliver(const AiToolSettlement& settlement) {
        const QString& call_id = settlement.call.call_id;
        m_delivering.remove(call_id);
        rememberSettled(call_id);
        const QList<IAiToolSettlementObserver*> observers = m_observers;
        for (IAiToolSettlementObserver* observer : observers) {
            if (m_observers.contains(observer)) {
                observer->toolCallSettled(settlement);
            }
        }
        Q_EMIT settled(settlement);
        if (inFlightCount() == 0) {
            Q_EMIT idle();
        }
    }

    /// Bounded memory of settled ids, so a replayed id is refused (older ids fall out).
    void rememberSettled(const QString& call_id) {
        m_settled_ids.insert(call_id);
        m_settled_order.append(call_id);
        while (m_settled_order.size() > kAiToolRunnerSettledIdsKept) {
            m_settled_ids.remove(m_settled_order.takeFirst());
        }
    }

    QSet<QString> m_running;
    QSet<QString> m_delivering;
    QSet<QString> m_settled_ids;
    QList<QString> m_settled_order;
    QList<IAiToolSettlementObserver*> m_observers;
    qsizetype m_contract_violations{0};
};

}  // namespace sak::ai
