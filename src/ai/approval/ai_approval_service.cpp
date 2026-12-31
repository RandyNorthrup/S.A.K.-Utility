// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/approval/ai_approval_service.h"

#include "sak/ai/ai_harness_constants.h"
#include "sak/logger.h"

#include <QUuid>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kResolvedByUser{"user"};
constexpr QLatin1StringView kResolvedByCancel{"cancelled"};
constexpr QLatin1StringView kRejectedByUser{"rejected by the user"};
constexpr QLatin1StringView kCancelledDefault{"canceled before it was answered"};
constexpr QLatin1StringView kTooManyPending{
    "Too many approvals are waiting for an answer; answer or stop the open ones first"};
constexpr QLatin1StringView kNoNativePresenter{
    "This step needs a native confirmation and none is available, so it was refused"};
constexpr QLatin1StringView kNotASessionQuestion{
    "A session confirmation is the Unattended start or the restore point, nothing else"};
constexpr QLatin1StringView kConfirmLabel{"Confirm"};
constexpr QLatin1StringView kCancelLabel{"Cancel"};

/// A refusal decided before anything is registered.
AiApprovalTicket refusedTicket(QLatin1StringView reason) {
    return AiApprovalTicket{
        .approval_id = QString(),
        .judgement =
            AiPermissionJudgement{
                .verdict = AiPermissionVerdict::Deny,
                .settled_by = AiPermissionSettledBy::Mode,
                .choices = {},
                .reason = QString(reason),
                .notice = {},
            },
    };
}

/// The two answers a session question has: confirm, or cancel.
QList<AiApprovalChoice> sessionChoices() {
    return {
        AiApprovalChoice{
            .choice_id = QString(kAiApprovalChoiceAllowOnce),
            .label = QString(kConfirmLabel),
            .decision = QString(kAiApprovalDecisionApproved),
            .scope = QString(kAiApprovalScopeOnce),
            .accepts_feedback = {},
            .rule_preview = {},
        },
        AiApprovalChoice{
            .choice_id = QString(kAiApprovalChoiceAbort),
            .label = QString(kCancelLabel),
            .decision = QString(kAiApprovalDecisionAbort),
            .scope = QString(kAiApprovalScopeOnce),
            .accepts_feedback = {},
            .rule_preview = {},
        },
    };
}

QLatin1StringView channelName(AiApprovalChannel channel) {
    return channel == AiApprovalChannel::Native ? QLatin1StringView("native")
                                                : QLatin1StringView("web");
}

bool offers(const QList<AiApprovalChoice>& choices, const QString& choice_id) {
    return std::ranges::any_of(choices, [&choice_id](const AiApprovalChoice& choice) {
        return choice.choice_id == choice_id;
    });
}

bool isAllowChoice(const QString& choice_id) {
    return choice_id == kAiApprovalChoiceAllowOnce || choice_id == kAiApprovalChoiceAllowSession;
}

AiApprovalRequestedEvent requestedEvent(const QString& approval_id,
                                        const AiApprovalRequest& request,
                                        const AiPermissionJudgement& judgement) {
    AiApprovalRequestedEvent event;
    event.approval_id = approval_id;
    event.item_id = request.item_id;
    event.tool_name = request.query.tool_name;
    event.raw_args = request.raw_args;
    event.requirement_id = AiRequirementRef{.approval_id = approval_id, .source_index = 0};
    event.subject = request.subject;
    event.available_choices = judgement.choices;
    // A catastrophic step must be confirmed whatever else holds, as the reference marks a call a
    // hook escalated; S.A.K. has no protected-file writes.
    event.is_judge_escalated = judgement.catastrophic;
    event.is_protected_write = false;
    if (!judgement.reason.isEmpty()) {
        event.note = judgement.reason;
    }
    event.turn_id = request.turn_id;
    return event;
}

/// Why an answered approval refused: the card did not offer the choice, the fresh verdict denies,
/// or the user rejected it. Empty when it was approved.
QString refusalReason(bool offered,
                      const AiPermissionJudgement& fresh,
                      bool approved,
                      const QString& feedback) {
    if (!offered) {
        return aiApprovalErrorText(AiApprovalError::ChoiceNotOffered);
    }
    if (fresh.verdict == AiPermissionVerdict::Deny) {
        return fresh.reason;
    }
    if (approved) {
        return {};
    }
    return feedback.isEmpty() ? QString(kRejectedByUser) : feedback;
}

AiApprovalResolvedEvent resolvedByUser(const AiApprovalOutcome& outcome) {
    return AiApprovalResolvedEvent{
        .approval_id = outcome.approval_id,
        .item_id = outcome.item_id,
        .decision = QString(outcome.approved ? kAiApprovalDecisionApproved
                                             : kAiApprovalDecisionAbort),
        .resolved_by = QString(kResolvedByUser),
        .reason = outcome.reason.isEmpty() ? std::nullopt : std::optional<QString>(outcome.reason),
    };
}

}  // namespace

QString aiApprovalErrorText(AiApprovalError error) {
    switch (error) {
    case AiApprovalError::UnknownApproval:
        return QStringLiteral("No approval is pending under this id");
    case AiApprovalError::ChoiceNotOffered:
        return QStringLiteral("That choice was not offered on this approval card");
    case AiApprovalError::AlreadySettled:
        return QStringLiteral("This approval was already settled; a decision is accepted once");
    case AiApprovalError::NativeAnswerRequired:
        return QStringLiteral(
            "This step needs the native confirmation dialog; the chat card cannot answer it");
    }
    return QStringLiteral("Approval service error code is out of range");
}

AiApprovalService::AiApprovalService(ContextProvider context, QObject* parent)
    : QObject(parent)
    , m_context(std::move(context))
    , m_new_id([] { return QUuid::createUuid().toString(QUuid::WithoutBraces); }) {
    Q_ASSERT(m_context);
}

AiApprovalService::~AiApprovalService() = default;

void AiApprovalService::setIdGenerator(IdGenerator generator) {
    Q_ASSERT(generator);
    m_new_id = std::move(generator);
}

void AiApprovalService::setNativePresenter(IAiNativeConfirmPresenter* presenter) {
    m_presenter = presenter;
}

AiPermissionJudgement AiApprovalService::judgeNow(const AiPermissionQuery& query) const {
    const AiApprovalContext context = m_context();
    // The pin this build ships: only a query that carries a pinned built-in workflow step's
    // provenance (set by the Workflows host alone, never by the chat) can match it.
    const AiPermissionSessionState state{
        .unattended_confirmed = context.unattended_confirmed,
        .lease_manager_available = context.lease_manager_available,
        .read_session_rules = m_read_session_rules,
        .built_in_flow_manifest_pin = aiShippedBuiltInFlowManifestPin(),
    };
    return AiPermissionEngine::judge(query, context.mode, state);
}

AiApprovalTicket AiApprovalService::request(const AiApprovalRequest& request) {
    if (m_pending.size() >= kAiMaxPendingApprovals) {
        return refusedTicket(kTooManyPending);
    }
    const AiPermissionJudgement judgement = judgeNow(request.query);
    if (judgement.verdict != AiPermissionVerdict::Ask) {
        return AiApprovalTicket{.approval_id = QString(), .judgement = judgement};
    }
    if (judgement.high_stakes && m_presenter == nullptr) {
        // D-C27: no native dialog, no high-stakes step. The web card is never a substitute.
        sak::logWarning("AI approval refused: {} needs a native confirmation and none is set",
                        request.query.tool_name.toStdString());
        return refusedTicket(kNoNativePresenter);
    }
    const QString approval_id = m_new_id();
    Q_ASSERT(!approval_id.isEmpty());
    open(Pending{
        .request = request,
        .event = requestedEvent(approval_id, request, judgement),
        .judgement = judgement,
        .kind = AiNativeConfirmKind::ToolCall,
    });
    return AiApprovalTicket{.approval_id = approval_id, .judgement = judgement};
}

AiApprovalTicket AiApprovalService::requestSessionConfirmation(AiNativeConfirmKind kind,
                                                               const QString& text) {
    if (kind == AiNativeConfirmKind::ToolCall) {
        return refusedTicket(kNotASessionQuestion);
    }
    if (m_presenter == nullptr) {
        sak::logWarning("AI session confirmation refused: no native confirmation is set");
        return refusedTicket(kNoNativePresenter);
    }
    if (m_pending.size() >= kAiMaxPendingApprovals) {
        return refusedTicket(kTooManyPending);
    }
    const AiPermissionJudgement judgement{
        .verdict = AiPermissionVerdict::Ask,
        .settled_by = AiPermissionSettledBy::Mode,
        .choices = sessionChoices(),
        .reason = text,
        .notice = QString(),
        .catastrophic = false,
        .high_stakes = true,
    };
    const QString approval_id = m_new_id();
    Q_ASSERT(!approval_id.isEmpty());
    AiApprovalRequestedEvent event;
    event.approval_id = approval_id;
    event.requirement_id = AiRequirementRef{.approval_id = approval_id, .source_index = 0};
    event.available_choices = judgement.choices;
    event.note = text;
    open(Pending{
        .request = AiApprovalRequest(),
        .event = event,
        .judgement = judgement,
        .kind = kind,
    });
    return AiApprovalTicket{.approval_id = approval_id, .judgement = judgement};
}

void AiApprovalService::open(Pending pending) {
    // A copy for what follows: a slot may add or settle approvals while the signal is emitted.
    const Pending opened = pending;
    m_pending.append(std::move(pending));
    // The chat shows a tool call's card; for a high-stakes one it is a look-alike only.
    if (opened.kind == AiNativeConfirmKind::ToolCall) {
        Q_EMIT approvalRequested(opened.event);
    }
    if (!opened.judgement.high_stakes) {
        return;
    }
    Q_ASSERT(m_presenter != nullptr);
    m_presenter->present(AiNativeConfirmRequest{
        .approval_id = opened.event.approval_id,
        .kind = opened.kind,
        .tool_name = opened.request.query.tool_name,
        .subject = opened.request.subject,
        .text = opened.judgement.reason,
        .choices = opened.judgement.choices,
        .catastrophic = opened.judgement.catastrophic,
        .needs_elevation = opened.request.query.needs_elevation,
    });
}

std::optional<AiApprovalService::Pending> AiApprovalService::take(const QString& approval_id) {
    const auto found = std::ranges::find_if(m_pending, [&approval_id](const Pending& pending) {
        return pending.event.approval_id == approval_id;
    });
    if (found == m_pending.end()) {
        return std::nullopt;
    }
    std::optional<Pending> pending(*found);
    m_pending.erase(found);
    return pending;
}

void AiApprovalService::rememberSessionRule(const Pending& pending,
                                            const AiPermissionJudgement& fresh,
                                            const QString& choice_id) {
    // Only where the fresh card would still offer it, and only for a read-class tool: never a
    // command's (D-C7).
    if (choice_id != kAiApprovalChoiceAllowSession || !offers(fresh.choices, choice_id) ||
        pending.request.query.tool_class != AiToolClass::Read) {
        return;
    }
    m_read_session_rules.insert(AiPermissionEngine::sessionRuleKey(pending.request.query.tool_name,
                                                                   pending.request.query.rule_key));
}

AiApprovalOutcome AiApprovalService::answer(const Pending& pending,
                                            const QString& choice_id,
                                            const QString& feedback) {
    // A tool call is judged again now: the mode or the session may have changed while the card
    // waited. A session question has no call to judge; only its native answer counts.
    const AiPermissionJudgement fresh = pending.kind == AiNativeConfirmKind::ToolCall
                                            ? judgeNow(pending.request.query)
                                            : pending.judgement;
    const bool offered = offers(pending.event.available_choices, choice_id);
    const bool approved = offered && isAllowChoice(choice_id) &&
                          fresh.verdict != AiPermissionVerdict::Deny;
    if (approved) {
        rememberSessionRule(pending, fresh, choice_id);
    }
    AiApprovalOutcome outcome;
    outcome.approval_id = pending.event.approval_id;
    outcome.item_id = pending.event.item_id;
    outcome.kind = pending.kind;
    outcome.approved = approved;
    outcome.human_confirmed = approved && pending.judgement.catastrophic;
    outcome.choice_id = choice_id;
    outcome.feedback = feedback;
    outcome.reason = refusalReason(offered, fresh, approved, feedback);
    outcome.resolved = resolvedByUser(outcome);
    return outcome;
}

std::optional<AiApprovalError> AiApprovalService::decisionRefusal(const QString& approval_id,
                                                                  AiApprovalChannel channel) const {
    const auto found = std::ranges::find_if(m_pending, [&approval_id](const Pending& pending) {
        return pending.event.approval_id == approval_id;
    });
    if (found == m_pending.end()) {
        return m_settled_ids.contains(approval_id) ? AiApprovalError::AlreadySettled
                                                   : AiApprovalError::UnknownApproval;
    }
    // D-C27: page script can send bridge messages, so only the native dialog answers these.
    if (found->judgement.high_stakes && channel != AiApprovalChannel::Native) {
        return AiApprovalError::NativeAnswerRequired;
    }
    return std::nullopt;
}

std::expected<AiApprovalOutcome, AiApprovalError> AiApprovalService::decide(
    const QString& approval_id,
    const QString& choice_id,
    const QString& feedback,
    AiApprovalChannel channel) {
    if (const std::optional<AiApprovalError> refusal = decisionRefusal(approval_id, channel)) {
        sak::logWarning("AI approval decision refused ({} channel, id {}): {}",
                        QString(channelName(channel)).toStdString(),
                        approval_id.toStdString(),
                        aiApprovalErrorText(*refusal).toStdString());
        return std::unexpected(*refusal);
    }
    // Taken out before anything is emitted, so a slot that answers or cancels again finds
    // nothing and the approval settles exactly once.
    std::optional<Pending> pending = take(approval_id);
    if (!pending.has_value()) {
        return std::unexpected(AiApprovalError::UnknownApproval);
    }
    rememberSettled(approval_id);
    const bool offered = offers(pending->event.available_choices, choice_id);
    std::expected<AiApprovalOutcome, AiApprovalError> result(answer(*pending, choice_id, feedback));
    Q_EMIT approvalSettled(*result);
    if (!offered) {
        result = std::unexpected(AiApprovalError::ChoiceNotOffered);
    }
    return result;
}

void AiApprovalService::rememberSettled(const QString& approval_id) {
    if (m_settled_order.size() >= kAiSettledApprovalIdsKept) {
        m_settled_ids.remove(m_settled_order.takeFirst());
    }
    m_settled_order.append(approval_id);
    m_settled_ids.insert(approval_id);
}

void AiApprovalService::withdrawNative(const Pending& pending) {
    if (pending.judgement.high_stakes && m_presenter != nullptr) {
        m_presenter->withdraw(pending.event.approval_id);
    }
}

AiApprovalOutcome AiApprovalService::cancelled(const Pending& pending, const QString& reason) {
    AiApprovalOutcome outcome;
    outcome.approval_id = pending.event.approval_id;
    outcome.item_id = pending.event.item_id;
    outcome.cancelled = true;
    outcome.kind = pending.kind;
    outcome.reason = reason.isEmpty() ? QString(kCancelledDefault) : reason;
    outcome.resolved = AiApprovalResolvedEvent{
        .approval_id = outcome.approval_id,
        .item_id = outcome.item_id,
        .decision = QString(kAiApprovalDecisionAbort),
        .resolved_by = QString(kResolvedByCancel),
        .reason = outcome.reason,
    };
    return outcome;
}

bool AiApprovalService::cancel(const QString& approval_id, const QString& reason) {
    const std::optional<Pending> pending = take(approval_id);
    if (!pending.has_value()) {
        return false;
    }
    rememberSettled(approval_id);
    withdrawNative(*pending);
    Q_EMIT approvalSettled(cancelled(*pending, reason));
    return true;
}

qsizetype AiApprovalService::cancelAll(const QString& reason) {
    // Every open approval leaves the list before the first signal, so one settled in a slot
    // (or a second cancelAll from it) cannot settle any of them again.
    QList<Pending> settling;
    settling.swap(m_pending);
    for (const Pending& pending : settling) {
        rememberSettled(pending.event.approval_id);
        withdrawNative(pending);
    }
    for (const Pending& pending : settling) {
        Q_EMIT approvalSettled(cancelled(pending, reason));
    }
    return settling.size();
}

QList<AiApprovalRequestedEvent> AiApprovalService::pendingRequests() const {
    QList<AiApprovalRequestedEvent> events;
    events.reserve(m_pending.size());
    for (const Pending& pending : m_pending) {
        if (pending.kind == AiNativeConfirmKind::ToolCall) {
            events.append(pending.event);
        }
    }
    return events;
}

}  // namespace sak::ai
