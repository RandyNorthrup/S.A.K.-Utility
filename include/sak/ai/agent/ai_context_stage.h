// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_turn_seams.h"
#include "sak/ai/openai_response_types.h"

#include <QString>

#include <cstdint>
#include <functional>

/// @file ai_context_stage.h
/// @brief What the turn engine (AiTurnLoop) tells the context stage and asks of it (phase H7):
/// the one seam through which the context meter, observation packing's ledger and automatic
/// compaction see a turn. Every call returns at once on the GUI thread.
///
///   - turnStarted: a turn began for the user's message (a new task, for the cost model).
///   - requestSent: one ordinary model request went out, as it was dispatched.
///   - responseCompleted: the vendor answered it (its usage: the meter's reading).
///   - beforeNextRound: at the settled boundary after a tool round, or after the vendor refused a
///     request as too long (overflow), the stage may compact before the turn goes on; done comes
///     exactly once (it may come before beforeNextRound returns) with what happened.
///   - stop: Stop was pressed; a compaction running for the turn ends and its done follows with
///     Stopped, now.
///   - observe: every event the session folds (the todo list, for the cost model). It is called
///     inside the session's fold guard: it never emits an event (not even through the session's
///     emit function it was bound with) and never calls back into the session. The stage's own
///     events come only from its own callbacks (a model answer, Stop, a compaction's start).

namespace sak::ai {

/// What the engine hands beforeNextRound.
struct AiContextCheck {
    QString turn_id;
    AiTurnSettings settings;
    /// The vendor refused the last request as longer than the model's window.
    bool overflow{false};
};

enum class AiContextVerdict : std::uint8_t {
    /// Nothing changed: the turn goes on as it was (or, after an overflow, fails as it would have).
    Unchanged,
    /// A summary replaced the older context: the next request is built from the compacted history.
    Compacted,
    /// Stop ended the compaction: the turn ends cancelled.
    Stopped,
};

class IAiContextStage {
public:
    using Done = std::function<void(AiContextVerdict verdict)>;

    IAiContextStage() = default;
    virtual ~IAiContextStage() = default;
    IAiContextStage(const IAiContextStage&) = delete;
    IAiContextStage& operator=(const IAiContextStage&) = delete;
    IAiContextStage(IAiContextStage&&) = delete;
    IAiContextStage& operator=(IAiContextStage&&) = delete;

    virtual void turnStarted(const QString& turn_id) = 0;
    virtual void requestSent(const OpenAIResponseRequest& request) = 0;
    virtual void responseCompleted(const OpenAIResponseResult& result,
                                   const AiTurnSettings& settings) = 0;
    virtual void beforeNextRound(const AiContextCheck& check, Done done) = 0;
    virtual void stop() = 0;
    virtual void observe(const AiAgentEvent& event) = 0;
};

}  // namespace sak::ai
