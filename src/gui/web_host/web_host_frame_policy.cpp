// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_frame_policy.cpp
/// @brief What no page may navigate to, open or embed (W-D13), and the one host document load an
///        UNTRUSTED view allows (the one-shot allowance).

#include "sak/web_host_policy.h"

#include <QCryptographicHash>

#include <algorithm>
#include <array>
#include <mutex>

namespace sak::web_host {

namespace {

/// Schemes a page may never reach in any frame: the browser's own pages, its tools, the disk and
/// script URLs.
constexpr auto kForbiddenSchemes = std::to_array<const char*>({
    "chrome",
    "devtools",
    "view-source",
    "file",
    "javascript",
    "chrome-untrusted",
    "chrome-extension",
});

constexpr auto kAboutBlank = "about:blank";

bool isForbiddenScheme(const QString& scheme) {
    return std::ranges::any_of(kForbiddenSchemes, [&scheme](const char* forbidden) {
        return scheme.compare(QLatin1String(forbidden), Qt::CaseInsensitive) == 0;
    });
}

QByteArray urlDigest(const QUrl& url) {
    return QCryptographicHash::hash(url.toString(QUrl::FullyEncoded).toUtf8(),
                                    QCryptographicHash::Sha256);
}

}  // namespace

std::expected<void, QString> checkFrameTarget(const QUrl& url, bool top_level, bool host_document) {
    const QString scheme = url.scheme().toLower();
    if (isForbiddenScheme(scheme)) {
        return std::unexpected(
            QStringLiteral("A page tried to reach %1, which no S.A.K. page may open or embed.")
                .arg(quotedUrl(url)));
    }
    if (scheme == QLatin1String("about") &&
        url.toString(QUrl::FullyEncoded) != QLatin1String(kAboutBlank)) {
        return std::unexpected(
            QStringLiteral("A page tried to reach %1; of about: pages only about:blank is allowed.")
                .arg(quotedUrl(url)));
    }
    if (scheme == QLatin1String("data") && top_level && !host_document) {
        return std::unexpected(
            QStringLiteral("A page tried to open %1 as a page of its own; a data: document is "
                           "only ever the host's.")
                .arg(quotedUrl(url)));
    }
    return {};
}

void HostDocumentAllowance::expect(const QUrl& url) {
    const std::scoped_lock lock(m_mutex);
    m_digest = urlDigest(url);
}

bool HostDocumentAllowance::consume(const QUrl& url) {
    const std::scoped_lock lock(m_mutex);
    if (m_digest.isEmpty() || urlDigest(url) != m_digest) {
        return false;
    }
    m_digest.clear();  // one load per showContent: a second identical request is refused
    return true;
}

bool HostDocumentAllowance::pending() const {
    const std::scoped_lock lock(m_mutex);
    return !m_digest.isEmpty();
}

std::expected<void, QString> checkTrustedFrameRequest(const QUrl& url,
                                                      const QByteArray& method,
                                                      RequestKind kind,
                                                      const WebHostBundle& bundle) {
    if (kind == RequestKind::MainFrame || kind == RequestKind::SubFrame) {
        if (const auto target = checkFrameTarget(url, kind == RequestKind::MainFrame, false);
            !target) {
            return target;
        }
    }
    return checkTrustedRequest(url, method, bundle);
}

std::expected<void, QString> checkUntrustedFrameRequest(const UntrustedRequest& request,
                                                        HostDocumentAllowance& allowance) {
    switch (request.kind) {
    case RequestKind::MainFrame: {
        // Only the host's own document, once: its exact URL, recorded by showContent.
        if (request.method != "GET" || !allowance.consume(request.url)) {
            return std::unexpected(
                QStringLiteral("Shown content tried to load %1 as its page; only the host's own "
                               "document loads, once.")
                    .arg(quotedUrl(request.url)));
        }
        return checkFrameTarget(request.url, true, true);
    }
    case RequestKind::SubFrame:
        return std::unexpected(
            QStringLiteral("Shown content tried to embed %1 in a frame; content has no frames.")
                .arg(quotedUrl(request.url)));
    case RequestKind::Image:
        return checkUntrustedRequest(request.url, request.method);
    case RequestKind::Other:
        break;
    }
    // A style sheet, script, font, fetch or anything else that is not an image: content carries
    // images only.
    return std::unexpected(
        QStringLiteral("Shown content asked for %1; an email preview shows its own images and "
                       "loads nothing else.")
            .arg(quotedUrl(request.url)));
}

}  // namespace sak::web_host
