// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_vault_unlock_dialog.h"

#include "sak/logger.h"
#include "sak/style_constants.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <utility>

namespace sak::ai {

namespace {

QString text(const char* source) {
    return QCoreApplication::translate("AiVaultUnlock", source);
}

}  // namespace

AiVaultUnlockDialogPresenter::AiVaultUnlockDialogPresenter(QWidget* window, QObject* parent)
    : QObject(parent), m_window(window) {}

AiVaultUnlockDialogPresenter::~AiVaultUnlockDialogPresenter() {
    if (!m_dialog.isNull()) {
        m_dialog->disconnect(this);
        m_dialog->deleteLater();
    }
}

void AiVaultUnlockDialogPresenter::ask(Try attempt, Closed closed) {
    if (!m_dialog.isNull()) {
        // One question at a time: a second asker is told no at once.
        sak::logWarning("AI chat: the vault unlock dialog is already open");
        if (closed) {
            closed(false);
        }
        return;
    }
    m_try = std::move(attempt);
    m_closed = std::move(closed);
    auto* dialog = new QDialog(m_window.data());
    m_dialog = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(text("Unlock the key vault"));
    dialog->setAccessibleName(dialog->windowTitle());
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(
        ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge);
    layout->setSpacing(ui::kSpacingMedium);
    auto* intro = new QLabel(
        text("The key vault is locked. Enter its passphrase to send this message."), dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    m_passphrase = new QLineEdit(dialog);
    m_passphrase->setObjectName(QStringLiteral("aiVaultUnlockPassphrase"));
    m_passphrase->setEchoMode(QLineEdit::Password);
    m_passphrase->setAccessibleName(text("Vault passphrase"));
    layout->addWidget(m_passphrase);
    m_error = new QLabel(dialog);
    m_error->setObjectName(QStringLiteral("aiVaultUnlockError"));
    m_error->setWordWrap(true);
    m_error->setVisible(false);
    layout->addWidget(m_error);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto* unlock = new QPushButton(text("Unlock"), dialog);
    unlock->setObjectName(QStringLiteral("aiVaultUnlockButton"));
    unlock->setDefault(true);
    auto* cancel = new QPushButton(text("Cancel"), dialog);
    cancel->setObjectName(QStringLiteral("aiVaultUnlockCancel"));
    cancel->setStyleSheet(ui::kSecondaryButtonStyle);
    buttons->addWidget(unlock);
    buttons->addWidget(cancel);
    layout->addLayout(buttons);
    connect(unlock, &QPushButton::clicked, this, &AiVaultUnlockDialogPresenter::tryPassphrase);
    connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    connect(dialog, &QDialog::rejected, this, [this] { finish(false); });
    dialog->open();
    m_passphrase->setFocus();
    if (!m_window.isNull() && !m_window->isActiveWindow()) {
        QApplication::alert(m_window.data());
    }
}

void AiVaultUnlockDialogPresenter::tryPassphrase() {
    if (m_dialog.isNull() || m_passphrase.isNull() || !m_try) {
        return;
    }
    const QString passphrase = m_passphrase->text();
    m_passphrase->clear();
    const std::expected<void, QString> tried = m_try(passphrase);
    if (!tried) {
        m_error->setText(tried.error());
        m_error->setVisible(true);
        m_passphrase->setFocus();
        return;
    }
    const QPointer<QDialog> dialog = m_dialog;
    finish(true);
    if (!dialog.isNull()) {
        dialog->disconnect(this);
        dialog->accept();
    }
}

QDialog* AiVaultUnlockDialogPresenter::dialog() const {
    return m_dialog.data();
}

void AiVaultUnlockDialogPresenter::withdraw() {
    if (!m_dialog.isNull()) {
        m_dialog->reject();  // answers closed(false) through rejected
    }
}

void AiVaultUnlockDialogPresenter::finish(bool unlocked) {
    const Closed closed = std::exchange(m_closed, {});
    m_try = {};
    m_dialog.clear();
    if (closed) {
        closed(unlocked);
    }
}

}  // namespace sak::ai
