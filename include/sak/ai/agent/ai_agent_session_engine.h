// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_compaction.h"
#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_host_call.h"
#include "sak/ai/agent/ai_model_requester.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/agent/ai_session_tool_runner.h"
#include "sak/ai/agent/ai_steering_queue.h"
#include "sak/ai/agent/ai_turn_error.h"
#include "sak/ai/agent/ai_turn_loop.h"
#include "sak/ai/agent/ai_turn_seams.h"
#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai_chat/ai_agent_session.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <expected>
#include <functional>
#include <memory>

/// @file ai_agent_session_engine.h
/// @brief The product AI chat session: the turn engine behind IAiAgentSession, the seam the
/// chat view (AiChatController) drives (docs/AI_HARNESS_PORT_PLAN.md 4, phase H4).
///
/// What it does with what the page sends:
///   - A message while no turn runs starts one ("started"), with the provider, model, effort and
///     thinking taken once for that turn (D-C20). A message while a turn runs steers it
///     ("steered"); its next request admits it. Steering no request admitted becomes a turn of
///     its own when the turn ends, ahead of anything queued (D4-D6).
///   - Stop ends the running turn from any state and withdraws every queued message with a
///     reason; it is never a modal question (D11). A failed turn says why on its own row and
///     leaves nothing red behind (D7, D9).
///   - A routine approval card is answered through the approval service's Web channel; a
///     high-stakes one only natively (D-C27).
///   - A question card (the model's ask_user, a workflow run's question) is answered, explained or
///     declined through the chat's question registry (H5); each card takes one decision.
/// What it tells the host: credentialRejected() only for an auth failure (a 500, a rate limit or
/// a stalled stream never touches the key's state), actionOffered() for a failure the user can act
/// on (Open AI providers, Raise the cap), and turnFinished() once per turn.
///
/// Every event it emits is first folded into its own AiConversation: an event the reducer refuses
/// is a bug in the engine, so it is logged, counted (refusedEvents()) and never sent to the page.

namespace sak::ai {

struct AiAgentSessionDeps {
    AiModelRequester* model{nullptr};
    IAiRequestComposer* composer{nullptr};
    /// Null: a response with tool calls fails its turn.
    IAiToolStage* tools{nullptr};
    /// Null: every approval decision is refused.
    AiApprovalService* approvals{nullptr};
    /// Null: the vault is never asked about.
    IAiVaultGate* vault{nullptr};
    /// The chat's own tools and question cards (H5): its events are folded and sent as the
    /// session's own. Not owned; it outlives the session. Null: every question answer is refused.
    AiSessionToolRunner* session_tools{nullptr};
    /// H7: the chat's context stage (compaction, the meter, recall); null: none, and compact()
    /// is refused.
    AiCompaction* compaction{nullptr};
    /// The settings a starting turn runs with (ModelSelection::takeForTurn and the access mode),
    /// or why no turn can start now ("No model is chosen.").
    std::function<std::expected<AiTurnSettings, QString>()> take_turn_settings;
    /// Ids for turns, messages and rows; empty: UUIDs.
    std::function<QString()> new_id;
    // ---- H6: naming (harness phase H6) ----
    /// Renames the chat where it is kept and returns the name it took, or why not; empty: the
    /// name is taken as given.
    std::function<std::expected<QString, QString>(const QString& name)> rename;
    /// The title a chat's first message gives it, or none (the chat already has a title of its
    /// own); empty: the first message names nothing. Pure: no I/O and no model call (it is
    /// called inside sendMessage); only the rename it leads to, one event-loop turn later, writes
    /// to the disk. aiFirstMessageTitler (ai_session_naming.h) reads the open session's title from
    /// memory and titles the message by S.A.K.'s rule, nothing more.
    std::function<std::optional<QString>(const QString& first_message)> first_message_title;
    /// H5: whether a workflow may be started from the chat now (IFlowChatRuns::catalog() lists
    /// it); empty: every attached workflow is refused.
    std::function<bool(const QString& flow_id)> flow_listed;
    /// Whether the chat holds every attachment id a message names (its context store), or why
    /// not: a message naming one it does not hold is refused before anything is shown. Empty: a
    /// message with attachments is refused.
    std::function<std::expected<void, QString>(const QStringList& ids)> check_attachments;
};

class AiAgentSession final
    : public QObject
    , public IAiAgentSession {
    Q_OBJECT

public:
    /// Every pointer in @p deps must outlive the session; model, composer and take_turn_settings
    /// are required (a Debug build asserts them; Release has no null-safe path for any of them).
    explicit AiAgentSession(AiAgentSessionDeps deps, QObject* parent = nullptr);
    ~AiAgentSession() override;
    AiAgentSession(const AiAgentSession&) = delete;
    AiAgentSession& operator=(const AiAgentSession&) = delete;
    AiAgentSession(AiAgentSession&&) = delete;
    AiAgentSession& operator=(AiAgentSession&&) = delete;

    void setEventSink(EventSink sink) override;
    [[nodiscard]] std::expected<AiSendAccepted, QString> sendMessage(
        const AiSendRequest& request) override;
    [[nodiscard]] std::expected<void, QString> withdrawQueued(const QString& local_id,
                                                              const QString& turn_id) override;
    void stop() override;
    /// The running turn as the page sees it: read from this session's own conversation, which
    /// every event reaches before the sink does (see the .cpp).
    [[nodiscard]] QString activeTurnId() const override;
    [[nodiscard]] std::expected<void, QString> decideApproval(const QString& approval_id,
                                                              const QString& choice_id,
                                                              const QString& feedback) override;
    [[nodiscard]] std::expected<void, QString> answerQuestion(
        const QString& user_input_id, const QList<AiQuestionAnswer>& answers) override;
    [[nodiscard]] std::expected<void, QString> clarifyQuestion(const QString& user_input_id,
                                                               const QString& text) override;
    [[nodiscard]] std::expected<void, QString> cancelQuestion(
        const QString& user_input_id) override;
    [[nodiscard]] std::expected<void, QString> dismissQuestion(
        const QString& user_input_id) override;
    void setOpenQuestionsSink(std::function<void(const AiOpenQuestionsSnapshot&)> sink) override;
    [[nodiscard]] std::expected<void, QString> compact() override;  // H7

    // ---- H6: restore, naming and the item log (harness phase H6) ----
    /// Brings back a chat from its folder (aiLoadSession), before anything has run in this
    /// session: its conversation, cursor and token totals. A read-only chat refuses every send
    /// with its reason. Refused once a turn has started or anything was shown.
    [[nodiscard]] std::expected<void, QString> restore(AiRestoredSession restored);
    /// Renames the chat: the rename dependency first, then sessionNamed with the name it took.
    [[nodiscard]] std::expected<void, QString> renameSession(const QString& name) override;
    /// Sees every event the conversation folded, before the page does (the item log); empty
    /// stops it. The observer is a pure sink: it never emits and never calls back into this
    /// session (sendMessage, stop, renameSession, restore, ...); a nested command's events would
    /// land between the log write and the page, in an order the two would disagree on. Asserted.
    void setFoldObserver(EventSink observer);
    /// Resumes the calls a restored chat was waiting on (AiRestoredSession::pending_calls): a turn
    /// whose pre-request host round sends them through the tool stage, where they are judged
    /// again under the mode and rules of now, with new rows and cards. Refused while a turn runs
    /// ("Wait for the current turn to finish, then resume."), when nothing waits, or when the
    /// turn's settings are refused (the calls then stay pending). The next send resumes them too,
    /// in its own turn, before its message.
    [[nodiscard]] std::expected<AiSendAccepted, QString> resume() override;
    /// The calls still waiting to be resumed.
    [[nodiscard]] const QVector<OpenAIFunctionCall>& pendingResumeCalls() const noexcept {
        return m_resume_calls;
    }

    /// True while a turn runs.
    [[nodiscard]] bool isRunning() const;
    [[nodiscard]] const AiConversation& conversation() const noexcept { return m_mirror; }
    [[nodiscard]] const AiTurnCursor& cursor() const noexcept { return m_cursor; }
    [[nodiscard]] const AiSteeringQueue& steering() const noexcept { return m_steering; }
    /// An event of the session's tool stage (its rows, their streamed output, its notices), folded
    /// and sent exactly as the session's own are.
    void emitStageEvent(const AiAgentEvent& event) { emitEvent(event); }
    /// Events the session's own reducer refused (a bug in the engine; zero when it is correct).
    [[nodiscard]] qsizetype refusedEvents() const noexcept { return m_refused_events; }

Q_SIGNALS:
    /// The vendor did not accept the credential (an auth failure, and only that).
    void credentialRejected(const QString& vendor_id, const QString& reason);
    /// A failure the user can act on natively.
    void actionOffered(sak::ai::AiSessionAction action);
    void turnFinished(const sak::ai::AiTurnOutcome& outcome);

private:
    void emitEvent(const AiAgentEvent& event);
    [[nodiscard]] QString newId() const;
    void emitUserRow(const AiQueuedMessage& message, const QString& status);
    void startTurn(AiQueuedMessage message, bool was_queued);
    void onTurnFinished(const AiTurnOutcome& outcome);
    void startNextQueued();
    [[nodiscard]] QString sendRefusal(const AiSendRequest& request) const;
    [[nodiscard]] QString attachmentRefusal(const AiSendRequest& request) const;
    void onApprovalRequested(const AiApprovalRequestedEvent& event);
    void onApprovalSettled(const AiApprovalOutcome& outcome);
    /// H6: names a chat from its first message, one event-loop turn later.
    void nameFromFirstMessage(const QString& text);
    /// H6: the pending resume calls as the turn's pre-round, taken (none left pending).
    [[nodiscard]] QVector<AiHostCall> takeResumeRound();
    /// H6: puts the resumed calls a turn handed back unrun at the front of the pending ones.
    void returnResumeCalls(const QVector<AiHostCall>& unrun);
    /// H5: why the request's pre-round cannot run (empty: it can, or it has none). Only an
    /// attached workflow's host note may come with a message, and only exactly the workflow's host
    /// call (aiAttachedWorkflowId) for a workflow deps.flow_listed lists: the page is never trusted
    /// for that.
    [[nodiscard]] QString attachedFlowRefusal(const AiSendRequest& request) const;
    /// A message sent while a turn runs (steered into it) or ends (queued right after it), with
    /// the dismissal notes it carries.
    [[nodiscard]] std::expected<AiSendAccepted, QString> sendBesideATurn(
        AiQueuedMessage message, const AiDismissalClaim& claim);
    /// H5: dismissed question cards carried by a message as host notes, claimed when it is sent,
    /// taken for good when it reaches a request (messageAdmitted), given back when it never will.
    [[nodiscard]] AiDismissalClaim claimDismissals() const;
    void holdDismissals(const QString& user_message_id, const AiDismissalClaim& claim);
    void commitDismissals(const QString& user_message_id);
    void releaseDismissals(const AiDismissalClaim& claim) const;
    void releaseDismissalsOf(const QString& user_message_id);
    /// H5: a late answer to a question card, sent as the user's message on the next event-loop
    /// turn.
    void postLateAnswer(const QString& user_input_id,
                        const QString& text,
                        const QString& display_text);

    AiAgentSessionDeps m_deps;
    EventSink m_sink;
    AiSteeringQueue m_steering;
    AiTurnCursor m_cursor;
    AiTokenTotals m_tokens;
    AiConversation m_mirror;
    std::unique_ptr<AiTurnLoop> m_loop;
    qsizetype m_refused_events{0};
    /// emitEvent calls under way (sendMessage asserts none).
    int m_emit_depth{0};
    // ---- H6 ----
    EventSink m_fold_observer;
    /// True while the fold observer runs (the re-entrancy assert in emitEvent).
    bool m_in_fold_observer{false};
    QString m_read_only_reason;
    bool m_first_message_seen{false};
    QVector<OpenAIFunctionCall> m_resume_calls;
    /// H5: the dismissal notes each message carries until it reaches a request, by message id.
    QHash<QString, AiDismissalClaim> m_dismissal_claims;
    /// H5: each running or finished turn's own message, until the turn ends.
    QHash<QString, QString> m_turn_messages;
};

}  // namespace sak::ai
