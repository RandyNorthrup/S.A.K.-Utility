// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_aws_sigv4.h
/// @brief AWS Signature Version 4 for the Bedrock route's IAM Identity Center credentials.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 3 (the Bedrock row) and P5. A request is signed with the
/// short-lived role credentials IAM Identity Center hands out (ai_aws_sso_sign_in.h), held in
/// memory only. The algorithm is AWS's published one (docs.aws.amazon.com, "Create a signed AWS
/// API request"): the canonical request (method, the path with every segment URI-encoded again --
/// the rule for every service but S3 --, the query sorted by name then value, the signed headers
/// lower case with their values trimmed and inner runs of spaces collapsed, the SHA-256 of the
/// body), the string to sign over the credential scope date/region/service/aws4_request, and the
/// HMAC-SHA256 chain AWS4<secret> -> date -> region -> service -> aws4_request. It is proven
/// against AWS's own SigV4 test suite (test_ai_aws_sigv4). Pure: no clock, no network; the caller
/// passes the time.

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QUrl>

#include <expected>
#include <utility>

namespace sak::ai {

inline constexpr const char* kAwsSigV4Algorithm = "AWS4-HMAC-SHA256";

/// AWS credentials: an access key pair and, for temporary credentials, the session token.
struct AwsCredentials {
    QString access_key_id;
    QString secret_access_key;
    /// Empty for a long-term key pair; IAM Identity Center's role credentials always carry one.
    QString session_token;
};

/// Where and when a signature is valid: the region and service of the credential scope, and the
/// signing time (UTC).
struct AwsSigV4Scope {
    QString region;
    QString service;
    QDateTime time;
};

struct AwsSigV4Request {
    QByteArray method;
    /// The exact address the request goes to: the host and path are signed as it names them.
    QUrl url;
    /// Headers to sign besides host, x-amz-date and (with a session token) x-amz-security-token.
    /// They must be sent exactly as given.
    QList<std::pair<QByteArray, QByteArray>> headers;
    QByteArray body;
    /// Also send and sign x-amz-content-sha256 (some services ask for it; Bedrock does not).
    bool sign_content_sha256{false};
};

struct AwsSigV4Signature {
    /// The Authorization header's value.
    QByteArray authorization;
    /// The headers the request must carry for the signature to hold: x-amz-date, then
    /// x-amz-security-token (with a session token) and x-amz-content-sha256 (when asked).
    QList<std::pair<QByteArray, QByteArray>> headers;
    QByteArray canonical_request;
    QByteArray string_to_sign;
};

/// Signs @p request. Refuses an incomplete credential or scope, a URL with no host, and a header
/// to sign that SigV4 adds itself or that is not a plain name.
[[nodiscard]] std::expected<AwsSigV4Signature, QString> signAwsSigV4(
    const AwsSigV4Request& request, const AwsCredentials& credentials, const AwsSigV4Scope& scope);

/// The signing key for @p date (yyyyMMdd), @p region and @p service.
[[nodiscard]] QByteArray awsSigV4SigningKey(const QString& secret_access_key,
                                            const QString& date,
                                            const QString& region,
                                            const QString& service);

/// The canonical URI: every segment of the path as sent, URI-encoded again (unreserved characters
/// only), "/" for an empty path.
[[nodiscard]] QByteArray awsSigV4CanonicalUri(const QUrl& url);

/// The canonical query: each name and value URI-encoded (unreserved characters only), sorted by
/// name then value, joined with '&'.
[[nodiscard]] QByteArray awsSigV4CanonicalQuery(const QUrl& url);

}  // namespace sak::ai
