// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_preview_unavailable.cpp
/// @brief The web host refuses to start (CTest sets QTWEBENGINE_REMOTE_DEBUGGING for this program
///        only): the Email Inspector's preview shows the email as text under a plain notice, and
///        the web engine is never loaded (label web-runtime).

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/email_preview_pane.h"
#include "sak/email_safe_text_browser.h"
#include "sak/web_host_runtime.h"
#include "sak/windows11_theme.h"

#include "../support/web_engine_modules.h"

#include <QApplication>
#include <QLabel>
#include <QtTest/QtTest>

#include <cstdio>


class EmailPreviewPagesTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aRefusingWebHostLeavesTheEmailAsText();
};

void EmailPreviewPagesTests::aRefusingWebHostLeavesTheEmailAsText() {
    QVERIFY2(!qEnvironmentVariableIsEmpty("QTWEBENGINE_REMOTE_DEBUGGING"),
             "CTest sets the debugging variable for this program");
    QVERIFY(!sak::WebHostRuntime::isPrepared());
    sak::EmailPreviewPane pane(QStringLiteral("Select an email"));
    pane.resize(800, 600);
    pane.show();
    sak::email_preview::PreviewInput input;
    input.body_html = QStringLiteral("<p>Hello <b>there</b></p><script>x()</script>");
    pane.showMessage(input);
    QVERIFY2(pane.m_notice->text().startsWith(QStringLiteral("This email is shown as text only")),
             qPrintable(pane.m_notice->text()));
    QCOMPARE(pane.shownText(), QStringLiteral("Hello there"));
    QVERIFY(!pane.m_text->document()->toHtml().contains(QStringLiteral("<b>")));
    // No view was made, and nothing of the web host or QtWebEngine was loaded.
    QVERIFY(pane.m_view == nullptr);
    const QStringList loaded = sak::test_support::loadedWebEngineModules();
    QVERIFY2(loaded.isEmpty(), qPrintable(loaded.join(", ")));
}

int main(int argc, char** argv) {
    // With the debugging variable set, preparing is refused; the application runs on regardless,
    // and only the web view stays off.
    const auto prepared =
        sak::WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (prepared) {
        std::fprintf(stderr, "the web host prepared with QTWEBENGINE_REMOTE_DEBUGGING set\n");
        return 1;
    }
    sak::app_paths::captureChildWorkingDirectory();
    QApplication app(argc, argv);
    sak::ui::applyWindows11Theme(app, sak::ui::AppThemeMode::Light);
    EmailPreviewPagesTests test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_email_preview_unavailable.moc"
