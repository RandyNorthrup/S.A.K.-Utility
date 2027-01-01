// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_agent_event.h"

#include <type_traits>

namespace sak::ai {

QString aiAgentEventType(const AiAgentEvent& event) {
    return std::visit(
        [](const auto& alternative) { return QString(std::decay_t<decltype(alternative)>::kType); },
        event);
}

bool aiIsKnownTurnTerminal(const QString& terminal) noexcept {
    return terminal == kAiTurnTerminalCompleted || terminal == kAiTurnTerminalFailed ||
           terminal == kAiTurnTerminalCancelled;
}

bool aiIsKnownNoticeLevel(const QString& level) noexcept {
    return level == kAiNoticeLevelInfo || level == kAiNoticeLevelWarning ||
           level == kAiNoticeLevelError;
}

}  // namespace sak::ai
