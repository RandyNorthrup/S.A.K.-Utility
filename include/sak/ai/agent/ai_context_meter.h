// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/openai_response_types.h"

#include <QByteArray>
#include <QLatin1StringView>
#include <QString>

#include <optional>

/// @file ai_context_meter.h
/// @brief The context meter (D16, docs/AI_HARNESS_PORT_PLAN.md H7): the contextUsage event and
/// the lower token estimate a request is measured by, as the reference harness has them. Pure.
///
/// After each response the meter reads what the vendor counted (its input tokens plus its output
/// tokens: what the next request starts from); after a compaction, before any vendor has counted
/// the shorter context, it reads the request estimate (UTF-8 bytes / kAiContextBytesPerToken of
/// what the request dispatches, packed placeholders at their packed size). The level is low below
/// kAiContextPressureMedium of the window, medium below kAiContextPressureHigh, high from there.
/// A model whose window is unknown gets no event: a meter with no scale says nothing true.
/// The chat UI's ring changes color by level and compacts when clicked; the main status bar
/// carries its text (D-C11).

namespace sak::ai {

inline constexpr QLatin1StringView kAiContextPressureLow{"low"};
inline constexpr QLatin1StringView kAiContextPressureMediumLevel{"medium"};
inline constexpr QLatin1StringView kAiContextPressureHighLevel{"high"};

/// The level of @p used_tokens in a window of @p window_tokens (> 0).
[[nodiscard]] QLatin1StringView aiContextPressure(qint64 used_tokens, qint64 window_tokens);

/// The contextUsage event for @p used_tokens; nullopt when @p window_tokens is unknown or not
/// positive, or @p used_tokens is negative.
[[nodiscard]] std::optional<AiContextUsageEvent> aiContextUsage(
    qint64 used_tokens, std::optional<qint64> window_tokens);

/// The tokens a response says the context now holds: its input plus its output.
[[nodiscard]] qint64 aiContextTokensAfter(const TokenUsage& usage);

/// The lower token estimate of @p utf8 dispatched bytes, rounded up.
[[nodiscard]] qint64 aiEstimateDispatchedTokens(const QByteArray& utf8);

/// The lower token estimate of what @p request dispatches: its instructions, the untrusted
/// context, every history item, the function outputs, its input, and the local tool definitions
/// when it carries them.
[[nodiscard]] qint64 aiEstimateRequestTokens(const OpenAIResponseRequest& request);

}  // namespace sak::ai
