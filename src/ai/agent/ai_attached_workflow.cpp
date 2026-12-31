// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_attached_workflow.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kWorkflowIdKey{"workflow_id"};
constexpr QLatin1StringView kInputValuesKey{"input_values"};
/// An attached workflow starts with no input values: a required input is asked as a card.
constexpr QLatin1StringView kNoInputValues{"{}"};
/// workflow_id and input_values, nothing else.
constexpr qsizetype kAttachedWorkflowArgumentCount = 2;

}  // namespace

OpenAIFunctionCall aiAttachedWorkflowCall(const QString& call_id, const QString& flow_id) {
    // The tool's own schema: the catalog id, and the input values as a JSON object in a string.
    // The run's intent is never an argument: the family reads the turn's user message.
    const QJsonObject arguments{
        {QString(kWorkflowIdKey), flow_id},
        {QString(kInputValuesKey), QString(kNoInputValues)},
    };
    return OpenAIFunctionCall{
        .call_id = call_id,
        .name = QString(kAiRunWorkflowToolName),
        .arguments_json =
            QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact)),
    };
}

AiHostCall aiAttachedWorkflowHostCall(const QString& call_id, const QString& flow_id) {
    return AiHostCall{
        .call = aiAttachedWorkflowCall(call_id, flow_id),
        .delivery = AiHostCallDelivery::HostNote,
        .lead_in = AiHostCallLeadIn::AttachedWorkflow,
    };
}

std::optional<QString> aiAttachedWorkflowId(const OpenAIFunctionCall& call) {
    if (call.name != kAiRunWorkflowToolName || call.call_id.trimmed().isEmpty()) {
        return std::nullopt;
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(call.arguments_json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const QJsonObject arguments = document.object();
    const QJsonValue flow_id = arguments.value(kWorkflowIdKey);
    const QJsonValue inputs = arguments.value(kInputValuesKey);
    if (arguments.size() != kAttachedWorkflowArgumentCount || !flow_id.isString() ||
        flow_id.toString().trimmed().isEmpty() || !inputs.isString() ||
        inputs.toString() != kNoInputValues) {
        return std::nullopt;
    }
    return flow_id.toString();
}

}  // namespace sak::ai
