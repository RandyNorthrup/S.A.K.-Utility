// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_credential_store.h
/// @brief Where a model vendor's credential is kept: the app folder's key vault, or this session.
///
/// Owner ruling D15 (2026-11-19, docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 0 and 4.3), which replaced
/// D7. The vault, data/credentials/model_vault.sakvault, is the ONLY place S.A.K. stores a model
/// credential (API keys, OAuth and refresh tokens, sign-in results): never a DPAPI record, the
/// Credential Manager, the registry, %APPDATA% or %LOCALAPPDATA%, nothing outside the app folder.
///
///  - By default the vault has no passphrase: its records are stored in the file as they are, so
///    they work on any PC the drive is plugged into with nothing to type. Nothing pretends to hide
///    them: the settings say so (kModelVaultPlainWarning). The file keeps the current user's
///    restrictive DACL where the volume stores ACLs, and lives only under data/credentials.
///  - With the optional passphrase turned on, the vault is encrypted by sak::encryptData
///    (PBKDF2-HMAC-SHA256 at the vault's own 600,000 iterations, AES-256-CBC, HMAC-SHA256
///    encrypt-then-MAC) under a versioned header, and unlocked once per run the first time AI is
///    used. Turning it on re-encrypts the existing records; turning it off asks for the passphrase,
///    then stores them plainly again. A wrong passphrase gets a plain refusal with no hint. Reset
///    deletes the vault; there is no recovery.
///  - "This session only" keys are held in memory by ModelCredentialSource; nothing is written.
///
/// The vault's records and passphrase are held in memory only while it is open, in buffers wiped
/// (sak::secure_wiper) on lock, on reset and when the vault goes away (exit), and the keys it
/// loaded leave the ModelCredentialSource then too. Every save rewrites the whole vault through
/// sak::no_follow. S.A.K. 0.9.3's openai_api_key.dpapi.json is moved into the vault once
/// (migrateLegacyOpenAiKey) and never written again.

#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_vendor.h"

#include <QByteArray>
#include <QJsonObject>
#include <QMutex>
#include <QString>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace sak::ai {

/// The record kinds of plan 4.3.
enum class ModelCredentialKind : std::uint8_t {
    ApiKey,        ///< {key, origin}
    OAuth,         ///< {access_token, refresh_token, expires_at, scope, client_id, origin, ...}
    Registration,  ///< {client_id, account_hash}: an issued client id, kept across sign-out
    HostId,        ///< {host_id}: SIWC's ext_agent_host_id, stable per S.A.K. folder
};

/// "api_key", "oauth", "registration", "host_id".
[[nodiscard]] QString modelCredentialKindName(ModelCredentialKind kind);
[[nodiscard]] std::optional<ModelCredentialKind> modelCredentialKindFromName(const QString& name);

/// The vault's own PBKDF2 iteration count (the library default of 100,000 is below current
/// guidance for a passphrase that guards cloud accounts).
inline constexpr int kModelVaultPbkdf2Iterations = 600'000;
/// The most iterations a vault header may ask for (a hostile header cannot make unlocking hang).
inline constexpr int kModelVaultMaxPbkdf2Iterations = 10'000'000;
inline constexpr int kModelVaultFormatVersion = 1;
inline constexpr qint64 kModelVaultMaxBytes = 4LL * 1024 * 1024;
/// The shortest passphrase the vault takes: at least what the redactor registers by value
/// (kMinRegisteredSecretChars), so an open vault's passphrase can never reach a log unredacted.
inline constexpr qsizetype kModelVaultMinPassphraseChars = 12;
// The texts below are shown to the technician, and the key move's two always pass through
// redactSecrets on the way (the AI tab's log, the chat page's notice). It rewrites whatever reads
// as a secret's assignment, "passphrase: ..." among them, to "passphrase=[redacted]", so none may
// read that way: test_ai_model_credential_store holds each to it.
/// What a wrong passphrase is told: nothing about why.
inline constexpr const char* kModelVaultWrongPassphrase = "The vault passphrase is not correct.";
/// The settings' sentence for a vault with no passphrase (D15: said plainly).
inline constexpr const char* kModelVaultPlainWarning =
    "Without a passphrase, anyone with the drive can read the saved keys.";
/// What the one-time move of S.A.K. 0.9.3's OpenAI key says (migrateLegacyOpenAiKey) when the
/// vault it went into has no passphrase: kModelVaultPlainWarning, said of the moved key (D21).
inline constexpr const char* kModelVaultLegacyKeyMovedPlain =
    "The OpenAI key S.A.K. 0.9.3 saved was moved into the app folder's key vault, which has no "
    "passphrase, so anyone with the drive can read that key now. Set a passphrase in AI Accounts "
    "to encrypt it.";
/// The same move into a vault that has a passphrase (AI Accounts, after Unlock).
inline constexpr const char* kModelVaultLegacyKeyMovedProtected =
    "The OpenAI key S.A.K. 0.9.3 saved was moved into the app folder's key vault, where the "
    "vault's passphrase protects it.";
/// The accounts dialog's sentence about where the keys are.
inline constexpr const char* kModelVaultTravelsNote =
    "Saved keys are kept in the app folder's key vault and travel with the drive; they are "
    "protected only by the vault's passphrase, when one is set.";

class ModelCredentialVault {
public:
    explicit ModelCredentialVault(QString path);
    ~ModelCredentialVault();
    ModelCredentialVault(const ModelCredentialVault&) = delete;
    ModelCredentialVault& operator=(const ModelCredentialVault&) = delete;

    /// data/credentials/model_vault.sakvault.
    [[nodiscard]] static QString defaultPath();
    [[nodiscard]] const QString& path() const noexcept { return m_path; }
    [[nodiscard]] bool exists() const;
    /// True when the file on disk is passphrase-protected; false for a plain vault or none.
    [[nodiscard]] std::expected<bool, QString> isProtected() const;
    /// The records are in memory (opened, unlocked, or a new vault not written yet).
    [[nodiscard]] bool isOpen() const;
    /// True while the open vault has a passphrase.
    [[nodiscard]] bool hasPassphrase() const;

    /// Opens a vault with no passphrase (an empty one when there is no file; it is written on the
    /// first save). Refused for a protected vault: unlock() it.
    [[nodiscard]] std::expected<void, QString> open();
    /// Opens a protected vault.
    [[nodiscard]] std::expected<void, QString> unlock(const QString& passphrase);
    /// Wipes the records and the passphrase from memory; the file stays as it is.
    void lock();
    /// Deletes the vault ("Reset vault": there is no recovery) and locks.
    [[nodiscard]] std::expected<void, QString> reset();
    /// Turns the passphrase on: the open vault is written encrypted under @p passphrase.
    [[nodiscard]] std::expected<void, QString> protect(const QString& passphrase);
    /// Turns it off: @p passphrase must be the vault's; the records are then written plainly.
    [[nodiscard]] std::expected<void, QString> unprotect(const QString& passphrase);

    /// The vendor and kind of every record: from the records while open, from the file's header
    /// while it is locked (nothing secret). Empty when there is no vault.
    [[nodiscard]] std::expected<QVector<std::pair<QString, ModelCredentialKind>>, QString> index()
        const;
    /// The fields of @p vendor_id's @p kind record; empty when there is none. Refused while not
    /// open.
    [[nodiscard]] std::expected<std::optional<QJsonObject>, QString> record(
        const QString& vendor_id, ModelCredentialKind kind) const;
    /// Replaces (or adds) one record and rewrites the whole vault. Refused while not open.
    [[nodiscard]] std::expected<void, QString> putRecord(const QString& vendor_id,
                                                         ModelCredentialKind kind,
                                                         const QJsonObject& fields);
    [[nodiscard]] std::expected<void, QString> removeRecord(const QString& vendor_id,
                                                            ModelCredentialKind kind);
    /// Reads the file back as a fresh open would and compares @p vendor_id's @p kind record
    /// with @p fields (a write confirmed before anything that depends on it is deleted).
    [[nodiscard]] std::expected<void, QString> confirmOnDisk(const QString& vendor_id,
                                                             ModelCredentialKind kind,
                                                             const QJsonObject& fields) const;

#ifdef SAK_AI_TEST_HOOKS
    /// Test-only (SAK_AI_TEST_HOOKS): sees each buffer lock() wiped, after the wipe.
    static void setWipeObserverForTesting(std::function<void(const QByteArray&)> observer);
#endif  // SAK_AI_TEST_HOOKS

private:
    [[nodiscard]] std::expected<void, QString> saveLocked(const QJsonObject& document,
                                                          const QByteArray& passphrase);
    [[nodiscard]] QJsonObject documentLocked() const;
    void wipeLocked();

    mutable QMutex m_mutex;
    QString m_path;
    bool m_open{false};
    QByteArray m_plaintext;   ///< the vault's JSON document while open
    QByteArray m_passphrase;  ///< UTF-8, while a protected vault is open: each save re-encrypts
};

/// Each vendor's credential in its place, loaded into a ModelCredentialSource.
class ModelCredentialStore {
public:
    /// @p directory holds the vault (data/credentials by default).
    explicit ModelCredentialStore(std::shared_ptr<ModelCredentialSource> source,
                                  QString directory = QString());
    /// Locks the vault: its keys leave the source and its buffers are wiped.
    ~ModelCredentialStore();
    ModelCredentialStore(const ModelCredentialStore&) = delete;
    ModelCredentialStore& operator=(const ModelCredentialStore&) = delete;

    [[nodiscard]] ModelCredentialVault& vault() noexcept { return m_vault; }
    [[nodiscard]] const ModelCredentialSource& source() const noexcept { return *m_source; }
    [[nodiscard]] const QString& directory() const noexcept { return m_directory; }
    /// S.A.K. 0.9.3's OpenAI key record, data/credentials/openai_api_key.dpapi.json.
    [[nodiscard]] QString legacyOpenAiKeyPath() const;

    /// Where @p vendor's API key is kept: the place it was loaded from, else Vault when the
    /// vault's index lists it (a locked vault), else None.
    [[nodiscard]] ModelCredentialPlace apiKeyPlace(const QString& vendor_id) const;
    /// Saves @p api_key for @p vendor in @p place (Vault or Session), bound to the origin its
    /// endpoint resolves to, loads it into the source, and takes it out of the other place. A
    /// protected vault must be unlocked first.
    [[nodiscard]] std::expected<void, QString> saveApiKey(const ModelVendorPreset& vendor,
                                                          const QString& api_key,
                                                          ModelCredentialPlace place);
    /// Sign out / forget: the key leaves the vault and the source.
    [[nodiscard]] std::expected<void, QString> forgetApiKey(const QString& vendor_id);

    /// Opens a vault with no passphrase and loads its keys into the source; a protected vault is
    /// left for unlockVault().
    [[nodiscard]] std::expected<void, QString> openVault();
    [[nodiscard]] std::expected<void, QString> unlockVault(const QString& passphrase);
    /// Locks the vault; the keys that came from it leave the source.
    void lockVault();
    /// Deletes the vault; the keys that came from it leave the source.
    [[nodiscard]] std::expected<void, QString> resetVault();
    /// Turns the vault's passphrase on (the vault must be open) or off (the passphrase checked).
    [[nodiscard]] std::expected<void, QString> setVaultPassphrase(const QString& passphrase);
    [[nodiscard]] std::expected<void, QString> removeVaultPassphrase(const QString& passphrase);

    /// The one-time move of S.A.K. 0.9.3's OpenAI key record into the vault (D15). Where it
    /// decrypts: the key is written to the vault, the write confirmed by reading it back, the
    /// record deleted through sak::no_follow, and the key loaded. Where DPAPI will not open it (it
    /// was saved on another PC or for another Windows user) the file is kept as it is, for the PC
    /// it decrypts on, and a one-line notice says so once per run; a new OpenAI key saved in the
    /// vault retires it (saveApiKey). The notice, empty when there is nothing to say. Refused, the
    /// record kept, when the vault cannot take the key (a locked vault, a failed write) or the file
    /// is not a key record.
    [[nodiscard]] std::expected<QString, QString> migrateLegacyOpenAiKey(
        const ModelVendorPreset& openai);

    /// Any record kind in the vault, for the sign-in routes (P4).
    [[nodiscard]] std::expected<std::optional<QJsonObject>, QString> loadRecord(
        const QString& vendor_id, ModelCredentialKind kind) const;
    [[nodiscard]] std::expected<void, QString> saveRecord(const QString& vendor_id,
                                                          ModelCredentialKind kind,
                                                          const QJsonObject& fields);

private:
    [[nodiscard]] std::expected<void, QString> ensureVaultOpen();
    [[nodiscard]] std::expected<void, QString> loadVaultKeys();
    /// Deletes S.A.K. 0.9.3's OpenAI key file once the vault holds @p fields for OpenAI, read
    /// back from disk; nothing for another vendor or when there is no such file.
    [[nodiscard]] std::expected<void, QString> retireLegacyKey(const QString& vendor_id,
                                                               const QJsonObject& fields) const;
    /// Takes @p vendor_id's saved API key out of the open vault; writes nothing when there is none.
    [[nodiscard]] std::expected<void, QString> removeSavedKey(const QString& vendor_id);
    void clearVaultKeys();

    std::shared_ptr<ModelCredentialSource> m_source;
    QString m_directory;
    ModelCredentialVault m_vault;
    /// The foreign 0.9.3 key file has been mentioned this run (once is enough).
    bool m_foreign_legacy_noticed{false};
};

}  // namespace sak::ai
