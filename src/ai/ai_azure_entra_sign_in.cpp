// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_azure_entra_sign_in.h"

#include "sak/ai/ai_chatgpt_sign_in.h"
#include "sak/config_manager.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QThread>
#include <QUrl>

#include <exception>
#include <optional>
#include <tuple>
#include <utility>

namespace sak::ai {
namespace {

constexpr qint64 kMsPerSecond = 1000;
constexpr QLatin1StringView kEntraField("entra");
constexpr QLatin1StringView kDeviceCodePath("/oauth2/v2.0/devicecode");
constexpr QLatin1StringView kTokenPath("/oauth2/v2.0/token");
constexpr QLatin1StringView kOfflineAccess("offline_access");
constexpr QLatin1StringView kNotSignedIn("Not signed in to Azure OpenAI with Entra ID");
constexpr QLatin1StringView kSignInAgain(
    "Your Entra ID sign-in for Azure OpenAI has expired or was revoked; sign in with a code again");

[[nodiscard]] QString azureVendor() {
    return QString::fromLatin1(kAzureVendorId);
}

[[nodiscard]] qint64 nowMs() {
    return QDateTime::currentMSecsSinceEpoch();
}

}  // namespace

std::expected<AzureEntraSettings, QString> azureEntraSettings(const ModelVendorPreset& azure) {
    const QJsonObject entra = azure.row.value(kEntraField).toObject();
    AzureEntraSettings settings{
        .authority = entra.value(QStringLiteral("authority")).toString(),
        .scope = entra.value(QStringLiteral("scope")).toString(),
        .scope_alternative = entra.value(QStringLiteral("scope_alternative")).toString(),
    };
    const QUrl authority(settings.authority);
    if (!azure.auth_methods.contains(QStringLiteral("entra_device_code")) ||
        authority.scheme() != QLatin1StringView("https") || settings.scope.isEmpty()) {
        return std::unexpected(QStringLiteral("The Azure row names no Entra ID sign-in"));
    }
    return settings;
}

QString azureEntraClientIdFromConfig() {
    try {
        const ConfigManager& config = ConfigManager::instance();
        if (!config.isHealthy()) {
            return {};
        }
        const QString key = QString::fromLatin1(kAzureEntraClientIdKey);
        return config.contains(key) ? config.getValue(key).toString().trimmed() : QString();
    } catch (const std::exception&) {
        return {};  // no settings store: the route is not offered
    }
}

bool azureEntraOffered(const ModelVendorPreset& azure, const QString& client_id) {
    return !client_id.trimmed().isEmpty() && azureEntraSettings(azure).has_value();
}

DeviceCodeRequest azureEntraRequest(const AzureEntraSettings& settings, const QString& client_id) {
    return {
        .device_authorization_url = settings.authority + kDeviceCodePath,
        .token_url = settings.authority + kTokenPath,
        .client_id = client_id.trimmed(),
        .scope = settings.scope + QLatin1Char(' ') + kOfflineAccess,
        .dialect = DeviceCodeDialect::Rfc8628,
        .client_secret = QString(),
        .start_url = QString(),
    };
}

AzureEntraAccount::AzureEntraAccount(ModelCredentialStore* store,
                                     ModelCredentialSource* source,
                                     const ModelVendorPreset* azure,
                                     AzureEntraRoute route,
                                     QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_source(source)
    , m_azure(azure)
    , m_client_id(std::move(route.client_id))
    , m_settings(std::move(route.settings)) {
    connect(&m_device, &DeviceCodeSignIn::promptReady, this, &AzureEntraAccount::promptReady);
    connect(&m_device, &DeviceCodeSignIn::finished, this, &AzureEntraAccount::onSignedIn);
    connect(&m_refresh, &ModelTransport::finished, this, &AzureEntraAccount::onRefreshed);
}

AzureEntraAccount::~AzureEntraAccount() {
    m_device.cancel();
    m_refresh.cancel();
}

bool AzureEntraAccount::isBusy() const {
    return m_device.isRunning() || m_refreshing;
}

std::expected<void, QString> AzureEntraAccount::startSignIn() {
    if (m_store == nullptr || m_source == nullptr || m_azure == nullptr ||
        m_client_id.trimmed().isEmpty()) {
        return std::unexpected(
            QStringLiteral("Sign-in with a code for Azure OpenAI is not set up on this copy"));
    }
    if (isBusy()) {
        return std::unexpected(QStringLiteral("An Azure sign-in or refresh is already running"));
    }
    // The token is bound to the resource it was signed in for (the Azure resource setting).
    const auto origin = m_source->resolvedOrigin(*m_azure);
    if (!origin) {
        return std::unexpected(origin.error());
    }
    m_origin = *origin;
    return m_device.start(azureEntraRequest(m_settings, m_client_id));
}

void AzureEntraAccount::cancel() {
    m_device.cancel();
}

std::expected<void, QString> AzureEntraAccount::store(const QJsonObject& record) {
    auto saved = m_store->saveRecord(azureVendor(), ModelCredentialKind::OAuth, record);
    if (!saved) {
        return saved;
    }
    return m_store->vault().confirmOnDisk(azureVendor(), ModelCredentialKind::OAuth, record);
}

void AzureEntraAccount::onSignedIn(bool ok, const QString& message, const DeviceCodeToken& token) {
    if (!ok) {
        Q_EMIT finished(false, message);
        return;
    }
    const QJsonObject record{
        {QStringLiteral("access_token"), token.access_token},
        {QStringLiteral("refresh_token"), token.refresh_token},
        {
            QStringLiteral("expires_at"),
            static_cast<double>(nowMs() + (token.expires_in_secs * kMsPerSecond)),
        },
        {QStringLiteral("scope"), token.scope},
        {QStringLiteral("client_id"), m_client_id},
        {QStringLiteral("origin"), m_origin},
    };
    const auto stored = store(record);
    auto loaded = stored ? loadSavedSignIn() : stored;
    Q_EMIT finished(loaded.has_value(),
                    loaded ? QStringLiteral("Signed in to Azure OpenAI with Entra ID")
                           : loaded.error());
}

std::expected<void, QString> AzureEntraAccount::loadSavedSignIn() {
    const auto record = m_store->loadRecord(azureVendor(), ModelCredentialKind::OAuth);
    if (!record) {
        return std::unexpected(record.error());
    }
    if (!*record) {
        m_source->clearSignInToken(azureVendor());
        return {};
    }
    ModelSignInToken token;
    token.access_token = (*record)->value(QStringLiteral("access_token")).toString();
    token.expires_at_ms =
        static_cast<qint64>((*record)->value(QStringLiteral("expires_at")).toDouble());
    token.origin = (*record)->value(QStringLiteral("origin")).toString();
    if (!m_source->setSignInToken(azureVendor(), token)) {
        return std::unexpected(QStringLiteral("The vault's Azure sign-in is not readable"));
    }
    return {};
}

bool AzureEntraAccount::isSignedIn() const {
    const auto record = m_store->loadRecord(azureVendor(), ModelCredentialKind::OAuth);
    return record && record->has_value();
}

std::expected<void, QString> AzureEntraAccount::signOut() {
    auto removed = m_store->vault().removeRecord(azureVendor(), ModelCredentialKind::OAuth);
    m_source->clearSignInToken(azureVendor());
    return removed;
}

void AzureEntraAccount::refreshToken(const QString& vendor_id,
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
    if (m_refreshing) {
        return;  // single flight: answered when the running refresh ends
    }
    const auto record = m_store->loadRecord(azureVendor(), ModelCredentialKind::OAuth);
    const std::optional<QJsonObject> saved_record = record ? *record : std::nullopt;
    const QJsonObject saved = saved_record ? *saved_record : QJsonObject();
    if (vendor_id != azureVendor() || !saved_record) {
        finishRefresh(QString(kNotSignedIn));
        return;
    }
    if (static_cast<qint64>(saved.value(QStringLiteral("expires_at")).toDouble()) >
        nowMs() + kModelTokenRefreshWindowMs) {
        auto loaded = loadSavedSignIn();
        finishRefresh(loaded ? QString() : loaded.error());
        return;
    }
    m_refreshing = true;
    ModelTransportRequest request;
    request.url = QUrl(m_settings.authority + kTokenPath);
    request.body = formEncoded({
        {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
        {QStringLiteral("client_id"), m_client_id},
        {
            QStringLiteral("refresh_token"),
            saved.value(QStringLiteral("refresh_token")).toString(),
        },
        {QStringLiteral("scope"), m_settings.scope + QLatin1Char(' ') + kOfflineAccess},
    });
    request.headers = {
        {
            QByteArrayLiteral("Content-Type"),
            QByteArrayLiteral("application/x-www-form-urlencoded"),
        },
    };
    ModelTransportPolicy policy;
    policy.max_body_bytes = kDeviceCodeAnswerMaxBytes;
    m_refresh.start(request, policy);
}

void AzureEntraAccount::onRefreshed(const ModelTransportResult& result) {
    const auto record = m_store->loadRecord(azureVendor(), ModelCredentialKind::OAuth);
    const std::optional<QJsonObject> saved = record ? *record : std::nullopt;
    if (!saved) {
        finishRefresh(QString(kNotSignedIn));
        return;
    }
    if (result.outcome == ModelTransportOutcome::HttpError && chatGptGrantIsUnusable(result.body)) {
        std::ignore = signOut();
        finishRefresh(QString(kSignInAgain));
        return;
    }
    auto token = refreshedToken(result);
    if (!token) {
        finishRefresh(token.error());  // the record is kept
        return;
    }
    QJsonObject updated = *saved;
    updated.insert(QStringLiteral("access_token"), token->access_token);
    if (!token->refresh_token.isEmpty()) {
        updated.insert(QStringLiteral("refresh_token"), token->refresh_token);
    }
    updated.insert(QStringLiteral("expires_at"),
                   static_cast<double>(nowMs() + (token->expires_in_secs * kMsPerSecond)));
    // The rotated refresh token is in the vault, read back, before the new access token is used.
    const auto stored = store(updated);
    auto loaded = stored ? loadSavedSignIn() : stored;
    finishRefresh(loaded ? QString() : loaded.error());
}

std::expected<DeviceCodeToken, QString> AzureEntraAccount::refreshedToken(
    const ModelTransportResult& result) {
    if (result.outcome == ModelTransportOutcome::Succeeded) {
        return parseDeviceCodeToken(result.body);
    }
    return std::unexpected(
        QStringLiteral("The Azure sign-in could not be refreshed: %1")
            .arg(result.http_status != 0 ? QString::number(result.http_status) : result.error));
}

void AzureEntraAccount::finishRefresh(const QString& error) {
    m_refreshing = false;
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
