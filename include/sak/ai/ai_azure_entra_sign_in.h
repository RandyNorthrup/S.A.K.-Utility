// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_azure_entra_sign_in.h
/// @brief Azure OpenAI by Entra ID device code (owner decisions D4 and D16; plan 4.8).
///
/// S.A.K.'s own Entra app registration (multitenant, a public client, no secret; the owner
/// registers it, plan 4.8) is named by its client id in the settings store, key
/// kAzureEntraClientIdKey ("ai/azure_entra_client_id", data/config/Utility.ini); while it is
/// empty the route is not offered (azureEntraOffered). The authority and the scope come from the
/// azure row's "entra" object: https://ai.azure.com/.default (the current v1 docs) is sent, and
/// https://cognitiveservices.azure.com/.default (older pages) is kept beside it as data until a
/// capture settles which one Azure accepts (plan 9 item 8). offline_access is always asked for.
///
/// The token is kept in the app folder's vault as the azure "oauth" record, bound to the Azure
/// resource's origin (owner ruling D15), and handed out as "Authorization: Bearer" whenever no
/// Azure API key is loaded. Refresh follows plan 4.3's rules (only when a request needs it, one at
/// a time, the rotated refresh token written before the new access token is used, an
/// invalid_grant answer clears the token). Sign out forgets the token: Entra has no revocation a
/// public client can call.

#include "sak/ai/ai_device_code_sign_in.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_vendor.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <expected>
#include <functional>

namespace sak::ai {

inline constexpr const char* kAzureVendorId = "azure";
inline constexpr const char* kAzureEntraClientIdKey = "ai/azure_entra_client_id";

/// The azure row's "entra" object.
struct AzureEntraSettings {
    QString authority;
    QString scope;
    /// The other documented scope, kept until a capture decides (plan 9 item 8); never sent.
    QString scope_alternative;
};

[[nodiscard]] std::expected<AzureEntraSettings, QString> azureEntraSettings(
    const ModelVendorPreset& azure);
/// The registered client id from the settings store; empty when unset or unreadable.
[[nodiscard]] QString azureEntraClientIdFromConfig();
/// True when the route may be offered: the row allows it and a client id is registered.
[[nodiscard]] bool azureEntraOffered(const ModelVendorPreset& azure, const QString& client_id);
/// The device-code request: the authority's devicecode and token endpoints, the scope plus
/// offline_access.
[[nodiscard]] DeviceCodeRequest azureEntraRequest(const AzureEntraSettings& settings,
                                                  const QString& client_id);

/// S.A.K.'s registration (its client id) and the row's Entra settings (or a test authority).
struct AzureEntraRoute {
    QString client_id;
    AzureEntraSettings settings;
};

class AzureEntraAccount
    : public QObject
    , public IModelTokenRefresher {
    Q_OBJECT

public:
    /// @p store and @p source must outlive the account; @p settings may name a test authority.
    AzureEntraAccount(ModelCredentialStore* store,
                      ModelCredentialSource* source,
                      const ModelVendorPreset* azure,
                      AzureEntraRoute route,
                      QObject* parent = nullptr);
    ~AzureEntraAccount() override;
    AzureEntraAccount(const AzureEntraAccount&) = delete;
    AzureEntraAccount& operator=(const AzureEntraAccount&) = delete;
    AzureEntraAccount(AzureEntraAccount&&) = delete;
    AzureEntraAccount& operator=(AzureEntraAccount&&) = delete;

    /// Starts the sign-in (promptReady, then finished). Refused without a client id, without the
    /// Azure resource setting, or while one runs.
    [[nodiscard]] std::expected<void, QString> startSignIn();
    void cancel();
    /// Forgets the token (the vault record and the source's copy).
    [[nodiscard]] std::expected<void, QString> signOut();
    /// Loads a saved sign-in from the open vault into the source; nothing when there is none.
    [[nodiscard]] std::expected<void, QString> loadSavedSignIn();
    [[nodiscard]] bool isSignedIn() const;
    [[nodiscard]] bool isBusy() const;

    void refreshToken(const QString& vendor_id,
                      QObject* context,
                      std::function<void(const QString&)> done) override;

Q_SIGNALS:
    void promptReady(const sak::ai::DeviceCodePrompt& prompt);
    void finished(bool ok, const QString& message);

private:
    struct Waiter {
        QPointer<QObject> context;
        std::function<void(const QString&)> done;
    };
    void onSignedIn(bool ok, const QString& message, const DeviceCodeToken& token);
    void onRefreshed(const ModelTransportResult& result);
    /// The refresh's token, or why there is none (the record is kept).
    [[nodiscard]] static std::expected<DeviceCodeToken, QString> refreshedToken(
        const ModelTransportResult& result);
    void finishRefresh(const QString& error);
    [[nodiscard]] std::expected<void, QString> store(const QJsonObject& record);

    ModelCredentialStore* m_store{nullptr};
    ModelCredentialSource* m_source{nullptr};
    const ModelVendorPreset* m_azure{nullptr};
    QString m_client_id;
    AzureEntraSettings m_settings;
    DeviceCodeSignIn m_device;
    ModelTransport m_refresh;
    QString m_origin;
    bool m_refreshing{false};
    QList<Waiter> m_waiters;
};

}  // namespace sak::ai
