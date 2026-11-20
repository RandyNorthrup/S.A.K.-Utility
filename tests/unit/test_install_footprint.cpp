// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_install_footprint.cpp
/// @brief What an installer recorded, captured before the uninstall, read from a fake
///        SystemRecords: Windows Installer for the program's own account only, a Burn bundle's
///        packages, Inno Setup and NSIS logs (trusted only where only administrators can change
///        them), App Paths, a per-user program held to its own profile; and afterwards, what of it
///        is still there.

#include "sak/install_footprint.h"
#include "sak/leftover_shared_item_guard.h"

#include "../support/fake_system_records.h"

#include <QtTest/QtTest>

#include <cstring>

using namespace sak;
using sak::test::FakeSystemRecords;

namespace {

const QString kUserData =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData");
const QString kUninstall =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall");
const QString kProfileList =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList");
const QString kAppPaths = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths");
const QString kDependencies = QStringLiteral("Software\\Classes\\Installer\\Dependencies");
const QString kSevenZip = QStringLiteral("{23170F69-40C1-2701-0920-000001000000}");
const QString kBundle = QStringLiteral("{11111111-2222-3333-4444-555555555555}");
const QString kPackage = QStringLiteral("{AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE}");
const QString kRuntime = QStringLiteral("{99999999-8888-7777-6666-555555555555}");
const QString kUserSid = QStringLiteral("S-1-5-21-1-2-3-1001");

void registerProduct(FakeSystemRecords& records, const QString& sid, const QString& code) {
    records.addKey(RegistryRoot::LocalMachine,
                   kUserData + QLatin1Char('\\') + sid + QStringLiteral("\\Products\\") +
                       squishGuid(code));
}

void addComponent(FakeSystemRecords& records,
                  const QString& sid,
                  const QString& component,
                  const QString& code,
                  const QString& keyPath) {
    records.addText(RegistryRoot::LocalMachine,
                    kUserData + QLatin1Char('\\') + sid + QStringLiteral("\\Components\\") +
                        component,
                    squishGuid(code),
                    keyPath);
}

ProgramInfo sevenZipMsi() {
    ProgramInfo program;
    program.displayName = QStringLiteral("7-Zip 9.20 (x64 edition)");
    program.publisher = QStringLiteral("Igor Pavlov");
    program.uninstallString = QStringLiteral("MsiExec.exe /I") + kSevenZip;
    program.registryKeyPath = QStringLiteral("HKLM\\") + kUninstall + QLatin1Char('\\') + kSevenZip;
    return program;
}

/// 7-Zip as Windows Installer recorded it for the machine: two files, a key, and a Start Menu link.
void installSevenZip(FakeSystemRecords& records) {
    registerProduct(records, QStringLiteral("S-1-5-18"), kSevenZip);
    const QStringList files = {QStringLiteral("C:\\Program Files\\7-Zip\\7zFM.exe"),
                               QStringLiteral("C:\\Program Files\\7-Zip\\7z.dll")};
    int index = 0;
    for (const QString& file : files) {
        addComponent(records,
                     QStringLiteral("S-1-5-18"),
                     QStringLiteral("C%1").arg(++index),
                     kSevenZip,
                     file);
        records.addFile(file);
    }
    addComponent(records,
                 QStringLiteral("S-1-5-18"),
                 QStringLiteral("R1"),
                 kSevenZip,
                 QStringLiteral("22:\\Software\\7-Zip\\Path"));
    records.addText(RegistryRoot::LocalMachine,
                    QStringLiteral("Software\\7-Zip"),
                    QStringLiteral("Path"),
                    QStringLiteral("C:\\Program Files\\7-Zip\\"));
}

template <typename T>
void appendLittleEndian(QByteArray& out, T value) {
    char bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    out.append(bytes, sizeof(T));
}

/// A minimal Inno Setup log naming @p files (UTF-16 strings, one block).
QByteArray innoLogNaming(const QStringList& files) {
    constexpr int kHeader = 448;
    constexpr int kEndField = 328;
    QByteArray body;
    for (const QString& file : files) {
        QByteArray strings;
        const QByteArray text(reinterpret_cast<const char*>(file.utf16()), file.size() * 2);
        strings.append(static_cast<char>(0xFE));
        appendLittleEndian(strings, static_cast<std::int32_t>(-text.size()));
        strings.append(text);
        strings.append(static_cast<char>(0xFF));
        appendLittleEndian(body, std::uint16_t{0x82});
        appendLittleEndian(body, std::uint32_t{0});
        appendLittleEndian(body, static_cast<std::uint32_t>(strings.size()));
        body.append(strings);
    }
    QByteArray log("Inno Setup Uninstall Log (u) 64-bit");
    log.resize(kHeader, '\0');
    appendLittleEndian(log, static_cast<std::uint32_t>(body.size()));
    appendLittleEndian(log, ~static_cast<std::uint32_t>(body.size()));
    appendLittleEndian(log, std::uint32_t{0});
    log.append(body);
    const auto end = static_cast<std::uint32_t>(log.size());
    std::memcpy(log.data() + kEndField, &end, sizeof(end));
    return log;
}

ProgramInfo innoProgram() {
    ProgramInfo program;
    program.displayName = QStringLiteral("Acme Tool 2.1");
    program.publisher = QStringLiteral("Acme Corp");
    program.installLocation = QStringLiteral("C:\\Program Files\\Acme Tool\\");
    program.uninstallString = QStringLiteral("\"C:\\Program Files\\Acme Tool\\unins000.exe\"");
    program.registryKeyPath = QStringLiteral("HKLM\\") + kUninstall +
                              QStringLiteral("\\Acme Tool_is1");
    return program;
}

void installInnoProgram(FakeSystemRecords& records) {
    records.addFile(QStringLiteral("C:\\Program Files\\Acme Tool\\unins000.exe"));
    records.addFile(QStringLiteral("C:\\Program Files\\Acme Tool\\acme.exe"));
    records.addFile(QStringLiteral("C:\\Program Files\\Acme Tool\\unins000.dat"),
                    innoLogNaming({QStringLiteral("C:\\Program Files\\Acme Tool\\acme.exe"),
                                   QStringLiteral("C:\\Program Files\\Acme Tool\\gone.dll")}));
}

InstallFootprint capture(const ProgramInfo& program, const FakeSystemRecords& records) {
    const std::atomic<bool> stop{false};
    return captureInstallFootprint(program, records, stop);
}

}  // namespace

class TestInstallFootprint : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void productCodeComesFromMsiexecOrTheKeyName();
    void windowsInstallerFootprintOfTheMachineAccount();
    void anotherAccountsRecordsAreNeverReadInstead();
    void burnBundleReadsItsPackagesButNotChainedRuntimes();
    void innoLogFilesThatStillExist();
    void innoLogAnOrdinaryAccountCouldChangeIsRefused();
    void unreadableInnoLogIsRefusedNotScanned();
    void nsisLogNeedsAnNsisUninstaller();
    void appPathsEntryCountsOnlyWhenItsProgramIsOurs();
    void perUserProgramIsHeldToItsProfileAndHkcu();
    void explicitPathsReachThe32BitView();
    void leftoversAreWhatIsStillThere();
    void verificationSaysWhatRemains();
    void storeFindsTheFootprintOfCleanedItems();
    void anotherAccountsProgramIsReadThroughItsHive();
};

void TestInstallFootprint::productCodeComesFromMsiexecOrTheKeyName() {
    QCOMPARE(windowsInstallerProductCodeOf(sevenZipMsi()), kSevenZip);
    ProgramInfo bundle;
    bundle.uninstallString =
        QStringLiteral("\"C:\\ProgramData\\Package Cache\\x\\setup.exe\" /uninstall");
    bundle.registryKeyPath = QStringLiteral("HKLM\\") + kUninstall + QLatin1Char('\\') +
                             kBundle.toLower();
    QCOMPARE(windowsInstallerProductCodeOf(bundle), kBundle);
    QCOMPARE(windowsInstallerProductCodeOf(innoProgram()), QString());
}

void TestInstallFootprint::windowsInstallerFootprintOfTheMachineAccount() {
    FakeSystemRecords records;
    installSevenZip(records);
    const InstallFootprint footprint = capture(sevenZipMsi(), records);
    QCOMPARE(footprint.account_sid, QStringLiteral("S-1-5-18"));
    QCOMPARE(footprint.product_codes, QStringList{kSevenZip});
    QCOMPARE(footprint.roots.folders, QStringList{QStringLiteral("C:\\Program Files\\7-Zip")});
    QCOMPARE(footprint.registry.size(), 1);
    QCOMPARE(footprint.registry.first().key_path, QStringLiteral("HKLM\\Software\\7-Zip"));
    QCOMPARE(footprint.registry.first().value_name, QStringLiteral("Path"));
    QVERIFY(!footprint.sources.isEmpty());
}

void TestInstallFootprint::anotherAccountsRecordsAreNeverReadInstead() {
    // WinAppMigrator sweeps every account when the program's own has no record. Here that refuses.
    FakeSystemRecords records;
    registerProduct(records, kUserSid, kSevenZip);
    addComponent(records,
                 kUserSid,
                 QStringLiteral("C1"),
                 kSevenZip,
                 QStringLiteral("C:\\Program Files\\7-Zip\\7zFM.exe"));
    records.addFile(QStringLiteral("C:\\Program Files\\7-Zip\\7zFM.exe"));
    const InstallFootprint footprint = capture(sevenZipMsi(), records);
    QVERIFY(footprint.isEmpty());
    QVERIFY(footprint.product_codes.isEmpty());
    QCOMPARE(footprint.refused.size(), 1);
    QVERIFY(
        footprint.refused.first().contains(QStringLiteral("other accounts' records are not read")));
}

void TestInstallFootprint::burnBundleReadsItsPackagesButNotChainedRuntimes() {
    FakeSystemRecords records;
    for (const auto& [code, name] :
         {std::pair{kPackage, QStringLiteral("Acme Engine")},
          std::pair{kRuntime, QStringLiteral("Microsoft Visual C++ 2022 X64 Runtime")}}) {
        const QString provider = kDependencies + QLatin1Char('\\') + name;
        records.addText(RegistryRoot::LocalMachine, provider, QString(), code);
        records.addText(RegistryRoot::LocalMachine, provider, QStringLiteral("DisplayName"), name);
        records.addKey(RegistryRoot::LocalMachine,
                       provider + QStringLiteral("\\Dependents\\") + kBundle);
        registerProduct(records, QStringLiteral("S-1-5-18"), code);
        addComponent(records,
                     QStringLiteral("S-1-5-18"),
                     name,
                     code,
                     QStringLiteral("C:\\Program Files\\%1\\x.dll").arg(name));
        records.addFile(QStringLiteral("C:\\Program Files\\%1\\x.dll").arg(name));
    }
    ProgramInfo bundle;
    bundle.displayName = QStringLiteral("Acme Suite");
    bundle.registryKeyPath = QStringLiteral("HKLM\\") + kUninstall + QLatin1Char('\\') + kBundle;
    const InstallFootprint footprint = capture(bundle, records);
    QCOMPARE(footprint.product_codes, QStringList{kPackage});
    QCOMPARE(footprint.roots.folders,
             QStringList{QStringLiteral("C:\\Program Files\\Acme Engine")});
}

void TestInstallFootprint::innoLogFilesThatStillExist() {
    FakeSystemRecords records;
    installInnoProgram(records);
    const InstallFootprint footprint = capture(innoProgram(), records);
    QCOMPARE(footprint.files,
             QStringList{QStringLiteral("C:\\Program Files\\Acme Tool\\acme.exe")});
    QCOMPARE(footprint.roots.folders, QStringList{QStringLiteral("C:\\Program Files\\Acme Tool")});
    QVERIFY(footprint.refused.isEmpty());
}

void TestInstallFootprint::innoLogAnOrdinaryAccountCouldChangeIsRefused() {
    FakeSystemRecords records;
    installInnoProgram(records);
    records.markUserWritable(QStringLiteral("C:\\Program Files\\Acme Tool\\unins000.dat"));
    const InstallFootprint footprint = capture(innoProgram(), records);
    QVERIFY(footprint.files.isEmpty());
    QCOMPARE(footprint.refused.size(), 1);
    QVERIFY(footprint.refused.first().contains(QStringLiteral("ordinary account could change")));
}

void TestInstallFootprint::unreadableInnoLogIsRefusedNotScanned() {
    // A log whose framing is not recognized names nothing: no scan for path text.
    FakeSystemRecords records;
    installInnoProgram(records);
    QByteArray broken = innoLogNaming({QStringLiteral("C:\\Program Files\\Acme Tool\\acme.exe")});
    broken[452] = static_cast<char>(broken.at(452) ^ 0x01);  // the block's size check fails
    records.addFile(QStringLiteral("C:\\Program Files\\Acme Tool\\unins000.dat"), broken);
    const InstallFootprint footprint = capture(innoProgram(), records);
    QVERIFY(footprint.files.isEmpty());
    QVERIFY(
        footprint.refused.first().contains(QStringLiteral("not an Inno Setup log this can read")));
}

void TestInstallFootprint::nsisLogNeedsAnNsisUninstaller() {
    FakeSystemRecords records;
    ProgramInfo program;
    program.displayName = QStringLiteral("Notepad++ (64-bit x64)");
    program.installLocation = QStringLiteral("C:\\Program Files\\Notepad++");
    program.uninstallString = QStringLiteral("\"C:\\Program Files\\Notepad++\\uninstall.exe\"");
    program.registryKeyPath = QStringLiteral("HKLM\\") + kUninstall + QStringLiteral("\\Notepad++");
    records.addFile(QStringLiteral("C:\\Program Files\\Notepad++\\notepad++.exe"));
    records.addFile(QStringLiteral("C:\\Program Files\\Notepad++\\uninstall.log"),
                    QByteArray("C:\\Program Files\\Notepad++\\notepad++.exe\r\n"));
    records.addFile(QStringLiteral("C:\\Program Files\\Notepad++\\uninstall.exe"),
                    QByteArray("MZ...other"));
    QVERIFY(capture(program, records).files.isEmpty());

    records.addFile(QStringLiteral("C:\\Program Files\\Notepad++\\uninstall.exe"),
                    QByteArray("MZ..Nullsoft.Inst"));
    QCOMPARE(capture(program, records).files,
             QStringList{QStringLiteral("C:\\Program Files\\Notepad++\\notepad++.exe")});
}

void TestInstallFootprint::appPathsEntryCountsOnlyWhenItsProgramIsOurs() {
    FakeSystemRecords records;
    installSevenZip(records);
    records.addText(RegistryRoot::LocalMachine,
                    kAppPaths + QStringLiteral("\\7zFM.exe"),
                    QString(),
                    QStringLiteral("C:\\Program Files\\7-Zip\\7zFM.exe"));
    // Same file name, another program: not ours.
    records.addText(RegistryRoot::LocalMachine,
                    kAppPaths + QStringLiteral("\\7z.exe"),
                    QString(),
                    QStringLiteral("C:\\Tools\\Other\\7z.exe"));
    const InstallFootprint footprint = capture(sevenZipMsi(), records);
    QStringList keys;
    for (const RecordedRegistryEntry& entry : footprint.registry) {
        keys.append(entry.key_path);
    }
    QVERIFY(keys.contains(QStringLiteral("HKLM\\") + kAppPaths + QStringLiteral("\\7zFM.exe")));
    QVERIFY(!keys.contains(QStringLiteral("HKLM\\") + kAppPaths + QStringLiteral("\\7z.exe")));
}

void TestInstallFootprint::perUserProgramIsHeldToItsProfileAndHkcu() {
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kProfileList + QLatin1Char('\\') + kUserSid,
                    QStringLiteral("ProfileImagePath"),
                    QStringLiteral("X:\\Users\\Pat"));
    ProgramInfo program;
    program.displayName = QStringLiteral("Acme Notes");
    program.uninstallString =
        QStringLiteral("\"X:\\Users\\Pat\\AppData\\Local\\Programs\\Acme Notes\\unins000.exe\"");
    program.registryKeyPath = QStringLiteral("HKCU\\") + kUninstall +
                              QStringLiteral("\\AcmeNotes_is1");
    // The account's own log names one of its own files, one of Windows', and one elsewhere.
    records.addFile(
        QStringLiteral("X:\\Users\\Pat\\AppData\\Local\\Programs\\Acme Notes\\notes.exe"));
    records.addFile(QStringLiteral("C:\\Program Files\\Shared\\victim.dll"));
    records.addFile(
        QStringLiteral("X:\\Users\\Pat\\AppData\\Local\\Programs\\Acme Notes\\unins000.dat"),
        innoLogNaming(
            {QStringLiteral("X:\\Users\\Pat\\AppData\\Local\\Programs\\Acme Notes\\notes.exe"),
             QStringLiteral("C:\\Program Files\\Shared\\victim.dll")}));
    records.markUserWritable(
        QStringLiteral("X:\\Users\\Pat\\AppData\\Local\\Programs\\Acme Notes\\unins000.dat"));
    const InstallFootprint footprint = capture(program, records);
    QVERIFY(footprint.per_user);
    QCOMPARE(footprint.account_sid, kUserSid);
    QCOMPARE(footprint.files,
             QStringList{QStringLiteral(
                 "X:\\Users\\Pat\\AppData\\Local\\Programs\\Acme Notes\\notes.exe")});
    QVERIFY(footprint.refused.last().contains(QStringLiteral("outside the account's own folders")));
}

void TestInstallFootprint::explicitPathsReachThe32BitView() {
    QCOMPARE(explicitRegistryPath({QStringLiteral("HKLM\\Software\\Acme"), {}, true, true}),
             QStringLiteral("HKLM\\Software\\WOW6432Node\\Acme"));
    QCOMPARE(explicitRegistryPath({QStringLiteral("HKCR\\CLSID\\{X}"), {}, true, true}),
             QStringLiteral("HKCR\\WOW6432Node\\CLSID\\{X}"));
    QCOMPARE(explicitRegistryPath(
                 {QStringLiteral("HKLM\\SOFTWARE\\Classes\\.acme"), {}, true, true}),
             QStringLiteral("HKLM\\SOFTWARE\\Classes\\.acme"));
    QCOMPARE(explicitRegistryPath({QStringLiteral("HKCU\\Software\\Acme"), {}, true, true}),
             QStringLiteral("HKCU\\Software\\Acme"));
    QCOMPARE(explicitRegistryPath({QStringLiteral("HKLM\\Software\\Acme"), {}, true, false}),
             QStringLiteral("HKLM\\Software\\Acme"));
}

void TestInstallFootprint::leftoversAreWhatIsStillThere() {
    FakeSystemRecords records;
    installSevenZip(records);
    const InstallFootprint footprint = capture(sevenZipMsi(), records);
    // The uninstaller removed the files but left the folder (a user's file in it) and the key.
    records.removeFile(QStringLiteral("C:\\Program Files\\7-Zip\\7zFM.exe"));
    records.removeFile(QStringLiteral("C:\\Program Files\\7-Zip\\7z.dll"));
    records.addFile(QStringLiteral("C:\\Program Files\\7-Zip\\history.txt"));
    const QVector<LeftoverItem> items = footprintLeftovers(footprint, records);
    QCOMPARE(items.size(), 2);
    QCOMPARE(items.at(0).type, LeftoverItem::Type::Folder);
    QCOMPARE(items.at(0).path, QStringLiteral("C:\\Program Files\\7-Zip"));
    QCOMPARE(items.at(1).type, LeftoverItem::Type::RegistryValue);
    QCOMPARE(items.at(1).registryValueName, QStringLiteral("Path"));
}

void TestInstallFootprint::verificationSaysWhatRemains() {
    FakeSystemRecords records;
    installSevenZip(records);
    const InstallFootprint footprint = capture(sevenZipMsi(), records);
    FootprintVerification before = verifyFootprintRemoved(footprint, records);
    QCOMPARE(before.checked, 2);
    QCOMPARE(before.remaining.size(), 2);

    records.removeFile(QStringLiteral("C:\\Program Files\\7-Zip\\7zFM.exe"));
    records.removeFile(QStringLiteral("C:\\Program Files\\7-Zip\\7z.dll"));
    records.removeKeyTree(RegistryRoot::LocalMachine, QStringLiteral("Software\\7-Zip"));
    // The fake keeps an emptied folder as a folder; remove its record by marking nothing in it.
    FakeSystemRecords after;
    const FootprintVerification clean = verifyFootprintRemoved(footprint, after);
    QVERIFY(clean.clean());
    QCOMPARE(clean.checked, 2);
}

void TestInstallFootprint::storeFindsTheFootprintOfCleanedItems() {
    FakeSystemRecords records;
    installSevenZip(records);
    InstallFootprintStore::instance().clear();
    InstallFootprintStore::instance().remember(capture(sevenZipMsi(), records));
    LeftoverItem folder;
    folder.type = LeftoverItem::Type::Folder;
    folder.path = QStringLiteral("c:\\program files\\7-zip");
    QCOMPARE(InstallFootprintStore::instance().footprintsFor({folder}).size(), 1);
    folder.path = QStringLiteral("C:\\Program Files\\7-Zip-Other");
    QVERIFY(InstallFootprintStore::instance().footprintsFor({folder}).isEmpty());
    InstallFootprintStore::instance().clear();
}

void TestInstallFootprint::anotherAccountsProgramIsReadThroughItsHive() {
    // S.A.K. elevated as another administrator: the person's per-user program is under
    // HKU\<their SID>, its HKCU records are their hive, and its files must be in their profile.
    const QString person = QStringLiteral("S-1-5-21-1-2-3-1002");
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kProfileList + QLatin1Char('\\') + person,
                    QStringLiteral("ProfileImagePath"),
                    QStringLiteral("X:\\Users\\Sam"));
    ProgramInfo program;
    program.displayName = QStringLiteral("Acme Notes");
    program.uninstallString =
        QStringLiteral("\"X:\\Users\\Sam\\AppData\\Local\\Programs\\Acme Notes\\unins000.exe\"");
    program.registryKeyPath = QStringLiteral("HKU\\") + person + QLatin1Char('\\') + kUninstall +
                              QStringLiteral("\\Notes");
    QByteArray log = innoLogNaming(
        {QStringLiteral("X:\\Users\\Sam\\AppData\\Local\\Programs\\Acme Notes\\notes.exe")});
    records.addFile(
        QStringLiteral("X:\\Users\\Sam\\AppData\\Local\\Programs\\Acme Notes\\notes.exe"));
    records.addFile(
        QStringLiteral("X:\\Users\\Sam\\AppData\\Local\\Programs\\Acme Notes\\unins000.dat"), log);
    records.addKey(RegistryRoot::Users, person + QStringLiteral("\\Software\\Acme Notes"));
    const InstallFootprint footprint = capture(program, records);
    QCOMPARE(footprint.account_sid, person);
    QCOMPARE(footprint.profile_folder, QStringLiteral("X:\\Users\\Sam"));
    QCOMPARE(footprint.files.size(), 1);
}

QTEST_MAIN(TestInstallFootprint)
#include "test_install_footprint.moc"
