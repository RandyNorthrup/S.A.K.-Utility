// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_price.cpp
/// @brief Price cards, their sources and the cost of a turn (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md
///        4.5): the vendored models.dev snapshot (pinned, laid into the vendor rows), the source
///        order (vendor list > the vendor's price page > the catalog > the technician's price >
///        unknown), "no charge" and "plan usage", the vendors' own reported costs, the turn's cost
///        on ModelClient's result and in usage.json's form, and the technician's facts file.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_user_facts.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_chat.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_models_dev_catalogue.h"
#include "sak/ai/ai_token_usage_tracker.h"

#include "../support/ai_vendor_fixture.h"
#include "../support/junction_fixture.h"
#include "../support/loopback_model_vendor.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using sak::ai::ModelBilling;
using sak::ai::ModelPriceCard;
using sak::ai::ModelPriceKind;
using sak::ai::ModelPriceQuote;
using sak::ai::ModelPriceSource;
using sak::ai::ModelVendorPreset;
using sak::ai::TokenUsage;

namespace {

constexpr qint64 kMicro = 1'000'000;  // micro-dollars per dollar (per million tokens)

const ModelVendorPreset* builtinVendor(const QString& id) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(id) : nullptr;
}

QByteArray resourceBytes(const char* path) {
    QFile file(QString::fromLatin1(path));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// Prior research's recorded xAI language-models entry (MIT, same owner; the capture's body
/// summary sample, 2026-10-04): integer ticks per token.
QJsonObject xaiLanguageModelEntry() {
    return QJsonObject{{QStringLiteral("id"), QStringLiteral("grok-4.20-0309-non-reasoning")},
                       {QStringLiteral("prompt_text_token_price"), 12'500},
                       {QStringLiteral("cached_prompt_text_token_price"), 2000},
                       {QStringLiteral("completion_text_token_price"), 25'000},
                       {QStringLiteral("prompt_text_token_price_long_context"), 25'000},
                       {QStringLiteral("cached_prompt_text_token_price_long_context"), 4000},
                       {QStringLiteral("completion_text_token_price_long_context"), 50'000},
                       {QStringLiteral("long_context_threshold"), 200'000}};
}

/// The entries of OpenRouter's recorded models list (S.A.K.'s live run, 2026-11-19).
QVector<QJsonObject> openRouterListEntries() {
    const QByteArray body = sak::test::captureBody(sak::test::vendorCapture(
        QStringLiteral("openrouter"), QStringLiteral("live-01-models-list")));
    const auto entries = sak::ai::modelsListEntries(body);
    return entries ? *entries : QVector<QJsonObject>();
}

QJsonObject entryFor(const QVector<QJsonObject>& entries, const QString& id) {
    for (const QJsonObject& entry : entries) {
        if (entry.value(QStringLiteral("id")).toString() == id) {
            return entry;
        }
    }
    return {};
}

TokenUsage usageOf(qint64 input, qint64 cached, qint64 written, qint64 output) {
    TokenUsage usage;
    usage.input_tokens = input;
    usage.cached_input_tokens = cached;
    usage.cache_write_tokens = written;
    usage.output_tokens = output;
    usage.total_tokens = input + output;
    return usage;
}

}  // namespace

class AiModelPriceTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void snapshotIsTheFilePinnedInVendorJson();
    void everyRowsCatalogueIsInTheSnapshot();
    void catalogueFactsAndPricesAreLaidIntoTheRows();
    void aRowNamingAProviderTheSnapshotLacksRefusesTheCatalogue();
    void modelsDevCostBecomesAnExactCard();
    void sourceOrderIsListThenPricePageThenCatalogueThenUser();
    void localIsNoChargeAndThePlanIsPlanUsage();
    void openRouterListPricesParseExactlyAndRoundUp();
    void xaiTicksAreMicroDollarsPerMillionTimesAHundredth();
    void reportedCostWinsAndMissingUsageIsUnknown();
    void vendorsReportTheirCostOnTheWire();
    void sessionTotalSumsKnownCostsAndCountsTheRest();
    void usageJsonFormKeepsTheCost();
    void modelClientCostsEachTurnAndKeepsListPrices();
    void userFactsRoundTrip();
    void userFactsThatAreNotFactsAreRefused();
    void userFactsAreNeverWrittenThroughAJunction();
};

// The snapshot compiled in is byte for byte the file VENDOR.json pins, from the download it names.
void AiModelPriceTests::snapshotIsTheFilePinnedInVendorJson() {
    const QByteArray snapshot = resourceBytes(sak::ai::kModelsDevSnapshotResource);
    const QJsonObject manifest =
        QJsonDocument::fromJson(resourceBytes(sak::ai::kModelsDevManifestResource)).object();
    QVERIFY(!snapshot.isEmpty());
    QCOMPARE(manifest.value(QStringLiteral("source")).toString(),
             QStringLiteral("https://models.dev/api.json"));
    QCOMPARE(manifest.value(QStringLiteral("license")).toString(), QStringLiteral("MIT"));
    QString pinned;
    for (const QJsonValue& value : manifest.value(QStringLiteral("files")).toArray()) {
        if (value.toObject().value(QStringLiteral("path")).toString() ==
            QLatin1String("snapshot.json")) {
            pinned = value.toObject().value(QStringLiteral("sha256")).toString();
        }
    }
    QCOMPARE(QString::fromLatin1(
                 QCryptographicHash::hash(snapshot, QCryptographicHash::Sha256).toHex()),
             pinned);
    const auto parsed = sak::ai::parseModelsDevSnapshot(snapshot);
    QVERIFY2(parsed, qPrintable(parsed ? QString() : parsed.error()));
    QCOMPARE(parsed->fetched, manifest.value(QStringLiteral("fetched")).toString());
}

// The snapshot holds exactly the providers the rows name, so neither can name one the other lacks.
void AiModelPriceTests::everyRowsCatalogueIsInTheSnapshot() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY2(registry, qPrintable(registry ? QString() : registry.error()));
    const auto& snapshot = sak::ai::builtinModelsDevSnapshot();
    QVERIFY(snapshot);
    QSet<QString> named;
    for (const ModelVendorPreset& vendor : registry->vendors()) {
        if (!vendor.catalogue.isEmpty()) {
            named.insert(vendor.catalogue);
            QVERIFY2(!vendor.row.value(QStringLiteral("catalogue_facts")).toObject().isEmpty(),
                     qPrintable(vendor.id));
        }
    }
    const QStringList keys = snapshot->providers.keys();
    QVERIFY(named == QSet<QString>(keys.begin(), keys.end()));
    for (const char* id : {"vertex", "bedrock", "meta", "xai", "azure"}) {
        QVERIFY2(!builtinVendor(QString::fromLatin1(id))->catalogue.isEmpty(), id);
    }
    QVERIFY(builtinVendor(QStringLiteral("ollama"))->catalogue.isEmpty());
}

// A catalog fact is the lowest rank: OpenAI's gpt-5.6 preset outranks it, a model nothing else
// names takes it, and the window and output limit come with it.
void AiModelPriceTests::catalogueFactsAndPricesAreLaidIntoTheRows() {
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr);
    const auto nano = sak::ai::ModelCapabilityRecord::fromVendorRow(*openai,
                                                                    QStringLiteral("gpt-5-nano"));
    QCOMPARE(nano.tool_calling.state, sak::ai::CapabilityState::Yes);
    QCOMPARE(nano.tool_calling.source, sak::ai::CapabilitySource::Catalogue);
    QVERIFY(nano.context_window.value == std::optional<qint64>(400'000));
    QVERIFY(nano.max_output_tokens.value == std::optional<qint64>(128'000));
    QCOMPARE(nano.max_output_tokens.source, sak::ai::CapabilitySource::Catalogue);
    // o1's window is the catalog's alone: no preset rule names it, and the rules lay theirs over
    // the catalog's without erasing it.
    const auto o1 = sak::ai::ModelCapabilityRecord::fromVendorRow(*openai, QStringLiteral("o1"));
    QVERIFY(o1.context_window.value == std::optional<qint64>(200'000));
    QCOMPARE(o1.context_window.source, sak::ai::CapabilitySource::Catalogue);
    const auto sol = sak::ai::ModelCapabilityRecord::fromVendorRow(*openai,
                                                                   QStringLiteral("gpt-5.6-sol"));
    QCOMPARE(sol.tool_calling.source, sak::ai::CapabilitySource::Preset);
    QCOMPARE(sol.context_window.source, sak::ai::CapabilitySource::Preset);
    QVERIFY(sol.max_output_tokens.value == std::optional<qint64>(128'000));
    QVERIFY(openai->row.value(QStringLiteral("catalogue_prices"))
                .toObject()
                .contains(QStringLiteral("gpt-5.6-sol")));
}

void AiModelPriceTests::aRowNamingAProviderTheSnapshotLacksRefusesTheCatalogue() {
    const QJsonObject row{{QStringLiteral("id"), QStringLiteral("v")},
                          {QStringLiteral("catalogue"), QStringLiteral("nobody")}};
    sak::ai::ModelsDevSnapshot snapshot;
    snapshot.fetched = QStringLiteral("2026-11-19");
    snapshot.providers.insert(
        QStringLiteral("somebody"),
        QJsonObject{{QStringLiteral("models"),
                     QJsonObject{{QStringLiteral("m"),
                                  QJsonObject{{QStringLiteral("tool_call"), true}}}}}});
    QVERIFY(!sak::ai::withModelsDevCatalogue(row, snapshot));
    QJsonObject named = row;
    named.insert(QStringLiteral("catalogue"), QStringLiteral("somebody"));
    const auto merged = sak::ai::withModelsDevCatalogue(named, snapshot);
    QVERIFY(merged);
    QVERIFY(merged->value(QStringLiteral("catalogue_facts"))
                .toObject()
                .value(QStringLiteral("m"))
                .toObject()
                .value(QStringLiteral("tool_calling"))
                .toBool());
    QVERIFY(!sak::ai::parseModelsDevSnapshot(QByteArrayLiteral(R"({"format_version":2})")));
}

void AiModelPriceTests::modelsDevCostBecomesAnExactCard() {
    const QJsonObject tier{{QStringLiteral("input"), 8},
                           {QStringLiteral("output"), 30},
                           {QStringLiteral("cache_read"), 0.8},
                           {QStringLiteral("cache_write"), 10},
                           {QStringLiteral("tier"),
                            QJsonObject{{QStringLiteral("type"), QStringLiteral("context")},
                                        {QStringLiteral("size"), 272'000}}}};
    const QJsonObject cost{{QStringLiteral("input"), 4},
                           {QStringLiteral("output"), 20},
                           {QStringLiteral("cache_read"), 0.4},
                           {QStringLiteral("cache_write"), 5},
                           {QStringLiteral("tiers"), QJsonArray{tier}}};
    const auto card = sak::ai::priceCardFromModelsDevCost(cost);
    QVERIFY(card.has_value());
    QCOMPARE(card->input, 4 * kMicro);
    QCOMPARE(card->output, 20 * kMicro);
    QVERIFY(card->cached_input == std::optional<qint64>(400'000));
    QVERIFY(card->cache_write == std::optional<qint64>(5 * kMicro));
    QCOMPARE(card->long_context_from_tokens, qint64{272'000});
    QCOMPARE(card->long_input, 8 * kMicro);
    QCOMPARE(card->long_output, 30 * kMicro);
    QVERIFY(card->long_cached_input == std::optional<qint64>(800'000));
    QVERIFY(card->long_cache_write == std::optional<qint64>(10 * kMicro));
    // A reasoning rate dearer than output bounds output; a cheaper one does not lower it.
    QJsonObject reasoning = cost;
    reasoning.insert(QStringLiteral("reasoning"), 25);
    QCOMPARE(sak::ai::priceCardFromModelsDevCost(reasoning)->output, 25 * kMicro);
    reasoning.insert(QStringLiteral("reasoning"), 3);
    QCOMPARE(sak::ai::priceCardFromModelsDevCost(reasoning)->output, 20 * kMicro);
    // Never guessed: two tiers, a negative price, no output price.
    QJsonObject two = cost;
    two.insert(QStringLiteral("tiers"), QJsonArray{tier, tier});
    QVERIFY(!sak::ai::priceCardFromModelsDevCost(two));
    QJsonObject negative = cost;
    negative.insert(QStringLiteral("input"), -1);
    QVERIFY(!sak::ai::priceCardFromModelsDevCost(negative));
    QJsonObject no_output = cost;
    no_output.remove(QStringLiteral("output"));
    QVERIFY(!sak::ai::priceCardFromModelsDevCost(no_output));
}

void AiModelPriceTests::sourceOrderIsListThenPricePageThenCatalogueThenUser() {
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    const auto* meta = builtinVendor(QStringLiteral("meta"));
    const auto* openrouter = builtinVendor(QStringLiteral("openrouter"));
    const auto* custom = builtinVendor(QStringLiteral("custom"));
    QVERIFY(openai && meta && openrouter && custom);
    const ModelPriceQuote sol =
        sak::ai::quoteModelPrice(*openai, QStringLiteral("gpt-5.6-sol"), nullptr, nullptr);
    QCOMPARE(sol.kind, ModelPriceKind::Priced);
    QCOMPARE(sol.source, ModelPriceSource::Catalogue);
    QCOMPARE(sol.card->input, 4 * kMicro);
    QVERIFY(sol.provenance.contains(QStringLiteral("models.dev")));
    QCOMPARE(sol.label(), QStringLiteral("$4.00 in / $20.00 out per 1M tokens"));
    // Meta's own price page outranks the catalog's copy of it.
    const ModelPriceQuote spark =
        sak::ai::quoteModelPrice(*meta, QStringLiteral("muse-spark-1.3"), nullptr, nullptr);
    QCOMPARE(spark.source, ModelPriceSource::Preset);
    QVERIFY(spark.card->cached_input == std::optional<qint64>(150'000));
    // OpenRouter's own list outranks everything; without it the catalog prices the model.
    const ModelPriceCard listed{.input = 1,
                                .cached_input = {},
                                .cache_write = {},
                                .output = 2,
                                .long_cached_input = {},
                                .long_cache_write = {}};
    const ModelPriceCard entered{.input = 3,
                                 .cached_input = {},
                                 .cache_write = {},
                                 .output = 4,
                                 .long_cached_input = {},
                                 .long_cache_write = {}};
    QCOMPARE(sak::ai::quoteModelPrice(
                 *openrouter, QStringLiteral("openai/gpt-5-nano"), &listed, &entered)
                 .source,
             ModelPriceSource::VendorList);
    QCOMPARE(sak::ai::quoteModelPrice(
                 *openrouter, QStringLiteral("openai/gpt-5-nano"), nullptr, &entered)
                 .source,
             ModelPriceSource::Catalogue);
    // The technician's price only where nothing else prices the model; else "price unknown".
    const ModelPriceQuote user =
        sak::ai::quoteModelPrice(*custom, QStringLiteral("my-model"), nullptr, &entered);
    QCOMPARE(user.source, ModelPriceSource::User);
    QCOMPARE(user.card->output, qint64{4});
    const ModelPriceQuote unknown =
        sak::ai::quoteModelPrice(*custom, QStringLiteral("my-model"), nullptr, nullptr);
    QCOMPARE(unknown.kind, ModelPriceKind::Unknown);
    QVERIFY(!unknown.card.has_value());
    QCOMPARE(unknown.label(), QStringLiteral("price unknown"));
    QVERIFY(unknown.isBilledPerToken());
}

void AiModelPriceTests::localIsNoChargeAndThePlanIsPlanUsage() {
    for (const char* id : {"ollama", "lmstudio", "llamacpp"}) {
        const ModelPriceQuote local =
            sak::ai::quoteModelPrice(*builtinVendor(QString::fromLatin1(id)),
                                     QStringLiteral("qwen3:1.7b"),
                                     nullptr,
                                     nullptr);
        QCOMPARE(local.kind, ModelPriceKind::NoCharge);
        QCOMPARE(local.label(), QStringLiteral("no charge (local)"));
        QVERIFY(!local.isBilledPerToken());
        QVERIFY(sak::ai::turnCost(local, TokenUsage{}) == std::optional<qint64>(0));
    }
    const ModelPriceQuote plan = sak::ai::quoteModelPrice(*builtinVendor(QStringLiteral("openai")),
                                                          QStringLiteral("gpt-5.6-sol"),
                                                          nullptr,
                                                          nullptr,
                                                          ModelBilling::Plan);
    QCOMPARE(plan.kind, ModelPriceKind::PlanUsage);
    QCOMPARE(plan.label(), QStringLiteral("plan usage"));
    QVERIFY(!plan.isBilledPerToken());
    QVERIFY(!sak::ai::turnCost(plan, usageOf(10, 0, 0, 5)).has_value());
}

// OpenRouter lists dollars per token as decimal strings: exact to the pico-dollar, a longer one
// rounded up, its reasoning rate a bound on output, and "-1" (a router's varying price) no price.
void AiModelPriceTests::openRouterListPricesParseExactlyAndRoundUp() {
    const auto* openrouter = builtinVendor(QStringLiteral("openrouter"));
    const QVector<QJsonObject> entries = openRouterListEntries();
    QVERIFY(!entries.isEmpty());
    const auto nano = sak::ai::priceCardFromListEntry(
        *openrouter, entryFor(entries, QStringLiteral("openai/gpt-5-nano")));
    QVERIFY(nano.has_value());
    QCOMPARE(nano->input, qint64{50'000});    // "0.00000005" $/token = $0.05 / 1M
    QCOMPARE(nano->output, qint64{400'000});  // "0.0000004"
    QVERIFY(nano->cached_input == std::optional<qint64>(5000));
    const auto neon = sak::ai::priceCardFromListEntry(
        *openrouter, entryFor(entries, QStringLiteral("google/gemini-4-neon")));
    QVERIFY(neon.has_value());
    QVERIFY(neon->cache_write == std::optional<qint64>(83'334));  // 0.0000000833333... rounded up
    QCOMPARE(neon->output, qint64{15'000'000});
    const QJsonObject varying{{QStringLiteral("id"), QStringLiteral("openrouter/auto")},
                              {QStringLiteral("pricing"),
                               QJsonObject{{QStringLiteral("prompt"), QStringLiteral("-1")},
                                           {QStringLiteral("completion"), QStringLiteral("-1")}}}};
    QVERIFY(!sak::ai::priceCardFromListEntry(*openrouter, varying));
    const QJsonObject thinking{
        {QStringLiteral("id"), QStringLiteral("x/thinker")},
        {QStringLiteral("pricing"),
         QJsonObject{{QStringLiteral("prompt"), QStringLiteral("0.000001")},
                     {QStringLiteral("completion"), QStringLiteral("0.000001")},
                     {QStringLiteral("internal_reasoning"), QStringLiteral("0.000002")},
                     {QStringLiteral("request"), QStringLiteral("0.0005")}}}};
    const auto thinker = sak::ai::priceCardFromListEntry(*openrouter, thinking);
    QVERIFY(thinker.has_value());
    QCOMPARE(thinker->output, qint64{2'000'000});         // the dearer reasoning rate bounds output
    QCOMPARE(thinker->per_request, qint64{500'000'000});  // $0.0005 a request, in pico-dollars
    sak::ai::ModelPriceBook book;
    book.setListPrices(*openrouter, entries, QDateTime::currentDateTimeUtc());
    const ModelPriceQuote quoted = book.quote(*openrouter, QStringLiteral("openai/gpt-5-nano"));
    QCOMPARE(quoted.source, ModelPriceSource::VendorList);
    QVERIFY(quoted.provenance.contains(QStringLiteral("fetched")));
}

void AiModelPriceTests::xaiTicksAreMicroDollarsPerMillionTimesAHundredth() {
    const auto* xai = builtinVendor(QStringLiteral("xai"));
    QVERIFY(xai != nullptr);
    const auto card = sak::ai::priceCardFromListEntry(*xai, xaiLanguageModelEntry());
    QVERIFY(card.has_value());
    QCOMPARE(card->input, qint64{1'250'000});  // 12,500 ticks of 1e-10 $/token = $1.25 / 1M
    QVERIFY(card->cached_input == std::optional<qint64>(200'000));
    QCOMPARE(card->output, qint64{2'500'000});
    QCOMPARE(card->long_context_from_tokens, qint64{200'000});
    QCOMPARE(card->long_input, qint64{2'500'000});
    QVERIFY(card->long_cached_input == std::optional<qint64>(400'000));
    QCOMPARE(card->long_output, qint64{5'000'000});
    QJsonObject fractional = xaiLanguageModelEntry();
    fractional.insert(QStringLiteral("prompt_text_token_price"), 1.5);
    QVERIFY(!sak::ai::priceCardFromListEntry(*xai, fractional));
}

void AiModelPriceTests::reportedCostWinsAndMissingUsageIsUnknown() {
    const ModelPriceQuote sol = sak::ai::quoteModelPrice(
        *builtinVendor(QStringLiteral("openai")), QStringLiteral("gpt-5.6-sol"), nullptr, nullptr);
    // 700 fresh x $4 + 200 read x $0.40 + 100 written x $5 + 50 out x $20, per million tokens.
    const TokenUsage usage = usageOf(1000, 200, 100, 50);
    QVERIFY(sak::ai::turnCost(sol, usage) == std::optional<qint64>(4'380'000'000));
    TokenUsage reported = usage;
    reported.reported_cost_pico_usd = 123;
    QVERIFY(sak::ai::turnCost(sol, reported) == std::optional<qint64>(123));
    QVERIFY(!sak::ai::turnCost(sol, TokenUsage{}).has_value());
    const ModelPriceQuote unknown = sak::ai::quoteModelPrice(
        *builtinVendor(QStringLiteral("custom")), QStringLiteral("x"), nullptr, nullptr);
    QVERIFY(!sak::ai::turnCost(unknown, usage).has_value());
    QVERIFY(sak::ai::turnCost(unknown, reported) == std::optional<qint64>(123));
    QVERIFY(sak::ai::picoUsdFromDollars(QJsonValue(8.93e-05)) == std::optional<qint64>(89'300'000));
    QVERIFY(!sak::ai::picoUsdFromDollars(QJsonValue(-1.0)));
    QVERIFY(!sak::ai::picoUsdFromDollars(QJsonValue(QStringLiteral("0.1"))));
}

// OpenRouter's usage.cost and xAI's cost_in_usd_ticks, from the recorded streams (S.A.K.'s and
// prior research's).
void AiModelPriceTests::vendorsReportTheirCostOnTheWire() {
    const auto openrouter = sak::test::replayCapture(sak::ai::ChatWire(),
                                                     QStringLiteral("openrouter"),
                                                     QStringLiteral("live-03-streamed-answer"));
    QVERIFY2(openrouter.result,
             qPrintable(openrouter.result ? QString() : openrouter.result.error()));
    QVERIFY(openrouter.result->usage.reported_cost_pico_usd == std::optional<qint64>(89'300'000));
    QCOMPARE(openrouter.result->usage.cache_write_tokens, qint64{0});
    const auto xai = sak::test::replayCapture(sak::ai::ResponsesWire(),
                                              QStringLiteral("xai"),
                                              QStringLiteral("03-tool-call-stream"));
    QVERIFY2(xai.result, qPrintable(xai.result ? QString() : xai.result.error()));
    // 23,184,000 ticks of 1e-10 dollars.
    QVERIFY(xai.result->usage.reported_cost_pico_usd == std::optional<qint64>(2'318'400'000));
    // OpenRouter counts cache writes inside prompt_tokens beside the reads; more than it holds is
    // no usage at all.
    const auto chat = sak::ai::ChatWire().decode(QByteArrayLiteral(
        R"({"id":"c1","choices":[{"index":0,"finish_reason":"stop","message":{"role":"assistant",)"
        R"("content":"hi"}}],"usage":{"prompt_tokens":100,"completion_tokens":5,)"
        R"("total_tokens":105,"cost":0.0004,"prompt_tokens_details":{"cached_tokens":10,)"
        R"("cache_write_tokens":40}}})"));
    QVERIFY2(chat, qPrintable(chat ? QString() : chat.error()));
    QCOMPARE(chat->usage.cache_write_tokens, qint64{40});
    QCOMPARE(chat->usage.cached_input_tokens, qint64{10});
    QVERIFY(chat->usage.reported_cost_pico_usd == std::optional<qint64>(400'000'000));
    // OpenAI's Responses usage nests cache writes with the reads.
    const TokenUsage nested = sak::ai::TokenUsageTracker::fromJson(
        QJsonObject{{QStringLiteral("input_tokens"), 100},
                    {QStringLiteral("output_tokens"), 5},
                    {QStringLiteral("total_tokens"), 105},
                    {QStringLiteral("input_tokens_details"),
                     QJsonObject{{QStringLiteral("cached_tokens"), 10},
                                 {QStringLiteral("cache_write_tokens"), 40}}}});
    QCOMPARE(nested.cache_write_tokens, qint64{40});
}

void AiModelPriceTests::sessionTotalSumsKnownCostsAndCountsTheRest() {
    sak::ai::TokenUsageTracker tracker;
    TokenUsage first = usageOf(10, 0, 0, 5);
    first.cost_pico_usd = 1000;
    TokenUsage second = usageOf(20, 0, 0, 5);
    second.cost_pico_usd = 2500;
    tracker.addTurn(first);
    tracker.addTurn(usageOf(30, 0, 0, 5));  // unpriced: unknown, never zero
    tracker.addTurn(second);
    QVERIFY(tracker.sessionTotal().cost_pico_usd == std::optional<qint64>(3500));
    QCOMPARE(tracker.sessionTotal().unpriced_turns, qint64{1});
    tracker.reset();
    QVERIFY(!tracker.sessionTotal().cost_pico_usd.has_value());
}

void AiModelPriceTests::usageJsonFormKeepsTheCost() {
    TokenUsage usage = usageOf(1000, 200, 100, 50);
    usage.cost_pico_usd = 4'380'000'000;
    usage.reported_cost_pico_usd = 4'000'000'000;
    usage.unpriced_turns = 2;
    const QJsonObject json = sak::ai::TokenUsageTracker::toJson(usage);
    QCOMPARE(json.value(QStringLiteral("cost_pico_usd")).toInteger(), qint64{4'380'000'000});
    const TokenUsage back = sak::ai::TokenUsageTracker::fromJson(json);
    QVERIFY(back.cost_pico_usd == usage.cost_pico_usd);
    QVERIFY(back.reported_cost_pico_usd == usage.reported_cost_pico_usd);
    QCOMPARE(back.unpriced_turns, qint64{2});
    QCOMPARE(back.cache_write_tokens, qint64{100});
    // An unknown cost is absent, never written as zero.
    const QJsonObject unknown = sak::ai::TokenUsageTracker::toJson(usageOf(1, 0, 0, 1));
    QVERIFY(!unknown.contains(QStringLiteral("cost_pico_usd")));
    QVERIFY(!sak::ai::TokenUsageTracker::fromJson(unknown).cost_pico_usd.has_value());
}

// ModelClient prices the finished turn with its book, and a models list feeds the book's list
// prices and is handed on whole.
void AiModelPriceTests::modelClientCostsEachTurnAndKeepsListPrices() {
    const std::string usage_event = sak::test::sseData(
        R"({"type":"response.completed","response":{"id":"resp_1","status":"completed",)"
        R"("output":[)" +
        sak::test::messageItem("hi") +
        R"(],"usage":{"input_tokens":1000,"output_tokens":500,"total_tokens":1500}}})");
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({usage_event}),
         sak::test::jsonReply(
             200,
             R"({"data":[{"id":"tool-model-1","pricing":{"prompt":"0.000002","completion":"0.000004"}}]})"),
         sak::test::sseReply({usage_event})});
    QVERIFY(server.listening());
    const QJsonObject prices{{sak::test::kLoopToolModel,
                              QJsonObject{{QStringLiteral("input"), QStringLiteral("1.00")},
                                          {QStringLiteral("output"), QStringLiteral("2.00")}}}};
    const auto vendors =
        sak::test::loopbackVendors(server.origin(),
                                   true,
                                   sak::test::kLoopVendor,
                                   QJsonObject{{QStringLiteral("prices_per_million_usd"), prices}});
    QVERIFY2(vendors, qPrintable(vendors ? QString() : vendors.error()));
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    auto book = std::make_shared<sak::ai::ModelPriceBook>();
    client.setPriceBook(book);
    QVector<TokenUsage> usages;
    QVector<QVector<QJsonObject>> listed;
    QObject::connect(&client,
                     &sak::ai::ModelClient::responseReady,
                     [&usages](const sak::ai::OpenAIResponseResult& result) {
                         usages.append(result.usage);
                     });
    QObject::connect(&client,
                     &sak::ai::ModelClient::modelEntriesReady,
                     [&listed](const QString&, const QVector<QJsonObject>& entries) {
                         listed.append(entries);
                     });
    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = sak::test::kLoopVendor;
    request.model = sak::test::kLoopToolModel;
    request.input = QStringLiteral("hello");
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QCOMPARE(usages.size(), 1);
    // The row's own prices: 1000 x $1 + 500 x $2 per million = $0.002.
    QVERIFY(usages.at(0).cost_pico_usd == std::optional<qint64>(2'000'000'000));
    client.listModels(sak::test::kLoopVendor);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QCOMPARE(listed.size(), 1);
    QCOMPARE(listed.at(0).size(), 1);
    client.createResponse(request);
    QVERIFY(QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000));
    QCOMPARE(usages.size(), 2);
    // Now the list's prices: 1000 x $2 + 500 x $4 per million = $0.004.
    QVERIFY(usages.at(1).cost_pico_usd == std::optional<qint64>(4'000'000'000));
    QCOMPARE(client.priceQuote(*vendors->vendor(sak::test::kLoopVendor), sak::test::kLoopToolModel)
                 .source,
             ModelPriceSource::VendorList);
}

void AiModelPriceTests::userFactsRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path =
        QDir(dir.path()).filePath(QStringLiteral("config/ai_model_user_facts.json"));
    sak::ai::ModelUserFactBook book;
    book.set(QStringLiteral("custom"),
             QStringLiteral("My-Model"),
             {.tool_calling = true,
              .context_window = 32'768,
              .price = ModelPriceCard{.input = 500'000,
                                      .cached_input = 50'000,
                                      .cache_write = {},
                                      .output = 1'500'000,
                                      .long_cached_input = {},
                                      .long_cache_write = {}}});
    book.set(QStringLiteral("ollama"),
             QStringLiteral("qwen3:8b"),
             {.tool_calling = false, .context_window = {}, .price = {}});
    QVERIFY(sak::ai::saveModelUserFacts(path, book));
    const auto loaded = sak::ai::loadModelUserFacts(path);
    QVERIFY2(loaded, qPrintable(loaded ? QString() : loaded.error()));
    QCOMPARE(loaded->size(), qsizetype{2});
    const auto facts = loaded->facts(QStringLiteral("custom"), QStringLiteral("my-model"));
    QVERIFY(facts.has_value());
    QVERIFY(facts->tool_calling == std::optional<bool>(true));
    QVERIFY(facts->context_window == std::optional<qint64>(32'768));
    QCOMPARE(facts->price->input, qint64{500'000});
    QVERIFY(facts->price->cached_input == std::optional<qint64>(50'000));
    QVERIFY(!facts->price->cache_write.has_value());
    const auto layer = loaded->capabilityLayer(QStringLiteral("custom"),
                                               QStringLiteral("my-model"));
    QCOMPARE(layer.tool_calling.source, sak::ai::CapabilitySource::User);
    QVERIFY(layer.context_window.value == std::optional<qint64>(32'768));
    QCOMPARE(loaded->capabilityLayer(QStringLiteral("ollama"), QStringLiteral("qwen3:8b"))
                 .tool_calling.state,
             sak::ai::CapabilityState::No);
    // No file is an empty book, not an error.
    const auto none =
        sak::ai::loadModelUserFacts(QDir(dir.path()).filePath(QStringLiteral("x.json")));
    QVERIFY(none);
    QCOMPARE(none->size(), qsizetype{0});
}

void AiModelPriceTests::userFactsThatAreNotFactsAreRefused() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("facts.json"));
    const auto write = [&path](const QJsonObject& entry) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        file.write(QJsonDocument(QJsonObject{{QStringLiteral("format_version"), 1},
                                             {QStringLiteral("models"), QJsonArray{entry}}})
                       .toJson());
        return true;
    };
    const QJsonObject good{{QStringLiteral("vendor"), QStringLiteral("custom")},
                           {QStringLiteral("model"), QStringLiteral("m")},
                           {QStringLiteral("context_window"), 4096}};
    QVERIFY(write(good));
    QVERIFY(sak::ai::loadModelUserFacts(path));
    QJsonObject zero = good;
    zero.insert(QStringLiteral("context_window"), 0);
    QVERIFY(write(zero));
    QVERIFY(!sak::ai::loadModelUserFacts(path));
    QJsonObject price = good;
    price.insert(QStringLiteral("price"),
                 QJsonObject{{QStringLiteral("input"), QStringLiteral("cheap")},
                             {QStringLiteral("output"), QStringLiteral("1.00")}});
    QVERIFY(write(price));
    QVERIFY(!sak::ai::loadModelUserFacts(path));
    QJsonObject tools = good;
    tools.insert(QStringLiteral("tool_calling"), QStringLiteral("yes"));
    QVERIFY(write(tools));
    QVERIFY(!sak::ai::loadModelUserFacts(path));
    QJsonObject no_model = good;
    no_model.remove(QStringLiteral("model"));
    QVERIFY(write(no_model));
    QVERIFY(!sak::ai::loadModelUserFacts(path));
}

void AiModelPriceTests::userFactsAreNeverWrittenThroughAJunction() {
    QTemporaryDir dir;
    QTemporaryDir outside;
    QVERIFY(dir.isValid());
    QVERIFY(outside.isValid());
    const QString canary_name = QStringLiteral("keep.txt");
    const QByteArray canary_bytes("the canary must survive");
    QVERIFY(sak::test::createCanary(outside.path(), canary_name, canary_bytes));
    const QString config = QDir(dir.path()).filePath(QStringLiteral("config"));
    QVERIFY(sak::test::createJunction(config, outside.path()));
    sak::ai::ModelUserFactBook book;
    book.set(QStringLiteral("custom"),
             QStringLiteral("m"),
             {.tool_calling = true, .context_window = {}, .price = {}});
    QVERIFY(!sak::ai::saveModelUserFacts(
        QDir(config).filePath(QStringLiteral("ai_model_user_facts.json")), book));
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QVERIFY(sak::test::canaryIntact(outside.path(), canary_name, canary_bytes));
}

QTEST_GUILESS_MAIN(AiModelPriceTests)
#include "test_ai_model_price.moc"
