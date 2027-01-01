// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_agent_session_engine.h"

#include "sak/ai/agent/ai_attached_workflow.h"
#include "sak/logger.h"

#include <QScopeGuard>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kDispositionStarted{"started"};
constexpr QLatin1StringView kDispositionSteered{"steered"};
constexpr QLatin1StringView kDispositionQueued{"queued"};
constexpr QLatin1StringView kDispositionResumed{"resumed"};
constexpr QLatin1StringView kResumeWaitsForCompaction{
    "Wait for the chat to finish compacting, then resume."};
constexpr QLatin1StringView kCompactWaitsForResume{
    "Resume the waiting tool calls first, then compact the chat."};

/// Why a queued message never ran (turnWithdrawn.reason).
constexpr QLatin1StringView kDroppedByStop{"Stopped before it started."};
constexpr QLatin1StringView kWithdrawnByUser{"Taken back before it was sent."};

QString noQuestionRefusal() {
    return QStringLiteral("This chat has no open question with that id.");
}

/// A question registry decision as the page is told it: nothing, or the refusal's sentence.
std::expected<void, QString> questionDecision(
    const std::expected<void, AiQuestionRefusal>& decided) {
    if (!decided) {
        return std::unexpected(decided.error().message);
    }
    return {};
}

}  // namespace

AiAgentSession::AiAgentSession(AiAgentSessionDeps deps, QObject* parent)
    : QObject(parent), m_deps(std::move(deps)) {
    Q_ASSERT(m_deps.take_turn_settings);
    m_loop = std::make_unique<AiTurnLoop>(AiTurnLoopDeps{
        .model = m_deps.model,
        .composer = m_deps.composer,
        .tools = m_deps.tools,
        .vault = m_deps.vault,
        .steering = &m_steering,
        .cursor = &m_cursor,
        .context = m_deps.compaction,  // H7
        .tokens = &m_tokens,
        .take_turn_settings = m_deps.take_turn_settings,
        .new_id = [this] { return newId(); },
        .emit_event = [this](const AiAgentEvent& event) { emitEvent(event); },
    });
    connect(m_loop.get(), &AiTurnLoop::finished, this, &AiAgentSession::onTurnFinished);
    if (m_deps.session_tools != nullptr) {
        m_deps.session_tools->setEventSink([this](const AiAgentEvent& event) { emitEvent(event); });
        m_deps.session_tools->questions().setLateAnswerRoute(
            [this](const QString& user_input_id, const QString& text, const QString& display_text) {
                postLateAnswer(user_input_id, text, display_text);
            });
    }
    if (m_deps.compaction != nullptr) {
        // H7: the stage writes the chain and the totals a compaction changes, and reports
        // through the session (its events are folded like the session's own).
        m_deps.compaction->bindSession(AiCompactionSession{
            .cursor = &m_cursor,
            .tokens = &m_tokens,
            .emit_event = [this](const AiAgentEvent& event) { emitEvent(event); },
        });
    }
    if (m_deps.approvals != nullptr) {
        connect(m_deps.approvals,
                &AiApprovalService::approvalRequested,
                this,
                &AiAgentSession::onApprovalRequested);
        connect(m_deps.approvals,
                &AiApprovalService::approvalSettled,
                this,
                &AiAgentSession::onApprovalSettled);
    }
}

AiAgentSession::~AiAgentSession() {
    m_sink = {};  // the host is going away: nothing more is reported
    m_fold_observer = {};
    if (m_deps.session_tools != nullptr) {
        m_deps.session_tools->setEventSink({});
        m_deps.session_tools->questions().setLateAnswerRoute({});
        m_deps.session_tools->questions().setSnapshotSink({});
    }
    m_loop.reset();
}

void AiAgentSession::setEventSink(EventSink sink) {
    m_sink = std::move(sink);
}

QString AiAgentSession::newId() const {
    return m_deps.new_id ? m_deps.new_id() : QUuid::createUuid().toString(QUuid::WithoutBraces);
}

bool AiAgentSession::isRunning() const {
    return m_loop->isRunning();
}

QString AiAgentSession::activeTurnId() const {
    // The conversation, not the loop: emitEvent folds each event into it before the sink sees the
    // event, so this names the turn from the turnStarted the page gets until the turnCompleted the
    // page gets, and no longer. The loop's isRunning() is false while it finalizes, and finalize
    // still emits the turn's last items (an open reply closed by a Stop) before turnCompleted.
    return m_mirror.runningTurnId().value_or(QString());
}

void AiAgentSession::emitEvent(const AiAgentEvent& event) {
    Q_ASSERT(!m_in_fold_observer);  // H6: the fold observer never re-enters the session
    ++m_emit_depth;
    const auto depth_guard = qScopeGuard([this] { --m_emit_depth; });
    if (const auto applied = m_mirror.apply(event); !applied) {
        ++m_refused_events;
        sak::logError("AI chat session refused its own {} event: {}",
                      aiAgentEventType(event).toStdString(),
                      applied.error().message.toStdString());
        return;
    }
    if (m_fold_observer || m_deps.compaction != nullptr) {
        // H6: kept before the page shows it. Called through a copy, so an observer that clears
        // or replaces itself mid-call is not destroyed while it runs. H7: the context stage sees
        // the event too (the todo list), under the same guard: neither emits nor calls back.
        const EventSink observer = m_fold_observer;
        m_in_fold_observer = true;
        if (observer) {
            observer(event);
        }
        if (m_deps.compaction != nullptr) {
            m_deps.compaction->observe(event);
        }
        m_in_fold_observer = false;
    }
    if (m_sink) {
        // Through a copy: a sink that replaces or clears itself while it runs must not destroy
        // the function being called.
        const EventSink sink = m_sink;
        sink(event);
    }
    // H5, last: the page has the messageAdmitted before anything its notes being taken produces.
    if (const auto* admitted = std::get_if<AiMessageAdmittedEvent>(&event)) {
        commitDismissals(admitted->user_message_id);
    }
}

void AiAgentSession::emitUserRow(const AiQueuedMessage& message, const QString& status) {
    AiTranscriptItem row;
    row.item_id = message.user_message_id;
    row.kind = QString(kAiItemKindUserMessage);
    row.status = status;
    row.turn_id = message.turn_id;
    row.text = message.text;
    if (!message.display_text.isEmpty()) {
        row.display_text = message.display_text;
    }
    if (m_mirror.item(row.item_id).has_value()) {
        emitEvent(AiItemUpdatedEvent{.item = std::move(row)});
        return;
    }
    emitEvent(AiItemStartedEvent{.item = std::move(row)});
}

// ======================================================================
// What the page sends
// ======================================================================

/// Why @p request cannot be taken at all, or empty.
QString AiAgentSession::sendRefusal(const AiSendRequest& request) const {
    if (!m_read_only_reason.isEmpty()) {
        return m_read_only_reason;  // H6: an old chat is read-only
    }
    if (request.text.trimmed().isEmpty()) {
        return QStringLiteral("Type a message first.");
    }
    // Host calls run before a turn's first request: such a message never steers.
    // H7: nor while a compaction runs (it would wait without its host calls).
    const bool compacting = m_deps.compaction != nullptr && m_deps.compaction->isRunning();
    if (!request.pre_round.isEmpty() &&
        (m_loop->isRunning() || m_loop->state() == AiTurnState::Finalizing || compacting)) {
        return QStringLiteral("This can be sent only when the assistant is not working.");
    }
    return attachmentRefusal(request);
}

/// Why the attachments @p request names cannot go with it (the chat's context store does not hold
/// one, or the chat takes none), or empty.
QString AiAgentSession::attachmentRefusal(const AiSendRequest& request) const {
    if (request.attachment_ids.isEmpty()) {
        return {};
    }
    if (!m_deps.check_attachments) {
        return QStringLiteral("This chat takes no attachments.");
    }
    if (const auto attached = m_deps.check_attachments(request.attachment_ids); !attached) {
        return attached.error();
    }
    return {};
}

std::expected<AiSendAccepted, QString> AiAgentSession::sendMessage(const AiSendRequest& request) {
    // Never from inside an event's delivery: a send there would fold its own events before
    // the page saw the event that caused it.
    Q_ASSERT(m_emit_depth == 0);
    if (const QString refusal = sendRefusal(request); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    if (const auto refused = attachedFlowRefusal(request); !refused.isEmpty()) {
        return std::unexpected(refused);
    }
    AiQueuedMessage message{
        .local_id = request.local_id,
        .user_message_id = newId(),
        .turn_id = QString(),
        .text = request.text,
        .host_notes = {},
        .display_text = request.display_text,
        .attachment_ids = request.attachment_ids,
    };
    // H5: the question cards the user dismissed travel with this message as host notes (framed by
    // the composer, never in the user's words); taken for good only once it reaches a request.
    const AiDismissalClaim claim = claimDismissals();
    message.host_notes = claim.notes;
    // H7: a message sent while the conversation is being compacted waits for its own turn, right
    // after, like one sent from inside the end of a turn.
    const bool compacting = m_deps.compaction != nullptr && m_deps.compaction->isRunning();
    if (m_loop->isRunning() || m_loop->state() == AiTurnState::Finalizing || compacting) {
        return sendBesideATurn(std::move(message), claim);
    }
    // A send that cannot start a turn now is refused before anything is shown or recorded.
    if (const auto ready = m_deps.take_turn_settings(); !ready) {
        releaseDismissals(claim);
        return std::unexpected(ready.error());
    }
    message.turn_id = newId();
    AiSendAccepted accepted{
        .turn_id = message.turn_id,
        .user_message_id = message.user_message_id,
        .disposition = QString(kDispositionStarted),
    };
    // H6: calls a reopened chat was waiting on go first in this turn's pre-request round, then
    // the host calls the message brings (an attached workflow).
    QVector<AiHostCall> round = takeResumeRound();
    round += request.pre_round;
    holdDismissals(message.user_message_id, claim);
    m_turn_messages.insert(message.turn_id, message.user_message_id);
    m_loop->start(AiTurnStart{
        .turn_id = message.turn_id,
        .message = message,
        .was_queued = false,
        .pre_round = round,
    });
    emitUserRow(message, QString(kAiItemStatusCompleted));
    nameFromFirstMessage(message.text);  // H6
    return accepted;
}

/// A message sent while a turn runs (a steer of it) or ends (queued for its own turn, right after).
std::expected<AiSendAccepted, QString> AiAgentSession::sendBesideATurn(
    AiQueuedMessage message, const AiDismissalClaim& claim) {
    const bool steer = m_loop->isRunning();
    message.turn_id = steer ? m_loop->turnId() : newId();
    const std::expected<void, QString> taken = steer ? m_steering.steer(message)
                                                     : m_steering.enqueue(message);
    if (!taken) {
        releaseDismissals(claim);
        return std::unexpected(taken.error());
    }
    holdDismissals(message.user_message_id, claim);
    emitUserRow(message, QString(kAiItemStatusCompleted));
    return AiSendAccepted{
        .turn_id = message.turn_id,
        .user_message_id = message.user_message_id,
        .disposition = QString(steer ? kDispositionSteered : kDispositionQueued),
    };
}

std::expected<void, QString> AiAgentSession::withdrawQueued(const QString& local_id,
                                                            const QString& turn_id) {
    const std::optional<AiWithdrawn> withdrawn = m_steering.withdraw(local_id, turn_id);
    if (!withdrawn.has_value()) {
        return std::unexpected(
            QStringLiteral("That message already reached the model, so it cannot be taken back."));
    }
    releaseDismissalsOf(withdrawn->message.user_message_id);
    if (withdrawn->kind == AiWithdrawnKind::QueuedTurn) {
        emitEvent(AiTurnWithdrawnEvent{
            .turn_id = withdrawn->message.turn_id,
            .reason = QString(kWithdrawnByUser),
        });
    }
    emitUserRow(withdrawn->message, QString(kAiItemStatusCancelled));
    return {};
}

void AiAgentSession::stop() {
    for (const AiQueuedMessage& dropped : m_steering.dropQueuedTurns()) {
        releaseDismissalsOf(dropped.user_message_id);
        emitEvent(
            AiTurnWithdrawnEvent{.turn_id = dropped.turn_id, .reason = QString(kDroppedByStop)});
        emitUserRow(dropped, QString(kAiItemStatusCancelled));
    }
    // H7: the user's compaction ends and the chat is as it was. A turn's own compaction is the
    // loop's to stop: stopping it here first would end the turn early, start a promoted steer as
    // its own turn, and then cancel that turn with the loop's stop.
    if (m_deps.compaction != nullptr && !m_loop->isRunning()) {
        m_deps.compaction->stop();
    }
    m_loop->stop();
}

std::expected<void, QString> AiAgentSession::decideApproval(const QString& approval_id,
                                                            const QString& choice_id,
                                                            const QString& feedback) {
    if (m_deps.approvals == nullptr) {
        return std::unexpected(QStringLiteral("No approval is waiting in this chat."));
    }
    const auto decided =
        m_deps.approvals->decide(approval_id, choice_id, feedback, AiApprovalChannel::Web);
    if (!decided) {
        return std::unexpected(aiApprovalErrorText(decided.error()));
    }
    return {};
}

std::expected<void, QString> AiAgentSession::answerQuestion(
    const QString& user_input_id, const QList<AiQuestionAnswer>& answers) {
    if (m_deps.session_tools == nullptr) {
        return std::unexpected(noQuestionRefusal());
    }
    return questionDecision(m_deps.session_tools->questions().answer(user_input_id, answers));
}

std::expected<void, QString> AiAgentSession::clarifyQuestion(const QString& user_input_id,
                                                             const QString& text) {
    if (m_deps.session_tools == nullptr) {
        return std::unexpected(noQuestionRefusal());
    }
    return questionDecision(m_deps.session_tools->questions().clarify(user_input_id, text));
}

std::expected<void, QString> AiAgentSession::cancelQuestion(const QString& user_input_id) {
    if (m_deps.session_tools == nullptr) {
        return std::unexpected(noQuestionRefusal());
    }
    return questionDecision(m_deps.session_tools->questions().decline(user_input_id));
}

std::expected<void, QString> AiAgentSession::dismissQuestion(const QString& user_input_id) {
    if (m_deps.session_tools == nullptr) {
        return std::unexpected(noQuestionRefusal());
    }
    return questionDecision(m_deps.session_tools->questions().dismiss(user_input_id));
}

void AiAgentSession::setOpenQuestionsSink(
    std::function<void(const AiOpenQuestionsSnapshot&)> sink) {
    if (m_deps.session_tools != nullptr) {
        m_deps.session_tools->questions().setSnapshotSink(std::move(sink));
    }
}

QString AiAgentSession::attachedFlowRefusal(const AiSendRequest& request) const {
    // The page is never trusted for this. The only host call a message may carry is an attached
    // workflow's host note (a resumed call comes from the session's own pending list, a dismissed
    // card rides in the message's host notes); and it is exactly run_workflow's own call for a
    // workflow the chat lists (ai_attached_workflow.h).
    for (const AiHostCall& host : request.pre_round) {
        if (host.lead_in != AiHostCallLeadIn::AttachedWorkflow ||
            host.delivery != AiHostCallDelivery::HostNote) {
            return QStringLiteral("That cannot be sent with a message.");
        }
        const std::optional<QString> flow_id = aiAttachedWorkflowId(host.call);
        if (!flow_id.has_value() || !m_deps.flow_listed || !m_deps.flow_listed(*flow_id)) {
            return QStringLiteral("That workflow cannot be started from the chat now.");
        }
    }
    return {};
}

AiDismissalClaim AiAgentSession::claimDismissals() const {
    return m_deps.session_tools != nullptr ? m_deps.session_tools->questions().claimDismissals()
                                           : AiDismissalClaim{};
}

void AiAgentSession::holdDismissals(const QString& user_message_id, const AiDismissalClaim& claim) {
    if (!claim.isEmpty()) {
        m_dismissal_claims.insert(user_message_id, claim);
    }
}

void AiAgentSession::commitDismissals(const QString& user_message_id) {
    const AiDismissalClaim claim = m_dismissal_claims.take(user_message_id);
    if (!claim.isEmpty() && m_deps.session_tools != nullptr) {
        m_deps.session_tools->questions().commitDismissals(claim);
    }
}

void AiAgentSession::releaseDismissals(const AiDismissalClaim& claim) const {
    if (!claim.isEmpty() && m_deps.session_tools != nullptr) {
        m_deps.session_tools->questions().releaseDismissals(claim);
    }
}

void AiAgentSession::releaseDismissalsOf(const QString& user_message_id) {
    releaseDismissals(m_dismissal_claims.take(user_message_id));
}

void AiAgentSession::postLateAnswer(const QString& user_input_id,
                                    const QString& text,
                                    const QString& display_text) {
    // Posted, never inline: the registry may be called from inside a turn's end or an event fold,
    // and a send from there would jump the queue or re-enter the loop.
    QTimer::singleShot(0, this, [this, user_input_id, text, display_text] {
        const bool taken = sendMessage(AiSendRequest{
                                           .local_id = newId(),
                                           .text = text,
                                           .pre_round = {},
                                           .display_text = display_text,
                                           .attachment_ids = {},
                                       })
                               .has_value();
        if (m_deps.session_tools == nullptr) {
            return;
        }
        m_deps.session_tools->questions().lateAnswerDelivered(user_input_id, taken);
        if (!taken) {
            emitEvent(AiBackendNoticeEvent{
                .level = QString(kAiNoticeLevelWarning),
                .text = QStringLiteral(
                    "The answer to an earlier question could not be sent now; answer it again."),
            });
        }
    });
}

// H7: the user's compaction (/compact, the meter), with the settings a turn would take now.
std::expected<void, QString> AiAgentSession::compact() {
    if (m_deps.compaction == nullptr) {
        return std::unexpected(QStringLiteral("This chat cannot be compacted."));
    }
    if (m_loop->isRunning() || m_loop->state() == AiTurnState::Finalizing) {
        return std::unexpected(QStringLiteral("Wait for the reply to finish, then compact."));
    }
    // H6: calls still waiting for Resume are the end of the history; a summary built now would
    // bury the question they wait on.
    if (!m_resume_calls.isEmpty()) {
        return std::unexpected(QString(kCompactWaitsForResume));
    }
    const std::expected<AiTurnSettings, QString> settings = m_deps.take_turn_settings();
    if (!settings) {
        return std::unexpected(settings.error());
    }
    return m_deps.compaction->compact(*settings,
                                      [this](AiContextVerdict /*verdict*/) { startNextQueued(); });
}

// ======================================================================
// Turns
// ======================================================================

void AiAgentSession::startTurn(AiQueuedMessage message, bool was_queued) {
    const QString turn_id = message.turn_id;
    m_turn_messages.insert(turn_id, message.user_message_id);
    m_loop->start(AiTurnStart{
        .turn_id = turn_id,
        .message = std::move(message),
        .was_queued = was_queued,
        .pre_round = {},
    });
}

void AiAgentSession::onTurnFinished(const AiTurnOutcome& outcome) {
    if (outcome.error_kind.has_value()) {
        const AiTurnErrorKind kind = *outcome.error_kind;
        // Only an auth failure says anything about the key; a 500 or a rate limit never does.
        if (aiTurnErrorTouchesKeyState(kind)) {
            Q_EMIT credentialRejected(outcome.settings.selection.vendor_id, outcome.reason);
        }
        if (const auto action = aiTurnErrorAction(kind); action.has_value()) {
            Q_EMIT actionOffered(*action);
        }
    }
    // H6: resume calls the turn handed back unrun (its settings were refused, or Stop came
    // before its pre-round started) wait again, first, as they were.
    returnResumeCalls(outcome.unrun_pre_round);
    // H5: a turn that ended before its own message reached a request gives its notes back.
    if (const QString own = m_turn_messages.take(outcome.turn_id);
        !own.isEmpty() && !m_mirror.isMessageAdmitted(own)) {
        releaseDismissalsOf(own);
    }
    if (m_deps.session_tools != nullptr) {
        // The oldest open question card is brought back to mind, unless an approval waits (H5).
        (void)m_deps.session_tools->questions().endTurn(!m_mirror.pendingApprovals().isEmpty());
    }
    Q_EMIT turnFinished(outcome);
    startNextQueued();
}

void AiAgentSession::startNextQueued() {
    if (m_loop->isRunning() ||
        (m_deps.compaction != nullptr && m_deps.compaction->isRunning())) {  // H7
        return;
    }
    std::optional<AiQueuedMessage> next = m_steering.takeNextTurn();
    if (!next.has_value()) {
        return;
    }
    startTurn(std::move(*next), true);
}

void AiAgentSession::onApprovalRequested(const AiApprovalRequestedEvent& event) {
    emitEvent(event);
}

void AiAgentSession::onApprovalSettled(const AiApprovalOutcome& outcome) {
    emitEvent(outcome.resolved);
}

// ======================================================================
// H6: restore, naming and the item log (harness phase H6)
// ======================================================================

std::expected<void, QString> AiAgentSession::restore(AiRestoredSession restored) {
    if (m_loop->state() != AiTurnState::Idle || !m_mirror.items().isEmpty() ||
        m_first_message_seen) {
        return std::unexpected(
            QStringLiteral("This chat already started, so another one cannot be opened into it."));
    }
    m_mirror = std::move(restored.conversation);
    m_cursor = std::move(restored.cursor);
    m_tokens = restored.tokens;
    m_read_only_reason = std::move(restored.read_only_reason);
    m_resume_calls = std::move(restored.pending_calls);
    // A chat brought back with messages in it has had its first message.
    m_first_message_seen = std::ranges::any_of(m_mirror.items(), [](const AiTranscriptItem& item) {
        return item.kind == kAiItemKindUserMessage;
    });
    return {};
}

std::expected<void, QString> AiAgentSession::renameSession(const QString& name) {
    if (!m_read_only_reason.isEmpty()) {
        return std::unexpected(m_read_only_reason);
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return std::unexpected(QStringLiteral("Give the chat a name first."));
    }
    QString taken = trimmed;
    if (m_deps.rename) {
        auto renamed = m_deps.rename(trimmed);
        if (!renamed) {
            return std::unexpected(renamed.error());
        }
        taken = *renamed;
    }
    emitEvent(AiSessionNamedEvent{.name = taken});
    return {};
}

void AiAgentSession::setFoldObserver(EventSink observer) {
    m_fold_observer = std::move(observer);
}

std::expected<AiSendAccepted, QString> AiAgentSession::resume() {
    if (!m_read_only_reason.isEmpty()) {
        return std::unexpected(m_read_only_reason);
    }
    if (m_loop->isRunning() || m_loop->state() == AiTurnState::Finalizing) {
        // A pre-round never steers a running turn (H4's rule); the reference has no resume.
        return std::unexpected(QStringLiteral("Wait for the current turn to finish, then resume."));
    }
    // H7's compaction uses the same requester: a resumed turn never runs beside it. The calls
    // stay pending for a Resume after it.
    if (m_deps.compaction != nullptr && m_deps.compaction->isRunning()) {
        return std::unexpected(QString(kResumeWaitsForCompaction));
    }
    if (m_resume_calls.isEmpty()) {
        return std::unexpected(QStringLiteral("Nothing in this chat is waiting to resume."));
    }
    // A resume that cannot start a turn now leaves the calls pending, untouched.
    if (const auto ready = m_deps.take_turn_settings(); !ready) {
        return std::unexpected(ready.error());
    }
    const QString turn_id = newId();
    m_loop->start(AiTurnStart{
        .turn_id = turn_id,
        .message = AiQueuedMessage(),
        .was_queued = false,
        .pre_round = takeResumeRound(),
    });
    return AiSendAccepted{
        .turn_id = turn_id,
        .user_message_id = std::nullopt,
        .disposition = QString(kDispositionResumed),
    };
}

void AiAgentSession::returnResumeCalls(const QVector<AiHostCall>& unrun) {
    QVector<OpenAIFunctionCall> returned;
    for (const AiHostCall& host_call : unrun) {
        // Only the session's own resume calls (a FunctionOutput with no lead-in) wait again.
        if (host_call.delivery == AiHostCallDelivery::FunctionOutput &&
            host_call.lead_in == AiHostCallLeadIn::None) {
            returned.append(host_call.call);
        }
    }
    m_resume_calls = returned + m_resume_calls;
}

QVector<AiHostCall> AiAgentSession::takeResumeRound() {
    QVector<AiHostCall> round;
    round.reserve(m_resume_calls.size());
    for (const OpenAIFunctionCall& call : std::exchange(m_resume_calls, {})) {
        round.append(AiHostCall{.call = call, .delivery = AiHostCallDelivery::FunctionOutput});
    }
    return round;
}

void AiAgentSession::nameFromFirstMessage(const QString& text) {
    if (m_first_message_seen) {
        return;
    }
    m_first_message_seen = true;
    if (!m_deps.first_message_title) {
        return;
    }
    const std::optional<QString> title = m_deps.first_message_title(text);
    if (!title.has_value() || title->trimmed().isEmpty()) {
        return;
    }
    // One event-loop turn later, so the page sees the message before the chat's new name.
    QTimer::singleShot(0, this, [this, name = *title] {
        if (auto renamed = renameSession(name); !renamed) {
            sak::logWarning("AI chat could not take its first message's title: {}",
                            renamed.error().toStdString());
        }
    });
}

}  // namespace sak::ai
