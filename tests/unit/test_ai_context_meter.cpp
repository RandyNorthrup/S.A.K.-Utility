// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_context_meter.cpp
/// @brief The context meter (D16, ai_context_meter.h): the level is low below 70% of the window,
/// medium below 90%, high from there; no event without a window; the context after a response is
/// its input plus its output; the request estimate is UTF-8 bytes over four, rounded up, and counts
/// every part a request dispatches, the local tools included.

#include "sak/ai/agent/ai_context_meter.h"
#include "sak/ai/ai_harness_constants.h"

#include <QtTest/QtTest>

using namespace sak::ai;

class TestAiContextMeter : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void levelsChangeAtSeventyAndNinetyPercent_data();
    void levelsChangeAtSeventyAndNinetyPercent();
    void noWindowMeansNoEvent();
    void theContextAfterAResponseIsItsInputPlusOutput();
    void theEstimateIsBytesOverFourRoundedUp();
    void theRequestEstimateCountsEveryDispatchedPart();
};

void TestAiContextMeter::levelsChangeAtSeventyAndNinetyPercent_data() {
    QTest::addColumn<qint64>("used");
    QTest::addColumn<QString>("level");
    QTest::newRow("empty") << qint64{0} << QStringLiteral("low");
    QTest::newRow("just under 70%") << qint64{6999} << QStringLiteral("low");
    QTest::newRow("70%") << qint64{7000} << QStringLiteral("medium");
    QTest::newRow("just under 90%") << qint64{8999} << QStringLiteral("medium");
    QTest::newRow("90%") << qint64{9000} << QStringLiteral("high");
    QTest::newRow("over the window") << qint64{12'000} << QStringLiteral("high");
}

void TestAiContextMeter::levelsChangeAtSeventyAndNinetyPercent() {
    QFETCH(qint64, used);
    QFETCH(QString, level);
    const auto event = aiContextUsage(used, qint64{10'000});
    QVERIFY(event.has_value());
    QCOMPARE(event->used_tokens, used);
    QCOMPARE(event->window_tokens, std::optional<qint64>(10'000));
    QCOMPARE(event->pressure, level);
}

void TestAiContextMeter::noWindowMeansNoEvent() {
    QVERIFY(!aiContextUsage(500, std::nullopt).has_value());
    QVERIFY(!aiContextUsage(500, qint64{0}).has_value());
    QVERIFY(!aiContextUsage(-1, qint64{10'000}).has_value());
}

void TestAiContextMeter::theContextAfterAResponseIsItsInputPlusOutput() {
    TokenUsage usage;
    usage.input_tokens = 12'000;
    usage.cached_input_tokens = 9000;
    usage.output_tokens = 800;
    usage.reasoning_tokens = 300;
    QCOMPARE(aiContextTokensAfter(usage), qint64{12'800});
}

void TestAiContextMeter::theEstimateIsBytesOverFourRoundedUp() {
    QCOMPARE(aiEstimateDispatchedTokens(QByteArray()), qint64{0});
    QCOMPARE(aiEstimateDispatchedTokens(QByteArray(4, 'a')), qint64{1});
    QCOMPARE(aiEstimateDispatchedTokens(QByteArray(5, 'a')), qint64{2});
    // Bytes, not characters: one euro sign is three UTF-8 bytes.
    QCOMPARE(aiEstimateDispatchedTokens(QString(4, QChar(0x20AC)).toUtf8()), qint64{3});
}

void TestAiContextMeter::theRequestEstimateCountsEveryDispatchedPart() {
    OpenAIResponseRequest request;
    request.instructions = QString(400, QLatin1Char('i'));
    request.input = QString(40, QLatin1Char('u'));
    const qint64 bare = aiEstimateRequestTokens(request);
    QCOMPARE(bare, qint64{110});
    OpenAIHistoryItem earlier;
    earlier.type = OpenAIHistoryItem::Type::FunctionOutput;
    earlier.call_id = QStringLiteral("c1");
    earlier.output = QString(4000, QLatin1Char('o'));
    request.history.append(earlier);
    const qint64 with_history = aiEstimateRequestTokens(request);
    QVERIFY(with_history >= bare + 1000);
    request.untrusted_input_messages.append(
        {.role = OpenAIInputMessageRole::User, .text = QString(80, QLatin1Char('c'))});
    QCOMPARE(aiEstimateRequestTokens(request), with_history + 20);
    request.enable_local_tools = true;
    QVERIFY(aiEstimateRequestTokens(request) > with_history + 20 + 1000);
}

QTEST_GUILESS_MAIN(TestAiContextMeter)
#include "test_ai_context_meter.moc"
