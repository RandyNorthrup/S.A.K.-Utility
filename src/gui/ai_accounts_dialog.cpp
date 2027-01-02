// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_accounts_dialog.h"

#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_model_picker.h"
#include "sak/screen_fit.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <cmath>
#include <utility>

namespace sak {

namespace {

constexpr int kDialogMinWidth = 640;
constexpr int kDialogMinHeight = 560;
constexpr int kVendorColumn = 0;
constexpr int kStateColumn = 1;
constexpr int kVendorColumns = 2;
constexpr int kCapDecimals = 2;
constexpr double kCapMaximumUsd = 1000.0;
constexpr double kCapStepUsd = 0.25;
constexpr int kContextMaximumTokens = 4'000'000;
constexpr int kContextStepTokens = 1024;
constexpr int kVendorIdRole = Qt::UserRole;
/// Providers the list always shows whole; it takes what height the dialog has to spare.
constexpr int kVendorRowsShown = 5;

QPushButton* makeButton(const QString& text, const QString& style, QWidget* parent) {
    auto* button = new QPushButton(text, parent);
    button->setStyleSheet(style);
    button->setAccessibleName(text);
    return button;
}

QLineEdit* makeEdit(const QString& name, QWidget* parent, bool secret) {
    auto* edit = new QLineEdit(parent);
    edit->setAccessibleName(name);
    if (secret) {
        edit->setEchoMode(QLineEdit::Password);
    }
    return edit;
}

/// @p button at its own width at the left, as the buttons of the other groups stand.
QHBoxLayout* buttonRow(QPushButton* button) {
    auto* row = new QHBoxLayout();
    row->addWidget(button);
    row->addStretch();
    return row;
}

bool takesServerAddress(const ai::ModelVendorPreset& vendor) {
    return vendor.origin_kind == ai::ModelOriginKind::Loopback ||
           vendor.origin_kind == ai::ModelOriginKind::Custom;
}

}  // namespace

AiAccountsDialog::AiAccountsDialog(AiAccountsDialogServices services,
                                   AiAccountsDialogPaths paths,
                                   QWidget* parent)
    : QDialog(parent)
    , m_vendors(services.vendors)
    , m_store(services.store)
    , m_source(services.source)
    , m_book(services.book)
    , m_browser(services.browser.is_elevated ? std::move(services.browser)
                                             : ai::systemBrowserLaunchSeams())
    , m_openrouter_endpoints(std::move(services.openrouter))
    , m_chatgpt(services.chatgpt)
    , m_azure_entra(services.azure_entra)
    , m_paths(std::move(paths)) {
    setWindowTitle(tr("AI Accounts"));
    setMinimumSize(kDialogMinWidth, kDialogMinHeight);
    buildUi();
    // With the largest group still in it, before refreshSelection takes that out.
    ui::fitScrollingDialog(*this, *m_form_area, ui::roomForWindowHeight(*this));
    if (auto endpoints = ai::loadModelEndpointSettings(m_paths.endpoints); endpoints) {
        m_endpoints = *endpoints;
    } else {
        showNotice(endpoints.error());
    }
    refreshVendors();
    refreshVault();
    if (const auto cap = ai::loadChatSpendSettings(m_paths.chat_spend); cap) {
        m_no_cap_check->setChecked(!cap->cap.has_value());
        m_cap_spin->setValue(static_cast<double>(cap->cap.value_or(ai::kDefaultChatCapPicoUsd)) /
                             static_cast<double>(ai::kPicoUsdPerUsd));
    } else {
        showNotice(cap.error());
    }
    refreshSelection();
}

void AiAccountsDialog::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(ui::kSpacingDefault);
    layout->setContentsMargins(
        ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge);

    // The list and the groups scroll, and the notice and Close stay below them. Together they
    // asked for 880 px: on a 1600x900 screen Save Cap's group was cut and Close was under the
    // taskbar, and the list showed one provider (screen check, 2027-01-01).
    m_form_area = new QScrollArea(this);
    m_form_area->setObjectName(QStringLiteral("aiAccountsForm"));
    m_form_area->setWidgetResizable(true);
    m_form_area->setFrameShape(QFrame::NoFrame);
    m_form_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* form = new QWidget(m_form_area);
    auto* form_layout = new QVBoxLayout(form);
    form_layout->setSpacing(ui::kSpacingDefault);
    form_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);

    m_vendor_table = new QTableWidget(0, kVendorColumns, this);
    m_vendor_table->setObjectName(QStringLiteral("aiAccountsVendors"));
    m_vendor_table->setAccessibleName(tr("Model providers"));
    m_vendor_table->setHorizontalHeaderLabels({tr("Provider"), tr("Status")});
    m_vendor_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_vendor_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_vendor_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_vendor_table->horizontalHeader()->setStretchLastSection(true);
    m_vendor_table->verticalHeader()->setVisible(false);
    connect(m_vendor_table, &QTableWidget::itemSelectionChanged, this, [this] {
        refreshSelection();
    });
    m_vendor_table->ensurePolished();
    m_vendor_table->setMinimumHeight(
        m_vendor_table->horizontalHeader()->sizeHint().height() +
        (kVendorRowsShown * m_vendor_table->verticalHeader()->defaultSectionSize()) +
        ui::kSpacingDefault);  // the frame and the theme's padding in it
    form_layout->addWidget(m_vendor_table, 1);
    form_layout->addWidget(buildKeyGroup());
    form_layout->addWidget(buildSignInGroup());
    form_layout->addWidget(buildServerGroup());
    form_layout->addWidget(buildVaultGroup());
    form_layout->addWidget(buildCapGroup());
    m_form_area->setWidget(form);
    layout->addWidget(m_form_area, 1);

    m_notice = new QLabel(this);
    m_notice->setObjectName(QStringLiteral("aiAccountsNotice"));
    m_notice->setAccessibleName(tr("Accounts notice"));
    m_notice->setWordWrap(true);
    layout->addWidget(m_notice);

    auto* close = makeButton(tr("Close"), ui::kSecondaryButtonStyle, this);
    close->setDefault(true);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    auto* row = new QHBoxLayout();
    row->addStretch();
    row->addWidget(close);
    layout->addLayout(row);
}

QGroupBox* AiAccountsDialog::buildKeyGroup() {
    auto* group = new QGroupBox(tr("API key"), this);
    auto* form = new QFormLayout(group);
    useGroupBoxPadding(form);
    m_key_edit = makeEdit(tr("API key"), group, true);
    m_key_edit->setObjectName(QStringLiteral("aiAccountsKey"));
    form->addRow(tr("Key"), m_key_edit);
    m_place_combo = new QComboBox(group);
    m_place_combo->setObjectName(QStringLiteral("aiAccountsPlace"));
    m_place_combo->setAccessibleName(tr("Where the key is kept"));
    m_place_combo->addItem(tr("Key vault (travels with the drive)"),
                           static_cast<int>(ai::ModelCredentialPlace::Vault));
    m_place_combo->addItem(tr("This session only"),
                           static_cast<int>(ai::ModelCredentialPlace::Session));
    form->addRow(tr("Keep it in"), m_place_combo);
    m_save_key_button = makeButton(tr("Save Key"), ui::kPrimaryButtonStyle, group);
    m_save_key_button->setObjectName(QStringLiteral("aiAccountsSaveKey"));
    m_sign_out_button = makeButton(tr("Sign Out"), ui::kSecondaryButtonStyle, group);
    m_sign_out_button->setObjectName(QStringLiteral("aiAccountsSignOut"));
    connect(m_save_key_button, &QPushButton::clicked, this, &AiAccountsDialog::saveKey);
    connect(m_sign_out_button, &QPushButton::clicked, this, &AiAccountsDialog::signOut);
    auto* buttons = new QHBoxLayout();
    buttons->addWidget(m_save_key_button);
    buttons->addWidget(m_sign_out_button);
    buttons->addStretch();
    form->addRow(buttons);
    return group;
}

QGroupBox* AiAccountsDialog::buildSignInGroup() {
    m_sign_in_group = new QGroupBox(tr("Browser sign-in"), this);
    auto* form = new QFormLayout(m_sign_in_group);
    useGroupBoxPadding(form);
    m_sign_in_button =
        makeButton(tr("Sign in with browser"), ui::kPrimaryButtonStyle, m_sign_in_group);
    m_sign_in_button->setObjectName(QStringLiteral("aiAccountsSignIn"));
    m_cancel_sign_in_button = makeButton(tr("Cancel"), ui::kSecondaryButtonStyle, m_sign_in_group);
    m_cancel_sign_in_button->setObjectName(QStringLiteral("aiAccountsCancelSignIn"));
    connect(m_sign_in_button, &QPushButton::clicked, this, &AiAccountsDialog::startBrowserSignIn);
    connect(m_cancel_sign_in_button,
            &QPushButton::clicked,
            this,
            &AiAccountsDialog::cancelBrowserSignIn);
    auto* buttons = new QHBoxLayout();
    buttons->addWidget(m_sign_in_button);
    buttons->addWidget(m_cancel_sign_in_button);
    buttons->addStretch();
    form->addRow(buttons);
    m_sign_in_address = makeEdit(tr("Sign-in address"), m_sign_in_group, false);
    m_sign_in_address->setObjectName(QStringLiteral("aiAccountsSignInAddress"));
    m_sign_in_address->setReadOnly(true);
    m_copy_address_button = makeButton(tr("Copy"), ui::kSecondaryButtonStyle, m_sign_in_group);
    m_copy_address_button->setObjectName(QStringLiteral("aiAccountsCopySignInAddress"));
    connect(
        m_copy_address_button, &QPushButton::clicked, this, &AiAccountsDialog::copySignInAddress);
    auto* address = new QHBoxLayout();
    address->addWidget(m_sign_in_address, 1);
    address->addWidget(m_copy_address_button);
    form->addRow(tr("Address"), address);
    buildChatGptRows(form);
    connectSignInAccounts();
    return m_sign_in_group;
}

void AiAccountsDialog::buildChatGptRows(QFormLayout* form) {
    // Sign in with ChatGPT shows what is sent and kept before anything starts (R-SIWC-7).
    m_disclosure = new QLabel(QString::fromLatin1(ai::kChatGptSignInDisclosure), m_sign_in_group);
    m_disclosure->setObjectName(QStringLiteral("aiAccountsChatGptDisclosure"));
    m_disclosure->setAccessibleName(tr("What Sign in with ChatGPT sends and keeps"));
    m_disclosure->setWordWrap(true);
    form->addRow(m_disclosure);
    m_continue_button = makeButton(tr("Continue"), ui::kPrimaryButtonStyle, m_sign_in_group);
    m_continue_button->setObjectName(QStringLiteral("aiAccountsChatGptContinue"));
    connect(
        m_continue_button, &QPushButton::clicked, this, &AiAccountsDialog::acceptChatGptDisclosure);
    form->addRow(buttonRow(m_continue_button));
    m_unattended_consent_check =
        new QCheckBox(QString::fromLatin1(ai::kChatGptUnattendedConsentQuestion), m_sign_in_group);
    m_unattended_consent_check->setObjectName(QStringLiteral("aiAccountsChatGptUnattended"));
    m_unattended_consent_check->setAccessibleName(tr("Unattended runs may use the ChatGPT plan"));
    connect(m_unattended_consent_check,
            &QCheckBox::clicked,
            this,
            &AiAccountsDialog::setChatGptUnattendedConsent);
    form->addRow(m_unattended_consent_check);
}

void AiAccountsDialog::connectSignInAccounts() {
    if (m_chatgpt != nullptr) {
        connect(m_chatgpt,
                &ai::ChatGptPlanAccount::signInUrlReady,
                this,
                [this](const QUrl& url, const QString& browser_error) {
                    m_sign_in_address->setText(url.toString(QUrl::FullyEncoded));
                    showNotice(browser_error.isEmpty()
                                   ? tr("Finish signing in to ChatGPT in the browser.")
                                   : browser_error);
                    refreshSignIn();
                });
        connect(m_chatgpt,
                &ai::ChatGptPlanAccount::finished,
                this,
                &AiAccountsDialog::onChatGptFinished);
    }
    if (m_azure_entra != nullptr) {
        connect(m_azure_entra,
                &ai::AzureEntraAccount::promptReady,
                this,
                &AiAccountsDialog::onAzurePrompt);
        connect(m_azure_entra,
                &ai::AzureEntraAccount::finished,
                this,
                &AiAccountsDialog::onChatGptFinished);
    }
}

QGroupBox* AiAccountsDialog::buildVaultGroup() {
    auto* group = new QGroupBox(tr("Key vault"), this);
    auto* box = new QVBoxLayout(group);
    useGroupBoxPadding(box);
    m_vault_text = new QLabel(group);
    m_vault_text->setObjectName(QStringLiteral("aiAccountsVaultText"));
    m_vault_text->setAccessibleName(tr("Key vault state"));
    m_vault_text->setWordWrap(true);
    box->addWidget(m_vault_text);
    m_passphrase_edit = makeEdit(tr("Vault passphrase"), group, true);
    m_passphrase_edit->setObjectName(QStringLiteral("aiAccountsPassphrase"));
    box->addWidget(m_passphrase_edit);
    m_set_passphrase_button = makeButton(tr("Set Passphrase"), ui::kSecondaryButtonStyle, group);
    m_set_passphrase_button->setObjectName(QStringLiteral("aiAccountsSetPassphrase"));
    m_remove_passphrase_button =
        makeButton(tr("Remove Passphrase"), ui::kSecondaryButtonStyle, group);
    m_remove_passphrase_button->setObjectName(QStringLiteral("aiAccountsRemovePassphrase"));
    m_unlock_button = makeButton(tr("Unlock"), ui::kPrimaryButtonStyle, group);
    m_unlock_button->setObjectName(QStringLiteral("aiAccountsUnlock"));
    m_reset_button = makeButton(tr("Reset Vault"), ui::kDangerButtonStyle, group);
    m_reset_button->setObjectName(QStringLiteral("aiAccountsReset"));
    m_confirm_reset_button =
        makeButton(tr("Delete Every Saved Key"), ui::kDangerButtonStyle, group);
    m_confirm_reset_button->setObjectName(QStringLiteral("aiAccountsConfirmReset"));
    m_confirm_reset_button->setVisible(false);
    connect(m_set_passphrase_button, &QPushButton::clicked, this, &AiAccountsDialog::setPassphrase);
    connect(m_remove_passphrase_button,
            &QPushButton::clicked,
            this,
            &AiAccountsDialog::removePassphrase);
    connect(m_unlock_button, &QPushButton::clicked, this, &AiAccountsDialog::unlock);
    connect(m_reset_button, &QPushButton::clicked, this, &AiAccountsDialog::resetVault);
    connect(m_confirm_reset_button, &QPushButton::clicked, this, &AiAccountsDialog::confirmReset);
    auto* buttons = new QHBoxLayout();
    for (QPushButton* button : {
             m_set_passphrase_button,
             m_remove_passphrase_button,
             m_unlock_button,
             m_reset_button,
             m_confirm_reset_button,
         }) {
        buttons->addWidget(button);
    }
    buttons->addStretch();
    box->addLayout(buttons);
    return group;
}

QGroupBox* AiAccountsDialog::buildServerGroup() {
    m_server_group = new QGroupBox(tr("Local server"), this);
    auto* form = new QFormLayout(m_server_group);
    useGroupBoxPadding(form);
    m_server_edit = makeEdit(tr("Server address"), m_server_group, false);
    m_server_edit->setObjectName(QStringLiteral("aiAccountsServer"));
    connect(m_server_edit, &QLineEdit::textChanged, this, [this] { refreshPlainHttp(); });
    form->addRow(tr("Address"), m_server_edit);
    m_plain_http_warning = new QLabel(m_server_group);
    m_plain_http_warning->setObjectName(QStringLiteral("aiAccountsPlainHttpWarning"));
    m_plain_http_warning->setAccessibleName(tr("Unencrypted HTTP warning"));
    m_plain_http_warning->setWordWrap(true);
    form->addRow(m_plain_http_warning);
    m_plain_http_check = new QCheckBox(tr("Allow unencrypted HTTP to this server"), m_server_group);
    m_plain_http_check->setObjectName(QStringLiteral("aiAccountsPlainHttp"));
    m_plain_http_check->setAccessibleName(m_plain_http_check->text());
    form->addRow(m_plain_http_check);
    m_save_server_button =
        makeButton(tr("Save Address"), ui::kSecondaryButtonStyle, m_server_group);
    m_save_server_button->setObjectName(QStringLiteral("aiAccountsSaveServer"));
    connect(m_save_server_button, &QPushButton::clicked, this, &AiAccountsDialog::saveServer);
    form->addRow(buttonRow(m_save_server_button));

    m_local_model_edit = makeEdit(tr("Local model"), m_server_group, false);
    m_local_model_edit->setObjectName(QStringLiteral("aiAccountsLocalModel"));
    form->addRow(tr("Model"), m_local_model_edit);
    m_tool_calling_check = new QCheckBox(tr("This model calls tools"), m_server_group);
    m_tool_calling_check->setObjectName(QStringLiteral("aiAccountsToolCalling"));
    m_tool_calling_check->setAccessibleName(m_tool_calling_check->text());
    form->addRow(m_tool_calling_check);
    m_context_spin = new QSpinBox(m_server_group);
    m_context_spin->setObjectName(QStringLiteral("aiAccountsContext"));
    m_context_spin->setAccessibleName(tr("Context window in tokens"));
    m_context_spin->setRange(0, kContextMaximumTokens);
    m_context_spin->setSingleStep(kContextStepTokens);
    m_context_spin->setSpecialValueText(tr("Not set"));
    form->addRow(tr("Context window (tokens)"), m_context_spin);
    m_save_facts_button =
        makeButton(tr("Save Model Facts"), ui::kSecondaryButtonStyle, m_server_group);
    m_save_facts_button->setObjectName(QStringLiteral("aiAccountsSaveFacts"));
    connect(m_save_facts_button, &QPushButton::clicked, this, &AiAccountsDialog::saveModelFacts);
    form->addRow(buttonRow(m_save_facts_button));
    return m_server_group;
}

QGroupBox* AiAccountsDialog::buildCapGroup() {
    auto* group = new QGroupBox(tr("Spending cap per chat"), this);
    auto* row = new QHBoxLayout(group);
    useGroupBoxPadding(row);
    m_cap_spin = new QDoubleSpinBox(group);
    m_cap_spin->setObjectName(QStringLiteral("aiAccountsCap"));
    m_cap_spin->setAccessibleName(tr("Spending cap per chat in dollars"));
    m_cap_spin->setPrefix(QStringLiteral("$"));
    m_cap_spin->setDecimals(kCapDecimals);
    m_cap_spin->setRange(kCapStepUsd, kCapMaximumUsd);
    m_cap_spin->setSingleStep(kCapStepUsd);
    m_no_cap_check = new QCheckBox(tr("No cap"), group);
    m_no_cap_check->setObjectName(QStringLiteral("aiAccountsNoCap"));
    m_no_cap_check->setAccessibleName(tr("No spending cap"));
    connect(m_no_cap_check, &QCheckBox::toggled, m_cap_spin, &QWidget::setDisabled);
    m_save_cap_button = makeButton(tr("Save Cap"), ui::kSecondaryButtonStyle, group);
    m_save_cap_button->setObjectName(QStringLiteral("aiAccountsSaveCap"));
    connect(m_save_cap_button, &QPushButton::clicked, this, &AiAccountsDialog::saveCap);
    row->addWidget(m_cap_spin);
    row->addWidget(m_no_cap_check);
    row->addStretch();
    row->addWidget(m_save_cap_button);
    return group;
}

QString AiAccountsDialog::selectedVendorId() const {
    const auto rows = m_vendor_table->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        return {};
    }
    const QTableWidgetItem* item = m_vendor_table->item(rows.front().row(), kVendorColumn);
    return item != nullptr ? item->data(kVendorIdRole).toString() : QString();
}

void AiAccountsDialog::selectVendor(const QString& vendor_id) {
    for (int row = 0; row < m_vendor_table->rowCount(); ++row) {
        if (m_vendor_table->item(row, kVendorColumn)->data(kVendorIdRole).toString() == vendor_id) {
            m_vendor_table->selectRow(row);
            return;
        }
    }
}

QString AiAccountsDialog::notice() const {
    return m_notice->text();
}

const ai::ModelVendorPreset* AiAccountsDialog::selectedVendor() const {
    const QString id = selectedVendorId();
    return id.isEmpty() ? nullptr : m_vendors->vendor(id);
}

void AiAccountsDialog::refreshVendors() {
    const QString selected = selectedVendorId();
    const QSignalBlocker blocker(m_vendor_table);
    const QVector<ai::ModelVendorChoice> choices = ai::modelVendorChoices(*m_vendors, *m_store);
    m_vendor_table->setRowCount(static_cast<int>(choices.size()));
    for (int row = 0; row < m_vendor_table->rowCount(); ++row) {
        const ai::ModelVendorChoice& choice = choices.at(row);
        auto* name = new QTableWidgetItem(choice.label);
        name->setData(kVendorIdRole, choice.vendor_id);
        m_vendor_table->setItem(row, kVendorColumn, name);
        m_vendor_table->setItem(row,
                                kStateColumn,
                                new QTableWidgetItem(choice.offered ? choice.state
                                                                    : choice.not_offered_reason));
    }
    selectVendor(selected);
}

void AiAccountsDialog::refreshVault() {
    const ai::ModelCredentialVault& vault = m_store->vault();
    const auto protected_on_disk = vault.isProtected();
    const bool locked = protected_on_disk.value_or(false) && !vault.isOpen();
    const bool has_passphrase = vault.hasPassphrase() || locked;
    QString text = has_passphrase ? QString::fromLatin1(ai::kModelVaultTravelsNote)
                                  : QString::fromLatin1(ai::kModelVaultPlainWarning);
    if (locked) {
        text = tr("The key vault is locked. Enter its passphrase to unlock it. %1").arg(text);
    }
    m_vault_text->setText(text);
    m_unlock_button->setVisible(locked);
    m_set_passphrase_button->setVisible(!has_passphrase);
    m_remove_passphrase_button->setVisible(has_passphrase && !locked);
    m_confirm_reset_button->setVisible(false);
}

void AiAccountsDialog::refreshSelection() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    const bool takes_key = vendor != nullptr &&
                           vendor->auth_methods.contains(QStringLiteral("api_key"));
    m_key_edit->setEnabled(takes_key);
    m_place_combo->setEnabled(takes_key);
    m_save_key_button->setEnabled(takes_key);
    m_sign_out_button->setEnabled(vendor != nullptr && m_store->apiKeyPlace(vendor->id) !=
                                                           ai::ModelCredentialPlace::None);
    const bool server = vendor != nullptr && takesServerAddress(*vendor);
    // Only for a provider with a server to set: disabled, it took a third of the dialog.
    m_server_group->setVisible(server);
    m_server_group->setEnabled(server);
    if (server) {
        const QString url = m_endpoints.setting(vendor->id).url;
        m_server_edit->setText(url.isEmpty() ? vendor->origin_url : url);
    }
    refreshPlainHttp();
    refreshSignIn();
}

void AiAccountsDialog::refreshSignIn() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    const bool plan = selectedIsChatGptPlan();
    const bool azure_code = selectedIsAzureCode();
    const bool running = signInRunning();
    const bool offers = plan || azure_code ||
                        (vendor != nullptr &&
                         vendor->auth_methods.contains(QStringLiteral("openrouter_oauth")));
    m_sign_in_group->setVisible(offers || running);
    QString label = tr("Sign in with browser");
    if (plan) {
        label = QString::fromLatin1(ai::kChatGptSignInButton);
    } else if (azure_code) {
        label = tr("Sign in with a code");
    }
    m_sign_in_button->setText(label);
    m_sign_in_button->setAccessibleName(m_sign_in_button->text());
    m_sign_in_button->setEnabled(offers && !running);
    m_cancel_sign_in_button->setVisible(running);
    refreshChatGptControls(plan, running);
    const bool has_address = !m_sign_in_address->text().isEmpty();
    m_sign_in_address->setVisible(has_address);
    m_copy_address_button->setVisible(has_address);
}

void AiAccountsDialog::refreshChatGptControls(bool plan, bool running) {
    if (!plan || running) {
        m_disclosure->setVisible(false);
        m_continue_button->setVisible(false);
    }
    const bool signed_in = plan && m_chatgpt->isSignedIn();
    m_unattended_consent_check->setVisible(signed_in);
    m_unattended_consent_check->setChecked(signed_in && m_chatgpt->hasUnattendedConsent());
    if (plan) {
        m_sign_out_button->setEnabled(signed_in && !running);
    }
}

bool AiAccountsDialog::selectedIsAzureCode() const {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    return m_azure_entra != nullptr && vendor != nullptr &&
           vendor->id == QLatin1StringView(ai::kAzureVendorId);
}

bool AiAccountsDialog::signInRunning() const {
    return (m_openrouter_sign_in != nullptr && m_openrouter_sign_in->isRunning()) ||
           (m_chatgpt != nullptr && m_chatgpt->isBusy()) ||
           (m_azure_entra != nullptr && m_azure_entra->isBusy());
}

void AiAccountsDialog::onAzurePrompt(const sak::ai::DeviceCodePrompt& prompt) {
    // Nothing opens by itself: the address (with Copy) and the code to type there.
    m_sign_in_address->setText(prompt.verification_uri);
    showNotice(tr("Open the address below and enter the code %1 to sign in to Azure OpenAI.")
                   .arg(prompt.user_code));
    refreshSignIn();
}

void AiAccountsDialog::startBrowserSignIn() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    if (selectedIsAzureCode()) {
        const auto started = m_azure_entra->startSignIn();
        showNotice(started ? tr("Asking Microsoft for a sign-in code...") : started.error());
        refreshSignIn();
        return;
    }
    if (selectedIsChatGptPlan()) {
        // The disclosure first; only its Continue starts the sign-in (R-SIWC-7).
        m_disclosure->setVisible(true);
        m_continue_button->setVisible(true);
        return;
    }
    if (vendor == nullptr || !vendor->auth_methods.contains(QStringLiteral("openrouter_oauth"))) {
        return;
    }
    if (m_openrouter_sign_in == nullptr) {
        m_openrouter_sign_in =
            new ai::OpenRouterSignIn(m_store, vendor, m_browser, m_openrouter_endpoints, this);
        connect(m_openrouter_sign_in,
                &ai::OpenRouterSignIn::finished,
                this,
                &AiAccountsDialog::onBrowserSignInFinished);
    }
    const auto started = m_openrouter_sign_in->start();
    if (!started) {
        showNotice(started.error());
        refreshSignIn();
        return;
    }
    m_sign_in_address->setText(m_openrouter_sign_in->authorizeUrl().toString(QUrl::FullyEncoded));
    showNotice(m_openrouter_sign_in->browserError().isEmpty()
                   ? tr("Finish signing in to %1 in the browser.").arg(vendor->label)
                   : m_openrouter_sign_in->browserError());
    refreshSignIn();
}

void AiAccountsDialog::cancelBrowserSignIn() {
    if (m_openrouter_sign_in != nullptr) {
        m_openrouter_sign_in->cancel();
    }
    if (m_chatgpt != nullptr) {
        m_chatgpt->cancel();
    }
    if (m_azure_entra != nullptr) {
        m_azure_entra->cancel();
    }
    m_sign_in_address->clear();
    showNotice(tr("The sign-in was canceled."));
    refreshSignIn();
}

void AiAccountsDialog::copySignInAddress() {
    QApplication::clipboard()->setText(m_sign_in_address->text());
}

void AiAccountsDialog::onBrowserSignInFinished(bool signed_in, const QString& message) {
    m_sign_in_address->clear();
    showNotice(message);
    if (signed_in) {
        refreshVendors();
    }
    refreshSelection();
}

void AiAccountsDialog::refreshPlainHttp() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    ai::ModelEndpointSettings probe = m_endpoints;
    const bool needs = vendor != nullptr && takesServerAddress(*vendor) &&
                       probe.setUrl(vendor->id, m_server_edit->text().trimmed()).has_value() &&
                       probe.needsPlainHttpOptIn(vendor->id);
    m_plain_http_warning->setText(needs ? ai::plainHttpWarningText(m_server_edit->text().trimmed())
                                        : QString());
    m_plain_http_warning->setVisible(needs);
    m_plain_http_check->setVisible(needs);
    if (!needs) {
        m_plain_http_check->setChecked(false);
    }
}

void AiAccountsDialog::showNotice(const QString& text) {
    m_notice->setText(text);
}

void AiAccountsDialog::saveKey() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    if (vendor == nullptr) {
        showNotice(tr("Choose a provider first."));
        return;
    }
    const auto place = static_cast<ai::ModelCredentialPlace>(m_place_combo->currentData().toInt());
    const auto saved = m_store->saveApiKey(*vendor, m_key_edit->text().trimmed(), place);
    m_key_edit->clear();
    if (!saved) {
        showNotice(saved.error());
        return;
    }
    showNotice(tr("%1's key is saved.").arg(vendor->label));
    refreshVendors();
    refreshSelection();
}

bool AiAccountsDialog::selectedIsChatGptPlan() const {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    return m_chatgpt != nullptr && vendor != nullptr && ai::isChatGptPlanRoute(*vendor);
}

void AiAccountsDialog::acceptChatGptDisclosure() {
    if (!selectedIsChatGptPlan()) {
        return;
    }
    m_disclosure->setVisible(false);
    m_continue_button->setVisible(false);
    const auto started = m_chatgpt->startSignIn(true);
    showNotice(started ? tr("Opening ChatGPT's sign-in page...") : started.error());
    refreshSignIn();
}

void AiAccountsDialog::onChatGptFinished(bool /*ok*/, const QString& message) {
    m_sign_in_address->clear();
    showNotice(message);
    refreshVendors();
    refreshSelection();
}

void AiAccountsDialog::setChatGptUnattendedConsent(bool allowed) {
    if (m_chatgpt == nullptr) {
        return;
    }
    const auto set = m_chatgpt->setUnattendedConsent(allowed);
    if (!set) {
        showNotice(set.error());
    } else {
        showNotice(allowed ? tr("Unattended runs may now use your ChatGPT plan.")
                           : tr("Unattended runs may no longer use your ChatGPT plan."));
    }
    refreshSignIn();
}

void AiAccountsDialog::signOut() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    if (vendor == nullptr) {
        return;
    }
    if (selectedIsAzureCode() && m_azure_entra->isSignedIn()) {
        const auto forgotten = m_azure_entra->signOut();
        showNotice(forgotten ? tr("The Azure sign-in is forgotten.") : forgotten.error());
    }
    if (selectedIsChatGptPlan()) {
        const auto started = m_chatgpt->startSignOut();
        showNotice(started ? tr("Signing out of ChatGPT...") : started.error());
        refreshSignIn();
        return;
    }
    const auto forgotten = m_store->forgetApiKey(vendor->id);
    showNotice(forgotten ? tr("%1's key is forgotten.").arg(vendor->label) : forgotten.error());
    refreshVendors();
    refreshSelection();
}

void AiAccountsDialog::setPassphrase() {
    const auto set = m_store->setVaultPassphrase(m_passphrase_edit->text());
    m_passphrase_edit->clear();
    showNotice(set ? tr("The key vault now needs its passphrase once a run.") : set.error());
    refreshVault();
}

void AiAccountsDialog::removePassphrase() {
    const auto removed = m_store->removeVaultPassphrase(m_passphrase_edit->text());
    m_passphrase_edit->clear();
    showNotice(removed ? tr("The key vault has no passphrase now.") : removed.error());
    refreshVault();
}

// After an unlock the 0.9.3 key file is offered to the vault again: a protected vault locked at
// start kept it until now (plan 9a, P3a open item).
void AiAccountsDialog::unlock() {
    const auto unlocked = m_store->unlockVault(m_passphrase_edit->text());
    m_passphrase_edit->clear();
    if (!unlocked) {
        showNotice(unlocked.error());
        refreshVault();
        return;
    }
    QString text = tr("The key vault is unlocked.");
    if (const ai::ModelVendorPreset* openai = m_vendors->vendor(QStringLiteral("openai"))) {
        const auto moved = m_store->migrateLegacyOpenAiKey(*openai);
        const QString line = moved ? *moved : moved.error();
        if (!line.isEmpty()) {
            text = QStringLiteral("%1 %2").arg(text, line);
        }
    }
    showNotice(text);
    refreshVault();
    refreshVendors();
    refreshSelection();
}

void AiAccountsDialog::resetVault() {
    showNotice(tr("Resetting deletes every saved key, and there is no way to recover them."));
    m_confirm_reset_button->setVisible(true);
}

void AiAccountsDialog::confirmReset() {
    const auto reset = m_store->resetVault();
    showNotice(reset ? tr("The key vault is reset; no key is saved.") : reset.error());
    refreshVault();
    refreshVendors();
    refreshSelection();
}

void AiAccountsDialog::saveServer() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    if (vendor == nullptr || !takesServerAddress(*vendor)) {
        return;
    }
    ai::ModelEndpointSettings changed = m_endpoints;
    if (auto set = changed.setUrl(vendor->id, m_server_edit->text().trimmed()); !set) {
        showNotice(set.error());
        return;
    }
    if (changed.needsPlainHttpOptIn(vendor->id)) {
        if (!m_plain_http_check->isChecked()) {
            showNotice(
                tr("This address is unencrypted HTTP to another PC: read the warning and "
                   "tick the box to allow it."));
            return;
        }
        if (auto allowed = changed.allowPlainHttp(vendor->id); !allowed) {
            showNotice(allowed.error());
            return;
        }
    }
    if (auto saved = ai::saveModelEndpointSettings(m_paths.endpoints, changed); !saved) {
        showNotice(saved.error());
        return;
    }
    m_endpoints = std::move(changed);
    m_source->setEndpointSettings(m_endpoints);
    showNotice(tr("%1's address is saved.").arg(vendor->label));
}

void AiAccountsDialog::saveModelFacts() {
    const ai::ModelVendorPreset* vendor = selectedVendor();
    if (vendor == nullptr) {
        return;
    }
    const QString model = m_local_model_edit->text().trimmed();
    auto saved = ai::confirmLocalModelToolCalling(
        m_book, m_paths.user_facts, *vendor, model, m_tool_calling_check->isChecked());
    if (saved && m_context_spin->value() > 0) {
        saved = ai::setLocalModelContextWindow(
            m_book, m_paths.user_facts, *vendor, model, m_context_spin->value());
    }
    showNotice(saved ? tr("The facts for %1 are saved.").arg(model) : saved.error());
}

void AiAccountsDialog::saveCap() {
    ai::ChatSpendSettings settings;
    if (m_no_cap_check->isChecked()) {
        settings.cap.reset();
    } else {
        settings.cap = static_cast<ai::PicoUsd>(
            std::llround(m_cap_spin->value() * static_cast<double>(ai::kPicoUsdPerUsd)));
    }
    const auto saved = ai::saveChatSpendSettings(m_paths.chat_spend, settings);
    if (!saved) {
        showNotice(saved.error());
        return;
    }
    showNotice(
        settings.cap.has_value()
            ? tr("Each chat may spend up to $%1.").arg(m_cap_spin->value(), 0, 'f', kCapDecimals)
            : tr("Chats have no spending cap."));
}

}  // namespace sak
