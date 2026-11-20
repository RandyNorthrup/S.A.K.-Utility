// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/openai_response_types.h"

#include <QByteArray>
#include <QString>

#include <optional>

/// @file ai_repeat_guard.h
/// @brief The turn engine's one repeat guard (docs/AI_HARNESS_PORT_PLAN.md 0.3): it stops a model
/// that makes the same tool call again and again and keeps getting the same answer.
///
/// Two calls are the same when their canonical key is (aiToolRepeatKey): the tool name, and the
/// arguments as canonical JSON, so key order and insignificant whitespace never tell two calls
/// apart; arguments that are not JSON are compared as written. As in the reference harness the
/// guard looks at CONSECUTIVE results only, within one turn, and keeps a digest of each result,
/// never its text. After kAiRepeatGuardThreshold consecutive identical results of one call, that
/// call again is refused before it reaches the runner, and its refusal is settled through the
/// runner's normal settlement path so it still settles exactly once.
///
/// One difference from the reference, on purpose: the reference refuses only when a tool can
/// prove the world it reads is unchanged (a "witness", such as a file's modification time). No
/// S.A.K. tool reports one, so the result digest alone decides. A call whose answer changes is
/// never refused. The guard starts over with every turn and whenever the user's own words reach
/// the model (steering), as the reference's does.

namespace sak::ai {

/// The canonical key of @p call: [name, canonical arguments] as compact JSON.
[[nodiscard]] QString aiToolRepeatKey(const OpenAIFunctionCall& call);

class AiRepeatGuard {
public:
    /// Forgets everything (a new turn, or the user's words reached the model).
    void reset();
    /// The refusal for @p call, when the same call already returned the same result
    /// kAiRepeatGuardThreshold times in a row; nullopt when it may run.
    [[nodiscard]] std::optional<QString> refusalFor(const OpenAIFunctionCall& call) const;
    /// Records that @p call settled with @p output (the text the model gets).
    void observe(const OpenAIFunctionCall& call, const QString& output);

private:
    QString m_key;
    QByteArray m_result_digest;
    int m_count{0};
};

}  // namespace sak::ai
