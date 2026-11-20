// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QJsonObject>
#include <QString>

#include <optional>

namespace sak::ai {

struct TokenUsage {
    /// All input, read from and written to the vendor's prompt cache included.
    qint64 input_tokens{0};
    /// Input read from the vendor's prompt cache.
    qint64 cached_input_tokens{0};
    qint64 output_tokens{0};
    qint64 reasoning_tokens{0};
    qint64 total_tokens{0};
    /// Input written to the vendor's prompt cache (Anthropic's cache_creation_input_tokens),
    /// billed at its own rate (ModelUsage::cache_write_tokens, plan 4.5). Last, so the positional
    /// initializers written before it keep their meaning.
    qint64 cache_write_tokens{0};
    /// What the vendor itself said the turn cost, in pico-dollars (1e-12 USD): OpenRouter's
    /// usage.cost, xAI's cost_in_usd_ticks. Empty when it said nothing.
    std::optional<qint64> reported_cost_pico_usd;
    /// What the turn cost, in pico-dollars (ModelClient sets it: the reported cost, else the usage
    /// priced by the model's price card, zero for a local model; plan 4.5). Empty when the cost is
    /// unknown -- an unpriced model, a turn with no usage -- and never zero for that. For a session
    /// total: the sum of the turns whose cost is known.
    std::optional<qint64> cost_pico_usd;
    /// A session total's turns whose cost is unknown.
    qint64 unpriced_turns{0};

    [[nodiscard]] bool isEmpty() const noexcept { return total_tokens == 0; }
};

class TokenUsageTracker {
public:
    void reset() noexcept;
    void addTurn(const TokenUsage& usage) noexcept;

    [[nodiscard]] const TokenUsage& lastTurn() const noexcept { return m_last_turn; }
    [[nodiscard]] const TokenUsage& sessionTotal() const noexcept { return m_session_total; }

    /// The usage a vendor's JSON or a persisted record holds (OpenAI's nested details, the flat
    /// keys toJson writes, xAI's cost_in_usd_ticks as the reported cost).
    [[nodiscard]] static TokenUsage fromJson(const QJsonObject& usage_json) noexcept;
    /// The one persisted form (usage.json, the trace store): flat counts, the costs when known.
    [[nodiscard]] static QJsonObject toJson(const TokenUsage& usage);
    [[nodiscard]] static QString formatTurn(const TokenUsage& usage);
    [[nodiscard]] static QString formatSession(const TokenUsage& usage);

private:
    TokenUsage m_last_turn;
    TokenUsage m_session_total;
};

}  // namespace sak::ai
