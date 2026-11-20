// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_transcript_item.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include <cstdint>
#include <expected>
#include <optional>

/// @file ai_conversation.h
/// @brief One conversation's state: the ordered transcript items plus the session facts the
/// events carry, changed only by @ref AiConversation::apply, a pure reducer over
/// @ref AiAgentEvent. It owns no thread, timer, file or signal.
///
/// The reducer fails closed. An event that does not fit the state (completing an item that was
/// never started, a delta for an item that is not open, a second terminal for one turn, a turn
/// that starts while another runs) is refused with its own error and changes nothing: apply()
/// either applies the whole event or none of it.

namespace sak::ai {

enum class AiConversationError : std::uint8_t {
    UnknownItem,
    DuplicateItem,
    ItemNotOpen,
    ItemAlreadyCompleted,
    CompletionNotTerminal,
    PreviewAfterStart,
    InvalidDeltaField,
    UnknownTurn,
    TurnAlreadyKnown,
    TurnStillRunning,
    TurnNotRunning,
    TurnAlreadyCompleted,
    TurnAlreadyStarted,
    UnknownUserMessage,
    DuplicateApproval,
    UnknownApproval,
    DuplicateQuestion,
    UnknownQuestion,
    ConversationFull,
};

/// The fixed text of each reducer error; every error has its own.
[[nodiscard]] QString aiConversationErrorText(AiConversationError error);

/// Why apply() refused an event: the error and the id it was about.
struct AiConversationFailure {
    AiConversationError error{AiConversationError::UnknownItem};
    QString subject_id;
    QString message;
};

class AiConversation {
public:
    /// Applies one event, or refuses it and leaves the conversation exactly as it was.
    std::expected<void, AiConversationFailure> apply(const AiAgentEvent& event);

    [[nodiscard]] const QList<AiTranscriptItem>& items() const { return m_items; }
    [[nodiscard]] std::optional<AiTranscriptItem> item(const QString& item_id) const;

    /// The running turn, if one is running.
    [[nodiscard]] std::optional<QString> runningTurnId() const { return m_running_turn; }
    /// The terminal of a completed turn; nullopt while it runs or when it is unknown.
    [[nodiscard]] std::optional<QString> turnTerminal(const QString& turn_id) const;
    [[nodiscard]] bool isTurnKnown(const QString& turn_id) const;

    [[nodiscard]] const QHash<QString, AiApprovalRequestedEvent>& pendingApprovals() const {
        return m_pending_approvals;
    }
    [[nodiscard]] const QHash<QString, AiQuestionRequestedEvent>& pendingQuestions() const {
        return m_pending_questions;
    }
    [[nodiscard]] const QList<AiTodoItem>& todos() const { return m_todos; }
    [[nodiscard]] const std::optional<AiTokenUsageEvent>& tokenUsage() const { return m_tokens; }
    [[nodiscard]] const std::optional<AiContextUsageEvent>& contextUsage() const {
        return m_context;
    }
    [[nodiscard]] const std::optional<AiTurnRetryEvent>& lastRetry() const { return m_last_retry; }
    [[nodiscard]] const QString& modelId() const { return m_model_id; }
    [[nodiscard]] const QString& sessionStatus() const { return m_session_status; }
    [[nodiscard]] const QString& sessionName() const { return m_session_name; }
    [[nodiscard]] bool isMessageAdmitted(const QString& user_message_id) const {
        return m_admitted_messages.contains(user_message_id);
    }

private:
    using Result = std::expected<void, AiConversationFailure>;

    Result on(const AiTurnStartedEvent& event);
    Result on(const AiUserMessageTurnChangedEvent& event);
    Result on(const AiItemStartedEvent& event);
    Result on(const AiToolArgumentPreviewEvent& event);
    Result on(const AiTextDeltaEvent& event);
    Result on(const AiItemUpdatedEvent& event);
    Result on(const AiItemCompletedEvent& event);
    Result on(const AiTurnCompletedEvent& event);
    Result on(const AiTurnRetryEvent& event);
    Result on(const AiTokenUsageEvent& event);
    Result on(const AiContextUsageEvent& event);
    Result on(const AiModelChangedEvent& event);
    Result on(const AiSessionStatusEvent& event);
    Result on(const AiSessionNamedEvent& event);
    static Result on(const AiSkillsChangedEvent& event);
    Result on(const AiApprovalRequestedEvent& event);
    Result on(const AiApprovalResolvedEvent& event);
    Result on(const AiQuestionRequestedEvent& event);
    Result on(const AiQuestionSettledEvent& event);
    Result on(const AiTodoChangedEvent& event);
    Result on(const AiTurnWithdrawnEvent& event);
    Result on(const AiMessageAdmittedEvent& event);
    Result on(const AiBackendNoticeEvent& event);

    /// The row an item id names, or an UnknownItem failure.
    [[nodiscard]] std::expected<qsizetype, AiConversationFailure> itemIndex(
        const QString& item_id) const;
    /// The row of a user message, or an UnknownUserMessage failure.
    [[nodiscard]] std::expected<qsizetype, AiConversationFailure> userMessageIndex(
        const QString& item_id) const;
    /// Refuses a new row past @ref kAiConversationMaxItems or under an id already used.
    [[nodiscard]] Result canAppend(const QString& item_id) const;
    void appendItem(AiTranscriptItem item);
    /// Replaces a row with a newer snapshot, keeping streamed text the snapshot leaves out.
    void replaceItem(qsizetype index, AiTranscriptItem item);

    QList<AiTranscriptItem> m_items;
    QHash<QString, qsizetype> m_index_by_id;
    /// Items an itemCompleted settled; a second completion is refused.
    QSet<QString> m_completed_items;
    /// Every turn this conversation saw start, with its terminal once it completed.
    QHash<QString, std::optional<QString>> m_turns;
    QSet<QString> m_withdrawn_turns;
    std::optional<QString> m_running_turn;
    QHash<QString, AiApprovalRequestedEvent> m_pending_approvals;
    QHash<QString, AiQuestionRequestedEvent> m_pending_questions;
    QSet<QString> m_admitted_messages;
    QList<AiTodoItem> m_todos;
    std::optional<AiTokenUsageEvent> m_tokens;
    std::optional<AiContextUsageEvent> m_context;
    std::optional<AiTurnRetryEvent> m_last_retry;
    QString m_model_id;
    QString m_session_status;
    QString m_session_name;
    qint64 m_notice_count{0};
};

}  // namespace sak::ai
