// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_wire_responses.h"

#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_token_usage_tracker.h"

#include <QCryptographicHash>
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

// The parser's own ceiling: a body past it is refused before it is parsed and copied.
constexpr qint64 kMaxResponseBodyBytes = kModelResponseMaxBodyBytes;
// The digest prompt-cache key (Meta): a fixed prefix and the first 32 hex digits of a SHA-256.
constexpr auto kPromptCacheKeyPrefix = "sak-utility-";
constexpr qsizetype kPromptCacheDigestChars = 32;

[[nodiscard]] QString firstNonEmptyError(const QString& first, const QString& fallback) {
    return first.trimmed().isEmpty() ? fallback : first;
}

[[nodiscard]] QString contentTextFromValue(const QJsonValue& value) {
    if (value.isString()) {
        return value.toString();
    }

    if (!value.isArray()) {
        return {};
    }

    QStringList parts;
    const auto array = value.toArray();
    for (const auto& item_value : array) {
        const auto item = item_value.toObject();
        const QString type = item.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("output_text") || type == QLatin1String("text") ||
            type == QLatin1String("input_text")) {
            const QString text = item.value(QStringLiteral("text")).toString();
            if (!text.isEmpty()) {
                parts.append(text);
            }
        } else if (type == QLatin1String("refusal")) {
            // Surface a model refusal as visible output rather than dropping it, which
            // would otherwise degrade into a misleading "no output text" error.
            const QString refusal = item.value(QStringLiteral("refusal")).toString();
            if (!refusal.isEmpty()) {
                parts.append(refusal);
            }
        }
    }
    return parts.join(QString());
}

void collectCitationsFromValue(const QJsonValue& value, QVector<OpenAIUrlCitation>& citations) {
    if (!value.isArray()) {
        return;
    }
    for (const auto& item_value : value.toArray()) {
        const auto item = item_value.toObject();
        const auto annotations = item.value(QStringLiteral("annotations")).toArray();
        for (const auto& annotation_value : annotations) {
            const auto annotation = annotation_value.toObject();
            if (annotation.value(QStringLiteral("type")).toString() !=
                QLatin1String("url_citation")) {
                continue;
            }
            OpenAIUrlCitation citation;
            citation.url = annotation.value(QStringLiteral("url")).toString();
            citation.title = annotation.value(QStringLiteral("title")).toString();
            citation.start_index = annotation.value(QStringLiteral("start_index")).toInt(-1);
            citation.end_index = annotation.value(QStringLiteral("end_index")).toInt(-1);
            if (!citation.url.isEmpty()) {
                citations.append(citation);
            }
        }
    }
}

std::optional<QJsonObject> responseRootObject(const QByteArray& data, QString* error_message) {
    if (data.size() > kMaxResponseBodyBytes) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("OpenAI response body exceeds the size limit");
        }
        return std::nullopt;
    }
    QJsonParseError parse_error;
    const auto doc = QJsonDocument::fromJson(data, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error_message != nullptr) {
            *error_message = firstNonEmptyError(parse_error.errorString(),
                                                QStringLiteral("Invalid OpenAI response JSON"));
        }
        return std::nullopt;
    }
    const QString api_error = ResponsesWire::extractApiError(data);
    if (!api_error.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = api_error;
        }
        return std::nullopt;
    }
    return doc.object();
}

// Return a non-empty error if the response is flagged incomplete (e.g. truncated by
// max_output_tokens), else an empty string.
[[nodiscard]] QString incompleteResponseError(const QJsonObject& root) {
    if (root.value(QStringLiteral("status")).toString() != QStringLiteral("incomplete")) {
        return {};
    }
    const QString reason = root.value(QStringLiteral("incomplete_details"))
                               .toObject()
                               .value(QStringLiteral("reason"))
                               .toString();
    return reason.isEmpty() ? QStringLiteral("OpenAI response is incomplete")
                            : QStringLiteral("OpenAI response is incomplete: %1").arg(reason);
}

// Return a non-empty error if the response terminated in a failed state. A status of
// "failed" carries no usable output and may include partial/dangerous tool calls, so it
// must fail closed rather than be treated as a normal (empty) completion.
[[nodiscard]] QString failedResponseError(const QJsonObject& root) {
    if (root.value(QStringLiteral("status")).toString() != QStringLiteral("failed")) {
        return {};
    }
    const QJsonObject error = root.value(QStringLiteral("error")).toObject();
    QString plan = chatGptPlanErrorText(error.value(QStringLiteral("code")).toString());
    if (!plan.isEmpty()) {
        return plan;
    }
    const QString reason = error.value(QStringLiteral("message")).toString();
    return reason.isEmpty() ? QStringLiteral("OpenAI response failed")
                            : QStringLiteral("OpenAI response failed: %1").arg(reason);
}

// Non-empty when the response reached any non-success state that must fail closed
// instead of being read as a usable answer.
[[nodiscard]] QString terminalResponseError(const QJsonObject& root) {
    QString incomplete = incompleteResponseError(root);
    if (!incomplete.isEmpty()) {
        return incomplete;
    }
    QString failed = failedResponseError(root);
    if (!failed.isEmpty()) {
        return failed;
    }
    // Fail closed on any other non-success status. The synchronous /v1/responses
    // endpoint returns a terminal response object; a status that is present but not
    // "completed" (cancelled, in_progress, queued, or an unrecognized/wrong-typed
    // value) carries no output that can be trusted, so it must not be read as an
    // answer. A response with no status field (never produced by the live endpoint,
    // but used by unit fixtures) is left to the normal output/empty checks.
    const QJsonValue status_value = root.value(QStringLiteral("status"));
    if (status_value.isUndefined() || status_value.isNull()) {
        return {};
    }
    if (!status_value.isString()) {
        return QStringLiteral("OpenAI response status was not a string");
    }
    const QString status = status_value.toString();
    if (status != QStringLiteral("completed")) {
        return QStringLiteral("OpenAI response is not complete (status: %1)").arg(status);
    }
    return {};
}

// Returns false when the item is a function_call missing its call_id or name -- a
// structurally-broken tool call. Such an item must poison the whole response rather than
// be silently dropped: dropping it would let a well-formed sibling call execute from a set
// the model only partially emitted, defeating atomic batch rejection downstream.
[[nodiscard]] bool appendFunctionCallFromOutputItem(OpenAIResponseResult* result,
                                                    const QJsonObject& item) {
    OpenAIFunctionCall call;
    call.call_id = item.value(QStringLiteral("call_id")).toString();
    call.name = item.value(QStringLiteral("name")).toString();
    call.arguments_json = item.value(QStringLiteral("arguments")).toString();
    if (call.call_id.isEmpty() || call.name.isEmpty()) {
        return false;
    }
    result->function_calls.append(call);
    return true;
}

void appendMessageFromOutputItem(OpenAIResponseResult* result,
                                 QStringList* output_parts,
                                 const QJsonObject& item) {
    const auto content_value = item.value(QStringLiteral("content"));
    const QString text = contentTextFromValue(content_value);
    if (!text.isEmpty()) {
        output_parts->append(text);
    }
    collectCitationsFromValue(content_value, result->citations);
}

// Returns false only when a function_call item is structurally broken (see
// appendFunctionCallFromOutputItem); other item types never fail parsing here.
[[nodiscard]] bool appendOutputItem(OpenAIResponseResult* result,
                                    QStringList* output_parts,
                                    const QJsonObject& item) {
    const QString type = item.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("function_call")) {
        return appendFunctionCallFromOutputItem(result, item);
    }
    if (type == QLatin1String("message")) {
        appendMessageFromOutputItem(result, output_parts, item);
    }
    if (type == QLatin1String("reasoning")) {
        // Kept whole and opaque: it goes back only to the model that wrote it (plan 4.2).
        result->reasoning_items.append(item);
    }
    return true;
}

// Parse the response "output" array into result/output_parts. Returns false (and sets a
// non-empty error) when any function_call item is structurally broken, so the whole
// response fails closed instead of dispatching a well-formed sibling from a partially
// parsed set.
[[nodiscard]] bool collectResponseOutput(const QJsonObject& root,
                                         OpenAIResponseResult* result,
                                         QStringList* output_parts,
                                         QString* error_message) {
    const QJsonArray output = root.value(QStringLiteral("output")).toArray();
    const bool collected =
        std::ranges::all_of(output, [result, output_parts](const QJsonValue& output_value) {
            return appendOutputItem(result, output_parts, output_value.toObject());
        });
    if (!collected && error_message != nullptr) {
        *error_message =
            QStringLiteral("OpenAI response contained a function call missing its call_id or name");
    }
    return collected;
}

// Report a terminal (non-success) response through the optional error out-parameter.
// Returns true when the response terminated in a non-success state and the caller must
// fail closed, dropping any partial output/calls.
[[nodiscard]] bool reportTerminalResponseError(const QJsonObject& root, QString* error_message) {
    const QString terminal = terminalResponseError(root);
    if (terminal.isEmpty()) {
        return false;
    }
    if (error_message != nullptr) {
        *error_message = terminal;
    }
    return true;
}

QJsonObject functionOutputInputItem(const QString& call_id, const QString& output) {
    QJsonObject item;
    item.insert(QStringLiteral("type"), QStringLiteral("function_call_output"));
    item.insert(QStringLiteral("call_id"), call_id);
    item.insert(QStringLiteral("output"), output);
    return item;
}

QJsonArray functionOutputInputItems(const QVector<OpenAIFunctionOutput>& outputs) {
    QJsonArray input_items;
    for (const auto& output : outputs) {
        input_items.append(functionOutputInputItem(output.call_id, output.output));
    }
    return input_items;
}

QJsonObject textContentItem(const QString& text) {
    QJsonObject item;
    item.insert(QStringLiteral("type"), QStringLiteral("input_text"));
    item.insert(QStringLiteral("text"), text);
    return item;
}

QString untrustedInputMessageError(const OpenAIResponseRequest& request) {
    if (!request.validation_error.trimmed().isEmpty()) {
        return request.validation_error.trimmed();
    }
    for (qsizetype index = 0; index < request.untrusted_input_messages.size(); ++index) {
        const OpenAIInputMessage& message = request.untrusted_input_messages.at(index);
        if (message.role != OpenAIInputMessageRole::User) {
            return QStringLiteral("OpenAI untrusted input message %1 has an unsupported role")
                .arg(index);
        }
        if (message.text.trimmed().isEmpty()) {
            return QStringLiteral("OpenAI untrusted input message %1 is empty").arg(index);
        }
    }
    return {};
}

QJsonObject userTextInputMessage(const QString& text) {
    QJsonObject message;
    message.insert(QStringLiteral("role"), QStringLiteral("user"));
    message.insert(QStringLiteral("content"), QJsonArray{textContentItem(text)});
    return message;
}

QJsonObject textAttachmentItem(const OpenAIInputAttachment& attachment) {
    return textContentItem(
        attachment.label.trimmed().isEmpty()
            ? attachment.text
            : QStringLiteral("Context: %1\n%2").arg(attachment.label, attachment.text));
}

QJsonObject imageAttachmentItem(const OpenAIInputAttachment& attachment) {
    QJsonObject item;
    if (!attachment.image_url.trimmed().isEmpty()) {
        item.insert(QStringLiteral("type"), QStringLiteral("input_image"));
        item.insert(QStringLiteral("image_url"), attachment.image_url);
    }
    return item;
}

QJsonObject fileAttachmentItem(const OpenAIInputAttachment& attachment) {
    QJsonObject item;
    if (attachment.file_data.trimmed().isEmpty() && attachment.filename.trimmed().isEmpty()) {
        return item;
    }
    item.insert(QStringLiteral("type"), QStringLiteral("input_file"));
    if (!attachment.filename.trimmed().isEmpty()) {
        item.insert(QStringLiteral("filename"), attachment.filename.trimmed());
    }
    if (!attachment.file_data.trimmed().isEmpty()) {
        item.insert(QStringLiteral("file_data"), attachment.file_data);
    }
    return item;
}

void addAttachmentDetail(QJsonObject* item, const OpenAIInputAttachment& attachment) {
    if (!item->isEmpty() && !attachment.detail.trimmed().isEmpty() &&
        attachment.detail != QLatin1String("auto")) {
        item->insert(QStringLiteral("detail"), attachment.detail.trimmed());
    }
}

QJsonObject attachmentContentItem(const OpenAIInputAttachment& attachment) {
    QJsonObject item;
    switch (attachment.type) {
    case OpenAIInputAttachment::Type::Text:
        item = textAttachmentItem(attachment);
        break;
    case OpenAIInputAttachment::Type::Image:
        item = imageAttachmentItem(attachment);
        break;
    case OpenAIInputAttachment::Type::File:
        item = fileAttachmentItem(attachment);
        break;
    }
    addAttachmentDetail(&item, attachment);
    return item;
}

QJsonObject attachmentInputMessage(const OpenAIResponseRequest& request) {
    QJsonArray content;
    content.append(textContentItem(request.input));
    for (const auto& attachment : request.attachments) {
        const QJsonObject item = attachmentContentItem(attachment);
        if (!item.isEmpty()) {
            content.append(item);
        }
    }
    QJsonObject message = userTextInputMessage(request.input);
    message.insert(QStringLiteral("content"), content);
    return message;
}

QJsonObject assistantTextInputMessage(const QString& text) {
    QJsonObject content_item;
    content_item.insert(QStringLiteral("type"), QStringLiteral("output_text"));
    content_item.insert(QStringLiteral("text"), text);
    QJsonObject message;
    message.insert(QStringLiteral("role"), QStringLiteral("assistant"));
    message.insert(QStringLiteral("content"), QJsonArray{content_item});
    return message;
}

QJsonObject functionCallInputItem(const OpenAIHistoryItem& item) {
    QJsonObject call;
    call.insert(QStringLiteral("type"), QStringLiteral("function_call"));
    call.insert(QStringLiteral("call_id"), item.call_id);
    call.insert(QStringLiteral("name"), item.name);
    call.insert(QStringLiteral("arguments"), item.arguments_json);
    return call;
}

QJsonObject historyInputItem(const OpenAIHistoryItem& item) {
    switch (item.type) {
    case OpenAIHistoryItem::Type::UserMessage:
        return userTextInputMessage(item.text);
    case OpenAIHistoryItem::Type::AssistantMessage:
        return assistantTextInputMessage(item.text);
    case OpenAIHistoryItem::Type::FunctionCall:
        return functionCallInputItem(item);
    case OpenAIHistoryItem::Type::FunctionOutput:
        return functionOutputInputItem(item.call_id, item.output);
    case OpenAIHistoryItem::Type::Reasoning:
        return item.opaque;
    }
    return {};
}

/// The replayed conversation, then this turn's own items.
QJsonArray withHistory(const QVector<OpenAIHistoryItem>& history, const QJsonArray& turn_items) {
    QJsonArray items;
    for (const OpenAIHistoryItem& item : history) {
        items.append(historyInputItem(item));
    }
    for (const QJsonValue item : turn_items) {
        items.append(item);
    }
    return items;
}

QString historyCallError(const OpenAIHistoryItem& item) {
    if (item.call_id.isEmpty() || item.name.isEmpty()) {
        return QStringLiteral("is a function call missing its call_id or name");
    }
    return {};
}

QString historyItemError(const OpenAIHistoryItem& item) {
    switch (item.type) {
    case OpenAIHistoryItem::Type::UserMessage:
    case OpenAIHistoryItem::Type::AssistantMessage:
        return item.text.trimmed().isEmpty() ? QStringLiteral("has no text") : QString();
    case OpenAIHistoryItem::Type::FunctionCall:
        return historyCallError(item);
    case OpenAIHistoryItem::Type::FunctionOutput:
        return item.call_id.isEmpty() ? QStringLiteral("is a function output missing its call_id")
                                      : QString();
    case OpenAIHistoryItem::Type::Reasoning:
        return item.opaque.value(QStringLiteral("type")).toString() == QLatin1String("reasoning")
                   ? QString()
                   : QStringLiteral("is not a reasoning item");
    }
    return QStringLiteral("has an unknown type");
}

/// A replayed history is checked as strictly as a response: one broken item refuses the request.
QString historyError(const OpenAIResponseRequest& request) {
    if (request.history.isEmpty()) {
        return {};
    }
    // Both would give the model the conversation twice; a caller that sets both is confused.
    if (!request.previous_response_id.trimmed().isEmpty()) {
        return QStringLiteral(
            "A request continues a previous response or replays its history, never both");
    }
    for (qsizetype index = 0; index < request.history.size(); ++index) {
        const QString item_error = historyItemError(request.history.at(index));
        if (!item_error.isEmpty()) {
            return QStringLiteral("History item %1 %2").arg(index).arg(item_error);
        }
    }
    return {};
}

QJsonValue responseInputValue(const OpenAIResponseRequest& request) {
    const bool has_function_outputs = !request.function_outputs.isEmpty();
    const bool has_untrusted_messages = !request.untrusted_input_messages.isEmpty();
    const bool has_attachments = !request.attachments.isEmpty();
    if (!has_function_outputs && !has_untrusted_messages && !has_attachments &&
        request.history.isEmpty()) {
        return request.input;
    }

    QJsonArray input_items;
    if (has_function_outputs) {
        input_items = functionOutputInputItems(request.function_outputs);
    }
    for (const OpenAIInputMessage& message : request.untrusted_input_messages) {
        input_items.append(userTextInputMessage(message.text));
    }
    if (!has_function_outputs && (!request.input.isEmpty() || has_attachments)) {
        input_items.append(attachmentInputMessage(request));
    }
    return withHistory(request.history, input_items);
}

QJsonObject reasoningObject(const OpenAIResponseRequest& request) {
    const QString effort = request.reasoning_effort.trimmed().toLower();
    if (effort.isEmpty() || effort == QLatin1String("none")) {
        return {};
    }
    QJsonObject reasoning;
    reasoning.insert(QStringLiteral("effort"), effort);
    return reasoning;
}

QJsonArray enabledToolDefinitions(const OpenAIResponseRequest& request) {
    QJsonArray tools;
    if (request.enable_web_search) {
        tools.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("web_search_preview")}});
    }
    for (const auto& tool : offeredToolDefinitions(request)) {
        tools.append(tool);
    }
    return tools;
}

void appendResponseOptionalFields(QJsonObject* root, const OpenAIResponseRequest& request) {
    const QString previous_response_id = request.previous_response_id.trimmed();
    const QString safety_identifier = request.safety_identifier.trimmed();
    const QString truncation = request.truncation.trimmed();
    const QString prompt_cache_key = request.prompt_cache_key.trimmed();
    if (!previous_response_id.isEmpty()) {
        root->insert(QStringLiteral("previous_response_id"), previous_response_id);
    }
    if (!safety_identifier.isEmpty()) {
        root->insert(QStringLiteral("safety_identifier"), safety_identifier);
    }
    if (!truncation.isEmpty()) {
        root->insert(QStringLiteral("truncation"), truncation);
    }
    if (!prompt_cache_key.isEmpty()) {
        root->insert(QStringLiteral("prompt_cache_key"), prompt_cache_key);
    }
    const QJsonObject reasoning = reasoningObject(request);
    if (!reasoning.isEmpty()) {
        root->insert(QStringLiteral("reasoning"), reasoning);
    }
    if (request.max_output_tokens > 0) {
        root->insert(QStringLiteral("max_output_tokens"), request.max_output_tokens);
    }
}

void appendResponseTools(QJsonObject* root, const OpenAIResponseRequest& request) {
    const QJsonArray tools = enabledToolDefinitions(request);
    if (tools.isEmpty()) {
        return;
    }
    root->insert(QStringLiteral("tools"), tools);
    root->insert(QStringLiteral("parallel_tool_calls"), false);
}

}  // namespace

OpenAIResponseResult ResponsesWire::parseResponseObject(const QByteArray& data,
                                                        QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    const auto root = responseRootObject(data, error_message);
    if (!root.has_value()) {
        return {};
    }

    OpenAIResponseResult result;
    result.id = root->value(QStringLiteral("id")).toString();
    result.raw_json = QString::fromUtf8(data);
    result.usage = TokenUsageTracker::fromJson(root->value(QStringLiteral("usage")).toObject());

    QStringList output_parts;
    // A function_call item missing its call_id or name is structurally broken; fail
    // closed on the whole response instead of dropping the item, so a well-formed
    // sibling call can never be dispatched from a partially-parsed set.
    if (!collectResponseOutput(*root, &result, &output_parts, error_message)) {
        return {};
    }

    result.output_text = output_parts.join(QStringLiteral("\n"));
    if (result.output_text.isEmpty()) {
        result.output_text = root->value(QStringLiteral("output_text")).toString();
    }

    // A non-success status (e.g. "incomplete" from max_output_tokens) can carry a
    // truncated tool call with invalid JSON arguments; treating it as complete would let
    // a partial/dangerous call (e.g. a half-formed delete path) reach dispatch. Fail
    // closed and drop any partial output/calls, regardless of whether the caller asked
    // for an error string, so a nullptr error_message can never turn a terminal-error
    // response into a usable partial result.
    if (reportTerminalResponseError(*root, error_message)) {
        return {};
    }

    if (result.output_text.trimmed().isEmpty() && result.function_calls.isEmpty() &&
        (error_message != nullptr)) {
        *error_message = QStringLiteral("OpenAI response had no output text");
    }
    return result;
}

namespace {

// Report a models-list failure through the optional out-parameter and fail closed.
[[nodiscard]] std::optional<QJsonArray> modelsListError(QString* error_message,
                                                        const QString& text) {
    if (error_message != nullptr) {
        *error_message = text;
    }
    return std::nullopt;
}

// Validate a models-list body and return its "data" array, or std::nullopt with a
// non-empty error describing why the enumeration cannot be trusted: an oversized body,
// malformed JSON, an API error envelope, or a missing/wrong-typed "data".
[[nodiscard]] std::optional<QJsonArray> modelsListDataArray(const QByteArray& data,
                                                            QString* error_message) {
    if (data.size() > kMaxResponseBodyBytes) {
        return modelsListError(error_message,
                               QStringLiteral("OpenAI model list body exceeds the size limit"));
    }

    QJsonParseError parse_error;
    const auto doc = QJsonDocument::fromJson(data, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        return modelsListError(error_message,
                               firstNonEmptyError(parse_error.errorString(),
                                                  QStringLiteral("Invalid model list JSON")));
    }

    const QString api_error = ResponsesWire::extractApiError(data);
    if (!api_error.isEmpty()) {
        return modelsListError(error_message, api_error);
    }

    // Fail closed on a malformed envelope: a missing or wrong-typed "data" must not be
    // silently reported as a successful (empty) model enumeration.
    const QJsonValue data_value = doc.object().value(QStringLiteral("data"));
    if (!data_value.isArray()) {
        return modelsListError(error_message,
                               QStringLiteral("OpenAI model list is missing a data array"));
    }
    return data_value.toArray();
}

}  // namespace

QStringList ResponsesWire::parseModelsList(const QByteArray& data, QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }

    const auto data_array = modelsListDataArray(data, error_message);
    if (!data_array.has_value()) {
        return {};
    }

    QStringList models;
    for (const auto& value : *data_array) {
        const QString id = value.toObject().value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) {
            models.append(id);
        }
    }
    models.removeDuplicates();
    std::ranges::sort(models, [](const QString& left, const QString& right) {
        return left.localeAwareCompare(right) < 0;
    });
    return models;
}

namespace {

// Format the error message carried by a non-empty OpenAI error object.
[[nodiscard]] QString describeApiErrorObject(const QJsonObject& error) {
    QString plan = chatGptPlanErrorText(error.value(QStringLiteral("code")).toString());
    if (!plan.isEmpty()) {
        return plan;
    }
    QString message = error.value(QStringLiteral("message")).toString();
    const QString type = error.value(QStringLiteral("type")).toString();
    if (!message.isEmpty() && !type.isEmpty()) {
        return QStringLiteral("%1: %2").arg(type, message);
    }
    if (!message.isEmpty()) {
        return message;
    }
    // An error object carrying a type/code but no human-readable message must still fail
    // closed, not be read as a successful response with no error.
    const QString code = error.value(QStringLiteral("code")).toString();
    if (!type.isEmpty() || !code.isEmpty()) {
        return QStringLiteral("OpenAI API error: %1").arg(type.isEmpty() ? code : type);
    }
    return QStringLiteral("OpenAI API returned an error");
}

}  // namespace

QString chatGptPlanErrorText(const QString& code) {
    if (code == QLatin1StringView("subscription_sharing_usage_limit_exceeded")) {
        return QStringLiteral(
            "Your ChatGPT plan's usage limit for apps like S.A.K. is reached. Try again after it "
            "resets (ChatGPT settings, Usage), or use an API key.");
    }
    if (code == QLatin1StringView("subscription_sharing_usage_unavailable") ||
        code == QLatin1StringView("subscription_sharing_user_unavailable")) {
        return QStringLiteral("ChatGPT plan usage is unavailable right now; try again later.");
    }
    if (code == QLatin1StringView("subscription_sharing_user_not_eligible")) {
        return QStringLiteral(
            "This ChatGPT account cannot use its plan in other apps; use an API key instead.");
    }
    if (code == QLatin1StringView("subscription_sharing_invalid_user")) {
        return QStringLiteral(
            "ChatGPT did not accept this account for plan usage "
            "(subscription_sharing_invalid_user).");
    }
    return {};
}

QString ResponsesWire::extractApiError(const QByteArray& data) {
    if (data.size() > kMaxResponseBodyBytes) {
        return {};
    }
    QJsonParseError parse_error;
    const auto doc = QJsonDocument::fromJson(data, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        return {};
    }

    const QJsonValue error_value = doc.object().value(QStringLiteral("error"));
    // Absent or explicit null: no error. Anything else present is an error signal that
    // must fail closed rather than be read as success, even when malformed.
    if (error_value.isUndefined() || error_value.isNull()) {
        return {};
    }
    // xAI sends the message itself as the error ({"code": "not-found", "error": "..."}).
    if (error_value.isString() && !error_value.toString().trimmed().isEmpty()) {
        return error_value.toString();
    }
    if (!error_value.isObject()) {
        return QStringLiteral("OpenAI API returned an error");
    }

    const QJsonObject error = error_value.toObject();
    if (error.isEmpty()) {
        return {};
    }
    return describeApiErrorObject(error);
}

QString ResponsesWire::requestError(const OpenAIResponseRequest& request) {
    const QString untrusted_error = untrustedInputMessageError(request);
    return untrusted_error.isEmpty() ? historyError(request) : untrusted_error;
}

namespace {

/// The request body as an object; empty when the request cannot be encoded.
QJsonObject payloadObject(const OpenAIResponseRequest& request, const QString& model, bool stream) {
    if (!untrustedInputMessageError(request).isEmpty()) {
        return {};
    }
    if (!historyError(request).isEmpty()) {
        return {};
    }
    QJsonObject root;
    root.insert(QStringLiteral("model"), model.trimmed());
    root.insert(QStringLiteral("instructions"), request.instructions);
    root.insert(QStringLiteral("input"), responseInputValue(request));
    appendResponseOptionalFields(&root, request);
    appendResponseTools(&root, request);
    if (stream) {
        root.insert(QStringLiteral("stream"), true);
    }
    return root;
}

}  // namespace

QByteArray ResponsesWire::buildPayload(const OpenAIResponseRequest& request,
                                       const QString& model,
                                       bool stream) {
    const QJsonObject root = payloadObject(request, model, stream);
    if (root.isEmpty()) {
        return {};
    }
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QString ResponsesWire::promptCacheDigestKey(const OpenAIResponseRequest& request,
                                            const QString& model) {
    // The prefix every request of a chat starts with, and nothing the request does not say
    // (prior research's prompt-cache key: [model, instructions, tools], sha256, 32 hex characters).
    const QJsonArray prefix{model.trimmed(), request.instructions, enabledToolDefinitions(request)};
    const QByteArray digest =
        QCryptographicHash::hash(QJsonDocument(prefix).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex()
            .left(kPromptCacheDigestChars);
    return QString::fromLatin1(kPromptCacheKeyPrefix) + QString::fromLatin1(digest);
}

namespace {

constexpr auto kWirePathField = "wire_path";
constexpr auto kPromptCacheKeyDigest = "prefix-digest";
constexpr auto kDoneSentinel = "[DONE]";

/// The vendor-row checks that come before any byte is built.
QString vendorRefusal(const OpenAIResponseRequest& request,
                      const ModelVendorPreset& vendor,
                      const QString& model) {
    if (vendor.family != ModelWireFamily::Responses) {
        return QStringLiteral("Vendor %1 does not use the Responses wire").arg(vendor.id);
    }
    const QString path = vendor.row.value(QLatin1StringView(kWirePathField)).toString();
    if (!path.startsWith(QLatin1Char('/'))) {
        return QStringLiteral("Vendor %1 names no Responses path").arg(vendor.id);
    }
    // A vendor that keeps no conversation (Meta, the ChatGPT plan) refuses previous_response_id;
    // sending one anyway would fail at the vendor after the request was already paid for.
    if (!vendor.server_side_state && !request.previous_response_id.trimmed().isEmpty()) {
        return QStringLiteral(
                   "Vendor %1 keeps no conversation, so a previous response cannot "
                   "be continued")
            .arg(vendor.id);
    }
    if (model.trimmed().isEmpty()) {
        return QStringLiteral("The model is empty");
    }
    return {};
}

/// The text an `error` stream event carries, at its top level or in a nested error object.
QString streamErrorText(const QJsonObject& event) {
    const QJsonObject nested = event.value(QStringLiteral("error")).toObject();
    QString message = event.value(QStringLiteral("message")).toString();
    QString code = event.value(QStringLiteral("code")).toString();
    if (message.isEmpty()) {
        message = nested.value(QStringLiteral("message")).toString();
    }
    if (code.isEmpty()) {
        code = nested.value(QStringLiteral("code")).toString();
    }
    QString plan = chatGptPlanErrorText(code);
    if (!plan.isEmpty()) {
        return plan;
    }
    if (message.isEmpty() && code.isEmpty()) {
        return QStringLiteral("The model's stream reported an error");
    }
    if (code.isEmpty() || message.isEmpty()) {
        return QStringLiteral("The model's stream reported an error: %1")
            .arg(message.isEmpty() ? code : message);
    }
    return QStringLiteral("The model's stream reported an error: %1: %2").arg(code, message);
}

[[nodiscard]] bool isTerminalEvent(const QString& type) {
    return type == QLatin1String("response.completed") ||
           type == QLatin1String("response.incomplete") || type == QLatin1String("response.failed");
}

class ResponsesStreamAssembler final : public IModelStreamAssembler {
public:
    std::expected<void, QString> feed(const SseEvent& event, QStringList* text_deltas) override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        const QByteArray data = event.data.trimmed();
        if (data.isEmpty() || data == kDoneSentinel) {
            return {};
        }
        if (m_result.has_value()) {
            return fail(QStringLiteral("The model's stream continued after its final event"));
        }
        QJsonParseError parse_error{};
        const QJsonDocument doc = QJsonDocument::fromJson(data, &parse_error);
        if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
            return fail(QStringLiteral("The model's stream sent an event that is not JSON"));
        }
        const QJsonObject object = doc.object();
        const QJsonValue type = object.value(QStringLiteral("type"));
        if (!type.isString()) {
            return fail(QStringLiteral("The model's stream sent an event with no type"));
        }
        return apply(type.toString(), object, text_deltas);
    }

    [[nodiscard]] bool isComplete() const noexcept override { return m_result.has_value(); }

    std::expected<OpenAIResponseResult, QString> finish() override {
        if (!m_error.isEmpty()) {
            return std::unexpected(m_error);
        }
        if (!m_result.has_value()) {
            return fail(QStringLiteral("The model's stream ended before the response completed"));
        }
        return *m_result;
    }

private:
    std::expected<void, QString> apply(const QString& type,
                                       const QJsonObject& object,
                                       QStringList* text_deltas) {
        if (type == QLatin1String("response.output_text.delta")) {
            const QJsonValue delta = object.value(QStringLiteral("delta"));
            if (!delta.isString()) {
                return fail(QStringLiteral("The model's stream sent a text delta with no text"));
            }
            text_deltas->append(delta.toString());
            return {};
        }
        if (type == QLatin1String("error")) {
            return fail(streamErrorText(object));
        }
        if (isTerminalEvent(type)) {
            return complete(type, object);
        }
        return {};  // other events (items, argument deltas, reasoning) are in the terminal object
    }

    /// The terminal event: its full response object, through the whole-body parser's rules.
    std::expected<void, QString> complete(const QString& type, const QJsonObject& object) {
        const QJsonValue response = object.value(QStringLiteral("response"));
        if (!response.isObject()) {
            return fail(QStringLiteral("The model's final event carried no response"));
        }
        if (acceptsOutputLimited() && isOutputLimited(type, response.toObject())) {
            return completeOutputLimited(response.toObject());
        }
        QString error;
        OpenAIResponseResult result = ResponsesWire::parseResponseObject(
            QJsonDocument(response.toObject()).toJson(QJsonDocument::Compact), &error);
        if (!error.isEmpty()) {
            return fail(error);
        }
        // A failed or incomplete event fails closed even if its object claims to be complete.
        if (type != QLatin1String("response.completed")) {
            return fail(QStringLiteral("OpenAI response is not complete (event: %1)").arg(type));
        }
        m_result = std::move(result);
        return {};
    }

    /// A response.incomplete whose reason is the output limit (max_output_tokens).
    [[nodiscard]] static bool isOutputLimited(const QString& type, const QJsonObject& response) {
        return type == QLatin1String("response.incomplete") &&
               response.value(QStringLiteral("incomplete_details"))
                       .toObject()
                       .value(QStringLiteral("reason"))
                       .toString() == QLatin1String("max_output_tokens");
    }

    /// The reply cut short at its output limit, opted in: only its message items go through the
    /// whole-body parser (a function call cut short may be half-formed, so every call item is
    /// dropped, never parsed), and the result says output_limited.
    std::expected<void, QString> completeOutputLimited(const QJsonObject& response) {
        QJsonObject partial = response;
        QJsonArray messages;
        const QJsonArray output = response.value(QStringLiteral("output")).toArray();
        for (const auto& item : output) {
            if (item.toObject().value(QStringLiteral("type")).toString() ==
                QLatin1String("message")) {
                messages.append(item);
            }
        }
        partial.insert(QStringLiteral("output"), messages);
        partial.insert(QStringLiteral("status"), QStringLiteral("completed"));
        partial.remove(QStringLiteral("output_text"));
        QString error;
        OpenAIResponseResult result = ResponsesWire::parseResponseObject(
            QJsonDocument(partial).toJson(QJsonDocument::Compact), nullptr);
        if (result.id.isEmpty()) {
            error = QStringLiteral(
                "The model's reply cut short at its output limit could not be "
                "read");
            return fail(error);
        }
        result.function_calls.clear();
        result.output_limited = true;
        m_result = std::move(result);
        return {};
    }

    std::unexpected<QString> fail(const QString& reason) {
        m_error = reason;
        m_result.reset();
        return std::unexpected(reason);
    }

    std::optional<OpenAIResponseResult> m_result;
    QString m_error;
};

}  // namespace

std::expected<ModelWireHttpRequest, QString> ResponsesWire::encode(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const QString& model,
    const ModelWireOptions& options) const {
    const QString refusal = vendorRefusal(request, vendor, model);
    if (!refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    const QString invalid = requestError(request);
    if (!invalid.isEmpty()) {
        return std::unexpected(invalid);
    }
    OpenAIResponseRequest sent = request;
    if (vendor.quirks.prompt_cache_key == QLatin1String(kPromptCacheKeyDigest)) {
        sent.prompt_cache_key = promptCacheDigestKey(request, model);
    }
    if (vendor.quirks.chatgpt_plan) {
        // The ChatGPT plan takes no output cap (SIWC preview limitations: omit max_output_tokens).
        sent.max_output_tokens = 0;
        if (!options.stream) {
            return std::unexpected(
                QStringLiteral("The ChatGPT plan answers only streamed requests"));
        }
    }
    QJsonObject root = payloadObject(sent, model, options.stream);
    if (vendor.quirks.sends_store_false) {
        root.insert(QStringLiteral("store"), false);
    }
    ModelWireHttpRequest http;
    http.method = QByteArrayLiteral("POST");
    http.path = vendor.row.value(QLatin1StringView(kWirePathField)).toString();
    http.body = QJsonDocument(root).toJson(QJsonDocument::Compact);
    http.headers = {
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
        {
            QByteArrayLiteral("Accept"),
            options.stream ? QByteArrayLiteral("text/event-stream")
                           : QByteArrayLiteral("application/json"),
        },
    };
    return http;
}

std::expected<OpenAIResponseResult, QString> ResponsesWire::decode(const QByteArray& body) const {
    QString error;
    OpenAIResponseResult result = parseResponseObject(body, &error);
    if (!error.isEmpty()) {
        return std::unexpected(error);
    }
    return result;
}

std::unique_ptr<IModelStreamAssembler> ResponsesWire::streamAssembler() const {
    return std::make_unique<ResponsesStreamAssembler>();
}

namespace {

/// The ChatGPT plan's model list (SIWC models and inference): a "models" array whose entries
/// name a slug and a visibility; only those listed for display ("list") are offered. Empty when
/// the body is not that shape (an API list keeps its "data" array).
[[nodiscard]] std::optional<QStringList> planModelsList(const QByteArray& body) {
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    if (root.contains(QStringLiteral("data")) || !root.value(QStringLiteral("models")).isArray()) {
        return std::nullopt;
    }
    QStringList models;
    for (const auto& value : root.value(QStringLiteral("models")).toArray()) {
        const QJsonObject entry = value.toObject();
        const QString slug = entry.value(QStringLiteral("slug")).toString();
        if (!slug.isEmpty() &&
            entry.value(QStringLiteral("visibility")).toString() == QLatin1StringView("list")) {
            models.append(slug);
        }
    }
    models.removeDuplicates();
    models.sort();
    return models;
}

}  // namespace

std::expected<QStringList, QString> ResponsesWire::decodeModelsList(const QByteArray& body) const {
    if (const auto plan = planModelsList(body)) {
        return *plan;
    }
    QString error;
    QStringList models = parseModelsList(body, &error);
    if (!error.isEmpty()) {
        return std::unexpected(error);
    }
    return models;
}

QString ResponsesWire::decodeApiError(const QByteArray& body) const {
    return extractApiError(body);
}

}  // namespace sak::ai
