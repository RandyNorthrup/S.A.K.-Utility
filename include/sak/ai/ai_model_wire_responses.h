// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire_responses.h
/// @brief The OpenAI Responses wire (OpenAI, and later Azure, xAI and Meta), as a pure codec.
///
/// This is the payload builder and response parser OpenAIResponsesClient used, moved here
/// unchanged (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1); ModelClient, which retired that client,
/// encodes and decodes through it, and tests/fixtures/ai_vendors/openai/payload holds the request
/// bytes written before the move.
/// Per vendor (its quirks): Meta is sent "store": false and a prompt-cache key that digests the
/// shared prefix (plan 3.3); no vendor is sent tool_choice, so each gets its default "auto", the
/// only value Meta takes.
/// The stream assembler reads `response.output_text.delta` for display and takes the answer only
/// from the terminal `response.completed` event's full response object, through the same
/// parseResponseObject and its fail-closed rules.

#include "sak/ai/ai_model_wire.h"

namespace sak::ai {

/// The technician's sentence for a ChatGPT plan error code (subscription_sharing_..., SIWC
/// "Errors and recovery"); empty for any other code. The wire answers with it whether the code
/// came as an HTTP error body or mid-stream (prior research saw only the stream's; plan 9 item 6).
[[nodiscard]] QString chatGptPlanErrorText(const QString& code);

class ResponsesWire final : public IModelWire {
public:
    [[nodiscard]] ModelWireFamily family() const noexcept override {
        return ModelWireFamily::Responses;
    }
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

    /// The request body: compact JSON, keys in the order QJsonObject sorts them. @p stream adds
    /// the one member "stream":true and changes nothing else. Empty when requestError() is not.
    [[nodiscard]] static QByteArray buildPayload(const OpenAIResponseRequest& request,
                                                 const QString& model,
                                                 bool stream);
    /// The prompt-cache key a vendor whose quirks say "prefix-digest" (Meta) is sent instead of
    /// the request's own: "sak-utility-" and 32 hex digits of SHA-256 over the compact JSON array
    /// [model, instructions, tools]. It changes exactly when that shared prefix does.
    [[nodiscard]] static QString promptCacheDigestKey(const OpenAIResponseRequest& request,
                                                      const QString& model);
    /// Why @p request cannot be encoded (an upstream validation error, an untrusted message with
    /// an unsupported role or no text, a broken history item, or a history together with a
    /// previous response id); empty when it can.
    [[nodiscard]] static QString requestError(const OpenAIResponseRequest& request);
    /// A whole Responses object. On failure @p error_message is set and the result must not be
    /// used; "no output text" is also reported, with the result's id and usage still filled.
    [[nodiscard]] static OpenAIResponseResult parseResponseObject(const QByteArray& data,
                                                                  QString* error_message);
    [[nodiscard]] static QStringList parseModelsList(const QByteArray& data,
                                                     QString* error_message);
    [[nodiscard]] static QString extractApiError(const QByteArray& data);
};

}  // namespace sak::ai
