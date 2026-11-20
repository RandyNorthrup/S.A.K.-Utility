// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_credential_source.h"

#include "sak/ai/ai_secret_redaction.h"

#include <QDateTime>
#include <QMutexLocker>

namespace sak::ai {

namespace {

/// The header a key travels in, by the vendor row's auth_header; empty for a scheme P1 does not
/// send.
QByteArray headerFor(ModelAuthHeader scheme) {
    switch (scheme) {
    case ModelAuthHeader::Bearer:
        return QByteArrayLiteral("Authorization");
    case ModelAuthHeader::ApiKey:
        return QByteArrayLiteral("api-key");
    case ModelAuthHeader::XGoogApiKey:
        return QByteArrayLiteral("x-goog-api-key");
    case ModelAuthHeader::XApiKey:
        return QByteArrayLiteral("x-api-key");
    case ModelAuthHeader::SigV4:
        return {};
    }
    return {};
}

}  // namespace

QString modelCredentialPlaceLabel(ModelCredentialPlace place) {
    switch (place) {
    case ModelCredentialPlace::Session:
        return QStringLiteral("session");

    case ModelCredentialPlace::Vault:
        return QStringLiteral("vault");
    case ModelCredentialPlace::None:
        break;
    }
    return {};
}

bool ModelCredentialSource::isUsableApiKey(const QString& api_key) noexcept {
    return api_key.trimmed().size() >= kModelApiKeyMinimumLength;
}

bool ModelCredentialSource::setApiKey(const QString& vendor_id,
                                      const QString& api_key,
                                      ModelCredentialPlace place,
                                      const QString& bound_origin) {
    const QString key = api_key.trimmed();
    if (vendor_id.trimmed().isEmpty() || !isUsableApiKey(key) ||
        place == ModelCredentialPlace::None) {
        return false;
    }
    registerSecretValue(key);  // redacted by value wherever it appears (F-L4-2)
    const QMutexLocker locker(&m_mutex);
    const QString previous = m_api_keys.value(vendor_id.trimmed()).key;
    if (!previous.isEmpty() && previous != key) {
        forgetSecretValue(previous);
    }
    m_api_keys.insert(vendor_id.trimmed(),
                      HeldKey{.key = key, .place = place, .bound_origin = bound_origin});
    return true;
}

void ModelCredentialSource::clear(const QString& vendor_id) {
    {
        const QMutexLocker locker(&m_mutex);
        const QString previous = m_api_keys.take(vendor_id.trimmed()).key;
        if (!previous.isEmpty()) {
            forgetSecretValue(previous);
        }
    }
    clearSignInToken(vendor_id);
    clearAwsRoleCredentials(vendor_id);
}

bool isChatGptPlanRoute(const ModelVendorPreset& vendor) {
    return vendor.auth_methods.contains(QStringLiteral("chatgpt_plan"));
}

bool ModelCredentialSource::setSignInToken(const QString& vendor_id,
                                           const ModelSignInToken& token) {
    if (token.access_token.trimmed().isEmpty() || token.origin.isEmpty()) {
        return false;
    }
    const QMutexLocker locker(&m_mutex);
    const QString previous = m_sign_in_tokens.value(vendor_id.trimmed()).access_token;
    if (!previous.isEmpty() && previous != token.access_token) {
        forgetSecretValue(previous);
    }
    registerSecretValue(token.access_token);
    m_sign_in_tokens.insert(vendor_id.trimmed(), token);
    return true;
}

void ModelCredentialSource::clearSignInToken(const QString& vendor_id) {
    const QMutexLocker locker(&m_mutex);
    const QString previous = m_sign_in_tokens.take(vendor_id.trimmed()).access_token;
    if (!previous.isEmpty()) {
        forgetSecretValue(previous);
    }
}

void ModelCredentialSource::clearSignInTokens() {
    const QMutexLocker locker(&m_mutex);
    for (const ModelSignInToken& token : std::as_const(m_sign_in_tokens)) {
        forgetSecretValue(token.access_token);
    }
    m_sign_in_tokens.clear();
}

bool ModelCredentialSource::setAwsRoleCredentials(const QString& vendor_id,
                                                  const ModelAwsRoleCredentials& credentials) {
    const AwsCredentials& keys = credentials.credentials;
    if (vendor_id.trimmed().isEmpty() || keys.access_key_id.isEmpty() ||
        keys.secret_access_key.isEmpty() || keys.session_token.isEmpty() ||
        credentials.origin.isEmpty()) {
        return false;
    }
    clearAwsRoleCredentials(vendor_id);
    registerSecretValue(keys.secret_access_key);
    registerSecretValue(keys.session_token);
    const QMutexLocker locker(&m_mutex);
    m_aws_role_credentials.insert(vendor_id.trimmed(), credentials);
    return true;
}

void ModelCredentialSource::clearAwsRoleCredentials(const QString& vendor_id) {
    const QMutexLocker locker(&m_mutex);
    const ModelAwsRoleCredentials previous = m_aws_role_credentials.take(vendor_id.trimmed());
    if (!previous.credentials.secret_access_key.isEmpty()) {
        forgetSecretValue(previous.credentials.secret_access_key);
        forgetSecretValue(previous.credentials.session_token);
    }
}

bool ModelCredentialSource::hasAwsRoleCredentials(const QString& vendor_id) const {
    const QMutexLocker locker(&m_mutex);
    return m_aws_role_credentials.contains(vendor_id.trimmed());
}

ModelEndpointSetting ModelCredentialSource::endpointSetting(const QString& vendor_id) const {
    const QMutexLocker locker(&m_mutex);
    return m_endpoints.setting(vendor_id);
}

bool ModelCredentialSource::hasSignInToken(const QString& vendor_id) const {
    const QMutexLocker locker(&m_mutex);
    return m_sign_in_tokens.contains(vendor_id.trimmed());
}

void ModelCredentialSource::setUnattendedConsent(const QString& vendor_id, bool allowed) {
    const QMutexLocker locker(&m_mutex);
    const auto found = m_sign_in_tokens.find(vendor_id.trimmed());
    if (found != m_sign_in_tokens.end()) {
        found->unattended_consent = allowed;
    }
}

std::expected<ModelCredential, QString> ModelCredentialSource::signInCredential(
    const ModelVendorPreset& vendor, const QString& origin, ModelCredentialCaller caller) const {
    if (isChatGptPlanRoute(vendor) && caller == ModelCredentialCaller::Other) {
        // R-SIWC-3: the plan powers S.A.K.'s own assistant only.
        return std::unexpected(
            QStringLiteral("The ChatGPT plan is used only for the assistant's own turns; nothing "
                           "else may use it"));
    }
    ModelSignInToken token;
    {
        const QMutexLocker locker(&m_mutex);
        token = m_sign_in_tokens.value(vendor.id);
    }
    if (token.access_token.isEmpty()) {
        return std::unexpected(QStringLiteral("Not signed in to %1").arg(vendor.label));
    }
    if (isChatGptPlanRoute(vendor) && caller == ModelCredentialCaller::UnattendedTurn &&
        !token.unattended_consent) {
        // R-SIWC-4: refused before anything is sent.
        return std::unexpected(QStringLiteral(
            "Unattended runs may not use your ChatGPT plan until you allow it in AI Accounts"));
    }
    if (token.origin != origin) {
        return std::unexpected(QStringLiteral("The %1 sign-in is for %2, not %3")
                                   .arg(vendor.label, token.origin, origin));
    }
    if (token.expires_at_ms <= QDateTime::currentMSecsSinceEpoch() + kModelTokenRefreshWindowMs) {
        return std::unexpected(QString::fromLatin1(kModelTokenNeedsRefresh));
    }
    ModelCredential credential;
    credential.origin = origin;
    credential.header = QByteArrayLiteral("Authorization");
    credential.value = QByteArrayLiteral("Bearer ") + token.access_token.toUtf8();
    return credential;
}

bool ModelCredentialSource::hasApiKey(const QString& vendor_id) const {
    const QMutexLocker locker(&m_mutex);
    return m_api_keys.contains(vendor_id.trimmed());
}

ModelCredentialPlace ModelCredentialSource::apiKeyPlace(const QString& vendor_id) const {
    const QMutexLocker locker(&m_mutex);
    const auto it = m_api_keys.constFind(vendor_id.trimmed());
    return it == m_api_keys.constEnd() ? ModelCredentialPlace::None : it->place;
}

QStringList ModelCredentialSource::vendorsWithKeysIn(ModelCredentialPlace place) const {
    const QMutexLocker locker(&m_mutex);
    QStringList vendors;
    for (auto it = m_api_keys.constBegin(); it != m_api_keys.constEnd(); ++it) {
        if (it->place == place) {
            vendors.append(it.key());
        }
    }
    return vendors;
}

std::expected<QString, QString> ModelCredentialSource::resolvedOrigin(
    const ModelVendorPreset& vendor) const {
    ModelEndpointSetting setting;
    {
        const QMutexLocker locker(&m_mutex);
        setting = m_endpoints.setting(vendor.id);
    }
    const std::expected<ModelEndpoint, QString> endpoint = resolveModelEndpoint(vendor, setting);
    if (!endpoint) {
        return std::unexpected(endpoint.error());
    }
    return endpoint->origin;
}

void ModelCredentialSource::setEndpointSettings(const ModelEndpointSettings& settings) {
    const QMutexLocker locker(&m_mutex);
    m_endpoints = settings;
}

std::expected<ModelCredential, QString> ModelCredentialSource::awsRoleCredential(
    const ModelVendorPreset& vendor, const ModelCredential& endpoint) const {
    ModelAwsRoleCredentials held;
    {
        const QMutexLocker locker(&m_mutex);
        held = m_aws_role_credentials.value(vendor.id);
    }
    if (held.credentials.access_key_id.isEmpty()) {
        return std::unexpected(QStringLiteral("Not signed in to %1").arg(vendor.label));
    }
    if (held.origin != endpoint.origin) {
        return std::unexpected(QStringLiteral("The %1 sign-in is for %2, not %3")
                                   .arg(vendor.label, held.origin, endpoint.origin));
    }
    if (held.expires_at_ms <= QDateTime::currentMSecsSinceEpoch() + kModelTokenRefreshWindowMs) {
        return std::unexpected(QString::fromLatin1(kModelTokenNeedsRefresh));
    }
    ModelCredential credential = endpoint;
    credential.aws_credentials = held.credentials;
    return credential;
}

std::expected<ModelCredential, QString> ModelCredentialSource::keylessCredential(
    const ModelVendorPreset& vendor,
    const ModelCredential& endpoint,
    ModelCredentialCaller caller) const {
    if (vendor.auth_header == ModelAuthHeader::SigV4) {
        // AWS Bedrock with no API key loaded: its IAM Identity Center role credentials.
        if (!vendor.auth_methods.contains(QStringLiteral("aws_sso_device_code"))) {
            return std::unexpected(QStringLiteral("No API key is loaded for %1").arg(vendor.label));
        }
        return awsRoleCredential(vendor, endpoint);
    }
    if (vendor.auth_methods.contains(QStringLiteral("entra_device_code")) &&
        hasSignInToken(vendor.id)) {
        // Azure signed in with Entra ID (device code) and no API key loaded: its Bearer token.
        return signInCredential(vendor, endpoint.origin, caller);
    }
    // A local server that needs no key (its row offers "none") is asked without one.
    if (vendor.auth_methods.contains(QStringLiteral("none"))) {
        return endpoint;
    }
    return std::unexpected(QStringLiteral("No API key is loaded for %1").arg(vendor.label));
}

std::expected<ModelCredential, QString> ModelCredentialSource::credentialFor(
    const ModelVendorPreset& vendor, ModelCredentialCaller caller) const {
    HeldKey held;
    ModelEndpointSetting setting;
    {
        const QMutexLocker locker(&m_mutex);
        held = m_api_keys.value(vendor.id);
        setting = m_endpoints.setting(vendor.id);
    }
    const QString& key = held.key;
    const std::expected<ModelEndpoint, QString> endpoint = resolveModelEndpoint(vendor, setting);
    if (!endpoint) {
        return std::unexpected(endpoint.error());
    }
    if (isChatGptPlanRoute(vendor)) {
        return signInCredential(vendor, endpoint->origin, caller);
    }
    ModelCredential credential;
    credential.origin = endpoint->origin;
    credential.plain_http_allowed = endpoint->plain_http_allowed;
    credential.deployment = endpoint->deployment;
    credential.aws_region = endpoint->aws_region;
    if (key.isEmpty()) {
        return keylessCredential(vendor, credential, caller);
    }
    // A key saved for one address is never sent to another (plan 4.3): a local server moved to a
    // new host or port needs its key saved again.
    if (!held.bound_origin.isEmpty() && held.bound_origin != endpoint->origin) {
        return std::unexpected(
            QStringLiteral("The %1 key was saved for %2, and the endpoint is now %3; save the key "
                           "again for the new address")
                .arg(vendor.label, held.bound_origin, endpoint->origin));
    }
    if (vendor.auth_header == ModelAuthHeader::SigV4 &&
        vendor.auth_methods.contains(QStringLiteral("bedrock_api_key"))) {
        // A Bedrock API key is a Bearer token (AWS: "Authorization: Bearer <key>"), not a key pair;
        // any other signed row has no key route, so its key is refused below.
        credential.header = QByteArrayLiteral("Authorization");
        credential.value = QByteArrayLiteral("Bearer ") + key.toUtf8();
        return credential;
    }
    const QByteArray header = headerFor(vendor.auth_header);
    if (header.isEmpty()) {
        return std::unexpected(
            QStringLiteral("%1's sign-in scheme is not available yet").arg(vendor.label));
    }
    credential.header = header;
    credential.value = vendor.auth_header == ModelAuthHeader::Bearer
                           ? QByteArrayLiteral("Bearer ") + key.toUtf8()
                           : key.toUtf8();
    return credential;
}

}  // namespace sak::ai
