// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/approval/ai_native_confirm_presenter.h"
#include "sak/ai/approval/ai_permission_engine.h"

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

/// @file ai_approval_service.h
/// @brief The AI harness's one approval service: every question the harness asks before a tool
/// call goes through it. It never blocks a thread and never runs an event loop: request()
/// returns at once, a card is answered later through decide(), and the answer arrives as the
/// approvalSettled signal.
///
/// decide() judges the call again with the mode and state of that moment, so an answer given
/// after the user switched modes is held to the new mode (an approval for an Assisted card does
/// not run a catastrophic step once the mode is Unattended, nor anything once it is Chat). Only a
/// choice the card offered approves; any other refuses. cancel() and cancelAll() settle every
/// pending approval exactly once.
///
/// High-stakes questions are native-only (D-C27): a catastrophic step's confirmation, a call that
/// leads to a UAC prompt, starting Unattended and the restore-point question go to the host's
/// @ref IAiNativeConfirmPresenter, and only an answer through AiApprovalChannel::Native settles
/// them; a web-channel decide() for one is refused and logged, and the question stays open. With
/// no presenter set, a high-stakes question is refused. Routine Assisted cards may be answered
/// from the web chat: each decision names one pending approval's host-issued id and is accepted
/// once, while it is pending; an unknown, settled or reused id is refused and logged.
///
/// Seams kept narrow on purpose:
///   - The mode and the session facts come from one @ref ContextProvider, read at request() and
///     again at decide(). Unattended's session object (L4c's UnattendedSession, D-C6) plugs in
///     there: its confirmation becomes @ref AiApprovalContext::unattended_confirmed. Its verdicts
///     are the engine's, so absorbing it changes no behaviour.
///   - Persisting pending approvals (through AiHumanGateStore, H6) needs only
///     pendingRequests() and a fresh request() on resume, which is judged again.

namespace sak::ai {

/// The mode and the session facts the service judges by.
struct AiApprovalContext {
    AiAccessMode mode{AiAccessMode::Invalid};
    /// Unattended's one up-front confirmation was accepted this session (D-C6).
    bool unattended_confirmed{false};
    bool lease_manager_available{false};
};

/// One tool call that may need a card.
struct AiApprovalRequest {
    /// The transcript row the card belongs to.
    QString item_id;
    QString raw_args;
    std::optional<QString> turn_id;
    AiApprovalSubject subject;
    AiPermissionQuery query;
};

/// What request() decided: a pending card (its id) or a verdict to act on now.
struct AiApprovalTicket {
    /// The pending approval's id when the verdict is ask; empty otherwise.
    QString approval_id;
    AiPermissionJudgement judgement;
};

/// How one pending approval ended.
struct AiApprovalOutcome {
    QString approval_id;
    QString item_id;
    bool approved{false};
    /// Settled by cancel() or cancelAll(), not by an answer.
    bool cancelled{false};
    /// What the approval was for: a tool call or one of the session questions.
    AiNativeConfirmKind kind{AiNativeConfirmKind::ToolCall};
    /// An approved catastrophic step: the caller records the human confirmation the policy needs.
    bool human_confirmed{false};
    QString choice_id;
    QString feedback;
    /// Why a refusal refused (the tool error the model gets); empty when approved.
    QString reason;
    /// The transcript event for this settlement.
    AiApprovalResolvedEvent resolved;
};

enum class AiApprovalError : std::uint8_t {
    UnknownApproval,
    ChoiceNotOffered,
    AlreadySettled,
    NativeAnswerRequired,
};

/// Where a decision came from: the web chat card, or the host's native dialog.
enum class AiApprovalChannel : std::uint8_t {
    Web,
    Native,
};

/// The fixed text of each service error; every error has its own.
[[nodiscard]] QString aiApprovalErrorText(AiApprovalError error);

class AiApprovalService : public QObject {
    Q_OBJECT

public:
    using ContextProvider = std::function<AiApprovalContext()>;
    using IdGenerator = std::function<QString()>;

    explicit AiApprovalService(ContextProvider context, QObject* parent = nullptr);
    ~AiApprovalService() override;
    AiApprovalService(const AiApprovalService&) = delete;
    AiApprovalService& operator=(const AiApprovalService&) = delete;
    AiApprovalService(AiApprovalService&&) = delete;
    AiApprovalService& operator=(AiApprovalService&&) = delete;

    /// Replaces the approval-id source (tests use a fixed sequence); the default is a UUID.
    void setIdGenerator(IdGenerator generator);
    /// The host's native dialog for high-stakes questions; not owned, and must outlive the
    /// service or be reset to nullptr first. Without one, every high-stakes question is refused.
    void setNativePresenter(IAiNativeConfirmPresenter* presenter);

    /// Judges @p request. An ask registers a pending approval, emits approvalRequested with the
    /// offered choices, and returns its id; an allow or a deny returns the verdict with no id and
    /// no signal. More than @ref kAiMaxPendingApprovals open at once is refused.
    AiApprovalTicket request(const AiApprovalRequest& request);

    /// Asks one of the session's up-front questions (@p kind UnattendedStart or RestorePoint)
    /// through the native presenter; @p text is the question. Always high-stakes: only a native
    /// answer settles it. Refused (no id) without a presenter or for any other kind.
    AiApprovalTicket requestSessionConfirmation(AiNativeConfirmKind kind, const QString& text);

    /// Answers a pending approval: judges a tool call again, then settles it. Approved only when
    /// @p choice_id was offered, is an allow choice, and the fresh verdict is not deny. Refused
    /// and logged without any change: an unknown id (UnknownApproval), an id already settled
    /// (AlreadySettled), a web-channel answer to a high-stakes question (NativeAnswerRequired).
    /// A choice the card did not offer settles the approval as refused (ChoiceNotOffered).
    std::expected<AiApprovalOutcome, AiApprovalError> decide(
        const QString& approval_id,
        const QString& choice_id,
        const QString& feedback,
        AiApprovalChannel channel = AiApprovalChannel::Web);

    /// Settles one pending approval as cancelled. False when no approval has that id.
    bool cancel(const QString& approval_id, const QString& reason);
    /// Settles every pending approval as cancelled, each exactly once. Returns how many.
    qsizetype cancelAll(const QString& reason);

    [[nodiscard]] qsizetype pendingCount() const { return m_pending.size(); }
    /// The open cards in request order (the seam H6 persists them through).
    [[nodiscard]] QList<AiApprovalRequestedEvent> pendingRequests() const;
    /// The read-class session rules the user chose so far.
    [[nodiscard]] const QSet<QString>& readSessionRules() const { return m_read_session_rules; }

Q_SIGNALS:
    void approvalRequested(const sak::ai::AiApprovalRequestedEvent& event);
    void approvalSettled(const sak::ai::AiApprovalOutcome& outcome);

private:
    struct Pending {
        AiApprovalRequest request;
        AiApprovalRequestedEvent event;
        AiPermissionJudgement judgement;
        AiNativeConfirmKind kind{AiNativeConfirmKind::ToolCall};
    };

    [[nodiscard]] AiPermissionJudgement judgeNow(const AiPermissionQuery& query) const;
    /// Removes the pending approval with @p approval_id and returns it; nullopt when none.
    std::optional<Pending> take(const QString& approval_id);
    /// Why a decide() for @p approval_id on @p channel must be refused before anything changes.
    [[nodiscard]] std::optional<AiApprovalError> decisionRefusal(const QString& approval_id,
                                                                 AiApprovalChannel channel) const;
    /// Registers a pending question and shows it: the chat card for a tool call, and the native
    /// dialog for a high-stakes one.
    void open(Pending pending);
    /// Records a settled id, so a replay of it is refused as AlreadySettled; bounded.
    void rememberSettled(const QString& approval_id);
    /// Closes the native dialog of a high-stakes question settled without its answer.
    void withdrawNative(const Pending& pending);
    void rememberSessionRule(const Pending& pending,
                             const AiPermissionJudgement& fresh,
                             const QString& choice_id);
    AiApprovalOutcome answer(const Pending& pending,
                             const QString& choice_id,
                             const QString& feedback);
    static AiApprovalOutcome cancelled(const Pending& pending, const QString& reason);

    ContextProvider m_context;
    IdGenerator m_new_id;
    QList<Pending> m_pending;
    QSet<QString> m_read_session_rules;
    IAiNativeConfirmPresenter* m_presenter{nullptr};
    QSet<QString> m_settled_ids;
    QList<QString> m_settled_order;
};

}  // namespace sak::ai
