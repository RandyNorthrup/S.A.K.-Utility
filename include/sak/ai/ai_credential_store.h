// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

class AiCredentialStoreTests;

namespace sak::ai {

class CredentialStore {
    friend class ::AiCredentialStoreTests;

public:
    [[nodiscard]] static bool isPersistentStorageAvailable() noexcept;
    [[nodiscard]] static QString loadApiKey(QString* error_message = nullptr);
    [[nodiscard]] static bool saveApiKey(const QString& api_key, QString* error_message = nullptr);
    [[nodiscard]] static bool deleteApiKey(QString* error_message = nullptr);
    [[nodiscard]] static QString credentialFilePath();
    /// loadApiKey / saveApiKey / deleteApiKey on the OpenAI record format at @p path (the model
    /// credential store keeps openai_api_key.dpapi.json as OpenAI's "this PC" key record,
    /// plan 4.3).
    [[nodiscard]] static QString loadApiKeyAt(const QString& path, QString* error_message);
    [[nodiscard]] static bool saveApiKeyAt(const QString& path,
                                           const QString& api_key,
                                           QString* error_message);
    [[nodiscard]] static bool deleteApiKeyAt(const QString& path, QString* error_message);

    /// What S.A.K. 0.9.3's OpenAI key record at @p path holds, for its one-time move into the
    /// model key vault (owner ruling D15): no file, the key, a record DPAPI will not open here
    /// (made on another PC or for another Windows user), or a file that is not a key record.
    struct LegacyApiKey {
        enum class State : std::uint8_t {
            Missing,
            Read,
            Foreign,
            Unusable,
        };
        State state{State::Missing};
        QString key;
        QString error;
    };
    [[nodiscard]] static LegacyApiKey readLegacyApiKey(const QString& path);

#ifdef SAK_AI_TEST_HOOKS
    /// Test-only (SAK_AI_TEST_HOOKS): every user-bound API (DPAPI, the current-user DACL) fails,
    /// as on a PC or a Windows user the material was not made for.
    static void setUserBoundApisFailForTesting(bool fail);
#endif  // SAK_AI_TEST_HOOKS

    /// The one way a credential file is written (F-L4-1): into its folder held without following
    /// a link, under a random name created with CREATE_NEW, restricted to this user (NTFS; a
    /// FAT32 or exFAT stick stores no ACL), then published under its name by a rename relative
    /// to the held folder. Nothing is published on any failure.
    [[nodiscard]] static std::expected<void, QString> writeCredentialFile(
        const QString& path, const QByteArray& payload);
    /// Removes the credential file at @p path through its held folder: a link at the name is
    /// removed itself, never what it points at. No file (or no folder) is not an error.
    [[nodiscard]] static std::expected<void, QString> removeCredentialFile(const QString& path);
    /// The bytes of the credential file at @p path, at most @p max_bytes; empty optional when
    /// there is no file. A link at the name, or anything but an ordinary file, is refused.
    [[nodiscard]] static std::expected<std::optional<QByteArray>, QString> readCredentialFile(
        const QString& path, qint64 max_bytes);

    /// @brief DPAPI current-user protection for authenticated local state.
    /// Purpose is mandatory entropy that prevents ciphertext reuse across record types.
    [[nodiscard]] static std::expected<QByteArray, QString> protectCurrentUserData(
        const QByteArray& plaintext, const QByteArray& purpose);
    [[nodiscard]] static std::expected<QByteArray, QString> unprotectCurrentUserData(
        const QByteArray& ciphertext, const QByteArray& purpose);

    [[nodiscard]] static QString redactSecrets(const QString& text);

    /// @brief redactSecrets applied to a JSON document, VALUE BY VALUE.
    ///
    /// Do not reach for redactSecrets() on serialized JSON instead: the assignment pattern
    /// rewrites `"token":"abc"` to `token=[redacted]`, which deletes the quotes and the colon and
    /// destroys the document, so the re-parse fails and the record is lost. This walks the tree so
    /// the structure is never touched:
    ///   - a value whose KEY names a secret (sak::ai::keyNamesASecret: password, access_token,
    ///     client_secret, Authorization, Cookie, ...) is replaced wholesale, whatever it holds;
    ///   - any other string value is passed through redactSecrets(), which catches a secret
    ///     embedded in captured stdout;
    ///   - objects and arrays are walked recursively; non-string scalars are left alone.
    [[nodiscard]] static QJsonObject redactSecretsInJson(const QJsonObject& object);

#ifdef SAK_AI_TEST_HOOKS
private:
    // Test-only (compiled only into tests that define SAK_AI_TEST_HOOKS): observe the buffers
    // the store wipes, and drive the decrypt path directly.
    static void setDpapiPlaintextWipeObserverForTesting(
        std::function<void(const QByteArray&)> observer);
    static void setCredentialDecryptInputWipeObserverForTesting(
        std::function<void(const QByteArray&)> observer);
    [[nodiscard]] static QString decryptCredentialBytesForTesting(QByteArray encrypted,
                                                                  QString* error_message);
    // loadApiKey / saveApiKey against a caller-chosen file, so the file format and the DACL can
    // be tested in a temporary directory instead of the shared portable data root.
    [[nodiscard]] static QString loadApiKeyFromPathForTesting(const QString& path,
                                                              QString* error_message);
    [[nodiscard]] static bool saveApiKeyToPathForTesting(const QString& path,
                                                         const QString& api_key,
                                                         QString* error_message);
    [[nodiscard]] static bool deleteApiKeyAtPathForTesting(const QString& path,
                                                           QString* error_message);
#endif  // SAK_AI_TEST_HOOKS
};

}  // namespace sak::ai
