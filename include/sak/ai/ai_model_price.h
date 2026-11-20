// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_price.h
/// @brief What a model costs, where that price comes from, and what a turn cost.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.5, a port of the price lookup in prior research (MIT,
/// same owner). A price is never guessed.
/// Sources, first that has one wins:
///   1. the vendor's own models list (OpenRouter's "pricing", xAI's language-models ticks);
///   2. the vendor's own price page carried in its row (Meta's "prices_per_million_usd"), which
///      ranks above a third-party catalogue as capability presets do (plan 4.1);
///   3. the vendored models.dev snapshot (the row's "catalogue_prices", ai_models_dev_catalogue.h);
///   4. the price the technician entered (ai_model_user_facts.h);
/// else "price unknown". A local server is "no charge" and the ChatGPT plan "plan usage": neither
/// is billed per token.
///
/// A turn's cost is the vendor's own figure where it gives one (OpenRouter's usage.cost, xAI's
/// cost_in_usd_ticks), else its usage priced by the card (reasoning billed as output, cache reads
/// and writes at their rates). Missing usage leaves the cost unknown, never zero.

#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_model_user_facts.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_token_usage_tracker.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

namespace sak::ai {

/// How the route is paid for.
enum class ModelBilling : std::uint8_t {
    Metered,  ///< per token: an API key, a CLI token, a local server
    Plan,     ///< the technician's ChatGPT plan (P4): "plan usage", never dollars
};

enum class ModelPriceKind : std::uint8_t {
    Priced,     ///< a price card applies
    PlanUsage,  ///< paid by a subscription plan
    NoCharge,   ///< a local server
    Unknown,    ///< no source prices it
};

/// Where a price came from, in rising precedence.
enum class ModelPriceSource : std::uint8_t {
    None,
    User,
    Catalogue,
    Preset,
    VendorList,
};

struct ModelPriceQuote {
    ModelPriceKind kind{ModelPriceKind::Unknown};
    std::optional<ModelPriceCard> card;
    ModelPriceSource source{ModelPriceSource::None};
    /// Where the card is from, for a tooltip ("models.dev catalogue, 2026-11-19").
    QString provenance;

    /// True when the turn is billed in dollars a per-chat cap counts.
    [[nodiscard]] bool isBilledPerToken() const noexcept {
        return kind == ModelPriceKind::Priced || kind == ModelPriceKind::Unknown;
    }
    /// "$2.50 in / $15.00 out per 1M tokens", "plan usage", "no charge (local)", "price unknown".
    [[nodiscard]] QString label() const;
};

/// A vendor-reported dollar amount (OpenRouter's usage.cost) as pico-dollars, rounded to the
/// nearest; empty when it is not a non-negative number under $9,000.
[[nodiscard]] std::optional<PicoUsd> picoUsdFromDollars(const QJsonValue& value);

/// The price one models-list entry gives (the row's price_source "list"): OpenRouter's "pricing"
/// (decimal dollars per token: prompt, completion, input_cache_read, input_cache_write, request)
/// or xAI's integer ticks of 1e-10 dollars per token (prompt_text_token_price, ..., with its
/// long-context tier). Empty when the entry carries none S.A.K. reads, or one that does not parse.
[[nodiscard]] std::optional<ModelPriceCard> priceCardFromListEntry(const ModelVendorPreset& vendor,
                                                                   const QJsonObject& entry);

/// The quote for @p model_id at @p vendor from the given sources (null: that source has none).
[[nodiscard]] ModelPriceQuote quoteModelPrice(const ModelVendorPreset& vendor,
                                              const QString& model_id,
                                              const ModelPriceCard* list_card,
                                              const ModelPriceCard* user_card,
                                              ModelBilling billing = ModelBilling::Metered);

/// What a turn cost, in pico-dollars: the vendor's reported cost where @p usage has one, else the
/// usage priced by the quote's card; zero for a local server. Empty when it is unknown: an
/// unpriced model, a plan, a turn with no usage.
[[nodiscard]] std::optional<PicoUsd> turnCost(const ModelPriceQuote& quote,
                                              const TokenUsage& usage);

/// What a running S.A.K. knows about models beyond its catalogue: each vendor's last models list
/// (its prices and the facts its entries give), the models a vendor refused in its own words,
/// and the technician's own facts and prices. Shared by the panel's client and the subagents'
/// (every member locks).
class ModelPriceBook {
public:
    /// Replaces @p vendor's list prices and list facts with those its models-list @p entries
    /// carry (priceCardFromListEntry, ModelCapabilityRecord::fromModelsListEntry).
    void setListPrices(const ModelVendorPreset& vendor,
                       const QVector<QJsonObject>& entries,
                       const QDateTime& fetched_at);
    void setUserFacts(const ModelUserFactBook& facts);
    [[nodiscard]] ModelUserFactBook userFacts() const;
    [[nodiscard]] ModelPriceQuote quote(const ModelVendorPreset& vendor,
                                        const QString& model_id,
                                        ModelBilling billing = ModelBilling::Metered) const;

    /// The vendor refused @p model_id (its answer to a request for it was HTTP 404), in
    /// @p message, its own words: Google's "no longer available to new users" for a model its own
    /// list holds (live run 2). No rule is invented beyond that; the picker shows it as it came.
    void recordRefusal(const QString& vendor_id, const QString& model_id, const QString& message);
    /// The vendor's refusal of @p model_id; empty when it has not refused it.
    [[nodiscard]] QString refusal(const QString& vendor_id, const QString& model_id) const;
    /// Every refusal of @p vendor_id, by lower-case model id.
    [[nodiscard]] QHash<QString, QString> refusals(const QString& vendor_id) const;

    /// @p vendor with this book's facts laid into its row ("list_facts", "user_facts"), so every
    /// capability lookup a request makes -- the capability check, the wire's own (Ollama's
    /// num_ctx) -- sees them at their rank (ModelCapabilityRecord::fromVendorRow).
    [[nodiscard]] ModelVendorPreset withKnownFacts(const ModelVendorPreset& vendor) const;

private:
    struct ListPrices {
        QHash<QString, ModelPriceCard> cards;  ///< key: lower-case model id
        QJsonObject facts;                     ///< lower-case model id -> facts
        QDateTime fetched_at;
    };

    mutable QMutex m_mutex;
    QHash<QString, ListPrices> m_list;
    QHash<QString, QHash<QString, QString>> m_refusals;
    ModelUserFactBook m_user;
};

}  // namespace sak::ai
