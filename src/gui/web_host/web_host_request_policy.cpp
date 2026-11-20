// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_request_policy.cpp
/// @brief The UNTRUSTED interceptor's scheme rule: content reaches what it carries and nothing
///        else. (Frames and the one-shot host document: web_host_frame_policy.cpp; the TRUSTED
///        rule is checkTrustedRequest, beside the bundle rules.)

#include "sak/ai/ai_secret_redaction.h"
#include "sak/web_host_policy.h"

namespace sak::web_host {

QString quotedUrl(const QUrl& url) {
    QString text = sak::ai::redactSecrets(url.toString(QUrl::FullyEncoded));
    if (text.size() > kReasonUrlChars) {
        text = text.left(kReasonUrlChars) + QStringLiteral("...");
    }
    return text;
}

std::expected<void, QString> checkUntrustedRequest(const QUrl& url, const QByteArray& method) {
    // One data: document with its images inlined (W-D11): nothing else is ever fetched.
    if (url.scheme() != QLatin1String("data")) {
        return std::unexpected(
            QStringLiteral("Shown content asked for %1; content is shown with what it carries, "
                           "and nothing is fetched.")
                .arg(quotedUrl(url)));
    }
    if (method != "GET") {
        return std::unexpected(
            QStringLiteral("Shown content tried to send a %1 request to %2; content sends nothing.")
                .arg(QString::fromLatin1(method.left(kMaxBridgeTypeLength)), quotedUrl(url)));
    }
    return {};
}

}  // namespace sak::web_host
