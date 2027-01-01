// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file rsa_signature.cpp
/// @brief RSA PKCS #1 v1.5 verification through Windows CNG.

#include "sak/rsa_signature.h"

#include <QStringList>

#include <string_view>

#include <windows.h>

#include <bcrypt.h>
#include <wincrypt.h>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

namespace sak {

namespace {

constexpr int kBitsPerByte = 8;

/// Owns a CNG key handle.
class KeyHandle {
public:
    KeyHandle() = default;
    ~KeyHandle() {
        if (m_handle != nullptr) {
            BCryptDestroyKey(m_handle);
        }
    }
    KeyHandle(const KeyHandle&) = delete;
    KeyHandle& operator=(const KeyHandle&) = delete;
    KeyHandle(KeyHandle&&) = delete;
    KeyHandle& operator=(KeyHandle&&) = delete;

    [[nodiscard]] BCRYPT_KEY_HANDLE* out() { return &m_handle; }
    [[nodiscard]] BCRYPT_KEY_HANDLE get() const { return m_handle; }

private:
    BCRYPT_KEY_HANDLE m_handle{nullptr};
};

/// Owns a CNG algorithm provider handle.
class AlgorithmHandle {
public:
    AlgorithmHandle() = default;
    ~AlgorithmHandle() {
        if (m_handle != nullptr) {
            BCryptCloseAlgorithmProvider(m_handle, 0);
        }
    }
    AlgorithmHandle(const AlgorithmHandle&) = delete;
    AlgorithmHandle& operator=(const AlgorithmHandle&) = delete;
    AlgorithmHandle(AlgorithmHandle&&) = delete;
    AlgorithmHandle& operator=(AlgorithmHandle&&) = delete;

    [[nodiscard]] BCRYPT_ALG_HANDLE* out() { return &m_handle; }
    [[nodiscard]] BCRYPT_ALG_HANDLE get() const { return m_handle; }

private:
    BCRYPT_ALG_HANDLE m_handle{nullptr};
};

LPCWSTR cngHashName(RsaDigest digest_kind) {
    switch (digest_kind) {
    case RsaDigest::Sha1:
        return BCRYPT_SHA1_ALGORITHM;
    case RsaDigest::Sha256:
        return BCRYPT_SHA256_ALGORITHM;
    case RsaDigest::Sha384:
        return BCRYPT_SHA384_ALGORITHM;
    case RsaDigest::Sha512:
        return BCRYPT_SHA512_ALGORITHM;
    }
    return BCRYPT_SHA512_ALGORITHM;  // unreachable: every enumerator is handled above
}

QByteArray withoutLeadingZeros(const QByteArray& value) {
    qsizetype first = 0;
    while (first < value.size() - 1 && value.at(first) == '\0') {
        ++first;
    }
    return value.mid(first);
}

std::expected<void, QString> verifyWithKey(BCRYPT_KEY_HANDLE key,
                                           RsaDigest digest_kind,
                                           const QByteArray& digest,
                                           const QByteArray& signature) {
    DWORD key_bits = 0;
    ULONG written = 0;
    if (BCryptGetProperty(key,
                          BCRYPT_KEY_LENGTH,
                          reinterpret_cast<PUCHAR>(&key_bits),
                          sizeof(key_bits),
                          &written,
                          0) != 0) {
        return std::unexpected(QStringLiteral("Windows could not read the RSA key's length"));
    }
    if (static_cast<int>(key_bits) < kMinRsaModulusBits) {
        return std::unexpected(QStringLiteral("The RSA key is %1 bits; at least %2 are required")
                                   .arg(key_bits)
                                   .arg(kMinRsaModulusBits));
    }
    // An OpenPGP MPI drops leading zero bytes, so a signature can be shorter than the modulus.
    const qsizetype modulus_bytes = static_cast<qsizetype>(key_bits) / kBitsPerByte;
    const QByteArray value = withoutLeadingZeros(signature);
    if (value.size() > modulus_bytes) {
        return std::unexpected(QStringLiteral("The RSA signature is longer than its key"));
    }
    QByteArray padded = QByteArray(modulus_bytes - value.size(), '\0') + value;
    QByteArray hashed = digest;
    BCRYPT_PKCS1_PADDING_INFO padding{cngHashName(digest_kind)};
    const NTSTATUS status = BCryptVerifySignature(key,
                                                  &padding,
                                                  reinterpret_cast<PUCHAR>(hashed.data()),
                                                  static_cast<ULONG>(hashed.size()),
                                                  reinterpret_cast<PUCHAR>(padded.data()),
                                                  static_cast<ULONG>(padded.size()),
                                                  BCRYPT_PAD_PKCS1);
    if (status != 0) {
        return std::unexpected(QStringLiteral("The RSA signature does not verify"));
    }
    return {};
}

/// The DER bytes inside a PEM "PUBLIC KEY" block.
std::expected<QByteArray, QString> derFromPem(const QByteArray& pem) {
    const QStringList lines = QString::fromLatin1(pem).split(QLatin1Char('\n'));
    QByteArray base64;
    bool inside = false;
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (line == QStringLiteral("-----BEGIN PUBLIC KEY-----")) {
            inside = true;
        } else if (line == QStringLiteral("-----END PUBLIC KEY-----")) {
            const auto decoded =
                QByteArray::fromBase64Encoding(base64, QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded || decoded.decoded.isEmpty()) {
                break;
            }
            return decoded.decoded;
        } else if (inside) {
            base64.append(line.toLatin1());
        }
    }
    return std::unexpected(QStringLiteral("The public key is not a PEM \"PUBLIC KEY\" block"));
}

}  // namespace

std::expected<void, QString> verifyRsaPkcs1(const QByteArray& modulus,
                                            const QByteArray& exponent,
                                            RsaDigest digest_kind,
                                            const QByteArray& digest,
                                            const QByteArray& signature) {
    const QByteArray n_value = withoutLeadingZeros(modulus);
    const QByteArray e_value = withoutLeadingZeros(exponent);
    if (n_value.isEmpty() || e_value.isEmpty()) {
        return std::unexpected(QStringLiteral("The RSA key is empty"));
    }
    BCRYPT_RSAKEY_BLOB header{};
    header.Magic = BCRYPT_RSAPUBLIC_MAGIC;
    header.BitLength = static_cast<ULONG>(n_value.size() * kBitsPerByte);
    header.cbPublicExp = static_cast<ULONG>(e_value.size());
    header.cbModulus = static_cast<ULONG>(n_value.size());
    QByteArray blob(reinterpret_cast<const char*>(&header), sizeof(header));
    blob.append(e_value);
    blob.append(n_value);

    AlgorithmHandle algorithm;
    KeyHandle key;
    if (BCryptOpenAlgorithmProvider(algorithm.out(), BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0 ||
        BCryptImportKeyPair(algorithm.get(),
                            nullptr,
                            BCRYPT_RSAPUBLIC_BLOB,
                            key.out(),
                            reinterpret_cast<PUCHAR>(blob.data()),
                            static_cast<ULONG>(blob.size()),
                            0) != 0) {
        return std::unexpected(QStringLiteral("Windows refused the RSA public key"));
    }
    return verifyWithKey(key.get(), digest_kind, digest, signature);
}

std::expected<void, QString> verifyRsaPkcs1WithPem(const QByteArray& pem_public_key,
                                                   RsaDigest digest_kind,
                                                   const QByteArray& digest,
                                                   const QByteArray& signature) {
    const auto der = derFromPem(pem_public_key);
    if (!der) {
        return std::unexpected(der.error());
    }
    CERT_PUBLIC_KEY_INFO* info = nullptr;
    DWORD info_size = 0;
    if (CryptDecodeObjectEx(X509_ASN_ENCODING,
                            X509_PUBLIC_KEY_INFO,
                            reinterpret_cast<const BYTE*>(der->constData()),
                            static_cast<DWORD>(der->size()),
                            CRYPT_DECODE_ALLOC_FLAG,
                            nullptr,
                            static_cast<void*>(&info),
                            &info_size) == 0) {
        return std::unexpected(QStringLiteral("The PEM public key is not a valid key"));
    }
    if (info->Algorithm.pszObjId == nullptr ||
        std::string_view(info->Algorithm.pszObjId) != std::string_view(szOID_RSA_RSA)) {
        LocalFree(info);
        return std::unexpected(QStringLiteral("The PEM public key is not an RSA key"));
    }
    KeyHandle key;
    const BOOL imported =
        CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING, info, 0, nullptr, key.out());
    LocalFree(info);
    if (imported == 0) {
        return std::unexpected(QStringLiteral("Windows refused the PEM public key"));
    }
    return verifyWithKey(key.get(), digest_kind, digest, signature);
}

}  // namespace sak
