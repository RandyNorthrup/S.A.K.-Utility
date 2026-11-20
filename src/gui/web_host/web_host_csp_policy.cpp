// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_csp_policy.cpp
/// @brief The pages' Content-Security-Policy and the entry page check.

#include "sak/web_host_policy.h"

#include <QRegularExpression>

namespace sak::web_host {

namespace {

constexpr auto kCspName = "Content-Security-Policy";

/// Counts @p needle in @p haystack.
qsizetype countOf(const QByteArray& haystack, const QByteArray& needle) {
    qsizetype count = 0;
    for (qsizetype at = haystack.indexOf(needle); at >= 0;
         at = haystack.indexOf(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

QByteArray htmlAttributeEscaped(const QString& text) {
    return text.toHtmlEscaped().toUtf8();
}

/// The position of the first @p tag ("<script", "<link") in @p page, any case; -1 when none.
qsizetype firstTag(const QByteArray& page, const char* tag) {
    const QRegularExpression pattern(QStringLiteral("%1\\b").arg(QLatin1String(tag)),
                                     QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(QString::fromLatin1(page));
    return match.hasMatch() ? match.capturedStart() : -1;
}

/// Does @p page hold a <script> element without a src attribute (an inline script)?
bool hasInlineScript(const QByteArray& page) {
    static const QRegularExpression kScriptTag(QStringLiteral("<script\\b([^>]*)>"),
                                               QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kSource(QStringLiteral("(?:^|[\\s/])src\\s*="),
                                            QRegularExpression::CaseInsensitiveOption);
    auto tags = kScriptTag.globalMatch(QString::fromLatin1(page));
    while (tags.hasNext()) {
        if (!kSource.match(tags.next().captured(1)).hasMatch()) {
            return true;
        }
    }
    return false;
}

}  // namespace

QString untrustedCsp() {
    // Images inlined as data: URIs, inline style (an email's own), nothing else: no script, no
    // fetch, no frame, no form, no base.
    return QStringLiteral(
        "default-src 'none'; img-src data:; style-src 'unsafe-inline'; form-action 'none'; "
        "base-uri 'none'");
}

QByteArray cspMetaElement(const QString& csp) {
    return QByteArrayLiteral("<meta http-equiv=\"") + QByteArray(kCspName) +
           QByteArrayLiteral("\" content=\"") + htmlAttributeEscaped(csp) +
           QByteArrayLiteral("\">");
}

std::expected<void, QString> checkEntryPage(const QByteArray& page, const QString& csp) {
    const QByteArray meta = cspMetaElement(csp);
    const qsizetype meta_at = page.indexOf(meta);
    const qsizetype script_at = firstTag(page, "<script");
    const qsizetype link_at = firstTag(page, "<link");
    const bool once = countOf(page, meta) == 1 && countOf(page, QByteArray(kCspName)) == 1;
    const bool first = meta_at >= 0 && (script_at < 0 || meta_at < script_at) &&
                       (link_at < 0 || meta_at < link_at);
    if (!once || !first) {
        return std::unexpected(QStringLiteral(
            "A S.A.K. page's entry file must carry its policy's CSP meta element once, before "
            "its first script and stylesheet."));
    }
    if (hasInlineScript(page)) {
        return std::unexpected(QStringLiteral(
            "A S.A.K. page's entry file has an inline script; its scripts are files of its own."));
    }
    return {};
}

}  // namespace sak::web_host
