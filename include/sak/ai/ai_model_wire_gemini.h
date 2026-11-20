// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire_gemini.h
/// @brief Google's Gemini generateContent wire (AI Studio's Gemini API), as a pure codec.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 3 and 4.6 (the Gemini column); port of the Gemini codec
/// in prior research (f3941b85, MIT, same owner), with S.A.K.'s 2026-09
/// Gemini backend (archive/ai-providers-2026-09 src/ai/ai_gemini_api_backend.cpp) as its starting
/// point. S.A.K. speaks generateContent, which Google now calls legacy but fully supported, not
/// the Interactions API it recommends (plan 9 item 1; the move is a follow-up in 9a).
///
/// The path is the vendor row's wire_path, the model, and :streamGenerateContent?alt=sse (or
/// :generateContent for one body): Vertex (P5) will give its own wire_path, so a row without one
/// is refused. A model name that is not [A-Za-z0-9._-] is refused before it can change the path.
///
/// Encode: the instructions as systemInstruction; the replayed history as user and model contents
/// (one content per run of a role, as the captures show); a call as functionCall with its id and
/// its thought signature, or the documented skip_thought_signature_validator for a call S.A.K.
/// holds no signature for (another vendor's, kept across a switch); a result as functionResponse
/// naming its call's function, the output's JSON object or {"result": text}; images and PDFs as
/// inlineData; the local tools as functionDeclarations whose parameters are cut to Gemini's
/// OpenAPI subset (as prior research cuts it: additionalProperties and strict are dropped) with
/// functionCallingConfig AUTO; maxOutputTokens when the request names a cap; thinkingConfig's
/// thinkingLevel only for a model whose effort levels are known and include the request's.
/// Gemini cannot be told to call one tool at a time: AiToolTurn runs a batch in order, one call
/// at a time (plan 4.2).
///
/// Decode: candidates' text (thought summaries are not shown), function calls with Gemini's id or,
/// where it gives none, a deterministic call_<responseId>_<n>, usageMetadata (thinking is
/// billed as output, cachedContentTokenCount is the cached input). Fail-closed: a call with no
/// name or whose args are not an object poisons the batch; only finishReason STOP completes (no
/// finish, MAX_TOKENS, a safety stop, a malformed call are refused); a blocked prompt, an error
/// object, more than one candidate and an event that is not JSON refuse the stream.

#include "sak/ai/ai_model_wire.h"

namespace sak::ai {

/// The most function calls one Gemini answer may carry, and the length of one call's arguments.
inline constexpr qsizetype kGeminiMaxToolCalls = 64;
inline constexpr qsizetype kGeminiMaxArgumentChars = qsizetype{1024} * 1024;
/// The value Gemini documents for a replayed call that carries no thought signature of its own.
inline constexpr const char* kGeminiSkipThoughtSignature = "skip_thought_signature_validator";

class GeminiWire final : public IModelWire {
public:
    [[nodiscard]] ModelWireFamily family() const noexcept override {
        return ModelWireFamily::Gemini;
    }
    [[nodiscard]] std::expected<ModelWireHttpRequest, QString> encode(
        const OpenAIResponseRequest& request,
        const ModelVendorPreset& vendor,
        const QString& model,
        const ModelWireOptions& options) const override;
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> decode(
        const QByteArray& body) const override;
    [[nodiscard]] std::unique_ptr<IModelStreamAssembler> streamAssembler() const override;
    /// {"models": [{"name": "models/<id>", "supportedGenerationMethods": [...]}]}: the ids of the
    /// models that serve generateContent, without "models/". A list with another page is refused.
    [[nodiscard]] std::expected<QStringList, QString> decodeModelsList(
        const QByteArray& body) const override;
    /// {"error": {"code", "message", "status"}}.
    [[nodiscard]] QString decodeApiError(const QByteArray& body) const override;

    /// A tool's JSON schema cut to the OpenAPI subset generateContent's parameters take.
    [[nodiscard]] static QJsonObject parametersSubset(const QJsonObject& schema);
};

}  // namespace sak::ai
