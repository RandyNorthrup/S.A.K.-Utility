// Copyright (c) 2027 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_main_window_surface.cpp
/// @brief The main window stays the same window when a web page comes into it.
///
/// On the real desktop: the offscreen platform has no Direct3D windows, so nothing could fail
/// there. The program's order is kept, the web host prepared before the application exists.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/main_window.h"
#include "sak/web_host_runtime.h"

#include <QApplication>
#include <QRhiWidget>
#include <QtTest/QtTest>
#include <QWindow>

#include <cstdio>

class MainWindowSurfaceTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aWebPageComingInKeepsTheWindow();
};

// A few seconds after every start the whole window was gone for a quarter of a second, and came
// back blank: Qt makes a window anew when the first widget that draws through Direct3D comes into
// it, as the AI chat's page does (found 2027-01-01). Such a widget comes in here, and the window on
// the screen is still the one it was.
void MainWindowSurfaceTests::aWebPageComingInKeepsTheWindow() {
    QVERIFY2(QGuiApplication::platformName() == QLatin1String("windows"),
             qPrintable(QGuiApplication::platformName()));
    sak::MainWindow window;
    window.show();
    // Not qWaitForWindowExposed: a test run with nobody signed in has no screen to expose it on,
    // and the window it makes is a real one all the same.
    QCoreApplication::processEvents();
    QVERIFY(window.isVisible());
    const WId shown = window.winId();
    const QPointer<QWindow> handle = window.windowHandle();
    QVERIFY(!handle.isNull());

    auto* page = new QRhiWidget(window.centralWidget());
    page->resize(window.size() / 2);
    page->show();
    QCoreApplication::processEvents();
    QVERIFY(page->isVisible());
    QVERIFY2(!handle.isNull() && window.windowHandle() == handle.data(),
             "the window was made anew");
    QCOMPARE(window.winId(), shown);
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
    int result = 1;
    {
        MainWindowSurfaceTests tests;
        result = QTest::qExec(&tests, argc, argv);
    }
    sak::app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_main_window_surface.moc"
