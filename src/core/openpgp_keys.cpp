// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file openpgp_keys.cpp
/// @brief Pinned OpenPGP certificates: self-signatures, subkey bindings, expiry, revocation.

#include "sak/openpgp.h"
#include "sak/rsa_signature.h"

#include <optional>

namespace sak::openpgp {

namespace {

constexpr quint8 kKeyFramePrefix = 0x99;
constexpr quint8 kUserIdFramePrefix = 0xB4;
constexpr unsigned kByteShift = 8;
constexpr unsigned kTwoBytesShift = 16;
constexpr unsigned kThreeBytesShift = 24;
constexpr quint8 kByteMask = 0xFF;
constexpr qsizetype kBitsPerByte = 8;

/// A key as a binding signature hashes it: 0x99, a two-byte length, the body.
QByteArray keyFrame(const QByteArray& body) {
    const auto length = static_cast<quint32>(body.size());
    QByteArray frame;
    frame.append(static_cast<char>(kKeyFramePrefix));
    frame.append(static_cast<char>((length >> kByteShift) & kByteMask));
    frame.append(static_cast<char>(length & kByteMask));
    frame.append(body);
    return frame;
}

/// A user ID as a certification hashes it: 0xB4, a four-byte length, the ID.
QByteArray userIdFrame(const QByteArray& user_id) {
    const auto length = static_cast<quint32>(user_id.size());
    QByteArray frame;
    frame.append(static_cast<char>(kUserIdFramePrefix));
    frame.append(static_cast<char>((length >> kThreeBytesShift) & kByteMask));
    frame.append(static_cast<char>((length >> kTwoBytesShift) & kByteMask));
    frame.append(static_cast<char>((length >> kByteShift) & kByteMask));
    frame.append(static_cast<char>(length & kByteMask));
    frame.append(user_id);
    return frame;
}

bool isCertification(quint8 type) {
    const auto kind = static_cast<SignatureType>(type);
    return kind == SignatureType::GenericCertification ||
           kind == SignatureType::PersonaCertification ||
           kind == SignatureType::CasualCertification ||
           kind == SignatureType::PositiveCertification;
}

/// True when @p signature names @p key as its issuer, or names no issuer at all (then only the
/// signature check below can tie it to the key).
bool issuedBy(const SignaturePacket& signature, const PublicKeyPacket& key) {
    if (!signature.issuer_fingerprint.isEmpty()) {
        return signature.issuer_fingerprint == key.fingerprint;
    }
    if (!signature.issuer_key_id.isEmpty()) {
        return signature.issuer_key_id == keyIdOf(key.fingerprint);
    }
    return true;
}

/// Does @p signature, over @p frames, verify under @p signer?
bool verifiesOver(const SignaturePacket& signature,
                  const QList<QByteArray>& frames,
                  const PublicKeyPacket& signer) {
    // Keys are bound only by v4 signatures: a v3 one can sign a document, never a key.
    constexpr quint8 kKeySignatureVersion = 4;
    if (signature.version != kKeySignatureVersion || !issuedBy(signature, signer)) {
        return false;
    }
    SignedDataHasher hasher(signature);
    if (!hasher.isValid()) {
        return false;
    }
    for (const QByteArray& frame : frames) {
        hasher.addData(frame);
    }
    return verifySignatureWithKey(signature, hasher.finish(), signer).has_value();
}

bool algorithmCanSign(quint8 algorithm) {
    const auto kind = static_cast<KeyAlgorithm>(algorithm);
    return kind == KeyAlgorithm::Rsa || kind == KeyAlgorithm::RsaSignOnly ||
           kind == KeyAlgorithm::EdDsaLegacy;
}

/// The newest valid self-signature on a component: it decides the key's flags and lifetime.
struct SelfSignature {
    QDateTime created;
    qint64 key_lifetime_seconds{0};
    std::optional<quint8> key_flags;
};

void keepNewest(std::optional<SelfSignature>& current, const SignaturePacket& signature) {
    if (current && current->created > signature.created) {
        return;
    }
    current = SelfSignature{
        .created = signature.created,
        .key_lifetime_seconds = signature.key_lifetime_seconds,
        .key_flags = signature.key_flags,
    };
}

BoundKey boundKey(const PublicKeyPacket& packet,
                  const SelfSignature& self,
                  const QDateTime& revoked) {
    BoundKey key;
    key.packet = packet;
    key.revoked = revoked;
    if (self.key_lifetime_seconds > 0) {
        key.expires = packet.created.addSecs(self.key_lifetime_seconds);
    }
    key.can_sign = packet.supported && algorithmCanSign(packet.algorithm) &&
                   (!self.key_flags || (*self.key_flags & kKeyFlagSignData) != 0);
    return key;
}

/// Assembles one transferable public key (RFC 9580 section 10.1) packet by packet.
class CertificateBuilder {
public:
    explicit CertificateBuilder(PublicKeyPacket primary) : m_primary(std::move(primary)) {}

    void addUserId(const QByteArray& user_id) {
        m_component = Component::UserId;
        m_user_id = user_id;
    }

    void addSubkey(std::optional<PublicKeyPacket> subkey) {
        if (!subkey) {
            m_component = Component::Ignored;  // a key this verifier cannot read
            return;
        }
        m_component = Component::Subkey;
        m_subkeys.append(
            SubkeyState{.packet = std::move(*subkey), .binding = std::nullopt, .revoked = {}});
    }

    void ignoreComponent() { m_component = Component::Ignored; }

    void addSignature(const SignaturePacket& signature) {
        const auto type = static_cast<SignatureType>(signature.type);
        if (type == SignatureType::KeyRevocation || type == SignatureType::DirectKey) {
            addPrimarySignature(signature, type);
        } else if (m_component == Component::UserId && isCertification(signature.type)) {
            addCertification(signature);
        } else if (m_component == Component::Subkey) {
            addSubkeySignature(signature, type);
        }
    }

    [[nodiscard]] std::expected<Certificate, QString> build() const;

private:
    enum class Component : quint8 {
        Primary,
        UserId,
        Subkey,
        Ignored,
    };

    struct SubkeyState {
        PublicKeyPacket packet;
        std::optional<SelfSignature> binding;
        QDateTime revoked;
    };

    void addPrimarySignature(const SignaturePacket& signature, SignatureType type) {
        if (!verifiesOver(signature, {keyFrame(m_primary.body)}, m_primary)) {
            return;
        }
        if (type == SignatureType::KeyRevocation) {
            m_primary_revoked = signature.created;
        } else {
            keepNewest(m_primary_self, signature);
        }
    }

    void addCertification(const SignaturePacket& signature) {
        if (!verifiesOver(
                signature, {keyFrame(m_primary.body), userIdFrame(m_user_id)}, m_primary)) {
            return;  // a third party's certification, or a broken one
        }
        keepNewest(m_primary_self, signature);
        const QString user_id = QString::fromUtf8(m_user_id);
        if (!m_user_ids.contains(user_id)) {
            m_user_ids.append(user_id);
        }
    }

    void addSubkeySignature(const SignaturePacket& signature, SignatureType type);

    PublicKeyPacket m_primary;
    Component m_component{Component::Primary};
    QByteArray m_user_id;
    std::optional<SelfSignature> m_primary_self;
    QDateTime m_primary_revoked;
    QStringList m_user_ids;
    QList<SubkeyState> m_subkeys;
};

void CertificateBuilder::addSubkeySignature(const SignaturePacket& signature, SignatureType type) {
    SubkeyState& subkey = m_subkeys.last();
    const QList<QByteArray> frames{keyFrame(m_primary.body), keyFrame(subkey.packet.body)};
    if (!verifiesOver(signature, frames, m_primary)) {
        return;
    }
    if (type == SignatureType::SubkeyRevocation) {
        subkey.revoked = signature.created;
        return;
    }
    if (type != SignatureType::SubkeyBinding) {
        return;
    }
    // A subkey that may sign must sign back over the same binding, so nobody can bind a stranger's
    // signing subkey to their own certificate (RFC 9580 section 5.2.1, type 0x19).
    const bool signs = !signature.key_flags || (*signature.key_flags & kKeyFlagSignData) != 0;
    if (signs) {
        const auto back = parseSignatureBody(signature.embedded_signature);
        if (!back || static_cast<SignatureType>(back->type) != SignatureType::PrimaryKeyBinding ||
            !verifiesOver(*back, frames, subkey.packet)) {
            return;
        }
    }
    keepNewest(subkey.binding, signature);
}

std::expected<Certificate, QString> CertificateBuilder::build() const {
    if (!m_primary_self) {
        // An RSA key below the minimum cannot verify even its own self-signature here: say so.
        const auto bits = m_primary.rsa_modulus.size() * kBitsPerByte;
        if (!m_primary.rsa_modulus.isEmpty() && bits < kMinRsaModulusBits) {
            return std::unexpected(QStringLiteral("Key %1 is %2-bit RSA, below the %3-bit minimum")
                                       .arg(hexOf(m_primary.fingerprint))
                                       .arg(bits)
                                       .arg(kMinRsaModulusBits));
        }
        return std::unexpected(
            QStringLiteral("Key %1 has no valid self-signature").arg(hexOf(m_primary.fingerprint)));
    }
    Certificate certificate;
    certificate.primary = boundKey(m_primary, *m_primary_self, m_primary_revoked);
    certificate.user_ids = m_user_ids;
    for (const SubkeyState& subkey : m_subkeys) {
        if (subkey.binding) {
            certificate.subkeys.append(boundKey(subkey.packet, *subkey.binding, subkey.revoked));
        }
    }
    return certificate;
}

void routePacket(const Packet& packet, CertificateBuilder& builder) {
    switch (static_cast<PacketTag>(packet.tag)) {
    case PacketTag::UserId:
        builder.addUserId(packet.body);
        return;
    case PacketTag::PublicSubkey: {
        auto subkey = parsePublicKeyBody(packet.body);
        builder.addSubkey(subkey ? std::optional(std::move(*subkey)) : std::nullopt);
        return;
    }
    case PacketTag::Signature:
        if (const auto signature = parseSignatureBody(packet.body)) {
            builder.addSignature(*signature);
        }
        return;  // a signature this verifier cannot read is someone else's, or not needed
    case PacketTag::Marker:
    case PacketTag::Trust:
        return;                     // a keyring's bookkeeping: it belongs to no component
    default:
        builder.ignoreComponent();  // a user attribute, or a packet keys do not need
        return;
    }
}

/// The packets of each transferable key: a primary key packet and everything up to the next one.
/// Anything before the first primary key belongs to no key and is dropped.
QList<QList<Packet>> splitIntoTransferableKeys(const QList<Packet>& packets) {
    QList<QList<Packet>> keys;
    for (const Packet& packet : packets) {
        if (packet.tag == static_cast<quint8>(PacketTag::PublicKey)) {
            keys.append(QList<Packet>{packet});
        } else if (!keys.isEmpty()) {
            keys.last().append(packet);
        }
    }
    return keys;
}

std::expected<Certificate, QString> buildCertificate(const QList<Packet>& transferable) {
    auto primary = parsePublicKeyBody(transferable.first().body);
    if (!primary) {
        return std::unexpected(primary.error());
    }
    CertificateBuilder builder(std::move(*primary));
    for (qsizetype i = 1; i < transferable.size(); ++i) {
        routePacket(transferable.at(i), builder);
    }
    return builder.build();
}

}  // namespace

std::expected<QList<Certificate>, QString> parseCertificates(const QByteArray& data) {
    const auto binary = dearmor(data);
    if (!binary) {
        return std::unexpected(binary.error());
    }
    const auto packets = parsePackets(*binary);
    if (!packets) {
        return std::unexpected(packets.error());
    }
    QList<Certificate> certificates;
    for (const QList<Packet>& transferable : splitIntoTransferableKeys(*packets)) {
        auto certificate = buildCertificate(transferable);
        if (!certificate) {
            return std::unexpected(certificate.error());
        }
        certificates.append(std::move(*certificate));
    }
    if (certificates.isEmpty()) {
        return std::unexpected(QStringLiteral("The data holds no OpenPGP public key"));
    }
    return certificates;
}

}  // namespace sak::openpgp
