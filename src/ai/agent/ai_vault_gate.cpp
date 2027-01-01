// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_vault_gate.h"

#include "sak/ai/ai_model_credential_store.h"
#include "sak/logger.h"

#include <utility>

namespace sak::ai {

AiVaultGate::AiVaultGate(ModelCredentialStore& store, IAiVaultUnlockPresenter* presenter)
    : m_store(store), m_presenter(presenter) {}

bool AiVaultGate::needsUnlock() const {
    const ModelCredentialVault& vault = m_store.vault();
    const std::expected<bool, QString> protected_vault = vault.isProtected();
    // A vault whose header cannot be read is not opened here: the request then fails with the
    // store's own reason, as it always has.
    return protected_vault.value_or(false) && !vault.isOpen();
}

void AiVaultGate::requestUnlock(Done done) {
    if (m_presenter == nullptr) {
        sak::logWarning("AI chat: the key vault is locked and no unlock dialog is set");
        done(false, QStringLiteral("The key vault is locked; unlock it in AI providers."));
        return;
    }
    m_asking = true;
    m_presenter->ask(
        [this](const QString& passphrase) { return m_store.unlockVault(passphrase); },
        [this, done = std::move(done)](bool unlocked) {
            m_asking = false;
            done(unlocked, unlocked ? QString() : QStringLiteral("The key vault was left locked."));
        });
}

void AiVaultGate::withdraw() {
    if (m_asking && m_presenter != nullptr) {
        m_presenter->withdraw();
    }
}

}  // namespace sak::ai
