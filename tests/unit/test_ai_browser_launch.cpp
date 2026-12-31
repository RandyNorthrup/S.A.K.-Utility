// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_browser_launch.cpp
/// @brief A sign-in page is never opened with S.A.K.'s administrator rights (plan 4.4): elevated,
///        it goes through the desktop shell only, and a shell failure is returned as it is with
///        no direct launch tried; unelevated it is opened directly; only https (or http to a
///        loopback address) is opened at all; missing seams are refused. The three steps are
///        fakes that record what ran, but for the real direct step, which is run against the
///        process fault injector: it hands the shell the address in the child working directory.

#include "sak/ai/ai_browser_launch.h"
#include "sak/app_paths.h"

#include "../support/shell_open_record.h"

#include <QDir>
#include <QtTest/QtTest>

using sak::ai::BrowserLaunchRoute;
using sak::ai::BrowserLaunchSeams;

namespace {

/// Fake steps that record every call.
struct Recorder {
    bool elevated{false};
    bool shell_fails{false};
    QList<QUrl> direct;
    QList<QUrl> shell;

    [[nodiscard]] BrowserLaunchSeams seams() {
        BrowserLaunchSeams out;
        out.is_elevated = [this] {
            return elevated;
        };
        out.open_direct = [this](const QUrl& url) -> std::expected<void, QString> {
            direct.append(url);
            return {};
        };
        out.open_through_desktop_shell = [this](const QUrl& url) -> std::expected<void, QString> {
            shell.append(url);
            if (shell_fails) {
                return std::unexpected(QStringLiteral("no desktop shell"));
            }
            return {};
        };
        return out;
    }
};

const QUrl kPage(QStringLiteral("https://auth.example.test/authorize?state=s"));

}  // namespace

class AiBrowserLaunchTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void elevatedOpensThroughTheDesktopShellOnly();
    void aShellFailureIsNeverRetriedDirectly();
    void unelevatedOpensDirectly();
    void onlyHttpsOrLoopbackAddressesAreOpened();
    void missingSeamsAreRefused();
    void theFailureNoteNamesTheReasonAndTheCopy();
    // W-D9: the real direct step started the browser with ShellExecuteW and no working directory,
    // so the browser inherited S.A.K.'s own (integration, 2026-11-24).
    void theDirectStepOpensInTheChildWorkingDirectory();
};

void AiBrowserLaunchTests::elevatedOpensThroughTheDesktopShellOnly() {
    Recorder recorder;
    recorder.elevated = true;
    const auto route = sak::ai::openSignInPage(kPage, recorder.seams());
    QVERIFY(route.has_value());
    QCOMPARE(*route, BrowserLaunchRoute::DesktopShell);
    QCOMPARE(recorder.shell, QList<QUrl>{kPage});
    QVERIFY(recorder.direct.isEmpty());
}

void AiBrowserLaunchTests::aShellFailureIsNeverRetriedDirectly() {
    Recorder recorder;
    recorder.elevated = true;
    recorder.shell_fails = true;
    const auto route = sak::ai::openSignInPage(kPage, recorder.seams());
    QVERIFY(!route.has_value());
    QCOMPARE(route.error(), QStringLiteral("no desktop shell"));
    QCOMPARE(recorder.shell.size(), 1);
    QVERIFY(recorder.direct.isEmpty());
}

void AiBrowserLaunchTests::unelevatedOpensDirectly() {
    Recorder recorder;
    const auto route = sak::ai::openSignInPage(kPage, recorder.seams());
    QVERIFY(route.has_value());
    QCOMPARE(*route, BrowserLaunchRoute::Direct);
    QCOMPARE(recorder.direct, QList<QUrl>{kPage});
    QVERIFY(recorder.shell.isEmpty());
}

void AiBrowserLaunchTests::onlyHttpsOrLoopbackAddressesAreOpened() {
    Recorder recorder;
    for (const char* refused : {"http://auth.example.test/authorize",
                                "file:///C:/Windows/notepad.exe",
                                "ms-settings:privacy",
                                "http://localhost:8080/x",
                                ""}) {
        const auto route = sak::ai::openSignInPage(QUrl(QString::fromLatin1(refused)),
                                                   recorder.seams());
        QVERIFY2(!route.has_value(), refused);
    }
    QVERIFY(recorder.direct.isEmpty());
    QVERIFY(recorder.shell.isEmpty());
    const QUrl loopback(QStringLiteral("http://127.0.0.1:4321/auth"));
    QVERIFY(sak::ai::openSignInPage(loopback, recorder.seams()).has_value());
    QCOMPARE(recorder.direct, QList<QUrl>{loopback});
}

void AiBrowserLaunchTests::missingSeamsAreRefused() {
    Recorder recorder;
    BrowserLaunchSeams seams = recorder.seams();
    seams.open_through_desktop_shell = nullptr;
    QVERIFY(!sak::ai::openSignInPage(kPage, seams).has_value());
    QVERIFY(!sak::ai::openSignInPage(kPage, BrowserLaunchSeams()).has_value());
    QVERIFY(recorder.direct.isEmpty());
    // The real steps exist (they are not run here: they would open a browser).
    const BrowserLaunchSeams system = sak::ai::systemBrowserLaunchSeams();
    QVERIFY(system.is_elevated && system.open_direct && system.open_through_desktop_shell);
}

void AiBrowserLaunchTests::theFailureNoteNamesTheReasonAndTheCopy() {
    const QString note =
        QString::fromLatin1(sak::ai::kBrowserLaunchFailedNote).arg(QStringLiteral("no shell"));
    QCOMPARE(note,
             QStringLiteral("The browser could not be opened (no shell). Copy the address below "
                            "into a browser to sign in."));
}

void AiBrowserLaunchTests::theDirectStepOpensInTheChildWorkingDirectory() {
    const QString expected = sak::app_paths::childWorkingDirectory();
    QVERIFY2(QDir::cleanPath(expected).compare(QDir::cleanPath(QDir::currentPath()),
                                               Qt::CaseInsensitive) != 0,
             qPrintable(expected));
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    const auto opened = sak::ai::systemBrowserLaunchSeams().open_direct(kPage);
    QVERIFY2(opened.has_value(), opened.has_value() ? "" : qPrintable(opened.error()));
    QCOMPARE(record.addresses, QStringList{kPage.toString(QUrl::FullyEncoded)});
    QCOMPARE(record.directories, QList<QStringList>{QStringList{expected}});
}

QTEST_GUILESS_MAIN(AiBrowserLaunchTests)
#include "test_ai_browser_launch.moc"
