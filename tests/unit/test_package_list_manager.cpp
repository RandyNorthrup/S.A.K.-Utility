// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_package_list_manager.cpp
/// @brief Unit tests for PackageListManager

#include "sak/package_list_manager.h"

#include "../support/junction_fixture.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest/QtTest>

class TestPackageListManager : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Presets
    void presetNames_returnsAllFive();
    void preset_officePc_hasPackages();
    void preset_developer_hasPackages();
    void preset_kiosk_hasPackages();
    void preset_security_hasPackages();
    void preset_education_hasPackages();
    void preset_unknown_returnsEmpty();

    // List creation
    void createList_setsNameAndDescription();
    void createList_setsTimestamps();

    // Add/remove packages
    void addPackage_addsEntry();
    void addPackage_duplicateSkipped();
    void addPackage_withVersionAndNotes();
    void removePackage_removesEntry();
    void removePackage_notFound_returnsFalse();

    // Merge
    void mergeLists_addsNew();
    void mergeLists_skipsDuplicates();
    void mergeLists_returnsAddedCount();

    // Save/load
    void saveLoad_roundTrip();
    void saveToFile_overwriteExisting_atomicReplace();
    void loadFromFile_nonexistent_returnsEmpty();
    void saveToFile_invalidPath_returnsFalse();
    void saveToFile_isNeverWrittenThroughAJunction();

    // Conversion
    void toPackagePairs_returnsCorrectPairs();
    void toPackagePairs_emptyList_returnsEmpty();
};

// ============================================================================
// Presets
// ============================================================================

void TestPackageListManager::presetNames_returnsAllFive() {
    sak::PackageListManager manager;
    auto names = manager.presetNames();
    QCOMPARE(names.size(), 5);
    QVERIFY(names.contains("Office PC"));
    QVERIFY(names.contains("Developer Workstation"));
    QVERIFY(names.contains("Kiosk / POS"));
    QVERIFY(names.contains("Security / IT Admin"));
    QVERIFY(names.contains("Education Lab"));
}

void TestPackageListManager::preset_officePc_hasPackages() {
    sak::PackageListManager manager;
    auto list = manager.preset("Office PC");
    QStringList ids;
    for (const auto& entry : list.entries) {
        ids.append(entry.package_id);
    }
    QCOMPARE(ids,
             QStringList({"googlechrome",
                          "firefox",
                          "7zip",
                          "vlc",
                          "adobereader",
                          "libreoffice-fresh",
                          "notepadplusplus",
                          "greenshot",
                          "everything",
                          "treesizefree"}));
    QCOMPARE(list.name, QString("Office PC"));
    QCOMPARE(list.entries.size(), 10);
}

void TestPackageListManager::preset_developer_hasPackages() {
    sak::PackageListManager manager;
    auto list = manager.preset("Developer Workstation");
    QStringList ids;
    for (const auto& entry : list.entries) {
        ids.append(entry.package_id);
    }
    QCOMPARE(ids,
             QStringList({"git",
                          "vscode",
                          "nodejs-lts",
                          "python3",
                          "dotnet-sdk",
                          "powershell-core",
                          "windows-terminal",
                          "postman",
                          "winscp",
                          "putty",
                          "7zip",
                          "notepadplusplus"}));
    QCOMPARE(list.name, QString("Developer Workstation"));
    QCOMPARE(list.entries.size(), 12);
}

void TestPackageListManager::preset_kiosk_hasPackages() {
    sak::PackageListManager manager;
    auto list = manager.preset("Kiosk / POS");
    QStringList ids;
    for (const auto& entry : list.entries) {
        ids.append(entry.package_id);
    }
    QCOMPARE(ids, QStringList({"googlechrome", "adobereader", "7zip", "vlc"}));
    QCOMPARE(list.name, QString("Kiosk / POS"));
    QCOMPARE(list.entries.size(), 4);
}

void TestPackageListManager::preset_security_hasPackages() {
    sak::PackageListManager manager;
    auto list = manager.preset("Security / IT Admin");
    QStringList ids;
    for (const auto& entry : list.entries) {
        ids.append(entry.package_id);
    }
    QCOMPARE(ids,
             QStringList({"wireshark",
                          "nmap",
                          "putty",
                          "winscp",
                          "sysinternals",
                          "7zip",
                          "notepadplusplus",
                          "everything",
                          "powershell-core",
                          "keepassxc"}));
    QCOMPARE(list.name, QString("Security / IT Admin"));
    QCOMPARE(list.entries.size(), 10);
}

void TestPackageListManager::preset_education_hasPackages() {
    sak::PackageListManager manager;
    auto list = manager.preset("Education Lab");
    QStringList ids;
    for (const auto& entry : list.entries) {
        ids.append(entry.package_id);
    }
    QCOMPARE(ids,
             QStringList({"googlechrome",
                          "firefox",
                          "libreoffice-fresh",
                          "vlc",
                          "gimp",
                          "audacity",
                          "7zip",
                          "notepadplusplus"}));
    QCOMPARE(list.name, QString("Education Lab"));
    QCOMPARE(list.entries.size(), 8);
}

void TestPackageListManager::preset_unknown_returnsEmpty() {
    sak::PackageListManager manager;
    auto list = manager.preset("Nonexistent Preset");
    QVERIFY(list.entries.isEmpty());
}

// ============================================================================
// List Creation
// ============================================================================

void TestPackageListManager::createList_setsNameAndDescription() {
    auto list = sak::PackageListManager::createList("My List", "A test package list");
    QCOMPARE(list.name, QString("My List"));
    QCOMPARE(list.description, QString("A test package list"));
}

void TestPackageListManager::createList_setsTimestamps() {
    auto list = sak::PackageListManager::createList("Test", "Test list");
    // createList stamps ONE QDateTime::currentDateTime().toString(Qt::ISODate) and copies it into
    // modified_date (package_list_manager.cpp:72-73), and both strings are what saveToFile writes
    // to disk (:147-148): pin the canonical ISO-8601 shape and the created==modified invariant.
    const QDateTime created = QDateTime::fromString(list.created_date, Qt::ISODate);
    QVERIFY(created.isValid());
    QCOMPARE(list.created_date, created.toString(Qt::ISODate));
    QCOMPARE(list.modified_date, list.created_date);
}

// ============================================================================
// Add/Remove
// ============================================================================

void TestPackageListManager::addPackage_addsEntry() {
    auto list = sak::PackageListManager::createList("Test", "");
    bool added = sak::PackageListManager::addPackage(list, "firefox");
    QVERIFY(added);
    QCOMPARE(list.entries.size(), 1);
    QCOMPARE(list.entries.first().package_id, QString("firefox"));
}

void TestPackageListManager::addPackage_duplicateSkipped() {
    auto list = sak::PackageListManager::createList("Test", "");
    sak::PackageListManager::addPackage(list, "firefox");
    bool added_again = sak::PackageListManager::addPackage(list, "firefox");
    QVERIFY(!added_again);
    // The duplicate check is case-INSENSITIVE (package_list_manager.cpp:93-96); exercising only
    // the same-case arm leaves a case-sensitive comparison green and lets "FireFox" in as a
    // second copy of one package.
    const bool added_other_case = sak::PackageListManager::addPackage(list, "FireFox");
    QVERIFY(!added_other_case);
    QCOMPARE(list.entries.size(), 1);
    QCOMPARE(list.entries.first().package_id, QString("firefox"));
}

void TestPackageListManager::addPackage_withVersionAndNotes() {
    auto list = sak::PackageListManager::createList("Test", "");
    sak::PackageListManager::addPackage(list, "nodejs", "18.20.0", "LTS version");
    QCOMPARE(list.entries.first().version, QString("18.20.0"));
    QCOMPARE(list.entries.first().notes, QString("LTS version"));
}

void TestPackageListManager::removePackage_removesEntry() {
    auto list = sak::PackageListManager::createList("Test", "");
    sak::PackageListManager::addPackage(list, "firefox");
    sak::PackageListManager::addPackage(list, "chrome");
    QCOMPARE(list.entries.size(), 2);

    // removePackage matches case-INSENSITIVELY (package_list_manager.cpp:114-116); removing with
    // the id's exact case leaves a case-sensitive implementation green.
    bool removed = sak::PackageListManager::removePackage(list, "FIREFOX");
    QVERIFY(removed);
    QCOMPARE(list.entries.size(), 1);
    QCOMPARE(list.entries.first().package_id, QString("chrome"));
    QVERIFY(sak::PackageListManager::removePackage(list, "chrome"));
    QVERIFY(list.entries.isEmpty());
}

void TestPackageListManager::removePackage_notFound_returnsFalse() {
    auto list = sak::PackageListManager::createList("Test", "");
    sak::PackageListManager::addPackage(list, "firefox");
    sak::PackageListManager::addPackage(list, "chrome");
    const QString modified_before = list.modified_date;
    bool removed = sak::PackageListManager::removePackage(list, "nonexistent");
    QVERIFY(!removed);
    // A miss must leave the list byte-identical: nothing erased, order intact, and no
    // modified_date bump (package_list_manager.cpp:118-123 returns before both).
    QCOMPARE(list.entries.size(), 2);
    QCOMPARE(list.entries[0].package_id, QString("firefox"));
    QCOMPARE(list.entries[1].package_id, QString("chrome"));
    QCOMPARE(list.modified_date, modified_before);
}

// ============================================================================
// Merge
// ============================================================================

void TestPackageListManager::mergeLists_addsNew() {
    auto target = sak::PackageListManager::createList("Target", "");
    sak::PackageListManager::addPackage(target, "firefox");

    auto source = sak::PackageListManager::createList("Source", "");
    sak::PackageListManager::addPackage(source, "chrome", "120.0", "held browser", true);
    sak::PackageListManager::addPackage(source, "vlc");

    sak::PackageListManager::mergeLists(target, source);
    QCOMPARE(target.entries.size(), 3);
    // Merged entries must arrive in source order AFTER the target's own and must carry their
    // version/notes/pinned across (package_list_manager.cpp:130-132) -- a size-only check sees none
    // of that.
    QCOMPARE(target.entries[0].package_id, QString("firefox"));
    QCOMPARE(target.entries[1].package_id, QString("chrome"));
    QCOMPARE(target.entries[2].package_id, QString("vlc"));
    QCOMPARE(target.entries[1].version, QString("120.0"));
    QCOMPARE(target.entries[1].notes, QString("held browser"));
    QVERIFY(target.entries[1].pinned);
    QVERIFY(!target.entries[2].pinned);
}

void TestPackageListManager::mergeLists_skipsDuplicates() {
    auto target = sak::PackageListManager::createList("Target", "");
    sak::PackageListManager::addPackage(target, "firefox");

    auto source = sak::PackageListManager::createList("Source", "");
    // Case-differing duplicate: the merge must SKIP it (package_list_manager.cpp:93-100), not
    // overwrite the target's entry, and the surviving entry must still be the target's own.
    sak::PackageListManager::addPackage(source, "FireFox", "999.0", "must not overwrite");
    sak::PackageListManager::addPackage(source, "vlc");

    QCOMPARE(sak::PackageListManager::mergeLists(target, source), 1);
    QCOMPARE(target.entries.size(), 2);
    QCOMPARE(target.entries[0].package_id, QString("firefox"));
    QCOMPARE(target.entries[0].version, QString());
    QCOMPARE(target.entries[0].notes, QString());
    QCOMPARE(target.entries[1].package_id, QString("vlc"));
}

void TestPackageListManager::mergeLists_returnsAddedCount() {
    auto target = sak::PackageListManager::createList("Target", "");
    sak::PackageListManager::addPackage(target, "firefox");

    auto source = sak::PackageListManager::createList("Source", "");
    sak::PackageListManager::addPackage(source, "firefox");
    sak::PackageListManager::addPackage(source, "vlc");
    sak::PackageListManager::addPackage(source, "chrome");

    int added = sak::PackageListManager::mergeLists(target, source);
    QCOMPARE(added, 2);
}

// ============================================================================
// Save/Load
// ============================================================================

void TestPackageListManager::saveLoad_roundTrip() {
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());

    auto original = sak::PackageListManager::createList("RoundTrip Test", "Testing save/load");
    sak::PackageListManager::addPackage(original, "firefox", "130.0", "Main browser");
    sak::PackageListManager::addPackage(original, "vlc", "", "Media player");

    QString file_path = temp_dir.path() + "/test_list.json";

    bool saved = sak::PackageListManager::saveToFile(original, file_path);
    QVERIFY(saved);
    QVERIFY(QFile::exists(file_path));

    auto loaded = sak::PackageListManager::loadFromFile(file_path);
    QCOMPARE(loaded.name, original.name);
    QCOMPARE(loaded.description, original.description);
    QCOMPARE(loaded.entries.size(), original.entries.size());

    for (int index = 0; index < loaded.entries.size(); ++index) {
        QCOMPARE(loaded.entries[index].package_id, original.entries[index].package_id);
        QCOMPARE(loaded.entries[index].version, original.entries[index].version);
        QCOMPARE(loaded.entries[index].notes, original.entries[index].notes);
    }
}

// P07-41: saving over an existing list is staged and published by name (atomic rename); a
// successful save fully and cleanly replaces the prior content (and, on failure, would leave it
// intact).
void TestPackageListManager::saveToFile_overwriteExisting_atomicReplace() {
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString file_path = temp_dir.path() + "/list.json";

    auto first = sak::PackageListManager::createList("First", "old");
    sak::PackageListManager::addPackage(first, "firefox", "1.0", "");
    QVERIFY(sak::PackageListManager::saveToFile(first, file_path));

    auto second = sak::PackageListManager::createList("Second", "new");
    sak::PackageListManager::addPackage(second, "vlc", "2.0", "");
    sak::PackageListManager::addPackage(second, "git", "3.0", "");
    QVERIFY(sak::PackageListManager::saveToFile(second, file_path));

    auto loaded = sak::PackageListManager::loadFromFile(file_path);
    QCOMPARE(loaded.name, QStringLiteral("Second"));
    QCOMPARE(loaded.entries.size(), 2);
    QCOMPARE(loaded.entries[0].package_id, QStringLiteral("vlc"));
    QCOMPARE(loaded.entries[1].package_id, QStringLiteral("git"));
}

void TestPackageListManager::loadFromFile_nonexistent_returnsEmpty() {
    auto list = sak::PackageListManager::loadFromFile("C:/nonexistent/path/file.json");
    QVERIFY(list.entries.isEmpty());
    QVERIFY(list.name.isEmpty());
}

void TestPackageListManager::saveToFile_invalidPath_returnsFalse() {
    auto list = sak::PackageListManager::createList("Test", "");
    bool saved = sak::PackageListManager::saveToFile(list, "Z:\\nonexistent\\dir\\file.json");
    QVERIFY(!saved);
}

// Owner ruling 2026-11-11: a list is saved in its folder held without following a link. With the
// picked folder a junction to another folder, the save is refused and nothing lands where the
// junction points (QSaveFile wrote through it).
void TestPackageListManager::saveToFile_isNeverWrittenThroughAJunction() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString canary = root.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString picked = root.filePath(QStringLiteral("picked"));
    QVERIFY(sak::test::createJunction(picked, canary));

    auto list = sak::PackageListManager::createList("Linked", "");
    sak::PackageListManager::addPackage(list, "firefox", "130.0", "");
    QVERIFY(!sak::PackageListManager::saveToFile(list, picked + QStringLiteral("/list.json")));
    QVERIFY2(sak::test::canaryIntact(canary, canary_name, canary_bytes),
             "the list was written through the junction");
    QCOMPARE(QDir(canary)
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
                 .size(),
             1);
}

// ============================================================================
// Conversion
// ============================================================================

void TestPackageListManager::toPackagePairs_returnsCorrectPairs() {
    auto list = sak::PackageListManager::createList("Test", "");
    sak::PackageListManager::addPackage(list, "firefox", "130.0");
    sak::PackageListManager::addPackage(list, "vlc");

    auto pairs = sak::PackageListManager::toPackagePairs(list);
    QCOMPARE(pairs.size(), 2);
    QCOMPARE(pairs[0].first, QString("firefox"));
    QCOMPARE(pairs[0].second, QString("130.0"));
    QCOMPARE(pairs[1].first, QString("vlc"));
    QVERIFY(pairs[1].second.isEmpty());
}

void TestPackageListManager::toPackagePairs_emptyList_returnsEmpty() {
    auto list = sak::PackageListManager::createList("Empty", "");
    auto pairs = sak::PackageListManager::toPackagePairs(list);
    QVERIFY(pairs.isEmpty());
}

QTEST_GUILESS_MAIN(TestPackageListManager)
#include "test_package_list_manager.moc"
