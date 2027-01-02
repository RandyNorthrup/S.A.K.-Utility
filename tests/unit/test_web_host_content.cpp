// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_content.cpp
/// @brief UNTRUSTED content, with no Chromium loaded (W-D11): the shared tag scanner read to the
///        content cap (its own table and property check are test_html_scanner), the document's
///        head (the CSP meta first), the RFC 2392 cid: matcher the consumer filters with, the
///        images inlined (allowed types only, the first of one Content-ID), the caps and the
///        text-only rendering, and the UTF-8 document URL.

#include "sak/html_scanner.h"
#include "sak/web_host_policy.h"

#include <QBuffer>
#include <QImage>
#include <QtTest/QtTest>

#include <array>

using namespace sak;
using namespace sak::web_host;

namespace {

constexpr auto kDocumentPrefix = "data:text/html;charset=utf-8;base64,";

/// An image of @p width x @p height (one bit per pixel, so a large one stays a small file).
QByteArray imageBytes(int width, int height, const char* format) {
    QImage image(width, height, QImage::Format_Mono);
    image.fill(0);
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, format);
    return buffer.data();
}

/// The document a data:text/html;charset=utf-8;base64, URL carries, as text.
QString documentOf(const QUrl& url) {
    const QString text = url.toString(QUrl::FullyEncoded);
    return QString::fromUtf8(
        QByteArray::fromBase64(text.mid(text.indexOf(QLatin1Char(',')) + 1).toLatin1()));
}

WebHostImage image(const QString& cid, const QString& mime, const QByteArray& bytes) {
    return {.cid = cid, .mime = mime, .bytes = bytes};
}

QString pngUri(const QByteArray& png) {
    return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
}

}  // namespace

class WebHostContentTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sanitizer_isTheSharedScannerReadToTheCap();
    void links_keepWebAndMailAndRewriteTheRest();
    void links_placeholderCarriesTheLinkBack();
    void documentHead_putsTheCspFirst();
    void contentIds_matchAsRfc2392Says();
    void contentIds_referencedInOrderOnce();
    void inlineContent_inlinesCarriedImages();
    void inlineContent_leavesOutWhatIsNotAnAllowedImage();
    void inlineContent_firstOfOneContentIdWins();
    void inlineContent_overCapsIsTextOnlyNotRefused();
    void inlineContent_refusesTooManyImages();
    void inlineContent_isUtf8WithItsCharsetInTheUrl();
    void textOnly_isSafeTextAndPrefersThePlainPart();
};

void WebHostContentTest::sanitizer_isTheSharedScannerReadToTheCap() {
    const QString html =
        QStringLiteral("<p onclick=x>Hi</p><script>steal()</script><img src=cid:a>");
    QCOMPARE(sanitizeContentHtml(html), sak::html::sanitizeHtml(html));
    QCOMPARE(sanitizeContentHtml(html), QStringLiteral("<p>Hi</p><img src=\"cid:a\">"));
    // Read no further than the cut.
    const QString longer = QString(kMaxContentHtmlChars + 10, QLatin1Char('x'));
    QCOMPARE(sanitizeContentHtml(longer).size(), kMaxContentHtmlChars);
}

void WebHostContentTest::links_keepWebAndMailAndRewriteTheRest() {
    const auto placeholder = [](const char* link) {
        return QLatin1String(kRefusedLinkScheme) + QLatin1Char(':') +
               QString::fromLatin1(QByteArray(link).toBase64(QByteArray::Base64UrlEncoding |
                                                             QByteArray::OmitTrailingEquals));
    };
    // Kept as written: web and mail addresses (any case) and the document itself.
    for (const char* kept : {"https://example.com/a?b=1",
                             "http://example.com",
                             "HTTPS://EXAMPLE.COM",
                             "mailto:someone@example.com",
                             " \thttps://example.com ",
                             "#section",
                             ""}) {
        QVERIFY2(!refusedLinkPlaceholder(QString::fromUtf8(kept)).has_value(), kept);
    }
    struct Row {
        const char* link;    ///< as a browser reads the value
        const char* parsed;  ///< what the placeholder carries
    };
    const auto rows = std::to_array<Row>({
        {.link = "javascript:alert(1)", .parsed = "javascript:alert(1)"},
        {.link = " JaVaScript:alert(1)", .parsed = "JaVaScript:alert(1)"},
        {.link = "java\tscript:alert(1)", .parsed = "javascript:alert(1)"},
        {.link = "\x01\x1F java\r\nscript:x\x7F", .parsed = "javascript:x\x7F"},
        {.link = "vbscript:msgbox", .parsed = "vbscript:msgbox"},
        {.link = "data:text/html,<p>x</p>", .parsed = "data:text/html,<p>x</p>"},
        {.link = "file:///C:/Windows/win.ini", .parsed = "file:///C:/Windows/win.ini"},
        {.link = "about:blank", .parsed = "about:blank"},
        {.link = "blob:https://example.com/1", .parsed = "blob:https://example.com/1"},
        {.link = "ms-settings:privacy", .parsed = "ms-settings:privacy"},
        {.link = "\\\\host\\share", .parsed = "\\\\host\\share"},
        {.link = "page.html", .parsed = "page.html"},
        {.link = "//evil.example/x", .parsed = "//evil.example/x"},
        {.link = "https", .parsed = "https"},
        {.link = "httpx://example.com", .parsed = "httpx://example.com"},
        {.link = "sak-refused:aHR0cHM6Ly9ldmls", .parsed = "sak-refused:aHR0cHM6Ly9ldmls"},
    });
    for (const Row& row : rows) {
        const auto written = refusedLinkPlaceholder(QString::fromUtf8(row.link));
        QVERIFY2(written.has_value(), row.link);
        QCOMPARE(*written, placeholder(row.parsed));
    }

    // In content: decided after the character references are decoded; every element that
    // carries a link; the form's target and a base are dropped by the scanner.
    const QString html = QStringLiteral(
        "<a href=\" JaVaScript:a()\">1</a><a href=\"jav&#x61;script:b()\">2</a>"
        "<a href=\"java&#9;script:c()\">3</a><area href=\"file:///c:/x\">"
        "<svg><a xlink:href=\"data:text/html,x\">4</a></svg><a href=\"#top\">5</a>"
        "<a href=\"mailto:a@example.com\">6</a><form action=\"https://evil.example/\"></form>"
        "<base href=\"https://evil.example/\">");
    const QString written = sanitizeContentHtml(html);
    for (const char* link : {"JaVaScript:a()",
                             "javascript:b()",
                             "javascript:c()",
                             "file:///c:/x",
                             "data:text/html,x"}) {
        QVERIFY2(written.contains(placeholder(link)),
                 qPrintable(QString::fromUtf8(link) + QLatin1Char(' ') + written));
    }
    for (const char* gone : {"script:", "file:", "data:", "evil.example", "<base"}) {
        QVERIFY2(!written.contains(QLatin1String(gone), Qt::CaseInsensitive),
                 qPrintable(QString::fromUtf8(gone) + QLatin1Char(' ') + written));
    }
    QVERIFY2(written.contains(QStringLiteral("<a href=\"#top\">5</a>")), qPrintable(written));
    QVERIFY2(written.contains(QStringLiteral("<a href=\"mailto:a@example.com\">6</a>")),
             qPrintable(written));
    QVERIFY2(written.contains(QStringLiteral("<form></form>")), qPrintable(written));
}

void WebHostContentTest::links_placeholderCarriesTheLinkBack() {
    for (const char* link : {"file:///C:/Windows/win.ini",
                             "javascript:alert('x')",
                             "\\\\host\\share",
                             "ms-settings:",
                             "caf\xC3\xA9.html"}) {
        const QString original = QString::fromUtf8(link);
        const QUrl url(refusedLinkPlaceholder(original).value());
        QCOMPARE(url.scheme(), QLatin1String(kRefusedLinkScheme));
        QCOMPARE(refusedLinkOriginal(url), std::optional<QString>(original));
    }
    // Anything that is not exactly what the content builder writes reads back as nothing.
    for (const char* url : {"sak-refused:",
                            "sak-refused:aHR0cHM6Ly9ldmls=",
                            "sak-refused:aHR0cHM6Ly9ldmls?x",
                            "sak-refused:aHR0cHM6Ly9ldmls#x",
                            "sak-refused:a+b/",
                            "sak-refused://host/aHR0cA",
                            "sak-refused:_w",
                            // "QR" decodes to "A" too, but only "QQ" is how "A" is written.
                            "sak-refused:QR",
                            "https://example.com/aHR0cA"}) {
        QVERIFY2(!refusedLinkOriginal(QUrl(QLatin1String(url))).has_value(), url);
    }
}

void WebHostContentTest::documentHead_putsTheCspFirst() {
    const QByteArray head = contentDocumentHead();
    const QByteArray open = QByteArray("<!DOCTYPE html><html><head>") +
                            cspMetaElement(untrustedCsp()) +
                            QByteArray("<meta name=\"color-scheme\" content=\"light\"><style>");
    const QByteArray close("</style></head><body>");
    QVERIFY2(head.startsWith(open), head.constData());
    QVERIFY2(head.endsWith(close), head.constData());
    // The style is S.A.K.'s scroll bars and nothing that loads or that another tag could end.
    const QByteArray style = head.mid(open.size(), head.size() - open.size() - close.size());
    QVERIFY2(style.contains("::-webkit-scrollbar-button { display: none; }"), style.constData());
    for (const char* refused : {"<", "url(", "@import", "%1", "%2", "%3", "%4"}) {
        QVERIFY2(!style.contains(refused), style.constData());
    }
    // A meta CSP or refresh in the content never reaches the document: the host's is the only
    // one, and it comes first.
    WebHostContent content;
    content.html = QStringLiteral(
        "<head><meta http-equiv=\"Content-Security-Policy\" content=\"default-src *\">"
        "<meta http-equiv=\"refresh\" content=\"0;url=https://x\"></head><p>body</p>");
    const QString document = documentOf(inlineContentDocument(content)->url);
    QVERIFY(document.startsWith(QString::fromUtf8(head)));
    QCOMPARE(document.count(QStringLiteral("Content-Security-Policy")), 1);
    QVERIFY(!document.contains(QStringLiteral("refresh")));
    QVERIFY(document.contains(QStringLiteral("<p>body</p>")));
}

void WebHostContentTest::contentIds_matchAsRfc2392Says() {
    struct Row {
        const char* reference;
        const char* cid;
        bool matches;
    };
    const auto rows = std::to_array<Row>({
        {.reference = "cid:a@x", .cid = "a@x", .matches = true},
        {.reference = "CID:a@X", .cid = "<a@x>", .matches = true},
        {.reference = "cid:a@x", .cid = "cid:a@x", .matches = true},
        {.reference = "cid:A@x", .cid = "a@x", .matches = false},
        {.reference = "cid:a%40b@x", .cid = "a@b@x", .matches = true},
        {.reference = "cid:pct%25id", .cid = "pct%id", .matches = true},
        {.reference = "cid:abc", .cid = "abc", .matches = true},
        {.reference = "cid:abc", .cid = "ABC", .matches = false},
        {.reference = "cid:a@x", .cid = "a", .matches = false},
        {.reference = "cid:", .cid = "", .matches = false},
        {.reference = "cid:", .cid = "<>", .matches = false},
    });
    for (const Row& row : rows) {
        QVERIFY2(contentIdMatches(QLatin1String(row.reference), QLatin1String(row.cid)) ==
                     row.matches,
                 row.reference);
    }
    QCOMPARE(normalizedContentId(QStringLiteral(" <Part1.ab@Example.com> ")),
             QStringLiteral("Part1.ab@Example.com"));
}

void WebHostContentTest::contentIds_referencedInOrderOnce() {
    const QString html = QStringLiteral(
        "<img src=\"cid:a@x\"><td background='cid:b'><div style=\"background: url(cid:a@X)\">"
        "<img SRC=cid:c%40d@y><p>cid:not-a-reference</p>");
    QCOMPARE(referencedContentIds(html),
             (QStringList{QStringLiteral("a@x"), QStringLiteral("b"), QStringLiteral("c@d@y")}));
}

void WebHostContentTest::inlineContent_inlinesCarriedImages() {
    const QByteArray png = imageBytes(2, 2, "PNG");
    WebHostContent content;
    content.html = QStringLiteral(
        "<img src=\"cid:a@x\"><img src='cid:missing'><div style=\"background: "
        "url(CID:pct%25id)\">");
    content.images = {image(QStringLiteral("<a@X>"), QStringLiteral("image/PNG"), png),
                      image(QStringLiteral("cid:pct%id"), QStringLiteral("image/png"), png)};
    const auto shown = inlineContentDocument(content);
    QVERIFY2(shown.has_value(), shown.has_value() ? "" : qPrintable(shown.error()));
    QVERIFY(!shown->text_only);
    QVERIFY(shown->left_out.isEmpty());
    QVERIFY(shown->url.toString(QUrl::FullyEncoded).startsWith(QLatin1String(kDocumentPrefix)));
    const QString document = documentOf(shown->url);
    QVERIFY(document.startsWith(QString::fromUtf8(contentDocumentHead())));
    QVERIFY(document.contains(QStringLiteral("<img src=\"") + pngUri(png) + QStringLiteral("\">")));
    QVERIFY(document.contains(QStringLiteral("<img src=\"data:,\">")));
    QVERIFY(document.contains(QStringLiteral("url(") + pngUri(png) + QStringLiteral(")")));
    QVERIFY(!document.contains(QStringLiteral("cid:")));
    QVERIFY(!document.contains(QLatin1String(kImagesTooLargeNotice)));
}

void WebHostContentTest::inlineContent_leavesOutWhatIsNotAnAllowedImage() {
    WebHostContent content;
    content.html =
        QStringLiteral("<img src=\"cid:svg\"><img src=\"cid:fake\"><img src=\"cid:mislabelled\">");
    content.images = {
        image(QStringLiteral("svg"), QStringLiteral("image/svg+xml"), "<svg onload=\"x()\"/>"),
        image(QStringLiteral("fake"), QStringLiteral("image/png"), "not an image at all"),
        image(QStringLiteral("mislabelled"), QStringLiteral("image/gif"), imageBytes(2, 2, "PNG")),
    };
    const auto shown = inlineContentDocument(content);
    QVERIFY2(shown.has_value(), shown.has_value() ? "" : qPrintable(shown.error()));
    QVERIFY(!shown->text_only);
    QCOMPARE(shown->left_out.size(), 3);
    const QString document = documentOf(shown->url);
    QVERIFY(!document.contains(QStringLiteral("data:image")));
    QVERIFY(!document.contains(QStringLiteral("<svg")));
    QCOMPARE(document.count(QStringLiteral("src=\"data:,\"")), 3);
}

void WebHostContentTest::inlineContent_firstOfOneContentIdWins() {
    const QByteArray first = imageBytes(2, 2, "PNG");
    const QByteArray second = imageBytes(3, 3, "PNG");
    WebHostContent content;
    content.html = QStringLiteral("<img src=\"cid:logo@x\">");
    content.images = {image(QStringLiteral("logo@x"), QStringLiteral("image/png"), first),
                      image(QStringLiteral("<logo@X>"), QStringLiteral("image/png"), second)};
    const auto shown = inlineContentDocument(content);
    QVERIFY(shown.has_value());
    QCOMPARE(shown->left_out.size(), 1);
    QVERIFY(shown->left_out.first().contains(QStringLiteral("twice")));
    const QString document = documentOf(shown->url);
    QVERIFY(document.contains(pngUri(first)));
    QVERIFY(!document.contains(pngUri(second)));
}

void WebHostContentTest::inlineContent_overCapsIsTextOnlyNotRefused() {
    const auto textOnly = [](const WebHostContent& content) {
        const auto shown = inlineContentDocument(content);
        if (!shown.has_value() || !shown->text_only ||
            shown->url.toString(QUrl::FullyEncoded).size() > kMaxDataDocumentUrlChars) {
            return false;
        }
        const QString document = documentOf(shown->url);
        return document.startsWith(QString::fromUtf8(contentDocumentHead())) &&
               document.count(QLatin1String(kImagesTooLargeNotice)) == 1 &&
               !document.contains(QStringLiteral("data:image")) &&
               document.contains(QStringLiteral("Dear customer")) &&
               shown->left_out == QStringList{QLatin1String(kImagesTooLargeNotice)};
    };
    WebHostContent base;
    base.html = QStringLiteral("<p>Dear customer</p><img src=\"cid:a\">");

    WebHostContent one_big = base;  // one image over kMaxInlineImageBytes
    one_big.images = {image(QStringLiteral("a"),
                            QStringLiteral("image/png"),
                            QByteArray(kMaxInlineImageBytes + 1, 'x'))};
    QVERIFY(textOnly(one_big));

    WebHostContent many = base;  // each fits, together over kMaxInlineImagesBytes
    constexpr int kParts = 3;
    for (int part = 0; part < kParts; ++part) {
        many.images.append(image(QStringLiteral("p%1").arg(part),
                                 QStringLiteral("image/png"),
                                 QByteArray(kMaxInlineImagesBytes / 2, 'y')));
    }
    QVERIFY(textOnly(many));

    WebHostContent wide = base;  // a small file of more pixels than kMaxInlineImagePixels
    constexpr int kSide = 5000;
    wide.images = {
        image(QStringLiteral("a"), QStringLiteral("image/png"), imageBytes(kSide, kSide, "PNG"))};
    QVERIFY(wide.images.first().bytes.size() < kMaxInlineImageBytes);
    QVERIFY(textOnly(wide));

    WebHostContent long_html = base;  // a document past the longest data: URL
    long_html.html += QString(kMaxDataDocumentUrlChars, QLatin1Char('z'));
    QVERIFY(textOnly(long_html));
}

void WebHostContentTest::inlineContent_refusesTooManyImages() {
    WebHostContent content;
    for (qsizetype index = 0; index <= kMaxContentImages; ++index) {
        content.images.append(
            image(QStringLiteral("i%1").arg(index), QStringLiteral("image/png"), "x"));
    }
    QVERIFY(!inlineContentDocument(content).has_value());
}

void WebHostContentTest::inlineContent_isUtf8WithItsCharsetInTheUrl() {
    // Accented, CJK and emoji text survives: the document is UTF-8 and the URL says so.
    const QString text = QStringLiteral("caf") + QChar(0x00E9) + QChar(0x65E5) + QChar(0x672C) +
                         QString::fromUcs4(std::array<char32_t, 1>{0x1F600}.data(), 1);
    WebHostContent content;
    content.html = QStringLiteral("<p>") + text + QStringLiteral("</p>");
    const auto shown = inlineContentDocument(content);
    QVERIFY(shown.has_value());
    QVERIFY(shown->url.toString(QUrl::FullyEncoded).startsWith(QLatin1String(kDocumentPrefix)));
    QVERIFY(documentOf(shown->url).contains(text));
}

void WebHostContentTest::textOnly_isSafeTextAndPrefersThePlainPart() {
    const QString html = QStringLiteral(
        "<html><head><title>T</title><style>p{}</style></head><body><!-- hidden -->"
        "<p>Hello &amp; <b>welcome</b>&nbsp;&#65;&#x42;&lt;script&gt;</p>"
        "<script>steal()</script><div>Line two<br>Line three</div>"
        "<img src=\"https://tracker.example/p.gif\" onerror=\"x()\"></body></html>");
    QCOMPARE(contentAsText(html),
             QStringLiteral("Hello & welcome AB<script>\nLine two\nLine three"));
    WebHostContent content;
    content.html = html;
    const QString document = QString::fromUtf8(textOnlyDocument(content));
    QVERIFY(document.startsWith(QString::fromUtf8(contentDocumentHead())));
    QCOMPARE(document.count(QLatin1String(kImagesTooLargeNotice)), 1);
    QVERIFY(document.contains(QStringLiteral("Hello &amp; welcome AB&lt;script&gt;")));
    for (const char* gone : {"steal()", "<script", "tracker.example", "onerror", "hidden", "<b>"}) {
        QVERIFY2(!document.contains(QLatin1String(gone)), gone);
    }
    QCOMPARE(contentAsText(QString(kMaxTextOnlyChars + 10, QLatin1Char('w'))).size(),
             kMaxTextOnlyChars);
    // The mail's own text part, when it has one, is what the text-only rendering shows.
    content.plain_text = QStringLiteral("Plain <part> & all");
    const QString plain = QString::fromUtf8(textOnlyDocument(content));
    QVERIFY(plain.contains(QStringLiteral("Plain &lt;part&gt; &amp; all")));
    QVERIFY(!plain.contains(QStringLiteral("Hello")));
}

QTEST_GUILESS_MAIN(WebHostContentTest)
#include "test_web_host_content.moc"
