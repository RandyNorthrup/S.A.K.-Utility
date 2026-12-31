// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_bedrock.cpp
/// @brief The AWS Bedrock Converse wire (ai_model_wire_bedrock.h), its credentials and its stream.
///
/// Contract tests only: no AWS credential exists, and the fixtures under
/// tests/fixtures/ai_vendors/bedrock are written from AWS's documented shapes, not captured (each
/// says so in its "source"); the bedrock row stays fixture:false. Covered: the request bytes
/// (system, alternating messages, toolUse and toolResult with Bedrock-safe ids, maxTokens only
/// when asked, toolSpec with toolChoice auto, the model id one encoded path segment) and the
/// refusals every wire keeps; the decode of a text and a tool-use answer; a ConverseStream answer
/// sent as AWS event-stream bytes through the transport's own decoder and the assembler; the
/// fail-closed rules (a call missing its id poisons the batch, a stopReason that did not complete,
/// an exception message, a toolUse delta for a block never started, anything after messageStop but
/// metadata); the credential: a Bedrock API key as Bearer, IAM Identity Center role credentials
/// signed into the request (SigV4) and bound to the region's runtime, refreshed near expiry; and
/// the transport carrying an event stream from a loopback server and refusing a bad checksum.

#include "sak/ai/ai_aws_event_stream.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_wire_bedrock.h"

#include "../support/ai_vendor_fixture.h"
#include "../support/aws_event_stream_frames.h"
#include "../support/loopback_http_server.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtTest/QtTest>

#include <optional>

using sak::ai::BedrockConverseWire;
using sak::ai::ModelWireOptions;
using sak::ai::OpenAIHistoryItem;
using sak::ai::OpenAIResponseRequest;

namespace {

constexpr auto kModel = "anthropic.claude-3-haiku-20240307-v1:0";
constexpr qsizetype kChunkBytes = 37;

const sak::ai::ModelVendorPreset& bedrockRow() {
    static const sak::ai::ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const auto* found = registry ? registry->vendor(QStringLiteral("bedrock")) : nullptr;
    return found != nullptr ? *found : kNone;
}

OpenAIResponseRequest plainRequest() {
    OpenAIResponseRequest request;
    request.vendor_id = QStringLiteral("bedrock");
    request.model = QString::fromLatin1(kModel);
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("Hello");
    return request;
}

QJsonObject bodyOf(const sak::ai::ModelWireHttpRequest& http) {
    return QJsonDocument::fromJson(http.body).object();
}

/// A stream's events fed through the event-stream decoder (as the transport feeds it) in small
/// chunks, then to a fresh assembler.
struct Streamed {
    std::expected<sak::ai::OpenAIResponseResult, QString> result{std::unexpected(QString())};
    QStringList deltas;
};

Streamed assemble(const QByteArray& bytes, bool accept_output_limited = false) {
    sak::ai::AwsEventStreamDecoder decoder;
    const auto assembler = BedrockConverseWire().streamAssembler();
    assembler->acceptOutputLimited(accept_output_limited);
    Streamed out;
    for (qsizetype at = 0; at < bytes.size(); at += kChunkBytes) {
        QVector<sak::ai::AwsEventStreamMessage> messages;
        if (auto fed = decoder.feed(
                QByteArrayView(bytes).sliced(at, std::min(kChunkBytes, bytes.size() - at)),
                &messages);
            !fed) {
            out.result = std::unexpected(fed.error());
            return out;
        }
        for (const auto& message : messages) {
            if (auto taken = assembler->feed(sak::ai::awsEventStreamSseEvent(message), &out.deltas);
                !taken) {
                out.result = std::unexpected(taken.error());
                return out;
            }
        }
    }
    if (auto ended = decoder.finish(); !ended) {
        out.result = std::unexpected(ended.error());
        return out;
    }
    out.result = assembler->finish();
    return out;
}

QByteArray streamEvent(const char* type, const QJsonObject& data) {
    return sak::test::awsEventFrame(type, QJsonDocument(data).toJson(QJsonDocument::Compact));
}

QJsonObject textDelta(int index, const char* text) {
    return QJsonObject{{QStringLiteral("contentBlockIndex"), index},
                       {QStringLiteral("delta"), QJsonObject{{QStringLiteral("text"), text}}}};
}

QJsonObject stopEvent(const char* reason) {
    return QJsonObject{{QStringLiteral("stopReason"), reason}};
}

sak::ai::ModelAwsRoleCredentials roleCredentials(qint64 expires_in_ms) {
    sak::ai::ModelAwsRoleCredentials role;
    role.credentials.access_key_id = QStringLiteral("ASIA") + QStringLiteral("TESTROLEKEY0001");
    role.credentials.secret_access_key = QStringLiteral("role-secret-") +
                                         QStringLiteral("0123456789abcdef");
    role.credentials.session_token = QStringLiteral("role-session-") +
                                     QStringLiteral("token-0123456789");
    role.expires_at_ms = QDateTime::currentMSecsSinceEpoch() + expires_in_ms;
    role.origin = QStringLiteral("https://bedrock-runtime.us-east-1.amazonaws.com");
    return role;
}

std::shared_ptr<sak::ai::ModelCredentialSource> bedrockSource(const QString& region) {
    auto source = std::make_shared<sak::ai::ModelCredentialSource>();
    sak::ai::ModelEndpointSettings endpoints;
    if (!region.isEmpty() && !endpoints.setAwsRegion(QStringLiteral("bedrock"), region)) {
        return nullptr;
    }
    source->setEndpointSettings(endpoints);
    return source;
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

class AiModelWireBedrockTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sessionToolsAreOfferedWithoutLocalTools();
    void outputLimitedReplyIsPartialTextOnlyWhenOptedIn();
    void theRowIsBedrockAndNotOffered();
    void encodeWritesTheConverseBytes();
    void encodeReplaysHistoryWithBedrockIdsAndTools();
    void encodeRefusesWhatBedrockCannotTake();
    void decodeReadsATextAnswerAndItsUsage();
    void decodeReadsAToolCall();
    void aStreamedToolCallAssemblesThroughTheEventStream();
    void aCallMissingItsIdPoisonsTheBatch();
    void anAnswerThatDidNotCompleteIsRefused();
    void anExceptionMessageRefusesTheStream();
    void aStreamOutOfOrderIsRefused();
    void aBedrockApiKeyTravelsAsBearer();
    void roleCredentialsSignTheRequestForTheirRegion();
    void theTransportCarriesAnEventStreamAndRefusesABadChecksum();
};

void AiModelWireBedrockTests::theRowIsBedrockAndNotOffered() {
    const auto& row = bedrockRow();
    QCOMPARE(row.id, QStringLiteral("bedrock"));
    QCOMPARE(row.family, sak::ai::ModelWireFamily::BedrockConverse);
    QCOMPARE(row.auth_header, sak::ai::ModelAuthHeader::SigV4);
    QVERIFY(!row.fixture);  // not offered until S.A.K. records a capture
    QCOMPARE(sak::ai::modelWireFor(row.family)->family(),
             sak::ai::ModelWireFamily::BedrockConverse);
}

void AiModelWireBedrockTests::encodeWritesTheConverseBytes() {
    OpenAIResponseRequest request = plainRequest();
    const auto http = BedrockConverseWire().encode(
        request, bedrockRow(), request.model, ModelWireOptions{.stream = false});
    QVERIFY2(http.has_value(), http.has_value() ? "" : qPrintable(http.error()));
    QCOMPARE(http->method, QByteArrayLiteral("POST"));
    QCOMPARE(http->path,
             QStringLiteral("/model/anthropic.claude-3-haiku-20240307-v1%3A0/converse"));
    QCOMPARE(http->body,
             QByteArrayLiteral(R"({"messages":[{"content":[{"text":"Hello"}],"role":"user"}],)"
                               R"("system":[{"text":"Be brief."}]})"));
    const auto streamed = BedrockConverseWire().encode(
        request, bedrockRow(), request.model, ModelWireOptions{.stream = true});
    QVERIFY(streamed.has_value());
    QVERIFY(streamed->path.endsWith(QStringLiteral("/converse-stream")));
    QCOMPARE(streamed->stream_format, sak::ai::ModelStreamFormat::AwsEventStream);
    QVERIFY(streamed->headers.contains(std::pair{
        QByteArrayLiteral("Accept"), QByteArrayLiteral("application/vnd.amazon.eventstream")}));
    // maxTokens only when the request names a cap.
    request.max_output_tokens = 512;
    const auto capped = BedrockConverseWire().encode(request, bedrockRow(), request.model, {});
    QVERIFY(capped.has_value());
    QCOMPARE(bodyOf(*capped).value(QStringLiteral("inferenceConfig")).toObject(),
             (QJsonObject{{QStringLiteral("maxTokens"), 512}}));
    QVERIFY(!bodyOf(*http).contains(QStringLiteral("inferenceConfig")));
}

void AiModelWireBedrockTests::encodeReplaysHistoryWithBedrockIdsAndTools() {
    OpenAIResponseRequest request = plainRequest();
    request.input.clear();
    request.enable_local_tools = true;
    request.history = {
        OpenAIHistoryItem{.type = OpenAIHistoryItem::Type::UserMessage,
                          .text = QStringLiteral("Check the PC"),
                          .call_id = {},
                          .name = {},
                          .arguments_json = {},
                          .output = {},
                          .opaque = {}},
        OpenAIHistoryItem{.type = OpenAIHistoryItem::Type::FunctionCall,
                          .text = {},
                          .call_id = QStringLiteral("call:1/odd"),
                          .name = QStringLiteral("get_system_info"),
                          .arguments_json = QStringLiteral(R"({"detail":"summary"})"),
                          .output = {},
                          .opaque = {}},
    };
    request.function_outputs = {
        {.call_id = QStringLiteral("call:1/odd"), .output = QStringLiteral("Windows 11")}};
    const auto http = BedrockConverseWire().encode(request, bedrockRow(), request.model, {});
    QVERIFY2(http.has_value(), http.has_value() ? "" : qPrintable(http.error()));
    const QJsonArray messages = bodyOf(*http).value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 3);
    const QJsonObject use = messages.at(1)
                                .toObject()
                                .value(QStringLiteral("content"))
                                .toArray()
                                .at(0)
                                .toObject()
                                .value(QStringLiteral("toolUse"))
                                .toObject();
    const QString id = use.value(QStringLiteral("toolUseId")).toString();
    static const QRegularExpression kBedrockId(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    QVERIFY2(kBedrockId.match(id).hasMatch(), qPrintable(id));
    QCOMPARE(
        use.value(QStringLiteral("input")).toObject().value(QStringLiteral("detail")).toString(),
        QStringLiteral("summary"));
    const QJsonObject result = messages.at(2)
                                   .toObject()
                                   .value(QStringLiteral("content"))
                                   .toArray()
                                   .at(0)
                                   .toObject()
                                   .value(QStringLiteral("toolResult"))
                                   .toObject();
    QCOMPARE(result.value(QStringLiteral("toolUseId")).toString(), id);
    const QJsonObject tools = bodyOf(*http).value(QStringLiteral("toolConfig")).toObject();
    QCOMPARE(tools.value(QStringLiteral("toolChoice")).toObject(),
             (QJsonObject{{QStringLiteral("auto"), QJsonObject{}}}));
    const QJsonObject first = tools.value(QStringLiteral("tools"))
                                  .toArray()
                                  .at(0)
                                  .toObject()
                                  .value(QStringLiteral("toolSpec"))
                                  .toObject();
    QVERIFY(!first.value(QStringLiteral("name")).toString().isEmpty());
    QVERIFY(first.value(QStringLiteral("inputSchema"))
                .toObject()
                .value(QStringLiteral("json"))
                .isObject());
}

void AiModelWireBedrockTests::encodeRefusesWhatBedrockCannotTake() {
    const BedrockConverseWire wire;
    OpenAIResponseRequest chained = plainRequest();
    chained.previous_response_id = QStringLiteral("resp_1");
    QVERIFY(!wire.encode(chained, bedrockRow(), chained.model, {}).has_value());
    OpenAIResponseRequest search = plainRequest();
    search.enable_web_search = true;
    QVERIFY(!wire.encode(search, bedrockRow(), search.model, {}).has_value());
    OpenAIResponseRequest orphan = plainRequest();
    orphan.function_outputs = {
        {.call_id = QStringLiteral("never-called"), .output = QStringLiteral("x")}};
    QVERIFY(!wire.encode(orphan, bedrockRow(), orphan.model, {}).has_value());
    OpenAIResponseRequest bitmap = plainRequest();
    sak::ai::OpenAIInputAttachment image;
    image.type = sak::ai::OpenAIInputAttachment::Type::Image;
    image.label = QStringLiteral("shot.bmp");
    image.image_url = QStringLiteral("data:image/bmp;base64,Qk0=");
    bitmap.attachments = {image};
    const auto refused = wire.encode(bitmap, bedrockRow(), bitmap.model, {});
    QVERIFY(!refused.has_value());
    QVERIFY2(refused.error().contains(QStringLiteral("PNG, JPEG, GIF or WebP")),
             qPrintable(refused.error()));
    sak::ai::ModelVendorPreset other = bedrockRow();
    other.family = sak::ai::ModelWireFamily::Anthropic;
    QVERIFY(!wire.encode(plainRequest(), other, QString::fromLatin1(kModel), {}).has_value());
}

void AiModelWireBedrockTests::decodeReadsATextAnswerAndItsUsage() {
    const QJsonObject capture = sak::test::vendorCapture(QStringLiteral("bedrock"),
                                                         QStringLiteral("doc-01-converse-text"));
    QVERIFY(!capture.isEmpty());
    const auto result = BedrockConverseWire().decode(sak::test::captureBody(capture));
    QVERIFY2(result.has_value(), result.has_value() ? "" : qPrintable(result.error()));
    QCOMPARE(result->output_text, QStringLiteral("BLUEBIRD"));
    QVERIFY(result->function_calls.isEmpty());
    QCOMPARE(result->usage.input_tokens, qint64{25});  // 21 fresh + 4 read from the cache
    QCOMPARE(result->usage.cached_input_tokens, qint64{4});
    QCOMPARE(result->usage.output_tokens, qint64{6});
}

void AiModelWireBedrockTests::decodeReadsAToolCall() {
    const QJsonObject capture = sak::test::vendorCapture(
        QStringLiteral("bedrock"), QStringLiteral("doc-02-converse-tool-use"));
    const auto result = BedrockConverseWire().decode(sak::test::captureBody(capture));
    QVERIFY2(result.has_value(), result.has_value() ? "" : qPrintable(result.error()));
    QCOMPARE(result->function_calls.size(), 1);
    QCOMPARE(result->function_calls.at(0).call_id,
             QStringLiteral("tooluse_kZJMlvQmRJ6eAyJE5GIl7Q"));
    QCOMPARE(result->function_calls.at(0).name, QStringLiteral("get_system_info"));
    QCOMPARE(result->function_calls.at(0).arguments_json,
             QStringLiteral(R"({"detail":"summary"})"));
    QCOMPARE(result->usage.input_tokens, qint64{120});
}

void AiModelWireBedrockTests::aStreamedToolCallAssemblesThroughTheEventStream() {
    const QJsonObject capture = sak::test::vendorCapture(
        QStringLiteral("bedrock"), QStringLiteral("doc-03-converse-stream-tool-use"));
    const Streamed streamed =
        assemble(sak::test::awsEventStreamOf(sak::test::captureEvents(capture)));
    QVERIFY2(streamed.result.has_value(),
             streamed.result.has_value() ? "" : qPrintable(streamed.result.error()));
    QCOMPARE(streamed.deltas, (QStringList{QStringLiteral("Reading "), QStringLiteral("it now.")}));
    QCOMPARE(streamed.result->output_text, QStringLiteral("Reading it now."));
    QCOMPARE(streamed.result->function_calls.size(), 1);
    QCOMPARE(streamed.result->function_calls.at(0).arguments_json,
             QStringLiteral(R"({"detail":"summary"})"));
    QCOMPARE(streamed.result->usage.output_tokens, qint64{44});
}

void AiModelWireBedrockTests::aCallMissingItsIdPoisonsTheBatch() {
    const QByteArray body = R"({"output":{"message":{"role":"assistant","content":[)"
                            R"({"toolUse":{"toolUseId":"ok_1","name":"a","input":{}}},)"
                            R"({"toolUse":{"name":"b","input":{}}}]}},"stopReason":"tool_use",)"
                            R"("usage":{"inputTokens":1,"outputTokens":1}})";
    const auto result = BedrockConverseWire().decode(body);
    QVERIFY(!result.has_value());
    QVERIFY2(result.error().contains(QStringLiteral("missing its id or name")),
             qPrintable(result.error()));
    const QByteArray not_object = R"({"output":{"message":{"role":"assistant","content":[)"
                                  R"({"toolUse":{"toolUseId":"ok_1","name":"a","input":[1]}}]}},)"
                                  R"("stopReason":"tool_use"})";
    QVERIFY(!BedrockConverseWire().decode(not_object).has_value());
    // The same in a stream: a started call with no id.
    const QByteArray stream =
        streamEvent("messageStart", {{QStringLiteral("role"), QStringLiteral("assistant")}}) +
        streamEvent("contentBlockStart",
                    {{QStringLiteral("contentBlockIndex"), 0},
                     {QStringLiteral("start"),
                      QJsonObject{{QStringLiteral("toolUse"),
                                   QJsonObject{{QStringLiteral("name"), "a"}}}}}}) +
        streamEvent("contentBlockStop", {{QStringLiteral("contentBlockIndex"), 0}}) +
        streamEvent("messageStop", stopEvent("tool_use"));
    const Streamed streamed = assemble(stream);
    QVERIFY(!streamed.result.has_value());
    QVERIFY2(streamed.result.error().contains(QStringLiteral("missing its id or name")),
             qPrintable(streamed.result.error()));
}

void AiModelWireBedrockTests::anAnswerThatDidNotCompleteIsRefused() {
    for (const char* reason : {"max_tokens",
                               "guardrail_intervened",
                               "content_filtered",
                               "model_context_window_exceeded"}) {
        const QByteArray body = QByteArrayLiteral(
                                    R"({"output":{"message":{"role":"assistant",)"
                                    R"("content":[{"text":"partial"}]}},"stopReason":")") +
                                reason + R"("})";
        const auto result = BedrockConverseWire().decode(body);
        QVERIFY2(!result.has_value(), reason);
    }
    // A stream that never sent messageStop.
    const Streamed cut =
        assemble(streamEvent("messageStart", {{QStringLiteral("role"), "assistant"}}) +
                 streamEvent("contentBlockDelta", textDelta(0, "half")));
    QVERIFY(!cut.result.has_value());
    QVERIFY2(cut.result.error().contains(QStringLiteral("ended before it completed")),
             qPrintable(cut.result.error()));
    // An error body is the vendor's message.
    QCOMPARE(BedrockConverseWire().decodeApiError(R"({"message":"The model is not available"})"),
             QStringLiteral("The model is not available"));
}

void AiModelWireBedrockTests::anExceptionMessageRefusesTheStream() {
    const Streamed streamed =
        assemble(streamEvent("messageStart", {{QStringLiteral("role"), "assistant"}}) +
                 streamEvent("contentBlockDelta", textDelta(0, "par")) +
                 sak::test::awsExceptionFrame("throttlingException", "Too many requests"));
    QVERIFY(!streamed.result.has_value());
    QVERIFY2(streamed.result.error().contains(QStringLiteral("throttlingException")) &&
                 streamed.result.error().contains(QStringLiteral("Too many requests")),
             qPrintable(streamed.result.error()));
}

void AiModelWireBedrockTests::aStreamOutOfOrderIsRefused() {
    const QByteArray start = streamEvent("messageStart", {{QStringLiteral("role"), "assistant"}});
    // A toolUse delta for a block that never started.
    const QJsonObject orphan_delta{
        {QStringLiteral("contentBlockIndex"), 3},
        {QStringLiteral("delta"),
         QJsonObject{{QStringLiteral("toolUse"), QJsonObject{{QStringLiteral("input"), "{}"}}}}}};
    QVERIFY(!assemble(start + streamEvent("contentBlockDelta", orphan_delta)).result.has_value());
    // A delta after its block stopped.
    QVERIFY(!assemble(start + streamEvent("contentBlockDelta", textDelta(0, "a")) +
                      streamEvent("contentBlockStop", {{QStringLiteral("contentBlockIndex"), 0}}) +
                      streamEvent("contentBlockDelta", textDelta(0, "b")))
                 .result.has_value());
    // Anything after messageStop but metadata; and anything after metadata.
    const QByteArray done = start + streamEvent("contentBlockDelta", textDelta(0, "ok")) +
                            streamEvent("messageStop", stopEvent("end_turn"));
    QVERIFY(assemble(done).result.has_value());
    QVERIFY(!assemble(done + streamEvent("contentBlockDelta", textDelta(1, "late")))
                 .result.has_value());
    const QByteArray usage = streamEvent(
        "metadata",
        {{QStringLiteral("usage"),
          QJsonObject{{QStringLiteral("inputTokens"), 3}, {QStringLiteral("outputTokens"), 1}}}});
    QVERIFY(assemble(done + usage).result.has_value());
    QVERIFY(!assemble(done + usage + usage).result.has_value());
}

void AiModelWireBedrockTests::aBedrockApiKeyTravelsAsBearer() {
    const auto source = bedrockSource(QStringLiteral("us-east-1"));
    QVERIFY(source);
    const auto& row = bedrockRow();
    // Nothing loaded: not signed in, nothing sent.
    QVERIFY(!source->credentialFor(row).has_value());
    const QString key = QStringLiteral("ABSK") +
                        QStringLiteral("QmVkcm9ja0FQSUtleS10ZXN0LTAxMjM0NTY3ODk=");
    QVERIFY(source->setApiKey(QStringLiteral("bedrock"), key));
    const auto credential = source->credentialFor(row);
    QVERIFY2(credential.has_value(), credential.has_value() ? "" : qPrintable(credential.error()));
    QCOMPARE(credential->origin, QStringLiteral("https://bedrock-runtime.us-east-1.amazonaws.com"));
    QCOMPARE(credential->header, QByteArrayLiteral("Authorization"));
    QCOMPARE(credential->value, QByteArrayLiteral("Bearer ") + key.toUtf8());
    QVERIFY(!credential->aws_credentials.has_value());
    // No region: no endpoint, refused.
    const auto unset = bedrockSource(QString());
    QVERIFY(unset->setApiKey(QStringLiteral("bedrock"), key));
    QVERIFY(!unset->credentialFor(row).has_value());
}

void AiModelWireBedrockTests::roleCredentialsSignTheRequestForTheirRegion() {
    const auto source = bedrockSource(QStringLiteral("us-east-1"));
    const auto& row = bedrockRow();
    QVERIFY(source->setAwsRoleCredentials(QStringLiteral("bedrock"), roleCredentials(3'600'000)));
    const auto credential = source->credentialFor(row,
                                                  sak::ai::ModelCredentialCaller::AssistantTurn);
    QVERIFY2(credential.has_value(), credential.has_value() ? "" : qPrintable(credential.error()));
    QVERIFY(credential->aws_credentials.has_value());
    QCOMPARE(credential->aws_region, QStringLiteral("us-east-1"));
    QVERIFY(credential->header.isEmpty());

    const auto transport = sak::ai::modelResponseTransportRequest(
        plainRequest(), row, *credential, BedrockConverseWire());
    QVERIFY2(transport.has_value(), transport.has_value() ? "" : qPrintable(transport.error()));
    QCOMPARE(transport->url.toString(QUrl::FullyEncoded),
             QStringLiteral("https://bedrock-runtime.us-east-1.amazonaws.com/model/"
                            "anthropic.claude-3-haiku-20240307-v1%3A0/converse-stream"));
    QCOMPARE(transport->credential_header, QByteArrayLiteral("Authorization"));
    const QByteArray today =
        QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd")).toLatin1();
    QVERIFY2(
        transport->credential_value.startsWith(
            "AWS4-HMAC-SHA256 Credential=ASIATESTROLEKEY0001/" + today +
            "/us-east-1/bedrock/aws4_request, SignedHeaders=host;x-amz-date;x-amz-security-token, "
            "Signature="),
        transport->credential_value.constData());
    QCOMPARE(transport->credential_extra_headers.size(), 2);
    QCOMPARE(transport->credential_extra_headers.at(1).second,
             QByteArrayLiteral("role-session-token-0123456789"));
    for (const auto& header : transport->headers) {
        QVERIFY(
            !header.second.contains("role-session"));  // the token never rides as a plain header
    }
    QVERIFY(sak::ai::ModelTransport::refusalFor(*transport).isEmpty());
    // Credential headers without the credential, or the token as a plain header, are refused.
    sak::ai::ModelTransportRequest stripped = *transport;
    stripped.credential_value.clear();
    QVERIFY(!sak::ai::ModelTransport::refusalFor(stripped).isEmpty());
    sak::ai::ModelTransportRequest smuggled = *transport;
    smuggled.headers.append(std::pair<QByteArray, QByteArray>("X-Amz-Security-Token", "x"));
    QVERIFY(!sak::ai::ModelTransport::refusalFor(smuggled).isEmpty());

    // Within a minute of expiry: refreshed first, never sent stale.
    QVERIFY(source->setAwsRoleCredentials(QStringLiteral("bedrock"), roleCredentials(30'000)));
    const auto stale = source->credentialFor(row);
    QVERIFY(!stale.has_value());
    QCOMPARE(stale.error(), QString::fromLatin1(sak::ai::kModelTokenNeedsRefresh));
    // Bound to their region's runtime: another region refuses them.
    QVERIFY(source->setAwsRoleCredentials(QStringLiteral("bedrock"), roleCredentials(3'600'000)));
    sak::ai::ModelEndpointSettings moved;
    QVERIFY(moved.setAwsRegion(QStringLiteral("bedrock"), QStringLiteral("eu-west-1")).has_value());
    source->setEndpointSettings(moved);
    QVERIFY(!source->credentialFor(row).has_value());
    source->clear(QStringLiteral("bedrock"));
    QVERIFY(!source->hasAwsRoleCredentials(QStringLiteral("bedrock")));
}

void AiModelWireBedrockTests::theTransportCarriesAnEventStreamAndRefusesABadChecksum() {
    const QByteArray good = streamEvent("messageStart", {{QStringLiteral("role"), "assistant"}}) +
                            streamEvent("contentBlockDelta", textDelta(0, "hi")) +
                            streamEvent("messageStop", stopEvent("end_turn"));
    QByteArray bad = good;
    bad[bad.size() - 1] = static_cast<char>(bad.at(bad.size() - 1) ^ 0x01);
    const auto reply = [](const QByteArray& bytes) {
        return sak::test::LoopbackHttpReply{
            .head = "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.amazon.eventstream\r\n",
            .pieces = {std::string(bytes.constData(), static_cast<size_t>(bytes.size()))},
            .pause_ms = 0,
            .hold_ms = 0,
            .deferred = {}};
    };
    sak::test::ScriptedLoopbackHttpServer server({reply(good), reply(bad)});
    QVERIFY(server.listening());
    for (const bool corrupt : {false, true}) {
        sak::ai::ModelTransport transport;
        QStringList types;
        QObject::connect(&transport,
                         &sak::ai::ModelTransport::eventReceived,
                         &transport,
                         [&types](const sak::ai::SseEvent& received) {
                             types.append(QString::fromUtf8(received.event));
                         });
        std::optional<sak::ai::ModelTransportResult> finished;
        QObject::connect(&transport,
                         &sak::ai::ModelTransport::finished,
                         &transport,
                         [&finished](const sak::ai::ModelTransportResult& result) {
                             finished = result;
                         });
        sak::ai::ModelTransportRequest request;
        request.url = server.url(QStringLiteral("/model/m/converse-stream"));
        request.body = "{}";
        request.stream = true;
        request.stream_format = sak::ai::ModelStreamFormat::AwsEventStream;
        transport.start(request, sak::ai::ModelTransportPolicy{});
        QTRY_VERIFY_WITH_TIMEOUT(finished.has_value(), 15'000);
        const sak::ai::ModelTransportResult result = *finished;
        if (corrupt) {
            QCOMPARE(result.outcome, sak::ai::ModelTransportOutcome::StreamRefused);
            QVERIFY2(result.error.contains(QStringLiteral("checksum")), qPrintable(result.error));
        } else {
            QCOMPARE(result.outcome, sak::ai::ModelTransportOutcome::Succeeded);
            QCOMPARE(types,
                     (QStringList{QStringLiteral("messageStart"),
                                  QStringLiteral("contentBlockDelta"),
                                  QStringLiteral("messageStop")}));
        }
    }
}

// The turn engine's one continuation (plan 0.3): an assembler opted in takes a reply cut off at
// its output limit as the text so far, with output_limited set and every tool call dropped; one
// not opted in (every other caller) refuses it exactly as before; a complete reply is never
// output_limited.
void AiModelWireBedrockTests::outputLimitedReplyIsPartialTextOnlyWhenOptedIn() {
    const auto stream = [](const char* reason) {
        return streamEvent("messageStart",
                           {{QStringLiteral("role"), QStringLiteral("assistant")}}) +
               streamEvent("contentBlockDelta", textDelta(0, "Checking the disk")) +
               streamEvent("contentBlockStop", {{QStringLiteral("contentBlockIndex"), 0}}) +
               streamEvent("contentBlockStart",
                           {{QStringLiteral("contentBlockIndex"), 1},
                            {QStringLiteral("start"),
                             QJsonObject{{QStringLiteral("toolUse"),
                                          QJsonObject{{QStringLiteral("toolUseId"), "t1"},
                                                      {QStringLiteral("name"), "a"}}}}}}) +
               streamEvent("contentBlockStop", {{QStringLiteral("contentBlockIndex"), 1}}) +
               streamEvent("messageStop", stopEvent(reason));
    };
    const Streamed refused = assemble(stream("max_tokens"));
    QVERIFY(!refused.result.has_value());
    QVERIFY2(refused.result.error().contains(QStringLiteral("output limit")),
             qPrintable(refused.result.error()));
    const Streamed partial = assemble(stream("max_tokens"), true);
    QVERIFY2(partial.result.has_value(),
             qPrintable(partial.result ? QString() : partial.result.error()));
    QVERIFY(partial.result->output_limited);
    QVERIFY(partial.result->function_calls.isEmpty());
    QCOMPARE(partial.result->output_text, QStringLiteral("Checking the disk"));
    // Any other stop that did not complete is still refused, opted in or not.
    QVERIFY(!assemble(stream("guardrail_intervened"), true).result.has_value());
}

// The session tools are offered without the local tools (Chat and Research, owner 2026-11-27):
// exactly the session list, in this wire's form; with the flag off, no tool list at all.
void AiModelWireBedrockTests::sessionToolsAreOfferedWithoutLocalTools() {
    OpenAIResponseRequest request = plainRequest();
    request.enable_session_tools = true;
    request.session_tool_definitions = {fakeSessionTool()};
    const auto http = BedrockConverseWire().encode(request, bedrockRow(), request.model, {});
    QVERIFY2(http.has_value(), qPrintable(http ? QString() : http.error()));
    const QJsonArray tools = bodyOf(*http)
                                 .value(QStringLiteral("toolConfig"))
                                 .toObject()
                                 .value(QStringLiteral("tools"))
                                 .toArray();
    QCOMPARE(tools.size(), qsizetype{1});
    QVERIFY(QJsonDocument(tools.at(0).toObject()).toJson().contains("\"ask_user\""));
    request.enable_session_tools = false;
    const auto none = BedrockConverseWire().encode(request, bedrockRow(), request.model, {});
    QVERIFY(none.has_value());
    QVERIFY(!bodyOf(*none).contains(QStringLiteral("toolConfig")));
}

QTEST_GUILESS_MAIN(AiModelWireBedrockTests)
#include "test_ai_model_wire_bedrock.moc"
