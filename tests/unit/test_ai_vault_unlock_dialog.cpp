// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_vault_unlock_dialog.cpp
/// @brief The native key-vault unlock dialog (AiVaultUnlockDialogPresenter), offscreen: opened
/// window-modal without exec(); a refused passphrase shows the vault's words and keeps the dialog
/// open, with the field cleared; the right one closes it unlocked; Cancel and withdraw() close it
/// locked; each question is answered exactly once.

#include "sak/ai_chat/ai_vault_unlock_dialog.h"
#include "sak/style_constants.h"

#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QtTest/QtTest>
#include <QWidget>

#include <optional>

using namespace sak::ai;

class TestAiVaultUnlockDialog : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aRefusedPassphraseKeepsTheDialogOpen_theRightOneCloses();
    void cancelAndWithdrawCloseItLocked();
};

void TestAiVaultUnlockDialog::aRefusedPassphraseKeepsTheDialogOpen_theRightOneCloses() {
    QWidget window;
    AiVaultUnlockDialogPresenter presenter(&window);
    QStringList tried;
    int answers = 0;
    std::optional<bool> answer;
    presenter.ask(
        [&tried](const QString& text) -> std::expected<void, QString> {
            tried.append(text);
            if (text == QStringLiteral("right-passphrase")) {
                return {};
            }
            return std::unexpected(QStringLiteral("The vault passphrase is not correct."));
        },
        [&](bool unlocked) {
            ++answers;
            answer = unlocked;
        });
    QDialog* dialog = presenter.dialog();
    QVERIFY(dialog != nullptr);
    QVERIFY(dialog->isVisible());
    QCOMPARE(dialog->windowModality(), Qt::WindowModal);
    auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("aiVaultUnlockPassphrase"));
    auto* unlock = dialog->findChild<QPushButton*>(QStringLiteral("aiVaultUnlockButton"));
    auto* error = dialog->findChild<QLabel*>(QStringLiteral("aiVaultUnlockError"));
    QVERIFY(field != nullptr && unlock != nullptr && error != nullptr);
    QCOMPARE(field->echoMode(), QLineEdit::Password);
    field->setText(QStringLiteral("wrong"));
    unlock->click();
    QCOMPARE(answers, 0);
    QVERIFY(presenter.dialog() != nullptr);
    QVERIFY(error->isVisibleTo(dialog));
    QCOMPARE(error->text(), QStringLiteral("The vault passphrase is not correct."));
    QVERIFY(field->text().isEmpty());  // the passphrase does not linger in the widget
    field->setText(QStringLiteral("right-passphrase"));
    unlock->click();
    QCOMPARE(answers, 1);
    QCOMPARE(answer, std::optional<bool>(true));
    QCOMPARE(tried, (QStringList{QStringLiteral("wrong"), QStringLiteral("right-passphrase")}));
    QVERIFY(presenter.dialog() == nullptr);
    QTRY_VERIFY(window.findChildren<QDialog*>().isEmpty());
}

void TestAiVaultUnlockDialog::cancelAndWithdrawCloseItLocked() {
    QWidget window;
    AiVaultUnlockDialogPresenter presenter(&window);
    int answers = 0;
    std::optional<bool> answer;
    const auto ask = [&]() {
        presenter.ask([](const QString&) -> std::expected<void, QString> { return {}; },
                      [&](bool unlocked) {
                          ++answers;
                          answer = unlocked;
                      });
    };
    ask();
    auto* cancel =
        presenter.dialog()->findChild<QPushButton*>(QStringLiteral("aiVaultUnlockCancel"));
    QVERIFY(cancel != nullptr);
    QCOMPARE(cancel->styleSheet(), sak::ui::kSecondaryButtonStyle);
    cancel->click();
    QCOMPARE(answers, 1);
    QCOMPARE(answer, std::optional<bool>(false));
    QVERIFY(presenter.dialog() == nullptr);
    ask();
    presenter.withdraw();
    QCOMPARE(answers, 2);
    QCOMPARE(answer, std::optional<bool>(false));
    presenter.withdraw();  // nothing open: nothing answered
    QCOMPARE(answers, 2);
}

QTEST_MAIN(TestAiVaultUnlockDialog)
#include "test_ai_vault_unlock_dialog.moc"
