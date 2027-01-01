// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_token_usage_tracker.h"

#include <QJsonObject>
#include <QtTest/QtTest>

#include <limits>

class AiTokenUsageTrackerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void fromJson_parsesNestedUsage();
    void addTurn_accumulatesSession();
    void reset_clearsUsage();
    void fromJson_clampsOutOfRangeAndNegative();
    void addTurn_saturatesInsteadOfOverflowing();
    void cacheWrites_areSummedAndReadBack();
};

void AiTokenUsageTrackerTests::fromJson_parsesNestedUsage() {
    QJsonObject input_details;
    input_details["cached_tokens"] = 12;
    QJsonObject output_details;
    output_details["reasoning_tokens"] = 34;

    QJsonObject usage_json;
    usage_json["input_tokens"] = 100;
    usage_json["input_tokens_details"] = input_details;
    usage_json["output_tokens"] = 50;
    usage_json["output_tokens_details"] = output_details;
    usage_json["total_tokens"] = 150;

    const auto usage = sak::ai::TokenUsageTracker::fromJson(usage_json);
    QCOMPARE(usage.input_tokens, qint64{100});
    QCOMPARE(usage.cached_input_tokens, qint64{12});
    QCOMPARE(usage.output_tokens, qint64{50});
    QCOMPARE(usage.reasoning_tokens, qint64{34});
    QCOMPARE(usage.total_tokens, qint64{150});
}

void AiTokenUsageTrackerTests::addTurn_accumulatesSession() {
    sak::ai::TokenUsageTracker tracker;
    tracker.addTurn({.input_tokens = 10,
                     .cached_input_tokens = 1,
                     .output_tokens = 5,
                     .reasoning_tokens = 2,
                     .total_tokens = 15,
                     .reported_cost_pico_usd = {},
                     .cost_pico_usd = {}});
    tracker.addTurn({.input_tokens = 20,
                     .cached_input_tokens = 3,
                     .output_tokens = 7,
                     .reasoning_tokens = 4,
                     .total_tokens = 27,
                     .reported_cost_pico_usd = {},
                     .cost_pico_usd = {}});

    QCOMPARE(tracker.lastTurn().input_tokens, qint64{20});
    QCOMPARE(tracker.sessionTotal().input_tokens, qint64{30});
    QCOMPARE(tracker.sessionTotal().cached_input_tokens, qint64{4});
    QCOMPARE(tracker.sessionTotal().output_tokens, qint64{12});
    QCOMPARE(tracker.sessionTotal().reasoning_tokens, qint64{6});
    QCOMPARE(tracker.sessionTotal().total_tokens, qint64{42});
}

void AiTokenUsageTrackerTests::reset_clearsUsage() {
    sak::ai::TokenUsageTracker tracker;
    tracker.addTurn({.input_tokens = 10,
                     .cached_input_tokens = 1,
                     .output_tokens = 5,
                     .reasoning_tokens = 2,
                     .total_tokens = 15,
                     .reported_cost_pico_usd = {},
                     .cost_pico_usd = {}});
    tracker.reset();

    // isEmpty() only checks total_tokens == 0; reset() assigns {} which zeroes ALL five fields.
    // Pin each so a partial reset (clearing only total) cannot pass.
    const auto last = tracker.lastTurn();
    QCOMPARE(last.input_tokens, qint64{0});
    QCOMPARE(last.cached_input_tokens, qint64{0});
    QCOMPARE(last.output_tokens, qint64{0});
    QCOMPARE(last.reasoning_tokens, qint64{0});
    QCOMPARE(last.total_tokens, qint64{0});
    const auto session = tracker.sessionTotal();
    QCOMPARE(session.input_tokens, qint64{0});
    QCOMPARE(session.cached_input_tokens, qint64{0});
    QCOMPARE(session.output_tokens, qint64{0});
    QCOMPARE(session.reasoning_tokens, qint64{0});
    QCOMPARE(session.total_tokens, qint64{0});
}

void AiTokenUsageTrackerTests::fromJson_clampsOutOfRangeAndNegative() {
    // A non-finite/out-of-range magnitude cast to qint64 is UB; the guard must clamp it.
    QJsonObject usage_json;
    usage_json["input_tokens"] = 1e30;  // far beyond INT64_MAX
    usage_json["output_tokens"] = -5;   // negative token count is nonsense -> 0
    usage_json["total_tokens"] = 42;

    const auto usage = sak::ai::TokenUsageTracker::fromJson(usage_json);
    QCOMPARE(usage.input_tokens, std::numeric_limits<qint64>::max());
    QCOMPARE(usage.output_tokens, qint64{0});
    QCOMPARE(usage.total_tokens, qint64{42});
}

void AiTokenUsageTrackerTests::addTurn_saturatesInsteadOfOverflowing() {
    sak::ai::TokenUsageTracker tracker;
    const qint64 near_max = std::numeric_limits<qint64>::max() - 5;
    tracker.addTurn({.input_tokens = near_max,
                     .cached_input_tokens = 0,
                     .output_tokens = 0,
                     .reasoning_tokens = 0,
                     .total_tokens = near_max,
                     .reported_cost_pico_usd = {},
                     .cost_pico_usd = {}});
    tracker.addTurn({.input_tokens = 100,
                     .cached_input_tokens = 0,
                     .output_tokens = 0,
                     .reasoning_tokens = 0,
                     .total_tokens = 100,
                     .reported_cost_pico_usd = {},
                     .cost_pico_usd = {}});  // would overflow without saturation

    QCOMPARE(tracker.sessionTotal().input_tokens, std::numeric_limits<qint64>::max());
    QCOMPARE(tracker.sessionTotal().total_tokens, std::numeric_limits<qint64>::max());
}

// Anthropic's cache writes (P2b): summed into the session like every other count, and read back
// from the flat key the trace store and usage.json write.
void AiTokenUsageTrackerTests::cacheWrites_areSummedAndReadBack() {
    sak::ai::TokenUsageTracker tracker;
    tracker.addTurn({.input_tokens = 1941,
                     .output_tokens = 4,
                     .total_tokens = 1945,
                     .cache_write_tokens = 1925,
                     .reported_cost_pico_usd = {},
                     .cost_pico_usd = {}});
    tracker.addTurn({.input_tokens = 1941,
                     .cached_input_tokens = 1925,
                     .output_tokens = 4,
                     .total_tokens = 1945,
                     .cache_write_tokens = 0,
                     .reported_cost_pico_usd = {},
                     .cost_pico_usd = {}});
    QCOMPARE(tracker.lastTurn().cache_write_tokens, qint64{0});
    QCOMPARE(tracker.sessionTotal().cache_write_tokens, qint64{1925});
    QCOMPARE(tracker.sessionTotal().cached_input_tokens, qint64{1925});
    QJsonObject usage_json;
    usage_json["input_tokens"] = 1941;
    usage_json["cache_write_tokens"] = 1925;
    QCOMPARE(sak::ai::TokenUsageTracker::fromJson(usage_json).cache_write_tokens, qint64{1925});
    tracker.reset();
    QCOMPARE(tracker.sessionTotal().cache_write_tokens, qint64{0});
}

QTEST_GUILESS_MAIN(AiTokenUsageTrackerTests)
#include "test_ai_token_usage_tracker.moc"
