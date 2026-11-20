// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_aws_sso_sign_in.h"

#include "sak/ai/ai_chatgpt_sign_in.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr qint64 kMsPerSecond = 1000;
constexpr int kHttpUnauthorized = 401;
constexpr int kHttpForbidden = 403;
/// sso-oidc and the portal answer in a few hundred bytes; anything near this is not theirs.
constexpr qint64 kAwsSsoAnswerMaxBytes = 64LL * 1024;

constexpr QLatin1StringView kNotSignedIn("Not signed in to AWS Bedrock with IAM Identity Center");
constexpr QLatin1StringView kSignInAgain(
    "The AWS IAM Identity Center sign-in has ended; sign in to AWS Bedrock again");

[[nodiscard]] QString bedrockVendor() {
    return QString::fromLatin1(kBedrockVendorId);
}

[[nodiscard]] qint64 nowMs() {
    return QDateTime::currentMSecsSinceEpoch();
}

[[nodiscard]] qint64 msField(const QJsonObject& record, const char* name) {
    return static_cast<qint64>(record.value(QLatin1StringView(name)).toDouble());
}

[[nodiscard]] QString textField(const QJsonObject& record, const char* name) {
    return record.value(QLatin1StringView(name)).toString();
}

/// The vault's Bedrock token record: true with @p saved filled when there is one.
[[nodiscard]] bool loadSavedToken(const ModelCredentialStore& store, QJsonObject* saved) {
    const auto record = store.loadRecord(bedrockVendor(), ModelCredentialKind::OAuth);
    const std::optional<QJsonObject> inner = record ? *record : std::nullopt;
    if (!inner) {
        return false;
    }
    *saved = *inner;
    return true;
}

[[nodiscard]] QString failureText(const QString& what, const ModelTransportResult& result) {
    return result.http_status != 0
               ? QStringLiteral("%1 (HTTP %2)").arg(what).arg(result.http_status)
               : QStringLiteral("%1: %2").arg(what, result.error);
}

}  // namespace

AwsSsoEndpoints awsSsoEndpointsForRegion(const QString& sso_region) {
    return {
        .oidc_origin = QStringLiteral("https://oidc.%1.amazonaws.com").arg(sso_region),
        .portal_origin = QStringLiteral("https://portal.sso.%1.amazonaws.com").arg(sso_region),
    };
}

std::expected<ModelAwsRoleCredentials, QString> parseAwsRoleCredentials(const QByteArray& body,
                                                                        const QString& origin) {
    const QJsonObject role =
        QJsonDocument::fromJson(body).object().value(QStringLiteral("roleCredentials")).toObject();
    ModelAwsRoleCredentials credentials;
    credentials.credentials.access_key_id = role.value(QStringLiteral("accessKeyId")).toString();
    credentials.credentials.secret_access_key =
        role.value(QStringLiteral("secretAccessKey")).toString();
    credentials.credentials.session_token = role.value(QStringLiteral("sessionToken")).toString();
    // GetRoleCredentials gives the expiration in milliseconds since 1970.
    credentials.expires_at_ms =
        static_cast<qint64>(role.value(QStringLiteral("expiration")).toDouble());
    credentials.origin = origin;
    if (credentials.credentials.access_key_id.isEmpty() ||
        credentials.credentials.secret_access_key.isEmpty() ||
        credentials.credentials.session_token.isEmpty() || credentials.expires_at_ms <= nowMs() ||
        origin.isEmpty()) {
        return std::unexpected(QStringLiteral("AWS's role credentials answer was not complete"));
    }
    return credentials;
}

AwsSsoAccount::AwsSsoAccount(ModelCredentialStore* store,
                             ModelCredentialSource* source,
                             const ModelVendorPreset* bedrock,
                             AwsSsoEndpoints endpoints,
                             QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_source(source)
    , m_bedrock(bedrock)
    , m_fixed_endpoints(std::move(endpoints)) {
    connect(&m_device, &DeviceCodeSignIn::promptReady, this, &AwsSsoAccount::promptReady);
    connect(&m_device, &DeviceCodeSignIn::finished, this, &AwsSsoAccount::onSignedIn);
    connect(&m_transport, &ModelTransport::finished, this, &AwsSsoAccount::onTransportFinished);
}

AwsSsoAccount::~AwsSsoAccount() {
    m_device.cancel();
    m_transport.cancel();
}

bool AwsSsoAccount::isBusy() const {
    return m_stage != Stage::Idle;
}

bool AwsSsoAccount::isSignedIn() const {
    const auto record = m_store->loadRecord(bedrockVendor(), ModelCredentialKind::OAuth);
    return record && record->has_value();
}

std::expected<void, QString> AwsSsoAccount::readSettings() {
    if (m_store == nullptr || m_source == nullptr || m_bedrock == nullptr) {
        return std::unexpected(QStringLiteral("AWS Bedrock's sign-in is not set up on this copy"));
    }
    const auto runtime = m_source->resolvedOrigin(*m_bedrock);
    if (!runtime) {
        return std::unexpected(runtime.error());
    }
    m_settings = m_source->endpointSetting(bedrockVendor());
    if (m_settings.aws_sso_start_url.isEmpty() || m_settings.aws_sso_region.isEmpty() ||
        m_settings.aws_account_id.isEmpty() || m_settings.aws_role_name.isEmpty()) {
        return std::unexpected(QStringLiteral(
            "Set the AWS access portal's start URL, region, account and role first"));
    }
    m_runtime_origin = *runtime;
    m_endpoints = m_fixed_endpoints.oidc_origin.isEmpty()
                      ? awsSsoEndpointsForRegion(m_settings.aws_sso_region)
                      : m_fixed_endpoints;
    return {};
}

std::expected<void, QString> AwsSsoAccount::startSignIn() {
    if (isBusy()) {
        return std::unexpected(
            QStringLiteral("An AWS sign-in, refresh or sign-out is already running"));
    }
    if (auto read = readSettings(); !read) {
        return read;
    }
    m_refreshing = false;
    m_redeemed = false;
    const auto registration = m_store->loadRecord(bedrockVendor(),
                                                  ModelCredentialKind::Registration);
    if (!registration) {
        return std::unexpected(registration.error());
    }
    // The issued client is reused while its secret lasts (and only with the service that issued
    // it); otherwise S.A.K. registers again.
    if (registration->has_value() && !textField(**registration, "client_id").isEmpty() &&
        !textField(**registration, "client_secret").isEmpty() &&
        textField(**registration, "oidc_origin") == m_endpoints.oidc_origin &&
        msField(**registration, "expires_at") > nowMs() + kAwsSsoRegistrationMarginMs) {
        startDevice(**registration);
    } else {
        registerClient();
    }
    return {};
}

void AwsSsoAccount::cancel() {
    m_device.cancel();
    m_transport.cancel();
    if (isBusy()) {
        m_stage = Stage::Idle;
        const QList<Waiter> waiters = std::exchange(m_waiters, {});
        for (const Waiter& waiter : waiters) {
            if (waiter.context) {
                QMetaObject::invokeMethod(
                    waiter.context.data(),
                    [done = waiter.done] { done(QStringLiteral("The AWS sign-in was cancelled")); },
                    Qt::QueuedConnection);
            }
        }
    }
}

void AwsSsoAccount::postJson(Stage stage, const QString& url, const QJsonObject& body) {
    m_stage = stage;
    ModelTransportRequest request;
    request.url = QUrl(url);
    request.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
    request.headers = {
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
        {QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")},
    };
    ModelTransportPolicy policy;  // no retry: a sign-in step is asked again by the technician
    policy.max_body_bytes = kAwsSsoAnswerMaxBytes;
    m_transport.start(request, policy);
}

void AwsSsoAccount::registerClient() {
    postJson(Stage::Registering,
             m_endpoints.oidc_origin + QStringLiteral("/client/register"),
             QJsonObject{
                 {QStringLiteral("clientName"), QString::fromLatin1(kAwsSsoClientName)},
                 {QStringLiteral("clientType"), QStringLiteral("public")},
                 {QStringLiteral("scopes"), QJsonArray{QString::fromLatin1(kAwsSsoScope)}},
             });
}

void AwsSsoAccount::onTransportFinished(const ModelTransportResult& result) {
    switch (m_stage) {
    case Stage::Registering:
        onRegistered(result);
        return;
    case Stage::FetchingRole:
        onRoleCredentials(result);
        return;
    case Stage::Refreshing:
        onRefreshed(result);
        return;
    case Stage::SigningOut: {
        m_stage = Stage::Idle;
        const auto forgotten = forgetSignIn();
        QString message;
        if (!forgotten) {
            message = forgotten.error();
        } else if (result.outcome != ModelTransportOutcome::Succeeded) {
            message = failureText(QStringLiteral("AWS did not confirm the sign-out"), result);
        }
        Q_EMIT signedOut(message);
        return;
    }
    case Stage::Idle:
    case Stage::Authorizing:
        return;
    }
}

void AwsSsoAccount::onRegistered(const ModelTransportResult& result) {
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        endStep(
            failureText(QStringLiteral("IAM Identity Center refused to register S.A.K."), result));
        return;
    }
    const QJsonObject answer = QJsonDocument::fromJson(result.body).object();
    const QString client_id = answer.value(QStringLiteral("clientId")).toString();
    const QString client_secret = answer.value(QStringLiteral("clientSecret")).toString();
    // clientSecretExpiresAt is in seconds since 1970.
    const auto expires_at = static_cast<qint64>(
        answer.value(QStringLiteral("clientSecretExpiresAt")).toDouble() * kMsPerSecond);
    if (client_id.isEmpty() || client_secret.isEmpty() || expires_at <= nowMs()) {
        endStep(QStringLiteral("IAM Identity Center's registration answer was not complete"));
        return;
    }
    const QJsonObject registration{
        {QStringLiteral("client_id"), client_id},
        {QStringLiteral("client_secret"), client_secret},
        {QStringLiteral("expires_at"), static_cast<double>(expires_at)},
        {QStringLiteral("oidc_origin"), m_endpoints.oidc_origin},
    };
    if (auto stored = storeVerified(ModelCredentialKind::Registration, registration); !stored) {
        endStep(stored.error());
        return;
    }
    startDevice(registration);
}

void AwsSsoAccount::startDevice(const QJsonObject& registration) {
    m_stage = Stage::Authorizing;
    const auto started = m_device.start(DeviceCodeRequest{
        .device_authorization_url = m_endpoints.oidc_origin +
                                    QStringLiteral("/device_authorization"),
        .token_url = m_endpoints.oidc_origin + QStringLiteral("/token"),
        .client_id = textField(registration, "client_id"),
        .scope = QString::fromLatin1(kAwsSsoScope),
        .dialect = DeviceCodeDialect::AwsSsoOidc,
        .client_secret = textField(registration, "client_secret"),
        .start_url = m_settings.aws_sso_start_url,
    });
    if (!started) {
        endStep(started.error());
    }
}

void AwsSsoAccount::onSignedIn(bool ok, const QString& message, const DeviceCodeToken& token) {
    if (m_stage != Stage::Authorizing) {
        return;
    }
    if (!ok) {
        endStep(message);
        return;
    }
    const auto registration = m_store->loadRecord(bedrockVendor(),
                                                  ModelCredentialKind::Registration);
    const QJsonObject record{
        {QStringLiteral("access_token"), token.access_token},
        {QStringLiteral("refresh_token"), token.refresh_token},
        {
            QStringLiteral("expires_at"),
            static_cast<double>(nowMs() + (token.expires_in_secs * kMsPerSecond)),
        },
        {
            QStringLiteral("client_id"),
            registration && registration->has_value() ? textField(**registration, "client_id")
                                                      : QString(),
        },
        {QStringLiteral("origin"), m_endpoints.oidc_origin},
    };
    if (auto stored = storeVerified(ModelCredentialKind::OAuth, record); !stored) {
        endStep(stored.error());
        return;
    }
    fetchRoleCredentials(token.access_token);
}

void AwsSsoAccount::fetchRoleCredentials(const QString& access_token) {
    m_stage = Stage::FetchingRole;
    QUrl url(m_endpoints.portal_origin + QStringLiteral("/federation/credentials"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("account_id"), m_settings.aws_account_id);
    query.addQueryItem(QStringLiteral("role_name"), m_settings.aws_role_name);
    url.setQuery(query);
    ModelTransportRequest request;
    request.method = QByteArrayLiteral("GET");
    request.url = std::move(url);
    request.headers = {{QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")}};
    // The access token travels only to the portal (the transport's origin rule).
    request.credential_header = QByteArrayLiteral("x-amz-sso_bearer_token");
    request.credential_value = access_token.toUtf8();
    request.credential_origin = m_endpoints.portal_origin;
    ModelTransportPolicy policy;
    policy.max_body_bytes = kAwsSsoAnswerMaxBytes;
    m_transport.start(request, policy);
}

void AwsSsoAccount::onTokenRefused() {
    // The portal refused the access token: redeem the refresh token once, else sign in again.
    QJsonObject saved;
    const bool signed_in = loadSavedToken(*m_store, &saved);
    if (!m_redeemed && signed_in && !textField(saved, "refresh_token").isEmpty()) {
        redeemRefreshToken(saved);
        return;
    }
    const auto forgotten = forgetSignIn();
    endStep(forgotten ? QString(kSignInAgain) : forgotten.error());
}

void AwsSsoAccount::onRoleCredentials(const ModelTransportResult& result) {
    if (result.outcome == ModelTransportOutcome::HttpError &&
        (result.http_status == kHttpUnauthorized || result.http_status == kHttpForbidden)) {
        onTokenRefused();
        return;
    }
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        endStep(failureText(QStringLiteral("AWS did not hand out the role's credentials"), result));
        return;
    }
    const auto credentials = parseAwsRoleCredentials(result.body, m_runtime_origin);
    if (!credentials) {
        endStep(credentials.error());
        return;
    }
    // In memory only: role credentials are never written (D15 keeps the vault for what lasts).
    if (!m_source->setAwsRoleCredentials(bedrockVendor(), *credentials)) {
        endStep(QStringLiteral("AWS's role credentials could not be held"));
        return;
    }
    endStep(QString());
}

void AwsSsoAccount::redeemRefreshToken(const QJsonObject& record) {
    m_redeemed = true;
    const auto registration = m_store->loadRecord(bedrockVendor(),
                                                  ModelCredentialKind::Registration);
    if (!registration || !registration->has_value()) {
        endStep(QString(kSignInAgain));
        return;
    }
    postJson(Stage::Refreshing,
             m_endpoints.oidc_origin + QStringLiteral("/token"),
             QJsonObject{
                 {QStringLiteral("clientId"), textField(**registration, "client_id")},
                 {QStringLiteral("clientSecret"), textField(**registration, "client_secret")},
                 {QStringLiteral("grantType"), QStringLiteral("refresh_token")},
                 {QStringLiteral("refreshToken"), textField(record, "refresh_token")},
             });
}

void AwsSsoAccount::onRefreshed(const ModelTransportResult& result) {
    const auto record = m_store->loadRecord(bedrockVendor(), ModelCredentialKind::OAuth);
    if (!record || !record->has_value()) {
        endStep(QString(kNotSignedIn));
        return;
    }
    if (result.outcome == ModelTransportOutcome::HttpError && chatGptGrantIsUnusable(result.body)) {
        const auto forgotten = forgetSignIn();
        endStep(forgotten ? QString(kSignInAgain) : forgotten.error());
        return;
    }
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        endStep(failureText(QStringLiteral("The AWS sign-in could not be refreshed"), result));
        return;
    }
    const auto token = parseDeviceCodeToken(result.body, DeviceCodeDialect::AwsSsoOidc);
    if (!token) {
        endStep(token.error());  // the record is kept
        return;
    }
    QJsonObject updated = **record;
    updated.insert(QStringLiteral("access_token"), token->access_token);
    if (!token->refresh_token.isEmpty()) {
        updated.insert(QStringLiteral("refresh_token"), token->refresh_token);
    }
    updated.insert(QStringLiteral("expires_at"),
                   static_cast<double>(nowMs() + (token->expires_in_secs * kMsPerSecond)));
    // The rotated refresh token is in the vault, read back, before the new access token is used.
    if (auto stored = storeVerified(ModelCredentialKind::OAuth, updated); !stored) {
        endStep(stored.error());
        return;
    }
    fetchRoleCredentials(token->access_token);
}

std::expected<void, QString> AwsSsoAccount::forgetSignIn() {
    m_source->clearAwsRoleCredentials(bedrockVendor());
    return m_store->vault().removeRecord(bedrockVendor(), ModelCredentialKind::OAuth);
}

std::expected<void, QString> AwsSsoAccount::storeVerified(ModelCredentialKind kind,
                                                          const QJsonObject& record) {
    auto saved = m_store->saveRecord(bedrockVendor(), kind, record);
    if (!saved) {
        return saved;
    }
    return m_store->vault().confirmOnDisk(bedrockVendor(), kind, record);
}

void AwsSsoAccount::refreshToken(const QString& vendor_id,
                                 QObject* context,
                                 std::function<void(const QString&)> done) {
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(
            this,
            [this, vendor_id, context, done = std::move(done)] {
                refreshToken(vendor_id, context, done);
            },
            Qt::QueuedConnection);
        return;
    }
    m_waiters.append({.context = QPointer<QObject>(context), .done = std::move(done)});
    if (isBusy()) {
        return;  // single flight: answered when the running step ends
    }
    QJsonObject saved;
    if (vendor_id != bedrockVendor() || !loadSavedToken(*m_store, &saved)) {
        m_refreshing = true;
        endStep(QString(kNotSignedIn));
        return;
    }
    if (auto read = readSettings(); !read) {
        m_refreshing = true;
        endStep(read.error());
        return;
    }
    m_refreshing = true;
    m_redeemed = false;
    if (msField(saved, "expires_at") > nowMs() + kModelTokenRefreshWindowMs) {
        fetchRoleCredentials(textField(saved, "access_token"));
    } else if (!textField(saved, "refresh_token").isEmpty()) {
        redeemRefreshToken(saved);
    } else {
        const auto forgotten = forgetSignIn();
        endStep(forgotten ? QString(kSignInAgain) : forgotten.error());
    }
}

std::expected<void, QString> AwsSsoAccount::resumeSavedSignIn() {
    if (isBusy()) {
        return std::unexpected(
            QStringLiteral("An AWS sign-in, refresh or sign-out is already running"));
    }
    const auto record = m_store->loadRecord(bedrockVendor(), ModelCredentialKind::OAuth);
    if (!record) {
        return std::unexpected(record.error());
    }
    if (!record->has_value()) {
        return {};
    }
    if (auto read = readSettings(); !read) {
        return read;
    }
    m_refreshing = false;
    m_redeemed = false;
    if (msField(**record, "expires_at") > nowMs() + kModelTokenRefreshWindowMs) {
        fetchRoleCredentials(textField(**record, "access_token"));
    } else {
        redeemRefreshToken(**record);
    }
    return {};
}

std::expected<void, QString> AwsSsoAccount::startSignOut() {
    if (isBusy()) {
        return std::unexpected(
            QStringLiteral("An AWS sign-in, refresh or sign-out is already running"));
    }
    const auto record = m_store->loadRecord(bedrockVendor(), ModelCredentialKind::OAuth);
    const bool settings = readSettings().has_value();
    if (!record || !record->has_value() || !settings) {
        // Nothing to tell AWS (or no way to reach it): forget what is held now.
        m_source->clearAwsRoleCredentials(bedrockVendor());
        auto removed = record && record->has_value()
                           ? m_store->vault().removeRecord(bedrockVendor(),
                                                           ModelCredentialKind::OAuth)
                           : std::expected<void, QString>();
        if (!removed) {
            return removed;
        }
        Q_EMIT signedOut(record && record->has_value()
                             ? QStringLiteral("AWS was not told: the AWS settings are not complete")
                             : QString());
        return {};
    }
    m_stage = Stage::SigningOut;
    ModelTransportRequest request;
    request.url = QUrl(m_endpoints.portal_origin + QStringLiteral("/logout"));
    request.headers = {{QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")}};
    request.credential_header = QByteArrayLiteral("x-amz-sso_bearer_token");
    request.credential_value = textField(**record, "access_token").toUtf8();
    request.credential_origin = m_endpoints.portal_origin;
    ModelTransportPolicy policy;
    policy.max_body_bytes = kAwsSsoAnswerMaxBytes;
    m_transport.start(request, policy);
    return {};
}

void AwsSsoAccount::endStep(const QString& error) {
    const bool refresh = std::exchange(m_refreshing, false);
    m_stage = Stage::Idle;
    if (!refresh) {
        Q_EMIT finished(error.isEmpty(),
                        error.isEmpty()
                            ? QStringLiteral("Signed in to AWS Bedrock with IAM Identity Center")
                            : error);
    }
    const QList<Waiter> waiters = std::exchange(m_waiters, {});
    for (const Waiter& waiter : waiters) {
        if (waiter.context) {
            QMetaObject::invokeMethod(
                waiter.context.data(),
                [done = waiter.done, error] { done(error); },
                Qt::QueuedConnection);
        }
    }
}

}  // namespace sak::ai
