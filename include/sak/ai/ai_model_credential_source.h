// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_credential_source.h
/// @brief Where a model request finds its credential, at the moment it is sent.
///
/// A request names a route (vendor id + model id), never a secret
/// (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.2, "Credential plumbing"): ModelClient asks this
/// source for the vendor's credential when it sends, so the secret is not copied into request,
/// task and subagent structs. It holds API keys in memory, one per vendor, each with the place it
/// was kept in (ModelCredentialStore, ai_model_credential_store.h: the portable vault, this PC, or
/// this session only) and the origin it was saved for, and the sign-in tokens (4.3, P4): a
/// browser or device-code sign-in's access token, bound to its origin, valid until its expiry.
///
/// The ChatGPT plan's token (a row whose sign-in is "chatgpt_plan") is read only for the
/// assistant's own turns (R-SIWC-3, plan 4.7): credentialFor refuses it to any caller that is not
/// an assistant turn, and to an unattended turn without the technician's stored consent
/// (R-SIWC-4). A token within kModelTokenRefreshWindowMs of its expiry is not handed out:
/// credentialFor answers kModelTokenNeedsRefresh and the caller asks its IModelTokenRefresher.
///
/// Every key set here is registered for exact-value redaction (sak::ai::registerSecretValue) and
/// forgotten again when it is cleared, so CredentialStore::redactSecrets stays the one place that
/// hides it. The source is shared with subagent clients on worker threads: every member locks.

#include "sak/ai/ai_aws_sigv4.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_vendor.h"

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

class QObject;

namespace sak::ai {

/// Where a credential is kept (plan 4.3, owner ruling D15: the app folder's vault is the only
/// place one is stored).
enum class ModelCredentialPlace : std::uint8_t {
    None,     ///< not set up
    Session,  ///< this session only: memory, nothing written
    Vault,    ///< the app folder's key vault
};

/// "session", "vault" (the accounts dialog's "API key saved (...)"); empty for None.
[[nodiscard]] QString modelCredentialPlaceLabel(ModelCredentialPlace place);

/// A key shorter than this is not a vendor API key (OpenAI's are far longer; the rule is the one
/// the panel has always applied).
inline constexpr qsizetype kModelApiKeyMinimumLength = 20;

/// Who asks for a credential (R-SIWC-3, R-SIWC-4).
enum class ModelCredentialCaller : std::uint8_t {
    Other,           ///< anything that is not the assistant's own turn (refused the plan)
    AssistantTurn,   ///< a chat or subagent turn the technician started (ModelClient)
    UnattendedTurn,  ///< the same, while an unattended session is on (UnattendedSession)
};

/// credentialFor's answer when a sign-in token is within its refresh window (or past it).
inline constexpr const char* kModelTokenNeedsRefresh = "The sign-in token needs refreshing";
/// A token this close to its expiry is refreshed before it is sent.
inline constexpr qint64 kModelTokenRefreshWindowMs = 60'000;

/// A sign-in's access token, as the source holds it.
struct ModelSignInToken {
    QString access_token;
    /// Milliseconds since 1970.
    qint64 expires_at_ms{0};
    /// The one origin it may be sent to.
    QString origin;
    /// The technician allowed unattended runs to use it (R-SIWC-4).
    bool unattended_consent{false};
};

/// Refreshes a sign-in token; one refresh at a time per vendor.
class IModelTokenRefresher {
public:
    virtual ~IModelTokenRefresher() = default;
    /// Refreshes @p vendor_id's token, or waits for the refresh already running; @p done runs on
    /// @p context's thread with an empty string, or why there is no fresh token.
    virtual void refreshToken(const QString& vendor_id,
                              QObject* context,
                              std::function<void(const QString&)> done) = 0;
};

/// IAM Identity Center's short-lived role credentials for a SigV4 vendor (AWS Bedrock, plan P5).
/// Held in memory only, never written anywhere (owner ruling D15 keeps what is stored in the
/// vault; these last an hour or so and are fetched again from the signed-in session).
struct ModelAwsRoleCredentials {
    AwsCredentials credentials;
    /// Milliseconds since 1970.
    qint64 expires_at_ms{0};
    /// The one origin requests signed with them may go to (the region's Bedrock runtime).
    QString origin;
};

/// True for a row whose credential is the ChatGPT plan's sign-in ("chatgpt_plan").
[[nodiscard]] bool isChatGptPlanRoute(const ModelVendorPreset& vendor);

/// The credential for one request: the header it travels in and the one origin it may go to.
/// header and value are empty for a local server that needs no key.
struct ModelCredential {
    QByteArray header;
    QByteArray value;
    /// The endpoint the request goes to (ModelEndpoint): its origin, whether plain HTTP was
    /// allowed for it, and Azure's deployment.
    QString origin;
    bool plain_http_allowed{false};
    QString deployment;
    /// A SigV4 vendor signed in through IAM Identity Center: the role credentials the request is
    /// signed with (ModelClient signs it as it is sent; header and value stay empty), and the
    /// region of the signature's scope.
    std::optional<AwsCredentials> aws_credentials;
    QString aws_region;
};

class ModelCredentialSource {
public:
    ModelCredentialSource() = default;
    ~ModelCredentialSource() = default;
    ModelCredentialSource(const ModelCredentialSource&) = delete;
    ModelCredentialSource& operator=(const ModelCredentialSource&) = delete;
    ModelCredentialSource(ModelCredentialSource&&) = delete;
    ModelCredentialSource& operator=(ModelCredentialSource&&) = delete;

    /// Holds @p api_key for @p vendor_id (trimmed), kept in @p place; a key shorter than
    /// kModelApiKeyMinimumLength is refused and nothing is held. A key with a @p bound_origin is
    /// sent only while the vendor's endpoint resolves to exactly that origin.
    [[nodiscard]] bool setApiKey(const QString& vendor_id,
                                 const QString& api_key,
                                 ModelCredentialPlace place = ModelCredentialPlace::Session,
                                 const QString& bound_origin = QString());
    /// Forgets @p vendor_id's API key and sign-in token.
    void clear(const QString& vendor_id);
    /// Holds @p token for @p vendor_id (registered for exact-value redaction); an empty access
    /// token is refused.
    [[nodiscard]] bool setSignInToken(const QString& vendor_id, const ModelSignInToken& token);
    void clearSignInToken(const QString& vendor_id);
    /// Forgets every sign-in token (the vault was locked or reset).
    void clearSignInTokens();
    [[nodiscard]] bool hasSignInToken(const QString& vendor_id) const;
    /// Holds IAM Identity Center's role credentials for @p vendor_id (each secret registered for
    /// exact-value redaction); refused without a key pair, a session token or an origin.
    [[nodiscard]] bool setAwsRoleCredentials(const QString& vendor_id,
                                             const ModelAwsRoleCredentials& credentials);
    void clearAwsRoleCredentials(const QString& vendor_id);
    [[nodiscard]] bool hasAwsRoleCredentials(const QString& vendor_id) const;
    /// The technician's endpoint settings for @p vendor_id (region, Identity Center settings).
    [[nodiscard]] ModelEndpointSetting endpointSetting(const QString& vendor_id) const;
    /// The consent R-SIWC-4 asks for, on the held token; nothing when none is held.
    void setUnattendedConsent(const QString& vendor_id, bool allowed);
    [[nodiscard]] bool hasApiKey(const QString& vendor_id) const;
    /// Where @p vendor_id's loaded key was kept; None when no key is loaded.
    [[nodiscard]] ModelCredentialPlace apiKeyPlace(const QString& vendor_id) const;
    /// The vendors whose loaded key was kept in @p place.
    [[nodiscard]] QStringList vendorsWithKeysIn(ModelCredentialPlace place) const;
    /// The origin @p vendor's endpoint resolves to now (its fixed origin, or the technician's
    /// endpoint setting), or why it resolves to none.
    [[nodiscard]] std::expected<QString, QString> resolvedOrigin(
        const ModelVendorPreset& vendor) const;

    /// The technician's endpoint settings (data/config, ai_model_endpoint.h) the origins of
    /// local, custom and Azure vendors come from.
    void setEndpointSettings(const ModelEndpointSettings& settings);

    /// The credential for @p vendor as its row says it travels, bound to the exact origin its
    /// endpoint resolves to (resolveModelEndpoint). Refuses an endpoint that does not resolve
    /// (no address, no Azure resource, no AWS region, plain HTTP to another computer without the
    /// opt-in) and a vendor with no key loaded unless its row lets it run without one (a local
    /// server). A SigV4 vendor (AWS Bedrock) takes its API key as a Bearer token, else the role
    /// credentials of its IAM Identity Center sign-in, bound to their origin and refreshed within
    /// kModelTokenRefreshWindowMs of their expiry. A sign-in route's token is handed out only as
    /// the class comment says (@p caller, the refresh window).
    [[nodiscard]] std::expected<ModelCredential, QString> credentialFor(
        const ModelVendorPreset& vendor,
        ModelCredentialCaller caller = ModelCredentialCaller::Other) const;

    [[nodiscard]] static bool isUsableApiKey(const QString& api_key) noexcept;

private:
    struct HeldKey {
        QString key;
        ModelCredentialPlace place{ModelCredentialPlace::Session};
        QString bound_origin;
    };

    /// The sign-in route's credential for @p vendor, or why it is not handed to @p caller.
    [[nodiscard]] std::expected<ModelCredential, QString> signInCredential(
        const ModelVendorPreset& vendor, const QString& origin, ModelCredentialCaller caller) const;

    /// The role credentials of @p vendor's IAM Identity Center sign-in for @p endpoint.
    [[nodiscard]] std::expected<ModelCredential, QString> awsRoleCredential(
        const ModelVendorPreset& vendor, const ModelCredential& endpoint) const;

    /// No API key is loaded: a sign-in token where the row allows one, nothing for a local server
    /// that needs no key (@p endpoint as it is), else a refusal.
    [[nodiscard]] std::expected<ModelCredential, QString> keylessCredential(
        const ModelVendorPreset& vendor,
        const ModelCredential& endpoint,
        ModelCredentialCaller caller) const;

    mutable QMutex m_mutex;
    QHash<QString, HeldKey> m_api_keys;
    QHash<QString, ModelSignInToken> m_sign_in_tokens;
    QHash<QString, ModelAwsRoleCredentials> m_aws_role_credentials;
    ModelEndpointSettings m_endpoints;
};

}  // namespace sak::ai
