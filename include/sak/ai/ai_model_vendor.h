// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_vendor.h
/// @brief The model vendors the assistant can talk to, as data.
///
/// A "model vendor" runs models (OpenAI, Anthropic, Meta, a local Ollama). It is NOT a "provider"
/// of resources/ai/providers/providers.json, which is an MCP tool source served by
/// AiProviderGateway; the two never share a word in the code.
///
/// The rows live in resources/ai/model_vendors.json, compiled into the executable: one row per
/// vendor (origin, sign-in methods, auth header, models list, terms quotes) and one quirks table
/// per wire family, merged field by field with the vendor's overrides. The design and the source
/// of every value are docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md sections 3 and 4.6; the shape is a
/// port of prior research's provider presets and format quirks (MIT, same owner).
///
/// Reading fails closed: an unknown family, auth header or origin kind, a duplicate id or a row
/// missing a required field refuses the whole catalogue rather than offering a guessed vendor.

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <optional>

namespace sak::ai {

/// The wire a vendor speaks. One codec per family (plan 4.1).
enum class ModelWireFamily : std::uint8_t {
    Responses,        ///< OpenAI Responses (/v1/responses): OpenAI, Azure, xAI, Meta
    Chat,             ///< OpenAI Chat Completions: OpenRouter, Mistral, DeepSeek, Groq, local
    Anthropic,        ///< Anthropic Messages (/v1/messages)
    Gemini,           ///< Google generateContent (AI Studio and Vertex)
    Ollama,           ///< Ollama's native /api/chat
    BedrockConverse,  ///< AWS Bedrock Converse / ConverseStream (SigV4, event-stream)
};

/// How the credential travels.
enum class ModelAuthHeader : std::uint8_t {
    Bearer,       ///< Authorization: Bearer <token>
    ApiKey,       ///< api-key: <key> (Azure)
    XGoogApiKey,  ///< x-goog-api-key: <key> (Gemini API)
    XApiKey,      ///< x-api-key: <key> (Anthropic)
    SigV4,        ///< AWS Signature Version 4
};

/// Where a vendor's origin comes from.
enum class ModelOriginKind : std::uint8_t {
    Fixed,          ///< one origin for everyone (origin_url)
    AzureResource,  ///< https://<resource>.openai.azure.com, from settings
    AwsRegion,      ///< bedrock-runtime.<region>.amazonaws.com, from settings
    GcpProject,     ///< <region>-aiplatform.googleapis.com/.../projects/<project>, from settings
    Loopback,       ///< a local server, default_url unless the technician sets another
    Custom,         ///< any OpenAI-compatible server the technician names
};

/// One wire family's behaviour as data (prior research's format quirks); a vendor may override
/// any field.
struct ModelWireQuirks {
    QString output_cap_param;
    /// "auto" (send tool_choice auto), "omit" (send none) or "auto-only" (the server refuses any
    /// other value, so never send another).
    QString tool_choice;
    QStringList cached_usage_fields;
    QList<int> retry_statuses;
    /// How the prompt-cache key is sent: "session" (empty too) sends the request's own key;
    /// "prefix-digest" replaces it by a digest of model, instructions and tools (Meta: "one
    /// stable key per shared prefix", prior research's prompt-cache rule).
    QString prompt_cache_key;
    /// Chat wire: the tool-call id form the vendor takes ("chat": up to 64 of [A-Za-z0-9_-];
    /// "mistral-9": exactly nine alphanumerics), as in prior research.
    QString call_id_format;
    /// Chat wire: how reasoning effort is sent: "effort-flat" (reasoning_effort), "effort-object"
    /// (OpenRouter's reasoning: {effort}) or "none" (never sent).
    QString reasoning_param;
    /// Chat wire: how effort "none" is said: "thinking-switch" sends thinking: {type: disabled}
    /// (DeepSeek); empty sends nothing.
    QString thinking_off;
    /// Chat wire: Groq's reasoning_format ("parsed"), sent with an effort; empty sends nothing.
    QString reasoning_format;
    /// Chat wire: the field the model's own reasoning text goes back in on a replayed assistant
    /// message ("reasoning_content", Z.ai); empty replays none (the item is dropped).
    QString reasoning_field;
    /// Error codes (the envelope's "code") that mean a quota, balance or plan limit, never
    /// retried whatever the status (Z.ai's 1113 and 1308-1321 come as HTTP 429).
    QStringList quota_error_codes;
    /// The vendor's documented retry count; empty when it documents none.
    std::optional<int> max_retries;
    bool sends_parallel_tool_calls{false};
    bool usage_needs_opt_in{false};
    bool supports_strict_tools{false};
    /// Send "store": false (Meta, which keeps no response for later; plan 3.3).
    bool sends_store_false{false};
    /// Chat wire: a tool result names its function (Mistral's capture does).
    bool tool_result_name{false};
    /// Chat wire: Z.ai's preserved thinking: a turn that replays reasoning, with thinking not
    /// switched off, sends thinking {type: enabled, clear_thinking: false}.
    bool thinking_preserved{false};
    /// Chat wire: Z.ai's tool_stream: true, sent with a streamed request that offers tools.
    bool tool_stream{false};
    /// Responses wire: the ChatGPT plan's rules (SIWC): streamed only, no max_output_tokens.
    bool chatgpt_plan{false};
};

/// A terms sentence that settles what S.A.K. may do with a vendor, and where it was read.
struct ModelVendorTerms {
    QString quote;
    QString url;
    QString checked;
};

struct ModelVendorPreset {
    QString id;
    QString label;
    ModelWireFamily family{ModelWireFamily::Responses};
    ModelOriginKind origin_kind{ModelOriginKind::Fixed};
    /// Fixed: the origin. Loopback: the default origin. Empty otherwise.
    QString origin_url;
    /// Sign-in methods this vendor allows S.A.K. to offer (plan 3.1), e.g. "api_key",
    /// "chatgpt_plan", "openrouter_oauth", "entra_device_code", "aws_sso_device_code" (owner ruling
    /// D16: no CLI token route, nothing that uses this PC's own sign-in).
    QStringList auth_methods;
    ModelAuthHeader auth_header{ModelAuthHeader::Bearer};
    QString key_page;
    /// The row's provider in the vendored models.dev catalogue ("catalogue"); empty when it has
    /// none (local servers, a custom server). ai_models_dev_catalogue.h.
    QString catalogue;
    QString models_path;
    QString window_field;
    QString price_source;
    /// The vendor keeps the conversation (OpenAI's previous_response_id); otherwise S.A.K.
    /// replays its own history.
    bool server_side_state{false};
    /// A recorded fixture exists for this vendor's wire; without one it is not offered (rule 13).
    bool fixture{false};
    /// Model ids matching any of these regular expressions are never offered, with
    /// exclude_reason saying why (Meta's Contributor models).
    QStringList exclude_models_matching;
    QString exclude_reason;
    ModelWireQuirks quirks;
    /// The row's vendor-specific fields the codecs read (attribution headers, routing, prices).
    QJsonObject row;
    QVector<ModelVendorTerms> terms;

    /// True when @p model_id is one this vendor row says must never be offered.
    [[nodiscard]] bool excludesModel(const QString& model_id) const;
};

struct ModelsDevSnapshot;  // ai_models_dev_catalogue.h

class ModelVendorRegistry {
public:
    /// Parse a catalogue document (the shape of resources/ai/model_vendors.json). With
    /// @p models_dev, each row that names a "catalogue" gets that provider's facts and prices from
    /// it (withModelsDevCatalogue), and a row naming a provider it lacks refuses the whole
    /// catalogue; without it, rows keep only what they hold themselves.
    [[nodiscard]] static std::expected<ModelVendorRegistry, QString> fromJson(
        const QByteArray& json, const ModelsDevSnapshot* models_dev = nullptr);
    /// The catalogue compiled into the executable with the vendored models.dev snapshot, read
    /// once; either missing or unreadable refuses it.
    [[nodiscard]] static const std::expected<ModelVendorRegistry, QString>& builtin();

    [[nodiscard]] const ModelVendorPreset* vendor(const QString& id) const;
    [[nodiscard]] const QVector<ModelVendorPreset>& vendors() const noexcept { return m_vendors; }
    [[nodiscard]] const QString& checkedOn() const noexcept { return m_checked_on; }

private:
    QVector<ModelVendorPreset> m_vendors;
    QString m_checked_on;
};

[[nodiscard]] QString modelWireFamilyName(ModelWireFamily family);

}  // namespace sak::ai
