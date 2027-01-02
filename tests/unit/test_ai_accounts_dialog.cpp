// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_accounts_dialog.cpp
/// @brief The AI Accounts dialog (offscreen): a provider's key saved to the vault or the session
///        and forgotten, the vault's texts (D15: the plain warning without a passphrase, the
///        travels note with one), a passphrase set and removed, a locked vault unlocked with the
///        0.9.3 key file moved into it then, Reset only after its confirm, the plain-HTTP warning
///        and opt-in for a LAN server (D10), a local model's facts, the per-chat cap, OpenRouter's
///        browser sign-in through its headless flow (offered only where the row allows it, the
///        address shown with Copy, the key saved in the vault), and an accessible name on every
///        control.

#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_user_facts.h"
#include "sak/ai_accounts_dialog.h"
#include "sak/screen_fit.h"
#include "sak/windows11_theme.h"

#include "../support/loopback_model_vendor.h"
#include "../support/oauth_browser.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <memory>

using sak::ai::ModelCredentialPlace;

namespace {

const sak::ai::ModelVendorPreset& vendor(const char* id) {
    static const sak::ai::ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const auto* found = registry ? registry->vendor(QString::fromLatin1(id)) : nullptr;
    return found != nullptr ? *found : kNone;
}

QString testKey(char16_t fill) {
    return QStringLiteral("test-key-") + QString(40, fill);
}

QString passphrase() {
    return QStringLiteral("correct horse battery");
}

// One dialog over a store in a temporary app folder.
struct Rig {
    QTemporaryDir dir;
    std::shared_ptr<sak::ai::ModelCredentialSource> source =
        std::make_shared<sak::ai::ModelCredentialSource>();
    std::unique_ptr<sak::ai::ModelCredentialStore> store;
    sak::ai::ModelPriceBook book;
    std::unique_ptr<sak::AiAccountsDialog> dialog;
    sak::ai::BrowserLaunchSeams browser;
    sak::ai::OpenRouterSignInEndpoints openrouter;
    sak::ai::ChatGptPlanAccount* chatgpt{nullptr};

    sak::AiAccountsDialogPaths paths() const {
        const QDir root(dir.path());
        return {.endpoints = root.filePath(QStringLiteral("config/ai_model_endpoints.json")),
                .user_facts = root.filePath(QStringLiteral("config/ai_model_user_facts.json")),
                .chat_spend = root.filePath(QStringLiteral("config/ai_chat_spend.json"))};
    }
    void open() {
        openDialog();
        QVERIFY(dialog != nullptr);
    }
    void openDialog() {
        if (!store) {
            store = std::make_unique<sak::ai::ModelCredentialStore>(
                source, QDir(dir.path()).filePath(QStringLiteral("credentials")));
            QVERIFY(store->openVault());  // as the chat does at start
        }
        dialog = std::make_unique<sak::AiAccountsDialog>(
            sak::AiAccountsDialogServices{.vendors = &*sak::ai::ModelVendorRegistry::builtin(),
                                          .store = store.get(),
                                          .source = source.get(),
                                          .book = &book,
                                          .browser = browser,
                                          .openrouter = openrouter,
                                          .chatgpt = chatgpt},
            paths());
    }
    template <typename T>
    T* child(const char* name) const {
        return dialog->findChild<T*>(QString::fromLatin1(name));
    }
    void click(const char* name) const { child<QPushButton>(name)->click(); }
    QString stateOf(const char* vendor_id) const {
        auto* table = child<QTableWidget>("aiAccountsVendors");
        for (int row = 0; row < table->rowCount(); ++row) {
            if (table->item(row, 0)->data(Qt::UserRole).toString() == QLatin1String(vendor_id)) {
                return table->item(row, 1)->text();
            }
        }
        return {};
    }
};

}  // namespace

class AiAccountsDialogTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aKeyIsSavedToTheVaultOrTheSessionAndForgotten();
    void theVaultSaysPlainlyWhoCanReadTheKeys();
    void unlockingMovesTheOldKeyFileIntoTheVault();
    void resetNeedsItsConfirm();
    void aLanServerNeedsTheWarningAndTheOptIn();
    void aLocalModelsFactsAreSaved();
    void theChatCapIsSaved();
    void openRouterSignsInThroughTheBrowser();
    void chatGptShowsItsDisclosureFirstAndItsPlanStatus();
    void everyControlHasAnAccessibleName();
    void itFitsItsScreenWithItsButtons();
    void aProviderWithoutAServerShowsNoServerGroup();
};

void AiAccountsDialogTests::aKeyIsSavedToTheVaultOrTheSessionAndForgotten() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    QCOMPARE(rig.stateOf("anthropic"), QStringLiteral("Not set up"));
    rig.dialog->selectVendor(QStringLiteral("anthropic"));
    QCOMPARE(rig.dialog->selectedVendorId(), QStringLiteral("anthropic"));
    rig.child<QLineEdit>("aiAccountsKey")->setText(testKey(u'a'));
    rig.click("aiAccountsSaveKey");
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("anthropic")), ModelCredentialPlace::Vault);
    QCOMPARE(rig.stateOf("anthropic"), QStringLiteral("API key saved (vault)"));
    QVERIFY(rig.child<QLineEdit>("aiAccountsKey")->text().isEmpty());  // the key leaves the box

    rig.dialog->selectVendor(QStringLiteral("gemini"));
    auto* place = rig.child<QComboBox>("aiAccountsPlace");
    place->setCurrentIndex(place->findData(static_cast<int>(ModelCredentialPlace::Session)));
    rig.child<QLineEdit>("aiAccountsKey")->setText(testKey(u'g'));
    rig.click("aiAccountsSaveKey");
    QCOMPARE(rig.stateOf("gemini"), QStringLiteral("API key saved (session)"));

    rig.dialog->selectVendor(QStringLiteral("anthropic"));
    rig.click("aiAccountsSignOut");
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("anthropic")), ModelCredentialPlace::None);
    QCOMPARE(rig.stateOf("anthropic"), QStringLiteral("Not set up"));

    // A refusal is shown in the store's own words, and saves nothing.
    rig.dialog->selectVendor(QStringLiteral("openai"));
    rig.child<QLineEdit>("aiAccountsKey")->setText(QStringLiteral("   "));
    rig.click("aiAccountsSaveKey");
    QVERIFY(!rig.dialog->notice().isEmpty());
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("openai")), ModelCredentialPlace::None);
}

void AiAccountsDialogTests::theVaultSaysPlainlyWhoCanReadTheKeys() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    auto* text = rig.child<QLabel>("aiAccountsVaultText");
    QCOMPARE(text->text(), QString::fromLatin1(sak::ai::kModelVaultPlainWarning));
    rig.child<QLineEdit>("aiAccountsPassphrase")->setText(passphrase());
    rig.click("aiAccountsSetPassphrase");
    QVERIFY2(rig.store->vault().hasPassphrase(), qPrintable(rig.dialog->notice()));
    QCOMPARE(text->text(), QString::fromLatin1(sak::ai::kModelVaultTravelsNote));
    rig.child<QLineEdit>("aiAccountsPassphrase")->setText(passphrase());
    rig.click("aiAccountsRemovePassphrase");
    QVERIFY(!rig.store->vault().hasPassphrase());
    QCOMPARE(text->text(), QString::fromLatin1(sak::ai::kModelVaultPlainWarning));
}

void AiAccountsDialogTests::unlockingMovesTheOldKeyFileIntoTheVault() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const QString credentials = QDir(rig.dir.path()).filePath(QStringLiteral("credentials"));
    {
        // A protected vault from an earlier run.
        auto source = std::make_shared<sak::ai::ModelCredentialSource>();
        sak::ai::ModelCredentialStore earlier(source, credentials);
        QVERIFY(earlier.openVault());
        QVERIFY(
            earlier.saveApiKey(vendor("anthropic"), testKey(u'a'), ModelCredentialPlace::Vault));
        QVERIFY(earlier.setVaultPassphrase(passphrase()));
    }
    rig.store = std::make_unique<sak::ai::ModelCredentialStore>(rig.source, credentials);
    // The 0.9.3 key file, which a locked vault kept at start.
    QString error;
    QVERIFY2(sak::ai::CredentialStore::saveApiKeyAt(
                 rig.store->legacyOpenAiKeyPath(), testKey(u'k'), &error),
             qPrintable(error));
    QVERIFY(rig.store->openVault());  // protected: opened as far as it goes, left for unlock
    QVERIFY(!rig.store->vault().isOpen());
    rig.open();
    QVERIFY(rig.child<QPushButton>("aiAccountsUnlock")->isVisibleTo(rig.dialog.get()));
    rig.child<QLineEdit>("aiAccountsPassphrase")->setText(passphrase());
    rig.click("aiAccountsUnlock");
    QVERIFY2(rig.store->vault().isOpen(), qPrintable(rig.dialog->notice()));
    QVERIFY(!QFileInfo::exists(rig.store->legacyOpenAiKeyPath()));
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("openai")), ModelCredentialPlace::Vault);
    // The vault has a passphrase, so the notice says it protects the moved key (D21), and does
    // not say the key can be read by anyone with the drive.
    QCOMPARE(rig.dialog->notice(),
             QStringLiteral("The key vault is unlocked. %1")
                 .arg(QString::fromLatin1(sak::ai::kModelVaultLegacyKeyMovedProtected)));
    QVERIFY(!QString::fromLatin1(sak::ai::kModelVaultLegacyKeyMovedProtected)
                 .contains(QStringLiteral("anyone with the drive")));
}

void AiAccountsDialogTests::resetNeedsItsConfirm() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    rig.dialog->selectVendor(QStringLiteral("anthropic"));
    rig.child<QLineEdit>("aiAccountsKey")->setText(testKey(u'a'));
    rig.click("aiAccountsSaveKey");
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("anthropic")), ModelCredentialPlace::Vault);
    auto* confirm = rig.child<QPushButton>("aiAccountsConfirmReset");
    QVERIFY(!confirm->isVisibleTo(rig.dialog.get()));
    rig.click("aiAccountsReset");
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("anthropic")), ModelCredentialPlace::Vault);
    QVERIFY(rig.dialog->notice().contains(QStringLiteral("no way to recover")));
    QVERIFY(confirm->isVisibleTo(rig.dialog.get()));
    rig.click("aiAccountsConfirmReset");
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("anthropic")), ModelCredentialPlace::None);
}

void AiAccountsDialogTests::aLanServerNeedsTheWarningAndTheOptIn() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    rig.dialog->selectVendor(QStringLiteral("ollama"));
    auto* server = rig.child<QLineEdit>("aiAccountsServer");
    auto* warning = rig.child<QLabel>("aiAccountsPlainHttpWarning");
    auto* opt_in = rig.child<QCheckBox>("aiAccountsPlainHttp");
    QVERIFY(server->isEnabled());
    QVERIFY(!warning->isVisibleTo(rig.dialog.get()));  // loopback needs no opt-in
    const QString lan = QStringLiteral("http://192.168.1.20:11434");
    server->setText(lan);
    QVERIFY(warning->isVisibleTo(rig.dialog.get()));
    QCOMPARE(warning->text(), sak::ai::plainHttpWarningText(lan));
    rig.click("aiAccountsSaveServer");
    QVERIFY(!QFileInfo::exists(rig.paths().endpoints));  // refused without the opt-in
    opt_in->setChecked(true);
    rig.click("aiAccountsSaveServer");
    const auto saved = sak::ai::loadModelEndpointSettings(rig.paths().endpoints);
    QVERIFY2(saved, qPrintable(rig.dialog->notice()));
    QCOMPARE(saved->setting(QStringLiteral("ollama")).url, lan);
    QVERIFY(!saved->needsPlainHttpOptIn(QStringLiteral("ollama")));
    // A provider with a fixed address has no server to set.
    rig.dialog->selectVendor(QStringLiteral("openai"));
    QVERIFY(!server->isEnabled());
}

void AiAccountsDialogTests::aLocalModelsFactsAreSaved() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    rig.dialog->selectVendor(QStringLiteral("ollama"));
    rig.child<QLineEdit>("aiAccountsLocalModel")->setText(QStringLiteral("qwen3:8b-test"));
    rig.child<QCheckBox>("aiAccountsToolCalling")->setChecked(true);
    rig.child<QSpinBox>("aiAccountsContext")->setValue(65'536);
    rig.click("aiAccountsSaveFacts");
    const auto facts = sak::ai::loadModelUserFacts(rig.paths().user_facts);
    QVERIFY2(facts, qPrintable(rig.dialog->notice()));
    const auto entry = facts->facts(QStringLiteral("ollama"), QStringLiteral("qwen3:8b-test"));
    QVERIFY(entry.has_value());
    // A provider whose facts come from its own list takes none from the technician: the local
    // server's controls are off for it (confirmLocalModelToolCalling refuses it too:
    // test_ai_model_picker).
    rig.dialog->selectVendor(QStringLiteral("anthropic"));
    QVERIFY(!rig.child<QPushButton>("aiAccountsSaveFacts")->isEnabled());
    QVERIFY(!rig.child<QLineEdit>("aiAccountsLocalModel")->isEnabled());
}

void AiAccountsDialogTests::theChatCapIsSaved() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    QCOMPARE(rig.child<QDoubleSpinBox>("aiAccountsCap")->value(), 1.0);  // D8's default
    rig.child<QDoubleSpinBox>("aiAccountsCap")->setValue(2.5);
    rig.click("aiAccountsSaveCap");
    auto saved = sak::ai::loadChatSpendSettings(rig.paths().chat_spend);
    QVERIFY(saved && saved->cap.has_value());
    QCOMPARE(*saved->cap, 5 * sak::ai::kPicoUsdPerUsd / 2);
    rig.child<QCheckBox>("aiAccountsNoCap")->setChecked(true);
    rig.click("aiAccountsSaveCap");
    saved = sak::ai::loadChatSpendSettings(rig.paths().chat_spend);
    QVERIFY(saved && !saved->cap.has_value());
    rig.open();  // read back
    QVERIFY(rig.child<QCheckBox>("aiAccountsNoCap")->isChecked());
}

void AiAccountsDialogTests::openRouterSignsInThroughTheBrowser() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const QString key = QStringLiteral("sk-or-v1-") + QString(64, QLatin1Char('c'));
    sak::test::ScriptedLoopbackHttpServer issuer(
        {sak::test::jsonReply(200, R"({"key":")" + key.toStdString() + R"("})")});
    QVERIFY(issuer.listening());
    QList<QUrl> pages;
    rig.browser.is_elevated = [] {
        return false;
    };
    rig.browser.open_direct = [&pages](const QUrl& url) -> std::expected<void, QString> {
        pages.append(url);
        return {};
    };
    rig.browser.open_through_desktop_shell = rig.browser.open_direct;
    rig.openrouter.key_exchange_url = issuer.url(QStringLiteral("/api/v1/auth/keys")).toString();
    rig.open();
    auto* sign_in = rig.child<QPushButton>("aiAccountsSignIn");
    QVERIFY(sign_in != nullptr);
    rig.dialog->selectVendor(QStringLiteral("openrouter"));
    QCOMPARE(rig.dialog->selectedVendorId(), QStringLiteral("openrouter"));
    QVERIFY(!sign_in->parentWidget()->isHidden());
    // Switching to an API-key-only vendor hides the group again: no browser sign-in there.
    rig.dialog->selectVendor(QStringLiteral("anthropic"));
    QCOMPARE(rig.dialog->selectedVendorId(), QStringLiteral("anthropic"));
    QVERIFY(sign_in->parentWidget()->isHidden());
    rig.dialog->selectVendor(QStringLiteral("openrouter"));
    QVERIFY(!sign_in->parentWidget()->isHidden());
    QVERIFY(sign_in->isEnabled());
    QCOMPARE(sign_in->text(), QStringLiteral("Sign in with browser"));
    rig.click("aiAccountsSignIn");
    QCOMPARE(pages.size(), 1);
    auto* address = rig.child<QLineEdit>("aiAccountsSignInAddress");
    QCOMPARE(address->text(), pages.first().toString(QUrl::FullyEncoded));
    QVERIFY(address->isReadOnly());
    QVERIFY(!rig.child<QPushButton>("aiAccountsCopySignInAddress")->isHidden());
    QVERIFY(!sign_in->isEnabled());  // one sign-in at a time
    (void)sak::test::visitLoopbackCallback(sak::test::vendorRedirect(
        sak::test::queryValue(pages.first(), QStringLiteral("callback_url")),
        QStringLiteral("the-code"),
        sak::test::queryValue(pages.first(), QStringLiteral("state"))));
    QTRY_COMPARE_WITH_TIMEOUT(rig.dialog->notice(),
                              QStringLiteral(
                                  "Signed in to OpenRouter; its key is saved in the vault"),
                              10'000);
    QCOMPARE(rig.store->apiKeyPlace(QStringLiteral("openrouter")), ModelCredentialPlace::Vault);
    QCOMPARE(rig.stateOf("openrouter"), QStringLiteral("API key saved (vault)"));
    QVERIFY(address->text().isEmpty());
    QVERIFY(sign_in->isEnabled());
}

void AiAccountsDialogTests::chatGptShowsItsDisclosureFirstAndItsPlanStatus() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    QList<QUrl> pages;
    rig.browser.is_elevated = [] {
        return false;
    };
    rig.browser.open_direct = [&pages](const QUrl& url) -> std::expected<void, QString> {
        pages.append(url);
        return {};
    };
    rig.browser.open_through_desktop_shell = rig.browser.open_direct;
    rig.store = std::make_unique<sak::ai::ModelCredentialStore>(
        rig.source, QDir(rig.dir.path()).filePath(QStringLiteral("credentials")));
    QVERIFY(rig.store->openVault());
    sak::ai::ChatGptSignInEndpoints nowhere;
    nowhere.issuer = QStringLiteral("http://127.0.0.1:9");  // never reached: no Continue yet
    sak::ai::ChatGptPlanAccount account(rig.store.get(), rig.source.get(), rig.browser, nowhere);
    rig.chatgpt = &account;
    rig.open();
    auto* sign_in = rig.child<QPushButton>("aiAccountsSignIn");
    rig.dialog->selectVendor(QStringLiteral("openai-plan"));
    QVERIFY(!sign_in->parentWidget()->isHidden());
    // R-SIWC-6: OpenAI's own name for the flow, as plain text.
    QCOMPARE(sign_in->text(), QStringLiteral("Sign in with ChatGPT"));
    QVERIFY(sign_in->icon().isNull());
    auto* disclosure = rig.child<QLabel>("aiAccountsChatGptDisclosure");
    auto* proceed = rig.child<QPushButton>("aiAccountsChatGptContinue");
    QVERIFY(disclosure->isHidden() && proceed->isHidden());
    // R-SIWC-7: the button shows what is sent and kept; nothing starts until Continue.
    rig.click("aiAccountsSignIn");
    QVERIFY(!disclosure->isHidden() && !proceed->isHidden());
    QCOMPARE(disclosure->text(), QString::fromLatin1(sak::ai::kChatGptSignInDisclosure));
    QVERIFY(pages.isEmpty());
    QVERIFY(!account.isBusy());
    QCOMPARE(rig.stateOf("openai-plan"), QStringLiteral("Not set up"));
    // Signed in (a saved token record): the plan's status line and the unattended consent.
    const QJsonObject record{{QStringLiteral("access_token"), QStringLiteral("at-dialog-access")},
                             {QStringLiteral("refresh_token"), QStringLiteral("rt-dialog-refresh")},
                             {QStringLiteral("expires_at"), 4'000'000'000'000.0},
                             {QStringLiteral("scope"), QStringLiteral("chatgpt.tokens.use.direct")},
                             {QStringLiteral("client_id"), QStringLiteral("oaiapp_dialog")},
                             {QStringLiteral("origin"), QStringLiteral("https://api.openai.com")},
                             {QStringLiteral("unattended_consent"), false}};
    QVERIFY(rig.store->saveRecord(
        QStringLiteral("openai-plan"), sak::ai::ModelCredentialKind::OAuth, record));
    QVERIFY(account.loadSavedSignIn());
    rig.open();
    rig.dialog->selectVendor(QStringLiteral("openai-plan"));
    QCOMPARE(rig.stateOf("openai-plan"), QStringLiteral("Signed in to ChatGPT (plan usage)"));
    auto* consent = rig.child<QCheckBox>("aiAccountsChatGptUnattended");
    QVERIFY(!consent->isHidden());
    QVERIFY(!consent->isChecked());
    QVERIFY(rig.child<QPushButton>("aiAccountsSignOut")->isEnabled());
    consent->click();
    QVERIFY(account.hasUnattendedConsent());
    QCOMPARE(rig.dialog->notice(),
             QStringLiteral("Unattended runs may now use your ChatGPT plan."));
    consent->click();
    QVERIFY(!account.hasUnattendedConsent());
}

// It asked for 880 px: on a 1600x900 screen Close was under the taskbar, and one provider showed
// (screen check, 2027-01-01). The offscreen platform's screen is 600 px high.
void AiAccountsDialogTests::itFitsItsScreenWithItsButtons() {
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    QDialog& dialog = *rig.dialog;
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    rig.dialog->selectVendor(QStringLiteral("ollama"));  // the tallest: it has the server group
    QCoreApplication::processEvents();
    const int room = sak::ui::roomForWindowHeight(dialog);
    QVERIFY2(dialog.height() <= room,
             qPrintable(
                 QStringLiteral("%1 px tall with %2 px of room").arg(dialog.height()).arg(room)));
    const auto buttons = dialog.findChildren<QPushButton*>();
    const auto close = std::ranges::find(buttons, QStringLiteral("Close"), &QPushButton::text);
    QVERIFY(close != buttons.end());
    QVERIFY(
        dialog.rect().contains(QRect((*close)->mapTo(&dialog, QPoint(0, 0)), (*close)->size())));
    auto* form = rig.child<QScrollArea>("aiAccountsForm");
    QVERIFY(form != nullptr);
    QWidget* save_cap = rig.child<QPushButton>("aiAccountsSaveCap");
    form->ensureWidgetVisible(save_cap);
    QCOMPARE(save_cap->visibleRegion().boundingRect().size(), save_cap->size());
    const auto* table = rig.child<QTableWidget>("aiAccountsVendors");
    int whole_rows = 0;
    for (int row = 0; row < table->rowCount(); ++row) {
        const QRect cell = table->visualItemRect(table->item(row, 0));
        whole_rows += cell.bottom() <= table->viewport()->height() ? 1 : 0;
    }
    QVERIFY2(whole_rows >= 5, qPrintable(QStringLiteral("%1 providers show").arg(whole_rows)));
}

void AiAccountsDialogTests::aProviderWithoutAServerShowsNoServerGroup() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    const auto* server = rig.child<QLineEdit>("aiAccountsServer");
    QVERIFY(!server->isVisibleTo(rig.dialog.get()));  // none chosen yet
    rig.dialog->selectVendor(QStringLiteral("ollama"));
    QVERIFY(server->isVisibleTo(rig.dialog.get()));
    rig.dialog->selectVendor(QStringLiteral("openai"));
    QVERIFY(!server->isVisibleTo(rig.dialog.get()));
}

void AiAccountsDialogTests::everyControlHasAnAccessibleName() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    rig.open();
    const auto widgets = rig.dialog->findChildren<QWidget*>();
    int checked = 0;
    for (const QWidget* widget : widgets) {
        const bool control = qobject_cast<const QAbstractButton*>(widget) != nullptr ||
                             qobject_cast<const QLineEdit*>(widget) != nullptr ||
                             qobject_cast<const QComboBox*>(widget) != nullptr ||
                             qobject_cast<const QAbstractSpinBox*>(widget) != nullptr ||
                             qobject_cast<const QTableWidget*>(widget) != nullptr;
        // Qt's own inner widgets (a spin box's line edit, the table's corner button) are not ours.
        if (!control || widget->objectName().startsWith(QLatin1String("qt_")) ||
            qobject_cast<const QAbstractSpinBox*>(widget->parentWidget()) != nullptr ||
            qobject_cast<const QTableWidget*>(widget->parentWidget()) != nullptr) {
            continue;
        }
        ++checked;
        QVERIFY2(!widget->accessibleName().isEmpty(),
                 qPrintable(QStringLiteral("%1 %2").arg(QString::fromLatin1(
                                                            widget->metaObject()->className()),
                                                        widget->objectName())));
    }
    QVERIFY(checked >= 20);
}

QTEST_MAIN(AiAccountsDialogTests)
#include "test_ai_accounts_dialog.moc"
