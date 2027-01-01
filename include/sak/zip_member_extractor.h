// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file zip_member_extractor.h
/// @brief Streams ONE member out of a zip archive to a file, for an image a vendor ships zipped:
///        Memtest86+ (an ISO in a zip), FreeDOS (a disk image in a zip) and ChromeOS Flex (a
///        9.5 GB disk image in a ZIP64 archive).
///
/// The File Management zip engine (FileExplorerArchiveService) reads each entry into memory and
/// caps one at 512 MiB, which is right for a user's archives and wrong for a disk image. This
/// reads the member in bounded chunks instead: stored or deflated, ZIP64 included, with its
/// CRC-32 and declared size checked, and every byte handed to @p on_data so the caller can hash
/// it in the same pass. Nothing else in the archive is touched.

#include <QByteArrayView>
#include <QString>

#include <expected>
#include <functional>

namespace sak {

/// Extract @p member_name (matched without regard to case) from @p zip_path into the new file
/// @p out_path, which must not exist. Returns the bytes written. On any failure the partial
/// output is removed. @p cancelled, when set, is asked between chunks.
[[nodiscard]] std::expected<qint64, QString> extractZipMember(
    const QString& zip_path,
    const QString& member_name,
    const QString& out_path,
    const std::function<void(QByteArrayView)>& on_data,
    const std::function<bool()>& cancelled = {});

}  // namespace sak
