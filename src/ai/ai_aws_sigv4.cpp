// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_aws_sigv4.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRegularExpression>

#include <algorithm>
#include <array>

namespace sak::ai {

namespace {

constexpr int kHttpsDefaultPort = 443;
constexpr int kHttpDefaultPort = 80;
constexpr auto kTerminator = "aws4_request";

/// The headers SigV4 itself adds or that carry the signature: a caller may not name them.
constexpr std::array kReservedHeaders{
    QLatin1StringView("host"),
    QLatin1StringView("x-amz-date"),
    QLatin1StringView("x-amz-security-token"),
    QLatin1StringView("x-amz-content-sha256"),
    QLatin1StringView("authorization"),
};

QByteArray sha256Hex(const QByteArray& data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

QByteArray hmac(const QByteArray& key, const QByteArray& message) {
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha256);
}

/// The host as the request carries it: lower case, with the port when it is not the scheme's own.
QByteArray hostHeader(const QUrl& url) {
    QByteArray host = url.host(QUrl::FullyEncoded).toLower().toUtf8();
    const int port = url.port();
    const int default_port = url.scheme() == QLatin1StringView("http") ? kHttpDefaultPort
                                                                       : kHttpsDefaultPort;
    if (port != -1 && port != default_port) {
        host += ':' + QByteArray::number(port);
    }
    return host;
}

/// SigV4's value form: trimmed, inner runs of spaces collapsed to one.
QByteArray canonicalValue(const QByteArray& value) {
    return value.simplified();
}

QString headerRefusal(const QByteArray& name) {
    static const QRegularExpression kToken(QStringLiteral("^[!#$%&'*+.^_`|~0-9A-Za-z-]+$"));
    const QString lower = QString::fromLatin1(name).toLower();
    if (!kToken.match(lower).hasMatch()) {
        return QStringLiteral("A header to sign has a name that is not a plain token");
    }
    if (std::ranges::any_of(kReservedHeaders,
                            [&lower](QLatin1StringView reserved) { return lower == reserved; })) {
        return QStringLiteral("The header %1 is added by the signature itself").arg(lower);
    }
    return {};
}

QString credentialRefusal(const AwsCredentials& credentials, const AwsSigV4Scope& scope) {
    if (credentials.access_key_id.trimmed().isEmpty() ||
        credentials.secret_access_key.trimmed().isEmpty()) {
        return QStringLiteral("The AWS credentials are not complete");
    }
    if (scope.region.trimmed().isEmpty() || scope.service.trimmed().isEmpty() ||
        !scope.time.isValid()) {
        return QStringLiteral("The AWS signature has no region, service or time");
    }
    return {};
}

QString scopeRefusal(const AwsSigV4Request& request,
                     const AwsCredentials& credentials,
                     const AwsSigV4Scope& scope) {
    if (const QString refusal = credentialRefusal(credentials, scope); !refusal.isEmpty()) {
        return refusal;
    }
    if (!request.url.isValid() || request.url.host().isEmpty() || request.method.isEmpty()) {
        return QStringLiteral("The request to sign has no method or address");
    }
    for (const auto& header : request.headers) {
        if (const QString refusal = headerRefusal(header.first); !refusal.isEmpty()) {
            return refusal;
        }
    }
    return {};
}

}  // namespace

QByteArray awsSigV4SigningKey(const QString& secret_access_key,
                              const QString& date,
                              const QString& region,
                              const QString& service) {
    const QByteArray date_key = hmac("AWS4" + secret_access_key.toUtf8(), date.toUtf8());
    const QByteArray region_key = hmac(date_key, region.toUtf8());
    const QByteArray service_key = hmac(region_key, service.toUtf8());
    return hmac(service_key, kTerminator);
}

QByteArray awsSigV4CanonicalUri(const QUrl& url) {
    const QString path = url.path(QUrl::FullyEncoded);
    if (path.isEmpty()) {
        return QByteArrayLiteral("/");
    }
    // The path as sent is already encoded; every service but S3 encodes each segment again, so a
    // '%' becomes %25 (AWS's "Create a signed AWS API request", the canonical URI).
    QByteArrayList segments;
    for (const QString& segment : path.split(QLatin1Char('/'))) {
        segments.append(QUrl::toPercentEncoding(segment));
    }
    return segments.join('/');
}

QByteArray awsSigV4CanonicalQuery(const QUrl& url) {
    const QString query = url.query(QUrl::FullyEncoded);
    if (query.isEmpty()) {
        return {};
    }
    QList<std::pair<QByteArray, QByteArray>> pairs;
    for (const QString& part : query.split(QLatin1Char('&'), Qt::SkipEmptyParts)) {
        const qsizetype equals = part.indexOf(QLatin1Char('='));
        const QString name = equals < 0 ? part : part.left(equals);
        const QString value = equals < 0 ? QString() : part.mid(equals + 1);
        pairs.append({QUrl::toPercentEncoding(QUrl::fromPercentEncoding(name.toUtf8())),
                      QUrl::toPercentEncoding(QUrl::fromPercentEncoding(value.toUtf8()))});
    }
    std::ranges::sort(pairs);
    QByteArrayList joined;
    for (const auto& [name, value] : pairs) {
        joined.append(name + '=' + value);
    }
    return joined.join('&');
}

std::expected<AwsSigV4Signature, QString> signAwsSigV4(const AwsSigV4Request& request,
                                                       const AwsCredentials& credentials,
                                                       const AwsSigV4Scope& scope) {
    if (const QString refusal = scopeRefusal(request, credentials, scope); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    const QDateTime utc = scope.time.toUTC();
    const QByteArray amz_date = utc.toString(QStringLiteral("yyyyMMdd'T'HHmmss'Z'")).toLatin1();
    const QString date = utc.toString(QStringLiteral("yyyyMMdd"));
    const QByteArray payload_hash = sha256Hex(request.body);

    AwsSigV4Signature signature;
    signature.headers.append({QByteArrayLiteral("X-Amz-Date"), amz_date});
    if (!credentials.session_token.isEmpty()) {
        signature.headers.append(
            {QByteArrayLiteral("X-Amz-Security-Token"), credentials.session_token.toUtf8()});
    }
    if (request.sign_content_sha256) {
        signature.headers.append({QByteArrayLiteral("X-Amz-Content-Sha256"), payload_hash});
    }

    // name -> values, sorted by name; a name given twice keeps both values, comma-joined.
    QList<std::pair<QByteArray, QByteArray>> signed_headers{{"host", hostHeader(request.url)}};
    for (const auto& [name, value] : request.headers) {
        signed_headers.append({name.toLower(), canonicalValue(value)});
    }
    for (const auto& [name, value] : signature.headers) {
        signed_headers.append({name.toLower(), canonicalValue(value)});
    }
    std::ranges::stable_sort(signed_headers, [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    QByteArray canonical_headers;
    QByteArrayList names;
    for (const auto& [name, value] : signed_headers) {
        if (!names.isEmpty() && names.last() == name) {
            canonical_headers.chop(1);  // the newline: the next value joins this header's line
            canonical_headers += ',' + value + '\n';
            continue;
        }
        names.append(name);
        canonical_headers += name + ':' + value + '\n';
    }
    const QByteArray signed_names = names.join(';');

    signature.canonical_request = request.method.toUpper() + '\n' +
                                  awsSigV4CanonicalUri(request.url) + '\n' +
                                  awsSigV4CanonicalQuery(request.url) + '\n' + canonical_headers +
                                  '\n' + signed_names + '\n' + payload_hash;
    const QByteArray credential_scope = date.toUtf8() + '/' + scope.region.toUtf8() + '/' +
                                        scope.service.toUtf8() + '/' + kTerminator;
    signature.string_to_sign = QByteArray(kAwsSigV4Algorithm) + '\n' + amz_date + '\n' +
                               credential_scope + '\n' + sha256Hex(signature.canonical_request);
    const QByteArray key =
        awsSigV4SigningKey(credentials.secret_access_key, date, scope.region, scope.service);
    const QByteArray value = hmac(key, signature.string_to_sign).toHex();
    signature.authorization =
        QByteArray(kAwsSigV4Algorithm) + " Credential=" + credentials.access_key_id.toUtf8() + '/' +
        credential_scope + ", SignedHeaders=" + signed_names + ", Signature=" + value;
    return signature;
}

}  // namespace sak::ai
