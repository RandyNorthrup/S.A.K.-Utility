// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire_anthropic.h
/// @brief The Anthropic Messages wire (POST /v1/messages), as a pure codec.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 3 and 4.6 (the Anthropic column); port of the
/// Anthropic codec in prior research (f3941b85, MIT, same owner), reduced to what
/// S.A.K.'s canonical request carries, with S.A.K.'s 2026-09 Anthropic backend
/// (archive/ai-providers-2026-09 src/ai/ai_anthropic_api_backend.cpp) as its starting point.
///
/// Encode: anthropic-version as the vendor row pins it (the version the recorded captures used);
/// max_tokens, which Anthropic requires (the request's cap, else kAnthropicDefaultMaxTokens, lower
/// where the model's own limit is known to be lower); the instructions as a system block that
/// carries a prompt-cache breakpoint, and a second breakpoint on the last block of the last message
/// (prior research: ephemeral, Anthropic's five-minute lifetime); the replayed history
/// as alternating user and assistant messages (assistant text and tool_use blocks, tool_result
/// blocks in the user's turn); tool-call ids rewritten to Anthropic's charset (nativeCallId); the
/// local tools with tool_choice auto and disable_parallel_tool_use (plan 4.2: S.A.K. runs one call
/// at a time); adaptive thinking with output_config.effort only for a model whose effort levels
/// are known and include the request's (the captured form); signed thinking replayed exactly as it
/// came, first in its turn, only while the request thinks (TurnHistoryStore sends it only to the
/// model that wrote it). Never sent: previous_response_id, hosted web search, an image that is not
/// JPEG, PNG, GIF or WebP data, a document that is not a PDF.
///
/// Decode keeps the Responses parser's fail-closed rules: a tool call missing its id or name, or
/// whose input is not a JSON object, poisons the whole batch; a stop_reason that is not a
/// completed one (end_turn, tool_use, stop_sequence) is refused (cut off at max_tokens, a refusal,
/// a paused turn, none at all); an error event, an event that is not JSON, a delta for a block
/// that never started and anything after message_stop refuse the stream. Event types Anthropic
/// adds later, and ping, are passed over. Usage counts cache reads and writes (TokenUsage
/// cache_write_tokens) as part of the input.

#include "sak/ai/ai_model_wire.h"

namespace sak::ai {

/// The most content blocks one Messages answer may carry, and the length of one tool call's
/// input (both bounds as in prior research, MIT, same owner).
inline constexpr qsizetype kAnthropicMaxBlocks = 1024;
inline constexpr qsizetype kAnthropicMaxArgumentChars = qsizetype{1024} * 1024;
/// max_tokens when the request names no cap: the value S.A.K.'s 2026-09 Anthropic backend sent.
inline constexpr int kAnthropicDefaultMaxTokens = 16'000;

class AnthropicWire final : public IModelWire {
public:
    [[nodiscard]] ModelWireFamily family() const noexcept override {
        return ModelWireFamily::Anthropic;
    }
    [[nodiscard]] std::expected<ModelWireHttpRequest, QString> encode(
        const OpenAIResponseRequest& request,
        const ModelVendorPreset& vendor,
        const QString& model,
        const ModelWireOptions& options) const override;
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> decode(
        const QByteArray& body) const override;
    [[nodiscard]] std::unique_ptr<IModelStreamAssembler> streamAssembler() const override;
    /// GET /v1/models with the anthropic-version header every Anthropic request carries.
    [[nodiscard]] ModelWireHttpRequest encodeModelsList(
        const ModelVendorPreset& vendor) const override;
    /// {"data": [{"id": ...}]}; a list that says it has more pages is refused, never cut short.
    [[nodiscard]] std::expected<QStringList, QString> decodeModelsList(
        const QByteArray& body) const override;
    /// {"type": "error", "error": {"type", "message"}} as "type: message".
    [[nodiscard]] QString decodeApiError(const QByteArray& body) const override;
};

}  // namespace sak::ai
