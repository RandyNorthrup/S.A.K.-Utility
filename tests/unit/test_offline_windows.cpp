// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_offline_windows.cpp
/// @brief An offline Windows is inventoried from copies of its hives, from NTFS only, and is never
///        written; the copies are unloaded and deleted (owner ruling 2026-11-17).

#include "sak/offline_windows.h"

#include "../support/fake_system_records.h"

#include <QHash>
#include <QtTest/QtTest>

#include <algorithm>
#include <tuple>

using namespace sak;
using sak::test::FakeSystemRecords;

namespace {

const QString kRoot = QStringLiteral("E:\\");
const QString kWork = QStringLiteral("C:\\SAK\\data\\offline-hives\\run-1");
const QString kSoftware = QStringLiteral("E:\\Windows\\System32\\config\\SOFTWARE");
const QString kAlice = QStringLiteral("E:\\Users\\Alice\\NTUSER.DAT");
const QString kUninstall = QStringLiteral("Microsoft\\Windows\\CurrentVersion\\Uninstall");

/// One value a hive file holds: (key below the hive's root, value name, text).
using HiveValue = std::tuple<QString, QString, QString>;

/// This PC as the inventory sees it; a "loaded" hive's contents appear in records() under its key.
class FakeOfflineHost final
    : public OfflineWindowsHost
    , public HiveLoader {
public:
    FakeSystemRecords registry;
    QHash<QString, QString> fileSystems{{kRoot, QStringLiteral("NTFS")}};
    QHash<QString, QStringList> folders;
    QHash<QString, QVector<HiveValue>> hiveFiles;  ///< the offline drive's hive files
    QHash<QString, QString> copies;                ///< copy -> what it was copied from
    QStringList removed;
    QStringList mountedNow;
    QSet<QString> failLoading;  ///< sources whose copy will not load
    bool workFolderMade = false;

    QString fileSystemOf(const QString& root) const override { return fileSystems.value(root); }
    bool readOnlyVolume(const QString& /*root*/) const override { return true; }
    QString runningWindowsDirectory() const override { return QStringLiteral("C:\\Windows"); }
    bool isFile(const QString& path) const override {
        return hiveFiles.contains(path) || registry.isFile(path);
    }
    QStringList subfolders(const QString& folder) const override { return folders.value(folder); }
    std::expected<QString, QString> createWorkFolder() override {
        workFolderMade = true;
        return kWork;
    }
    QString copyFile(const QString& source, const QString& target) override {
        if (!isFile(source)) {
            return QStringLiteral("no such file");
        }
        copies.insert(target, source);
        return {};
    }
    QString removeFolder(const QString& folder) override {
        removed.append(folder);
        return {};
    }
    HiveLoader& loader() override { return *this; }
    const SystemRecords& records() const override { return registry; }

    QString load(const QString& mountName, const QString& hiveFile) override {
        const QString source = copies.value(hiveFile);
        if (source.isEmpty() || failLoading.contains(source)) {
            return QStringLiteral("Windows error 1009");
        }
        for (const auto& [key, name, text] : hiveFiles.value(source)) {
            const QString path = mountName + QLatin1Char('\\') + key;
            if (name == QLatin1String("SystemComponent")) {
                registry.addDword(RegistryRoot::Users, path, name, text.toUInt());
            } else {
                registry.addText(RegistryRoot::Users, path, name, text);
            }
        }
        mountedNow.append(mountName);
        return {};
    }
    QString unload(const QString& mountName) override {
        registry.removeKeyTree(RegistryRoot::Users, mountName);
        mountedNow.removeAll(mountName);
        return {};
    }
    QStringList mounted() const override { return mountedNow; }
};

/// A dead PC: 7-Zip machine-wide, a 32-bit tool, a hidden component; Alice with a per-user
/// program; a Default profile (a template, not an account).
void deadPc(FakeOfflineHost& host) {
    host.hiveFiles.insert(kSoftware,
                          {{kUninstall + QStringLiteral("\\7-Zip"),
                            QStringLiteral("DisplayName"),
                            QStringLiteral("7-Zip 26.06 (x64)")},
                           {kUninstall + QStringLiteral("\\7-Zip"),
                            QStringLiteral("DisplayVersion"),
                            QStringLiteral("26.06")},
                           {kUninstall + QStringLiteral("\\Hidden"),
                            QStringLiteral("DisplayName"),
                            QStringLiteral("Runtime")},
                           {kUninstall + QStringLiteral("\\Hidden"),
                            QStringLiteral("SystemComponent"),
                            QStringLiteral("1")},
                           {QStringLiteral("WOW6432Node\\") + kUninstall + QStringLiteral("\\Tool"),
                            QStringLiteral("DisplayName"),
                            QStringLiteral("Old Tool")}});
    host.hiveFiles.insert(kSoftware + QStringLiteral(".LOG1"), {});
    host.hiveFiles.insert(kAlice,
                          {{QStringLiteral("Software\\") + kUninstall + QStringLiteral("\\Notes"),
                            QStringLiteral("DisplayName"),
                            QStringLiteral("Notes App")}});
    host.hiveFiles.insert(QStringLiteral("E:\\Users\\Default\\NTUSER.DAT"), {});
    host.folders.insert(
        QStringLiteral("E:\\Users"),
        {QStringLiteral("Alice"), QStringLiteral("Default"), QStringLiteral("Public")});
}

bool hasProgram(const OfflineInventory& inventory, const QString& name, const QString& account) {
    return std::ranges::any_of(inventory.programs, [&](const OfflineProgram& program) {
        return program.display_name == name && program.account == account;
    });
}

}  // namespace

class TestOfflineWindows : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void readsTheMachineAndEachAccountsPrograms();
    void theDriveIsOnlyReadAndTheCopiesGoAfter();
    void fat32AndExfatAreRefusedPlainly();
    void theRunningWindowsAndAnEmptyDriveAreRefused();
    void aHiveThatWillNotLoadIsNotedAndTheCopiesStillGo();
};

void TestOfflineWindows::readsTheMachineAndEachAccountsPrograms() {
    FakeOfflineHost host;
    deadPc(host);
    const auto inventory = inventoryOfflineWindows(QStringLiteral("E:"), host);
    QVERIFY2(inventory.has_value(), inventory.has_value() ? "" : qPrintable(inventory.error()));
    QCOMPARE(inventory->windows_root, kRoot);
    QCOMPARE(inventory->file_system, QStringLiteral("NTFS"));
    QVERIFY(inventory->read_only_volume);
    QVERIFY(hasProgram(*inventory, QStringLiteral("7-Zip 26.06 (x64)"), {}));
    QVERIFY(hasProgram(*inventory, QStringLiteral("Old Tool"), {}));
    QVERIFY(hasProgram(*inventory, QStringLiteral("Notes App"), QStringLiteral("Alice")));
    QCOMPARE(inventory->accounts, QStringList{QStringLiteral("Alice")});  // not Default, Public
    QVERIFY(!hasProgram(*inventory, QStringLiteral("Runtime"), {}));      // a system component
    QCOMPARE(inventory->programs.size(), 3);
}

void TestOfflineWindows::theDriveIsOnlyReadAndTheCopiesGoAfter() {
    FakeOfflineHost host;
    deadPc(host);
    QVERIFY(inventoryOfflineWindows(kRoot, host).has_value());
    // Every copy went into the protected work folder, from the drive; nothing onto the drive.
    QVERIFY(!host.copies.isEmpty());
    for (auto it = host.copies.cbegin(); it != host.copies.cend(); ++it) {
        QVERIFY2(it.key().startsWith(kWork + QLatin1Char('\\')), qPrintable(it.key()));
        QVERIFY2(it.value().startsWith(kRoot), qPrintable(it.value()));
    }
    QVERIFY(host.copies.values().contains(kSoftware + QStringLiteral(".LOG1")));
    // Unloaded, then deleted.
    QVERIFY(host.mountedNow.isEmpty());
    QCOMPARE(host.removed, QStringList{kWork});
}

void TestOfflineWindows::fat32AndExfatAreRefusedPlainly() {
    for (const char* file_system : {"FAT32", "exFAT"}) {
        FakeOfflineHost host;
        deadPc(host);
        host.fileSystems.insert(kRoot, QString::fromLatin1(file_system));
        const auto inventory = inventoryOfflineWindows(kRoot, host);
        QVERIFY(!inventory.has_value());
        QVERIFY2(inventory.error().contains(QStringLiteral("only from NTFS")),
                 qPrintable(inventory.error()));
        QVERIFY(inventory.error().contains(QString::fromLatin1(file_system)));
        QVERIFY(!host.workFolderMade);
        QVERIFY(host.copies.isEmpty());
    }
}

void TestOfflineWindows::theRunningWindowsAndAnEmptyDriveAreRefused() {
    FakeOfflineHost host;
    deadPc(host);
    host.hiveFiles.insert(QStringLiteral("C:\\Windows\\System32\\config\\SOFTWARE"), {});
    host.fileSystems.insert(QStringLiteral("C:\\"), QStringLiteral("NTFS"));
    const auto running = inventoryOfflineWindows(QStringLiteral("C:\\"), host);
    QVERIFY(!running.has_value());
    QVERIFY(running.error().contains(QStringLiteral("running now")));
    const auto empty = inventoryOfflineWindows(QStringLiteral("F:\\"), host);
    QVERIFY(!empty.has_value());
    QVERIFY(empty.error().contains(QStringLiteral("holds no Windows")));
    QVERIFY(!inventoryOfflineWindows(QStringLiteral("\\\\server\\share"), host).has_value());
    QVERIFY(!host.workFolderMade);
}

void TestOfflineWindows::aHiveThatWillNotLoadIsNotedAndTheCopiesStillGo() {
    FakeOfflineHost host;
    deadPc(host);
    host.failLoading.insert(kAlice);
    const auto inventory = inventoryOfflineWindows(kRoot, host);
    QVERIFY(inventory.has_value());
    QVERIFY(hasProgram(*inventory, QStringLiteral("7-Zip 26.06 (x64)"), {}));
    QVERIFY(!hasProgram(*inventory, QStringLiteral("Notes App"), QStringLiteral("Alice")));
    QVERIFY(std::ranges::any_of(inventory->notes, [](const QString& note) {
        return note.contains(QStringLiteral("Alice"));
    }));
    QVERIFY(host.mountedNow.isEmpty());
    QCOMPARE(host.removed, QStringList{kWork});
}

QTEST_GUILESS_MAIN(TestOfflineWindows)
#include "test_offline_windows.moc"
