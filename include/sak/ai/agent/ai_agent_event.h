// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_transcript_item.h"

#include <QList>
#include <QString>
#include <QtGlobal>

#include <optional>
#include <variant>

/// @file ai_agent_event.h
/// @brief The events one AI conversation emits, as one closed union. The chat UI bundle renders
/// only these, and @ref AiConversation folds them into the transcript. Each struct mirrors one
/// kind of the reference harness's event union: the same discriminator value (@c kType), the same
/// field names (snake_case here, camelCase on the wire) and the same required and optional fields.
///
/// Only the kinds the core single-session harness emits are here. Left out, with why:
///   - schedulesChanged, goalChanged: schedules and goals are skipped (D-C4).
///   - approvalCaution: the auto-reviewer's advisory; the auto-reviewer is skipped (D-C4).
///   - elicitationRequested, elicitationSettled: MCP elicitation forms; S.A.K. keeps its own MCP
///     client (D-C3), which has no elicitation.
///   - approvalUpdated, effortChanged, approvalModeChanged: only the reference's external
///     CLI-protocol backend emits them (multi-stage shell approvals, its own effort and mode
///     notifications); the in-process host this port follows never does.
///   - viewGap: the UI controller's own marker for live events an out-of-process backend dropped;
///     it is never forwarded, and an in-process host has no such gap.

namespace sak::ai {

/// One choice an approval card offers.
struct AiApprovalChoice {
    QString choice_id;
    QString label;
    QString decision;
    QString scope;
    std::optional<bool> accepts_feedback;
    std::optional<QString> rule_preview;

    bool operator==(const AiApprovalChoice&) const = default;
};

/// The stage token an approval decision echoes back.
struct AiRequirementRef {
    QString approval_id;
    qint64 source_index{0};

    bool operator==(const AiRequirementRef&) const = default;
};

/// What an approval is about (an open discriminator: @c kind).
struct AiApprovalSubject {
    QString kind;
    std::optional<QString> command;
    std::optional<QString> path;
    std::optional<QString> access;
    std::optional<QString> host;
    std::optional<QString> target;
    std::optional<QString> tool_name;

    bool operator==(const AiApprovalSubject&) const = default;
};

struct AiQuestionOption {
    QString label;
    std::optional<QString> description;

    bool operator==(const AiQuestionOption&) const = default;
};

struct AiQuestionSelection {
    QString mode;
    std::optional<qint64> min_selections;
    std::optional<qint64> max_selections;

    bool operator==(const AiQuestionSelection&) const = default;
};

/// One question of a question card.
struct AiQuestion {
    QString id;
    QString header;
    QString question;
    AiQuestionSelection selection;
    QList<AiQuestionOption> options;

    bool operator==(const AiQuestion&) const = default;
};

struct AiQuestionAnswer {
    QString question_id;
    std::optional<QString> selected_label;
    std::optional<QStringList> selected_labels;
    std::optional<QString> free_text;

    bool operator==(const AiQuestionAnswer&) const = default;
};

struct AiTodoItem {
    QString text;
    QString status;
    std::optional<QString> active_form;

    bool operator==(const AiTodoItem&) const = default;
};

// ======================================================================
// The events
// ======================================================================

struct AiTurnStartedEvent {
    static constexpr QLatin1StringView kType{"turnStarted"};
    QString turn_id;
    bool operator==(const AiTurnStartedEvent&) const = default;
};

/// An accepted steer needed its own later turn after the previous one ended.
struct AiUserMessageTurnChangedEvent {
    static constexpr QLatin1StringView kType{"userMessageTurnChanged"};
    QString user_message_id;
    QString turn_id;
    bool operator==(const AiUserMessageTurnChangedEvent&) const = default;
};

struct AiItemStartedEvent {
    static constexpr QLatin1StringView kType{"itemStarted"};
    AiTranscriptItem item;
    bool operator==(const AiItemStartedEvent&) const = default;
};

/// A tool call's arguments while they stream: kind toolCall, args "" and an argument preview.
struct AiToolArgumentPreviewEvent {
    static constexpr QLatin1StringView kType{"toolArgumentPreview"};
    AiTranscriptItem item;
    bool operator==(const AiToolArgumentPreviewEvent&) const = default;
};

/// Text appended to one field of an open item: "text", "output" or "summary.N".
struct AiTextDeltaEvent {
    static constexpr QLatin1StringView kType{"textDelta"};
    QString item_id;
    QString field;
    QString delta;
    bool operator==(const AiTextDeltaEvent&) const = default;
};

/// A non-terminal change deltas cannot express: the whole item again.
struct AiItemUpdatedEvent {
    static constexpr QLatin1StringView kType{"itemUpdated"};
    AiTranscriptItem item;
    bool operator==(const AiItemUpdatedEvent&) const = default;
};

struct AiItemCompletedEvent {
    static constexpr QLatin1StringView kType{"itemCompleted"};
    AiTranscriptItem item;
    bool operator==(const AiItemCompletedEvent&) const = default;
};

/// The one terminal event of a turn.
struct AiTurnCompletedEvent {
    static constexpr QLatin1StringView kType{"turnCompleted"};
    QString turn_id;
    QString terminal;
    std::optional<QString> reason;
    std::optional<QString> error_kind;
    std::optional<qint64> duration_ms;
    bool operator==(const AiTurnCompletedEvent&) const = default;
};

struct AiTurnRetryEvent {
    static constexpr QLatin1StringView kType{"turnRetry"};
    QString turn_id;
    qint64 attempt{0};
    qint64 max_attempts{0};
    qint64 retry_delay_ms{0};
    QString reason;
    bool operator==(const AiTurnRetryEvent&) const = default;
};

/// The session's token totals.
struct AiTokenUsageEvent {
    static constexpr QLatin1StringView kType{"tokenUsage"};
    qint64 input_tokens{0};
    qint64 output_tokens{0};
    std::optional<qint64> cached_tokens;
    std::optional<qint64> reasoning_tokens;
    std::optional<QString> model_id;
    std::optional<qint64> packed_tokens_avoided;
    bool operator==(const AiTokenUsageEvent&) const = default;
};

struct AiContextUsageEvent {
    static constexpr QLatin1StringView kType{"contextUsage"};
    qint64 used_tokens{0};
    std::optional<qint64> window_tokens;
    QString pressure;
    bool operator==(const AiContextUsageEvent&) const = default;
};

struct AiModelChangedEvent {
    static constexpr QLatin1StringView kType{"modelChanged"};
    QString model_id;
    bool operator==(const AiModelChangedEvent&) const = default;
};

struct AiSessionStatusEvent {
    static constexpr QLatin1StringView kType{"sessionStatus"};
    QString status;
    bool operator==(const AiSessionStatusEvent&) const = default;
};

struct AiSessionNamedEvent {
    static constexpr QLatin1StringView kType{"sessionNamed"};
    QString name;
    bool operator==(const AiSessionNamedEvent&) const = default;
};

/// The session's user-invocable skill set changed; the UI lists it again.
struct AiSkillsChangedEvent {
    static constexpr QLatin1StringView kType{"skillsChanged"};
    bool operator==(const AiSkillsChangedEvent&) const = default;
};

/// The host waits for a decision on a gated tool call.
struct AiApprovalRequestedEvent {
    static constexpr QLatin1StringView kType{"approvalRequested"};
    QString approval_id;
    QString item_id;
    QString tool_name;
    QString raw_args;
    AiRequirementRef requirement_id;
    AiApprovalSubject subject;
    QList<AiApprovalChoice> available_choices;
    bool is_judge_escalated{false};
    bool is_protected_write{false};
    /// Why the card asks beyond the mode.
    std::optional<QString> note;
    /// A pending card shown again to a later surface; showing it never approves it.
    std::optional<bool> is_replayed;
    std::optional<QString> turn_id;
    bool operator==(const AiApprovalRequestedEvent&) const = default;
};

struct AiApprovalResolvedEvent {
    static constexpr QLatin1StringView kType{"approvalResolved"};
    QString approval_id;
    QString item_id;
    QString decision;
    QString resolved_by;
    std::optional<QString> reason;
    bool operator==(const AiApprovalResolvedEvent&) const = default;
};

/// The agent asked the user something.
struct AiQuestionRequestedEvent {
    static constexpr QLatin1StringView kType{"questionRequested"};
    QString user_input_id;
    QString item_id;
    QList<AiQuestion> questions;
    std::optional<bool> is_replayed;
    bool operator==(const AiQuestionRequestedEvent&) const = default;
};

struct AiQuestionSettledEvent {
    static constexpr QLatin1StringView kType{"questionSettled"};
    QString user_input_id;
    QString outcome;
    QList<AiQuestionAnswer> answers;
    std::optional<QString> clarification;
    bool operator==(const AiQuestionSettledEvent&) const = default;
};

/// The full todo list, replaced wholesale.
struct AiTodoChangedEvent {
    static constexpr QLatin1StringView kType{"todoChanged"};
    QList<AiTodoItem> items;
    bool operator==(const AiTodoChangedEvent&) const = default;
};

/// A queued message that will never run.
struct AiTurnWithdrawnEvent {
    static constexpr QLatin1StringView kType{"turnWithdrawn"};
    QString turn_id;
    QString reason;
    bool operator==(const AiTurnWithdrawnEvent&) const = default;
};

/// A queued or steered message reached a request: it can no longer be withdrawn.
struct AiMessageAdmittedEvent {
    static constexpr QLatin1StringView kType{"messageAdmitted"};
    QString user_message_id;
    bool operator==(const AiMessageAdmittedEvent&) const = default;
};

/// A fact the user is told as a notice: level info, warning or error.
struct AiBackendNoticeEvent {
    static constexpr QLatin1StringView kType{"backendNotice"};
    QString level;
    QString text;
    bool operator==(const AiBackendNoticeEvent&) const = default;
};

using AiAgentEvent = std::variant<AiTurnStartedEvent,
                                  AiUserMessageTurnChangedEvent,
                                  AiItemStartedEvent,
                                  AiToolArgumentPreviewEvent,
                                  AiTextDeltaEvent,
                                  AiItemUpdatedEvent,
                                  AiItemCompletedEvent,
                                  AiTurnCompletedEvent,
                                  AiTurnRetryEvent,
                                  AiTokenUsageEvent,
                                  AiContextUsageEvent,
                                  AiModelChangedEvent,
                                  AiSessionStatusEvent,
                                  AiSessionNamedEvent,
                                  AiSkillsChangedEvent,
                                  AiApprovalRequestedEvent,
                                  AiApprovalResolvedEvent,
                                  AiQuestionRequestedEvent,
                                  AiQuestionSettledEvent,
                                  AiTodoChangedEvent,
                                  AiTurnWithdrawnEvent,
                                  AiMessageAdmittedEvent,
                                  AiBackendNoticeEvent>;

/// Turn terminals (turnCompleted.terminal).
inline constexpr QLatin1StringView kAiTurnTerminalCompleted{"completed"};
inline constexpr QLatin1StringView kAiTurnTerminalFailed{"failed"};
inline constexpr QLatin1StringView kAiTurnTerminalCancelled{"cancelled"};

/// Notice levels (backendNotice.level).
inline constexpr QLatin1StringView kAiNoticeLevelInfo{"info"};
inline constexpr QLatin1StringView kAiNoticeLevelWarning{"warning"};
inline constexpr QLatin1StringView kAiNoticeLevelError{"error"};

/// textDelta fields.
inline constexpr QLatin1StringView kAiDeltaFieldText{"text"};
inline constexpr QLatin1StringView kAiDeltaFieldOutput{"output"};
inline constexpr QLatin1StringView kAiDeltaFieldSummaryPrefix{"summary."};

/// The wire discriminator of @p event ("turnStarted", "textDelta", ...).
[[nodiscard]] QString aiAgentEventType(const AiAgentEvent& event);
/// True for a turn terminal the harness uses.
[[nodiscard]] bool aiIsKnownTurnTerminal(const QString& terminal) noexcept;
/// True for a notice level.
[[nodiscard]] bool aiIsKnownNoticeLevel(const QString& level) noexcept;

}  // namespace sak::ai
