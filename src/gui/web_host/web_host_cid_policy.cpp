// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_cid_policy.cpp
/// @brief UNTRUSTED content as one data: document: the RFC 2392 cid: matcher, the images it
///        inlines (only those it carries, of allowed types, within the caps) and its text-only
///        rendering when the caps are passed (W-D11).

#include "sak/html_scanner.h"
#include "sak/theme_palette_spec.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_style_constants.h"

#include <QBuffer>
#include <QImageReader>
#include <QRegularExpression>
#include <QSize>

#include <algorithm>
#include <array>
#include <optional>

namespace sak::web_host {

namespace {

constexpr auto kCidPrefix = "cid:";
constexpr auto kDataDocumentPrefix = "data:text/html;charset=utf-8;base64,";
constexpr auto kEmptyDataUri = "data:,";
constexpr auto kDocumentOpen = "<!DOCTYPE html><html><head>";
/// Email is shown on white in both themes (as mail clients show it): the document asks for the
/// light color scheme, so text without a color of its own is black on white.
constexpr auto kLightColorScheme = R"(<meta name="color-scheme" content="light">)";
constexpr auto kDocumentBody = "</head><body>";
/// The content id's capture group in referencePattern (1 is what precedes "cid:").
constexpr int kContentIdGroup = 2;

/// src=, background= and url( naming cid:, quoted or not, in any case; also as the sanitizer
/// writes them (double quotes, or &quot; inside a style value). One pattern for the matcher the
/// consumer uses and for the inlining, so the two never disagree.
const QRegularExpression& referencePattern() {
    static const QRegularExpression kReference(
        QStringLiteral(
            R"(((?:\bsrc|\bbackground)\s*=\s*["']?|\burl\(\s*(?:&quot;|["'])?)cid:([^\s"'<>()&]+))"),
        QRegularExpression::CaseInsensitiveOption);
    return kReference;
}

/// The id a reference names: "cid:" stripped, percent-decoded (RFC 2392).
QString decodedReference(const QString& reference) {
    QString id = reference;
    if (id.startsWith(QLatin1String(kCidPrefix), Qt::CaseInsensitive)) {
        id = id.mid(QLatin1String(kCidPrefix).size());
    }
    return QUrl::fromPercentEncoding(id.toUtf8());
}

/// RFC 5322 msg-id: the local part exactly, the domain (after the last '@') in any case.
bool sameContentId(const QString& left, const QString& right) {
    const qsizetype left_at = left.lastIndexOf(QLatin1Char('@'));
    const qsizetype right_at = right.lastIndexOf(QLatin1Char('@'));
    if (left_at < 0 || right_at < 0) {
        return left_at == right_at && left == right;
    }
    return QStringView(left).left(left_at) == QStringView(right).left(right_at) &&
           QStringView(left)
                   .mid(left_at + 1)
                   .compare(QStringView(right).mid(right_at + 1), Qt::CaseInsensitive) == 0;
}

/// The Qt image format each type inlined must read as: the bytes, not the label, decide.
struct InlineImageFormat {
    const char* mime{nullptr};
    const char* format{nullptr};
};

/// SVG is not one: it is a document that can carry script and links of its own.
constexpr auto kInlineImageFormats = std::to_array<InlineImageFormat>({
    {.mime = "image/png", .format = "png"},
    {.mime = "image/jpeg", .format = "jpeg"},
    {.mime = "image/gif", .format = "gif"},
    {.mime = "image/webp", .format = "webp"},
    {.mime = "image/bmp", .format = "bmp"},
});

enum class ImageFit : std::uint8_t {
    Fits,
    TooLarge,
    LeftOut,
};

struct ImageVerdict {
    ImageFit fit{ImageFit::LeftOut};
    QString reason;
};

/// May @p image be inlined? Its type must be allowed, its bytes must read as that type, and it
/// must stay within the byte and pixel caps (else TooLarge).
ImageVerdict inspectInlineImage(const QString& id, const WebHostImage& image) {
    const auto format = std::ranges::find_if(kInlineImageFormats, [&image](const auto& each) {
        return image.mime.compare(QLatin1String(each.mime), Qt::CaseInsensitive) == 0;
    });
    if (format == kInlineImageFormats.end()) {
        return {
            .fit = ImageFit::LeftOut,
            .reason = QStringLiteral("The image %1 is '%2', a type an email preview does not "
                                     "show; it was left out.")
                          .arg(id.left(kMaxContentIdLength), image.mime.left(kMaxContentIdLength)),
        };
    }
    if (image.bytes.size() > kMaxInlineImageBytes) {
        return {.fit = ImageFit::TooLarge, .reason = {}};
    }
    QBuffer buffer;
    buffer.setData(image.bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    if (reader.format() != QByteArray(format->format)) {
        return {
            .fit = ImageFit::LeftOut,
            .reason = QStringLiteral("The image %1 says it is %2 but its bytes are not; it "
                                     "was left out.")
                          .arg(id.left(kMaxContentIdLength), QLatin1String(format->mime)),
        };
    }
    const QSize size = reader.size();
    if (!size.isValid() || qint64{size.width()} * size.height() > kMaxInlineImagePixels) {
        return {.fit = ImageFit::TooLarge, .reason = {}};
    }
    return {.fit = ImageFit::Fits, .reason = {}};
}

QString dataUri(const WebHostImage& image) {
    return QStringLiteral("data:") + image.mime.toLower() + QStringLiteral(";base64,") +
           QString::fromLatin1(image.bytes.toBase64());
}

/// One inlined image: its normalized id and data: URI.
struct InlinedImage {
    QString id;
    QString uri;
};

/// Every carried image as a data: URI, in order, or nullopt when the images pass a cap. The first
/// image of one Content-ID wins; a later copy is left out and named.
std::optional<QList<InlinedImage>> inlineImages(const WebHostContent& content,
                                                QStringList* left_out) {
    QList<InlinedImage> inlined;
    QList<QString> seen;
    qsizetype total = 0;
    for (const WebHostImage& image : content.images) {
        const QString id = normalizedContentId(image.cid);
        const bool again = std::ranges::any_of(seen, [&id](const QString& earlier) {
            return sameContentId(earlier, id);
        });
        if (again) {
            left_out->append(
                QStringLiteral("The email carries the image %1 twice; the second copy was left "
                               "out.")
                    .arg(id.left(kMaxContentIdLength)));
            continue;
        }
        seen.append(id);
        const ImageVerdict verdict = inspectInlineImage(id, image);
        total += image.bytes.size();
        if (verdict.fit == ImageFit::TooLarge || total > kMaxInlineImagesBytes) {
            return std::nullopt;
        }
        if (verdict.fit == ImageFit::LeftOut) {
            left_out->append(verdict.reason);
            continue;
        }
        inlined.append({.id = id, .uri = dataUri(image)});
    }
    return inlined;
}

/// @p html with each cid: reference replaced by the data: URI of the image it names, or by an
/// empty data: URI when no inlined image matches.
QString inlineCidReferences(const QString& html, const QList<InlinedImage>& images) {
    QString out;
    out.reserve(html.size());
    qsizetype done = 0;
    auto references = referencePattern().globalMatch(html);
    while (references.hasNext()) {
        const auto reference = references.next();
        const qsizetype scheme_at = reference.capturedStart(kContentIdGroup) -
                                    QLatin1String(kCidPrefix).size();
        out += QStringView(html).mid(done, scheme_at - done);
        const QString reference_text = QLatin1String(kCidPrefix) +
                                       reference.captured(kContentIdGroup);
        const auto image = std::ranges::find_if(images, [&reference_text](const auto& each) {
            return contentIdMatches(reference_text, each.id);
        });
        out += image != images.end() ? image->uri : QString::fromLatin1(kEmptyDataUri);
        done = reference.capturedEnd(kContentIdGroup);
    }
    out += QStringView(html).mid(done);
    return out;
}

QUrl dataDocumentUrl(const QByteArray& document) {
    return {QLatin1String(kDataDocumentPrefix) + QString::fromLatin1(document.toBase64())};
}

}  // namespace

QString normalizedContentId(const QString& cid) {
    QString id = cid.trimmed();
    if (id.startsWith(QLatin1String(kCidPrefix), Qt::CaseInsensitive)) {
        id = id.mid(QLatin1String(kCidPrefix).size());
    }
    constexpr qsizetype kBracketPair = 2;
    if (id.size() >= kBracketPair && id.startsWith(QLatin1Char('<')) &&
        id.endsWith(QLatin1Char('>'))) {
        id = id.sliced(1, id.size() - kBracketPair);
    }
    return id;
}

bool contentIdMatches(const QString& reference, const QString& cid) {
    const QString id = normalizedContentId(cid);
    return !id.isEmpty() && sameContentId(decodedReference(reference), id);
}

QStringList referencedContentIds(const QString& html) {
    QStringList ids;
    auto references = referencePattern().globalMatch(html.left(kMaxContentHtmlChars));
    while (references.hasNext()) {
        const QString id = decodedReference(references.next().captured(kContentIdGroup));
        const bool known = std::ranges::any_of(ids, [&id](const QString& earlier) {
            return sameContentId(earlier, id);
        });
        if (!known) {
            ids.append(id);
        }
    }
    return ids;
}

namespace {

/// The scroll bars of S.A.K.'s own pages, in the light colors an email is shown in.
QByteArray lightScrollBarStyle() {
    const ui::ThemePaletteSpec& light = ui::kLightPaletteSpec;
    return QString::fromLatin1(kContentScrollBarStyle)
        .arg(QLatin1String(light.disabled),
             QLatin1String(light.border),
             QLatin1String(light.highlight),
             QLatin1String(kPageScrollBarRules))
        .toUtf8();
}

}  // namespace

QByteArray contentDocumentHead() {
    // The CSP meta element FIRST: a later meta CSP the content might carry can only add
    // restrictions, never lift these (and the sanitizer drops every meta anyway).
    return QByteArray(kDocumentOpen) + cspMetaElement(untrustedCsp()) +
           QByteArray(kLightColorScheme) + lightScrollBarStyle() + QByteArray(kDocumentBody);
}

QString contentAsText(const QString& html) {
    // Past kMaxContentHtmlChars nothing more is read: the text is cut far shorter anyway.
    return sak::html::htmlAsText(QStringView(html).left(kMaxContentHtmlChars))
        .left(kMaxTextOnlyChars);
}

QByteArray textOnlyDocument(const WebHostContent& content) {
    // The mail's own text part when it has one; else the html reduced to text.
    const QString text = content.plain_text.trimmed().isEmpty()
                             ? contentAsText(content.html)
                             : content.plain_text.trimmed().left(kMaxTextOnlyChars);
    return contentDocumentHead() + QByteArray(kTextOnlyNoticeOpen) +
           QString::fromLatin1(kImagesTooLargeNotice).toHtmlEscaped().toUtf8() +
           QByteArray(kTextOnlyNoticeClose) + QByteArray(kTextOnlyBodyOpen) +
           text.toHtmlEscaped().toUtf8() + QByteArray(kTextOnlyBodyClose);
}

std::expected<InlineContent, QString> inlineContentDocument(const WebHostContent& content) {
    if (content.images.size() > kMaxContentImages) {
        return std::unexpected(QStringLiteral("The email carries %1 images; the limit is %2.")
                                   .arg(content.images.size())
                                   .arg(kMaxContentImages));
    }
    InlineContent shown;
    const auto images = inlineImages(content, &shown.left_out);
    if (images.has_value()) {
        const QByteArray document =
            contentDocumentHead() +
            inlineCidReferences(sanitizeContentHtml(content.html), *images).toUtf8();
        shown.url = dataDocumentUrl(document);
        if (shown.url.toString(QUrl::FullyEncoded).size() <= kMaxDataDocumentUrlChars) {
            return shown;
        }
    }
    // Over the caps: never refused, shown as text with the notice, nothing opened elsewhere.
    shown.text_only = true;
    shown.left_out = QStringList{QString::fromLatin1(kImagesTooLargeNotice)};
    shown.url = dataDocumentUrl(textOnlyDocument(content));
    return shown;
}

}  // namespace sak::web_host
