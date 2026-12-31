// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_wire_gemini.h"

#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_wire_chat.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_model_wire_shared.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr auto kWirePathField = "wire_path";
constexpr auto kReasoningFormat = "gemini";
constexpr auto kCallIdField = "call_id";
constexpr auto kModelsPrefix = "models/";
constexpr auto kFinishStop = "STOP";

/// The keys of Gemini's OpenAPI 3.0 schema subset (as prior research lists them).
constexpr std::array kSchemaKeys{
    QLatin1StringView("anyOf"),
    QLatin1StringView("default"),
    QLatin1StringView("description"),
    QLatin1StringView("enum"),
    QLatin1StringView("example"),
    QLatin1StringView("format"),
    QLatin1StringView("items"),
    QLatin1StringView("maxItems"),
    QLatin1StringView("maximum"),
    QLatin1StringView("maxLength"),
    QLatin1StringView("maxProperties"),
    QLatin1StringView("minItems"),
    QLatin1StringView("minimum"),
    QLatin1StringView("minLength"),
    QLatin1StringView("minProperties"),
    QLatin1StringView("nullable"),
    QLatin1StringView("pattern"),
    QLatin1StringView("properties"),
    QLatin1StringView("propertyOrdering"),
    QLatin1StringView("required"),
    QLatin1StringView("title"),
    QLatin1StringView("type"),
};

/// Gemini's thinking levels (thinkingConfig.thinkingLevel on 3.x models).
constexpr std::array kThinkingLevels{
    QLatin1StringView("minimal"),
    QLatin1StringView("low"),
    QLatin1StringView("medium"),
    QLatin1StringView("high"),
};

// ======================================================================================
// Encode
// ======================================================================================

QJsonObject textPart(const QString& text) {
    return QJsonObject{{QStringLiteral("text"), text}};
}

QString geminiRefusal(const OpenAIResponseRequest& request,
                      const ModelVendorPreset& vendor,
                      const QString& model) {
    static const QRegularExpression kModelName(QStringLiteral("^[A-Za-z0-9._-]+$"));
    if (vendor.family != ModelWireFamily::Gemini) {
        return QStringLiteral("Vendor %1 does not use the Gemini generateContent wire")
            .arg(vendor.id);
    }
    if (!vendor.row.value(QLatin1StringView(kWirePathField)).toString().startsWith(u'/')) {
        return QStringLiteral("Vendor %1 names no generateContent path").arg(vendor.id);
    }
    // Gemini keeps no conversation: the history is replayed instead (plan 4.2).
    if (!request.previous_response_id.trimmed().isEmpty()) {
        return QStringLiteral(
                   "Vendor %1 keeps no conversation, so a previous response cannot be continued")
            .arg(vendor.id);
    }
    if (model.trimmed().isEmpty()) {
        return QStringLiteral("The model is empty");
    }
    if (!kModelName.match(model.trimmed()).hasMatch()) {
        return QStringLiteral("The model name %1 cannot be part of a Gemini address")
            .arg(model.trimmed());
    }
    if (request.enable_web_search) {
        return QStringLiteral("Web search is not available with %1").arg(vendor.label);
    }
    return {};
}

/// A tool result as functionResponse.response: the output's JSON object as it is (the capture
/// replays {"timezone", "time"} so), anything else as {"result": text} (prior research).
QJsonObject functionResponseBody(const QString& output) {
    const std::optional<QJsonObject> object = toolArgumentsObject(output);
    if (object.has_value() && !output.trimmed().isEmpty()) {
        return *object;
    }
    return QJsonObject{{QStringLiteral("result"), output}};
}

/// The contents being built: one content per run of a role.
class GeminiContents {
public:
    explicit GeminiContents(const QVector<OpenAIHistoryItem>& history) {
        for (const OpenAIHistoryItem& item : history) {
            if (item.type == OpenAIHistoryItem::Type::FunctionCall) {
                m_call_names.insert(item.call_id, item.name);
            } else if (item.type == OpenAIHistoryItem::Type::Reasoning) {
                keepSignature(item.opaque);
            }
        }
    }

    /// One replayed item; the reason when it cannot be sent.
    [[nodiscard]] QString addHistory(const OpenAIHistoryItem& item) {
        switch (item.type) {
        case OpenAIHistoryItem::Type::UserMessage:
            add(QStringLiteral("user"), textPart(item.text));
            return {};
        case OpenAIHistoryItem::Type::AssistantMessage:
            add(QStringLiteral("model"), textPart(item.text));
            return {};
        case OpenAIHistoryItem::Type::FunctionCall:
            return addCall(item);
        case OpenAIHistoryItem::Type::FunctionOutput:
            add(QStringLiteral("user"), responsePart(item.call_id, item.output));
            return {};
        case OpenAIHistoryItem::Type::Reasoning:
            return {};  // its signature rides on the call it signed
        }
        return QStringLiteral("A history item has an unknown type");
    }

    /// A tool result for this turn; refused unless its call is in the replayed history.
    [[nodiscard]] bool addOutput(const OpenAIFunctionOutput& output) {
        if (!m_call_names.contains(output.call_id)) {
            return false;
        }
        add(QStringLiteral("user"), responsePart(output.call_id, output.output));
        return true;
    }

    void add(const QString& role, const QJsonObject& part) {
        if (!m_contents.isEmpty()) {
            QJsonObject last = m_contents.last().toObject();
            if (last.value(QStringLiteral("role")).toString() == role) {
                QJsonArray parts = last.value(QStringLiteral("parts")).toArray();
                parts.append(part);
                last.insert(QStringLiteral("parts"), parts);
                m_contents.replace(m_contents.size() - 1, last);
                return;
            }
        }
        m_contents.append(QJsonObject{
            {QStringLiteral("role"), role},
            {QStringLiteral("parts"), QJsonArray{part}},
        });
    }

    [[nodiscard]] QJsonArray take() { return std::exchange(m_contents, {}); }

private:
    /// A thought signature Gemini gave with a call, kept as Gemini's own reasoning item.
    void keepSignature(const QJsonObject& opaque) {
        const QString signature = modelReasoningContent(opaque,
                                                        QString::fromLatin1(kReasoningFormat));
        const QString call_id = opaque.value(QLatin1StringView(kCallIdField)).toString();
        if (!signature.isEmpty() && !call_id.isEmpty()) {
            m_signatures.insert(call_id, signature);
        }
    }

    QString addCall(const OpenAIHistoryItem& item) {
        const std::optional<QJsonObject> args = toolArgumentsObject(item.arguments_json);
        if (!args.has_value()) {
            return QStringLiteral("The replayed call %1 has arguments that are not a JSON object")
                .arg(item.call_id);
        }
        // The signature goes back on the part it came on; a call S.A.K. holds none for takes the
        // value Gemini documents for it (as prior research sends it).
        const QString signature =
            m_signatures.value(item.call_id, QString::fromLatin1(kGeminiSkipThoughtSignature));
        add(QStringLiteral("model"),
            QJsonObject{
                {
                    QStringLiteral("functionCall"),
                    QJsonObject{
                        {QStringLiteral("name"), item.name},
                        {QStringLiteral("args"), *args},
                        {QStringLiteral("id"), item.call_id},
                    },
                },
                {QStringLiteral("thoughtSignature"), signature},
            });
        return {};
    }

    [[nodiscard]] QJsonObject responsePart(const QString& call_id, const QString& output) const {
        return QJsonObject{
            {
                QStringLiteral("functionResponse"),
                QJsonObject{
                    {QStringLiteral("id"), call_id},
                    {QStringLiteral("name"), m_call_names.value(call_id)},
                    {QStringLiteral("response"), functionResponseBody(output)},
                },
            },
        };
    }

    QHash<QString, QString> m_call_names;
    QHash<QString, QString> m_signatures;
    QJsonArray m_contents;
};

/// One attachment as a part; empty with @p refusal set when Gemini cannot take it here.
QJsonObject attachmentPart(const OpenAIInputAttachment& attachment, QString* refusal) {
    const auto inline_data = [](const ModelInlineData& data) {
        return QJsonObject{
            {
                QStringLiteral("inlineData"),
                QJsonObject{
                    {QStringLiteral("mimeType"), data.media_type},
                    {QStringLiteral("data"), data.base64},
                },
            },
        };
    };
    switch (attachment.type) {
    case OpenAIInputAttachment::Type::Text:
        return textPart(attachmentContextText(attachment));
    case OpenAIInputAttachment::Type::Image:
        if (const std::optional<ModelInlineData> image = parseModelDataUrl(attachment.image_url);
            image.has_value() && image->media_type.startsWith(QLatin1String("image/"))) {
            return inline_data(*image);
        }
        *refusal = QStringLiteral("%1 cannot be sent: Gemini takes images as inline data")
                       .arg(attachmentName(attachment));
        return {};
    case OpenAIInputAttachment::Type::File:
        if (const std::optional<ModelInlineData> pdf = pdfAttachmentData(attachment)) {
            return inline_data(*pdf);
        }
        break;
    }
    *refusal = QStringLiteral("%1 cannot be sent: Gemini takes PDF documents only here")
                   .arg(attachmentName(attachment));
    return {};
}

std::expected<QJsonArray, QString> geminiContents(const OpenAIResponseRequest& request) {
    GeminiContents builder(request.history);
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
        builder.add(QStringLiteral("user"), textPart(message.text));
    }
    if (!request.function_outputs.isEmpty()) {
        return builder.take();
    }
    if (!request.input.isEmpty()) {
        builder.add(QStringLiteral("user"), textPart(request.input));
    }
    for (const OpenAIInputAttachment& attachment : request.attachments) {
        QString refusal;
        const QJsonObject part = attachmentPart(attachment, &refusal);
        if (!refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        builder.add(QStringLiteral("user"), part);
    }
    return builder.take();
}

void appendTools(QJsonObject* root, const OpenAIResponseRequest& request) {
    const QJsonArray offered = offeredToolDefinitions(request);
    if (offered.isEmpty()) {
        return;  // an empty tool list is never sent (plan 4.6)
    }
    QJsonArray declarations;
    for (const QJsonValue value : offered) {
        const QJsonObject tool = value.toObject();
        declarations.append(QJsonObject{
            {QStringLiteral("name"), tool.value(QStringLiteral("name"))},
            {QStringLiteral("description"), tool.value(QStringLiteral("description"))},
            {
                QStringLiteral("parameters"),
                GeminiWire::parametersSubset(tool.value(QStringLiteral("parameters")).toObject()),
            },
        });
    }
    root->insert(QStringLiteral("tools"),
                 QJsonArray{QJsonObject{{QStringLiteral("functionDeclarations"), declarations}}});
    root->insert(QStringLiteral("toolConfig"),
                 QJsonObject{
                     {
                         QStringLiteral("functionCallingConfig"),
                         QJsonObject{{QStringLiteral("mode"), QStringLiteral("AUTO")}},
                     },
                 });
}

/// maxOutputTokens when the request names a cap, and thinkingLevel for a model whose effort
/// levels are known and include the request's (the captured form,
/// tests/fixtures/ai_vendors/gemini/04-cache-call-1.json).
void appendGeneration(QJsonObject* root,
                      const OpenAIResponseRequest& request,
                      const ModelVendorPreset& vendor,
                      const QString& model) {
    QJsonObject generation;
    if (request.max_output_tokens > 0) {
        generation.insert(QStringLiteral("maxOutputTokens"), request.max_output_tokens);
    }
    const QString effort = request.reasoning_effort.trimmed().toLower();
    const std::optional<QStringList> levels =
        ModelCapabilityRecord::fromVendorRow(vendor, model).effort_levels.value;
    const bool is_level = std::ranges::any_of(kThinkingLevels, [&effort](QLatin1StringView level) {
        return effort == level;
    });
    if (is_level && levels.has_value() && levels->contains(effort)) {
        generation.insert(QStringLiteral("thinkingConfig"),
                          QJsonObject{{QStringLiteral("thinkingLevel"), effort}});
    }
    if (!generation.isEmpty()) {
        root->insert(QStringLiteral("generationConfig"), generation);
    }
}

QJsonValue schemaSubset(const QJsonValue& node);

QJsonObject propertiesSubset(const QJsonObject& properties) {
    QJsonObject out;
    for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
        out.insert(it.key(), schemaSubset(it.value()));
    }
    return out;
}

/// One schema node with only the keys Gemini takes; sub-schemas (properties, items, anyOf) the
/// same way, other values as they are.
QJsonValue schemaSubset(const QJsonValue& node) {
    if (node.isArray()) {
        QJsonArray out;
        for (const QJsonValue entry : node.toArray()) {
            out.append(schemaSubset(entry));
        }
        return out;
    }
    if (!node.isObject()) {
        return node;
    }
    QJsonObject out;
    const QJsonObject object = node.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const QString key = it.key();
        if (std::ranges::none_of(kSchemaKeys,
                                 [&key](QLatin1StringView kept) { return key == kept; })) {
            continue;
        }
        if (key == QLatin1String("properties")) {
            out.insert(key, propertiesSubset(it.value().toObject()));
        } else if (key == QLatin1String("items") || key == QLatin1String("anyOf")) {
            out.insert(key, schemaSubset(it.value()));
        } else {
            out.insert(key, it.value());
        }
    }
    return out;
}

// ======================================================================================
// Decode
// ======================================================================================

struct GeminiCall {
    QString id;
    QString name;
    QJsonValue args;
    QString signature;
};

/// Gemini leaves zero counts out, so a missing count is zero; all missing means the chunk says
/// nothing about usage.
bool hasUsageCounts(const QJsonObject& usage) {
    static constexpr std::array<QLatin1StringView, 5> kCountFields{
        QLatin1StringView("promptTokenCount"),
        QLatin1StringView("candidatesTokenCount"),
        QLatin1StringView("cachedContentTokenCount"),
        QLatin1StringView("thoughtsTokenCount"),
        QLatin1StringView("totalTokenCount"),
    };
    return std::ranges::any_of(kCountFields,
                               [&usage](QLatin1StringView field) { return usage.contains(field); });
}

/// usageMetadata as canonical counts (thinking is billed as output); all zero (unknown) when a
/// count is not one or the cached part exceeds the prompt.
TokenUsage geminiUsage(const QJsonObject& usage) {
    TokenUsage out;
    const auto count = [&usage](const char* field) {
        return modelTokenCountOrZero(usage.value(QLatin1StringView(field)));
    };
    const std::optional<qint64> prompt = count("promptTokenCount");
    const std::optional<qint64> candidates = count("candidatesTokenCount");
    const std::optional<qint64> cached = count("cachedContentTokenCount");
    const std::optional<qint64> thoughts = count("thoughtsTokenCount");
    const std::optional<qint64> total = count("totalTokenCount");
    if (!prompt || !candidates || !cached || !thoughts || !total || *cached > *prompt) {
        return out;
    }
    out.input_tokens = *prompt;
    out.cached_input_tokens = *cached;
    out.output_tokens = *candidates + *thoughts;
    out.reasoning_tokens = *thoughts;
    out.total_tokens = *total > 0 ? *total : out.input_tokens + out.output_tokens;
    return out;
}

/// Why a finishReason is not a completed answer; empty when it is.
QString finishRefusal(const QString& finish) {
    if (finish == QLatin1String(kFinishStop)) {
        return {};
    }
    if (finish.isEmpty()) {
        return QStringLiteral("The model's response ended before it completed");
    }
    if (finish == QLatin1String("MAX_TOKENS")) {
        return QStringLiteral("The model's answer was cut off at its output limit");
    }
    if (finish == QLatin1String("MALFORMED_FUNCTION_CALL")) {
        return QStringLiteral("The model's response contained a malformed function call");
    }
    return QStringLiteral("Gemini stopped the model's answer (finishReason: %1)").arg(finish);
}

/// Everything a generateContent answer streams (or one body holds), checked when it ends.
class GeminiAccumulator {
public:
    [[nodiscard]] std::expected<void, QString> take(const QJsonObject& chunk,
                                                    QStringList* text_deltas) {
        if (chunk.contains(QStringLiteral("error"))) {
            const QString error = ChatWire::extractApiError(QJsonDocument(chunk).toJson());
            return std::unexpected(
                QStringLiteral("The model's stream reported an error: %1")
                    .arg(error.isEmpty() ? QStringLiteral("no message") : error));
        }
        if (!isAnswerChunk(chunk)) {
            return std::unexpected(
                QStringLiteral("The model's stream sent an event that is no answer"));
        }
        m_seen = true;
        if (m_response_id.isEmpty()) {
            m_response_id = chunk.value(QStringLiteral("responseId")).toString();
        }
        const QJsonObject usage = chunk.value(QStringLiteral("usageMetadata")).toObject();
        if (hasUsageCounts(usage)) {
            m_usage = geminiUsage(usage);
        }
        const QString blocked = chunk.value(QStringLiteral("promptFeedback"))
                                    .toObject()
                                    .value(QStringLiteral("blockReason"))
                                    .toString();
        if (!blocked.isEmpty()) {
            return std::unexpected(QStringLiteral("Gemini blocked the request (%1)").arg(blocked));
        }
        const QJsonArray candidates = chunk.value(QStringLiteral("candidates")).toArray();
        if (candidates.size() > 1) {
            return std::unexpected(QStringLiteral("The model sent more than one answer"));
        }
        return candidates.isEmpty() ? std::expected<void, QString>()
                                    : takeCandidate(candidates.at(0).toObject(), text_deltas);
    }

    [[nodiscard]] bool isComplete() const noexcept { return !m_finish.isEmpty(); }

    /// The answer, or why there is none. With @p accept_output_limited, an answer cut off at its
    /// output limit (MAX_TOKENS) is its text so far with output_limited set and no tool call.
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> finish(
        bool accept_output_limited = false) const {
        if (accept_output_limited && m_seen && m_finish == QLatin1String("MAX_TOKENS")) {
            return outputLimited();
        }
        return completeAnswer();
    }

    /// The answer, refused unless it completed (every caller's rule but the engine's opt-in).
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> completeAnswer() const {
        if (!m_seen) {
            return std::unexpected(
                QStringLiteral("The model's response ended before it completed"));
        }
        if (const QString refusal = finishRefusal(m_finish); !refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        OpenAIResponseResult result;
        result.id = m_response_id;
        result.output_text = m_text;
        result.usage = m_usage;
        for (qsizetype index = 0; index < m_calls.size(); ++index) {
            if (auto taken = takeCall(m_calls.at(index), index, &result); !taken) {
                return std::unexpected(taken.error());
            }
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
        partial.id = m_response_id;
        partial.output_text = m_text;
        partial.usage = m_usage;
        partial.output_limited = true;  // the calls so far are dropped
        return partial;
    }

private:
    /// Gemini sends no heartbeat: a JSON event with none of an answer's fields is not one.
    [[nodiscard]] static bool isAnswerChunk(const QJsonObject& chunk) {
        return chunk.contains(QStringLiteral("candidates")) ||
               chunk.contains(QStringLiteral("usageMetadata")) ||
               chunk.contains(QStringLiteral("responseId")) ||
               chunk.contains(QStringLiteral("modelVersion")) ||
               chunk.contains(QStringLiteral("promptFeedback"));
    }

    std::expected<void, QString> takeCandidate(const QJsonObject& candidate,
                                               QStringList* text_deltas) {
        const QString finish = candidate.value(QStringLiteral("finishReason")).toString();
        if (!finish.isEmpty()) {
            m_finish = finish;
        }
        const QJsonArray parts = candidate.value(QStringLiteral("content"))
                                     .toObject()
                                     .value(QStringLiteral("parts"))
                                     .toArray();
        for (const QJsonValue value : parts) {
            if (auto taken = takePart(value.toObject(), text_deltas); !taken) {
                return taken;
            }
        }
        return {};
    }

    std::expected<void, QString> takePart(const QJsonObject& part, QStringList* text_deltas) {
        if (part.contains(QStringLiteral("functionCall"))) {
            return takeFunctionCall(part);
        }
        if (part.value(QStringLiteral("thought")).toBool()) {
            return {};  // a thought summary: not the answer, and not shown
        }
        const QString text = part.value(QStringLiteral("text")).toString();
        if (!text.isEmpty()) {
            m_text += text;
            text_deltas->append(text);
        }
        return {};
    }

    std::expected<void, QString> takeFunctionCall(const QJsonObject& part) {
        if (m_calls.size() >= kGeminiMaxToolCalls) {
            return std::unexpected(QStringLiteral("The model's response held too many tool calls"));
        }
        const QJsonObject call = part.value(QStringLiteral("functionCall")).toObject();
        m_calls.append({
            .id = call.value(QStringLiteral("id")).toString(),
            .name = call.value(QStringLiteral("name")).toString(),
            .args = call.value(QStringLiteral("args")),
            .signature = part.value(QStringLiteral("thoughtSignature")).toString(),
        });
        return {};
    }

    /// One call into the result, with a deterministic id where Gemini gave none (prior
    /// research: call_<responseId>_<n>), and its thought signature kept for replay.
    std::expected<void, QString> takeCall(const GeminiCall& call,
                                          qsizetype index,
                                          OpenAIResponseResult* result) const {
        // A call needs its name, and an id: Gemini's own, or one made from the response's id.
        if (call.name.isEmpty() || (call.id.isEmpty() && m_response_id.isEmpty())) {
            return std::unexpected(QStringLiteral(
                "The model's response contained a function call missing its id or name"));
        }
        if (!call.args.isUndefined() && !call.args.isObject()) {
            return std::unexpected(
                QStringLiteral("The model's response contained a function call whose arguments "
                               "are not a JSON object"));
        }
        const QString arguments =
            QString::fromUtf8(QJsonDocument(call.args.toObject()).toJson(QJsonDocument::Compact));
        if (arguments.size() > kGeminiMaxArgumentChars) {
            return std::unexpected(
                QStringLiteral("A tool call's arguments are longer than %1 characters")
                    .arg(kGeminiMaxArgumentChars));
        }
        const QString id =
            call.id.isEmpty()
                ? QStringLiteral("call_%1_%2").arg(m_response_id, QString::number(index))
                : call.id;
        result->function_calls.append(
            {.call_id = id, .name = call.name, .arguments_json = arguments});
        if (!call.signature.isEmpty()) {
            QJsonObject item = modelReasoningItem(QString::fromLatin1(kReasoningFormat),
                                                  call.signature);
            item.insert(QLatin1StringView(kCallIdField), id);
            result->reasoning_items.append(item);
        }
        return {};
    }

    bool m_seen{false};
    QString m_response_id;
    QString m_text;
    QString m_finish;
    TokenUsage m_usage;
    QVector<GeminiCall> m_calls;
};

class GeminiStreamAssembler final : public IModelStreamAssembler {
public:
    std::expected<void, QString> feed(const SseEvent& event, QStringList* text_deltas) override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        const QByteArray data = event.data.trimmed();
        if (data.isEmpty()) {
            return {};
        }
        const std::expected<QJsonObject, QString> chunk =
            modelJsonObject(data, QStringLiteral("stream event"));
        if (!chunk) {
            return fail(chunk.error());
        }
        if (auto taken = m_accumulator.take(*chunk, text_deltas); !taken) {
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

    GeminiAccumulator m_accumulator;
    QString m_error;
};

}  // namespace

QJsonObject GeminiWire::parametersSubset(const QJsonObject& schema) {
    return schemaSubset(schema).toObject();
}

std::expected<ModelWireHttpRequest, QString> GeminiWire::encode(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const QString& model,
    const ModelWireOptions& options) const {
    if (const QString refusal = geminiRefusal(request, vendor, model); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    if (const QString invalid = ResponsesWire::requestError(request); !invalid.isEmpty()) {
        return std::unexpected(invalid);
    }
    const std::expected<QJsonArray, QString> contents = geminiContents(request);
    if (!contents) {
        return std::unexpected(contents.error());
    }
    if (contents->isEmpty()) {
        return std::unexpected(QStringLiteral("Message is empty"));
    }
    const QString name = model.trimmed();
    QJsonObject root{{QStringLiteral("contents"), *contents}};
    if (!request.instructions.isEmpty()) {
        root.insert(QStringLiteral("systemInstruction"),
                    QJsonObject{
                        {QStringLiteral("parts"), QJsonArray{textPart(request.instructions)}},
                    });
    }
    appendTools(&root, request);
    appendGeneration(&root, request, vendor, name);
    ModelWireHttpRequest http;
    http.method = QByteArrayLiteral("POST");
    http.path = vendor.row.value(QLatin1StringView(kWirePathField)).toString() + name +
                (options.stream ? QStringLiteral(":streamGenerateContent?alt=sse")
                                : QStringLiteral(":generateContent"));
    http.headers = {
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
        {
            QByteArrayLiteral("Accept"),
            options.stream ? QByteArrayLiteral("text/event-stream")
                           : QByteArrayLiteral("application/json"),
        },
    };
    http.body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return http;
}

std::expected<OpenAIResponseResult, QString> GeminiWire::decode(const QByteArray& body) const {
    if (body.size() > kModelResponseMaxBodyBytes) {
        return std::unexpected(QStringLiteral("The model's answer is larger than its limit"));
    }
    const std::expected<QJsonObject, QString> answer = modelJsonObject(body,
                                                                       QStringLiteral("answer"));
    if (!answer) {
        return std::unexpected(answer.error());
    }
    GeminiAccumulator accumulator;
    QStringList ignored;
    if (auto taken = accumulator.take(*answer, &ignored); !taken) {
        return std::unexpected(taken.error());
    }
    return accumulator.finish();
}

std::unique_ptr<IModelStreamAssembler> GeminiWire::streamAssembler() const {
    return std::make_unique<GeminiStreamAssembler>();
}

std::expected<QStringList, QString> GeminiWire::decodeModelsList(const QByteArray& body) const {
    const std::expected<QJsonObject, QString> root = modelJsonObject(body,
                                                                     QStringLiteral("model list"));
    if (!root) {
        return std::unexpected(root.error());
    }
    if (!root->value(QStringLiteral("models")).isArray()) {
        return std::unexpected(QStringLiteral("Gemini's model list holds no models"));
    }
    if (!root->value(QStringLiteral("nextPageToken")).toString().isEmpty()) {
        return std::unexpected(
            QStringLiteral("Gemini's model list has more pages than S.A.K. reads"));
    }
    QStringList models;
    for (const QJsonValue value : root->value(QStringLiteral("models")).toArray()) {
        const QJsonObject entry = value.toObject();
        const QString name = entry.value(QStringLiteral("name")).toString();
        if (!entry.value(QStringLiteral("supportedGenerationMethods"))
                 .toArray()
                 .contains(QJsonValue(QStringLiteral("generateContent"))) ||
            !name.startsWith(QLatin1String(kModelsPrefix))) {
            continue;  // embeddings and the like: S.A.K. speaks generateContent only
        }
        models.append(name.sliced(QLatin1StringView(kModelsPrefix).size()));
    }
    models.removeDuplicates();
    std::ranges::sort(models, [](const QString& left, const QString& right) {
        return left.localeAwareCompare(right) < 0;
    });
    return models;
}

QString GeminiWire::decodeApiError(const QByteArray& body) const {
    return ChatWire::extractApiError(body);
}

}  // namespace sak::ai
