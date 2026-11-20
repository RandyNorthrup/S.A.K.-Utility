// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_responses_payload_golden.cpp
/// @brief The exact bytes S.A.K. sends to OpenAI's Responses API, pinned per request shape.
///
/// The Responses payload builder moved out of OpenAIResponsesClient into ResponsesWire
/// (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1 and 6, "Encode goldens"); the client itself was
/// retired when ModelClient took its place. These goldens were written by the code BEFORE the
/// move, so the move is proved to change no byte of any request: every
/// field path the builder has (input as a string or as items, each attachment type, function
/// outputs, untrusted messages, reasoning effort, previous_response_id, safety_identifier,
/// truncation, prompt_cache_key, web search on and off, local tools on and off) is one case.
///
/// A case whose golden is missing or differs writes what the builder produced to
/// ai_payload_actual/<case>.json in the working directory, so a reviewer can diff it.

#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/openai_response_types.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

#include <functional>

using sak::ai::OpenAIFunctionOutput;
using sak::ai::OpenAIInputAttachment;
using sak::ai::OpenAIInputMessage;
using sak::ai::OpenAIResponseRequest;

namespace {

QString goldenPath(const QString& name) {
    return QString::fromUtf8(SAK_AI_VENDOR_FIXTURE_DIR) + QStringLiteral("/openai/payload/") +
           name + QStringLiteral(".json");
}

/// The golden's bytes without the line end the repository's end-of-file rule adds.
QByteArray readGolden(const QString& name) {
    QFile file(goldenPath(name));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QByteArray bytes = file.readAll();
    while (bytes.endsWith('\n') || bytes.endsWith('\r')) {
        bytes.chop(1);
    }
    return bytes;
}

void writeActual(const QString& name, const QByteArray& bytes) {
    const QString folder = QDir::current().filePath(QStringLiteral("ai_payload_actual"));
    QDir().mkpath(folder);
    QFile file(QDir(folder).filePath(name + QStringLiteral(".json")));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(bytes);
    }
}

OpenAIResponseRequest baseRequest() {
    OpenAIResponseRequest request;
    request.vendor_id = QStringLiteral("openai");
    request.model = QStringLiteral("gpt-5.6-sol");
    request.instructions = QStringLiteral("You are the S.A.K. Utility assistant.\nBe brief.");
    // Quotes and a backslash, which the JSON writer escapes. (Non-ASCII text is checked by
    // nonAsciiTextIsSentAsUtf8: the repository's fixtures are ASCII only.)
    request.input = QStringLiteral("Why is the PC slow? \"quoted\" and \\ backslash, cafe.");
    return request;
}

OpenAIInputAttachment textAttachment(const QString& label, const QString& text) {
    OpenAIInputAttachment attachment;
    attachment.type = OpenAIInputAttachment::Type::Text;
    attachment.label = label;
    attachment.text = text;
    return attachment;
}

OpenAIInputAttachment imageAttachment(const QString& url, const QString& detail) {
    OpenAIInputAttachment attachment;
    attachment.type = OpenAIInputAttachment::Type::Image;
    attachment.image_url = url;
    attachment.detail = detail;
    return attachment;
}

OpenAIInputAttachment fileAttachment(const QString& filename,
                                     const QString& data,
                                     const QString& detail) {
    OpenAIInputAttachment attachment;
    attachment.type = OpenAIInputAttachment::Type::File;
    attachment.filename = filename;
    attachment.file_data = data;
    attachment.detail = detail;
    return attachment;
}

OpenAIInputMessage untrusted(const QString& text) {
    OpenAIInputMessage message;
    message.text = text;
    return message;
}

using RequestCase = std::pair<QString, std::function<OpenAIResponseRequest()>>;

QVector<RequestCase> inputCases() {
    return {
        {QStringLiteral("plain_input"), [] { return baseRequest(); }},
        {QStringLiteral("model_trimmed"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.model = QStringLiteral("  gpt-5.6-terra \t");
             return request;
         }},
        {QStringLiteral("attachments_every_type"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.attachments = {
                 textAttachment(QStringLiteral("event.log"), QStringLiteral("line 1\nline 2")),
                 textAttachment(QString(), QStringLiteral("unlabelled text")),
                 imageAttachment(QStringLiteral("data:image/png;base64,iVBORw0KGgo="),
                                 QStringLiteral("high")),
                 imageAttachment(QStringLiteral("   "), QStringLiteral("low")),
                 fileAttachment(QStringLiteral(" report.pdf "),
                                QStringLiteral("data:application/pdf;base64,JVBERi0="),
                                QStringLiteral("auto")),
                 fileAttachment(QString(), QString(), QStringLiteral("high")),
                 fileAttachment(
                     QStringLiteral("only-name.txt"), QString(), QStringLiteral(" low ")),
             };
             return request;
         }},
        {QStringLiteral("attachments_without_input"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.input.clear();
             request.attachments = {textAttachment(QStringLiteral("a.txt"), QStringLiteral("a"))};
             return request;
         }},
        {QStringLiteral("function_outputs"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.input.clear();
             request.function_outputs = {
                 OpenAIFunctionOutput{QStringLiteral("call_1"), QStringLiteral("{\"exit\":0}")},
                 OpenAIFunctionOutput{QStringLiteral("call_2"), QStringLiteral("done")}};
             request.previous_response_id = QStringLiteral("resp_prev");
             return request;
         }},
        {QStringLiteral("function_outputs_with_untrusted_context"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.function_outputs = {
                 OpenAIFunctionOutput{QStringLiteral("call_9"), QStringLiteral("output")}};
             request.untrusted_input_messages = {untrusted(QStringLiteral("page text"))};
             request.attachments = {textAttachment(QStringLiteral("x"), QStringLiteral("y"))};
             return request;
         }},
        {QStringLiteral("untrusted_messages_with_input"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.untrusted_input_messages = {untrusted(QStringLiteral("first")),
                                                 untrusted(QStringLiteral("second"))};
             return request;
         }},
        {QStringLiteral("untrusted_messages_only"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.input.clear();
             request.untrusted_input_messages = {untrusted(QStringLiteral("only this"))};
             return request;
         }},
    };
}

QVector<RequestCase> optionCases() {
    return {
        // The capped twin of plain_input: while a per-chat dollar cap is set, every metered
        // request names an output cap of 16,000 tokens (plan 4.5, the P3a-2 ruling); the uncapped
        // goldens stay byte for byte as they were.
        {QStringLiteral("plain_input_capped"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.max_output_tokens = 16'000;
             return request;
         }},
        {QStringLiteral("optional_fields"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.reasoning_effort = QStringLiteral(" High ");
             request.previous_response_id = QStringLiteral(" resp_abc ");
             request.safety_identifier = QStringLiteral(" sak-user-1 ");
             request.truncation = QStringLiteral(" disabled ");
             request.prompt_cache_key = QStringLiteral(" sak-session-7 ");
             return request;
         }},
        {QStringLiteral("optional_fields_blank"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.reasoning_effort = QStringLiteral("none");
             request.previous_response_id = QStringLiteral("   ");
             request.safety_identifier = QStringLiteral(" ");
             request.truncation = QStringLiteral("\t");
             request.prompt_cache_key = QStringLiteral("  ");
             return request;
         }},
        {QStringLiteral("web_search_only"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.enable_web_search = true;
             return request;
         }},
        {QStringLiteral("local_tools_only"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.enable_local_tools = true;
             return request;
         }},
        {QStringLiteral("web_search_and_local_tools"),
         [] {
             OpenAIResponseRequest request = baseRequest();
             request.enable_web_search = true;
             request.enable_local_tools = true;
             request.reasoning_effort = QStringLiteral("medium");
             request.prompt_cache_key = QStringLiteral("sak-session-1");
             request.truncation = QStringLiteral("disabled");
             return request;
         }},
    };
}

}  // namespace

class AiResponsesPayloadGoldenTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void payloadMatchesGolden_data();
    void payloadMatchesGolden();
    void nonAsciiTextIsSentAsUtf8();
    void refusedRequestsBuildNoPayload();
    void wireEncodesTheGoldenBytes();
    void streamAddsOnlyTheStreamMember();
    void noCredentialComesFromTheWire();
};

namespace {

/// The bytes the retired OpenAIResponsesClient sent (its buildResponsePayloadForTesting was this
/// call): the request's own model, not streamed.
QByteArray clientPayload(const OpenAIResponseRequest& request) {
    return sak::ai::ResponsesWire::buildPayload(request, request.model, false);
}

}  // namespace

void AiResponsesPayloadGoldenTests::payloadMatchesGolden_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<int>("index");
    const QVector<RequestCase> cases = inputCases() + optionCases();
    for (int index = 0; index < cases.size(); ++index) {
        QTest::newRow(qPrintable(cases.at(index).first)) << cases.at(index).first << index;
    }
}

void AiResponsesPayloadGoldenTests::payloadMatchesGolden() {
    QFETCH(QString, name);
    QFETCH(int, index);
    const QVector<RequestCase> cases = inputCases() + optionCases();
    const QByteArray actual = clientPayload(cases.at(index).second());
    QVERIFY2(!actual.isEmpty(), "every golden case is a request the builder accepts");
    const QByteArray golden = readGolden(name);
    if (actual != golden) {
        writeActual(name, actual);
    }
    QVERIFY2(!golden.isEmpty(),
             qPrintable(QStringLiteral("no golden at %1").arg(goldenPath(name))));
    QCOMPARE(actual, golden);
}

// The same request with one non-ASCII letter differs from the golden only in that letter, sent as
// raw UTF-8 (C3 A9), not as a \u escape.
void AiResponsesPayloadGoldenTests::nonAsciiTextIsSentAsUtf8() {
    OpenAIResponseRequest request = baseRequest();
    request.input.replace(QStringLiteral("cafe."), QString::fromUtf8("caf\xC3\xA9."));
    QByteArray payload = clientPayload(request);
    QVERIFY(payload.contains(QByteArrayLiteral("caf\xC3\xA9.")));
    payload.replace(QByteArrayLiteral("caf\xC3\xA9."), QByteArrayLiteral("cafe."));
    QCOMPARE(payload, readGolden(QStringLiteral("plain_input")));
}

// A request the client refuses (an upstream validation error, an untrusted message with no text)
// builds no payload at all, so nothing half-built can reach the wire.
void AiResponsesPayloadGoldenTests::refusedRequestsBuildNoPayload() {
    OpenAIResponseRequest invalid = baseRequest();
    invalid.validation_error = QStringLiteral("attachment too large");
    QVERIFY(clientPayload(invalid).isEmpty());
    OpenAIResponseRequest empty_message = baseRequest();
    empty_message.untrusted_input_messages = {untrusted(QStringLiteral("  "))};
    QVERIFY(clientPayload(empty_message).isEmpty());
}

namespace {

/// OpenAI's catalogue row, as much of it as the Responses wire reads; built here so this test does
/// not depend on the compiled-in catalogue (test_ai_model_wire_responses checks the real row).
sak::ai::ModelVendorPreset openAiPreset() {
    sak::ai::ModelVendorPreset preset;
    preset.id = QStringLiteral("openai");
    preset.family = sak::ai::ModelWireFamily::Responses;
    preset.server_side_state = true;
    preset.row = QJsonObject{{QStringLiteral("wire_path"), QStringLiteral("/v1/responses")}};
    return preset;
}

}  // namespace

// After the move: the wire's own entry points give the golden bytes, through the client's test
// hook and directly, so the client and every future caller of the wire send the same request.
void AiResponsesPayloadGoldenTests::wireEncodesTheGoldenBytes() {
    const sak::ai::ResponsesWire wire;
    for (const RequestCase& request_case : inputCases() + optionCases()) {
        const OpenAIResponseRequest request = request_case.second();
        const QByteArray golden = readGolden(request_case.first);
        QVERIFY2(!golden.isEmpty(), qPrintable(request_case.first));
        QCOMPARE(sak::ai::ResponsesWire::buildPayload(request, request.model, false), golden);
        const auto encoded =
            wire.encode(request, openAiPreset(), request.model, sak::ai::ModelWireOptions{});
        QVERIFY2(encoded.has_value(), qPrintable(encoded ? QString() : encoded.error()));
        QCOMPARE(encoded->body, golden);
        QCOMPARE(encoded->path, QStringLiteral("/v1/responses"));
        QCOMPARE(encoded->method, QByteArrayLiteral("POST"));
    }
}

// stream:true is the only difference a streamed request makes: the same bytes with the one member
// "stream":true, which QJsonObject places in its sorted position.
void AiResponsesPayloadGoldenTests::streamAddsOnlyTheStreamMember() {
    for (const RequestCase& request_case : inputCases() + optionCases()) {
        const OpenAIResponseRequest request = request_case.second();
        const QByteArray plain =
            sak::ai::ResponsesWire::buildPayload(request, request.model, false);
        const QByteArray streamed =
            sak::ai::ResponsesWire::buildPayload(request, request.model, true);
        QVERIFY(streamed != plain);
        QJsonObject streamed_object = QJsonDocument::fromJson(streamed).object();
        QCOMPARE(streamed_object.value(QStringLiteral("stream")), QJsonValue(true));
        streamed_object.remove(QStringLiteral("stream"));
        QCOMPARE(QJsonDocument(streamed_object).toJson(QJsonDocument::Compact), plain);
        QByteArray without_member = streamed;
        QVERIFY(without_member.contains(QByteArrayLiteral("\"stream\":true")));
        without_member.replace(QByteArrayLiteral(",\"stream\":true"), QByteArray());
        QCOMPARE(without_member, plain);
    }
}

// A request carries no secret any more (plan 4.2), and the wire never adds one: every header it
// returns is the wire's own, so the credential can only be the transport's, bound to its origin.
void AiResponsesPayloadGoldenTests::noCredentialComesFromTheWire() {
    const sak::ai::ResponsesWire wire;
    for (const RequestCase& request_case : inputCases() + optionCases()) {
        const OpenAIResponseRequest request = request_case.second();
        for (const bool stream : {false, true}) {
            const auto encoded = wire.encode(request,
                                             openAiPreset(),
                                             request.model,
                                             sak::ai::ModelWireOptions{.stream = stream});
            QVERIFY2(encoded.has_value(), qPrintable(request_case.first));
            for (const auto& [name, value] : encoded->headers) {
                QVERIFY2(name.compare("Authorization", Qt::CaseInsensitive) != 0 &&
                             name.compare("api-key", Qt::CaseInsensitive) != 0 &&
                             name.compare("x-goog-api-key", Qt::CaseInsensitive) != 0,
                         qPrintable(request_case.first));
                QVERIFY(!value.contains("Bearer"));
            }
            QVERIFY(!encoded->body.contains("Bearer"));
        }
    }
}

QTEST_GUILESS_MAIN(AiResponsesPayloadGoldenTests)
#include "test_ai_responses_payload_golden.moc"
