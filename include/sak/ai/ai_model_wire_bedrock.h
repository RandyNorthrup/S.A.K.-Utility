// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire_bedrock.h
/// @brief The AWS Bedrock Converse wire (Converse / ConverseStream), as a pure codec.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 3, 4.6 (the Bedrock column) and P5. No prior-research
/// source and no capture exist; the shapes are AWS's documented ones (Bedrock API reference:
/// Converse, ConverseStream, Message, ContentBlock, ToolSpecification, ToolConfiguration,
/// TokenUsage, ConverseStreamOutput), and the bedrock row stays fixture:false, so the route is
/// not offered until S.A.K. records a capture (rule 13).
///
/// Encode: POST /model/<model id>/converse (or /converse-stream when streamed), the model id
/// percent-encoded as one path segment (an inference profile ARN carries ':' and '/'); system as
/// [{text}]; the replayed history as alternating user and assistant messages (text and toolUse
/// blocks for the assistant, toolResult blocks in the user's turn); tool-call ids in Bedrock's
/// charset ([A-Za-z0-9_-], up to 64; nativeCallId's Chat form); images (PNG, JPEG, GIF, WebP) and
/// PDF documents as bytes; inferenceConfig.maxTokens only when the request names a cap; the local
/// tools as toolSpec entries with toolChoice auto. Never sent: previous_response_id, hosted web
/// search, reasoning (no thinking is asked for, so the history's reasoning items stay behind).
///
/// Decode keeps every wire's fail-closed rules: a toolUse missing its id or name, or whose input
/// is not a JSON object, poisons the whole batch; a stopReason that is not a completed one
/// (end_turn, tool_use, stop_sequence) is refused (max_tokens cut off, guardrail_intervened,
/// content_filtered, model_context_window_exceeded, none at all). A stream (AWS event stream,
/// ai_aws_event_stream.h) is refused on an exception or error message, a payload that is not
/// JSON, a toolUse delta for a block that never started, a delta for a stopped block, and any
/// event after messageStop but the one metadata event that carries usage. Text deltas arrive with
/// no start event, so a text delta starts its block. Usage counts cache reads and writes as input
/// (cacheReadInputTokens, cacheWriteInputTokens).

#include "sak/ai/ai_model_wire.h"

namespace sak::ai {

/// The most content blocks one answer may carry, and the length of one tool call's input (the
/// bounds every native wire keeps).
inline constexpr qsizetype kBedrockMaxBlocks = 1024;
inline constexpr qsizetype kBedrockMaxArgumentChars = qsizetype{1024} * 1024;
/// The signing service of the Bedrock runtime (bedrock-runtime.<region>.amazonaws.com).
inline constexpr const char* kBedrockSigningService = "bedrock";

class BedrockConverseWire final : public IModelWire {
public:
    [[nodiscard]] ModelWireFamily family() const noexcept override {
        return ModelWireFamily::BedrockConverse;
    }
    [[nodiscard]] std::expected<ModelWireHttpRequest, QString> encode(
        const OpenAIResponseRequest& request,
        const ModelVendorPreset& vendor,
        const QString& model,
        const ModelWireOptions& options) const override;
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> decode(
        const QByteArray& body) const override;
    [[nodiscard]] std::unique_ptr<IModelStreamAssembler> streamAssembler() const override;
    /// Bedrock's model list is on its control plane (ListFoundationModels at
    /// bedrock.<region>.amazonaws.com), not the runtime origin the credential is bound to: the
    /// row names no models path, so S.A.K. asks for none.
    [[nodiscard]] std::expected<QStringList, QString> decodeModelsList(
        const QByteArray& body) const override;
    /// {"message": "..."} (Bedrock's REST-JSON error body) or the common error envelope.
    [[nodiscard]] QString decodeApiError(const QByteArray& body) const override;

    /// The path of @p model's Converse (or ConverseStream) call.
    [[nodiscard]] static QString conversePath(const QString& model, bool stream);
};

}  // namespace sak::ai
