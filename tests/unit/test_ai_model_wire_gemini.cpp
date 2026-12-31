// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_gemini.cpp
/// @brief The Gemini generateContent wire: request bytes, recorded streams, fail-closed rules.
///
/// Contract tests, no live call. The fixtures under tests/fixtures/ai_vendors/gemini are S.A.K.'s
/// own live runs: live-* run 20261119-181426 (the model list, the invalid model's error and
/// Google's refusal of gemini-2.5-flash-lite to a new key), live3-* run 20261119-192155 on
/// gemini-3.1-flash-lite (the streamed answer, the tool call and its result); and prior research's
/// recorded, redacted cache calls (04, 05: 2026-10-04, gemini-3.5-flash-lite). Each is replayed
/// as the bytes the server sent, a few at a time, through the SSE decoder and the wire. Each
/// fail-closed rule is checked by changing one thing in a real capture. ModelClient runs end to end
/// against a loopback server.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_gemini.h"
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

using sak::ai::GeminiWire;
using sak::ai::ModelVendorPreset;
using sak::ai::OpenAIHistoryItem;
using sak::ai::OpenAIResponseRequest;

namespace {

const QString kVendor = QStringLiteral("gemini");
const QString kModel = QStringLiteral("gemini-3.5-flash-lite");

const ModelVendorPreset* row(const QString& id = kVendor) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(id) : nullptr;
}

OpenAIResponseRequest simpleRequest(const QString& model = kModel) {
    OpenAIResponseRequest request;
    request.vendor_id = kVendor;
    request.model = model;
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("What time is it?");
    return request;
}

std::expected<sak::ai::ModelWireHttpRequest, QString> encodeFor(
    const OpenAIResponseRequest& request, bool stream = true) {
    const ModelVendorPreset* vendor = row();
    if (vendor == nullptr) {
        return std::unexpected(QStringLiteral("TEST: no gemini row"));
    }
    return GeminiWire().encode(request, *vendor, request.model, {.stream = stream});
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

/// Applies @p change to the first candidate of @p data.
void changeCandidate(QJsonObject* data, const std::function<void(QJsonObject*)>& change) {
    QJsonArray candidates = data->value(QStringLiteral("candidates")).toArray();
    if (candidates.isEmpty()) {
        return;
    }
    QJsonObject candidate = candidates.at(0).toObject();
    change(&candidate);
    candidates.replace(0, candidate);
    data->insert(QStringLiteral("candidates"), candidates);
}

/// Applies @p change to every functionCall part of @p data.
void changeCalls(QJsonObject* data, const std::function<void(QJsonObject*)>& change) {
    changeCandidate(data, [&change](QJsonObject* candidate) {
        QJsonObject content = candidate->value(QStringLiteral("content")).toObject();
        QJsonArray parts = content.value(QStringLiteral("parts")).toArray();
        for (qsizetype index = 0; index < parts.size(); ++index) {
            QJsonObject part = parts.at(index).toObject();
            if (part.contains(QStringLiteral("functionCall"))) {
                QJsonObject call = part.value(QStringLiteral("functionCall")).toObject();
                change(&call);
                part.insert(QStringLiteral("functionCall"), call);
                parts.replace(index, part);
            }
        }
        content.insert(QStringLiteral("parts"), parts);
        candidate->insert(QStringLiteral("content"), content);
    });
}

/// Sets the finishReason of every candidate that has one.
std::function<void(QJsonObject*)> finishReason(const QJsonValue& reason) {
    return [reason](QJsonObject* data) {
        changeCandidate(data, [&reason](QJsonObject* candidate) {
            if (candidate->contains(QStringLiteral("finishReason"))) {
                if (reason.isUndefined()) {
                    candidate->remove(QStringLiteral("finishReason"));
                } else {
                    candidate->insert(QStringLiteral("finishReason"), reason);
                }
            }
        });
    };
}

sak::test::WireReplay replayEvents(const QJsonArray& stream) {
    return sak::test::replayStream(GeminiWire(), sak::test::captureStreamBytes(stream));
}

sak::test::WireReplay replayStep(const QString& step) {
    return sak::test::replayCapture(GeminiWire(), kVendor, step);
}

QString errorOf(const sak::test::WireReplay& replay) {
    return replay.result ? QString() : replay.result.error();
}

/// The recorded tool-call stream with a second call (no id, no signature) after the first.
QJsonArray twoCallEvents() {
    return changedEvents(QStringLiteral("live3-04-tool-call"), [](QJsonObject* data) {
        changeCandidate(data, [](QJsonObject* candidate) {
            QJsonObject content = candidate->value(QStringLiteral("content")).toObject();
            QJsonArray parts = content.value(QStringLiteral("parts")).toArray();
            if (parts.isEmpty() ||
                !parts.at(0).toObject().contains(QStringLiteral("functionCall"))) {
                return;
            }
            parts.append(QJsonObject{
                {QStringLiteral("functionCall"),
                 QJsonObject{{QStringLiteral("name"), QStringLiteral("get_date")},
                             {QStringLiteral("args"),
                              QJsonObject{{QStringLiteral("format"), QStringLiteral("iso")}}}}}});
            content.insert(QStringLiteral("parts"), parts);
            candidate->insert(QStringLiteral("content"), content);
        });
    });
}

/// True when @p node, or any node below it, has the key @p key.
bool hasKeyAnywhere(const QJsonValue& node, const QString& key) {
    if (node.isArray()) {
        for (const QJsonValue& entry : node.toArray()) {
            if (hasKeyAnywhere(entry, key)) {
                return true;
            }
        }
        return false;
    }
    const QJsonObject object = node.toObject();
    if (object.contains(key)) {
        return true;
    }
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (hasKeyAnywhere(it.value(), key)) {
            return true;
        }
    }
    return false;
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

class AiModelWireGeminiTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sessionToolsAreOfferedWithoutLocalTools();
    void outputLimitedReplyIsPartialTextOnlyWhenOptedIn();
    void rowIsAnApiKeyVendorWithItsTerms();
    void requestIsTheGoldenBytesAndPath();
    void thinkingLevelIsSentOnlyForAModelWhoseEffortsAreKnown();
    void toolsAreDeclaredInGeminisSchemaSubset();
    void historyReplaysWithItsSignaturesAndNamedResults();
    void aCallWithoutItsSignatureTakesGeminisDocumentedValue();
    void attachmentsAreInlineData();
    void modelNameCannotChangeTheAddress();
    void wireRefusesWhatGeminiDoesNotTake();
    void recordedToolCallDecodes();
    void aResponseWithSeveralCallsKeepsThemInOrder();
    void recordedAnswersDecodeWithTheirUsageAndCache();
    void recordedErrorIsReadAsItsMessage();
    void callMissingItsNameOrWithBadArgumentsPoisonsTheBatch();
    void finishReasonsThatDidNotCompleteAreRefused();
    void streamErrorsAndBrokenEventsAreRefused();
    void wholeBodyAnswerDecodesUnderTheSameRules();
    void modelListKeepsTheGenerateContentModelsAndTheirLimits();
    void modelClientRunsAToolTurnWithTheKeyInItsOwnHeader();
};

void AiModelWireGeminiTests::rowIsAnApiKeyVendorWithItsTerms() {
    const ModelVendorPreset* vendor = row();
    QVERIFY(vendor != nullptr);
    QCOMPARE(vendor->family, sak::ai::ModelWireFamily::Gemini);
    QCOMPARE(vendor->auth_methods, QStringList{QStringLiteral("api_key")});
    QCOMPARE(vendor->auth_header, sak::ai::ModelAuthHeader::XGoogApiKey);
    QVERIFY(vendor->fixture);
    QVERIFY(!vendor->terms.isEmpty());
    // Plan 3.1: Google consumer sign-in and Gemini CLI's OAuth are refused, with Google's sentence.
    QVERIFY(vendor->terms.first().quote.contains(
        QStringLiteral("Directly accessing the services powering Gemini CLI")));
    QCOMPARE(vendor->terms.first().checked, QStringLiteral("2026-11-16"));
    const std::unique_ptr<sak::ai::IModelWire> wire = sak::ai::modelWireFor(vendor->family);
    QVERIFY(wire != nullptr);
    QCOMPARE(wire->family(), sak::ai::ModelWireFamily::Gemini);
    // Vertex is the same family with its own origin (P5): until it names its path it is refused.
    const ModelVendorPreset* vertex = row(QStringLiteral("vertex"));
    QVERIFY(vertex != nullptr);
    const auto refused = GeminiWire().encode(simpleRequest(), *vertex, kModel, {});
    QVERIFY(!refused);
    QCOMPARE(refused.error(), QStringLiteral("Vendor vertex names no generateContent path"));
}

void AiModelWireGeminiTests::requestIsTheGoldenBytesAndPath() {
    OpenAIResponseRequest request = simpleRequest();
    request.prompt_cache_key = QStringLiteral("sak-session");  // a Responses field; never sent
    request.safety_identifier = QStringLiteral("hash");
    request.truncation = QStringLiteral("disabled");
    const auto http = encodeFor(request);
    QVERIFY2(http, qPrintable(http ? QString() : http.error()));
    QCOMPARE(http->method, QByteArrayLiteral("POST"));
    QCOMPARE(http->path,
             QStringLiteral("/v1beta/models/gemini-3.5-flash-lite:streamGenerateContent?alt=sse"));
    QCOMPARE(http->body,
             QByteArrayLiteral(R"({"contents":[{"parts":[{"text":"What time is it?"}],)"
                               R"("role":"user"}],"systemInstruction":{"parts":[{"text":)"
                               R"("Be brief."}]}})"));
    const QList<std::pair<QByteArray, QByteArray>> headers{
        {"Content-Type", "application/json"},
        {"Accept", "text/event-stream"},
    };
    QVERIFY(http->headers == headers);
    const auto whole = encodeFor(request, false);
    QVERIFY(whole);
    QCOMPARE(whole->path, QStringLiteral("/v1beta/models/gemini-3.5-flash-lite:generateContent"));
    request.max_output_tokens = 1024;
    QCOMPARE(bodyOf(request).value(QStringLiteral("generationConfig")).toObject(),
             (QJsonObject{{QStringLiteral("maxOutputTokens"), 1024}}));
}

void AiModelWireGeminiTests::thinkingLevelIsSentOnlyForAModelWhoseEffortsAreKnown() {
    OpenAIResponseRequest request = simpleRequest();
    request.reasoning_effort = QStringLiteral("Low");
    // The captured form (04-cache-call-1): thinkingConfig with the level.
    QCOMPARE(
        bodyOf(request).value(QStringLiteral("generationConfig")).toObject(),
        (QJsonObject{{QStringLiteral("thinkingConfig"),
                      QJsonObject{{QStringLiteral("thinkingLevel"), QStringLiteral("low")}}}}));
    // Gemini 2.5 thinks by a budget (models.dev lists no effort levels): no level is sent.
    request.model = QStringLiteral("gemini-2.5-flash");
    QVERIFY(!bodyOf(request).contains(QStringLiteral("generationConfig")));
    // An effort that is not one of Gemini's levels, or one the model does not list, sends none.
    request.model = kModel;
    for (const char* effort : {"none", "xhigh", "max", ""}) {
        request.reasoning_effort = QString::fromLatin1(effort);
        QVERIFY2(!bodyOf(request).contains(QStringLiteral("generationConfig")), effort);
    }
    request.model = QStringLiteral("gemini-3.1-pro-preview");  // low, medium and high only
    request.reasoning_effort = QStringLiteral("minimal");
    QVERIFY(!bodyOf(request).contains(QStringLiteral("generationConfig")));
}

void AiModelWireGeminiTests::toolsAreDeclaredInGeminisSchemaSubset() {
    OpenAIResponseRequest request = simpleRequest();
    request.enable_local_tools = true;
    const QJsonObject body = bodyOf(request);
    const QJsonArray tools = body.value(QStringLiteral("tools")).toArray();
    QCOMPARE(tools.size(), 1);
    const QJsonArray declarations =
        tools.at(0).toObject().value(QStringLiteral("functionDeclarations")).toArray();
    QVERIFY(!declarations.isEmpty());
    for (const QJsonValue& value : declarations) {
        const QJsonObject declaration = value.toObject();
        QVERIFY(!declaration.value(QStringLiteral("name")).toString().isEmpty());
        QVERIFY(declaration.value(QStringLiteral("parameters")).isObject());
        QVERIFY(!hasKeyAnywhere(declaration, QStringLiteral("additionalProperties")));
        QVERIFY(!hasKeyAnywhere(declaration, QStringLiteral("strict")));
    }
    QCOMPARE(body.value(QStringLiteral("toolConfig")).toObject(),
             (QJsonObject{{QStringLiteral("functionCallingConfig"),
                           QJsonObject{{QStringLiteral("mode"), QStringLiteral("AUTO")}}}}));
    // The subset keeps Gemini's keys at every depth and drops the rest.
    const QJsonObject schema = QJsonDocument::fromJson(
                                   R"({"type":"object","additionalProperties":false,"$schema":"x",)"
                                   R"("properties":{"a":{"type":"array","items":{"type":"string",)"
                                   R"("enum":["x"],"pattern":"^x$","const":"x"}},"b":{"anyOf":[)"
                                   R"({"type":"integer","minimum":1,"exclusiveMinimum":0}]}},)"
                                   R"("required":["a"]})")
                                   .object();
    QCOMPARE(GeminiWire::parametersSubset(schema),
             QJsonDocument::fromJson(R"({"type":"object","properties":{"a":{"type":"array",)"
                                     R"("items":{"type":"string","enum":["x"],"pattern":"^x$"}},)"
                                     R"("b":{"anyOf":[{"type":"integer","minimum":1}]}},)"
                                     R"("required":["a"]})")
                 .object());
    request.enable_local_tools = false;  // an empty tool list is never sent
    QVERIFY(!bodyOf(request).contains(QStringLiteral("tools")));
    QVERIFY(!bodyOf(request).contains(QStringLiteral("toolConfig")));
}

// The recorded call (02) and its continuation (03): S.A.K. keeps the call's thought signature in
// the turn history and sends the call back with it, and the result names its function, as the
// recorded request did.
void AiModelWireGeminiTests::historyReplaysWithItsSignaturesAndNamedResults() {
    const auto call = replayStep(QStringLiteral("live3-04-tool-call"));
    QVERIFY2(call.result, qPrintable(errorOf(call)));
    QCOMPARE(call.result->reasoning_items.size(), 1);
    QVector<sak::ai::TurnItem> items = sak::ai::TurnHistoryStore::userTurn(
        QStringLiteral("Call the tool sak_session_search exactly once, with the query \"saklive\". "
                       "When its result comes back, reply with that result word only."),
        {});
    items += sak::ai::TurnHistoryStore::responseTurn(*call.result, kVendor, kModel);
    items += sak::ai::TurnHistoryStore::functionOutputs(
        {{.call_id = QStringLiteral("call_7119671973158421164"),
          .output = QStringLiteral("PEREGRINE")}});
    OpenAIResponseRequest request = simpleRequest();
    request.input.clear();
    request.history = sak::ai::TurnHistoryStore::replay(items, kVendor, kModel);
    const QJsonArray contents = bodyOf(request).value(QStringLiteral("contents")).toArray();
    const QJsonArray recorded = sak::test::vendorCapture(kVendor,
                                                         QStringLiteral("live3-05-tool-result"))
                                    .value(QStringLiteral("request"))
                                    .toObject()
                                    .value(QStringLiteral("body"))
                                    .toObject()
                                    .value(QStringLiteral("contents"))
                                    .toArray();
    QCOMPARE(contents.size(), 3);
    QCOMPARE(contents.at(0).toObject(), recorded.at(0).toObject());
    const QJsonObject model_turn = contents.at(1).toObject();
    QCOMPARE(model_turn.value(QStringLiteral("role")).toString(), QStringLiteral("model"));
    QCOMPARE(model_turn.value(QStringLiteral("parts")).toArray().at(0).toObject(),
             recorded.at(1).toObject().value(QStringLiteral("parts")).toArray().at(0).toObject());
    QCOMPARE(contents.at(2).toObject(), recorded.at(2).toObject());
}

// A call S.A.K. holds no signature for (another vendor's, kept across a switch) takes Gemini's
// documented value; a result that is not a JSON object goes as {"result": text}; a result with no
// call before it is refused.
void AiModelWireGeminiTests::aCallWithoutItsSignatureTakesGeminisDocumentedValue() {
    OpenAIResponseRequest request = simpleRequest();
    request.input.clear();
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
         .call_id = QStringLiteral("call_other"),
         .name = QStringLiteral("get_time"),
         .arguments_json = QStringLiteral("{}"),
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::FunctionOutput,
         .text = {},
         .call_id = QStringLiteral("call_other"),
         .name = {},
         .arguments_json = {},
         .output = QStringLiteral("noon"),
         .opaque = {}},
    };
    const QJsonArray foreign = bodyOf(request).value(QStringLiteral("contents")).toArray();
    QCOMPARE(foreign.at(1)
                 .toObject()
                 .value(QStringLiteral("parts"))
                 .toArray()
                 .at(0)
                 .toObject()
                 .value(QStringLiteral("thoughtSignature"))
                 .toString(),
             QString::fromLatin1(sak::ai::kGeminiSkipThoughtSignature));
    QCOMPARE(foreign.at(2)
                 .toObject()
                 .value(QStringLiteral("parts"))
                 .toArray()
                 .at(0)
                 .toObject()
                 .value(QStringLiteral("functionResponse"))
                 .toObject()
                 .value(QStringLiteral("response"))
                 .toObject(),
             (QJsonObject{{QStringLiteral("result"), QStringLiteral("noon")}}));
    request.function_outputs = {
        {.call_id = QStringLiteral("other"), .output = QStringLiteral("x")}};
    const auto orphan = encodeFor(request);
    QVERIFY(!orphan);
    QCOMPARE(orphan.error(),
             QStringLiteral("Tool result other does not follow its call in the history"));
}

void AiModelWireGeminiTests::attachmentsAreInlineData() {
    OpenAIResponseRequest request = simpleRequest();
    request.attachments = {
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
         .filename = QStringLiteral("report.pdf"),
         .file_data = QStringLiteral("JVBERi0xLjQ=")},
    };
    const QJsonArray parts = bodyOf(request)
                                 .value(QStringLiteral("contents"))
                                 .toArray()
                                 .at(0)
                                 .toObject()
                                 .value(QStringLiteral("parts"))
                                 .toArray();
    QCOMPARE(parts.size(), 3);
    QCOMPARE(
        parts.at(1).toObject(),
        (QJsonObject{{QStringLiteral("inlineData"),
                      QJsonObject{{QStringLiteral("mimeType"), QStringLiteral("image/png")},
                                  {QStringLiteral("data"), QStringLiteral("iVBORw0KGgo=")}}}}));
    QCOMPARE(parts.at(2)
                 .toObject()
                 .value(QStringLiteral("inlineData"))
                 .toObject()
                 .value(QStringLiteral("mimeType"))
                 .toString(),
             QStringLiteral("application/pdf"));
    request.attachments = {{.type = sak::ai::OpenAIInputAttachment::Type::File,
                            .label = {},
                            .text = {},
                            .image_url = {},
                            .filename = QStringLiteral("notes.docx"),
                            .file_data = QStringLiteral("UEsDBA==")}};
    QVERIFY(!encodeFor(request));
}

void AiModelWireGeminiTests::modelNameCannotChangeTheAddress() {
    for (const char* model : {"gemini/../tunedModels/x", "gemini-3:generateContent?x=1", "a b"}) {
        OpenAIResponseRequest request = simpleRequest(QString::fromLatin1(model));
        const auto http = encodeFor(request);
        QVERIFY2(!http, model);
        QVERIFY(http.error().contains(QStringLiteral("cannot be part of a Gemini address")));
    }
}

void AiModelWireGeminiTests::wireRefusesWhatGeminiDoesNotTake() {
    OpenAIResponseRequest request = simpleRequest();
    request.previous_response_id = QStringLiteral("r1");
    QVERIFY(!encodeFor(request));
    request.previous_response_id.clear();
    request.enable_web_search = true;
    const auto search = encodeFor(request);
    QVERIFY(!search);
    QCOMPARE(search.error(), QStringLiteral("Web search is not available with Google Gemini"));
    request.enable_web_search = false;
    QVERIFY(!GeminiWire().encode(request, *row(QStringLiteral("openai")), kModel, {}));
    QVERIFY(!GeminiWire().encode(request, *row(), QStringLiteral(" "), {}));
}

void AiModelWireGeminiTests::recordedToolCallDecodes() {
    const auto replay = replayStep(QStringLiteral("live3-04-tool-call"));
    QVERIFY2(replay.result, qPrintable(errorOf(replay)));
    QCOMPARE(replay.result->id, QStringLiteral("VUz_avmdKZibur8PtavQ2QQ"));
    QCOMPARE(replay.result->function_calls.size(), 1);
    const sak::ai::OpenAIFunctionCall& call = replay.result->function_calls.first();
    QCOMPARE(call.call_id, QStringLiteral("call_7119671973158421164"));
    QCOMPARE(call.name, QStringLiteral("sak_session_search"));
    QCOMPARE(call.arguments_json, QStringLiteral(R"({"max_results":1,"query":"saklive"})"));
    // Thinking is billed as output: 25 candidate and 107 thinking tokens.
    QCOMPARE(replay.result->usage.input_tokens, qint64{3223});
    QCOMPARE(replay.result->usage.output_tokens, qint64{25 + 107});
    QCOMPARE(replay.result->usage.reasoning_tokens, qint64{107});
    QCOMPARE(replay.result->usage.total_tokens, qint64{3355});
    // The call's thought signature is kept as Gemini's own reasoning item, keyed by the call.
    const QJsonObject reasoning = replay.result->reasoning_items.first();
    QCOMPARE(reasoning.value(QStringLiteral("format")).toString(), QStringLiteral("gemini"));
    QCOMPARE(reasoning.value(QStringLiteral("call_id")).toString(),
             QStringLiteral("call_7119671973158421164"));
    QVERIFY(reasoning.value(QStringLiteral("encrypted_content"))
                .toString()
                .startsWith(QStringLiteral("EvcECvQEAWkU")));
}

// Gemini cannot be told to call one tool at a time (plan 4.2): a response with two calls hands
// both on, in the order sent, for AiToolTurn to run one after the other. A call Gemini gave no id
// gets one made from the response's id and its place.
void AiModelWireGeminiTests::aResponseWithSeveralCallsKeepsThemInOrder() {
    const auto replay = replayEvents(twoCallEvents());
    QVERIFY2(replay.result, qPrintable(errorOf(replay)));
    QCOMPARE(replay.result->function_calls.size(), 2);
    QCOMPARE(replay.result->function_calls.at(0).name, QStringLiteral("sak_session_search"));
    QCOMPARE(replay.result->function_calls.at(1).name, QStringLiteral("get_date"));
    QCOMPARE(replay.result->function_calls.at(1).call_id,
             QStringLiteral("call_VUz_avmdKZibur8PtavQ2QQ_1"));
    QCOMPARE(replay.result->function_calls.at(1).arguments_json,
             QStringLiteral(R"({"format":"iso"})"));
    QCOMPARE(replay.result->reasoning_items.size(), 1);  // only the first call was signed
}

void AiModelWireGeminiTests::recordedAnswersDecodeWithTheirUsageAndCache() {
    const auto answer = replayStep(QStringLiteral("live3-05-tool-result"));
    QVERIFY2(answer.result, qPrintable(errorOf(answer)));
    QCOMPARE(answer.result->output_text, QStringLiteral("PEREGRINE"));
    QCOMPARE(answer.deltas.join(QString()), answer.result->output_text);
    QCOMPARE(answer.result->usage.input_tokens, qint64{3374});
    QCOMPARE(answer.result->usage.output_tokens, qint64{4 + 23});
    QCOMPARE(answer.result->usage.total_tokens, qint64{3401});
    // The live streamed answer: the marker, then an empty part holding only a thought signature.
    const auto marker = replayStep(QStringLiteral("live3-03-streamed-answer"));
    QVERIFY2(marker.result, qPrintable(errorOf(marker)));
    QCOMPARE(marker.result->output_text, QStringLiteral("SAKLIVE"));
    QCOMPARE(marker.result->usage.input_tokens, qint64{33});
    QCOMPARE(marker.result->usage.output_tokens, qint64{3 + 125});
    QCOMPARE(marker.result->usage.reasoning_tokens, qint64{125});
    QCOMPARE(marker.result->usage.total_tokens, qint64{161});
    // Thinking is billed as output (04: 1 candidate token and 145 thinking tokens).
    const auto thought = replayStep(QStringLiteral("04-cache-call-1"));
    QVERIFY2(thought.result, qPrintable(errorOf(thought)));
    QCOMPARE(thought.result->output_text, QStringLiteral("OK"));
    QCOMPARE(thought.result->usage.input_tokens, qint64{5514});
    QCOMPARE(thought.result->usage.output_tokens, qint64{146});
    QCOMPARE(thought.result->usage.reasoning_tokens, qint64{145});
    QCOMPARE(thought.result->usage.total_tokens, qint64{5660});
    // Implicit caching reports the cached part of the prompt (none hit in the capture).
    const auto cached =
        replayEvents(changedEvents(QStringLiteral("05-cache-call-2"), [](QJsonObject* data) {
            QJsonObject usage = data->value(QStringLiteral("usageMetadata")).toObject();
            usage.insert(QStringLiteral("cachedContentTokenCount"), 4096);
            data->insert(QStringLiteral("usageMetadata"), usage);
        }));
    QVERIFY2(cached.result, qPrintable(errorOf(cached)));
    QCOMPARE(cached.result->usage.cached_input_tokens, qint64{4096});
    QCOMPARE(cached.result->usage.input_tokens, qint64{5514});
    // A cached part larger than the prompt is no usage at all, never a guessed one.
    const auto impossible =
        replayEvents(changedEvents(QStringLiteral("05-cache-call-2"), [](QJsonObject* data) {
            QJsonObject usage = data->value(QStringLiteral("usageMetadata")).toObject();
            usage.insert(QStringLiteral("cachedContentTokenCount"), 9999);
            data->insert(QStringLiteral("usageMetadata"), usage);
        }));
    QVERIFY2(impossible.result, qPrintable(errorOf(impossible)));
    QCOMPARE(impossible.result->usage.total_tokens, qint64{0});
}

// The live invalid model's 404, and Google's 404 for a model its own list held but a new key may
// not use: both read as the message Google wrote.
void AiModelWireGeminiTests::recordedErrorIsReadAsItsMessage() {
    const QJsonObject capture = sak::test::vendorCapture(kVendor,
                                                         QStringLiteral("live-02-invalid-model"));
    QCOMPARE(sak::test::captureResponse(capture).value(QStringLiteral("status")).toInt(), 404);
    const QString error = GeminiWire().decodeApiError(sak::test::captureBody(capture));
    QVERIFY2(error.startsWith(QStringLiteral("models/sak-live-no-such-model is not found for API "
                                             "version v1beta")),
             qPrintable(error));
    const QJsonObject refusal = sak::test::vendorCapture(kVendor,
                                                         QStringLiteral("live-03-streamed-answer"));
    QCOMPARE(sak::test::captureResponse(refusal).value(QStringLiteral("status")).toInt(), 404);
    const QString refused = GeminiWire().decodeApiError(sak::test::captureBody(refusal));
    QVERIFY2(refused.startsWith(QStringLiteral("This model models/gemini-2.5-flash-lite is no "
                                               "longer available to new users.")),
             qPrintable(refused));
}

void AiModelWireGeminiTests::callMissingItsNameOrWithBadArgumentsPoisonsTheBatch() {
    const auto nameless =
        replayEvents(changedEvents(QStringLiteral("live3-04-tool-call"), [](QJsonObject* data) {
            changeCalls(data, [](QJsonObject* call) { call->remove(QStringLiteral("name")); });
        }));
    QCOMPARE(errorOf(nameless),
             QStringLiteral("The model's response contained a function call missing its id or "
                            "name"));
    const auto text_args =
        replayEvents(changedEvents(QStringLiteral("live3-04-tool-call"), [](QJsonObject* data) {
            changeCalls(data, [](QJsonObject* call) {
                call->insert(QStringLiteral("args"), QStringLiteral("{\"query\": \"saklive\"}"));
            });
        }));
    QCOMPARE(errorOf(text_args),
             QStringLiteral("The model's response contained a function call whose arguments are "
                            "not a JSON object"));
    // The second call of two is broken: neither is handed on.
    QJsonArray two = twoCallEvents();
    for (qsizetype index = 0; index < two.size(); ++index) {
        QJsonObject event = two.at(index).toObject();
        QJsonObject data = event.value(QStringLiteral("data")).toObject();
        changeCalls(&data, [](QJsonObject* call) {
            if (call->value(QStringLiteral("name")).toString() == QLatin1String("get_date")) {
                call->insert(QStringLiteral("args"), QJsonArray{1});
            }
        });
        event.insert(QStringLiteral("data"), data);
        two.replace(index, event);
    }
    QVERIFY(!replayEvents(two).result);
}

void AiModelWireGeminiTests::finishReasonsThatDidNotCompleteAreRefused() {
    const QString step = QStringLiteral("live3-05-tool-result");
    QCOMPARE(errorOf(replayEvents(changedEvents(step, finishReason(QStringLiteral("MAX_TOKENS"))))),
             QStringLiteral("The model's answer was cut off at its output limit"));
    QCOMPARE(errorOf(replayEvents(changedEvents(step, finishReason(QStringLiteral("SAFETY"))))),
             QStringLiteral("Gemini stopped the model's answer (finishReason: SAFETY)"));
    QCOMPARE(errorOf(replayEvents(
                 changedEvents(step, finishReason(QStringLiteral("MALFORMED_FUNCTION_CALL"))))),
             QStringLiteral("The model's response contained a malformed function call"));
    QCOMPARE(
        errorOf(replayEvents(changedEvents(step, finishReason(QJsonValue(QJsonValue::Undefined))))),
        QStringLiteral("The model's response ended before it completed"));
}

void AiModelWireGeminiTests::streamErrorsAndBrokenEventsAreRefused() {
    const QJsonArray recorded = events(QStringLiteral("live3-05-tool-result"));
    QJsonArray with_error = recorded;
    with_error.insert(1,
                      QJsonObject{
                          {QStringLiteral("data"),
                           QJsonObject{{QStringLiteral("error"),
                                        QJsonObject{{QStringLiteral("code"), 429},
                                                    {QStringLiteral("message"),
                                                     QStringLiteral("Resource has been exhausted")},
                                                    {QStringLiteral("status"),
                                                     QStringLiteral("RESOURCE_EXHAUSTED")}}}}}});
    QCOMPARE(errorOf(replayEvents(with_error)),
             QStringLiteral("The model's stream reported an error: Resource has been exhausted"));
    QJsonArray not_json = recorded;
    not_json.insert(1, QJsonObject{{QStringLiteral("data"), QStringLiteral("{not json")}});
    QCOMPARE(errorOf(replayEvents(not_json)),
             QStringLiteral("The model's stream event is not JSON"));
    QJsonArray no_answer = recorded;
    no_answer.insert(
        1, QJsonObject{{QStringLiteral("data"), QJsonObject{{QStringLiteral("heartbeat"), true}}}});
    QCOMPARE(errorOf(replayEvents(no_answer)),
             QStringLiteral("The model's stream sent an event that is no answer"));
    const auto two_answers =
        replayEvents(changedEvents(QStringLiteral("live3-05-tool-result"), [](QJsonObject* data) {
            QJsonArray candidates = data->value(QStringLiteral("candidates")).toArray();
            candidates.append(candidates.at(0));
            data->insert(QStringLiteral("candidates"), candidates);
        }));
    QCOMPARE(errorOf(two_answers), QStringLiteral("The model sent more than one answer"));
    QJsonArray blocked = recorded;
    blocked.insert(1,
                   QJsonObject{{QStringLiteral("data"),
                                QJsonObject{{QStringLiteral("promptFeedback"),
                                             QJsonObject{{QStringLiteral("blockReason"),
                                                          QStringLiteral("SAFETY")}}}}}});
    QCOMPARE(errorOf(replayEvents(blocked)), QStringLiteral("Gemini blocked the request (SAFETY)"));
}

void AiModelWireGeminiTests::wholeBodyAnswerDecodesUnderTheSameRules() {
    const QByteArray answer = QByteArrayLiteral(
        R"({"candidates":[{"content":{"parts":[{"text":"Checking."},{"functionCall":)"
        R"({"name":"get_time","args":{"timezone":"UTC"},"id":"c1"}}],"role":"model"},)"
        R"("finishReason":"STOP"}],"usageMetadata":{"promptTokenCount":10,)"
        R"("candidatesTokenCount":2,"totalTokenCount":12},"responseId":"r1"})");
    const auto decoded = GeminiWire().decode(answer);
    QVERIFY2(decoded, qPrintable(decoded ? QString() : decoded.error()));
    QCOMPARE(decoded->output_text, QStringLiteral("Checking."));
    QCOMPARE(decoded->function_calls.size(), 1);
    QCOMPARE(decoded->usage.total_tokens, qint64{12});
    QByteArray cut = answer;
    cut.replace(R"("finishReason":"STOP")", R"("finishReason":"MAX_TOKENS")");
    QVERIFY(!GeminiWire().decode(cut));
    QVERIFY(!GeminiWire().decode(QByteArrayLiteral(R"({"error":{"message":"no"}})")));
}

void AiModelWireGeminiTests::modelListKeepsTheGenerateContentModelsAndTheirLimits() {
    const ModelVendorPreset* vendor = row();
    QVERIFY(vendor != nullptr);
    const sak::ai::ModelWireHttpRequest list = GeminiWire().encodeModelsList(*vendor);
    QCOMPARE(list.path, QStringLiteral("/v1beta/models?pageSize=1000"));
    // The live list, whole: 66 entries, 50 of them serving generateContent. Embeddings, aqa and
    // the live-only models are left out. gemini-2.5-flash-lite is listed like any other, although
    // Google refused it to the run's key (live-03): the list cannot tell.
    const QJsonArray entries =
        sak::test::captureResponse(
            sak::test::vendorCapture(kVendor, QStringLiteral("live-01-models-list")))
            .value(QStringLiteral("body"))
            .toObject()
            .value(QStringLiteral("models"))
            .toArray();
    QCOMPARE(entries.size(), 66);
    const auto models = GeminiWire().decodeModelsList(
        QJsonDocument(QJsonObject{{QStringLiteral("models"), entries}}).toJson());
    QVERIFY2(models, qPrintable(models ? QString() : models.error()));
    QCOMPARE(models->size(), 50);
    for (const char* listed : {"gemini-2.5-flash-lite",
                               "gemini-3.1-flash-lite",
                               "gemini-3.5-flash-lite",
                               "gemini-2.5-flash"}) {
        QVERIFY2(models->contains(QString::fromLatin1(listed)), listed);
    }
    for (const char* left_out : {"gemini-embedding-001", "aqa", "gemini-3.8-live"}) {
        QVERIFY2(!models->contains(QString::fromLatin1(left_out)), left_out);
    }
    QVERIFY(!GeminiWire().decodeModelsList(
        QJsonDocument(QJsonObject{{QStringLiteral("models"), entries},
                                  {QStringLiteral("nextPageToken"), QStringLiteral("p2")}})
            .toJson()));
    QVERIFY(!GeminiWire().decodeModelsList(QByteArrayLiteral(R"({"data":[]})")));
    const auto record =
        sak::ai::ModelCapabilityRecord::fromModelsListEntry(*vendor, entries.at(0).toObject());
    QCOMPARE(record.model_id, QStringLiteral("gemini-2.5-flash"));
    QCOMPARE(*record.context_window.value, qint64{1'048'576});
    QCOMPARE(*record.max_output_tokens.value, qint64{65'536});
}

// ModelClient against a loopback server standing in for Gemini (its row, at the server's
// origin): the key in x-goog-api-key and nowhere else, the model in the path, and both recorded
// calls handed on only from the finished stream.
void AiModelWireGeminiTests::modelClientRunsAToolTurnWithTheKeyInItsOwnHeader() {
    const QByteArray stream = sak::test::captureStreamBytes(twoCallEvents());
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({stream.toStdString()})});
    QVERIFY(server.listening());
    const auto vendors = sak::test::catalogueWithVendorAt(kVendor, server.origin());
    QVERIFY2(vendors, qPrintable(vendors ? QString() : vendors.error()));
    auto credentials = std::make_shared<sak::ai::ModelCredentialSource>();
    const QString key = QStringLiteral("gemini-test-key-") + QString(24, QLatin1Char('g'));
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
    OpenAIResponseRequest request = simpleRequest();
    request.enable_local_tools = true;
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral("; "))));
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.first().function_calls.size(), 2);
    QCOMPARE(server.requests().size(), size_t{1});
    const std::string sent = server.requests().front();
    QVERIFY(sent.starts_with(
        "POST /v1beta/models/gemini-3.5-flash-lite:streamGenerateContent?alt=sse HTTP/1.1"));
    QVERIFY(lower(sent).find("x-goog-api-key: " + lower(key.toStdString())) != std::string::npos);
    QVERIFY(lower(sent).find("authorization:") == std::string::npos);
}

// The turn engine's one continuation (plan 0.3): an assembler opted in takes a reply cut off at
// its output limit as the text so far, with output_limited set and every tool call dropped; one
// not opted in (every other caller) refuses it exactly as before; a complete reply is never
// output_limited.
void AiModelWireGeminiTests::outputLimitedReplyIsPartialTextOnlyWhenOptedIn() {
    const QString step = QStringLiteral("live3-04-tool-call");
    const auto whole = replayStep(step);
    QVERIFY2(whole.result, qPrintable(errorOf(whole)));
    QVERIFY(!whole.result->function_calls.isEmpty());
    const QByteArray cut = sak::test::captureStreamBytes(
        changedEvents(step, finishReason(QStringLiteral("MAX_TOKENS"))));
    QCOMPARE(errorOf(sak::test::replayStream(GeminiWire(), cut)),
             QStringLiteral("The model's answer was cut off at its output limit"));
    const auto partial = sak::test::replayStream(GeminiWire(), cut, true);
    QVERIFY2(partial.result, qPrintable(errorOf(partial)));
    QVERIFY(partial.result->output_limited);
    QVERIFY(partial.result->function_calls.isEmpty());
    QCOMPARE(partial.result->output_text, whole.result->output_text);
    const auto complete =
        sak::test::replayStream(GeminiWire(), sak::test::captureStreamBytes(events(step)), true);
    QVERIFY(complete.result && !complete.result->output_limited);
    // A text answer cut at its cap keeps the text written before it, flagged as cut.
    const QString answer_step = QStringLiteral("live3-05-tool-result");
    const auto answered = replayStep(answer_step);
    QVERIFY2(answered.result, qPrintable(errorOf(answered)));
    QVERIFY(!answered.result->output_text.isEmpty());
    const auto written = sak::test::replayStream(
        GeminiWire(),
        sak::test::captureStreamBytes(
            changedEvents(answer_step, finishReason(QStringLiteral("MAX_TOKENS")))),
        true);
    QVERIFY2(written.result, qPrintable(errorOf(written)));
    QVERIFY(written.result->output_limited);
    QCOMPARE(written.result->output_text, answered.result->output_text);
}

// The session tools are offered without the local tools (Chat and Research, owner 2026-11-27):
// exactly the session list, in this wire's form; with the flag off, no tool list at all.
void AiModelWireGeminiTests::sessionToolsAreOfferedWithoutLocalTools() {
    OpenAIResponseRequest request = simpleRequest();
    request.enable_session_tools = true;
    request.session_tool_definitions = {fakeSessionTool()};
    const QJsonArray tools = bodyOf(request).value(QStringLiteral("tools")).toArray();
    QCOMPARE(tools.size(), qsizetype{1});
    const QJsonArray declarations =
        tools.at(0).toObject().value(QStringLiteral("functionDeclarations")).toArray();
    QCOMPARE(declarations.size(), qsizetype{1});
    QCOMPARE(declarations.at(0).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("ask_user"));
    request.enable_session_tools = false;
    QVERIFY(!bodyOf(request).contains(QStringLiteral("tools")));
}

QTEST_GUILESS_MAIN(AiModelWireGeminiTests)
#include "test_ai_model_wire_gemini.moc"
