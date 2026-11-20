// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_web_fetch_body.h"

#include "sak/html_scanner.h"

#include <QLatin1StringView>
#include <QList>
#include <QScopeGuard>
#include <QStringConverter>

#include <algorithm>
#include <array>
#include <limits>

// next_in is a const pointer under ZLIB_CONST: inflate never writes its input.
#define ZLIB_CONST
#include <zlib.h>

namespace sak::ai {

namespace {

/// zlib's window bits plus this read a gzip wrapper instead of a zlib one.
constexpr int kGzipWindowBitsOffset = 16;
/// Output produced per inflate call.
constexpr qsizetype kInflateChunkBytes = qsizetype{64} * 1024;

/// The elements htmlAsText removes together with their content, as its pattern names them.
constexpr auto kHiddenElements = std::to_array<QLatin1StringView>({
    QLatin1StringView("script"),
    QLatin1StringView("style"),
    QLatin1StringView("head"),
    QLatin1StringView("title"),
    QLatin1StringView("template"),
});

enum class Wrapper : std::uint8_t {
    Gzip,
    Zlib,
};

struct InflateRun {
    z_stream* stream{nullptr};
    qsizetype max_bytes{0};
};

/// One inflate call into @p chunk, its output appended to @p out: true when the call ended the
/// stream, false when more is to come, or why the data cannot go on.
std::expected<bool, AiWebFetchCodingError> inflateStep(const InflateRun& run,
                                                       QByteArray& chunk,
                                                       QByteArray* out) {
    z_stream& zs = *run.stream;
    zs.next_out = reinterpret_cast<Bytef*>(chunk.data());
    zs.avail_out = static_cast<uInt>(chunk.size());
    const int result = inflate(&zs, Z_NO_FLUSH);
    out->append(chunk.constData(), chunk.size() - static_cast<qsizetype>(zs.avail_out));
    if (out->size() > run.max_bytes) {
        return std::unexpected(AiWebFetchCodingError::TooLarge);
    }
    if (result == Z_STREAM_END) {
        return true;
    }
    // Z_BUF_ERROR is no progress possible: the data ended before the stream did.
    if (result != Z_OK || (zs.avail_in == 0 && zs.avail_out != 0)) {
        return std::unexpected(AiWebFetchCodingError::Damaged);
    }
    return false;
}

/// @p body inflated, never past @p max_bytes. Each call consumes input or produces output, so
/// the step bound is never what ends a well-formed stream.
std::expected<QByteArray, AiWebFetchCodingError> inflateCapped(QByteArrayView body,
                                                               Wrapper wrapper,
                                                               qsizetype max_bytes) {
    if (body.size() > static_cast<qsizetype>(std::numeric_limits<uInt>::max())) {
        return std::unexpected(AiWebFetchCodingError::TooLarge);
    }
    z_stream zs{};
    const int window_bits = wrapper == Wrapper::Gzip ? MAX_WBITS + kGzipWindowBitsOffset
                                                     : MAX_WBITS;
    if (inflateInit2(&zs, window_bits) != Z_OK) {
        return std::unexpected(AiWebFetchCodingError::Damaged);
    }
    const auto end_stream = qScopeGuard([&zs] { inflateEnd(&zs); });
    zs.next_in = reinterpret_cast<const Bytef*>(body.data());
    zs.avail_in = static_cast<uInt>(body.size());
    QByteArray out;
    QByteArray chunk(kInflateChunkBytes, Qt::Uninitialized);
    const InflateRun run{.stream = &zs, .max_bytes = max_bytes};
    const qsizetype max_steps = (max_bytes / kInflateChunkBytes) + body.size() + 1;
    for (qsizetype step = 0; step <= max_steps; ++step) {
        const auto ended = inflateStep(run, chunk, &out);
        if (!ended) {
            return std::unexpected(ended.error());
        }
        if (!*ended) {
            continue;
        }
        if (zs.avail_in == 0) {
            return out;
        }
        // Another gzip member follows (gzip allows several); anything after a zlib stream is
        // damage.
        if (wrapper != Wrapper::Gzip || inflateReset(&zs) != Z_OK) {
            return std::unexpected(AiWebFetchCodingError::Damaged);
        }
    }
    return std::unexpected(AiWebFetchCodingError::Damaged);
}

bool isWordCharacter(QChar character) {
    const char16_t code = character.unicode();
    return (code >= u'a' && code <= u'z') || (code >= u'A' && code <= u'Z') ||
           (code >= u'0' && code <= u'9') || code == u'_';
}

/// PCRE's \s without Unicode properties: the characters htmlAsText's end-tag pattern skips.
bool isPatternSpace(QChar character) {
    const char16_t code = character.unicode();
    return code == u' ' || code == u'\t' || code == u'\n' || code == u'\r' || code == u'\f' ||
           code == u'\v';
}

/// Where the last end tag of @p name that htmlAsText's pattern accepts ("</name", spaces, ">")
/// begins, or -1 when there is none.
qsizetype lastEndTag(const QString& html, QLatin1StringView name) {
    const QString end_tag = QStringLiteral("</%1").arg(name);
    for (qsizetype at = html.lastIndexOf(end_tag, -1, Qt::CaseInsensitive); at >= 0;
         at = at > 0 ? html.lastIndexOf(end_tag, at - 1, Qt::CaseInsensitive) : -1) {
        qsizetype index = at + end_tag.size();
        while (index < html.size() && isPatternSpace(html.at(index))) {
            ++index;
        }
        if (index < html.size() && html.at(index) == u'>') {
            return at;
        }
    }
    return -1;
}

/// @p html without the open tags of @p name that start after @p after. In sanitized html every
/// '<' starts a tag that ends at its '>', so each such tag is cut whole.
QString withoutOpenTagsAfter(const QString& html, QLatin1StringView name, qsizetype after) {
    const QString open_tag = QStringLiteral("<%1").arg(name);
    QString out;
    out.reserve(html.size());
    qsizetype copied = 0;
    for (qsizetype at = html.indexOf(open_tag, std::max<qsizetype>(after, 0), Qt::CaseInsensitive);
         at >= 0;
         at = html.indexOf(open_tag, at + 1, Qt::CaseInsensitive)) {
        const qsizetype name_end = at + open_tag.size();
        if (name_end < html.size() && isWordCharacter(html.at(name_end))) {
            continue;  // "<titles": another element, which the pattern's \b does not take
        }
        const qsizetype tag_end = html.indexOf(u'>', name_end);
        if (tag_end < 0) {
            break;  // the pattern needs a '>' too, so it cannot start a search here
        }
        out.append(QStringView(html).mid(copied, at - copied));
        copied = tag_end + 1;
        at = tag_end;
    }
    out.append(QStringView(html).mid(copied));
    return out;
}

}  // namespace

std::expected<QByteArray, AiWebFetchCodingError> decodeAiWebFetchCoding(QByteArrayView body,
                                                                        const QByteArray& coding,
                                                                        qsizetype max_bytes) {
    const QByteArray name = coding.trimmed().toLower();
    if (name.isEmpty() || name == "identity") {
        if (body.size() > max_bytes) {
            return std::unexpected(AiWebFetchCodingError::TooLarge);
        }
        return body.toByteArray();
    }
    if (name == "gzip" || name == "x-gzip") {
        return inflateCapped(body, Wrapper::Gzip, max_bytes);
    }
    if (name == "deflate") {
        return inflateCapped(body, Wrapper::Zlib, max_bytes);
    }
    return std::unexpected(AiWebFetchCodingError::Unsupported);
}

QByteArray aiWebFetchMediaType(const QByteArray& content_type) {
    const qsizetype separator = content_type.indexOf(';');
    return (separator < 0 ? content_type : content_type.left(separator)).trimmed().toLower();
}

std::optional<QByteArray> aiWebFetchCharset(const QByteArray& content_type) {
    const QList<QByteArray> parts = content_type.split(';');
    for (qsizetype index = 1; index < parts.size(); ++index) {
        const QByteArray parameter = parts.at(index).trimmed();
        const qsizetype equals = parameter.indexOf('=');
        if (equals <= 0 || parameter.left(equals).trimmed().toLower() != "charset") {
            continue;
        }
        QByteArray value = parameter.mid(equals + 1).trimmed();
        if (value.size() > 1 && value.startsWith('"') && value.endsWith('"')) {
            value.chop(1);
            value = value.mid(1).trimmed();
        }
        return value.isEmpty() ? std::nullopt : std::optional<QByteArray>(value);
    }
    return std::nullopt;
}

std::expected<QString, QByteArray> decodeAiWebFetchText(QByteArrayView bytes,
                                                        const std::optional<QByteArray>& charset) {
    if (const auto marked = QStringConverter::encodingForData(bytes)) {
        // The decoder drops the byte order mark itself.
        QStringDecoder decoder(*marked);
        return QString(decoder.decode(bytes));
    }
    if (!charset) {
        QStringDecoder decoder(QStringConverter::Utf8);
        return QString(decoder.decode(bytes));
    }
    const QByteArray label = charset->trimmed();
    if (const auto known = QStringConverter::encodingForName(label.constData())) {
        QStringDecoder decoder(*known);
        return QString(decoder.decode(bytes));
    }
    // A name only the platform's or ICU's converters know (windows-1251, shift_jis, ...).
    QStringDecoder named(label.constData());
    if (!named.isValid()) {
        return std::unexpected(label);
    }
    return QString(named.decode(bytes));
}

QString aiWebFetchHtmlText(QStringView html) {
    QString cleaned = sak::html::sanitizeHtml(html);
    for (const QLatin1StringView name : kHiddenElements) {
        cleaned = withoutOpenTagsAfter(cleaned, name, lastEndTag(cleaned, name));
    }
    return sak::html::htmlAsText(cleaned);
}

}  // namespace sak::ai
