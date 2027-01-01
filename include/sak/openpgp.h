// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file openpgp.h
/// @brief Checks a vendor's OpenPGP signature against a key pinned in the repository.
///
/// The Image Flasher's downloads are verified against the vendor's own signature wherever the
/// vendor signs: Ubuntu's SHA256SUMS.gpg, Debian's SHA256SUMS.sign, Fedora's clearsigned CHECKSUM,
/// Arch's signature over the ISO itself, and so on. The keys are pinned (resources/image_catalog/
/// keys, fingerprints in the catalog), so nothing here consults a keyserver or a web of trust: a
/// signature is good only when a pinned certificate made it, while the signing key was valid.
///
/// What is checked, as gpgv checks it:
///  - each pinned certificate's self-signatures, subkey bindings (and a signing subkey's
///    back-signature), expiry and revocation;
///  - the signature's own digest, issuer, creation time, expiry and algorithm;
///  - RSA (through Windows CNG) and EdDSA on Ed25519 (through the vendored Monocypher).
/// A document signature over SHA-1 or MD5 is refused; a self-signature over SHA-1 on a pinned key
/// is accepted, since the key is trusted by its pinned fingerprint and not by that signature.

#include "sak/openpgp_packets.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QDateTime>
#include <QList>
#include <QString>

#include <expected>
#include <memory>

namespace sak::openpgp {

/// A key as the verifier uses it, once its certificate has bound it.
struct BoundKey {
    PublicKeyPacket packet;
    QDateTime expires;  ///< Invalid: does not expire
    QDateTime revoked;  ///< Invalid: not revoked
    bool can_sign{false};
};

/// A pinned certificate: its primary key and the subkeys a valid binding ties to it.
struct Certificate {
    BoundKey primary;
    QList<BoundKey> subkeys;
    QStringList user_ids;  ///< The user IDs a valid self-signature certifies
};

/// Parse every certificate in @p data (armored or binary), checking each self-signature. A
/// certificate with no valid self-signature is refused, as is a subkey with no valid binding.
[[nodiscard]] std::expected<QList<Certificate>, QString> parseCertificates(const QByteArray& data);

/// The cryptographic check alone: is @p signature, whose data digest (with its trailer) is
/// @p digest, a valid signature by @p key? Says nothing about expiry, revocation or pinning.
[[nodiscard]] std::expected<void, QString> verifySignatureWithKey(const SignaturePacket& signature,
                                                                  const QByteArray& digest,
                                                                  const PublicKeyPacket& key);

/// Who made a signature that verified.
struct VerifiedSignature {
    QByteArray primary_fingerprint;  ///< The pinned certificate's primary fingerprint
    QByteArray signing_fingerprint;  ///< The primary or the subkey that signed
    QDateTime created;
};

/// Hashes the data a signature covers, then the signature's own trailer.
class SignedDataHasher {
public:
    explicit SignedDataHasher(const SignaturePacket& signature);
    ~SignedDataHasher();
    SignedDataHasher(const SignedDataHasher&) = delete;
    SignedDataHasher& operator=(const SignedDataHasher&) = delete;
    SignedDataHasher(SignedDataHasher&&) noexcept;
    SignedDataHasher& operator=(SignedDataHasher&&) noexcept;

    /// False when the signature's hash algorithm is not one this verifier computes.
    [[nodiscard]] bool isValid() const;
    /// Add signed data. A text signature (type 0x01) sees each bare LF as CR LF, as RFC 9580
    /// canonical text requires, even across chunk boundaries.
    void addData(QByteArrayView data);
    /// The digest of everything added, then the trailer. Call once.
    [[nodiscard]] QByteArray finish();

private:
    std::unique_ptr<QCryptographicHash> m_hash;
    QByteArray m_hashed_prefix;
    bool m_text{false};
    bool m_v3{false};  ///< A v3 signature: no trailer
    bool m_last_was_cr{false};
};

/// Checks one or more detached signatures over data fed in pieces, such as a multi-gigabyte image.
/// At least one signature must come from a pinned certificate and verify; a signature from a
/// pinned key that does not verify fails the check; signatures by other keys are ignored.
class DetachedSignatureCheck {
public:
    /// Parse @p signature_file (armored or binary) against @p certificates. With
    /// @p text_only, every signature must be a canonical-text signature (a clearsigned message).
    [[nodiscard]] static std::expected<DetachedSignatureCheck, QString> create(
        const QByteArray& signature_file,
        const QList<Certificate>& certificates,
        bool text_only = false);

    /// True when at least one signature in the file names a pinned key. When false the file may
    /// be a release signed with a key this build does not pin yet, which is not tampering.
    [[nodiscard]] bool signedByPinnedKey() const { return !m_pending.isEmpty(); }

    void addData(QByteArrayView data);
    /// The result once every byte has been added, judged at @p now.
    [[nodiscard]] std::expected<VerifiedSignature, QString> finish(const QDateTime& now);

private:
    struct Pending {
        SignaturePacket signature;
        std::shared_ptr<SignedDataHasher> hasher;
    };
    DetachedSignatureCheck() = default;

    QList<Certificate> m_certificates;
    QList<Pending> m_pending;
    QStringList m_unpinned_issuers;
};

/// A detached signature over bytes already in memory (a checksum file).
[[nodiscard]] std::expected<VerifiedSignature, QString> verifyDetached(
    const QByteArray& signature_file,
    const QByteArray& data,
    const QList<Certificate>& certificates,
    const QDateTime& now);

/// A clearsigned message's text, once its signature verified.
struct ClearsignedText {
    QByteArray text;  ///< The signed lines, dash-unescaped, joined with LF
    VerifiedSignature signer;
};

/// Verify a clearsigned message (Fedora's CHECKSUM) and return only the text the signature covers,
/// so nothing outside it can be read as a checksum.
[[nodiscard]] std::expected<ClearsignedText, QString> verifyClearsigned(
    const QByteArray& message, const QList<Certificate>& certificates, const QDateTime& now);

}  // namespace sak::openpgp
