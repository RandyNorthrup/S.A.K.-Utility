// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_engine_loadable.cpp
/// @brief Does this build's QtWebEngine load at all? The fixture every web-runtime page test
///        requires (FIXTURES_SETUP web_engine_runtime in tests/CMakeLists.txt).
///
/// With Qt 6.12.0's published WebEngine this program cannot start: Qt6WebEngineCore.dll imports
/// a QAccessibleInterface constructor qtbase 6.12.0 no longer exports, and Windows ends the
/// process with 0xC0000139 before main (docs/WEB_HOST_PLAN.md, W-S1). CTest then reports this
/// test failed and every page test "not run" for its failed fixture: the label is red, never a
/// silent pass, until a loadable runtime exists (W0).

#include "sak/elevation_manager.h"
#include "sak/web_host_view.h"

#include "../support/web_host_page_suite.h"

#include <QApplication>
#include <QtTest/QtTest>
#include <qtwebenginecoreglobal.h>
#include <QWebEngineProfile>

#include <cstdio>

using namespace sak;

class WebEngineLoadableTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void runtimeLoadsAndMakesAnOffTheRecordProfile();
};

void WebEngineLoadableTest::runtimeLoadsAndMakesAnOffTheRecordProfile() {
    const QString chromium = QString::fromLatin1(qWebEngineChromiumVersion());
    QVERIFY(!chromium.isEmpty());
    qInfo("QtWebEngine %s, Chromium %s", qWebEngineVersion(), qWebEngineChromiumVersion());
    QWebEngineProfile profile;
    QVERIFY(profile.isOffTheRecord());
}

int main(int argc, char** argv) {
    const auto prepared =
        WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    QApplication app(argc, argv);
    // Software rendering, settled and checked (tests/support/web_host_page_suite.h, H4).
    if (const auto software = sak::test::settleSoftwareRendering(); !software) {
        std::fprintf(stderr, "not software rendering: %s\n", qPrintable(software.error()));
        return 1;
    }
    WebEngineLoadableTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_web_engine_loadable.moc"
