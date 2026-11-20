// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_id_token.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>

#include <optional>
#include <vector>

#include <windows.h>

#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace sak::ai {
namespace {

constexpr int kJwtParts = 3;
constexpr int kBase64Quantum = 4;
constexpr qsizetype kSha256Bytes = 32;
constexpr qsizetype kBitsPerByte = 8;

[[nodiscard]] std::unexpected<QString> refused() {
    return std::unexpected(QString::fromLatin1(kIdTokenRefused));
}

/// Base64url without padding to bytes; empty on any character outside the alphabet.
[[nodiscard]] std::optional<QByteArray> base64Url(const QByteArray& part) {
    static const QRegularExpression kAlphabet(QStringLiteral("^[A-Za-z0-9_-]+$"));
    if (!kAlphabet.match(QString::fromLatin1(part)).hasMatch()) {
        return std::nullopt;
    }
    QByteArray padded = part;
    while (padded.size() % kBase64Quantum != 0) {
        padded.append('=');
    }
    auto decoded = QByteArray::fromBase64Encoding(
        padded, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) {
        return std::nullopt;
    }
    return *decoded;
}

[[nodiscard]] std::optional<QJsonObject> jsonPart(const QByteArray& part) {
    const auto bytes = base64Url(part);
    if (!bytes) {
        return std::nullopt;
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(*bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    return document.object();
}

/// An RSA key for signatures (use "sig" and alg RS256 where it names them).
[[nodiscard]] bool isRsaSigningKey(const QJsonObject& key) {
    const QJsonValue use = key.value(QStringLiteral("use"));
    const QJsonValue alg = key.value(QStringLiteral("alg"));
    return key.value(QStringLiteral("kty")).toString() == QLatin1StringView("RSA") &&
           (use.isUndefined() || use.toString() == QLatin1StringView("sig")) &&
           (alg.isUndefined() || alg.toString() == QLatin1StringView("RS256"));
}

/// The one RSA signing key the header's kid names, as (modulus, exponent).
[[nodiscard]] std::optional<std::pair<QByteArray, QByteArray>> signingKey(
    const QByteArray& jwks_json, const QString& kid) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(jwks_json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    std::optional<QJsonObject> found;
    for (const auto& value : document.object().value(QStringLiteral("keys")).toArray()) {
        const QJsonObject key = value.toObject();
        if (key.value(QStringLiteral("kid")).toString() != kid) {
            continue;
        }
        if (found) {
            return std::nullopt;  // two keys with one kid: which one signed is not settled
        }
        found = key;
    }
    if (!found || !isRsaSigningKey(*found)) {
        return std::nullopt;
    }
    const auto modulus = base64Url(found->value(QStringLiteral("n")).toString().toLatin1());
    const auto exponent = base64Url(found->value(QStringLiteral("e")).toString().toLatin1());
    if (!modulus || !exponent) {
        return std::nullopt;
    }
    return std::pair{*modulus, *exponent};
}

/// The audience and authorised party name @p client_id as OIDC 3.1.3.7 asks.
[[nodiscard]] bool audienceMatches(const QJsonObject& claims, const QString& client_id) {
    QStringList audience;
    const QJsonValue aud = claims.value(QStringLiteral("aud"));
    if (aud.isString()) {
        audience.append(aud.toString());
    } else {
        for (const auto& value : aud.toArray()) {
            audience.append(value.toString());
        }
    }
    const QJsonValue azp = claims.value(QStringLiteral("azp"));
    if (!audience.contains(client_id)) {
        return false;
    }
    if (audience.size() > 1 && azp.toString() != client_id) {
        return false;
    }
    return azp.isUndefined() || azp.toString() == client_id;
}

[[nodiscard]] bool claimsMatch(const QJsonObject& claims, const IdTokenExpectation& expected) {
    if (claims.value(QStringLiteral("iss")).toString() != expected.issuer ||
        !audienceMatches(claims, expected.client_id)) {
        return false;
    }
    const QJsonValue exp = claims.value(QStringLiteral("exp"));
    if (!exp.isDouble() || static_cast<qint64>(exp.toDouble()) <= expected.now_secs) {
        return false;
    }
    const QJsonValue nonce = claims.value(QStringLiteral("nonce"));
    if (nonce.isUndefined()) {
        return expected.allow_missing_nonce;
    }
    return !expected.nonce.isEmpty() && nonce.toString() == expected.nonce;
}

/// BCRYPT_RSAKEY_BLOB followed by the exponent and the modulus, big-endian (CNG's public blob).
[[nodiscard]] QByteArray publicKeyBlob(const QByteArray& modulus, const QByteArray& exponent) {
    BCRYPT_RSAKEY_BLOB header{};
    header.Magic = BCRYPT_RSAPUBLIC_MAGIC;
    header.BitLength = static_cast<ULONG>(modulus.size() * kBitsPerByte);
    header.cbPublicExp = static_cast<ULONG>(exponent.size());
    header.cbModulus = static_cast<ULONG>(modulus.size());
    QByteArray blob(reinterpret_cast<const char*>(&header), sizeof(header));
    blob += exponent;
    blob += modulus;
    return blob;
}

/// A compact JWS split and decoded: RS256 named, a kid, the claims and the signature.
struct ParsedToken {
    QString kid;
    QJsonObject claims;
    QByteArray signed_part;
    QByteArray signature;
};

[[nodiscard]] std::optional<ParsedToken> parseToken(const QByteArray& token) {
    const QList<QByteArray> parts = token.split('.');
    if (parts.size() != kJwtParts) {
        return std::nullopt;
    }
    const auto header = jsonPart(parts.at(0));
    const auto claims = jsonPart(parts.at(1));
    const auto signature = base64Url(parts.at(2));
    if (!header || !claims || !signature ||
        header->value(QStringLiteral("alg")).toString() != QLatin1StringView("RS256")) {
        return std::nullopt;
    }
    ParsedToken parsed{
        .kid = header->value(QStringLiteral("kid")).toString(),
        .claims = *claims,
        .signed_part = parts.at(0) + '.' + parts.at(1),
        .signature = *signature,
    };
    if (parsed.kid.isEmpty()) {
        return std::nullopt;
    }
    return parsed;
}

}  // namespace

bool rsaSha256Verifies(const QByteArray& modulus,
                       const QByteArray& exponent,
                       const QByteArray& message,
                       const QByteArray& signature) {
    if (modulus.isEmpty() || exponent.isEmpty() || signature.isEmpty()) {
        return false;
    }
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!BCRYPT_SUCCESS(
            BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_RSA_ALGORITHM, nullptr, 0))) {
        return false;
    }
    QByteArray blob = publicKeyBlob(modulus, exponent);
    BCRYPT_KEY_HANDLE key = nullptr;
    bool verified = false;
    if (BCRYPT_SUCCESS(BCryptImportKeyPair(algorithm,
                                           nullptr,
                                           BCRYPT_RSAPUBLIC_BLOB,
                                           &key,
                                           reinterpret_cast<PUCHAR>(blob.data()),
                                           static_cast<ULONG>(blob.size()),
                                           0))) {
        QByteArray digest = QCryptographicHash::hash(message, QCryptographicHash::Sha256);
        QByteArray sig = signature;
        BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
        verified = digest.size() == kSha256Bytes &&
                   BCRYPT_SUCCESS(BCryptVerifySignature(key,
                                                        &padding,
                                                        reinterpret_cast<PUCHAR>(digest.data()),
                                                        static_cast<ULONG>(digest.size()),
                                                        reinterpret_cast<PUCHAR>(sig.data()),
                                                        static_cast<ULONG>(sig.size()),
                                                        BCRYPT_PAD_PKCS1));
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return verified;
}

QString idTokenAccountHash(const QString& issuer, const QString& subject) {
    QByteArray material = issuer.toUtf8();
    material.append('\0');
    material += subject.toUtf8();
    return QString::fromLatin1(
        QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex());
}

std::expected<QString, QString> verifyIdToken(const QByteArray& token,
                                              const QByteArray& jwks_json,
                                              const IdTokenExpectation& expected) {
    if (token.size() > kIdTokenMaxBytes || jwks_json.size() > kIdTokenMaxBytes) {
        return refused();
    }
    const auto parsed = parseToken(token);
    if (!parsed) {
        return refused();
    }
    const auto key = signingKey(jwks_json, parsed->kid);
    if (!key || !claimsMatch(parsed->claims, expected)) {
        return refused();
    }
    if (!rsaSha256Verifies(key->first, key->second, parsed->signed_part, parsed->signature)) {
        return refused();
    }
    const QString subject = parsed->claims.value(QStringLiteral("sub")).toString();
    return subject.isEmpty() ? QString() : idTokenAccountHash(expected.issuer, subject);
}

}  // namespace sak::ai
