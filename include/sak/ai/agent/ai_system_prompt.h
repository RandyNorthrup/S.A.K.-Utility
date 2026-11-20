// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_prompt_assembler.h"

#include <QLatin1StringView>
#include <QString>

/// @file ai_system_prompt.h
/// @brief The turn engine's system prompt: S.A.K.'s own policy text (AiPromptAssembler, which
/// opens with the assistant's identity) followed by the harness's working rules, rewritten for
/// S.A.K. (D-C18: the assistant presents as S.A.K.'s AI Assistant; no ported text gives it the
/// reference harness's identity, editor or workspace). Trusted text and untrusted reference text
/// stay separate values, as the assembler keeps them.

namespace sak::ai {

/// The words a steered message carries in front of it, so the model reads it as the user's
/// addition while it worked (the reference harness's own framing).
inline constexpr QLatin1StringView kAiSteeredMessagePrefix{
    "[The user added while you were working]"};

struct AiSystemPromptInput {
    AiAccessMode mode{AiAccessMode::Invalid};
    /// Today's date, YYYY-MM-DD, in the PC's clock.
    QString today;
    QString workflow_catalog;
    QString skill_catalog;
    QString context_notes;
    QString session_memory;
};

struct AiSystemPrompt {
    QString instructions;
    QString untrusted_context;
    QString error_message;

    [[nodiscard]] bool ok() const noexcept { return error_message.isEmpty(); }
};

/// The full system prompt for @p input; an error (and no text) for an invalid mode.
[[nodiscard]] AiSystemPrompt aiAssembleSystemPrompt(const AiSystemPromptInput& input);

/// The identity line every assembled prompt opens with.
[[nodiscard]] QString aiAssistantIdentityLine();

}  // namespace sak::ai
