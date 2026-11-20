// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_safe_text_browser.cpp
/// @brief The data:-only resource rule every in-process mail view applies, and the browser that
///        applies it refusing a local file.

#include "sak/email_safe_text_browser.h"

#include <QTextDocument>
#include <QtTest/QtTest>

using sak::emailResourceIsAllowed;

class EmailSafeTextBrowserTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void resourcePolicyAllowsOnlyDataUris();
    void resourcePolicyDeniesLocalFileAndUnc();
    void resourcePolicyDeniesRemoteAndCid();
    void resourcePolicyDeniesRelativeAndEmpty();
    void theBrowserLoadsNoLocalFile();
};

void EmailSafeTextBrowserTests::resourcePolicyAllowsOnlyDataUris() {
    // data: is self-contained, so allowing it keeps inline images working.
    QVERIFY(emailResourceIsAllowed(QUrl(QStringLiteral("data:image/png;base64,iVBORw0KGgo="))));
    QVERIFY(emailResourceIsAllowed(QUrl(QStringLiteral("DATA:image/gif;base64,R0lGOD"))));
}

void EmailSafeTextBrowserTests::resourcePolicyDeniesLocalFileAndUnc() {
    // The disclosure vector: QTextBrowser would otherwise read these off the technician's machine
    // and hand the bytes to the rendered document.
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("file:///C:/Users/Username/.ssh/id_rsa"))));
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("file://server/share/secret.png"))));
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("qrc:/icons/x.svg"))));
}

void EmailSafeTextBrowserTests::resourcePolicyDeniesRemoteAndCid() {
    // The tracking-pixel vector.
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("http://evil.example/beacon.gif"))));
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("https://evil.example/beacon.gif"))));
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("ftp://evil.example/x"))));
    // A raw cid: is never loaded.
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("cid:image001@01D9"))));
}

void EmailSafeTextBrowserTests::resourcePolicyDeniesRelativeAndEmpty() {
    // Fail closed: no scheme means it would resolve against the document base, so refuse it.
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("beacon.gif"))));
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("../../secret.png"))));
    QVERIFY(!emailResourceIsAllowed(QUrl(QStringLiteral("//evil.example/beacon.gif"))));
    QVERIFY(!emailResourceIsAllowed(QUrl()));
}

void EmailSafeTextBrowserTests::theBrowserLoadsNoLocalFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("secret.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("secret contents");
    file.close();
    sak::EmailSafeTextBrowser browser;
    QTextBrowser* as_browser = &browser;
    QVERIFY(
        as_browser->loadResource(QTextDocument::ImageResource, QUrl::fromLocalFile(path)).isNull());
}

QTEST_MAIN(EmailSafeTextBrowserTests)
#include "test_email_safe_text_browser.moc"
