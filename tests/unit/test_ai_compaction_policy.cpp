// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_compaction_policy.cpp
/// @brief AiAutoCompactPolicy, the reference harness's automatic-compaction economics, ported
/// with the reference's own cases: the debt and the break-even on S.A.K.'s price cards
/// (pico-dollars per token), one todo transition per decision, first-seen completed todos never
/// counting, the occupancy floor and the cooldown for cost while near-window and overflow bypass
/// them, debt carried and repaid, a failure refusing until tool work or a new task, unpriced models
/// near-window only, the long-context tier, malformed counts refused. And the latch: automatic
/// compaction passed its paired evaluation, so it is on (F1).

#include "sak/ai/agent/ai_compaction_policy.h"
#include "sak/ai/ai_harness_constants.h"

#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>

using namespace sak::ai;

namespace {

ModelPriceCard flatCard() {
    ModelPriceCard card;
    card.input = 1;
    card.cached_input = 1;
    card.output = 1;
    return card;
}

AiAutoCompactInput baseInput() {
    return AiAutoCompactInput{
        .context_tokens = 60'000,
        .window_tokens = 100'000,
        .removable_tokens = 40'000,
        .summary_tokens = 2000,
        .summary_input_tokens = 60'000,
        .summary_output_tokens = 2000,
        .summary_requests = 1,
        .cached_tokens = 60'000,
        .price = flatCard(),
    };
}

AiCompactTodo todo(const char* text, const char* status) {
    return {QLatin1String(text), QLatin1String(status)};
}

/// A policy that has seen @p requests requests and then one todo finish ("one"), with one open.
AiAutoCompactPolicy registered(int requests = 100) {
    AiAutoCompactPolicy policy;
    policy.noteTodos({todo("one", "inProgress"), todo("two", "pending")});
    for (int count = 0; count < requests; ++count) {
        policy.noteRequest();
    }
    policy.noteTodos({todo("one", "completed"), todo("two", "pending")});
    return policy;
}

}  // namespace

class TestAiCompactionPolicy : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theLatchIsOnAfterTheEvaluationPassed();
    void nearWindowReportsEachCardsWriteReadRatio_data();
    void nearWindowReportsEachCardsWriteReadRatio();
    void chargesThePostCompactionContextAndTheSummaryWithRequestFees();
    void consumesOneTransitionPerDecisionAndIgnoresFirstSeenCompletions();
    void aNewTextOrADuplicateCompletionIsNoTransition();
    void costNeedsTheFloorWhileNearWindowAndOverflowBypassIt();
    void enforcesTheCooldownAccumulatesAndRepaysDebt();
    void addsDebtAcrossConsecutiveNearWindowCompactions();
    void keepsDebtButResetsTheHorizonAfterAFinishedTask();
    void anUnpricedModelCompactsNearTheWindowOnly();
    void longContextTierPricesTheSummaryAtItsOwnRates_data();
    void longContextTierPricesTheSummaryAtItsOwnRates();
    void refusesMalformedCounts();
};

void TestAiCompactionPolicy::theLatchIsOnAfterTheEvaluationPassed() {
    // F1: flipped by the commit carrying the passing paired evaluation (B4, both vendors).
    QVERIFY(aiAutoCompactionEvaluated());
    QCOMPARE(kAiAutoCompactionCooldownRequests, 2);
    QCOMPARE(kAiAutoCompactionMinOccupancy, 0.5);
    QCOMPARE(kAiAutoCompactionNearWindow, 0.9);
}

void TestAiCompactionPolicy::nearWindowReportsEachCardsWriteReadRatio_data() {
    QTest::addColumn<qint64>("input");
    QTest::addColumn<qint64>("cached");
    QTest::addColumn<qint64>("write");
    QTest::addColumn<double>("ratio");
    // Dollars per million tokens are pico-dollars per token.
    QTest::newRow("meta standard")
        << qint64{1'250'000} << qint64{150'000} << qint64{0} << 1.25 / 0.15;
    QTest::newRow("anthropic") << qint64{3'000'000} << qint64{300'000} << qint64{3'750'000} << 12.5;
    QTest::newRow("openai") << qint64{2'500'000} << qint64{625'000} << qint64{0} << 4.0;
    QTest::newRow("gemini") << qint64{1'250'000} << qint64{125'000} << qint64{0} << 10.0;
}

void TestAiCompactionPolicy::nearWindowReportsEachCardsWriteReadRatio() {
    QFETCH(qint64, input);
    QFETCH(qint64, cached);
    QFETCH(qint64, write);
    QFETCH(double, ratio);
    ModelPriceCard card;
    card.input = input;
    card.cached_input = cached;
    card.output = input;
    if (write > 0) {
        card.cache_write = write;
    }
    for (qint64 size = 1; size <= 100; ++size) {
        AiAutoCompactPolicy policy = registered();
        AiAutoCompactInput request = baseInput();
        request.price = card;
        request.context_tokens = size * 1000;
        request.removable_tokens = size * 500;
        request.window_tokens = size * 1100;
        request.summary_tokens = size * 10;
        const auto decision = policy.decide(request);
        QVERIFY(decision.has_value());
        QCOMPARE(decision->reason, AiAutoCompactReason::NearWindow);
        QVERIFY(decision->write_read_ratio.has_value());
        QVERIFY(qAbs(*decision->write_read_ratio - ratio) < 1e-9);
        QVERIFY(std::isfinite(decision->new_debt) && decision->new_debt >= 0.0);
        policy.succeeded(*decision, size * 10);
        QCOMPARE(policy.summaryTokens(), std::optional<qint64>(size * 10));
    }
}

void TestAiCompactionPolicy::chargesThePostCompactionContextAndTheSummaryWithRequestFees() {
    AiAutoCompactPolicy policy = registered();
    AiAutoCompactInput request = baseInput();
    ModelPriceCard card;
    card.input = 2;
    card.cached_input = 1;
    card.cache_write = 3;
    card.output = 4;
    card.per_request = 5;
    request.price = card;
    request.summary_requests = 2;
    const auto decision = policy.decide(request);
    QVERIFY(decision.has_value());
    // 22,000 tokens written after the summary at the premium (3 - 1), plus two summary requests.
    QCOMPARE(decision->new_debt, 22'000.0 * 2 + (60'000.0 + 2000.0 * 4 + 5) * 2);
    QCOMPARE(decision->break_even_requests, decision->new_debt / 38'000.0);
}

void TestAiCompactionPolicy::consumesOneTransitionPerDecisionAndIgnoresFirstSeenCompletions() {
    AiAutoCompactPolicy fresh;
    for (int request = 0; request < 100; ++request) {
        fresh.noteRequest();
    }
    fresh.noteTodos({todo("old history", "completed"), todo("open", "pending")});
    QVERIFY(!fresh.decide(baseInput()).has_value());
    AiAutoCompactPolicy policy = registered();
    const auto first = policy.decide(baseInput());
    QVERIFY(first.has_value());
    QCOMPARE(first->reason, AiAutoCompactReason::Cost);
    QVERIFY(!policy.decide(baseInput()).has_value());
}

void TestAiCompactionPolicy::aNewTextOrADuplicateCompletionIsNoTransition() {
    AiAutoCompactPolicy policy;
    policy.noteTodos({todo("a", "pending")});
    for (int request = 0; request < 100; ++request) {
        policy.noteRequest();
    }
    policy.noteTodos({todo("b", "completed"), todo("a", "pending")});
    QVERIFY(!policy.decide(baseInput()).has_value());
    policy.noteTodos({todo("a", "pending"), todo("a", "completed")});
    QVERIFY(!policy.decide(baseInput()).has_value());
}

void TestAiCompactionPolicy::costNeedsTheFloorWhileNearWindowAndOverflowBypassIt() {
    AiAutoCompactInput below = baseInput();
    below.context_tokens = 49'999;
    QVERIFY(!registered().decide(below).has_value());
    AiAutoCompactPolicy policy;
    AiAutoCompactInput near = baseInput();
    near.context_tokens = 90'000;
    const auto decision = policy.decide(near);
    QVERIFY(decision.has_value());
    QCOMPARE(decision->reason, AiAutoCompactReason::NearWindow);
    policy.succeeded(*decision, 3500);
    QCOMPARE(policy.decide(baseInput(), true)->reason, AiAutoCompactReason::Overflow);
    QCOMPARE(policy.decide(near)->reason, AiAutoCompactReason::NearWindow);
    AiAutoCompactInput nothing = baseInput();
    nothing.removable_tokens = 0;
    QVERIFY(!policy.decide(nothing, true).has_value());
}

void TestAiCompactionPolicy::enforcesTheCooldownAccumulatesAndRepaysDebt() {
    AiAutoCompactPolicy policy = registered();
    const auto first = policy.decide(baseInput());
    QVERIFY(first.has_value());
    policy.succeeded(*first, 3000);
    const double debt = policy.carriedDebt();
    policy.noteTodos({todo("two", "completed"), todo("three", "pending")});
    QVERIFY(!policy.decide(baseInput()).has_value());  // inside the cooldown
    policy.noteRequest();
    QCOMPARE(policy.carriedDebt(), std::max(0.0, debt - first->saving));
    policy.noteRequest();
    AiAutoCompactInput near = baseInput();
    near.context_tokens = 90'000;
    const auto second = policy.decide(near);
    QVERIFY(second.has_value());
    const double carried = policy.carriedDebt();
    policy.succeeded(*second, 4000);
    QCOMPARE(policy.carriedDebt(), carried + second->new_debt);
    policy.failed();
    QCOMPARE(policy.carriedDebt(), 0.0);
    QVERIFY(!policy.decide(baseInput(), true).has_value());  // refused after a failure
    policy.noteToolWork();
    QCOMPARE(policy.decide(baseInput(), true)->reason, AiAutoCompactReason::Overflow);
}

void TestAiCompactionPolicy::addsDebtAcrossConsecutiveNearWindowCompactions() {
    AiAutoCompactPolicy policy;
    AiAutoCompactInput near = baseInput();
    near.context_tokens = 90'000;
    const auto decision = policy.decide(near);
    QVERIFY(decision.has_value());
    policy.succeeded(*decision, 3000);
    policy.succeeded(*decision, 4000);
    QCOMPARE(policy.carriedDebt(), decision->new_debt * 2);
}

void TestAiCompactionPolicy::keepsDebtButResetsTheHorizonAfterAFinishedTask() {
    AiAutoCompactPolicy policy = registered();
    const auto first = policy.decide(baseInput());
    QVERIFY(first.has_value());
    policy.succeeded(*first, 3000);
    policy.noteTodos({todo("one", "completed"), todo("two", "completed")});
    policy.newUserTask();
    QCOMPARE(policy.carriedDebt(), first->new_debt);
    QVERIFY(!policy.decide(baseInput()).has_value());
    policy.failed();
    policy.newUserTask();
    QCOMPARE(policy.decide(baseInput(), true)->reason, AiAutoCompactReason::Overflow);
}

void TestAiCompactionPolicy::anUnpricedModelCompactsNearTheWindowOnly() {
    AiAutoCompactInput unpriced = baseInput();
    unpriced.price.reset();
    QVERIFY(!registered().decide(unpriced).has_value());
    unpriced.context_tokens = 90'000;
    const auto decision = registered().decide(unpriced);
    QVERIFY(decision.has_value());
    QCOMPARE(decision->reason, AiAutoCompactReason::NearWindow);
    QVERIFY(!decision->write_read_ratio.has_value());
}

void TestAiCompactionPolicy::longContextTierPricesTheSummaryAtItsOwnRates_data() {
    QTest::addColumn<qint64>("summary_input");
    QTest::addColumn<double>("debt");
    // The reference's case, its dollar rates scaled by 10^7 into whole pico-dollar rates.
    QTest::newRow("summary in the tier") << qint64{90'000} << 4'228'000.0;
    QTest::newRow("summary below the tier") << qint64{60'000} << 1'748'000.0;
}

void TestAiCompactionPolicy::longContextTierPricesTheSummaryAtItsOwnRates() {
    QFETCH(qint64, summary_input);
    QFETCH(double, debt);
    AiAutoCompactPolicy policy = registered(120);
    AiAutoCompactInput request = baseInput();
    request.window_tokens = 150'000;
    request.context_tokens = 90'000;
    request.summary_input_tokens = summary_input;
    request.summary_requests = 2;
    request.cached_tokens = 0;
    ModelPriceCard card;
    card.input = 10;
    card.cached_input = 1;
    card.output = 20;
    card.long_context_from_tokens = 80'000;
    card.long_input = 20;
    card.long_output = 40;
    request.price = card;
    const auto decision = policy.decide(request);
    QVERIFY(decision.has_value());
    QCOMPARE(decision->reason, AiAutoCompactReason::Cost);
    QCOMPARE(decision->new_debt, debt);
    QCOMPARE(decision->break_even_requests, debt / 38'000.0);
    QCOMPARE(*decision->write_read_ratio, 10.0);
}

void TestAiCompactionPolicy::refusesMalformedCounts() {
    AiAutoCompactInput negative = baseInput();
    negative.removable_tokens = -1;
    QVERIFY(!registered().decide(negative, true).has_value());
    AiAutoCompactInput no_window = baseInput();
    no_window.window_tokens = 0;
    QVERIFY(!registered().decide(no_window, true).has_value());
    AiAutoCompactInput negative_cached = baseInput();
    negative_cached.cached_tokens = -5;
    QVERIFY(!registered().decide(negative_cached, true).has_value());
}

QTEST_GUILESS_MAIN(TestAiCompactionPolicy)
#include "test_ai_compaction_policy.moc"
