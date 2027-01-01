// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_conversation.h"

#include "sak/ai/ai_harness_constants.h"

#include <array>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace sak::ai {

namespace {

constexpr std::array<QLatin1StringView, 19> kErrorTexts{
    QLatin1StringView("Conversation has no item with this id"),
    QLatin1StringView("Conversation already has an item with this id"),
    QLatin1StringView("Conversation item is no longer open for deltas"),
    QLatin1StringView("Conversation item was already completed once"),
    QLatin1StringView("Conversation item completion still says in progress"),
    QLatin1StringView("Conversation tool call started, so its argument preview is over"),
    QLatin1StringView("Conversation delta names a field this item does not stream"),
    QLatin1StringView("Conversation has never seen this turn start"),
    QLatin1StringView("Conversation already saw this turn start or withdrawn"),
    QLatin1StringView("Conversation turn cannot start while another turn runs"),
    QLatin1StringView("Conversation turn is not the running turn"),
    QLatin1StringView("Conversation turn already has its terminal event"),
    QLatin1StringView("Conversation turn started, so it can no longer be withdrawn"),
    QLatin1StringView("Conversation has no user message with this id"),
    QLatin1StringView("Conversation approval with this id is already pending"),
    QLatin1StringView("Conversation has no pending approval with this id"),
    QLatin1StringView("Conversation question with this id is already pending"),
    QLatin1StringView("Conversation has no pending question with this id"),
    QLatin1StringView("Conversation reached its transcript row limit"),
};
static_assert(kErrorTexts.size() ==
                  static_cast<std::size_t>(AiConversationError::ConversationFull) + 1,
              "every conversation error has its text");

constexpr QLatin1StringView kErrorRowPrefix{"error:"};
constexpr QLatin1StringView kNoticeRowPrefix{"notice:"};
constexpr QLatin1StringView kTurnFailedText{"The turn failed."};

std::unexpected<AiConversationFailure> refuse(AiConversationError error, const QString& id) {
    return std::unexpected(AiConversationFailure{
        .error = error,
        .subject_id = id,
        .message = aiConversationErrorText(error) + QStringLiteral(": ") + id,
    });
}

/// The summary part a "summary.N" delta names: the next part or an existing one. nullopt for
/// anything else, so a delta can never make the reducer allocate parts it was not sent.
std::optional<qsizetype> summaryIndex(const QString& field, qsizetype part_count) {
    if (!field.startsWith(kAiDeltaFieldSummaryPrefix)) {
        return std::nullopt;
    }
    const QStringView digits = QStringView(field).mid(kAiDeltaFieldSummaryPrefix.size());
    bool parsed = false;
    const qsizetype index = digits.toLongLong(&parsed);
    const bool canonical = parsed && QString::number(index) == digits;
    if (!canonical || index < 0 || index > part_count) {
        return std::nullopt;
    }
    return index;
}

/// Appends @p delta to the field it names; false when the item does not stream that field.
bool appendDelta(AiTranscriptItem& item, const QString& field, const QString& delta) {
    if (field == kAiDeltaFieldText && item.kind == kAiItemKindAgentMessage) {
        item.text = item.text.value_or(QString()) + delta;
        return true;
    }
    if (field == kAiDeltaFieldOutput && item.kind == kAiItemKindToolCall) {
        item.visible_output = item.visible_output.value_or(QString()) + delta;
        return true;
    }
    if (item.kind != kAiItemKindReasoning) {
        return false;
    }
    QStringList parts = item.summary.value_or(QStringList());
    const std::optional<qsizetype> index = summaryIndex(field, parts.size());
    if (!index.has_value()) {
        return false;
    }
    if (*index == parts.size()) {
        parts.append(QString());
    }
    parts.replace(*index, parts.at(*index) + delta);
    item.summary = parts;
    return true;
}

}  // namespace

QString aiConversationErrorText(AiConversationError error) {
    const auto index = static_cast<std::size_t>(error);
    if (index >= kErrorTexts.size()) {
        return QStringLiteral("Conversation error code is out of range");
    }
    return {kErrorTexts.at(index)};
}

std::expected<void, AiConversationFailure> AiConversation::apply(const AiAgentEvent& event) {
    // The skills event is answered here rather than by a static on(): one static member in the
    // on() overload set left clang unable to count the captured this as used
    // (-Wunused-lambda-capture), and every other on() reads or writes the conversation.
    return std::visit(
        [this](const auto& alternative) -> Result {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(alternative)>,
                                         AiSkillsChangedEvent>) {
                // Nothing to fold: the event only tells the UI to list the skills again.
                return {};
            } else {
                return on(alternative);
            }
        },
        event);
}

std::optional<AiTranscriptItem> AiConversation::item(const QString& item_id) const {
    const auto found = m_index_by_id.constFind(item_id);
    if (found == m_index_by_id.constEnd()) {
        return std::nullopt;
    }
    return m_items.at(found.value());
}

std::optional<QString> AiConversation::turnTerminal(const QString& turn_id) const {
    return m_turns.value(turn_id, std::nullopt);
}

bool AiConversation::isTurnKnown(const QString& turn_id) const {
    return m_turns.contains(turn_id);
}

// ======================================================================
// Helpers
// ======================================================================

std::expected<qsizetype, AiConversationFailure> AiConversation::itemIndex(
    const QString& item_id) const {
    const auto found = m_index_by_id.constFind(item_id);
    if (found == m_index_by_id.constEnd()) {
        return refuse(AiConversationError::UnknownItem, item_id);
    }
    return found.value();
}

std::expected<qsizetype, AiConversationFailure> AiConversation::userMessageIndex(
    const QString& item_id) const {
    const auto found = m_index_by_id.constFind(item_id);
    if (found == m_index_by_id.constEnd() ||
        m_items.at(found.value()).kind != kAiItemKindUserMessage) {
        return refuse(AiConversationError::UnknownUserMessage, item_id);
    }
    return found.value();
}

AiConversation::Result AiConversation::canAppend(const QString& item_id) const {
    if (m_index_by_id.contains(item_id)) {
        return refuse(AiConversationError::DuplicateItem, item_id);
    }
    if (m_items.size() >= kAiConversationMaxItems) {
        return refuse(AiConversationError::ConversationFull, item_id);
    }
    return {};
}

void AiConversation::appendItem(AiTranscriptItem item) {
    m_index_by_id.insert(item.item_id, m_items.size());
    m_items.append(std::move(item));
}

void AiConversation::replaceItem(qsizetype index, AiTranscriptItem item) {
    // A snapshot that leaves a streamed field out keeps what the deltas built, as the chat UI
    // merges it (the host's later snapshots do not always repeat the whole text).
    const AiTranscriptItem& previous = m_items.at(index);
    if (!item.text.has_value()) {
        item.text = previous.text;
    }
    if (!item.visible_output.has_value()) {
        item.visible_output = previous.visible_output;
    }
    if (!item.summary.has_value()) {
        item.summary = previous.summary;
    }
    m_items.replace(index, std::move(item));
}

// ======================================================================
// Turn lifecycle
// ======================================================================

AiConversation::Result AiConversation::on(const AiTurnStartedEvent& event) {
    if (m_turns.contains(event.turn_id) || m_withdrawn_turns.contains(event.turn_id)) {
        return refuse(AiConversationError::TurnAlreadyKnown, event.turn_id);
    }
    if (m_running_turn.has_value()) {
        return refuse(AiConversationError::TurnStillRunning, event.turn_id);
    }
    m_turns.insert(event.turn_id, std::nullopt);
    m_running_turn = event.turn_id;
    return {};
}

AiConversation::Result AiConversation::on(const AiTurnCompletedEvent& event) {
    const auto found = m_turns.constFind(event.turn_id);
    if (found == m_turns.constEnd()) {
        return refuse(AiConversationError::UnknownTurn, event.turn_id);
    }
    if (found.value().has_value()) {
        return refuse(AiConversationError::TurnAlreadyCompleted, event.turn_id);
    }
    const bool failed = event.terminal == kAiTurnTerminalFailed;
    const QString error_row_id = QString(kErrorRowPrefix) + event.turn_id;
    if (failed) {
        if (Result appendable = canAppend(error_row_id); !appendable.has_value()) {
            return appendable;
        }
    }
    m_turns.insert(event.turn_id, event.terminal);
    if (m_running_turn == event.turn_id) {
        m_running_turn.reset();
    }
    if (failed) {
        // The failure is shown as its own row, as the chat UI shows it: the reason, else the
        // error kind, else a plain sentence.
        AiTranscriptItem row;
        row.item_id = error_row_id;
        row.kind = kAiItemKindError;
        row.status = kAiItemStatusCompleted;
        row.turn_id = event.turn_id;
        row.text = event.reason.value_or(event.error_kind.value_or(kTurnFailedText));
        row.error_kind = event.error_kind.value_or(QString());
        appendItem(std::move(row));
    }
    return {};
}

AiConversation::Result AiConversation::on(const AiTurnRetryEvent& event) {
    if (m_running_turn != event.turn_id) {
        return refuse(AiConversationError::TurnNotRunning, event.turn_id);
    }
    m_last_retry = event;
    return {};
}

AiConversation::Result AiConversation::on(const AiTurnWithdrawnEvent& event) {
    if (m_turns.contains(event.turn_id)) {
        return refuse(AiConversationError::TurnAlreadyStarted, event.turn_id);
    }
    if (m_withdrawn_turns.contains(event.turn_id)) {
        return refuse(AiConversationError::TurnAlreadyKnown, event.turn_id);
    }
    m_withdrawn_turns.insert(event.turn_id);
    return {};
}

// ======================================================================
// Item lifecycle
// ======================================================================

AiConversation::Result AiConversation::on(const AiItemStartedEvent& event) {
    const auto found = m_index_by_id.constFind(event.item.item_id);
    if (found != m_index_by_id.constEnd()) {
        // The one id that may start twice: a tool call whose argument preview row came first.
        if (!aiItemIsArgumentPreview(m_items.at(found.value()))) {
            return refuse(AiConversationError::DuplicateItem, event.item.item_id);
        }
        m_items.replace(found.value(), event.item);
        return {};
    }
    if (Result appendable = canAppend(event.item.item_id); !appendable.has_value()) {
        return appendable;
    }
    appendItem(event.item);
    return {};
}

AiConversation::Result AiConversation::on(const AiToolArgumentPreviewEvent& event) {
    const auto found = m_index_by_id.constFind(event.item.item_id);
    if (found != m_index_by_id.constEnd()) {
        if (!aiItemIsArgumentPreview(m_items.at(found.value()))) {
            return refuse(AiConversationError::PreviewAfterStart, event.item.item_id);
        }
        m_items.replace(found.value(), event.item);
        return {};
    }
    if (Result appendable = canAppend(event.item.item_id); !appendable.has_value()) {
        return appendable;
    }
    appendItem(event.item);
    return {};
}

AiConversation::Result AiConversation::on(const AiTextDeltaEvent& event) {
    const auto index = itemIndex(event.item_id);
    if (!index.has_value()) {
        return std::unexpected(index.error());
    }
    AiTranscriptItem next = m_items.at(*index);
    if (!aiItemIsOpen(next) || m_completed_items.contains(event.item_id)) {
        return refuse(AiConversationError::ItemNotOpen, event.item_id);
    }
    if (!appendDelta(next, event.field, event.delta)) {
        return refuse(AiConversationError::InvalidDeltaField, event.item_id);
    }
    m_items.replace(*index, std::move(next));
    return {};
}

AiConversation::Result AiConversation::on(const AiItemUpdatedEvent& event) {
    // An update may follow completion (a reply's citations or usage settle afterwards) and may
    // carry a terminal status itself (a subagent that closed), so only the id is checked.
    const auto index = itemIndex(event.item.item_id);
    if (!index.has_value()) {
        return std::unexpected(index.error());
    }
    replaceItem(*index, event.item);
    return {};
}

AiConversation::Result AiConversation::on(const AiItemCompletedEvent& event) {
    const auto index = itemIndex(event.item.item_id);
    if (!index.has_value()) {
        return std::unexpected(index.error());
    }
    if (m_completed_items.contains(event.item.item_id)) {
        return refuse(AiConversationError::ItemAlreadyCompleted, event.item.item_id);
    }
    if (aiItemIsOpen(event.item)) {
        return refuse(AiConversationError::CompletionNotTerminal, event.item.item_id);
    }
    replaceItem(*index, event.item);
    m_completed_items.insert(event.item.item_id);
    return {};
}

// ======================================================================
// User messages, approvals, questions, notices
// ======================================================================

AiConversation::Result AiConversation::on(const AiUserMessageTurnChangedEvent& event) {
    const auto index = userMessageIndex(event.user_message_id);
    if (!index.has_value()) {
        return std::unexpected(index.error());
    }
    AiTranscriptItem message = m_items.at(*index);
    message.turn_id = event.turn_id;
    m_items.replace(*index, std::move(message));
    return {};
}

AiConversation::Result AiConversation::on(const AiMessageAdmittedEvent& event) {
    const auto index = userMessageIndex(event.user_message_id);
    if (!index.has_value()) {
        return std::unexpected(index.error());
    }
    m_admitted_messages.insert(event.user_message_id);
    return {};
}

AiConversation::Result AiConversation::on(const AiApprovalRequestedEvent& event) {
    if (m_pending_approvals.contains(event.approval_id)) {
        return refuse(AiConversationError::DuplicateApproval, event.approval_id);
    }
    m_pending_approvals.insert(event.approval_id, event);
    return {};
}

AiConversation::Result AiConversation::on(const AiApprovalResolvedEvent& event) {
    if (!m_pending_approvals.remove(event.approval_id)) {
        return refuse(AiConversationError::UnknownApproval, event.approval_id);
    }
    return {};
}

AiConversation::Result AiConversation::on(const AiQuestionRequestedEvent& event) {
    if (m_pending_questions.contains(event.user_input_id)) {
        return refuse(AiConversationError::DuplicateQuestion, event.user_input_id);
    }
    m_pending_questions.insert(event.user_input_id, event);
    return {};
}

AiConversation::Result AiConversation::on(const AiQuestionSettledEvent& event) {
    if (!m_pending_questions.remove(event.user_input_id)) {
        return refuse(AiConversationError::UnknownQuestion, event.user_input_id);
    }
    return {};
}

AiConversation::Result AiConversation::on(const AiBackendNoticeEvent& event) {
    const QString row_id = QString(kNoticeRowPrefix) + QString::number(m_notice_count + 1);
    if (Result appendable = canAppend(row_id); !appendable.has_value()) {
        return appendable;
    }
    ++m_notice_count;
    AiTranscriptItem row;
    row.item_id = row_id;
    row.kind = kAiItemKindNotice;
    row.status = kAiItemStatusCompleted;
    row.text = event.text;
    row.notice_level = event.level;
    appendItem(std::move(row));
    return {};
}

// ======================================================================
// Session facts
// ======================================================================

AiConversation::Result AiConversation::on(const AiTokenUsageEvent& event) {
    m_tokens = event;
    return {};
}

AiConversation::Result AiConversation::on(const AiContextUsageEvent& event) {
    m_context = event;
    return {};
}

AiConversation::Result AiConversation::on(const AiModelChangedEvent& event) {
    m_model_id = event.model_id;
    return {};
}

AiConversation::Result AiConversation::on(const AiSessionStatusEvent& event) {
    m_session_status = event.status;
    return {};
}

AiConversation::Result AiConversation::on(const AiSessionNamedEvent& event) {
    m_session_name = event.name;
    return {};
}

AiConversation::Result AiConversation::on(const AiTodoChangedEvent& event) {
    m_todos = event.items;
    return {};
}

}  // namespace sak::ai
