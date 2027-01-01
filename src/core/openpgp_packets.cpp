// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file openpgp_packets.cpp
/// @brief ASCII armor, packet framing, and v4 key and signature packets (RFC 9580).

#include "sak/openpgp_packets.h"

#include <QCryptographicHash>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <array>

namespace sak::openpgp {

namespace {

// ============================================================================
// Wire-format constants (RFC 9580)
// ============================================================================

constexpr quint8 kPacketHeaderBit = 0x80;
constexpr quint8 kNewFormatBit = 0x40;
constexpr quint8 kNewFormatTagMask = 0x3F;
constexpr quint8 kOldFormatTagMask = 0x0F;
constexpr unsigned kOldFormatTagShift = 2;
constexpr quint8 kOldFormatLengthTypeMask = 0x03;
constexpr quint8 kOldLengthOneOctet = 0;
constexpr quint8 kOldLengthTwoOctets = 1;
constexpr quint8 kOldLengthFourOctets = 2;
constexpr quint8 kNewLengthTwoOctetFirst = 192;
constexpr quint8 kNewLengthPartialFirst = 224;
constexpr quint8 kNewLengthFiveOctetMarker = 255;
constexpr qsizetype kTwoOctetLengthBase = 192;
constexpr qsizetype kTwoOctetLengthStep = 256;  ///< one more first octet is 256 more
constexpr unsigned kByteShift = 8;
constexpr int kBitsPerByte = 8;
constexpr unsigned kTwoBytesShift = 16;
constexpr quint8 kByteMask = 0xFF;

constexpr quint8 kSupportedPacketVersion = 4;
constexpr quint8 kV3SignatureVersion = 3;
constexpr quint8 kV4FingerprintPrefix = 0x99;
constexpr qsizetype kV4FingerprintBytes = 20;
constexpr qsizetype kKeyIdBytes = 8;
constexpr qsizetype kEd25519Bytes = 32;
constexpr quint8 kEd25519PointPrefix = 0x40;
constexpr qsizetype kMaxPackets = 4096;
constexpr qsizetype kMaxMpiBits = 16'384;

// The Ed25519 curve's object identifier as EdDSA keys carry it: 1.3.6.1.4.1.11591.15.1.
constexpr std::array<quint8, 9> kEd25519Oid{0x2B, 0x06, 0x01, 0x04, 0x01, 0xDA, 0x47, 0x0F, 0x01};

// Subpacket types (RFC 9580 section 5.2.3.7).
constexpr quint8 kSubpacketCriticalBit = 0x80;
constexpr quint8 kSubpacketTypeMask = 0x7F;
constexpr quint8 kSubCreationTime = 2;
constexpr quint8 kSubSignatureExpiration = 3;
constexpr quint8 kSubExportable = 4;
constexpr quint8 kSubTrust = 5;
constexpr quint8 kSubRevocable = 7;
constexpr quint8 kSubKeyExpiration = 9;
constexpr quint8 kSubPreferredSymmetric = 11;
constexpr quint8 kSubRevocationKey = 12;
constexpr quint8 kSubIssuerKeyId = 16;
constexpr quint8 kSubNotation = 20;
constexpr quint8 kSubPreferredHash = 21;
constexpr quint8 kSubPreferredCompression = 22;
constexpr quint8 kSubKeyServerPreferences = 23;
constexpr quint8 kSubPreferredKeyServer = 24;
constexpr quint8 kSubPrimaryUserId = 25;
constexpr quint8 kSubPolicyUri = 26;
constexpr quint8 kSubKeyFlags = 27;
constexpr quint8 kSubSignersUserId = 28;
constexpr quint8 kSubRevocationReason = 29;
constexpr quint8 kSubFeatures = 30;
constexpr quint8 kSubEmbeddedSignature = 32;
constexpr quint8 kSubIssuerFingerprint = 33;
constexpr quint8 kSubPreferredAead = 34;
constexpr quint8 kSubPreferredAeadCiphersuites = 39;

// The subpackets whose meaning this verifier knows. A CRITICAL subpacket not in this list makes
// the signature unusable (RFC 9580 section 5.2.3.7); an unknown non-critical one is ignored.
constexpr std::array<quint8, 24> kKnownSubpackets{
    kSubCreationTime,
    kSubSignatureExpiration,
    kSubExportable,
    kSubTrust,
    kSubRevocable,
    kSubKeyExpiration,
    kSubPreferredSymmetric,
    kSubRevocationKey,
    kSubIssuerKeyId,
    kSubNotation,
    kSubPreferredHash,
    kSubPreferredCompression,
    kSubKeyServerPreferences,
    kSubPreferredKeyServer,
    kSubPrimaryUserId,
    kSubPolicyUri,
    kSubKeyFlags,
    kSubSignersUserId,
    kSubRevocationReason,
    kSubFeatures,
    kSubEmbeddedSignature,
    kSubIssuerFingerprint,
    kSubPreferredAead,
    kSubPreferredAeadCiphersuites,
};

// The fixed part of a v4 signature before the hashed subpackets: version, type, key algorithm,
// hash algorithm and the two-byte hashed length.
constexpr qsizetype kSignatureFixedPrefixBytes = 6;
// The two digest bytes a signature carries in clear, for a quick check before the real one.
constexpr qsizetype kDigestPrefixBytes = 2;

// ASCII armor (RFC 9580 section 6).
constexpr quint32 kCrc24Init = 0xB7'04'CE;
constexpr quint32 kCrc24Poly = 0x1'86'4C'FB;
constexpr quint32 kCrc24Mask = 0xFF'FF'FF;
constexpr quint32 kCrc24HighBit = 0x1'00'00'00;
constexpr qsizetype kArmorChecksumChars = 5;

// ============================================================================
// Bounded reader
// ============================================================================

/// Reads big-endian fields from untrusted bytes; every read fails rather than run past the end.
class ByteReader {
public:
    explicit ByteReader(QByteArrayView data) : m_data(data) {}

    [[nodiscard]] bool atEnd() const { return m_pos >= m_data.size(); }
    [[nodiscard]] qsizetype remaining() const { return m_data.size() - m_pos; }
    [[nodiscard]] qsizetype position() const { return m_pos; }

    [[nodiscard]] bool u8(quint8& out) {
        if (remaining() < 1) {
            return false;
        }
        out = static_cast<quint8>(m_data.at(m_pos++));
        return true;
    }

    [[nodiscard]] bool u16(quint32& out) {
        quint8 high = 0;
        quint8 low = 0;
        if (!u8(high) || !u8(low)) {
            return false;
        }
        out = (static_cast<quint32>(high) << kByteShift) | low;
        return true;
    }

    [[nodiscard]] bool u32(quint32& out) {
        quint32 high = 0;
        quint32 low = 0;
        if (!u16(high) || !u16(low)) {
            return false;
        }
        out = (high << kTwoBytesShift) | low;
        return true;
    }

    [[nodiscard]] bool bytes(qsizetype count, QByteArray& out) {
        if (count < 0 || remaining() < count) {
            return false;
        }
        out = m_data.sliced(m_pos, count).toByteArray();
        m_pos += count;
        return true;
    }

    /// A multiprecision integer: a two-byte bit count, then the bytes that many bits need.
    [[nodiscard]] bool mpi(QByteArray& out) {
        quint32 bits = 0;
        if (!u16(bits) || bits > kMaxMpiBits) {
            return false;
        }
        return bytes((static_cast<qsizetype>(bits) + kBitsPerByte - 1) / kBitsPerByte, out);
    }

private:
    QByteArrayView m_data;
    qsizetype m_pos{0};
};

QDateTime fromUnixSeconds(quint32 seconds) {
    return QDateTime::fromSecsSinceEpoch(static_cast<qint64>(seconds), QTimeZone::UTC);
}

// ============================================================================
// Armor
// ============================================================================

quint32 crc24(const QByteArray& data) {
    quint32 crc = kCrc24Init;
    for (const char ch : data) {
        crc ^= static_cast<quint32>(static_cast<quint8>(ch)) << kTwoBytesShift;
        for (int bit = 0; bit < kBitsPerByte; ++bit) {
            crc <<= 1U;
            if ((crc & kCrc24HighBit) != 0) {
                crc ^= kCrc24Poly;
            }
        }
    }
    return crc & kCrc24Mask;
}

/// Does the armor's "=XXXX" line (@p checksum, without the '=') match @p decoded?
bool armorChecksumMatches(const QByteArray& decoded, const QString& checksum) {
    const QByteArray expected = QByteArray::fromBase64(checksum.toLatin1());
    const quint32 crc = crc24(decoded);
    QByteArray actual;
    actual.append(static_cast<char>((crc >> kTwoBytesShift) & kByteMask));
    actual.append(static_cast<char>((crc >> kByteShift) & kByteMask));
    actual.append(static_cast<char>(crc & kByteMask));
    return expected == actual;
}

/// One line inside an armored block: base64 data, the "=XXXX" checksum, or an armor header or
/// the blank line after the headers, which carry nothing.
void takeArmorLine(const QString& line, QByteArray& base64, QString& checksum) {
    if (line.isEmpty() || line.contains(QLatin1Char(':'))) {
        return;
    }
    if (line.startsWith(QLatin1Char('=')) && line.size() == kArmorChecksumChars) {
        checksum = line.mid(1);
        return;
    }
    base64.append(line.toLatin1());
}

bool isArmorBegin(const QString& line) {
    return line.startsWith(QStringLiteral("-----BEGIN PGP ")) &&
           line.endsWith(QStringLiteral("-----")) &&
           !line.contains(QStringLiteral("SIGNED MESSAGE"));
}

/// The base64 body of one armored block starting after its BEGIN line at @p index, decoded, with
/// @p index left on the END line. Header lines ("Version: ...") and the blank line are skipped.
std::expected<QByteArray, QString> decodeArmorBlock(const QStringList& lines, qsizetype& index) {
    QByteArray base64;
    QString checksum;
    for (++index; index < lines.size(); ++index) {
        const QString line = lines.at(index).trimmed();
        if (line.startsWith(QStringLiteral("-----END PGP "))) {
            break;
        }
        takeArmorLine(line, base64, checksum);
    }
    if (index >= lines.size()) {
        return std::unexpected(QStringLiteral("The OpenPGP armor has no END line"));
    }
    const auto decoded = QByteArray::fromBase64Encoding(base64,
                                                        QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) {
        return std::unexpected(QStringLiteral("The OpenPGP armor is not valid base64"));
    }
    if (!checksum.isEmpty() && !armorChecksumMatches(*decoded, checksum)) {
        return std::unexpected(QStringLiteral("The OpenPGP armor checksum does not match"));
    }
    return *decoded;
}

// ============================================================================
// Packet headers
// ============================================================================

bool readOldFormatLength(ByteReader& reader, quint8 length_type, qsizetype& length) {
    quint8 one = 0;
    quint32 wide = 0;
    switch (length_type) {
    case kOldLengthOneOctet:
        if (!reader.u8(one)) {
            return false;
        }
        length = one;
        return true;
    case kOldLengthTwoOctets:
        if (!reader.u16(wide)) {
            return false;
        }
        length = static_cast<qsizetype>(wide);
        return true;
    case kOldLengthFourOctets:
        if (!reader.u32(wide)) {
            return false;
        }
        length = static_cast<qsizetype>(wide);
        return true;
    default:
        return false;  // indeterminate length: never used for keys or signatures
    }
}

bool readNewFormatLength(ByteReader& reader, qsizetype& length) {
    quint8 first = 0;
    if (!reader.u8(first)) {
        return false;
    }
    if (first < kNewLengthTwoOctetFirst) {
        length = first;
        return true;
    }
    if (first < kNewLengthPartialFirst) {
        quint8 second = 0;
        if (!reader.u8(second)) {
            return false;
        }
        // RFC 9580: ((first - 192) << 8) + second + 192, in qsizetype (first is 192 or more here).
        length = ((static_cast<qsizetype>(first) - kTwoOctetLengthBase) * kTwoOctetLengthStep) +
                 second + kTwoOctetLengthBase;
        return true;
    }
    if (first == kNewLengthFiveOctetMarker) {
        quint32 wide = 0;
        if (!reader.u32(wide)) {
            return false;
        }
        length = static_cast<qsizetype>(wide);
        return true;
    }
    return false;  // a partial body length: only literal and encrypted data use one
}

std::expected<Packet, QString> readPacket(ByteReader& reader) {
    quint8 header = 0;
    if (!reader.u8(header) || (header & kPacketHeaderBit) == 0) {
        return std::unexpected(QStringLiteral("The data is not an OpenPGP packet"));
    }
    Packet packet;
    qsizetype length = 0;
    bool length_read = false;
    if ((header & kNewFormatBit) != 0) {
        packet.tag = header & kNewFormatTagMask;
        length_read = readNewFormatLength(reader, length);
    } else {
        packet.tag = static_cast<quint8>((static_cast<quint32>(header) >> kOldFormatTagShift) &
                                         kOldFormatTagMask);
        length_read = readOldFormatLength(reader, header & kOldFormatLengthTypeMask, length);
    }
    if (!length_read || !reader.bytes(length, packet.body)) {
        return std::unexpected(QStringLiteral("An OpenPGP packet's length runs past the data"));
    }
    return packet;
}

// ============================================================================
// Signature subpackets
// ============================================================================

bool readSubpacketLength(ByteReader& reader, qsizetype& length) {
    quint8 first = 0;
    if (!reader.u8(first)) {
        return false;
    }
    if (first < kNewLengthTwoOctetFirst) {
        length = first;
        return true;
    }
    if (first < kNewLengthFiveOctetMarker) {
        quint8 second = 0;
        if (!reader.u8(second)) {
            return false;
        }
        // RFC 9580: ((first - 192) << 8) + second + 192, in qsizetype (first is 192 or more here).
        length = ((static_cast<qsizetype>(first) - kTwoOctetLengthBase) * kTwoOctetLengthStep) +
                 second + kTwoOctetLengthBase;
        return true;
    }
    quint32 wide = 0;
    if (!reader.u32(wide)) {
        return false;
    }
    length = static_cast<qsizetype>(wide);
    return true;
}

quint32 bigEndian32(const QByteArray& data) {
    ByteReader reader(data);
    quint32 value = 0;
    return reader.u32(value) ? value : 0;
}

/// The subpackets only the hashed area may set: they decide whether a signature or key is valid.
void applyHashedSubpacket(quint8 type, const QByteArray& data, SignaturePacket& signature) {
    switch (type) {
    case kSubCreationTime:
        signature.created = fromUnixSeconds(bigEndian32(data));
        break;
    case kSubSignatureExpiration:
        signature.signature_lifetime_seconds = bigEndian32(data);
        break;
    case kSubKeyExpiration:
        signature.key_lifetime_seconds = bigEndian32(data);
        break;
    case kSubKeyFlags:
        if (!data.isEmpty()) {
            signature.key_flags = static_cast<quint8>(data.at(0));
        }
        break;
    default:
        break;
    }
}

/// Record one subpacket. Only the hashed area is trusted for anything that decides validity;
/// the unhashed area may only name the issuer, a hint the signature itself confirms, or carry
/// the back-signature, which is verified on its own.
void applySubpacket(quint8 type, const QByteArray& data, bool hashed, SignaturePacket& signature) {
    if (type == kSubIssuerKeyId && data.size() == kKeyIdBytes) {
        signature.issuer_key_id = data;
        return;
    }
    if (type == kSubIssuerFingerprint && data.size() == kV4FingerprintBytes + 1 &&
        static_cast<quint8>(data.at(0)) == kSupportedPacketVersion) {
        signature.issuer_fingerprint = data.mid(1);
        return;
    }
    // The back-signature may sit in either area (GnuPG puts it in the unhashed one): it proves
    // itself, by the subkey's own signature over the same binding.
    if (type == kSubEmbeddedSignature) {
        signature.embedded_signature = data;
        return;
    }
    if (hashed) {
        applyHashedSubpacket(type, data, signature);
    }
}

bool isKnownSubpacket(quint8 type) {
    return std::ranges::find(kKnownSubpackets, type) != kKnownSubpackets.end();
}

std::expected<void, QString> parseSubpackets(QByteArrayView area,
                                             bool hashed,
                                             SignaturePacket& signature) {
    ByteReader reader(area);
    while (!reader.atEnd()) {
        qsizetype length = 0;
        quint8 type_byte = 0;
        QByteArray data;
        if (!readSubpacketLength(reader, length) || length < 1 || !reader.u8(type_byte) ||
            !reader.bytes(length - 1, data)) {
            return std::unexpected(QStringLiteral("A signature subpacket runs past its area"));
        }
        const quint8 type = type_byte & kSubpacketTypeMask;
        const bool critical = (type_byte & kSubpacketCriticalBit) != 0;
        if (critical && !isKnownSubpacket(type)) {
            return std::unexpected(
                QStringLiteral("The signature carries a critical subpacket (type %1) this "
                               "verifier does not understand")
                    .arg(type));
        }
        applySubpacket(type, data, hashed, signature);
    }
    return {};
}

/// A v4 signature's fixed fields and hashed subpackets: everything its trailer hashes.
std::expected<void, QString> readHashedPart(ByteReader& reader,
                                            const QByteArray& body,
                                            SignaturePacket& signature) {
    quint8 version = 0;
    quint32 hashed_length = 0;
    QByteArray hashed_area;
    if (!reader.u8(version) || version != kSupportedPacketVersion) {
        return std::unexpected(
            QStringLiteral("OpenPGP signature version %1 is not supported (only version 4 is)")
                .arg(version));
    }
    if (!reader.u8(signature.type) || !reader.u8(signature.key_algorithm) ||
        !reader.u8(signature.hash_algorithm) || !reader.u16(hashed_length) ||
        !reader.bytes(hashed_length, hashed_area)) {
        return std::unexpected(QStringLiteral("The OpenPGP signature packet is truncated"));
    }
    signature.hashed_prefix = body.left(kSignatureFixedPrefixBytes + hashed_area.size());
    return parseSubpackets(hashed_area, true, signature);
}

/// The algorithm-specific values after the digest prefix.
bool readSignatureValues(ByteReader& reader, SignaturePacket& signature) {
    const auto algorithm = static_cast<KeyAlgorithm>(signature.key_algorithm);
    if (algorithm == KeyAlgorithm::Rsa || algorithm == KeyAlgorithm::RsaSignOnly) {
        return reader.mpi(signature.rsa_value);
    }
    if (algorithm == KeyAlgorithm::EdDsaLegacy) {
        QByteArray r_value;
        QByteArray s_value;
        if (!reader.mpi(r_value) || !reader.mpi(s_value) || r_value.size() > kEd25519Bytes ||
            s_value.size() > kEd25519Bytes) {
            return false;
        }
        // An MPI drops leading zero bytes; EdDSA's R and S are fixed 32-byte strings.
        signature.eddsa_signature = QByteArray(kEd25519Bytes - r_value.size(), '\0') + r_value +
                                    QByteArray(kEd25519Bytes - s_value.size(), '\0') + s_value;
        return true;
    }
    return true;  // an algorithm this verifier cannot check: it is refused when verified
}

// ============================================================================
// Public-key algorithm material
// ============================================================================

bool readEdDsaKey(ByteReader& reader, PublicKeyPacket& key) {
    quint8 oid_length = 0;
    QByteArray oid;
    QByteArray point;
    if (!reader.u8(oid_length) || !reader.bytes(oid_length, oid) || !reader.mpi(point)) {
        return false;
    }
    const QByteArray ed25519_oid(reinterpret_cast<const char*>(kEd25519Oid.data()),
                                 static_cast<qsizetype>(kEd25519Oid.size()));
    if (oid == ed25519_oid && point.size() == kEd25519Bytes + 1 &&
        static_cast<quint8>(point.at(0)) == kEd25519PointPrefix) {
        key.ed25519_point = point.mid(1);
        key.supported = true;
    }
    return true;
}

}  // namespace

// ============================================================================
// Public API
// ============================================================================

std::expected<QByteArray, QString> dearmor(const QByteArray& data) {
    if (data.isEmpty()) {
        return std::unexpected(QStringLiteral("The OpenPGP data is empty"));
    }
    if (data.size() > kMaxOpenPgpInputBytes) {
        return std::unexpected(
            QStringLiteral("The OpenPGP data is larger than any key or "
                           "signature a vendor publishes"));
    }
    if ((static_cast<quint8>(data.at(0)) & kPacketHeaderBit) != 0) {
        return data;  // already binary
    }
    const QStringList lines = QString::fromLatin1(data).split(QLatin1Char('\n'));
    QByteArray binary;
    for (qsizetype index = 0; index < lines.size(); ++index) {
        if (!isArmorBegin(lines.at(index).trimmed())) {
            continue;
        }
        const auto block = decodeArmorBlock(lines, index);
        if (!block) {
            return std::unexpected(block.error());
        }
        binary.append(*block);
    }
    if (binary.isEmpty()) {
        return std::unexpected(QStringLiteral("The data holds no OpenPGP key or signature"));
    }
    return binary;
}

std::expected<QList<Packet>, QString> parsePackets(QByteArrayView data) {
    ByteReader reader(data);
    QList<Packet> packets;
    while (!reader.atEnd()) {
        if (packets.size() >= kMaxPackets) {
            return std::unexpected(QStringLiteral("The OpenPGP data holds too many packets"));
        }
        auto packet = readPacket(reader);
        if (!packet) {
            return std::unexpected(packet.error());
        }
        packets.append(std::move(*packet));
    }
    if (packets.isEmpty()) {
        return std::unexpected(QStringLiteral("The OpenPGP data holds no packets"));
    }
    return packets;
}

std::expected<PublicKeyPacket, QString> parsePublicKeyBody(const QByteArray& body) {
    ByteReader reader(body);
    quint8 version = 0;
    quint32 created = 0;
    PublicKeyPacket key;
    if (!reader.u8(version) || version != kSupportedPacketVersion) {
        return std::unexpected(
            QStringLiteral("OpenPGP key version %1 is not supported (only version 4 is)")
                .arg(version));
    }
    if (!reader.u32(created) || !reader.u8(key.algorithm)) {
        return std::unexpected(QStringLiteral("The OpenPGP key packet is truncated"));
    }
    key.body = body;
    key.created = fromUnixSeconds(created);
    const auto algorithm = static_cast<KeyAlgorithm>(key.algorithm);
    bool material_read = true;
    if (algorithm == KeyAlgorithm::Rsa || algorithm == KeyAlgorithm::RsaSignOnly) {
        material_read = reader.mpi(key.rsa_modulus) && reader.mpi(key.rsa_exponent);
        key.supported = material_read;
    } else if (algorithm == KeyAlgorithm::EdDsaLegacy) {
        material_read = readEdDsaKey(reader, key);
    }
    if (!material_read) {
        return std::unexpected(QStringLiteral("The OpenPGP key material is truncated"));
    }
    QByteArray framed;
    framed.append(static_cast<char>(kV4FingerprintPrefix));
    const auto length = static_cast<quint32>(body.size());
    framed.append(static_cast<char>((length >> kByteShift) & kByteMask));
    framed.append(static_cast<char>(length & kByteMask));
    framed.append(body);
    key.fingerprint = QCryptographicHash::hash(framed, QCryptographicHash::Sha1);
    return key;
}

namespace {

/// A v3 signature's fixed fields (RFC 4880 section 5.2.2): version 3, five hashed bytes (type,
/// creation time), the signer's key ID, the two algorithms.
bool readV3Fields(ByteReader& reader, SignaturePacket& signature, quint32& created) {
    constexpr quint8 kV3HashedLength = 5;
    quint8 version = 0;
    quint8 hashed_length = 0;
    const bool hashed = reader.u8(version) && reader.u8(hashed_length) &&
                        hashed_length == kV3HashedLength && reader.u8(signature.type) &&
                        reader.u32(created);
    return hashed && reader.bytes(kKeyIdBytes, signature.issuer_key_id) &&
           reader.u8(signature.key_algorithm) && reader.u8(signature.hash_algorithm);
}

/// A v3 signature: its fields, the digest prefix, the values. It hashes only its type and time.
std::expected<SignaturePacket, QString> parseV3SignatureBody(const QByteArray& body) {
    constexpr qsizetype kV3HashedOffset = 2;  // after the version and the hashed-length byte
    constexpr qsizetype kV3HashedBytes = 5;
    ByteReader reader(body);
    SignaturePacket signature;
    quint32 created = 0;
    if (!readV3Fields(reader, signature, created) ||
        !reader.bytes(kDigestPrefixBytes, signature.left16) ||
        !readSignatureValues(reader, signature)) {
        return std::unexpected(QStringLiteral("The OpenPGP v3 signature packet is truncated"));
    }
    signature.version = kV3SignatureVersion;
    signature.hashed_prefix = body.mid(kV3HashedOffset, kV3HashedBytes);
    signature.created = fromUnixSeconds(created);
    return signature;
}

}  // namespace

std::expected<SignaturePacket, QString> parseSignatureBody(const QByteArray& body) {
    if (!body.isEmpty() && static_cast<quint8>(body.at(0)) == kV3SignatureVersion) {
        return parseV3SignatureBody(body);
    }
    ByteReader reader(body);
    SignaturePacket signature;
    if (auto hashed = readHashedPart(reader, body, signature); !hashed) {
        return std::unexpected(hashed.error());
    }
    quint32 unhashed_length = 0;
    QByteArray unhashed_area;
    if (!reader.u16(unhashed_length) || !reader.bytes(unhashed_length, unhashed_area) ||
        !reader.bytes(kDigestPrefixBytes, signature.left16) ||
        !readSignatureValues(reader, signature)) {
        return std::unexpected(QStringLiteral("The OpenPGP signature packet is truncated"));
    }
    if (auto unhashed = parseSubpackets(unhashed_area, false, signature); !unhashed) {
        return std::unexpected(unhashed.error());
    }
    if (!signature.created.isValid()) {
        return std::unexpected(QStringLiteral("The OpenPGP signature has no creation time"));
    }
    return signature;
}

QByteArray keyIdOf(const QByteArray& fingerprint) {
    return fingerprint.right(kKeyIdBytes);
}

QString hexOf(const QByteArray& bytes) {
    return QString::fromLatin1(bytes.toHex()).toUpper();
}

}  // namespace sak::openpgp
