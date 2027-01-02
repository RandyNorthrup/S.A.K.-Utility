// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_preview_content.cpp
/// @brief The Email Inspector preview's own decisions: what the UNTRUSTED view is handed, what
///        the text pane says, and which clicked link may be opened.

#include "sak/email_preview_content.h"

#include "sak/color_constants.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/pst_recurrence.h"
#include "sak/style_constants.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QImageReader>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>

namespace sak::email_preview {

namespace {

constexpr int kTaskStatusCount = 5;
/// The capture groups of kImgSrc: the attribute and its '=', the quote, the address.
constexpr int kSrcPrefixGroup = 1;
constexpr int kSrcQuoteGroup = 2;
constexpr int kSrcValueGroup = 3;

/// `src="..."` or `src='...'`: the one matcher the preview has used for image addresses (moved
/// here from the panel with its callers, not a second dialect).
const QRegularExpression& imgSrcPattern() {
    static const QRegularExpression kImgSrc(QStringLiteral(R"((src\s*=\s*)(["'])([^"']+)\2)"),
                                            QRegularExpression::CaseInsensitiveOption);
    return kImgSrc;
}

QString boundedBody(const QString& body_html) {
    if (body_html.size() <= kMaxBodyChars) {
        return body_html;
    }
    return body_html.left(kMaxBodyChars) + QStringLiteral("<p>[preview truncated]</p>");
}

/// With the Images switch on, each fetched remote image's src names its cid:sak-remote-<n>, and
/// its bytes join the images under that id, so the web host's caps and type checks apply to it
/// exactly as to an image the message carries. The page itself still fetches nothing.
QString pointRemoteImagesAtCids(const QString& html,
                                const QHash<QString, QByteArray>& remote_images,
                                QList<WebHostImage>& images) {
    QHash<QString, QString> id_for_url;
    QString out;
    out.reserve(html.size());
    qsizetype pos = 0;
    auto it = imgSrcPattern().globalMatch(html);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        const QString url = normalizedRemoteImageSrc(match.captured(kSrcValueGroup).trimmed());
        const QByteArray bytes = remote_images.value(url);
        if (url.isEmpty() || bytes.isEmpty()) {
            continue;
        }
        out.append(html.mid(pos, match.capturedStart() - pos));
        pos = match.capturedEnd();
        QString id = id_for_url.value(url);
        if (id.isEmpty()) {
            id = QLatin1String(kRemoteImageIdPrefix) + QString::number(id_for_url.size() + 1);
            id_for_url.insert(url, id);
            images.append({.cid = id, .mime = sniffImageMime(bytes), .bytes = bytes});
        }
        const QString quote = match.captured(kSrcQuoteGroup);
        out.append(match.captured(kSrcPrefixGroup) + quote + QStringLiteral("cid:") + id + quote);
    }
    out.append(html.mid(pos));
    return out;
}

/// The carried images @p html names by cid:, matched by the web host's own rule (RFC 2392), each
/// with the type its bytes read as.
QList<WebHostImage> referencedCarriedImages(const QString& html,
                                            const QHash<QString, QByteArray>& cid_images) {
    const auto references = web_host::referencedContentIds(html);
    QList<WebHostImage> images;
    for (auto it = cid_images.cbegin(); it != cid_images.cend(); ++it) {
        const QString& content_id = it.key();
        const bool referenced =
            std::ranges::any_of(references, [&content_id](const QString& reference) {
                return web_host::contentIdMatches(reference, content_id);
            });
        if (referenced) {
            images.append(
                {.cid = content_id, .mime = sniffImageMime(it.value()), .bytes = it.value()});
        }
    }
    return images;
}

QString headingHtml(const QString& subject) {
    // The canvas is white in both themes (WEB_HOST_PLAN R4), so the header takes the light
    // tokens themselves, never the live palette.
    return QString::fromLatin1(ui::kHtmlDetailHeading2Open)
        .arg(ui::kHtmlDetailPaddingPx)
        .arg(QString::fromLatin1(ui::kColorTextHeading))
        .arg(subject.toHtmlEscaped());
}

QString ruleHtml() {
    return QString::fromLatin1(ui::kHtmlHorizontalRule)
        .arg(ui::kCssBorderWidthDefaultPx)
        .arg(QString::fromLatin1(ui::kColorBorderDefault));
}

QString fieldHtml(const QString& label, const QString& value) {
    return QStringLiteral("<p><b>%1:</b> %2</p>").arg(label.toHtmlEscaped(), value.toHtmlEscaped());
}

QString journalDatesHtml(const PstItemDetail& detail) {
    if (detail.is_all_day && detail.start_time.isValid()) {
        return fieldHtml(QStringLiteral("Date"),
                         QStringLiteral("%1 (all day)")
                             .arg(pst::allDayDate(detail.time_zone, detail.start_time)
                                      .toString(Qt::RFC2822Date)));
    }
    QString html;
    if (detail.start_time.isValid()) {
        html += fieldHtml(QStringLiteral("Start"), detail.start_time.toString(Qt::RFC2822Date));
    }
    if (detail.end_time.isValid()) {
        html += fieldHtml(QStringLiteral("End"), detail.end_time.toString(Qt::RFC2822Date));
    }
    return html;
}

QString hostOf(const QString& ace_host) {
    const QString decoded = QUrl::fromAce(ace_host.toLatin1(),
                                          QUrl::AceProcessingOption::IgnoreIDNWhitelist);
    if (decoded.isEmpty() || decoded == ace_host) {
        return ace_host;
    }
    return QStringLiteral("%1  (%2)").arg(decoded, ace_host);
}

/// The host line of a mailto: link: each address's domain, decoded and in punycode.
QString mailHostLine(const QUrl& url) {
    QStringList hosts;
    const QStringList addresses = url.path(QUrl::FullyDecoded).split(QLatin1Char(','));
    for (const QString& address : addresses) {
        const qsizetype at = address.lastIndexOf(QLatin1Char('@'));
        if (at < 0) {
            continue;
        }
        const QByteArray ace = QUrl::toAce(address.mid(at + 1).trimmed());
        if (!ace.isEmpty()) {
            hosts.append(hostOf(QString::fromLatin1(ace)));
        }
    }
    return hosts.join(QStringLiteral(", "));
}

}  // namespace

bool usesWebView(const PreviewInput& input) {
    return input.show_html && !input.body_html.isEmpty();
}

WebHostContent buildContent(const PreviewInput& input) {
    WebHostContent content;
    // The body as written: the web host cleans it with its tag scanner inside its one document,
    // behind the CSP meta first, JavaScript off and the one-shot allowance.
    QString body = boundedBody(input.body_html);
    if (input.show_images) {
        body = pointRemoteImagesAtCids(body, input.remote_images, content.images);
    }
    content.html = input.header_html + body;
    content.images += referencedCarriedImages(content.html, input.cid_images);
    content.plain_text = input.body_plain;
    return content;
}

namespace {

QString headerText(const PreviewInput& input) {
    if (input.header_html.isEmpty()) {
        return {};
    }
    return web_host::contentAsText(input.header_html).trimmed() + QStringLiteral("\n\n");
}

}  // namespace

QString previewText(const PreviewInput& input) {
    if (!input.body_plain.isEmpty()) {
        return headerText(input) + input.body_plain;
    }
    return headerText(input) + web_host::contentAsText(boundedBody(input.body_html));
}

QString switchedOffText(const PreviewInput& input) {
    if (input.header_html.isEmpty() && input.body_plain.isEmpty()) {
        return {};
    }
    return headerText(input) + input.body_plain;
}

QString hostCardHtml(const PreviewInput& input) {
    QString html = input.header_html;
    if (!input.body_plain.isEmpty()) {
        html += QString::fromLatin1(ui::kHtmlPreWrap).arg(input.body_plain.toHtmlEscaped());
    }
    return html;
}

QString leftOutNotice(int count) {
    if (count <= 0) {
        return {};
    }
    return count == 1 ? QCoreApplication::translate("EmailPreview", "1 image could not be shown")
                      : QCoreApplication::translate("EmailPreview", "%1 images could not be shown")
                            .arg(count);
}

QString normalizedRemoteImageSrc(const QString& raw) {
    const QString lower = raw.toLower();
    if (lower.startsWith(QStringLiteral("//"))) {
        return QStringLiteral("https:") + raw;
    }
    if (lower.startsWith(QStringLiteral("http://")) ||
        lower.startsWith(QStringLiteral("https://"))) {
        return raw;
    }
    return {};
}

QStringList remoteImageSources(const QString& html) {
    QStringList sources;
    auto it = imgSrcPattern().globalMatch(html);
    while (it.hasNext()) {
        const QString src = normalizedRemoteImageSrc(it.next().captured(kSrcValueGroup).trimmed());
        if (!src.isEmpty() && !sources.contains(src)) {
            sources.append(src);
        }
    }
    return sources;
}

bool isPreviewImageType(const QString& mime) {
    // The web host's (b) list (WEB_HOST_PLAN W-D11); svg can carry script and is never one.
    static const QSet<QString> kAllowed = {
        QStringLiteral("image/png"),
        QStringLiteral("image/jpeg"),
        QStringLiteral("image/gif"),
        QStringLiteral("image/webp"),
        QStringLiteral("image/bmp"),
    };
    return kAllowed.contains(mime);
}

QString sniffImageMime(const QByteArray& bytes) {
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QByteArray format = QImageReader::imageFormat(&buffer).toLower();
    if (format.isEmpty()) {
        return {};
    }
    if (format == "jpg" || format == "jpeg") {
        return QStringLiteral("image/jpeg");
    }
    return QStringLiteral("image/") + QString::fromLatin1(format);
}

QString taskHeaderHtml(const PstItemDetail& detail) {
    static const std::array<const char*, kTaskStatusCount> kTaskStatus = {
        "Not Started",
        "In Progress",
        "Complete",
        "Waiting",
        "Deferred",
    };
    QString html = headingHtml(detail.subject);
    if (detail.task_status >= 0 && detail.task_status < kTaskStatusCount) {
        html += fieldHtml(
            QStringLiteral("Status"),
            QStringLiteral("%1 (%2%)")
                .arg(QLatin1String(kTaskStatus.at(static_cast<std::size_t>(detail.task_status))))
                .arg(static_cast<int>(detail.task_percent_complete * kPercentMax)));
    }
    if (detail.task_due_date.isValid()) {
        html += fieldHtml(QStringLiteral("Due"), detail.task_due_date.toString(Qt::RFC2822Date));
    }
    if (detail.task_start_date.isValid()) {
        html += fieldHtml(QStringLiteral("Start"),
                          detail.task_start_date.toString(Qt::RFC2822Date));
    }
    return html + ruleHtml() + QStringLiteral("</div>");
}

QString journalHeaderHtml(const PstItemDetail& detail) {
    QString html = headingHtml(detail.subject);
    if (!detail.journal_type.isEmpty()) {
        html += fieldHtml(QStringLiteral("Type"), detail.journal_type);
    }
    html += journalDatesHtml(detail);
    if (detail.journal_duration_minutes > 0) {
        html += fieldHtml(QStringLiteral("Duration"),
                          countOf(detail.journal_duration_minutes,
                                  QStringLiteral("minute"),
                                  QStringLiteral("minutes")));
    }
    return html + ruleHtml() + QStringLiteral("</div>");
}

PreviewInput inputFor(const PstItemDetail& detail,
                      const QHash<QString, QByteArray>& cid_images,
                      const QHash<QString, QByteArray>& remote_images,
                      bool show_html,
                      bool show_images) {
    PreviewInput input;
    if (detail.item_type == EmailItemType::Task) {
        input.header_html = taskHeaderHtml(detail);
    } else if (detail.item_type == EmailItemType::JournalEntry) {
        input.header_html = journalHeaderHtml(detail);
    }
    input.body_html = detail.body_html;
    input.body_plain = detail.body_plain;
    input.cid_images = cid_images;
    input.remote_images = remote_images;  // used only while show_images (buildContent)
    // A task or a journal entry shows its HTML body whatever the HTML switch says, as it always
    // has; the switch is a message's.
    input.show_html = show_html || !input.header_html.isEmpty();
    input.show_images = show_images;
    return input;
}

LinkVerdict judgeLink(const QUrl& url) {
    LinkVerdict verdict;
    verdict.url = url;
    verdict.shown_url = url.toString(QUrl::FullyEncoded);
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        if (url.host().isEmpty()) {
            verdict.reason = QCoreApplication::translate(
                "EmailPreview", "This link names no web site, so it was not opened.");
            return verdict;
        }
        verdict.action = LinkAction::AskToOpen;
        verdict.host_line = hostOf(QString::fromLatin1(QUrl::toAce(url.host())));
        return verdict;
    }
    if (scheme == QLatin1String("mailto")) {
        verdict.action = LinkAction::AskToOpen;
        verdict.host_line = mailHostLine(url);
        return verdict;
    }
    verdict.reason =
        scheme.isEmpty()
            ? QCoreApplication::translate("EmailPreview",
                                          "S.A.K. opens only web and mail links. This link has no "
                                          "address type, so it was not opened.")
            : QCoreApplication::translate("EmailPreview",
                                          "S.A.K. opens only web and mail links. This link is a "
                                          "\"%1:\" link, so it was not opened.")
                  .arg(scheme);
    return verdict;
}

QString linkQuestion(const LinkVerdict& verdict) {
    const bool is_mail = verdict.url.scheme().compare(QLatin1String("mailto"),
                                                      Qt::CaseInsensitive) == 0;
    QString text = is_mail
                       ? QCoreApplication::translate("EmailPreview",
                                                     "Open this mail link in your mail program?")
                       : QCoreApplication::translate("EmailPreview",
                                                     "Open this link in your web browser?");
    text += QStringLiteral("\n\n") + verdict.shown_url;
    if (!verdict.host_line.isEmpty()) {
        text += QStringLiteral("\n\n") +
                (is_mail ? QCoreApplication::translate("EmailPreview", "Mail domain %1")
                         : QCoreApplication::translate("EmailPreview", "Web site %1"))
                    .arg(verdict.host_line);
    }
    return text;
}

}  // namespace sak::email_preview
