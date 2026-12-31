// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_aws_event_stream.cpp
/// @brief AWS's binary event stream (ai_aws_event_stream.h): AWS's published encoded messages,
///        the checksums, the bounds and the events the Bedrock wire reads.
///
/// The encoded messages are AWS's own test data, the event stream vectors the AWS SDK for Go v2
/// carries (aws/protocol/eventstream/testdata, encoded/ and decoded/, read at commit 479af7af,
/// 2026-11-21): positive empty_message, payload_no_headers, payload_one_str_header and
/// all_headers (every header type), and negative corrupted_payload and corrupted_headers (the
/// message checksum) and corrupted_header_len and corrupted_length (the prelude checksum). Then
/// the bounds S.A.K. adds (a length under the framing or over the frame limit, refused from the
/// prelude before the message arrives; headers the message cannot hold; a header running past its
/// block; an unknown header type; the message and byte limits; a stream ending inside a message;
/// no input after a refusal), feeding a byte at a time, and the SseEvent each message kind becomes.

#include "sak/ai/ai_aws_event_stream.h"

#include "../support/aws_event_stream_frames.h"

#include <QtTest/QtTest>

using sak::ai::AwsEventStreamDecoder;
using sak::ai::AwsEventStreamMessage;
using sak::test::awsBigEndian;
using sak::test::awsFrame;
using sak::test::awsStringHeaders;

namespace {

// AWS SDK for Go v2, aws/protocol/eventstream/testdata/encoded (hex of each file).
constexpr auto kEmptyMessage = "000000100000000005c248eb7d98c8ff";
constexpr auto kPayloadNoHeaders = "0000001d00000000fd528c5a7b27666f6f273a27626172277dc3653936";
constexpr auto kPayloadOneStrHeader =
    "0000003d0000002007fd83960c636f6e74656e742d747970650700106170706c69636174696f6e2f6a736f6e7b27"
    "666f6f273a27626172277d8d9c08b1";
constexpr auto kAllHeaders =
    "000000cc000000af0fae64ca0a6576656e742d74797065040000a00c0c636f6e74656e742d74797065070010617070"
    "6c69636174696f6e2f6a736f6e0a626f6f6c2066616c73650109626f6f6c207472756500046279746502cf08627974"
    "65"
    "2062756606001449276d2061206c6974746c6520746561706f74210974696d657374616d70080000000000845fed05"
    "696e74313603002a05696e7436340500000000028757b20475756964090102030405060708090a0b0c0d0e0f107b27"
    "666f6f273a27626172277daba5f10c";
constexpr auto kCorruptedPayload = "0000001d00000000fd528c5a5b27666f6f273a27626172277dc3653936";
constexpr auto kCorruptedHeaders =
    "0000003d0000002007fd83960c636f6e74656e742d747970650700106170706c69636174696f6e2f6a736f6e7b61"
    "666f6f273a27626172277d8d9c08b1";
constexpr auto kCorruptedHeaderLen =
    "0000003d0000002107fd83960c636f6e74656e742d747970650700106170706c69636174696f6e2f6a736f6e7b27"
    "666f6f273a27626172277d8d9c08b1";
constexpr auto kCorruptedLength =
    "0000003e0000002007fd83960c636f6e74656e742d747970650700106170706c69636174696f6e2f6a736f6e7b27"
    "666f6f273a27626172277d8d9c08b1";

QByteArray hex(const char* text) {
    return QByteArray::fromHex(QByteArray(text));
}

struct Decoded {
    bool ok{false};
    QString error;
    QVector<AwsEventStreamMessage> messages;
};

Decoded decodeAll(const QByteArray& bytes, sak::ai::SseLimits limits = {}) {
    AwsEventStreamDecoder decoder(limits);
    Decoded out;
    auto fed = decoder.feed(bytes, &out.messages);
    auto ended = fed ? decoder.finish() : fed;
    out.ok = ended.has_value();
    out.error = ended ? QString() : ended.error();
    return out;
}

/// A prelude whose own checksum is right, for lengths a real message would never carry.
QByteArray prelude(quint64 total, quint64 header_bytes) {
    QByteArray bytes = awsBigEndian(total, 4) + awsBigEndian(header_bytes, 4);
    return bytes + awsBigEndian(sak::ai::awsEventStreamCrc32(bytes), 4);
}

}  // namespace

class AiAwsEventStreamTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void awsPublishedMessagesDecode();
    void allHeaderTypesDecode();
    void awsCorruptedMessagesAreRefused();
    void lengthsOutsideTheLimitsAreRefusedFromThePrelude();
    void headersThatDoNotFitAreRefused();
    void theMessageAndByteLimitsHold();
    void aStreamEndingInsideAMessageIsRefused();
    void aByteAtATimeAndTwoAtOnceBothDecode();
    void nothingIsReadAfterARefusal();
    void eachMessageKindBecomesTheEventTheWireReads();
};

void AiAwsEventStreamTests::awsPublishedMessagesDecode() {
    // The CRC itself, against the published prelude and message checksums.
    QCOMPARE(sak::ai::awsEventStreamCrc32(hex("0000001000000000")), 96'618'731U);
    QCOMPARE(sak::ai::awsEventStreamCrc32(hex("000000100000000005c248eb")), 2'107'164'927U);

    const Decoded empty = decodeAll(hex(kEmptyMessage));
    QVERIFY2(empty.ok, qPrintable(empty.error));
    QCOMPARE(empty.messages.size(), 1);
    QVERIFY(empty.messages.at(0).headers.isEmpty());
    QVERIFY(empty.messages.at(0).payload.isEmpty());

    const Decoded bare = decodeAll(hex(kPayloadNoHeaders));
    QVERIFY2(bare.ok, qPrintable(bare.error));
    QCOMPARE(bare.messages.at(0).payload, QByteArrayLiteral("{'foo':'bar'}"));

    const Decoded one = decodeAll(hex(kPayloadOneStrHeader));
    QVERIFY2(one.ok, qPrintable(one.error));
    QCOMPARE(one.messages.at(0).headers.size(), 1);
    QCOMPARE(one.messages.at(0).header("content-type"), QByteArrayLiteral("application/json"));
    QCOMPARE(one.messages.at(0).payload, QByteArrayLiteral("{'foo':'bar'}"));
}

void AiAwsEventStreamTests::allHeaderTypesDecode() {
    const Decoded all = decodeAll(hex(kAllHeaders));
    QVERIFY2(all.ok, qPrintable(all.error));
    const AwsEventStreamMessage& message = all.messages.at(0);
    QCOMPARE(message.headers.size(), 10);
    QCOMPARE(message.header("event-type"), QByteArrayLiteral("40972"));
    QCOMPARE(message.header("content-type"), QByteArrayLiteral("application/json"));
    QCOMPARE(message.header("bool false"), QByteArrayLiteral("false"));
    QCOMPARE(message.header("bool true"), QByteArrayLiteral("true"));
    QCOMPARE(message.header("byte"), QByteArrayLiteral("-49"));
    QCOMPARE(message.header("byte buf"), QByteArrayLiteral("I'm a little teapot!"));
    QCOMPARE(message.header("timestamp"), QByteArrayLiteral("8675309"));
    QCOMPARE(message.header("int16"), QByteArrayLiteral("42"));
    QCOMPARE(message.header("int64"), QByteArrayLiteral("42424242"));
    QCOMPARE(message.header("uuid"), QByteArrayLiteral("0102030405060708090a0b0c0d0e0f10"));
    QCOMPARE(message.payload, QByteArrayLiteral("{'foo':'bar'}"));
}

void AiAwsEventStreamTests::awsCorruptedMessagesAreRefused() {
    const Decoded payload = decodeAll(hex(kCorruptedPayload));
    QVERIFY(!payload.ok);
    QVERIFY2(payload.error.contains(QStringLiteral("message's checksum")),
             qPrintable(payload.error));
    QVERIFY(payload.messages.isEmpty());
    const Decoded headers = decodeAll(hex(kCorruptedHeaders));
    QVERIFY(!headers.ok);
    QVERIFY2(headers.error.contains(QStringLiteral("message's checksum")),
             qPrintable(headers.error));
    const Decoded header_len = decodeAll(hex(kCorruptedHeaderLen));
    QVERIFY(!header_len.ok);
    QVERIFY2(header_len.error.contains(QStringLiteral("prelude checksum")),
             qPrintable(header_len.error));
    const Decoded length = decodeAll(hex(kCorruptedLength));
    QVERIFY(!length.ok);
    QVERIFY2(length.error.contains(QStringLiteral("prelude checksum")), qPrintable(length.error));
}

void AiAwsEventStreamTests::lengthsOutsideTheLimitsAreRefusedFromThePrelude() {
    // Under the 16 bytes of framing.
    AwsEventStreamDecoder small;
    QVector<AwsEventStreamMessage> messages;
    auto fed = small.feed(prelude(12, 0), &messages);
    QVERIFY(!fed.has_value());
    QVERIFY2(fed.error().contains(QStringLiteral("length is outside")), qPrintable(fed.error()));
    // Over the frame limit: refused from the twelve prelude bytes, before the rest arrives.
    AwsEventStreamDecoder large(
        sak::ai::SseLimits{.frame_bytes = 1024, .total_bytes = 1 << 20, .frames = 10});
    fed = large.feed(prelude(1025, 0), &messages);
    QVERIFY(!fed.has_value());
    QVERIFY2(fed.error().contains(QStringLiteral("length is outside")), qPrintable(fed.error()));
    QVERIFY(messages.isEmpty());
}

void AiAwsEventStreamTests::headersThatDoNotFitAreRefused() {
    // A headers length larger than the message holds.
    const Decoded too_long = decodeAll(prelude(20, 8) + QByteArray(8, 'x'));
    QVERIFY(!too_long.ok);
    QVERIFY2(too_long.error.contains(QStringLiteral("headers do not fit")),
             qPrintable(too_long.error));
    // A header whose value runs past its block (checksums right).
    QByteArray overrun = awsStringHeaders({{"name", "value"}});
    overrun.chop(2);
    const Decoded past = decodeAll(awsFrame(overrun, QByteArrayLiteral("{}")));
    QVERIFY(!past.ok);
    QVERIFY2(past.error.contains(QStringLiteral("runs past")), qPrintable(past.error));
    // A header type the encoding does not have.
    const QByteArray unknown = QByteArrayLiteral("\x01n") + char{10};
    const Decoded odd = decodeAll(awsFrame(unknown, QByteArray()));
    QVERIFY(!odd.ok);
    QVERIFY2(odd.error.contains(QStringLiteral("unknown type")), qPrintable(odd.error));
}

void AiAwsEventStreamTests::theMessageAndByteLimitsHold() {
    const QByteArray message = hex(kPayloadNoHeaders);
    const Decoded frames =
        decodeAll(message + message + message,
                  sak::ai::SseLimits{.frame_bytes = 1024, .total_bytes = 1 << 20, .frames = 2});
    QVERIFY(!frames.ok);
    QVERIFY2(frames.error.contains(QStringLiteral("more messages")), qPrintable(frames.error));
    QCOMPARE(frames.messages.size(), 2);
    const Decoded bytes = decodeAll(
        message + message,
        sak::ai::SseLimits{.frame_bytes = 1024, .total_bytes = message.size() + 1, .frames = 10});
    QVERIFY(!bytes.ok);
    QVERIFY2(bytes.error.contains(QStringLiteral("larger than its limit")),
             qPrintable(bytes.error));
}

void AiAwsEventStreamTests::aStreamEndingInsideAMessageIsRefused() {
    const Decoded cut = decodeAll(hex(kPayloadOneStrHeader).chopped(1));
    QVERIFY(!cut.ok);
    QVERIFY2(cut.error.contains(QStringLiteral("ended inside a message")), qPrintable(cut.error));
    QVERIFY(cut.messages.isEmpty());
}

void AiAwsEventStreamTests::aByteAtATimeAndTwoAtOnceBothDecode() {
    const QByteArray stream = hex(kPayloadOneStrHeader) + hex(kAllHeaders);
    AwsEventStreamDecoder decoder;
    QVector<AwsEventStreamMessage> messages;
    for (const char byte : stream) {
        QVERIFY(decoder.feed(QByteArrayView(&byte, 1), &messages).has_value());
    }
    QVERIFY(decoder.finish().has_value());
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(1).headers.size(), 10);
    const Decoded together = decodeAll(stream);
    QVERIFY2(together.ok, qPrintable(together.error));
    QCOMPARE(together.messages.size(), 2);
}

void AiAwsEventStreamTests::nothingIsReadAfterARefusal() {
    AwsEventStreamDecoder decoder;
    QVector<AwsEventStreamMessage> messages;
    QVERIFY(!decoder.feed(hex(kCorruptedPayload), &messages).has_value());
    QVERIFY(!decoder.feed(hex(kEmptyMessage), &messages).has_value());
    QVERIFY(!decoder.finish().has_value());
    QVERIFY(messages.isEmpty());
}

void AiAwsEventStreamTests::eachMessageKindBecomesTheEventTheWireReads() {
    const Decoded event = decodeAll(sak::test::awsEventFrame("contentBlockDelta", R"({"p":"x"})"));
    QVERIFY2(event.ok, qPrintable(event.error));
    sak::ai::SseEvent sse = sak::ai::awsEventStreamSseEvent(event.messages.at(0));
    QCOMPARE(sse.event, QByteArrayLiteral("contentBlockDelta"));
    QCOMPARE(sse.data, QByteArrayLiteral(R"({"p":"x"})"));

    const Decoded exception =
        decodeAll(sak::test::awsExceptionFrame("throttlingException", "Too many requests"));
    QVERIFY2(exception.ok, qPrintable(exception.error));
    sse = sak::ai::awsEventStreamSseEvent(exception.messages.at(0));
    QCOMPARE(sse.event, QByteArrayLiteral("exception:throttlingException"));
    QVERIFY(sse.data.contains("Too many requests"));

    const Decoded error = decodeAll(awsFrame(awsStringHeaders({{":message-type", "error"},
                                                               {":error-code", "InternalFailure"},
                                                               {":error-message", "It broke"}}),
                                             QByteArray()));
    QVERIFY2(error.ok, qPrintable(error.error));
    sse = sak::ai::awsEventStreamSseEvent(error.messages.at(0));
    QCOMPARE(sse.event, QByteArrayLiteral("error:InternalFailure"));
    QCOMPARE(sse.data, QByteArrayLiteral("It broke"));
}

QTEST_GUILESS_MAIN(AiAwsEventStreamTests)
#include "test_ai_aws_event_stream.moc"
