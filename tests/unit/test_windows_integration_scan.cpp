// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_windows_integration_scan.cpp
/// @brief What ties a program into Windows is found by what each entry points at, never by its
///        name: every entry here that names the program's folder is found, and one that only
///        shares its name, or whose server is another program's, is not. From a fake registry.

#include "sak/system_records.h"
#include "sak/windows_integration_scan.h"

#include "../support/fake_system_records.h"
#include "../support/shell_shortcut_fixture.h"

#include <QtTest/QtTest>

#include <cstring>

using namespace sak;
using sak::test::FakeSystemRecords;
using sak::test::saveShellShortcut;

namespace {

const QString kAcme = QStringLiteral("C:\\Program Files\\Acme");
const QString kClasses = QStringLiteral("SOFTWARE\\Classes");
const QString kServices = QStringLiteral("SYSTEM\\CurrentControlSet\\Services");
const QString kClassId = QStringLiteral("{0A0B0C0D-1111-2222-3333-444455556666}");
const QString kOtherClassId = QStringLiteral("{99999999-1111-2222-3333-444455556666}");

ProgramOwnership acmeOwnership() {
    return ProgramOwnership::of({kAcme}, {});
}

QVector<LeftoverItem> scan(const FakeSystemRecords& records) {
    const std::atomic<bool> stop{false};
    return scanWindowsIntegration(records, acmeOwnership(), stop);
}

bool found(const QVector<LeftoverItem>& items,
           LeftoverItem::Type type,
           const QString& path,
           const QString& value = {}) {
    return std::ranges::any_of(items, [&](const LeftoverItem& item) {
        return item.type == type && item.path.compare(path, Qt::CaseInsensitive) == 0 &&
               item.registryValueName.compare(value, Qt::CaseInsensitive) == 0;
    });
}

QByteArray utf16Bom(const QString& text) {
    QByteArray out("\xFF\xFE", 2);
    out.append(reinterpret_cast<const char*>(text.utf16()), text.size() * 2);
    return out;
}

template <typename T>
void put(QByteArray& data, qsizetype offset, T value) {
    if (data.size() < offset + static_cast<qsizetype>(sizeof(T))) {
        data.resize(offset + static_cast<qsizetype>(sizeof(T)), '\0');
    }
    std::memcpy(data.data() + offset, &value, sizeof(T));
}

/// A .lnk with only a LinkInfo naming @p target (ANSI local base path).
QByteArray shortcutTo(const QString& target) {
    QByteArray lnk;
    put<std::uint32_t>(lnk, 0, 0x4C);    // header size
    put<std::uint32_t>(lnk, 0x14, 0x2);  // HasLinkInfo
    lnk.resize(0x4C, '\0');
    const QByteArray base = target.toLatin1() + '\0';
    QByteArray info;
    put<std::uint32_t>(info, 0x04, 0x1C);  // LinkInfoHeaderSize (no Unicode part)
    put<std::uint32_t>(info, 0x08, 0x1);   // VolumeIDAndLocalBasePath
    put<std::uint32_t>(info, 0x10, 0x1C);  // LocalBasePathOffset
    put<std::uint32_t>(info, 0x18, 0x1C + static_cast<std::uint32_t>(base.size()));  // suffix
    info.resize(0x1C, '\0');
    info.append(base);
    info.append('\0');
    put<std::uint32_t>(info, 0, static_cast<std::uint32_t>(info.size()));
    lnk.append(info);
    return lnk;
}

}  // namespace

class TestWindowsIntegrationScan : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Pure readers --
    void imagePathFormsAllNameTheFile();
    void commandProgramReadsQuotedUnquotedAndRundll32();
    void taskXmlCommandsFromUtf16AndUtf8();
    void lnkLinkInfoTargetIsRead();
    void malformedLnkNamesNothing();
    void liveReadOfAShortcutIsItsOwnBytes();
    void ownershipLeavesOutSharedFolders();
    // -- What is found by what it points at --
    void serviceAndDriverByImagePath();
    void serviceNamedLikeTheProgramIsNotFound();
    void scheduledTaskByItsCommandButNotWindowsOwn();
    void comClassAndItsProgIdAppIdAndHandler();
    void classWhoseServerIsAnothersIsNotTheProgramsEven32Bit();
    void urlProtocolAndVerbByWhatTheyRun();
    void firewallRuleByProgram();
    void fontsOdbcAndRunValuesByPath();
    void startupShortcutByItsTarget();
    void nothingOwnedFindsNothing();
    void aFailedReadMarksTheScanIncomplete();
};

void TestWindowsIntegrationScan::imagePathFormsAllNameTheFile() {
    const QString windows = QStringLiteral("C:\\Windows");
    QCOMPARE(serviceImageFile(QStringLiteral("\"C:\\Program Files\\Acme\\svc.exe\" -service"),
                              windows),
             QStringLiteral("C:\\Program Files\\Acme\\svc.exe"));
    QCOMPARE(serviceImageFile(QStringLiteral("C:\\Program Files\\Acme\\svc.exe -k run"), windows),
             QStringLiteral("C:\\Program Files\\Acme\\svc.exe"));
    QCOMPARE(serviceImageFile(QStringLiteral("\\??\\C:\\Program Files\\Acme\\flt.sys"), windows),
             QStringLiteral("C:\\Program Files\\Acme\\flt.sys"));
    QCOMPARE(serviceImageFile(QStringLiteral("\\SystemRoot\\System32\\drivers\\acme.sys"), windows),
             QStringLiteral("C:\\Windows\\System32\\drivers\\acme.sys"));
    QCOMPARE(serviceImageFile(QStringLiteral("system32\\drivers\\acme.sys"), windows),
             QStringLiteral("C:\\Windows\\system32\\drivers\\acme.sys"));
}

void TestWindowsIntegrationScan::commandProgramReadsQuotedUnquotedAndRundll32() {
    QCOMPARE(commandProgram(QStringLiteral("\"C:\\Program Files\\Acme\\acme.exe\" \"%1\"")),
             QStringLiteral("C:\\Program Files\\Acme\\acme.exe"));
    QCOMPARE(commandProgram(QStringLiteral("C:\\Program Files\\Acme\\acme.exe /tray")),
             QStringLiteral("C:\\Program Files\\Acme\\acme.exe"));
    QCOMPARE(commandProgram(
                 QStringLiteral("rundll32.exe \"C:\\Program Files\\Acme\\shell.dll\",Run")),
             QStringLiteral("C:\\Program Files\\Acme\\shell.dll"));
}

void TestWindowsIntegrationScan::taskXmlCommandsFromUtf16AndUtf8() {
    const QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-16\"?>"
        "<Task xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\"><Actions>"
        "<Exec><Command>\"C:\\Program "
        "Files\\Acme\\update.exe\"</Command><Arguments>/q</Arguments></Exec>"
        "<Exec><Command>C:\\Tools\\other.exe</Command></Exec></Actions></Task>");
    const QStringList expected = {QStringLiteral("\"C:\\Program Files\\Acme\\update.exe\""),
                                  QStringLiteral("C:\\Tools\\other.exe")};
    QCOMPARE(taskCommands(utf16Bom(xml)), expected);
    QCOMPARE(taskCommands(xml.toUtf8()), expected);
    QVERIFY(taskCommands(QByteArray("<Task><Exec><Command>x")).isEmpty());  // not well-formed
}

void TestWindowsIntegrationScan::lnkLinkInfoTargetIsRead() {
    QCOMPARE(lnkTargetPath(shortcutTo(QStringLiteral("C:\\Program Files\\Acme\\acme.exe"))),
             std::optional<QString>(QStringLiteral("C:\\Program Files\\Acme\\acme.exe")));
}

void TestWindowsIntegrationScan::malformedLnkNamesNothing() {
    QVERIFY(!lnkTargetPath(QByteArray("not a shortcut")).has_value());
    QByteArray cut = shortcutTo(QStringLiteral("C:\\Program Files\\Acme\\acme.exe"));
    cut.truncate(0x4C + 0x14);  // the LinkInfo ends before its base path
    QVERIFY(!lnkTargetPath(cut).has_value());
}

void TestWindowsIntegrationScan::liveReadOfAShortcutIsItsOwnBytes() {
    // Found live on a clean Windows 11 (2026-11-17): "Remote Desktop Connection.lnk" made every
    // integration scan incomplete. Qt sizes a .lnk as its target (mstsc.exe, over the read cap),
    // so the shortcut was refused as too big to read. A shortcut is read as the file it is.
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString base = QDir::toNativeSeparators(QFileInfo(tmp.path()).canonicalFilePath());
    const QString target = base + QStringLiteral("\\big-target.exe");
    const QString lnk = base + QStringLiteral("\\Big Target.lnk");
    constexpr qint64 kCap = 4096;
    {
        QFile big(target);
        QVERIFY(big.open(QIODevice::WriteOnly));
        QVERIFY(big.write(QByteArray(static_cast<qsizetype>(kCap * 4), 'x')) == kCap * 4);
    }
    QVERIFY(saveShellShortcut(lnk, target));
    QVERIFY(QFileInfo(lnk).isShortcut());

    const LiveSystemRecords records;
    const RecordRead<QByteArray> read = records.readFile(lnk, kCap);
    QCOMPARE(read.status, ReadStatus::Ok);
    QVERIFY(read.value.size() < kCap);
    const std::optional<QString> named = lnkTargetPath(read.value);
    QVERIFY(named.has_value());
    QCOMPARE(named->compare(target, Qt::CaseInsensitive), 0);

    QCOMPARE(records.readFile(target, kCap).status, ReadStatus::Failed);  // over the cap
    QCOMPARE(records.readFile(base + QStringLiteral("\\absent.lnk"), kCap).status,
             ReadStatus::NotFound);
}

void TestWindowsIntegrationScan::ownershipLeavesOutSharedFolders() {
    const ProgramOwnership owned =
        ProgramOwnership::of({kAcme,
                              QStringLiteral("C:\\Program Files"),
                              QStringLiteral("C:\\ProgramData\\Microsoft\\Acme")},
                             {});
    QCOMPARE(owned.folders, QStringList{QStringLiteral("c:\\program files\\acme")});
    QVERIFY(owned.owns(QStringLiteral("C:\\PROGRAM FILES\\ACME\\x.exe")));
    QVERIFY(!owned.owns(QStringLiteral("C:\\Program Files\\Acme Tools\\x.exe")));
}

void TestWindowsIntegrationScan::serviceAndDriverByImagePath() {
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kServices + QStringLiteral("\\AcmeUpdate"),
                    QStringLiteral("ImagePath"),
                    QStringLiteral("\"C:\\Program Files\\Acme\\update.exe\""));
    records.addText(RegistryRoot::LocalMachine,
                    kServices + QStringLiteral("\\acmeflt"),
                    QStringLiteral("ImagePath"),
                    QStringLiteral("\\??\\C:\\Program Files\\Acme\\acmeflt.sys"));
    records.addDword(RegistryRoot::LocalMachine,
                     kServices + QStringLiteral("\\acmeflt"),
                     QStringLiteral("Type"),
                     2);
    records.addText(RegistryRoot::LocalMachine,
                    kServices + QStringLiteral("\\AcmeHosted"),
                    QStringLiteral("ImagePath"),
                    QStringLiteral("%SystemRoot%\\System32\\svchost.exe -k acme"));
    records.addText(RegistryRoot::LocalMachine,
                    kServices + QStringLiteral("\\AcmeHosted\\Parameters"),
                    QStringLiteral("ServiceDll"),
                    QStringLiteral("C:\\Program Files\\Acme\\hosted.dll"));
    const QVector<LeftoverItem> items = scan(records);
    QVERIFY(found(items, LeftoverItem::Type::Service, QStringLiteral("AcmeUpdate")));
    QVERIFY(found(items, LeftoverItem::Type::Service, QStringLiteral("acmeflt")));
    QVERIFY(found(items, LeftoverItem::Type::Service, QStringLiteral("AcmeHosted")));
}

void TestWindowsIntegrationScan::serviceNamedLikeTheProgramIsNotFound() {
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kServices + QStringLiteral("\\AcmeService"),
                    QStringLiteral("ImagePath"),
                    QStringLiteral("C:\\Program Files\\Other Vendor\\acme.exe"));
    QVERIFY(scan(records).isEmpty());
}

void TestWindowsIntegrationScan::scheduledTaskByItsCommandButNotWindowsOwn() {
    FakeSystemRecords records;
    const QString tasks = QStringLiteral("C:\\Windows\\System32\\Tasks");
    const QString ours = QStringLiteral(
        "<Task><Actions><Exec><Command>C:\\Program "
        "Files\\Acme\\update.exe</Command></Exec></Actions></Task>");
    records.addFile(tasks + QStringLiteral("\\Acme\\Updater"), utf16Bom(ours));
    records.addFile(tasks + QStringLiteral("\\Microsoft\\Windows\\Acme"), utf16Bom(ours));
    records.addFile(
        tasks + QStringLiteral("\\Acme Named"),
        utf16Bom(QStringLiteral(
            "<Task><Actions><Exec><Command>C:\\Tools\\x.exe</Command></Exec></Actions></Task>")));
    const QVector<LeftoverItem> items = scan(records);
    QVERIFY(found(items, LeftoverItem::Type::ScheduledTask, QStringLiteral("\\Acme\\Updater")));
    QCOMPARE(std::ranges::count_if(items,
                                   [](const LeftoverItem& item) {
                                       return item.type == LeftoverItem::Type::ScheduledTask;
                                   }),
             1);
}

void TestWindowsIntegrationScan::comClassAndItsProgIdAppIdAndHandler() {
    FakeSystemRecords records;
    const QString clsid = kClasses + QStringLiteral("\\CLSID\\") + kClassId;
    records.addText(RegistryRoot::LocalMachine,
                    clsid + QStringLiteral("\\InprocServer32"),
                    QString(),
                    kAcme + QStringLiteral("\\shell.dll"));
    records.addText(RegistryRoot::LocalMachine, clsid, QStringLiteral("AppID"), kClassId);
    records.addKey(RegistryRoot::LocalMachine, kClasses + QStringLiteral("\\AppID\\") + kClassId);
    records.addText(RegistryRoot::LocalMachine,
                    kClasses + QStringLiteral("\\Acme.Shell\\CLSID"),
                    QString(),
                    kClassId);
    records.addText(RegistryRoot::LocalMachine,
                    kClasses + QStringLiteral("\\*\\shellex\\ContextMenuHandlers\\Acme"),
                    QString(),
                    kClassId);
    records.addKey(RegistryRoot::LocalMachine,
                   kClasses + QStringLiteral("\\TypeLib\\{AAAA}\\1.0\\0\\win64"));
    records.addText(RegistryRoot::LocalMachine,
                    kClasses + QStringLiteral("\\TypeLib\\{AAAA}\\1.0\\0\\win64"),
                    QString(),
                    kAcme + QStringLiteral("\\acme.tlb"));
    const QVector<LeftoverItem> items = scan(records);
    QVERIFY(found(items,
                  LeftoverItem::Type::RegistryKey,
                  QStringLiteral("HKLM\\SOFTWARE\\Classes\\CLSID\\") + kClassId));
    QVERIFY(found(items,
                  LeftoverItem::Type::RegistryKey,
                  QStringLiteral("HKLM\\SOFTWARE\\Classes\\AppID\\") + kClassId));
    QVERIFY(found(items,
                  LeftoverItem::Type::RegistryKey,
                  QStringLiteral("HKLM\\SOFTWARE\\Classes\\Acme.Shell")));
    QVERIFY(
        found(items,
              LeftoverItem::Type::ShellExtension,
              QStringLiteral("HKLM\\SOFTWARE\\Classes\\*\\shellex\\ContextMenuHandlers\\Acme")));
    QVERIFY(found(items,
                  LeftoverItem::Type::RegistryKey,
                  QStringLiteral("HKLM\\SOFTWARE\\Classes\\TypeLib\\{AAAA}")));
}

void TestWindowsIntegrationScan::classWhoseServerIsAnothersIsNotTheProgramsEven32Bit() {
    FakeSystemRecords records;
    const QString clsid = kClasses + QStringLiteral("\\CLSID\\") + kOtherClassId;
    // A class served by Windows' own DLL that only mentions the program elsewhere is not its.
    records.addText(RegistryRoot::LocalMachine,
                    clsid + QStringLiteral("\\InprocServer32"),
                    QString(),
                    QStringLiteral("C:\\Windows\\System32\\shell32.dll"),
                    RegistryView::Wow32);
    records.addText(RegistryRoot::LocalMachine,
                    clsid + QStringLiteral("\\LocalServer32"),
                    QString(),
                    kAcme + QStringLiteral("\\acme.exe"),
                    RegistryView::Wow32);
    QVERIFY(scan(records).isEmpty());
    // Served by the program in the 32-bit view: found, at the path the 64-bit API reaches.
    records.addText(RegistryRoot::LocalMachine,
                    clsid + QStringLiteral("\\InprocServer32"),
                    QString(),
                    kAcme + QStringLiteral("\\acme32.dll"),
                    RegistryView::Wow32);
    QVERIFY(found(scan(records),
                  LeftoverItem::Type::RegistryKey,
                  QStringLiteral("HKLM\\SOFTWARE\\Classes\\WOW6432Node\\CLSID\\") + kOtherClassId));
}

void TestWindowsIntegrationScan::urlProtocolAndVerbByWhatTheyRun() {
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kClasses + QStringLiteral("\\acme"),
                    QStringLiteral("URL Protocol"),
                    QString());
    records.addText(RegistryRoot::LocalMachine,
                    kClasses + QStringLiteral("\\acme\\shell\\open\\command"),
                    QString(),
                    QStringLiteral("\"C:\\Program Files\\Acme\\acme.exe\" \"%1\""));
    records.addText(RegistryRoot::LocalMachine,
                    kClasses + QStringLiteral("\\Directory\\shell\\AcmeHere\\command"),
                    QString(),
                    QStringLiteral("\"C:\\Program Files\\Acme\\acme.exe\" \"%V\""));
    records.addText(RegistryRoot::LocalMachine,
                    kClasses + QStringLiteral("\\txtfile\\shell\\open\\command"),
                    QString(),
                    QStringLiteral("C:\\Windows\\notepad.exe %1"));
    const QVector<LeftoverItem> items = scan(records);
    QVERIFY(found(
        items, LeftoverItem::Type::RegistryKey, QStringLiteral("HKLM\\SOFTWARE\\Classes\\acme")));
    QVERIFY(found(items,
                  LeftoverItem::Type::ShellExtension,
                  QStringLiteral("HKLM\\SOFTWARE\\Classes\\Directory\\shell\\AcmeHere")));
    QVERIFY(!found(items,
                   LeftoverItem::Type::RegistryKey,
                   QStringLiteral("HKLM\\SOFTWARE\\Classes\\txtfile")));
}

void TestWindowsIntegrationScan::firewallRuleByProgram() {
    FakeSystemRecords records;
    const QString rules = QStringLiteral(
        "SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\FirewallRul"
        "es");
    records.addText(
        RegistryRoot::LocalMachine,
        rules,
        QStringLiteral("{R1}"),
        QStringLiteral(
            "v2.30|Action=Allow|Dir=In|App=C:\\Program Files\\Acme\\acme.exe|Name=Acme Server|"));
    records.addText(RegistryRoot::LocalMachine,
                    rules,
                    QStringLiteral("{R2}"),
                    QStringLiteral("v2.30|Action=Allow|Dir=In|App=C:\\Tools\\acme.exe|Name=Acme|"));
    const QVector<LeftoverItem> items = scan(records);
    QCOMPARE(items.size(), 1);
    QCOMPARE(items.first().path, QStringLiteral("Acme Server"));
    QCOMPARE(items.first().firewallDirection, QStringLiteral("in"));
    QCOMPARE(items.first().firewallProgram, QStringLiteral("C:\\Program Files\\Acme\\acme.exe"));
}

void TestWindowsIntegrationScan::fontsOdbcAndRunValuesByPath() {
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"),
                    QStringLiteral("Acme Sans (TrueType)"),
                    kAcme + QStringLiteral("\\fonts\\acmesans.ttf"));
    records.addText(RegistryRoot::LocalMachine,
                    QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"),
                    QStringLiteral("Arial (TrueType)"),
                    QStringLiteral("arial.ttf"));
    records.addText(RegistryRoot::LocalMachine,
                    QStringLiteral("SOFTWARE\\ODBC\\ODBCINST.INI\\Acme Driver"),
                    QStringLiteral("Driver"),
                    kAcme + QStringLiteral("\\acmeodbc.dll"));
    records.addText(RegistryRoot::LocalMachine,
                    QStringLiteral("SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Drivers"),
                    QStringLiteral("Acme Driver"),
                    QStringLiteral("Installed"));
    records.addText(RegistryRoot::LocalMachine,
                    QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run"),
                    QStringLiteral("AcmeTray"),
                    QStringLiteral("\"C:\\Program Files\\Acme\\tray.exe\" /min"));
    const QVector<LeftoverItem> items = scan(records);
    QVERIFY(found(items,
                  LeftoverItem::Type::RegistryValue,
                  QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"),
                  QStringLiteral("Acme Sans (TrueType)")));
    QVERIFY(!found(items,
                   LeftoverItem::Type::RegistryValue,
                   QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"),
                   QStringLiteral("Arial (TrueType)")));
    QVERIFY(found(items,
                  LeftoverItem::Type::RegistryKey,
                  QStringLiteral("HKLM\\SOFTWARE\\ODBC\\ODBCINST.INI\\Acme Driver")));
    QVERIFY(found(items,
                  LeftoverItem::Type::RegistryValue,
                  QStringLiteral("HKLM\\SOFTWARE\\ODBC\\ODBCINST.INI\\ODBC Drivers"),
                  QStringLiteral("Acme Driver")));
    QVERIFY(found(items,
                  LeftoverItem::Type::StartupEntry,
                  QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run"),
                  QStringLiteral("AcmeTray")));
}

void TestWindowsIntegrationScan::startupShortcutByItsTarget() {
    const QString program_data = qEnvironmentVariable("ProgramData");
    QVERIFY(!program_data.isEmpty());
    FakeSystemRecords records;
    const QString startup = program_data +
                            QStringLiteral("\\Microsoft\\Windows\\Start Menu\\Programs\\Startup");
    records.addFile(startup + QStringLiteral("\\Acme Tray.lnk"),
                    shortcutTo(kAcme + QStringLiteral("\\tray.exe")));
    records.addFile(startup + QStringLiteral("\\Acme Lookalike.lnk"),
                    shortcutTo(QStringLiteral("C:\\Tools\\tray.exe")));
    const QVector<LeftoverItem> items = scan(records);
    QVERIFY(found(
        items, LeftoverItem::Type::StartupEntry, startup + QStringLiteral("\\Acme Tray.lnk")));
    QVERIFY(!found(
        items, LeftoverItem::Type::StartupEntry, startup + QStringLiteral("\\Acme Lookalike.lnk")));
}

void TestWindowsIntegrationScan::nothingOwnedFindsNothing() {
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kServices + QStringLiteral("\\AcmeUpdate"),
                    QStringLiteral("ImagePath"),
                    QStringLiteral("\"C:\\Program Files\\Acme\\update.exe\""));
    const std::atomic<bool> stop{false};
    QVERIFY(scanWindowsIntegration(records, ProgramOwnership{}, stop).isEmpty());
}

void TestWindowsIntegrationScan::aFailedReadMarksTheScanIncomplete() {
    // The first live run (2026-11-17): a read the scan could not make looked like "nothing
    // there". It finds what it can, and says which read it could not make.
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kServices + QStringLiteral("\\AcmeUpdate"),
                    QStringLiteral("ImagePath"),
                    QStringLiteral("\"C:\\Program Files\\Acme\\update.exe\""));
    const std::atomic<bool> stop{false};
    IntegrationReadGaps clean;
    (void)scanWindowsIntegration(records, acmeOwnership(), stop, &clean);
    QVERIFY(clean.complete);
    QVERIFY(clean.first_failure.isEmpty());

    records.failKey(RegistryRoot::LocalMachine, kServices);
    IntegrationReadGaps gaps;
    (void)scanWindowsIntegration(records, acmeOwnership(), stop, &gaps);
    QVERIFY(!gaps.complete);
    QVERIFY2(gaps.first_failure.contains(kServices, Qt::CaseInsensitive),
             qPrintable(gaps.first_failure));
}

QTEST_MAIN(TestWindowsIntegrationScan)
#include "test_windows_integration_scan.moc"
