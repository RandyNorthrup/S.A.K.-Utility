// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_endpoint.h"

#include "sak/ai/ai_model_transport.h"
#include "sak/app_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>

namespace sak::ai {

namespace {

constexpr int kSettingsFormatVersion = 1;
/// The settings file is a handful of short entries; anything near this is not ours.
constexpr qint64 kSettingsMaxBytes = qint64{64} * 1024;
constexpr auto kSettingsFileName = "ai_model_endpoints.json";

/// The entry for @p vendor_id, added empty when there is none yet.
ModelEndpointSetting& settingFor(QMap<QString, ModelEndpointSetting>& settings,
                                 const QString& vendor_id) {
    auto found = settings.find(vendor_id);
    if (found == settings.end()) {
        found = settings.insert(vendor_id, ModelEndpointSetting{});
    }
    return found.value();
}

constexpr auto kUrlField = "url";
constexpr auto kResourceField = "azure_resource";
constexpr auto kDeploymentField = "azure_deployment";
constexpr auto kPlainHttpField = "plain_http_origin";
constexpr auto kAwsRegionField = "aws_region";
constexpr auto kAwsSsoStartUrlField = "aws_sso_start_url";
constexpr auto kAwsSsoRegionField = "aws_sso_region";
constexpr auto kAwsAccountField = "aws_account_id";
constexpr auto kAwsRoleField = "aws_role_name";

/// AWS region names: us-east-1, eu-central-2, us-gov-west-1, ap-southeast-5 and the like.
const QRegularExpression& awsRegionPattern() {
    static const QRegularExpression kPattern(
        QStringLiteral("^[a-z]{2}(-gov|-iso[a-z]?)?-[a-z]+-[0-9]{1,2}$"));
    return kPattern;
}

/// An AWS account id: twelve digits.
const QRegularExpression& awsAccountPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[0-9]{12}$"));
    return kPattern;
}

/// An IAM role name (IAM's own rule: up to 64 of letters, digits and +=,.@_-).
const QRegularExpression& awsRolePattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[A-Za-z0-9+=,.@_-]{1,64}$"));
    return kPattern;
}

/// Azure resource names: letters, digits and inner hyphens, 2 to 64 characters.
const QRegularExpression& azureResourcePattern() {
    static const QRegularExpression kPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9-]{0,62}[A-Za-z0-9]$"));
    return kPattern;
}

/// Azure deployment names: letters, digits, dot, underscore and hyphen, up to 64 characters.
const QRegularExpression& azureDeploymentPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[A-Za-z0-9._-]{1,64}$"));
    return kPattern;
}

/// scheme://host[:port]: the port only when it is not the scheme's own, so a fixed vendor's
/// address stays the bytes it always was. ModelTransport::originOf compares two of these.
[[nodiscard]] QString baseOf(const QUrl& url) {
    QUrl base;
    base.setScheme(url.scheme().toLower());
    base.setHost(url.host().toLower());
    base.setPort(url.port());
    return base.toString(QUrl::FullyEncoded);
}

[[nodiscard]] bool isPlainHttpToAnotherHost(const QString& origin) {
    const QUrl url(origin);
    return url.scheme() == QLatin1String("http") && !ModelTransport::isLoopbackAddress(url.host());
}

/// The origin of an address the technician typed, or why it is not one.
std::expected<QString, QString> originOfAddress(const QString& text) {
    const QUrl url(text.trimmed(), QUrl::StrictMode);
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || url.host().isEmpty() ||
        (scheme != QLatin1String("http") && scheme != QLatin1String("https"))) {
        return std::unexpected(
            QStringLiteral("\"%1\" is not an http:// or https:// server address").arg(text));
    }
    const QString path = url.path();
    if (!url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() ||
        (!path.isEmpty() && path != QLatin1String("/"))) {
        return std::unexpected(
            QStringLiteral("A server address names only the scheme, host and port: \"%1\"")
                .arg(text));
    }
    return baseOf(url);
}

QString plainHttpRefusal(const QString& origin) {
    return QStringLiteral(
               "%1 is plain HTTP to another computer, and unencrypted HTTP has not been allowed "
               "for it; nothing was sent. Use https://, or allow unencrypted HTTP for this "
               "endpoint in its settings.")
        .arg(origin);
}

/// Loopback and custom vendors: the technician's address, or the row's default.
std::expected<ModelEndpoint, QString> addressEndpoint(const ModelVendorPreset& vendor,
                                                      const ModelEndpointSetting& setting) {
    const QString address = setting.url.isEmpty() ? vendor.origin_url : setting.url;
    if (address.isEmpty()) {
        return std::unexpected(QStringLiteral("Set the address of the %1 first").arg(vendor.label));
    }
    const std::expected<QString, QString> origin = originOfAddress(address);
    if (!origin) {
        return std::unexpected(origin.error());
    }
    ModelEndpoint endpoint;
    endpoint.origin = *origin;
    if (isPlainHttpToAnotherHost(*origin)) {
        if (setting.plain_http_origin != *origin) {
            return std::unexpected(plainHttpRefusal(*origin));
        }
        endpoint.plain_http_allowed = true;
    }
    return endpoint;
}

std::expected<ModelEndpoint, QString> azureEndpoint(const ModelVendorPreset& vendor,
                                                    const ModelEndpointSetting& setting) {
    if (!azureResourcePattern().match(setting.azure_resource).hasMatch() ||
        !azureDeploymentPattern().match(setting.azure_deployment).hasMatch()) {
        return std::unexpected(
            QStringLiteral("Set the %1 resource name and deployment first").arg(vendor.label));
    }
    ModelEndpoint endpoint;
    endpoint.origin = baseOf(
        QUrl(QStringLiteral("https://%1.openai.azure.com").arg(setting.azure_resource.toLower())));
    endpoint.deployment = setting.azure_deployment;
    return endpoint;
}

/// AWS Bedrock: the runtime of the technician's region.
std::expected<ModelEndpoint, QString> awsEndpoint(const ModelVendorPreset& vendor,
                                                  const ModelEndpointSetting& setting) {
    if (!awsRegionPattern().match(setting.aws_region).hasMatch()) {
        return std::unexpected(QStringLiteral("Set the %1 region first").arg(vendor.label));
    }
    ModelEndpoint endpoint;
    endpoint.origin =
        QStringLiteral("https://bedrock-runtime.%1.amazonaws.com").arg(setting.aws_region);
    endpoint.aws_region = setting.aws_region;
    return endpoint;
}

std::expected<QByteArray, QString> readBounded(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(file.errorString());
    }
    QByteArray bytes = file.read(kSettingsMaxBytes + 1);
    if (bytes.size() > kSettingsMaxBytes) {
        return std::unexpected(QStringLiteral("it is larger than %1 bytes").arg(kSettingsMaxBytes));
    }
    return bytes;
}

/// The AWS fields of one stored entry, through the same checks the setters make.
std::expected<void, QString> readAwsEntry(ModelEndpointSettings* settings,
                                          const QString& vendor_id,
                                          const QJsonObject& entry) {
    const QString region = entry.value(QLatin1StringView(kAwsRegionField)).toString();
    if (!region.isEmpty()) {
        if (auto set = settings->setAwsRegion(vendor_id, region); !set) {
            return set;
        }
    }
    const QString start_url = entry.value(QLatin1StringView(kAwsSsoStartUrlField)).toString();
    if (start_url.isEmpty()) {
        return {};
    }
    const auto field = [&entry](const char* name) {
        return entry.value(QLatin1StringView(name)).toString();
    };
    return settings->setAwsSso(vendor_id,
                               start_url,
                               field(kAwsSsoRegionField),
                               field(kAwsAccountField),
                               field(kAwsRoleField));
}

/// One stored entry, through the same checks the setters make.
std::expected<void, QString> readEntry(ModelEndpointSettings* settings,
                                       const QString& vendor_id,
                                       const QJsonObject& entry) {
    const QString url = entry.value(QLatin1StringView(kUrlField)).toString();
    if (!url.isEmpty()) {
        if (auto set = settings->setUrl(vendor_id, url); !set) {
            return set;
        }
    }
    const QString resource = entry.value(QLatin1StringView(kResourceField)).toString();
    const QString deployment = entry.value(QLatin1StringView(kDeploymentField)).toString();
    if (!resource.isEmpty() || !deployment.isEmpty()) {
        if (auto set = settings->setAzure(vendor_id, resource, deployment); !set) {
            return set;
        }
    }
    if (auto aws = readAwsEntry(settings, vendor_id, entry); !aws) {
        return aws;
    }
    // An opt-in is honoured only for the address it was given for (a hand edit that moved the
    // address keeps no opt-in).
    if (entry.value(QLatin1StringView(kPlainHttpField)).toString() ==
            settings->setting(vendor_id).url &&
        settings->needsPlainHttpOptIn(vendor_id)) {
        return settings->allowPlainHttp(vendor_id);
    }
    return {};
}

}  // namespace

ModelEndpointSetting ModelEndpointSettings::setting(const QString& vendor_id) const {
    return m_settings.value(vendor_id.trimmed());
}

std::expected<void, QString> ModelEndpointSettings::setUrl(const QString& vendor_id,
                                                           const QString& url) {
    const std::expected<QString, QString> origin = originOfAddress(url);
    if (!origin) {
        return std::unexpected(origin.error());
    }
    ModelEndpointSetting& entry = settingFor(m_settings, vendor_id.trimmed());
    if (entry.plain_http_origin != *origin) {
        entry.plain_http_origin.clear();  // another host or port: the opt-in does not carry over
    }
    entry.url = *origin;
    return {};
}

std::expected<void, QString> ModelEndpointSettings::setAzure(const QString& vendor_id,
                                                             const QString& resource,
                                                             const QString& deployment) {
    if (!azureResourcePattern().match(resource.trimmed()).hasMatch()) {
        return std::unexpected(
            QStringLiteral("\"%1\" is not an Azure resource name").arg(resource));
    }
    if (!azureDeploymentPattern().match(deployment.trimmed()).hasMatch()) {
        return std::unexpected(
            QStringLiteral("\"%1\" is not an Azure deployment name").arg(deployment));
    }
    ModelEndpointSetting& entry = settingFor(m_settings, vendor_id.trimmed());
    entry.azure_resource = resource.trimmed().toLower();
    entry.azure_deployment = deployment.trimmed();
    return {};
}

std::expected<void, QString> ModelEndpointSettings::setAwsRegion(const QString& vendor_id,
                                                                 const QString& region) {
    const QString name = region.trimmed().toLower();
    if (!awsRegionPattern().match(name).hasMatch()) {
        return std::unexpected(QStringLiteral("\"%1\" is not an AWS region").arg(region));
    }
    settingFor(m_settings, vendor_id.trimmed()).aws_region = name;
    return {};
}

std::expected<void, QString> ModelEndpointSettings::setAwsSso(const QString& vendor_id,
                                                              const QString& start_url,
                                                              const QString& sso_region,
                                                              const QString& account_id,
                                                              const QString& role_name) {
    const QUrl url(start_url.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host().isEmpty() ||
        !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) {
        return std::unexpected(
            QStringLiteral("\"%1\" is not an https:// AWS access portal address").arg(start_url));
    }
    const QString region = sso_region.trimmed().toLower();
    if (!awsRegionPattern().match(region).hasMatch()) {
        return std::unexpected(
            QStringLiteral("\"%1\" is not an IAM Identity Center region").arg(sso_region));
    }
    if (!awsAccountPattern().match(account_id.trimmed()).hasMatch()) {
        return std::unexpected(
            QStringLiteral("\"%1\" is not a 12-digit AWS account id").arg(account_id));
    }
    if (!awsRolePattern().match(role_name.trimmed()).hasMatch()) {
        return std::unexpected(QStringLiteral("\"%1\" is not an IAM role name").arg(role_name));
    }
    ModelEndpointSetting& entry = settingFor(m_settings, vendor_id.trimmed());
    entry.aws_sso_start_url = url.toString(QUrl::FullyEncoded);
    entry.aws_sso_region = region;
    entry.aws_account_id = account_id.trimmed();
    entry.aws_role_name = role_name.trimmed();
    return {};
}

bool ModelEndpointSettings::needsPlainHttpOptIn(const QString& vendor_id) const {
    const ModelEndpointSetting entry = setting(vendor_id);
    return !entry.url.isEmpty() && isPlainHttpToAnotherHost(entry.url) &&
           entry.plain_http_origin != entry.url;
}

std::expected<void, QString> ModelEndpointSettings::allowPlainHttp(const QString& vendor_id) {
    const ModelEndpointSetting entry = setting(vendor_id);
    if (entry.url.isEmpty() || !isPlainHttpToAnotherHost(entry.url)) {
        return std::unexpected(
            QStringLiteral("Only a plain http:// address on another computer needs this"));
    }
    settingFor(m_settings, vendor_id.trimmed()).plain_http_origin = entry.url;
    return {};
}

void ModelEndpointSettings::revokePlainHttp(const QString& vendor_id) {
    const QString id = vendor_id.trimmed();
    if (const auto found = m_settings.find(id); found != m_settings.end()) {
        found->plain_http_origin.clear();
    }
}

QByteArray ModelEndpointSettings::toJson() const {
    QJsonObject endpoints;
    for (auto it = m_settings.constBegin(); it != m_settings.constEnd(); ++it) {
        QJsonObject entry;
        const auto put = [&entry](const char* name, const QString& value) {
            if (!value.isEmpty()) {
                entry.insert(QLatin1StringView(name), value);
            }
        };
        put(kUrlField, it->url);
        put(kResourceField, it->azure_resource);
        put(kDeploymentField, it->azure_deployment);
        put(kPlainHttpField, it->plain_http_origin);
        put(kAwsRegionField, it->aws_region);
        put(kAwsSsoStartUrlField, it->aws_sso_start_url);
        put(kAwsSsoRegionField, it->aws_sso_region);
        put(kAwsAccountField, it->aws_account_id);
        put(kAwsRoleField, it->aws_role_name);
        endpoints.insert(it.key(), entry);
    }
    const QJsonObject root{
        {QStringLiteral("format_version"), kSettingsFormatVersion},
        {QStringLiteral("endpoints"), endpoints},
    };
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

std::expected<ModelEndpointSettings, QString> ModelEndpointSettings::fromJson(
    const QByteArray& json) {
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    const QJsonObject root = doc.object();
    if (!doc.isObject() ||
        root.value(QStringLiteral("format_version")).toInt(-1) != kSettingsFormatVersion) {
        return std::unexpected(
            QStringLiteral("it is not version %1 endpoint settings").arg(kSettingsFormatVersion));
    }
    ModelEndpointSettings settings;
    const QJsonObject endpoints = root.value(QStringLiteral("endpoints")).toObject();
    for (auto it = endpoints.constBegin(); it != endpoints.constEnd(); ++it) {
        if (!it.value().isObject()) {
            return std::unexpected(
                QStringLiteral("the entry for %1 is not an object").arg(it.key()));
        }
        if (auto read = readEntry(&settings, it.key(), it.value().toObject()); !read) {
            return std::unexpected(QStringLiteral("%1: %2").arg(it.key(), read.error()));
        }
    }
    return settings;
}

QString modelEndpointSettingsPath() {
    return QDir(sak::app_paths::configDirectory()).filePath(QString::fromLatin1(kSettingsFileName));
}

std::expected<ModelEndpointSettings, QString> loadModelEndpointSettings(const QString& path) {
    if (!QFileInfo::exists(path)) {
        return ModelEndpointSettings{};
    }
    const std::expected<QByteArray, QString> bytes = readBounded(path);
    std::expected<ModelEndpointSettings, QString> settings =
        bytes ? ModelEndpointSettings::fromJson(*bytes)
              : std::expected<ModelEndpointSettings, QString>(std::unexpected(bytes.error()));
    if (!settings) {
        return std::unexpected(QStringLiteral("The model endpoint settings %1 were not used: %2")
                                   .arg(path, settings.error()));
    }
    return settings;
}

std::expected<void, QString> saveModelEndpointSettings(const QString& path,
                                                       const ModelEndpointSettings& settings) {
    const auto folder = sak::app_paths::holdFolder(QFileInfo(path).absolutePath(), true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return sak::app_paths::saveFile(path, settings.toJson());
}

QString plainHttpWarningText(const QString& origin) {
    return QStringLiteral(
               "%1 is not encrypted. The prompts, the customer data in them and any API key will "
               "cross the network as plain text, readable by anyone on it. Allow unencrypted "
               "HTTP only for a server on a network you trust.")
        .arg(origin);
}

std::expected<ModelEndpoint, QString> resolveModelEndpoint(const ModelVendorPreset& vendor,
                                                           const ModelEndpointSetting& setting) {
    switch (vendor.origin_kind) {
    case ModelOriginKind::Fixed: {
        ModelEndpoint endpoint;
        endpoint.origin = vendor.origin_url;
        return endpoint;
    }
    case ModelOriginKind::Loopback:
    case ModelOriginKind::Custom:
        return addressEndpoint(vendor, setting);
    case ModelOriginKind::AzureResource:
        return azureEndpoint(vendor, setting);
    case ModelOriginKind::AwsRegion:
        return awsEndpoint(vendor, setting);
    case ModelOriginKind::GcpProject:
        break;
    }
    return std::unexpected(
        QStringLiteral("%1's endpoint setting is not available yet").arg(vendor.label));
}

}  // namespace sak::ai
