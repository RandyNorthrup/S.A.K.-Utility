// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_id_token.h
/// @brief An OpenID Connect ID token checked against its issuer's JWKS (Sign in with ChatGPT).
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.4: the ID token Sign in with ChatGPT returns is
/// verified before anything is stored. What is checked, every check failing closed with one
/// plain refusal (kIdTokenRefused, nothing about which check, nothing from the token):
///  - three base64url parts; the header names alg RS256 and a kid;
///  - exactly one JWKS key with that kid, kty RSA, use sig and alg RS256 where given;
///  - the RSA PKCS#1 v1.5 SHA-256 signature over "header.claims" (Windows CNG);
///  - iss is the issuer; aud is (or holds) the client id, azp is the client id where present or
///    where aud holds several; exp is in the future;
///  - nonce is the sign-in's (a refresh's ID token may leave it out, OIDC 12.2).
/// What comes back is only an account hash, SHA-256 over issuer, NUL, subject, in hex: the raw
/// subject never leaves this function (prior research's account hash, MIT, same owner).

#include <QByteArray>
#include <QString>

#include <expected>

namespace sak::ai {

inline constexpr const char* kIdTokenRefused = "The ChatGPT sign-in's ID token did not verify";
/// The largest ID token or JWKS document read.
inline constexpr qsizetype kIdTokenMaxBytes = qsizetype{64} * 1024;

struct IdTokenExpectation {
    QString issuer;
    QString client_id;
    /// The sign-in's nonce; ignored when the token carries none and allow_missing_nonce is set.
    QString nonce;
    bool allow_missing_nonce{false};
    /// Seconds since 1970 (the token's exp is compared with it).
    qint64 now_secs{0};
};

/// The account hash of a verified @p token (empty when it names no subject), or kIdTokenRefused.
[[nodiscard]] std::expected<QString, QString> verifyIdToken(const QByteArray& token,
                                                            const QByteArray& jwks_json,
                                                            const IdTokenExpectation& expected);

/// SHA-256 over issuer, NUL, subject, in lower-case hex.
[[nodiscard]] QString idTokenAccountHash(const QString& issuer, const QString& subject);

/// True when @p signature is a valid RSASSA-PKCS1-v1_5 SHA-256 signature of @p message under the
/// public key (@p modulus, @p exponent: big-endian bytes).
[[nodiscard]] bool rsaSha256Verifies(const QByteArray& modulus,
                                     const QByteArray& exponent,
                                     const QByteArray& message,
                                     const QByteArray& signature);

}  // namespace sak::ai
