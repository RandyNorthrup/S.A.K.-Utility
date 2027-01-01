// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_windows_user_scanner.cpp
/// @brief Unit tests for WindowsUserScanner

#include "sak/windows_user_scanner.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>

using namespace sak;

class TestWindowsUserScanner : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void construction_default();
    void getCurrentUsername_nonEmpty();
    void getProfilePath_currentUser();
    void getProfilePath_nonExistentUser();
    void getProfilePath_emptyUsernameFailsClosed();  // R5-G23-4 fail-closed guard
    void estimateProfileSize_invalidPath();
    void getDefaultFolderSelections_fixtureProfile();
    void getDefaultFolderSelections_invalidPath();
    void getDefaultFolderSelections_stopLeavesTheWalkEarly();
    void sumFolderFileSizes_sumsRealFiles();  // B10-31 per-folder sizing
    void sumFolderFileSizes_stopLeavesTheWalkEarly();
    void scanUsers_findsThisAccount();
};

void TestWindowsUserScanner::sumFolderFileSizes_sumsRealFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // 5 + 3 bytes at two nesting levels; a per-folder selection must report the
    // real total (previously it called estimateProfileSize on the folder and got 0).
    QFile a(QDir(dir.path()).filePath("a.txt"));
    QVERIFY(a.open(QIODevice::WriteOnly));
    a.write("hello");  // 5
    a.close();
    QVERIFY(QDir(dir.path()).mkpath("sub"));
    QFile b(QDir(dir.path()).filePath("sub/b.txt"));
    QVERIFY(b.open(QIODevice::WriteOnly));
    b.write("abc");  // 3
    b.close();

    QCOMPARE(WindowsUserScanner::sumFolderFileSizes(dir.path(), 1000), static_cast<qint64>(8));
    // An absent folder sizes to 0.
    QCOMPARE(WindowsUserScanner::sumFolderFileSizes(QDir(dir.path()).filePath("nope"), 1000),
             static_cast<qint64>(0));
}

void TestWindowsUserScanner::sumFolderFileSizes_stopLeavesTheWalkEarly() {
    // The offline scan sizes each default folder of a profile on a disk that may be dying, so the
    // stop reaches this walk: a requested stop answers before reading a single entry, and the
    // answer is a number the caller discards rather than a total.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile a(QDir(dir.path()).filePath("a.txt"));
    QVERIFY(a.open(QIODevice::WriteOnly));
    a.write("hello");
    a.close();

    QCOMPARE(WindowsUserScanner::sumFolderFileSizes(dir.path(), 1000, [] { return true; }),
             static_cast<qint64>(0));
    QCOMPARE(WindowsUserScanner::sumFolderFileSizes(dir.path(), 1000, [] { return false; }),
             static_cast<qint64>(5));
}

void TestWindowsUserScanner::getDefaultFolderSelections_stopLeavesTheWalkEarly() {
    // Nine folders measured twice each is the longest part of an offline profile after its size
    // walk, so a stop must leave from inside it. A partial set would be read as folders with no
    // files, so a stopped call returns no selections at all.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkpath("Documents"));
    for (int file_number = 0; file_number < 3; ++file_number) {
        QFile file(QDir(dir.path()).filePath(QStringLiteral("Documents/f%1.txt").arg(file_number)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("hello");
    }

    int full_asks = 0;
    const QVector<FolderSelection> full =
        WindowsUserScanner::getDefaultFolderSelections(dir.path(), [&full_asks] {
            ++full_asks;
            return false;
        });
    QVERIFY(!full.isEmpty());

    int stopped_asks = 0;
    const QVector<FolderSelection> stopped = WindowsUserScanner::getDefaultFolderSelections(
        dir.path(), [&stopped_asks] { return ++stopped_asks > 2; });
    QVERIFY(stopped.isEmpty());         // nothing partial is handed back
    QVERIFY(stopped_asks < full_asks);  // and the walk left instead of finishing the profile
}

void TestWindowsUserScanner::construction_default() {
    WindowsUserScanner scanner;
    QVERIFY(scanner.parent() == nullptr);  // default ctor forwards a null parent
}

void TestWindowsUserScanner::getCurrentUsername_nonEmpty() {
    const QString username = WindowsUserScanner::getCurrentUsername();
    QVERIFY(!username.isEmpty());
    QVERIFY(username.length() > 0);
}

void TestWindowsUserScanner::getProfilePath_currentUser() {
    const QString username = WindowsUserScanner::getCurrentUsername();
    const QString profile_path = WindowsUserScanner::getProfilePath(username);
    QVERIFY(!profile_path.isEmpty());
    QVERIFY(QDir(profile_path).exists());
}

void TestWindowsUserScanner::getProfilePath_nonExistentUser() {
    const QString profile_path =
        WindowsUserScanner::getProfilePath(QStringLiteral("NonExistentUser_XYZ_12345"));
    // Production never yields a non-empty non-existent path (both non-empty returns are
    // existence-gated), so a bogus account resolves to exactly the empty string.
    QVERIFY(profile_path.isEmpty());
}

void TestWindowsUserScanner::getProfilePath_emptyUsernameFailsClosed() {
    // R5-G23-4: an empty username must FAIL CLOSED (return an empty path). Without the guard,
    // the standard-location path "<SystemDrive>\Users\<name>" collapses to the profiles ROOT
    // ("<SystemDrive>\Users\") -- which exists -- so an empty name would resolve to the parent
    // of EVERY user's profile and be reported as a real, existing profile. The guard returns {}
    // before that. Deterministic and platform-independent (the empty-name check runs before any
    // registry/SystemDrive lookup); non-vacuous by construction -- if the guard were removed the
    // call would return a non-empty, existing directory here, turning this assertion red.
    const QString profile_path = WindowsUserScanner::getProfilePath(QString());
    QVERIFY2(profile_path.isEmpty(),
             qPrintable(QStringLiteral("empty username must not resolve to a profile, got: %1")
                            .arg(profile_path)));
}

void TestWindowsUserScanner::estimateProfileSize_invalidPath() {
    const qint64 size =
        WindowsUserScanner::estimateProfileSize(QStringLiteral("C:\\Invalid_Profile_Path_12345"));
    QCOMPARE(size, static_cast<qint64>(0));
}

void TestWindowsUserScanner::getDefaultFolderSelections_fixtureProfile() {
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    QVERIFY(QDir(profile.path()).mkpath(QStringLiteral("Documents/sub")));
    QFile document(profile.filePath(QStringLiteral("Documents/sub/note.txt")));
    QVERIFY(document.open(QIODevice::WriteOnly));
    QCOMPARE(document.write("fixture"), static_cast<qint64>(7));
    document.close();

    const auto selections = WindowsUserScanner::getDefaultFolderSelections(profile.path());
    QCOMPARE(selections.size(), 9);
    const auto documents = std::ranges::find_if(selections, [](const FolderSelection& selection) {
        return selection.type == FolderType::Documents;
    });
    QVERIFY(documents != selections.end());
    QCOMPARE(documents->size_bytes, static_cast<qint64>(7));
    QCOMPARE(documents->file_count, 1);
}

void TestWindowsUserScanner::getDefaultFolderSelections_invalidPath() {
    const auto selections = WindowsUserScanner::getDefaultFolderSelections(
        QStringLiteral("C:\\Invalid_Profile_Path_12345"));
    // The fixed 9-entry folder catalog is returned unconditionally; for a path that exists for no
    // folder, every entry must size to zero. `size() >= 0` was a tautology (a container length is
    // never negative); pin the catalog count and the all-zero sizing an invalid path must yield, so
    // a regression that sized the wrong path or dropped the existence guard fails here.
    QCOMPARE(selections.size(), 9);
    for (const auto& sel : selections) {
        QVERIFY2(sel.size_bytes == 0 && sel.file_count == 0, qPrintable(sel.display_name));
    }
}

// No test ran the scan itself. It must list accounts for whoever is running it, administrator or
// not: it asks only for names, which any account may read.
void TestWindowsUserScanner::scanUsers_findsThisAccount() {
    WindowsUserScanner scanner;
    bool query_ok = false;
    const QVector<UserProfile> users = scanner.scanUsers(query_ok);
    QVERIFY(query_ok);
    const QString me = WindowsUserScanner::getCurrentUsername();
    const bool found = std::ranges::any_of(users, [&me](const UserProfile& user) {
        return user.username.compare(me, Qt::CaseInsensitive) == 0;
    });
    QVERIFY2(found, qPrintable(me));
}

QTEST_MAIN(TestWindowsUserScanner)
#include "test_windows_user_scanner.moc"
