// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file rsa_signature.h
/// @brief RSA PKCS #1 v1.5 signature checks through Windows CNG (BCrypt), for a vendor's signed
///        checksum file: an OpenPGP RSA key's modulus and exponent, or an openssl-style PEM
///        public key (OPNsense signs its checksum file with `openssl dgst -sha256 -sign`).

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <expected>

namespace sak {

/// The digest an RSA signature was made over.
enum class RsaDigest : std::uint8_t {
    Sha1,
    Sha256,
    Sha384,
    Sha512,
};

/// The smallest RSA modulus accepted, in bits. Every pinned vendor key is 4096 bits.
inline constexpr int kMinRsaModulusBits = 2048;

/// True when @p signature is a valid PKCS #1 v1.5 signature over @p digest (already hashed with
/// @p digest_kind) by the RSA key (@p modulus, @p exponent), both big-endian. The error says why
/// not: a short key, a malformed key, or a signature that does not verify.
[[nodiscard]] std::expected<void, QString> verifyRsaPkcs1(const QByteArray& modulus,
                                                          const QByteArray& exponent,
                                                          RsaDigest digest_kind,
                                                          const QByteArray& digest,
                                                          const QByteArray& signature);

/// The same check with the key given as a PEM "PUBLIC KEY" (SubjectPublicKeyInfo) block.
[[nodiscard]] std::expected<void, QString> verifyRsaPkcs1WithPem(const QByteArray& pem_public_key,
                                                                 RsaDigest digest_kind,
                                                                 const QByteArray& digest,
                                                                 const QByteArray& signature);

}  // namespace sak
