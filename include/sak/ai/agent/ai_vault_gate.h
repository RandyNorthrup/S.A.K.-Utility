// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_turn_seams.h"

#include <QString>

#include <expected>
#include <functional>

/// @file ai_vault_gate.h
/// @brief The product IAiVaultGate: a passphrase-protected key vault (L4c D15, off by default) is
/// opened in a native dialog before a turn's first request, never mid-turn, and never by the chat
/// page (docs/AI_HARNESS_PORT_PLAN.md 4.2). The passphrase goes from the dialog straight to
/// ModelCredentialStore::unlockVault; it is never kept, logged or shown to the page. A wrong one
/// gets the vault's own plain refusal in the dialog, which stays open for another try; closing it
/// leaves the vault locked and the turn fails as an auth failure.

namespace sak::ai {

class ModelCredentialStore;

/// The native passphrase dialog (the real one is AiVaultUnlockDialogPresenter, in the chat view).
class IAiVaultUnlockPresenter {
public:
    /// Tries @p passphrase; an error is shown in the dialog, which stays open.
    using Try = std::function<std::expected<void, QString>(const QString& passphrase)>;
    /// The dialog closed: @p unlocked when a try succeeded.
    using Closed = std::function<void(bool unlocked)>;

    IAiVaultUnlockPresenter() = default;
    virtual ~IAiVaultUnlockPresenter() = default;
    IAiVaultUnlockPresenter(const IAiVaultUnlockPresenter&) = delete;
    IAiVaultUnlockPresenter& operator=(const IAiVaultUnlockPresenter&) = delete;
    IAiVaultUnlockPresenter(IAiVaultUnlockPresenter&&) = delete;
    IAiVaultUnlockPresenter& operator=(IAiVaultUnlockPresenter&&) = delete;

    /// Opens the dialog and returns at once (open(), never exec()); @p closed comes once.
    virtual void ask(Try attempt, Closed closed) = 0;
    /// Closes the open dialog: its closed comes at once, not unlocked.
    virtual void withdraw() = 0;
};

class AiVaultGate final : public IAiVaultGate {
public:
    /// @p store and @p presenter are not owned and must outlive the gate. A null presenter means
    /// a locked vault cannot be opened here: the turn fails with that reason.
    AiVaultGate(ModelCredentialStore& store, IAiVaultUnlockPresenter* presenter);

    [[nodiscard]] bool needsUnlock() const override;
    void requestUnlock(Done done) override;
    void withdraw() override;

private:
    ModelCredentialStore& m_store;
    IAiVaultUnlockPresenter* m_presenter{nullptr};
    bool m_asking{false};
};

}  // namespace sak::ai
