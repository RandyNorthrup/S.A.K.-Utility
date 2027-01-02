// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file apfs_crypto.cpp
/// @brief APFS FileVault cryptographic primitives implementation (Windows CNG).

#include "sak/apfs_crypto.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QtEndian>

#include <algorithm>
#include <cstdint>
#include <cstring>

#include <windows.h>

#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace sak::apfs_crypto {

namespace {

/// @brief RAII wrapper for a BCrypt algorithm provider handle.
class AlgProvider {
public:
    explicit AlgProvider(LPCWSTR alg_id, ULONG flags = 0) {
        if (BCryptOpenAlgorithmProvider(&m_handle, alg_id, nullptr, flags) != 0) {
            m_handle = nullptr;
        }
    }
    ~AlgProvider() {
        if (m_handle != nullptr) {
            BCryptCloseAlgorithmProvider(m_handle, 0);
        }
    }
    AlgProvider(const AlgProvider&) = delete;
    AlgProvider& operator=(const AlgProvider&) = delete;
    [[nodiscard]] bool valid() const { return m_handle != nullptr; }
    [[nodiscard]] BCRYPT_ALG_HANDLE get() const { return m_handle; }

private:
    BCRYPT_ALG_HANDLE m_handle{nullptr};
};

/// @brief RAII wrapper for a BCrypt symmetric key handle.
class SymKey {
public:
    SymKey(BCRYPT_ALG_HANDLE alg, const QByteArray& key) {
        if (BCryptGenerateSymmetricKey(alg,
                                       &m_handle,
                                       nullptr,
                                       0,
                                       reinterpret_cast<PUCHAR>(const_cast<char*>(key.data())),
                                       static_cast<ULONG>(key.size()),
                                       0) != 0) {
            m_handle = nullptr;
        }
    }
    ~SymKey() {
        if (m_handle != nullptr) {
            BCryptDestroyKey(m_handle);
        }
    }
    SymKey(const SymKey&) = delete;
    SymKey& operator=(const SymKey&) = delete;
    [[nodiscard]] bool valid() const { return m_handle != nullptr; }
    [[nodiscard]] BCRYPT_KEY_HANDLE get() const { return m_handle; }

private:
    BCRYPT_KEY_HANDLE m_handle{nullptr};
};

/// @brief Set the AES chaining mode (ECB) on an algorithm provider.
bool setEcbMode(BCRYPT_ALG_HANDLE alg) {
    return BCryptSetProperty(alg,
                             BCRYPT_CHAINING_MODE,
                             reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_ECB)),
                             sizeof(BCRYPT_CHAIN_MODE_ECB),
                             0) == 0;
}

/// @brief True if @p n is a valid AES key length (128/192/256-bit).
bool isAesKeyLen(qsizetype n) {
    return n == 16 || n == 24 || n == 32;
}

/// @brief AES-ECB transform of @p data (a multiple of 16 bytes) in one CNG call.
/// ECB processes each 16-byte block independently -- the building block for both
/// RFC 3394 (single block) and the AES-XTS construction (whole data unit). The
/// Windows CNG XTS-AES provider rejects BCryptEncrypt on this platform, so XTS is
/// built here from AES-ECB, which is the textbook XTS definition.
QByteArray aesEcbTransform(const QByteArray& key, const QByteArray& data, bool encrypt) {
    if (!isAesKeyLen(key.size()) || data.isEmpty() || (data.size() % 16) != 0) {
        return {};
    }
    const AlgProvider alg(BCRYPT_AES_ALGORITHM);
    if (!alg.valid() || !setEcbMode(alg.get())) {
        return {};
    }
    const SymKey sym_key(alg.get(), key);
    if (!sym_key.valid()) {
        return {};
    }
    QByteArray out(data.size(), 0);
    ULONG produced = 0;
    auto* in = reinterpret_cast<PUCHAR>(const_cast<char*>(data.data()));
    auto* dst = reinterpret_cast<PUCHAR>(out.data());
    const auto len = static_cast<ULONG>(data.size());
    const NTSTATUS status =
        encrypt
            ? BCryptEncrypt(sym_key.get(), in, len, nullptr, nullptr, 0, dst, len, &produced, 0)
            : BCryptDecrypt(sym_key.get(), in, len, nullptr, nullptr, 0, dst, len, &produced, 0);
    if (status != 0 || produced != len) {
        return {};
    }
    return out;
}

/// @brief AES-ECB transform of exactly one 16-byte block.
QByteArray aesEcbBlock(const QByteArray& key, const QByteArray& block16, bool encrypt) {
    if (block16.size() != 16) {
        return {};
    }
    return aesEcbTransform(key, block16, encrypt);
}

/// @brief 16-byte little-endian serialization of an XTS data-unit number.
QByteArray le128(uint64_t value) {
    QByteArray out(16, 0);
    qToLittleEndian<quint64>(value, out.data());
    return out;
}

/// @brief GF(2^128) multiply-by-alpha (x), little-endian, reduction poly 0x87 --
/// advances the XTS tweak from one 16-byte block to the next (IEEE Std 1619).
QByteArray gf128MulAlpha(const QByteArray& t) {
    QByteArray out = t;
    uint32_t carry = 0;
    for (char& byte : out) {
        const uint32_t b = static_cast<uint8_t>(byte);
        byte = static_cast<char>(((b << 1U) | carry) & 0xFFU);
        carry = b >> 7U;
    }
    if (carry != 0) {
        out.front() = static_cast<char>(static_cast<uint8_t>(out.front()) ^ 0x87U);
    }
    return out;
}

/// @brief XOR of two byte strings of the same length.
QByteArray xorBytes(const QByteArray& left, const QByteArray& right) {
    QByteArray out(left.size(), 0);
    std::ranges::transform(left, right, out.begin(), [](const char a, const char b) {
        return static_cast<char>(static_cast<uint8_t>(a) ^ static_cast<uint8_t>(b));
    });
    return out;
}

/// @brief XTS transform of one data unit (size a multiple of 16) under key1/key2.
QByteArray xtsTransformUnit(const QByteArray& key1,
                            const QByteArray& key2,
                            uint64_t data_unit,
                            const QByteArray& unitData,
                            bool encrypt) {
    QByteArray tj = aesEcbBlock(key2, le128(data_unit), true);
    if (tj.size() != 16) {
        return {};
    }
    const qsizetype blocks = unitData.size() / 16;
    QByteArray tweakStream(unitData.size(), 0);
    for (qsizetype j = 0; j < blocks; ++j) {
        std::memcpy(tweakStream.data() + (j * 16), tj.constData(), 16);
        tj = gf128MulAlpha(tj);
    }
    const QByteArray transformed = aesEcbTransform(key1, xorBytes(unitData, tweakStream), encrypt);
    if (transformed.size() != unitData.size()) {
        return {};
    }
    return xorBytes(transformed, tweakStream);
}

/// @brief AES-XTS-128 transform of @p data as consecutive @p unitBytes data units,
/// tweak of unit u = firstDataUnit + u. Built from AES-ECB (see aesEcbTransform).
QByteArray xtsTransform(const QByteArray& xts_key,
                        uint64_t first_data_unit,
                        const QByteArray& data,
                        int unit_bytes,
                        bool encrypt) {
    if (xts_key.size() != kApfsUnwrappedKeyBytes || unit_bytes <= 0 || (unit_bytes % 16) != 0 ||
        data.isEmpty() || (data.size() % unit_bytes) != 0) {
        return {};
    }
    const QByteArray key1 = xts_key.left(16);
    const QByteArray key2 = xts_key.mid(16, 16);
    const int units = static_cast<int>(data.size() / unit_bytes);
    QByteArray out(data.size(), 0);
    for (int u = 0; u < units; ++u) {
        const QByteArray unit_data = data.mid(static_cast<qsizetype>(u) * unit_bytes, unit_bytes);
        const QByteArray r = xtsTransformUnit(key1, key2, first_data_unit + u, unit_data, encrypt);
        if (r.size() != unit_bytes) {
            return {};
        }
        std::memcpy(out.data() + (static_cast<qsizetype>(u) * unit_bytes),
                    r.constData(),
                    unit_bytes);
    }
    return out;
}

/// @brief XOR a big-endian 64-bit counter @p t into the 8-byte block @p a.
void xorCounter(unsigned char* a, uint64_t t) {
    for (uint32_t i = 0; i < 8; ++i) {
        a[7 - i] ^= static_cast<unsigned char>((t >> (8 * i)) & 0xFFU);
    }
}

}  // namespace

QByteArray randomBytes(int count) {
    if (count <= 0) {
        return {};
    }
    QByteArray out(count, 0);
    if (BCryptGenRandom(nullptr,
                        reinterpret_cast<PUCHAR>(out.data()),
                        static_cast<ULONG>(count),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        return {};
    }
    return out;
}

QByteArray sha256(const QByteArray& data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

QByteArray hmacSha256(const QByteArray& key, const QByteArray& message) {
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha256);
}

QByteArray pbkdf2Sha256(const QByteArray& password,
                        const QByteArray& salt,
                        uint64_t iterations,
                        int key_length) {
    // A hostile keybag can claim an arbitrary iteration count; PBKDF2 would then spin for that
    // many HMAC rounds -- an unlock-time denial of service. Real APFS FileVault keybags use a
    // low-hundreds-of-thousands count, so refuse anything past a generous ceiling and fail the
    // unlock closed rather than derive against an attacker-chosen work factor.
    constexpr uint64_t kMaxPbkdf2Iterations = 100'000'000ULL;
    if (key_length <= 0 || iterations == 0 || iterations > kMaxPbkdf2Iterations) {
        return {};
    }
    const AlgProvider alg(BCRYPT_SHA256_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!alg.valid()) {
        return {};
    }
    QByteArray out(key_length, 0);
    const NTSTATUS status =
        BCryptDeriveKeyPBKDF2(alg.get(),
                              reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())),
                              static_cast<ULONG>(password.size()),
                              reinterpret_cast<PUCHAR>(const_cast<char*>(salt.data())),
                              static_cast<ULONG>(salt.size()),
                              iterations,
                              reinterpret_cast<PUCHAR>(out.data()),
                              static_cast<ULONG>(key_length),
                              0);
    if (status != 0) {
        return {};
    }
    return out;
}

QByteArray aesEcbEncryptBlock(const QByteArray& key, const QByteArray& block16) {
    return aesEcbBlock(key, block16, true);
}

QByteArray aesKeyWrap(const QByteArray& kek, const QByteArray& plaintext_key) {
    if (kek.size() != kApfsKekBytes || plaintext_key.isEmpty() || (plaintext_key.size() % 8) != 0) {
        return {};
    }
    const int n = static_cast<int>(plaintext_key.size() / 8);
    QByteArray a(8, '\xA6');
    QByteArray r = plaintext_key;
    QByteArray buf(16, 0);
    for (int j = 0; j < 6; ++j) {
        for (int i = 1; i <= n; ++i) {
            const qsizetype r_offset = qsizetype{i - 1} * 8;
            std::memcpy(buf.data(), a.constData(), 8);
            std::memcpy(buf.data() + 8, r.constData() + r_offset, 8);
            const QByteArray b = aesEcbBlock(kek, buf, true);
            if (b.size() != 16) {
                return {};
            }
            std::memcpy(a.data(), b.constData(), 8);
            xorCounter(reinterpret_cast<unsigned char*>(a.data()),
                       (static_cast<uint64_t>(n) * j) + i);
            std::memcpy(r.data() + r_offset, b.constData() + 8, 8);
        }
    }
    QByteArray out;
    out.append(a);
    out.append(r);
    return out;
}

std::optional<QByteArray> aesKeyUnwrap(const QByteArray& kek, const QByteArray& wrapped_key) {
    if (kek.size() != kApfsKekBytes || wrapped_key.size() < 16 || (wrapped_key.size() % 8) != 0) {
        return std::nullopt;
    }
    const int n = static_cast<int>(wrapped_key.size() / 8) - 1;
    QByteArray a = wrapped_key.left(8);
    QByteArray r = wrapped_key.mid(8);
    QByteArray buf(16, 0);
    for (int j = 5; j >= 0; --j) {
        for (int i = n; i >= 1; --i) {
            const qsizetype r_offset = qsizetype{i - 1} * 8;
            std::memcpy(buf.data(), a.constData(), 8);
            xorCounter(reinterpret_cast<unsigned char*>(buf.data()),
                       (static_cast<uint64_t>(n) * j) + i);
            std::memcpy(buf.data() + 8, r.constData() + r_offset, 8);
            const QByteArray b = aesEcbBlock(kek, buf, false);
            if (b.size() != 16) {
                return std::nullopt;
            }
            std::memcpy(a.data(), b.constData(), 8);
            std::memcpy(r.data() + r_offset, b.constData() + 8, 8);
        }
    }
    const bool integrity_ok = std::ranges::all_of(a, [](const char byte) {
        return static_cast<unsigned char>(byte) == 0xA6;
    });
    if (!integrity_ok) {
        return std::nullopt;  // integrity check failed (wrong key)
    }
    return r;
}

QByteArray xtsEncrypt(const QByteArray& xts_key,
                      uint64_t first_data_unit,
                      const QByteArray& data,
                      int unit_bytes) {
    return xtsTransform(xts_key, first_data_unit, data, unit_bytes, true);
}

QByteArray xtsDecrypt(const QByteArray& xts_key,
                      uint64_t first_data_unit,
                      const QByteArray& data,
                      int unit_bytes) {
    return xtsTransform(xts_key, first_data_unit, data, unit_bytes, false);
}

QByteArray xtsEncryptBlock(const QByteArray& vek,
                           uint64_t blockAddr,
                           const QByteArray& plaintext_block) {
    return xtsEncrypt(vek, blockAddr * kApfsCryptoUnitsPerBlock, plaintext_block);
}

QByteArray xtsDecryptBlock(const QByteArray& vek,
                           uint64_t blockAddr,
                           const QByteArray& ciphertext_block) {
    return xtsDecrypt(vek, blockAddr * kApfsCryptoUnitsPerBlock, ciphertext_block);
}

}  // namespace sak::apfs_crypto
