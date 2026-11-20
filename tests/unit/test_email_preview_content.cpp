// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_preview_content.cpp
/// @brief What the Email Inspector hands the web host's UNTRUSTED view, and what its text pane
///        shows: the sanitized body, only the images the body names, the sender's own text, and
///        escaped headers.

#include "sak/email_preview_content.h"

#include <QBuffer>
#include <QImage>
#include <QtTest/QtTest>

namespace {

using sak::email_preview::PreviewInput;

QByteArray pngBytes() {
    QImage image(4, 4, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

const QString kHostileText = QStringLiteral("<b>x</b><img src=http://192.0.2.1/t.png>");

}  // namespace

class EmailPreviewContentTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theBodyGoesToTheHostAsWritten();
    void plainTextComesFromTheTextPart();
    void onlyReferencedImagesAreSent();
    void contentIdIsPassedAsIsWithItsSniffedType();
    void remoteImagesOnlyWithTheToggle();
    void remoteImageSourcesAreNormalizedOnce();
    void taskAndJournalHeadersAreEscaped();
    void tasksShowTheirHtmlWhateverTheSwitch();
    void theTextPaneNeverCarriesMarkup();
    void theSwitchOffShowsTheTextBodyOnly();
    void aHostCardEscapesTheTextBody();
    void leftOutNoticeIsPlain();
    void aHugeBodyIsCutWithANotice();
};

void EmailPreviewContentTests::theBodyGoesToTheHostAsWritten() {
    // The web host's tag scanner cleans it inside its one document (test_web_host_content); the
    // mapping neither cleans nor reshapes it, so what the host scans is what the mail said.
    PreviewInput input;
    input.body_html = QStringLiteral("<p>hello</p><style>p{color:red}</style><img src=x>");
    QCOMPARE(sak::email_preview::buildContent(input).html, input.body_html);
    input.header_html = QStringLiteral("<h2>Task</h2>");
    QCOMPARE(sak::email_preview::buildContent(input).html,
             QStringLiteral("<h2>Task</h2>") + input.body_html);
}

void EmailPreviewContentTests::plainTextComesFromTheTextPart() {
    PreviewInput input;
    input.body_html = QStringLiteral("<p>Formatted</p>");
    input.body_plain = QStringLiteral("The sender's own words.");
    QCOMPARE(sak::email_preview::buildContent(input).plain_text,
             QStringLiteral("The sender's own words."));
    input.body_plain.clear();
    QVERIFY(sak::email_preview::buildContent(input).plain_text.isEmpty());
}

void EmailPreviewContentTests::onlyReferencedImagesAreSent() {
    PreviewInput input;
    input.body_html = QStringLiteral("<p>Logo</p><img src=\"cid:logo@mail.example\">");
    input.cid_images.insert(QStringLiteral("<logo@mail.example>"), pngBytes());
    input.cid_images.insert(QStringLiteral("<invoice@mail.example>"), pngBytes());
    const sak::WebHostContent content = sak::email_preview::buildContent(input);
    QCOMPARE(content.images.size(), 1);
    QCOMPARE(content.images.first().cid, QStringLiteral("<logo@mail.example>"));
}

void EmailPreviewContentTests::contentIdIsPassedAsIsWithItsSniffedType() {
    PreviewInput input;
    input.body_html = QStringLiteral("<img src=\"cid:a@x\"><img src=\"cid:b@x\">");
    input.cid_images.insert(QStringLiteral("<a@x>"), pngBytes());
    input.cid_images.insert(QStringLiteral("<b@x>"), QByteArrayLiteral("not an image at all"));
    const sak::WebHostContent content = sak::email_preview::buildContent(input);
    QCOMPARE(content.images.size(), 2);
    for (const auto& image : content.images) {
        if (image.cid == QStringLiteral("<a@x>")) {
            QCOMPARE(image.mime, QStringLiteral("image/png"));
            QCOMPARE(image.bytes, pngBytes());
        } else {
            // Not an image: still handed over, so the web host names it as left out.
            QCOMPARE(image.cid, QStringLiteral("<b@x>"));
            QVERIFY(image.mime.isEmpty());
        }
    }
}

void EmailPreviewContentTests::remoteImagesOnlyWithTheToggle() {
    const QString url = QStringLiteral("https://img.example/a.png");
    sak::PstItemDetail detail;
    detail.item_type = sak::EmailItemType::Email;
    detail.body_html = QStringLiteral("<img src=\"%1\"><img src='%1'>").arg(url);
    const QHash<QString, QByteArray> remote{{url, pngBytes()}};

    const sak::WebHostContent off = sak::email_preview::buildContent(
        sak::email_preview::inputFor(detail, {}, remote, true, false));
    QVERIFY(off.images.isEmpty());
    PreviewInput direct;
    direct.body_html = detail.body_html;
    direct.remote_images = remote;
    direct.show_images = false;
    QVERIFY(sak::email_preview::buildContent(direct).images.isEmpty());
    // Left for the page's CSP (img-src data:) to refuse; the page fetches nothing.
    QVERIFY(off.html.contains(url));

    const sak::WebHostContent on = sak::email_preview::buildContent(
        sak::email_preview::inputFor(detail, {}, remote, true, true));
    QVERIFY2(!on.html.contains(url), qPrintable(on.html));
    QVERIFY2(on.html.contains(QStringLiteral("src=\"cid:sak-remote-1\"")), qPrintable(on.html));
    QVERIFY2(on.html.contains(QStringLiteral("src='cid:sak-remote-1'")), qPrintable(on.html));
    QCOMPARE(on.images.size(), 1);
    QCOMPARE(on.images.first().cid, QStringLiteral("sak-remote-1"));
    QCOMPARE(on.images.first().mime, QStringLiteral("image/png"));
}

void EmailPreviewContentTests::remoteImageSourcesAreNormalizedOnce() {
    const QStringList sources = sak::email_preview::remoteImageSources(
        QStringLiteral("<img src=\"//cdn.example/x.png\"><img src='https://a.example/y.gif'>"
                       "<img src=\"cid:z@x\"><img src=\"data:image/png;base64,AA==\">"
                       "<img src=\"https://a.example/y.gif\">"));
    QCOMPARE(sources,
             QStringList({QStringLiteral("https://cdn.example/x.png"),
                          QStringLiteral("https://a.example/y.gif")}));
}

void EmailPreviewContentTests::taskAndJournalHeadersAreEscaped() {
    sak::PstItemDetail task;
    task.item_type = sak::EmailItemType::Task;
    task.subject = kHostileText;
    task.task_status = 1;
    task.task_percent_complete = 0.5;
    const QString task_header = sak::email_preview::inputFor(task, {}, {}, true, false).header_html;
    QVERIFY2(task_header.contains(kHostileText.toHtmlEscaped()), qPrintable(task_header));
    QVERIFY(!task_header.contains(kHostileText));
    QVERIFY(task_header.contains(QStringLiteral("In Progress (50%)")));

    sak::PstItemDetail journal;
    journal.item_type = sak::EmailItemType::JournalEntry;
    journal.subject = kHostileText;
    journal.journal_type = kHostileText;
    const QString journal_header =
        sak::email_preview::inputFor(journal, {}, {}, true, false).header_html;
    QVERIFY(!journal_header.contains(kHostileText));
    QCOMPARE(journal_header.count(kHostileText.toHtmlEscaped()), 2);
}

void EmailPreviewContentTests::tasksShowTheirHtmlWhateverTheSwitch() {
    sak::PstItemDetail task;
    task.item_type = sak::EmailItemType::Task;
    task.body_html = QStringLiteral("<p>Steps</p>");
    QVERIFY(
        sak::email_preview::usesWebView(sak::email_preview::inputFor(task, {}, {}, false, false)));
    sak::PstItemDetail mail;
    mail.item_type = sak::EmailItemType::Email;
    mail.body_html = QStringLiteral("<p>Hi</p>");
    QVERIFY(
        !sak::email_preview::usesWebView(sak::email_preview::inputFor(mail, {}, {}, false, false)));
    QVERIFY(
        sak::email_preview::usesWebView(sak::email_preview::inputFor(mail, {}, {}, true, false)));
}

void EmailPreviewContentTests::theTextPaneNeverCarriesMarkup() {
    PreviewInput input;
    input.body_html = QStringLiteral("<p><b>Hello</b></p><script>secret()</script>");
    const QString text = sak::email_preview::previewText(input);
    QCOMPARE(text, QStringLiteral("Hello"));
    input.body_plain = QStringLiteral("Plain words");
    QCOMPARE(sak::email_preview::previewText(input), QStringLiteral("Plain words"));
}

void EmailPreviewContentTests::theSwitchOffShowsTheTextBodyOnly() {
    PreviewInput input;
    input.show_html = false;
    input.body_html = QStringLiteral("<p>Formatted</p>");
    input.body_plain = QStringLiteral("Plain");
    QVERIFY(!sak::email_preview::usesWebView(input));
    QCOMPARE(sak::email_preview::switchedOffText(input), QStringLiteral("Plain"));
    input.body_plain.clear();
    QVERIFY(sak::email_preview::switchedOffText(input).isEmpty());
}

void EmailPreviewContentTests::aHostCardEscapesTheTextBody() {
    PreviewInput input;
    input.header_html = QStringLiteral("<h2>Task</h2>");
    input.body_plain = kHostileText;
    const QString card = sak::email_preview::hostCardHtml(input);
    QVERIFY(card.startsWith(QStringLiteral("<h2>Task</h2>")));
    QVERIFY2(card.contains(kHostileText.toHtmlEscaped()), qPrintable(card));
    QVERIFY(!card.contains(kHostileText));
}

void EmailPreviewContentTests::leftOutNoticeIsPlain() {
    QVERIFY(sak::email_preview::leftOutNotice(0).isEmpty());
    QCOMPARE(sak::email_preview::leftOutNotice(1), QStringLiteral("1 image could not be shown"));
    QCOMPARE(sak::email_preview::leftOutNotice(3), QStringLiteral("3 images could not be shown"));
}

void EmailPreviewContentTests::aHugeBodyIsCutWithANotice() {
    PreviewInput input;
    input.body_html = QString(sak::email_preview::kMaxBodyChars + 10, QLatin1Char('a'));
    const QString html = sak::email_preview::buildContent(input).html;
    QVERIFY(html.size() < sak::email_preview::kMaxBodyChars + 100);
    QVERIFY(html.endsWith(QStringLiteral("<p>[preview truncated]</p>")));
}

QTEST_GUILESS_MAIN(EmailPreviewContentTests)
#include "test_email_preview_content.moc"
