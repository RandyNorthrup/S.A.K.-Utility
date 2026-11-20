// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_leftover_shared_item_guard.cpp
/// @brief The shared-item rules by record: Windows Installer's component database, SharedDLLs and
///        other programs' folders keep a leftover another installed program still uses.
///
/// Every rule has a test that it keeps a shared item. The evidence is read from a fake
/// SystemRecords: a unit test may not depend on what is installed where it runs.

#include "sak/leftover_shared_item_guard.h"

#include "../support/fake_system_records.h"

#include <QtTest/QtTest>

using namespace sak;
using sak::test::FakeSystemRecords;

namespace {

const QString kUserData =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData");
const QString kSharedDlls =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\SharedDLLs");
const QString kUninstall =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall");

// 7-Zip 9.20's real product code and its squished form (a hidden component value name).
const QString kSevenZipCode = QStringLiteral("{23170F69-40C1-2701-0920-000001000000}");
const QString kOtherCode = QStringLiteral("{C653D4A8-392F-476F-A1B5-C64F217938D7}");
const QString kOtherSquished = QStringLiteral("8A4D356CF293F6741A5B6CF41297837D");

SharedItemEvidence completeEvidence() {
    SharedItemEvidence evidence;
    evidence.installer_records_complete = true;
    evidence.shared_dlls_complete = true;
    evidence.programs_complete = true;
    return evidence;
}

LeftoverItem item(LeftoverItem::Type type, const QString& path, const QString& value = {}) {
    LeftoverItem out;
    out.type = type;
    out.path = path;
    out.registryValueName = value;
    out.selected = true;
    return out;
}

bool kept(const QString& reason) {
    return !reason.isEmpty();
}

void addComponent(FakeSystemRecords& records,
                  const QString& sid,
                  const QString& component,
                  const QString& squishedProduct,
                  const QString& keyPath) {
    records.addText(RegistryRoot::LocalMachine,
                    kUserData + QLatin1Char('\\') + sid + QStringLiteral("\\Components\\") +
                        component,
                    squishedProduct,
                    keyPath);
}

}  // namespace

class TestLeftoverSharedItemGuard : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Windows Installer's own forms --
    void squishGuidMatchesWindowsInstaller();
    void unsquishGuidIsTheInverse();
    void msiKeyPathReadsFilesKeysAndValues();
    void msiKeyPathSkipsOtherAccountsAndEmptyKeys();
    void registryEvidenceKeyMergesClassesAndViews();

    // -- The rules, each keeping a shared item --
    void installerFileOfAnotherProductIsKept();
    void folderHoldingAnotherProductsFileIsKept();
    void sharedDllCountAboveOneKeepsTheFile();
    void sharedDllCountAboveOneKeepsItsFolder();
    void sharedDllCountOfOneIsOnlyFlagged();
    void folderInsideAnotherProgramsFolderIsKept();
    void folderHoldingAnotherProgramsFolderIsKept();
    void keyHoldingAnotherProductsRecordedKeyIsKept();
    void keyInsideAnotherProductsWholeKeyIsKept();
    void incompleteInstallerRecordsKeepFilesAndKeys();
    void incompleteSharedDllsKeepFiles();
    void incompleteProgramListKeepsFiles();
    void nameRulesApplyBeforeRecords();
    void unrelatedItemsStayDeletable();
    void applyMarksKeptItemsReportOnly();

    // -- Reading the evidence --
    void readerCollectsOtherProductsAndSkipsExcluded();
    void readerCountsPermanentComponentsAsAnothers();
    void readerFailsClosedOnUnreadableComponents();
    void readerTakesTheHigherSharedDllCount();
    void readerReadsEveryUninstallHiveButTheProgramsOwn();
    void readerIgnoresSharedInstallLocations();
};

// -- Windows Installer's own forms ----------------------------------------------------------------

void TestLeftoverSharedItemGuard::squishGuidMatchesWindowsInstaller() {
    // WinAppMigrator's pinned example, validated against Windows Installer's own registry.
    QCOMPARE(squishGuid(kOtherCode), kOtherSquished);
    QCOMPARE(squishGuid(QStringLiteral("{too-short}")), QString());
}

void TestLeftoverSharedItemGuard::unsquishGuidIsTheInverse() {
    QCOMPARE(unsquishGuid(kOtherSquished), kOtherCode);
    QCOMPARE(unsquishGuid(squishGuid(kSevenZipCode)), kSevenZipCode);
    QCOMPARE(unsquishGuid(QStringLiteral("not hex")), QString());
}

void TestLeftoverSharedItemGuard::msiKeyPathReadsFilesKeysAndValues() {
    const MsiKeyPath file = parseMsiKeyPath(QStringLiteral("C:\\?WINDOWS\\system32\\adal.dll"));
    QCOMPARE(file.kind, MsiKeyPath::Kind::File);
    QCOMPARE(file.path, QStringLiteral("C:\\WINDOWS\\system32\\adal.dll"));

    const MsiKeyPath key = parseMsiKeyPath(QStringLiteral("22:\\Software\\Acme\\"));
    QCOMPARE(key.kind, MsiKeyPath::Kind::RegistryKey);
    QCOMPARE(key.path, QStringLiteral("HKLM\\Software\\Acme"));
    QVERIFY(!key.wow32);

    const MsiKeyPath value = parseMsiKeyPath(QStringLiteral("01:\\Software\\Acme\\Theme"));
    QCOMPARE(value.kind, MsiKeyPath::Kind::RegistryValue);
    QCOMPARE(value.path, QStringLiteral("HKCU\\Software\\Acme"));
    QCOMPARE(value.value_name, QStringLiteral("Theme"));
    QVERIFY(value.wow32);
}

void TestLeftoverSharedItemGuard::msiKeyPathSkipsOtherAccountsAndEmptyKeys() {
    QCOMPARE(parseMsiKeyPath(QStringLiteral("03:\\S-1-5-18\\Software\\Acme\\")).kind,
             MsiKeyPath::Kind::None);
    QCOMPARE(parseMsiKeyPath(QStringLiteral("02:\\")).kind, MsiKeyPath::Kind::None);
    QCOMPARE(parseMsiKeyPath(QStringLiteral("relative\\file.dll")).kind, MsiKeyPath::Kind::None);
}

void TestLeftoverSharedItemGuard::registryEvidenceKeyMergesClassesAndViews() {
    QCOMPARE(sharedEvidenceRegistryKey(QStringLiteral("HKCR\\CLSID\\{X}")),
             QStringLiteral("classes\\clsid\\{x}"));
    QCOMPARE(sharedEvidenceRegistryKey(QStringLiteral("HKLM\\SOFTWARE\\Classes\\CLSID\\{X}")),
             QStringLiteral("classes\\clsid\\{x}"));
    QCOMPARE(sharedEvidenceRegistryKey(QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node\\Acme")),
             QStringLiteral("hklm\\software\\acme"));
}

// -- The rules ------------------------------------------------------------------------------------

void TestLeftoverSharedItemGuard::installerFileOfAnotherProductIsKept() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.files_of_other_products = {QStringLiteral("c:\\program files\\acme\\shared.dll")};
    const QString reason = sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::File, QStringLiteral("C:\\Program Files\\Acme\\Shared.dll")),
        evidence);
    QCOMPARE(reason,
             QStringLiteral("kept: Windows Installer lists this file for another installed "
                            "product"));
}

void TestLeftoverSharedItemGuard::folderHoldingAnotherProductsFileIsKept() {
    SharedItemEvidence evidence = completeEvidence();
    // "acme tools" sorts between "acme" and "acme\..." -- the lookup must not stop at it.
    evidence.files_of_other_products = {QStringLiteral("c:\\program files\\acme tools\\a.exe"),
                                        QStringLiteral("c:\\program files\\acme\\bin\\b.dll")};
    evidence.files_of_other_products.sort();
    QVERIFY(kept(sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::Folder, QStringLiteral("C:\\Program Files\\Acme")), evidence)));
    QVERIFY(!kept(sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::Folder, QStringLiteral("C:\\Program Files\\Acm")), evidence)));
}

void TestLeftoverSharedItemGuard::sharedDllCountAboveOneKeepsTheFile() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.shared_dll_counts.insert(
        QStringLiteral("c:\\program files\\common files\\acme\\x.dll"), 2);
    const QString reason = sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::File,
             QStringLiteral("C:\\Program Files\\Common Files\\Acme\\x.dll")),
        evidence);
    QCOMPARE(reason, QStringLiteral("kept: SharedDLLs says 2 programs use this file"));
}

void TestLeftoverSharedItemGuard::sharedDllCountAboveOneKeepsItsFolder() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.shared_dll_counts.insert(
        QStringLiteral("c:\\program files\\common files\\acme\\x.dll"), 3);
    QVERIFY(kept(sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::Folder, QStringLiteral("C:\\Program Files\\Common Files\\Acme")),
        evidence)));
}

void TestLeftoverSharedItemGuard::sharedDllCountOfOneIsOnlyFlagged() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.shared_dll_counts.insert(QStringLiteral("c:\\program files\\acme\\x.dll"), 1);
    QVector<LeftoverItem> items = {
        item(LeftoverItem::Type::File, QStringLiteral("C:\\Program Files\\Acme\\x.dll"))};
    applySharedItemRules(items, evidence);
    QVERIFY(items.first().deletable);
    QVERIFY(!items.first().selected);
    QCOMPARE(items.first().risk, LeftoverItem::RiskLevel::Risky);
}

void TestLeftoverSharedItemGuard::folderInsideAnotherProgramsFolderIsKept() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.other_program_folders = {QStringLiteral("c:\\program files\\vendor")};
    QCOMPARE(sharedItemEvidenceRefusal(item(LeftoverItem::Type::Folder,
                                            QStringLiteral("C:\\Program Files\\Vendor\\Ours")),
                                       evidence),
             QStringLiteral("kept: it is inside another installed program's folder"));
}

void TestLeftoverSharedItemGuard::folderHoldingAnotherProgramsFolderIsKept() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.other_program_folders = {QStringLiteral("c:\\program files\\vendor\\theirs")};
    QCOMPARE(sharedItemEvidenceRefusal(item(LeftoverItem::Type::Folder,
                                            QStringLiteral("C:\\Program Files\\Vendor")),
                                       evidence),
             QStringLiteral("kept: it holds another installed program's folder"));
    // A sibling is not the other program's.
    QVERIFY(!kept(sharedItemEvidenceRefusal(item(LeftoverItem::Type::Folder,
                                                 QStringLiteral("C:\\Program Files\\Vendor\\Ours")),
                                            evidence)));
}

void TestLeftoverSharedItemGuard::keyHoldingAnotherProductsRecordedKeyIsKept() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.keys_of_other_products = {QStringLiteral("hklm\\software\\vendor\\theirs")};
    QVERIFY(kept(sharedItemEvidenceRefusal(item(LeftoverItem::Type::RegistryKey,
                                                QStringLiteral("HKLM\\SOFTWARE\\Vendor")),
                                           evidence)));
    // A value in that key is not the whole key.
    QVERIFY(!kept(sharedItemEvidenceRefusal(item(LeftoverItem::Type::RegistryValue,
                                                 QStringLiteral("HKLM\\SOFTWARE\\Vendor"),
                                                 QStringLiteral("Ours")),
                                            evidence)));
}

void TestLeftoverSharedItemGuard::keyInsideAnotherProductsWholeKeyIsKept() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.keys_of_other_products = {QStringLiteral("hklm\\software\\vendor")};
    evidence.whole_keys_of_other_products = {QStringLiteral("hklm\\software\\vendor")};
    QCOMPARE(
        sharedItemEvidenceRefusal(item(LeftoverItem::Type::RegistryValue,
                                       QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node\\Vendor\\Ours"),
                                       QStringLiteral("Setting")),
                                  evidence),
        QStringLiteral("kept: it is inside a key Windows Installer records for another "
                       "installed product"));
}

void TestLeftoverSharedItemGuard::incompleteInstallerRecordsKeepFilesAndKeys() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.installer_records_complete = false;
    QVERIFY(kept(sharedItemEvidenceRefusal(item(LeftoverItem::Type::File,
                                                QStringLiteral("C:\\Program Files\\Acme\\a.txt")),
                                           evidence)));
    QVERIFY(kept(sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::RegistryKey, QStringLiteral("HKLM\\SOFTWARE\\Acme")), evidence)));
}

void TestLeftoverSharedItemGuard::incompleteSharedDllsKeepFiles() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.shared_dlls_complete = false;
    QCOMPARE(sharedItemEvidenceRefusal(item(LeftoverItem::Type::Folder,
                                            QStringLiteral("C:\\Program Files\\Acme")),
                                       evidence),
             QStringLiteral("kept: the SharedDLLs counts could not be read"));
}

void TestLeftoverSharedItemGuard::incompleteProgramListKeepsFiles() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.programs_complete = false;
    QCOMPARE(sharedItemEvidenceRefusal(item(LeftoverItem::Type::Folder,
                                            QStringLiteral("C:\\Program Files\\Acme")),
                                       evidence),
             QStringLiteral("kept: the list of installed programs could not be read"));
}

void TestLeftoverSharedItemGuard::nameRulesApplyBeforeRecords() {
    const SharedItemEvidence evidence = completeEvidence();
    QVERIFY(kept(sharedItemRefusal(item(LeftoverItem::Type::Folder,
                                        QStringLiteral("C:\\ProgramData\\Microsoft\\Acme")),
                                   evidence)));
    QVERIFY(kept(sharedItemRefusal(item(LeftoverItem::Type::RegistryKey,
                                        QStringLiteral("HKCR\\.acme\\OpenWithProgids")),
                                   evidence)));
}

void TestLeftoverSharedItemGuard::unrelatedItemsStayDeletable() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.files_of_other_products = {QStringLiteral("c:\\program files\\other\\o.exe")};
    evidence.other_program_folders = {QStringLiteral("c:\\program files\\other")};
    evidence.shared_dll_counts.insert(QStringLiteral("c:\\program files\\other\\o.dll"), 4);
    for (const LeftoverItem& candidate :
         {item(LeftoverItem::Type::Folder, QStringLiteral("C:\\Program Files\\Acme")),
          item(LeftoverItem::Type::File, QStringLiteral("C:\\Program Files\\Acme\\a.exe")),
          item(LeftoverItem::Type::RegistryKey, QStringLiteral("HKLM\\SOFTWARE\\Acme")),
          item(LeftoverItem::Type::Service, QStringLiteral("AcmeService"))}) {
        QVERIFY2(!kept(sharedItemRefusal(candidate, evidence)), qPrintable(candidate.path));
    }
}

void TestLeftoverSharedItemGuard::applyMarksKeptItemsReportOnly() {
    SharedItemEvidence evidence = completeEvidence();
    evidence.files_of_other_products = {QStringLiteral("c:\\program files\\acme\\a.dll")};
    QVector<LeftoverItem> items = {
        item(LeftoverItem::Type::File, QStringLiteral("C:\\Program Files\\Acme\\a.dll")),
        item(LeftoverItem::Type::File, QStringLiteral("C:\\Program Files\\Acme\\b.dll"))};
    applySharedItemRules(items, evidence);
    QVERIFY(!items.at(0).deletable);
    QVERIFY(!items.at(0).selected);
    QCOMPARE(items.at(0).risk, LeftoverItem::RiskLevel::Risky);
    QVERIFY(items.at(0).description.contains(QStringLiteral("Windows Installer")));
    QVERIFY(items.at(1).deletable);
    QVERIFY(items.at(1).selected);
}

// -- Reading the evidence -------------------------------------------------------------------------

void TestLeftoverSharedItemGuard::readerCollectsOtherProductsAndSkipsExcluded() {
    FakeSystemRecords records;
    addComponent(records,
                 QStringLiteral("S-1-5-18"),
                 QStringLiteral("C1"),
                 kOtherSquished,
                 QStringLiteral("C:\\Program Files\\Other\\o.exe"));
    addComponent(records,
                 QStringLiteral("S-1-5-18"),
                 QStringLiteral("C2"),
                 squishGuid(kSevenZipCode),
                 QStringLiteral("C:\\Program Files\\7-Zip\\7z.exe"));
    addComponent(records,
                 QStringLiteral("S-1-5-21-1-2-3-1001"),
                 QStringLiteral("C3"),
                 kOtherSquished,
                 QStringLiteral("22:\\Software\\Other\\"));
    SharedEvidenceExclusions exclusions;
    exclusions.product_codes = {kSevenZipCode};
    const std::atomic<bool> stop{false};
    const SharedItemEvidence evidence = readSharedItemEvidence(records, exclusions, stop);

    QVERIFY(evidence.installer_records_complete);
    QCOMPARE(evidence.files_of_other_products,
             QStringList{QStringLiteral("c:\\program files\\other\\o.exe")});
    QCOMPARE(evidence.keys_of_other_products, QStringList{QStringLiteral("hklm\\software\\other")});
    QVERIFY(
        evidence.whole_keys_of_other_products.contains(QStringLiteral("hklm\\software\\other")));
}

void TestLeftoverSharedItemGuard::readerCountsPermanentComponentsAsAnothers() {
    // A permanent component (the all-zero product) is Windows Installer's own: never one program's.
    FakeSystemRecords records;
    addComponent(records,
                 QStringLiteral("S-1-5-18"),
                 QStringLiteral("C1"),
                 QStringLiteral("00000000000000000000000000000000"),
                 QStringLiteral("C:\\Program Files\\Common Files\\Acme\\shared.dll"));
    const std::atomic<bool> stop{false};
    const SharedItemEvidence evidence = readSharedItemEvidence(records, {}, stop);
    QVERIFY(kept(sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::File,
             QStringLiteral("C:\\Program Files\\Common Files\\Acme\\shared.dll")),
        evidence)));
}

void TestLeftoverSharedItemGuard::readerFailsClosedOnUnreadableComponents() {
    FakeSystemRecords records;
    addComponent(records,
                 QStringLiteral("S-1-5-18"),
                 QStringLiteral("C1"),
                 kOtherSquished,
                 QStringLiteral("C:\\Program Files\\Other\\o.exe"));
    records.failKey(RegistryRoot::LocalMachine,
                    kUserData + QStringLiteral("\\S-1-5-18\\Components\\C1"));
    const std::atomic<bool> stop{false};
    const SharedItemEvidence evidence = readSharedItemEvidence(records, {}, stop);
    QVERIFY(!evidence.installer_records_complete);
    QVERIFY(kept(sharedItemEvidenceRefusal(
        item(LeftoverItem::Type::File, QStringLiteral("D:\\Unrelated\\x.txt")), evidence)));
}

void TestLeftoverSharedItemGuard::readerTakesTheHigherSharedDllCount() {
    FakeSystemRecords records;
    records.addDword(RegistryRoot::LocalMachine,
                     kSharedDlls,
                     QStringLiteral("C:\\Program Files\\Common Files\\Acme\\x.dll"),
                     1);
    records.addDword(RegistryRoot::LocalMachine,
                     kSharedDlls,
                     QStringLiteral("C:\\Program Files\\Common Files\\Acme\\x.dll"),
                     2,
                     RegistryView::Wow32);
    const std::atomic<bool> stop{false};
    const SharedItemEvidence evidence = readSharedItemEvidence(records, {}, stop);
    QVERIFY(evidence.shared_dlls_complete);
    QCOMPARE(evidence.shared_dll_counts.value(
                 QStringLiteral("c:\\program files\\common files\\acme\\x.dll")),
             2u);
}

void TestLeftoverSharedItemGuard::readerReadsEveryUninstallHiveButTheProgramsOwn() {
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kUninstall + QStringLiteral("\\Ours"),
                    QStringLiteral("InstallLocation"),
                    QStringLiteral("C:\\Program Files\\Ours"));
    records.addText(RegistryRoot::LocalMachine,
                    kUninstall + QStringLiteral("\\Wow"),
                    QStringLiteral("InstallLocation"),
                    QStringLiteral("C:\\Program Files (x86)\\Wow"),
                    RegistryView::Wow32);
    records.addText(RegistryRoot::Users,
                    QStringLiteral("S-1-5-21-1-2-3-1001\\") + kUninstall + QStringLiteral("\\Per"),
                    QStringLiteral("InstallLocation"),
                    QStringLiteral("X:\\Users\\Pat\\AppData\\Local\\Programs\\Per"));
    SharedEvidenceExclusions exclusions;
    exclusions.uninstall_key_paths = {QStringLiteral("HKLM\\") + kUninstall +
                                      QStringLiteral("\\Ours")};
    const std::atomic<bool> stop{false};
    const SharedItemEvidence evidence = readSharedItemEvidence(records, exclusions, stop);

    QVERIFY(evidence.programs_complete);
    QVERIFY(!evidence.other_program_folders.contains(QStringLiteral("c:\\program files\\ours")));
    QVERIFY(
        evidence.other_program_folders.contains(QStringLiteral("c:\\program files (x86)\\wow")));
    QVERIFY(evidence.other_program_folders.contains(
        QStringLiteral("x:\\users\\pat\\appdata\\local\\programs\\per")));
}

void TestLeftoverSharedItemGuard::readerIgnoresSharedInstallLocations() {
    // An entry claiming all of Program Files would make every folder in it someone else's.
    FakeSystemRecords records;
    records.addText(RegistryRoot::LocalMachine,
                    kUninstall + QStringLiteral("\\Greedy"),
                    QStringLiteral("InstallLocation"),
                    QStringLiteral("C:\\Program Files\\"));
    const std::atomic<bool> stop{false};
    const SharedItemEvidence evidence = readSharedItemEvidence(records, {}, stop);
    QVERIFY(evidence.other_program_folders.isEmpty());
}

QTEST_MAIN(TestLeftoverSharedItemGuard)
#include "test_leftover_shared_item_guard.moc"
