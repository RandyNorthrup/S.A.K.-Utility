// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_drive_root_type.cpp
/// @brief rootDriveType and isLocalDriveType: the temp folder's drive is one of this PC's own; a
/// UNC path has no drive-letter root; fixed, removable, optical and RAM disks are local, and a
/// network drive, an unknown root and a missing root are not.

#include "sak/drive_root_type.h"

#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <windows.h>

using namespace sak;

class TestDriveRootType : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void tempFoldersDrive_isLocal();
    void uncPath_hasNoDriveLetterRoot();
    void localTypes_areTheVolumesOfThisPc();
};

void TestDriveRootType::tempFoldersDrive_isLocal() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const unsigned int type = rootDriveType(dir.path());
    QVERIFY2(isLocalDriveType(type), qPrintable(QString::number(type)));
}

void TestDriveRootType::uncPath_hasNoDriveLetterRoot() {
    QCOMPARE(rootDriveType(QStringLiteral("\\\\server\\share\\notes.txt")),
             static_cast<unsigned int>(DRIVE_UNKNOWN));
    QCOMPARE(rootDriveType(QStringLiteral("//server/share/notes.txt")),
             static_cast<unsigned int>(DRIVE_UNKNOWN));
}

void TestDriveRootType::localTypes_areTheVolumesOfThisPc() {
    QVERIFY(isLocalDriveType(DRIVE_FIXED));
    QVERIFY(isLocalDriveType(DRIVE_REMOVABLE));
    QVERIFY(isLocalDriveType(DRIVE_CDROM));
    QVERIFY(isLocalDriveType(DRIVE_RAMDISK));
    QVERIFY(!isLocalDriveType(DRIVE_REMOTE));
    QVERIFY(!isLocalDriveType(DRIVE_UNKNOWN));
    QVERIFY(!isLocalDriveType(DRIVE_NO_ROOT_DIR));
}

QTEST_GUILESS_MAIN(TestDriveRootType)
#include "test_drive_root_type.moc"
