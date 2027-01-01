// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file openpgp_verify.cpp
/// @brief Signature hashing, the cryptographic check, and the pinned-signer policy.

#include "sak/openpgp.h"
#include "sak/rsa_signature.h"

#include "monocypher-ed25519.h"

#include <QStringList>

#include <optional>

namespace sak::openpgp {

namespace {

constexpr quint8 kTrailerVersion = 4;
constexpr quint8 kTrailerMarker = 0xFF;
constexpr unsigned kByteShift = 8;
constexpr unsigned kTwoBytesShift = 16;
constexpr unsigned kThreeBytesShift = 24;
constexpr quint8 kByteMask = 0xFF;
constexpr qsizetype kDigestPrefixBytes = 2;
constexpr qsizetype kEd25519SignatureBytes = 64;
constexpr qsizetype kEd25519KeyBytes = 32;
// A clearsigned line that starts with a dash carries "- " in front of it.
constexpr qsizetype kDashEscapeBytes = 2;
// A vendor's clock and ours may disagree; a signature dated up to a day ahead is still believed.
constexpr qint64 kAllowedClockSkewSeconds = 86'400;

std::optional<QCryptographicHash::Algorithm> qtHash(quint8 id) {
    switch (static_cast<HashAlgorithm>(id)) {
    case HashAlgorithm::Sha1:
        return QCryptographicHash::Sha1;
    case HashAlgorithm::Sha224:
        return QCryptographicHash::Sha224;
    case HashAlgorithm::Sha256:
        return QCryptographicHash::Sha256;
    case HashAlgorithm::Sha384:
        return QCryptographicHash::Sha384;
    case HashAlgorithm::Sha512:
        return QCryptographicHash::Sha512;
    default:
        return std::nullopt;
    }
}

std::optional<RsaDigest> rsaDigest(quint8 id) {
    switch (static_cast<HashAlgorithm>(id)) {
    case HashAlgorithm::Sha1:
        return RsaDigest::Sha1;
    case HashAlgorithm::Sha256:
        return RsaDigest::Sha256;
    case HashAlgorithm::Sha384:
        return RsaDigest::Sha384;
    case HashAlgorithm::Sha512:
        return RsaDigest::Sha512;
    default:
        return std::nullopt;
    }
}

bool isRsa(quint8 algorithm) {
    const auto kind = static_cast<KeyAlgorithm>(algorithm);
    return kind == KeyAlgorithm::Rsa || kind == KeyAlgorithm::RsaSignOnly;
}

/// SHA-1 and MD5 are refused for a signature over a document: collisions in both are practical.
bool isWeakDocumentHash(quint8 id) {
    const auto kind = static_cast<HashAlgorithm>(id);
    return kind == HashAlgorithm::Sha1 || kind == HashAlgorithm::Md5;
}

struct SignerMatch {
    const Certificate* certificate{nullptr};
    const BoundKey* key{nullptr};
};

bool keyMatches(const SignaturePacket& signature, const BoundKey& key) {
    if (!signature.issuer_fingerprint.isEmpty()) {
        return signature.issuer_fingerprint == key.packet.fingerprint;
    }
    return !signature.issuer_key_id.isEmpty() &&
           signature.issuer_key_id == keyIdOf(key.packet.fingerprint);
}

std::optional<SignerMatch> findSigner(const SignaturePacket& signature,
                                      const QList<Certificate>& certificates) {
    for (const Certificate& certificate : certificates) {
        if (keyMatches(signature, certificate.primary)) {
            return SignerMatch{.certificate = &certificate, .key = &certificate.primary};
        }
        for (const BoundKey& subkey : certificate.subkeys) {
            if (keyMatches(signature, subkey)) {
                return SignerMatch{.certificate = &certificate, .key = &subkey};
            }
        }
    }
    return std::nullopt;
}

QString issuerText(const SignaturePacket& signature) {
    return signature.issuer_fingerprint.isEmpty() ? hexOf(signature.issuer_key_id)
                                                  : hexOf(signature.issuer_fingerprint);
}

/// Was the signing key, and its certificate, good when the signature was made?
std::expected<void, QString> checkKeyAtSigningTime(const SignaturePacket& signature,
                                                   const SignerMatch& match) {
    const BoundKey& primary = match.certificate->primary;
    const BoundKey& key = *match.key;
    if (primary.revoked.isValid() || key.revoked.isValid()) {
        return std::unexpected(QStringLiteral("the signing key has been revoked"));
    }
    if (!key.can_sign) {
        return std::unexpected(QStringLiteral("the key is not certified for signing"));
    }
    if (signature.created < key.packet.created) {
        return std::unexpected(QStringLiteral("the signature is older than its key"));
    }
    const bool key_expired = key.expires.isValid() && signature.created >= key.expires;
    const bool primary_expired = primary.expires.isValid() && signature.created >= primary.expires;
    if (key_expired || primary_expired) {
        return std::unexpected(QStringLiteral("the signature was made after the key expired"));
    }
    return {};
}

/// Is the signature itself acceptable at @p now?
std::expected<void, QString> checkSignatureNow(const SignaturePacket& signature,
                                               const QDateTime& now) {
    if (isWeakDocumentHash(signature.hash_algorithm)) {
        return std::unexpected(
            QStringLiteral("the signature uses a broken hash (SHA-1 or MD5), which is refused"));
    }
    if (signature.created > now.addSecs(kAllowedClockSkewSeconds)) {
        return std::unexpected(QStringLiteral("the signature is dated in the future"));
    }
    if (signature.signature_lifetime_seconds > 0 &&
        now >= signature.created.addSecs(signature.signature_lifetime_seconds)) {
        return std::unexpected(QStringLiteral("the signature has expired"));
    }
    return {};
}

bool isDocumentType(quint8 type, bool text_only) {
    const auto kind = static_cast<SignatureType>(type);
    if (text_only) {
        return kind == SignatureType::Text;
    }
    return kind == SignatureType::Binary || kind == SignatureType::Text;
}

std::expected<void, QString> verifyRsa(const SignaturePacket& signature,
                                       const QByteArray& digest,
                                       const PublicKeyPacket& key) {
    const auto digest_kind = rsaDigest(signature.hash_algorithm);
    if (!digest_kind) {
        return std::unexpected(QStringLiteral("the signature's hash is not supported"));
    }
    return verifyRsaPkcs1(
        key.rsa_modulus, key.rsa_exponent, *digest_kind, digest, signature.rsa_value);
}

std::expected<void, QString> verifyEdDsa(const SignaturePacket& signature,
                                         const QByteArray& digest,
                                         const PublicKeyPacket& key) {
    const bool eddsa = static_cast<KeyAlgorithm>(signature.key_algorithm) ==
                           KeyAlgorithm::EdDsaLegacy &&
                       static_cast<KeyAlgorithm>(key.algorithm) == KeyAlgorithm::EdDsaLegacy;
    if (!eddsa || signature.eddsa_signature.size() != kEd25519SignatureBytes ||
        key.ed25519_point.size() != kEd25519KeyBytes) {
        return std::unexpected(QStringLiteral("the signature's algorithm does not match its key"));
    }
    // OpenPGP's EdDSA signs the digest itself (RFC 9580 section 5.2.4).
    const int failed = crypto_ed25519_check(
        reinterpret_cast<const uint8_t*>(signature.eddsa_signature.constData()),
        reinterpret_cast<const uint8_t*>(key.ed25519_point.constData()),
        reinterpret_cast<const uint8_t*>(digest.constData()),
        static_cast<size_t>(digest.size()));
    if (failed != 0) {
        return std::unexpected(QStringLiteral("the EdDSA signature does not verify"));
    }
    return {};
}

/// The lines of a clearsigned message: the signed text and the signature's armor.
struct ClearsignedParts {
    QList<QByteArray> lines;
    QByteArray signature_armor;
};

std::expected<ClearsignedParts, QString> splitClearsigned(const QByteArray& message) {
    QList<QByteArray> all = message.split('\n');
    for (QByteArray& line : all) {
        if (line.endsWith('\r')) {
            line.chop(1);
        }
    }
    const qsizetype begin = all.indexOf(QByteArrayLiteral("-----BEGIN PGP SIGNED MESSAGE-----"));
    const qsizetype signature_begin =
        all.indexOf(QByteArrayLiteral("-----BEGIN PGP SIGNATURE-----"));
    if (begin < 0 || signature_begin <= begin) {
        return std::unexpected(QStringLiteral("The file is not a clearsigned OpenPGP message"));
    }
    qsizetype index = begin + 1;
    while (index < signature_begin && !all.at(index).isEmpty()) {
        ++index;  // the "Hash:" armor headers, up to the blank line
    }
    ClearsignedParts parts;
    for (++index; index < signature_begin; ++index) {
        QByteArray line = all.at(index);
        if (line.startsWith("- ")) {
            line.remove(0, kDashEscapeBytes);  // dash escaping (RFC 9580 section 7.1)
        }
        parts.lines.append(line);
    }
    parts.signature_armor = all.mid(signature_begin).join('\n');
    return parts;
}

/// RFC 9580 section 7.1: trailing spaces and tabs removed, lines joined with CR LF, no final one.
QByteArray canonicalClearsignedText(const QList<QByteArray>& lines) {
    QList<QByteArray> canonical;
    canonical.reserve(lines.size());
    for (const QByteArray& line : lines) {
        qsizetype end = line.size();
        while (end > 0 && (line.at(end - 1) == ' ' || line.at(end - 1) == '\t')) {
            --end;
        }
        canonical.append(line.left(end));
    }
    return canonical.join("\r\n");
}

}  // namespace

// ============================================================================
// SignedDataHasher
// ============================================================================

SignedDataHasher::SignedDataHasher(const SignaturePacket& signature)
    : m_hashed_prefix(signature.hashed_prefix)
    , m_text(static_cast<SignatureType>(signature.type) == SignatureType::Text)
    , m_v3(signature.version != kTrailerVersion) {
    if (const auto algorithm = qtHash(signature.hash_algorithm)) {
        m_hash = std::make_unique<QCryptographicHash>(*algorithm);
    }
}

SignedDataHasher::~SignedDataHasher() = default;
SignedDataHasher::SignedDataHasher(SignedDataHasher&&) noexcept = default;
SignedDataHasher& SignedDataHasher::operator=(SignedDataHasher&&) noexcept = default;

bool SignedDataHasher::isValid() const {
    return m_hash != nullptr;
}

void SignedDataHasher::addData(QByteArrayView data) {
    if (!m_hash) {
        return;
    }
    if (!m_text) {
        m_hash->addData(data);
        return;
    }
    QByteArray canonical;
    canonical.reserve(data.size());
    for (const char ch : data) {
        if (ch == '\n' && !m_last_was_cr) {
            canonical.append('\r');
        }
        canonical.append(ch);
        m_last_was_cr = (ch == '\r');
    }
    m_hash->addData(canonical);
}

QByteArray SignedDataHasher::finish() {
    if (!m_hash) {
        return {};
    }
    if (m_v3) {
        m_hash->addData(m_hashed_prefix);  // a v3 signature hashes its type and time, no trailer
        return m_hash->result();
    }
    const auto length = static_cast<quint32>(m_hashed_prefix.size());
    QByteArray trailer = m_hashed_prefix;
    trailer.append(static_cast<char>(kTrailerVersion));
    trailer.append(static_cast<char>(kTrailerMarker));
    trailer.append(static_cast<char>((length >> kThreeBytesShift) & kByteMask));
    trailer.append(static_cast<char>((length >> kTwoBytesShift) & kByteMask));
    trailer.append(static_cast<char>((length >> kByteShift) & kByteMask));
    trailer.append(static_cast<char>(length & kByteMask));
    m_hash->addData(trailer);
    return m_hash->result();
}

// ============================================================================
// The cryptographic check
// ============================================================================

std::expected<void, QString> verifySignatureWithKey(const SignaturePacket& signature,
                                                    const QByteArray& digest,
                                                    const PublicKeyPacket& key) {
    if (digest.isEmpty() || digest.left(kDigestPrefixBytes) != signature.left16) {
        return std::unexpected(QStringLiteral("the signature does not match the signed data"));
    }
    if (!key.supported) {
        return std::unexpected(
            QStringLiteral("the key's algorithm (%1) is not one this verifier checks")
                .arg(key.algorithm));
    }
    if (isRsa(signature.key_algorithm) && isRsa(key.algorithm)) {
        return verifyRsa(signature, digest, key);
    }
    return verifyEdDsa(signature, digest, key);
}

// ============================================================================
// DetachedSignatureCheck
// ============================================================================

std::expected<DetachedSignatureCheck, QString> DetachedSignatureCheck::create(
    const QByteArray& signature_file, const QList<Certificate>& certificates, bool text_only) {
    const auto binary = dearmor(signature_file);
    if (!binary) {
        return std::unexpected(binary.error());
    }
    const auto packets = parsePackets(*binary);
    if (!packets) {
        return std::unexpected(packets.error());
    }
    DetachedSignatureCheck check;
    check.m_certificates = certificates;
    for (const Packet& packet : *packets) {
        if (packet.tag != static_cast<quint8>(PacketTag::Signature)) {
            return std::unexpected(
                QStringLiteral("The signature file holds something other "
                               "than signatures"));
        }
        auto signature = parseSignatureBody(packet.body);
        if (!signature) {
            return std::unexpected(signature.error());
        }
        if (!isDocumentType(signature->type, text_only)) {
            return std::unexpected(QStringLiteral("The signature is not a signature over a file"));
        }
        if (!findSigner(*signature, certificates)) {
            check.m_unpinned_issuers.append(issuerText(*signature));
            continue;
        }
        auto hasher = std::make_shared<SignedDataHasher>(*signature);
        if (!hasher->isValid()) {
            return std::unexpected(
                QStringLiteral("The signature's hash algorithm is not supported"));
        }
        check.m_pending.append({.signature = std::move(*signature), .hasher = std::move(hasher)});
    }
    return check;
}

// cppcheck-suppress functionConst ; the data goes into the hashers the check holds by pointer
void DetachedSignatureCheck::addData(QByteArrayView data) {
    for (const Pending& pending : m_pending) {
        pending.hasher->addData(data);
    }
}

std::expected<VerifiedSignature, QString> DetachedSignatureCheck::finish(const QDateTime& now) {
    if (m_pending.isEmpty()) {
        return std::unexpected(
            m_unpinned_issuers.isEmpty()
                ? QStringLiteral("The signature file holds no signature")
                : QStringLiteral("The file is signed only by keys that are not pinned: %1")
                      .arg(m_unpinned_issuers.join(QStringLiteral(", "))));
    }
    std::optional<VerifiedSignature> verified;
    for (Pending& pending : m_pending) {
        const QByteArray digest = pending.hasher->finish();
        const auto match = findSigner(pending.signature, m_certificates);
        if (!match) {  // create() kept only signatures by a pinned key: fail closed all the same
            return std::unexpected(
                QStringLiteral("A signature's pinned key could not be found again to check it"));
        }
        auto valid =
            checkKeyAtSigningTime(pending.signature, *match)
                .and_then([&] { return checkSignatureNow(pending.signature, now); })
                .and_then([&] {
                    return verifySignatureWithKey(pending.signature, digest, match->key->packet);
                });
        if (!valid) {
            return std::unexpected(QStringLiteral("Bad signature by pinned key %1: %2")
                                       .arg(hexOf(match->key->packet.fingerprint), valid.error()));
        }
        if (!verified) {
            verified = VerifiedSignature{
                .primary_fingerprint = match->certificate->primary.packet.fingerprint,
                .signing_fingerprint = match->key->packet.fingerprint,
                .created = pending.signature.created,
            };
        }
    }
    if (!verified) {  // not reached: m_pending is not empty, and each one verified or returned
        return std::unexpected(QStringLiteral("No signature in the file was verified"));
    }
    return *verified;
}

std::expected<VerifiedSignature, QString> verifyDetached(const QByteArray& signature_file,
                                                         const QByteArray& data,
                                                         const QList<Certificate>& certificates,
                                                         const QDateTime& now) {
    auto check = DetachedSignatureCheck::create(signature_file, certificates);
    if (!check) {
        return std::unexpected(check.error());
    }
    check->addData(data);
    return check->finish(now);
}

std::expected<ClearsignedText, QString> verifyClearsigned(const QByteArray& message,
                                                          const QList<Certificate>& certificates,
                                                          const QDateTime& now) {
    const auto parts = splitClearsigned(message);
    if (!parts) {
        return std::unexpected(parts.error());
    }
    auto check = DetachedSignatureCheck::create(parts->signature_armor, certificates, true);
    if (!check) {
        return std::unexpected(check.error());
    }
    check->addData(canonicalClearsignedText(parts->lines));
    auto signer = check->finish(now);
    if (!signer) {
        return std::unexpected(signer.error());
    }
    return ClearsignedText{.text = parts->lines.join('\n'), .signer = *signer};
}

}  // namespace sak::openpgp
