// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"

#include <QList>
#include <QString>

#include <expected>

/// @file ai_todo_state.h
/// @brief A chat's task list (phase H5): what the model's todo_write tool sets and a workflow
/// run's checklist replaces, shown to the user while the work goes on. The list is replaced
/// wholesale each time, as the reference harness does; a list the rules refuse leaves the old one
/// standing. Every accepted list is one todoChanged event, which the session folds and sends.

namespace sak::ai {

/// Todo item statuses (the reference's words).
inline constexpr QLatin1StringView kAiTodoStatusPending{"pending"};
inline constexpr QLatin1StringView kAiTodoStatusInProgress{"inProgress"};
inline constexpr QLatin1StringView kAiTodoStatusCompleted{"completed"};

/// The items of a todo_write call (@p arguments_json), or why the list is refused: not JSON, not
/// the tool's shape, or items the rules refuse.
[[nodiscard]] std::expected<QList<AiTodoItem>, QString> aiParseTodoWriteArguments(
    const QString& arguments_json);

/// @p items as a list may hold them, or why not: more than kAiMaxTodoItems, an empty or overlong
/// text or present-tense form, or an unknown status.
[[nodiscard]] std::expected<void, QString> aiValidateTodoItems(const QList<AiTodoItem>& items);

/// What the model reads once its list is set ("3 tasks", the reference's words).
[[nodiscard]] QString aiTodoWriteSummary(qsizetype count);

class AiTodoState {
public:
    /// Replaces the list with @p items and returns the todoChanged event that says so, or why the
    /// list is refused (the old one stands).
    [[nodiscard]] std::expected<AiTodoChangedEvent, QString> replace(
        const QList<AiTodoItem>& items);

    [[nodiscard]] const QList<AiTodoItem>& items() const noexcept { return m_items; }

private:
    QList<AiTodoItem> m_items;
};

}  // namespace sak::ai
