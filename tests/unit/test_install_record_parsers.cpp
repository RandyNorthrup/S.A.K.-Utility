// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_install_record_parsers.cpp
/// @brief The Inno Setup log, NSIS log and install-root readers.
///
/// The Inno Setup and install-root cases are ported from WinAppMigrator's own tests (MIT,
/// Copyright (c) 2026 Randy Northrup; crates/winappmigrator-core/src/install_source.rs), with the
/// fixtures built byte by byte here. Where WinAppMigrator stops quietly at malformed data and keeps
/// what it read, these readers refuse the whole log, so those cases assert std::nullopt.

#include "sak/install_record_parsers.h"

#include <QtTest/QtTest>

#include <cstdint>
#include <cstring>

using namespace sak;

namespace {

constexpr int kInnoHeaderLength = 448;
constexpr int kInnoEndOffsetField = 328;
constexpr std::uint16_t kDeleteFile = 0x82;
constexpr std::uint16_t kRegDeleteEntireKey = 0x86;
constexpr std::uint16_t kRegDeleteKeyIfEmpty = 0x88;
constexpr std::uint16_t kRegDeleteValue = 0x89;
constexpr char kStringEnd = static_cast<char>(0xFF);
constexpr char kStringLength32 = static_cast<char>(0xFE);

template <typename T>
void appendLittleEndian(QByteArray& out, T value) {
    char bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    out.append(bytes, sizeof(T));
}

/// One record: a 16-bit type, 32-bit extra data, 32-bit size, then the data.
QByteArray innoRecord(std::uint16_t kind, std::uint32_t extra, const QByteArray& data) {
    QByteArray record;
    appendLittleEndian(record, kind);
    appendLittleEndian(record, extra);
    appendLittleEndian(record, static_cast<std::uint32_t>(data.size()));
    record.append(data);
    return record;
}

/// The string form a Unicode log uses: 0xFE, a negative byte count, UTF-16 text.
QByteArray innoUnicodeStrings(const QStringList& strings) {
    QByteArray data;
    for (const QString& text : strings) {
        const QByteArray bytes(reinterpret_cast<const char*>(text.utf16()), text.size() * 2);
        data.append(kStringLength32);
        appendLittleEndian(data, static_cast<std::int32_t>(-bytes.size()));
        data.append(bytes);
    }
    data.append(kStringEnd);
    return data;
}

/// The string form an old ANSI log uses: one length byte, then the text.
QByteArray innoAnsiStrings(const QStringList& strings) {
    QByteArray data;
    for (const QString& text : strings) {
        const QByteArray bytes = text.toLatin1();
        data.append(static_cast<char>(bytes.size()));
        data.append(bytes);
    }
    data.append(kStringEnd);
    return data;
}

/// A whole log: the header, then @p body cut into size-checked blocks of @p blockSize.
QByteArray innoLog(const QByteArray& body, int blockSize) {
    QByteArray log("Inno Setup Uninstall Log (b) 64-bit");
    log.resize(kInnoHeaderLength, '\0');
    for (qsizetype offset = 0; offset < body.size(); offset += blockSize) {
        const QByteArray block = body.mid(offset, blockSize);
        appendLittleEndian(log, static_cast<std::uint32_t>(block.size()));
        appendLittleEndian(log, ~static_cast<std::uint32_t>(block.size()));
        appendLittleEndian(log, std::uint32_t{0});
        log.append(block);
    }
    const auto end = static_cast<std::uint32_t>(log.size());
    std::memcpy(log.data() + kInnoEndOffsetField, &end, sizeof(end));
    return log;
}

QByteArray utf16WithBom(const QString& text) {
    QByteArray out("\xFF\xFE", 2);
    out.append(reinterpret_cast<const char*>(text.utf16()), text.size() * 2);
    return out;
}

InstallRoots rootsOf(const QStringList& files, const QString& publisher, const QString& display) {
    return minimalInstallRoots(files, ProductNames{display, publisher});
}

}  // namespace

class TestInstallRecordParsers : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Inno Setup (ported) --
    void recognizesInnoLogNames();
    void parsesUnicodeLogsPastTheBytesThatFollowEachPath();
    void parsesOldAnsiLogs();
    void recordsMayStraddleBlocks();
    void longPathsLoseTheirPrefixAndRepeatsAreDropped();
    void recordsRegistryKeysWithTheirRootAndView();
    void aRecordNamingNoKeyIsIgnored();
    void unrecognizedFramingIsRefused();
    void truncatedLogsAreRefusedNeverRead();
    // -- Inno Setup (malformed input fails closed) --
    void aBlockFailingItsSizeCheckRefusesTheLog();
    void anEndOffsetPastTheFileRefusesTheLog();
    void aStringRunningPastItsRecordRefusesTheLog();
    void aStringListWithoutItsEndMarkerRefusesTheLog();
    void aLogNamingNothingIsRefused();
    // -- NSIS --
    void nsisLogListsAbsolutePaths();
    void nsisUtf16LogWithBomIsRead();
    void nsisLogWithAnUnknownLineIsRefused();
    void nsisLogWithTraversalOrStreamIsRefused();
    void nsisLogListingNothingIsRefused();
    // -- Install roots (ported) --
    void collapsesNestedInstallRoots();
    void commonFilesRootIsVendorScoped();
    void aFileUnderASharedFolderNeverClaimsTheFolder();
    void aFolderDirectlyOnADriveIsARootAndTheDriveIsNot();
    void aFileDirectlyInASharedFolderIsKeptByItself();
    void aFolderThatOnlyJoinsSubfoldersIsNotClaimedWhole();
    void aVendorFolderSplitsIntoItsRecordedProducts();
    void aVendorFolderHoldingRecordedFilesDirectlyIsTheProgramsOwn();
    void thePerUserProgramsFolderIsNotARoot();
    void aRootMovesUpFromAGenericFolderButNotIntoASharedOne();
    void anMsiComponentKeyedOnAFolderNamesThatFolder();
    void aFolderKeyAboveRecordedFilesDoesNotClaimTheFolder();
    void filesOnSeveralDrivesKeepSeparateRoots();
};

// -- Inno Setup ---------------------------------------------------------------------------------

void TestInstallRecordParsers::recognizesInnoLogNames() {
    QVERIFY(isInnoLogName(QStringLiteral("unins000.dat")));
    QVERIFY(isInnoLogName(QStringLiteral("UNINS042.DAT")));
    QVERIFY(!isInnoLogName(QStringLiteral("uninstall.exe")));
    QVERIFY(!isInnoLogName(QStringLiteral("unins000.exe")));
    QVERIFY(!isInnoLogName(QStringLiteral("uninsXYZ.dat")));
}

void TestInstallRecordParsers::parsesUnicodeLogsPastTheBytesThatFollowEachPath() {
    // The real Git for Windows failure: a path's end marker 0xFF and the next record's type 0x82
    // read as one UTF-16 unit, U+82FF, a CJK letter that looks like path text.
    const QString first = QStringLiteral("C:\\Program Files\\Git\\etc\\package-versions.txt");
    const QString second = QStringLiteral("C:\\Program Files\\Git\\git-bash.exe");
    QByteArray body = innoRecord(0x10,
                                 0,
                                 innoUnicodeStrings({QStringLiteral("PC"),
                                                     QStringLiteral("me"),
                                                     QStringLiteral("C:\\Program Files\\Git")}));
    body.append(innoRecord(kDeleteFile, 0x800, innoUnicodeStrings({first})));
    body.append(innoRecord(kDeleteFile, 0x800, innoUnicodeStrings({second})));
    const auto parsed = parseInnoUninstallLog(innoLog(body, 4096));
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->files, (QStringList{first, second}));
}

void TestInstallRecordParsers::parsesOldAnsiLogs() {
    // 0x2E is both a valid length and a path character.
    const QString path = QStringLiteral("C:\\Program Files (x86)\\TouchOSC Bridge\\Bridge.exe");
    QByteArray body = innoRecord(kDeleteFile, 0, innoAnsiStrings({path, {}, {}, {}}));
    body.append(innoRecord(
        kDeleteFile,
        0,
        innoAnsiStrings({QStringLiteral("C:\\Program Files (x86)\\TouchOSC Bridge\\readme.txt")})));
    const auto parsed = parseInnoUninstallLog(innoLog(body, 4096));
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->files.first(), path);
    QCOMPARE(parsed->files.size(), 2);
}

void TestInstallRecordParsers::recordsMayStraddleBlocks() {
    const QString path =
        QStringLiteral("C:\\Program Files\\Demo\\a-file-with-a-rather-long-name.dll");
    const auto parsed =
        parseInnoUninstallLog(innoLog(innoRecord(kDeleteFile, 0, innoUnicodeStrings({path})), 16));
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->files, QStringList{path});
}

void TestInstallRecordParsers::longPathsLoseTheirPrefixAndRepeatsAreDropped() {
    QByteArray body;
    for (int round = 0; round < 2; ++round) {
        body.append(innoRecord(kDeleteFile,
                               0x80,
                               innoUnicodeStrings({QStringLiteral(
                                   "\\\\?\\C:\\Program Files\\GIMP 3\\bin\\gimp.exe")})));
    }
    const auto parsed = parseInnoUninstallLog(innoLog(body, 4096));
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->files,
             QStringList{QStringLiteral("C:\\Program Files\\GIMP 3\\bin\\gimp.exe")});
}

void TestInstallRecordParsers::recordsRegistryKeysWithTheirRootAndView() {
    QByteArray body = innoRecord(kRegDeleteKeyIfEmpty,
                                 0x81'00'00'02,
                                 innoUnicodeStrings({QStringLiteral("Software\\GitForWindows")}));
    body.append(innoRecord(kRegDeleteValue,
                           0x81'00'00'01,
                           innoUnicodeStrings({QStringLiteral("Software\\RegisteredApplications"),
                                               QStringLiteral("GIMP 3")})));
    body.append(innoRecord(
        kRegDeleteEntireKey, 0x80'00'00'00, innoAnsiStrings({QStringLiteral("*\\shell\\HxD")})));
    body.append(innoRecord(
        kRegDeleteEntireKey, 0x80'00'00'02, innoAnsiStrings({QStringLiteral("Software\\Tickr")})));
    const auto parsed = parseInnoUninstallLog(innoLog(body, 4096));
    QVERIFY(parsed.has_value());
    QVERIFY(parsed->files.isEmpty());
    const QVector<RecordedRegistryEntry> expected = {
        {QStringLiteral("HKLM\\Software\\GitForWindows"), QString(), true, false},
        {QStringLiteral("HKCU\\Software\\RegisteredApplications"),
         QStringLiteral("GIMP 3"),
         false,
         false},
        {QStringLiteral("HKCR\\*\\shell\\HxD"), QString(), true, true},
        {QStringLiteral("HKLM\\Software\\Tickr"), QString(), true, true},
    };
    QCOMPARE(parsed->registry, expected);
}

void TestInstallRecordParsers::aRecordNamingNoKeyIsIgnored() {
    // Trimmed, "\" would mean the root of the hive, and deleting that takes everything. A key of
    // HKEY_USERS (root 3) is another account's. Neither is used; the file record still is.
    QByteArray body =
        innoRecord(kRegDeleteEntireKey, 0x81'00'00'02, innoUnicodeStrings({QStringLiteral("\\")}));
    body.append(innoRecord(
        kRegDeleteEntireKey, 0x81'00'00'03, innoUnicodeStrings({QStringLiteral("S-1-5-18\\Foo")})));
    body.append(
        innoRecord(kDeleteFile, 0, innoUnicodeStrings({QStringLiteral("C:\\Demo\\a.exe")})));
    const auto parsed = parseInnoUninstallLog(innoLog(body, 4096));
    QVERIFY(parsed.has_value());
    QVERIFY(parsed->registry.isEmpty());
    QCOMPARE(parsed->files.size(), 1);
}

void TestInstallRecordParsers::unrecognizedFramingIsRefused() {
    QByteArray log("Inno Setup Uninstall Log (b)");
    log.resize(kInnoHeaderLength + 64, static_cast<char>(0xAB));
    QVERIFY(!parseInnoUninstallLog(log).has_value());
    QVERIFY(!parseInnoUninstallLog(QByteArray("short")).has_value());
    QByteArray not_inno =
        innoLog(innoRecord(kDeleteFile, 0, innoUnicodeStrings({QStringLiteral("C:\\a")})), 4096);
    not_inno.replace(0, 4, "Nope");
    QVERIFY(!parseInnoUninstallLog(not_inno).has_value());
}

void TestInstallRecordParsers::truncatedLogsAreRefusedNeverRead() {
    const QByteArray body = innoRecord(
        kDeleteFile, 0, innoUnicodeStrings({QStringLiteral("C:\\Program Files\\Demo\\app.exe")}));
    for (qsizetype cut = 0; cut < body.size(); ++cut) {
        // A record cut short anywhere is malformed: the whole log is refused, never half-read.
        QVERIFY2(!parseInnoUninstallLog(innoLog(body.left(cut), 4096)).has_value(),
                 qPrintable(QString::number(cut)));
    }
    QVERIFY(parseInnoUninstallLog(innoLog(body, 4096)).has_value());
}

void TestInstallRecordParsers::aBlockFailingItsSizeCheckRefusesTheLog() {
    QByteArray log = innoLog(
        innoRecord(kDeleteFile, 0, innoUnicodeStrings({QStringLiteral("C:\\Demo\\a.exe")})), 4096);
    log[kInnoHeaderLength + 4] = static_cast<char>(log.at(kInnoHeaderLength + 4) ^ 0x01);
    QVERIFY(!parseInnoUninstallLog(log).has_value());
}

void TestInstallRecordParsers::anEndOffsetPastTheFileRefusesTheLog() {
    QByteArray log = innoLog(
        innoRecord(kDeleteFile, 0, innoUnicodeStrings({QStringLiteral("C:\\Demo\\a.exe")})), 4096);
    const auto end = static_cast<std::uint32_t>(log.size() + 1);
    std::memcpy(log.data() + kInnoEndOffsetField, &end, sizeof(end));
    QVERIFY(!parseInnoUninstallLog(log).has_value());
}

void TestInstallRecordParsers::aStringRunningPastItsRecordRefusesTheLog() {
    QByteArray strings;
    strings.append(kStringLength32);
    appendLittleEndian(strings, std::int32_t{-1000});  // 1000 bytes of UTF-16 that are not there
    strings.append("C\0:\0", 4);
    strings.append(kStringEnd);
    QVERIFY(!parseInnoUninstallLog(innoLog(innoRecord(kDeleteFile, 0, strings), 4096)).has_value());
}

void TestInstallRecordParsers::aStringListWithoutItsEndMarkerRefusesTheLog() {
    QByteArray strings = innoAnsiStrings({QStringLiteral("C:\\Demo\\a.exe")});
    strings.chop(1);
    QVERIFY(!parseInnoUninstallLog(innoLog(innoRecord(kDeleteFile, 0, strings), 4096)).has_value());
}

void TestInstallRecordParsers::aLogNamingNothingIsRefused() {
    const QByteArray body = innoRecord(0x10, 0, innoUnicodeStrings({QStringLiteral("PC")}));
    QVERIFY(!parseInnoUninstallLog(innoLog(body, 4096)).has_value());
}

// -- NSIS ---------------------------------------------------------------------------------------

void TestInstallRecordParsers::nsisLogListsAbsolutePaths() {
    const auto parsed = parseNsisUninstallLog(
        QByteArray("=========== Uninstaller Log please do not edit this file ===========\r\n"
                   ";AdvUninstLog\r\n"
                   "C:\\Program Files\\Demo\\app.exe\r\n"
                   "\r\n"
                   "C:\\Program Files\\Demo\\plugins\r\n"
                   "C:\\Program Files\\Demo\\app.exe\r\n"));
    QVERIFY(parsed.has_value());
    QCOMPARE(*parsed,
             (QStringList{QStringLiteral("C:\\Program Files\\Demo\\app.exe"),
                          QStringLiteral("C:\\Program Files\\Demo\\plugins")}));
}

void TestInstallRecordParsers::nsisUtf16LogWithBomIsRead() {
    const auto parsed = parseNsisUninstallLog(
        utf16WithBom(QStringLiteral("C:\\Program Files\\D\u00e9mo\\app.exe\r\n")));
    QVERIFY(parsed.has_value());
    QCOMPARE(*parsed, QStringList{QStringLiteral("C:\\Program Files\\D\u00e9mo\\app.exe")});
}

void TestInstallRecordParsers::nsisLogWithAnUnknownLineIsRefused() {
    // Not a format this reads: nothing in it is used, rather than the lines that look like paths.
    QVERIFY(!parseNsisUninstallLog(QByteArray("C:\\Program Files\\Demo\\app.exe\r\n"
                                              "Extract: app.exe... 100%\r\n"))
                 .has_value());
    QVERIFY(!parseNsisUninstallLog(QByteArray("\\\\server\\share\\app.exe\r\n")).has_value());
    QVERIFY(!parseNsisUninstallLog(QByteArray("Demo\\app.exe\r\n")).has_value());
}

void TestInstallRecordParsers::nsisLogWithTraversalOrStreamIsRefused() {
    QVERIFY(!parseNsisUninstallLog(QByteArray("C:\\Program Files\\Demo\\..\\..\\Windows\r\n"))
                 .has_value());
    QVERIFY(!parseNsisUninstallLog(QByteArray("C:\\Program Files\\Demo\\a.exe:stream\r\n"))
                 .has_value());
    QVERIFY(!parseNsisUninstallLog(QByteArray("C:\\Program Files\\Demo\\*\r\n")).has_value());
    QVERIFY(!parseNsisUninstallLog(QByteArray("C:\\Demo\\a\x01"
                                              "b\r\n"))
                 .has_value());
}

void TestInstallRecordParsers::nsisLogListingNothingIsRefused() {
    QVERIFY(!parseNsisUninstallLog(QByteArray(";AdvUninstLog\r\n\r\n")).has_value());
    QVERIFY(!parseNsisUninstallLog(QByteArray()).has_value());
}

// -- Install roots ------------------------------------------------------------------------------

void TestInstallRecordParsers::collapsesNestedInstallRoots() {
    const InstallRoots roots =
        rootsOf({QStringLiteral("C:\\Program Files\\Inkscape\\bin\\inkscape.exe"),
                 QStringLiteral("C:\\Program Files\\Inkscape\\share\\icons\\a.svg"),
                 QStringLiteral("C:\\ProgramData\\Inkscape\\config.ini")},
                QStringLiteral("Inkscape Project"),
                QStringLiteral("Inkscape"));
    QCOMPARE(roots.folders,
             (QStringList{QStringLiteral("C:\\Program Files\\Inkscape"),
                          QStringLiteral("C:\\ProgramData\\Inkscape")}));
    QVERIFY(roots.loose_files.isEmpty());
}

void TestInstallRecordParsers::commonFilesRootIsVendorScoped() {
    const InstallRoots roots = rootsOf(
        {QStringLiteral("C:\\Program Files (x86)\\Common Files\\Esoteric Technologies\\shared.dll"),
         QStringLiteral("C:\\Program Files (x86)\\SolarFire9\\SolarFire.exe")},
        {},
        QStringLiteral("Solar Fire 9"));
    QCOMPARE(
        roots.folders,
        (QStringList{QStringLiteral("C:\\Program Files (x86)\\Common Files\\Esoteric Technologies"),
                     QStringLiteral("C:\\Program Files (x86)\\SolarFire9")}));
}

void TestInstallRecordParsers::aFileUnderASharedFolderNeverClaimsTheFolder() {
    // Cocos Dashboard recorded a file under C:\ProgramData\Microsoft and took all 10.67 GB of it.
    const InstallRoots roots =
        rootsOf({QStringLiteral("C:\\CocosDashboard\\CocosDashboard.exe"),
                 QStringLiteral("C:\\CocosDashboard\\resources\\app.asar"),
                 QStringLiteral("C:\\ProgramData\\Microsoft\\Cocos\\state.dat"),
                 QStringLiteral("C:\\ProgramData\\Microsoft\\Other\\more.dat")},
                QStringLiteral("Xiamen Yaji Software Co., Ltd."),
                QStringLiteral("Cocos Dashboard"));
    QCOMPARE(roots.folders,
             (QStringList{QStringLiteral("C:\\CocosDashboard"),
                          QStringLiteral("C:\\ProgramData\\Microsoft\\Cocos"),
                          QStringLiteral("C:\\ProgramData\\Microsoft\\Other")}));
}

void TestInstallRecordParsers::aFolderDirectlyOnADriveIsARootAndTheDriveIsNot() {
    const InstallRoots roots = rootsOf({QStringLiteral("C:\\CocosDashboard\\ffmpeg.dll"),
                                        QStringLiteral("C:\\CocosDashboard\\locales\\am.pak"),
                                        QStringLiteral("C:\\stray.ini")},
                                       {},
                                       QStringLiteral("Cocos Dashboard"));
    QCOMPARE(roots.folders, QStringList{QStringLiteral("C:\\CocosDashboard")});
    QCOMPARE(roots.loose_files, QStringList{QStringLiteral("C:\\stray.ini")});
}

void TestInstallRecordParsers::aFileDirectlyInASharedFolderIsKeptByItself() {
    const InstallRoots roots = rootsOf({QStringLiteral("C:\\Program Files\\Common Files\\demo.dll"),
                                        QStringLiteral("C:\\Program Files\\Demo\\demo.exe")},
                                       {},
                                       QStringLiteral("Demo"));
    QCOMPARE(roots.folders, QStringList{QStringLiteral("C:\\Program Files\\Demo")});
    QCOMPARE(roots.loose_files,
             QStringList{QStringLiteral("C:\\Program Files\\Common Files\\demo.dll")});
}

void TestInstallRecordParsers::aFolderThatOnlyJoinsSubfoldersIsNotClaimedWhole() {
    // The ODBC driver's files share "Microsoft SQL Server" with LocalDB.
    InstallRoots roots = rootsOf(
        {QStringLiteral("C:\\Program Files\\Microsoft SQL Server\\Client SDK\\ODBC\\170\\odbc.dll"),
         QStringLiteral("C:\\Program Files\\Microsoft SQL Server\\170\\Shared\\x.dll")},
        QStringLiteral("Microsoft Corporation"),
        QStringLiteral("Microsoft ODBC Driver 17 for SQL Server"));
    QCOMPARE(roots.folders,
             (QStringList{QStringLiteral("C:\\Program Files\\Microsoft SQL Server\\170\\Shared"),
                          QStringLiteral(
                              "C:\\Program Files\\Microsoft SQL Server\\Client SDK\\ODBC\\170")}));
    // Named for the program, the same shape is its own folder.
    roots = rootsOf({QStringLiteral("C:\\Program Files\\Inkscape\\share\\a.svg"),
                     QStringLiteral("C:\\Program Files\\Inkscape\\lib\\b.dll")},
                    {},
                    QStringLiteral("Inkscape"));
    QCOMPARE(roots.folders, QStringList{QStringLiteral("C:\\Program Files\\Inkscape")});
}

void TestInstallRecordParsers::aVendorFolderSplitsIntoItsRecordedProducts() {
    const InstallRoots roots =
        rootsOf({QStringLiteral("C:\\Program Files\\NVIDIA Corporation\\NvContainer\\a.dll"),
                 QStringLiteral("C:\\Program Files\\NVIDIA Corporation\\NVIDIA app\\b.exe")},
                QStringLiteral("NVIDIA Corporation"),
                QStringLiteral("NVIDIA App 11.0.4.526"));
    // Sorted without case (WinAppMigrator's own test sorts with it).
    QCOMPARE(roots.folders,
             (QStringList{QStringLiteral("C:\\Program Files\\NVIDIA Corporation\\NvContainer"),
                          QStringLiteral("C:\\Program Files\\NVIDIA Corporation\\NVIDIA app")}));
}

void TestInstallRecordParsers::aVendorFolderHoldingRecordedFilesDirectlyIsTheProgramsOwn() {
    const InstallRoots roots = rootsOf({QStringLiteral("C:\\Program Files\\Acme\\bar.exe"),
                                        QStringLiteral("C:\\Program Files\\Acme\\plugins\\p.dll")},
                                       QStringLiteral("Acme Corp"),
                                       QStringLiteral("Bar"));
    QCOMPARE(roots.folders, QStringList{QStringLiteral("C:\\Program Files\\Acme")});
}

void TestInstallRecordParsers::thePerUserProgramsFolderIsNotARoot() {
    const InstallRoots roots = rootsOf(
        {QStringLiteral("X:\\Users\\me\\AppData\\Local\\Programs\\Microsoft VS Code\\Code.exe"),
         QStringLiteral("X:\\Users\\me\\AppData\\Local\\Programs\\Microsoft VS "
                        "Code\\2c33b50b16\\resources\\app\\main.js")},
        QStringLiteral("Microsoft Corporation"),
        QStringLiteral("Microsoft Visual Studio Code (User)"));
    QCOMPARE(roots.folders,
             QStringList{
                 QStringLiteral("X:\\Users\\me\\AppData\\Local\\Programs\\Microsoft VS Code")});
}

void TestInstallRecordParsers::aRootMovesUpFromAGenericFolderButNotIntoASharedOne() {
    QCOMPARE(
        rootsOf({QStringLiteral("C:\\Program Files\\Foo\\bin\\foo.exe")}, {}, QStringLiteral("Foo"))
            .folders,
        QStringList{QStringLiteral("C:\\Program Files\\Foo")});
    QCOMPARE(rootsOf({QStringLiteral("C:\\Program Files\\bin\\foo.exe")}, {}, QStringLiteral("Foo"))
                 .folders,
             QStringList{QStringLiteral("C:\\Program Files\\bin")});
    QCOMPARE(rootsOf({QStringLiteral("C:\\Program Files\\Acme\\bin\\foo.exe")},
                     QStringLiteral("Acme Corp"),
                     QStringLiteral("Foo"))
                 .folders,
             QStringList{QStringLiteral("C:\\Program Files\\Acme\\bin")});
}

void TestInstallRecordParsers::anMsiComponentKeyedOnAFolderNamesThatFolder() {
    QCOMPARE(rootsOf({QStringLiteral("C:\\Program Files\\PowerShell\\7\\")},
                     {},
                     QStringLiteral("PowerShell 7"))
                 .folders,
             QStringList{QStringLiteral("C:\\Program Files\\PowerShell\\7")});
}

void TestInstallRecordParsers::aFolderKeyAboveRecordedFilesDoesNotClaimTheFolder() {
    const InstallRoots roots =
        rootsOf({QStringLiteral("C:\\Program Files\\Microsoft SQL Server\\"),
                 QStringLiteral(
                     "C:\\Program Files\\Microsoft SQL Server\\Client SDK\\ODBC\\170\\odbc.dll")},
                QStringLiteral("Microsoft Corporation"),
                QStringLiteral("Microsoft ODBC Driver 17 for SQL Server"));
    QCOMPARE(roots.folders,
             QStringList{
                 QStringLiteral("C:\\Program Files\\Microsoft SQL Server\\Client SDK\\ODBC\\170")});
}

void TestInstallRecordParsers::filesOnSeveralDrivesKeepSeparateRoots() {
    QCOMPARE(rootsOf({QStringLiteral("C:\\Tools\\a.exe"), QStringLiteral("D:\\Data\\b.db")},
                     {},
                     QStringLiteral("Demo"))
                 .folders,
             (QStringList{QStringLiteral("C:\\Tools"), QStringLiteral("D:\\Data")}));
}

QTEST_MAIN(TestInstallRecordParsers)
#include "test_install_record_parsers.moc"
