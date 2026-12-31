// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_live_vendors.cpp
/// @brief The capped live run: six real vendors through the product's ModelClient (plan 6, D14).
///
/// CTest label live-ai: never in T2, the nightly or any other label filter. Run only by
/// scripts/run_ai_live_vendors.ps1 on a test PC with the owner's temporary keys in files the
/// variables SAK_LIVE_<VENDOR>_KEY_FILE name, and SAK_LIVE_RUN_DIR naming the folder for the record
/// and the captures. With no variable set every vendor is "not run" and nothing is sent.
///
/// The vendors, caps (D14: $10.00 OpenAI, $2.00 each other vendor) and the candidate models, each
/// with the price it is charged at and where that price comes from; the run takes the cheapest
/// candidate the vendor's live list holds and the row says calls tools. The logic (keys, budget,
/// scenarios, scans, record) is tests/support/ai_live_run.cpp, contract-tested against loopback
/// vendors by test_ai_live_run.

#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_secret_redaction.h"

#include "../support/ai_live_run.h"

#include <QJsonObject>
#include <QTest>

#include <optional>

using sak::test::live::LiveCandidate;
using sak::test::live::LiveCaps;
using sak::test::live::LiveVendorPlan;
using sak::test::live::LiveVerdict;

namespace {

constexpr int kMaxRequestsPerVendor = 30;
constexpr sak::ai::PicoUsd kOpenAiSettledCap = 10 * sak::ai::kPicoUsdPerUsd;  // D14
constexpr sak::ai::PicoUsd kOpenAiUncertainCap = 2 * sak::ai::kPicoUsdPerUsd;
constexpr sak::ai::PicoUsd kVendorSettledCap = 2 * sak::ai::kPicoUsdPerUsd;   // D14
constexpr sak::ai::PicoUsd kVendorUncertainCap = sak::ai::kPicoUsdPerUsd;

/// The catalog every row's tool-calling facts come from: its cost fields are the prices below.
const char kCatalogue[] =
    "the models.dev catalog (https://models.dev/api.json) as prior research's vendored "
    "snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17";

/// A price card from dollars per million tokens; empty (the model is not run) if one is not a
/// price.
std::optional<sak::ai::ModelPriceCard> card(const char* input,
                                            const char* cached,
                                            const char* output,
                                            const char* cache_write = nullptr) {
    const auto in = sak::ai::parseUsdPerMillion(QString::fromLatin1(input));
    const auto hit = sak::ai::parseUsdPerMillion(QString::fromLatin1(cached));
    const auto out = sak::ai::parseUsdPerMillion(QString::fromLatin1(output));
    if (!in || !hit || !out) {
        return std::nullopt;
    }
    sak::ai::ModelPriceCard price{.input = *in,
                                  .cached_input = *hit,
                                  .cache_write = {},
                                  .output = *out,
                                  .long_cached_input = {},
                                  .long_cache_write = {}};
    if (cache_write != nullptr) {
        const auto write = sak::ai::parseUsdPerMillion(QString::fromLatin1(cache_write));
        if (!write) {
            return std::nullopt;
        }
        price.cache_write = *write;
    }
    return price;
}

LiveCandidate fromCatalogue(const char* model,
                            std::optional<sak::ai::ModelPriceCard> price,
                            const char* effort = "") {
    return {.model = QString::fromLatin1(model),
            .price = price,
            .price_source = QString::fromLatin1(kCatalogue),
            .effort = QString::fromLatin1(effort),
            .refused = {}};
}

LiveCaps vendorCaps() {
    return {.max_requests = kMaxRequestsPerVendor,
            .max_settled = kVendorSettledCap,
            .max_uncertain = kVendorUncertainCap};
}

LiveVendorPlan openAiPlan() {
    return {.vendor_id = QStringLiteral("openai"),
            .key_variable = QStringLiteral("SAK_LIVE_OPENAI_KEY_FILE"),
            .caps = {.max_requests = kMaxRequestsPerVendor,
                     .max_settled = kOpenAiSettledCap,
                     .max_uncertain = kOpenAiUncertainCap},
            .candidates = {fromCatalogue("gpt-5-nano", card("0.05", "0.005", "0.40"), "low"),
                           fromCatalogue("gpt-4.1-nano", card("0.10", "0.025", "0.40")),
                           fromCatalogue("gpt-5.4-nano", card("0.20", "0.02", "1.25"), "low"),
                           fromCatalogue("gpt-5-mini", card("0.25", "0.025", "2.00"), "low")},
            .thinking_probe = {}};
}

LiveVendorPlan anthropicPlan() {
    std::optional<sak::ai::ModelPriceCard> haiku55 = card("0.10", "0.01", "0.50", "0.125");
    if (haiku55.has_value()) {  // the catalog's tier: from 100,000 input tokens
        constexpr qint64 kHaikuTierTokens = 100'000;
        const auto tier = card("0.50", "0.05", "2.50");
        haiku55->long_context_from_tokens = kHaikuTierTokens;
        haiku55->long_input = tier ? tier->input : haiku55->input;
        haiku55->long_cached_input = tier ? tier->cached_input : haiku55->cached_input;
        haiku55->long_output = tier ? tier->output : haiku55->output;
    }
    return {.vendor_id = QStringLiteral("anthropic"),
            .key_variable = QStringLiteral("SAK_LIVE_ANTHROPIC_KEY_FILE"),
            .caps = vendorCaps(),
            .candidates = {fromCatalogue("claude-haiku-5-5", haiku55, "low"),
                           fromCatalogue("claude-haiku-4-5", card("1.00", "0.10", "5.00", "1.25"))},
            .thinking_probe = {
                fromCatalogue("claude-sonnet-5-5", card("2.00", "0.10", "10.00", "2.50")),
                fromCatalogue("claude-sonnet-5", card("2.00", "0.20", "10.00", "2.50"))}};
}

LiveVendorPlan zaiPlan() {
    const QString free_source =
        QStringLiteral(
            "Z.ai's price page, free (docs.z.ai/guides/overview/pricing, read "
            "2026-10-17 in prior research, MIT, same owner), and ") +
        QString::fromLatin1(kCatalogue);
    LiveCandidate glm47 = fromCatalogue("glm-4.7-flash", card("0", "0", "0"));
    glm47.price_source = free_source;
    LiveCandidate glm45 = fromCatalogue("glm-4.5-flash", card("0", "0", "0"));
    glm45.price_source = free_source;
    return {.vendor_id = QStringLiteral("zai"),
            .key_variable = QStringLiteral("SAK_LIVE_ZAI_KEY_FILE"),
            .caps = vendorCaps(),
            .candidates = {glm47,
                           glm45,
                           fromCatalogue("glm-5.3-flash", card("0.15", "0.03", "0.50"), "low")},
            .thinking_probe = {}};
}

LiveVendorPlan openRouterPlan() {
    const QString list_source = QStringLiteral(
        "OpenRouter's own models list (its pricing field, the row's price source "
        "\"list\"), read live in this run");
    QVector<LiveCandidate> candidates;
    for (const char* model : {"openai/gpt-5-nano",
                              "openai/gpt-4.1-nano",
                              "openai/gpt-5.4-nano",
                              "anthropic/claude-haiku-5.5"}) {
        candidates.append({.model = QString::fromLatin1(model),
                           .price = {},
                           .price_source = list_source,
                           .effort = {},
                           .refused = {}});
    }
    return {.vendor_id = QStringLiteral("openrouter"),
            .key_variable = QStringLiteral("SAK_LIVE_OPENROUTER_KEY_FILE"),
            .caps = vendorCaps(),
            .candidates = candidates,
            .price_from_list = true,
            .thinking_probe = {}};
}

/// The catalog's Gemini models that answer in text, call tools (the row's catalogue_facts) and
/// are priced, cheapest first; the run takes the cheapest its live list holds. Google refused
/// gemini-2.5-flash-lite to the run's key although its list held it.
LiveVendorPlan geminiPlan() {
    LiveCandidate lite25 = fromCatalogue("gemini-2.5-flash-lite", card("0.10", "0.01", "0.40"));
    lite25.refused = QStringLiteral(
        "Google's answer in live run 20261119-181426 (HTTP 404: \"no longer available to new "
        "users\"), tests/fixtures/ai_vendors/gemini/live-03-streamed-answer.json");
    return {
        .vendor_id = QStringLiteral("gemini"),
        .key_variable = QStringLiteral("SAK_LIVE_GEMINI_KEY_FILE"),
        .caps = vendorCaps(),
        .candidates =
            {lite25,
             fromCatalogue("gemini-3.1-flash-lite", card("0.25", "0.025", "1.50"), "low"),
             fromCatalogue("gemini-3.1-flash-lite-preview", card("0.25", "0.025", "1.50"), "low"),
             fromCatalogue("gemini-3.5-flash-lite", card("0.30", "0.03", "2.50"), "low"),
             fromCatalogue("gemini-flash-lite-latest", card("0.30", "0.03", "2.50"), "low"),
             fromCatalogue("gemini-2.5-flash", card("0.30", "0.03", "2.50")),
             fromCatalogue("gemini-3-flash-preview", card("0.50", "0.05", "3.00"), "low")},
        .thinking_probe = {}};
}

/// Meta's prices are the row's own (prices_per_million_usd, from dev.meta.ai/docs/pricing-rate-
/// limits, read 2026-11-16); Ember and Wonder are not known to call tools, so the Spark line.
LiveVendorPlan metaPlan() {
    LiveVendorPlan plan{.vendor_id = QStringLiteral("meta"),
                        .key_variable = QStringLiteral("SAK_LIVE_META_KEY_FILE"),
                        .caps = vendorCaps(),
                        .candidates = {},
                        .thinking_probe = {}};
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const sak::ai::ModelVendorPreset* meta = registry ? registry->vendor(plan.vendor_id) : nullptr;
    const QJsonObject prices =
        meta ? meta->row.value(QStringLiteral("prices_per_million_usd")).toObject() : QJsonObject();
    const QString source =
        QStringLiteral("the Meta row's prices_per_million_usd (%1, read %2)")
            .arg(meta ? meta->row.value(QStringLiteral("prices_source")).toString() : QString(),
                 meta ? meta->row.value(QStringLiteral("prices_checked")).toString() : QString());
    for (const char* model : {"muse-spark-1.3", "muse-spark-1.2", "muse-spark-1.1"}) {
        const QJsonObject price = prices.value(QLatin1String(model)).toObject();
        plan.candidates.append(
            {.model = QString::fromLatin1(model),
             .price = card(qPrintable(price.value(QStringLiteral("input")).toString()),
                           qPrintable(price.value(QStringLiteral("cached_input")).toString()),
                           qPrintable(price.value(QStringLiteral("output")).toString())),
             .price_source = source,
             .effort = {},
             .refused = {}});
    }
    return plan;
}

QVector<LiveVendorPlan> livePlans() {
    return {openAiPlan(), anthropicPlan(), zaiPlan(), openRouterPlan(), geminiPlan(), metaPlan()};
}

}  // namespace

class AiLiveVendorsTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void liveRun();
};

void AiLiveVendorsTests::liveRun() {
    sak::test::live::LiveRun run({});
    const QVector<sak::test::live::LiveVendorResult> results = run.run(livePlans());
    int passed = 0;
    int not_run = 0;
    for (const auto& result : results) {
        passed += result.verdict == LiveVerdict::Passed ? 1 : 0;
        not_run += result.verdict == LiveVerdict::NotRun ? 1 : 0;
        qInfo().noquote() << QStringLiteral("LIVE VENDOR %1: %2 %3")
                                 .arg(result.vendor_id,
                                      sak::test::live::liveVerdictName(result.verdict),
                                      sak::ai::redactSecrets(result.reason));
    }
    qInfo().noquote() << QStringLiteral("LIVE RESULT: %1 passed, %2 not passed, %3 not run")
                             .arg(passed)
                             .arg(results.size() - passed - not_run)
                             .arg(not_run);
    if (!run.runDirectory().isEmpty()) {
        const QString refused = run.writeRecord(results);
        QVERIFY2(refused.isEmpty(), qPrintable(QStringLiteral("record not written: ") + refused));
        qInfo().noquote() << QStringLiteral("LIVE RECORD written in %1").arg(run.runDirectory());
    }
    QVERIFY2(run.stopReason().isEmpty(), qPrintable(run.stopReason()));
    for (const auto& result : results) {
        QVERIFY2(result.verdict == LiveVerdict::Passed || result.verdict == LiveVerdict::NotRun,
                 qPrintable(result.vendor_id));
    }
}

QTEST_GUILESS_MAIN(AiLiveVendorsTests)
#include "test_ai_live_vendors.moc"
