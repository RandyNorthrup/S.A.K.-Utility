// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_apfs_file_system_reader.h
/// @brief Read-only APFS file browser for Partition Manager.

#pragma once

#include <QByteArray>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

class QIODevice;

namespace sak {

inline constexpr int kPartitionApfsDefaultBrowseEntryLimit = 1000;

struct PartitionApfsFileEntry {
    QString path;
    QString name;
    QString type;
    uint64_t object_id{0};
    uint64_t size_bytes{0};
    bool directory{false};
    bool regular_file{false};
    bool symlink{false};
    // Transparent decmpfs compression (inline or resource-fork), read from the inode's
    // decmpfs attribute / uncompressed-size flag during listing.
    bool compressed{false};
    // APFS_INODE_IS_SPARSE: the file has trailing/embedded holes that read as zeros.
    bool sparse{false};
    // The inode's full st_mode (type + permission bits), so a non-regular entry
    // (symlink, FIFO, socket, device) can be preserved verbatim across a mutation.
    uint16_t mode{0};
    // Identity metadata recovered from the inode (owner/group @0x48/0x4C, bsd_flags @0x44,
    // the four j_inode_val timestamps). has_inode_metadata is true only when the entry's
    // inode record was found, so an arbitrary import can preserve a real Apple file's
    // ownership/permissions/flags/times instead of stamping generated defaults.
    uint32_t uid{0};
    uint32_t gid{0};
    uint32_t bsd_flags{0};
    uint64_t create_time{0};
    uint64_t mod_time{0};
    uint64_t change_time{0};
    uint64_t access_time{0};
    bool has_inode_metadata{false};
    // The entry's named attributes (embedded and data-stream), sorted, without the internal
    // com.apple.decmpfs, so a caller can see a directory's or file's xattrs without reading it.
    QStringList xattr_names;
    // The directory entry's date_added (APFS ns), Finder's Date Added; 0 when not listed.
    uint64_t date_added{0};
};

struct PartitionApfsFileReadResult {
    bool ok{false};
    // True if the returned data is a prefix of a larger file (the read hit the byte
    // cap). Any caller that PERSISTS or HASHES these bytes -- export, copy-out, file
    // hash, or a read-modify-write byte patch -- MUST treat this as failure: writing
    // or hashing the prefix silently yields a short file or a wrong-file digest that
    // is indistinguishable from a complete one. Only a purely on-screen preview may
    // ignore it.
    bool truncated{false};
    QString file_system;
    QString volume_name;
    QStringList blockers;
    QStringList warnings;
    QVector<PartitionApfsFileEntry> entries;
    QByteArray data;
    // A7 (A-h): the read file's named extended attributes (ACL, Finder info, user
    // xattrs), each as (name, embedded value). Populated by readFile.
    QVector<QPair<QString, QByteArray>> xattrs;
    // Data-stream named attributes of the file just read that `xattrs` does not carry (a
    // value too large to embed, or a resource fork on an uncompressed file). A compressed
    // file's own compressed-content attributes are not listed: `data` already holds what
    // they encode. A caller that copies the file must refuse rather than drop these.
    QStringList stream_xattr_names;
    // Volume facts, set on every successful listing or read, so a caller that rebuilds the
    // volume elsewhere can refuse a source it cannot reproduce instead of silently dropping
    // part of it.
    uint32_t volume_count{0};    // live volumes in the container (nonzero nx_fs_oid slots)
    bool case_sensitive{false};  // the read volume lacks APFS_INCOMPAT_CASE_INSENSITIVE
    uint64_t snapshot_count{0};  // apfs_num_snapshots of the read volume
    // A listing's own directory (identity and attribute names); entries hold only its children.
    PartitionApfsFileEntry listed_directory;
};

struct PartitionApfsDirectoryExportResult {
    bool ok{false};
    QStringList blockers;
    QStringList warnings;
    int files_exported{0};
    int directories_exported{0};
    int symlinks_skipped{0};
    int entries_scanned{0};
    uint64_t bytes_exported{0};
};

/// One folder of a volume and how many items it holds directly (files, folders, links and other
/// entries). The volume's top folder is "/".
struct PartitionApfsFolderItemCount {
    QString path;
    int items{0};
};

struct PartitionApfsFolderItemCountResult {
    bool ok{false};
    QStringList blockers;
    /// Every folder reachable from the volume's top folder that holds more than the asked limit,
    /// the fullest first (ties by path). Empty when ok and no folder is over the limit.
    QVector<PartitionApfsFolderItemCount> folders;
};

struct PartitionApfsDirectoryExportOptions {
    int max_entries{kPartitionApfsDefaultBrowseEntryLimit};
    uint64_t max_file_bytes{0};
    uint64_t max_total_bytes{0};
};

class PartitionApfsFileSystemReader {
public:
    /// @p credential (optional) is the FileVault volume password or personal
    /// recovery key used to unlock a software-encrypted volume; held in memory only.
    [[nodiscard]] static PartitionApfsFileReadResult listDirectory(
        QIODevice* device,
        const QString& path = {},
        int max_entries = kPartitionApfsDefaultBrowseEntryLimit,
        const QString& credential = {});
    [[nodiscard]] static PartitionApfsFileReadResult listDirectoryFromImage(
        const QString& image_path,
        const QString& path = {},
        int max_entries = kPartitionApfsDefaultBrowseEntryLimit,
        const QString& credential = {});
    [[nodiscard]] static PartitionApfsFileReadResult readFile(QIODevice* device,
                                                              const QString& path,
                                                              uint64_t max_bytes,
                                                              const QString& credential = {});
    [[nodiscard]] static PartitionApfsFileReadResult readFileFromImage(
        const QString& image_path,
        const QString& path,
        uint64_t max_bytes,
        const QString& credential = {});
    /// @brief The named attributes of any inode (file, symlink or directory; "/" is the root):
    /// embedded values in `xattrs`, data-stream names in `stream_xattr_names`, identity in
    /// entries[0]. A symlink's target is its com.apple.fs.symlink attribute.
    [[nodiscard]] static PartitionApfsFileReadResult readAttributesFromImage(
        const QString& image_path, const QString& path, const QString& credential = {});
    [[nodiscard]] static PartitionApfsDirectoryExportResult exportDirectoryFromImage(
        const QString& image_path,
        const QString& source_path,
        const QString& output_directory,
        const PartitionApfsDirectoryExportOptions& options);
    /// @brief Every folder of the volume holding more than @p max_items items, counted in one
    /// scan of the file-system tree, so a writer can refuse a volume it cannot preserve before
    /// it reads or writes anything else.
    [[nodiscard]] static PartitionApfsFolderItemCountResult foldersOverLimitFromImage(
        const QString& image_path, int max_items, const QString& credential = {});

#ifdef SAK_PARTITION_FS_TEST_HOOKS
    // Test-only: compiled only into test targets that define SAK_PARTITION_FS_TEST_HOOKS.
    /// @brief True when @p child resolves (junctions/symlinks followed) to a real path at or
    ///        under the canonical @p canonical_root. Pure seam for the export junction/symlink
    ///        TOCTOU guard: fails closed on an empty root or an unresolvable/vanished child, and
    ///        rejects a sibling-prefix (Root vs RootX). Same logic guards the ext exporter.
    [[nodiscard]] static bool exportPathWithinRootForTesting(const QString& canonical_root,
                                                             const QString& child);
#endif  // SAK_PARTITION_FS_TEST_HOOKS
};

}  // namespace sak
