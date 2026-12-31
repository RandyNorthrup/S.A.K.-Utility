// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_anthropic.cpp
/// @brief The Anthropic Messages wire: request bytes, recorded streams, fail-closed rules.
///
/// Contract tests only, no live call (no Anthropic credential exists in P2). The fixtures under
/// tests/fixtures/ai_vendors/anthropic are prior research's recorded, redacted captures
/// (2026-10-04, anthropic-version 2023-06-01), replayed as the bytes the server sent, a few at a
/// time, through the SSE decoder and the wire. Each fail-closed rule is checked by changing one
/// thing in a real capture. ModelClient runs end to end against a loopback server.

#include "sak/ai/ai_model_call_id.h"
#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_anthropic.h"
#include "sak/ai/ai_model_wire_shared.h"
#include "sak/ai/ai_turn_history.h"

#include "../support/ai_vendor_fixture.h"
#include "../support/loopback_http_server.h"
#include "../support/loopback_model_vendor.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <cctype>
#include <functional>
#include <string>

using sak::ai::AnthropicWire;
using sak::ai::ModelVendorPreset;
using sak::ai::OpenAIHistoryItem;
using sak::ai::OpenAIResponseRequest;

namespace {

const QString kVendor = QStringLiteral("anthropic");
const QString kHaiku = QStringLiteral("claude-haiku-4-5-20251001");
const QString kSonnet = QStringLiteral("claude-sonnet-5-5");

const ModelVendorPreset* anthropicRow() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(kVendor) : nullptr;
}

OpenAIResponseRequest simpleRequest(const QString& model) {
    OpenAIResponseRequest request;
    request.vendor_id = kVendor;
    request.model = model;
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("What time is it?");
    return request;
}

std::expected<sak::ai::ModelWireHttpRequest, QString> encodeFor(
    const OpenAIResponseRequest& request, bool stream = true) {
    const ModelVendorPreset* vendor = anthropicRow();
    if (vendor == nullptr) {
        return std::unexpected(QStringLiteral("TEST: no anthropic row"));
    }
    return AnthropicWire().encode(request, *vendor, request.model, {.stream = stream});
}

QJsonObject bodyOf(const OpenAIResponseRequest& request) {
    const auto http = encodeFor(request);
    return http ? QJsonDocument::fromJson(http->body).object() : QJsonObject();
}

QJsonArray events(const QString& step) {
    return sak::test::captureEvents(sak::test::vendorCapture(kVendor, step));
}

/// @p step's events with @p change applied to every event's data object.
QJsonArray changedEvents(const QString& step, const std::function<void(QJsonObject*)>& change) {
    QJsonArray changed = events(step);
    for (qsizetype index = 0; index < changed.size(); ++index) {
        QJsonObject event = changed.at(index).toObject();
        QJsonObject data = event.value(QStringLiteral("data")).toObject();
        change(&data);
        event.insert(QStringLiteral("data"), data);
        changed.replace(index, event);
    }
    return changed;
}

sak::test::WireReplay replayEvents(const QJsonArray& stream) {
    return sak::test::replayStream(AnthropicWire(), sak::test::captureStreamBytes(stream));
}

sak::test::WireReplay replayStep(const QString& step) {
    return sak::test::replayCapture(AnthropicWire(), kVendor, step);
}

QString errorOf(const sak::test::WireReplay& replay) {
    return replay.result ? QString() : replay.result.error();
}

QString typeOf(const QJsonObject& data) {
    return data.value(QStringLiteral("type")).toString();
}

/// Sets message_delta's stop_reason.
std::function<void(QJsonObject*)> stopReason(const QJsonValue& reason) {
    return [reason](QJsonObject* data) {
        if (typeOf(*data) == QLatin1String("message_delta")) {
            QJsonObject delta = data->value(QStringLiteral("delta")).toObject();
            delta.insert(QStringLiteral("stop_reason"), reason);
            data->insert(QStringLiteral("delta"), delta);
        }
    };
}

/// One stream event as a fixture event: {"event": type, "data": data}.
QJsonObject streamEvent(const QJsonObject& data) {
    return QJsonObject{{QStringLiteral("event"), typeOf(data)}, {QStringLiteral("data"), data}};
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

class AiModelWireAnthropicTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sessionToolsAreOfferedWithoutLocalTools();
    void outputLimitedReplyIsPartialTextOnlyWhenOptedIn();
    void rowIsAnApiKeyVendorWithItsTermsAndPinnedVersion();
    void requestIsTheGoldenBytesAndHeaders();
    void thinkingIsSentOnlyForAModelWhoseEffortsAreKnown();
    void thinkingOffIsTheFormTheRowNamesForTheModel();
    void betweenToolsTurnedThinkingOffLive();
    void toolsAskForOneCallAtATime();
    void historyReplaysAsAlternatingTurnsWithAnthropicIds();
    void signedThinkingIsReplayedExactlyAndOnlyWhileThinking();
    void attachmentsGoBeforeTheTextAndOnlyAsAnthropicTakesThem();
    void wireRefusesWhatAnthropicDoesNotTake();
    void recordedToolCallsDecode();
    void recordedAnswersDecodeWithTheirUsageAndCache();
    void recordedErrorIsReadAsItsMessage();
    void callMissingItsIdOrNamePoisonsTheBatch();
    void malformedInputIsRefused();
    void stopReasonsThatDidNotCompleteAreRefused();
    void streamErrorsAndBrokenEventsAreRefused();
    void wholeBodyMessageDecodesUnderTheSameRules();
    void modelListIsAskedWithTheVersionAndItsFactsAreRead();
    void modelClientRunsAToolTurnWithTheKeyInItsOwnHeader();
    void overloadedIsRetriedAtMostTwice();
};

void AiModelWireAnthropicTests::rowIsAnApiKeyVendorWithItsTermsAndPinnedVersion() {
    const ModelVendorPreset* vendor = anthropicRow();
    QVERIFY(vendor != nullptr);
    QCOMPARE(vendor->family, sak::ai::ModelWireFamily::Anthropic);
    QCOMPARE(vendor->auth_methods, QStringList{QStringLiteral("api_key")});
    QCOMPARE(vendor->auth_header, sak::ai::ModelAuthHeader::XApiKey);
    QVERIFY(vendor->fixture);
    QCOMPARE(vendor->row.value(QStringLiteral("anthropic_version")).toString(),
             QStringLiteral("2023-06-01"));
    QVERIFY(!vendor->terms.isEmpty());
    // Plan 3.1: Claude.ai sign-in is refused, with Anthropic's own sentence.
    QVERIFY(vendor->terms.first().quote.contains(
        QStringLiteral("does not permit third-party developers to offer Claude.ai login")));
    QVERIFY(
        vendor->terms.first().quote.contains(QStringLiteral("intermediate Claude.ai credentials")));
    QCOMPARE(vendor->terms.first().checked, QStringLiteral("2026-11-16"));
    const std::unique_ptr<sak::ai::IModelWire> wire = sak::ai::modelWireFor(vendor->family);
    QVERIFY(wire != nullptr);
    QCOMPARE(wire->family(), sak::ai::ModelWireFamily::Anthropic);
}

// The request a captured turn makes: the pinned version header, max_tokens (required), the system
// block and the turn's last block each carrying the ephemeral breakpoint, nothing else.
void AiModelWireAnthropicTests::requestIsTheGoldenBytesAndHeaders() {
    OpenAIResponseRequest request = simpleRequest(kHaiku);
    request.prompt_cache_key = QStringLiteral("sak-session");  // a Responses field; never sent
    request.safety_identifier = QStringLiteral("hash");
    request.truncation = QStringLiteral("disabled");
    const auto http = encodeFor(request);
    QVERIFY2(http, qPrintable(http ? QString() : http.error()));
    QCOMPARE(http->method, QByteArrayLiteral("POST"));
    QCOMPARE(http->path, QStringLiteral("/v1/messages"));
    QCOMPARE(
        http->body,
        QByteArrayLiteral(
            R"({"max_tokens":16000,"messages":[{"content":[{"cache_control":)"
            R"({"type":"ephemeral"},"text":"What time is it?","type":"text"}],"role":"user"}],)"
            R"("model":"claude-haiku-4-5-20251001","stream":true,"system":[{"cache_control":)"
            R"({"type":"ephemeral"},"text":"Be brief.","type":"text"}]})"));
    const QList<std::pair<QByteArray, QByteArray>> headers{
        {"Content-Type", "application/json"},
        {"Accept", "text/event-stream"},
        {"anthropic-version", "2023-06-01"},
    };
    QVERIFY(http->headers == headers);
    // The request's own cap is max_tokens when it names one.
    request.max_output_tokens = 256;
    QCOMPARE(bodyOf(request).value(QStringLiteral("max_tokens")).toInt(), 256);
    const auto whole = encodeFor(request, false);
    QVERIFY(whole);
    QVERIFY(!QJsonDocument::fromJson(whole->body).object().contains(QStringLiteral("stream")));
}

void AiModelWireAnthropicTests::thinkingIsSentOnlyForAModelWhoseEffortsAreKnown() {
    OpenAIResponseRequest request = simpleRequest(kSonnet);
    request.reasoning_effort = QStringLiteral("Medium");
    const QJsonObject sonnet = bodyOf(request);
    // The captured form (06-thinking-tool-call-stream): adaptive thinking and the effort.
    QCOMPARE(sonnet.value(QStringLiteral("thinking")).toObject(),
             (QJsonObject{{QStringLiteral("type"), QStringLiteral("adaptive")}}));
    QCOMPARE(sonnet.value(QStringLiteral("output_config")).toObject(),
             (QJsonObject{{QStringLiteral("effort"), QStringLiteral("medium")}}));
    // Haiku 4.5 lists no effort levels (models.dev: a thinking budget only): nothing is sent.
    request.model = kHaiku;
    const QJsonObject haiku = bodyOf(request);
    QVERIFY(!haiku.contains(QStringLiteral("thinking")));
    QVERIFY(!haiku.contains(QStringLiteral("output_config")));
    // An effort the model does not list, or none, leaves the model's own default ("none" is the
    // off switch: thinkingOffIsTheFormTheRowNamesForTheModel).
    request.model = kSonnet;
    for (const char* effort : {"minimal", "ultra", ""}) {
        request.reasoning_effort = QString::fromLatin1(effort);
        const QJsonObject body = bodyOf(request);
        QVERIFY2(!body.contains(QStringLiteral("thinking")), effort);
        QVERIFY2(!body.contains(QStringLiteral("output_config")), effort);
    }
}

// The live run of 2026-11-19 sent thinking {type: "disabled"} to Sonnet 5.5 and Anthropic refused
// it, naming the form it takes (live-06-thinking-off-probe); the coordinator's ruling makes that
// the off switch of every Sonnet 5.x, as data in the row's model facts. A model the row marks no
// form for sends nothing for "none", so its own default applies.
void AiModelWireAnthropicTests::thinkingOffIsTheFormTheRowNamesForTheModel() {
    const auto* row = anthropicRow();
    QVERIFY(row != nullptr);
    const auto record = sak::ai::ModelCapabilityRecord::fromVendorRow(*row, kSonnet);
    QCOMPARE(record.thinking_off_form.value.value_or(QString()), QStringLiteral("between_tools"));
    QCOMPARE(record.thinking_off_form.source, sak::ai::CapabilitySource::Preset);
    OpenAIResponseRequest request = simpleRequest(kSonnet);
    request.reasoning_effort = QStringLiteral("None");
    const QJsonObject off = bodyOf(request);
    QCOMPARE(off.value(QStringLiteral("thinking")).toObject(),
             (QJsonObject{{QStringLiteral("type"), QStringLiteral("between_tools")}}));
    QVERIFY(!off.contains(QStringLiteral("output_config")));
    request.model = QStringLiteral("claude-sonnet-5");
    QCOMPARE(
        bodyOf(request).value(QStringLiteral("thinking")).toObject().value(QStringLiteral("type")),
        QJsonValue(QStringLiteral("between_tools")));
    for (const char* model : {"claude-haiku-5-5", "claude-opus-5-5"}) {
        request.model = QString::fromLatin1(model);
        QVERIFY2(!bodyOf(request).contains(QStringLiteral("thinking")), model);
    }
    const QJsonObject probe =
        sak::test::vendorCapture(kVendor, QStringLiteral("live-06-thinking-off-probe"));
    QCOMPARE(sak::test::captureResponse(probe).value(QStringLiteral("status")).toInt(), 400);
    QVERIFY(sak::ai::AnthropicWire()
                .decodeApiError(sak::test::captureBody(probe))
                .contains(QStringLiteral(R"("thinking": {"type": "between_tools"})")));
}

// The second live run (20261119-181426) sent the wire's off form to Sonnet 5.5: HTTP 200, the
// marker, no thinking block, 9 output tokens of which none were thinking.
void AiModelWireAnthropicTests::betweenToolsTurnedThinkingOffLive() {
    const QString step = QStringLiteral("live-07-thinking-off-between-tools");
    const QJsonObject taken = sak::test::vendorCapture(kVendor, step);
    QCOMPARE(sak::test::captureResponse(taken).value(QStringLiteral("status")).toInt(), 200);
    OpenAIResponseRequest request = simpleRequest(kSonnet);
    request.reasoning_effort = QStringLiteral("none");
    const QJsonObject sent =
        taken.value(QStringLiteral("request")).toObject().value(QStringLiteral("body")).toObject();
    QCOMPARE(sent.value(QStringLiteral("model")).toString(), kSonnet);
    QCOMPARE(sent.value(QStringLiteral("thinking")).toObject(),
             bodyOf(request).value(QStringLiteral("thinking")).toObject());
    const auto answer = replayStep(step);
    QVERIFY2(answer.result, qPrintable(errorOf(answer)));
    QCOMPARE(answer.result->output_text, QStringLiteral("SAKLIVE"));
    QVERIFY(answer.result->reasoning_items.isEmpty());
    QCOMPARE(answer.result->usage.input_tokens, qint64{51});
    QCOMPARE(answer.result->usage.output_tokens, qint64{9});
    QCOMPARE(answer.result->usage.reasoning_tokens, qint64{0});
}

void AiModelWireAnthropicTests::toolsAskForOneCallAtATime() {
    OpenAIResponseRequest request = simpleRequest(kHaiku);
    request.enable_local_tools = true;
    const QJsonObject body = bodyOf(request);
    const QJsonArray tools = body.value(QStringLiteral("tools")).toArray();
    QVERIFY(!tools.isEmpty());
    for (const QJsonValue& value : tools) {
        const QJsonObject tool = value.toObject();
        QVERIFY(!tool.value(QStringLiteral("name")).toString().isEmpty());
        QVERIFY(!tool.value(QStringLiteral("description")).toString().isEmpty());
        QVERIFY(tool.value(QStringLiteral("input_schema")).isObject());
        QVERIFY(!tool.contains(QStringLiteral("strict")));  // the row does not claim it
        QVERIFY(!tool.contains(QStringLiteral("type")));
    }
    QCOMPARE(body.value(QStringLiteral("tool_choice")).toObject(),
             (QJsonObject{{QStringLiteral("type"), QStringLiteral("auto")},
                          {QStringLiteral("disable_parallel_tool_use"), true}}));
    request.enable_local_tools = false;  // an empty tool list is never sent
    const QJsonObject plain = bodyOf(request);
    QVERIFY(!plain.contains(QStringLiteral("tools")));
    QVERIFY(!plain.contains(QStringLiteral("tool_choice")));
}

void AiModelWireAnthropicTests::historyReplaysAsAlternatingTurnsWithAnthropicIds() {
    OpenAIResponseRequest request = simpleRequest(kHaiku);
    request.input.clear();
    const QString foreign_id = QStringLiteral("call.00/eqtUO826");  // not Anthropic's charset
    request.history = {
        {.type = OpenAIHistoryItem::Type::UserMessage,
         .text = QStringLiteral("Time?"),
         .call_id = {},
         .name = {},
         .arguments_json = {},
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::AssistantMessage,
         .text = QStringLiteral("Checking."),
         .call_id = {},
         .name = {},
         .arguments_json = {},
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::FunctionCall,
         .text = {},
         .call_id = foreign_id,
         .name = QStringLiteral("get_time"),
         .arguments_json = QStringLiteral("{\"timezone\":\"UTC\"}"),
         .output = {},
         .opaque = {}},
    };
    request.untrusted_input_messages = {
        {.role = sak::ai::OpenAIInputMessageRole::User, .text = QStringLiteral("Context X")}};
    request.function_outputs = {{.call_id = foreign_id, .output = QStringLiteral("12:00")}};
    const QJsonArray messages = bodyOf(request).value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 3);
    QCOMPARE(messages.at(0).toObject().value(QStringLiteral("role")).toString(),
             QStringLiteral("user"));
    const QJsonObject assistant = messages.at(1).toObject();
    QCOMPARE(assistant.value(QStringLiteral("role")).toString(), QStringLiteral("assistant"));
    const QJsonArray said = assistant.value(QStringLiteral("content")).toArray();
    QCOMPARE(said.size(), 2);
    QCOMPARE(said.at(0).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("Checking."));
    const QJsonObject call = said.at(1).toObject();
    const QString sent_id = sak::ai::nativeCallId(foreign_id,
                                                  sak::ai::ModelCallIdFormat::Anthropic);
    QVERIFY(sent_id != foreign_id);
    QCOMPARE(call.value(QStringLiteral("type")).toString(), QStringLiteral("tool_use"));
    QCOMPARE(call.value(QStringLiteral("id")).toString(), sent_id);
    QCOMPARE(call.value(QStringLiteral("input")).toObject(),
             (QJsonObject{{QStringLiteral("timezone"), QStringLiteral("UTC")}}));
    // The result and the context share the user's turn; the last block carries the breakpoint.
    const QJsonArray user = messages.at(2).toObject().value(QStringLiteral("content")).toArray();
    QCOMPARE(user.size(), 2);
    const QJsonObject result = user.at(0).toObject();
    QCOMPARE(result.value(QStringLiteral("type")).toString(), QStringLiteral("tool_result"));
    QCOMPARE(result.value(QStringLiteral("tool_use_id")).toString(), sent_id);
    QCOMPARE(result.value(QStringLiteral("content")).toString(), QStringLiteral("12:00"));
    QVERIFY(!result.contains(QStringLiteral("cache_control")));
    QVERIFY(user.at(1).toObject().contains(QStringLiteral("cache_control")));
    QCOMPARE(QJsonDocument(messages).toJson().count("cache_control"), 1);
    // A result whose call is not in the history is refused, never sent alone.
    request.function_outputs = {
        {.call_id = QStringLiteral("other"), .output = QStringLiteral("x")}};
    const auto orphan = encodeFor(request);
    QVERIFY(!orphan);
    QCOMPARE(orphan.error(),
             QStringLiteral("Tool result other does not follow its call in the history"));
}

// The riddle capture (11) answered with signed thinking before its call; its continuation (12)
// sent that block back as it came. S.A.K. keeps the block through the turn history and sends the
// same bytes, first in the assistant's turn, while the request thinks; with thinking off, or as
// another wire's item, it is not sent.
void AiModelWireAnthropicTests::signedThinkingIsReplayedExactlyAndOnlyWhileThinking() {
    const auto call = replayStep(QStringLiteral("11-thinking-riddle-tool-call"));
    QVERIFY2(call.result, qPrintable(errorOf(call)));
    QCOMPARE(call.result->reasoning_items.size(), 1);
    QCOMPARE(call.result->function_calls.size(), 1);
    const sak::ai::OpenAIFunctionCall& made = call.result->function_calls.first();
    QVector<sak::ai::TurnItem> items = sak::ai::TurnHistoryStore::userTurn(
        QStringLiteral("Work out the zone, then call get_time."), {});
    items += sak::ai::TurnHistoryStore::responseTurn(*call.result, kVendor, kSonnet);
    items += sak::ai::TurnHistoryStore::functionOutputs(
        {{.call_id = made.call_id, .output = QStringLiteral("12:00")}});
    OpenAIResponseRequest request = simpleRequest(kSonnet);
    request.input.clear();
    request.reasoning_effort = QStringLiteral("high");
    request.history = sak::ai::TurnHistoryStore::replay(items, kVendor, kSonnet);
    const QJsonArray messages = bodyOf(request).value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 3);
    const QJsonArray said = messages.at(1).toObject().value(QStringLiteral("content")).toArray();
    const QJsonObject recorded =
        sak::test::vendorCapture(kVendor, QStringLiteral("12-thinking-riddle-tool-result"))
            .value(QStringLiteral("request"))
            .toObject()
            .value(QStringLiteral("body"))
            .toObject()
            .value(QStringLiteral("messages"))
            .toArray()
            .at(1)
            .toObject()
            .value(QStringLiteral("content"))
            .toArray()
            .at(0)
            .toObject();
    QCOMPARE(recorded.value(QStringLiteral("type")).toString(), QStringLiteral("thinking"));
    QCOMPARE(said.at(0).toObject(), recorded);
    QCOMPARE(said.at(1).toObject().value(QStringLiteral("id")).toString(), made.call_id);

    request.reasoning_effort.clear();  // not thinking: the block stays home
    const QJsonArray off = bodyOf(request).value(QStringLiteral("messages")).toArray();
    const QJsonArray off_said = off.at(1).toObject().value(QStringLiteral("content")).toArray();
    QCOMPARE(off_said.size(), 1);
    QCOMPARE(off_said.at(0).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("tool_use"));
    // Sonnet's off switch, between_tools, still writes thinking between tool calls: the signed
    // block goes back with its call.
    request.reasoning_effort = QStringLiteral("none");
    const QJsonArray between = bodyOf(request).value(QStringLiteral("messages")).toArray();
    QCOMPARE(between.at(1).toObject().value(QStringLiteral("content")).toArray().at(0).toObject(),
             recorded);

    // Another wire's reasoning item is never read as Anthropic's thinking.
    request.reasoning_effort = QStringLiteral("high");
    for (OpenAIHistoryItem& item : request.history) {
        if (item.type == OpenAIHistoryItem::Type::Reasoning) {
            item.opaque.insert(QStringLiteral("format"), QStringLiteral("gemini"));
        }
    }
    const QJsonArray foreign = bodyOf(request).value(QStringLiteral("messages")).toArray();
    QCOMPARE(foreign.at(1).toObject().value(QStringLiteral("content")).toArray().size(), 1);
}

void AiModelWireAnthropicTests::attachmentsGoBeforeTheTextAndOnlyAsAnthropicTakesThem() {
    OpenAIResponseRequest request = simpleRequest(kHaiku);
    request.attachments = {
        {.type = sak::ai::OpenAIInputAttachment::Type::Text,
         .label = QStringLiteral("notes.txt"),
         .text = QStringLiteral("hello"),
         .image_url = {},
         .filename = {},
         .file_data = {}},
        {.type = sak::ai::OpenAIInputAttachment::Type::Image,
         .label = {},
         .text = {},
         .image_url = QStringLiteral("data:image/png;base64,iVBORw0KGgo="),
         .filename = {},
         .file_data = {}},
        {.type = sak::ai::OpenAIInputAttachment::Type::File,
         .label = {},
         .text = {},
         .image_url = {},
         .filename = QStringLiteral("report.PDF"),
         .file_data = QStringLiteral("JVBERi0xLjQ=")},
    };
    const QJsonArray content = bodyOf(request)
                                   .value(QStringLiteral("messages"))
                                   .toArray()
                                   .at(0)
                                   .toObject()
                                   .value(QStringLiteral("content"))
                                   .toArray();
    QCOMPARE(content.size(), 4);
    QCOMPARE(content.at(0).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("Context: notes.txt\nhello"));
    QCOMPARE(content.at(1).toObject().value(QStringLiteral("source")).toObject(),
             (QJsonObject{{QStringLiteral("type"), QStringLiteral("base64")},
                          {QStringLiteral("media_type"), QStringLiteral("image/png")},
                          {QStringLiteral("data"), QStringLiteral("iVBORw0KGgo=")}}));
    QCOMPARE(content.at(2).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("document"));
    QCOMPARE(content.at(2)
                 .toObject()
                 .value(QStringLiteral("source"))
                 .toObject()
                 .value(QStringLiteral("media_type"))
                 .toString(),
             QStringLiteral("application/pdf"));
    QCOMPARE(content.at(3).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("What time is it?"));

    request.attachments = {{.type = sak::ai::OpenAIInputAttachment::Type::File,
                            .label = {},
                            .text = {},
                            .image_url = {},
                            .filename = QStringLiteral("report.docx"),
                            .file_data = QStringLiteral("UEsDBA==")}};
    const auto docx = encodeFor(request);
    QVERIFY(!docx);
    QCOMPARE(docx.error(),
             QStringLiteral("report.docx cannot be sent: Anthropic takes PDF documents only"));
    request.attachments = {{.type = sak::ai::OpenAIInputAttachment::Type::Image,
                            .label = QStringLiteral("shot.bmp"),
                            .text = {},
                            .image_url = QStringLiteral("data:image/bmp;base64,Qk0="),
                            .filename = {},
                            .file_data = {}}};
    const auto bmp = encodeFor(request);
    QVERIFY(!bmp);
    QCOMPARE(bmp.error(),
             QStringLiteral("shot.bmp cannot be sent: Anthropic takes JPEG, PNG, GIF or WebP "
                            "images"));
}

void AiModelWireAnthropicTests::wireRefusesWhatAnthropicDoesNotTake() {
    OpenAIResponseRequest request = simpleRequest(kHaiku);
    request.previous_response_id = QStringLiteral("msg_1");
    QVERIFY(!encodeFor(request));
    request.previous_response_id.clear();
    request.enable_web_search = true;
    const auto search = encodeFor(request);
    QVERIFY(!search);
    QCOMPARE(search.error(), QStringLiteral("Web search is not available with Anthropic"));
    request.enable_web_search = false;
    QVERIFY(!AnthropicWire().encode(request, *anthropicRow(), QStringLiteral(" "), {}));
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY(
        !AnthropicWire().encode(request, *registry->vendor(QStringLiteral("openai")), kHaiku, {}));
    ModelVendorPreset unversioned = *anthropicRow();
    unversioned.row.remove(QStringLiteral("anthropic_version"));
    const auto no_version = AnthropicWire().encode(request, unversioned, kHaiku, {});
    QVERIFY(!no_version);
    QCOMPARE(no_version.error(), QStringLiteral("Vendor anthropic names no Anthropic API version"));
}

// live-04-tool-call is S.A.K.'s own live call (claude-haiku-5-5 through S.A.K.'s tool list,
// 2026-11-19); 06 is prior research's thinking capture, which no live call has replaced.
void AiModelWireAnthropicTests::recordedToolCallsDecode() {
    struct Expected {
        const char* step;
        const char* name;
        const char* arguments;
    };
    const Expected cases[] = {
        {"live-04-tool-call", "sak_session_search", R"({"max_results":5,"query":"saklive"})"},
        {"06-thinking-tool-call-stream", "get_time", R"({"timezone":"UTC"})"},
    };
    for (const Expected& expected : cases) {
        const auto replay = replayStep(QString::fromLatin1(expected.step));
        QVERIFY2(replay.result,
                 qPrintable(QString::fromLatin1(expected.step) + QLatin1Char(' ') +
                            errorOf(replay)));
        QCOMPARE(replay.result->function_calls.size(), 1);
        const sak::ai::OpenAIFunctionCall& call = replay.result->function_calls.first();
        QVERIFY(call.call_id.startsWith(QStringLiteral("toolu_")));
        QCOMPARE(call.name, QString::fromLatin1(expected.name));
        QCOMPARE(call.arguments_json, QString::fromLatin1(expected.arguments));
        QVERIFY(replay.result->id.startsWith(QStringLiteral("msg_")));
        QVERIFY(replay.deltas.isEmpty());
    }
    // The live call wrote S.A.K.'s 5,205-token prefix to the cache: written input counts as input.
    const auto plain = replayStep(QStringLiteral("live-04-tool-call"));
    QCOMPARE(plain.result->function_calls.first().call_id,
             QStringLiteral("toolu_01Ldgmpah6SWgtMw7aJg1WKv"));
    QCOMPARE(plain.result->usage.input_tokens, qint64{4 + 5205});
    QCOMPARE(plain.result->usage.cache_write_tokens, qint64{5205});
    QCOMPARE(plain.result->usage.output_tokens, qint64{73});
    QCOMPARE(plain.result->usage.total_tokens, qint64{4 + 5205 + 73});
}

void AiModelWireAnthropicTests::recordedAnswersDecodeWithTheirUsageAndCache() {
    // The live continuation read the prefix the call wrote and wrote its own 89 tokens.
    const auto answer = replayStep(QStringLiteral("live-05-tool-result"));
    QVERIFY2(answer.result, qPrintable(errorOf(answer)));
    QCOMPARE(answer.result->output_text, QStringLiteral("PEREGRINE"));
    QCOMPARE(answer.deltas.join(QString()), answer.result->output_text);
    QVERIFY(answer.result->function_calls.isEmpty());
    QCOMPARE(answer.result->usage.input_tokens, qint64{2 + 5205 + 89});
    QCOMPARE(answer.result->usage.cached_input_tokens, qint64{5205});
    QCOMPARE(answer.result->usage.cache_write_tokens, qint64{89});
    QCOMPARE(answer.result->usage.output_tokens, qint64{9});
    const auto streamed = replayStep(QStringLiteral("live-03-streamed-answer"));
    QVERIFY2(streamed.result, qPrintable(errorOf(streamed)));
    QCOMPARE(streamed.result->output_text, QStringLiteral("SAKLIVE"));
    QCOMPARE(streamed.result->usage.input_tokens, qint64{57});
    // Call 1 wrote the prefix to the cache, call 2 read it: both count as input.
    const auto written = replayStep(QStringLiteral("08-cache-call-1"));
    QVERIFY2(written.result, qPrintable(errorOf(written)));
    QCOMPARE(written.result->output_text, QStringLiteral("OK"));
    QCOMPARE(written.result->usage.input_tokens, qint64{16 + 1925});
    QCOMPARE(written.result->usage.cache_write_tokens, qint64{1925});
    QCOMPARE(written.result->usage.cached_input_tokens, qint64{0});
    QCOMPARE(written.result->usage.output_tokens, qint64{4});
    const auto read = replayStep(QStringLiteral("09-cache-call-2"));
    QVERIFY2(read.result, qPrintable(errorOf(read)));
    QCOMPARE(read.result->usage.input_tokens, qint64{16 + 1925});
    QCOMPARE(read.result->usage.cached_input_tokens, qint64{1925});
    QCOMPARE(read.result->usage.cache_write_tokens, qint64{0});
    // Thinking tokens are the answer's reasoning (riddle: 68 of 125 output tokens).
    const auto thought = replayStep(QStringLiteral("11-thinking-riddle-tool-call"));
    QVERIFY2(thought.result, qPrintable(errorOf(thought)));
    QCOMPARE(thought.result->usage.reasoning_tokens, qint64{68});
    QCOMPARE(thought.result->usage.output_tokens, qint64{125});
    // A count that is not one leaves the usage unknown, never a guessed number.
    const auto bad =
        replayEvents(changedEvents(QStringLiteral("live-05-tool-result"), [](QJsonObject* data) {
            if (typeOf(*data) == QLatin1String("message_delta")) {
                QJsonObject usage = data->value(QStringLiteral("usage")).toObject();
                usage.insert(QStringLiteral("cache_read_input_tokens"), -1);
                data->insert(QStringLiteral("usage"), usage);
            }
        }));
    QVERIFY2(bad.result, qPrintable(errorOf(bad)));
    QCOMPARE(bad.result->usage.total_tokens, qint64{0});
}

void AiModelWireAnthropicTests::recordedErrorIsReadAsItsMessage() {
    const QJsonObject capture = sak::test::vendorCapture(kVendor,
                                                         QStringLiteral("live-02-invalid-model"));
    QCOMPARE(sak::test::captureResponse(capture).value(QStringLiteral("status")).toInt(), 404);
    QCOMPARE(AnthropicWire().decodeApiError(sak::test::captureBody(capture)),
             QStringLiteral("not_found_error: model: sak-live-no-such-model"));
    QVERIFY(!AnthropicWire().decode(sak::test::captureBody(capture)));
}

void AiModelWireAnthropicTests::callMissingItsIdOrNamePoisonsTheBatch() {
    const QString poisoned =
        QStringLiteral("The model's response contained a function call missing its id or name");
    for (const char* field : {"id", "name"}) {
        const auto replay = replayEvents(
            changedEvents(QStringLiteral("live-04-tool-call"), [field](QJsonObject* data) {
                if (typeOf(*data) == QLatin1String("content_block_start")) {
                    QJsonObject block = data->value(QStringLiteral("content_block")).toObject();
                    block.remove(QString::fromLatin1(field));
                    data->insert(QStringLiteral("content_block"), block);
                }
            }));
        QCOMPARE(errorOf(replay), poisoned);
    }
}

void AiModelWireAnthropicTests::malformedInputIsRefused() {
    const auto replay =
        replayEvents(changedEvents(QStringLiteral("live-04-tool-call"), [](QJsonObject* data) {
            QJsonObject delta = data->value(QStringLiteral("delta")).toObject();
            if (delta.value(QStringLiteral("partial_json")).toString() ==
                QStringLiteral("\": 5}")) {
                delta.insert(QStringLiteral("partial_json"), QStringLiteral("\": 5"));
                data->insert(QStringLiteral("delta"), delta);
            }
        }));
    QCOMPARE(errorOf(replay),
             QStringLiteral("The model's response contained a function call whose arguments are "
                            "not a JSON object"));
}

void AiModelWireAnthropicTests::stopReasonsThatDidNotCompleteAreRefused() {
    const QString step = QStringLiteral("live-05-tool-result");
    QCOMPARE(errorOf(replayEvents(changedEvents(step, stopReason(QStringLiteral("max_tokens"))))),
             QStringLiteral("The model's answer was cut off at its output limit"));
    QCOMPARE(errorOf(replayEvents(changedEvents(step, stopReason(QStringLiteral("refusal"))))),
             QStringLiteral("The model declined to answer (stop_reason: refusal)"));
    QCOMPARE(errorOf(replayEvents(changedEvents(step, stopReason(QStringLiteral("pause_turn"))))),
             QStringLiteral("The model's response did not complete (stop_reason: pause_turn)"));
    QCOMPARE(errorOf(replayEvents(changedEvents(step, stopReason(QJsonValue(QJsonValue::Null))))),
             QStringLiteral("The model's response ended before it completed"));
    QCOMPARE(errorOf(replayEvents(changedEvents(step, stopReason(QStringLiteral("tool_use"))))),
             QStringLiteral("The model said it called a tool but sent no call"));
    QCOMPARE(errorOf(
                 replayEvents(changedEvents(step, stopReason(QStringLiteral("stop_sequence"))))),
             QString());
}

void AiModelWireAnthropicTests::streamErrorsAndBrokenEventsAreRefused() {
    const QJsonArray recorded = events(QStringLiteral("live-05-tool-result"));
    QJsonArray with_error = recorded;
    with_error.insert(
        3,
        streamEvent(
            QJsonObject{{QStringLiteral("type"), QStringLiteral("error")},
                        {QStringLiteral("error"),
                         QJsonObject{{QStringLiteral("type"), QStringLiteral("overloaded_error")},
                                     {QStringLiteral("message"), QStringLiteral("Overloaded")}}}}));
    QCOMPARE(errorOf(replayEvents(with_error)),
             QStringLiteral("The model's stream reported an error: overloaded_error: Overloaded"));

    QJsonArray not_json = recorded;
    not_json.insert(3, QJsonObject{{QStringLiteral("data"), QStringLiteral("{not json")}});
    QCOMPARE(errorOf(replayEvents(not_json)),
             QStringLiteral("The model's stream event is not JSON"));

    QJsonArray after_stop = recorded;
    after_stop.append(streamEvent(QJsonObject{{QStringLiteral("type"), QStringLiteral("ping")}}));
    QCOMPARE(errorOf(replayEvents(after_stop)),
             QStringLiteral("The model's stream continued after its final event"));

    QJsonArray stray = recorded;
    stray.insert(
        3,
        streamEvent(QJsonObject{{QStringLiteral("type"), QStringLiteral("content_block_delta")},
                                {QStringLiteral("index"), 7},
                                {QStringLiteral("delta"),
                                 QJsonObject{{QStringLiteral("type"), QStringLiteral("text_delta")},
                                             {QStringLiteral("text"), QStringLiteral("x")}}}}));
    QCOMPARE(errorOf(replayEvents(stray)),
             QStringLiteral("The model's stream continued a block it had not begun"));

    QJsonArray cut = recorded;
    cut.removeLast();  // no message_stop
    QCOMPARE(errorOf(replayEvents(cut)),
             QStringLiteral("The model's response ended before it completed"));

    // An event type or a delta type Anthropic adds later is passed over.
    QJsonArray later = recorded;
    later.insert(
        3, streamEvent(QJsonObject{{QStringLiteral("type"), QStringLiteral("future_event")}}));
    later.insert(4,
                 streamEvent(QJsonObject{
                     {QStringLiteral("type"), QStringLiteral("content_block_delta")},
                     {QStringLiteral("index"), 0},
                     {QStringLiteral("delta"),
                      QJsonObject{{QStringLiteral("type"), QStringLiteral("citations_delta")}}}}));
    QCOMPARE(errorOf(replayEvents(later)), QString());
}

void AiModelWireAnthropicTests::wholeBodyMessageDecodesUnderTheSameRules() {
    const QByteArray message = QByteArrayLiteral(
        R"({"id":"msg_1","type":"message","role":"assistant","content":[{"type":"text",)"
        R"("text":"Checking."},{"type":"tool_use","id":"toolu_1","name":"get_time",)"
        R"("input":{"timezone":"UTC"}}],"stop_reason":"tool_use","usage":{"input_tokens":10,)"
        R"("output_tokens":3,"cache_read_input_tokens":4}})");
    const auto decoded = AnthropicWire().decode(message);
    QVERIFY2(decoded, qPrintable(decoded ? QString() : decoded.error()));
    QCOMPARE(decoded->id, QStringLiteral("msg_1"));
    QCOMPARE(decoded->output_text, QStringLiteral("Checking."));
    QCOMPARE(decoded->function_calls.size(), 1);
    QCOMPARE(decoded->function_calls.at(0).arguments_json, QStringLiteral(R"({"timezone":"UTC"})"));
    QCOMPARE(decoded->usage.input_tokens, qint64{14});
    QCOMPARE(decoded->usage.cached_input_tokens, qint64{4});
    QByteArray cut = message;
    cut.replace(R"("stop_reason":"tool_use")", R"("stop_reason":"max_tokens")");
    QVERIFY(!AnthropicWire().decode(cut));
    QByteArray nameless = message;
    nameless.replace(R"("name":"get_time",)", "");
    QVERIFY(!AnthropicWire().decode(nameless));
}

void AiModelWireAnthropicTests::modelListIsAskedWithTheVersionAndItsFactsAreRead() {
    const ModelVendorPreset* vendor = anthropicRow();
    QVERIFY(vendor != nullptr);
    const sak::ai::ModelWireHttpRequest list = AnthropicWire().encodeModelsList(*vendor);
    QCOMPARE(list.method, QByteArrayLiteral("GET"));
    QCOMPARE(list.path, QStringLiteral("/v1/models?limit=1000"));
    QVERIFY(list.headers.contains(
        std::pair{QByteArrayLiteral("anthropic-version"), QByteArrayLiteral("2023-06-01")}));
    // The live list (live-01-models-list, whole: 15 models, answered to x-api-key).
    const QJsonArray sample =
        sak::test::captureResponse(
            sak::test::vendorCapture(kVendor, QStringLiteral("live-01-models-list")))
            .value(QStringLiteral("body"))
            .toObject()
            .value(QStringLiteral("data"))
            .toArray();
    QCOMPARE(sample.size(), 15);
    const QByteArray body = QJsonDocument(QJsonObject{{QStringLiteral("data"), sample},
                                                      {QStringLiteral("has_more"), false}})
                                .toJson();
    const auto models = AnthropicWire().decodeModelsList(body);
    QVERIFY2(models, qPrintable(models ? QString() : models.error()));
    QVERIFY(models->contains(kSonnet));
    QVERIFY(models->contains(kHaiku));
    const QByteArray more = QJsonDocument(QJsonObject{{QStringLiteral("data"), sample},
                                                      {QStringLiteral("has_more"), true}})
                                .toJson();
    QVERIFY(!AnthropicWire().decodeModelsList(more));
    // An entry's own facts: window, output limit, image and PDF input, the efforts it supports.
    for (const QJsonValue& value : sample) {
        const auto record = sak::ai::ModelCapabilityRecord::fromModelsListEntry(*vendor,
                                                                                value.toObject());
        if (record.model_id == kSonnet) {
            QCOMPARE(*record.context_window.value, qint64{1'000'000});
            QCOMPARE(*record.max_output_tokens.value, qint64{128'000});
            QCOMPARE(record.image_input.state, sak::ai::CapabilityState::Yes);
            QCOMPARE(record.pdf_input.state, sak::ai::CapabilityState::Yes);
            QCOMPARE(*record.effort_levels.value,
                     (QStringList{QStringLiteral("high"),
                                  QStringLiteral("low"),
                                  QStringLiteral("max"),
                                  QStringLiteral("medium"),
                                  QStringLiteral("xhigh")}));
            QCOMPARE(record.effort_levels.source, sak::ai::CapabilitySource::ModelsList);
        }
        if (record.model_id == kHaiku) {
            QCOMPARE(*record.context_window.value, qint64{200'000});
            QCOMPARE(*record.max_output_tokens.value, qint64{64'000});
            QVERIFY(record.effort_levels.value.has_value());
            QVERIFY(record.effort_levels.value->isEmpty());  // effort not supported
        }
    }
}

// ModelClient against a loopback server standing in for Anthropic (its row, at the server's
// origin): the key in x-api-key and nowhere else, the version header, the Messages body, and the
// recorded call handed on only from the finished stream.
void AiModelWireAnthropicTests::modelClientRunsAToolTurnWithTheKeyInItsOwnHeader() {
    const QByteArray stream =
        sak::test::captureStreamBytes(events(QStringLiteral("live-04-tool-call")));
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({stream.toStdString()})});
    QVERIFY(server.listening());
    const auto vendors = sak::test::catalogueWithVendorAt(kVendor, server.origin());
    QVERIFY2(vendors, qPrintable(vendors ? QString() : vendors.error()));
    auto credentials = std::make_shared<sak::ai::ModelCredentialSource>();
    const QString key = QStringLiteral("sk-ant-test-") + QString(24, QLatin1Char('k'));
    QVERIFY(credentials->setApiKey(kVendor, key));
    sak::ai::ModelClient client(credentials, &*vendors);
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
    OpenAIResponseRequest request = simpleRequest(kHaiku);
    request.enable_local_tools = true;
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral("; "))));
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.first().function_calls.size(), 1);
    QCOMPARE(server.requests().size(), size_t{1});
    const std::string sent = lower(server.requests().front());
    QVERIFY(sent.starts_with("post /v1/messages http/1.1"));
    QVERIFY(sent.find("x-api-key: " + lower(key.toStdString())) != std::string::npos);
    QVERIFY(sent.find("authorization:") == std::string::npos);
    QVERIFY(sent.find("anthropic-version: 2023-06-01") != std::string::npos);
    QVERIFY(sent.find(R"("disable_parallel_tool_use":true)") != std::string::npos);
}

// Plan 4.6: 529 overloaded_error is retried, at most twice (three requests); a third 529 is the
// answer, with Anthropic's message.
void AiModelWireAnthropicTests::overloadedIsRetriedAtMostTwice() {
    const std::string overloaded =
        R"({"type":"error","error":{"type":"overloaded_error","message":"Overloaded"}})";
    const QByteArray stream =
        sak::test::captureStreamBytes(events(QStringLiteral("live-05-tool-result")));
    const auto run = [&](std::vector<sak::test::LoopbackHttpReply> replies,
                         QStringList* failed,
                         size_t* requests) {
        sak::test::ScriptedLoopbackHttpServer server(std::move(replies));
        const auto vendors = sak::test::catalogueWithVendorAt(kVendor, server.origin());
        auto credentials = std::make_shared<sak::ai::ModelCredentialSource>();
        (void)credentials->setApiKey(kVendor, sak::test::loopTestKey());
        sak::ai::ModelClient client(credentials, &*vendors);
        int ready = 0;
        QObject::connect(&client,
                         &sak::ai::ModelClient::responseReady,
                         [&ready](const sak::ai::OpenAIResponseResult&) { ++ready; });
        QObject::connect(&client,
                         &sak::ai::ModelClient::requestFailed,
                         [failed](const QString& error) { failed->append(error); });
        client.createResponse(simpleRequest(kHaiku));
        const bool done = QTest::qWaitFor([&client]() { return !client.isBusy(); }, 30'000);
        *requests = server.requests().size();
        return done ? ready : -1;
    };
    QStringList failed;
    size_t requests = 0;
    QCOMPARE(run({sak::test::jsonReply(529, overloaded),
                  sak::test::jsonReply(529, overloaded),
                  sak::test::sseReply({stream.toStdString()})},
                 &failed,
                 &requests),
             1);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral("; "))));
    QCOMPARE(requests, size_t{3});
    failed.clear();
    QCOMPARE(run({sak::test::jsonReply(529, overloaded),
                  sak::test::jsonReply(529, overloaded),
                  sak::test::jsonReply(529, overloaded),
                  sak::test::sseReply({stream.toStdString()})},
                 &failed,
                 &requests),
             0);
    QCOMPARE(requests, size_t{3});
    QCOMPARE(failed, QStringList{QStringLiteral("overloaded_error: Overloaded")});
}

// The turn engine's one continuation (plan 0.3): an assembler opted in takes a reply cut off at
// its output limit as the text so far, with output_limited set and every tool call dropped; one
// not opted in (every other caller) refuses it exactly as before; a complete reply is never
// output_limited.
void AiModelWireAnthropicTests::outputLimitedReplyIsPartialTextOnlyWhenOptedIn() {
    const QString step = QStringLiteral("live-04-tool-call");
    const auto whole = replayStep(step);
    QVERIFY2(whole.result, qPrintable(errorOf(whole)));
    QVERIFY(!whole.result->function_calls.isEmpty());  // the call the cut reply must drop
    QVERIFY(!whole.result->output_limited);
    const QByteArray cut = sak::test::captureStreamBytes(
        changedEvents(step, stopReason(QStringLiteral("max_tokens"))));
    QCOMPARE(errorOf(sak::test::replayStream(AnthropicWire(), cut)),
             QStringLiteral("The model's answer was cut off at its output limit"));
    const auto partial = sak::test::replayStream(AnthropicWire(), cut, true);
    QVERIFY2(partial.result, qPrintable(errorOf(partial)));
    QVERIFY(partial.result->output_limited);
    QVERIFY(partial.result->function_calls.isEmpty());
    QCOMPARE(partial.result->output_text, whole.result->output_text);
    const auto complete =
        sak::test::replayStream(AnthropicWire(), sak::test::captureStreamBytes(events(step)), true);
    QVERIFY(complete.result && !complete.result->output_limited);
    QVERIFY(!complete.result->function_calls.isEmpty());
}

// The session tools are offered without the local tools (Chat and Research, owner 2026-11-27):
// exactly the session list, in this wire's form; with the flag off, no tool list at all.
void AiModelWireAnthropicTests::sessionToolsAreOfferedWithoutLocalTools() {
    OpenAIResponseRequest request = simpleRequest(kHaiku);
    request.enable_session_tools = true;
    request.session_tool_definitions = {fakeSessionTool()};
    const QJsonArray tools = bodyOf(request).value(QStringLiteral("tools")).toArray();
    QCOMPARE(tools.size(), qsizetype{1});
    QCOMPARE(tools.at(0).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("ask_user"));
    request.enable_session_tools = false;
    QVERIFY(!bodyOf(request).contains(QStringLiteral("tools")));
}

QTEST_GUILESS_MAIN(AiModelWireAnthropicTests)
#include "test_ai_model_wire_anthropic.moc"
