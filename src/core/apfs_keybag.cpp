// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file apfs_keybag.cpp
/// @brief APFS FileVault keybag + DER key-blob construction implementation.

#include "sak/apfs_keybag.h"

#include "sak/apfs_crypto.h"

#include <QtEndian>

#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace sak::apfs_keybag {

namespace {

void putLe16(QByteArray& b, int off, uint16_t v) {
    qToLittleEndian(v, reinterpret_cast<uchar*>(b.data() + off));
}
void putLe32(QByteArray& b, int off, uint32_t v) {
    qToLittleEndian(v, reinterpret_cast<uchar*>(b.data() + off));
}
void putLe64(QByteArray& b, int off, uint64_t v) {
    qToLittleEndian(v, reinterpret_cast<uchar*>(b.data() + off));
}
uint16_t getLe16(const QByteArray& b, int off) {
    return qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(b.constData() + off));
}
uint32_t getLe32(const QByteArray& b, int off) {
    return qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(b.constData() + off));
}

/// @brief Bytes a 16-byte-aligned keybag entry with @p key_bytes of key data takes: the
/// 24-byte entry header and the key, rounded up to the next multiple of 16.
int packedEntryBytes(int key_bytes) {
    return (0x18 + key_bytes + 15) / 16 * 16;
}

/// @brief One parsed DER TLV field (tag + value; constructed values re-parsed).
struct DerField {
    uint8_t tag{0};
    QByteArray value;
};

/// @brief Decode a big-endian DER INTEGER value into a uint64.
uint64_t derBigEndianU64(const QByteArray& value) {
    uint64_t v = 0;
    for (const char c : value) {
        v = (v << 8U) | static_cast<uint8_t>(c);
    }
    return v;
}

/// @brief Assign one inner keyblob DER field into the parsed params by its tag.
void assignKeyBlobField(KeyBlobParams* out, uint8_t tag, const QByteArray& value) {
    switch (tag) {
    case 0x81:
        out->uuid = value;
        break;
    case 0x82:
        out->flags8 = value;
        break;
    case 0x83:
        out->wrappedKey = value;
        break;
    case 0x84:
        // A DER INTEGER wider than 8 bytes cannot be a real PBKDF2 iteration count and would
        // silently overflow the uint64 accumulator in derBigEndianU64. Treat an over-wide
        // value as out-of-range (UINT64_MAX) so the downstream iteration cap fails the unlock
        // closed instead of deriving against a wrapped, attacker-chosen count.
        out->iterations = value.size() <= static_cast<qsizetype>(sizeof(uint64_t))
                              ? derBigEndianU64(value)
                              : std::numeric_limits<uint64_t>::max();
        break;
    case 0x85:
        out->salt = value;
        break;
    default:
        break;
    }
}

/// @brief Parse a flat sequence of DER TLV fields (short + long-form lengths).
QList<DerField> derParse(const QByteArray& buf) {
    QList<DerField> out;
    qsizetype i = 0;
    while (i + 2 <= buf.size()) {
        const auto tag = static_cast<uint8_t>(buf.at(i++));
        const auto lead = static_cast<uint8_t>(buf.at(i++));
        qint64 len = lead;
        if ((lead & 0x80U) != 0) {
            const int n = static_cast<int>(lead & 0x7FU);
            // Reject the indefinite form (n==0), a length that cannot fit qint64 (n>8), or one
            // whose length bytes run off the buffer -- accumulating them unchecked overflowed
            // the old signed int to a NEGATIVE len that slipped past the i+len bound and drove
            // buf.at(i) to a negative (out-of-bounds) index.
            if (n == 0 || n > 8 || i + n > buf.size()) {
                break;
            }
            // Accumulate UNSIGNED. An 8-byte length with bit 63 set overflows a signed qint64
            // shift, which is undefined behavior before the len<0 test below ever sees it --
            // the check was relying on the wrap it is not entitled to assume. Bounding the
            // unsigned value against the bytes actually remaining also removes the i+len
            // overflow the later test would otherwise have to survive.
            quint64 accumulated = 0;
            for (int k = 0; k < n; ++k) {
                accumulated = (accumulated << 8U) | static_cast<uint8_t>(buf.at(i++));
            }
            if (std::cmp_greater(accumulated, buf.size() - i)) {
                break;
            }
            len = static_cast<qint64>(accumulated);
        }
        if (len < 0 || i + len > buf.size()) {
            break;
        }
        out.append({.tag = tag, .value = buf.mid(i, len)});
        i += len;
    }
    return out;
}

/// @brief Minimal big-endian DER INTEGER content for a non-negative value
/// (leading 0x00 added when the top bit is set, per DER).
QByteArray derIntegerBytes(uint64_t value) {
    QByteArray be;
    if (value == 0) {
        be.append('\0');
    } else {
        while (value != 0) {
            be.prepend(static_cast<char>(value & 0xFFU));
            value >>= 8U;
        }
    }
    if ((static_cast<unsigned char>(be.at(0)) & 0x80U) != 0) {
        be.prepend('\0');
    }
    return be;
}

}  // namespace

QList<KeybagEntry> parseKeybagBlock(const QByteArray& block, bool align16) {
    QList<KeybagEntry> out;
    if (block.size() < 0x30) {
        return out;
    }
    const uint32_t magic = getLe32(block, 0x18);
    if (magic != kApfsObjectTypeContainerKeybag && magic != kApfsObjectTypeVolumeKeybag) {
        return out;
    }
    if (getLe16(block, 0x20) != kApfsKeybagVersion) {
        return out;
    }
    const int nkeys = getLe16(block, 0x22);
    int p = 0x30;
    for (int i = 0; i < nkeys; ++i) {
        if (p + 0x18 > block.size()) {
            break;
        }
        const int klen = getLe16(block, p + 0x12);
        if (p + 0x18 + klen > block.size()) {
            break;
        }
        out.append({
            .uuid = block.mid(p, 16),
            .tag = getLe16(block, p + 0x10),
            .keydata = block.mid(p + 0x18, klen),
        });
        p += align16 ? packedEntryBytes(klen) : (0x18 + klen);
    }
    return out;
}

bool parseKeyBlob(const QByteArray& blob, KeyBlobParams* out) {
    if (out == nullptr) {
        return false;
    }
    const QList<DerField> top = derParse(blob);
    if (top.isEmpty() || top.first().tag != 0x30) {
        return false;
    }
    QByteArray keyblob;
    for (const auto& f : derParse(top.first().value)) {
        if (f.tag == 0xA3) {
            keyblob = f.value;
        }
    }
    for (const auto& f : derParse(keyblob)) {
        assignKeyBlobField(out, f.tag, f.value);
    }
    return out->wrappedKey.size() == 40;
}

QByteArray derLength(int length) {
    QByteArray out;
    if (length < 0x80) {
        out.append(static_cast<char>(length));
        return out;
    }
    QByteArray be;
    auto v = static_cast<uint32_t>(length);
    while (v != 0) {
        be.prepend(static_cast<char>(v & 0xFFU));
        v >>= 8U;
    }
    out.append(static_cast<char>(0x80U | static_cast<uint32_t>(be.size())));
    out.append(be);
    return out;
}

QByteArray derTlv(uint8_t tag, const QByteArray& value) {
    QByteArray out;
    out.append(static_cast<char>(tag));
    out.append(derLength(static_cast<int>(value.size())));
    out.append(value);
    return out;
}

namespace {

/// @brief Wrap an inner keyblob field list in the outer SEQUENCE. The outer HMAC
/// authenticates the keyblob ([0xA3] TLV) under the key SHA256(magic || outerSalt).
QByteArray wrapBlob(const KeyBlobParams& p, const QByteArray& inner) {
    const QByteArray keyblob = derTlv(0xA3, inner);
    QByteArray hmac_input(kApfsKeyBlobHmacMagic, kApfsKeyBlobHmacMagicLen);
    hmac_input.append(p.outerSalt);
    const QByteArray hmac = sak::apfs_crypto::hmacSha256(sak::apfs_crypto::sha256(hmac_input),
                                                         keyblob);
    QByteArray outer;
    outer.append(derTlv(0x80, QByteArray(1, '\0')));
    outer.append(derTlv(0x81, hmac));
    outer.append(derTlv(0x82, p.outerSalt));
    outer.append(keyblob);
    return derTlv(0x30, outer);
}

/// @brief The first three inner keyblob fields shared by VEK and KEK blobs.
QByteArray innerHead(const KeyBlobParams& p) {
    QByteArray inner;
    inner.append(derTlv(0x80, QByteArray(1, '\0')));
    inner.append(derTlv(0x81, p.uuid));
    inner.append(derTlv(0x82, p.flags8));
    inner.append(derTlv(0x83, p.wrappedKey));
    return inner;
}

}  // namespace

QByteArray buildVekBlob(const KeyBlobParams& p) {
    return wrapBlob(p, innerHead(p));
}

QByteArray buildKekBlob(const KeyBlobParams& p) {
    QByteArray inner = innerHead(p);
    inner.append(derTlv(0x84, derIntegerBytes(p.iterations)));
    inner.append(derTlv(0x85, p.salt));
    return wrapBlob(p, inner);
}

QByteArray buildKeybagBlock(
    uint32_t magic, uint64_t oid, uint64_t xid, const QList<KeybagEntry>& entries, int blockSize) {
    // Fail closed on a malformed entry: every keybag entry copies a fixed 16-byte
    // ke_uuid (an undersized uuid would read past the source buffer), and the packed
    // entries must fit the block (else the writes below overflow it). Reject the
    // whole block rather than emit a corrupt keybag or read/write out of bounds.
    int packedBytes = 0x30;
    for (const auto& e : entries) {
        if (e.uuid.size() != 16) {
            return {};
        }
        packedBytes += packedEntryBytes(static_cast<int>(e.keydata.size()));
    }
    if (packedBytes > blockSize) {
        return {};
    }
    QByteArray b(blockSize, '\0');
    putLe64(b, 0x08, oid);
    putLe64(b, 0x10, xid);
    putLe32(b, 0x18, magic);
    int p = 0x30;
    for (const auto& e : entries) {
        const int klen = static_cast<int>(e.keydata.size());
        std::memcpy(b.data() + p, e.uuid.constData(), 16);
        putLe16(b, p + 0x10, e.tag);
        putLe16(b, p + 0x12, static_cast<uint16_t>(klen));
        std::memcpy(b.data() + p + 0x18, e.keydata.constData(), static_cast<size_t>(klen));
        p += packedEntryBytes(klen);
    }
    putLe16(b, 0x20, kApfsKeybagVersion);
    putLe16(b, 0x22, static_cast<uint16_t>(entries.size()));
    // kl_nbytes covers the 16-byte kb_locker header + the packed entry region.
    putLe32(b, 0x24, static_cast<uint32_t>(0x10 + (p - 0x30)));
    return b;
}

QByteArray buildApfsckContainerKeybagBlock(
    uint32_t magic, uint64_t oid, uint64_t xid, const QList<KeybagEntry>& entries, int blockSize) {
    constexpr int kLockerEntries = 0x30;  // obj_phys(32) + kb_locker header(16)
    constexpr int kEntryHeader = 0x18;    // ke_uuid(16) + ke_tag(2) + ke_keylen(2) + padding(4)
    int packed = 0;
    for (const auto& e : entries) {
        if (e.uuid.size() != 16) {
            return {};
        }
        packed += kEntryHeader + static_cast<int>(e.keydata.size());  // no 16-byte alignment
    }
    // apfsck requires a trailing null entry (one kEntryHeader of zeros) after the
    // packed entries, and reports the leftover byte count against sizeof(entry).
    if (kLockerEntries + packed + kEntryHeader > blockSize) {
        return {};
    }
    QByteArray b(blockSize, '\0');
    putLe64(b, 0x08, oid);
    putLe64(b, 0x10, xid);
    putLe32(b, 0x18, magic);
    int p = kLockerEntries;
    for (const auto& e : entries) {
        const int klen = static_cast<int>(e.keydata.size());
        std::memcpy(b.data() + p, e.uuid.constData(), 16);
        putLe16(b, p + 0x10, e.tag);
        putLe16(b, p + 0x12, static_cast<uint16_t>(klen));
        std::memcpy(b.data() + p + kEntryHeader, e.keydata.constData(), static_cast<size_t>(klen));
        p += kEntryHeader + klen;
    }
    putLe16(b, 0x20, kApfsKeybagVersion);
    putLe16(b, 0x22, static_cast<uint16_t>(entries.size()));
    // kl_nbytes = the packed entries + the trailing null entry (no locker header),
    // matching apfsck's entry walk (which subtracts keylen + sizeof(entry) each step
    // and expects a final leftover of exactly one null entry).
    putLe32(b, 0x24, static_cast<uint32_t>(packed + kEntryHeader));
    return b;
}

}  // namespace sak::apfs_keybag
