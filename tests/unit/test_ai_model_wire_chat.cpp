// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_chat.cpp
/// @brief The Chat Completions wire: request bytes per vendor, recorded streams, fail-closed rules.
///
/// Contract tests only, no live call. The fixtures under tests/fixtures/ai_vendors/{openrouter,
/// mistral,deepseek,groq,lmstudio,llamacpp} are prior research's recorded, redacted captures
/// (2026-10-04/05), and for OpenRouter S.A.K.'s own live captures (live-*, run 20261119-154734,
/// openai/gpt-5-nano through ModelClient) where they replaced those; each is replayed as the
/// bytes the server sent, a few at a time, through the SSE decoder and the wire. Each fail-closed
/// rule is checked by changing one thing in a real capture. ModelClient runs end to end against a
/// loopback server answering with a capture's own events.

#include "sak/ai/ai_model_call_id.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_chat.h"
#include "sak/ai/ai_model_wire_responses.h"

#include "../support/ai_vendor_fixture.h"
#include "../support/loopback_http_server.h"
#include "../support/loopback_model_vendor.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTest>

#include <cctype>
#include <functional>
#include <string>

using sak::ai::ChatWire;
using sak::ai::ModelVendorPreset;
using sak::ai::OpenAIHistoryItem;
using sak::ai::OpenAIResponseRequest;

namespace {

const ModelVendorPreset* builtinVendor(const QString& id) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(id) : nullptr;
}

OpenAIResponseRequest simpleRequest(const QString& vendor, const QString& model) {
    OpenAIResponseRequest request;
    request.vendor_id = vendor;
    request.model = model;
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("What time is it?");
    return request;
}

std::expected<sak::ai::ModelWireHttpRequest, QString> encodeFor(
    const QString& vendor_id, const OpenAIResponseRequest& request) {
    const auto* vendor = builtinVendor(vendor_id);
    if (vendor == nullptr) {
        return std::unexpected(QStringLiteral("TEST: no vendor ") + vendor_id);
    }
    return ChatWire().encode(request, *vendor, request.model, {.stream = true});
}

QJsonObject bodyOf(const QString& vendor_id, const OpenAIResponseRequest& request) {
    const auto http = encodeFor(vendor_id, request);
    return http ? QJsonDocument::fromJson(http->body).object() : QJsonObject();
}

/// @p step's events with @p change applied to every event's data object.
QJsonArray changedEvents(const QString& vendor,
                         const QString& step,
                         const std::function<void(QJsonObject*)>& change) {
    QJsonArray events = sak::test::captureEvents(sak::test::vendorCapture(vendor, step));
    for (qsizetype index = 0; index < events.size(); ++index) {
        QJsonObject event = events.at(index).toObject();
        if (!event.value(QStringLiteral("data")).isObject()) {
            continue;
        }
        QJsonObject data = event.value(QStringLiteral("data")).toObject();
        change(&data);
        event.insert(QStringLiteral("data"), data);
        events.replace(index, event);
    }
    return events;
}

/// Applies @p change to every streamed tool-call fragment of @p data.
void changeCallFragments(QJsonObject* data, const std::function<void(QJsonObject*)>& change) {
    QJsonArray choices = data->value(QStringLiteral("choices")).toArray();
    for (qsizetype c = 0; c < choices.size(); ++c) {
        QJsonObject choice = choices.at(c).toObject();
        QJsonObject delta = choice.value(QStringLiteral("delta")).toObject();
        QJsonArray calls = delta.value(QStringLiteral("tool_calls")).toArray();
        for (qsizetype k = 0; k < calls.size(); ++k) {
            QJsonObject call = calls.at(k).toObject();
            change(&call);
            calls.replace(k, call);
        }
        if (!calls.isEmpty()) {
            delta.insert(QStringLiteral("tool_calls"), calls);
            choice.insert(QStringLiteral("delta"), delta);
            choices.replace(c, choice);
        }
    }
    data->insert(QStringLiteral("choices"), choices);
}

void setFinish(QJsonObject* data, const QJsonValue& finish) {
    QJsonArray choices = data->value(QStringLiteral("choices")).toArray();
    for (qsizetype c = 0; c < choices.size(); ++c) {
        QJsonObject choice = choices.at(c).toObject();
        if (choice.value(QStringLiteral("finish_reason")).isString()) {
            choice.insert(QStringLiteral("finish_reason"), finish);
            choices.replace(c, choice);
        }
    }
    data->insert(QStringLiteral("choices"), choices);
}

/// @p events with every stated finish_reason replaced by @p finish.
QJsonArray withFinish(QJsonArray events, const QString& finish) {
    for (qsizetype index = 0; index < events.size(); ++index) {
        QJsonObject event = events.at(index).toObject();
        if (event.value(QStringLiteral("data")).isObject()) {
            QJsonObject data = event.value(QStringLiteral("data")).toObject();
            setFinish(&data, finish);
            event.insert(QStringLiteral("data"), data);
            events.replace(index, event);
        }
    }
    return events;
}

sak::test::WireReplay replayEvents(const QJsonArray& events) {
    return sak::test::replayStream(ChatWire(), sak::test::captureStreamBytes(events));
}

QString errorOf(const sak::test::WireReplay& replay) {
    return replay.result ? QString() : replay.result.error();
}

QString captureError(const QString& vendor, const QString& step) {
    return ChatWire().decodeApiError(
        sak::test::captureBody(sak::test::vendorCapture(vendor, step)));
}

std::expected<sak::ai::ModelVendorRegistry, QString> catalogueAt(const QString& vendor_id,
                                                                 const QString& origin) {
    return sak::test::catalogueWithVendorAt(vendor_id, origin);
}

/// One streamed tool-call fragment: its index and id when given, its name and arguments.
QJsonObject callFragment(const QJsonValue& index,
                         const QString& id,
                         const QString& name,
                         const QString& arguments) {
    QJsonObject fragment{
        {QStringLiteral("function"),
         QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("arguments"), arguments}}}};
    if (!index.isUndefined()) {
        fragment.insert(QStringLiteral("index"), index);
    }
    if (!id.isEmpty()) {
        fragment.insert(QStringLiteral("id"), id);
    }
    return fragment;
}

/// A chat stream that sends each of @p fragments in its own chunk, then finishes with tool_calls.
QJsonArray callStream(const QJsonArray& fragments) {
    const auto chunk = [](const QJsonObject& delta, const QJsonValue& finish) {
        QJsonObject choice{{QStringLiteral("index"), 0}, {QStringLiteral("delta"), delta}};
        if (!finish.isUndefined()) {
            choice.insert(QStringLiteral("finish_reason"), finish);
        }
        return QJsonObject{{QStringLiteral("data"),
                            QJsonObject{{QStringLiteral("id"), QStringLiteral("chunked")},
                                        {QStringLiteral("choices"), QJsonArray{choice}}}}};
    };
    QJsonArray events;
    for (const QJsonValue& fragment : fragments) {
        events.append(chunk(QJsonObject{{QStringLiteral("tool_calls"), QJsonArray{fragment}}},
                            QJsonValue(QJsonValue::Undefined)));
    }
    events.append(chunk(QJsonObject(), QStringLiteral("tool_calls")));
    events.append(QJsonObject{{QStringLiteral("data"), QStringLiteral("[DONE]")}});
    return events;
}

/// @p events decoded in one piece (a long stream fed a few bytes at a time is needlessly slow).
sak::test::WireReplay replayWhole(const QJsonArray& events) {
    sak::ai::SseDecoder decoder;
    QVector<sak::ai::SseEvent> decoded;
    sak::test::WireReplay out;
    if (!decoder.feed(sak::test::captureStreamBytes(events), &decoded) ||
        !decoder.finish(&decoded)) {
        out.result = std::unexpected(QStringLiteral("TEST: decoder refused"));
        return out;
    }
    auto assembler = ChatWire().streamAssembler();
    for (const sak::ai::SseEvent& event : decoded) {
        if (auto fed = assembler->feed(event, &out.deltas); !fed) {
            out.result = std::unexpected(fed.error());
            return out;
        }
    }
    out.result = assembler->finish();
    return out;
}

std::string lower(std::string text) {
    for (char& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

}  // namespace

namespace {

/// A session tool's definition, in the local tools' form (as H5's ask_user is written).
QJsonObject fakeSessionTool() {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("name"), QStringLiteral("ask_user")},
        {QStringLiteral("description"), QStringLiteral("Ask the technician one question.")},
        {QStringLiteral("parameters"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                     {QStringLiteral("properties"), QJsonObject{}}}},
    };
}

}  // namespace

class AiModelWireChatTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sessionToolsAreOfferedWithoutLocalTools();
    void outputLimitedReplyIsPartialTextOnlyWhenOptedIn();
    void openRouterRequestIsTheGoldenBytesAndHeaders();
    void historyReplaysAsAssistantCallsAndToolResults();
    void mistralIdsAreNineAlphanumericsAndResultsNameTheirFunction();
    void toolsGoInTheChatFormWithTheVendorsChoiceAndParallelFlag();
    void reasoningIsSentOnlyForAModelWhoseEffortsAreKnown();
    void outputCapUsesTheVendorsParameter();
    void wireRefusesWhatNoChatVendorTakes();
    void recordedToolCallsDecodeForEveryVendor();
    void recordedAnswersDecodeWithTheirUsageAndCache();
    void recordedErrorsAreReadAsTheirMessages();
    void responseCutOffAtItsLimitIsRefused();
    void callMissingItsIdOrNamePoisonsTheBatch();
    void malformedArgumentsAreRefused();
    void unfinishedOrUnknownFinishIsRefused();
    void streamErrorsAndBrokenChunksAreRefused();
    void wholeBodyAnswerDecodesUnderTheSameRules();
    void modelClientRunsAChatToolTurnAgainstALocalServer();
    void openRouterModelListIsAskedWithTheKey();
    void aResponseHoldsAtMostSixtyFourCalls();
    void aCallsArgumentsHoldAtMostOneMebiCharacters();
    void aFragmentNamingNoCallContinuesOnlyTheOneOpenCall();
};

void AiModelWireChatTests::openRouterRequestIsTheGoldenBytesAndHeaders() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("openrouter"),
                                                  QStringLiteral("openai/gpt-oss-20b"));
    request.reasoning_effort = QStringLiteral("low");
    request.prompt_cache_key = QStringLiteral("sak-session");  // a Responses field; never sent
    request.safety_identifier = QStringLiteral("hash");
    request.truncation = QStringLiteral("disabled");
    const auto http = encodeFor(QStringLiteral("openrouter"), request);
    QVERIFY2(http, qPrintable(http ? QString() : http.error()));
    QCOMPARE(http->method, QByteArrayLiteral("POST"));
    QCOMPARE(http->path, QStringLiteral("/api/v1/chat/completions"));
    QCOMPARE(http->body,
             QByteArrayLiteral(
                 R"({"messages":[{"content":"Be brief.","role":"system"},)"
                 R"({"content":"What time is it?","role":"user"}],"model":"openai/gpt-oss-20b",)"
                 R"("provider":{"zdr":true},"reasoning":{"effort":"low"},"stream":true,)"
                 R"("stream_options":{"include_usage":true}})"));
    const QList<std::pair<QByteArray, QByteArray>> headers{
        {"Content-Type", "application/json"},
        {"Accept", "text/event-stream"},
        {"HTTP-Referer", "https://github.com/RandyNorthrup/S.A.K.-Utility"},
        {"X-OpenRouter-Title", "S.A.K. Utility"},
    };
    QVERIFY(http->headers == headers);
}

namespace {

// A user's question, reasoning, an answer that calls get_time, its result and the final reply.
QVector<OpenAIHistoryItem> timeLookupHistory() {
    return {
        {.type = OpenAIHistoryItem::Type::UserMessage,
         .text = QStringLiteral("Time?"),
         .call_id = {},
         .name = {},
         .arguments_json = {},
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::Reasoning,
         .text = {},
         .call_id = {},
         .name = {},
         .arguments_json = {},
         .output = {},
         .opaque = QJsonObject{{QStringLiteral("type"), QStringLiteral("reasoning")}}},
        {.type = OpenAIHistoryItem::Type::AssistantMessage,
         .text = QStringLiteral("Checking."),
         .call_id = {},
         .name = {},
         .arguments_json = {},
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::FunctionCall,
         .text = {},
         .call_id = QStringLiteral("call_1"),
         .name = QStringLiteral("get_time"),
         .arguments_json = QStringLiteral("{}"),
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::FunctionOutput,
         .text = {},
         .call_id = QStringLiteral("call_1"),
         .name = {},
         .arguments_json = {},
         .output = QStringLiteral("12:00"),
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::AssistantMessage,
         .text = QStringLiteral("Noon."),
         .call_id = {},
         .name = {},
         .arguments_json = {},
         .output = {},
         .opaque = {}},
    };
}

}  // namespace

void AiModelWireChatTests::historyReplaysAsAssistantCallsAndToolResults() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("groq"),
                                                  QStringLiteral("llama-3.3-70b-versatile"));
    request.input = QStringLiteral("And then?");
    request.history = timeLookupHistory();
    request.untrusted_input_messages = {
        {.role = sak::ai::OpenAIInputMessageRole::User, .text = QStringLiteral("Context X")}};
    const QJsonArray messages =
        bodyOf(QStringLiteral("groq"), request).value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 7);
    QCOMPARE(messages.at(0).toObject().value(QStringLiteral("role")).toString(),
             QStringLiteral("system"));
    const QJsonObject assistant = messages.at(2).toObject();
    QCOMPARE(assistant.value(QStringLiteral("content")).toString(), QStringLiteral("Checking."));
    const QJsonObject call =
        assistant.value(QStringLiteral("tool_calls")).toArray().at(0).toObject();
    QCOMPARE(call.value(QStringLiteral("id")).toString(), QStringLiteral("call_1"));
    QCOMPARE(
        call.value(QStringLiteral("function")).toObject().value(QStringLiteral("name")).toString(),
        QStringLiteral("get_time"));
    const QJsonObject tool = messages.at(3).toObject();
    QCOMPARE(tool.value(QStringLiteral("role")).toString(), QStringLiteral("tool"));
    QCOMPARE(tool.value(QStringLiteral("tool_call_id")).toString(), QStringLiteral("call_1"));
    QVERIFY(!tool.contains(QStringLiteral("name")));  // only Mistral's results name it
    QCOMPARE(messages.at(4).toObject().value(QStringLiteral("content")).toString(),
             QStringLiteral("Noon."));
    QCOMPARE(messages.at(5).toObject().value(QStringLiteral("content")).toString(),
             QStringLiteral("Context X"));
    QCOMPARE(messages.at(6).toObject().value(QStringLiteral("content")).toString(),
             QStringLiteral("And then?"));
}

void AiModelWireChatTests::mistralIdsAreNineAlphanumericsAndResultsNameTheirFunction() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("mistral"),
                                                  QStringLiteral("ministral-3b-latest"));
    request.input.clear();
    const QString long_id = QStringLiteral("call_00_eqtUO826icaqyAcFVKqu6449");
    request.history = {
        {.type = OpenAIHistoryItem::Type::UserMessage,
         .text = QStringLiteral("Time?"),
         .call_id = {},
         .name = {},
         .arguments_json = {},
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::FunctionCall,
         .text = {},
         .call_id = long_id,
         .name = QStringLiteral("get_time"),
         .arguments_json = QStringLiteral("{}"),
         .output = {},
         .opaque = {}},
    };
    request.function_outputs = {{.call_id = long_id, .output = QStringLiteral("12:00")}};
    const QJsonArray messages =
        bodyOf(QStringLiteral("mistral"), request).value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 4);
    const QJsonObject assistant = messages.at(2).toObject();
    QVERIFY(assistant.value(QStringLiteral("content")).isNull());
    const QString sent_id = assistant.value(QStringLiteral("tool_calls"))
                                .toArray()
                                .at(0)
                                .toObject()
                                .value(QStringLiteral("id"))
                                .toString();
    QVERIFY(QRegularExpression(QStringLiteral("^[A-Za-z0-9]{9}$")).match(sent_id).hasMatch());
    QCOMPARE(sent_id, sak::ai::nativeCallId(long_id, sak::ai::ModelCallIdFormat::Mistral));
    const QJsonObject tool = messages.at(3).toObject();
    QCOMPARE(tool.value(QStringLiteral("tool_call_id")).toString(), sent_id);
    QCOMPARE(tool.value(QStringLiteral("name")).toString(), QStringLiteral("get_time"));
    // Mistral's own id is already in its form and goes back unchanged.
    QCOMPARE(sak::ai::nativeCallId(QStringLiteral("TFgpitTpa"),
                                   sak::ai::ModelCallIdFormat::Mistral),
             QStringLiteral("TFgpitTpa"));
}

void AiModelWireChatTests::toolsGoInTheChatFormWithTheVendorsChoiceAndParallelFlag() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("groq"),
                                                  QStringLiteral("llama-3.3-70b-versatile"));
    request.enable_local_tools = true;
    const QJsonObject groq = bodyOf(QStringLiteral("groq"), request);
    const QJsonArray tools = groq.value(QStringLiteral("tools")).toArray();
    QVERIFY(!tools.isEmpty());
    for (const QJsonValue& value : tools) {
        const QJsonObject tool = value.toObject();
        QCOMPARE(tool.value(QStringLiteral("type")).toString(), QStringLiteral("function"));
        const QJsonObject function = tool.value(QStringLiteral("function")).toObject();
        QVERIFY(!function.value(QStringLiteral("name")).toString().isEmpty());
        QVERIFY(function.value(QStringLiteral("parameters")).isObject());
        QVERIFY(!function.contains(QStringLiteral("strict")));  // no chat vendor here takes it
        QVERIFY(!tool.contains(QStringLiteral("name")));
    }
    QCOMPARE(groq.value(QStringLiteral("tool_choice")).toString(), QStringLiteral("auto"));
    QVERIFY(groq.value(QStringLiteral("parallel_tool_calls")) == QJsonValue(false));

    request.vendor_id = QStringLiteral("ollama-openai");
    const QJsonObject ollama = bodyOf(QStringLiteral("ollama-openai"), request);
    QVERIFY(ollama.contains(QStringLiteral("tools")));
    QVERIFY(!ollama.contains(QStringLiteral("tool_choice")));
    QVERIFY(!ollama.contains(QStringLiteral("parallel_tool_calls")));
    const QJsonObject lmstudio = bodyOf(QStringLiteral("lmstudio"), request);
    QCOMPARE(lmstudio.value(QStringLiteral("tool_choice")).toString(), QStringLiteral("auto"));
    QVERIFY(!lmstudio.contains(QStringLiteral("parallel_tool_calls")));

    request.enable_local_tools = false;  // an empty tool list is never sent
    const QJsonObject plain = bodyOf(QStringLiteral("groq"), request);
    QVERIFY(!plain.contains(QStringLiteral("tools")));
    QVERIFY(!plain.contains(QStringLiteral("tool_choice")));
    QVERIFY(!plain.contains(QStringLiteral("parallel_tool_calls")));
}

void AiModelWireChatTests::reasoningIsSentOnlyForAModelWhoseEffortsAreKnown() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("groq"),
                                                  QStringLiteral("openai/gpt-oss-20b"));
    request.reasoning_effort = QStringLiteral("Low");
    QJsonObject body = bodyOf(QStringLiteral("groq"), request);
    QCOMPARE(body.value(QStringLiteral("reasoning_effort")).toString(), QStringLiteral("low"));
    QCOMPARE(body.value(QStringLiteral("reasoning_format")).toString(), QStringLiteral("parsed"));
    request.model = QStringLiteral("llama-3.3-70b-versatile");  // no effort levels known
    body = bodyOf(QStringLiteral("groq"), request);
    QVERIFY(!body.contains(QStringLiteral("reasoning_effort")));
    QVERIFY(!body.contains(QStringLiteral("reasoning_format")));

    request = simpleRequest(QStringLiteral("deepseek"), QStringLiteral("deepseek-flash"));
    request.reasoning_effort = QStringLiteral("none");
    body = bodyOf(QStringLiteral("deepseek"), request);
    QVERIFY(body.value(QStringLiteral("thinking")) ==
            QJsonValue(QJsonObject{{QStringLiteral("type"), QStringLiteral("disabled")}}));
    QVERIFY(!body.contains(QStringLiteral("reasoning_effort")));
    request.reasoning_effort = QStringLiteral("medium");  // the thinking-mode guide's vocabulary
    body = bodyOf(QStringLiteral("deepseek"), request);
    QCOMPARE(body.value(QStringLiteral("reasoning_effort")).toString(), QStringLiteral("medium"));
    QVERIFY(!body.contains(QStringLiteral("thinking")));

    request = simpleRequest(QStringLiteral("mistral"), QStringLiteral("magistral-medium-latest"));
    request.reasoning_effort = QStringLiteral("high");
    body = bodyOf(QStringLiteral("mistral"), request);
    QVERIFY(!body.contains(QStringLiteral("reasoning_effort")));
    QVERIFY(!body.contains(QStringLiteral("reasoning")));
}

void AiModelWireChatTests::outputCapUsesTheVendorsParameter() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("groq"),
                                                  QStringLiteral("openai/gpt-oss-20b"));
    QVERIFY(!bodyOf(QStringLiteral("groq"), request).contains(QStringLiteral("max_tokens")));
    request.max_output_tokens = 100;
    QCOMPARE(bodyOf(QStringLiteral("groq"), request)
                 .value(QStringLiteral("max_completion_tokens"))
                 .toInt(),
             100);
    QCOMPARE(
        bodyOf(QStringLiteral("lmstudio"), request).value(QStringLiteral("max_tokens")).toInt(),
        100);
    QVERIFY(!bodyOf(QStringLiteral("lmstudio"), request)
                 .contains(QStringLiteral("max_completion_tokens")));
    // The Responses wire takes the same field; with none set its bytes are unchanged.
    const QJsonObject responses =
        QJsonDocument::fromJson(sak::ai::ResponsesWire::buildPayload(request, request.model, false))
            .object();
    QCOMPARE(responses.value(QStringLiteral("max_output_tokens")).toInt(), 100);
    request.max_output_tokens = 0;
    QVERIFY(!QJsonDocument::fromJson(
                 sak::ai::ResponsesWire::buildPayload(request, request.model, false))
                 .object()
                 .contains(QStringLiteral("max_output_tokens")));
}

void AiModelWireChatTests::wireRefusesWhatNoChatVendorTakes() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("groq"),
                                                  QStringLiteral("openai/gpt-oss-20b"));
    request.previous_response_id = QStringLiteral("resp_1");
    QVERIFY(!encodeFor(QStringLiteral("groq"), request));
    request.previous_response_id.clear();
    request.enable_web_search = true;
    QVERIFY(!encodeFor(QStringLiteral("groq"), request));
    request.enable_web_search = false;
    request.attachments = {{.type = sak::ai::OpenAIInputAttachment::Type::File,
                            .label = QStringLiteral("report.pdf"),
                            .text = {},
                            .image_url = {},
                            .filename = QStringLiteral("report.pdf"),
                            .file_data = QStringLiteral("data:application/pdf;base64,AAAA")}};
    const auto file = encodeFor(QStringLiteral("groq"), request);
    QVERIFY(!file);
    QVERIFY(file.error().contains(QStringLiteral("report.pdf")));
    request.attachments = {{.type = sak::ai::OpenAIInputAttachment::Type::Image,
                            .label = {},
                            .text = {},
                            .image_url = QStringLiteral("data:image/png;base64,AAAA"),
                            .filename = {},
                            .file_data = {}}};
    const QJsonArray parts = bodyOf(QStringLiteral("groq"), request)
                                 .value(QStringLiteral("messages"))
                                 .toArray()
                                 .last()
                                 .toObject()
                                 .value(QStringLiteral("content"))
                                 .toArray();
    QCOMPARE(parts.size(), 2);
    QCOMPARE(parts.at(1).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("image_url"));
    request.attachments.clear();
    request.function_outputs = {
        {.call_id = QStringLiteral("call_x"), .output = QStringLiteral("1")}};
    QVERIFY(!encodeFor(QStringLiteral("groq"), request));  // a result with no call before it
    request.function_outputs.clear();
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr);
    QVERIFY(!ChatWire().encode(request, *openai, request.model, {.stream = true}));
}

void AiModelWireChatTests::recordedToolCallsDecodeForEveryVendor() {
    struct Expected {
        const char* vendor;
        const char* step;
        const char* call_id;
        const char* name;
        const char* arguments;
    };
    const Expected cases[] = {
        {"openrouter",
         "live-04-tool-call",
         "call_47hab3lh3AgGc8aF3EEScwnj",
         "sak_session_search",
         R"({"max_results": 1, "query": "saklive"})"},
        {"mistral", "02-tool-call-stream", "TFgpitTpa", "get_time", R"({"timezone": "UTC"})"},
        {"deepseek",
         "02-tool-call-stream",
         "call_00_eqtUO826icaqyAcFVKqu6449",
         "get_time",
         R"({"timezone": "UTC"})"},
        {"groq",
         "02-tool-call-stream",
         "fc_60dc2eba-1b33-4ba2-b34d-d16ab6a1b5b0",
         "get_time",
         R"({"timezone":"UTC"})"},
        {"lmstudio",
         "03-one-tool",
         "j7vENY1Ls7pIj1zKcxbZgpVPlMVFAEzM",
         "get_weather",
         R"({"city": "Paris"})"},
        {"llamacpp",
         "04-one-tool",
         "s81W6Y9SxpYulzwk8I4tD22w5bmxY8Eb",
         "get_weather",
         R"({"city": "Paris"})"},
    };
    for (const Expected& expected : cases) {
        const auto replay = sak::test::replayCapture(ChatWire(),
                                                     QString::fromLatin1(expected.vendor),
                                                     QString::fromLatin1(expected.step));
        QVERIFY2(replay.result,
                 qPrintable(QString::fromLatin1(expected.vendor) + QStringLiteral(": ") +
                            errorOf(replay)));
        QCOMPARE(replay.result->function_calls.size(), 1);
        const auto& call = replay.result->function_calls.at(0);
        QCOMPARE(call.call_id, QString::fromLatin1(expected.call_id));
        QCOMPARE(call.name, QString::fromLatin1(expected.name));
        QCOMPARE(call.arguments_json, QString::fromLatin1(expected.arguments));
    }
    for (const char* vendor : {"lmstudio", "llamacpp"}) {
        const auto parallel = sak::test::replayCapture(
            ChatWire(),
            QString::fromLatin1(vendor),
            QString::fromLatin1(QByteArrayView(vendor) == "lmstudio" ? "04-parallel-tools"
                                                                     : "05-parallel-tools"));
        QVERIFY2(parallel.result, qPrintable(errorOf(parallel)));
        QCOMPARE(parallel.result->function_calls.size(), 2);
        QCOMPARE(parallel.result->function_calls.at(1).name, QStringLiteral("get_time"));
        QCOMPARE(parallel.result->function_calls.at(1).arguments_json,
                 QStringLiteral(R"({"city": "London"})"));
    }
}

void AiModelWireChatTests::recordedAnswersDecodeWithTheirUsageAndCache() {
    const auto openrouter = sak::test::replayCapture(ChatWire(),
                                                     QStringLiteral("openrouter"),
                                                     QStringLiteral("live-05-tool-result"));
    QVERIFY2(openrouter.result, qPrintable(errorOf(openrouter)));
    QCOMPARE(openrouter.result->output_text, QStringLiteral("PEREGRINE"));
    QCOMPARE(openrouter.deltas.join(QString()), openrouter.result->output_text);
    QCOMPARE(openrouter.result->usage.input_tokens, qint64{2403});
    QCOMPARE(openrouter.result->usage.cached_input_tokens, qint64{2304});
    QCOMPARE(openrouter.result->usage.output_tokens, qint64{94});
    QCOMPARE(openrouter.result->usage.reasoning_tokens, qint64{64});
    QCOMPARE(openrouter.result->usage.total_tokens, qint64{2497});
    const auto marker = sak::test::replayCapture(ChatWire(),
                                                 QStringLiteral("openrouter"),
                                                 QStringLiteral("live-03-streamed-answer"));
    QVERIFY2(marker.result, qPrintable(errorOf(marker)));
    QCOMPARE(marker.result->output_text, QStringLiteral("SAKLIVE"));

    const auto cached = sak::test::replayCapture(ChatWire(),
                                                 QStringLiteral("openrouter"),
                                                 QStringLiteral("09-cache-call-2"));
    QVERIFY2(cached.result, qPrintable(errorOf(cached)));
    QCOMPARE(cached.result->usage.cached_input_tokens, qint64{1925});

    const auto deepseek = sak::test::replayCapture(ChatWire(),
                                                   QStringLiteral("deepseek"),
                                                   QStringLiteral("04-tool-result-stream"));
    QVERIFY2(deepseek.result, qPrintable(errorOf(deepseek)));
    QCOMPARE(deepseek.result->output_text,
             QStringLiteral("It's 12:00 PM UTC on October 4, 2026 (source: get_time tool)."));
    QCOMPARE(deepseek.result->usage.cached_input_tokens, qint64{1536});

    const auto mistral = sak::test::replayCapture(ChatWire(),
                                                  QStringLiteral("mistral"),
                                                  QStringLiteral("03-tool-result-stream"));
    QVERIFY2(mistral.result, qPrintable(errorOf(mistral)));
    QVERIFY(mistral.result->output_text.startsWith(QStringLiteral("Current time in UTC is")));
    QCOMPARE(mistral.result->usage.cached_input_tokens, qint64{1536});

    const auto groq = sak::test::replayCapture(ChatWire(),
                                               QStringLiteral("groq"),
                                               QStringLiteral("03-tool-result-stream"));
    QVERIFY2(groq.result, qPrintable(errorOf(groq)));
    QCOMPARE(groq.result->output_text, QStringLiteral("It is 12:00\u202fUTC today."));
    QCOMPARE(groq.result->usage.total_tokens, qint64{1594});

    const auto deepseek_call = sak::test::replayCapture(ChatWire(),
                                                        QStringLiteral("deepseek"),
                                                        QStringLiteral("02-tool-call-stream"));
    QVERIFY(deepseek_call.result);
    QCOMPARE(deepseek_call.result->usage.reasoning_tokens, qint64{23});
    const auto llamacpp = sak::test::replayCapture(ChatWire(),
                                                   QStringLiteral("llamacpp"),
                                                   QStringLiteral("05-parallel-tools"));
    QVERIFY(llamacpp.result);
    QCOMPARE(llamacpp.result->usage.cached_input_tokens, qint64{96});
}

void AiModelWireChatTests::recordedErrorsAreReadAsTheirMessages() {
    QCOMPARE(captureError(QStringLiteral("openrouter"), QStringLiteral("live-02-invalid-model")),
             QStringLiteral("sak-live-no-such-model is not a valid model ID"));
    QCOMPARE(captureError(QStringLiteral("mistral"), QStringLiteral("04-error-invalid-model")),
             QStringLiteral("invalid_model: Invalid model: no-such-model-m95"));
    QCOMPARE(captureError(QStringLiteral("groq"), QStringLiteral("04-error-invalid-model")),
             QStringLiteral(
                 "invalid_request_error: The model `no-such-model-m95` does not exist or "
                 "you do not have access to it."));
    QVERIFY(captureError(QStringLiteral("deepseek"), QStringLiteral("05-error-invalid-model"))
                .contains(QStringLiteral("you passed no-such-model-m95")));
    QCOMPARE(captureError(QStringLiteral("lmstudio"), QStringLiteral("11-toolchoice-object")),
             QStringLiteral("Invalid tool_choice type: 'object'. Supported string values: none, "
                            "auto, required"));
    QVERIFY(captureError(QStringLiteral("llamacpp"), QStringLiteral("15-overflow-long-prompt"))
                .startsWith(QStringLiteral("exceed_context_size_error: request (6009 tokens)")));
    QCOMPARE(ChatWire::extractApiError(QByteArrayLiteral(R"({"id":"x","choices":[]})")), QString());
}

// The local servers' plain replies were captured cut off at a 32/64-token cap (finish_reason
// "length"): a partial answer is refused, never shown as the answer.
void AiModelWireChatTests::responseCutOffAtItsLimitIsRefused() {
    for (const char* vendor : {"lmstudio", "llamacpp"}) {
        const auto replay = sak::test::replayCapture(
            ChatWire(),
            QString::fromLatin1(vendor),
            QString::fromLatin1(QByteArrayView(vendor) == "lmstudio" ? "02-plain-reply"
                                                                     : "03-plain-reply"));
        QCOMPARE(errorOf(replay),
                 QStringLiteral("The model's answer was cut off at its output limit"));
    }
}

void AiModelWireChatTests::callMissingItsIdOrNamePoisonsTheBatch() {
    const QString poisoned =
        QStringLiteral("The model's response contained a function call missing its id or name");
    const auto no_id = replayEvents(changedEvents(
        QStringLiteral("mistral"), QStringLiteral("02-tool-call-stream"), [](QJsonObject* data) {
            changeCallFragments(data,
                                [](QJsonObject* call) { call->remove(QStringLiteral("id")); });
        }));
    QCOMPARE(errorOf(no_id), poisoned);
    const auto no_name = replayEvents(changedEvents(
        QStringLiteral("groq"), QStringLiteral("02-tool-call-stream"), [](QJsonObject* data) {
            changeCallFragments(data, [](QJsonObject* call) {
                QJsonObject function = call->value(QStringLiteral("function")).toObject();
                function.remove(QStringLiteral("name"));
                call->insert(QStringLiteral("function"), function);
            });
        }));
    QCOMPARE(errorOf(no_name), poisoned);
    // Two calls, the second broken: neither is handed on.
    const auto one_broken = replayEvents(changedEvents(
        QStringLiteral("lmstudio"), QStringLiteral("04-parallel-tools"), [](QJsonObject* data) {
            changeCallFragments(data, [](QJsonObject* call) {
                if (call->value(QStringLiteral("index")).toInt() == 1) {
                    call->remove(QStringLiteral("id"));
                }
            });
        }));
    QCOMPARE(errorOf(one_broken), poisoned);
}

void AiModelWireChatTests::malformedArgumentsAreRefused() {
    const auto replay = replayEvents(changedEvents(
        QStringLiteral("mistral"), QStringLiteral("02-tool-call-stream"), [](QJsonObject* data) {
            changeCallFragments(data, [](QJsonObject* call) {
                QJsonObject function = call->value(QStringLiteral("function")).toObject();
                function.insert(QStringLiteral("arguments"), QStringLiteral("{\"timezone\": "));
                call->insert(QStringLiteral("function"), function);
            });
        }));
    QCOMPARE(errorOf(replay),
             QStringLiteral("The model's response contained a function call whose arguments are "
                            "not a JSON object"));
}

void AiModelWireChatTests::unfinishedOrUnknownFinishIsRefused() {
    const auto no_finish = replayEvents(
        changedEvents(QStringLiteral("groq"),
                      QStringLiteral("03-tool-result-stream"),
                      [](QJsonObject* data) { setFinish(data, QJsonValue(QJsonValue::Null)); }));
    QCOMPARE(errorOf(no_finish), QStringLiteral("The model's response ended before it completed"));
    const auto filtered = replayEvents(changedEvents(
        QStringLiteral("groq"), QStringLiteral("03-tool-result-stream"), [](QJsonObject* data) {
            setFinish(data, QStringLiteral("content_filter"));
        }));
    QCOMPARE(errorOf(filtered),
             QStringLiteral("The vendor's content filter stopped the model's answer"));
    const auto odd = replayEvents(changedEvents(
        QStringLiteral("groq"), QStringLiteral("03-tool-result-stream"), [](QJsonObject* data) {
            setFinish(data, QStringLiteral("something_else"));
        }));
    QCOMPARE(errorOf(odd),
             QStringLiteral("The model's response did not complete (finish_reason: "
                            "something_else)"));
    const auto calls_missing = replayEvents(
        changedEvents(QStringLiteral("groq"),
                      QStringLiteral("03-tool-result-stream"),
                      [](QJsonObject* data) { setFinish(data, QStringLiteral("tool_calls")); }));
    QCOMPARE(errorOf(calls_missing),
             QStringLiteral("The model said it called a tool but sent no call"));
}

void AiModelWireChatTests::streamErrorsAndBrokenChunksAreRefused() {
    QJsonArray events = sak::test::captureEvents(
        sak::test::vendorCapture(QStringLiteral("groq"), QStringLiteral("03-tool-result-stream")));
    QJsonArray after_done = events;
    after_done.append(QJsonObject{{QStringLiteral("data"), events.at(0)}});
    QCOMPARE(errorOf(replayEvents(after_done)),
             QStringLiteral("The model's stream continued after its final event"));

    QJsonArray with_error = events;
    with_error.insert(1,
                      QJsonObject{{QStringLiteral("data"),
                                   QJsonObject{{QStringLiteral("error"),
                                                QJsonObject{{QStringLiteral("message"),
                                                             QStringLiteral("overloaded")}}}}}});
    QCOMPARE(errorOf(replayEvents(with_error)),
             QStringLiteral("The model's stream reported an error: overloaded"));

    QJsonArray not_json = events;
    not_json.insert(1, QJsonObject{{QStringLiteral("data"), QStringLiteral("{not json")}});
    QCOMPARE(errorOf(replayEvents(not_json)),
             QStringLiteral("The model's stream event is not JSON"));
}

void AiModelWireChatTests::wholeBodyAnswerDecodesUnderTheSameRules() {
    const QByteArray call = QByteArrayLiteral(
        R"({"id":"c1","choices":[{"index":0,"finish_reason":"tool_calls","message":{"role":)"
        R"("assistant","content":null,"tool_calls":[{"id":"call_1","type":"function",)"
        R"("function":{"name":"get_time","arguments":"{}"}}]}}],)"
        R"("usage":{"prompt_tokens":10,"completion_tokens":2,"total_tokens":12}})");
    const auto decoded = ChatWire().decode(call);
    QVERIFY2(decoded, qPrintable(decoded ? QString() : decoded.error()));
    QCOMPARE(decoded->id, QStringLiteral("c1"));
    QCOMPARE(decoded->function_calls.size(), 1);
    QCOMPARE(decoded->usage.total_tokens, qint64{12});
    QByteArray broken = call;
    broken.replace(R"("id":"call_1",)", "");
    QVERIFY(!ChatWire().decode(broken));
    QByteArray cut = call;
    cut.replace(R"("finish_reason":"tool_calls")", R"("finish_reason":"length")");
    QVERIFY(!ChatWire().decode(cut));
    QVERIFY(!ChatWire().decode(QByteArrayLiteral(R"({"object":"error","message":"no"})")));
}

// ModelClient against a loopback server standing in for LM Studio (its row, at the server's
// origin), answering with the recorded one-tool stream: one request, no credential header (none
// is needed), the chat body, and the recorded call handed on only from the finished stream.
void AiModelWireChatTests::modelClientRunsAChatToolTurnAgainstALocalServer() {
    const QByteArray stream = sak::test::captureStreamBytes(sak::test::captureEvents(
        sak::test::vendorCapture(QStringLiteral("lmstudio"), QStringLiteral("03-one-tool"))));
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({stream.toStdString()})});
    QVERIFY(server.listening());
    const auto vendors = catalogueAt(QStringLiteral("lmstudio"), server.origin());
    QVERIFY2(vendors, qPrintable(vendors ? QString() : vendors.error()));
    sak::ai::ModelClient client(std::make_shared<sak::ai::ModelCredentialSource>(), &*vendors);
    QVector<sak::ai::OpenAIResponseResult> ready;
    QStringList failed;
    QObject::connect(&client,
                     &sak::ai::ModelClient::responseReady,
                     [&ready](const sak::ai::OpenAIResponseResult& result) {
                         ready.append(result);
                     });
    QObject::connect(&client,
                     &sak::ai::ModelClient::requestFailed,
                     [&failed](const QString& error) { failed.append(error); });
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("lmstudio"),
                                                  QStringLiteral("qwen3-0.6b"));
    request.enable_local_tools = true;
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral("; "))));
    QCOMPARE(ready.size(), 1);
    const sak::ai::OpenAIResponseResult& result = ready.first();
    QCOMPARE(result.function_calls.size(), 1);
    QCOMPARE(result.function_calls.at(0).name, QStringLiteral("get_weather"));
    QCOMPARE(server.requests().size(), size_t{1});
    const std::string sent = server.requests().front();
    QVERIFY(sent.starts_with("POST /v1/chat/completions HTTP/1.1"));
    QVERIFY(lower(sent).find("authorization:") == std::string::npos);
    QVERIFY(sent.find(R"("model":"qwen3-0.6b")") != std::string::npos);
    QVERIFY(sent.find(R"("tool_choice":"auto")") != std::string::npos);
}

// Plan 9 item 9: OpenRouter's docs disagree on whether /models needs the key; S.A.K. always sends
// it, bound to OpenRouter's origin.
void AiModelWireChatTests::openRouterModelListIsAskedWithTheKey() {
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::jsonReply(200, R"({"data":[{"id":"openai/gpt-oss-20b"}]})")});
    QVERIFY(server.listening());
    const auto vendors = catalogueAt(QStringLiteral("openrouter"), server.origin());
    QVERIFY(vendors);
    auto credentials = std::make_shared<sak::ai::ModelCredentialSource>();
    const QString key = QStringLiteral("sk-or-test-") + QString(24, QLatin1Char('z'));
    QVERIFY(credentials->setApiKey(QStringLiteral("openrouter"), key));
    sak::ai::ModelClient client(credentials, &*vendors);
    QVector<QStringList> models;
    QObject::connect(&client,
                     &sak::ai::ModelClient::modelsReady,
                     [&models](const QStringList& ids) { models.append(ids); });
    client.listModels(QStringLiteral("openrouter"));
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QCOMPARE(models.size(), 1);
    QCOMPARE(models.first(), QStringList{QStringLiteral("openai/gpt-oss-20b")});
    QCOMPARE(server.requests().size(), size_t{1});
    const std::string sent = server.requests().front();
    QVERIFY(sent.starts_with("GET /api/v1/models HTTP/1.1"));
    QVERIFY(lower(sent).find("authorization: bearer sk-or-test-") != std::string::npos);
}

// The decoder's bounds (P2a's open gap): 64 calls in one response are taken, a 65th refuses the
// whole response, never a cut batch.
void AiModelWireChatTests::aResponseHoldsAtMostSixtyFourCalls() {
    QJsonArray fragments;
    for (qsizetype index = 0; index < sak::ai::kChatMaxToolCalls; ++index) {
        fragments.append(callFragment(QJsonValue(index),
                                      QStringLiteral("call_%1").arg(index),
                                      QStringLiteral("get_time"),
                                      QStringLiteral("{}")));
    }
    const auto full = replayWhole(callStream(fragments));
    QVERIFY2(full.result, qPrintable(errorOf(full)));
    QCOMPARE(full.result->function_calls.size(), sak::ai::kChatMaxToolCalls);
    QCOMPARE(full.result->function_calls.last().call_id,
             QStringLiteral("call_%1").arg(sak::ai::kChatMaxToolCalls - 1));
    fragments.append(callFragment(QJsonValue(sak::ai::kChatMaxToolCalls),
                                  QStringLiteral("call_over"),
                                  QStringLiteral("get_time"),
                                  QStringLiteral("{}")));
    QCOMPARE(errorOf(replayWhole(callStream(fragments))),
             QStringLiteral("The model's response held a tool call S.A.K. cannot place, or too "
                            "many"));
}

// One call's arguments, streamed in pieces, may reach 1 Mi characters; one more refuses it.
void AiModelWireChatTests::aCallsArgumentsHoldAtMostOneMebiCharacters() {
    const auto stream = [](qsizetype length) {
        const QString head = QStringLiteral("{\"a\":\"");
        const QString tail = QStringLiteral("\"}");
        constexpr qsizetype kPieceChars = 64 * 1024;
        QJsonArray fragments{callFragment(
            QJsonValue(0), QStringLiteral("call_long"), QStringLiteral("get_time"), head)};
        for (qsizetype left = length - head.size() - tail.size(); left > 0; left -= kPieceChars) {
            fragments.append(callFragment(
                QJsonValue(0), QString(), QString(), QString(qMin(left, kPieceChars), u'x')));
        }
        fragments.append(callFragment(QJsonValue(0), QString(), QString(), tail));
        return callStream(fragments);
    };
    const auto at_limit = replayWhole(stream(sak::ai::kChatMaxArgumentChars));
    QVERIFY2(at_limit.result, qPrintable(errorOf(at_limit)));
    QCOMPARE(at_limit.result->function_calls.size(), 1);
    QCOMPARE(at_limit.result->function_calls.at(0).arguments_json.size(),
             sak::ai::kChatMaxArgumentChars);
    QCOMPARE(errorOf(replayWhole(stream(sak::ai::kChatMaxArgumentChars + 1))),
             QStringLiteral("A tool call's arguments are longer than %1 characters")
                 .arg(sak::ai::kChatMaxArgumentChars));
}

// A fragment that names neither an index nor an id belongs to the one call that is open; with two
// open it cannot be placed, and the response is refused rather than guessed.
void AiModelWireChatTests::aFragmentNamingNoCallContinuesOnlyTheOneOpenCall() {
    const QJsonValue no_index(QJsonValue::Undefined);
    const auto one_open = replayWhole(callStream(
        {callFragment(no_index, QStringLiteral("call_a"), QStringLiteral("get_time"), QString()),
         callFragment(no_index, QString(), QString(), QStringLiteral("{\"zone\":\"UTC\"}"))}));
    QVERIFY2(one_open.result, qPrintable(errorOf(one_open)));
    QCOMPARE(one_open.result->function_calls.size(), 1);
    QCOMPARE(one_open.result->function_calls.at(0).arguments_json,
             QStringLiteral("{\"zone\":\"UTC\"}"));
    const auto two_open = replayWhole(callStream(
        {callFragment(no_index, QStringLiteral("call_a"), QStringLiteral("get_time"), QString()),
         callFragment(no_index, QStringLiteral("call_b"), QStringLiteral("get_time"), QString()),
         callFragment(no_index, QString(), QString(), QStringLiteral("{}"))}));
    QCOMPARE(errorOf(two_open),
             QStringLiteral("The model's response held a tool call S.A.K. cannot place, or too "
                            "many"));
}

// The turn engine's one continuation (plan 0.3): an assembler opted in takes a reply cut off at
// its output limit as the text so far, with output_limited set and every tool call dropped; one
// not opted in (every other caller) refuses it exactly as before; a complete reply is never
// output_limited.
void AiModelWireChatTests::outputLimitedReplyIsPartialTextOnlyWhenOptedIn() {
    // A reply captured cut off at its cap (this one spent its 32 tokens thinking, so it wrote no
    // text yet): refused as before, and opted in it is what it had, output_limited set.
    const QByteArray plain = sak::test::captureStreamBytes(sak::test::captureEvents(
        sak::test::vendorCapture(QStringLiteral("lmstudio"), QStringLiteral("02-plain-reply"))));
    QCOMPARE(errorOf(sak::test::replayStream(ChatWire(), plain)),
             QStringLiteral("The model's answer was cut off at its output limit"));
    const auto partial = sak::test::replayStream(ChatWire(), plain, true);
    QVERIFY2(partial.result, qPrintable(errorOf(partial)));
    QVERIFY(partial.result->output_limited);
    QCOMPARE(partial.result->output_text, partial.deltas.join(QString()));
    // A captured answer with text, its finish turned into "length": the text so far is kept.
    const QJsonArray answered = withFinish(
        sak::test::captureEvents(sak::test::vendorCapture(QStringLiteral("openrouter"),
                                                          QStringLiteral("live-05-tool-result"))),
        QStringLiteral("length"));
    const auto written =
        sak::test::replayStream(ChatWire(), sak::test::captureStreamBytes(answered), true);
    QVERIFY2(written.result, qPrintable(errorOf(written)));
    QVERIFY(written.result->output_limited);
    QCOMPARE(written.result->output_text, QStringLiteral("PEREGRINE"));
    QCOMPARE(written.result->output_text, written.deltas.join(QString()));
    // A tool call cut off at the limit is dropped, never returned.
    const QJsonArray cut = withFinish(sak::test::captureEvents(
                                          sak::test::vendorCapture(QStringLiteral("lmstudio"),
                                                                   QStringLiteral("03-one-tool"))),
                                      QStringLiteral("length"));
    QVERIFY(!replayEvents(cut).result.has_value());
    const auto dropped =
        sak::test::replayStream(ChatWire(), sak::test::captureStreamBytes(cut), true);
    QVERIFY2(dropped.result, qPrintable(errorOf(dropped)));
    QVERIFY(dropped.result->output_limited);
    QVERIFY(dropped.result->function_calls.isEmpty());
    const auto complete = sak::test::replayCapture(ChatWire(),
                                                   QStringLiteral("lmstudio"),
                                                   QStringLiteral("03-one-tool"));
    QVERIFY(complete.result && !complete.result->output_limited);
}

// The session tools are offered without the local tools (Chat and Research, owner 2026-11-27):
// exactly the session list, in this wire's form; with the flag off, no tool list at all.
void AiModelWireChatTests::sessionToolsAreOfferedWithoutLocalTools() {
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("groq"),
                                                  QStringLiteral("llama-3.3-70b-versatile"));
    request.enable_session_tools = true;
    request.session_tool_definitions = {fakeSessionTool()};
    const QJsonArray tools =
        bodyOf(QStringLiteral("groq"), request).value(QStringLiteral("tools")).toArray();
    QCOMPARE(tools.size(), qsizetype{1});
    QCOMPARE(tools.at(0)
                 .toObject()
                 .value(QStringLiteral("function"))
                 .toObject()
                 .value(QStringLiteral("name"))
                 .toString(),
             QStringLiteral("ask_user"));
    request.enable_session_tools = false;
    QVERIFY(!bodyOf(QStringLiteral("groq"), request).contains(QStringLiteral("tools")));
}

QTEST_GUILESS_MAIN(AiModelWireChatTests)
#include "test_ai_model_wire_chat.moc"
