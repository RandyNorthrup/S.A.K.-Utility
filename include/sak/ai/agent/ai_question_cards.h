// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/ai_harness_constants.h"

#include <QList>
#include <QString>

#include <expected>

/// @file ai_question_cards.h
/// @brief The pure parts of a question card's life after it is shown (phase H5, the reference
/// harness's questions that never block): the key two asks share when they ask the same thing,
/// the answers mapped onto a re-ask's own question ids, the texts the model reads when a card
/// defers, is answered late or is dismissed, the display line of a late answer, and the defer
/// setting's clamp.

namespace sak::ai {

/// questionSettled's outcome when a card defers: the call goes on without the answer.
inline constexpr QLatin1StringView kAiQuestionOutcomeDeferred{"deferred"};

/// The defer setting's key in the app folder's settings store; its default and bounds are
/// kAiQuestionDefer*Seconds (ai_harness_constants.h).
inline constexpr QLatin1StringView kAiQuestionDeferSettingKey{"ai/questions.deferAfterSeconds"};

/// @p raw seconds as the registry uses them: 0 stays 0 (never defer), a negative value is the
/// default, anything else is clamped to kAiQuestionDeferMinSeconds..kAiQuestionDeferMaxSeconds.
[[nodiscard]] int aiQuestionDeferSeconds(int raw) noexcept;
/// The defer setting as the app folder's settings store holds it (ConfigManager, Utility.ini),
/// clamped; the default when it was never set or is not a number.
[[nodiscard]] int aiQuestionDeferSecondsSetting();
/// Stores @p seconds, clamped, as the defer setting (the chat's settings page writes it).
void aiStoreQuestionDeferSeconds(int seconds);

/// What makes two asks the same card (the reference's questionKey): each question's text and its
/// set of option labels, normalised (NFC, trimmed, whitespace folded, lower case). Ids, headers and
/// descriptions do not count.
[[nodiscard]] QString aiQuestionKey(const QList<AiQuestion>& questions);

/// @p answers, given to @p card's questions, as answers to @p asked (a re-ask with the same key
/// and maybe other ids and label spellings): matched by position, labels by their normalised text.
/// An error when they do not line up, which a matching key rules out.
[[nodiscard]] std::expected<QList<AiQuestionAnswer>, QString> aiAnswersForAsk(
    const QList<AiQuestion>& card,
    const QList<AiQuestionAnswer>& answers,
    const QList<AiQuestion>& asked);

/// What the model reads when card @p user_input_id defers: carry on, the answer comes later.
[[nodiscard]] QString aiQuestionDeferralText(const QString& user_input_id);
/// The user message a late answer is delivered as: the card's questions and the answer (answers
/// or the user's explanation, exactly one of the two set).
[[nodiscard]] QString aiQuestionLateAnswerText(const QString& user_input_id,
                                               const QList<AiQuestion>& questions,
                                               const QList<AiQuestionAnswer>& answers,
                                               const QString& clarification);
/// The chat's own line for that message (the model never reads it).
[[nodiscard]] QString aiQuestionLateAnswerDisplay(const QList<AiQuestion>& questions);
/// What the model reads before the next user message for a card the user dismissed.
[[nodiscard]] QString aiQuestionDismissedText(const QString& user_input_id);

}  // namespace sak::ai
