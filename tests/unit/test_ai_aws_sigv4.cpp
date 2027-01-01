// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_aws_sigv4.cpp
/// @brief AWS Signature Version 4 (ai_aws_sigv4.h) against AWS's published SigV4 test suite.
///
/// The vectors are AWS's own: the aws-signing-test-suite of awslabs/aws-c-auth
/// (tests/aws-signing-test-suite/v4, read at commit f556deac, 2026-11-19), the suite every AWS
/// SDK's signer is checked against: get-vanilla, post-vanilla, get-vanilla-query-order-key-case,
/// get-header-value-trim, post-x-www-form-urlencoded (a signed body hash) and
/// post-sts-header-before (a signed session token). Each case compares the canonical request, the
/// string to sign and the signature byte for byte. Their example credentials (AWS's documented
/// AKIDEXAMPLE key pair and example session token, not real keys) are assembled from parts so
/// that no scanner mistakes them for a leaked key. Then the Bedrock shapes: a model id's ':' is
/// encoded once in the path sent and twice in the canonical URI (the rule for every service but
/// S3), a non-default port is part of the signed host, a header given twice is comma-joined, and
/// incomplete input is refused.

#include "sak/ai/ai_aws_sigv4.h"
#include "sak/ai/ai_model_wire_bedrock.h"

#include <QTimeZone>
#include <QtTest/QtTest>

using sak::ai::AwsCredentials;
using sak::ai::AwsSigV4Request;
using sak::ai::AwsSigV4Scope;

namespace {

AwsCredentials exampleCredentials(bool with_token = false) {
    AwsCredentials credentials;
    credentials.access_key_id = QStringLiteral("AKID") + QStringLiteral("EXAMPLE");
    credentials.secret_access_key = QStringLiteral("wJalrXUtnFEMI/K7MDENG") +
                                    QStringLiteral("+bPxRfiCY") + QStringLiteral("EXAMPLEKEY");
    if (with_token) {
        credentials.session_token =
            QStringLiteral(
                "AQoDYXdzEPT//////////wEXAMPLEtc764bNrC9SAPBSM22wDOk4x4HIZ8j4FZTwdQWLWs") +
            QStringLiteral("KWHGBuFqwAeMicRXmxfpSPfIeoIYRqTflfKD8YUuwthAx7mSEI/qkPpKPi/kMcGdQrmG") +
            QStringLiteral("deehM4IC1NtBmUpp2wUE8phUZampKsburEDy0KPkyQDYwT7WZ0wq5VSXDvp75YU9HFvl") +
            QStringLiteral("Rd8Tx6q6fE8YQcHNVXAkiY9q6d+xo0rKwT38xVqr7ZD0u0iPPkUL64lIZbqBAz+scq") +
            QStringLiteral("Kmlzm8FDrypNC9Yjc8fPOLn9FX9KSYvKTr4rvx3iSIlTJabIQwj2ICCR/oLxBA==");
    }
    return credentials;
}

/// The suite's context: us-east-1, service "service", 2015-08-30T12:36:00Z.
AwsSigV4Scope exampleScope() {
    return {.region = QStringLiteral("us-east-1"),
            .service = QStringLiteral("service"),
            .time = QDateTime(QDate(2015, 8, 30), QTime(12, 36, 0), QTimeZone::UTC)};
}

QByteArray stringToSign(const char* canonical_hash) {
    return QByteArrayLiteral(
               "AWS4-HMAC-SHA256\n20150830T123600Z\n"
               "20150830/us-east-1/service/aws4_request\n") +
           canonical_hash;
}

QByteArray authorization(const char* signed_headers, const char* signature) {
    return QByteArrayLiteral(
               "AWS4-HMAC-SHA256 Credential=AKIDEXAMPLE/20150830/us-east-1/service/"
               "aws4_request, SignedHeaders=") +
           signed_headers + ", Signature=" + signature;
}

}  // namespace

class AiAwsSigV4Tests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void getVanilla();
    void postVanilla();
    void getVanillaQueryOrderKeyCase();
    void getHeaderValueTrim();
    void postFormUrlEncodedSignsTheBodyHash();
    void postStsHeaderBeforeSignsTheSessionToken();
    void aBedrockModelIdIsEncodedTwiceInTheCanonicalUri();
    void aNonDefaultPortIsPartOfTheSignedHost();
    void aHeaderGivenTwiceIsCommaJoined();
    void incompleteInputIsRefused();
};

void AiAwsSigV4Tests::getVanilla() {
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "GET",
                        .url = QUrl(QStringLiteral("https://example.amazonaws.com/")),
                        .headers = {},
                        .body = {},
                        .sign_content_sha256 = false},
        exampleCredentials(),
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QCOMPARE(signature->canonical_request,
             QByteArrayLiteral(
                 "GET\n/\n\nhost:example.amazonaws.com\nx-amz-date:20150830T123600Z\n\n"
                 "host;x-amz-date\n"
                 "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    QCOMPARE(signature->string_to_sign,
             stringToSign("bb579772317eb040ac9ed261061d46c1f17a8133879d6129b6e1c25292927e63"));
    QCOMPARE(signature->authorization,
             authorization("host;x-amz-date",
                           "5fa00fa31553b73ebf1942676e86291e8372ff2a2260956d9b8aae1d763fbf31"));
    QCOMPARE(signature->headers.size(), 1);
    QCOMPARE(signature->headers.at(0).second, QByteArrayLiteral("20150830T123600Z"));
}

void AiAwsSigV4Tests::postVanilla() {
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "POST",
                        .url = QUrl(QStringLiteral("https://example.amazonaws.com/")),
                        .headers = {},
                        .body = {},
                        .sign_content_sha256 = false},
        exampleCredentials(),
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QCOMPARE(signature->string_to_sign,
             stringToSign("553f88c9e4d10fc9e109e2aeb65f030801b70c2f6468faca261d401ae622fc87"));
    QCOMPARE(signature->authorization,
             authorization("host;x-amz-date",
                           "5da7c1a2acd57cee7505fc6676e4e544621c30862966e37dddb68e92efbe5d6b"));
}

void AiAwsSigV4Tests::getVanillaQueryOrderKeyCase() {
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "GET",
                        .url = QUrl(QStringLiteral(
                            "https://example.amazonaws.com/?Param2=value2&Param1=value1")),
                        .headers = {},
                        .body = {},
                        .sign_content_sha256 = false},
        exampleCredentials(),
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QCOMPARE(signature->canonical_request,
             QByteArrayLiteral("GET\n/\nParam1=value1&Param2=value2\nhost:example.amazonaws.com\n"
                               "x-amz-date:20150830T123600Z\n\nhost;x-amz-date\n"
                               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    QCOMPARE(signature->string_to_sign,
             stringToSign("816cd5b414d056048ba4f7c5386d6e0533120fb1fcfa93762cf0fc39e2cf19e0"));
    QCOMPARE(signature->authorization,
             authorization("host;x-amz-date",
                           "b97d918cfa904a5beff61c982a1b6f458b799221646efd99d3219ec94cdf2500"));
}

void AiAwsSigV4Tests::getHeaderValueTrim() {
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "GET",
                        .url = QUrl(QStringLiteral("https://example.amazonaws.com/")),
                        .headers = {{"My-Header1", " value1"}, {"My-Header2", "\"a   b   c\""}},
                        .body = {},
                        .sign_content_sha256 = false},
        exampleCredentials(),
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QCOMPARE(signature->canonical_request,
             QByteArrayLiteral("GET\n/\n\nhost:example.amazonaws.com\nmy-header1:value1\n"
                               "my-header2:\"a b c\"\nx-amz-date:20150830T123600Z\n\n"
                               "host;my-header1;my-header2;x-amz-date\n"
                               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    QCOMPARE(signature->string_to_sign,
             stringToSign("a726db9b0df21c14f559d0a978e563112acb1b9e05476f0a6a1c7d68f28605c7"));
    QCOMPARE(signature->authorization,
             authorization("host;my-header1;my-header2;x-amz-date",
                           "acc3ed3afb60bb290fc8d2dd0098b9911fcaa05412b367055dee359757a9c736"));
}

void AiAwsSigV4Tests::postFormUrlEncodedSignsTheBodyHash() {
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "POST",
                        .url = QUrl(QStringLiteral("https://example.amazonaws.com/")),
                        .headers = {{"Content-Type", "application/x-www-form-urlencoded"},
                                    {"Content-Length", "13"}},
                        .body = "Param1=value1",
                        .sign_content_sha256 = true},
        exampleCredentials(),
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QCOMPARE(signature->canonical_request,
             QByteArrayLiteral(
                 "POST\n/\n\ncontent-length:13\ncontent-type:application/x-www-form-urlencoded\n"
                 "host:example.amazonaws.com\n"
                 "x-amz-content-sha256:"
                 "9095672bbd1f56dfc5b65f3e153adc8731a4a654192329106275f4c7b24d0b6e\n"
                 "x-amz-date:20150830T123600Z\n\n"
                 "content-length;content-type;host;x-amz-content-sha256;x-amz-date\n"
                 "9095672bbd1f56dfc5b65f3e153adc8731a4a654192329106275f4c7b24d0b6e"));
    QCOMPARE(signature->string_to_sign,
             stringToSign("b1edd1d03544c25390e32085d55b57acc9a3961bb59415ff86c45c3d89d16cfb"));
    QCOMPARE(signature->authorization,
             authorization("content-length;content-type;host;x-amz-content-sha256;x-amz-date",
                           "d3875051da38690788ef43de4db0d8f280229d82040bfac253562e56c3f20e0b"));
}

void AiAwsSigV4Tests::postStsHeaderBeforeSignsTheSessionToken() {
    const AwsCredentials credentials = exampleCredentials(true);
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "POST",
                        .url = QUrl(QStringLiteral("https://example.amazonaws.com/")),
                        .headers = {},
                        .body = {},
                        .sign_content_sha256 = false},
        credentials,
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QCOMPARE(
        signature->canonical_request,
        QByteArrayLiteral("POST\n/\n\nhost:example.amazonaws.com\nx-amz-date:20150830T123600Z\n"
                          "x-amz-security-token:") +
            credentials.session_token.toUtf8() +
            QByteArrayLiteral("\n\nhost;x-amz-date;x-amz-security-token\n"
                              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    QCOMPARE(signature->authorization,
             authorization("host;x-amz-date;x-amz-security-token",
                           "85d96828115b5dc0cfc3bd16ad9e210dd772bbebba041836c64533a82be05ead"));
    // The token travels in the header the signature covers.
    QCOMPARE(signature->headers.size(), 2);
    QCOMPARE(signature->headers.at(1).first, QByteArrayLiteral("X-Amz-Security-Token"));
    QCOMPARE(signature->headers.at(1).second, credentials.session_token.toUtf8());
}

void AiAwsSigV4Tests::aBedrockModelIdIsEncodedTwiceInTheCanonicalUri() {
    const QUrl url(QStringLiteral("https://bedrock-runtime.us-east-1.amazonaws.com") +
                   sak::ai::BedrockConverseWire::conversePath(
                       QStringLiteral("anthropic.claude-3-haiku-20240307-v1:0"), true));
    // Sent once encoded (the model id is one path segment) ...
    QCOMPARE(url.path(QUrl::FullyEncoded),
             QStringLiteral("/model/anthropic.claude-3-haiku-20240307-v1%3A0/converse-stream"));
    // ... and signed encoded again, as AWS's service computes it from the path it received.
    QCOMPARE(sak::ai::awsSigV4CanonicalUri(url),
             QByteArrayLiteral(
                 "/model/anthropic.claude-3-haiku-20240307-v1%253A0/converse-stream"));
}

void AiAwsSigV4Tests::aNonDefaultPortIsPartOfTheSignedHost() {
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "GET",
                        .url = QUrl(QStringLiteral("http://127.0.0.1:8443/x")),
                        .headers = {},
                        .body = {},
                        .sign_content_sha256 = false},
        exampleCredentials(),
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QVERIFY(signature->canonical_request.contains("\nhost:127.0.0.1:8443\n"));
    const auto https = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "GET",
                        .url = QUrl(QStringLiteral("https://example.amazonaws.com:443/")),
                        .headers = {},
                        .body = {},
                        .sign_content_sha256 = false},
        exampleCredentials(),
        exampleScope());
    QVERIFY(https.has_value());
    QVERIFY(https->canonical_request.contains("\nhost:example.amazonaws.com\n"));
}

void AiAwsSigV4Tests::aHeaderGivenTwiceIsCommaJoined() {
    const auto signature = sak::ai::signAwsSigV4(
        AwsSigV4Request{.method = "GET",
                        .url = QUrl(QStringLiteral("https://example.amazonaws.com/")),
                        .headers = {{"My-Header", "a"}, {"my-header", "b"}},
                        .body = {},
                        .sign_content_sha256 = false},
        exampleCredentials(),
        exampleScope());
    QVERIFY2(signature.has_value(), signature.has_value() ? "" : qPrintable(signature.error()));
    QVERIFY(signature->canonical_request.contains("\nmy-header:a,b\n"));
    QVERIFY(signature->authorization.contains("SignedHeaders=host;my-header;x-amz-date,"));
}

void AiAwsSigV4Tests::incompleteInputIsRefused() {
    const AwsSigV4Request plain{.method = "GET",
                                .url = QUrl(QStringLiteral("https://example.amazonaws.com/")),
                                .headers = {},
                                .body = {},
                                .sign_content_sha256 = false};
    AwsCredentials no_secret = exampleCredentials();
    no_secret.secret_access_key.clear();
    QVERIFY(!sak::ai::signAwsSigV4(plain, no_secret, exampleScope()).has_value());
    AwsSigV4Scope no_region = exampleScope();
    no_region.region.clear();
    QVERIFY(!sak::ai::signAwsSigV4(plain, exampleCredentials(), no_region).has_value());
    for (const QByteArray& reserved : {QByteArrayLiteral("Authorization"),
                                       QByteArrayLiteral("X-Amz-Date"),
                                       QByteArrayLiteral("x-amz-security-token"),
                                       QByteArrayLiteral("Host"),
                                       QByteArrayLiteral("bad name")}) {
        AwsSigV4Request request = plain;
        request.headers = {{reserved, "1"}};
        QVERIFY2(!sak::ai::signAwsSigV4(request, exampleCredentials(), exampleScope()).has_value(),
                 reserved.constData());
    }
}

QTEST_GUILESS_MAIN(AiAwsSigV4Tests)
#include "test_ai_aws_sigv4.moc"
