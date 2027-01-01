// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_html_sanitizer.h
/// @brief Neutralizes active content in untrusted email HTML before it is saved/rendered.
///
/// Email bodies are attacker-controlled. When we persist them as a standalone .html page or feed
/// them to a QTextDocument for PDF rendering, raw <script>, event handlers, and javascript: URIs
/// would execute or phone home when the technician opens the artifact. This strips those.
///
/// This is ONE layer. Callers add the hard guarantees on top: the HTML writer emits a strict CSP
/// meta (blocks remote loads + script execution), and the PDF writer renders through a
/// QTextDocument that denies every external resource load (no local-file disclosure).

#pragma once

#include <QLatin1String>
#include <QRegularExpression>
#include <QString>
#include <QUrl>

namespace sak {

/// @brief Strip script blocks, framing/loading tags, inline event handlers, and javascript:/
/// vbscript: URIs from an untrusted email body. Header-only + pure so both writers and their unit
/// tests share exactly one implementation.
inline QString sanitizeEmailBodyHtml(const QString& html) {
    // Remove entire <script>...</script> blocks, including their contents, across newlines.
    static const QRegularExpression kScriptBlock(
        QStringLiteral("<script\\b[^>]*>.*?</script\\s*>"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);

    // Remove framing / resource-loading / script-hosting tags (open, close, or self-closing).
    static const QRegularExpression kDangerTags(
        QStringLiteral("</?\\s*(script|iframe|object|embed|frame|frameset|applet|base|meta|link|"
                       "form)\\b[^>]*>"),
        QRegularExpression::CaseInsensitiveOption);

    // Remove inline event-handler attributes: on...="..." / on...='...' / on...=bareword. The
    // boundary before `on` is whitespace OR a solidus, because HTML5 treats `/` as an attribute
    // separator, so "<svg/onload=alert(1)>" is a live handler that a whitespace-only rule misses.
    static const QRegularExpression kEventHandlers(
        QStringLiteral("[\\s/]on[a-zA-Z]+\\s*=\\s*(\"[^\"]*\"|'[^']*'|[^\\s>]+)"),
        QRegularExpression::CaseInsensitiveOption);

    // Neutralize javascript:/vbscript: URIs wherever they appear (href, src, style, ...).
    static const QRegularExpression kScriptUris(QStringLiteral("(javascript|vbscript)\\s*:"),
                                                QRegularExpression::CaseInsensitiveOption);

    // A <style> block (and every inline style=) is kept, because it carries the formatting a
    // technician needs to read the message -- but the two CSS constructs that are not formatting
    // are neutralized. expression() is IE's CSS-to-script escape hatch.
    static const QRegularExpression kCssExpression(QStringLiteral("expression\\s*\\("),
                                                   QRegularExpression::CaseInsensitiveOption);

    // url(...) is a resource fetch: remote (tracking pixel / @import beacon) or file:// and
    // relative refs (local disclosure). Only a self-contained data: URI is kept; a cid: url()
    // was never resolvable here either, so nothing that worked is lost.
    static const QRegularExpression kCssUrl(QStringLiteral("url\\(\\s*['\"]?(?!data:)[^)]*\\)"),
                                            QRegularExpression::CaseInsensitiveOption);

    // Re-apply the passes until the body stops changing. A single forward scan is defeatable:
    // removing a danger tag can splice two fragments into a fresh construct the earlier pass
    // already walked past -- "<scr<form>ipt>alert(1)</script>" collapses to "<script>alert(1)"
    // once <form> is stripped. Re-scanning the mutated output catches the reassembled tag on the
    // next pass. The removals are monotonic, so this converges; the cap only bounds pathological
    // nesting and never truncates ordinary mail (which stabilizes in one or two passes).
    QString out = html;
    QString previous;
    constexpr int kMaxSanitizePasses = 8;
    for (int pass = 0; pass < kMaxSanitizePasses && out != previous; ++pass) {
        previous = out;
        out.remove(kScriptBlock);
        out.remove(kDangerTags);
        out.remove(kEventHandlers);
        out.replace(kScriptUris, QStringLiteral("blocked:"));
        out.replace(kCssExpression, QStringLiteral("blocked("));
        out.replace(kCssUrl, QStringLiteral("none"));
    }

    return out;
}

}  // namespace sak
