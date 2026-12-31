// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_bundle_policy.cpp
/// @brief A compiled-in bundle and what its TRUSTED page may request: its own qrc: prefix only.

#include "sak/web_host_policy.h"

#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <array>

namespace sak::web_host {

namespace {

constexpr qsizetype kMaxBundleNameLength = 32;
constexpr auto kBundlePrefixRoot = "/web/";
/// "/web/<name>/" split at '/' is "", "web", "<name>", "": the name is section 2.
constexpr int kBundleNameSection = 2;

/// The file types a bundle's page may request. A type that is not here is refused rather than
/// guessed: a wrong guess at a script's type is how a browser ends up running a file as
/// something else.
constexpr auto kBundleFileTypes = std::to_array<const char*>({
    "html",
    "js",
    "mjs",
    "css",
    "json",
    "svg",
    "png",
    "jpg",
    "jpeg",
    "gif",
    "webp",
    "woff",
    "woff2",
    "ttf",
    "wasm",
});

const QRegularExpression& bundlePrefixPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^/web/[a-z][a-z0-9-]*/$"));
    return kPattern;
}

const QRegularExpression& pathSegmentPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[A-Za-z0-9_-][A-Za-z0-9._-]*$"));
    return kPattern;
}

bool hasAllowedType(const QString& path) {
    const QString extension = QFileInfo(path).suffix().toLower();
    return std::ranges::any_of(kBundleFileTypes, [&extension](const char* type) {
        return extension == QLatin1String(type);
    });
}

/// The path's segments are plain names. This is the prefix check's other half: with no "..",
/// ".", empty segment, leading dot, drive or separator (and the caller refuses a percent escape),
/// the path cannot leave the prefix it follows.
std::expected<void, QString> checkBundlePath(const QString& path) {
    const QString quoted = path.left(kReasonUrlChars);
    if (path.size() > kMaxBundlePathLength || !path.startsWith(QLatin1Char('/'))) {
        return std::unexpected(
            QStringLiteral("A S.A.K. page asked for the path '%1', which is not a file of its own.")
                .arg(quoted));
    }
    const QStringList segments = path.mid(1).split(QLatin1Char('/'));
    if (segments.size() > kMaxBundlePathSegments) {
        return std::unexpected(
            QStringLiteral("A S.A.K. page asked for '%1', deeper than any of its files.")
                .arg(quoted));
    }
    for (const QString& segment : segments) {
        // The pattern refuses "." and ".." with every other leading dot: there is no second
        // check behind it, so this one line keeps a path below its prefix.
        if (!pathSegmentPattern().match(segment).hasMatch()) {
            return std::unexpected(
                QStringLiteral(
                    "A S.A.K. page asked for '%1': a file name of its own has only letters, "
                    "digits, '.', '_' and '-', and does not start with a dot.")
                    .arg(quoted));
        }
    }
    if (!hasAllowedType(path)) {
        return std::unexpected(
            QStringLiteral("A S.A.K. page asked for '%1', a file type its pages do not load.")
                .arg(quoted));
    }
    return {};
}

/// The request is a plain GET of a qrc: path: no host, user, port, query, fragment or escape.
std::expected<void, QString> checkRequestShape(const QString& name,
                                               const QUrl& url,
                                               const QByteArray& method) {
    if (url.scheme() != QLatin1String(kQrcScheme)) {
        return std::unexpected(
            QStringLiteral("The %1 page asked for %2; a S.A.K. page loads only its own files, "
                           "never the network or the disk.")
                .arg(name, quotedUrl(url)));
    }
    if (method != "GET") {
        return std::unexpected(
            QStringLiteral("The %1 page sent a %2 request to %3; its pages only read their own "
                           "files.")
                .arg(name, QString::fromLatin1(method.left(kMaxBridgeTypeLength)), quotedUrl(url)));
    }
    if (!url.host().isEmpty() || !url.userInfo().isEmpty() || url.port() != -1 || url.hasQuery() ||
        url.hasFragment()) {
        return std::unexpected(
            QStringLiteral("The %1 page asked for %2, with a host, user, port, query or fragment "
                           "its files never carry.")
                .arg(name, quotedUrl(url)));
    }
    if (url.path(QUrl::FullyEncoded).contains(QLatin1Char('%'))) {
        return std::unexpected(
            QStringLiteral("The %1 page asked for %2; its file names carry no percent escapes.")
                .arg(name, quotedUrl(url)));
    }
    return {};
}

}  // namespace

QString bundleName(const WebHostBundle& bundle) {
    return bundle.qrc_prefix.section(QLatin1Char('/'), kBundleNameSection, kBundleNameSection);
}

std::expected<void, QString> checkBundle(const WebHostBundle& bundle) {
    const qsizetype root = QLatin1String(kBundlePrefixRoot).size();
    if (!bundlePrefixPattern().match(bundle.qrc_prefix).hasMatch() ||
        bundle.qrc_prefix.size() - root - 1 > kMaxBundleNameLength) {
        return std::unexpected(
            QStringLiteral("The page prefix '%1' is not one S.A.K. gives its pages (/web/<name>/).")
                .arg(bundle.qrc_prefix.left(kReasonUrlChars)));
    }
    if (bundle.entry.contains(QLatin1Char('/')) || !bundle.entry.endsWith(QLatin1String(".html")) ||
        !checkBundlePath(QLatin1Char('/') + bundle.entry)) {
        return std::unexpected(
            QStringLiteral("The %1 page's entry '%2' is not one .html file at its root.")
                .arg(bundleName(bundle), bundle.entry.left(kReasonUrlChars)));
    }
    return {};
}

QUrl bundleEntryUrl(const WebHostBundle& bundle) {
    QUrl url;
    url.setScheme(QLatin1String(kQrcScheme));
    url.setPath(bundle.qrc_prefix + bundle.entry);
    return url;
}

QString bundleEntryResource(const WebHostBundle& bundle) {
    return QLatin1Char(':') + bundle.qrc_prefix + bundle.entry;
}

std::expected<void, QString> checkTrustedRequest(const QUrl& url,
                                                 const QByteArray& method,
                                                 const WebHostBundle& bundle) {
    const QString name = bundleName(bundle);
    if (const auto shape = checkRequestShape(name, url, method); !shape) {
        return std::unexpected(shape.error());
    }
    // QtWebChannel's script is not requested: the view injects it into the bridge's own world
    // (W-D14), where the page cannot reach the channel.
    const QString path = url.path(QUrl::FullyEncoded);
    // Case and all: a compiled-in path is matched exactly, so /WEB/chat/ is not /web/chat/.
    if (bundle.qrc_prefix.isEmpty() || !path.startsWith(bundle.qrc_prefix, Qt::CaseSensitive)) {
        return std::unexpected(
            QStringLiteral("The %1 page asked for %2, which is not one of its own files.")
                .arg(name, quotedUrl(url)));
    }
    return checkBundlePath(path.mid(bundle.qrc_prefix.size() - 1));
}

}  // namespace sak::web_host
