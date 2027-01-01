// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_app_scanner.cpp
/// @brief Unit tests for AppScanner

#include "sak/app_scanner.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <optional>

using namespace sak;

namespace {

/// Every entry of @p folder, hidden and system ones included.
QStringList entriesOf(const QString& folder) {
    return QDir(folder).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                                  QDir::System);
}

}  // namespace

class TestAppScanner : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // The scan runs the bundled choco.exe, which makes %TEMP%\chocolatey and leaves it there. The
    // app points TMP and TEMP at its own run folder and removes that at exit
    // (app_paths::establishSessionTempDirectory); this test does the same with a folder of its own,
    // so the TEMP it was given gains nothing.
    void initTestCase();
    void cleanupTestCase();

    void construction_default();
    void appInfo_defaults();
    void appInfo_confidence_defaults();
    void appInfo_source_defaults();
    void appInfo_versionLocking_defaults();
    void appInfo_fieldAssignment();
    void scanRegistry_returnsInstalledPrograms();
    void scanAll_returnsNonEmpty();

    // Anti-hijack: AppX scan must invoke PowerShell by absolute System32 path.
    void composePowerShellPath_absoluteUnderSystemRoot();

    // Anti-hijack: the Windows root comes from the OS, not %SystemRoot% env.
    void authoritativeWindowsRoot_fromOsNotEnv();

    // Review 3 (N9): the backup wizard listed "CN=Microsoft Corporation, O=Micro...".
    void appxPublisherIsTheOrganisation();

private:
    QString m_given_temp;
    QByteArray m_given_tmp_value;
    QByteArray m_given_temp_value;
    QStringList m_given_entries;
    std::optional<QTemporaryDir> m_run_temp;
};

void TestAppScanner::initTestCase() {
    m_given_temp = QDir::tempPath();
    m_given_tmp_value = qgetenv("TMP");
    m_given_temp_value = qgetenv("TEMP");
    m_given_entries = entriesOf(m_given_temp);
    m_run_temp.emplace(QDir(m_given_temp).filePath(QStringLiteral("app-scanner-XXXXXX")));
    QVERIFY(m_run_temp->isValid());
    const QByteArray native = QDir::toNativeSeparators(m_run_temp->path()).toLocal8Bit();
    QVERIFY(qputenv("TMP", native) && qputenv("TEMP", native));
}

void TestAppScanner::cleanupTestCase() {
    QVERIFY(qputenv("TMP", m_given_tmp_value) && qputenv("TEMP", m_given_temp_value));
    QVERIFY(m_run_temp.has_value());
    QVERIFY2(m_run_temp->remove(), qPrintable(m_run_temp->path()));
    m_run_temp.reset();
    QCOMPARE(entriesOf(m_given_temp), m_given_entries);
}

void TestAppScanner::construction_default() {
    AppScanner scanner;
    QVERIFY(std::is_default_constructible_v<AppScanner>);
    QVERIFY(std::is_destructible_v<AppScanner>);
}

void TestAppScanner::appInfo_defaults() {
    AppScanner::AppInfo info;
    QVERIFY(info.name.isEmpty());
    QVERIFY(info.version.isEmpty());
    QVERIFY(info.publisher.isEmpty());
    QVERIFY(info.install_date.isEmpty());
    QVERIFY(info.install_location.isEmpty());
    QVERIFY(info.uninstall_string.isEmpty());
    QVERIFY(info.registry_key.isEmpty());
    QVERIFY(info.choco_package.isEmpty());
    QVERIFY(!info.choco_available);
}

void TestAppScanner::appInfo_confidence_defaults() {
    AppScanner::AppInfo info;
    QCOMPARE(info.match_confidence, AppScanner::AppInfo::Confidence::Unknown);
}

void TestAppScanner::appInfo_source_defaults() {
    AppScanner::AppInfo info;
    QCOMPARE(info.source, AppScanner::AppInfo::Source::Registry);
}

void TestAppScanner::appInfo_versionLocking_defaults() {
    AppScanner::AppInfo info;
    QVERIFY(!info.version_locked);
    QVERIFY(info.locked_version.isEmpty());
}

void TestAppScanner::appInfo_fieldAssignment() {
    AppScanner::AppInfo info;
    info.name = QStringLiteral("Test App");
    info.version = QStringLiteral("1.2.3");
    info.publisher = QStringLiteral("Test Publisher");
    info.choco_available = true;
    info.match_confidence = AppScanner::AppInfo::Confidence::High;
    info.source = AppScanner::AppInfo::Source::AppX;
    info.version_locked = true;
    info.locked_version = QStringLiteral("1.0.0");

    QCOMPARE(info.name, QStringLiteral("Test App"));
    QCOMPARE(info.version, QStringLiteral("1.2.3"));
    QCOMPARE(info.publisher, QStringLiteral("Test Publisher"));
    QVERIFY(info.choco_available);
    QCOMPARE(info.match_confidence, AppScanner::AppInfo::Confidence::High);
    QCOMPARE(info.source, AppScanner::AppInfo::Source::AppX);
    QVERIFY(info.version_locked);
    QCOMPARE(info.locked_version, QStringLiteral("1.0.0"));
}

void TestAppScanner::scanRegistry_returnsInstalledPrograms() {
    AppScanner scanner;
    const auto programs = scanner.scanRegistry();

    QVERIFY2(!programs.empty(), "Every Windows system should have registry-installed programs");

    for (const auto& prog : programs) {
        QVERIFY2(!prog.name.isEmpty(), "Each scanned program must have a name");
        QCOMPARE(prog.source, AppScanner::AppInfo::Source::Registry);
    }
}

void TestAppScanner::scanAll_returnsNonEmpty() {
    AppScanner scanner;
    const auto programs = scanner.scanAll();

    QVERIFY2(!programs.empty(), "scanAll should find installed programs on any Windows system");
}

void TestAppScanner::composePowerShellPath_absoluteUnderSystemRoot() {
    // Empty SystemRoot -> fail closed (never run a bare powershell.exe).
    QVERIFY(AppScanner::composePowerShellPath(QString()).isEmpty());

    const QString path = AppScanner::composePowerShellPath(QStringLiteral("C:\\Windows"));
    QVERIFY(!path.isEmpty());
    // Pin the full normalized path: !isEmpty and isAbsolutePath both pass on an un-normalized
    // "C:\Windows/System32/..." too, so they miss a dropped cleanPath -- the function's whole job.
    QCOMPARE(path, QStringLiteral("C:/Windows/System32/WindowsPowerShell/v1.0/powershell.exe"));
    // Must be an absolute, rooted path -- not a bare executable name.
    QVERIFY(QDir::isAbsolutePath(path));
}

void TestAppScanner::authoritativeWindowsRoot_fromOsNotEnv() {
    const QString root = AppScanner::authoritativeWindowsRoot();
    // The OS API must return a concrete, absolute Windows directory,
    // independent of (and unspoofable via) the %SystemRoot% environment variable.
    QVERIFY(!root.isEmpty());
    QVERIFY(QDir::isAbsolutePath(root));
    // Composing PowerShell from the OS-resolved root yields a rooted System32 path.
    const QString ps = AppScanner::composePowerShellPath(root);
    QVERIFY(QDir::isAbsolutePath(ps));
    QVERIFY(ps.endsWith(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe")));
}

void TestAppScanner::appxPublisherIsTheOrganisation() {
    QJsonObject row;
    row.insert(QStringLiteral("Name"), QStringLiteral("Microsoft.WindowsCalculator"));
    row.insert(QStringLiteral("Version"), QStringLiteral("11.2405.2.0"));
    row.insert(QStringLiteral("Publisher"),
               QStringLiteral("CN=Microsoft Corporation, O=Microsoft Corporation, L=Redmond, "
                              "S=Washington, C=US"));
    const AppScanner::AppInfo app = AppScanner::appxAppFromJson(row);
    QCOMPARE(app.name, QStringLiteral("Microsoft.WindowsCalculator"));
    QCOMPARE(app.publisher, QStringLiteral("Microsoft Corporation"));
    QVERIFY(app.source == AppScanner::AppInfo::Source::AppX);
}

QTEST_MAIN(TestAppScanner)
#include "test_app_scanner.moc"
