// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_harness_constants.h"
#include "sak/ai/ai_model_cost.h"

#include <QList>
#include <QString>
#include <QVector>

#include <cstdint>
#include <optional>

/// @file ai_compaction_policy.h
/// @brief When automatic compaction pays for itself (docs/AI_HARNESS_PORT_PLAN.md H7, F1): the
/// reference harness's cost model, ported as it is. Pure: no clock, no I/O, no Qt object.
///
/// A compaction replaces the older part of the context with a summary. It costs the summary
/// requests and, where the vendor charges more to write its prompt cache than to read it, the
/// write premium on the shorter context that follows; it saves the removed tokens on every request
/// after it. The policy carries that debt and saving from one compaction to the next, and
/// compacts when:
///   - the context is past kAiAutoCompactionNearWindow of the window (whatever it costs), or the
///     vendor refused the request as too long (overflow); or
///   - on cost: a task step was just finished (a todo went from open to completed since the last
///     decision), the cooldown of kAiAutoCompactionCooldownRequests requests since the last
///     compaction is over, the context fills at least kAiAutoCompactionMinOccupancy of the window,
///     something would be saved, and the requests to break even fit in the work the open todos
///     still need (measured from the requests each finished todo took).
/// A failed compaction clears the debt and refuses further automatic compactions until the user
/// starts a new task or a tool round runs. An unpriced model is compacted only near the window or
/// on overflow. Token counts describe the last request as it was dispatched (packed placeholders at
/// their packed size), never the originals.
///
/// Money is in pico-dollars as doubles (a price card's rates are pico-dollars per token). The
/// latch (aiAutoCompactionEvaluated) is not read here: the caller decides whether automatic
/// compaction runs at all.

namespace sak::ai {

/// What one decision is about: the context the last request carried and the summary it would
/// take, all in tokens.
struct AiAutoCompactInput {
    qint64 context_tokens{0};
    qint64 window_tokens{0};
    /// The tokens a compaction would remove (everything before the kept tail).
    qint64 removable_tokens{0};
    /// The expected summary size (the last summary's, else the summary cap).
    qint64 summary_tokens{0};
    qint64 summary_input_tokens{0};
    qint64 summary_output_tokens{0};
    qint64 summary_requests{0};
    qint64 cached_tokens{0};
    /// The model's prices; empty for an unpriced model.
    std::optional<ModelPriceCard> price;
};

enum class AiAutoCompactReason : std::uint8_t {
    Cost,
    NearWindow,
    Overflow,
};

struct AiAutoCompactDecision {
    AiAutoCompactReason reason{AiAutoCompactReason::Cost};
    /// Pico-dollars this compaction adds to the debt.
    double new_debt{0.0};
    /// Pico-dollars it saves on each later request.
    double saving{0.0};
    double break_even_requests{0.0};
    /// Cache write rate over read rate; empty when the read rate is zero.
    std::optional<double> write_read_ratio;
};

/// One todo as the policy sees it: its text and its status ("pending", "inProgress",
/// "completed").
struct AiCompactTodo {
    QString text;
    QString status;

    bool operator==(const AiCompactTodo&) const = default;
};

/// The rates a decision charges, in pico-dollars per token.
struct AiCompactRates {
    double prefill{0.0};
    double read{0.0};
    double output{0.0};
};

/// The rates of @p price for a request of @p input_tokens (its long-context tier from that size):
/// prefill is the cache-write rate where there is one, else the input rate; read is the cached
/// input rate where there is one, else the input rate.
[[nodiscard]] AiCompactRates aiCompactRates(const ModelPriceCard& price, qint64 input_tokens);

/// The reference harness's AutoCompact. Debt survives successful compactions and new tasks;
/// failures clear it.
class AiAutoCompactPolicy {
public:
    /// The last summary's size in tokens; empty before the first.
    [[nodiscard]] std::optional<qint64> summaryTokens() const noexcept { return m_summary_tokens; }
    [[nodiscard]] double carriedDebt() const noexcept { return m_debt; }
    [[nodiscard]] bool isRefused() const noexcept { return m_refused; }

    /// Any compaction (the user's own too) produced a summary of @p tokens: the cooldown restarts.
    void noteSummary(qint64 tokens);
    /// One ordinary request was sent (beside the send, not when it is built).
    void noteRequest();
    /// The user started a new task: a refusal ends; with every todo done (or none), the samples of
    /// the finished task are dropped.
    void newUserTask();
    /// A tool round ran: a refusal ends.
    void noteToolWork();
    /// The todo list now reads @p items. A todo matched by text and occurrence that went from open
    /// to completed is a transition; a todo first seen completed never counts.
    void noteTodos(const QList<AiCompactTodo>& items);
    /// Whether to compact now; nullopt when not. One decision consumes the pending transition even
    /// when the answer is no.
    [[nodiscard]] std::optional<AiAutoCompactDecision> decide(const AiAutoCompactInput& input,
                                                              bool is_overflow = false);
    void succeeded(const AiAutoCompactDecision& decision, qint64 summary_tokens);
    void failed();

private:
    struct Costs {
        bool has_rates{false};
        double read{0.0};
        double write{0.0};
        double summary{0.0};
        qint64 saving_tokens{0};
    };

    [[nodiscard]] static Costs costsOf(const AiAutoCompactInput& input);
    /// The requests the open todos still need, from the finished ones' measured pace.
    [[nodiscard]] double horizon() const;
    [[nodiscard]] bool costGateHolds(const AiAutoCompactInput& input,
                                     const Costs& costs,
                                     bool has_transition,
                                     double break_even) const;

    double m_debt{0.0};
    double m_saving{0.0};
    /// Requests since the last summary; a new policy starts past its cooldown.
    qint64 m_requests{kAiAutoCompactionCooldownRequests};
    qint64 m_task_requests{0};
    QVector<double> m_samples;
    QList<AiCompactTodo> m_todos;
    bool m_pending_transition{false};
    bool m_refused{false};
    std::optional<qint64> m_summary_tokens;
};

}  // namespace sak::ai
