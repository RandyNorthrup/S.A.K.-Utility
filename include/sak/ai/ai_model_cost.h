// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_cost.h
/// @brief What a model turn costs, in exact integers, and the per-chat dollar cap.
///
/// Money is never a double here. A price is held as micro-dollars per million tokens (the price
/// pages' "$1.25 / 1M" is 1,250,000), so tokens x price is pico-dollars, an exact integer: the
/// smallest published rate ($0.002 / 1M, Meta Contributor) is 2,000, and a qint64 of pico-dollars
/// reaches nine million dollars. Port of the price card and its reserve/settle split in prior
/// research (MIT, same owner):
///
///  - reserve: before a request is sent, its worst case (all input at the full input rate, the
///    full output cap at the output rate) must fit what is left under the chat's cap, or the
///    request is refused locally (owner decision D8: a cap of $1.00 per chat by default);
///  - settle: after it, the usage the vendor reported is priced; reasoning tokens are billed as
///    output; usage that is missing leaves the cost unknown, never zero.

#include <QString>

#include <expected>
#include <optional>

namespace sak::ai {

/// Pico-dollars (1e-12 USD).
using PicoUsd = qint64;

inline constexpr PicoUsd kPicoUsdPerUsd = 1'000'000'000'000LL;
/// The owner's default per-chat cap (D8): $1.00.
inline constexpr PicoUsd kDefaultChatCapPicoUsd = kPicoUsdPerUsd;

/// One model's prices, each in micro-dollars per million tokens; empty optional = not priced.
struct ModelPriceCard {
    qint64 input{0};
    std::optional<qint64> cached_input;
    std::optional<qint64> cache_write;
    qint64 output{0};
    /// A long-context tier: from this many input tokens the whole request is billed at the
    /// tier's rates (Meta Ember, Gemini Pro). Zero means no tier.
    qint64 long_context_from_tokens{0};
    qint64 long_input{0};
    std::optional<qint64> long_cached_input;
    qint64 long_output{0};
    /// The tier's cache-write rate; empty bills a long-context cache write at the tier's input
    /// rate.
    std::optional<qint64> long_cache_write;
    /// A flat price per request, in pico-dollars (OpenRouter lists one for some models).
    PicoUsd per_request{0};
};

/// What a vendor reported for one turn.
struct ModelUsage {
    qint64 input_tokens{0};         ///< all input, cached and written included
    qint64 cached_input_tokens{0};  ///< read from the vendor's cache
    qint64 cache_write_tokens{0};   ///< written to the vendor's cache
    qint64 output_tokens{0};        ///< reasoning included
};

/// "$1.25" or "1.25" (dollars per million tokens, as price pages and catalogues give them) as
/// micro-dollars per million tokens. Refuses a negative, a malformed number, more than six decimals
/// (rather than rounding a price) and 1000 dollars or more (no published rate comes near it, and
/// the bound keeps the cost arithmetic from overflowing).
[[nodiscard]] std::expected<qint64, QString> parseUsdPerMillion(const QString& text);

/// The worst case of a request before it is sent.
[[nodiscard]] PicoUsd reserveCost(const ModelPriceCard& price,
                                  qint64 input_tokens_estimate,
                                  qint64 output_cap_tokens);

/// The cost of reported usage. Empty when the usage cannot be priced (a cached count larger than
/// the input, a negative count, a count over one billion tokens).
[[nodiscard]] std::optional<PicoUsd> settleCost(const ModelPriceCard& price,
                                                const ModelUsage& usage);

/// "$0.0123" (four decimals, rounded up so a nonzero cost never shows as $0.0000).
[[nodiscard]] QString formatUsd(PicoUsd amount);

/// A rate in micro-dollars per million tokens as dollars per million, exactly, with at least two
/// decimals and no trailing zeros past them ("2.50", "0.005"); parseUsdPerMillion reads it back.
[[nodiscard]] QString formatUsdPerMillion(qint64 micro_per_million);

/// The per-chat cap: what was settled, what is uncertain (sent with no usage report), and
/// whether the next request fits.
class ChatSpendCap {
public:
    explicit ChatSpendCap(PicoUsd cap = kDefaultChatCapPicoUsd) : m_cap(cap) {}

    void setCap(PicoUsd cap) { m_cap = cap; }
    [[nodiscard]] PicoUsd cap() const noexcept { return m_cap; }
    [[nodiscard]] PicoUsd settled() const noexcept { return m_settled; }
    [[nodiscard]] PicoUsd uncertain() const noexcept { return m_uncertain; }

    /// What requests under way have reserved and not yet settled.
    [[nodiscard]] PicoUsd pending() const noexcept { return m_pending; }

    /// Empty when @p worst_case fits; otherwise the sentence the technician reads. Requests under
    /// way count with their reservations.
    [[nodiscard]] QString refusalFor(PicoUsd worst_case) const;
    /// Record a finished request: its settled cost, or (no usage) its whole reservation.
    void record(std::optional<PicoUsd> settled, PicoUsd reservation);
    /// Reserve @p worst_case for a request about to be sent: empty when it fits and is reserved,
    /// else the refusal and nothing reserved.
    [[nodiscard]] QString reserve(PicoUsd worst_case);
    /// The request reserved with @p reservation finished: record() it and release the reservation.
    void settle(std::optional<PicoUsd> settled, PicoUsd reservation);
    /// A reopened chat's spend so far.
    void restore(PicoUsd settled, PicoUsd uncertain);

private:
    PicoUsd m_cap;
    PicoUsd m_settled{0};
    PicoUsd m_uncertain{0};
    PicoUsd m_pending{0};
};

}  // namespace sak::ai
