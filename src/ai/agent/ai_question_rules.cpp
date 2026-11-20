// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_question_rules.h"

#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/ai_harness_constants.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

#include <algorithm>
#include <optional>

namespace sak::ai {

namespace {

// The reference's model-facing words, kept exactly.
constexpr QLatin1StringView kAnswersPrefix{"The user answered:"};
constexpr QLatin1StringView kClarificationLead{
    "The user chose none of the options and explained instead:"};
constexpr QLatin1StringView kDeclinedOutput{
    "The user declined to answer. Proceed with your best judgement."};

constexpr QLatin1StringView kNotJson{"arguments are not valid JSON"};
constexpr QLatin1StringView kNoQuestionsArray{"invalid arguments: questions must be an array"};

std::unexpected<QString> refuse(const QString& text) {
    return std::unexpected(text);
}

/// A string member, or nullopt when it is missing or not a string.
std::optional<QString> stringMember(const QJsonObject& object, QLatin1StringView key) {
    const QJsonValue value = object.value(key);
    if (!value.isString()) {
        return std::nullopt;
    }
    return value.toString();
}

/// A non-negative whole number member; nullopt when it is missing or null, an error otherwise.
std::expected<std::optional<qint64>, QString> countMember(const QJsonObject& object,
                                                          QLatin1StringView key) {
    const QJsonValue value = object.value(key);
    if (value.isUndefined() || value.isNull()) {
        return std::optional<qint64>{};
    }
    // Bounded before the cast: a count above the option cap can never be met anyway.
    const double number = value.toDouble();
    const bool in_range = value.isDouble() && number >= 0.0 &&
                          number <= static_cast<double>(kAiMaxOptionsPerQuestion);
    if (!in_range || static_cast<double>(static_cast<qint64>(number)) != number) {
        return refuse(QStringLiteral("invalid arguments: %1 must be a whole number from 0 to %2")
                          .arg(QString(key))
                          .arg(kAiMaxOptionsPerQuestion));
    }
    return std::optional<qint64>{static_cast<qint64>(number)};
}

std::expected<QList<AiQuestionOption>, QString> parseOptions(const QJsonValue& value) {
    if (!value.isArray()) {
        return refuse(QStringLiteral("invalid arguments: options must be an array"));
    }
    QList<AiQuestionOption> options;
    const QJsonArray entries = value.toArray();
    for (const auto& entry : entries) {
        const QJsonObject object = entry.toObject();
        const std::optional<QString> label = stringMember(object, QLatin1StringView("label"));
        if (!entry.isObject() || !label.has_value()) {
            return refuse(QStringLiteral("invalid arguments: every option needs a label"));
        }
        AiQuestionOption option{.label = *label, .description = std::nullopt};
        // The strict schema sends an empty description where the model has none.
        const std::optional<QString> description = stringMember(object,
                                                                QLatin1StringView("description"));
        if (description.has_value() && !description->trimmed().isEmpty()) {
            option.description = description;
        }
        options.append(std::move(option));
    }
    return options;
}

std::expected<AiQuestionSelection, QString> parseSelection(const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    const std::optional<QString> mode = stringMember(object, QLatin1StringView("mode"));
    if (!value.isObject() || !mode.has_value()) {
        return refuse(QStringLiteral("invalid arguments: selection needs a mode"));
    }
    const auto minimum = countMember(object, QLatin1StringView("minSelections"));
    if (!minimum) {
        return std::unexpected(minimum.error());
    }
    const auto maximum = countMember(object, QLatin1StringView("maxSelections"));
    if (!maximum) {
        return std::unexpected(maximum.error());
    }
    return AiQuestionSelection{
        .mode = *mode,
        .min_selections = *minimum,
        .max_selections = *maximum,
    };
}

std::expected<AiQuestion, QString> parseQuestion(const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    const std::optional<QString> id = stringMember(object, QLatin1StringView("id"));
    const std::optional<QString> header = stringMember(object, QLatin1StringView("header"));
    const std::optional<QString> text = stringMember(object, QLatin1StringView("question"));
    if (!value.isObject() || !id || !header || !text) {
        return refuse(
            QStringLiteral("invalid arguments: every question needs an id, a header and a "
                           "question"));
    }
    const auto selection = parseSelection(object.value(QLatin1StringView("selection")));
    if (!selection) {
        return std::unexpected(selection.error());
    }
    auto options = parseOptions(object.value(QLatin1StringView("options")));
    if (!options) {
        return std::unexpected(options.error());
    }
    return AiQuestion{
        .id = *id,
        .header = *header,
        .question = *text,
        .selection = *selection,
        .options = std::move(*options),
    };
}

// ======================================================================
// Question rules
// ======================================================================

std::expected<void, QString> validateOptions(const AiQuestion& question) {
    if (question.options.size() > kAiMaxOptionsPerQuestion) {
        return refuse(QStringLiteral("question %1 offers more than %2 options")
                          .arg(question.id)
                          .arg(kAiMaxOptionsPerQuestion));
    }
    QSet<QString> labels;
    for (const AiQuestionOption& option : question.options) {
        if (option.label.trimmed().isEmpty() || labels.contains(option.label)) {
            return refuse(QStringLiteral("question %1 has an empty or repeated option label")
                              .arg(question.id));
        }
        labels.insert(option.label);
    }
    return {};
}

std::expected<void, QString> validateSelection(const AiQuestion& question) {
    const AiQuestionSelection& selection = question.selection;
    if (selection.mode != kAiQuestionSelectionSingle &&
        selection.mode != kAiQuestionSelectionMultiple) {
        return refuse(QStringLiteral("question %1 has selection mode '%2'; use single or multiple")
                          .arg(question.id, selection.mode));
    }
    const qint64 minimum = selection.min_selections.value_or(1);
    const qint64 maximum = selection.max_selections.value_or(question.options.size());
    const bool single = selection.mode == kAiQuestionSelectionSingle;
    // Bounds only limit choices when there are options; a question without any is free text.
    if (!question.options.isEmpty() && (minimum > maximum || (single && minimum > 1))) {
        return refuse(QStringLiteral("question %1 has selection bounds its options cannot meet")
                          .arg(question.id));
    }
    return {};
}

std::expected<void, QString> validateQuestion(const AiQuestion& question, QSet<QString>& ids) {
    if (question.id.trimmed().isEmpty() || question.id.size() > kAiQuestionIdMaxChars) {
        return refuse(QStringLiteral("every question needs an id of 1 to %1 characters")
                          .arg(kAiQuestionIdMaxChars));
    }
    if (ids.contains(question.id)) {
        return refuse(QStringLiteral("question id %1 is used twice").arg(question.id));
    }
    ids.insert(question.id);
    if (question.header.trimmed().isEmpty() || question.question.trimmed().isEmpty()) {
        return refuse(QStringLiteral("question %1 needs a header and a question").arg(question.id));
    }
    if (const auto options = validateOptions(question); !options) {
        return options;
    }
    return validateSelection(question);
}

// ======================================================================
// Answer rules
// ======================================================================

/// The labels an answer chose, or an error when it names them both ways.
std::expected<QStringList, QString> chosenLabels(const AiQuestionAnswer& answer) {
    if (answer.selected_label.has_value() && answer.selected_labels.has_value()) {
        return refuse(QStringLiteral("the answer to %1 chooses its options twice over")
                          .arg(answer.question_id));
    }
    if (answer.selected_labels.has_value()) {
        return *answer.selected_labels;
    }
    return answer.selected_label.has_value() ? QStringList{*answer.selected_label} : QStringList{};
}

std::expected<void, QString> validateChoice(const AiQuestion& question, const QStringList& labels) {
    const auto offered = [&question](const QString& label) {
        return std::ranges::any_of(question.options, [&label](const AiQuestionOption& option) {
            return option.label == label;
        });
    };
    if (QSet<QString>(labels.cbegin(), labels.cend()).size() != labels.size() ||
        !std::ranges::all_of(labels, offered)) {
        return refuse(QStringLiteral("the answer to %1 names an option it does not offer, or one "
                                     "twice")
                          .arg(question.id));
    }
    const bool single = question.selection.mode == kAiQuestionSelectionSingle;
    const qint64 minimum = question.selection.min_selections.value_or(1);
    const qint64 maximum =
        single ? 1 : question.selection.max_selections.value_or(question.options.size());
    if (labels.size() < minimum || labels.size() > maximum) {
        return refuse(QStringLiteral("the answer to %1 chooses %2 options; it allows %3 to %4")
                          .arg(question.id)
                          .arg(labels.size())
                          .arg(minimum)
                          .arg(maximum));
    }
    return {};
}

std::expected<void, QString> validateAnswer(const AiQuestion& question,
                                            const AiQuestionAnswer& answer) {
    const auto labels = chosenLabels(answer);
    if (!labels) {
        return std::unexpected(labels.error());
    }
    const bool has_text = answer.free_text.has_value() && !answer.free_text->trimmed().isEmpty();
    if (has_text == !labels->isEmpty()) {
        return refuse(QStringLiteral("the answer to %1 needs either chosen options or text, not "
                                     "both")
                          .arg(question.id));
    }
    return has_text ? std::expected<void, QString>{} : validateChoice(question, *labels);
}

}  // namespace

std::expected<QList<AiQuestion>, QString> aiParseAskUserArguments(const QString& arguments_json) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(arguments_json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return refuse(QString(kNotJson));
    }
    const QJsonValue array = document.object().value(QLatin1StringView("questions"));
    if (!array.isArray()) {
        return refuse(QString(kNoQuestionsArray));
    }
    QList<AiQuestion> questions;
    const QJsonArray entries = array.toArray();
    for (const auto& value : entries) {
        auto question = parseQuestion(value);
        if (!question) {
            return std::unexpected(question.error());
        }
        questions.append(std::move(*question));
    }
    if (const auto valid = aiValidateQuestions(questions); !valid) {
        return std::unexpected(valid.error());
    }
    return questions;
}

std::expected<void, QString> aiValidateQuestions(const QList<AiQuestion>& questions) {
    if (questions.isEmpty() || questions.size() > kAiMaxQuestionsPerAsk) {
        return refuse(
            QStringLiteral("ask 1 to %1 questions on one card").arg(kAiMaxQuestionsPerAsk));
    }
    QSet<QString> ids;
    for (const AiQuestion& question : questions) {
        if (const auto valid = validateQuestion(question, ids); !valid) {
            return valid;
        }
    }
    return {};
}

std::expected<void, QString> aiValidateQuestionAnswers(const QList<AiQuestion>& questions,
                                                       const QList<AiQuestionAnswer>& answers) {
    if (answers.size() != questions.size()) {
        return refuse(QStringLiteral("the card asks %1 questions and the answer has %2")
                          .arg(questions.size())
                          .arg(answers.size()));
    }
    for (const AiQuestion& question : questions) {
        const auto answer = std::ranges::find_if(answers,
                                                 [&question](const AiQuestionAnswer& candidate) {
                                                     return candidate.question_id == question.id;
                                                 });
        if (answer == answers.cend()) {
            return refuse(QStringLiteral("question %1 has no answer").arg(question.id));
        }
        if (const auto valid = validateAnswer(question, *answer); !valid) {
            return valid;
        }
    }
    return {};
}

std::expected<QString, QString> aiValidateClarification(const QString& text) {
    QString trimmed = text.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kAiClarificationMaxChars) {
        return refuse(QStringLiteral("an explanation needs 1 to %1 characters")
                          .arg(kAiClarificationMaxChars));
    }
    return trimmed;
}

QString aiQuestionAnsweredText(const QList<AiQuestionAnswer>& answers) {
    // The answers in their wire shape (questionId, selectedLabel, ...), as the reference sends
    // them; the codec writes them, so the model reads what the page sent.
    const QJsonObject settled = aiAgentEventToJson(AiQuestionSettledEvent{
        .user_input_id = QString(),
        .outcome = QString(kAiQuestionOutcomeAnswered),
        .answers = answers,
        .clarification = std::nullopt,
    });
    const QJsonArray wire = settled.value(QLatin1StringView("answers")).toArray();
    return QString(kAnswersPrefix) + QLatin1Char('\n') +
           QString::fromUtf8(QJsonDocument(wire).toJson(QJsonDocument::Compact));
}

QString aiQuestionClarifiedText(const QString& clarification) {
    return QString(kClarificationLead) + QLatin1Char('\n') + clarification;
}

QString aiQuestionDeclinedText() {
    return {kDeclinedOutput};
}

}  // namespace sak::ai
