// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_wire_anthropic.h"

#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_model_call_id.h"
#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_wire_chat.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_model_wire_shared.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr auto kWirePathField = "wire_path";
constexpr auto kVersionField = "anthropic_version";
constexpr auto kReasoningFormat = "anthropic";
constexpr auto kThinkingType = "thinking";
constexpr auto kRedactedThinkingType = "redacted_thinking";

/// The image types the Messages API takes (platform.claude.com vision docs; prior research).
constexpr std::array kImageMediaTypes{
    QLatin1StringView("image/jpeg"),
    QLatin1StringView("image/png"),
    QLatin1StringView("image/gif"),
    QLatin1StringView("image/webp"),
};

// ======================================================================================
// Encode
// ======================================================================================

QJsonObject textBlock(const QString& text) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("text")},
        {QStringLiteral("text"), text},
    };
}

/// The captured breakpoint (tests/fixtures/ai_vendors/anthropic/08-cache-call-1.json): ephemeral,
/// whose lifetime is Anthropic's default of five minutes.
QJsonObject cacheBreakpoint() {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("ephemeral")}};
}

bool isThinkingBlock(const QJsonObject& block) {
    const QString type = block.value(QStringLiteral("type")).toString();
    return type == QLatin1String(kThinkingType) || type == QLatin1String(kRedactedThinkingType);
}

QString anthropicRefusal(const OpenAIResponseRequest& request,
                         const ModelVendorPreset& vendor,
                         const QString& model) {
    if (vendor.family != ModelWireFamily::Anthropic) {
        return QStringLiteral("Vendor %1 does not use the Anthropic Messages wire").arg(vendor.id);
    }
    if (!vendor.row.value(QLatin1StringView(kWirePathField)).toString().startsWith(u'/')) {
        return QStringLiteral("Vendor %1 names no Messages path").arg(vendor.id);
    }
    if (vendor.row.value(QLatin1StringView(kVersionField)).toString().isEmpty()) {
        return QStringLiteral("Vendor %1 names no Anthropic API version").arg(vendor.id);
    }
    // Anthropic keeps no conversation: the history is replayed instead (plan 4.2).
    if (!request.previous_response_id.trimmed().isEmpty()) {
        return QStringLiteral(
                   "Vendor %1 keeps no conversation, so a previous response cannot be continued")
            .arg(vendor.id);
    }
    if (model.trimmed().isEmpty()) {
        return QStringLiteral("The model is empty");
    }
    if (request.enable_web_search) {
        return QStringLiteral("Web search is not available with %1").arg(vendor.label);
    }
    return {};
}

/// The effort this request thinks at: one the model is known to take (catalogue or preset); empty
/// sends no thinking and no effort, so the model's own default applies (an unknown model, "none",
/// or an effort it does not list).
QString thinkingEffort(const OpenAIResponseRequest& request,
                       const ModelVendorPreset& vendor,
                       const QString& model) {
    QString effort = request.reasoning_effort.trimmed().toLower();
    const std::optional<QStringList> levels =
        ModelCapabilityRecord::fromVendorRow(vendor, model).effort_levels.value;
    if (effort.isEmpty() || !levels.has_value() || !levels->contains(effort)) {
        return {};
    }
    return effort;
}

/// The thinking type effort "none" sends for a model whose record names its own off form (the
/// Sonnet 5.x row facts: "between_tools", which Anthropic named when it refused {type: "disabled"}
/// in the live run of 2026-11-19); empty sends nothing, so the model's default applies.
QString thinkingOffType(const OpenAIResponseRequest& request,
                        const ModelVendorPreset& vendor,
                        const QString& model) {
    if (request.reasoning_effort.trimmed().toLower() != QLatin1String("none")) {
        return {};
    }
    return ModelCapabilityRecord::fromVendorRow(vendor, model)
        .thinking_off_form.value.value_or(QString());
}

/// max_tokens: the request's cap, else the default, lowered to the model's own limit when that is
/// known to be lower.
int maxTokensFor(const OpenAIResponseRequest& request,
                 const ModelVendorPreset& vendor,
                 const QString& model) {
    if (request.max_output_tokens > 0) {
        return request.max_output_tokens;
    }
    const std::optional<qint64> limit =
        ModelCapabilityRecord::fromVendorRow(vendor, model).max_output_tokens.value;
    if (limit.has_value() && *limit < kAnthropicDefaultMaxTokens) {
        return static_cast<int>(*limit);
    }
    return kAnthropicDefaultMaxTokens;
}

/// A replayed reasoning item as the thinking block it was: only Anthropic's own, and only a
/// signed thinking block or a redacted one, exactly as it came.
std::optional<QJsonObject> thinkingBlockOf(const QJsonObject& opaque) {
    const QString content = modelReasoningContent(opaque, QString::fromLatin1(kReasoningFormat));
    QJsonObject block = QJsonDocument::fromJson(content.toUtf8()).object();
    const QString type = block.value(QStringLiteral("type")).toString();
    const bool signed_thinking = type == QLatin1String(kThinkingType) &&
                                 block.value(QStringLiteral("thinking")).isString() &&
                                 !block.value(QStringLiteral("signature")).toString().isEmpty();
    const bool redacted = type == QLatin1String(kRedactedThinkingType) &&
                          !block.value(QStringLiteral("data")).toString().isEmpty();
    if (!signed_thinking && !redacted) {
        return std::nullopt;
    }
    return block;
}

QJsonObject toolResultBlock(const QString& call_id, const QString& output) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("tool_result")},
        {
            QStringLiteral("tool_use_id"),
            nativeCallId(call_id, ModelCallIdFormat::Anthropic),
        },
        {QStringLiteral("content"), output},
    };
}

/// The messages being built: consecutive turns of one role merge into one message, and an
/// assistant turn's thinking leads its other blocks (Anthropic requires both).
class AnthropicMessages {
public:
    AnthropicMessages(const QVector<OpenAIHistoryItem>& history, bool replay_thinking)
        : m_replay_thinking(replay_thinking) {
        for (const OpenAIHistoryItem& item : history) {
            if (item.type == OpenAIHistoryItem::Type::FunctionCall) {
                m_calls.insert(item.call_id);
            }
        }
    }

    /// One replayed item; the reason when it cannot be sent.
    [[nodiscard]] QString addHistory(const OpenAIHistoryItem& item) {
        switch (item.type) {
        case OpenAIHistoryItem::Type::UserMessage:
            addUser({textBlock(item.text)});
            return {};
        case OpenAIHistoryItem::Type::AssistantMessage:
            m_rest.append(textBlock(item.text));
            return {};
        case OpenAIHistoryItem::Type::FunctionCall:
            return addCall(item);
        case OpenAIHistoryItem::Type::FunctionOutput:
            addUser({toolResultBlock(item.call_id, item.output)});
            return {};
        case OpenAIHistoryItem::Type::Reasoning:
            addThinking(item.opaque);
            return {};
        }
        return QStringLiteral("A history item has an unknown type");
    }

    /// A tool result for this turn; refused unless its call is in the replayed history.
    [[nodiscard]] bool addOutput(const OpenAIFunctionOutput& output) {
        if (!m_calls.contains(output.call_id)) {
            return false;
        }
        addUser({toolResultBlock(output.call_id, output.output)});
        return true;
    }

    void addUser(const QJsonArray& blocks) {
        flushAssistant();
        append(QStringLiteral("user"), blocks);
    }

    /// Every message, the last block of the last one carrying the rolling cache breakpoint.
    [[nodiscard]] QJsonArray take() {
        flushAssistant();
        markLastCacheableBlock();
        return std::exchange(m_messages, {});
    }

private:
    QString addCall(const OpenAIHistoryItem& item) {
        const std::optional<QJsonObject> input = toolArgumentsObject(item.arguments_json);
        if (!input.has_value()) {
            return QStringLiteral("The replayed call %1 has arguments that are not a JSON object")
                .arg(item.call_id);
        }
        m_rest.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("tool_use")},
            {
                QStringLiteral("id"),
                nativeCallId(item.call_id, ModelCallIdFormat::Anthropic),
            },
            {QStringLiteral("name"), item.name},
            {QStringLiteral("input"), *input},
        });
        return {};
    }

    /// Signed thinking goes back only while this request thinks (as in prior research: off, it
    /// is dropped); an item that is not Anthropic's own thinking is never sent.
    void addThinking(const QJsonObject& opaque) {
        if (!m_replay_thinking) {
            return;
        }
        if (const std::optional<QJsonObject> block = thinkingBlockOf(opaque); block.has_value()) {
            m_thinking.append(*block);
        }
    }

    void flushAssistant() {
        if (m_thinking.isEmpty() && m_rest.isEmpty()) {
            return;
        }
        QJsonArray blocks = std::exchange(m_thinking, {});
        for (const QJsonValue block : std::exchange(m_rest, {})) {
            blocks.append(block);
        }
        append(QStringLiteral("assistant"), blocks);
    }

    void append(const QString& role, const QJsonArray& blocks) {
        if (!m_messages.isEmpty()) {
            QJsonObject last = m_messages.last().toObject();
            if (last.value(QStringLiteral("role")).toString() == role) {
                QJsonArray content = last.value(QStringLiteral("content")).toArray();
                for (const QJsonValue block : blocks) {
                    content.append(block);
                }
                last.insert(QStringLiteral("content"), content);
                m_messages.replace(m_messages.size() - 1, last);
                return;
            }
        }
        m_messages.append(
            QJsonObject{{QStringLiteral("role"), role}, {QStringLiteral("content"), blocks}});
    }

    /// Signed thinking takes no breakpoint, so the last other block of the last message does.
    void markLastCacheableBlock() {
        if (m_messages.isEmpty()) {
            return;
        }
        QJsonObject last = m_messages.last().toObject();
        QJsonArray content = last.value(QStringLiteral("content")).toArray();
        for (qsizetype index = content.size() - 1; index >= 0; --index) {
            QJsonObject block = content.at(index).toObject();
            if (isThinkingBlock(block)) {
                continue;
            }
            block.insert(QStringLiteral("cache_control"), cacheBreakpoint());
            content.replace(index, block);
            last.insert(QStringLiteral("content"), content);
            m_messages.replace(m_messages.size() - 1, last);
            return;
        }
    }

    bool m_replay_thinking{false};
    QSet<QString> m_calls;
    QJsonArray m_thinking;
    QJsonArray m_rest;
    QJsonArray m_messages;
};

/// One attachment as a content block; empty with @p refusal set when Anthropic cannot take it.
QJsonObject attachmentBlock(const OpenAIInputAttachment& attachment, QString* refusal) {
    const auto source = [](const ModelInlineData& data) {
        return QJsonObject{
            {QStringLiteral("type"), QStringLiteral("base64")},
            {QStringLiteral("media_type"), data.media_type},
            {QStringLiteral("data"), data.base64},
        };
    };
    switch (attachment.type) {
    case OpenAIInputAttachment::Type::Text:
        return textBlock(attachmentContextText(attachment));
    case OpenAIInputAttachment::Type::Image: {
        const std::optional<ModelInlineData> image = parseModelDataUrl(attachment.image_url);
        const auto is_taken = [&image](QLatin1StringView type) {
            return image->media_type == type;
        };
        if (image.has_value() && std::ranges::any_of(kImageMediaTypes, is_taken)) {
            return QJsonObject{
                {QStringLiteral("type"), QStringLiteral("image")},
                {QStringLiteral("source"), source(*image)},
            };
        }
        *refusal =
            QStringLiteral("%1 cannot be sent: Anthropic takes JPEG, PNG, GIF or WebP images")
                .arg(attachmentName(attachment));
        return {};
    }
    case OpenAIInputAttachment::Type::File:
        if (const std::optional<ModelInlineData> pdf = pdfAttachmentData(attachment)) {
            return QJsonObject{
                {QStringLiteral("type"), QStringLiteral("document")},
                {QStringLiteral("source"), source(*pdf)},
            };
        }
        break;
    }
    *refusal = QStringLiteral("%1 cannot be sent: Anthropic takes PDF documents only")
                   .arg(attachmentName(attachment));
    return {};
}

/// The turn's own blocks: its attachments, then its text (Anthropic's guidance puts documents and
/// images before the question; S.A.K.'s 2026-09 backend did the same).
std::expected<QJsonArray, QString> turnBlocks(const OpenAIResponseRequest& request) {
    QJsonArray blocks;
    for (const OpenAIInputAttachment& attachment : request.attachments) {
        QString refusal;
        const QJsonObject block = attachmentBlock(attachment, &refusal);
        if (!refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        blocks.append(block);
    }
    if (!request.input.isEmpty()) {
        blocks.append(textBlock(request.input));
    }
    return blocks;
}

std::expected<QJsonArray, QString> anthropicMessages(const OpenAIResponseRequest& request,
                                                     bool replay_thinking) {
    AnthropicMessages builder(request.history, replay_thinking);
    for (const OpenAIHistoryItem& item : request.history) {
        if (const QString error = builder.addHistory(item); !error.isEmpty()) {
            return std::unexpected(error);
        }
    }
    for (const OpenAIFunctionOutput& output : request.function_outputs) {
        if (!builder.addOutput(output)) {
            return std::unexpected(
                QStringLiteral("Tool result %1 does not follow its call in the history")
                    .arg(output.call_id));
        }
    }
    for (const OpenAIInputMessage& message : request.untrusted_input_messages) {
        builder.addUser({textBlock(message.text)});
    }
    if (request.function_outputs.isEmpty() &&
        (!request.input.isEmpty() || !request.attachments.isEmpty())) {
        const std::expected<QJsonArray, QString> turn = turnBlocks(request);
        if (!turn) {
            return std::unexpected(turn.error());
        }
        builder.addUser(*turn);
    }
    return builder.take();
}

/// The local tools as Anthropic tools, with one call at a time asked for (plan 4.2).
void appendTools(QJsonObject* root,
                 const OpenAIResponseRequest& request,
                 const ModelWireQuirks& quirks) {
    const QJsonArray offered = offeredToolDefinitions(request);
    if (offered.isEmpty()) {
        return;  // an empty tool list is never sent (plan 4.6)
    }
    QJsonArray tools;
    for (const QJsonValue value : offered) {
        const QJsonObject tool = value.toObject();
        QJsonObject native{
            {QStringLiteral("name"), tool.value(QStringLiteral("name"))},
            {QStringLiteral("description"), tool.value(QStringLiteral("description"))},
            {QStringLiteral("input_schema"), tool.value(QStringLiteral("parameters"))},
        };
        if (quirks.supports_strict_tools && tool.contains(QStringLiteral("strict"))) {
            native.insert(QStringLiteral("strict"), tool.value(QStringLiteral("strict")));
        }
        tools.append(native);
    }
    root->insert(QStringLiteral("tools"), tools);
    QJsonObject choice{{QStringLiteral("type"), QStringLiteral("auto")}};
    if (quirks.sends_parallel_tool_calls) {
        choice.insert(QStringLiteral("disable_parallel_tool_use"), true);
    }
    root->insert(QStringLiteral("tool_choice"), choice);
}

void appendSystemAndThinking(QJsonObject* root,
                             const OpenAIResponseRequest& request,
                             const QString& effort,
                             const QString& off_type) {
    if (!request.instructions.isEmpty()) {
        QJsonObject system = textBlock(request.instructions);
        system.insert(QStringLiteral("cache_control"), cacheBreakpoint());
        root->insert(QStringLiteral("system"), QJsonArray{system});
    }
    if (!off_type.isEmpty()) {
        root->insert(QStringLiteral("thinking"), QJsonObject{{QStringLiteral("type"), off_type}});
        return;
    }
    if (!effort.isEmpty()) {
        // The captured form: tests/fixtures/ai_vendors/anthropic/06-thinking-tool-call-stream.json.
        root->insert(QStringLiteral("thinking"),
                     QJsonObject{{QStringLiteral("type"), QStringLiteral("adaptive")}});
        root->insert(QStringLiteral("output_config"),
                     QJsonObject{{QStringLiteral("effort"), effort}});
    }
}

// ======================================================================================
// Decode
// ======================================================================================

struct AnthropicBlock {
    QString type;
    QString text;
    QString signature;
    QString data;
    QString id;
    QString name;
    QString input;
    /// A whole body's tool_use input, or a start event's non-empty one.
    QString start_input;
    bool stopped{false};
};

/// A usage object as canonical counts; all zero (unknown) when a headline count is missing or
/// any count is not one. Input is every input token: fresh, read from the cache and written to it.
TokenUsage anthropicUsage(const QJsonObject& usage) {
    TokenUsage out;
    const std::optional<qint64> input =
        modelTokenCount(usage.value(QStringLiteral("input_tokens")));
    const std::optional<qint64> output =
        modelTokenCount(usage.value(QStringLiteral("output_tokens")));
    const std::optional<qint64> written =
        modelTokenCountOrZero(usage.value(QStringLiteral("cache_creation_input_tokens")));
    const std::optional<qint64> read =
        modelTokenCountOrZero(usage.value(QStringLiteral("cache_read_input_tokens")));
    const std::optional<qint64> thinking =
        modelTokenCountOrZero(usage.value(QStringLiteral("output_tokens_details"))
                                  .toObject()
                                  .value(QStringLiteral("thinking_tokens")));
    if (!input || !output || !written || !read || !thinking) {
        return out;
    }
    out.input_tokens = *input + *written + *read;
    out.cached_input_tokens = *read;
    out.cache_write_tokens = *written;
    out.output_tokens = *output;
    out.reasoning_tokens = *thinking;
    out.total_tokens = out.input_tokens + out.output_tokens;
    return out;
}

QString streamErrorText(const QJsonObject& event) {
    const QString text = ChatWire::extractApiError(QJsonDocument(event).toJson());
    return QStringLiteral("The model's stream reported an error: %1")
        .arg(text.isEmpty() ? QStringLiteral("no message") : text);
}

/// Why a stop_reason is not a completed answer; empty when it is.
QString stopRefusal(const QString& stop_reason) {
    if (stop_reason == QLatin1String("end_turn") || stop_reason == QLatin1String("tool_use") ||
        stop_reason == QLatin1String("stop_sequence")) {
        return {};
    }
    if (stop_reason.isEmpty()) {
        return QStringLiteral("The model's response ended before it completed");
    }
    if (stop_reason == QLatin1String("max_tokens")) {
        return QStringLiteral("The model's answer was cut off at its output limit");
    }
    if (stop_reason == QLatin1String("refusal")) {
        return QStringLiteral("The model declined to answer (stop_reason: refusal)");
    }
    return QStringLiteral("The model's response did not complete (stop_reason: %1)")
        .arg(stop_reason);
}

/// Everything a Messages answer streams (or one body holds), checked when it ends.
class AnthropicAccumulator {
public:
    [[nodiscard]] std::expected<void, QString> take(const QJsonObject& event,
                                                    QStringList* text_deltas) {
        const QString type = event.value(QStringLiteral("type")).toString();
        if (m_stopped) {
            return std::unexpected(
                QStringLiteral("The model's stream continued after its final event"));
        }
        if (type == QLatin1String("message_start")) {
            return messageStart(event.value(QStringLiteral("message")).toObject());
        }
        if (type == QLatin1String("content_block_start")) {
            return blockStart(event.value(QStringLiteral("index")),
                              event.value(QStringLiteral("content_block")).toObject());
        }
        if (type == QLatin1String("content_block_delta")) {
            return blockDelta(event, text_deltas);
        }
        if (type == QLatin1String("content_block_stop")) {
            return blockStop(event.value(QStringLiteral("index")));
        }
        if (type == QLatin1String("message_delta")) {
            return messageDelta(event);
        }
        if (type == QLatin1String("message_stop")) {
            m_stopped = true;
            return {};
        }
        if (type == QLatin1String("error")) {
            return std::unexpected(streamErrorText(event));
        }
        return {};  // ping, and event types Anthropic adds later (its versioning policy)
    }

    /// A whole (non-streamed) message: its blocks, its stop reason and its usage at once.
    [[nodiscard]] std::expected<void, QString> takeMessage(const QJsonObject& message) {
        if (auto started = messageStart(message); !started) {
            return started;
        }
        const QJsonArray content = message.value(QStringLiteral("content")).toArray();
        for (qsizetype index = 0; index < content.size(); ++index) {
            if (auto block = blockStart(QJsonValue(index), content.at(index).toObject()); !block) {
                return block;
            }
        }
        m_stop_reason = message.value(QStringLiteral("stop_reason")).toString();
        m_stopped = true;
        return {};
    }

    [[nodiscard]] bool isComplete() const noexcept { return m_stopped; }

    /// The answer, or why there is none. With @p accept_output_limited, an answer cut off at its
    /// output limit (max_tokens) is its text so far with output_limited set and no tool call.
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> finish(
        bool accept_output_limited = false) const {
        if (accept_output_limited && m_started && m_stopped &&
            m_stop_reason == QLatin1String("max_tokens")) {
            return outputLimited();
        }
        return completeAnswer();
    }

    /// The answer, refused unless it completed (every caller's rule but the engine's opt-in).
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> completeAnswer() const {
        if (!m_started || !m_stopped) {
            return std::unexpected(
                QStringLiteral("The model's response ended before it completed"));
        }
        if (const QString refusal = stopRefusal(m_stop_reason); !refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        OpenAIResponseResult result;
        result.id = m_id;
        result.usage = anthropicUsage(m_usage);
        for (const AnthropicBlock& block : m_blocks) {
            if (auto taken = takeBlock(block, &result); !taken) {
                return std::unexpected(taken.error());
            }
        }
        if (m_stop_reason == QLatin1String("tool_use") && result.function_calls.isEmpty()) {
            return std::unexpected(
                QStringLiteral("The model said it called a tool but sent no call"));
        }
        if (result.output_text.trimmed().isEmpty() && result.function_calls.isEmpty()) {
            return std::unexpected(QStringLiteral("The model's response had no output text"));
        }
        return result;
    }

private:
    /// The text blocks so far, with output_limited set; a tool_use block, cut short or not, is
    /// dropped.
    [[nodiscard]] OpenAIResponseResult outputLimited() const {
        OpenAIResponseResult result;
        result.id = m_id;
        result.usage = anthropicUsage(m_usage);
        for (const AnthropicBlock& block : m_blocks) {
            if (block.type == QLatin1String("text")) {
                result.output_text += block.text;
            }
        }
        result.output_limited = true;
        return result;
    }

    std::expected<void, QString> messageStart(const QJsonObject& message) {
        m_started = true;
        m_id = message.value(QStringLiteral("id")).toString();
        mergeUsage(message.value(QStringLiteral("usage")).toObject());
        return {};
    }

    void mergeUsage(const QJsonObject& usage) {
        for (auto it = usage.constBegin(); it != usage.constEnd(); ++it) {
            m_usage.insert(it.key(), it.value());
        }
    }

    std::expected<void, QString> blockStart(const QJsonValue& index_value,
                                            const QJsonObject& content) {
        const std::optional<qint64> index = modelTokenCount(index_value);
        if (!index.has_value() || m_blocks.contains(*index)) {
            return std::unexpected(
                QStringLiteral("The model's stream began a block it cannot place"));
        }
        if (m_blocks.size() >= kAnthropicMaxBlocks) {
            return std::unexpected(
                QStringLiteral("The model's answer has more blocks than the limit"));
        }
        AnthropicBlock block;
        block.type = content.value(QStringLiteral("type")).toString();
        const QString text_field = block.type == QLatin1String(kThinkingType)
                                       ? QStringLiteral("thinking")
                                       : QStringLiteral("text");
        block.text = content.value(text_field).toString();
        block.signature = content.value(QStringLiteral("signature")).toString();
        block.data = content.value(QStringLiteral("data")).toString();
        block.id = content.value(QStringLiteral("id")).toString();
        block.name = content.value(QStringLiteral("name")).toString();
        const QJsonObject input = content.value(QStringLiteral("input")).toObject();
        if (!input.isEmpty()) {
            block.start_input =
                QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact));
        }
        m_blocks.insert(*index, block);
        return {};
    }

    /// The started, unstopped block @p index_value names; null when there is none.
    AnthropicBlock* openBlock(const QJsonValue& index_value) {
        const std::optional<qint64> index = modelTokenCount(index_value);
        if (!index.has_value()) {
            return nullptr;
        }
        const auto found = m_blocks.find(*index);
        if (found == m_blocks.end()) {
            return nullptr;
        }
        AnthropicBlock* block = &found.value();
        return block->stopped ? nullptr : block;
    }

    std::expected<void, QString> blockDelta(const QJsonObject& event, QStringList* text_deltas) {
        AnthropicBlock* block = openBlock(event.value(QStringLiteral("index")));
        if (block == nullptr) {
            return std::unexpected(
                QStringLiteral("The model's stream continued a block it had not begun"));
        }
        const QJsonObject delta = event.value(QStringLiteral("delta")).toObject();
        const QString type = delta.value(QStringLiteral("type")).toString();
        if (type.isEmpty()) {
            return std::unexpected(QStringLiteral("The model's stream sent a delta of no type"));
        }
        if (!knownDelta(type)) {
            return {};  // a delta type Anthropic adds later (citations_delta, ...)
        }
        if (!deltaFits(block->type, type)) {
            return std::unexpected(
                QStringLiteral("The model's stream sent a block a delta it cannot hold"));
        }
        return applyDelta(block, type, delta, text_deltas);
    }

    [[nodiscard]] static bool knownDelta(const QString& type) {
        return type == QLatin1String("text_delta") || type == QLatin1String("input_json_delta") ||
               type == QLatin1String("thinking_delta") || type == QLatin1String("signature_delta");
    }

    /// True when a delta of @p delta_type belongs in a block of @p block_type.
    [[nodiscard]] static bool deltaFits(const QString& block_type, const QString& delta_type) {
        if (delta_type == QLatin1String("text_delta")) {
            return block_type == QLatin1String("text");
        }
        if (delta_type == QLatin1String("input_json_delta")) {
            return block_type == QLatin1String("tool_use");
        }
        return (delta_type == QLatin1String("thinking_delta") ||
                delta_type == QLatin1String("signature_delta")) &&
               block_type == QLatin1String(kThinkingType);
    }

    static std::expected<void, QString> applyDelta(AnthropicBlock* block,
                                                   const QString& type,
                                                   const QJsonObject& delta,
                                                   QStringList* text_deltas) {
        if (type == QLatin1String("text_delta")) {
            const QString text = delta.value(QStringLiteral("text")).toString();
            block->text += text;
            if (!text.isEmpty()) {
                text_deltas->append(text);
            }
        } else if (type == QLatin1String("input_json_delta")) {
            block->input += delta.value(QStringLiteral("partial_json")).toString();
            if (block->input.size() > kAnthropicMaxArgumentChars) {
                return std::unexpected(
                    QStringLiteral("A tool call's arguments are longer than %1 characters")
                        .arg(kAnthropicMaxArgumentChars));
            }
        } else if (type == QLatin1String("thinking_delta")) {
            block->text += delta.value(QStringLiteral("thinking")).toString();
        } else {
            block->signature += delta.value(QStringLiteral("signature")).toString();
        }
        return {};
    }

    std::expected<void, QString> blockStop(const QJsonValue& index_value) {
        AnthropicBlock* block = openBlock(index_value);
        if (block == nullptr) {
            return std::unexpected(
                QStringLiteral("The model's stream ended a block it had not begun"));
        }
        block->stopped = true;
        return {};
    }

    std::expected<void, QString> messageDelta(const QJsonObject& event) {
        const QString stop = event.value(QStringLiteral("delta"))
                                 .toObject()
                                 .value(QStringLiteral("stop_reason"))
                                 .toString();
        if (!stop.isEmpty()) {
            m_stop_reason = stop;
        }
        mergeUsage(event.value(QStringLiteral("usage")).toObject());
        return {};
    }

    /// One finished block into the result: text, a validated call, or signed thinking kept for
    /// replay (as the vendor's own reasoning item).
    static std::expected<void, QString> takeBlock(const AnthropicBlock& block,
                                                  OpenAIResponseResult* result) {
        if (block.type == QLatin1String("text")) {
            result->output_text += block.text;
        } else if (block.type == QLatin1String("tool_use")) {
            return takeCall(block, result);
        } else if (block.type == QLatin1String(kThinkingType) && !block.signature.isEmpty()) {
            const QJsonObject native{
                {QStringLiteral("type"), QString::fromLatin1(kThinkingType)},
                {QStringLiteral("thinking"), block.text},
                {QStringLiteral("signature"), block.signature},
            };
            result->reasoning_items.append(reasoningItem(native));
        } else if (block.type == QLatin1String(kRedactedThinkingType) && !block.data.isEmpty()) {
            const QJsonObject native{
                {
                    QStringLiteral("type"),
                    QString::fromLatin1(kRedactedThinkingType),
                },
                {QStringLiteral("data"), block.data},
            };
            result->reasoning_items.append(reasoningItem(native));
        }
        return {};
    }

    static QJsonObject reasoningItem(const QJsonObject& native) {
        return modelReasoningItem(QString::fromLatin1(kReasoningFormat),
                                  QString::fromUtf8(
                                      QJsonDocument(native).toJson(QJsonDocument::Compact)));
    }

    static std::expected<void, QString> takeCall(const AnthropicBlock& block,
                                                 OpenAIResponseResult* result) {
        if (block.id.isEmpty() || block.name.isEmpty()) {
            return std::unexpected(QStringLiteral(
                "The model's response contained a function call missing its id or name"));
        }
        const QString arguments = block.input.isEmpty() ? block.start_input : block.input;
        const std::optional<QJsonObject> input = toolArgumentsObject(arguments);
        if (!input.has_value()) {
            return std::unexpected(
                QStringLiteral("The model's response contained a function call whose arguments "
                               "are not a JSON object"));
        }
        result->function_calls.append({
            .call_id = block.id,
            .name = block.name,
            .arguments_json =
                QString::fromUtf8(QJsonDocument(*input).toJson(QJsonDocument::Compact)),
        });
        return {};
    }

    bool m_started{false};
    bool m_stopped{false};
    QString m_id;
    QString m_stop_reason;
    QJsonObject m_usage;
    QMap<qint64, AnthropicBlock> m_blocks;
};

class AnthropicStreamAssembler final : public IModelStreamAssembler {
public:
    std::expected<void, QString> feed(const SseEvent& event, QStringList* text_deltas) override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        const QByteArray data = event.data.trimmed();
        if (data.isEmpty()) {
            return {};
        }
        const std::expected<QJsonObject, QString> object =
            modelJsonObject(data, QStringLiteral("stream event"));
        if (!object) {
            return fail(object.error());
        }
        if (auto taken = m_accumulator.take(*object, text_deltas); !taken) {
            return fail(taken.error());
        }
        return {};
    }

    [[nodiscard]] bool isComplete() const noexcept override {
        return m_accumulator.isComplete() && m_error.isEmpty();
    }

    std::expected<OpenAIResponseResult, QString> finish() override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        std::expected<OpenAIResponseResult, QString> result =
            m_accumulator.finish(acceptsOutputLimited());
        if (!result) {
            return fail(result.error());
        }
        return result;
    }

private:
    std::unexpected<QString> fail(const QString& reason) {
        m_error = reason;
        return std::unexpected(reason);
    }

    AnthropicAccumulator m_accumulator;
    QString m_error;
};

}  // namespace

std::expected<ModelWireHttpRequest, QString> AnthropicWire::encode(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const QString& model,
    const ModelWireOptions& options) const {
    if (const QString refusal = anthropicRefusal(request, vendor, model); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    if (const QString invalid = ResponsesWire::requestError(request); !invalid.isEmpty()) {
        return std::unexpected(invalid);
    }
    const QString name = model.trimmed();
    const QString effort = thinkingEffort(request, vendor, name);
    const QString off_type = thinkingOffType(request, vendor, name);
    // Signed thinking goes back while the request thinks; between_tools still writes thinking
    // blocks between tool calls ("come back as thinking blocks"), so those go back too.
    const std::expected<QJsonArray, QString> messages =
        anthropicMessages(request, !effort.isEmpty() || !off_type.isEmpty());
    if (!messages) {
        return std::unexpected(messages.error());
    }
    if (messages->isEmpty()) {
        return std::unexpected(QStringLiteral("Message is empty"));
    }
    QJsonObject root{
        {QStringLiteral("model"), name},
        {QStringLiteral("max_tokens"), maxTokensFor(request, vendor, name)},
        {QStringLiteral("messages"), *messages},
    };
    appendSystemAndThinking(&root, request, effort, off_type);
    appendTools(&root, request, vendor.quirks);
    if (options.stream) {
        root.insert(QStringLiteral("stream"), true);
    }
    ModelWireHttpRequest http;
    http.method = QByteArrayLiteral("POST");
    http.path = vendor.row.value(QLatin1StringView(kWirePathField)).toString();
    http.headers = {
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
        {
            QByteArrayLiteral("Accept"),
            options.stream ? QByteArrayLiteral("text/event-stream")
                           : QByteArrayLiteral("application/json"),
        },
        {
            QByteArrayLiteral("anthropic-version"),
            vendor.row.value(QLatin1StringView(kVersionField)).toString().toLatin1(),
        },
    };
    http.body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return http;
}

std::expected<OpenAIResponseResult, QString> AnthropicWire::decode(const QByteArray& body) const {
    if (body.size() > kModelResponseMaxBodyBytes) {
        return std::unexpected(QStringLiteral("The model's answer is larger than its limit"));
    }
    if (const QString error = decodeApiError(body); !error.isEmpty()) {
        return std::unexpected(error);
    }
    const std::expected<QJsonObject, QString> message = modelJsonObject(body,
                                                                        QStringLiteral("answer"));
    if (!message) {
        return std::unexpected(message.error());
    }
    AnthropicAccumulator accumulator;
    if (auto taken = accumulator.takeMessage(*message); !taken) {
        return std::unexpected(taken.error());
    }
    return accumulator.finish();
}

std::unique_ptr<IModelStreamAssembler> AnthropicWire::streamAssembler() const {
    return std::make_unique<AnthropicStreamAssembler>();
}

ModelWireHttpRequest AnthropicWire::encodeModelsList(const ModelVendorPreset& vendor) const {
    ModelWireHttpRequest http = IModelWire::encodeModelsList(vendor);
    http.headers.append(
        std::pair{QByteArrayLiteral("anthropic-version"),
                  vendor.row.value(QLatin1StringView(kVersionField)).toString().toLatin1()});
    return http;
}

std::expected<QStringList, QString> AnthropicWire::decodeModelsList(const QByteArray& body) const {
    if (QJsonDocument::fromJson(body).object().value(QStringLiteral("has_more")).toBool()) {
        return std::unexpected(
            QStringLiteral("Anthropic's model list has more pages than S.A.K. reads"));
    }
    QString error;
    QStringList models = ResponsesWire::parseModelsList(body, &error);
    if (!error.isEmpty()) {
        return std::unexpected(error);
    }
    return models;
}

QString AnthropicWire::decodeApiError(const QByteArray& body) const {
    return ChatWire::extractApiError(body);
}

}  // namespace sak::ai
