// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/drive_root_type.h"

#include <QDir>
#include <QFileInfo>

#include <windows.h>

namespace sak {

namespace {

/// "X:\": a drive letter, a colon and a separator.
constexpr qsizetype kDriveRootLength = 3;

}  // namespace

unsigned int rootDriveType(const QString& path) {
    const QString root =
        QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).left(kDriveRootLength);
    if (root.size() < kDriveRootLength || root.at(1) != QLatin1Char(':')) {
        return DRIVE_UNKNOWN;
    }
    return GetDriveTypeW(reinterpret_cast<LPCWSTR>(root.utf16()));
}

bool isLocalDriveType(unsigned int drive_type) {
    switch (drive_type) {
    case DRIVE_FIXED:
    case DRIVE_REMOVABLE:
    case DRIVE_CDROM:
    case DRIVE_RAMDISK:
        return true;
    default:
        return false;
    }
}

}  // namespace sak
