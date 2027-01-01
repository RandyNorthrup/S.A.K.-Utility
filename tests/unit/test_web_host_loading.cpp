// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_loading.cpp
/// @brief A module that takes the web host as the program will (sak_link_web_host, R5; built
///        again as test_web_host_loading_library, through a static library that links
///        sak_web_host_delayload PUBLIC): nothing
///        of QtWebEngine loads at start, the glue is only a delay import, and a missing glue is
///        the plain message, never a crash or a Windows error box. Runs without a loadable
///        QtWebEngine; where one exists (W0) the available branch makes a real view.

#include "sak/elevation_manager.h"
#include "sak/web_host_loader.h"
#include "sak/web_host_runtime.h"
#include "sak/web_host_view_api.h"

#include "../support/pe_import_names.h"
#ifdef SAK_WEB_HOST_THROUGH_LIBRARY
#include "../support/web_host_delayload_library.h"
#endif

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <QWidget>

#include <array>
#include <cstdio>

#include <windows.h>

namespace {

constexpr auto kProbeArgument = "--probe-loader";
constexpr int kProbeTimeoutMs = 60'000;

bool moduleLoaded(const wchar_t* name) {
    return GetModuleHandleW(name) != nullptr;
}

/// The child: asks once whether the web host loads, prints the answer and what is loaded, exits.
/// Built as test_web_host_loading_library, it asks from inside a static library that links
/// sak_web_host_delayload PUBLIC, as a library of views will.
int runProbe() {
#ifdef SAK_WEB_HOST_THROUGH_LIBRARY
    const sak::WebHostAvailability answer = sak::test::askForTheWebHostFromALibrary();
#else
    const sak::WebHostAvailability answer = sak::webHostAvailability();
#endif
    std::fprintf(stdout,
                 "AVAILABLE %d\nREASON %s\nDETAIL %s\nGLUE_LOADED %d\nWEBENGINE_LOADED %d\n",
                 answer.available ? 1 : 0,
                 qPrintable(answer.user_reason),
                 qPrintable(answer.detail),
                 moduleLoaded(L"sak_web_host.dll") ? 1 : 0,
                 moduleLoaded(L"Qt6WebEngineCore.dll") ? 1 : 0);
    std::fflush(stdout);
    return 0;
}

QString probeLine(const QString& output, const QString& key) {
    for (const QString& line : output.split(QLatin1Char('\n'))) {
        if (line.startsWith(key + QLatin1Char(' '))) {
            return line.mid(key.size() + 1).trimmed();
        }
    }
    return {};
}

}  // namespace

class WebHostLoadingTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // First: nothing has asked for the web host yet.
    void start_loadsNoWebEngine();
    void imports_delayLoadTheGlueOnly();
    void loader_missingGlueIsThePlainMessage();
    void loader_answersOnceAndNeverCrashes();
};

void WebHostLoadingTest::start_loadsNoWebEngine() {
    // As the program starts: prepared, the application object made, no view yet.
    QVERIFY(sak::WebHostRuntime::isPrepared());
    QVERIFY(moduleLoaded(L"sak_web_host_policy.dll"));
    QVERIFY2(!moduleLoaded(L"sak_web_host.dll"), "the glue loaded before any view was asked for");
    QVERIFY2(!moduleLoaded(L"Qt6WebEngineCore.dll"), "QtWebEngine loaded at start");
}

void WebHostLoadingTest::imports_delayLoadTheGlueOnly() {
    const auto own = sak::test::readPeImportNames(QCoreApplication::applicationFilePath());
    QVERIFY2(own.has_value(), own.has_value() ? "" : qPrintable(own.error()));
    QVERIFY2(own->delayed.contains(QStringLiteral("sak_web_host.dll")),
             qPrintable(own->delayed.join(QLatin1Char(' '))));
    QVERIFY2(!own->normal.contains(QStringLiteral("sak_web_host.dll")),
             "the glue is a normal import: it would load, and QtWebEngine with it, at start");
    // The policy DLL normally: one runtime state and WebHostBridge's meta-object, which a delay
    // load could not import (LNK1194).
    QVERIFY(own->normal.contains(QStringLiteral("sak_web_host_policy.dll")));
    for (const QString& name : own->normal) {
        QVERIFY2(!name.startsWith(QLatin1String("qt6webengine")), qPrintable(name));
    }
}

void WebHostLoadingTest::loader_missingGlueIsThePlainMessage() {
    // A copy of this program whose folder has every DLL but sak_web_host.dll (hard links, beside
    // the build's own files so they share the volume), started with PATH limited to System32.
    const QDir built(QCoreApplication::applicationDirPath());
    QTemporaryDir folder(built.filePath(QStringLiteral("loader-probe-XXXXXX")));
    QVERIFY(folder.isValid());
    const auto link = [&folder, &built](const QString& name) {
        const QString target = QDir::toNativeSeparators(QDir(folder.path()).filePath(name));
        const QString source = QDir::toNativeSeparators(built.filePath(name));
        return CreateHardLinkW(reinterpret_cast<LPCWSTR>(target.utf16()),
                               reinterpret_cast<LPCWSTR>(source.utf16()),
                               nullptr) != 0;
    };
    const QString program = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
    QVERIFY(link(program));
    for (const QString& dll : built.entryList({QStringLiteral("*.dll")}, QDir::Files)) {
        if (dll.compare(QLatin1String("sak_web_host.dll"), Qt::CaseInsensitive) != 0) {
            QVERIFY2(link(dll), qPrintable(dll));
        }
    }
    QVERIFY(!QFile::exists(QDir(folder.path()).filePath(QStringLiteral("sak_web_host.dll"))));

    QProcess child;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    std::array<wchar_t, MAX_PATH> system{};
    const UINT length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    QVERIFY(length > 0 && length < system.size());
    environment.insert(QStringLiteral("PATH"),
                       QString::fromWCharArray(system.data(), static_cast<qsizetype>(length)));
    child.setProcessEnvironment(environment);
    child.setWorkingDirectory(folder.path());
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(QDir(folder.path()).filePath(program), {QLatin1String(kProbeArgument)});
    QVERIFY2(child.waitForFinished(kProbeTimeoutMs), "the probe did not finish");
    const QString output = QString::fromLocal8Bit(child.readAll());
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QVERIFY2(child.exitCode() == 0, qPrintable(output));
    QCOMPARE(probeLine(output, QStringLiteral("AVAILABLE")), QStringLiteral("0"));
    // The owner's words, exactly; the module and the error go to the detail only.
    QCOMPARE(probeLine(output, QStringLiteral("REASON")),
             QStringLiteral("The built-in browser could not start because some of its files are "
                            "missing or damaged. Re-copy S.A.K. from its download to fix this."));
    const QString detail = probeLine(output, QStringLiteral("DETAIL"));
    QVERIFY2(detail.startsWith(
                 QStringLiteral("sak_web_host.dll or a module it needs did not load")),
             qPrintable(detail));
    QCOMPARE(probeLine(output, QStringLiteral("GLUE_LOADED")), QStringLiteral("0"));
    QCOMPARE(probeLine(output, QStringLiteral("WEBENGINE_LOADED")), QStringLiteral("0"));
}

void WebHostLoadingTest::loader_answersOnceAndNeverCrashes() {
    const sak::WebHostAvailability first = sak::webHostAvailability();
    const sak::WebHostAvailability second = sak::webHostAvailability();
    QCOMPARE(second.available, first.available);
    QCOMPARE(second.detail, first.detail);
    if (!first.available) {
        // Qt 6.12.0's WebEngine does not load against its qtbase (W-S1): the glue's import of it
        // fails, and the answer is the plain message, not a crash.
        qInfo("web host unavailable here: %s", qPrintable(first.detail));
        QVERIFY(!first.user_reason.isEmpty());
        QVERIFY(!first.detail.isEmpty());
        QVERIFY(!moduleLoaded(L"sak_web_host.dll"));
        return;
    }
    qInfo("web host available: the glue and QtWebEngine loaded on request");
    QVERIFY(first.user_reason.isEmpty());
    QVERIFY(moduleLoaded(L"sak_web_host.dll"));
    QVERIFY(moduleLoaded(L"Qt6WebEngineCore.dll"));
    QWidget window;
    const auto view =
        sak::createWebHostView(sak::WebHostProfile::Untrusted, sak::webHostServices(), {}, &window);
    QVERIFY(view != nullptr);
    QCOMPARE(view->widget()->parentWidget(), &window);
    QVERIFY(view->profile() == sak::WebHostProfile::Untrusted);
}

int main(int argc, char** argv) {
    for (int index = 1; index < argc; ++index) {
        if (qstrcmp(argv[index], kProbeArgument) == 0) {
            return runProbe();
        }
    }
    const auto prepared =
        sak::WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    QApplication app(argc, argv);
    WebHostLoadingTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_web_host_loading.moc"
