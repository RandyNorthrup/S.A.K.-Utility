// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_sse_decoder.cpp
/// @brief The bounded event-stream reader every streaming model wire goes through.
///
/// A stream reader that splits a line end wrongly delivers half an event, and a reader without
/// limits lets a hostile or broken server grow memory without end. Each case below pins one of
/// those rules; the limits fail closed and never deliver the event that crossed them.

#include "sak/ai/ai_sse_decoder.h"

#include <QtTest/QtTest>

namespace {

QVector<sak::ai::SseEvent> decodeAll(const QByteArray& stream,
                                     qsizetype chunk_size,
                                     QString* error = nullptr,
                                     sak::ai::SseLimits limits = {}) {
    sak::ai::SseDecoder decoder(limits);
    QVector<sak::ai::SseEvent> events;
    for (qsizetype at = 0; at < stream.size(); at += chunk_size) {
        const auto fed = decoder.feed(
            QByteArrayView(stream).sliced(at, qMin(chunk_size, stream.size() - at)), &events);
        if (!fed) {
            if (error != nullptr) {
                *error = fed.error();
            }
            return events;
        }
    }
    const auto finished = decoder.finish(&events);
    if (!finished && error != nullptr) {
        *error = finished.error();
    }
    return events;
}

const QByteArray kStream = QByteArrayLiteral(
    ": keep-alive\r\n"
    "event: response.output_text.delta\r\n"
    "data: {\"delta\":\"Hel\"}\r\n"
    "\r\n"
    "event: response.output_text.delta\n"
    "data: {\"delta\":\"lo\"}\n"
    "\n"
    "event: message\r"
    "data: line one\r"
    "data: line two\r"
    "\r"
    "data: [DONE]\n\n");

/// Every line @p stream holds, fed @p chunk_size bytes at a time through JsonLinesDecoder.
QByteArrayList linesOf(const QByteArray& stream,
                       qsizetype chunk_size,
                       QString* error = nullptr,
                       sak::ai::SseLimits limits = {}) {
    sak::ai::JsonLinesDecoder decoder(limits);
    QVector<sak::ai::SseEvent> events;
    QByteArrayList lines;
    const auto collect = [&events, &lines]() {
        for (const sak::ai::SseEvent& event : events) {
            lines.append(event.data);
        }
    };
    for (qsizetype at = 0; at < stream.size(); at += chunk_size) {
        const auto fed = decoder.feed(
            QByteArrayView(stream).sliced(at, qMin(chunk_size, stream.size() - at)), &events);
        if (!fed) {
            if (error != nullptr) {
                *error = fed.error();
            }
            collect();
            return lines;
        }
    }
    const auto finished = decoder.finish(&events);
    if (!finished && error != nullptr) {
        *error = finished.error();
    }
    collect();
    return lines;
}

const QByteArray kLines = QByteArrayLiteral("{\"a\":1}\n\n{\"b\":2}\r\n{\"c\":3}\r{\"d\":4}");

}  // namespace

class AiSseDecoderTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void decodesEveryLineEndAndJoinsDataLines();
    void anyChunkingGivesTheSameEvents();
    void crlfSplitAcrossChunksIsOneLineEnd();
    void lastBlockWithoutBlankLineIsDeliveredAtTheEnd();
    void blockWithoutDataIsNotAnEvent();
    void oversizedEventIsRefusedAndNeverDelivered();
    void oversizedStreamIsRefused();
    void tooManyEventsAreRefused();
    void refusedDecoderStaysRefused();
    void jsonLinesAreDeliveredWhateverTheChunkingAndLineEnd();
    void jsonLinesLimitsFailClosed();
};

void AiSseDecoderTests::decodesEveryLineEndAndJoinsDataLines() {
    QString error;
    const auto events = decodeAll(kStream, kStream.size(), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(events.size(), 4);
    QCOMPARE(events.at(0).event, QByteArray("response.output_text.delta"));
    QCOMPARE(events.at(0).data, QByteArray("{\"delta\":\"Hel\"}"));
    QCOMPARE(events.at(1).data, QByteArray("{\"delta\":\"lo\"}"));
    QCOMPARE(events.at(2).event, QByteArray("message"));
    QCOMPARE(events.at(2).data, QByteArray("line one\nline two"));
    QCOMPARE(events.at(3).event, QByteArray());
    QCOMPARE(events.at(3).data, QByteArray("[DONE]"));
}

void AiSseDecoderTests::anyChunkingGivesTheSameEvents() {
    const auto whole = decodeAll(kStream, kStream.size());
    for (qsizetype chunk = 1; chunk <= 7; ++chunk) {
        const auto split = decodeAll(kStream, chunk);
        QCOMPARE(split.size(), whole.size());
        for (int i = 0; i < whole.size(); ++i) {
            QCOMPARE(split.at(i).event, whole.at(i).event);
            QCOMPARE(split.at(i).data, whole.at(i).data);
        }
    }
}

// A CR at the end of one chunk and the LF at the start of the next are ONE line end. Read as two,
// the LF would be a blank line that ends the event early, splitting "a" and "b" into two events.
void AiSseDecoderTests::crlfSplitAcrossChunksIsOneLineEnd() {
    sak::ai::SseDecoder decoder;
    QVector<sak::ai::SseEvent> events;
    QVERIFY(decoder.feed("data: a\r", &events));
    QVERIFY(decoder.feed("\ndata: b\r\n\r\n", &events));
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).data, QByteArray("a\nb"));
}

void AiSseDecoderTests::lastBlockWithoutBlankLineIsDeliveredAtTheEnd() {
    sak::ai::SseDecoder decoder;
    QVector<sak::ai::SseEvent> events;
    QVERIFY(decoder.feed("data: tail", &events));
    QVERIFY(events.isEmpty());
    QVERIFY(decoder.finish(&events));
    QCOMPARE(events.size(), 1);
    QCOMPARE(events.at(0).data, QByteArray("tail"));
}

void AiSseDecoderTests::blockWithoutDataIsNotAnEvent() {
    const auto events = decodeAll(QByteArrayLiteral("event: ping\n\n: comment\n\n"), 64);
    QVERIFY(events.isEmpty());
}

void AiSseDecoderTests::oversizedEventIsRefusedAndNeverDelivered() {
    sak::ai::SseLimits limits;
    limits.frame_bytes = 32;
    QString error;
    const QByteArray stream = QByteArrayLiteral("data: small\n\ndata: ") + QByteArray(64, 'x') +
                              QByteArrayLiteral("\n\n");
    for (qsizetype chunk : {qsizetype{1}, qsizetype{5}, stream.size()}) {
        error.clear();
        const auto events = decodeAll(stream, chunk, &error, limits);
        QVERIFY2(!error.isEmpty(), "an event over the frame limit must refuse the stream");
        QCOMPARE(events.size(), 1);  // only the event that fit
        QCOMPARE(events.at(0).data, QByteArray("small"));
    }
}

void AiSseDecoderTests::oversizedStreamIsRefused() {
    sak::ai::SseLimits limits;
    limits.total_bytes = 100;
    QString error;
    QByteArray stream;
    for (int i = 0; i < 20; ++i) {
        stream += QByteArrayLiteral(": keep-alive\n");  // comments count toward the stream limit
    }
    (void)decodeAll(stream, 7, &error, limits);
    QVERIFY(!error.isEmpty());
}

void AiSseDecoderTests::tooManyEventsAreRefused() {
    sak::ai::SseLimits limits;
    limits.frames = 3;
    QString error;
    const auto events = decodeAll(
        QByteArrayLiteral("data: 1\n\ndata: 2\n\ndata: 3\n\ndata: 4\n\n"), 64, &error, limits);
    QVERIFY(!error.isEmpty());
    QCOMPARE(events.size(), 3);
}

void AiSseDecoderTests::refusedDecoderStaysRefused() {
    sak::ai::SseLimits limits;
    limits.total_bytes = 4;
    sak::ai::SseDecoder decoder(limits);
    QVector<sak::ai::SseEvent> events;
    QVERIFY(!decoder.feed("data: too long\n\n", &events));
    QVERIFY(!decoder.feed("\n", &events));
    QVERIFY(!decoder.finish(&events));
    QVERIFY(events.isEmpty());
}

// Ollama's newline-delimited JSON: each line one event whose data is the line; blank lines
// (a CRLF's LF among them) are skipped, and a last line without a line end still arrives.
void AiSseDecoderTests::jsonLinesAreDeliveredWhateverTheChunkingAndLineEnd() {
    const QByteArrayList expected{QByteArrayLiteral("{\"a\":1}"),
                                  QByteArrayLiteral("{\"b\":2}"),
                                  QByteArrayLiteral("{\"c\":3}"),
                                  QByteArrayLiteral("{\"d\":4}")};
    for (qsizetype chunk = 1; chunk <= kLines.size(); ++chunk) {
        QString error;
        QCOMPARE(linesOf(kLines, chunk, &error), expected);
        QVERIFY2(error.isEmpty(), qPrintable(error));
    }
}

// The same limits as the event stream, refusing rather than truncating: one line (its line end
// included), the whole stream, and the number of lines.
void AiSseDecoderTests::jsonLinesLimitsFailClosed() {
    QString error;
    const QByteArray line = QByteArrayLiteral("{\"x\":\"0123456789\"}\n");  // 19 bytes
    QCOMPARE(linesOf(line, 4, &error, {.frame_bytes = 19}).size(), 1);
    QVERIFY(error.isEmpty());
    QVERIFY(linesOf(line, 4, &error, {.frame_bytes = 18}).isEmpty());
    QVERIFY(error.contains(QStringLiteral("one line is larger than its limit")));
    error.clear();
    QVERIFY(linesOf(line.chopped(1), 4, &error, {.frame_bytes = 17}).isEmpty());  // no line end
    QVERIFY(error.contains(QStringLiteral("one line is larger than its limit")));
    error.clear();
    (void)linesOf(line + line, 64, &error, {.total_bytes = line.size() * 2 - 1});
    QVERIFY(error.contains(QStringLiteral("the stream is larger than its limit")));
    error.clear();
    QCOMPARE(linesOf(line + line + line, 64, &error, {.frames = 2}).size(), 2);
    QVERIFY(error.contains(QStringLiteral("more lines than the limit")));
    sak::ai::JsonLinesDecoder decoder({.frames = 0});
    QVector<sak::ai::SseEvent> events;
    QVERIFY(!decoder.feed(line, &events));
    QVERIFY(!decoder.feed(line, &events));  // a refused decoder stays refused
    QVERIFY(events.isEmpty());
}

QTEST_GUILESS_MAIN(AiSseDecoderTests)
#include "test_ai_sse_decoder.moc"
