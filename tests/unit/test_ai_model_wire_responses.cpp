// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_responses.cpp
/// @brief The Responses wire against recorded OpenAI captures, and every fail-closed rule.
///
/// The fixtures under tests/fixtures/ai_vendors/openai are S.A.K.'s own live captures (live-*, run
/// 20261119-154734, gpt-5-nano through ModelClient: a streamed tool call, the answer after its
/// result, a streamed marker answer, an invalid-model 404) and prior research's recorded cached
/// second call (05-cache-call-2, 2026-10-04), which no live call replaced.
/// Each stream is replayed as the bytes the server sent and fed to the SSE decoder in small
/// chunks, so the replay runs the same path the transport will. The fail-closed rules of the
/// original parser (a broken tool call poisons the batch; an unfinished response is refused) are
/// checked on the streamed path by changing one thing in a real capture.

#include "sak/ai/ai_local_tool_definitions.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_sse_decoder.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

#include <functional>

using sak::ai::OpenAIResponseRequest;
using sak::ai::ResponsesWire;

namespace {

constexpr qsizetype kReplayChunkBytes = 97;

QJsonObject capture(const QString& name) {
    QFile file(QString::fromUtf8(SAK_AI_VENDOR_FIXTURE_DIR) + QStringLiteral("/openai/") + name +
               QStringLiteral(".json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

QJsonArray captureEvents(const QString& name) {
    return capture(name)
        .value(QStringLiteral("response"))
        .toObject()
        .value(QStringLiteral("events"))
        .toArray();
}

/// The bytes a server sends for @p events: "event: <name>" and "data: <compact json>" blocks.
QByteArray streamBytes(const QJsonArray& events) {
    QByteArray bytes;
    for (const QJsonValue& value : events) {
        const QJsonObject event = value.toObject();
        bytes += "event: " + event.value(QStringLiteral("event")).toString().toUtf8() + "\n";
        bytes += "data: " +
                 QJsonDocument(event.value(QStringLiteral("data")).toObject())
                     .toJson(QJsonDocument::Compact) +
                 "\n\n";
    }
    return bytes;
}

struct Replay {
    std::expected<sak::ai::OpenAIResponseResult, QString> result;
    QStringList deltas;
};

/// Feeds @p bytes through the SSE decoder and the wire's assembler, a few bytes at a time.
Replay replay(const QByteArray& bytes, bool accept_output_limited = false) {
    const ResponsesWire wire;
    auto assembler = wire.streamAssembler();
    assembler->acceptOutputLimited(accept_output_limited);
    sak::ai::SseDecoder decoder;
    Replay out{std::unexpected(QString()), {}};
    QVector<sak::ai::SseEvent> events;
    for (qsizetype at = 0; at < bytes.size(); at += kReplayChunkBytes) {
        if (!decoder.feed(QByteArrayView(bytes).sliced(at,
                                                       qMin(kReplayChunkBytes, bytes.size() - at)),
                          &events)) {
            out.result = std::unexpected(QStringLiteral("decoder refused"));
            return out;
        }
    }
    if (!decoder.finish(&events)) {
        out.result = std::unexpected(QStringLiteral("decoder refused at the end"));
        return out;
    }
    for (const sak::ai::SseEvent& event : events) {
        if (auto fed = assembler->feed(event, &out.deltas); !fed) {
            out.result = std::unexpected(fed.error());
            return out;
        }
    }
    out.result = assembler->finish();
    return out;
}

/// @p name's events with @p change applied to the terminal response object.
QJsonArray withTerminal(const QString& name,
                        const std::function<void(QJsonObject*, QJsonObject*)>& change) {
    QJsonArray events = captureEvents(name);
    for (qsizetype index = 0; index < events.size(); ++index) {
        QJsonObject event = events.at(index).toObject();
        if (event.value(QStringLiteral("event")).toString() !=
            QLatin1String("response.completed")) {
            continue;
        }
        QJsonObject data = event.value(QStringLiteral("data")).toObject();
        QJsonObject response = data.value(QStringLiteral("response")).toObject();
        change(&data, &response);
        data.insert(QStringLiteral("response"), response);
        event.insert(QStringLiteral("data"), data);
        event.insert(QStringLiteral("event"), data.value(QStringLiteral("type")));
        events.replace(index, event);
    }
    return events;
}

sak::ai::ModelVendorPreset builtinVendor(const QString& id) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    if (!registry || registry->vendor(id) == nullptr) {
        return {};
    }
    return *registry->vendor(id);
}

OpenAIResponseRequest simpleRequest() {
    OpenAIResponseRequest request;
    request.model = QStringLiteral("gpt-5.6-luna");
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("What time is it?");
    return request;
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

class AiModelWireResponsesTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sessionToolsAreOfferedWithoutLocalTools();
    void outputLimitedReplyIsPartialTextOnlyWhenOptedIn();
    void streamedToolCallCaptureDecodes();
    void streamedAnswerCaptureDecodesAndDeltasMatch();
    void cachedUsageCaptureDecodes();
    void wholeBodyDecodesLikeTheStream();
    void invalidModelCaptureNamesTheError();
    void modelsListDecodes();
    void encodeUsesTheCatalogueRowAndStreamHeaders();
    void encodeRefusesWhatTheVendorRowRulesOut();
    void streamedCallMissingItsIdPoisonsTheBatch();
    void streamedIncompleteResponseIsRefused();
    void streamedFailedResponseIsRefused();
    void streamErrorEventIsRefused();
    void streamWithoutTerminalEventIsRefused();
    void eventAfterTheTerminalEventIsRefused();
    void malformedEventsAreRefused();
};

void AiModelWireResponsesTests::streamedToolCallCaptureDecodes() {
    const Replay out = replay(streamBytes(captureEvents(QStringLiteral("live-04-tool-call"))));
    QVERIFY2(out.result.has_value(), qPrintable(out.result ? QString() : out.result.error()));
    QCOMPARE(out.result->function_calls.size(), 1);
    QCOMPARE(out.result->function_calls.at(0).call_id,
             QStringLiteral("call_KAXwLKem4ErEnw0b1FAJs8IX"));
    QCOMPARE(out.result->function_calls.at(0).name, QStringLiteral("sak_session_search"));
    QCOMPARE(out.result->function_calls.at(0).arguments_json,
             QStringLiteral(R"({"max_results":1,"query":"saklive"})"));
    QCOMPARE(out.result->id,
             QStringLiteral("resp_02e0051628e10bd0006aff1a1b201c87d0a514e9bbee9f2e8f"));
    QCOMPARE(out.result->usage.input_tokens, qint64{2360});
    QCOMPARE(out.result->usage.output_tokens, qint64{81});
    QVERIFY(out.deltas.isEmpty());
}

// The displayed deltas add up to the final text, but the final text comes from the terminal
// object, never from the deltas.
void AiModelWireResponsesTests::streamedAnswerCaptureDecodesAndDeltasMatch() {
    const Replay out = replay(streamBytes(captureEvents(QStringLiteral("live-05-tool-result"))));
    QVERIFY2(out.result.has_value(), qPrintable(out.result ? QString() : out.result.error()));
    QCOMPARE(out.result->output_text, QStringLiteral("PEREGRINE"));
    QCOMPARE(out.deltas.join(QString()), out.result->output_text);
    QVERIFY(out.deltas.size() > 1);
    QVERIFY(out.result->function_calls.isEmpty());
    QCOMPARE(out.result->usage.cached_input_tokens, qint64{2304});
    const Replay marker =
        replay(streamBytes(captureEvents(QStringLiteral("live-03-streamed-answer"))));
    QVERIFY2(marker.result.has_value(),
             qPrintable(marker.result ? QString() : marker.result.error()));
    QCOMPARE(marker.result->output_text, QStringLiteral("SAKLIVE"));
    QCOMPARE(marker.result->usage.reasoning_tokens, qint64{64});
}

void AiModelWireResponsesTests::cachedUsageCaptureDecodes() {
    const Replay out = replay(streamBytes(captureEvents(QStringLiteral("05-cache-call-2"))));
    QVERIFY2(out.result.has_value(), qPrintable(out.result ? QString() : out.result.error()));
    QCOMPARE(out.result->usage.input_tokens, qint64{1577});
    QCOMPARE(out.result->usage.cached_input_tokens, qint64{1574});
    QCOMPARE(out.result->usage.output_tokens, qint64{5});
    QCOMPARE(out.result->usage.total_tokens, qint64{1582});
}

void AiModelWireResponsesTests::wholeBodyDecodesLikeTheStream() {
    const Replay streamed =
        replay(streamBytes(captureEvents(QStringLiteral("live-05-tool-result"))));
    QVERIFY(streamed.result.has_value());
    QJsonObject terminal;
    for (const QJsonValue& value : captureEvents(QStringLiteral("live-05-tool-result"))) {
        if (value.toObject().value(QStringLiteral("event")).toString() ==
            QLatin1String("response.completed")) {
            terminal = value.toObject()
                           .value(QStringLiteral("data"))
                           .toObject()
                           .value(QStringLiteral("response"))
                           .toObject();
        }
    }
    const auto whole =
        ResponsesWire().decode(QJsonDocument(terminal).toJson(QJsonDocument::Compact));
    QVERIFY2(whole.has_value(), qPrintable(whole ? QString() : whole.error()));
    QCOMPARE(whole->output_text, streamed.result->output_text);
    QCOMPARE(whole->id, streamed.result->id);
    QCOMPARE(whole->raw_json, streamed.result->raw_json);
}

void AiModelWireResponsesTests::invalidModelCaptureNamesTheError() {
    const QJsonObject response = capture(QStringLiteral("live-02-invalid-model"))
                                     .value(QStringLiteral("response"))
                                     .toObject();
    QCOMPARE(response.value(QStringLiteral("status")).toInt(), 404);
    const QByteArray body = QJsonDocument(response.value(QStringLiteral("body")).toObject())
                                .toJson(QJsonDocument::Compact);
    const QString error = ResponsesWire().decodeApiError(body);
    QCOMPARE(error,
             QStringLiteral("invalid_request_error: The model `sak-live-no-such-model` does not "
                            "exist or you do not have access to it."));
    const auto decoded = ResponsesWire().decode(body);
    QVERIFY(!decoded.has_value());
    QCOMPARE(decoded.error(), error);
}

void AiModelWireResponsesTests::modelsListDecodes() {
    const auto models = ResponsesWire().decodeModelsList(QByteArrayLiteral(
        R"({"object":"list","data":[{"id":"gpt-5.6-sol"},{"id":"gpt-5.6-luna"},{"id":"gpt-5.6-sol"}]})"));
    QVERIFY(models.has_value());
    QCOMPARE(*models, (QStringList{QStringLiteral("gpt-5.6-luna"), QStringLiteral("gpt-5.6-sol")}));
    QVERIFY(!ResponsesWire().decodeModelsList(QByteArrayLiteral(R"({"object":"list"})")));
}

void AiModelWireResponsesTests::encodeUsesTheCatalogueRowAndStreamHeaders() {
    const sak::ai::ModelVendorPreset openai = builtinVendor(QStringLiteral("openai"));
    QCOMPARE(openai.id, QStringLiteral("openai"));
    const auto plain = ResponsesWire().encode(
        simpleRequest(), openai, QStringLiteral(" gpt-5.6-luna "), sak::ai::ModelWireOptions{});
    QVERIFY2(plain.has_value(), qPrintable(plain ? QString() : plain.error()));
    QCOMPARE(plain->path, QStringLiteral("/v1/responses"));
    QVERIFY(plain->headers.contains(
        std::pair{QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")}));
    QVERIFY(plain->body.contains("\"model\":\"gpt-5.6-luna\""));
    QVERIFY(!plain->body.contains("\"stream\""));
    const auto streamed = ResponsesWire().encode(
        simpleRequest(), openai, QStringLiteral("gpt-5.6-luna"), sak::ai::ModelWireOptions{true});
    QVERIFY(streamed.has_value());
    QVERIFY(streamed->headers.contains(
        std::pair{QByteArrayLiteral("Accept"), QByteArrayLiteral("text/event-stream")}));
    QVERIFY(streamed->body.contains("\"stream\":true"));
    for (const auto& header : streamed->headers) {
        QVERIFY(header.first.compare("Authorization", Qt::CaseInsensitive) != 0);
    }
}

void AiModelWireResponsesTests::encodeRefusesWhatTheVendorRowRulesOut() {
    const ResponsesWire wire;
    const sak::ai::ModelWireOptions options;
    const QString model = QStringLiteral("m");
    QVERIFY(
        !wire.encode(simpleRequest(), builtinVendor(QStringLiteral("anthropic")), model, options));
    // Meta keeps no conversation: a previous_response_id is refused before any byte is built.
    OpenAIResponseRequest continued = simpleRequest();
    continued.previous_response_id = QStringLiteral("resp_1");
    const sak::ai::ModelVendorPreset meta = builtinVendor(QStringLiteral("meta"));
    QCOMPARE(meta.id, QStringLiteral("meta"));
    QVERIFY(!wire.encode(continued, meta, model, options));
    QVERIFY(wire.encode(simpleRequest(), meta, model, options));
    QVERIFY(wire.encode(continued, builtinVendor(QStringLiteral("openai")), model, options));
    sak::ai::ModelVendorPreset no_path = builtinVendor(QStringLiteral("openai"));
    no_path.row.remove(QStringLiteral("wire_path"));
    QVERIFY(!wire.encode(simpleRequest(), no_path, model, options));
    QVERIFY(!wire.encode(
        simpleRequest(), builtinVendor(QStringLiteral("openai")), QStringLiteral(" "), options));
    OpenAIResponseRequest invalid = simpleRequest();
    invalid.validation_error = QStringLiteral("too large");
    const auto refused =
        wire.encode(invalid, builtinVendor(QStringLiteral("openai")), model, options);
    QVERIFY(!refused);
    QCOMPARE(refused.error(), QStringLiteral("too large"));
}

// A function call without its call_id in the terminal object poisons the whole response, though
// a well-formed call sits beside it.
void AiModelWireResponsesTests::streamedCallMissingItsIdPoisonsTheBatch() {
    const QJsonArray events =
        withTerminal(QStringLiteral("live-04-tool-call"), [](QJsonObject*, QJsonObject* response) {
            QJsonArray output = response->value(QStringLiteral("output")).toArray();
            QJsonObject broken = output.last().toObject();  // the call (a reasoning item leads)
            broken.remove(QStringLiteral("call_id"));
            output.append(broken);
            response->insert(QStringLiteral("output"), output);
        });
    const Replay out = replay(streamBytes(events));
    QVERIFY(!out.result.has_value());
    QVERIFY2(out.result.error().contains(QStringLiteral("missing its call_id or name")),
             qPrintable(out.result.error()));
}

void AiModelWireResponsesTests::streamedIncompleteResponseIsRefused() {
    const QJsonArray events = withTerminal(
        QStringLiteral("live-04-tool-call"), [](QJsonObject* data, QJsonObject* response) {
            data->insert(QStringLiteral("type"), QStringLiteral("response.incomplete"));
            response->insert(QStringLiteral("status"), QStringLiteral("incomplete"));
        });
    const Replay out = replay(streamBytes(events));
    QVERIFY(!out.result.has_value());
    QVERIFY2(out.result.error().contains(QStringLiteral("incomplete")),
             qPrintable(out.result.error()));
}

// A failed event is refused even when its object says "completed": the event type alone fails it.
void AiModelWireResponsesTests::streamedFailedResponseIsRefused() {
    const QJsonArray events =
        withTerminal(QStringLiteral("live-04-tool-call"), [](QJsonObject* data, QJsonObject*) {
            data->insert(QStringLiteral("type"), QStringLiteral("response.failed"));
        });
    const Replay out = replay(streamBytes(events));
    QVERIFY(!out.result.has_value());
    QVERIFY2(out.result.error().contains(QStringLiteral("response.failed")),
             qPrintable(out.result.error()));
}

void AiModelWireResponsesTests::streamErrorEventIsRefused() {
    const QByteArray bytes = QByteArrayLiteral(
        "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\","
        "\"delta\":\"Hi\"}\n\nevent: error\ndata: {\"type\":\"error\",\"code\":\"server_error\","
        "\"message\":\"The server had an error\"}\n\n");
    const Replay out = replay(bytes);
    QVERIFY(!out.result.has_value());
    QCOMPARE(out.result.error(),
             QStringLiteral("The model's stream reported an error: server_error: The server had "
                            "an error"));
}

void AiModelWireResponsesTests::streamWithoutTerminalEventIsRefused() {
    QJsonArray events = captureEvents(QStringLiteral("live-05-tool-result"));
    events.removeLast();  // the response.completed event
    const Replay out = replay(streamBytes(events));
    QVERIFY(!out.result.has_value());
    QVERIFY(!out.deltas.isEmpty());  // text was shown, but no answer is taken from it
    QCOMPARE(out.result.error(),
             QStringLiteral("The model's stream ended before the response completed"));
}

void AiModelWireResponsesTests::eventAfterTheTerminalEventIsRefused() {
    const QJsonArray events = captureEvents(QStringLiteral("live-05-tool-result"));
    QByteArray bytes = streamBytes(events) + QByteArrayLiteral("data: [DONE]\n\n");
    QVERIFY(replay(bytes).result.has_value());  // [DONE] after the end is fine
    bytes +=
        QByteArrayLiteral("data: {\"type\":\"response.output_text.delta\",\"delta\":\"more\"}\n\n");
    const Replay out = replay(bytes);
    QVERIFY(!out.result.has_value());
    QCOMPARE(out.result.error(),
             QStringLiteral("The model's stream continued after its final event"));
}

void AiModelWireResponsesTests::malformedEventsAreRefused() {
    QVERIFY(!replay(QByteArrayLiteral("data: {not json\n\n")).result.has_value());
    QVERIFY(!replay(QByteArrayLiteral("data: {\"delta\":\"x\"}\n\n")).result.has_value());
    QVERIFY(!replay(QByteArrayLiteral(
                        "data: {\"type\":\"response.output_text.delta\",\"delta\":7}\n\n"))
                 .result.has_value());
    QVERIFY(!replay(QByteArrayLiteral("data: {\"type\":\"response.completed\"}\n\n"))
                 .result.has_value());
}

// The turn engine's one continuation (plan 0.3): an assembler opted in takes a reply cut off at
// its output limit as the text so far, with output_limited set and every tool call dropped; one
// not opted in (every other caller) refuses it exactly as before; a complete reply is never
// output_limited.
void AiModelWireResponsesTests::outputLimitedReplyIsPartialTextOnlyWhenOptedIn() {
    const QJsonObject response{
        {QStringLiteral("id"), QStringLiteral("resp_cut")},
        {QStringLiteral("status"), QStringLiteral("incomplete")},
        {QStringLiteral("incomplete_details"),
         QJsonObject{{QStringLiteral("reason"), QStringLiteral("max_output_tokens")}}},
        {QStringLiteral("output"),
         QJsonArray{
             QJsonObject{{QStringLiteral("type"), QStringLiteral("message")},
                         {QStringLiteral("content"),
                          QJsonArray{QJsonObject{
                              {QStringLiteral("type"), QStringLiteral("output_text")},
                              {QStringLiteral("text"), QStringLiteral("Checking the disk")}}}}},
             QJsonObject{{QStringLiteral("type"), QStringLiteral("function_call")},
                         {QStringLiteral("call_id"), QStringLiteral("call_cut")},
                         {QStringLiteral("name"), QStringLiteral("run_powershell")},
                         {QStringLiteral("arguments"), QStringLiteral("{\"command\":\"Remove-")}},
         }},
        {QStringLiteral("usage"),
         QJsonObject{{QStringLiteral("input_tokens"), 10},
                     {QStringLiteral("output_tokens"), 5},
                     {QStringLiteral("total_tokens"), 15}}},
    };
    const QJsonArray events{
        QJsonObject{
            {QStringLiteral("event"), QStringLiteral("response.output_text.delta")},
            {QStringLiteral("data"),
             QJsonObject{{QStringLiteral("type"), QStringLiteral("response.output_text.delta")},
                         {QStringLiteral("delta"), QStringLiteral("Checking the disk")}}}},
        QJsonObject{{QStringLiteral("event"), QStringLiteral("response.incomplete")},
                    {QStringLiteral("data"),
                     QJsonObject{{QStringLiteral("type"), QStringLiteral("response.incomplete")},
                                 {QStringLiteral("response"), response}}}},
    };
    const Replay refused = replay(streamBytes(events));
    QVERIFY(!refused.result.has_value());
    const Replay partial = replay(streamBytes(events), true);
    QVERIFY2(partial.result.has_value(),
             qPrintable(partial.result ? QString() : partial.result.error()));
    QVERIFY(partial.result->output_limited);
    QVERIFY(partial.result->function_calls.isEmpty());
    QCOMPARE(partial.result->output_text, QStringLiteral("Checking the disk"));
    QCOMPARE(partial.result->id, QStringLiteral("resp_cut"));
    // Incomplete for another reason is still refused, opted in or not.
    QJsonObject filtered = response;
    filtered.insert(QStringLiteral("incomplete_details"),
                    QJsonObject{{QStringLiteral("reason"), QStringLiteral("content_filter")}});
    QJsonArray other = events;
    QJsonObject terminal = other.at(1).toObject();
    QJsonObject data = terminal.value(QStringLiteral("data")).toObject();
    data.insert(QStringLiteral("response"), filtered);
    terminal.insert(QStringLiteral("data"), data);
    other.replace(1, terminal);
    QVERIFY(!replay(streamBytes(other), true).result.has_value());
}

// The session tools are offered without the local tools (Chat and Research, owner 2026-11-27):
// exactly the session list, in this wire's form; with the flag off, no tool list at all.
void AiModelWireResponsesTests::sessionToolsAreOfferedWithoutLocalTools() {
    const sak::ai::ModelVendorPreset openai = builtinVendor(QStringLiteral("openai"));
    OpenAIResponseRequest request = simpleRequest();
    request.enable_session_tools = true;
    request.session_tool_definitions = {fakeSessionTool()};
    const auto http =
        ResponsesWire().encode(request, openai, request.model, sak::ai::ModelWireOptions{});
    QVERIFY2(http.has_value(), qPrintable(http ? QString() : http.error()));
    const QJsonArray tools =
        QJsonDocument::fromJson(http->body).object().value(QStringLiteral("tools")).toArray();
    QCOMPARE(tools.size(), qsizetype{1});
    QCOMPARE(tools.at(0).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("ask_user"));
    // With the local tools too, a session tool named like a local one is offered once.
    request.enable_local_tools = true;
    const QJsonArray local = sak::ai::localToolDefinitions();
    QVERIFY(!local.isEmpty());
    request.session_tool_definitions = {fakeSessionTool(), local.at(0)};
    const auto both =
        ResponsesWire().encode(request, openai, request.model, sak::ai::ModelWireOptions{});
    QVERIFY(both.has_value());
    QCOMPARE(QJsonDocument::fromJson(both->body)
                 .object()
                 .value(QStringLiteral("tools"))
                 .toArray()
                 .size(),
             local.size() + 1);
}

QTEST_GUILESS_MAIN(AiModelWireResponsesTests)
#include "test_ai_model_wire_responses.moc"
