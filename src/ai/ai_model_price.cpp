// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_price.h"

#include "sak/ai/ai_models_dev_catalogue.h"

#include <QJsonValue>
#include <QMutexLocker>

#include <algorithm>
#include <cmath>
#include <utility>

namespace sak::ai {

namespace {

constexpr int kPicoDecimals = 12;
constexpr double kPicoPerUsd = 1e12;
/// The largest dollar figure read from a vendor: $9,000 (exact as pico-dollars in a double).
constexpr double kMaxReportedUsd = 9000.0;
/// The largest per-token rate read from a list: under $1,000 per million tokens (as
/// parseUsdPerMillion), i.e. under a tenth of a cent per token.
constexpr qint64 kMaxMicroPerMillion = 1'000'000'000;
/// xAI's ticks are 1e-10 dollars per token; micro-dollars per million tokens are 1e-12 dollars per
/// token, so one tick is 100 of them.
constexpr qint64 kMicroPerMillionPerXaiTick = 100;
constexpr qint64 kMaxXaiTicks = kMaxMicroPerMillion / kMicroPerMillionPerXaiTick;
constexpr QLatin1StringView kLocalPriceSource("none-local");
/// The ChatGPT plan's row: paid by the technician's plan, never dollars (plan 4.5).
constexpr QLatin1StringView kPlanPriceSource("plan");

bool allDigits(const QString& text) {
    return std::ranges::all_of(text, [](QChar ch) { return ch >= u'0' && ch <= u'9'; });
}

/// A decimal dollar string ("0.0000025") times 1e12, exactly: digits past the twelfth decimal
/// round UP, so a rate is never under-counted. Empty for anything else (OpenRouter writes "-1"
/// for a router whose price varies).
std::optional<qint64> picoFromDecimal(const QString& text) {
    const QString value = text.trimmed();
    const qsizetype dot = value.indexOf(QLatin1Char('.'));
    const QString whole = dot < 0 ? value : value.left(dot);
    const QString fraction = dot < 0 ? QString() : value.mid(dot + 1);
    constexpr qsizetype kMaxWholeDigits = 3;
    if (whole.isEmpty() || whole.size() > kMaxWholeDigits || !allDigits(whole) ||
        !allDigits(fraction)) {
        return std::nullopt;
    }
    const QString kept =
        fraction.left(kPicoDecimals).leftJustified(kPicoDecimals, QLatin1Char('0'));
    const bool rest = fraction.size() > kPicoDecimals &&
                      std::ranges::any_of(fraction.mid(kPicoDecimals),
                                          [](QChar ch) { return ch != u'0'; });
    constexpr qint64 kPicoPerWhole = 1'000'000'000'000;
    return (whole.toLongLong() * kPicoPerWhole) + kept.toLongLong() + (rest ? 1 : 0);
}

/// A per-token decimal rate as micro-dollars per million tokens (the same number as pico-dollars
/// per token).
std::optional<qint64> listRate(const QJsonValue& value) {
    if (!value.isString()) {
        return std::nullopt;
    }
    const std::optional<qint64> rate = picoFromDecimal(value.toString());
    if (!rate || *rate >= kMaxMicroPerMillion) {
        return std::nullopt;
    }
    return rate;
}

/// An optional field: absent is fine, present and malformed refuses the card.
bool optionalListRate(const QJsonObject& pricing,
                      const QString& field,
                      std::optional<qint64>* out) {
    if (!pricing.contains(field)) {
        return true;
    }
    *out = listRate(pricing.value(field));
    return out->has_value();
}

std::optional<ModelPriceCard> openRouterCard(const QJsonObject& pricing) {
    const std::optional<qint64> input = listRate(pricing.value(QStringLiteral("prompt")));
    const std::optional<qint64> output = listRate(pricing.value(QStringLiteral("completion")));
    if (!input || !output) {
        return std::nullopt;
    }
    ModelPriceCard card{
        .input = *input,
        .cached_input = {},
        .cache_write = {},
        .output = *output,
        .long_cached_input = {},
        .long_cache_write = {},
    };
    std::optional<qint64> request;
    std::optional<qint64> reasoning;
    if (!optionalListRate(pricing, QStringLiteral("input_cache_read"), &card.cached_input) ||
        !optionalListRate(pricing, QStringLiteral("input_cache_write"), &card.cache_write) ||
        !optionalListRate(pricing, QStringLiteral("request"), &request) ||
        !optionalListRate(pricing, QStringLiteral("internal_reasoning"), &reasoning)) {
        return std::nullopt;
    }
    // Reasoning tokens are billed as output: where reasoning has its own rate, the dearer one.
    card.output = std::max(card.output, reasoning.value_or(0));
    card.per_request = request.value_or(0);  // dollars x 1e12: pico-dollars per request
    return card;
}

std::optional<qint64> xaiRate(const QJsonValue& value) {
    if (!value.isDouble()) {
        return std::nullopt;
    }
    const double ticks = value.toDouble();
    if (!std::isfinite(ticks) || ticks < 0.0 || ticks >= static_cast<double>(kMaxXaiTicks) ||
        std::floor(ticks) != ticks) {
        return std::nullopt;
    }
    return static_cast<qint64>(ticks) * kMicroPerMillionPerXaiTick;
}

bool optionalXaiRate(const QJsonObject& entry, const QString& field, std::optional<qint64>* out) {
    if (!entry.contains(field)) {
        return true;
    }
    *out = xaiRate(entry.value(field));
    return out->has_value();
}

std::optional<ModelPriceCard> xaiCard(const QJsonObject& entry) {
    const std::optional<qint64> input =
        xaiRate(entry.value(QStringLiteral("prompt_text_token_price")));
    const std::optional<qint64> output =
        xaiRate(entry.value(QStringLiteral("completion_text_token_price")));
    if (!input || !output) {
        return std::nullopt;
    }
    ModelPriceCard card{
        .input = *input,
        .cached_input = {},
        .cache_write = {},
        .output = *output,
        .long_cached_input = {},
        .long_cache_write = {},
    };
    if (!optionalXaiRate(
            entry, QStringLiteral("cached_prompt_text_token_price"), &card.cached_input)) {
        return std::nullopt;
    }
    const std::optional<qint64> long_input =
        xaiRate(entry.value(QStringLiteral("prompt_text_token_price_long_context")));
    const std::optional<qint64> long_output =
        xaiRate(entry.value(QStringLiteral("completion_text_token_price_long_context")));
    const qint64 threshold = entry.value(QStringLiteral("long_context_threshold")).toInteger();
    if (long_input && long_output && threshold > 0) {
        card.long_context_from_tokens = threshold;
        card.long_input = *long_input;
        card.long_output = *long_output;
        if (!optionalXaiRate(entry,
                             QStringLiteral("cached_prompt_text_token_price_long_context"),
                             &card.long_cached_input)) {
            return std::nullopt;
        }
    }
    return card;
}

/// A price page's long-context tier ({from_input_tokens, input, cached_input, output}) laid into
/// @p card; false when it is malformed.
bool applyPresetTier(const QJsonObject& tier, ModelPriceCard* card) {
    const auto tier_rate = [&tier](const char* field) {
        return parseUsdPerMillion(tier.value(QLatin1String(field)).toString());
    };
    const auto long_input = tier_rate("input");
    const auto long_output = tier_rate("output");
    const auto long_cached = tier_rate("cached_input");
    const qint64 from = tier.value(QStringLiteral("from_input_tokens")).toInteger();
    if (!long_input || !long_output || !long_cached || from <= 0) {
        return false;
    }
    card->long_context_from_tokens = from;
    card->long_input = *long_input;
    card->long_output = *long_output;
    card->long_cached_input = *long_cached;
    return true;
}

/// The row's own price page (Meta's "prices_per_million_usd"): dollars per million as strings.
std::optional<ModelPriceCard> presetCard(const ModelVendorPreset& vendor, const QString& model) {
    const QJsonObject prices =
        vendor.row.value(QStringLiteral("prices_per_million_usd")).toObject();
    const QJsonObject price = prices.value(model).toObject();
    if (price.isEmpty()) {
        return std::nullopt;
    }
    const auto rate = [&price](const char* field) {
        return parseUsdPerMillion(price.value(QLatin1String(field)).toString());
    };
    const auto input = rate("input");
    const auto output = rate("output");
    if (!input || !output) {
        return std::nullopt;
    }
    ModelPriceCard card{
        .input = *input,
        .cached_input = {},
        .cache_write = {},
        .output = *output,
        .long_cached_input = {},
        .long_cache_write = {},
    };
    if (price.contains(QStringLiteral("cached_input"))) {
        const auto cached = rate("cached_input");
        if (!cached) {
            return std::nullopt;
        }
        card.cached_input = *cached;
    }
    const QJsonObject tier = price.value(QStringLiteral("long_context")).toObject();
    if (!tier.isEmpty() && !applyPresetTier(tier, &card)) {
        return std::nullopt;
    }
    return card;
}

std::optional<ModelPriceCard> catalogueCard(const ModelVendorPreset& vendor, const QString& model) {
    const QJsonObject cost =
        vendor.row.value(QStringLiteral("catalogue_prices")).toObject().value(model).toObject();
    if (cost.isEmpty()) {
        return std::nullopt;
    }
    return priceCardFromModelsDevCost(cost);
}

ModelPriceQuote priced(const ModelPriceCard& card, ModelPriceSource source, QString provenance) {
    return {
        .kind = ModelPriceKind::Priced,
        .card = card,
        .source = source,
        .provenance = std::move(provenance),
    };
}


}  // namespace

QString ModelPriceQuote::label() const {
    switch (kind) {
    case ModelPriceKind::Priced:
        if (card.has_value()) {
            return QStringLiteral("$%1 in / $%2 out per 1M tokens")
                .arg(formatUsdPerMillion(card->input), formatUsdPerMillion(card->output));
        }
        break;
    case ModelPriceKind::PlanUsage:
        return QStringLiteral("plan usage");
    case ModelPriceKind::NoCharge:
        return QStringLiteral("no charge (local)");
    case ModelPriceKind::Unknown:
        break;
    }
    return QStringLiteral("price unknown");
}

std::optional<PicoUsd> picoUsdFromDollars(const QJsonValue& value) {
    if (!value.isDouble()) {
        return std::nullopt;
    }
    const double dollars = value.toDouble();
    if (!std::isfinite(dollars) || dollars < 0.0 || dollars >= kMaxReportedUsd) {
        return std::nullopt;
    }
    return static_cast<PicoUsd>(std::llround(dollars * kPicoPerUsd));
}

std::optional<ModelPriceCard> priceCardFromListEntry(const ModelVendorPreset& vendor,
                                                     const QJsonObject& entry) {
    if (entry.value(QStringLiteral("pricing")).isObject()) {
        return openRouterCard(entry.value(QStringLiteral("pricing")).toObject());
    }
    if (vendor.family == ModelWireFamily::Responses &&
        entry.contains(QStringLiteral("prompt_text_token_price"))) {
        return xaiCard(entry);
    }
    return std::nullopt;
}

ModelPriceQuote quoteModelPrice(const ModelVendorPreset& vendor,
                                const QString& model_id,
                                const ModelPriceCard* list_card,
                                const ModelPriceCard* user_card,
                                ModelBilling billing) {
    if (billing == ModelBilling::Plan || vendor.price_source == kPlanPriceSource) {
        return {.kind = ModelPriceKind::PlanUsage, .card = {}, .provenance = {}};
    }
    if (vendor.price_source == kLocalPriceSource) {
        return {.kind = ModelPriceKind::NoCharge, .card = {}, .provenance = {}};
    }
    const QString model = model_id.trimmed().toLower();
    if (list_card != nullptr) {
        return priced(*list_card,
                      ModelPriceSource::VendorList,
                      QStringLiteral("%1's own models list").arg(vendor.label));
    }
    if (const auto preset = presetCard(vendor, model)) {
        return priced(*preset,
                      ModelPriceSource::Preset,
                      QStringLiteral("%1's price page (%2, read %3)")
                          .arg(vendor.label,
                               vendor.row.value(QStringLiteral("prices_source")).toString(),
                               vendor.row.value(QStringLiteral("prices_checked")).toString()));
    }
    if (const auto catalogue = catalogueCard(vendor, model)) {
        return priced(*catalogue,
                      ModelPriceSource::Catalogue,
                      QStringLiteral("the models.dev catalog, %1")
                          .arg(vendor.row.value(QStringLiteral("catalogue_fetched")).toString()));
    }
    if (user_card != nullptr) {
        return priced(*user_card, ModelPriceSource::User, QStringLiteral("the price you entered"));
    }
    return {};
}

std::optional<PicoUsd> turnCost(const ModelPriceQuote& quote, const TokenUsage& usage) {
    if (quote.kind == ModelPriceKind::NoCharge) {
        return PicoUsd{0};
    }
    if (quote.kind == ModelPriceKind::PlanUsage) {
        return std::nullopt;
    }
    if (usage.reported_cost_pico_usd.has_value()) {
        return usage.reported_cost_pico_usd;
    }
    if (usage.isEmpty() || !quote.card.has_value()) {
        return std::nullopt;
    }
    return settleCost(*quote.card,
                      ModelUsage{
                          .input_tokens = usage.input_tokens,
                          .cached_input_tokens = usage.cached_input_tokens,
                          .cache_write_tokens = usage.cache_write_tokens,
                          .output_tokens = usage.output_tokens,
                      });
}

void ModelPriceBook::setListPrices(const ModelVendorPreset& vendor,
                                   const QVector<QJsonObject>& entries,
                                   const QDateTime& fetched_at) {
    ListPrices prices;
    prices.fetched_at = fetched_at;
    for (const QJsonObject& entry : entries) {
        const ModelCapabilityRecord listed = ModelCapabilityRecord::fromModelsListEntry(vendor,
                                                                                        entry);
        const QString model = listed.model_id.toLower();
        if (model.isEmpty()) {
            continue;
        }
        if (const auto card = priceCardFromListEntry(vendor, entry)) {
            prices.cards.insert(model, *card);
        }
        const QJsonObject facts = listed.factsJson();
        if (!facts.isEmpty()) {
            prices.facts.insert(model, facts);
        }
    }
    const QMutexLocker locker(&m_mutex);
    m_list.insert(vendor.id, prices);
}

void ModelPriceBook::setUserFacts(const ModelUserFactBook& facts) {
    const QMutexLocker locker(&m_mutex);
    m_user = facts;
}

ModelUserFactBook ModelPriceBook::userFacts() const {
    const QMutexLocker locker(&m_mutex);
    return m_user;
}

void ModelPriceBook::recordRefusal(const QString& vendor_id,
                                   const QString& model_id,
                                   const QString& message) {
    const QMutexLocker locker(&m_mutex);
    const QString vendor = vendor_id.trimmed();
    auto found = m_refusals.find(vendor);
    if (found == m_refusals.end()) {
        found = m_refusals.insert(vendor, {});
    }
    found->insert(model_id.trimmed().toLower(), message.trimmed());
}

QString ModelPriceBook::refusal(const QString& vendor_id, const QString& model_id) const {
    const QMutexLocker locker(&m_mutex);
    return m_refusals.value(vendor_id.trimmed()).value(model_id.trimmed().toLower());
}

QHash<QString, QString> ModelPriceBook::refusals(const QString& vendor_id) const {
    const QMutexLocker locker(&m_mutex);
    return m_refusals.value(vendor_id.trimmed());
}

ModelVendorPreset ModelPriceBook::withKnownFacts(const ModelVendorPreset& vendor) const {
    ModelVendorPreset known = vendor;
    QJsonObject user_facts;
    const QMutexLocker locker(&m_mutex);
    for (auto it = m_user.entries().constBegin(); it != m_user.entries().constEnd(); ++it) {
        const qsizetype split = it.key().indexOf(QLatin1Char('\n'));
        if (it.key().left(split) != vendor.id) {
            continue;
        }
        const ModelCapabilityRecord layer = m_user.capabilityLayer(vendor.id,
                                                                   it.key().mid(split + 1));
        user_facts.insert(it.key().mid(split + 1), layer.factsJson());
    }
    known.row.insert(QStringLiteral("list_facts"), m_list.value(vendor.id).facts);
    known.row.insert(QStringLiteral("user_facts"), user_facts);
    return known;
}

ModelPriceQuote ModelPriceBook::quote(const ModelVendorPreset& vendor,
                                      const QString& model_id,
                                      ModelBilling billing) const {
    const QString model = model_id.trimmed().toLower();
    std::optional<ModelPriceCard> list_card;
    QDateTime fetched_at;
    std::optional<ModelPriceCard> user_card;
    {
        const QMutexLocker locker(&m_mutex);
        const auto list = m_list.constFind(vendor.id);
        if (list != m_list.constEnd() && list->cards.contains(model)) {
            list_card = list->cards.value(model);
            fetched_at = list->fetched_at;
        }
        const std::optional<ModelUserFacts> user = m_user.facts(vendor.id, model);
        if (user.has_value()) {
            user_card = user->price;
        }
    }
    ModelPriceQuote quote = quoteModelPrice(vendor,
                                            model,
                                            list_card ? &*list_card : nullptr,
                                            user_card ? &*user_card : nullptr,
                                            billing);
    if (quote.source == ModelPriceSource::VendorList && fetched_at.isValid()) {
        quote.provenance +=
            QStringLiteral(", fetched %1").arg(fetched_at.toUTC().toString(Qt::ISODate));
    }
    return quote;
}

}  // namespace sak::ai
