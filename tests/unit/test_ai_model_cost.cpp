// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_cost.cpp
/// @brief Exact cost arithmetic and the per-chat dollar cap (owner decision D8).
///
/// Each figure below is worked by hand from the vendor's published price, so a regression in the
/// arithmetic (a lost cache discount, a missing long-context tier, a rounding that shows a real
/// cost as $0.0000) shows as a wrong number, not as a plausible one.

#include "sak/ai/ai_model_cost.h"

#include <QtTest/QtTest>

using sak::ai::ModelPriceCard;
using sak::ai::ModelUsage;

namespace {

// Meta muse-spark-1.3 (dev.meta.ai pricing, 2026-11-16): $1.25 in, $0.15 cached, $4.25 out.
ModelPriceCard sparkPrice() {
    ModelPriceCard price;
    price.input = 1'250'000;
    price.cached_input = 150'000;
    price.output = 4'250'000;
    return price;
}

// Meta muse-ember-1.0: $0.10 / $0.004 / $0.50, and $0.30 / $0.012 / $1.50 from 200K input tokens.
ModelPriceCard emberPrice() {
    ModelPriceCard price;
    price.input = 100'000;
    price.cached_input = 4000;
    price.output = 500'000;
    price.long_context_from_tokens = 200'000;
    price.long_input = 300'000;
    price.long_cached_input = 12'000;
    price.long_output = 1'500'000;
    return price;
}

}  // namespace

class AiModelCostTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void pricesParseExactly();
    void malformedPricesAreRefused();
    void settledCostAppliesTheCacheDiscount();
    void longContextTierBillsTheWholeRequest();
    void missingCacheRateIsBilledAtTheFullRate();
    void impossibleUsageIsUnknownNotZero();
    void reserveIsTheWorstCase();
    void formatRoundsUpSoRealCostNeverShowsAsZero();
    void capRefusesWhatWouldCrossItAndCountsUncertainSpend();
};

void AiModelCostTests::pricesParseExactly() {
    QCOMPARE(*sak::ai::parseUsdPerMillion(QStringLiteral("1.25")), qint64{1'250'000});
    QCOMPARE(*sak::ai::parseUsdPerMillion(QStringLiteral("$4.25")), qint64{4'250'000});
    QCOMPARE(*sak::ai::parseUsdPerMillion(QStringLiteral("0.002")), qint64{2000});
    QCOMPARE(*sak::ai::parseUsdPerMillion(QStringLiteral("20")), qint64{20'000'000});
    QCOMPARE(*sak::ai::parseUsdPerMillion(QStringLiteral("0.000001")), qint64{1});
}

void AiModelCostTests::malformedPricesAreRefused() {
    for (const char* text : {"", "-1", "1.2.3", "abc", "1.0000001", "1e3", " . ", "1000", "+1"}) {
        QVERIFY2(!sak::ai::parseUsdPerMillion(QString::fromLatin1(text)), text);
    }
}

// 10,000 input of which 8,000 cached, 500 output on Spark 1.3:
// 2,000 x 1.25 + 8,000 x 0.15 + 500 x 4.25 = 2,500 + 1,200 + 2,125 = 5,825 micro-dollars-per-M x
// tokens = $0.005825.
void AiModelCostTests::settledCostAppliesTheCacheDiscount() {
    ModelUsage usage;
    usage.input_tokens = 10'000;
    usage.cached_input_tokens = 8000;
    usage.output_tokens = 500;
    const auto cost = sak::ai::settleCost(sparkPrice(), usage);
    QVERIFY(cost.has_value());
    QCOMPARE(*cost, sak::ai::PicoUsd{5'825'000'000});
    QCOMPARE(sak::ai::formatUsd(*cost), QStringLiteral("$0.0059"));
}

// 250,000 input (none cached), 1,000 output on Ember: all at the long rates,
// 250,000 x 0.30 + 1,000 x 1.50 = $0.075 + $0.0015 = $0.0765.
void AiModelCostTests::longContextTierBillsTheWholeRequest() {
    ModelUsage usage;
    usage.input_tokens = 250'000;
    usage.output_tokens = 1000;
    QCOMPARE(*sak::ai::settleCost(emberPrice(), usage), sak::ai::PicoUsd{76'500'000'000});
    usage.input_tokens = 199'999;  // one under the tier: base rates
    QCOMPARE(*sak::ai::settleCost(emberPrice(), usage),
             sak::ai::PicoUsd{199'999LL * 100'000 + 1000LL * 500'000});
}

void AiModelCostTests::missingCacheRateIsBilledAtTheFullRate() {
    ModelPriceCard price = sparkPrice();
    price.cached_input.reset();
    ModelUsage usage;
    usage.input_tokens = 1000;
    usage.cached_input_tokens = 1000;
    QCOMPARE(*sak::ai::settleCost(price, usage), sak::ai::PicoUsd{1000LL * 1'250'000});
}

void AiModelCostTests::impossibleUsageIsUnknownNotZero() {
    ModelUsage usage;
    usage.input_tokens = 10;
    usage.cached_input_tokens = 20;  // more cached than sent
    QVERIFY(!sak::ai::settleCost(sparkPrice(), usage).has_value());
    usage = {};
    usage.output_tokens = -1;
    QVERIFY(!sak::ai::settleCost(sparkPrice(), usage).has_value());
    // A count no real turn reports would overflow the arithmetic: unknown, never wrapped.
    usage = {};
    usage.output_tokens = 1'000'000'001;
    QVERIFY(!sak::ai::settleCost(sparkPrice(), usage).has_value());
    usage.output_tokens = 1'000'000'000;
    QCOMPARE(*sak::ai::settleCost(sparkPrice(), usage),
             sak::ai::PicoUsd{1'000'000'000LL * 4'250'000});
}

void AiModelCostTests::reserveIsTheWorstCase() {
    // 4,000 input estimate, 1,000 output cap: 4,000 x 1.25 + 1,000 x 4.25 = $0.00925.
    QCOMPARE(sak::ai::reserveCost(sparkPrice(), 4000, 1000), sak::ai::PicoUsd{9'250'000'000});
    // A cache write dearer than input (Anthropic 1.25x) is the input rate the reserve uses.
    ModelPriceCard price = sparkPrice();
    price.cache_write = 1'562'500;
    QCOMPARE(sak::ai::reserveCost(price, 4000, 0), sak::ai::PicoUsd{4000LL * 1'562'500});
}

void AiModelCostTests::formatRoundsUpSoRealCostNeverShowsAsZero() {
    QCOMPARE(sak::ai::formatUsd(0), QStringLiteral("$0.0000"));
    QCOMPARE(sak::ai::formatUsd(1), QStringLiteral("$0.0001"));
    QCOMPARE(sak::ai::formatUsd(sak::ai::kPicoUsdPerUsd), QStringLiteral("$1.0000"));
    QCOMPARE(sak::ai::formatUsd(12 * sak::ai::kPicoUsdPerUsd + 345'600'000'000),
             QStringLiteral("$12.3456"));
}

void AiModelCostTests::capRefusesWhatWouldCrossItAndCountsUncertainSpend() {
    sak::ai::ChatSpendCap cap;                                   // $1.00, the owner's default
    QCOMPARE(cap.cap(), sak::ai::kDefaultChatCapPicoUsd);
    QVERIFY(cap.refusalFor(sak::ai::kPicoUsdPerUsd).isEmpty());  // exactly the cap fits
    cap.record(sak::ai::PicoUsd{970'000'000'000}, sak::ai::PicoUsd{0});  // $0.97 settled
    const QString refusal = cap.refusalFor(sak::ai::PicoUsd{120'000'000'000});
    QCOMPARE(refusal,
             QStringLiteral("This chat has spent $0.9700 of its $1.0000 cap; this request could "
                            "cost up to $0.1200. Raise the cap or start a new chat."));
    QVERIFY(cap.refusalFor(sak::ai::PicoUsd{30'000'000'000}).isEmpty());
    // A request that came back with no usage keeps its whole reservation.
    cap.record(std::nullopt, sak::ai::PicoUsd{20'000'000'000});
    QCOMPARE(cap.uncertain(), sak::ai::PicoUsd{20'000'000'000});
    QVERIFY(!cap.refusalFor(sak::ai::PicoUsd{20'000'000'000}).isEmpty());
    cap.setCap(2 * sak::ai::kPicoUsdPerUsd);
    QVERIFY(cap.refusalFor(sak::ai::PicoUsd{20'000'000'000}).isEmpty());
}

QTEST_GUILESS_MAIN(AiModelCostTests)
#include "test_ai_model_cost.moc"
