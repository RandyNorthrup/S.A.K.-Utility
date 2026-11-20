// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_dll_layout.cpp
/// @brief The web host's DLL layout as the built files declare it (R5), read from their import
///        tables without loading QtWebEngine: the program imports the policy DLL normally and
///        nothing of QtWebEngine; the policy DLL imports nothing of QtWebEngine; the glue, when
///        built, imports the policy DLL normally (one copy of the runtime's state).

#include "../support/pe_import_names.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QtTest/QtTest>

namespace {

/// Configured with SAK_WEB_HOST (the glue is built), from tests/CMakeLists.txt.
constexpr bool kWebHostBuilt = SAK_WEB_HOST_BUILT != 0;

QString builtFile(const char* name) {
    return QDir(QCoreApplication::applicationDirPath()).filePath(QLatin1String(name));
}

/// The QtWebEngine and QtWebChannel modules among @p names (Release and Debug names alike).
QStringList webEngineModules(const QStringList& names) {
    QStringList found;
    for (const QString& name : names) {
        if (name.startsWith(QLatin1String("qt6webengine")) ||
            name.startsWith(QLatin1String("qt6webchannel"))) {
            found.append(name);
        }
    }
    return found;
}

}  // namespace

class WebHostDllLayoutTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void program_importsThePolicyAndNoWebEngine();
    void policyDll_importsNoWebEngine();
    void glueDll_sharesThePolicyDll();
};

void WebHostDllLayoutTest::program_importsThePolicyAndNoWebEngine() {
    const auto program = sak::test::readPeImportNames(builtFile("sak_utility.exe"));
    QVERIFY2(program.has_value(), program.has_value() ? "" : qPrintable(program.error()));
    // Normally: main() prepares the process from it before the application object exists, and a
    // delay-loaded DLL cannot export the data its meta-objects are (LNK1194).
    QVERIFY2(program->normal.contains(QStringLiteral("sak_web_host_policy.dll")),
             qPrintable(program->normal.join(QLatin1Char(' '))));
    // QtWebEngine is never in the program's start-up: only through the delay-loaded glue.
    QVERIFY2(webEngineModules(program->normal).isEmpty(),
             qPrintable(webEngineModules(program->normal).join(QLatin1Char(' '))));
    QVERIFY(!program->normal.contains(QStringLiteral("sak_web_host.dll")));
}

void WebHostDllLayoutTest::policyDll_importsNoWebEngine() {
    const auto policy = sak::test::readPeImportNames(builtFile("sak_web_host_policy.dll"));
    QVERIFY2(policy.has_value(), policy.has_value() ? "" : qPrintable(policy.error()));
    QVERIFY2(webEngineModules(policy->normal + policy->delayed).isEmpty(),
             qPrintable(policy->normal.join(QLatin1Char(' '))));
    QVERIFY(!policy->normal.contains(QStringLiteral("sak_web_host.dll")));
    QVERIFY(policy->normal.contains(QStringLiteral("qt6core.dll")) ||
            policy->normal.contains(QStringLiteral("qt6cored.dll")));
}

void WebHostDllLayoutTest::glueDll_sharesThePolicyDll() {
    const QString glue = builtFile("sak_web_host.dll");
    if constexpr (kWebHostBuilt) {
        const auto imports = sak::test::readPeImportNames(glue);
        QVERIFY2(imports.has_value(), imports.has_value() ? "" : qPrintable(imports.error()));
        QVERIFY2(imports->normal.contains(QStringLiteral("sak_web_host_policy.dll")),
                 qPrintable(imports->normal.join(QLatin1Char(' '))));
    } else {
        // Configured without SAK_WEB_HOST (CI today): no glue, and none left beside the programs
        // by another configuration (it would be unpinned, and an elevation would refuse it).
        QVERIFY2(!QFile::exists(glue), "a sak_web_host.dll this build did not make is here");
    }
}

QTEST_GUILESS_MAIN(WebHostDllLayoutTest)

#include "test_web_host_dll_layout.moc"
