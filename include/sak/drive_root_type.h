// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file drive_root_type.h
/// @brief What kind of drive a path's "X:\" root is, asked of Windows' own mount table: one
/// answer shared by Advanced Search (a mapped network drive goes through its bounded probe), the
/// BitLocker key backup (no key goes to a network drive) and the AI chat's attachments (only this
/// PC's own volumes).

#include <QString>

namespace sak {

/// GetDriveTypeW of @p path's "X:\" root, or 0 (DRIVE_UNKNOWN) when the path has no drive-letter
/// root (a UNC or device path). A relative name is taken against the current folder. Windows
/// answers from its mount table, so this never touches a (possibly unresponsive) share.
[[nodiscard]] unsigned int rootDriveType(const QString& path);

/// Whether @p drive_type (a rootDriveType answer) is a volume of this PC: fixed, removable,
/// optical or a RAM disk. A network drive, an unknown root and no root are not.
[[nodiscard]] bool isLocalDriveType(unsigned int drive_type);

}  // namespace sak
