// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_wire_chat.h"

#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_model_call_id.h"
#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_model_wire_shared.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLatin1StringView>

#include <algorithm>
#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr auto kWirePathField = "wire_path";
constexpr auto kDoneSentinel = "[DONE]";
constexpr auto kMistralIdFormat = "mistral-9";
constexpr auto kOmitToolChoice = "omit";
constexpr auto kEffortObject = "effort-object";
constexpr auto kEffortFlat = "effort-flat";
constexpr auto kThinkingSwitch = "thinking-switch";
/// The format of a chat model's own reasoning item: the reasoning_content text it streamed
/// (DeepSeek, Z.ai), kept so it can go back to the model that wrote it where the row replays it.
constexpr auto kChatReasoningFormat = "chat";

// ======================================================================================
// Encode
// ======================================================================================

QString chatVendorRefusal(const OpenAIResponseRequest& request,
                          const ModelVendorPreset& vendor,
                          const QString& model) {
    if (vendor.family != ModelWireFamily::Chat) {
        return QStringLiteral("Vendor %1 does not use the Chat Completions wire").arg(vendor.id);
    }
    if (!vendor.row.value(QLatin1StringView(kWirePathField)).toString().startsWith(u'/')) {
        return QStringLiteral("Vendor %1 names no Chat Completions path").arg(vendor.id);
    }
    // No chat vendor keeps the conversation: the history is replayed instead (plan 4.2).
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

ModelCallIdFormat callIdFormat(const ModelWireQuirks& quirks) {
    return quirks.call_id_format == QLatin1String(kMistralIdFormat) ? ModelCallIdFormat::Mistral
                                                                    : ModelCallIdFormat::Chat;
}

QJsonObject textMessage(const QString& role, const QString& text) {
    return QJsonObject{{QStringLiteral("role"), role}, {QStringLiteral("content"), text}};
}

/// The assistant message being built from replayed reasoning, text and the calls that follow it.
struct PendingAssistant {
    QString reasoning;
    QString text;
    QJsonArray calls;
    [[nodiscard]] bool isEmpty() const {
        return reasoning.isEmpty() && text.isEmpty() && calls.isEmpty();
    }
};

/// The model's own replayed reasoning text when the row sends it back (reasoning_field) and the
/// item is a chat reasoning item; empty otherwise (another wire's item, or a row that replays
/// none).
QString replayedReasoning(const OpenAIHistoryItem& item, const ModelWireQuirks& quirks) {
    if (item.type != OpenAIHistoryItem::Type::Reasoning || quirks.reasoning_field.isEmpty()) {
        return {};
    }
    return modelReasoningContent(item.opaque, QString::fromLatin1(kChatReasoningFormat));
}

class MessageBuilder {
public:
    MessageBuilder(const ModelWireQuirks& quirks, const QVector<OpenAIHistoryItem>& history)
        : m_quirks(&quirks), m_format(callIdFormat(quirks)) {
        for (const OpenAIHistoryItem& item : history) {
            if (item.type == OpenAIHistoryItem::Type::FunctionCall) {
                m_call_names.insert(item.call_id, item.name);
            }
        }
    }

    void addHistory(const OpenAIHistoryItem& item) {
        switch (item.type) {
        case OpenAIHistoryItem::Type::UserMessage:
            add(textMessage(QStringLiteral("user"), item.text));
            return;
        case OpenAIHistoryItem::Type::AssistantMessage:
            if (!m_pending.calls.isEmpty()) {
                flush();
            }
            m_pending.text += item.text;
            return;
        case OpenAIHistoryItem::Type::FunctionCall:
            m_pending.calls.append(callObject(item));
            return;
        case OpenAIHistoryItem::Type::FunctionOutput:
            add(toolMessage(item.call_id, item.output));
            return;
        case OpenAIHistoryItem::Type::Reasoning:
            addReasoning(replayedReasoning(item, *m_quirks));
            return;
        }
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
    /// Reasoning opens an assistant turn: a turn already being built is finished first. Another
    /// wire's item, or one this row does not send back, is empty and dropped.
    void addReasoning(const QString& reasoning) {
        if (reasoning.isEmpty()) {
            return;
        }
        if (!m_pending.text.isEmpty() || !m_pending.calls.isEmpty()) {
            flush();
        }
        m_pending.reasoning += reasoning;
    }

    [[nodiscard]] QJsonObject callObject(const OpenAIHistoryItem& item) const {
        return QJsonObject{
            {QStringLiteral("id"), nativeCallId(item.call_id, m_format)},
            {QStringLiteral("type"), QStringLiteral("function")},
            {
                QStringLiteral("function"),
                QJsonObject{
                    {QStringLiteral("name"), item.name},
                    {QStringLiteral("arguments"), item.arguments_json},
                },
            },
        };
    }

    [[nodiscard]] QJsonObject toolMessage(const QString& call_id, const QString& output) const {
        QJsonObject message{
            {QStringLiteral("role"), QStringLiteral("tool")},
            {QStringLiteral("tool_call_id"), nativeCallId(call_id, m_format)},
            {QStringLiteral("content"), output},
        };
        if (m_quirks->tool_result_name && m_call_names.contains(call_id)) {
            message.insert(QStringLiteral("name"), m_call_names.value(call_id));
        }
        return message;
    }

    void flush() {
        if (m_pending.isEmpty()) {
            return;
        }
        QJsonObject message{{QStringLiteral("role"), QStringLiteral("assistant")}};
        message.insert(QStringLiteral("content"),
                       m_pending.text.isEmpty() ? QJsonValue(QJsonValue::Null)
                                                : QJsonValue(m_pending.text));
        if (!m_pending.calls.isEmpty()) {
            message.insert(QStringLiteral("tool_calls"), m_pending.calls);
        }
        if (!m_pending.reasoning.isEmpty()) {
            message.insert(m_quirks->reasoning_field, m_pending.reasoning);
        }
        m_messages.append(message);
        m_pending = {};
    }

    const ModelWireQuirks* m_quirks{nullptr};
    ModelCallIdFormat m_format;
    QHash<QString, QString> m_call_names;
    PendingAssistant m_pending;
    QJsonArray m_messages;
};

/// One attachment as a content part; empty with @p refusal set when chat cannot carry it.
QJsonObject attachmentPart(const OpenAIInputAttachment& attachment, QString* refusal) {
    switch (attachment.type) {
    case OpenAIInputAttachment::Type::Text: {
        const QString text =
            attachment.label.trimmed().isEmpty()
                ? attachment.text
                : QStringLiteral("Context: %1\n%2").arg(attachment.label, attachment.text);
        return QJsonObject{
            {QStringLiteral("type"), QStringLiteral("text")},
            {QStringLiteral("text"), text},
        };
    }
    case OpenAIInputAttachment::Type::Image: {
        QJsonObject image{{QStringLiteral("url"), attachment.image_url}};
        if (!attachment.detail.trimmed().isEmpty()) {
            image.insert(QStringLiteral("detail"), attachment.detail.trimmed());
        }
        return QJsonObject{
            {QStringLiteral("type"), QStringLiteral("image_url")},
            {QStringLiteral("image_url"), image},
        };
    }
    case OpenAIInputAttachment::Type::File:
        break;
    }
    *refusal = QStringLiteral("%1 cannot be sent: this provider takes no file attachments")
                   .arg(attachment.filename.isEmpty() ? attachment.label : attachment.filename);
    return {};
}

/// The turn's own message: the text alone, or the text and its attachments as parts.
std::expected<QJsonObject, QString> turnMessage(const OpenAIResponseRequest& request) {
    if (request.attachments.isEmpty()) {
        return textMessage(QStringLiteral("user"), request.input);
    }
    QJsonArray parts{
        QJsonObject{
            {QStringLiteral("type"), QStringLiteral("text")},
            {QStringLiteral("text"), request.input},
        },
    };
    for (const OpenAIInputAttachment& attachment : request.attachments) {
        QString refusal;
        const QJsonObject part = attachmentPart(attachment, &refusal);
        if (!refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        parts.append(part);
    }
    return QJsonObject{
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("content"), parts},
    };
}

std::expected<QJsonArray, QString> chatMessages(const OpenAIResponseRequest& request,
                                                const ModelWireQuirks& quirks) {
    MessageBuilder builder(quirks, request.history);
    if (!request.instructions.isEmpty()) {
        builder.add(textMessage(QStringLiteral("system"), request.instructions));
    }
    for (const OpenAIHistoryItem& item : request.history) {
        builder.addHistory(item);
    }
    for (const OpenAIFunctionOutput& output : request.function_outputs) {
        if (!builder.addOutput(output)) {
            return std::unexpected(
                QStringLiteral("Tool result %1 does not follow its call in the history")
                    .arg(output.call_id));
        }
    }
    for (const OpenAIInputMessage& message : request.untrusted_input_messages) {
        builder.add(textMessage(QStringLiteral("user"), message.text));
    }
    if (request.function_outputs.isEmpty() &&
        (!request.input.isEmpty() || !request.attachments.isEmpty())) {
        const std::expected<QJsonObject, QString> turn = turnMessage(request);
        if (!turn) {
            return std::unexpected(turn.error());
        }
        builder.add(*turn);
    }
    return builder.take();
}

/// @p offered in the chat form: {type, function: {name, description, parameters}}.
QJsonArray chatTools(const QJsonArray& offered, const ModelWireQuirks& quirks) {
    QJsonArray tools;
    for (const QJsonValue value : offered) {
        const QJsonObject tool = value.toObject();
        QJsonObject function{
            {QStringLiteral("name"), tool.value(QStringLiteral("name"))},
            {QStringLiteral("description"), tool.value(QStringLiteral("description"))},
            {QStringLiteral("parameters"), tool.value(QStringLiteral("parameters"))},
        };
        if (quirks.supports_strict_tools && tool.contains(QStringLiteral("strict"))) {
            function.insert(QStringLiteral("strict"), tool.value(QStringLiteral("strict")));
        }
        tools.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("function")},
            {QStringLiteral("function"), function},
        });
    }
    return tools;
}

void appendTools(QJsonObject* root,
                 const OpenAIResponseRequest& request,
                 const ModelWireQuirks& quirks,
                 bool stream) {
    const QJsonArray offered = offeredToolDefinitions(request);
    if (offered.isEmpty()) {
        return;  // an empty tool list is never sent (plan 4.6)
    }
    root->insert(QStringLiteral("tools"), chatTools(offered, quirks));
    if (quirks.tool_choice != QLatin1String(kOmitToolChoice)) {
        root->insert(QStringLiteral("tool_choice"), QStringLiteral("auto"));
    }
    if (quirks.sends_parallel_tool_calls) {
        root->insert(QStringLiteral("parallel_tool_calls"), false);
    }
    if (quirks.tool_stream && stream) {
        root->insert(QStringLiteral("tool_stream"), true);  // Z.ai: arguments stream in pieces
    }
}

/// True when the request sends back reasoning the row replays (Z.ai's reasoning_content).
bool replaysReasoning(const OpenAIResponseRequest& request, const ModelWireQuirks& quirks) {
    return std::ranges::any_of(request.history, [&quirks](const OpenAIHistoryItem& item) {
        return !replayedReasoning(item, quirks).isEmpty();
    });
}

/// The effort parameter in the row's form, for an effort the model's known levels include.
void appendEffort(QJsonObject* root,
                  const QString& effort,
                  const std::optional<QStringList>& levels,
                  const ModelWireQuirks& quirks) {
    if (effort.isEmpty() || !levels.has_value() || !levels->contains(effort)) {
        return;
    }
    if (quirks.reasoning_param == QLatin1String(kEffortFlat)) {
        root->insert(QStringLiteral("reasoning_effort"), effort);
    } else if (quirks.reasoning_param == QLatin1String(kEffortObject)) {
        root->insert(QStringLiteral("reasoning"), QJsonObject{{QStringLiteral("effort"), effort}});
    } else {
        return;  // "none": this vendor takes no effort parameter
    }
    if (!quirks.reasoning_format.isEmpty()) {
        root->insert(QStringLiteral("reasoning_format"), quirks.reasoning_format);
    }
}

/// Effort "none" where the row names a thinking-off switch (DeepSeek's and Z.ai's thinking
/// {type: disabled}): sent only for a model whose record says its thinking can be switched off,
/// and refused for any other, never silently left on (as prior research resolves it). A row with
/// no switch sends nothing for "none".
QString appendThinkingOff(QJsonObject* root,
                          const ModelWireQuirks& quirks,
                          const ModelCapabilityRecord& record,
                          const QString& model) {
    if (quirks.thinking_off != QLatin1String(kThinkingSwitch)) {
        return {};
    }
    if (record.thinking_off.state != CapabilityState::Yes) {
        return QStringLiteral(
                   "%1 is not known to let its thinking be switched off; choose an effort level")
            .arg(model);
    }
    root->insert(QStringLiteral("thinking"),
                 QJsonObject{{QStringLiteral("type"), QStringLiteral("disabled")}});
    return {};
}

/// Reasoning: effort only for a model whose effort levels are known (as in prior research, an
/// unknown model gets no reasoning parameter, so the vendor's default applies instead of a refused
/// value); Z.ai's preserved thinking where the turn sends reasoning back. Returns why the request
/// cannot be sent.
QString appendReasoning(QJsonObject* root,
                        const OpenAIResponseRequest& request,
                        const ModelVendorPreset& vendor,
                        const QString& model) {
    const QString effort = request.reasoning_effort.trimmed().toLower();
    const ModelCapabilityRecord record = ModelCapabilityRecord::fromVendorRow(vendor, model);
    if (effort == QLatin1String("none")) {
        return appendThinkingOff(root, vendor.quirks, record, model);
    }
    if (vendor.quirks.thinking_preserved && replaysReasoning(request, vendor.quirks)) {
        root->insert(QStringLiteral("thinking"),
                     QJsonObject{
                         {QStringLiteral("type"), QStringLiteral("enabled")},
                         {QStringLiteral("clear_thinking"), false},
                     });
    }
    appendEffort(root, effort, record.effort_levels.value, vendor.quirks);
    return {};
}

/// The row's fixed extras: OpenRouter's routing object and attribution headers.
void appendVendorExtras(QJsonObject* root,
                        QList<std::pair<QByteArray, QByteArray>>* headers,
                        const ModelVendorPreset& vendor) {
    const QJsonObject quirks = vendor.row.value(QStringLiteral("quirks")).toObject();
    const QJsonObject routing = quirks.value(QStringLiteral("default_routing")).toObject();
    for (auto it = routing.constBegin(); it != routing.constEnd(); ++it) {
        root->insert(it.key(), it.value());
    }
    const QJsonObject extra = quirks.value(QStringLiteral("attribution_headers")).toObject();
    for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) {
        headers->append({it.key().toLatin1(), it.value().toString().toUtf8()});
    }
}

// ======================================================================================
// Decode
// ======================================================================================

struct PartialCall {
    QString id;
    QString name;
    QString arguments;
    std::optional<qint64> index;
};

/// The non-negative integer at @p path ("a.b") in @p object; empty when absent or not one.
std::optional<qint64> countAt(const QJsonObject& object, const QString& path) {
    const QStringList parts = path.split(u'.');
    QJsonValue value = object;
    for (const QString& part : parts) {
        value = value.toObject().value(part);
    }
    if (!value.isDouble() || value.toDouble() < 0) {
        return std::nullopt;
    }
    return value.toInteger();
}

/// A chat usage object as canonical counts; all zero (unknown) when it does not add up.
TokenUsage chatUsage(const QJsonObject& usage) {
    TokenUsage out;
    const std::optional<qint64> input = countAt(usage, QStringLiteral("prompt_tokens"));
    const std::optional<qint64> output = countAt(usage, QStringLiteral("completion_tokens"));
    if (!input.has_value() || !output.has_value()) {
        return out;
    }
    std::optional<qint64> cached = countAt(usage,
                                           QStringLiteral("prompt_tokens_details.cached_tokens"));
    if (!cached.has_value()) {
        cached = countAt(usage, QStringLiteral("prompt_cache_hit_tokens"));  // DeepSeek's word
    }
    // OpenRouter counts cache writes inside prompt_tokens, beside the reads (live-03..05).
    const qint64 written =
        countAt(usage, QStringLiteral("prompt_tokens_details.cache_write_tokens")).value_or(0);
    if (cached.value_or(0) + written > *input) {
        return out;
    }
    out.input_tokens = *input;
    out.output_tokens = *output;
    out.cached_input_tokens = cached.value_or(0);
    out.cache_write_tokens = written;
    out.reported_cost_pico_usd = picoUsdFromDollars(usage.value(QStringLiteral("cost")));
    out.reasoning_tokens =
        countAt(usage, QStringLiteral("completion_tokens_details.reasoning_tokens")).value_or(0);
    out.total_tokens = countAt(usage, QStringLiteral("total_tokens")).value_or(*input + *output);
    return out;
}

/// The text a mid-stream error carries: {"error": {...}} or {"object": "error", ...}.
QString chunkError(const QJsonObject& chunk) {
    const QJsonValue error = chunk.value(QStringLiteral("error"));
    const bool flat = chunk.value(QStringLiteral("object")).toString() == QLatin1String("error");
    if ((error.isUndefined() || error.isNull()) && !flat) {
        return {};
    }
    const QString text = ChatWire::extractApiError(QJsonDocument(chunk).toJson());
    return QStringLiteral("The model's stream reported an error: %1")
        .arg(text.isEmpty() ? QStringLiteral("no message") : text);
}

/// Everything a chat response streams (or one body holds), checked when it ends.
class ChatAccumulator {
public:
    /// One chunk, or a whole chat.completion body (its message read as one delta).
    [[nodiscard]] std::expected<void, QString> take(const QJsonObject& chunk,
                                                    QStringList* text_deltas) {
        const QString error = chunkError(chunk);
        if (!error.isEmpty()) {
            return std::unexpected(error);
        }
        m_seen = true;
        if (m_id.isEmpty()) {
            m_id = chunk.value(QStringLiteral("id")).toString();
        }
        if (chunk.value(QStringLiteral("usage")).isObject()) {
            m_usage = chatUsage(chunk.value(QStringLiteral("usage")).toObject());
        }
        const QJsonArray choices = chunk.value(QStringLiteral("choices")).toArray();
        if (choices.isEmpty()) {
            return {};
        }
        if (choices.size() > 1) {
            return std::unexpected(QStringLiteral("The model sent more than one answer"));
        }
        return takeChoice(choices.at(0).toObject(), text_deltas);
    }

    /// The answer, or why there is none. With @p accept_output_limited, an answer cut off at its
    /// output limit ("length") is its text so far with output_limited set and no tool call.
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> finish(
        bool accept_output_limited = false) const {
        if (accept_output_limited && m_seen && m_finish == QLatin1String("length")) {
            return outputLimited();
        }
        return completeAnswer();
    }

    /// The answer, refused unless it completed (every caller's rule but the engine's opt-in).
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> completeAnswer() const {
        if (const QString refusal = finishRefusal(); !refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        OpenAIResponseResult result = textResult();
        for (const PartialCall& call : m_calls) {
            if (call.id.isEmpty() || call.name.isEmpty()) {
                return std::unexpected(QStringLiteral(
                    "The model's response contained a function call missing its id or name"));
            }
            const QString arguments = call.arguments.trimmed().isEmpty() ? QStringLiteral("{}")
                                                                         : call.arguments;
            QJsonParseError parse_error{};
            if (!QJsonDocument::fromJson(arguments.toUtf8(), &parse_error).isObject()) {
                return std::unexpected(QStringLiteral(
                    "The model's response contained a function call whose arguments are not "
                    "a JSON object"));
            }
            result.function_calls.append(
                {.call_id = call.id, .name = call.name, .arguments_json = arguments});
        }
        if (result.output_text.trimmed().isEmpty() && result.function_calls.isEmpty()) {
            return std::unexpected(QStringLiteral("The model's response had no output text"));
        }
        return result;
    }

    /// The text so far of an answer cut off at its output limit, output_limited set; every
    /// tool call of it is dropped.
    [[nodiscard]] OpenAIResponseResult outputLimited() const {
        OpenAIResponseResult partial = textResult();
        partial.output_limited = true;
        return partial;
    }

private:
    /// The id, text, usage and reasoning so far; no tool call.
    [[nodiscard]] OpenAIResponseResult textResult() const {
        OpenAIResponseResult result;
        result.id = m_id;
        result.output_text = m_text;
        result.usage = m_usage;
        if (!m_reasoning.isEmpty()) {
            result.reasoning_items.append(
                modelReasoningItem(QString::fromLatin1(kChatReasoningFormat), m_reasoning));
        }
        return result;
    }

    std::expected<void, QString> takeChoice(const QJsonObject& choice, QStringList* text_deltas) {
        const QString finish = choice.value(QStringLiteral("finish_reason")).toString();
        if (!finish.isEmpty() && m_finish.isEmpty()) {
            m_finish = finish;
        }
        QJsonObject delta = choice.value(QStringLiteral("delta")).toObject();
        if (delta.isEmpty()) {
            delta = choice.value(QStringLiteral("message")).toObject();
        }
        takeContent(delta.value(QStringLiteral("content")), text_deltas);
        // The model's own reasoning (DeepSeek, Z.ai): kept, never shown, sent back only where the
        // row replays it and only to the model that wrote it (TurnHistoryStore).
        m_reasoning += delta.value(QStringLiteral("reasoning_content")).toString();
        for (const QJsonValue call : delta.value(QStringLiteral("tool_calls")).toArray()) {
            if (auto taken = takeCall(call.toObject()); !taken) {
                return taken;
            }
        }
        return {};
    }

    /// Text as a string, or Mistral's chunk list (its "text" chunks; thinking is not shown).
    void takeContent(const QJsonValue& content, QStringList* text_deltas) {
        QString text = content.toString();
        for (const QJsonValue part : content.toArray()) {
            const QJsonObject chunk = part.toObject();
            if (chunk.value(QStringLiteral("type")).toString() == QLatin1String("text")) {
                text += chunk.value(QStringLiteral("text")).toString();
            }
        }
        if (!text.isEmpty()) {
            m_text += text;
            text_deltas->append(text);
        }
    }

    /// The call already begun that a fragment continues: the one with its index, else (no index)
    /// the one with its id; null when there is none.
    PartialCall* existingCall(const std::optional<qint64>& index, const QString& id) {
        for (PartialCall& call : m_calls) {
            if (index.has_value() ? call.index == index : (!id.isEmpty() && call.id == id)) {
                return &call;
            }
        }
        return nullptr;
    }

    /// The call a fragment belongs to: by its index, else by its id, else the only call; a new
    /// call while there is room. Null when the fragment cannot be placed.
    PartialCall* callFor(const QJsonObject& fragment) {
        const QJsonValue index_value = fragment.value(QStringLiteral("index"));
        const std::optional<qint64> index =
            index_value.isDouble() ? std::optional<qint64>(index_value.toInteger()) : std::nullopt;
        const QString id = fragment.value(QStringLiteral("id")).toString();
        if (PartialCall* call = existingCall(index, id); call != nullptr) {
            return call;
        }
        if (!index.has_value() && id.isEmpty()) {
            // A fragment naming neither continues the only call, or is ambiguous.
            return m_calls.size() == 1 ? &m_calls.front() : nullptr;
        }
        if (m_calls.size() >= kChatMaxToolCalls) {
            return nullptr;
        }
        m_calls.append(PartialCall{.id = {}, .name = {}, .arguments = {}, .index = index});
        return &m_calls.back();
    }

    /// True when @p incoming names another value than the @p held one.
    [[nodiscard]] static bool differs(const QString& held, const QString& incoming) {
        return !held.isEmpty() && !incoming.isEmpty() && held != incoming;
    }

    std::expected<void, QString> takeCall(const QJsonObject& fragment) {
        PartialCall* call = callFor(fragment);
        if (call == nullptr) {
            return std::unexpected(QStringLiteral(
                "The model's response held a tool call S.A.K. cannot place, or too many"));
        }
        const QString id = fragment.value(QStringLiteral("id")).toString();
        const QJsonObject function = fragment.value(QStringLiteral("function")).toObject();
        const QString name = function.value(QStringLiteral("name")).toString();
        if (differs(call->id, id) || differs(call->name, name)) {
            return std::unexpected(
                QStringLiteral("The model changed a tool call while sending it"));
        }
        if (call->id.isEmpty()) {
            call->id = id;
        }
        if (call->name.isEmpty()) {
            call->name = name;
        }
        call->arguments += function.value(QStringLiteral("arguments")).toString();
        if (call->arguments.size() > kChatMaxArgumentChars) {
            return std::unexpected(
                QStringLiteral("A tool call's arguments are longer than %1 characters")
                    .arg(kChatMaxArgumentChars));
        }
        return {};
    }

    /// Why the response did not complete; empty when it did ("stop" or "tool_calls").
    [[nodiscard]] QString finishRefusal() const {
        if (!m_seen || m_finish.isEmpty()) {
            return QStringLiteral("The model's response ended before it completed");
        }
        if (m_finish == QLatin1String("stop") || m_finish == QLatin1String("tool_calls")) {
            if (m_finish == QLatin1String("tool_calls") && m_calls.isEmpty()) {
                return QStringLiteral("The model said it called a tool but sent no call");
            }
            return {};
        }
        if (m_finish == QLatin1String("length")) {
            return QStringLiteral("The model's answer was cut off at its output limit");
        }
        if (m_finish == QLatin1String("content_filter")) {
            return QStringLiteral("The vendor's content filter stopped the model's answer");
        }
        return QStringLiteral("The model's response did not complete (finish_reason: %1)")
            .arg(m_finish);
    }

    bool m_seen{false};
    QString m_id;
    QString m_text;
    QString m_reasoning;
    QString m_finish;
    TokenUsage m_usage;
    QVector<PartialCall> m_calls;
};

std::expected<QJsonObject, QString> jsonObject(const QByteArray& data, const QString& what) {
    QJsonParseError parse_error{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::unexpected(QStringLiteral("The model's %1 is not JSON").arg(what));
    }
    return doc.object();
}

class ChatStreamAssembler final : public IModelStreamAssembler {
public:
    std::expected<void, QString> feed(const SseEvent& event, QStringList* text_deltas) override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        const QByteArray data = event.data.trimmed();
        if (data.isEmpty()) {
            return {};
        }
        if (m_done) {
            return fail(QStringLiteral("The model's stream continued after its final event"));
        }
        if (data == kDoneSentinel) {
            m_done = true;
            return {};
        }
        const std::expected<QJsonObject, QString> chunk =
            jsonObject(data, QStringLiteral("stream event"));
        if (!chunk) {
            return fail(chunk.error());
        }
        if (auto taken = m_accumulator.take(*chunk, text_deltas); !taken) {
            return fail(taken.error());
        }
        return {};
    }

    [[nodiscard]] bool isComplete() const noexcept override { return m_done && m_error.isEmpty(); }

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

    ChatAccumulator m_accumulator;
    QString m_error;
    bool m_done{false};
};

QString describeErrorObject(const QJsonObject& error) {
    const QString message = error.value(QStringLiteral("message")).toString();
    const QString type = error.value(QStringLiteral("type")).toString();
    if (!message.isEmpty()) {
        return type.isEmpty() ? message : QStringLiteral("%1: %2").arg(type, message);
    }
    return QStringLiteral("The model vendor returned an error");
}

}  // namespace

std::expected<ModelWireHttpRequest, QString> ChatWire::encode(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const QString& model,
    const ModelWireOptions& options) const {
    if (const QString refusal = chatVendorRefusal(request, vendor, model); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    if (const QString invalid = ResponsesWire::requestError(request); !invalid.isEmpty()) {
        return std::unexpected(invalid);
    }
    const std::expected<QJsonArray, QString> messages = chatMessages(request, vendor.quirks);
    if (!messages) {
        return std::unexpected(messages.error());
    }
    QJsonObject root{
        {QStringLiteral("model"), model.trimmed()},
        {QStringLiteral("messages"), *messages},
    };
    appendTools(&root, request, vendor.quirks, options.stream);
    if (options.stream) {
        root.insert(QStringLiteral("stream"), true);
        if (vendor.quirks.usage_needs_opt_in) {
            root.insert(QStringLiteral("stream_options"),
                        QJsonObject{{QStringLiteral("include_usage"), true}});
        }
    }
    if (request.max_output_tokens > 0 && !vendor.quirks.output_cap_param.isEmpty()) {
        root.insert(vendor.quirks.output_cap_param, request.max_output_tokens);
    }
    if (const QString refusal = appendReasoning(&root, request, vendor, model.trimmed());
        !refusal.isEmpty()) {
        return std::unexpected(refusal);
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
    };
    appendVendorExtras(&root, &http.headers, vendor);
    http.body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return http;
}

std::expected<OpenAIResponseResult, QString> ChatWire::decode(const QByteArray& body) const {
    if (body.size() > kModelResponseMaxBodyBytes) {
        return std::unexpected(QStringLiteral("The model's answer is larger than its limit"));
    }
    if (const QString error = extractApiError(body); !error.isEmpty()) {
        return std::unexpected(error);
    }
    const std::expected<QJsonObject, QString> object = jsonObject(body, QStringLiteral("answer"));
    if (!object) {
        return std::unexpected(object.error());
    }
    ChatAccumulator accumulator;
    QStringList ignored;
    if (auto taken = accumulator.take(*object, &ignored); !taken) {
        return std::unexpected(taken.error());
    }
    return accumulator.finish();
}

std::unique_ptr<IModelStreamAssembler> ChatWire::streamAssembler() const {
    return std::make_unique<ChatStreamAssembler>();
}

std::expected<QStringList, QString> ChatWire::decodeModelsList(const QByteArray& body) const {
    // Every chat vendor here answers {"data": [{"id": ...}]}, the shape ResponsesWire reads.
    QString error;
    QStringList models = ResponsesWire::parseModelsList(body, &error);
    if (!error.isEmpty()) {
        return std::unexpected(error);
    }
    return models;
}

QString ChatWire::decodeApiError(const QByteArray& body) const {
    return extractApiError(body);
}

QString ChatWire::extractApiError(const QByteArray& body) {
    if (body.size() > kModelResponseMaxBodyBytes) {
        return {};
    }
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QJsonValue error = root.value(QStringLiteral("error"));
    if (error.isObject() && !error.toObject().isEmpty()) {
        return describeErrorObject(error.toObject());
    }
    if (error.isString() && !error.toString().trimmed().isEmpty()) {
        return error.toString();
    }
    if (root.value(QStringLiteral("object")).toString() == QLatin1String("error")) {
        return describeErrorObject(root);
    }
    const QJsonValue detail = root.value(QStringLiteral("detail"));
    if (detail.isString() && !detail.toString().trimmed().isEmpty()) {
        return detail.toString();
    }
    return {};
}

}  // namespace sak::ai
