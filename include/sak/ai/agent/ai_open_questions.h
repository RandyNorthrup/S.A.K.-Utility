// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QtGlobal>

#include <cstdint>
#include <optional>

/// @file ai_open_questions.h
/// @brief The question cards a chat keeps on screen outside its transcript (the page's attention
/// dock), as plain values: what AiQuestionRegistry publishes after every change and the session
/// hands to the page as the reference harness's "openQuestions" message (phase H5). Data only, so
/// the chat's light session interface (ai_agent_session.h) can name it without the registry.

namespace sak::ai {

/// A card's state as the page shows it (the reference's QUESTION_STATES).
enum class AiOpenQuestionState : std::uint8_t {
    Waiting,
    Open,
    Answered,
    Cancelled,
    Clarified,
    AnsweredLater,
    AnsweredOnReask,
    Dismissed,
    Expired,
};

/// The wire word of @p state ("waiting", "answeredLater", ...).
[[nodiscard]] QString aiOpenQuestionStateName(AiOpenQuestionState state);

struct AiOpenQuestion {
    QString user_input_id;
    QString session_id;
    QString item_id;
    QString turn_id;
    QList<AiQuestion> questions;
    QString key;
    AiOpenQuestionState state{AiOpenQuestionState::Waiting};
    /// Milliseconds since the epoch.
    qint64 asked_at_ms{0};
    std::optional<qint64> deadline_at_ms;
    std::optional<qint64> deferred_at_ms;
    qint64 reminders{0};

    bool operator==(const AiOpenQuestion&) const = default;
};

struct AiOpenQuestionsSnapshot {
    QString session_id;
    /// Ordered by when they were asked.
    QList<AiOpenQuestion> questions;

    bool operator==(const AiOpenQuestionsSnapshot&) const = default;
};

/// The page's message for @p snapshot, exactly the reference's "openQuestions" message.
[[nodiscard]] QJsonObject aiOpenQuestionsMessageJson(const AiOpenQuestionsSnapshot& snapshot);

}  // namespace sak::ai
