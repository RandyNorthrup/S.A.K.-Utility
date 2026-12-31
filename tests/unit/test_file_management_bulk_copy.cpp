// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_file_management_bulk_copy.cpp
/// @brief The File Management directory copies on a folder past the old per-folder entry cap.
///
/// Moved out of test_file_management_file_system (2026-12-01): each case writes 10,001 files and
/// copies them, which took 126-208 s of that suite's 300 s limit and crossed it once on a slow
/// hosted runner (run 46626855569). Here they have a limit of their own (tests/CMakeLists.txt), and
/// the file-system suite keeps 300 s.

#include "sak/file_management_file_system.h"

#include "../support/numbered_files.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <cstdint>

namespace {

// The per-folder entry count the directory copies used to stop at, skipping the rest with only a
// warning. A folder one past it must now copy whole.
constexpr int kOldPerFolderEntryCap = 10'000;
constexpr int kPastOldCapFileCount = kOldPerFolderEntryCap + 1;

}  // namespace

class FileManagementBulkCopyTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Owner rule: never silently lose a customer's data. Both directory copies used to stop at
    // 10,000 entries per folder and skip the rest with only a warning. A folder past that count
    // must now copy whole.
    void exportDirectoryToHostCopiesAFolderPastTheOldCap() {
        QTemporaryDir source;
        QTemporaryDir destination;
        QVERIFY(source.isValid());
        QVERIFY(destination.isValid());
        const QString folder = QDir(source.path()).filePath(QStringLiteral("big"));
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(sak::test::writeNumberedFiles(folder, kPastOldCapFileCount));

        const auto target = sak::FileManagementFileSystemBridge::localTarget(source.path());
        const QString destRoot = QDir(destination.path()).filePath(QStringLiteral("exported"));
        const auto result =
            sak::FileManagementFileSystemBridge::exportDirectoryToHost(target, folder, destRoot, 0);
        QVERIFY2(result.ok, qPrintable(result.blockers.join(QStringLiteral("; "))));
        QVERIFY(result.complete);
        QCOMPARE(result.files_exported, kPastOldCapFileCount);
        QCOMPARE(result.entries_skipped, 0);
        QVERIFY2(result.warnings.isEmpty(), qPrintable(result.warnings.join(QStringLiteral("; "))));
        QCOMPARE(result.bytes_written, static_cast<uint64_t>(kPastOldCapFileCount));
        const QString mismatch = sak::test::numberedFilesMismatch(destRoot, kPastOldCapFileCount);
        QVERIFY2(mismatch.isEmpty(), qPrintable(mismatch));
    }

    void importDirectoryFromHostCopiesAFolderPastTheOldCap() {
        QTemporaryDir source;
        QTemporaryDir destination;
        QVERIFY(source.isValid());
        QVERIFY(destination.isValid());
        QVERIFY(sak::test::writeNumberedFiles(source.path(), kPastOldCapFileCount));

        const auto target = sak::FileManagementFileSystemBridge::localTarget(destination.path());
        const QString destRoot = QDir(destination.path()).filePath(QStringLiteral("imported"));
        const auto result = sak::FileManagementFileSystemBridge::importDirectoryFromHost(
            target, source.path(), destRoot);
        QVERIFY2(result.ok, qPrintable(result.blockers.join(QStringLiteral("; "))));
        QVERIFY(result.complete);
        QCOMPARE(result.files_imported, kPastOldCapFileCount);
        QCOMPARE(result.entries_skipped, 0);
        QVERIFY2(result.warnings.isEmpty(), qPrintable(result.warnings.join(QStringLiteral("; "))));
        QCOMPARE(result.bytes_written, static_cast<uint64_t>(kPastOldCapFileCount));
        const QString mismatch = sak::test::numberedFilesMismatch(destRoot, kPastOldCapFileCount);
        QVERIFY2(mismatch.isEmpty(), qPrintable(mismatch));
    }
};

QTEST_MAIN(FileManagementBulkCopyTests)
#include "test_file_management_bulk_copy.moc"
