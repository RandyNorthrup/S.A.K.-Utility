// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_chat_spend.h
/// @brief The per-chat dollar cap (owner decision D8) and its setting.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.5. A chat has a cap, $1.00 unless the technician sets
/// another (data/config/ai_chat_spend.json; "no cap" is a setting too). While a cap is set:
///  - every metered request names an output cap, kChatCapOutputTokens (16,000, Anthropic's own
///    default), unless it names one itself: the model's own limit as the worst case would refuse
///    the default model at the default cap before any input (GPT-5.6 sol: 128,000 output tokens at
///    $20 per million is $2.56), so the L4c ruling of 2026-11-19 bounds the answer instead;
///  - before it is sent its worst case is reserved: the input bound (chatInputTokensBound: once
///    the conversation has a reported count, that count plus the bytes added since at
///    kChatInputBytesPerToken; before it, or after a turn whose usage did not come back, the
///    request body's bytes, a token being at least a byte, plus the last turn's reported tokens
///    where the vendor keeps the conversation) at the full input rate, plus the output cap at the
///    output rate;
///  - a request that does not fit is refused locally with the sentence the technician reads, and
///    an unpriced model is refused outright;
///  - a finished request settles on its cost; one with no usage keeps its reservation as
///    "uncertain" spend.
/// A local server ("no charge") and the ChatGPT plan ("plan usage") are not counted. With no cap
/// set nothing is reserved and the request bytes are what they were. The panel's chat client and
/// every subagent client of the chat share one ChatSpendLedger.

#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_model_price.h"

#include <QMutex>
#include <QString>

#include <cstdint>
#include <expected>
#include <optional>

namespace sak::ai {

/// The output cap every metered request names while a dollar cap is set.
inline constexpr int kChatCapOutputTokens = 16'000;

/// Bytes of request body per input token the cap estimates with once the conversation has a
/// reported count (cap note 1, coordinator ruling 2026-11-23). Measured over S.A.K.'s own live
/// captures of the six vendors (rounds of 2026-11-19 and 2026-11-23, tests/fixtures/ai_vendors and
/// docs/AI_LIVE_RUN_2026-11-23.md), body bytes as sent per input token the vendor reported (cache
/// included):
///   whole bodies       Anthropic 2.62 (S.A.K.'s 13 local tools, its tool-use framing) - 7.96;
///                      Meta 3.84 - 7.20; Gemini 4.07 - 10.0; Z.ai 4.31 - 7.50;
///                      OpenAI 5.62 - 6.40; OpenRouter 5.89 - 8.29
///   bytes added since  Anthropic 3.25 (a tool call and its result replayed, +283 bytes for
///   the last request   +87 tokens); OpenRouter 6.81; Gemini 7.30 - 7.70; Meta 7.96; Z.ai 10.0
///                      (OpenAI's chained continuation, +39 bytes for +98 tokens, reads its
///                      previous output, which the chained estimate adds whole)
/// 2 is 24% and 38% below the worst of the two (2.62 and 3.25), so the estimate stays above what
/// was measured, and kChatInputFramingTokens more on every request covers a message whose framing
/// outweighs its bytes. The byte bound (a token is at least a byte) stays the ceiling:
/// chatInputTokensBound takes the smaller.
inline constexpr qint64 kChatInputBytesPerToken = 2;
/// Tokens added to an estimate for the request's own framing (a role, a tool result's wrapper).
inline constexpr qint64 kChatInputFramingTokens = 256;

/// A conversation's last request whose usage came back with an input count.
struct ChatInputPoint {
    QString vendor_id;
    QString model;
    qint64 body_bytes{0};
    qint64 input_tokens{0};
    qint64 output_tokens{0};
    /// ChatSpendLedger::chatGeneration() when it was sent: a new or reopened chat starts over.
    std::uint64_t chat{0};
};

/// The request whose input is bounded.
struct ChatInputRequest {
    QString vendor_id;
    QString model;
    qint64 body_bytes{0};
    /// The vendor reads the conversation itself (previous_response_id).
    bool chained{false};
    /// The ledger's last reported tokens (contextTokens), today's bound for a chained request.
    qint64 chained_context_tokens{0};
    std::uint64_t chat{0};
};

/// The input tokens @p request may be billed for, at most (plan 4.5, cap note 1). The byte bound
/// (the body's bytes, plus the chain's context when chained) where @p last is empty, reported no
/// input, is another chat's, vendor's or model's, or (not chained) was a longer request than
/// this one; else the smaller of the byte bound and @p last's input tokens plus the bytes added
/// since at kChatInputBytesPerToken and kChatInputFramingTokens (chained: its input and output
/// tokens plus this body at that rate).
[[nodiscard]] qint64 chatInputTokensBound(const std::optional<ChatInputPoint>& last,
                                          const ChatInputRequest& request);

/// One conversation's last reported request, shared by the clients that send its turns (the
/// chat's ModelClient; a subagent's MultiVendorModelClient and the ModelClient of each of its
/// requests). Every member locks.
class ChatInputBaseline {
public:
    [[nodiscard]] std::optional<ChatInputPoint> last() const;
    void record(const ChatInputPoint& point);
    void forget();

private:
    mutable QMutex m_mutex;
    std::optional<ChatInputPoint> m_last;
};

struct ChatSpendSettings {
    /// The per-chat cap; empty means no cap.
    std::optional<PicoUsd> cap{kDefaultChatCapPicoUsd};
};

/// data/config/ai_chat_spend.json.
[[nodiscard]] QString chatSpendSettingsPath();
/// The setting at @p path: the $1.00 default when there is no file. Refuses (never guesses) a file
/// that is not the setting.
[[nodiscard]] std::expected<ChatSpendSettings, QString> loadChatSpendSettings(const QString& path);
/// Writes the setting through sak::no_follow.
[[nodiscard]] std::expected<void, QString> saveChatSpendSettings(const QString& path,
                                                                 const ChatSpendSettings& settings);

/// What a chat spent by its usage.json (ConversationStore::writeUsage, in the chat's session
/// folder): session_total's cost_pico_usd, the turns whose cost is known. No file is a chat that
/// has spent nothing (0). Refuses (never guesses) a file that is not a usage record, and a cost
/// that is not a whole number of pico-dollars at or above zero.
[[nodiscard]] std::expected<PicoUsd, QString> chatSpendFromUsage(const QString& usage_path);

class ChatSpendLedger;
/// A reopened chat: @p ledger starts at what @p usage_path says the chat spent (startChat), so its
/// cap counts what was already spent. A refused file leaves the ledger as it was, and the caller
/// shows the reason.
[[nodiscard]] std::expected<void, QString> resumeChatSpend(ChatSpendLedger& ledger,
                                                           const QString& usage_path);

/// One chat's spend against its cap. Shared by the chat's clients on worker threads: every member
/// locks.
class ChatSpendLedger {
public:
    explicit ChatSpendLedger(std::optional<PicoUsd> cap = kDefaultChatCapPicoUsd);

    /// What one request reserved; counted is false for a request the cap does not count.
    struct Reservation {
        PicoUsd amount{0};
        bool counted{false};
    };

    [[nodiscard]] std::optional<PicoUsd> cap() const;
    void setCap(std::optional<PicoUsd> cap);
    /// True when the cap counts a request priced @p quote (a cap is set, billed per token).
    [[nodiscard]] bool counts(const ModelPriceQuote& quote) const;
    /// Reserves the worst case of a request to @p model priced @p quote, or refuses it: the cap's
    /// sentence when it does not fit, or the unpriced model's.
    [[nodiscard]] std::expected<Reservation, QString> reserve(const ModelPriceQuote& quote,
                                                              const QString& model,
                                                              qint64 input_tokens_bound,
                                                              qint64 output_cap_tokens);
    /// The request finished: its cost, or empty (no usage: the reservation stays as uncertain).
    void settle(const Reservation& reservation, std::optional<PicoUsd> cost);
    /// The last turn's reported tokens (input and output), which a vendor that keeps the
    /// conversation is sent again as context.
    void noteContextTokens(qint64 tokens);
    [[nodiscard]] qint64 contextTokens() const;
    /// A new chat starts at nothing; a reopened one at what it spent. Either is a new chat for
    /// the input estimate (chatGeneration).
    void startChat(PicoUsd settled = 0);
    /// Counts startChat calls: a conversation's reported count is used only within one chat.
    [[nodiscard]] std::uint64_t chatGeneration() const;

    [[nodiscard]] PicoUsd settled() const;
    [[nodiscard]] PicoUsd uncertain() const;
    [[nodiscard]] PicoUsd pending() const;

private:
    mutable QMutex m_mutex;
    std::optional<PicoUsd> m_cap;
    ChatSpendCap m_spend;
    qint64 m_context_tokens{0};
    std::uint64_t m_chat{0};
};

}  // namespace sak::ai
