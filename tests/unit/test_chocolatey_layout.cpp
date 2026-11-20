// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_chocolatey_layout.cpp
/// @brief What Chocolatey installs lives in data\chocolatey, never among S.A.K.'s program files.
///
/// L5's live run on v0.9.3 (2026-11-16): `choco install 7zip` wrote unsigned shims (7z.exe,
/// 7zG.exe) into tools\chocolatey\bin, and from then on every elevation refused to start. These
/// tests pin the move of that state out of the program folder, the install root's preparation, and
/// that a file Chocolatey did not make (one planted beside choco.exe) is NOT moved, so the
/// integrity check still sees it and refuses it.

#include "sak/chocolatey_layout.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace sak::chocolatey_layout;

namespace {

bool writeFile(const QString& path, const QByteArray& bytes = QByteArray("x")) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// The bundle as a package ships it (scripts/stage_portable_release.ps1): choco.exe and its bin\
/// and redirects\ copies, helpers, tools, config, its own package in lib\, and the empty
/// .chocolatey and logs folders an older package made for the old install root.
void writeShippedBundle(const QString& bundle) {
    writeFile(bundle + QStringLiteral("/choco.exe"));
    writeFile(bundle + QStringLiteral("/bin/choco.exe"));
    writeFile(bundle + QStringLiteral("/redirects/choco.exe"));
    writeFile(bundle + QStringLiteral("/helpers/chocolateyInstaller.psm1"), "bundle helper");
    writeFile(bundle + QStringLiteral("/tools/shimgen.exe"), "bundle shimgen");
    writeFile(bundle + QStringLiteral("/config/chocolatey.config"), "bundle config");
    writeFile(bundle + QStringLiteral("/lib/chocolatey/chocolatey.nupkg"), "bundle package");
    QDir().mkpath(bundle + QStringLiteral("/.chocolatey"));
    QDir().mkpath(bundle + QStringLiteral("/logs"));
}

/// A program folder whose bundled Chocolatey ran `choco install 7zip` the old way.
struct LegacyCopy {
    QTemporaryDir dir;
    QString bundle;
    QString root;
    LegacyCopy() {
        const QString base = QFileInfo(dir.path()).canonicalFilePath();
        bundle = base + QStringLiteral("/tools/chocolatey");
        root = base + QStringLiteral("/data/chocolatey");
        writeShippedBundle(bundle);
        // What Chocolatey made: the package, its state, and the shims of its programs.
        writeFile(bundle + QStringLiteral("/lib/7zip.portable/tools/7z.exe"));
        writeFile(bundle + QStringLiteral("/lib/7zip.portable/tools/7zG.exe"));
        writeFile(bundle + QStringLiteral("/.chocolatey/7zip.portable.25.1/.files"));
        writeFile(bundle + QStringLiteral("/extensions/chocolatey-compatibility/ext.dll"));
        writeFile(bundle + QStringLiteral("/bin/7z.exe"));
        writeFile(bundle + QStringLiteral("/bin/7zG.exe"));
        // What Chocolatey did not make: no package holds a program by this name.
        writeFile(bundle + QStringLiteral("/bin/planted.exe"));
    }
};

}  // namespace

class TestChocolateyLayout : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void shimsAreBinProgramsAPackageHolds();
    void installBinFileCallsNameTheirShims();
    void anInstallerPackagesShimsMoveOutToo();
    void legacyStateMovesOutOfTheProgramFolder();
    void aPlantedProgramBesideChocoStaysForTheIntegrityCheck();
    void aBundleAsShippedIsLeftAlone();
    void migrationMergesIntoAnExistingInstallRoot();
    void installRootGetsTheBundlesHelpersEveryRun();
    void installRootGetsTheBundlesToolsEveryRun();
    void installRootGetsChocolateysOwnPackageOnce();
    void installRootKeepsChocolateysOwnConfiguration();
    void installRootIsInTheDataFolder();
    void everyChocoStartGetsThePreparedDataRoot();
};

void TestChocolateyLayout::shimsAreBinProgramsAPackageHolds() {
    const QStringList shims = legacyShims({QStringLiteral("choco.exe"),
                                           QStringLiteral("7z.exe"),
                                           QStringLiteral("7zG.exe"),
                                           QStringLiteral("planted.exe"),
                                           QStringLiteral("_processed.txt")},
                                          {QStringLiteral("7z.exe"),
                                           QStringLiteral("7zg.exe"),
                                           QStringLiteral("choco.exe"),
                                           QStringLiteral("readme.txt")});
    QCOMPARE(shims, (QStringList{QStringLiteral("7z.exe"), QStringLiteral("7zG.exe")}));
}

void TestChocolateyLayout::installBinFileCallsNameTheirShims() {
    const QString script = QStringLiteral(
        "Install-BinFile '7z' $installLocation\\7z.exe\n"
        "  install-binfile \"7zG\" $installLocation\\7zG.exe\r\n"
        "Install-BinFile -Path \"$dir\\tool.exe\" -Name 'xtool'\n"
        "Install-BinFile -Path \"$dir\\nameless.exe\"\n"
        "Uninstall-BinFile -Name \"gone.exe\" -Path $file\n");
    QCOMPARE(binFilesDeclaredIn(script),
             (QStringList{QStringLiteral("7z.exe"),
                          QStringLiteral("7zg.exe"),
                          QStringLiteral("xtool.exe")}));
}

void TestChocolateyLayout::anInstallerPackagesShimsMoveOutToo() {
    // L5's case and the live run of this fix (2026-11-17): `choco install 7zip` is 7zip.install,
    // which runs 7-Zip's installer and asks for shims of programs in Program Files, so lib\ holds
    // no 7z.exe; only its install script names it. Its shims must move, a planted program not.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString base = QFileInfo(dir.path()).canonicalFilePath();
    const QString bundle = base + QStringLiteral("/tools/chocolatey");
    const QString root = base + QStringLiteral("/data/chocolatey");
    writeShippedBundle(bundle);
    QVERIFY(writeFile(bundle + QStringLiteral("/lib/7zip.install/tools/chocolateyInstall.ps1"),
                      "Install-BinFile '7z' $installLocation\\7z.exe\n"
                      "Install-BinFile '7zG' $installLocation\\7zG.exe\n"));
    QVERIFY(writeFile(bundle + QStringLiteral("/lib/7zip.install/7zip.install.nupkg")));
    QVERIFY(writeFile(bundle + QStringLiteral("/bin/7z.exe")));
    QVERIFY(writeFile(bundle + QStringLiteral("/bin/7zG.exe")));
    QVERIFY(writeFile(bundle + QStringLiteral("/bin/planted.exe")));
    const Migration migration = migrateLegacyState(bundle, root);
    QVERIFY2(migration.failed.isEmpty(), qPrintable(migration.failed.join(QLatin1Char('\n'))));
    QVERIFY(!QFileInfo::exists(bundle + QStringLiteral("/bin/7z.exe")));
    QVERIFY(!QFileInfo::exists(bundle + QStringLiteral("/bin/7zG.exe")));
    QVERIFY(QFileInfo::exists(root + QStringLiteral("/bin/7z.exe")));
    QVERIFY(
        QFileInfo::exists(root + QStringLiteral("/lib/7zip.install/tools/chocolateyInstall.ps1")));
    QVERIFY(QFileInfo::exists(bundle + QStringLiteral("/bin/planted.exe")));
    QVERIFY(QFileInfo::exists(bundle + QStringLiteral("/bin/choco.exe")));
}

void TestChocolateyLayout::legacyStateMovesOutOfTheProgramFolder() {
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    const Migration migration = migrateLegacyState(copy.bundle, copy.root);
    QVERIFY2(migration.failed.isEmpty(), qPrintable(migration.failed.join(QLatin1Char('\n'))));
    for (const char* gone : {"/lib/7zip.portable",
                             "/.chocolatey/7zip.portable.25.1",
                             "/extensions/chocolatey-compatibility",
                             "/bin/7z.exe",
                             "/bin/7zG.exe"}) {
        QVERIFY2(!QFileInfo::exists(copy.bundle + QLatin1String(gone)), gone);
    }
    QVERIFY(QFileInfo::exists(copy.root + QStringLiteral("/lib/7zip.portable/tools/7z.exe")));
    QVERIFY(QFileInfo::exists(copy.root + QStringLiteral("/.chocolatey/7zip.portable.25.1")));
    QVERIFY(QFileInfo::exists(copy.root + QStringLiteral("/bin/7z.exe")));
    QVERIFY(QFileInfo::exists(copy.root +
                              QStringLiteral("/extensions/chocolatey-compatibility/ext.dll")));
    // What the bundle ships stays where S.A.K. starts it from: its program, the redirect, its own
    // package, and the folders themselves.
    for (const char* kept : {"/bin/choco.exe",
                             "/choco.exe",
                             "/redirects/choco.exe",
                             "/lib/chocolatey/chocolatey.nupkg",
                             "/.chocolatey",
                             "/logs"}) {
        QVERIFY2(QFileInfo::exists(copy.bundle + QLatin1String(kept)), kept);
    }
    QVERIFY(!QFileInfo::exists(copy.root + QStringLiteral("/redirects")));
}

void TestChocolateyLayout::aPlantedProgramBesideChocoStaysForTheIntegrityCheck() {
    // Moving it would hide it from the integrity check: a planted file stays, and is refused there.
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    (void)migrateLegacyState(copy.bundle, copy.root);
    QVERIFY(QFileInfo::exists(copy.bundle + QStringLiteral("/bin/planted.exe")));
    QVERIFY(!QFileInfo::exists(copy.root + QStringLiteral("/bin/planted.exe")));
}

void TestChocolateyLayout::aBundleAsShippedIsLeftAlone() {
    // The live run of this fix on a fresh package (2026-11-17): the bundle ships lib\chocolatey,
    // redirects\ and empty .chocolatey and logs folders, none of it made by a `choco install`.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString bundle = dir.path() + QStringLiteral("/tools/chocolatey");
    const QString root = dir.path() + QStringLiteral("/data/chocolatey");
    writeShippedBundle(bundle);
    const Migration migration = migrateLegacyState(bundle, root);
    QVERIFY2(migration.moved.isEmpty(), qPrintable(migration.moved.join(QLatin1Char(' '))));
    QVERIFY(migration.failed.isEmpty());
    QVERIFY(!QFileInfo::exists(root));  // nothing to move: no install root made for it
    QVERIFY(QFileInfo::exists(bundle + QStringLiteral("/lib/chocolatey/chocolatey.nupkg")));
    QVERIFY(QFileInfo::exists(bundle + QStringLiteral("/redirects/choco.exe")));
}

void TestChocolateyLayout::migrationMergesIntoAnExistingInstallRoot() {
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    QVERIFY(writeFile(copy.root + QStringLiteral("/lib/7zip.portable/tools/7z.exe"), "newer"));
    QVERIFY(writeFile(copy.root + QStringLiteral("/lib/git/tools/git.exe")));
    const Migration migration = migrateLegacyState(copy.bundle, copy.root);
    // The package already in the install root is the newer: kept, and the old one reported.
    QCOMPARE(readFile(copy.root + QStringLiteral("/lib/7zip.portable/tools/7z.exe")),
             QByteArray("newer"));
    QVERIFY(QFileInfo::exists(copy.root + QStringLiteral("/lib/git/tools/git.exe")));
    QVERIFY(!migration.failed.isEmpty());
    QVERIFY(!manualMoveAdvice(copy.bundle, copy.root).isEmpty());
    QVERIFY(QFileInfo::exists(copy.root + QStringLiteral("/.chocolatey")));
}

void TestChocolateyLayout::installRootGetsTheBundlesHelpersEveryRun() {
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    const QString helper = copy.root + QStringLiteral("/helpers/chocolateyInstaller.psm1");
    QCOMPARE(readFile(helper), QByteArray("bundle helper"));
    // Whatever changed the copy, the next run gets the bundle's bytes back.
    QVERIFY(writeFile(helper, "changed"));
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    QCOMPARE(readFile(helper), QByteArray("bundle helper"));
}

void TestChocolateyLayout::installRootGetsTheBundlesToolsEveryRun() {
    // choco.exe runs shimgen, and the helpers run 7z and checksum, from %ChocolateyInstall%\tools.
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    const QString shimgen = copy.root + QStringLiteral("/tools/shimgen.exe");
    QCOMPARE(readFile(shimgen), QByteArray("bundle shimgen"));
    QVERIFY(writeFile(shimgen, "changed"));
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    QCOMPARE(readFile(shimgen), QByteArray("bundle shimgen"));
}

void TestChocolateyLayout::installRootGetsChocolateysOwnPackageOnce() {
    // Packages name "chocolatey" as a dependency; once there it is Chocolatey's to upgrade.
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    const QString package = copy.root + QStringLiteral("/lib/chocolatey/chocolatey.nupkg");
    QCOMPARE(readFile(package), QByteArray("bundle package"));
    QVERIFY(writeFile(package, "upgraded"));
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    QCOMPARE(readFile(package), QByteArray("upgraded"));
}

void TestChocolateyLayout::installRootKeepsChocolateysOwnConfiguration() {
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    const QString config = copy.root + QStringLiteral("/config/chocolatey.config");
    QCOMPARE(readFile(config), QByteArray("bundle config"));
    QVERIFY(writeFile(config, "a source added"));
    QVERIFY(prepareInstallRoot(copy.bundle, copy.root).has_value());
    QCOMPARE(readFile(config), QByteArray("a source added"));
}

void TestChocolateyLayout::installRootIsInTheDataFolder() {
    QCOMPARE(installRootFor(QStringLiteral("E:\\SAK\\data")),
             QStringLiteral("E:\\SAK\\data\\chocolatey"));
}

// Application Management, the offline deployment install and the installed-apps scan start the
// bundled choco.exe through chocoRunEnvironment. The offline install used to point
// ChocolateyInstall at the bundle itself (tools\chocolatey), which put a package's shims among
// S.A.K.'s program files, the lockout L5 found for Application Management in v0.9.3.
void TestChocolateyLayout::everyChocoStartGetsThePreparedDataRoot() {
    LegacyCopy copy;
    QVERIFY(copy.dir.isValid());
    const QString data = QFileInfo(copy.root).absolutePath();
    QProcessEnvironment base;
    base.insert(QStringLiteral("TEMP"), QStringLiteral("T:\\session"));
    base.insert(QStringLiteral("ChocolateyInstall"), copy.bundle);
    const auto env = chocoRunEnvironment(copy.bundle, data, base);
    QVERIFY2(env.has_value(), qPrintable(env ? QString() : env.error()));
    const QString root = env->value(QStringLiteral("ChocolateyInstall"));
    QCOMPARE(QDir::cleanPath(root), QDir::cleanPath(installRootFor(data)));
    QVERIFY(QDir::cleanPath(root).compare(QDir::cleanPath(copy.bundle), Qt::CaseInsensitive) != 0);
    // Prepared before choco starts: the bundle's helpers are already in it.
    QCOMPARE(readFile(root + QStringLiteral("/helpers/chocolateyInstaller.psm1")),
             QByteArray("bundle helper"));
    // The rest of the caller's environment is kept.
    QCOMPARE(env->value(QStringLiteral("TEMP")), QStringLiteral("T:\\session"));
    // No data folder: choco must not run at all.
    QVERIFY(!chocoRunEnvironment(copy.bundle, QString(), base).has_value());
}

QTEST_MAIN(TestChocolateyLayout)
#include "test_chocolatey_layout.moc"
