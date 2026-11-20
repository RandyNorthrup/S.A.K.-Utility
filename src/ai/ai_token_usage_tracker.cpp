// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_token_usage_tracker.h"

#include <QLocale>

#include <cmath>
#include <limits>

namespace sak::ai {

namespace {

// Convert a JSON number to a token count without invoking undefined behaviour: a
// non-finite or out-of-[0, INT64_MAX] magnitude cast to qint64 is UB, so clamp
// instead. Token counts are never negative, so a negative value collapses to 0.
[[nodiscard]] qint64 jsonInt64(const QJsonObject& obj, const QString& key) noexcept {
    const auto value = obj.value(key);
    if (!value.isDouble()) {
        return 0;
    }
    const double raw = value.toDouble();
    if (!std::isfinite(raw) || raw <= 0.0) {
        return 0;
    }
    if (raw >= static_cast<double>(std::numeric_limits<qint64>::max())) {
        return std::numeric_limits<qint64>::max();
    }
    return static_cast<qint64>(raw);
}

// Saturating add so a session total can never overflow qint64 (UB) when extreme
// per-turn counts accumulate; it pins at the type bound instead of wrapping.
[[nodiscard]] qint64 saturatingAdd(qint64 lhs, qint64 rhs) noexcept {
    if (rhs > 0 && lhs > std::numeric_limits<qint64>::max() - rhs) {
        return std::numeric_limits<qint64>::max();
    }
    if (rhs < 0 && lhs < std::numeric_limits<qint64>::min() - rhs) {
        return std::numeric_limits<qint64>::min();
    }
    return lhs + rhs;
}

[[nodiscard]] QString n(qint64 value) {
    return QLocale().toString(value);
}

/// xAI's unit for cost: ticks of 1e-10 USD (as prior research's price card counts them), so one
/// tick is 100 pico-dollars.
constexpr qint64 kPicoUsdPerXaiTick = 100;
/// The largest cost read back: $9,000 in pico-dollars, far above any chat, and below 2^53, so every
/// whole number up to it is exact as a JSON number.
constexpr qint64 kMaxCostPicoUsd = 9'000'000'000'000'000LL;

/// A non-negative whole number of pico-dollars (or ticks) at @p key; empty when there is none or it
/// is not one.
[[nodiscard]] std::optional<qint64> costAt(const QJsonObject& obj,
                                           const QString& key,
                                           qint64 scale) noexcept {
    const QJsonValue value = obj.value(key);
    if (!value.isDouble()) {
        return std::nullopt;
    }
    const double raw = value.toDouble();
    // Whole units: a cost read back is a whole number of them, so the quotient is floored.
    const qint64 max_units = kMaxCostPicoUsd / scale;
    const auto limit = static_cast<double>(max_units);
    if (!std::isfinite(raw) || raw < 0.0 || raw > limit || std::floor(raw) != raw) {
        return std::nullopt;
    }
    return static_cast<qint64>(raw) * scale;
}

void putCost(QJsonObject* obj, const QString& key, const std::optional<qint64>& cost) {
    if (cost.has_value()) {
        obj->insert(key, static_cast<double>(*cost));
    }
}

}  // namespace

QJsonObject TokenUsageTracker::toJson(const TokenUsage& usage) {
    QJsonObject obj;
    obj.insert(QStringLiteral("input_tokens"), static_cast<double>(usage.input_tokens));
    obj.insert(QStringLiteral("cached_input_tokens"),
               static_cast<double>(usage.cached_input_tokens));
    obj.insert(QStringLiteral("cache_write_tokens"), static_cast<double>(usage.cache_write_tokens));
    obj.insert(QStringLiteral("output_tokens"), static_cast<double>(usage.output_tokens));
    obj.insert(QStringLiteral("reasoning_tokens"), static_cast<double>(usage.reasoning_tokens));
    obj.insert(QStringLiteral("total_tokens"), static_cast<double>(usage.total_tokens));
    putCost(&obj, QStringLiteral("cost_pico_usd"), usage.cost_pico_usd);
    putCost(&obj, QStringLiteral("reported_cost_pico_usd"), usage.reported_cost_pico_usd);
    if (usage.unpriced_turns > 0) {
        obj.insert(QStringLiteral("unpriced_turns"), static_cast<double>(usage.unpriced_turns));
    }
    return obj;
}

void TokenUsageTracker::reset() noexcept {
    m_last_turn = {};
    m_session_total = {};
}

void TokenUsageTracker::addTurn(const TokenUsage& usage) noexcept {
    m_last_turn = usage;
    m_session_total.input_tokens = saturatingAdd(m_session_total.input_tokens, usage.input_tokens);
    m_session_total.cached_input_tokens = saturatingAdd(m_session_total.cached_input_tokens,
                                                        usage.cached_input_tokens);
    m_session_total.cache_write_tokens = saturatingAdd(m_session_total.cache_write_tokens,
                                                       usage.cache_write_tokens);
    m_session_total.output_tokens = saturatingAdd(m_session_total.output_tokens,
                                                  usage.output_tokens);
    m_session_total.reasoning_tokens = saturatingAdd(m_session_total.reasoning_tokens,
                                                     usage.reasoning_tokens);
    m_session_total.total_tokens = saturatingAdd(m_session_total.total_tokens, usage.total_tokens);
    if (usage.cost_pico_usd.has_value()) {
        m_session_total.cost_pico_usd = saturatingAdd(m_session_total.cost_pico_usd.value_or(0),
                                                      *usage.cost_pico_usd);
    } else {
        m_session_total.unpriced_turns = saturatingAdd(m_session_total.unpriced_turns, 1);
    }
}

TokenUsage TokenUsageTracker::fromJson(const QJsonObject& usage_json) noexcept {
    TokenUsage usage;
    usage.input_tokens = jsonInt64(usage_json, QStringLiteral("input_tokens"));
    usage.output_tokens = jsonInt64(usage_json, QStringLiteral("output_tokens"));
    usage.total_tokens = jsonInt64(usage_json, QStringLiteral("total_tokens"));

    // The OpenAI API path nests these under *_tokens_details; the trace-store
    // writer (tokenUsageToJson) emits them as flat keys. Accept both so persisted
    // trace/activity events round-trip instead of always reloading as zero.
    const auto input_details = usage_json.value(QStringLiteral("input_tokens_details")).toObject();
    usage.cached_input_tokens = jsonInt64(input_details, QStringLiteral("cached_tokens"));
    if (usage.cached_input_tokens == 0) {
        usage.cached_input_tokens = jsonInt64(usage_json, QStringLiteral("cached_input_tokens"));
    }

    usage.cache_write_tokens = jsonInt64(usage_json, QStringLiteral("cache_write_tokens"));
    if (usage.cache_write_tokens == 0) {  // OpenAI's Responses usage nests it with the reads
        usage.cache_write_tokens = jsonInt64(input_details, QStringLiteral("cache_write_tokens"));
    }

    const auto output_details =
        usage_json.value(QStringLiteral("output_tokens_details")).toObject();
    usage.reasoning_tokens = jsonInt64(output_details, QStringLiteral("reasoning_tokens"));
    if (usage.reasoning_tokens == 0) {
        usage.reasoning_tokens = jsonInt64(usage_json, QStringLiteral("reasoning_tokens"));
    }

    usage.cost_pico_usd = costAt(usage_json, QStringLiteral("cost_pico_usd"), 1);
    usage.reported_cost_pico_usd = costAt(usage_json, QStringLiteral("reported_cost_pico_usd"), 1);
    if (!usage.reported_cost_pico_usd.has_value()) {
        usage.reported_cost_pico_usd =
            costAt(usage_json, QStringLiteral("cost_in_usd_ticks"), kPicoUsdPerXaiTick);
    }
    usage.unpriced_turns = jsonInt64(usage_json, QStringLiteral("unpriced_turns"));
    return usage;
}

QString TokenUsageTracker::formatTurn(const TokenUsage& usage) {
    // In the session's form, total first and the parts in parentheses: the turn used slashes and
    // the session parentheses, side by side in one line (review 5, Z16).
    return QStringLiteral("%1 total (%2 in, %3 cached, %4 out, %5 reasoning)")
        .arg(n(usage.total_tokens),
             n(usage.input_tokens),
             n(usage.cached_input_tokens),
             n(usage.output_tokens),
             n(usage.reasoning_tokens));
}

QString TokenUsageTracker::formatSession(const TokenUsage& usage) {
    return QStringLiteral("%1 total (%2 in, %3 out)")
        .arg(n(usage.total_tokens), n(usage.input_tokens), n(usage.output_tokens));
}

}  // namespace sak::ai
