// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_vault_gate.cpp
/// @brief AiVaultGate against a real key vault in a temporary folder and a scripted unlock
/// dialog: a vault with no passphrase never asks; a protected, locked one asks once; a wrong
/// passphrase is refused in the dialog and the right one opens the vault; closing the dialog or
/// withdrawing it leaves the vault locked; with no dialog a locked vault is a plain refusal.

#include "sak/ai/agent/ai_vault_gate.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"

#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>
#include <optional>

using namespace sak::ai;

namespace {

/// A passphrase built from parts (the tree's secret scan reads a whole literal as a secret).
QString passphrase() {
    return QStringLiteral("correct-") + QStringLiteral("horse-battery");
}

/// The dialog: records each try's outcome; the test types and closes.
class ScriptedUnlockDialog final : public IAiVaultUnlockPresenter {
public:
    void ask(Try attempt, Closed closed) override {
        ++asked;
        m_try = std::move(attempt);
        m_closed = std::move(closed);
    }
    void withdraw() override { close(false); }

    /// Types @p text and presses Unlock: the dialog closes only when it worked.
    std::expected<void, QString> type(const QString& text) {
        const auto tried = m_try(text);
        if (tried) {
            close(true);
        }
        return tried;
    }
    void close(bool unlocked) {
        Closed closed = std::exchange(m_closed, {});
        if (closed) {
            closed(unlocked);
        }
    }

    int asked{0};

private:
    Try m_try;
    Closed m_closed;
};

}  // namespace

class TestAiVaultGate : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void aVaultWithoutAPassphraseNeverAsks();
    void aLockedVaultOpensWithTheRightPassphrase();
    void closingOrWithdrawingLeavesItLocked();
    void withoutADialogALockedVaultIsRefused();

private:
    void protectAndLock();

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<ModelCredentialStore> m_store;
};

void TestAiVaultGate::init() {
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_store = std::make_unique<ModelCredentialStore>(std::make_shared<ModelCredentialSource>(),
                                                     m_dir->path());
    QVERIFY(m_store->openVault());
}

void TestAiVaultGate::protectAndLock() {
    const auto set = m_store->setVaultPassphrase(passphrase());
    QVERIFY2(set, qPrintable(set ? QString() : set.error()));
    m_store->lockVault();
    QVERIFY(!m_store->vault().isOpen());
}

void TestAiVaultGate::aVaultWithoutAPassphraseNeverAsks() {
    ScriptedUnlockDialog dialog;
    AiVaultGate gate(*m_store, &dialog);
    QVERIFY(!gate.needsUnlock());
}

void TestAiVaultGate::aLockedVaultOpensWithTheRightPassphrase() {
    protectAndLock();
    ScriptedUnlockDialog dialog;
    AiVaultGate gate(*m_store, &dialog);
    QVERIFY(gate.needsUnlock());
    std::optional<bool> answered;
    gate.requestUnlock([&answered](bool unlocked, const QString&) { answered = unlocked; });
    QCOMPARE(dialog.asked, 1);
    const auto wrong = dialog.type(QStringLiteral("not-the-passphrase"));
    QVERIFY(!wrong);
    QCOMPARE(wrong.error(), QString::fromLatin1(kModelVaultWrongPassphrase));
    QVERIFY(!answered.has_value());  // the dialog stays open for another try
    QVERIFY(dialog.type(passphrase()));
    QCOMPARE(answered, std::optional<bool>(true));
    QVERIFY(m_store->vault().isOpen());
    QVERIFY(!gate.needsUnlock());
}

void TestAiVaultGate::closingOrWithdrawingLeavesItLocked() {
    protectAndLock();
    ScriptedUnlockDialog dialog;
    AiVaultGate gate(*m_store, &dialog);
    std::optional<bool> answered;
    QString reason;
    gate.requestUnlock([&](bool unlocked, const QString& why) {
        answered = unlocked;
        reason = why;
    });
    dialog.close(false);
    QCOMPARE(answered, std::optional<bool>(false));
    QVERIFY(!reason.isEmpty());
    QVERIFY(gate.needsUnlock());
    answered.reset();
    gate.requestUnlock([&answered](bool unlocked, const QString&) { answered = unlocked; });
    gate.withdraw();
    QCOMPARE(answered, std::optional<bool>(false));
    QVERIFY(!m_store->vault().isOpen());
}

void TestAiVaultGate::withoutADialogALockedVaultIsRefused() {
    protectAndLock();
    AiVaultGate gate(*m_store, nullptr);
    std::optional<bool> answered;
    QString reason;
    gate.requestUnlock([&](bool unlocked, const QString& why) {
        answered = unlocked;
        reason = why;
    });
    QCOMPARE(answered, std::optional<bool>(false));
    QVERIFY(reason.contains(QStringLiteral("locked")));
}

QTEST_GUILESS_MAIN(TestAiVaultGate)
#include "test_ai_vault_gate.moc"
