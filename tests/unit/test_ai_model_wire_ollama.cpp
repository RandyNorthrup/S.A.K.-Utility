// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_ollama.cpp
/// @brief Ollama's native chat wire: request bytes, recorded JSON-line streams, fail-closed rules.
///
/// Contract tests only, no live call. The fixtures under tests/fixtures/ai_vendors/ollama are
/// prior research's recorded captures of a local Ollama 0.35.1 (2026-10-05), whose bodies are
/// the raw newline-delimited JSON the server sent; they are replayed a few bytes at a time through
/// JsonLinesDecoder and the wire. Each fail-closed rule is checked by changing one thing in a real
/// capture. ModelClient runs end to end against a loopback server streaming JSON lines.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_ollama.h"
#include "sak/ai/ai_model_wire_shared.h"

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

using sak::ai::ModelVendorPreset;
using sak::ai::OllamaWire;
using sak::ai::OpenAIHistoryItem;
using sak::ai::OpenAIResponseRequest;

namespace {

const QString kVendor = QStringLiteral("ollama");
const QString kModel = QStringLiteral("qwen3:4b-instruct-2507-q4_K_M");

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
        return std::unexpected(QStringLiteral("TEST: no ollama row"));
    }
    return OllamaWire().encode(request, *vendor, request.model, {.stream = stream});
}

QJsonObject bodyOf(const OpenAIResponseRequest& request) {
    const auto http = encodeFor(request);
    return http ? QJsonDocument::fromJson(http->body).object() : QJsonObject();
}

/// The recorded lines of @p step, each a JSON object.
QList<QJsonObject> lines(const QString& step) {
    QList<QJsonObject> out;
    const QByteArray body = sak::test::captureBody(sak::test::vendorCapture(kVendor, step));
    for (const QByteArray& line : body.split('\n')) {
        if (!line.trimmed().isEmpty()) {
            out.append(QJsonDocument::fromJson(line).object());
        }
    }
    return out;
}

QByteArray joined(const QList<QJsonObject>& objects) {
    QByteArray bytes;
    for (const QJsonObject& object : objects) {
        bytes += QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    }
    return bytes;
}

/// @p step's lines with @p change applied to each.
QByteArray changedLines(const QString& step, const std::function<void(QJsonObject*)>& change) {
    QList<QJsonObject> changed = lines(step);
    for (QJsonObject& line : changed) {
        change(&line);
    }
    return joined(changed);
}

/// Applies @p change to every tool call of @p line.
void changeCalls(QJsonObject* line, const std::function<void(QJsonObject*)>& change) {
    QJsonObject message = line->value(QStringLiteral("message")).toObject();
    QJsonArray calls = message.value(QStringLiteral("tool_calls")).toArray();
    for (qsizetype index = 0; index < calls.size(); ++index) {
        QJsonObject call = calls.at(index).toObject();
        change(&call);
        calls.replace(index, call);
    }
    if (!calls.isEmpty()) {
        message.insert(QStringLiteral("tool_calls"), calls);
        line->insert(QStringLiteral("message"), message);
    }
}

sak::test::WireReplay replayBytes(const QByteArray& bytes) {
    return sak::test::replayJsonLines(OllamaWire(), bytes);
}

sak::test::WireReplay replayStep(const QString& step) {
    return replayBytes(sak::test::captureBody(sak::test::vendorCapture(kVendor, step)));
}

QString errorOf(const sak::test::WireReplay& replay) {
    return replay.result ? QString() : replay.result.error();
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

class AiModelWireOllamaTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sessionToolsAreOfferedWithoutLocalTools();
    void outputLimitedReplyIsPartialTextOnlyWhenOptedIn();
    void rowIsALocalServerWithItsCapturedModels();
    void requestIsTheGoldenBytesWithTheContextItRunsWith();
    void aModelWhoseContextIsUnknownIsRefused();
    void toolsGoInTheChatFormWithNoChoice();
    void historyReplaysCallsAsObjectsAndResultsByName();
    void imagesAndTextAttachmentsGoInTheUserMessage();
    void wireRefusesWhatOllamaDoesNotTake();
    void recordedAnswersDecodeWithTheirUsage();
    void recordedCallsDecodeInOrder();
    void recordedThinkingIsKeptForTheModelThatThoughtIt();
    void recordedErrorIsReadAsItsMessage();
    void callMissingItsNameOrWithBadArgumentsPoisonsTheBatch();
    void theSameCallTwiceIsRefused();
    void doneReasonsThatDidNotCompleteAreRefused();
    void streamErrorsAndBrokenLinesAreRefused();
    void modelListIsTheTagsAndTheirToolsCapability();
    void modelClientRunsAToolTurnOverJsonLines();
};

void AiModelWireOllamaTests::rowIsALocalServerWithItsCapturedModels() {
    const ModelVendorPreset* vendor = row();
    QVERIFY(vendor != nullptr);
    QCOMPARE(vendor->family, sak::ai::ModelWireFamily::Ollama);
    QCOMPARE(vendor->origin_kind, sak::ai::ModelOriginKind::Loopback);
    QCOMPARE(vendor->origin_url, QStringLiteral("http://127.0.0.1:11434"));
    QVERIFY(vendor->auth_methods.contains(QStringLiteral("none")));
    QVERIFY(vendor->fixture);
    const std::unique_ptr<sak::ai::IModelWire> wire = sak::ai::modelWireFor(vendor->family);
    QVERIFY(wire != nullptr);
    QCOMPARE(wire->family(), sak::ai::ModelWireFamily::Ollama);
    for (const char* model : {"qwen3:4b-instruct-2507-q4_K_M", "qwen3:1.7b"}) {
        const auto record =
            sak::ai::ModelCapabilityRecord::fromVendorRow(*vendor, QString::fromLatin1(model));
        QVERIFY2(record.canRunToolTurns(), model);
        QCOMPARE(*record.context_window.value, qint64{32'768});
    }
    const auto other = sak::ai::ModelCapabilityRecord::fromVendorRow(*vendor,
                                                                     QStringLiteral("llama3.2:3b"));
    QVERIFY(!other.canRunToolTurns());
    QVERIFY(!other.context_window.value.has_value());
}

void AiModelWireOllamaTests::requestIsTheGoldenBytesWithTheContextItRunsWith() {
    OpenAIResponseRequest request = simpleRequest();
    request.prompt_cache_key = QStringLiteral("sak-session");  // a Responses field; never sent
    request.reasoning_effort = QStringLiteral("high");         // no think is sent (see the wire)
    const auto http = encodeFor(request);
    QVERIFY2(http, qPrintable(http ? QString() : http.error()));
    QCOMPARE(http->method, QByteArrayLiteral("POST"));
    QCOMPARE(http->path, QStringLiteral("/api/chat"));
    QCOMPARE(http->stream_format, sak::ai::ModelStreamFormat::JsonLines);
    QCOMPARE(http->body,
             QByteArrayLiteral(R"({"messages":[{"content":"Be brief.","role":"system"},)"
                               R"({"content":"What time is it?","role":"user"}],)"
                               R"("model":"qwen3:4b-instruct-2507-q4_K_M","options":)"
                               R"({"num_ctx":32768},"stream":true})"));
    const QList<std::pair<QByteArray, QByteArray>> headers{
        {"Content-Type", "application/json"},
        {"Accept", "application/x-ndjson"},
    };
    QVERIFY(http->headers == headers);
    request.max_output_tokens = 256;
    QCOMPARE(bodyOf(request).value(QStringLiteral("options")).toObject(),
             (QJsonObject{{QStringLiteral("num_ctx"), 32'768},
                          {QStringLiteral("num_predict"), 256}}));
    const auto whole = encodeFor(request, false);
    QVERIFY(whole);
    QCOMPARE(QJsonDocument::fromJson(whole->body).object().value(QStringLiteral("stream")),
             QJsonValue(false));
}

// Without options.num_ctx Ollama runs at a default sized by the GPU and cuts a longer prompt
// silently, so a model whose context S.A.K. does not know is refused, nothing guessed.
void AiModelWireOllamaTests::aModelWhoseContextIsUnknownIsRefused() {
    const auto http = encodeFor(simpleRequest(QStringLiteral("llama3.2:3b")));
    QVERIFY(!http);
    QCOMPARE(http.error(),
             QStringLiteral("S.A.K. does not know how much context llama3.2:3b runs with on "
                            "Ollama (local), so it cannot ask Ollama for it; nothing was sent"));
}

void AiModelWireOllamaTests::toolsGoInTheChatFormWithNoChoice() {
    OpenAIResponseRequest request = simpleRequest();
    request.enable_local_tools = true;
    const QJsonObject body = bodyOf(request);
    const QJsonArray tools = body.value(QStringLiteral("tools")).toArray();
    QVERIFY(!tools.isEmpty());
    for (const QJsonValue& value : tools) {
        const QJsonObject tool = value.toObject();
        QCOMPARE(tool.value(QStringLiteral("type")).toString(), QStringLiteral("function"));
        const QJsonObject function = tool.value(QStringLiteral("function")).toObject();
        QVERIFY(!function.value(QStringLiteral("name")).toString().isEmpty());
        QVERIFY(function.value(QStringLiteral("parameters")).isObject());
    }
    QVERIFY(!body.contains(QStringLiteral("tool_choice")));
    QVERIFY(!body.contains(QStringLiteral("parallel_tool_calls")));
    request.enable_local_tools = false;  // an empty tool list is never sent
    QVERIFY(!bodyOf(request).contains(QStringLiteral("tools")));
}

namespace {

// The recorded follow-up's history (05): the request, Ollama's thinking, its two calls and the
// first call's result.
QVector<OpenAIHistoryItem> readAndRunHistory() {
    return {
        {.type = OpenAIHistoryItem::Type::UserMessage,
         .text = QStringLiteral("Read and run."),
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
         .opaque = sak::ai::modelReasoningItem(QStringLiteral("ollama"), QStringLiteral("Hmm."))},
        {.type = OpenAIHistoryItem::Type::FunctionCall,
         .text = {},
         .call_id = QStringLiteral("x2sZKsj3Sb9YSmCESTDtKUNpInEM8Ra7"),
         .name = QStringLiteral("read_file"),
         .arguments_json = QStringLiteral(R"({"path":"notes.md"})"),
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::FunctionCall,
         .text = {},
         .call_id = QStringLiteral("DP0zKjko82IEzOjq6BfekoMhRSIhNFr7"),
         .name = QStringLiteral("bash"),
         .arguments_json = QStringLiteral(R"({"cmd":"pwd"})"),
         .output = {},
         .opaque = {}},
        {.type = OpenAIHistoryItem::Type::FunctionOutput,
         .text = {},
         .call_id = QStringLiteral("x2sZKsj3Sb9YSmCESTDtKUNpInEM8Ra7"),
         .name = {},
         .arguments_json = {},
         .output = QStringLiteral("Synthetic notes: capture only."),
         .opaque = {}},
    };
}

}  // namespace

// The recorded follow-up (05) sent the two calls in one assistant message with their arguments as
// objects, and each result as a tool message naming its function.
void AiModelWireOllamaTests::historyReplaysCallsAsObjectsAndResultsByName() {
    OpenAIResponseRequest request = simpleRequest();
    request.input.clear();
    request.history = readAndRunHistory();
    request.function_outputs = {{.call_id = QStringLiteral("DP0zKjko82IEzOjq6BfekoMhRSIhNFr7"),
                                 .output = QStringLiteral("/synthetic")}};
    const QJsonArray messages = bodyOf(request).value(QStringLiteral("messages")).toArray();
    const QJsonArray recorded = sak::test::vendorCapture(kVendor,
                                                         QStringLiteral("05-tool-follow-up"))
                                    .value(QStringLiteral("request"))
                                    .toObject()
                                    .value(QStringLiteral("body"))
                                    .toObject()
                                    .value(QStringLiteral("messages"))
                                    .toArray();
    QCOMPARE(messages.size(), 5);  // system, user, assistant, tool, tool
    const QJsonObject assistant = messages.at(2).toObject();
    QCOMPARE(assistant.value(QStringLiteral("role")).toString(), QStringLiteral("assistant"));
    QCOMPARE(assistant.value(QStringLiteral("thinking")).toString(), QStringLiteral("Hmm."));
    const QJsonArray calls = assistant.value(QStringLiteral("tool_calls")).toArray();
    const QJsonArray recorded_calls =
        recorded.at(2).toObject().value(QStringLiteral("tool_calls")).toArray();
    QCOMPARE(calls.size(), recorded_calls.size());
    for (qsizetype index = 0; index < calls.size(); ++index) {
        const QJsonObject sent =
            calls.at(index).toObject().value(QStringLiteral("function")).toObject();
        const QJsonObject was =
            recorded_calls.at(index).toObject().value(QStringLiteral("function")).toObject();
        QCOMPARE(sent.value(QStringLiteral("name")), was.value(QStringLiteral("name")));
        QCOMPARE(sent.value(QStringLiteral("arguments")), was.value(QStringLiteral("arguments")));
    }
    QCOMPARE(messages.at(3).toObject(), recorded.at(3).toObject());
    QCOMPARE(messages.at(4).toObject(), recorded.at(4).toObject());

    // Another wire's reasoning item is not Ollama's thinking.
    request.history[1].opaque.insert(QStringLiteral("format"), QStringLiteral("anthropic"));
    const QJsonArray foreign = bodyOf(request).value(QStringLiteral("messages")).toArray();
    QVERIFY(!foreign.at(2).toObject().contains(QStringLiteral("thinking")));
    request.function_outputs = {
        {.call_id = QStringLiteral("other"), .output = QStringLiteral("x")}};
    const auto orphan = encodeFor(request);
    QVERIFY(!orphan);
    QCOMPARE(orphan.error(),
             QStringLiteral("Tool result other does not follow its call in the history"));
}

void AiModelWireOllamaTests::imagesAndTextAttachmentsGoInTheUserMessage() {
    OpenAIResponseRequest request = simpleRequest();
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
    };
    const QJsonObject user =
        bodyOf(request).value(QStringLiteral("messages")).toArray().at(1).toObject();
    QCOMPARE(user.value(QStringLiteral("content")).toString(),
             QStringLiteral("What time is it?\n\nContext: notes.txt\nhello"));
    QCOMPARE(user.value(QStringLiteral("images")).toArray(),
             QJsonArray{QStringLiteral("iVBORw0KGgo=")});
    request.attachments = {{.type = sak::ai::OpenAIInputAttachment::Type::File,
                            .label = {},
                            .text = {},
                            .image_url = {},
                            .filename = QStringLiteral("report.pdf"),
                            .file_data = QStringLiteral("JVBERi0xLjQ=")}};
    const auto pdf = encodeFor(request);
    QVERIFY(!pdf);
    QCOMPARE(pdf.error(),
             QStringLiteral("report.pdf cannot be sent: Ollama takes text and images only"));
}

void AiModelWireOllamaTests::wireRefusesWhatOllamaDoesNotTake() {
    OpenAIResponseRequest request = simpleRequest();
    request.previous_response_id = QStringLiteral("r1");
    QVERIFY(!encodeFor(request));
    request.previous_response_id.clear();
    request.enable_web_search = true;
    const auto search = encodeFor(request);
    QVERIFY(!search);
    QCOMPARE(search.error(), QStringLiteral("Web search is not available with Ollama (local)"));
    request.enable_web_search = false;
    QVERIFY(!OllamaWire().encode(request, *row(QStringLiteral("ollama-openai")), kModel, {}));
    QVERIFY(!OllamaWire().encode(request, *row(), QStringLiteral(" "), {}));
}

void AiModelWireOllamaTests::recordedAnswersDecodeWithTheirUsage() {
    const auto plain = replayStep(QStringLiteral("03-plain-stream"));
    QVERIFY2(plain.result, qPrintable(errorOf(plain)));
    QCOMPARE(plain.result->output_text, QStringLiteral("Hello there friend!"));
    QCOMPARE(plain.deltas.join(QString()), plain.result->output_text);
    QCOMPARE(plain.result->usage.input_tokens, qint64{14});
    QCOMPARE(plain.result->usage.output_tokens, qint64{5});
    QCOMPARE(plain.result->usage.total_tokens, qint64{19});
    const auto follow_up = replayStep(QStringLiteral("05-tool-follow-up"));
    QVERIFY2(follow_up.result, qPrintable(errorOf(follow_up)));
    QVERIFY(follow_up.result->output_text.startsWith(QStringLiteral("The content of notes.md")));
    QCOMPARE(follow_up.result->usage.input_tokens, qint64{310});
    QCOMPARE(follow_up.result->usage.cached_input_tokens, qint64{282});
    // A cached part larger than the prompt is no usage at all.
    const auto impossible =
        replayBytes(changedLines(QStringLiteral("03-plain-stream"), [](QJsonObject* line) {
            if (line->value(QStringLiteral("done")).toBool()) {
                line->insert(QStringLiteral("prompt_eval_cached_count"), 99);
            }
        }));
    QVERIFY2(impossible.result, qPrintable(errorOf(impossible)));
    QCOMPARE(impossible.result->usage.total_tokens, qint64{0});
    // A whole (non-streamed) answer decodes under the same rules.
    const QList<QJsonObject> recorded = lines(QStringLiteral("04-two-tool-stream"));
    const auto whole = OllamaWire().decode(QJsonDocument(recorded.last()).toJson());
    QVERIFY2(whole, qPrintable(whole ? QString() : whole.error()));
    QCOMPARE(whole->function_calls.size(), 2);
}

// Ollama may send two calls in one line (04) or one per line after its thinking (09): either way
// both are handed on, in order, with Ollama's own ids and their arguments as compact objects.
void AiModelWireOllamaTests::recordedCallsDecodeInOrder() {
    for (const char* step : {"04-two-tool-stream", "09-two-tool-chunks"}) {
        const auto replay = replayStep(QString::fromLatin1(step));
        QVERIFY2(replay.result,
                 qPrintable(QString::fromLatin1(step) + QLatin1Char(' ') + errorOf(replay)));
        QCOMPARE(replay.result->function_calls.size(), 2);
        QCOMPARE(replay.result->function_calls.at(0).name, QStringLiteral("read_file"));
        QCOMPARE(replay.result->function_calls.at(0).arguments_json,
                 QStringLiteral(R"({"path":"notes.md"})"));
        QCOMPARE(replay.result->function_calls.at(1).name, QStringLiteral("bash"));
        QCOMPARE(replay.result->function_calls.at(1).arguments_json,
                 QStringLiteral(R"({"cmd":"pwd"})"));
    }
    QCOMPARE(replayStep(QStringLiteral("04-two-tool-stream")).result->function_calls.at(0).call_id,
             QStringLiteral("x2sZKsj3Sb9YSmCESTDtKUNpInEM8Ra7"));
    // A call Ollama names no id gets one made from the answer's own timestamp: the same answer
    // always gives the same id, and the two calls differ.
    const QByteArray idless =
        changedLines(QStringLiteral("04-two-tool-stream"), [](QJsonObject* line) {
            changeCalls(line, [](QJsonObject* call) { call->remove(QStringLiteral("id")); });
        });
    const auto first = replayBytes(idless);
    const auto again = replayBytes(idless);
    QVERIFY2(first.result, qPrintable(errorOf(first)));
    const QString id = first.result->function_calls.at(0).call_id;
    QVERIFY(id.startsWith(QStringLiteral("call_")));
    QCOMPARE(again.result->function_calls.at(0).call_id, id);
    QVERIFY(first.result->function_calls.at(1).call_id != id);
}

void AiModelWireOllamaTests::recordedThinkingIsKeptForTheModelThatThoughtIt() {
    const auto replay = replayStep(QStringLiteral("06-thinking-on"));
    QVERIFY2(replay.result, qPrintable(errorOf(replay)));
    QCOMPARE(replay.result->output_text, QStringLiteral("2 + 3 = 5."));
    QVERIFY(!replay.deltas.join(QString()).contains(QStringLiteral("Okay")));  // never shown
    QCOMPARE(replay.result->reasoning_items.size(), 1);
    const QString thinking = sak::ai::modelReasoningContent(replay.result->reasoning_items.first(),
                                                            QStringLiteral("ollama"));
    QVERIFY(thinking.startsWith(QStringLiteral("Okay, the user is asking")));
    const auto off = replayStep(QStringLiteral("07-thinking-off"));
    QVERIFY2(off.result, qPrintable(errorOf(off)));
    QVERIFY(off.result->reasoning_items.isEmpty());
}

void AiModelWireOllamaTests::recordedErrorIsReadAsItsMessage() {
    const QJsonObject capture = sak::test::vendorCapture(kVendor,
                                                         QStringLiteral("08-unknown-model"));
    QCOMPARE(sak::test::captureResponse(capture).value(QStringLiteral("status")).toInt(), 404);
    QCOMPARE(OllamaWire().decodeApiError(sak::test::captureBody(capture)),
             QStringLiteral("model 'no-such-model-m95' not found"));
    QVERIFY(!OllamaWire().decode(sak::test::captureBody(capture)));
}

void AiModelWireOllamaTests::callMissingItsNameOrWithBadArgumentsPoisonsTheBatch() {
    const auto nameless =
        replayBytes(changedLines(QStringLiteral("04-two-tool-stream"), [](QJsonObject* line) {
            changeCalls(line, [](QJsonObject* call) {
                if (call->value(QStringLiteral("id")).toString().startsWith(u'D')) {
                    QJsonObject function = call->value(QStringLiteral("function")).toObject();
                    function.remove(QStringLiteral("name"));
                    call->insert(QStringLiteral("function"), function);
                }
            });
        }));
    QCOMPARE(errorOf(nameless),
             QStringLiteral("The model's response contained a function call missing its id or "
                            "name"));
    const auto text_args =
        replayBytes(changedLines(QStringLiteral("04-two-tool-stream"), [](QJsonObject* line) {
            changeCalls(line, [](QJsonObject* call) {
                QJsonObject function = call->value(QStringLiteral("function")).toObject();
                function.insert(QStringLiteral("arguments"), QStringLiteral("{\"cmd\":\"pwd\"}"));
                call->insert(QStringLiteral("function"), function);
            });
        }));
    QCOMPARE(errorOf(text_args),
             QStringLiteral("The model's response contained a function call whose arguments are "
                            "not a JSON object"));
}

// Ollama sends each call whole: the same index or id again is a stream S.A.K. cannot trust.
void AiModelWireOllamaTests::theSameCallTwiceIsRefused() {
    QList<QJsonObject> recorded = lines(QStringLiteral("09-two-tool-chunks"));
    QJsonObject repeat;
    for (const QJsonObject& line : recorded) {
        if (line.value(QStringLiteral("message"))
                .toObject()
                .contains(QStringLiteral("tool_calls"))) {
            repeat = line;
            break;
        }
    }
    QVERIFY(!repeat.isEmpty());
    recorded.insert(recorded.size() - 1, repeat);
    QCOMPARE(errorOf(replayBytes(joined(recorded))),
             QStringLiteral("The model sent a tool call S.A.K. cannot place"));
}

void AiModelWireOllamaTests::doneReasonsThatDidNotCompleteAreRefused() {
    const auto reason = [](const QJsonValue& value) {
        return changedLines(QStringLiteral("03-plain-stream"), [value](QJsonObject* line) {
            if (line->value(QStringLiteral("done")).toBool()) {
                line->insert(QStringLiteral("done_reason"), value);
            }
        });
    };
    QCOMPARE(errorOf(replayBytes(reason(QStringLiteral("length")))),
             QStringLiteral("The model's answer was cut off at its output limit"));
    QCOMPARE(errorOf(replayBytes(reason(QStringLiteral("unload")))),
             QStringLiteral("The model's response did not complete (done_reason: unload)"));
    QCOMPARE(errorOf(replayBytes(reason(QStringLiteral("stop")))), QString());
}

void AiModelWireOllamaTests::streamErrorsAndBrokenLinesAreRefused() {
    QList<QJsonObject> recorded = lines(QStringLiteral("03-plain-stream"));
    QList<QJsonObject> with_error = recorded;
    with_error.insert(1, QJsonObject{{QStringLiteral("error"), QStringLiteral("out of memory")}});
    QCOMPARE(errorOf(replayBytes(joined(with_error))),
             QStringLiteral("The model's stream reported an error: out of memory"));
    QByteArray not_json = joined(recorded);
    not_json.insert(0, "{not json\n");
    QCOMPARE(errorOf(replayBytes(not_json)), QStringLiteral("The model's stream line is not JSON"));
    QList<QJsonObject> after_done = recorded;
    after_done.append(recorded.first());
    QCOMPARE(errorOf(replayBytes(joined(after_done))),
             QStringLiteral("The model's stream continued after its final event"));
    QList<QJsonObject> cut = recorded;
    cut.removeLast();  // no line with done true
    QCOMPARE(errorOf(replayBytes(joined(cut))),
             QStringLiteral("The model's response ended before it completed"));
}

void AiModelWireOllamaTests::modelListIsTheTagsAndTheirToolsCapability() {
    const ModelVendorPreset* vendor = row();
    QVERIFY(vendor != nullptr);
    QCOMPARE(OllamaWire().encodeModelsList(*vendor).path, QStringLiteral("/api/tags"));
    const QByteArray tags =
        sak::test::captureBody(sak::test::vendorCapture(kVendor, QStringLiteral("02-tags")));
    const auto models = OllamaWire().decodeModelsList(tags);
    QVERIFY2(models, qPrintable(models ? QString() : models.error()));
    QCOMPARE(models->size(), 7);
    QVERIFY(models->contains(kModel));
    QVERIFY(models->contains(QStringLiteral("nomic-embed-text:latest")));
    QVERIFY(!OllamaWire().decodeModelsList(QByteArrayLiteral(R"({"data":[]})")));
    // The tags name each model's capabilities: "tools" is a models-list fact.
    for (const QJsonValue& value :
         QJsonDocument::fromJson(tags).object().value(QStringLiteral("models")).toArray()) {
        const auto record = sak::ai::ModelCapabilityRecord::fromModelsListEntry(*vendor,
                                                                                value.toObject());
        const bool tools = value.toObject()
                               .value(QStringLiteral("capabilities"))
                               .toArray()
                               .contains(QJsonValue(QStringLiteral("tools")));
        QCOMPARE(record.tool_calling.state,
                 tools ? sak::ai::CapabilityState::Yes : sak::ai::CapabilityState::No);
        QCOMPARE(record.tool_calling.source, sak::ai::CapabilitySource::ModelsList);
        QVERIFY(!record.context_window.value.has_value());  // not the context S.A.K. runs with
    }
}

// ModelClient against a loopback server streaming the recorded two-call answer as JSON lines:
// no credential header (a local server needs none), num_ctx in the body, both calls handed on only
// from the line with done true.
void AiModelWireOllamaTests::modelClientRunsAToolTurnOverJsonLines() {
    const QByteArray body = sak::test::captureBody(
        sak::test::vendorCapture(kVendor, QStringLiteral("09-two-tool-chunks")));
    sak::test::LoopbackHttpReply reply{
        .head = "HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\n",
        .pieces = {body.left(body.size() / 2).toStdString(),
                   body.mid(body.size() / 2).toStdString()},
        .pause_ms = 0,
        .hold_ms = 0};
    sak::test::ScriptedLoopbackHttpServer server({reply});
    QVERIFY(server.listening());
    const auto vendors = sak::test::catalogueWithVendorAt(kVendor, server.origin());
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
    OpenAIResponseRequest request = simpleRequest(QStringLiteral("qwen3:1.7b"));
    request.enable_local_tools = true;
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QVERIFY2(failed.isEmpty(), qPrintable(failed.join(QStringLiteral("; "))));
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.first().function_calls.size(), 2);
    QCOMPARE(server.requests().size(), size_t{1});
    const std::string sent = server.requests().front();
    QVERIFY(sent.starts_with("POST /api/chat HTTP/1.1"));
    QVERIFY(lower(sent).find("authorization:") == std::string::npos);
    QVERIFY(sent.find(R"("num_ctx":32768)") != std::string::npos);
}

// The turn engine's one continuation (plan 0.3): an assembler opted in takes a reply cut off at
// its output limit as the text so far, with output_limited set and every tool call dropped; one
// not opted in (every other caller) refuses it exactly as before; a complete reply is never
// output_limited.
void AiModelWireOllamaTests::outputLimitedReplyIsPartialTextOnlyWhenOptedIn() {
    const QString step = QStringLiteral("04-two-tool-stream");
    const auto whole = replayStep(step);
    QVERIFY2(whole.result, qPrintable(errorOf(whole)));
    QVERIFY(!whole.result->function_calls.isEmpty());
    const QByteArray cut = changedLines(step, [](QJsonObject* line) {
        if (line->value(QStringLiteral("done")).toBool()) {
            line->insert(QStringLiteral("done_reason"), QStringLiteral("length"));
        }
    });
    QCOMPARE(errorOf(replayBytes(cut)),
             QStringLiteral("The model's answer was cut off at its output limit"));
    const auto partial = sak::test::replayJsonLines(OllamaWire(), cut, true);
    QVERIFY2(partial.result, qPrintable(errorOf(partial)));
    QVERIFY(partial.result->output_limited);
    QVERIFY(partial.result->function_calls.isEmpty());
    QCOMPARE(partial.result->output_text, whole.result->output_text);
    const auto complete =
        sak::test::replayJsonLines(OllamaWire(), changedLines(step, [](QJsonObject*) {}), true);
    QVERIFY(complete.result && !complete.result->output_limited);
    // A text answer cut at its cap keeps the text written before it, flagged as cut.
    const QString answer_step = QStringLiteral("03-plain-stream");
    const auto answered = replayStep(answer_step);
    QVERIFY2(answered.result, qPrintable(errorOf(answered)));
    QVERIFY(!answered.result->output_text.isEmpty());
    const QByteArray cut_answer = changedLines(answer_step, [](QJsonObject* line) {
        if (line->value(QStringLiteral("done")).toBool()) {
            line->insert(QStringLiteral("done_reason"), QStringLiteral("length"));
        }
    });
    const auto written = sak::test::replayJsonLines(OllamaWire(), cut_answer, true);
    QVERIFY2(written.result, qPrintable(errorOf(written)));
    QVERIFY(written.result->output_limited);
    QCOMPARE(written.result->output_text, answered.result->output_text);
}

// The session tools are offered without the local tools (Chat and Research, owner 2026-11-27):
// exactly the session list, in this wire's form; with the flag off, no tool list at all.
void AiModelWireOllamaTests::sessionToolsAreOfferedWithoutLocalTools() {
    OpenAIResponseRequest request = simpleRequest();
    request.enable_session_tools = true;
    request.session_tool_definitions = {fakeSessionTool()};
    const QJsonArray tools = bodyOf(request).value(QStringLiteral("tools")).toArray();
    QCOMPARE(tools.size(), qsizetype{1});
    QCOMPARE(tools.at(0)
                 .toObject()
                 .value(QStringLiteral("function"))
                 .toObject()
                 .value(QStringLiteral("name"))
                 .toString(),
             QStringLiteral("ask_user"));
    request.enable_session_tools = false;
    QVERIFY(!bodyOf(request).contains(QStringLiteral("tools")));
}

QTEST_GUILESS_MAIN(AiModelWireOllamaTests)
#include "test_ai_model_wire_ollama.moc"
