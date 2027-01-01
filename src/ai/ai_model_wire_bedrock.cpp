// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_wire_bedrock.h"

#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_model_call_id.h"
#include "sak/ai/ai_model_wire_chat.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_model_wire_shared.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QMap>
#include <QSet>
#include <QUrl>

#include <optional>
#include <utility>

namespace sak::ai {

namespace {

/// The longest error text quoted from Bedrock (its messages are a sentence or two).
constexpr qsizetype kBedrockMaxErrorChars = 500;

/// Bedrock's image formats (the ImageBlock's format: png | jpeg | gif | webp).
QString bedrockImageFormat(const QString& media_type) {
    if (media_type == QLatin1StringView("image/png")) {
        return QStringLiteral("png");
    }
    if (media_type == QLatin1StringView("image/jpeg")) {
        return QStringLiteral("jpeg");
    }
    if (media_type == QLatin1StringView("image/gif")) {
        return QStringLiteral("gif");
    }
    if (media_type == QLatin1StringView("image/webp")) {
        return QStringLiteral("webp");
    }
    return {};
}

QString bedrockRefusal(const OpenAIResponseRequest& request,
                       const ModelVendorPreset& vendor,
                       const QString& model) {
    if (vendor.family != ModelWireFamily::BedrockConverse) {
        return QStringLiteral("Vendor %1 does not use the Bedrock Converse wire").arg(vendor.id);
    }
    // Bedrock keeps no conversation: the history is replayed instead (plan 4.2).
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

QJsonObject textBlock(const QString& text) {
    return QJsonObject{{QStringLiteral("text"), text}};
}

QJsonObject toolResultBlock(const QString& call_id, const QString& output) {
    return QJsonObject{
        {
            QStringLiteral("toolResult"),
            QJsonObject{
                {QStringLiteral("toolUseId"), nativeCallId(call_id, ModelCallIdFormat::Chat)},
                {QStringLiteral("content"), QJsonArray{textBlock(output)}},
            },
        },
    };
}

/// The messages being built: consecutive turns of one role merge into one message (Converse
/// requires alternating roles).
class BedrockMessages {
public:
    explicit BedrockMessages(const QVector<OpenAIHistoryItem>& history) {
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
            append(QStringLiteral("user"), {textBlock(item.text)});
            return {};
        case OpenAIHistoryItem::Type::AssistantMessage:
            append(QStringLiteral("assistant"), {textBlock(item.text)});
            return {};
        case OpenAIHistoryItem::Type::FunctionCall:
            return addCall(item);
        case OpenAIHistoryItem::Type::FunctionOutput:
            append(QStringLiteral("user"), {toolResultBlock(item.call_id, item.output)});
            return {};
        case OpenAIHistoryItem::Type::Reasoning:
            return {};  // no thinking is asked for, so none goes back
        }
        return QStringLiteral("A history item has an unknown type");
    }

    /// A tool result for this turn; refused unless its call is in the replayed history.
    [[nodiscard]] bool addOutput(const OpenAIFunctionOutput& output) {
        if (!m_calls.contains(output.call_id)) {
            return false;
        }
        append(QStringLiteral("user"), {toolResultBlock(output.call_id, output.output)});
        return true;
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

    [[nodiscard]] QJsonArray take() { return std::exchange(m_messages, {}); }

private:
    QString addCall(const OpenAIHistoryItem& item) {
        const std::optional<QJsonObject> input = toolArgumentsObject(item.arguments_json);
        if (!input.has_value()) {
            return QStringLiteral("The replayed call %1 has arguments that are not a JSON object")
                .arg(item.call_id);
        }
        append(QStringLiteral("assistant"),
               {
                   QJsonObject{
                       {
                           QStringLiteral("toolUse"),
                           QJsonObject{
                               {
                                   QStringLiteral("toolUseId"),
                                   nativeCallId(item.call_id, ModelCallIdFormat::Chat),
                               },
                               {QStringLiteral("name"), item.name},
                               {QStringLiteral("input"), *input},
                           },
                       },
                   },
               });
        return {};
    }

    QSet<QString> m_calls;
    QJsonArray m_messages;
};

QJsonObject bytesSource(const ModelInlineData& data) {
    return QJsonObject{{QStringLiteral("bytes"), data.base64}};
}

/// One attachment as a content block; empty with @p refusal set when Bedrock cannot take it.
/// @p documents numbers the documents: Converse wants each named, and the name may hold only
/// letters, digits, single spaces, hyphens, parentheses and brackets, so S.A.K. names them by
/// number rather than pass a file name through.
QJsonObject attachmentBlock(const OpenAIInputAttachment& attachment,
                            int* documents,
                            QString* refusal) {
    switch (attachment.type) {
    case OpenAIInputAttachment::Type::Text:
        return textBlock(attachmentContextText(attachment));
    case OpenAIInputAttachment::Type::Image: {
        const std::optional<ModelInlineData> image = parseModelDataUrl(attachment.image_url);
        const QString format = image.has_value() ? bedrockImageFormat(image->media_type)
                                                 : QString();
        if (image.has_value() && !format.isEmpty()) {
            return QJsonObject{
                {
                    QStringLiteral("image"),
                    QJsonObject{
                        {QStringLiteral("format"), format},
                        {QStringLiteral("source"), bytesSource(*image)},
                    },
                },
            };
        }
        *refusal = QStringLiteral("%1 cannot be sent: Bedrock takes PNG, JPEG, GIF or WebP images")
                       .arg(attachmentName(attachment));
        return {};
    }
    case OpenAIInputAttachment::Type::File:
        if (const std::optional<ModelInlineData> pdf = pdfAttachmentData(attachment)) {
            ++*documents;
            return QJsonObject{
                {
                    QStringLiteral("document"),
                    QJsonObject{
                        {QStringLiteral("format"), QStringLiteral("pdf")},
                        {QStringLiteral("name"), QStringLiteral("Document %1").arg(*documents)},
                        {QStringLiteral("source"), bytesSource(*pdf)},
                    },
                },
            };
        }
        break;
    }
    *refusal = QStringLiteral("%1 cannot be sent: Bedrock takes PDF documents only")
                   .arg(attachmentName(attachment));
    return {};
}

/// The turn's own blocks: its attachments, then its text.
std::expected<QJsonArray, QString> turnBlocks(const OpenAIResponseRequest& request) {
    QJsonArray blocks;
    int documents = 0;
    for (const OpenAIInputAttachment& attachment : request.attachments) {
        QString refusal;
        const QJsonObject block = attachmentBlock(attachment, &documents, &refusal);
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

std::expected<QJsonArray, QString> bedrockMessages(const OpenAIResponseRequest& request) {
    BedrockMessages builder(request.history);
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
        builder.append(QStringLiteral("user"), {textBlock(message.text)});
    }
    if (request.function_outputs.isEmpty() &&
        (!request.input.isEmpty() || !request.attachments.isEmpty())) {
        const std::expected<QJsonArray, QString> turn = turnBlocks(request);
        if (!turn) {
            return std::unexpected(turn.error());
        }
        builder.append(QStringLiteral("user"), *turn);
    }
    return builder.take();
}

/// The local tools as toolSpec entries with toolChoice auto (an empty list is never sent).
void appendTools(QJsonObject* root, const OpenAIResponseRequest& request) {
    const QJsonArray offered = offeredToolDefinitions(request);
    if (offered.isEmpty()) {
        return;
    }
    QJsonArray tools;
    for (const QJsonValue value : offered) {
        const QJsonObject tool = value.toObject();
        tools.append(QJsonObject{
            {
                QStringLiteral("toolSpec"),
                QJsonObject{
                    {QStringLiteral("name"), tool.value(QStringLiteral("name"))},
                    {QStringLiteral("description"), tool.value(QStringLiteral("description"))},
                    {
                        QStringLiteral("inputSchema"),
                        QJsonObject{
                            {QStringLiteral("json"), tool.value(QStringLiteral("parameters"))},
                        },
                    },
                },
            },
        });
    }
    root->insert(QStringLiteral("toolConfig"),
                 QJsonObject{
                     {QStringLiteral("tools"), tools},
                     {
                         QStringLiteral("toolChoice"),
                         QJsonObject{{QStringLiteral("auto"), QJsonObject{}}},
                     },
                 });
}

// ======================================================================================
// Decode
// ======================================================================================

struct BedrockBlock {
    /// "text", "toolUse" or another kind the answer carried (kept, never turned into output).
    QString kind;
    QString text;
    QString id;
    QString name;
    QString input;
    bool stopped{false};
};

/// Bedrock's usage (TokenUsage: inputTokens, outputTokens, cacheReadInputTokens,
/// cacheWriteInputTokens) as canonical counts; all zero (unknown) when a headline count is
/// missing or any count is not one. Input is every input token, cached and written included.
TokenUsage bedrockUsage(const QJsonObject& usage) {
    TokenUsage out;
    const std::optional<qint64> input = modelTokenCount(usage.value(QStringLiteral("inputTokens")));
    const std::optional<qint64> output =
        modelTokenCount(usage.value(QStringLiteral("outputTokens")));
    const std::optional<qint64> read =
        modelTokenCountOrZero(usage.value(QStringLiteral("cacheReadInputTokens")));
    const std::optional<qint64> written =
        modelTokenCountOrZero(usage.value(QStringLiteral("cacheWriteInputTokens")));
    if (!input || !output || !read || !written) {
        return out;
    }
    out.input_tokens = *input + *read + *written;
    out.cached_input_tokens = *read;
    out.cache_write_tokens = *written;
    out.output_tokens = *output;
    out.total_tokens = out.input_tokens + out.output_tokens;
    return out;
}

/// Why a stopReason is not a completed answer; empty when it is.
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
    if (stop_reason == QLatin1String("guardrail_intervened") ||
        stop_reason == QLatin1String("content_filtered")) {
        return QStringLiteral("Bedrock withheld the answer (stopReason: %1)").arg(stop_reason);
    }
    return QStringLiteral("The model's response did not complete (stopReason: %1)")
        .arg(stop_reason);
}

/// Everything a Converse answer streams (or one body holds), checked when it ends.
class BedrockAccumulator {
public:
    /// A whole (non-streamed) answer.
    [[nodiscard]] std::expected<void, QString> takeBody(const QJsonObject& root) {
        const QJsonObject message = root.value(QStringLiteral("output"))
                                        .toObject()
                                        .value(QStringLiteral("message"))
                                        .toObject();
        if (message.isEmpty()) {
            return std::unexpected(QStringLiteral("The model's answer carries no message"));
        }
        const QJsonArray content = message.value(QStringLiteral("content")).toArray();
        for (qsizetype index = 0; index < content.size(); ++index) {
            if (auto block = bodyBlock(index, content.at(index).toObject()); !block) {
                return block;
            }
        }
        m_started = true;
        m_stop_reason = root.value(QStringLiteral("stopReason")).toString();
        m_usage = root.value(QStringLiteral("usage")).toObject();
        m_stopped = true;
        return {};
    }

    /// One stream event: @p type is the event's :event-type, @p event its JSON payload.
    [[nodiscard]] std::expected<void, QString> takeEvent(const QString& type,
                                                         const QJsonObject& event,
                                                         QStringList* text_deltas) {
        if (m_metadata) {
            return std::unexpected(
                QStringLiteral("The model's stream continued after its final event"));
        }
        if (type == QLatin1String("metadata")) {
            m_metadata = m_stopped;
            m_usage = event.value(QStringLiteral("usage")).toObject();
            return {};
        }
        if (m_stopped) {
            return std::unexpected(
                QStringLiteral("The model's stream continued after its final event"));
        }
        if (type == QLatin1String("messageStart")) {
            m_started = true;
            return {};
        }
        if (type == QLatin1String("contentBlockStart")) {
            return blockStart(event);
        }
        if (type == QLatin1String("contentBlockDelta")) {
            return blockDelta(event, text_deltas);
        }
        if (type == QLatin1String("contentBlockStop")) {
            return blockStop(event);
        }
        if (type == QLatin1String("messageStop")) {
            m_stop_reason = event.value(QStringLiteral("stopReason")).toString();
            m_stopped = true;
            return {};
        }
        return {};  // event types AWS adds later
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
        result.usage = bedrockUsage(m_usage);
        if (auto taken = takeBlocks(&result); !taken) {
            return std::unexpected(taken.error());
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

    /// The text so far of an answer cut off at its output limit, output_limited set; every
    /// tool call of it is dropped.
    [[nodiscard]] OpenAIResponseResult outputLimited() const {
        OpenAIResponseResult partial;
        partial.usage = bedrockUsage(m_usage);
        for (const BedrockBlock& block : m_blocks) {
            if (block.kind == QLatin1String("text")) {
                partial.output_text += block.text;  // a toolUse block is dropped
            }
        }
        partial.output_limited = true;
        return partial;
    }

private:
    /// Every finished block into @p result: text, and each validated call (one bad call poisons
    /// the batch).
    std::expected<void, QString> takeBlocks(OpenAIResponseResult* result) const {
        for (const BedrockBlock& block : m_blocks) {
            if (block.kind == QLatin1String("text")) {
                result->output_text += block.text;
            } else if (block.kind == QLatin1String("toolUse")) {
                if (auto taken = takeCall(block, result); !taken) {
                    return taken;
                }
            }
        }
        return {};
    }

    std::expected<void, QString> place(qint64 index, const BedrockBlock& block) {
        if (m_blocks.contains(index)) {
            return std::unexpected(
                QStringLiteral("The model's stream began a block it cannot place"));
        }
        if (m_blocks.size() >= kBedrockMaxBlocks) {
            return std::unexpected(
                QStringLiteral("The model's answer has more blocks than the limit"));
        }
        m_blocks.insert(index, block);
        return {};
    }

    std::expected<void, QString> bodyBlock(qint64 index, const QJsonObject& content) {
        BedrockBlock block;
        if (content.contains(QStringLiteral("text"))) {
            block.kind = QStringLiteral("text");
            block.text = content.value(QStringLiteral("text")).toString();
        } else if (content.contains(QStringLiteral("toolUse"))) {
            const QJsonObject use = content.value(QStringLiteral("toolUse")).toObject();
            block.kind = QStringLiteral("toolUse");
            block.id = use.value(QStringLiteral("toolUseId")).toString();
            block.name = use.value(QStringLiteral("name")).toString();
            const QJsonValue input = use.value(QStringLiteral("input"));
            block.input = input.isObject()
                              ? QString::fromUtf8(
                                    QJsonDocument(input.toObject()).toJson(QJsonDocument::Compact))
                              : QStringLiteral("not an object");
        } else {
            block.kind = content.keys().value(0);  // reasoningContent and kinds AWS adds later
        }
        block.stopped = true;
        return place(index, block);
    }

    std::expected<void, QString> blockStart(const QJsonObject& event) {
        const std::optional<qint64> index =
            modelTokenCount(event.value(QStringLiteral("contentBlockIndex")));
        if (!index.has_value()) {
            return std::unexpected(
                QStringLiteral("The model's stream began a block it cannot place"));
        }
        const QJsonObject start = event.value(QStringLiteral("start")).toObject();
        BedrockBlock block;
        if (start.contains(QStringLiteral("toolUse"))) {
            const QJsonObject use = start.value(QStringLiteral("toolUse")).toObject();
            block.kind = QStringLiteral("toolUse");
            block.id = use.value(QStringLiteral("toolUseId")).toString();
            block.name = use.value(QStringLiteral("name")).toString();
        } else {
            block.kind = start.keys().value(0);
        }
        return place(*index, block);
    }

    std::expected<void, QString> blockDelta(const QJsonObject& event, QStringList* text_deltas) {
        const std::optional<qint64> index =
            modelTokenCount(event.value(QStringLiteral("contentBlockIndex")));
        const QJsonObject delta = event.value(QStringLiteral("delta")).toObject();
        if (!index.has_value() || delta.isEmpty()) {
            return std::unexpected(
                QStringLiteral("The model's stream sent a delta it cannot place"));
        }
        const bool text = delta.contains(QStringLiteral("text"));
        // A text block has no start event: its first delta starts it.
        if (text && !m_blocks.contains(*index)) {
            if (auto placed = place(*index,
                                    BedrockBlock{
                                        .kind = QStringLiteral("text"),
                                        .text = QString(),
                                        .id = QString(),
                                        .name = QString(),
                                        .input = QString(),
                                        .stopped = false,
                                    });
                !placed) {
                return placed;
            }
        }
        const auto found = m_blocks.find(*index);
        if (found == m_blocks.end() || found->stopped) {
            return std::unexpected(
                QStringLiteral("The model's stream continued a block it had not begun"));
        }
        return applyDelta(&found.value(), delta, text_deltas);
    }

    /// A text or toolUse delta into its block; reasoning and delta kinds AWS adds later are passed
    /// over.
    static std::expected<void, QString> applyDelta(BedrockBlock* block,
                                                   const QJsonObject& delta,
                                                   QStringList* text_deltas) {
        const bool text = delta.contains(QStringLiteral("text"));
        const bool tool = delta.contains(QStringLiteral("toolUse"));
        if ((text && block->kind != QLatin1String("text")) ||
            (tool && block->kind != QLatin1String("toolUse"))) {
            return std::unexpected(
                QStringLiteral("The model's stream sent a block a delta it cannot hold"));
        }
        if (text) {
            const QString piece = delta.value(QStringLiteral("text")).toString();
            block->text += piece;
            if (!piece.isEmpty()) {
                text_deltas->append(piece);
            }
        } else if (tool) {
            block->input += delta.value(QStringLiteral("toolUse"))
                                .toObject()
                                .value(QStringLiteral("input"))
                                .toString();
            if (block->input.size() > kBedrockMaxArgumentChars) {
                return std::unexpected(
                    QStringLiteral("A tool call's arguments are longer than %1 characters")
                        .arg(kBedrockMaxArgumentChars));
            }
        }
        return {};
    }

    std::expected<void, QString> blockStop(const QJsonObject& event) {
        const std::optional<qint64> index =
            modelTokenCount(event.value(QStringLiteral("contentBlockIndex")));
        const auto found = index.has_value() ? m_blocks.find(*index) : m_blocks.end();
        if (found == m_blocks.end() || found->stopped) {
            return std::unexpected(
                QStringLiteral("The model's stream ended a block it had not begun"));
        }
        found->stopped = true;
        return {};
    }

    static std::expected<void, QString> takeCall(const BedrockBlock& block,
                                                 OpenAIResponseResult* result) {
        if (block.id.isEmpty() || block.name.isEmpty()) {
            return std::unexpected(QStringLiteral(
                "The model's response contained a function call missing its id or name"));
        }
        const std::optional<QJsonObject> input = toolArgumentsObject(block.input);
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
    bool m_metadata{false};
    QString m_stop_reason;
    QJsonObject m_usage;
    QMap<qint64, BedrockBlock> m_blocks;
};

/// The text of an exception or error message from the event stream.
QString streamFailure(const SseEvent& event) {
    const qsizetype colon = event.event.indexOf(':');
    const QString kind = QString::fromUtf8(event.event.mid(colon + 1));
    QString text =
        QJsonDocument::fromJson(event.data).object().value(QStringLiteral("message")).toString();
    if (text.isEmpty() && event.event.startsWith("error:")) {
        text = QString::fromUtf8(event.data);
    }
    return QStringLiteral("The model's stream reported an error: %1%2")
        .arg(kind.isEmpty() ? QStringLiteral("unnamed") : kind,
             text.isEmpty() ? QString() : QStringLiteral(": ") + text.left(kBedrockMaxErrorChars));
}

class BedrockStreamAssembler final : public IModelStreamAssembler {
public:
    std::expected<void, QString> feed(const SseEvent& event, QStringList* text_deltas) override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        if (event.event.startsWith("exception:") || event.event.startsWith("error:")) {
            return fail(streamFailure(event));
        }
        const std::expected<QJsonObject, QString> object =
            modelJsonObject(event.data, QStringLiteral("stream event"));
        if (!object) {
            return fail(object.error());
        }
        if (auto taken =
                m_accumulator.takeEvent(QString::fromUtf8(event.event), *object, text_deltas);
            !taken) {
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

    BedrockAccumulator m_accumulator;
    QString m_error;
};

}  // namespace

QString BedrockConverseWire::conversePath(const QString& model, bool stream) {
    return QStringLiteral("/model/") +
           QString::fromLatin1(QUrl::toPercentEncoding(model.trimmed())) +
           (stream ? QStringLiteral("/converse-stream") : QStringLiteral("/converse"));
}

std::expected<ModelWireHttpRequest, QString> BedrockConverseWire::encode(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const QString& model,
    const ModelWireOptions& options) const {
    if (const QString refusal = bedrockRefusal(request, vendor, model); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    if (const QString invalid = ResponsesWire::requestError(request); !invalid.isEmpty()) {
        return std::unexpected(invalid);
    }
    const std::expected<QJsonArray, QString> messages = bedrockMessages(request);
    if (!messages) {
        return std::unexpected(messages.error());
    }
    if (messages->isEmpty()) {
        return std::unexpected(QStringLiteral("Message is empty"));
    }
    QJsonObject root{{QStringLiteral("messages"), *messages}};
    if (!request.instructions.isEmpty()) {
        root.insert(QStringLiteral("system"), QJsonArray{textBlock(request.instructions)});
    }
    if (request.max_output_tokens > 0) {
        root.insert(QStringLiteral("inferenceConfig"),
                    QJsonObject{{QStringLiteral("maxTokens"), request.max_output_tokens}});
    }
    appendTools(&root, request);
    ModelWireHttpRequest http;
    http.method = QByteArrayLiteral("POST");
    http.path = conversePath(model, options.stream);
    http.headers = {
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
        {
            QByteArrayLiteral("Accept"),
            options.stream ? QByteArrayLiteral("application/vnd.amazon.eventstream")
                           : QByteArrayLiteral("application/json"),
        },
    };
    http.body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    http.stream_format = ModelStreamFormat::AwsEventStream;
    return http;
}

std::expected<OpenAIResponseResult, QString> BedrockConverseWire::decode(
    const QByteArray& body) const {
    if (body.size() > kModelResponseMaxBodyBytes) {
        return std::unexpected(QStringLiteral("The model's answer is larger than its limit"));
    }
    const std::expected<QJsonObject, QString> root = modelJsonObject(body,
                                                                     QStringLiteral("answer"));
    if (!root) {
        return std::unexpected(root.error());
    }
    if (!root->contains(QStringLiteral("output"))) {
        const QString error = decodeApiError(body);
        return std::unexpected(
            error.isEmpty() ? QStringLiteral("The model's answer carries no message") : error);
    }
    BedrockAccumulator accumulator;
    if (auto taken = accumulator.takeBody(*root); !taken) {
        return std::unexpected(taken.error());
    }
    return accumulator.finish();
}

std::unique_ptr<IModelStreamAssembler> BedrockConverseWire::streamAssembler() const {
    return std::make_unique<BedrockStreamAssembler>();
}

std::expected<QStringList, QString> BedrockConverseWire::decodeModelsList(
    const QByteArray& /*body*/) const {
    return std::unexpected(
        QStringLiteral("Bedrock's model list is on its control plane, which S.A.K. does not ask"));
}

QString BedrockConverseWire::decodeApiError(const QByteArray& body) const {
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    // Bedrock's REST-JSON errors name it "message"; some AWS services write "Message".
    QString message = root.value(QStringLiteral("message")).toString().trimmed();
    if (message.isEmpty()) {
        message = root.value(QStringLiteral("Message")).toString().trimmed();
    }
    if (!message.isEmpty()) {
        return message.left(kBedrockMaxErrorChars);
    }
    return ChatWire::extractApiError(body);
}

}  // namespace sak::ai
