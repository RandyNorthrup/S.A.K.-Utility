// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire_chat.h
/// @brief The OpenAI Chat Completions wire (OpenRouter, Mistral, DeepSeek, Groq, Z.ai, local
/// servers).
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 3 and 4.6 (the Chat column); port of the Chat codec in
/// prior research (MIT, same owner), reduced to what S.A.K.'s canonical request carries.
///
/// Encode: the instructions as the system message, then the replayed history (assistant text and
/// its tool calls as one assistant message, each output as a tool message), the untrusted context
/// and the turn; tool-call ids in the form the vendor takes (nativeCallId: chat 64 characters,
/// Mistral nine alphanumerics); the local tools as function tools, tool_choice "auto" unless the
/// vendor's quirks omit it, parallel_tool_calls false where it is sent, stream_options
/// include_usage, the output cap in the vendor's parameter, reasoning effort only for a model whose
/// effort levels are known and include it (Groq's reasoning_format with it), and the vendor row's
/// routing object and headers (OpenRouter). Effort "none" on a row with a thinking-off switch
/// (DeepSeek, Z.ai: thinking {type: disabled}) is sent only for a model whose record says its
/// thinking can be switched off, and refused for any other. Z.ai: its own reasoning_content goes
/// back on the assistant message it came with, with thinking {type: enabled, clear_thinking:
/// false} (preserved thinking), and tool_stream true on a streamed tool turn.
/// Never sent: previous_response_id (no chat vendor keeps the conversation), hosted web search, and
/// a file attachment (no captured chat wire takes one).
///
/// Decode keeps the Responses parser's fail-closed rules: a tool call missing its id or name, or
/// whose arguments are not a JSON object, poisons the whole batch; a response whose finish_reason
/// is not "stop" or "tool_calls" (cut off at its limit, filtered, or no finish at all) is refused;
/// a stream error event, a chunk that is not JSON and a chunk after [DONE] refuse the stream.
/// Text deltas are for display; the answer and its calls come only from the finished stream. A
/// model's reasoning_content is kept as its own reasoning item (format "chat"), never shown.

#include "sak/ai/ai_model_wire.h"

namespace sak::ai {

/// The most tool calls one chat response may carry, and the length of one call's arguments.
inline constexpr qsizetype kChatMaxToolCalls = 64;
inline constexpr qsizetype kChatMaxArgumentChars = qsizetype{1024} * 1024;

class ChatWire final : public IModelWire {
public:
    [[nodiscard]] ModelWireFamily family() const noexcept override { return ModelWireFamily::Chat; }
    [[nodiscard]] std::expected<ModelWireHttpRequest, QString> encode(
        const OpenAIResponseRequest& request,
        const ModelVendorPreset& vendor,
        const QString& model,
        const ModelWireOptions& options) const override;
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> decode(
        const QByteArray& body) const override;
    [[nodiscard]] std::unique_ptr<IModelStreamAssembler> streamAssembler() const override;
    [[nodiscard]] std::expected<QStringList, QString> decodeModelsList(
        const QByteArray& body) const override;
    [[nodiscard]] QString decodeApiError(const QByteArray& body) const override;

    /// The error a chat vendor's body carries: {"error": {...}} (OpenAI, OpenRouter, Groq,
    /// DeepSeek, llama.cpp), {"error": "..."} (LM Studio), {"object": "error", "message"}
    /// (Mistral) or {"detail": "..."}; empty when there is none.
    [[nodiscard]] static QString extractApiError(const QByteArray& body);
};

}  // namespace sak::ai
