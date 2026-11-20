// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_cost.h"

#include <algorithm>

namespace sak::ai {

namespace {

constexpr qint64 kMicroPerUnit = 1'000'000;
constexpr int kPriceDecimals = 6;
constexpr PicoUsd kPicoPerDisplayUnit = 100'000'000;  // $0.0001
constexpr int kDisplayDecimals = 4;
constexpr qint64 kDisplayUnitsPerUsd = 10'000;
constexpr int kDecimalBase = 10;
// Overflow bounds. A rate parses to under $1,000 per million tokens (under 1e9 micro-dollars) and
// a count is at most one billion tokens, so each of a turn's four products is under 1e18
// pico-dollars and their sum stays under a qint64's 9.2e18. The dearest published rate is $600
// per million output tokens; the largest context window is a few million tokens.
constexpr qsizetype kMaxPriceWholeDigits = 3;
constexpr qint64 kMaxPricedTokens = 1'000'000'000;

struct Rates {
    qint64 input{0};
    qint64 cached_input{0};
    qint64 cache_write{0};
    qint64 output{0};
};

/// The rates that apply to a request of @p input_tokens: the long-context tier bills the whole
/// request at its rates once the input reaches it.
Rates ratesFor(const ModelPriceCard& price, qint64 input_tokens) {
    const bool long_tier = price.long_context_from_tokens > 0 &&
                           input_tokens >= price.long_context_from_tokens;
    Rates rates;
    rates.input = long_tier ? price.long_input : price.input;
    rates.output = long_tier ? price.long_output : price.output;
    const std::optional<qint64> cached = long_tier ? price.long_cached_input : price.cached_input;
    // A vendor that names no cache rate is billed at the full input rate: never a guessed discount.
    rates.cached_input = cached.value_or(rates.input);
    rates.cache_write = long_tier ? price.long_cache_write.value_or(rates.input)
                                  : price.cache_write.value_or(rates.input);
    return rates;
}

bool isAsciiDigits(const QString& text) {
    return std::ranges::all_of(text, [](QChar ch) { return ch >= u'0' && ch <= u'9'; });
}

/// True when every count is one a real turn could report; a larger one would overflow the
/// pico-dollar arithmetic, so it is refused as unpriceable rather than wrapped.
bool countsArePriceable(const ModelUsage& usage) {
    for (const qint64 count : {
             usage.input_tokens,
             usage.cached_input_tokens,
             usage.cache_write_tokens,
             usage.output_tokens,
         }) {
        if (count < 0 || count > kMaxPricedTokens) {
            return false;
        }
    }
    return usage.cached_input_tokens + usage.cache_write_tokens <= usage.input_tokens;
}

}  // namespace

std::expected<qint64, QString> parseUsdPerMillion(const QString& text) {
    QString value = text.trimmed();
    if (value.startsWith(QLatin1Char('$'))) {
        value.remove(0, 1);
    }
    const qsizetype dot = value.indexOf(QLatin1Char('.'));
    const QString whole = dot < 0 ? value : value.left(dot);
    const QString fraction = dot < 0 ? QString() : value.mid(dot + 1);
    const bool whole_ok = !whole.isEmpty() && whole.size() <= kMaxPriceWholeDigits &&
                          isAsciiDigits(whole);
    const bool fraction_ok = fraction.size() <= kPriceDecimals && isAsciiDigits(fraction);
    if (!whole_ok || !fraction_ok) {
        return std::unexpected(QStringLiteral("Not a price: %1").arg(text));
    }
    const qint64 fraction_value =
        fraction.isEmpty() ? 0
                           : fraction.leftJustified(kPriceDecimals, QLatin1Char('0')).toLongLong();
    return (whole.toLongLong() * kMicroPerUnit) + fraction_value;
}

PicoUsd reserveCost(const ModelPriceCard& price,
                    qint64 input_tokens_estimate,
                    qint64 output_cap_tokens) {
    const Rates rates = ratesFor(price, input_tokens_estimate);
    // The worst case: no cache discount, and every input token at the dearer of reading fresh or
    // writing the cache.
    const qint64 input_rate = std::max(rates.input, rates.cache_write);
    return (std::clamp<qint64>(input_tokens_estimate, 0, kMaxPricedTokens) * input_rate) +
           (std::clamp<qint64>(output_cap_tokens, 0, kMaxPricedTokens) * rates.output) +
           std::max<PicoUsd>(price.per_request, 0);
}

std::optional<PicoUsd> settleCost(const ModelPriceCard& price, const ModelUsage& usage) {
    if (!countsArePriceable(usage)) {
        return std::nullopt;
    }
    const Rates rates = ratesFor(price, usage.input_tokens);
    const qint64 fresh = usage.input_tokens - usage.cached_input_tokens - usage.cache_write_tokens;
    return (fresh * rates.input) + (usage.cached_input_tokens * rates.cached_input) +
           (usage.cache_write_tokens * rates.cache_write) + (usage.output_tokens * rates.output) +
           std::max<PicoUsd>(price.per_request, 0);
}

QString formatUsd(PicoUsd amount) {
    const qint64 units = amount <= 0 ? 0 : (amount + kPicoPerDisplayUnit - 1) / kPicoPerDisplayUnit;
    return QStringLiteral("$%1.%2")
        .arg(units / kDisplayUnitsPerUsd)
        .arg(units % kDisplayUnitsPerUsd, kDisplayDecimals, kDecimalBase, QLatin1Char('0'));
}

QString formatUsdPerMillion(qint64 micro_per_million) {
    const qint64 rate = std::max<qint64>(micro_per_million, 0);
    QString fraction = QStringLiteral("%1").arg(
        rate % kMicroPerUnit, kPriceDecimals, kDecimalBase, QLatin1Char('0'));
    constexpr qsizetype kMinDecimals = 2;
    while (fraction.size() > kMinDecimals && fraction.endsWith(QLatin1Char('0'))) {
        fraction.chop(1);
    }
    return QStringLiteral("%1.%2").arg(rate / kMicroPerUnit).arg(fraction);
}

QString ChatSpendCap::refusalFor(PicoUsd worst_case) const {
    const PicoUsd spent = m_settled + m_uncertain + m_pending;
    if (spent + worst_case <= m_cap) {
        return {};
    }
    return QStringLiteral(
               "This chat has spent %1 of its %2 cap; this request could cost up to %3. Raise "
               "the cap or start a new chat.")
        .arg(formatUsd(spent), formatUsd(m_cap), formatUsd(worst_case));
}

QString ChatSpendCap::reserve(PicoUsd worst_case) {
    QString refusal = refusalFor(worst_case);
    if (refusal.isEmpty()) {
        m_pending += worst_case;
    }
    return refusal;
}

void ChatSpendCap::settle(std::optional<PicoUsd> settled, PicoUsd reservation) {
    m_pending = std::max<PicoUsd>(m_pending - reservation, 0);
    record(settled, reservation);
}

void ChatSpendCap::restore(PicoUsd settled, PicoUsd uncertain) {
    m_settled = std::max<PicoUsd>(settled, 0);
    m_uncertain = std::max<PicoUsd>(uncertain, 0);
    m_pending = 0;
}

void ChatSpendCap::record(std::optional<PicoUsd> settled, PicoUsd reservation) {
    if (settled.has_value()) {
        m_settled += *settled;
    } else {
        m_uncertain += reservation;  // sent, no usage reported: the whole reservation stands
    }
}

}  // namespace sak::ai
