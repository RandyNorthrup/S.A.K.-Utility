// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_preview_content.h
/// @brief What the Email Inspector's preview shows, decided without a widget or a web engine.
///
/// A message body is attacker-authored markup. The preview shows it only through the web host's
/// UNTRUSTED view (sak::WebHostView, docs/WEB_HOST_PLAN.md): JavaScript off, nothing fetched, a
/// strict CSP. This file holds the decisions the Email Inspector itself makes around that view,
/// as plain functions so every one is unit-tested on any machine (no QtWebEngine):
/// - which markup, images and text the view is handed (buildContent);
/// - what the text-only pane says when the view is not used (previewText);
/// - which clicked link may be opened, and how its address is shown before asking (judgeLink).

#pragma once

#include "sak/email_types.h"
#include "sak/web_host_policy.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <cstdint>

namespace sak::email_preview {

/// The longest body, in characters, the preview processes; past it the body is cut with a visible
/// line (a pathologically large body would otherwise hold the GUI thread).
inline constexpr qsizetype kMaxBodyChars = qsizetype{4} * 1024 * 1024;

/// The content id a remote image fetched by the Images switch is given (sak-remote-<n>), so it
/// reaches the page under the same caps and checks as an image the message carries.
inline constexpr auto kRemoteImageIdPrefix = "sak-remote-";

/// Everything the preview needs to know about the message on screen.
struct PreviewInput {
    /// Markup S.A.K. writes before the body (a task's status, a journal entry's dates), every
    /// field of it already escaped. Empty for mail.
    QString header_html;
    /// The message's HTML body, already decoded from its charset by the parser.
    QString body_html;
    /// The message's text/plain body.
    QString body_plain;
    /// Images the message carries, by their Content-ID header value as the parser read it.
    QHash<QString, QByteArray> cid_images;
    /// Remote images S.A.K. fetched because the Images switch is on, by absolute URL.
    QHash<QString, QByteArray> remote_images;
    /// The HTML switch: off shows the text body only.
    bool show_html{true};
    /// The Images switch: on lets fetched remote images in.
    bool show_images{false};
};

/// Does the preview hand this message to the web view at all? Only an HTML body with the HTML
/// switch on; everything else is plain text in the text pane.
[[nodiscard]] bool usesWebView(const PreviewInput& input);

/// The content the UNTRUSTED view is given:
/// - html: header_html, then the body as written (cut at kMaxBodyChars; the web host cleans it
///   with its tag scanner); with the Images switch on, each fetched remote image's src points at
///   its cid:sak-remote-<n> instead;
/// - images: only the carried images the html references by cid:, with the type read from their
///   bytes, and the fetched remote ones; an attachment nothing references stays in the
///   Attachments tab;
/// - plain_text: the text/plain body whenever there is one, so a text-only view shows the
///   sender's own words.
[[nodiscard]] WebHostContent buildContent(const PreviewInput& input);

/// What the text pane shows: the text/plain body, else the HTML reduced to safe text by the web
/// host's one reducer (web_host::contentAsText). Never markup.
[[nodiscard]] QString previewText(const PreviewInput& input);

/// What the text pane shows when the HTML switch is off or there is no HTML body: the header
/// as text and the text/plain body (the switch is authoritative: no HTML reduced to text here).
[[nodiscard]] QString switchedOffText(const PreviewInput& input);

/// The card the text pane shows for an item with a header of S.A.K.'s own and no HTML body (a
/// task, a journal entry, an appointment): the header, then the text body escaped and kept as
/// written. Every value in it is escaped; no message markup is in it.
[[nodiscard]] QString hostCardHtml(const PreviewInput& input);

/// The short notice for images the view left out: "1 image could not be shown", "3 images could
/// not be shown", or empty for none.
[[nodiscard]] QString leftOutNotice(int count);

/// The IANA type of an image from its bytes (image/png, image/jpeg, ...), or empty when Qt reads
/// no image format in them.
[[nodiscard]] QString sniffImageMime(const QByteArray& bytes);

/// An image address the Images switch fetches, as the fetch and the preview both key it: an
/// http or https address as written, "//host/..." as https, anything else empty.
[[nodiscard]] QString normalizedRemoteImageSrc(const QString& raw);

/// Every remote image address @p html names in a src attribute, normalized, each once, in order.
[[nodiscard]] QStringList remoteImageSources(const QString& html);

/// Is @p mime one of the image types the preview shows (png, jpeg, gif, webp, bmp; never svg)?
[[nodiscard]] bool isPreviewImageType(const QString& mime);

/// The header S.A.K. writes above a task's body: subject, status, due and start dates, every
/// field escaped, in the light colours of the white canvas the preview paints on.
[[nodiscard]] QString taskHeaderHtml(const PstItemDetail& detail);

/// The header above a journal entry's body: subject, type, dates and duration, escaped.
[[nodiscard]] QString journalHeaderHtml(const PstItemDetail& detail);

/// The preview input for @p detail as the panel holds it: the header for a task or a journal
/// entry, the bodies, and the images and switches given.
[[nodiscard]] PreviewInput inputFor(const PstItemDetail& detail,
                                    const QHash<QString, QByteArray>& cid_images,
                                    const QHash<QString, QByteArray>& remote_images,
                                    bool show_html,
                                    bool show_images);

// ======================================================================================
// Links
// ======================================================================================

/// What happens to a link the person clicked in the preview.
enum class LinkAction : std::uint8_t {
    AskToOpen,  ///< a web or mail link: shown in full, opened only after the person says yes
    Refuse,     ///< any other scheme: not opened, and the person is told why
};

/// The verdict for one clicked link.
struct LinkVerdict {
    LinkAction action{LinkAction::Refuse};
    QUrl url;           ///< exactly what is opened on yes
    QString shown_url;  ///< the full address, nothing cut, international hosts in punycode
    /// The real host (or each mail domain), decoded, with its punycode beside it when they
    /// differ; empty when there is no host.
    QString host_line;
    QString reason;  ///< why it was refused (Refuse only)
};

/// http, https and mailto are asked about; every other scheme (file, javascript, data, ftp, tel,
/// a relative or empty link, ...) is refused with a reason in plain words.
[[nodiscard]] LinkVerdict judgeLink(const QUrl& url);

/// The question the person answers before a link opens: the full address and the real host.
[[nodiscard]] QString linkQuestion(const LinkVerdict& verdict);

}  // namespace sak::email_preview
