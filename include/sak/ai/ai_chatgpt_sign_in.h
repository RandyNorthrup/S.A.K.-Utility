// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_chatgpt_sign_in.h
/// @brief Sign in with ChatGPT (owner decision D3): the technician's ChatGPT plan powers S.A.K.'s
///        own assistant.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.4 and 4.7 (R-SIWC-1..8, the conditions of OpenAI's
/// Sign in with ChatGPT Terms, effective 2026-11-04), developers.openai.com/siwc. Headless: the
/// Accounts dialog shows the disclosure and the buttons and calls only this.
///
///  - Discovery: issuer https://auth.openai.com, its openid-configuration; the four endpoints
///    must sit on the issuer's own origin.
///  - The first sign-in registers S.A.K. with client_id=dynamic_agent_client and agent_name_hint
///    "S.A.K. Utility" (R-SIWC-1); the issued oaiapp_... client id comes back on the callback and
///    is saved as the "registration" record, which outlives sign-out, so every later sign-in
///    reuses it (prior research re-registered every time; plan 9 item 4). A reauthorization's
///    callback may leave the client id out but never names another one.
///  - Scopes "openid profile email offline_access resource.invoke chatgpt.tokens.use.direct",
///    resource https://api.openai.com/v1, redirect http://127.0.0.1:<port>/auth/callback (the
///    literal address), PKCE S256, a state and a nonce; ext_agent_host_id is the "host_id" record,
///    a urn:uuid made once per S.A.K. folder and kept in its vault.
///  - The code is exchanged at the token endpoint; the ID token is verified against the JWKS
///    (ai_id_token.h); a token without chatgpt.tokens.use.direct is refused ("A valid ID token
///    alone does not authorize ChatGPT plan usage"); an account other than the registration's is
///    refused, its new refresh token revoked. Only then is anything stored: the "oauth" record in
///    the app folder's vault (owner ruling D15, R-SIWC-2), never the ID token, never an e-mail
///    address, only an account hash. One plan credential per folder (R-SIWC-5): a second sign-in
///    replaces the first.
///  - Refresh (IModelTokenRefresher): only when a request needs the token and it is within
///    kChatGptRefreshWindowMs of expiry; one at a time (later callers wait for it); the rotated
///    refresh token is written to the vault and read back before the new access token is used;
///    an invalid_grant-class answer deletes the token record and asks for a new sign-in; any other
///    failure keeps the record.
///  - Sign out revokes the refresh token at OpenAI (the discovery's revocation endpoint) and
///    deletes the token record whatever the answer (R-SIWC-7); the registration stays.
///  - Unattended use needs the technician's one-time consent, kept in the token record and
///    revocable (R-SIWC-4; ModelCredentialSource refuses an unattended plan read without it).
/// Every call goes through ModelTransport (TLS 1.2+, no redirect to another origin, bounded), with
/// no retry. The flow is a port of prior research's ChatGPT subscription sign-in (MIT, same
/// owner) with the corrections of plan section 9.

#include "sak/ai/ai_browser_launch.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_oauth_loopback.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <utility>

namespace sak::ai {

inline constexpr const char* kChatGptPlanVendorId = "openai-plan";
inline constexpr const char* kChatGptIssuer = "https://auth.openai.com";
inline constexpr const char* kChatGptResource = "https://api.openai.com/v1";
inline constexpr const char* kChatGptPlanOrigin = "https://api.openai.com";
inline constexpr const char* kChatGptScopes =
    "openid profile email offline_access resource.invoke chatgpt.tokens.use.direct";
inline constexpr const char* kChatGptPlanScope = "chatgpt.tokens.use.direct";
inline constexpr const char* kChatGptDynamicClient = "dynamic_agent_client";
/// S.A.K.'s own name in the registration (R-SIWC-1).
inline constexpr const char* kChatGptAgentName = "S.A.K. Utility";
inline constexpr const char* kChatGptCallbackPath = "/auth/callback";
/// OpenAI's own name for the flow, as plain text (R-SIWC-6: no OpenAI logo anywhere).
inline constexpr const char* kChatGptSignInButton = "Sign in with ChatGPT";
inline constexpr const char* kChatGptPlanStatus = "Signed in to ChatGPT (plan usage)";
/// What the Accounts dialog shows before a sign-in can start (R-SIWC-7), with Continue / Cancel.
inline constexpr const char* kChatGptSignInDisclosure =
    "Sign in with ChatGPT lets S.A.K.'s assistant use your ChatGPT plan. What is sent to OpenAI: "
    "your prompts, the files and screenshots you attach, and the results of the tools the "
    "assistant runs on this PC. What S.A.K. keeps: the sign-in tokens, in the app folder's key "
    "vault (readable by anyone with the drive unless the vault has a passphrase), a hash of your "
    "account (never your e-mail address) and the client id OpenAI issues to S.A.K. Sign out "
    "revokes the sign-in at OpenAI and deletes the tokens. S.A.K. is not made or endorsed by "
    "OpenAI.";
/// The one-time question before an unattended run may use the plan (R-SIWC-4).
inline constexpr const char* kChatGptUnattendedConsentQuestion =
    "Allow S.A.K.'s unattended runs to use your ChatGPT plan?";
/// A token within this of its expiry is refreshed before it is used.
inline constexpr qint64 kChatGptRefreshWindowMs = 60'000;
/// The largest answer read from OpenAI's sign-in endpoints.
inline constexpr qint64 kChatGptAnswerMaxBytes = 256LL * 1024;

/// Where the issuer is (a test points it at a loopback fake; its endpoints must be on its
/// origin).
struct ChatGptSignInEndpoints {
    QString issuer{QString::fromLatin1(kChatGptIssuer)};
};

struct ChatGptDiscovery {
    QString authorization_endpoint;
    QString token_endpoint;
    QString revocation_endpoint;
    QString jwks_uri;
};

/// The discovery document's endpoints, or why it is refused (another issuer, an endpoint off
/// the issuer's origin, one missing).
[[nodiscard]] std::expected<ChatGptDiscovery, QString> parseChatGptDiscovery(const QByteArray& body,
                                                                             const QString& issuer);

struct ChatGptAuthorizeRequest {
    QString redirect_uri;
    PkcePair pkce;
    QString nonce;
    QString host_id;
    /// The saved issued client id; empty registers S.A.K. anew (dynamic_agent_client and its
    /// name).
    QString saved_client_id;
};

[[nodiscard]] QUrl chatGptAuthorizeUrl(const ChatGptDiscovery& discovery,
                                       const ChatGptAuthorizeRequest& request);

/// The client id the code is exchanged with: the callback's (a new registration must name one,
/// never dynamic_agent_client), or the saved one (a reauthorization may omit it, never name
/// another).
[[nodiscard]] std::expected<QString, QString> chatGptCallbackClient(const OAuthCallback& callback,
                                                                    const QString& saved_client_id);

struct ChatGptTokenAnswer {
    QString access_token;
    QString refresh_token;
    QString id_token;
    QString scope;
    qint64 expires_in_secs{0};
};

/// A token endpoint answer: Bearer, an access and a refresh token, a positive lifetime, and the
/// ID token where @p needs_id_token.
[[nodiscard]] std::expected<ChatGptTokenAnswer, QString> parseChatGptTokenAnswer(
    const QByteArray& body, bool needs_id_token);
/// True when @p scope grants chatgpt.tokens.use.direct.
[[nodiscard]] bool chatGptScopeGrantsPlan(const QString& scope);
/// True for a token-endpoint error that means the refresh token is unusable (invalid_grant,
/// invalid_refresh_token, token_expired, refresh_token_expired, refresh_token_invalidated,
/// refresh_token_reused).
[[nodiscard]] bool chatGptGrantIsUnusable(const QByteArray& error_body);
/// A form body (application/x-www-form-urlencoded), every value percent-encoded.
[[nodiscard]] QByteArray formEncoded(const QList<std::pair<QString, QString>>& fields);

class ChatGptPlanAccount
    : public QObject
    , public IModelTokenRefresher {
    Q_OBJECT

public:
    /// @p store and @p source must outlive the account.
    ChatGptPlanAccount(ModelCredentialStore* store,
                       ModelCredentialSource* source,
                       BrowserLaunchSeams browser,
                       ChatGptSignInEndpoints endpoints = ChatGptSignInEndpoints(),
                       QObject* parent = nullptr);
    ~ChatGptPlanAccount() override;
    ChatGptPlanAccount(const ChatGptPlanAccount&) = delete;
    ChatGptPlanAccount& operator=(const ChatGptPlanAccount&) = delete;
    ChatGptPlanAccount(ChatGptPlanAccount&&) = delete;
    ChatGptPlanAccount& operator=(ChatGptPlanAccount&&) = delete;

    /// Loads a saved sign-in from the open vault into the source (at start and after an unlock);
    /// nothing when there is none.
    [[nodiscard]] std::expected<void, QString> loadSavedSignIn();
    [[nodiscard]] bool isSignedIn() const;
    /// Whether unattended runs may use the plan (R-SIWC-4).
    [[nodiscard]] bool hasUnattendedConsent() const;
    /// Gives or revokes the consent; kept in the token record. Refused when not signed in.
    [[nodiscard]] std::expected<void, QString> setUnattendedConsent(bool allowed);

    /// Starts a sign-in: discovery, the callback server, then the browser. authorizeUrl() holds
    /// the address once it is known (signInUrlReady); finished() ends it. Refused while another
    /// operation runs. @p disclosure_accepted must be true: the dialog shows
    /// kChatGptSignInDisclosure first (R-SIWC-7), and nothing starts without its Continue.
    [[nodiscard]] std::expected<void, QString> startSignIn(bool disclosure_accepted);
    /// Revokes at OpenAI and deletes the token record (finished() follows).
    [[nodiscard]] std::expected<void, QString> startSignOut();
    /// Ends a sign-in in progress; nothing is stored or emitted.
    void cancel();
    [[nodiscard]] bool isBusy() const noexcept { return m_operation != Operation::Idle; }
    [[nodiscard]] const QUrl& authorizeUrl() const noexcept { return m_authorize_url; }
    [[nodiscard]] const QString& browserError() const noexcept { return m_browser_error; }

    void refreshToken(const QString& vendor_id,
                      QObject* context,
                      std::function<void(const QString&)> done) override;

Q_SIGNALS:
    /// The authorize address is known and the browser was asked to open it.
    void signInUrlReady(const QUrl& url, const QString& browser_error);
    /// A sign-in or sign-out ended: @p ok, else @p message says why.
    void finished(bool ok, const QString& message);

private:
    enum class Operation : std::uint8_t {
        Idle,
        SignInDiscovery,
        SignInCallback,
        SignInToken,
        SignInJwks,
        RefreshDiscovery,
        RefreshToken,
        SignOutDiscovery,
        SignOutRevoke,
    };
    struct Waiter {
        QPointer<QObject> context;
        std::function<void(const QString&)> done;
    };

    void send(Operation next, const QString& url, const QByteArray& form = QByteArray());
    void onTransportFinished(const sak::ai::ModelTransportResult& result);
    void onDiscovery(const ModelTransportResult& result);
    void onCallback(const sak::ai::OAuthCallback& callback);
    void onSignInToken(const ModelTransportResult& result);
    void onSignInJwks(const ModelTransportResult& result);
    /// The discovery is known: PKCE, the nonce, the callback server, then the browser.
    void openAuthorizePage();
    /// True when the verified @p account is not the registration's: nothing is stored, the new
    /// grant is revoked, and the sign-in ends once the revocation answers.
    [[nodiscard]] bool refusedAsAnotherAccount(const QString& account);
    /// Stores the verified sign-in: the registration with its account, then the token record.
    void saveSignIn(const QString& account);
    void onRefreshToken(const ModelTransportResult& result);
    void onRevoke(const ModelTransportResult& result);
    void beginRefresh();
    void finishRefresh(const QString& error);
    void endSignIn(bool ok, const QString& message);
    [[nodiscard]] std::expected<QString, QString> hostId();
    [[nodiscard]] QString savedClientId() const;
    [[nodiscard]] std::optional<QJsonObject> tokenRecord() const;
    [[nodiscard]] std::expected<void, QString> storeToken(const QJsonObject& record);

    ModelCredentialStore* m_store{nullptr};
    ModelCredentialSource* m_source{nullptr};
    BrowserLaunchSeams m_browser;
    ChatGptSignInEndpoints m_endpoints;
    OAuthLoopbackServer m_loopback;
    ModelTransport m_transport;
    Operation m_operation{Operation::Idle};
    /// The discovery document once it answered, else an empty one.
    [[nodiscard]] const ChatGptDiscovery& discovery() const;
    /// The token answer being signed in, else an empty one.
    [[nodiscard]] const ChatGptTokenAnswer& token() const;

    std::optional<ChatGptDiscovery> m_discovery;
    PkcePair m_pkce;
    QString m_nonce;
    QString m_redirect_uri;
    QString m_client_id;
    QUrl m_authorize_url;
    QString m_browser_error;
    std::optional<ChatGptTokenAnswer> m_token;
    /// A sign-in refused after its new grant was revoked (another account): said once the
    /// revocation answers.
    QString m_refused_after_revoke;
    QList<Waiter> m_waiters;
};

}  // namespace sak::ai
