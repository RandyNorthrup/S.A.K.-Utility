// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire_ollama.h
/// @brief Ollama's native chat wire (POST /api/chat), as a pure codec.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 3 and 4.6; port of the Ollama codec in prior research
/// (f3941b85, MIT, same owner). Native, not /v1
/// (that is the ollama-openai row), because only the native API takes options.num_ctx per
/// request: without it Ollama runs at a default sized by the GPU's memory (4k under 24 GiB) and
/// cuts a longer prompt silently (prior research, MIT, same owner), which S.A.K.'s rule forbids.
///
/// Encode: the instructions as the system message; the replayed history (assistant text, its
/// calls as tool_calls with arguments as objects, and its thinking, back only to the model that
/// thought it); a tool result as a tool message naming its function (tool_name, as the capture
/// sends it); images as base64 in the user message's images; the local tools in the chat form,
/// with no tool_choice (the API has none); options.num_ctx from the model's context window
/// (refused when that is not known, as prior research refuses it) and num_predict when
/// the request names a cap. Never sent: previous_response_id, hosted web search, a document.
///
/// The answer streams as newline-delimited JSON (ModelStreamFormat::JsonLines). Decode is
/// fail-closed: an error line, a line that is not JSON, anything after the line with done true,
/// and a stream that ends without one are refused; done_reason other than stop (length, or any
/// other) is refused; a call with no name, or arguments that are not an object, poisons the batch,
/// as does the same call sent twice. A call Ollama gives no id gets a deterministic one from the
/// answer's own timestamp. Usage: prompt_eval_count, its cached part, eval_count.

#include "sak/ai/ai_model_wire.h"

namespace sak::ai {

/// The most tool calls one Ollama answer may carry, and the length of one call's arguments.
inline constexpr qsizetype kOllamaMaxToolCalls = 64;
inline constexpr qsizetype kOllamaMaxArgumentChars = qsizetype{1024} * 1024;

class OllamaWire final : public IModelWire {
public:
    [[nodiscard]] ModelWireFamily family() const noexcept override {
        return ModelWireFamily::Ollama;
    }
    [[nodiscard]] std::expected<ModelWireHttpRequest, QString> encode(
        const OpenAIResponseRequest& request,
        const ModelVendorPreset& vendor,
        const QString& model,
        const ModelWireOptions& options) const override;
    /// One whole answer ({"done": true, ...}), or the lines of a stream joined by line ends.
    [[nodiscard]] std::expected<OpenAIResponseResult, QString> decode(
        const QByteArray& body) const override;
    [[nodiscard]] std::unique_ptr<IModelStreamAssembler> streamAssembler() const override;
    /// GET /api/tags: {"models": [{"name": ...}]}.
    [[nodiscard]] std::expected<QStringList, QString> decodeModelsList(
        const QByteArray& body) const override;
    /// {"error": "..."}.
    [[nodiscard]] QString decodeApiError(const QByteArray& body) const override;
};

}  // namespace sak::ai
