// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"

#include <QList>
#include <QString>

#include <expected>

/// @file ai_question_rules.h
/// @brief What a question card may ask and what answer it accepts (phase H5), as the reference
/// harness checks them: the ask_user tool's arguments, the questions a workflow run asks, the
/// answers and clarifications the user gives, and the texts the model reads back. Pure functions;
/// the registry (ai_question_registry.h) and the session's tool runner call them.
///
/// Every question is routine: a question never unlocks anything dangerous. A step that can erase
/// data or leads to a UAC prompt is an approval, answered natively (D-C27, the approval service),
/// never a question.

namespace sak::ai {

/// The session's own tools: they run nothing on the PC.
inline constexpr QLatin1StringView kAiAskUserToolName{"ask_user"};
inline constexpr QLatin1StringView kAiTodoWriteToolName{"todo_write"};

/// Selection modes of a question.
inline constexpr QLatin1StringView kAiQuestionSelectionSingle{"single"};
inline constexpr QLatin1StringView kAiQuestionSelectionMultiple{"multiple"};

/// questionSettled outcomes (the reference's words).
inline constexpr QLatin1StringView kAiQuestionOutcomeAnswered{"answered"};
inline constexpr QLatin1StringView kAiQuestionOutcomeClarified{"clarified"};
inline constexpr QLatin1StringView kAiQuestionOutcomeCancelled{"cancelled"};

/// The questions of an ask_user call (@p arguments_json, the model's argument JSON), or why
/// they cannot be asked: not JSON, not the tool's shape, or a question the rules refuse.
[[nodiscard]] std::expected<QList<AiQuestion>, QString> aiParseAskUserArguments(
    const QString& arguments_json);

/// @p questions as a card may ask them, or why not: none, too many, an id that is empty, too
/// long or repeated, a header or question that is empty, an unknown selection mode, too many
/// options, an empty or repeated option label, or selection bounds the options cannot meet.
[[nodiscard]] std::expected<void, QString> aiValidateQuestions(const QList<AiQuestion>& questions);

/// Whether @p answers answer @p questions (the reference's validatedAnswer): one answer per
/// question, each either chosen labels the question offers (as many as its selection allows,
/// no repeats) or free text, never both and never neither. The error says what is wrong.
[[nodiscard]] std::expected<void, QString> aiValidateQuestionAnswers(
    const QList<AiQuestion>& questions, const QList<AiQuestionAnswer>& answers);

/// The user's clarification, trimmed, or why it is refused (empty, or longer than
/// kAiClarificationMaxChars).
[[nodiscard]] std::expected<QString, QString> aiValidateClarification(const QString& text);

/// What the model reads for an answered card: "The user answered:" and the answers as JSON.
[[nodiscard]] QString aiQuestionAnsweredText(const QList<AiQuestionAnswer>& answers);
/// What the model reads when the user explained instead of choosing.
[[nodiscard]] QString aiQuestionClarifiedText(const QString& clarification);
/// What the model reads when the user declined to answer.
[[nodiscard]] QString aiQuestionDeclinedText();

}  // namespace sak::ai
