// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file fake_jwks.h
/// @brief A test issuer's RSA key: a fresh 2048-bit key from Windows CNG, its JWKS document, and
///        RS256 ID tokens signed with it, for the ID-token and Sign in with ChatGPT tests.

#include <QByteArray>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <cstring>

#include <windows.h>

#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace sak::test {

class FakeRsaSigner {
public:
    static constexpr ULONG kBits = 2048;

    FakeRsaSigner() {
        if (!BCRYPT_SUCCESS(
                BCryptOpenAlgorithmProvider(&m_algorithm, BCRYPT_RSA_ALGORITHM, nullptr, 0)) ||
            !BCRYPT_SUCCESS(BCryptGenerateKeyPair(m_algorithm, &m_key, kBits, 0)) ||
            !BCRYPT_SUCCESS(BCryptFinalizeKeyPair(m_key, 0))) {
            return;
        }
        ULONG size = 0;
        if (!BCRYPT_SUCCESS(
                BCryptExportKey(m_key, nullptr, BCRYPT_RSAPUBLIC_BLOB, nullptr, 0, &size, 0))) {
            return;
        }
        QByteArray blob(static_cast<qsizetype>(size), '\0');
        if (!BCRYPT_SUCCESS(BCryptExportKey(m_key,
                                            nullptr,
                                            BCRYPT_RSAPUBLIC_BLOB,
                                            reinterpret_cast<PUCHAR>(blob.data()),
                                            size,
                                            &size,
                                            0))) {
            return;
        }
        BCRYPT_RSAKEY_BLOB header{};
        std::memcpy(&header, blob.constData(), sizeof(header));
        m_exponent = blob.mid(sizeof(header), static_cast<qsizetype>(header.cbPublicExp));
        m_modulus = blob.mid(static_cast<qsizetype>(sizeof(header) + header.cbPublicExp),
                             static_cast<qsizetype>(header.cbModulus));
    }
    ~FakeRsaSigner() {
        if (m_key != nullptr) {
            BCryptDestroyKey(m_key);
        }
        if (m_algorithm != nullptr) {
            BCryptCloseAlgorithmProvider(m_algorithm, 0);
        }
    }
    FakeRsaSigner(const FakeRsaSigner&) = delete;
    FakeRsaSigner& operator=(const FakeRsaSigner&) = delete;
    FakeRsaSigner(FakeRsaSigner&&) = delete;
    FakeRsaSigner& operator=(FakeRsaSigner&&) = delete;

    [[nodiscard]] bool valid() const { return !m_modulus.isEmpty() && !m_exponent.isEmpty(); }
    [[nodiscard]] const QByteArray& modulus() const { return m_modulus; }
    [[nodiscard]] const QByteArray& exponent() const { return m_exponent; }

    [[nodiscard]] static QByteArray base64Url(const QByteArray& bytes) {
        return bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    }

    /// The JWKS document with this key under @p kid.
    [[nodiscard]] QByteArray jwks(const QString& kid) const {
        const QJsonObject key{{QStringLiteral("kty"), QStringLiteral("RSA")},
                              {QStringLiteral("kid"), kid},
                              {QStringLiteral("use"), QStringLiteral("sig")},
                              {QStringLiteral("alg"), QStringLiteral("RS256")},
                              {QStringLiteral("n"), QString::fromLatin1(base64Url(m_modulus))},
                              {QStringLiteral("e"), QString::fromLatin1(base64Url(m_exponent))}};
        return QJsonDocument(QJsonObject{{QStringLiteral("keys"), QJsonArray{key}}})
            .toJson(QJsonDocument::Compact);
    }

    /// RSASSA-PKCS1-v1_5 SHA-256 of @p message.
    [[nodiscard]] QByteArray sign(const QByteArray& message) const {
        QByteArray digest = QCryptographicHash::hash(message, QCryptographicHash::Sha256);
        BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
        ULONG size = 0;
        if (!BCRYPT_SUCCESS(BCryptSignHash(m_key,
                                           &padding,
                                           reinterpret_cast<PUCHAR>(digest.data()),
                                           static_cast<ULONG>(digest.size()),
                                           nullptr,
                                           0,
                                           &size,
                                           BCRYPT_PAD_PKCS1))) {
            return {};
        }
        QByteArray signature(static_cast<qsizetype>(size), '\0');
        if (!BCRYPT_SUCCESS(BCryptSignHash(m_key,
                                           &padding,
                                           reinterpret_cast<PUCHAR>(digest.data()),
                                           static_cast<ULONG>(digest.size()),
                                           reinterpret_cast<PUCHAR>(signature.data()),
                                           size,
                                           &size,
                                           BCRYPT_PAD_PKCS1))) {
            return {};
        }
        return signature;
    }

    /// A compact JWS: base64url(header).base64url(claims).base64url(signature).
    [[nodiscard]] QByteArray token(const QJsonObject& header, const QJsonObject& claims) const {
        const QByteArray signed_part =
            base64Url(QJsonDocument(header).toJson(QJsonDocument::Compact)) + '.' +
            base64Url(QJsonDocument(claims).toJson(QJsonDocument::Compact));
        return signed_part + '.' + base64Url(sign(signed_part));
    }

private:
    BCRYPT_ALG_HANDLE m_algorithm{nullptr};
    BCRYPT_KEY_HANDLE m_key{nullptr};
    QByteArray m_modulus;
    QByteArray m_exponent;
};

}  // namespace sak::test
