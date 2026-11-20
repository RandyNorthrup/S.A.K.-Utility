// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_scripted_question_clock.h
/// @brief A clock for the question registry's tests (sak::ai::AiQuestionClock) that only moves
/// when the test advances it: timers fire, in order, when the clock passes their time.

#pragma once

#include "sak/ai/agent/ai_question_registry.h"

#include <QtGlobal>

#include <cstddef>
#include <functional>
#include <map>

namespace sak::test {

class ScriptedQuestionClock {
public:
    [[nodiscard]] sak::ai::AiQuestionClock clock() {
        return sak::ai::AiQuestionClock{
            .now_ms = [this] { return m_now; },
            .start_timer = [this](qint64 delay,
                                  std::function<void()> fire) -> std::function<void()> {
                const int id = ++m_next;
                m_timers.emplace(id, Timer{.due = m_now + delay, .fire = std::move(fire)});
                return [this, id] {
                    m_timers.erase(id);
                };
            }};
    }

    /// Moves the clock on by @p ms, firing every timer it passes (one at a time: a timer may
    /// start or cancel others).
    void advance(qint64 ms) {
        m_now += ms;
        for (auto it = m_timers.begin(); it != m_timers.end();) {
            if (it->second.due > m_now) {
                ++it;
                continue;
            }
            const std::function<void()> fire = std::move(it->second.fire);
            m_timers.erase(it);
            fire();
            it = m_timers.begin();
        }
    }

    [[nodiscard]] std::size_t pending() const { return m_timers.size(); }

private:
    struct Timer {
        qint64 due{0};
        std::function<void()> fire;
    };

    qint64 m_now{1'000'000};
    int m_next{0};
    std::map<int, Timer> m_timers;
};

}  // namespace sak::test
