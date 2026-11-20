// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_question_cards.h"

#include "sak/ai/agent/ai_question_rules.h"
#include "sak/config_manager.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <optional>

namespace sak::ai {

namespace {

/// The longest run of question text a late answer repeats (LATE_ANSWER_QUESTION_MAX_CHARS).
constexpr qsizetype kLateAnswerQuestionMaxChars = 2000;

// The reference's model-facing words, kept exactly.
constexpr QLatin1StringView kDeferralNote(
    "<harness_note>The user has not answered question %1 yet. Continue with work that does not "
    "depend on the answer. Do not guess the answer and do not ask again. The answer will arrive "
    "later as a user message that begins \"Answer to your earlier question %1\".</harness_note>");
constexpr QLatin1StringView kDismissedNote(
    "<harness_note>The user dismissed question %1 without answering. Continue with work that does "
    "not depend on the answer. Do not guess the answer and do not ask again.</harness_note>");
constexpr QLatin1StringView kLateAnswer{"Answer to your earlier question %1\nQuestion:\n%2\n%3"};
constexpr QLatin1StringView kLateAnswerDisplay{"Answer to your earlier question: %1"};

QString normalized(const QString& text) {
    static const QRegularExpression kWhitespace(QStringLiteral("\\s+"));
    return text.normalized(QString::NormalizationForm_C)
        .trimmed()
        .replace(kWhitespace, QStringLiteral(" "))
        .toLower();
}

/// The label of @p asked's option whose normalised text is @p label's, or nullopt.
std::optional<QString> labelIn(const AiQuestion& asked, const QString& label) {
    const QString wanted = normalized(label);
    const auto found = std::ranges::find_if(asked.options,
                                            [&wanted](const AiQuestionOption& option) {
                                                return normalized(option.label) == wanted;
                                            });
    if (found == asked.options.cend()) {
        return std::nullopt;
    }
    return found->label;
}

std::expected<AiQuestionAnswer, QString> answerFor(const AiQuestionAnswer& answer,
                                                   const AiQuestion& asked) {
    AiQuestionAnswer mapped = answer;
    mapped.question_id = asked.id;
    if (answer.selected_label.has_value()) {
        const auto label = labelIn(asked, *answer.selected_label);
        if (!label) {
            return std::unexpected(
                QStringLiteral("a re-asked question no longer offers an answer"));
        }
        mapped.selected_label = label;
    }
    if (answer.selected_labels.has_value()) {
        QStringList labels;
        for (const QString& chosen : *answer.selected_labels) {
            const auto label = labelIn(asked, chosen);
            if (!label) {
                return std::unexpected(
                    QStringLiteral("a re-asked question no longer offers an answer"));
            }
            labels.append(*label);
        }
        mapped.selected_labels = labels;
    }
    return mapped;
}

}  // namespace

int aiQuestionDeferSeconds(int raw) noexcept {
    if (raw == kAiQuestionDeferNeverSeconds) {
        return kAiQuestionDeferNeverSeconds;
    }
    if (raw < 0) {
        return kAiQuestionDeferDefaultSeconds;
    }
    return std::clamp(raw, kAiQuestionDeferMinSeconds, kAiQuestionDeferMaxSeconds);
}

int aiQuestionDeferSecondsSetting() {
    bool is_number = false;
    const int raw = ConfigManager::instance()
                        .getValue(QString(kAiQuestionDeferSettingKey),
                                  kAiQuestionDeferDefaultSeconds)
                        .toInt(&is_number);
    return aiQuestionDeferSeconds(is_number ? raw : kAiQuestionDeferDefaultSeconds);
}

void aiStoreQuestionDeferSeconds(int seconds) {
    ConfigManager::instance().setValue(QString(kAiQuestionDeferSettingKey),
                                       aiQuestionDeferSeconds(seconds));
}

QString aiQuestionKey(const QList<AiQuestion>& questions) {
    QJsonArray key;
    for (const AiQuestion& question : questions) {
        QStringList labels;
        for (const AiQuestionOption& option : question.options) {
            labels.append(normalized(option.label));
        }
        labels.removeDuplicates();
        labels.sort();
        key.append(QJsonArray{normalized(question.question), QJsonArray::fromStringList(labels)});
    }
    return QString::fromUtf8(QJsonDocument(key).toJson(QJsonDocument::Compact));
}

std::expected<QList<AiQuestionAnswer>, QString> aiAnswersForAsk(
    const QList<AiQuestion>& card,
    const QList<AiQuestionAnswer>& answers,
    const QList<AiQuestion>& asked) {
    if (card.size() != asked.size()) {
        return std::unexpected(QStringLiteral("a re-asked card has another number of questions"));
    }
    QList<AiQuestionAnswer> mapped;
    for (qsizetype index = 0; index < card.size(); ++index) {
        const QString& id = card.at(index).id;
        const auto answer = std::ranges::find_if(answers, [&id](const AiQuestionAnswer& candidate) {
            return candidate.question_id == id;
        });
        if (answer == answers.cend()) {
            return std::unexpected(QStringLiteral("question %1 has no answer").arg(id));
        }
        auto one = answerFor(*answer, asked.at(index));
        if (!one) {
            return std::unexpected(one.error());
        }
        mapped.append(std::move(*one));
    }
    return mapped;
}

QString aiQuestionDeferralText(const QString& user_input_id) {
    return QString(kDeferralNote).arg(user_input_id);
}

QString aiQuestionLateAnswerText(const QString& user_input_id,
                                 const QList<AiQuestion>& questions,
                                 const QList<AiQuestionAnswer>& answers,
                                 const QString& clarification) {
    QStringList asked;
    for (const AiQuestion& question : questions) {
        asked.append(question.question);
    }
    const QString answer = clarification.isEmpty() ? aiQuestionAnsweredText(answers)
                                                   : aiQuestionClarifiedText(clarification);
    return QString(kLateAnswer)
        .arg(user_input_id,
             asked.join(QLatin1Char('\n')).left(kLateAnswerQuestionMaxChars),
             answer);
}

QString aiQuestionLateAnswerDisplay(const QList<AiQuestion>& questions) {
    QStringList headers;
    for (const AiQuestion& question : questions) {
        headers.append(question.header);
    }
    return QString(kLateAnswerDisplay).arg(headers.join(QStringLiteral(", ")));
}

QString aiQuestionDismissedText(const QString& user_input_id) {
    return QString(kDismissedNote).arg(user_input_id);
}

}  // namespace sak::ai
