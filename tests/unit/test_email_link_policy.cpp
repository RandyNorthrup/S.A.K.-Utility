// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_link_policy.cpp
/// @brief A link clicked in an email: only web and mail links are offered, the full address and
///        the real site are shown (an international site in punycode too), and every other kind
///        is refused with a reason.

#include "sak/email_preview_content.h"

#include <QtTest/QtTest>

namespace {

using sak::email_preview::judgeLink;
using sak::email_preview::LinkAction;

/// The host b(U+00FC)cher.example, written without a non-ASCII byte in the source.
QString buecherHost() {
    return QStringLiteral("b") + QChar(0x00FC) + QStringLiteral("cher.example");
}

}  // namespace

class EmailLinkPolicyTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void opensOnlyWebAndMailLinks_data();
    void opensOnlyWebAndMailLinks();
    void showsTheFullUrl();
    void idnHostShowsPunycode();
    void aLookAlikeHostShowsPunycode();
    void userInfoDoesNotHideTheRealHost();
    void mailLinksShowEachDomain();
    void aRefusalNamesTheLinksKind();
    void theQuestionHoldsTheAddressAndTheSite();
};

void EmailLinkPolicyTests::opensOnlyWebAndMailLinks_data() {
    QTest::addColumn<QString>("link");
    QTest::addColumn<bool>("asks");
    QTest::newRow("https") << QStringLiteral("https://example.com/a") << true;
    QTest::newRow("http") << QStringLiteral("http://example.com/") << true;
    QTest::newRow("HTTPS upper") << QStringLiteral("HTTPS://EXAMPLE.COM/") << true;
    QTest::newRow("mailto") << QStringLiteral("mailto:someone@example.com") << true;
    QTest::newRow("file") << QStringLiteral("file:///C:/Windows/win.ini") << false;
    QTest::newRow("unc") << QStringLiteral("file://server/share/x.exe") << false;
    QTest::newRow("javascript") << QStringLiteral("javascript:alert(1)") << false;
    QTest::newRow("data") << QStringLiteral("data:text/html,hi") << false;
    QTest::newRow("ftp") << QStringLiteral("ftp://example.com/x") << false;
    QTest::newRow("tel") << QStringLiteral("tel:+15550100") << false;
    QTest::newRow("ms-settings") << QStringLiteral("ms-settings:privacy") << false;
    QTest::newRow("search-ms") << QStringLiteral("search-ms:query=x") << false;
    QTest::newRow("sak-cid") << QStringLiteral("sak-cid:part/x") << false;
    QTest::newRow("relative") << QStringLiteral("/relative/path") << false;
    QTest::newRow("empty") << QString() << false;
    QTest::newRow("http without host") << QStringLiteral("http:///path") << false;
}

void EmailLinkPolicyTests::opensOnlyWebAndMailLinks() {
    QFETCH(QString, link);
    QFETCH(bool, asks);
    const auto verdict = judgeLink(QUrl(link));
    QCOMPARE(verdict.action == LinkAction::AskToOpen, asks);
    QCOMPARE(verdict.reason.isEmpty(), asks);
}

void EmailLinkPolicyTests::showsTheFullUrl() {
    const QUrl url(QStringLiteral("https://shop.example:8443/pay/now?account=7&token=abc#confirm"));
    const auto verdict = judgeLink(url);
    QCOMPARE(verdict.shown_url,
             QStringLiteral("https://shop.example:8443/pay/now?account=7&token=abc#confirm"));
    QCOMPARE(verdict.url, url);
}

void EmailLinkPolicyTests::idnHostShowsPunycode() {
    const auto verdict = judgeLink(QUrl(QStringLiteral("https://") + buecherHost() + "/"));
    QCOMPARE(verdict.action, LinkAction::AskToOpen);
    QVERIFY2(verdict.host_line.contains(buecherHost()), qPrintable(verdict.host_line));
    QVERIFY2(verdict.host_line.contains(QStringLiteral("xn--bcher-kva.example")),
             qPrintable(verdict.host_line));
    QVERIFY2(verdict.shown_url.contains(QStringLiteral("xn--bcher-kva.example")),
             qPrintable(verdict.shown_url));
}

void EmailLinkPolicyTests::aLookAlikeHostShowsPunycode() {
    // A Cyrillic "a" (U+0430) in place of the Latin one: it reads "apple.com".
    const QString look_alike = QString(QChar(0x0430)) + QStringLiteral("pple.com");
    const auto verdict = judgeLink(QUrl(QStringLiteral("https://") + look_alike + "/login"));
    QVERIFY2(verdict.host_line.contains(QStringLiteral("xn--pple-43d.com")),
             qPrintable(verdict.host_line));
    QVERIFY2(verdict.shown_url.contains(QStringLiteral("xn--pple-43d.com")),
             qPrintable(verdict.shown_url));
}

void EmailLinkPolicyTests::userInfoDoesNotHideTheRealHost() {
    const auto verdict = judgeLink(QUrl(QStringLiteral("https://bank.example@evil.example/")));
    QCOMPARE(verdict.action, LinkAction::AskToOpen);
    QCOMPARE(verdict.host_line, QStringLiteral("evil.example"));
    QVERIFY(verdict.shown_url.contains(QStringLiteral("bank.example@evil.example")));
}

void EmailLinkPolicyTests::mailLinksShowEachDomain() {
    const auto verdict = judgeLink(
        QUrl(QStringLiteral("mailto:a@") + buecherHost() + QStringLiteral(",c@plain.example")));
    QCOMPARE(verdict.action, LinkAction::AskToOpen);
    QVERIFY2(verdict.host_line.contains(QStringLiteral("xn--bcher-kva.example")),
             qPrintable(verdict.host_line));
    QVERIFY2(verdict.host_line.contains(QStringLiteral("plain.example")),
             qPrintable(verdict.host_line));
}

void EmailLinkPolicyTests::aRefusalNamesTheLinksKind() {
    const auto verdict = judgeLink(QUrl(QStringLiteral("file:///C:/x.exe")));
    QCOMPARE(verdict.action, LinkAction::Refuse);
    QVERIFY2(verdict.reason.contains(QStringLiteral("\"file:\"")), qPrintable(verdict.reason));
    QVERIFY(verdict.reason.contains(QStringLiteral("web and mail links")));
}

void EmailLinkPolicyTests::theQuestionHoldsTheAddressAndTheSite() {
    const auto verdict = judgeLink(QUrl(QStringLiteral("https://") + buecherHost() + "/x?y=1"));
    const QString question = sak::email_preview::linkQuestion(verdict);
    QVERIFY(question.startsWith(QStringLiteral("Open this link in your web browser?")));
    QVERIFY2(question.contains(verdict.shown_url), qPrintable(question));
    QVERIFY2(question.contains(QStringLiteral("xn--bcher-kva.example")), qPrintable(question));
    const auto mail = judgeLink(QUrl(QStringLiteral("mailto:x@plain.example")));
    QVERIFY(sak::email_preview::linkQuestion(mail).startsWith(
        QStringLiteral("Open this mail link in your mail program?")));
}

QTEST_GUILESS_MAIN(EmailLinkPolicyTests)
#include "test_email_link_policy.moc"
