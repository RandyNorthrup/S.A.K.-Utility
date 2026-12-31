// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_preview_loading.cpp
/// @brief The Email Inspector loads nothing of the web host until the first HTML message
///        (WEB_HOST_PLAN R5, owner ruling): with the Email Inspector open, a store open and a
///        plain-text message shown, neither sak_web_host.dll nor any Qt6WebEngine*.dll is in the
///        process; the first HTML message loads them and shows the page (label web-runtime).
///
/// This program takes the glue only as the application does, through sak_gui
/// (sak_web_host_delayload), and names no QtWebEngine type, so nothing of it is imported at start.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/email_inspector_panel.h"
#include "sak/email_preview_pane.h"
#include "sak/email_preview_view_adapter.h"
#include "sak/web_host_runtime.h"
#include "sak/windows11_theme.h"

#include "../support/pst_fixture.h"
#include "../support/web_engine_modules.h"

#include <QApplication>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstdio>

namespace {

constexpr int kReadyTimeoutMs = 30'000;
constexpr int kWindowWidth = 900;
constexpr int kWindowHeight = 700;

}  // namespace

// The panel's and the pane's test friend: one class name for the email preview's web-runtime
// programs (as test_email_preview_unavailable).
class EmailPreviewPagesTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void nothingOfTheWebHostLoadsBeforeTheFirstHtmlMessage();
};

void EmailPreviewPagesTests::nothingOfTheWebHostLoadsBeforeTheFirstHtmlMessage() {
    using sak::test_support::loadedWebEngineModules;
    QVERIFY2(loadedWebEngineModules().isEmpty(), qPrintable(loadedWebEngineModules().join(", ")));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("store.pst"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(sak::pst_fixture::buildHnidCellTcStore());
    file.close();

    sak::EmailInspectorPanel panel;
    panel.resize(kWindowWidth, kWindowHeight);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.m_controller->openFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(panel.m_controller->currentState(),
                              EmailInspectorController::State::Idle,
                              kReadyTimeoutMs);
    // The Email Inspector open with a store: no view, and nothing of the web host loaded.
    QVERIFY(panel.m_preview->m_view == nullptr);
    QVERIFY2(loadedWebEngineModules().isEmpty(), qPrintable(loadedWebEngineModules().join(", ")));

    // A plain-text message is shown as text: still nothing of the web host.
    sak::PstItemDetail plain;
    plain.item_type = sak::EmailItemType::Email;
    plain.body_plain = QStringLiteral("only words");
    panel.displayItemDetail(plain);
    QVERIFY(panel.m_preview->m_view == nullptr);
    QVERIFY2(loadedWebEngineModules().isEmpty(), qPrintable(loadedWebEngineModules().join(", ")));

    // The first HTML message loads the glue and QtWebEngine, makes the view and shows the page.
    sak::PstItemDetail mail;
    mail.item_type = sak::EmailItemType::Email;
    mail.body_html = QStringLiteral("<p>first</p>");
    panel.displayItemDetail(mail);
    QVERIFY(panel.m_preview->m_view != nullptr);
    const QStringList loaded = loadedWebEngineModules();
    QVERIFY2(loaded.contains(QStringLiteral("sak_web_host.dll"), Qt::CaseInsensitive),
             qPrintable(loaded.join(", ")));
    QVERIFY2(loaded.contains(QStringLiteral("Qt6WebEngineCore.dll"), Qt::CaseInsensitive),
             qPrintable(loaded.join(", ")));
    QSignalSpy ready(panel.m_preview->m_view.get(), &sak::EmailPreviewView::contentReady);
    QVERIFY(ready.wait(kReadyTimeoutMs));
    QVERIFY(ready.first().at(0).toBool());
}

int main(int argc, char** argv) {
    const auto prepared =
        sak::WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    sak::app_paths::captureChildWorkingDirectory();
    QApplication app(argc, argv);
    if (!sak::app_paths::initializeDataRoot() || !sak::app_paths::establishSessionTempDirectory()) {
        std::fprintf(stderr, "no data folder or run folder\n");
        return 1;
    }
    sak::ui::applyWindows11Theme(app, sak::ui::AppThemeMode::Light);
    EmailPreviewPagesTests test;
    const int result = QTest::qExec(&test, argc, argv);
    sak::app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_email_preview_loading.moc"
