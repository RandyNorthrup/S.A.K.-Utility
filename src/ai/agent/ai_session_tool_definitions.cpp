// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_tool_definitions.h"

#include "sak/ai/agent/ai_observation_pack.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/agent/ai_todo_state.h"

#include <QJsonObject>
#include <QString>

namespace sak::ai {

namespace {

QJsonObject stringProperty(const QString& description = {}) {
    QJsonObject property{{QStringLiteral("type"), QStringLiteral("string")}};
    if (!description.isEmpty()) {
        property.insert(QStringLiteral("description"), description);
    }
    return property;
}

QJsonObject enumProperty(const QJsonArray& values, const QString& description = {}) {
    QJsonObject property = stringProperty(description);
    property.insert(QStringLiteral("enum"), values);
    return property;
}

/// A strict object: every property required, nothing else allowed.
QJsonObject strictObject(const QJsonObject& properties) {
    QJsonArray required;
    for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
        required.append(it.key());
    }
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), properties},
        {QStringLiteral("required"), required},
        {QStringLiteral("additionalProperties"), false},
    };
}

QJsonObject arrayOf(const QJsonObject& items) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), items},
    };
}

QJsonObject functionTool(const QString& name,
                         const QString& description,
                         const QJsonObject& properties) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("name"), name},
        {QStringLiteral("description"), description},
        {QStringLiteral("parameters"), strictObject(properties)},
        {QStringLiteral("strict"), true},
    };
}

QJsonObject askUserTool() {
    const QJsonObject described =
        stringProperty(QStringLiteral("One line on what the choice means; empty when obvious"));
    const QJsonObject option = strictObject({
        {QStringLiteral("label"), stringProperty(QStringLiteral("What the user picks"))},
        {QStringLiteral("description"), described},
    });
    const QJsonArray modes{
        QString(kAiQuestionSelectionSingle),
        QString(kAiQuestionSelectionMultiple),
    };
    const QJsonObject selection = strictObject({
        {QStringLiteral("mode"), enumProperty(modes)},
    });
    const QJsonObject question = strictObject({
        {QStringLiteral("id"), stringProperty(QStringLiteral("Unique within this call"))},
        {QStringLiteral("header"), stringProperty(QStringLiteral("A short label, a few words"))},
        {QStringLiteral("question"), stringProperty()},
        {QStringLiteral("selection"), selection},
        {QStringLiteral("options"), arrayOf(option)},
    });
    return functionTool(
        QString(kAiAskUserToolName),
        QStringLiteral("Ask the technician one or more questions on a card in the chat and wait "
                       "for the answers. Use it only for a decision the technician must make "
                       "(which drive, which account, whether to keep their files); never to ask "
                       "for approval of a step, which S.A.K. asks for itself. The technician may "
                       "pick options, type their own answer, or decline."),
        {{QStringLiteral("questions"), arrayOf(question)}});
}

QJsonObject todoWriteTool() {
    const QJsonArray statuses{
        QString(kAiTodoStatusPending),
        QString(kAiTodoStatusInProgress),
        QString(kAiTodoStatusCompleted),
    };
    const QJsonObject active = stringProperty(
        QStringLiteral("Present-tense form shown while it is in progress; empty for none"));
    const QJsonObject item = strictObject({
        {QStringLiteral("text"), stringProperty()},
        {QStringLiteral("status"), enumProperty(statuses)},
        {QStringLiteral("activeForm"), active},
    });
    return functionTool(
        QString(kAiTodoWriteToolName),
        QStringLiteral("Replace the task list the technician sees while you work. Send the whole "
                       "list each time, in order, with each task's status."),
        {{QStringLiteral("items"), arrayOf(item)}});
}

}  // namespace

QJsonArray aiSessionToolDefinitions(bool offer_recall) {
    QJsonArray tools{askUserTool(), todoWriteTool()};
    if (offer_recall) {
        tools.append(aiRecallOutputDefinition());
    }
    return tools;
}

}  // namespace sak::ai
