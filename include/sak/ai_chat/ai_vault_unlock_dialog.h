// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_vault_gate.h"

#include <QObject>
#include <QPointer>

class QDialog;
class QLabel;
class QLineEdit;
class QWidget;

/// @file ai_vault_unlock_dialog.h
/// @brief The native key-vault unlock dialog the turn engine opens before a turn's first request
/// when the vault's optional passphrase is on (IAiVaultUnlockPresenter). One window-modal dialog,
/// opened with open() and never exec(): a passphrase field, Unlock and Cancel. A wrong passphrase
/// shows the vault's plain refusal and the dialog stays open; the field is cleared after every
/// try, so the passphrase does not linger in the widget. Cancel, Esc or withdraw() close it with
/// the vault still locked. A window in the background is alerted (QApplication::alert).

namespace sak::ai {

class AiVaultUnlockDialogPresenter final
    : public QObject
    , public IAiVaultUnlockPresenter {
    Q_OBJECT

public:
    /// @p window is the dialog's parent (not owned).
    explicit AiVaultUnlockDialogPresenter(QWidget* window, QObject* parent = nullptr);
    ~AiVaultUnlockDialogPresenter() override;
    AiVaultUnlockDialogPresenter(const AiVaultUnlockDialogPresenter&) = delete;
    AiVaultUnlockDialogPresenter& operator=(const AiVaultUnlockDialogPresenter&) = delete;
    AiVaultUnlockDialogPresenter(AiVaultUnlockDialogPresenter&&) = delete;
    AiVaultUnlockDialogPresenter& operator=(AiVaultUnlockDialogPresenter&&) = delete;

    void ask(Try attempt, Closed closed) override;
    void withdraw() override;

    /// The open dialog; null when none is open. Defined out of line: QPointer<QDialog>::data()
    /// needs the complete QDialog, which this header only declares.
    [[nodiscard]] QDialog* dialog() const;

private:
    void tryPassphrase();
    void finish(bool unlocked);

    QPointer<QWidget> m_window;
    QPointer<QDialog> m_dialog;
    QPointer<QLineEdit> m_passphrase;
    QPointer<QLabel> m_error;
    Try m_try;
    Closed m_closed;
};

}  // namespace sak::ai
