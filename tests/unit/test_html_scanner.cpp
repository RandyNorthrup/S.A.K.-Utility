// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_html_scanner.cpp
/// @brief The tag scanner for untrusted html (sak_html_scanner, QtCore only): its table, a
///        fixed-seed property check, linear time on adversarial input, and the text reducer.
///
/// The web host's preview and the email tools in sak_core share this scanner; their own caps
/// (the web host reads 2 MiB of an email) are tested where they are applied
/// (test_web_host_content).

#include "sak/html_scanner.h"

#include "../support/html_scanner_invariants.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QtTest/QtTest>

#include <array>

using namespace sak::html;

namespace {

/// The property check's inputs: a fixed seed, so a failure is reproducible.
constexpr quint32 kPropertySeed = 0x5A'4B'1Du;
constexpr int kPropertyInputs = 3000;
constexpr int kMaxPropertyTokens = 60;
/// An adversarial input the size the web host reads (2 MiB of characters) must be cleaned in
/// about linear time: within the budget, where a scanner that went back to each '<' would take
/// hours.
constexpr qsizetype kWebHostReadChars = qsizetype{2} * 1024 * 1024;
#if defined(_DEBUG) || defined(__SANITIZE_ADDRESS__)
/// Debug code under AddressSanitizer runs the scanner about a hundred times slower: the first
/// input alone ('<a x=') went past the budget on 2 MiB (the 0b6286416 nightly), where Release runs
/// this whole suite, all five inputs included, in 200 to 330 ms. There the input is 64 times
/// smaller and the budget the same: a linear scanner stays far inside it, and a quadratic one,
/// 4096 times faster than at full size, is still far past it.
constexpr qsizetype kSlowBuildShrink = 64;
#else
constexpr qsizetype kSlowBuildShrink = 1;
#endif
constexpr qsizetype kAdversarialChars = kWebHostReadChars / kSlowBuildShrink;
constexpr qint64 kLinearBudgetMs = 3000;

/// Html-ish text from tokens the scanner has to get right, in any order.
QString propertyInput(QRandomGenerator& random) {
    static const auto kTokens = std::to_array<const char*>({
        "<",      ">",     "/",      "=",      "\"",   "'",    "`",       " ",
        "\n",     "a",     "x",      "-",      "<!--", "-->",  "<!",      "<?",
        "</",     "/>",    "script", "SCRIPT", "meta", "base", "link",    "iframe",
        "object", "embed", "style",  "img",    "src",  "on",   "onerror", "ONLOAD",
        "href",   "cid:",  "&lt;",   "url(",   "p",    "form", "action",  "formaction",
    });
    QString text;
    const int count = random.bounded(kMaxPropertyTokens + 1);
    for (int index = 0; index < count; ++index) {
        text += QLatin1String(kTokens.at(random.bounded(static_cast<int>(kTokens.size()))));
    }
    return text;
}

}  // namespace

class HtmlScannerTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sanitizer_table();
    void sanitizer_propertiesHoldForEveryInput();
    void sanitizer_isLinearOnAdversarialInput();
    void sanitizer_givesEachLinkToTheRewriter();
    void text_table();
};

void HtmlScannerTest::sanitizer_table() {
    struct Row {
        const char* input;
        const char* output;
    };
    const auto rows = std::to_array<Row>({
        {.input = "<p>Hello</p>", .output = "<p>Hello</p>"},
        {.input = "<P CLASS=x>Hi</P>", .output = "<p class=\"x\">Hi</p>"},
        {.input = "<script>alert(1)</script>after", .output = "after"},
        {.input = "<SCRIPT type=\"x\">a</ScRiPt>b", .output = "b"},
        {.input = "<!-- <script>x</script> -->text", .output = "text"},
        {.input = "a<!-- never closed <script>", .output = "a"},
        {.input = "<img src=x onerror=alert(1)>", .output = "<img src=\"x\">"},
        {.input = "<div onclick = \"x\" ONMOUSEOVER='y' data-on=\"z\">",
         .output = "<div data-on=\"z\">"},
        {.input = "<img src=\"a=b\" title='q\"x'>",
         .output = "<img src=\"a&#61;b\" title=\"q&quot;x\">"},
        {.input = "<a b=`x`>", .output = "<a b=\"&#96;x&#96;\">"},
        {.input = "<meta http-equiv=\"refresh\" content=\"0;url=https://x\">ok", .output = "ok"},
        {.input = "<META HTTP-EQUIV=refresh content=0>ok", .output = "ok"},
        {.input = "<meta http-equiv=\"refresh<p>x</p>",
         .output = "&lt;meta http-equiv=\"refresh&lt;p>x&lt;/p>"},
        {.input = "a<base href=\"https://evil/\"", .output = "a&lt;base href=\"https://evil/\""},
        {.input = "<base href=x>t", .output = "t"},
        {.input = "<link rel=stylesheet href=x><iframe src=x></iframe><object data=x></object>"
                  "<embed src=x></IFRAME>",
         .output = ""},
        {.input = "a < b and c<3", .output = "a &lt; b and c&lt;3"},
        {.input = "<a href=\"https://example.com/?a=1&amp;b=2\">x</a>",
         .output = "<a href=\"https://example.com/?a&#61;1&amp;b&#61;2\">x</a>"},
        {.input = "<br/><br /><br>", .output = "<br /><br /><br>"},
        {.input = "<style>p{color:red}</style>", .output = "<style>p{color:red}</style>"},
        {.input = "<style>x<y</style>", .output = "<style>x\\3C y</style>"},
        {.input = "<!DOCTYPE html><html><body>t</body></html>",
         .output = "<html><body>t</body></html>"},
        {.input = "<?xml version=\"1.0\"?>t", .output = "t"},
        {.input = "<scr<script>ipt>alert(1)</script>", .output = "<scr>ipt>alert(1)"},
        {.input = "<img src=\"cid:a@x\">", .output = "<img src=\"cid:a@x\">"},
        {.input = "</>x</ y>", .output = "&lt;/>x&lt;/ y>"},
        {.input = "<p \"x\"=1 a/b>", .output = "<p a b>"},
        // A form posts nowhere: its target attributes are dropped (CSP form-action 'none' too).
        {.input = "<form action=\"https://evil.example/post\" method=post><button "
                  "formaction=https://evil.example/b>go</button></form>",
         .output = "<form method=\"post\"><button>go</button></form>"},
        {.input = "<FORM ACTION='x' FormAction=y>", .output = "<form>"},
    });
    for (const Row& row : rows) {
        QCOMPARE(sanitizeHtml(QString::fromUtf8(row.input)), QString::fromUtf8(row.output));
    }
}

void HtmlScannerTest::sanitizer_propertiesHoldForEveryInput() {
    QRandomGenerator random(kPropertySeed);
    for (int index = 0; index < kPropertyInputs; ++index) {
        const QString input = propertyInput(random);
        const QString broken = test::sanitizerInvariantBroken(input, sanitizeHtml(input));
        QVERIFY2(broken.isEmpty(), qPrintable(broken + QStringLiteral(" for: ") + input));
    }
}

void HtmlScannerTest::sanitizer_isLinearOnAdversarialInput() {
    // Each '<' opens a quote that a later one closes, so no tag ever ends: a scanner that went
    // back to each '<' would read the rest of the input once per '<'.
    for (const char* unit : {"<a x='", "<a x=\"<b y='", "<!-", "</a", "<style>"}) {
        const QString text = QString::fromLatin1(unit).repeated(
            kAdversarialChars / static_cast<qsizetype>(qstrlen(unit)));
        QElapsedTimer timer;
        timer.start();
        const QString output = sanitizeHtml(text);
        const qint64 elapsed_ms = timer.elapsed();
        QVERIFY2(elapsed_ms < kLinearBudgetMs,
                 qPrintable(QStringLiteral("%1: %2 ms for %3 characters, budget %4 ms")
                                .arg(QLatin1String(unit))
                                .arg(elapsed_ms)
                                .arg(text.size())
                                .arg(kLinearBudgetMs)));
        QVERIFY2(output.size() <= test::kSanitizerGrowthFactor * text.size(), unit);
    }
}

void HtmlScannerTest::sanitizer_givesEachLinkToTheRewriter() {
    QStringList seen;
    const LinkRewriter rewrite = [&seen](const QString& link) -> std::optional<QString> {
        seen.append(link);
        if (link.startsWith(QLatin1String("keep"))) {
            return std::nullopt;
        }
        return QStringLiteral("x:") + QString::number(seen.size());
    };
    const QString output =
        sanitizeHtml(QStringLiteral("<a href=\"jav&#x61;script:a()\">1</a><area HREF='keep&amp;=1'>"
                                    "<svg><a xlink:href=\"&#106;s\"><use href=u></use></a></svg>"
                                    "<img src=\"s:1\" title=\"t\"><a href>e</a>"),
                     rewrite);
    // Each link value as a browser reads it (character references decoded), in order; src, title
    // and a link without a value are not links to rewrite.
    QCOMPARE(seen,
             QStringList({QStringLiteral("javascript:a()"),
                          QStringLiteral("keep&=1"),
                          QStringLiteral("js"),
                          QStringLiteral("u")}));
    QCOMPARE(output,
             QStringLiteral("<a href=\"x:1\">1</a><area href=\"keep&amp;&#61;1\">"
                            "<svg><a xlink:href=\"x:3\"><use href=\"x:4\"></use></a></svg>"
                            "<img src=\"s:1\" title=\"t\"><a href>e</a>"));
    // The plain form rewrites nothing.
    QCOMPARE(sanitizeHtml(QStringLiteral("<a href=\"file:///c:/x\">f</a>")),
             QStringLiteral("<a href=\"file:///c:/x\">f</a>"));
}

void HtmlScannerTest::text_table() {
    struct Row {
        const char* input;
        const char* output;
    };
    const auto rows = std::to_array<Row>({
        {.input = "<html><head><title>T</title><style>p{}</style></head><body><!-- hidden -->"
                  "<p>Hello &amp; <b>welcome</b>&nbsp;&#65;&#x42;&lt;script&gt;</p>"
                  "<script>steal()</script><div>Line two<br>Line three</div>"
                  "<img src=\"https://tracker.example/p.gif\" onerror=\"x()\"></body></html>",
         .output = "Hello & welcome AB<script>\nLine two\nLine three"},
        {.input = "plain", .output = "plain"},
        {.input = "  a \t\t b  ", .output = "a b"},
        {.input = "<p>one</p>\n\n\n\n<p>two</p>", .output = "one\n\ntwo"},
        {.input = "<TEMPLATE><b>x</b></template>y", .output = "y"},
        {.input = "a&#1;b&#xD800;c&#10;d", .output = "abc\nd"},
        {.input = "&QUOT;q&quot; &apos;s&APOS; &amp;lt;", .output = "\"q\" 's' &lt;"},
        {.input = "<h3>T</h3><ul><li>1</li><li>2</li></ul>", .output = "T\n1\n2"},
    });
    for (const Row& row : rows) {
        QCOMPARE(htmlAsText(QString::fromUtf8(row.input)), QString::fromUtf8(row.output));
    }
}

QTEST_GUILESS_MAIN(HtmlScannerTest)
#include "test_html_scanner.moc"
