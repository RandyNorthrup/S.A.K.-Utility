// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_id_token.cpp
/// @brief Sign in with ChatGPT's ID token check (plan 4.4): a token signed by a fresh test key
///        verifies against its JWKS and yields only the account hash; a changed claim or a
///        signature from another key, an unknown or doubled kid, alg none, another issuer or
///        audience, an expired token and a wrong or missing nonce are each refused with the one
///        plain sentence.

#include "sak/ai/ai_id_token.h"

#include "../support/fake_jwks.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

using sak::ai::IdTokenExpectation;
using sak::test::FakeRsaSigner;

namespace {

const QString kIssuer = QStringLiteral("https://auth.example.test");
const QString kClient = QStringLiteral("oaiapp_test_client");
const QString kNonce = QStringLiteral("nonce-0123456789abcdef");
constexpr qint64 kNow = 1'800'000'000;

QJsonObject header(const QString& kid = QStringLiteral("k1"),
                   const QString& alg = QStringLiteral("RS256")) {
    return {{QStringLiteral("alg"), alg},
            {QStringLiteral("kid"), kid},
            {QStringLiteral("typ"), QStringLiteral("JWT")}};
}

QJsonObject claims() {
    return {{QStringLiteral("iss"), kIssuer},
            {QStringLiteral("sub"), QStringLiteral("user-123")},
            {QStringLiteral("aud"), kClient},
            {QStringLiteral("exp"), static_cast<double>(kNow + 3600)},
            {QStringLiteral("iat"), static_cast<double>(kNow)},
            {QStringLiteral("nonce"), kNonce},
            {QStringLiteral("email"), QStringLiteral("person@example.test")}};
}

IdTokenExpectation expectation() {
    return {.issuer = kIssuer, .client_id = kClient, .nonce = kNonce, .now_secs = kNow};
}

QString refusal() {
    return QString::fromLatin1(sak::ai::kIdTokenRefused);
}

}  // namespace

class AiIdTokenTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void aSignedTokenVerifiesToItsAccountHashOnly();
    void aChangedClaimOrAnotherKeysSignatureIsRefused();
    void theKeyMustBeTheOneRsaSigningKeyItsKidNames();
    void issuerAudienceAndExpiryAreChecked();
    void theNonceMustMatchUnlessARefreshLeavesItOut();

private:
    FakeRsaSigner m_signer;
    FakeRsaSigner m_other;
};

void AiIdTokenTests::initTestCase() {
    QVERIFY(m_signer.valid());
    QVERIFY(m_other.valid());
    QVERIFY(sak::ai::rsaSha256Verifies(
        m_signer.modulus(), m_signer.exponent(), "message", m_signer.sign("message")));
    QVERIFY(!sak::ai::rsaSha256Verifies(
        m_signer.modulus(), m_signer.exponent(), "messagf", m_signer.sign("message")));
}

void AiIdTokenTests::aSignedTokenVerifiesToItsAccountHashOnly() {
    const auto hash = sak::ai::verifyIdToken(m_signer.token(header(), claims()),
                                             m_signer.jwks(QStringLiteral("k1")),
                                             expectation());
    QVERIFY2(hash.has_value(), hash.has_value() ? "" : qPrintable(hash.error()));
    QCOMPARE(*hash, sak::ai::idTokenAccountHash(kIssuer, QStringLiteral("user-123")));
    QCOMPARE(hash->size(), 64);
    QVERIFY(!hash->contains(QStringLiteral("user-123")));
    // SHA-256("https://auth.example.test" NUL "user-123"), worked out independently.
    QByteArray material = kIssuer.toUtf8();
    material.append('\0');
    material.append("user-123");
    QCOMPARE(*hash,
             QString::fromLatin1(
                 QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex()));
}

void AiIdTokenTests::aChangedClaimOrAnotherKeysSignatureIsRefused() {
    const QByteArray jwks = m_signer.jwks(QStringLiteral("k1"));
    // The claims part swapped for one naming another subject, the signature kept.
    QJsonObject changed = claims();
    changed.insert(QStringLiteral("sub"), QStringLiteral("someone-else"));
    QList<QByteArray> parts = m_signer.token(header(), claims()).split('.');
    parts[1] = FakeRsaSigner::base64Url(QJsonDocument(changed).toJson(QJsonDocument::Compact));
    QCOMPARE(sak::ai::verifyIdToken(parts.join('.'), jwks, expectation()).error(), refusal());
    // Signed by another key under the same kid.
    QCOMPARE(sak::ai::verifyIdToken(m_other.token(header(), claims()), jwks, expectation()).error(),
             refusal());
    // Two parts, four parts, a part outside base64url.
    QVERIFY(!sak::ai::verifyIdToken("a.b", jwks, expectation()).has_value());
    QVERIFY(!sak::ai::verifyIdToken(m_signer.token(header(), claims()) + ".x", jwks, expectation())
                 .has_value());
    QVERIFY(!sak::ai::verifyIdToken("a+b.c/d.e=f", jwks, expectation()).has_value());
}

void AiIdTokenTests::theKeyMustBeTheOneRsaSigningKeyItsKidNames() {
    const QByteArray token = m_signer.token(header(), claims());
    QVERIFY(!sak::ai::verifyIdToken(token, m_signer.jwks(QStringLiteral("k2")), expectation())
                 .has_value());
    // alg none (and an unsigned token) is never accepted.
    const QByteArray unsigned_token =
        FakeRsaSigner::base64Url(QJsonDocument(header(QStringLiteral("k1"), QStringLiteral("none")))
                                     .toJson(QJsonDocument::Compact)) +
        '.' + FakeRsaSigner::base64Url(QJsonDocument(claims()).toJson(QJsonDocument::Compact)) +
        ".AA";
    QVERIFY(
        !sak::ai::verifyIdToken(unsigned_token, m_signer.jwks(QStringLiteral("k1")), expectation())
             .has_value());
    // Two keys under one kid: which one signed is not settled.
    QJsonObject doubled = QJsonDocument::fromJson(m_signer.jwks(QStringLiteral("k1"))).object();
    QJsonArray keys = doubled.value(QStringLiteral("keys")).toArray();
    keys.append(QJsonDocument::fromJson(m_other.jwks(QStringLiteral("k1")))
                    .object()
                    .value(QStringLiteral("keys"))
                    .toArray()
                    .at(0));
    doubled.insert(QStringLiteral("keys"), keys);
    QVERIFY(
        !sak::ai::verifyIdToken(token, QJsonDocument(doubled).toJson(), expectation()).has_value());
    // A key marked for encryption, or for another algorithm.
    for (const auto& [field, value] : {std::pair{QStringLiteral("use"), QStringLiteral("enc")},
                                       std::pair{QStringLiteral("alg"), QStringLiteral("RS512")}}) {
        QJsonObject jwks = QJsonDocument::fromJson(m_signer.jwks(QStringLiteral("k1"))).object();
        QJsonObject key = jwks.value(QStringLiteral("keys")).toArray().at(0).toObject();
        key.insert(field, value);
        jwks.insert(QStringLiteral("keys"), QJsonArray{key});
        QVERIFY(!sak::ai::verifyIdToken(token, QJsonDocument(jwks).toJson(), expectation())
                     .has_value());
    }
}

void AiIdTokenTests::issuerAudienceAndExpiryAreChecked() {
    const QByteArray jwks = m_signer.jwks(QStringLiteral("k1"));
    const auto refusedWith = [&](const char* field, const QJsonValue& value) {
        QJsonObject changed = claims();
        changed.insert(QString::fromLatin1(field), value);
        return !sak::ai::verifyIdToken(m_signer.token(header(), changed), jwks, expectation())
                    .has_value();
    };
    QVERIFY(refusedWith("iss", QStringLiteral("https://auth.attacker.test")));
    QVERIFY(refusedWith("aud", QStringLiteral("oaiapp_another_client")));
    QVERIFY(refusedWith("aud", QJsonArray{kClient, QStringLiteral("other")}));  // no azp
    QVERIFY(refusedWith("azp", QStringLiteral("oaiapp_another_client")));
    QVERIFY(refusedWith("exp", static_cast<double>(kNow)));
    QVERIFY(refusedWith("exp", QStringLiteral("never")));
    // Several audiences with azp naming S.A.K.'s client are accepted.
    QJsonObject several = claims();
    several.insert(QStringLiteral("aud"), QJsonArray{kClient, QStringLiteral("other")});
    several.insert(QStringLiteral("azp"), kClient);
    QVERIFY(
        sak::ai::verifyIdToken(m_signer.token(header(), several), jwks, expectation()).has_value());
}

void AiIdTokenTests::theNonceMustMatchUnlessARefreshLeavesItOut() {
    const QByteArray jwks = m_signer.jwks(QStringLiteral("k1"));
    QJsonObject wrong = claims();
    wrong.insert(QStringLiteral("nonce"), QStringLiteral("another-nonce"));
    QVERIFY(
        !sak::ai::verifyIdToken(m_signer.token(header(), wrong), jwks, expectation()).has_value());
    QJsonObject missing = claims();
    missing.remove(QStringLiteral("nonce"));
    const QByteArray token = m_signer.token(header(), missing);
    QVERIFY(!sak::ai::verifyIdToken(token, jwks, expectation()).has_value());
    IdTokenExpectation refresh = expectation();
    refresh.allow_missing_nonce = true;
    QVERIFY(sak::ai::verifyIdToken(token, jwks, refresh).has_value());
    // A refresh's token that does carry one must still carry the right one.
    QVERIFY(!sak::ai::verifyIdToken(m_signer.token(header(), wrong), jwks, refresh).has_value());
}

QTEST_GUILESS_MAIN(AiIdTokenTests)
#include "test_ai_id_token.moc"
