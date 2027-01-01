// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_todo_state.h"

#include "sak/ai/ai_harness_constants.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

#include <optional>

namespace sak::ai {

namespace {

/// The reference's own refusal of a list it cannot read.
constexpr QLatin1StringView kInvalidTaskList{"invalid task list"};

std::unexpected<QString> refuse(const QString& text) {
    return std::unexpected(text);
}

bool isKnownStatus(const QString& status) {
    return status == kAiTodoStatusPending || status == kAiTodoStatusInProgress ||
           status == kAiTodoStatusCompleted;
}

bool fitsText(const QString& text) {
    return !text.trimmed().isEmpty() && text.size() <= kAiTodoTextMaxChars;
}

std::optional<AiTodoItem> parseItem(const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    const QJsonValue text = object.value(QLatin1StringView("text"));
    const QJsonValue status = object.value(QLatin1StringView("status"));
    const QJsonValue active = object.value(QLatin1StringView("activeForm"));
    const bool active_ok = active.isUndefined() || active.isNull() || active.isString();
    if (!value.isObject() || !text.isString() || !status.isString() || !active_ok) {
        return std::nullopt;
    }
    AiTodoItem item{.text = text.toString(), .status = status.toString(), .active_form = {}};
    // The strict schema sends an empty present-tense form where the model has none.
    if (active.isString() && !active.toString().trimmed().isEmpty()) {
        item.active_form = active.toString();
    }
    return item;
}

}  // namespace

std::expected<QList<AiTodoItem>, QString> aiParseTodoWriteArguments(const QString& arguments_json) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(arguments_json.toUtf8(), &error);
    const QJsonValue array = document.object().value(QLatin1StringView("items"));
    if (error.error != QJsonParseError::NoError || !document.isObject() || !array.isArray()) {
        return refuse(QString(kInvalidTaskList));
    }
    QList<AiTodoItem> items;
    const QJsonArray entries = array.toArray();
    for (const auto& value : entries) {
        std::optional<AiTodoItem> item = parseItem(value);
        if (!item.has_value()) {
            return refuse(QString(kInvalidTaskList));
        }
        items.append(std::move(*item));
    }
    if (const auto valid = aiValidateTodoItems(items); !valid) {
        return std::unexpected(valid.error());
    }
    return items;
}

std::expected<void, QString> aiValidateTodoItems(const QList<AiTodoItem>& items) {
    if (items.size() > kAiMaxTodoItems) {
        return refuse(QStringLiteral("invalid task list: at most %1 tasks").arg(kAiMaxTodoItems));
    }
    for (const AiTodoItem& item : items) {
        if (!fitsText(item.text) ||
            (item.active_form.has_value() && !fitsText(*item.active_form))) {
            return refuse(QStringLiteral("invalid task list: every task needs a text of 1 to %1 "
                                         "characters")
                              .arg(kAiTodoTextMaxChars));
        }
        if (!isKnownStatus(item.status)) {
            return refuse(QStringLiteral("invalid task list: status '%1' is not pending, "
                                         "inProgress or completed")
                              .arg(item.status));
        }
    }
    return {};
}

QString aiTodoWriteSummary(qsizetype count) {
    return QStringLiteral("%1 tasks").arg(count);
}

std::expected<AiTodoChangedEvent, QString> AiTodoState::replace(const QList<AiTodoItem>& items) {
    if (const auto valid = aiValidateTodoItems(items); !valid) {
        return std::unexpected(valid.error());
    }
    m_items = items;
    return AiTodoChangedEvent{.items = m_items};
}

}  // namespace sak::ai
