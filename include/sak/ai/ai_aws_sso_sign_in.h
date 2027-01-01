// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_aws_sso_sign_in.h
/// @brief AWS Bedrock by IAM Identity Center's device code (owner decision D16; plan 3, P5).
///
/// No AWS CLI, no profile, nothing signed in on the PC (D16). The flow is AWS's own, through its
/// public APIs (docs.aws.amazon.com: the SSO OIDC API's RegisterClient, StartDeviceAuthorization
/// and CreateToken; the AWS SSO portal API's GetRoleCredentials and Logout):
///  1. RegisterClient (a public client named "S.A.K. Utility", scope sso:account:access) -- the
///     issued client id and secret are kept in the vault as the bedrock "registration" record and
///     reused until the secret expires (sso-oidc needs no app registration of S.A.K.'s own);
///  2. StartDeviceAuthorization with the access portal's start URL, then CreateToken polled at
///     the server's interval (DeviceCodeSignIn, dialect AwsSsoOidc): the code and the verification
///     address are shown, the technician approves in any browser;
///  3. the access token (and refresh token) go to the vault as the bedrock "oauth" record, bound to
///     the Identity Center region's sso-oidc origin (owner ruling D15);
///  4. GetRoleCredentials for the configured account and role: short-lived role credentials held
///     in memory only (ModelCredentialSource::setAwsRoleCredentials), never written; the Bedrock
///     requests are signed with them (SigV4, ai_aws_sigv4.h).
/// The settings (region, start URL, Identity Center region, account id, role name) are
/// non-secret and live in data/config (ModelEndpointSettings::setAwsRegion / setAwsSso).
///
/// Refresh (plan 4.3's rules): only when a request needs it and the role credentials are within a
/// minute of their expiry; one at a time; with a live access token the role credentials are
/// fetched again; with an expired one the refresh token is redeemed (CreateToken,
/// grantType refresh_token), the rotated token written to the vault and read back before it is
/// used; an invalid_grant answer, or an access token the portal refuses with no refresh token
/// left, clears the sign-in and asks for a new one. Sign out calls the portal's Logout (which
/// ends the access token at AWS), then forgets the token and the role credentials whatever the
/// answer; the registration is kept.
///
/// The bedrock row stays fixture:false, so the route is not offered until S.A.K. records a
/// capture; no AWS credential existed when this was written, and every proof is a contract test
/// against a loopback fake.

#include "sak/ai/ai_device_code_sign_in.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_vendor.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <expected>
#include <functional>

namespace sak::ai {

inline constexpr const char* kBedrockVendorId = "bedrock";
/// RegisterClient's client name: S.A.K.'s own.
inline constexpr const char* kAwsSsoClientName = "S.A.K. Utility";
/// The scope that lets the client's token reach the access portal (and be refreshed).
inline constexpr const char* kAwsSsoScope = "sso:account:access";
/// A registration this close to its secret's expiry is renewed before a sign-in (one day).
inline constexpr qint64 kAwsSsoRegistrationMarginMs = 24LL * 60 * 60 * 1000;

/// Where the two AWS services answer: https://oidc.<region>.amazonaws.com and
/// https://portal.sso.<region>.amazonaws.com for the Identity Center region, or a test's fakes.
struct AwsSsoEndpoints {
    QString oidc_origin;
    QString portal_origin;
};

[[nodiscard]] AwsSsoEndpoints awsSsoEndpointsForRegion(const QString& sso_region);

/// GetRoleCredentials' answer as role credentials for @p origin, or why it is not one.
[[nodiscard]] std::expected<ModelAwsRoleCredentials, QString> parseAwsRoleCredentials(
    const QByteArray& body, const QString& origin);

class AwsSsoAccount
    : public QObject
    , public IModelTokenRefresher {
    Q_OBJECT

public:
    /// @p store and @p source must outlive the account; an empty @p endpoints takes AWS's own for
    /// the Identity Center region of the settings.
    AwsSsoAccount(ModelCredentialStore* store,
                  ModelCredentialSource* source,
                  const ModelVendorPreset* bedrock,
                  AwsSsoEndpoints endpoints = AwsSsoEndpoints(),
                  QObject* parent = nullptr);
    ~AwsSsoAccount() override;
    AwsSsoAccount(const AwsSsoAccount&) = delete;
    AwsSsoAccount& operator=(const AwsSsoAccount&) = delete;
    AwsSsoAccount(AwsSsoAccount&&) = delete;
    AwsSsoAccount& operator=(AwsSsoAccount&&) = delete;

    /// Starts the sign-in (promptReady, then finished). Refused without the region and Identity
    /// Center settings, or while a sign-in, refresh or sign-out runs.
    [[nodiscard]] std::expected<void, QString> startSignIn();
    void cancel();
    /// Ends the session at AWS (Logout) and forgets the token and the role credentials;
    /// signedOut() follows. With no saved sign-in it forgets what is held and signs out at once.
    [[nodiscard]] std::expected<void, QString> startSignOut();
    /// Fetches role credentials for a saved sign-in from the open vault; finished() follows.
    /// Nothing when there is none.
    [[nodiscard]] std::expected<void, QString> resumeSavedSignIn();
    [[nodiscard]] bool isSignedIn() const;
    [[nodiscard]] bool isBusy() const;

    void refreshToken(const QString& vendor_id,
                      QObject* context,
                      std::function<void(const QString&)> done) override;

Q_SIGNALS:
    void promptReady(const sak::ai::DeviceCodePrompt& prompt);
    void finished(bool ok, const QString& message);
    /// Signed out: @p message says when AWS did not confirm the Logout (the local sign-in is gone
    /// either way).
    void signedOut(const QString& message);

private:
    enum class Stage : std::uint8_t {
        Idle,
        Registering,
        Authorizing,
        FetchingRole,
        Refreshing,
        SigningOut,
    };
    struct Waiter {
        QPointer<QObject> context;
        std::function<void(const QString&)> done;
    };
    /// The settings and endpoints of this run, or why there are none.
    [[nodiscard]] std::expected<void, QString> readSettings();
    void registerClient();
    void startDevice(const QJsonObject& registration);
    void fetchRoleCredentials(const QString& access_token);
    void redeemRefreshToken(const QJsonObject& record);
    void onTransportFinished(const sak::ai::ModelTransportResult& result);
    void onRegistered(const ModelTransportResult& result);
    void onSignedIn(bool ok, const QString& message, const DeviceCodeToken& token);
    void onRoleCredentials(const ModelTransportResult& result);
    void onTokenRefused();
    void onRefreshed(const ModelTransportResult& result);
    [[nodiscard]] std::expected<void, QString> storeVerified(ModelCredentialKind kind,
                                                             const QJsonObject& record);
    /// Forgets the role credentials and the vault's token record (the registration is kept).
    [[nodiscard]] std::expected<void, QString> forgetSignIn();
    /// Ends the running step: a sign-in reports finished(), a refresh answers its waiters.
    void endStep(const QString& error);
    void postJson(Stage stage, const QString& url, const QJsonObject& body);

    ModelCredentialStore* m_store{nullptr};
    ModelCredentialSource* m_source{nullptr};
    const ModelVendorPreset* m_bedrock{nullptr};
    AwsSsoEndpoints m_fixed_endpoints;
    AwsSsoEndpoints m_endpoints;
    ModelEndpointSetting m_settings;
    QString m_runtime_origin;
    DeviceCodeSignIn m_device;
    ModelTransport m_transport;
    Stage m_stage{Stage::Idle};
    /// The running step is a refresh (answers waiters) rather than a sign-in (emits finished).
    bool m_refreshing{false};
    /// The refresh token was already tried in this step (a refused access token is not retried
    /// twice).
    bool m_redeemed{false};
    QList<Waiter> m_waiters;
};

}  // namespace sak::ai
