// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

#include <cstdint>
#include <expected>
#include <optional>

/// @file ai_web_fetch_body.h
/// @brief A fetched body made readable (web_fetch): its content coding decoded within the cap,
/// its bytes decoded as text, and an HTML page reduced to text by S.A.K.'s one tag scanner for
/// untrusted html (sak/html_scanner.h). Pure.

namespace sak::ai {

/// Why a body's content coding was not decoded.
enum class AiWebFetchCodingError : std::uint8_t {
    /// A coding S.A.K. does not decode (only identity, gzip, x-gzip and deflate are asked for).
    Unsupported,
    /// The compressed data is damaged or ends early.
    Damaged,
    /// It decodes to more than the cap.
    TooLarge,
};

/// @p body decoded from @p coding (the Content-Encoding value; empty or "identity" is none):
/// at most @p max_bytes are ever produced, so a small body that expands without bound is refused
/// having produced at most one chunk past the cap. A gzip body may hold several members, as
/// gzip allows; "deflate" is the zlib format (RFC 9110), and bytes after its end are damage.
[[nodiscard]] std::expected<QByteArray, AiWebFetchCodingError> decodeAiWebFetchCoding(
    QByteArrayView body, const QByteArray& coding, qsizetype max_bytes);

/// A Content-Type's media type, lower case, without parameters ("text/html").
[[nodiscard]] QByteArray aiWebFetchMediaType(const QByteArray& content_type);

/// A Content-Type's charset parameter, unquoted, or nullopt when it names none.
[[nodiscard]] std::optional<QByteArray> aiWebFetchCharset(const QByteArray& content_type);

/// @p bytes as text: a byte order mark, else @p charset, else UTF-8. A charset this build cannot
/// decode refuses the text (the error is the charset as named), never reads it as UTF-8.
[[nodiscard]] std::expected<QString, QByteArray> decodeAiWebFetchText(
    QByteArrayView bytes, const std::optional<QByteArray>& charset);

/// An HTML page as text: cleaned by sak::html::sanitizeHtml (one linear pass: comments, scripts
/// and every bare '<' gone), then reduced by sak::html::htmlAsText. Between the two, an open tag
/// of an element htmlAsText removes with its content (script, style, head, title, template)
/// that no later end tag closes is dropped: htmlAsText would remove it as a plain tag anyway, and
/// left in, each one makes its pattern search to the end of the page, which a page made of them
/// turns into hours of work.
[[nodiscard]] QString aiWebFetchHtmlText(QStringView html);

}  // namespace sak::ai
