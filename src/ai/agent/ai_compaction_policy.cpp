// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_compaction_policy.h"

#include <QLatin1StringView>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kTodoPending{"pending"};
constexpr QLatin1StringView kTodoInProgress{"inProgress"};
constexpr QLatin1StringView kTodoCompleted{"completed"};

/// A todo still to do (the reference harness's open statuses).
bool isOpenTodo(const QString& status) {
    return status == kTodoPending || status == kTodoInProgress;
}

bool countsAreValid(const AiAutoCompactInput& input) {
    const std::array counts{
        input.context_tokens,
        input.window_tokens,
        input.removable_tokens,
        input.summary_tokens,
        input.summary_input_tokens,
        input.summary_output_tokens,
        input.summary_requests,
        input.cached_tokens,
    };
    const bool none_negative = std::ranges::all_of(counts, [](qint64 count) { return count >= 0; });
    return none_negative && input.window_tokens > 0 && input.removable_tokens > 0;
}

bool ratesAreValid(const AiCompactRates& rates) {
    const std::array values{rates.prefill, rates.read, rates.output};
    return std::ranges::all_of(values,
                               [](double rate) { return std::isfinite(rate) && rate >= 0.0; });
}

double asDouble(qint64 value) {
    return static_cast<double>(value);
}

}  // namespace

AiCompactRates aiCompactRates(const ModelPriceCard& price, qint64 input_tokens) {
    const bool long_context = price.long_context_from_tokens > 0 &&
                              input_tokens >= price.long_context_from_tokens;
    if (long_context) {
        return AiCompactRates{
            .prefill = asDouble(price.long_cache_write.value_or(price.long_input)),
            .read = asDouble(price.long_cached_input.value_or(price.long_input)),
            .output = asDouble(price.long_output),
        };
    }
    return AiCompactRates{
        .prefill = asDouble(price.cache_write.value_or(price.input)),
        .read = asDouble(price.cached_input.value_or(price.input)),
        .output = asDouble(price.output),
    };
}

void AiAutoCompactPolicy::noteSummary(qint64 tokens) {
    m_summary_tokens = tokens;
    m_requests = 0;
}

void AiAutoCompactPolicy::noteRequest() {
    ++m_requests;
    ++m_task_requests;
    m_debt = std::max(0.0, m_debt - m_saving);
}

void AiAutoCompactPolicy::newUserTask() {
    m_refused = false;
    const bool every_todo_done = std::ranges::all_of(m_todos, [](const AiCompactTodo& todo) {
        return todo.status == kTodoCompleted;
    });
    if (m_todos.isEmpty() || !every_todo_done) {
        return;
    }
    m_samples.clear();
    m_task_requests = 0;
}

void AiAutoCompactPolicy::noteToolWork() {
    m_refused = false;
}

void AiAutoCompactPolicy::noteTodos(const QList<AiCompactTodo>& items) {
    QList<AiCompactTodo> available = m_todos;
    qint64 completed = 0;
    for (const AiCompactTodo& item : items) {
        const auto found = std::ranges::find_if(available, [&item](const AiCompactTodo& previous) {
            return previous.text == item.text;
        });
        if (found == available.end()) {
            continue;
        }
        const bool was_open = isOpenTodo(found->status);
        available.erase(found);
        if (was_open && item.status == kTodoCompleted) {
            ++completed;
        }
    }
    if (completed > 0) {
        m_pending_transition = true;
        m_samples.append(asDouble(m_task_requests) / asDouble(completed));
        m_task_requests = 0;
    }
    m_todos = items;
}

AiAutoCompactPolicy::Costs AiAutoCompactPolicy::costsOf(const AiAutoCompactInput& input) {
    Costs costs;
    costs.saving_tokens = std::max<qint64>(0, input.removable_tokens - input.summary_tokens);
    // The write premium applies to the context AFTER the summary replaced what it stands for.
    const qint64 written = std::max<qint64>(0, input.context_tokens - costs.saving_tokens);
    if (!input.price.has_value()) {
        return costs;
    }
    const AiCompactRates price = aiCompactRates(*input.price, written);
    const AiCompactRates summary = aiCompactRates(*input.price, input.summary_input_tokens);
    const double flat = asDouble(input.price->per_request);
    costs.has_rates = ratesAreValid(price) && ratesAreValid(summary) && flat >= 0.0;
    if (!costs.has_rates) {
        return costs;
    }
    costs.read = price.read;
    costs.write = price.prefill;
    const qint64 cached = std::min(input.cached_tokens, input.summary_input_tokens);
    costs.summary = ((asDouble(input.summary_input_tokens - cached) * summary.prefill) +
                     (asDouble(cached) * summary.read) +
                     (asDouble(input.summary_output_tokens) * summary.output) + flat) *
                    asDouble(input.summary_requests);
    return costs;
}

double AiAutoCompactPolicy::horizon() const {
    if (m_samples.isEmpty()) {
        return 0.0;
    }
    double total = 0.0;
    for (const double sample : m_samples) {
        total += sample;
    }
    const auto remaining = std::ranges::count_if(m_todos, [](const AiCompactTodo& todo) {
        return isOpenTodo(todo.status);
    });
    return total / asDouble(m_samples.size()) * asDouble(remaining);
}

bool AiAutoCompactPolicy::costGateHolds(const AiAutoCompactInput& input,
                                        const Costs& costs,
                                        bool has_transition,
                                        double break_even) const {
    const bool occupied = asDouble(input.context_tokens) >=
                          asDouble(input.window_tokens) * kAiAutoCompactionMinOccupancy;
    return has_transition && costs.has_rates && m_requests >= kAiAutoCompactionCooldownRequests &&
           occupied && costs.saving_tokens > 0 && break_even <= horizon();
}

std::optional<AiAutoCompactDecision> AiAutoCompactPolicy::decide(const AiAutoCompactInput& input,
                                                                 bool is_overflow) {
    const bool has_transition = m_pending_transition;
    m_pending_transition = false;
    if (m_refused || !countsAreValid(input)) {
        return std::nullopt;
    }
    const bool is_near = asDouble(input.context_tokens) >=
                         asDouble(input.window_tokens) * kAiAutoCompactionNearWindow;
    const Costs costs = costsOf(input);
    const qint64 written = std::max<qint64>(0, input.context_tokens - costs.saving_tokens);
    const double new_debt = (asDouble(written) * std::max(0.0, costs.write - costs.read)) +
                            costs.summary;
    const double saving = asDouble(costs.saving_tokens) * costs.read;
    const double break_even = saving + m_saving > 0.0 ? (m_debt + new_debt) / (saving + m_saving)
                                                      : std::numeric_limits<double>::infinity();
    if (!is_overflow && !is_near && !costGateHolds(input, costs, has_transition, break_even)) {
        return std::nullopt;
    }
    AiAutoCompactDecision decision{
        .reason = AiAutoCompactReason::Cost,
        .new_debt = new_debt,
        .saving = saving,
        .break_even_requests = break_even,
        .write_read_ratio = std::nullopt,
    };
    if (is_overflow) {
        decision.reason = AiAutoCompactReason::Overflow;
    } else if (is_near) {
        decision.reason = AiAutoCompactReason::NearWindow;
    }
    if (costs.read > 0.0) {
        decision.write_read_ratio = costs.write / costs.read;
    }
    return decision;
}

void AiAutoCompactPolicy::succeeded(const AiAutoCompactDecision& decision, qint64 summary_tokens) {
    m_debt += decision.new_debt;
    m_saving += decision.saving;
    m_summary_tokens = summary_tokens;
    m_requests = 0;
}

void AiAutoCompactPolicy::failed() {
    m_debt = 0.0;
    m_saving = 0.0;
    m_refused = true;
}

}  // namespace sak::ai
