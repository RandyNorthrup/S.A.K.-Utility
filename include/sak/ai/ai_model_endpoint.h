// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_endpoint.h
/// @brief Where a vendor's model requests go, and the plain-HTTP opt-in (owner decision D10).
///
/// A fixed vendor (OpenAI, Meta, ...) has one origin in its catalogue row. The others take it from
/// the technician's non-secret settings (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.3), kept in
/// data/config/ai_model_endpoints.json and never in the encrypted credential files: a local or
/// OpenAI-compatible server's address (LM Studio, Ollama, llama.cpp, vLLM), and Azure OpenAI's
/// resource and deployment.
///
/// Plain HTTP (plan 4.6a): HTTPS everywhere; plain http:// is used without asking only for a
/// loopback address (127.0.0.0/8, ::1). A LAN server needs the technician's opt-in for that
/// endpoint, stored with its exact origin (scheme://host:port); setting another host or port
/// clears it. Without it the endpoint resolves to a refusal and nothing -- no prompt and no key --
/// is sent; ModelTransport refuses the same request again on its own (plain_http_origin).
///
/// The UI is P3's: the accounts dialog shows plainHttpWarningText() when needsPlainHttpOptIn() is
/// true, and on the technician's tick calls allowPlainHttp() and saveModelEndpointSettings().

#include "sak/ai/ai_model_vendor.h"

#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>

#include <expected>

namespace sak::ai {

/// The endpoint one request goes to, resolved from the vendor row and the settings.
struct ModelEndpoint {
    /// scheme://host:port; the credential is bound to exactly this origin.
    QString origin;
    /// True only for a non-loopback http:// origin the technician allowed.
    bool plain_http_allowed{false};
    /// Azure OpenAI: the deployment name, which the request names as its model.
    QString deployment;
    /// AWS Bedrock: the region requests are signed for (the origin is that region's runtime).
    QString aws_region;
};

/// One vendor's settings. Every field is optional; what a vendor needs depends on its origin kind.
struct ModelEndpointSetting {
    /// A loopback or custom server's origin, normalised to scheme://host:port.
    QString url;
    QString azure_resource;
    QString azure_deployment;
    /// The one origin plain HTTP was allowed for; empty when none.
    QString plain_http_origin;
    /// AWS Bedrock (plan 4.3: non-secret settings live in data/config, never in the vault): the
    /// runtime's region, and IAM Identity Center's start URL, its own region, and the account and
    /// role whose short-lived credentials sign the requests.
    QString aws_region;
    QString aws_sso_start_url;
    QString aws_sso_region;
    QString aws_account_id;
    QString aws_role_name;
};

class ModelEndpointSettings {
public:
    [[nodiscard]] ModelEndpointSetting setting(const QString& vendor_id) const;

    /// Sets the server address of @p vendor_id. Only an http or https origin with a host and no
    /// user, path, query or fragment is taken. Another host, port or scheme than before clears
    /// the plain-HTTP opt-in.
    [[nodiscard]] std::expected<void, QString> setUrl(const QString& vendor_id, const QString& url);
    /// Sets Azure OpenAI's resource name (the <resource> of <resource>.openai.azure.com) and the
    /// deployment the requests name as their model.
    [[nodiscard]] std::expected<void, QString> setAzure(const QString& vendor_id,
                                                        const QString& resource,
                                                        const QString& deployment);
    /// Sets AWS Bedrock's region (e.g. us-east-1): requests go to
    /// https://bedrock-runtime.<region>.amazonaws.com and are signed for that region.
    [[nodiscard]] std::expected<void, QString> setAwsRegion(const QString& vendor_id,
                                                            const QString& region);
    /// Sets IAM Identity Center's settings: the https start URL of the AWS access portal, the
    /// Identity Center region, the 12-digit account id and the permission set's role name.
    [[nodiscard]] std::expected<void, QString> setAwsSso(const QString& vendor_id,
                                                         const QString& start_url,
                                                         const QString& sso_region,
                                                         const QString& account_id,
                                                         const QString& role_name);
    /// True when @p vendor_id's address is plain http:// to a non-loopback host that has no
    /// opt-in: P3 shows the warning and its checkbox then.
    [[nodiscard]] bool needsPlainHttpOptIn(const QString& vendor_id) const;
    /// The technician allowed unencrypted HTTP for @p vendor_id's current address, after the
    /// warning. Refused when the address is not plain http to another host.
    [[nodiscard]] std::expected<void, QString> allowPlainHttp(const QString& vendor_id);
    void revokePlainHttp(const QString& vendor_id);

    [[nodiscard]] QByteArray toJson() const;
    /// Reads what toJson() wrote. Refuses (never guesses) another format, an entry that is not an
    /// object, and an address or Azure setting setUrl() / setAzure() would refuse; a stored
    /// opt-in for any other origin than the entry's address is not honoured.
    [[nodiscard]] static std::expected<ModelEndpointSettings, QString> fromJson(
        const QByteArray& json);

private:
    QMap<QString, ModelEndpointSetting> m_settings;
};

/// data/config/ai_model_endpoints.json.
[[nodiscard]] QString modelEndpointSettingsPath();
/// The settings at @p path; empty settings when there is no such file.
[[nodiscard]] std::expected<ModelEndpointSettings, QString> loadModelEndpointSettings(
    const QString& path);
/// Writes @p settings to @p path through sak::no_follow (held folder, staged file, rename).
[[nodiscard]] std::expected<void, QString> saveModelEndpointSettings(
    const QString& path, const ModelEndpointSettings& settings);

/// The warning shown before the plain-HTTP opt-in for @p origin (plan 4.6a).
[[nodiscard]] QString plainHttpWarningText(const QString& origin);

/// Where @p vendor's requests go with @p setting, or why they may not go anywhere: a custom
/// server with no address, an Azure vendor without its resource or deployment, plain HTTP to
/// another host without the opt-in, an AWS vendor without its region, or an origin kind S.A.K.
/// does not resolve (GCP: Vertex is out of 0.10.0).
[[nodiscard]] std::expected<ModelEndpoint, QString> resolveModelEndpoint(
    const ModelVendorPreset& vendor, const ModelEndpointSetting& setting);

}  // namespace sak::ai
