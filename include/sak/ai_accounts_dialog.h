// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_accounts_dialog.h
/// @brief The AI Accounts dialog: model providers, their keys, the key vault, local servers and
///        the per-chat cap (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 5, D8, D10, D15).
///
/// Every rule is in the headless seams it calls (ModelCredentialStore, ModelEndpointSettings,
/// confirmLocalModelToolCalling / setLocalModelContextWindow, load/saveChatSpendSettings); the
/// dialog keeps only its widgets and what it shows. Each refusal is shown in the dialog's notice
/// line as the seam wrote it. Opened by the chat (the provider list's "Accounts..." entry,
/// ModelProviderEntry::opens_accounts); it has no other entry point.

#include "sak/ai/ai_azure_entra_sign_in.h"
#include "sak/ai/ai_browser_launch.h"
#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_chatgpt_sign_in.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_user_facts.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_openrouter_sign_in.h"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSpinBox;
class QTableWidget;

namespace sak {

/// Where the dialog's settings live (the app folder's data/config by default).
struct AiAccountsDialogPaths {
    QString endpoints{ai::modelEndpointSettingsPath()};
    QString user_facts{ai::modelUserFactsPath()};
    QString chat_spend{ai::chatSpendSettingsPath()};
};

/// What the dialog works on: none of it owned, none of it null, each outliving the dialog.
struct AiAccountsDialogServices {
    const ai::ModelVendorRegistry* vendors{nullptr};
    ai::ModelCredentialStore* store{nullptr};
    ai::ModelCredentialSource* source{nullptr};
    ai::ModelPriceBook* book{nullptr};
    /// How a browser sign-in opens its page; empty means the system's (ai_browser_launch.h).
    ai::BrowserLaunchSeams browser;
    /// OpenRouter's sign-in addresses (a test points them at a fake).
    ai::OpenRouterSignInEndpoints openrouter;
    /// The ChatGPT plan's account (Sign in with ChatGPT), owned by the chat, which also hands it
    /// to its model clients as their token refresher; null: the plan's sign-in is not offered.
    ai::ChatGptPlanAccount* chatgpt{nullptr};
    /// Azure OpenAI's Entra ID sign-in with a code, owned by the chat, which makes it only while
    /// S.A.K.'s Entra client id is set (azureEntraOffered); null: the route is not offered.
    ai::AzureEntraAccount* azure_entra{nullptr};
};

class AiAccountsDialog : public QDialog {
    Q_OBJECT

public:
    explicit AiAccountsDialog(AiAccountsDialogServices services,
                              AiAccountsDialogPaths paths = AiAccountsDialogPaths(),
                              QWidget* parent = nullptr);

    /// The vendor whose row is selected; empty when none is.
    [[nodiscard]] QString selectedVendorId() const;
    /// Selects @p vendor_id's row (the chat opens the dialog on the provider it was choosing).
    void selectVendor(const QString& vendor_id);
    /// The last notice the dialog showed (a saved key, a refusal in the seam's words).
    [[nodiscard]] QString notice() const;

private:
    void buildUi();
    [[nodiscard]] QGroupBox* buildKeyGroup();
    [[nodiscard]] QGroupBox* buildVaultGroup();
    [[nodiscard]] QGroupBox* buildServerGroup();
    [[nodiscard]] QGroupBox* buildCapGroup();
    [[nodiscard]] QGroupBox* buildSignInGroup();
    /// The ChatGPT disclosure, its Continue and the unattended consent, in @p form.
    void buildChatGptRows(QFormLayout* form);
    /// The sign-in accounts' signals (the ChatGPT plan's, Azure's) to the dialog.
    void connectSignInAccounts();
    void refreshVendors();
    void refreshVault();
    void refreshSelection();
    void refreshPlainHttp();
    void showNotice(const QString& text);
    [[nodiscard]] const ai::ModelVendorPreset* selectedVendor() const;

    void saveKey();
    void signOut();
    void setPassphrase();
    void removePassphrase();
    void unlock();
    void resetVault();
    void confirmReset();
    void saveServer();
    void saveModelFacts();
    void saveCap();
    /// "Sign in with browser": the selected vendor's browser sign-in (OpenRouter), through its
    /// headless flow; the address is shown with Copy whether or not the browser opened.
    void startBrowserSignIn();
    void cancelBrowserSignIn();
    void copySignInAddress();
    void onBrowserSignInFinished(bool signed_in, const QString& message);
    void refreshSignIn();
    /// The disclosure, the unattended consent and Sign Out while the ChatGPT plan is selected.
    void refreshChatGptControls(bool plan, bool running);
    /// Sign in with ChatGPT: the disclosure's Continue (R-SIWC-7) starts the headless sign-in.
    void acceptChatGptDisclosure();
    void onChatGptFinished(bool ok, const QString& message);
    void setChatGptUnattendedConsent(bool allowed);
    [[nodiscard]] bool selectedIsChatGptPlan() const;
    /// Azure is selected and its sign-in with a code is offered.
    [[nodiscard]] bool selectedIsAzureCode() const;
    [[nodiscard]] bool signInRunning() const;
    void onAzurePrompt(const sak::ai::DeviceCodePrompt& prompt);

    const ai::ModelVendorRegistry* m_vendors{nullptr};
    ai::ModelCredentialStore* m_store{nullptr};
    ai::ModelCredentialSource* m_source{nullptr};
    ai::ModelPriceBook* m_book{nullptr};
    ai::BrowserLaunchSeams m_browser;
    ai::OpenRouterSignInEndpoints m_openrouter_endpoints;
    ai::OpenRouterSignIn* m_openrouter_sign_in{nullptr};
    ai::ChatGptPlanAccount* m_chatgpt{nullptr};
    ai::AzureEntraAccount* m_azure_entra{nullptr};
    AiAccountsDialogPaths m_paths;
    ai::ModelEndpointSettings m_endpoints;

    QTableWidget* m_vendor_table{nullptr};
    QLineEdit* m_key_edit{nullptr};
    QComboBox* m_place_combo{nullptr};
    QPushButton* m_save_key_button{nullptr};
    QPushButton* m_sign_out_button{nullptr};
    QLabel* m_vault_text{nullptr};
    QLineEdit* m_passphrase_edit{nullptr};
    QPushButton* m_set_passphrase_button{nullptr};
    QPushButton* m_remove_passphrase_button{nullptr};
    QPushButton* m_unlock_button{nullptr};
    QPushButton* m_reset_button{nullptr};
    QPushButton* m_confirm_reset_button{nullptr};
    QGroupBox* m_server_group{nullptr};
    QScrollArea* m_form_area{nullptr};
    QLineEdit* m_server_edit{nullptr};
    QLabel* m_plain_http_warning{nullptr};
    QCheckBox* m_plain_http_check{nullptr};
    QPushButton* m_save_server_button{nullptr};
    QLineEdit* m_local_model_edit{nullptr};
    QCheckBox* m_tool_calling_check{nullptr};
    QSpinBox* m_context_spin{nullptr};
    QPushButton* m_save_facts_button{nullptr};
    QDoubleSpinBox* m_cap_spin{nullptr};
    QCheckBox* m_no_cap_check{nullptr};
    QPushButton* m_save_cap_button{nullptr};
    QGroupBox* m_sign_in_group{nullptr};
    QPushButton* m_sign_in_button{nullptr};
    QLineEdit* m_sign_in_address{nullptr};
    QPushButton* m_copy_address_button{nullptr};
    QPushButton* m_cancel_sign_in_button{nullptr};
    QLabel* m_disclosure{nullptr};
    QPushButton* m_continue_button{nullptr};
    QCheckBox* m_unattended_consent_check{nullptr};
    QLabel* m_notice{nullptr};
};

}  // namespace sak
