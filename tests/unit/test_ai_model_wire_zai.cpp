// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_zai.cpp
/// @brief Z.ai GLM on the Chat Completions wire: its row, its request form, its recorded answers.
///
/// Contract tests only, no live call. The fixtures under tests/fixtures/ai_vendors/zai are
/// prior research's recorded, redacted captures of Z.ai's OpenAI-compatible endpoint (MIT, same
/// owner; stream captures 01-04, 2026-10-04; tool-round captures, 2026-10-13, whole
/// bodies). The Anthropic-compatible endpoint is not used (coordinator ruling, 2026-11-18). Each
/// Z.ai quirk is checked against what the captures sent or against the row's documented facts:
/// reasoning_content sent back to the model that wrote it with preserved thinking, the thinking
/// switch only where a model lets it, GLM-5.2's own effort names by exact id, tool_stream, and the
/// usage and balance codes that are never retried.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_chat.h"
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
#include <optional>
#include <string>

using sak::ai::CapabilitySource;
using sak::ai::CapabilityState;
using sak::ai::ChatWire;
using sak::ai::ModelCapabilityRecord;
using sak::ai::ModelVendorPreset;
using sak::ai::OpenAIResponseRequest;
using sak::ai::TurnHistoryStore;

namespace {

const QString kZai = QStringLiteral("zai");
const QString kCapturedModel = QStringLiteral("glm-5.3-flash");
constexpr int kRecordedOutputCap = 1024;
constexpr int kWaitMs = 15'000;
constexpr int kFastRetryMs = 5;

const ModelVendorPreset* builtinVendor(const QString& id) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(id) : nullptr;
}

OpenAIResponseRequest zaiRequest(const QString& model) {
    OpenAIResponseRequest request;
    request.vendor_id = kZai;
    request.model = model;
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("What time is it in UTC right now?");
    return request;
}

std::expected<sak::ai::ModelWireHttpRequest, QString> encodeFor(
    const QString& vendor_id, const OpenAIResponseRequest& request, bool stream = true) {
    const auto* vendor = builtinVendor(vendor_id);
    if (vendor == nullptr) {
        return std::unexpected(QStringLiteral("TEST: no vendor ") + vendor_id);
    }
    return ChatWire().encode(request, *vendor, request.model, {.stream = stream});
}

QJsonObject bodyOf(const QString& vendor_id, const OpenAIResponseRequest& request) {
    const auto http = encodeFor(vendor_id, request);
    return http ? QJsonDocument::fromJson(http->body).object() : QJsonObject();
}

QString errorOf(const sak::test::WireReplay& replay) {
    return replay.result ? QString() : replay.result.error();
}

QJsonObject recordedRequestBody(const QString& step) {
    return sak::test::vendorCapture(kZai, step)
        .value(QStringLiteral("request"))
        .toObject()
        .value(QStringLiteral("body"))
        .toObject();
}

QString functionName(const QJsonValue& tool) {
    return tool.toObject()
        .value(QStringLiteral("function"))
        .toObject()
        .value(QStringLiteral("name"))
        .toString();
}

/// @p tools as the live captures (2026-11-19) could have seen them: web_fetch, added since, is
/// left out, and run_workflow's text, rewritten since (it names no workflow id now), is the
/// capture's own (@p captured); every other part of its schema is still compared.
QJsonArray toolsAsCaptured(const QJsonArray& tools, const QJsonArray& captured) {
    QJsonObject captured_run;
    for (const auto& tool : captured) {
        if (functionName(tool) == QLatin1String("run_workflow")) {
            captured_run = tool.toObject().value(QStringLiteral("function")).toObject();
        }
    }
    QJsonArray kept;
    for (const auto& tool : tools) {
        const QString name = functionName(tool);
        if (name == QLatin1String("web_fetch")) {
            continue;
        }
        if (name != QLatin1String("run_workflow") || captured_run.isEmpty()) {
            kept.append(tool);
            continue;
        }
        QJsonObject function = tool.toObject().value(QStringLiteral("function")).toObject();
        function.insert(QStringLiteral("description"),
                        captured_run.value(QStringLiteral("description")));
        QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
        QJsonObject properties = parameters.value(QStringLiteral("properties")).toObject();
        const QJsonObject captured_properties = captured_run.value(QStringLiteral("parameters"))
                                                    .toObject()
                                                    .value(QStringLiteral("properties"))
                                                    .toObject();
        for (const QString& key : properties.keys()) {
            QJsonObject property = properties.value(key).toObject();
            property.insert(QStringLiteral("description"),
                            captured_properties.value(key).toObject().value(
                                QStringLiteral("description")));
            properties.insert(key, property);
        }
        parameters.insert(QStringLiteral("properties"), properties);
        function.insert(QStringLiteral("parameters"), parameters);
        QJsonObject rewritten = tool.toObject();
        rewritten.insert(QStringLiteral("function"), function);
        kept.append(rewritten);
    }
    return kept;
}

/// The assistant message of a chat request's messages (the first one).
QJsonObject assistantMessage(const QJsonObject& body) {
    for (const QJsonValue& value : body.value(QStringLiteral("messages")).toArray()) {
        if (value.toObject().value(QStringLiteral("role")).toString() ==
            QLatin1String("assistant")) {
            return value.toObject();
        }
    }
    return {};
}

/// The history a stateless vendor is sent after the recorded tool call (02) was answered: the
/// question, the model's own answer (its reasoning and call, tagged with @p wrote_model), and the
/// tool's output, replayed for @p send_model as the panel replays it (TurnHistoryStore).
QVector<sak::ai::OpenAIHistoryItem> replayedAfterTheRecordedCall(
    const sak::ai::OpenAIResponseResult& call_result,
    const QString& vendor,
    const QString& wrote_model,
    const QString& send_model) {
    QVector<sak::ai::TurnItem> items =
        TurnHistoryStore::userTurn(QStringLiteral("What time is it in UTC right now?"), {});
    items += TurnHistoryStore::responseTurn(call_result, vendor, wrote_model);
    items += TurnHistoryStore::functionOutputs(
        {{.call_id = call_result.function_calls.value(0).call_id,
          .output = QStringLiteral(R"({"timezone":"UTC","time":"2026-10-04T12:00:00Z"})")}});
    return TurnHistoryStore::replay(items, vendor, send_model);
}

QJsonArray changedEvents(const QString& step, const std::function<void(QJsonObject*)>& change) {
    QJsonArray events = sak::test::captureEvents(sak::test::vendorCapture(kZai, step));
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

/// Applies @p change to the first choice of a chunk, when it has one.
void changeChoice(QJsonObject* data, const std::function<void(QJsonObject*)>& change) {
    QJsonArray choices = data->value(QStringLiteral("choices")).toArray();
    if (choices.isEmpty()) {
        return;
    }
    QJsonObject choice = choices.at(0).toObject();
    change(&choice);
    choices.replace(0, choice);
    data->insert(QStringLiteral("choices"), choices);
}

/// A chunk whose tool-call fragments carry no id.
void dropCallIds(QJsonObject* data) {
    changeChoice(data, [](QJsonObject* choice) {
        QJsonObject delta = choice->value(QStringLiteral("delta")).toObject();
        QJsonArray calls = delta.value(QStringLiteral("tool_calls")).toArray();
        for (qsizetype index = 0; index < calls.size(); ++index) {
            QJsonObject call = calls.at(index).toObject();
            call.remove(QStringLiteral("id"));
            calls.replace(index, call);
        }
        if (!calls.isEmpty()) {
            delta.insert(QStringLiteral("tool_calls"), calls);
            choice->insert(QStringLiteral("delta"), delta);
        }
    });
}

/// A chunk whose finish_reason, where it has one, is @p finish.
void setFinish(QJsonObject* data, const QString& finish) {
    changeChoice(data, [&finish](QJsonObject* choice) {
        if (choice->value(QStringLiteral("finish_reason")).isString()) {
            choice->insert(QStringLiteral("finish_reason"), finish);
        }
    });
}

sak::test::WireReplay replayEvents(const QJsonArray& events) {
    return sak::test::replayStream(ChatWire(), sak::test::captureStreamBytes(events));
}

std::string lower(std::string text) {
    for (char& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

sak::test::LoopbackHttpReply errorReply(int status, const std::string& body) {
    return sak::test::jsonReply(status, body);
}

/// One ModelTransport request to @p server under Z.ai's own retry policy (waits shortened).
std::optional<sak::ai::ModelTransportResult> runWithZaiPolicy(
    const sak::test::ScriptedLoopbackHttpServer& server, const ModelVendorPreset& zai) {
    sak::ai::ModelTransportPolicy policy = sak::ai::ModelTransportPolicy::forQuirks(zai.quirks);
    policy.retry_base_ms = kFastRetryMs;
    sak::ai::ModelTransportRequest request;
    request.url = server.url(QStringLiteral("/api/paas/v4/chat/completions"));
    request.body = QByteArrayLiteral("{}");
    sak::ai::ModelTransport transport;
    std::optional<sak::ai::ModelTransportResult> out;
    QObject::connect(&transport,
                     &sak::ai::ModelTransport::finished,
                     [&out](const sak::ai::ModelTransportResult& result) { out = result; });
    transport.start(request, policy);
    if (!QTest::qWaitFor([&out]() { return out.has_value(); }, kWaitMs)) {
        return std::nullopt;
    }
    return out;
}

}  // namespace

class AiModelWireZaiTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void rowIsTheOpenAiCompatibleEndpointWithItsTerms();
    void requestTakesTheRecordedForm();
    void reasoningGoesBackOnlyToTheModelThatWroteIt();
    void thinkingIsSwitchedOffOnlyWhereTheModelLetsIt();
    void glm52EffortNamesAreItsOwnByExactId();
    void liveCapturesDecode();
    void recordedStreamsDecodeWithTheirReasoningAndUsage();
    void recordedWholeBodiesDecode();
    void recordedErrorIsReadAsItsMessage();
    void failClosedRulesHoldOnZaiCaptures();
    void usageAndBalanceCodesAreNeverRetried();
    void modelClientRunsAZaiToolTurnWithTheKeyAsBearer();
};

void AiModelWireZaiTests::rowIsTheOpenAiCompatibleEndpointWithItsTerms() {
    const ModelVendorPreset* zai = builtinVendor(kZai);
    QVERIFY(zai != nullptr);
    QCOMPARE(zai->family, sak::ai::ModelWireFamily::Chat);
    QCOMPARE(zai->origin_kind, sak::ai::ModelOriginKind::Fixed);
    QCOMPARE(zai->origin_url, QStringLiteral("https://api.z.ai"));
    QCOMPARE(zai->row.value(QStringLiteral("wire_path")).toString(),
             QStringLiteral("/api/paas/v4/chat/completions"));
    QCOMPARE(zai->models_path, QStringLiteral("/api/paas/v4/models"));
    QCOMPARE(zai->auth_methods, QStringList{QStringLiteral("api_key")});  // never the Coding Plan
    QCOMPARE(zai->auth_header, sak::ai::ModelAuthHeader::Bearer);
    QVERIFY(zai->fixture);
    QVERIFY(!zai->server_side_state);
    QVERIFY(zai->quirks.tool_stream);
    QVERIFY(zai->quirks.thinking_preserved);
    QCOMPARE(zai->quirks.reasoning_field, QStringLiteral("reasoning_content"));
    QCOMPARE(zai->quirks.output_cap_param, QStringLiteral("max_tokens"));
    QVERIFY(!zai->quirks.sends_parallel_tool_calls);
    QVERIFY(zai->quirks.quota_error_codes.contains(QStringLiteral("1113")));
    QVERIFY(zai->quirks.quota_error_codes.contains(QStringLiteral("1308")));
    QVERIFY(!zai->quirks.quota_error_codes.contains(QStringLiteral("1302")));  // a rate limit
    QCOMPARE(zai->terms.size(), 2);
    QVERIFY(zai->terms.at(0).quote.contains(QStringLiteral("GLM Coding Plan")));
    QCOMPARE(zai->terms.at(0).url, QStringLiteral("https://docs.z.ai/devpack/usage-policy"));
}

// The recorded requests (m95 02-04) carry exactly these top-level fields; S.A.K. sends the same
// set, with its own tools: max_tokens, tool_choice auto, tool_stream, usage in the stream, and no
// parallel_tool_calls (Z.ai's captured form).
void AiModelWireZaiTests::requestTakesTheRecordedForm() {
    OpenAIResponseRequest request = zaiRequest(kCapturedModel);
    request.enable_local_tools = true;
    request.max_output_tokens = kRecordedOutputCap;
    const auto http = encodeFor(kZai, request);
    QVERIFY2(http, qPrintable(http ? QString() : http.error()));
    QCOMPARE(http->path, QStringLiteral("/api/paas/v4/chat/completions"));
    const QList<std::pair<QByteArray, QByteArray>> headers{
        {"Content-Type", "application/json"},
        {"Accept", "text/event-stream"},
    };
    QVERIFY(http->headers == headers);
    const QJsonObject body = QJsonDocument::fromJson(http->body).object();
    const QJsonObject recorded = recordedRequestBody(QStringLiteral("02-tool-call-stream"));
    const QStringList sent_fields = body.keys();
    const QStringList recorded_fields = recorded.keys();
    QCOMPARE(sent_fields, recorded_fields);  // QJsonObject keys come sorted
    for (const char* field :
         {"tool_choice", "stream", "stream_options", "max_tokens", "tool_stream"}) {
        QCOMPARE(body.value(QLatin1String(field)), recorded.value(QLatin1String(field)));
    }
    QCOMPARE(body.value(QStringLiteral("model")).toString(), kCapturedModel);
    // The live tool call (live-04-tool-call, 2026-11-19, effort low) that Z.ai answered: the same
    // fields, the effort among them.
    request.reasoning_effort = QStringLiteral("low");
    const QJsonObject live = recordedRequestBody(QStringLiteral("live-04-tool-call"));
    QJsonObject with_effort = bodyOf(kZai, request);
    const QJsonArray sent_tools = with_effort.value(QStringLiteral("tools")).toArray();
    const QJsonArray captured_tools =
        toolsAsCaptured(sent_tools, live.value(QStringLiteral("tools")).toArray());
    QCOMPARE(captured_tools.size(), sent_tools.size() - 1);  // web_fetch is sent, and left out here
    with_effort.insert(QStringLiteral("tools"), captured_tools);
    QCOMPARE(with_effort.keys(), live.keys());
    for (const char* field : {"tool_choice",
                              "stream",
                              "stream_options",
                              "max_tokens",
                              "tool_stream",
                              "reasoning_effort",
                              "tools"}) {
        QCOMPARE(with_effort.value(QLatin1String(field)), live.value(QLatin1String(field)));
    }
    request.reasoning_effort.clear();
    // tool_stream only rides a streamed tool turn.
    request.enable_local_tools = false;
    QVERIFY(!bodyOf(kZai, request).contains(QStringLiteral("tool_stream")));
    request.enable_local_tools = true;
    const auto whole = encodeFor(kZai, request, false);
    QVERIFY(whole);
    QVERIFY(!QJsonDocument::fromJson(whole->body).object().contains(QStringLiteral("tool_stream")));
}

// The recorded call (02) streamed its reasoning; the recorded continuation (03) sent it back on
// the assistant message. S.A.K. sends back exactly that text, with preserved thinking, only to the
// model that wrote it; another model of Z.ai, and a row that replays none, get no reasoning.
void AiModelWireZaiTests::reasoningGoesBackOnlyToTheModelThatWroteIt() {
    const auto call =
        sak::test::replayCapture(ChatWire(), kZai, QStringLiteral("02-tool-call-stream"));
    QVERIFY2(call.result, qPrintable(errorOf(call)));
    QCOMPARE(call.result->reasoning_items.size(), 1);
    const QJsonObject recorded_assistant =
        assistantMessage(recordedRequestBody(QStringLiteral("03-tool-result-stream")));

    OpenAIResponseRequest request = zaiRequest(kCapturedModel);
    request.input.clear();
    request.enable_local_tools = true;
    request.history =
        replayedAfterTheRecordedCall(*call.result, kZai, kCapturedModel, kCapturedModel);
    const QJsonObject body = bodyOf(kZai, request);
    const QJsonObject assistant = assistantMessage(body);
    QCOMPARE(assistant.value(QStringLiteral("reasoning_content")),
             recorded_assistant.value(QStringLiteral("reasoning_content")));
    QCOMPARE(assistant.value(QStringLiteral("tool_calls"))
                 .toArray()
                 .at(0)
                 .toObject()
                 .value(QStringLiteral("id")),
             recorded_assistant.value(QStringLiteral("tool_calls"))
                 .toArray()
                 .at(0)
                 .toObject()
                 .value(QStringLiteral("id")));
    QVERIFY(body.value(QStringLiteral("thinking")) ==
            QJsonValue(QJsonObject{{QStringLiteral("type"), QStringLiteral("enabled")},
                                   {QStringLiteral("clear_thinking"), false}}));

    request.model = QStringLiteral("glm-4.7");  // the turn history keeps it for glm-5.3-flash only
    request.history =
        replayedAfterTheRecordedCall(*call.result, kZai, kCapturedModel, request.model);
    const QJsonObject other = bodyOf(kZai, request);
    QVERIFY(!assistantMessage(other).contains(QStringLiteral("reasoning_content")));
    QVERIFY(!other.contains(QStringLiteral("thinking")));

    request.vendor_id = QStringLiteral("deepseek");  // a row that replays no reasoning
    request.model = QStringLiteral("deepseek-flash");
    request.history = replayedAfterTheRecordedCall(
        *call.result, QStringLiteral("deepseek"), request.model, request.model);
    const QJsonObject deepseek = bodyOf(QStringLiteral("deepseek"), request);
    QVERIFY(!assistantMessage(deepseek).isEmpty());
    QVERIFY(!assistantMessage(deepseek).contains(QStringLiteral("reasoning_content")));
    QVERIFY(!deepseek.contains(QStringLiteral("thinking")));
}

// Effort "none" is thinking {type: disabled} only for a model whose record says its thinking can
// be switched off: GLM-5.2 (preset), the toggle models (catalogue). GLM-5.3 cannot (its page), and
// GLM-5.3-Flash is not known to: both are refused rather than left thinking.
void AiModelWireZaiTests::thinkingIsSwitchedOffOnlyWhereTheModelLetsIt() {
    const QJsonValue disabled(QJsonObject{{QStringLiteral("type"), QStringLiteral("disabled")}});
    for (const char* model : {"glm-5.2", "glm-4.7-flash", "glm-4.5"}) {
        OpenAIResponseRequest request = zaiRequest(QString::fromLatin1(model));
        request.reasoning_effort = QStringLiteral("none");
        const QJsonObject body = bodyOf(kZai, request);
        QVERIFY2(body.value(QStringLiteral("thinking")) == disabled, model);
        QVERIFY2(!body.contains(QStringLiteral("reasoning_effort")), model);
    }
    for (const char* model : {"glm-5.3", "glm-5.3-flash"}) {
        OpenAIResponseRequest request = zaiRequest(QString::fromLatin1(model));
        request.reasoning_effort = QStringLiteral("None");
        const auto refused = encodeFor(kZai, request);
        QVERIFY2(!refused, model);
        QVERIFY(refused.error().startsWith(QString::fromLatin1(model)));
        QVERIFY(refused.error().contains(QStringLiteral("switched off")));
    }
    const auto* zai = builtinVendor(kZai);
    QVERIFY(zai != nullptr);
    const ModelCapabilityRecord glm53 =
        ModelCapabilityRecord::fromVendorRow(*zai, QStringLiteral("glm-5.3"));
    QCOMPARE(glm53.thinking_off.state, CapabilityState::No);
    QCOMPARE(glm53.thinking_off.source, CapabilitySource::Preset);
    const ModelCapabilityRecord flash =
        ModelCapabilityRecord::fromVendorRow(*zai, QStringLiteral("glm-4.7-flash"));
    QCOMPARE(flash.thinking_off.state, CapabilityState::Yes);
    QCOMPARE(flash.thinking_off.source, CapabilitySource::Catalogue);
}

// GLM-5.2's documented effort names (preset, by exact id) replace the catalogue's two; an id that
// merely starts with glm-5.2 is not that model and keeps no preset names.
void AiModelWireZaiTests::glm52EffortNamesAreItsOwnByExactId() {
    const auto* zai = builtinVendor(kZai);
    QVERIFY(zai != nullptr);
    const ModelCapabilityRecord glm52 =
        ModelCapabilityRecord::fromVendorRow(*zai, QStringLiteral("glm-5.2"));
    QCOMPARE(glm52.effort_levels.source, CapabilitySource::Preset);
    QCOMPARE(*glm52.effort_levels.value,
             (QStringList{QStringLiteral("minimal"),
                          QStringLiteral("low"),
                          QStringLiteral("medium"),
                          QStringLiteral("high"),
                          QStringLiteral("xhigh"),
                          QStringLiteral("max")}));
    QCOMPARE(glm52.thinking_off.state, CapabilityState::Yes);
    QVERIFY(glm52.canRunToolTurns());

    OpenAIResponseRequest request = zaiRequest(QStringLiteral("glm-5.2"));
    request.reasoning_effort = QStringLiteral("medium");
    QCOMPARE(bodyOf(kZai, request).value(QStringLiteral("reasoning_effort")).toString(),
             QStringLiteral("medium"));
    request.model = QStringLiteral("glm-5.2-preview");
    QVERIFY(!bodyOf(kZai, request).contains(QStringLiteral("reasoning_effort")));
    QCOMPARE(ModelCapabilityRecord::fromVendorRow(*zai, request.model).thinking_off.state,
             CapabilityState::Unknown);
    request.model = QStringLiteral("glm-5.3");
    request.reasoning_effort = QStringLiteral("low");  // the catalogue's levels for GLM-5.3
    QCOMPARE(bodyOf(kZai, request).value(QStringLiteral("reasoning_effort")).toString(),
             QStringLiteral("low"));
    request.reasoning_effort = QStringLiteral("medium");  // not one of them: the model's default
    QVERIFY(!bodyOf(kZai, request).contains(QStringLiteral("reasoning_effort")));
}

// S.A.K.'s own live captures (run 20261119-154734, glm-5.3-flash through ModelClient): the call,
// the answer after it, and a marker answer that streamed its reasoning first.
void AiModelWireZaiTests::liveCapturesDecode() {
    const auto call =
        sak::test::replayCapture(ChatWire(), kZai, QStringLiteral("live-04-tool-call"));
    QVERIFY2(call.result, qPrintable(errorOf(call)));
    QCOMPARE(call.result->function_calls.size(), 1);
    QCOMPARE(call.result->function_calls.at(0).call_id,
             QStringLiteral("call_6a664024554747159d7cb371"));
    QCOMPARE(call.result->function_calls.at(0).name, QStringLiteral("sak_session_search"));
    QCOMPARE(call.result->function_calls.at(0).arguments_json,
             QStringLiteral(R"({"max_results":10,"query":"saklive"})"));
    QCOMPARE(call.result->usage.input_tokens, qint64{3220});
    QCOMPARE(call.result->usage.output_tokens, qint64{21});
    const auto answer =
        sak::test::replayCapture(ChatWire(), kZai, QStringLiteral("live-05-tool-result"));
    QVERIFY2(answer.result, qPrintable(errorOf(answer)));
    QCOMPARE(answer.result->output_text, QStringLiteral("PEREGRINE"));
    QCOMPARE(answer.result->usage.total_tokens, qint64{3255});
    const auto marker =
        sak::test::replayCapture(ChatWire(), kZai, QStringLiteral("live-03-streamed-answer"));
    QVERIFY2(marker.result, qPrintable(errorOf(marker)));
    QCOMPARE(marker.result->output_text, QStringLiteral("SAKLIVE"));
    QCOMPARE(marker.result->reasoning_items.size(), 1);
    QCOMPARE(marker.result->usage.reasoning_tokens, qint64{27});
    const auto models = ChatWire().decodeModelsList(sak::test::captureBody(
        sak::test::vendorCapture(kZai, QStringLiteral("live-01-models-list"))));
    QVERIFY(models);
    QVERIFY(models->contains(kCapturedModel));
}

void AiModelWireZaiTests::recordedStreamsDecodeWithTheirReasoningAndUsage() {
    const auto call =
        sak::test::replayCapture(ChatWire(), kZai, QStringLiteral("02-tool-call-stream"));
    QVERIFY2(call.result, qPrintable(errorOf(call)));
    QCOMPARE(call.result->function_calls.size(), 1);
    QCOMPARE(call.result->function_calls.at(0).call_id,
             QStringLiteral("call_867ea76495624d79853ac66b"));
    QCOMPARE(call.result->function_calls.at(0).name, QStringLiteral("get_time"));
    QCOMPARE(call.result->function_calls.at(0).arguments_json,
             QStringLiteral(R"({"timezone":"UTC"})"));
    QCOMPARE(call.result->usage.input_tokens, qint64{1559});
    QCOMPARE(call.result->usage.output_tokens, qint64{50});
    QCOMPARE(call.result->usage.reasoning_tokens, qint64{38});
    QVERIFY(call.deltas.isEmpty());  // reasoning is never shown as the answer
    const QJsonObject item = call.result->reasoning_items.value(0);
    QCOMPARE(item.value(QStringLiteral("format")).toString(), QStringLiteral("chat"));
    QVERIFY(item.value(QStringLiteral("encrypted_content"))
                .toString()
                .startsWith(QStringLiteral("The user asks for the time in UTC.")));

    const auto answer =
        sak::test::replayCapture(ChatWire(), kZai, QStringLiteral("03-tool-result-stream"));
    QVERIFY2(answer.result, qPrintable(errorOf(answer)));
    QCOMPARE(answer.result->output_text,
             QStringLiteral(
                 "According to the get_time tool, it is currently 12:00:00 (noon) on October 4, "
                 "2026 in UTC."));
    QCOMPARE(answer.deltas.join(QString()), answer.result->output_text);
    QCOMPARE(answer.result->usage.cached_input_tokens, qint64{1536});
    QCOMPARE(answer.result->usage.total_tokens, qint64{1666});
    QVERIFY(answer.result->reasoning_items.isEmpty());
}

// The tool-round captures are whole bodies (message, not delta): the same rules decode them.
void AiModelWireZaiTests::recordedWholeBodiesDecode() {
    const auto call = ChatWire().decode(sak::test::captureBody(
        sak::test::vendorCapture(kZai, QStringLiteral("0-first-call-with-tools"))));
    QVERIFY2(call, qPrintable(call ? QString() : call.error()));
    QCOMPARE(call->function_calls.size(), 1);
    QCOMPARE(call->function_calls.at(0).call_id, QStringLiteral("call_-7184280993900000492"));
    QCOMPARE(call->function_calls.at(0).arguments_json, QStringLiteral(R"({"path":"a.txt"})"));
    QCOMPARE(call->reasoning_items.size(), 1);
    QCOMPARE(call->usage.reasoning_tokens, qint64{24});
    for (const char* step : {"1-wrap-up-tools-omitted", "2-wrap-up-tools-kept-choice-none"}) {
        const auto answer = ChatWire().decode(
            sak::test::captureBody(sak::test::vendorCapture(kZai, QString::fromLatin1(step))));
        QVERIFY2(answer, step);
        QVERIFY(answer->output_text.startsWith(QStringLiteral("I read the file a.txt")));
        QVERIFY(answer->function_calls.isEmpty());
    }
}

void AiModelWireZaiTests::recordedErrorIsReadAsItsMessage() {
    const QJsonObject capture = sak::test::vendorCapture(kZai,
                                                         QStringLiteral("live-02-invalid-model"));
    QCOMPARE(sak::test::captureResponse(capture).value(QStringLiteral("status")).toInt(), 400);
    QCOMPARE(ChatWire().decodeApiError(sak::test::captureBody(capture)),
             QStringLiteral("Unknown Model, please check the model code."));
    const auto models = ChatWire().decodeModelsList(QByteArrayLiteral(
        R"({"object":"list","data":[{"id":"glm-4.5","object":"model"},{"id":"glm-5.3-flash"}]})"));
    QVERIFY(models);
    QCOMPARE(*models, (QStringList{QStringLiteral("glm-4.5"), QStringLiteral("glm-5.3-flash")}));
}

// ChatWire's fail-closed rules on Z.ai's own stream, one change at a time.
void AiModelWireZaiTests::failClosedRulesHoldOnZaiCaptures() {
    const QString step = QStringLiteral("02-tool-call-stream");
    const auto no_id = replayEvents(changedEvents(step, dropCallIds));
    QCOMPARE(errorOf(no_id),
             QStringLiteral(
                 "The model's response contained a function call missing its id or name"));
    const auto cut = replayEvents(
        changedEvents(step, [](QJsonObject* data) { setFinish(data, QStringLiteral("length")); }));
    QCOMPARE(errorOf(cut), QStringLiteral("The model's answer was cut off at its output limit"));
    QJsonArray after_done = sak::test::captureEvents(sak::test::vendorCapture(kZai, step));
    after_done.append(after_done.at(0));
    QCOMPARE(errorOf(replayEvents(after_done)),
             QStringLiteral("The model's stream continued after its final event"));
}

// Z.ai answers its usage, balance and plan limits as HTTP 429 with a code (1113, 1308-1321): no
// retry can change them, so none is made; a plain rate limit (1302) is retried as the chat
// family's table says.
void AiModelWireZaiTests::usageAndBalanceCodesAreNeverRetried() {
    const auto* zai = builtinVendor(kZai);
    QVERIFY(zai != nullptr);
    const std::string balance =
        R"({"error":{"code":"1113","message":"Insufficient balance or no resource package. Please recharge."}})";
    sak::test::ScriptedLoopbackHttpServer limited(
        {errorReply(429, balance), sak::test::jsonReply(200, "{}")});
    QVERIFY(limited.listening());
    const auto refused = runWithZaiPolicy(limited, *zai);
    QVERIFY(refused.has_value());
    QCOMPARE(refused->outcome, sak::ai::ModelTransportOutcome::HttpError);
    QCOMPARE(refused->attempts, 1);
    QCOMPARE(limited.requests().size(), size_t{1});

    const std::string rate =
        R"({"error":{"code":"1302","message":"Rate limit reached for requests"}})";
    sak::test::ScriptedLoopbackHttpServer busy(
        {errorReply(429, rate), sak::test::jsonReply(200, "{}")});
    QVERIFY(busy.listening());
    const auto retried = runWithZaiPolicy(busy, *zai);
    QVERIFY(retried.has_value());
    QCOMPARE(retried->outcome, sak::ai::ModelTransportOutcome::Succeeded);
    QCOMPARE(retried->attempts, 2);
    QCOMPARE(busy.requests().size(), size_t{2});
}

// ModelClient end to end against a loopback Z.ai answering with the recorded call: the key goes as
// a Bearer header to Z.ai's (here loopback) origin, the body takes Z.ai's form.
void AiModelWireZaiTests::modelClientRunsAZaiToolTurnWithTheKeyAsBearer() {
    const QByteArray stream = sak::test::captureStreamBytes(sak::test::captureEvents(
        sak::test::vendorCapture(kZai, QStringLiteral("02-tool-call-stream"))));
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({stream.toStdString()})});
    QVERIFY(server.listening());
    const auto vendors = sak::test::catalogueWithVendorAt(kZai, server.origin());
    QVERIFY2(vendors, qPrintable(vendors ? QString() : vendors.error()));
    auto credentials = std::make_shared<sak::ai::ModelCredentialSource>();
    QVERIFY(credentials->setApiKey(kZai, sak::test::loopTestKey()));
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
    OpenAIResponseRequest request = zaiRequest(kCapturedModel);
    request.enable_local_tools = true;
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, kWaitMs));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral("; "))));
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.first().function_calls.size(), 1);
    QCOMPARE(ready.first().reasoning_items.size(), 1);
    QCOMPARE(server.requests().size(), size_t{1});
    const std::string sent = server.requests().front();
    QVERIFY(sent.starts_with("POST /api/paas/v4/chat/completions HTTP/1.1"));
    QVERIFY(lower(sent).find("authorization: bearer test-key-") != std::string::npos);
    QVERIFY(sent.find(R"("tool_stream":true)") != std::string::npos);
    QVERIFY(sent.find("parallel_tool_calls") == std::string::npos);
}

QTEST_GUILESS_MAIN(AiModelWireZaiTests)
#include "test_ai_model_wire_zai.moc"
