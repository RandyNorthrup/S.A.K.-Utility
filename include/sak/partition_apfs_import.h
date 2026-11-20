// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_apfs_import.h
/// @brief Arbitrary APFS import: rebuild a foreign volume into a fresh S.A.K. container.

#pragma once

#include "sak/partition_apfs_writer.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <cstdint>
#ifdef SAK_PARTITION_FS_TEST_HOOKS
#include <QIODevice>

#include <functional>
#endif

namespace sak {

/// @brief Request to rebuild a foreign APFS volume's live tree into a freshly formatted
///        S.A.K. container (sak_apfs_writer_cli import-image).
struct PartitionApfsImportRequest {
    QString source_image_path;
    QString output_image_path;
    uint64_t target_container_bytes{0};
    uint32_t block_size_bytes{0};
    // Optional: a root file added (or replaced) after the import, without adopted identity.
    QString added_file_name;
    QByteArray added_file_data;
    PartitionApfsWriteOptions options;
};

struct PartitionApfsImportResult {
    bool ok{false};
    QStringList blockers;
    QStringList warnings;
    QString volume_name;
    int imported_file_count{0};
    int imported_directory_count{0};
    int imported_symlink_count{0};
    int imported_hardlink_count{0};
    // Compressed source files are re-emitted uncompressed with identical content (and
    // UF_COMPRESSED cleared); sparse files are re-emitted dense with identical content.
    int decompressed_file_count{0};
    int densified_file_count{0};
};

/// @brief Arbitrary APFS import: every directory, regular file and symlink of the source
///        volume is re-emitted with its owner, group, mode, flags, timestamps and embedded
///        named attributes, hard links whose names are all in the root keep one inode, and
///        the volume root keeps its identity. A source the rebuild cannot reproduce is
///        refused, never imported partly: more than one volume, a case-sensitive volume,
///        snapshots, data-stream attributes, special files, or hard links below the root.
class PartitionApfsImporter {
public:
    [[nodiscard]] static PartitionApfsImportResult importImage(
        const PartitionApfsImportRequest& request);
#ifdef SAK_PARTITION_FS_TEST_HOOKS
    /// Test-only seam, compiled only into test targets that define SAK_PARTITION_FS_TEST_HOOKS:
    /// @p writer writes each chunk of the finished container to the staged output (@p sink) in
    /// place of the plain write, returning false to fail the copy there as a short write would.
    /// An empty function puts the plain write back.
    static void setPublishChunkWriterForTesting(
        std::function<bool(QIODevice* sink, const QByteArray& chunk)> writer);
#endif
};

}  // namespace sak
