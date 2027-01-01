// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_context_meter.h"

#include "sak/ai/ai_harness_constants.h"
#include "sak/ai/ai_local_tool_definitions.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace sak::ai {

namespace {

QByteArray compactJson(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

/// One history item as the wires dispatch it (its fields; the shape differs per wire, the size
/// barely does).
QByteArray historyItemBytes(const OpenAIHistoryItem& item) {
    QJsonObject object{
        {QStringLiteral("text"), item.text},
        {QStringLiteral("call_id"), item.call_id},
        {QStringLiteral("name"), item.name},
        {QStringLiteral("arguments"), item.arguments_json},
        {QStringLiteral("output"), item.output},
    };
    if (!item.opaque.isEmpty()) {
        object.insert(QStringLiteral("item"), item.opaque);
    }
    return compactJson(object);
}

qint64 attachmentTokens(const OpenAIInputAttachment& attachment) {
    return aiEstimateDispatchedTokens(attachment.text.toUtf8()) +
           aiEstimateDispatchedTokens(attachment.image_url.toUtf8()) +
           aiEstimateDispatchedTokens(attachment.file_data.toUtf8());
}

}  // namespace

QLatin1StringView aiContextPressure(qint64 used_tokens, qint64 window_tokens) {
    Q_ASSERT(window_tokens > 0);
    const double fraction = static_cast<double>(used_tokens) / static_cast<double>(window_tokens);
    if (fraction >= kAiContextPressureHigh) {
        return kAiContextPressureHighLevel;
    }
    return fraction >= kAiContextPressureMedium ? kAiContextPressureMediumLevel
                                                : kAiContextPressureLow;
}

std::optional<AiContextUsageEvent> aiContextUsage(qint64 used_tokens,
                                                  std::optional<qint64> window_tokens) {
    if (!window_tokens.has_value() || *window_tokens <= 0 || used_tokens < 0) {
        return std::nullopt;
    }
    return AiContextUsageEvent{
        .used_tokens = used_tokens,
        .window_tokens = *window_tokens,
        .pressure = QString(aiContextPressure(used_tokens, *window_tokens)),
    };
}

qint64 aiContextTokensAfter(const TokenUsage& usage) {
    return usage.input_tokens + usage.output_tokens;
}

qint64 aiEstimateDispatchedTokens(const QByteArray& utf8) {
    return (utf8.size() + kAiContextBytesPerToken - 1) / kAiContextBytesPerToken;
}

qint64 aiEstimateRequestTokens(const OpenAIResponseRequest& request) {
    qint64 tokens = aiEstimateDispatchedTokens(request.instructions.toUtf8()) +
                    aiEstimateDispatchedTokens(request.input.toUtf8());
    for (const OpenAIInputMessage& message : request.untrusted_input_messages) {
        tokens += aiEstimateDispatchedTokens(message.text.toUtf8());
    }
    for (const OpenAIHistoryItem& item : request.history) {
        tokens += aiEstimateDispatchedTokens(historyItemBytes(item));
    }
    for (const OpenAIFunctionOutput& output : request.function_outputs) {
        tokens += aiEstimateDispatchedTokens(output.call_id.toUtf8()) +
                  aiEstimateDispatchedTokens(output.output.toUtf8());
    }
    for (const OpenAIInputAttachment& attachment : request.attachments) {
        tokens += attachmentTokens(attachment);
    }
    if (request.enable_local_tools) {
        const QJsonArray tools = localToolDefinitions();
        for (const auto& tool : tools) {
            tokens += aiEstimateDispatchedTokens(compactJson(tool.toObject()));
        }
    }
    return tokens;
}

}  // namespace sak::ai
