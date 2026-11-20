// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file html_scanner.h
/// @brief Untrusted html, cleaned or reduced to text: the one tag scanner S.A.K. has.
///
/// WHY IT IS ITS OWN LIBRARY (sak_html_scanner)
/// An email body is attacker-controlled wherever S.A.K. shows or writes it: the web host's
/// preview (sak_web_host_policy, which links no sak_foundation) and the email tools in sak_core
/// (HTML and PDF export, a PST message's plain text). One scanner serves both, so a hole closed
/// in one is closed in the other. QtCore only: no sak_foundation, no QtGui, no QtWebEngine.
///
/// Neither function caps its input: a caller cuts it first (the web host reads 2 MiB of an
/// email, web_host::kMaxContentHtmlChars). sanitizeHtml is linear in its input.

#pragma once

#include <QString>
#include <QStringView>

#include <functional>
#include <optional>

namespace sak::html {

/// The html cleaned by a one-pass tag scanner that writes every tag it keeps again rather than
/// editing the text in place, and never backtracks: comments, doctypes and processing
/// instructions dropped; script (with its content), meta, base, link, iframe, frame, frameset,
/// object, embed, applet and portal dropped; every other tag written again, lower case, with only
/// well-formed attributes, none named on* and no form target (action, formaction: a form posts
/// nowhere), each value double-quoted with " < > = ` escaped; a '<' that starts no well-formed
/// tag (an unclosed quote, no '>') written as &lt;; style content kept with each '<' written as a
/// CSS escape. Cleaning the result again changes nothing.
[[nodiscard]] QString sanitizeHtml(QStringView html);

/// What a caller writes for one kept link (an href or xlink:href value): it is given the value as
/// a browser reads it (numeric character references and &amp; &lt; &gt; &quot; &apos; &nbsp;
/// decoded) and returns the value to write instead, or nullopt to keep the link as written.
using LinkRewriter = std::function<std::optional<QString>(const QString& link)>;

/// sanitizeHtml, with each kept link's value passed through @p rewrite_link. A second pass may
/// rewrite again what the first wrote; that is the caller's rule.
[[nodiscard]] QString sanitizeHtml(QStringView html, const LinkRewriter& rewrite_link);

/// The html as text: comments removed; script, style, head, title and template removed with
/// their content; br and the ends of p, div, tr, li, h1-h6, table, blockquote and pre as line
/// breaks; every other tag removed; numeric character references (printable ones; others
/// dropped) and &nbsp; &lt; &gt; &quot; &apos; &amp; decoded; runs of spaces and of blank lines
/// collapsed; trimmed.
[[nodiscard]] QString htmlAsText(QStringView html);

}  // namespace sak::html
