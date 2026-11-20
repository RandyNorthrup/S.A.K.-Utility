// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_wire_ollama.h"

#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_wire_chat.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_model_wire_shared.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1StringView>

#include <algorithm>
#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr auto kWirePathField = "wire_path";
constexpr auto kReasoningFormat = "ollama";
/// Hex digits of the SHA-256 that names a call Ollama gave no id.
constexpr qsizetype kSynthesizedIdHexChars = 16;

// ======================================================================================
// Encode
// ======================================================================================

QJsonObject textMessage(const QString& role, const QString& content) {
    return QJsonObject{{QStringLiteral("role"), role}, {QStringLiteral("content"), content}};
}

QString ollamaRefusal(const OpenAIResponseRequest& request,
                      const ModelVendorPreset& vendor,
                      const QString& model) {
    if (vendor.family != ModelWireFamily::Ollama) {
        return QStringLiteral("Vendor %1 does not use Ollama's native chat wire").arg(vendor.id);
    }
    if (!vendor.row.value(QLatin1StringView(kWirePathField)).toString().startsWith(u'/')) {
        return QStringLiteral("Vendor %1 names no chat path").arg(vendor.id);
    }
    // Ollama keeps no conversation: the history is replayed instead (plan 4.2).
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

/// The assistant message being built from replayed text, thinking and the calls that follow.
struct PendingAssistant {
    QString text;
    QString thinking;
    QJsonArray calls;
    [[nodiscard]] bool isEmpty() const {
        return text.isEmpty() && thinking.isEmpty() && calls.isEmpty();
    }
};

class OllamaMessages {
public:
    explicit OllamaMessages(const QVector<OpenAIHistoryItem>& history) {
        for (const OpenAIHistoryItem& item : history) {
            if (item.type == OpenAIHistoryItem::Type::FunctionCall) {
                m_call_names.insert(item.call_id, item.name);
            }
        }
    }

    /// One replayed item; the reason when it cannot be sent.
    [[nodiscard]] QString addHistory(const OpenAIHistoryItem& item) {
        switch (item.type) {
        case OpenAIHistoryItem::Type::UserMessage:
            add(textMessage(QStringLiteral("user"), item.text));
            return {};
        case OpenAIHistoryItem::Type::AssistantMessage:
            if (!m_pending.calls.isEmpty()) {
                flush();
            }
            m_pending.text += item.text;
            return {};
        case OpenAIHistoryItem::Type::FunctionCall:
            return addCall(item);
        case OpenAIHistoryItem::Type::FunctionOutput:
            add(toolMessage(item.call_id, item.output));
            return {};
        case OpenAIHistoryItem::Type::Reasoning:
            // Ollama's own thinking, back to the model that thought it (TurnHistoryStore sends a
            // reasoning item only there); any other vendor's item is not Ollama's and is dropped.
            m_pending.thinking += modelReasoningContent(item.opaque,
                                                        QString::fromLatin1(kReasoningFormat));
            return {};
        }
        return QStringLiteral("A history item has an unknown type");
    }

    /// A tool result for this turn; refused unless its call is in the replayed history.
    [[nodiscard]] bool addOutput(const OpenAIFunctionOutput& output) {
        if (!m_call_names.contains(output.call_id)) {
            return false;
        }
        add(toolMessage(output.call_id, output.output));
        return true;
    }

    void add(const QJsonObject& message) {
        flush();
        m_messages.append(message);
    }

    [[nodiscard]] QJsonArray take() {
        flush();
        return std::exchange(m_messages, {});
    }

private:
    QString addCall(const OpenAIHistoryItem& item) {
        const std::optional<QJsonObject> args = toolArgumentsObject(item.arguments_json);
        if (!args.has_value()) {
            return QStringLiteral("The replayed call %1 has arguments that are not a JSON object")
                .arg(item.call_id);
        }
        m_pending.calls.append(QJsonObject{
            {
                QStringLiteral("function"),
                QJsonObject{
                    {QStringLiteral("name"), item.name},
                    {QStringLiteral("arguments"), *args},
                },
            },
        });
        return {};
    }

    /// A result names its function, as the recorded follow-up does (Ollama matches by name).
    [[nodiscard]] QJsonObject toolMessage(const QString& call_id, const QString& output) const {
        QJsonObject message = textMessage(QStringLiteral("tool"), output);
        message.insert(QStringLiteral("tool_name"), m_call_names.value(call_id));
        return message;
    }

    void flush() {
        if (m_pending.isEmpty()) {
            return;
        }
        QJsonObject message = textMessage(QStringLiteral("assistant"), m_pending.text);
        if (!m_pending.thinking.isEmpty()) {
            message.insert(QStringLiteral("thinking"), m_pending.thinking);
        }
        if (!m_pending.calls.isEmpty()) {
            message.insert(QStringLiteral("tool_calls"), m_pending.calls);
        }
        m_messages.append(message);
        m_pending = {};
    }

    QHash<QString, QString> m_call_names;
    PendingAssistant m_pending;
    QJsonArray m_messages;
};

/// The turn's own message: its text and text attachments, its images as base64.
std::expected<QJsonObject, QString> turnMessage(const OpenAIResponseRequest& request) {
    QStringList texts;
    if (!request.input.isEmpty()) {
        texts.append(request.input);
    }
    QJsonArray images;
    for (const OpenAIInputAttachment& attachment : request.attachments) {
        if (attachment.type == OpenAIInputAttachment::Type::Text) {
            texts.append(attachmentContextText(attachment));
            continue;
        }
        const std::optional<ModelInlineData> image = attachment.type ==
                                                             OpenAIInputAttachment::Type::Image
                                                         ? parseModelDataUrl(attachment.image_url)
                                                         : std::nullopt;
        if (!image.has_value() || !image->media_type.startsWith(QLatin1String("image/"))) {
            return std::unexpected(
                QStringLiteral("%1 cannot be sent: Ollama takes text and images only")
                    .arg(attachmentName(attachment)));
        }
        images.append(image->base64);
    }
    QJsonObject message = textMessage(QStringLiteral("user"), texts.join(QStringLiteral("\n\n")));
    if (!images.isEmpty()) {
        message.insert(QStringLiteral("images"), images);
    }
    return message;
}

/// The untrusted context, then the turn's own message (none when it answers tool calls).
std::expected<void, QString> addTurn(OllamaMessages* builder,
                                     const OpenAIResponseRequest& request) {
    for (const OpenAIInputMessage& message : request.untrusted_input_messages) {
        builder->add(textMessage(QStringLiteral("user"), message.text));
    }
    if (request.function_outputs.isEmpty() &&
        (!request.input.isEmpty() || !request.attachments.isEmpty())) {
        const std::expected<QJsonObject, QString> turn = turnMessage(request);
        if (!turn) {
            return std::unexpected(turn.error());
        }
        builder->add(*turn);
    }
    return {};
}

std::expected<QJsonArray, QString> ollamaMessages(const OpenAIResponseRequest& request) {
    OllamaMessages builder(request.history);
    if (!request.instructions.isEmpty()) {
        builder.add(textMessage(QStringLiteral("system"), request.instructions));
    }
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
    if (auto turn = addTurn(&builder, request); !turn) {
        return std::unexpected(turn.error());
    }
    return builder.take();
}

/// The local tools in the chat form; Ollama takes no tool_choice (the row's quirks say "omit").
void appendTools(QJsonObject* root, const OpenAIResponseRequest& request) {
    const QJsonArray offered = offeredToolDefinitions(request);
    if (offered.isEmpty()) {
        return;  // an empty tool list is never sent (plan 4.6)
    }
    QJsonArray tools;
    for (const QJsonValue value : offered) {
        const QJsonObject tool = value.toObject();
        tools.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("function")},
            {
                QStringLiteral("function"),
                QJsonObject{
                    {QStringLiteral("name"), tool.value(QStringLiteral("name"))},
                    {QStringLiteral("description"), tool.value(QStringLiteral("description"))},
                    {
                        QStringLiteral("parameters"),
                        tool.value(QStringLiteral("parameters")),
                    },
                },
            },
        });
    }
    root->insert(QStringLiteral("tools"), tools);
}

// ======================================================================================
// Decode
// ======================================================================================

struct OllamaCall {
    QString id;
    QString name;
    QString arguments;
    std::optional<qint64> index;
};

/// The final line's counts; all zero (unknown) when they are not counts or the cached part
/// exceeds the prompt (as prior research reads it).
TokenUsage ollamaUsage(const QJsonObject& line) {
    TokenUsage out;
    const std::optional<qint64> input =
        modelTokenCount(line.value(QStringLiteral("prompt_eval_count")));
    const std::optional<qint64> output = modelTokenCount(line.value(QStringLiteral("eval_count")));
    const std::optional<qint64> cached =
        modelTokenCountOrZero(line.value(QStringLiteral("prompt_eval_cached_count")));
    if (!input || !output || !cached || *cached > *input) {
        return out;
    }
    out.input_tokens = *input;
    out.cached_input_tokens = *cached;
    out.output_tokens = *output;
    out.total_tokens = *input + *output;
    return out;
}

/// Why done_reason is not a completed answer; empty when it is.
QString doneRefusal(const QString& reason) {
    if (reason.isEmpty() || reason == QLatin1String("stop")) {
        return {};
    }
    if (reason == QLatin1String("length")) {
        return QStringLiteral("The model's answer was cut off at its output limit");
    }
    return QStringLiteral("The model's response did not complete (done_reason: %1)").arg(reason);
}

/// Everything an Ollama answer streams, line by line, checked when it ends.
class OllamaAccumulator {
public:
    [[nodiscard]] std::expected<void, QString> take(const QJsonObject& line,
                                                    QStringList* text_deltas) {
        if (m_done) {
            return std::unexpected(
                QStringLiteral("The model's stream continued after its final event"));
        }
        if (const QString error = lineError(line); !error.isEmpty()) {
            return std::unexpected(error);
        }
        if (m_created_at.isEmpty()) {
            m_created_at = line.value(QStringLiteral("created_at")).toString();
        }
        const QJsonObject message = line.value(QStringLiteral("message")).toObject();
        const QString content = message.value(QStringLiteral("content")).toString();
        if (!content.isEmpty()) {
            m_text += content;
            text_deltas->append(content);
        }
        m_thinking += message.value(QStringLiteral("thinking")).toString();
        for (const QJsonValue call : message.value(QStringLiteral("tool_calls")).toArray()) {
            if (auto taken = takeCall(call.toObject()); !taken) {
                return taken;
            }
        }
        if (line.value(QStringLiteral("done")).toBool()) {
            m_done = true;
            m_done_reason = line.value(QStringLiteral("done_reason")).toString();
            m_usage = ollamaUsage(line);
        }
        return {};
    }

    /// True once the line with done true has come.
    [[nodiscard]] bool isDone() const noexcept { return m_done; }

    /// The answer, or why there is none. With @p accept_output_limited, an answer cut off at its
    /// output limit (done_reason length) is its text so far with output_limited set and no tool
    /// call.
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> finish(
        bool accept_output_limited = false) const {
        if (accept_output_limited && m_done && m_done_reason == QLatin1String("length")) {
            return outputLimited();
        }
        return completeAnswer();
    }

    /// The answer, refused unless it completed (every caller's rule but the engine's opt-in).
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> completeAnswer() const {
        if (!m_done) {
            return std::unexpected(
                QStringLiteral("The model's response ended before it completed"));
        }
        if (const QString refusal = doneRefusal(m_done_reason); !refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        OpenAIResponseResult result;
        result.output_text = m_text;
        result.usage = m_usage;
        for (qsizetype position = 0; position < m_calls.size(); ++position) {
            const OllamaCall& call = m_calls.at(position);
            if (call.name.isEmpty()) {
                return std::unexpected(QStringLiteral(
                    "The model's response contained a function call missing its id or name"));
            }
            result.function_calls.append({
                .call_id = call.id.isEmpty() ? synthesizedId(position) : call.id,
                .name = call.name,
                .arguments_json = call.arguments,
            });
        }
        if (!m_thinking.isEmpty()) {
            result.reasoning_items.append(
                modelReasoningItem(QString::fromLatin1(kReasoningFormat), m_thinking));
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
        partial.output_text = m_text;
        partial.usage = m_usage;
        partial.output_limited = true;  // the calls so far are dropped
        return partial;
    }

private:
    static QString lineError(const QJsonObject& line) {
        const QJsonValue error = line.value(QStringLiteral("error"));
        if (error.isUndefined() || error.isNull()) {
            return {};
        }
        const QString text = ChatWire::extractApiError(QJsonDocument(line).toJson());
        return QStringLiteral("The model's stream reported an error: %1")
            .arg(text.isEmpty() ? QStringLiteral("no message") : text);
    }

    /// The same call twice (by its index or its id) is refused: Ollama sends each call whole.
    [[nodiscard]] bool isRepeat(const std::optional<qint64>& index, const QString& id) const {
        return std::ranges::any_of(m_calls, [&index, &id](const OllamaCall& call) {
            return (index.has_value() && call.index == index) || (!id.isEmpty() && call.id == id);
        });
    }

    std::expected<void, QString> takeCall(const QJsonObject& call) {
        const QJsonObject function = call.value(QStringLiteral("function")).toObject();
        const QJsonValue index_value = function.value(QStringLiteral("index"));
        const std::optional<qint64> index = modelTokenCount(index_value);
        const QString id = call.value(QStringLiteral("id")).toString();
        if ((!index_value.isUndefined() && !index.has_value()) || isRepeat(index, id)) {
            return std::unexpected(
                QStringLiteral("The model sent a tool call S.A.K. cannot place"));
        }
        if (m_calls.size() >= kOllamaMaxToolCalls) {
            return std::unexpected(QStringLiteral("The model's response held too many tool calls"));
        }
        const QJsonValue arguments = function.value(QStringLiteral("arguments"));
        if (!arguments.isUndefined() && !arguments.isObject()) {
            return std::unexpected(
                QStringLiteral("The model's response contained a function call whose arguments "
                               "are not a JSON object"));
        }
        const QString text =
            QString::fromUtf8(QJsonDocument(arguments.toObject()).toJson(QJsonDocument::Compact));
        if (text.size() > kOllamaMaxArgumentChars) {
            return std::unexpected(
                QStringLiteral("A tool call's arguments are longer than %1 characters")
                    .arg(kOllamaMaxArgumentChars));
        }
        m_calls.append({
            .id = id,
            .name = function.value(QStringLiteral("name")).toString(),
            .arguments = text,
            .index = index,
        });
        return {};
    }

    /// An id for a call Ollama named none: the same answer always gives the same id, and two
    /// answers (two timestamps) never share one.
    [[nodiscard]] QString synthesizedId(qsizetype position) const {
        const QByteArray seed =
            (m_created_at + QLatin1Char('#') + QString::number(position)).toUtf8();
        return QStringLiteral("call_") +
               QString::fromLatin1(QCryptographicHash::hash(seed, QCryptographicHash::Sha256)
                                       .toHex()
                                       .left(kSynthesizedIdHexChars));
    }

    bool m_done{false};
    QString m_done_reason;
    QString m_created_at;
    QString m_text;
    QString m_thinking;
    TokenUsage m_usage;
    QVector<OllamaCall> m_calls;
};

class OllamaStreamAssembler final : public IModelStreamAssembler {
public:
    std::expected<void, QString> feed(const SseEvent& event, QStringList* text_deltas) override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        const QByteArray data = event.data.trimmed();
        if (data.isEmpty()) {
            return {};
        }
        const std::expected<QJsonObject, QString> line =
            modelJsonObject(data, QStringLiteral("stream line"));
        if (!line) {
            return fail(line.error());
        }
        if (auto taken = m_accumulator.take(*line, text_deltas); !taken) {
            return fail(taken.error());
        }
        return {};
    }

    [[nodiscard]] bool isComplete() const noexcept override {
        return m_accumulator.isDone() && m_error.isEmpty();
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

    OllamaAccumulator m_accumulator;
    QString m_error;
};

}  // namespace

std::expected<ModelWireHttpRequest, QString> OllamaWire::encode(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const QString& model,
    const ModelWireOptions& options) const {
    if (const QString refusal = ollamaRefusal(request, vendor, model); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    if (const QString invalid = ResponsesWire::requestError(request); !invalid.isEmpty()) {
        return std::unexpected(invalid);
    }
    const QString name = model.trimmed();
    const std::optional<qint64> context =
        ModelCapabilityRecord::fromVendorRow(vendor, name).context_window.value;
    if (!context.has_value()) {
        return std::unexpected(
            QStringLiteral("S.A.K. does not know how much context %1 runs with on %2, so it "
                           "cannot ask Ollama for it; nothing was sent")
                .arg(name, vendor.label));
    }
    const std::expected<QJsonArray, QString> messages = ollamaMessages(request);
    if (!messages) {
        return std::unexpected(messages.error());
    }
    QJsonObject run{{QStringLiteral("num_ctx"), *context}};
    if (request.max_output_tokens > 0) {
        run.insert(QStringLiteral("num_predict"), request.max_output_tokens);
    }
    QJsonObject root{
        {QStringLiteral("model"), name},
        {QStringLiteral("messages"), *messages},
        {QStringLiteral("options"), run},
        {QStringLiteral("stream"), options.stream},
    };
    appendTools(&root, request);
    ModelWireHttpRequest http;
    http.method = QByteArrayLiteral("POST");
    http.path = vendor.row.value(QLatin1StringView(kWirePathField)).toString();
    http.headers = {
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
        {
            QByteArrayLiteral("Accept"),
            options.stream ? QByteArrayLiteral("application/x-ndjson")
                           : QByteArrayLiteral("application/json"),
        },
    };
    http.stream_format = ModelStreamFormat::JsonLines;
    http.body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return http;
}

std::expected<OpenAIResponseResult, QString> OllamaWire::decode(const QByteArray& body) const {
    if (body.size() > kModelResponseMaxBodyBytes) {
        return std::unexpected(QStringLiteral("The model's answer is larger than its limit"));
    }
    if (const QString error = decodeApiError(body); !error.isEmpty()) {
        return std::unexpected(error);
    }
    // One answer (stream false) is one JSON object, however it is laid out; a streamed body is
    // its lines.
    QVector<SseEvent> events;
    if (QJsonDocument::fromJson(body).isObject()) {
        events.append({.event = QByteArray(), .data = body});
    } else {
        JsonLinesDecoder lines;
        if (auto fed = lines.feed(body, &events); !fed) {
            return std::unexpected(fed.error());
        }
        if (auto ended = lines.finish(&events); !ended) {
            return std::unexpected(ended.error());
        }
    }
    OllamaStreamAssembler assembler;
    QStringList ignored;
    for (const SseEvent& event : events) {
        if (auto fed = assembler.feed(event, &ignored); !fed) {
            return std::unexpected(fed.error());
        }
    }
    return assembler.finish();
}

std::unique_ptr<IModelStreamAssembler> OllamaWire::streamAssembler() const {
    return std::make_unique<OllamaStreamAssembler>();
}

std::expected<QStringList, QString> OllamaWire::decodeModelsList(const QByteArray& body) const {
    const std::expected<QJsonObject, QString> root = modelJsonObject(body,
                                                                     QStringLiteral("model list"));
    if (!root) {
        return std::unexpected(root.error());
    }
    if (!root->value(QStringLiteral("models")).isArray()) {
        return std::unexpected(QStringLiteral("Ollama's model list holds no models"));
    }
    QStringList models;
    for (const QJsonValue value : root->value(QStringLiteral("models")).toArray()) {
        const QString name = value.toObject().value(QStringLiteral("name")).toString().trimmed();
        if (!name.isEmpty()) {
            models.append(name);
        }
    }
    models.removeDuplicates();
    std::ranges::sort(models, [](const QString& left, const QString& right) {
        return left.localeAwareCompare(right) < 0;
    });
    return models;
}

QString OllamaWire::decodeApiError(const QByteArray& body) const {
    return ChatWire::extractApiError(body);
}

}  // namespace sak::ai
