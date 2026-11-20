// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file openpgp_packets.h
/// @brief The OpenPGP wire format (RFC 9580) as far as checking a vendor's signature needs it:
///        ASCII armor, the packet framing, v4 public-key packets and v4 signature packets.
///
/// Nothing here decides whether a signature is good; openpgp.h does that. These functions only
/// turn untrusted bytes into checked structures, so every length is bounded and every read is
/// checked against what is left. A download's signature and the key it names come from the
/// network or from a file pinned in the repository; both are parsed here.

#include <QByteArray>
#include <QByteArrayView>
#include <QDateTime>
#include <QList>
#include <QString>

#include <cstdint>
#include <expected>
#include <optional>

namespace sak::openpgp {

/// The packet tags this verifier reads; every other tag is skipped by the caller.
enum class PacketTag : quint8 {
    Signature = 2,
    PublicKey = 6,
    Marker = 10,
    Trust = 12,
    UserId = 13,
    PublicSubkey = 14,
};

/// The public-key algorithms this verifier can check (RFC 9580 section 9.1).
enum class KeyAlgorithm : quint8 {
    Rsa = 1,
    RsaSignOnly = 3,
    EdDsaLegacy = 22,
};

/// The hash algorithms a signature may name (RFC 9580 section 9.5).
enum class HashAlgorithm : quint8 {
    Md5 = 1,
    Sha1 = 2,
    Sha256 = 8,
    Sha384 = 9,
    Sha512 = 10,
    Sha224 = 11,
};

/// The signature types this verifier acts on (RFC 9580 section 5.2.1).
enum class SignatureType : quint8 {
    Binary = 0x00,
    Text = 0x01,
    GenericCertification = 0x10,
    PersonaCertification = 0x11,
    CasualCertification = 0x12,
    PositiveCertification = 0x13,
    SubkeyBinding = 0x18,
    PrimaryKeyBinding = 0x19,
    DirectKey = 0x1F,
    KeyRevocation = 0x20,
    SubkeyRevocation = 0x28,
};

/// The key-flags bit that allows a key to sign data.
inline constexpr quint8 kKeyFlagSignData = 0x02;

/// The most an armored or binary key or signature file may hold. The largest pinned key is about
/// 22 KB and a signature under 2 KB; anything near this cap is not what a vendor publishes.
inline constexpr qsizetype kMaxOpenPgpInputBytes = qsizetype{1024} * 1024;

/// One packet: its tag and its body.
struct Packet {
    quint8 tag{0};
    QByteArray body;
};

/// The binary content of every ASCII-armored block in @p data (keys and detached signatures),
/// one after another, or @p data itself when it is already binary. A block whose CRC-24 line does
/// not match is refused. A clearsigned message is not armor here: see verifyClearsigned.
[[nodiscard]] std::expected<QByteArray, QString> dearmor(const QByteArray& data);

/// Split binary OpenPGP data into packets. Old- and new-format headers are read; a partial
/// (streamed) length is refused, since neither keys nor signatures use one.
[[nodiscard]] std::expected<QList<Packet>, QString> parsePackets(QByteArrayView data);

/// A v4 public key or subkey packet.
struct PublicKeyPacket {
    QByteArray body;         ///< The whole packet body, which the fingerprint and bindings hash
    QByteArray fingerprint;  ///< SHA-1 v4 fingerprint, 20 bytes
    quint8 algorithm{0};
    QDateTime created;
    QByteArray rsa_modulus;    ///< Big-endian, for RSA
    QByteArray rsa_exponent;   ///< Big-endian, for RSA
    QByteArray ed25519_point;  ///< 32 bytes, for EdDSA on Ed25519
    bool supported{false};     ///< The algorithm is one this verifier can check
};

/// Parse a v4 public key or subkey body. An algorithm this verifier cannot check (an encryption
/// subkey, DSA) parses with supported = false, so it still has a fingerprint.
[[nodiscard]] std::expected<PublicKeyPacket, QString> parsePublicKeyBody(const QByteArray& body);

inline constexpr quint8 kSignatureVersion4 = 4;

/// A signature packet: v4, or v3 for a document signature.
struct SignaturePacket {
    /// 4, or 3 (a document signature only; openSUSE's build service makes them)
    quint8 version{kSignatureVersion4};
    quint8 type{0};
    quint8 key_algorithm{0};
    quint8 hash_algorithm{0};
    QByteArray hashed_prefix;  ///< Version through the hashed subpackets: what the trailer hashes
    QByteArray left16;         ///< The first two bytes of the digest, as the signer saw it
    QDateTime created;
    qint64 signature_lifetime_seconds{0};  ///< 0: the signature does not expire
    qint64 key_lifetime_seconds{0};        ///< 0: the key does not expire (self-signatures)
    std::optional<quint8> key_flags;
    QByteArray issuer_fingerprint;         ///< 20 bytes, when the signature names one
    QByteArray issuer_key_id;              ///< 8 bytes, when the signature names one
    QByteArray embedded_signature;  ///< Body of an embedded signature packet (a back-signature)
    QByteArray rsa_value;           ///< RSA: the signature value
    QByteArray eddsa_signature;     ///< EdDSA: R then S, 64 bytes
};

/// Parse a v4 signature body, or a v3 one (no subpackets; it hashes only its type and creation
/// time). A critical subpacket this verifier does not know makes the signature unusable, as
/// RFC 9580 requires.
[[nodiscard]] std::expected<SignaturePacket, QString> parseSignatureBody(const QByteArray& body);

/// The 8-byte key ID of a v4 fingerprint (its last 8 bytes).
[[nodiscard]] QByteArray keyIdOf(const QByteArray& fingerprint);

/// Upper-case hex of @p bytes, as fingerprints are printed.
[[nodiscard]] QString hexOf(const QByteArray& bytes);

}  // namespace sak::openpgp
