// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_hfs_internal.h
/// @brief HFS+/HFSX engine (HfsReader), shared by the read-only browser and the
///        writer via their thin .cpp wrappers. Header-only, internal anonymous
///        namespace; shared primitives live in partition_hfs_core.h. Follow-up
///        (docs/archive/APFS_HFS_FULL_DRIVER_WRITE_PLAN.md): promote to a
///        compiled-once sak::hfs_detail module.

#pragma once

#include "sak/format_utils.h"
#include "sak/hfs_btree_node_offset.h"
#include "sak/partition_hfs_core.h"
#include "sak/partition_raw_device_io.h"

#include <memory>

namespace sak {
namespace {

// A pull source for an HFS+ fork payload: either an in-memory buffer (the
// certified path, byte-identical to passing a QByteArray) or a host file streamed
// block-by-block so an arbitrarily large file never resides whole in RAM (peak RAM
// is one allocation block). Bytes are yielded strictly sequentially via nextChunk;
// a file source opens its QFile once, lazily, on the first pull. Move-only because
// it owns the open file handle.
class HfsForkDataSource {
public:
    HfsForkDataSource() = default;
    HfsForkDataSource(const HfsForkDataSource&) = delete;
    HfsForkDataSource& operator=(const HfsForkDataSource&) = delete;
    HfsForkDataSource(HfsForkDataSource&&) = default;
    HfsForkDataSource& operator=(HfsForkDataSource&&) = default;
    ~HfsForkDataSource() = default;

    [[nodiscard]] static HfsForkDataSource fromBytes(QByteArray bytes) {
        HfsForkDataSource source;
        source.m_size = static_cast<uint64_t>(bytes.size());
        source.m_bytes = std::move(bytes);
        return source;
    }

    [[nodiscard]] static HfsForkDataSource fromFile(QString path, uint64_t size) {
        HfsForkDataSource source;
        source.m_is_file = true;
        source.m_path = std::move(path);
        source.m_size = size;
        return source;
    }

    [[nodiscard]] uint64_t size() const { return m_size; }
    [[nodiscard]] bool isEmpty() const { return m_size == 0; }
    [[nodiscard]] bool isFile() const { return m_is_file; }
    [[nodiscard]] const QByteArray& bytes() const { return m_bytes; }
    [[nodiscard]] const QString& path() const { return m_path; }

    // Yield the next @p length bytes in sequence, or nullopt on a short read or an
    // open failure (fail closed). @p length never exceeds the bytes still unread.
    [[nodiscard]] std::optional<QByteArray> nextChunk(uint64_t length) {
        if (length == 0) {
            return QByteArray();
        }
        if (length > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
            return std::nullopt;
        }
        if (m_is_file) {
            return nextFileChunk(static_cast<qsizetype>(length));
        }
        if (m_cursor + length > static_cast<uint64_t>(m_bytes.size())) {
            return std::nullopt;
        }
        QByteArray chunk = m_bytes.mid(static_cast<qsizetype>(m_cursor),
                                       static_cast<qsizetype>(length));
        m_cursor += length;
        return chunk;
    }

private:
    [[nodiscard]] std::optional<QByteArray> nextFileChunk(qsizetype length) {
        if (!m_file) {
            m_file = std::make_unique<QFile>(m_path);
            if (!m_file->open(QIODevice::ReadOnly)) {
                return std::nullopt;
            }
        }
        QByteArray chunk = m_file->read(length);
        if (chunk.size() != length) {
            return std::nullopt;
        }
        return chunk;
    }

    QByteArray m_bytes;             // memory source (empty for a file source)
    QString m_path;                 // host file source (empty for a memory source)
    std::unique_ptr<QFile> m_file;  // opened lazily on the first file pull
    uint64_t m_size{0};             // logical payload size in bytes
    uint64_t m_cursor{0};           // memory-source read cursor
    bool m_is_file{false};
};

// The checked durable flush the engine's write barriers run (flushDeviceBuffers in the product; the
// writer's test seam can stand in for it).
using HfsDurableFlush = bool (*)(QIODevice* device, QString* error_message);

class HfsReader {
public:
    explicit HfsReader(QIODevice* device, HfsDurableFlush durable_flush = &flushDeviceBuffers)
        : m_device(device), m_durable_flush(durable_flush) {}

    [[nodiscard]] bool load() {
        if (!m_device || !m_device->isReadable()) {
            m_blockers.append(QStringLiteral("Readable HFS+ device or image is required"));
            return false;
        }

        if (!loadDirectVolumeHeader() && !loadWrappedVolumeHeader()) {
            m_blockers.append(QStringLiteral("HFS+ volume header was not found"));
            return false;
        }
        validateVolume();
        if (!m_blockers.isEmpty()) {
            return false;
        }
        loadExtentsOverflowRecords();
        if (!m_blockers.isEmpty()) {
            return false;
        }
        loadCatalogHeader();
        return m_blockers.isEmpty();
    }

    [[nodiscard]] QStringList blockers() const { return m_blockers; }
    [[nodiscard]] QStringList warnings() const { return m_warnings; }

    [[nodiscard]] PartitionHfsFileReadResult listDirectory(const QString& path, int maxEntries) {
        PartitionHfsFileReadResult result = baseResult();
        const auto folderId = resolveFolderPath(path);
        if (!folderId.has_value()) {
            result.blockers = m_blockers;
            return result;
        }

        const QString parent = normalizedDisplayPath(path);
        const auto records = childRecords(*folderId, std::max(1, maxEntries));
        if (!records.has_value()) {
            result.blockers = m_blockers;
            return result;
        }
        for (const auto& record : *records) {
            PartitionHfsFileEntry entry = entryFor(record, parent);
            if (record.hardLinkAlias()) {
                enrichHardLinkEntrySize(record, &entry);
            }
            result.entries.append(entry);
        }
        result.blockers = m_blockers;
        result.warnings.append(m_warnings);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileReadResult readFile(const QString& path, uint64_t maxBytes) {
        return readCatalogFileFork(path, maxBytes, HfsForkSelector::Data);
    }

    [[nodiscard]] PartitionHfsFileReadResult readResourceFork(const QString& path,
                                                              uint64_t maxBytes) {
        return readCatalogFileFork(path, maxBytes, HfsForkSelector::Resource);
    }

    [[nodiscard]] PartitionHfsFileWriteResult overwriteFileSameSize(
        const QString& path, const QByteArray& data, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockers(data, options, &result.blockers);
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.catalog_id = record->catalog_id;
        appendWriterRecordBlockers(*record, data, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            result.blockers.append(m_blockers);
            return result;
        }

        const auto before = readForkBytes(
            record->data_fork, record->catalog_id, kHfsDataForkType, 0, record->data_size);
        if (!before.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.before_sha256 = sha256Hex(*before);
        const auto chunks =
            writeForkBytes(record->data_fork, record->catalog_id, kHfsDataForkType, 0, data);
        if (!chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto after = readForkBytes(
            record->data_fork, record->catalog_id, kHfsDataForkType, 0, record->data_size);
        if (!after.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        if (*after != data) {
            result.blockers.append(QStringLiteral("HFS+ write read-back verification failed"));
            result.blockers.append(m_blockers);
            return result;
        }

        result.after_sha256 = sha256Hex(*after);
        result.bytes_written = static_cast<uint64_t>(data.size());
        result.chunks_written = *chunks;
        result.warnings = m_warnings;
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileWriteResult replaceFileWithinAllocatedBlocks(
        const QString& path, const QByteArray& data, const PartitionHfsFileWriteOptions& options) {
        return replaceCatalogForkWithinAllocatedBlocks(path, data, options, HfsForkSelector::Data);
    }

    [[nodiscard]] PartitionHfsFileWriteResult replaceResourceForkWithinAllocatedBlocks(
        const QString& path, const QByteArray& data, const PartitionHfsFileWriteOptions& options) {
        return replaceCatalogForkWithinAllocatedBlocks(
            path, data, options, HfsForkSelector::Resource);
    }

    [[nodiscard]] PartitionHfsFileWriteResult replaceFileWithAllocationGrowth(
        const QString& path, const QByteArray& data, const PartitionHfsFileWriteOptions& options) {
        return replaceCatalogForkWithAllocationGrowth(path, data, options, HfsForkSelector::Data);
    }

    [[nodiscard]] PartitionHfsFileWriteResult replaceResourceForkWithAllocationGrowth(
        const QString& path, const QByteArray& data, const PartitionHfsFileWriteOptions& options) {
        return replaceCatalogForkWithAllocationGrowth(
            path, data, options, HfsForkSelector::Resource);
    }

    [[nodiscard]] PartitionHfsFileWriteResult truncateFileWithinAllocatedBlocks(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        return truncateCatalogForkWithinAllocatedBlocks(path, options, HfsForkSelector::Data);
    }

    [[nodiscard]] PartitionHfsFileWriteResult truncateResourceForkWithinAllocatedBlocks(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        return truncateCatalogForkWithinAllocatedBlocks(path, options, HfsForkSelector::Resource);
    }

    [[nodiscard]] PartitionHfsFileWriteResult createEmptyFile(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan = prepareEmptyFileCreate(path, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->file_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto chunks =
            applyCatalogTreeMutation(plan->mutation,
                                     HfsCatalogCounterUpdate{
                                         .leaf_record_delta = plan->mutation.leaf_record_delta,
                                         .file_count_delta = kHfsEmptyFileCreateFileCountDelta,
                                         .folder_count_delta = 0,
                                         .next_catalog_id = plan->file_id + 1,
                                     },
                                     &result.blockers);
        if (!chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        if (!appendEmptyFileCreateReadBack(
                plan->target.path, plan->mutation.insert_node_number, &result)) {
            return result;
        }
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(QStringLiteral(
            "HFS+ empty file created without allocating data or resource fork blocks"));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    // In-memory create (Apple-certified path): wraps the payload in a memory source and
    // runs the shared source-based create so it stays byte-identical to a streamed write.
    [[nodiscard]] PartitionHfsFileWriteResult createFileWithData(
        const QString& path, const QByteArray& data, const PartitionHfsFileWriteOptions& options) {
        return createFileWithSource(path, HfsForkDataSource::fromBytes(data), options);
    }

    // Streamed create: the payload is pulled from @p hostPath one allocation block at a
    // time (peak RAM one block), so an arbitrarily large file is bounded only by free
    // space. Produces a byte-identical image to createFileWithData for the same payload.
    [[nodiscard]] PartitionHfsFileWriteResult createFileFromHostPathStreamed(
        const QString& path,
        const QString& host_path,
        uint64_t size,
        const PartitionHfsFileWriteOptions& options) {
        return createFileWithSource(path, HfsForkDataSource::fromFile(host_path, size), options);
    }

    [[nodiscard]] PartitionHfsFileWriteResult createFileWithSource(
        const QString& path,
        HfsForkDataSource source,
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockersForSource(source, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan =
            prepareFileCreate(path, source.size(), &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->file_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto chunks = writeCreatedFileDataAndMetadata(*plan, source, &result.blockers);
        if (!chunks.has_value()) {
            return result;
        }
        const auto after_hash =
            readBackCreatedFileData(*plan, source, options.max_write_bytes, &result.blockers);
        if (!after_hash.has_value()) {
            return result;
        }
        if (!appendForkGrowthCounterReadBack(plan->allocated_blocks, &result)) {
            return result;
        }
        result.after_sha256 = *after_hash;
        result.bytes_written = source.size();
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(plan->extents_mutation.has_value()
                                   ? QStringLiteral("HFS+ file created with %1 and %2")
                                         .arg(allocatedDataForkBlocks(plan->allocated_blocks),
                                              extentsOverflowRecords(plan->overflow_records.size()))
                                   : QStringLiteral("HFS+ file created with %1")
                                         .arg(allocatedDataForkBlocks(plan->allocated_blocks)));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    // H5: create an HFS+ symbolic link at `path` whose target is the `target` path
    // string. Implemented as a file whose data fork holds the target bytes, with the
    // S_IFLNK / 'slnk':'rhap' catalog record macOS writes.
    [[nodiscard]] PartitionHfsFileWriteResult createSymlink(
        const QString& path, const QString& target, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        const QByteArray target_bytes = target.toUtf8();
        appendWriterOptionBlockers(target_bytes, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }
        if (target_bytes.isEmpty()) {
            result.blockers.append(QStringLiteral("HFS+ symbolic link target must not be empty"));
            return result;
        }
        const auto plan =
            prepareSymlinkCreate(path, target_bytes, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->file_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        auto target_source = HfsForkDataSource::fromBytes(target_bytes);
        const auto chunks = writeCreatedFileDataAndMetadata(*plan, target_source, &result.blockers);
        if (!chunks.has_value()) {
            return result;
        }
        const auto after_hash = readBackCreatedFileData(
            *plan, target_source, options.max_write_bytes, &result.blockers);
        if (!after_hash.has_value()) {
            return result;
        }
        if (!appendForkGrowthCounterReadBack(plan->allocated_blocks, &result)) {
            return result;
        }
        result.after_sha256 = *after_hash;
        result.bytes_written = static_cast<uint64_t>(target_bytes.size());
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(
            QStringLiteral("HFS+ symbolic link created with target \"%1\"").arg(target));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    // H5: create a hard link at `link_path` to the existing file `existing_path`. The
    // first link converts the file into an inode in the private metadata directory and
    // turns its original name into an alias; further links extend the chain.
    [[nodiscard]] PartitionHfsFileWriteResult createHardlink(
        const QString& existingPath,
        const QString& linkPath,
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(linkPath);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }
        const auto plan =
            prepareHardlinkCreate(existingPath, linkPath, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->inode_cnid;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto chunks =
            applyCatalogTreeMutation(plan->mutation,
                                     HfsCatalogCounterUpdate{
                                         .leaf_record_delta = plan->mutation.leaf_record_delta,
                                         .file_count_delta = plan->file_count_delta,
                                         .folder_count_delta = plan->folder_count_delta,
                                         .next_catalog_id = plan->next_catalog_id,
                                     },
                                     &result.blockers);
        if (!chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto resolved = resolveCatalogPath(plan->link_target.path);
        if (!resolved.has_value() || !resolved->regularFile()) {
            result.blockers.append(QStringLiteral("HFS+ hard-link create read-back failed"));
            result.blockers.append(m_blockers);
            return result;
        }
        if (!appendCatalogLeafAfterHash(plan->mutation.insert_node_number, &result)) {
            return result;
        }
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(
            QStringLiteral("HFS+ hard link created (inode CNID %1, link count %2)")
                .arg(plan->inode_cnid)
                .arg(plan->link_count));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    // True when `path` names an HFS+ hard-link alias (so a generic delete routes to
    // deleteHardlink). Discards the probe's path-resolution blockers so the caller's own delete
    // re-reports a genuine not-found rather than surfacing a duplicate.
    [[nodiscard]] bool pathIsHardLinkAlias(const QString& path) {
        const qsizetype mark = m_blockers.size();
        const auto probe = resolveCatalogPath(path);
        const bool alias = probe.has_value() && probe->hardLinkAlias();
        m_blockers.erase(m_blockers.begin() + mark, m_blockers.end());
        return alias;
    }

    // H5: delete a hard-link alias. Decrements the inode link count and stitches the
    // link chain; when the last alias is removed, the inode and its data blocks go too.
    [[nodiscard]] PartitionHfsFileWriteResult deleteHardlink(
        const QString& linkPath, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(linkPath);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }
        const auto plan =
            prepareHardlinkDelete(linkPath, options, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->alias_record.catalog_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto catalog_chunks =
            applyCatalogTreeMutation(plan->mutation,
                                     HfsCatalogCounterUpdate{
                                         .leaf_record_delta = plan->mutation.leaf_record_delta,
                                         .file_count_delta = plan->file_count_delta,
                                         .folder_count_delta = 0,
                                         .next_catalog_id = m_volume.next_catalog_id,
                                     },
                                     &result.blockers);
        if (!catalog_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto extra_chunks = reclaimRemovedHardlinkInode(*plan, options, &result.blockers);
        if (!extra_chunks.has_value()) {
            return result;
        }
        if (findChild(plan->alias_record.parent_id, plan->alias_record.name).has_value()) {
            result.blockers.append(QStringLiteral("HFS+ hard-link delete read-back failed"));
            return result;
        }
        if (!appendCatalogLeafAfterHash(plan->mutation.insert_node_number, &result)) {
            return result;
        }
        result.chunks_written = *catalog_chunks + *extra_chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(
            plan->inode_removed
                ? QStringLiteral("HFS+ hard link deleted; inode CNID %1 and its %2 "
                                 "were reclaimed (link count 0) %3")
                      .arg(plan->inode_cnid)
                      .arg(countOf(plan->released_blocks,
                                   QStringLiteral("data block"),
                                   QStringLiteral("data blocks")))
                      .arg(options.secure_wipe_deleted_blocks
                               ? QStringLiteral("after zeroing the released blocks with read-back "
                                                "verification")
                               : QStringLiteral("without secure block wiping"))
                : QStringLiteral("HFS+ hard link deleted; inode CNID %1 link count is now %2")
                      .arg(plan->inode_cnid)
                      .arg(plan->link_count));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileWriteResult deleteEmptyFile(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan = prepareEmptyFileDelete(path, options, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->record.catalog_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto chunks =
            applyCatalogTreeMutation(plan->mutation,
                                     HfsCatalogCounterUpdate{
                                         .leaf_record_delta = plan->mutation.leaf_record_delta,
                                         .file_count_delta = kHfsEmptyFileDeleteFileCountDelta,
                                         .folder_count_delta = 0,
                                         .next_catalog_id = m_volume.next_catalog_id,
                                     },
                                     &result.blockers);
        if (!chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        if (!appendEmptyFileDeleteReadBack(
                plan->record, plan->mutation.insert_node_number, &result)) {
            return result;
        }
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(
            QStringLiteral("HFS+ empty file deleted without changing allocation bitmap blocks"));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileWriteResult deleteFileAndReleaseAllocatedBlocks(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        // An HFS+ hard-link alias owns no fork blocks of its own (its data lives in the iNode under
        // the private metadata directory), so deleting it by path is a link-count decrement, not an
        // allocated-file release -- route to the hard-link deleter transparently.
        if (pathIsHardLinkAlias(path)) {
            return deleteHardlink(path, options);
        }

        const auto plan =
            prepareAllocatedFileDelete(path, options, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->record.catalog_id;
        result.bytes_written = plan->released_bytes;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto wipe_chunks = wipeReleasedExtentsIfRequested(options.secure_wipe_deleted_blocks,
                                                                plan->released_extents,
                                                                &result.blockers);
        if (!wipe_chunks.has_value()) {
            return result;
        }
        const auto catalog_chunks =
            applyCatalogTreeMutation(plan->mutation,
                                     HfsCatalogCounterUpdate{plan->mutation.leaf_record_delta,
                                                             kHfsEmptyFileDeleteFileCountDelta,
                                                             0,
                                                             m_volume.next_catalog_id},
                                     &result.blockers);
        if (!catalog_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto extents_chunks = applyDeleteExtentsMutationStep(
            plan->extents_mutation,
            QStringLiteral("HFS+ extents-overflow records for the deleted file were removed"),
            &result);
        if (!extents_chunks.has_value()) {
            return result;
        }
        const auto release_chunks =
            writeAllocationRelease(plan->allocation_bytes, plan->released_blocks, &result.blockers);
        if (!release_chunks.has_value()) {
            return result;
        }
        if (!appendAllocatedFileDeleteReadBack(
                plan->record, plan->mutation.insert_node_number, plan->released_blocks, &result)) {
            return result;
        }
        result.chunks_written = *wipe_chunks + *catalog_chunks + *extents_chunks + *release_chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(options.secure_wipe_deleted_blocks
                                   ? QStringLiteral("HFS+ file deleted after zeroing released "
                                                    "allocated blocks with read-back verification")
                                   : QStringLiteral("HFS+ file deleted and allocated blocks "
                                                    "released without secure block wiping"));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileWriteResult deleteFolderTreeAndReleaseAllocatedBlocks(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan =
            prepareFolderTreeDelete(path, options, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->record.catalog_id;
        result.bytes_written = plan->released_bytes;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto wipe_chunks = wipeReleasedExtentsIfRequested(options.secure_wipe_deleted_blocks,
                                                                plan->released_extents,
                                                                &result.blockers);
        if (!wipe_chunks.has_value()) {
            return result;
        }
        const auto catalog_chunks =
            applyCatalogTreeMutation(plan->mutation,
                                     HfsCatalogCounterUpdate{
                                         .leaf_record_delta = plan->mutation.leaf_record_delta,
                                         .file_count_delta = -plan->removed_files,
                                         .folder_count_delta = -plan->removed_folders,
                                         .next_catalog_id = m_volume.next_catalog_id,
                                     },
                                     &result.blockers);
        if (!catalog_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto extents_chunks = applyDeleteExtentsMutationStep(
            plan->extents_mutation,
            QStringLiteral(
                "HFS+ extents-overflow records for deleted folder-tree files were removed"),
            &result);
        if (!extents_chunks.has_value()) {
            return result;
        }
        const auto bitmap_chunks = writeUpdatedAllocationBitmapBytes(plan->allocation_bytes);
        if (!bitmap_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto free_block_chunks = writeReleasedFreeBlockCounter(plan->released_blocks,
                                                                     &result.blockers);
        if (!free_block_chunks.has_value()) {
            return result;
        }
        if (!appendFolderTreeDeleteReadBack(
                plan->record, plan->mutation.insert_node_number, plan->released_blocks, &result)) {
            return result;
        }
        result.chunks_written = *wipe_chunks + *catalog_chunks + *extents_chunks + *bitmap_chunks +
                                *free_block_chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(
            folderTreeDeleteWarning(options.secure_wipe_deleted_blocks, plan->released_blocks));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileWriteResult renameOrMoveCatalogEntry(
        const QString& sourcePath,
        const QString& destinationPath,
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(destinationPath);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan = prepareCatalogRenameMove(
            sourcePath, destinationPath, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->source_record.catalog_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto chunks =
            applyCatalogTreeMutation(plan->mutation,
                                     HfsCatalogCounterUpdate{
                                         .leaf_record_delta = plan->mutation.leaf_record_delta,
                                         .file_count_delta = 0,
                                         .folder_count_delta = 0,
                                         .next_catalog_id = m_volume.next_catalog_id,
                                     },
                                     &result.blockers);
        if (!chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        if (!appendCatalogRenameMoveReadBack(sourcePath, *plan, &result)) {
            return result;
        }
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(
            plan->parent_changed
                ? QStringLiteral("HFS+ catalog entry moved by rewriting catalog leaf records")
                : QStringLiteral("HFS+ catalog entry renamed by rewriting catalog leaf records"));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileWriteResult createEmptyFolder(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan = prepareEmptyFolderCreate(path, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->file_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto chunks = applyCatalogTreeMutation(
            plan->mutation,
            HfsCatalogCounterUpdate{
                .leaf_record_delta = plan->mutation.leaf_record_delta,
                .file_count_delta = 0,
                .folder_count_delta = kHfsEmptyFolderCreateFolderCountDelta,
                .next_catalog_id = plan->file_id + 1,
            },
            &result.blockers);
        if (!chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        if (!appendEmptyFolderCreateReadBack(
                plan->target.path, plan->mutation.insert_node_number, &result)) {
            return result;
        }
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(QStringLiteral(
            "HFS+ empty folder created without allocating data or resource fork blocks"));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsFileWriteResult deleteEmptyFolder(
        const QString& path, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendCatalogMutationOptionBlockers(options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan = prepareEmptyFolderDelete(path, &result.blockers, &result.warnings);
        if (!plan.has_value()) {
            return result;
        }
        result.catalog_id = plan->record.catalog_id;
        result.before_sha256 = sha256Hex(plan->mutation.before_leaf_bytes);
        const auto chunks = applyCatalogTreeMutation(
            plan->mutation,
            HfsCatalogCounterUpdate{
                .leaf_record_delta = plan->mutation.leaf_record_delta,
                .file_count_delta = 0,
                .folder_count_delta = kHfsEmptyFolderDeleteFolderCountDelta,
                .next_catalog_id = m_volume.next_catalog_id,
            },
            &result.blockers);
        if (!chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        if (!appendEmptyFileDeleteReadBack(
                plan->record, plan->mutation.insert_node_number, &result)) {
            return result;
        }
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(
            QStringLiteral("HFS+ empty folder deleted without changing allocation bitmap blocks"));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsAttributeReadResult readAttributeValue(uint32_t fileId,
                                                                     const QString& name,
                                                                     uint64_t maxBytes) {
        PartitionHfsAttributeReadResult result = attributeBaseResult(fileId, name);
        appendAttributeReadRequestBlockers(fileId, name, maxBytes, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto attributes = scanAttributeRecords(kPartitionHfsDefaultCheckRecordLimit);
        if (!attributes.has_value()) {
            result.blockers = m_blockers;
            return result;
        }
        const auto record = findReadableAttribute(*attributes, fileId, name);
        if (!record.has_value()) {
            result.blockers.append(
                QStringLiteral("HFS+ attribute was not found or is not readable"));
            result.blockers.append(m_blockers);
            return result;
        }
        return readAttributeRecordValue(*record, attributes->parsed_records, maxBytes, result);
    }

    [[nodiscard]] PartitionHfsAttributeWriteResult replaceInlineAttributeValue(
        uint32_t fileId,
        const QString& name,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsAttributeWriteResult result;
        result.file_system = m_volume.file_system;
        result.file_id = fileId;
        result.attribute_name = name.trimmed();
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockers(data, options, &result.blockers);
        appendAttributeWriteRequestBlockers(fileId, name, data, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto attributes = scanAttributeRecords(kPartitionHfsDefaultCheckRecordLimit);
        if (!attributes.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto record = findAttributeByIdAndName(*attributes, fileId, name.trimmed());
        if (!record.has_value()) {
            result.blockers.append(QStringLiteral("HFS+ inline attribute was not found"));
            result.blockers.append(m_blockers);
            return result;
        }
        appendInlineAttributeRecordBlockers(*record, data, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            result.blockers.append(m_blockers);
            return result;
        }

        result.before_sha256 = sha256Hex(record->inline_data);
        const auto written_chunks = writeInlineAttributeValueBytes(*record, data, &result.blockers);
        if (!written_chunks.has_value()) {
            return result;
        }

        const auto read_back =
            readAttributeValue(result.file_id, result.attribute_name, options.max_write_bytes);
        if (!read_back.ok || read_back.data != data) {
            result.blockers.append(
                QStringLiteral("HFS+ inline attribute write read-back verification failed"));
            result.blockers.append(read_back.blockers);
            result.blockers.append(m_blockers);
            return result;
        }

        result.after_sha256 = sha256Hex(read_back.data);
        result.bytes_written = static_cast<uint64_t>(data.size());
        result.chunks_written = *written_chunks;
        result.warnings = m_warnings;
        result.warnings.append(QStringLiteral(
            "HFS+ inline attribute value changed only within existing record capacity"));
        result.ok = result.blockers.isEmpty();
        return result;
    }

    // Writes the new inline-attribute value in place: the 32-bit length field, then the value
    // bytes, then zeroing of the stale tail within the record's existing capacity. Returns the
    // total chunk count on success, or std::nullopt (with blockers appended) on failure. The order
    // of these three writes is load-bearing for fsck certification.
    [[nodiscard]] std::optional<int> writeInlineAttributeValueBytes(
        const HfsAttributeRecord& record, const QByteArray& data, QStringList* blockers) {
        const auto size_chunks = writeForkBytes(m_volume.attributes_fork,
                                                kHfsAttributesFileId,
                                                kHfsDataForkType,
                                                record.inline_size_offset,
                                                be32Bytes(static_cast<uint32_t>(data.size())));
        if (!size_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto data_chunks = writeForkBytes(m_volume.attributes_fork,
                                                kHfsAttributesFileId,
                                                kHfsDataForkType,
                                                record.inline_data_offset,
                                                data);
        if (!data_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto zero_chunks = zeroInlineAttributeTail(record,
                                                         static_cast<uint64_t>(data.size()));
        if (!zero_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        return *size_chunks + *data_chunks + *zero_chunks;
    }

    [[nodiscard]] PartitionHfsAttributeWriteResult replaceForkAttributeValueWithinAllocatedBlocks(
        uint32_t fileId,
        const QString& name,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsAttributeWriteResult result;
        result.file_system = m_volume.file_system;
        result.file_id = fileId;
        result.attribute_name = name.trimmed();
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockers(data, options, &result.blockers);
        appendAttributeWriteRequestBlockers(fileId, name, data, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto selection =
            prepareForkAttributeWriteSelection(fileId, name, data, options, &result);
        return selection.has_value() ? replaceForkAttributeValueFromSelection(
                                           *selection, data, options, std::move(result))
                                     : result;
    }

    [[nodiscard]] std::optional<HfsForkAttributeWriteSelection> prepareForkAttributeWriteSelection(
        uint32_t fileId,
        const QString& name,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options,
        PartitionHfsAttributeWriteResult* result) {
        const auto attributes = scanAttributeRecords(kPartitionHfsDefaultCheckRecordLimit);
        if (!attributes.has_value()) {
            result->blockers.append(m_blockers);
            return std::nullopt;
        }
        const auto record = findAttributeByIdAndName(*attributes, fileId, name.trimmed());
        if (!record.has_value()) {
            result->blockers.append(QStringLiteral("HFS+ fork attribute was not found"));
            result->blockers.append(m_blockers);
            return std::nullopt;
        }
        appendForkAttributeRecordBlockers(
            *record, attributes->parsed_records, data, options, &result->blockers);
        if (!result->blockers.isEmpty()) {
            result->blockers.append(m_blockers);
            return std::nullopt;
        }
        return HfsForkAttributeWriteSelection{
            .record = *record,
            .all_records = attributes->parsed_records,
        };
    }

    [[nodiscard]] PartitionHfsAttributeWriteResult replaceForkAttributeValueFromSelection(
        const HfsForkAttributeWriteSelection& selection,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options,
        PartitionHfsAttributeWriteResult result) {
        const auto before = readAttributeForkBytes(
            selection.record, selection.all_records, 0, selection.record.fork_logical_size);
        if (!before.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.before_sha256 = sha256Hex(*before);

        const auto data_chunks = writeAttributeForkBytesWithinAllocated(
            selection.record, selection.all_records, 0, data);
        if (!data_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto zero_chunks = zeroForkAttributeTail(selection.record,
                                                       selection.all_records,
                                                       static_cast<uint64_t>(data.size()));
        if (!zero_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto metadata_chunks =
            updateForkAttributeLogicalSize(selection.record, static_cast<uint64_t>(data.size()));
        if (!metadata_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }

        const auto read_back =
            readAttributeValue(result.file_id, result.attribute_name, options.max_write_bytes);
        if (!read_back.ok || read_back.storage != QStringLiteral("fork") ||
            read_back.data != data) {
            result.blockers.append(
                QStringLiteral("HFS+ fork attribute write read-back verification failed"));
            result.blockers.append(read_back.blockers);
            result.blockers.append(m_blockers);
            return result;
        }

        result.after_sha256 = sha256Hex(read_back.data);
        result.bytes_written = static_cast<uint64_t>(data.size());
        result.chunks_written = *data_chunks + *zero_chunks + *metadata_chunks;
        result.warnings = m_warnings;
        result.warnings.append(QStringLiteral(
            "HFS+ fork attribute length changed only within already allocated blocks"));
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsAttributeWriteResult replaceForkAttributeValueWithAllocationGrowth(
        uint32_t fileId,
        const QString& name,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options) {
        return replaceForkAttributeValueWithAllocationGrowthImpl(fileId, name, data, options);
    }

    [[nodiscard]] PartitionHfsConsistencyCheckResult checkConsistency(int max_records) {
        PartitionHfsConsistencyCheckResult result;
        result.file_system = m_volume.file_system;
        const auto summary = scanCatalogRecords(std::max(1, max_records));
        if (summary.has_value()) {
            result.records_scanned = summary->records;
            result.directories = summary->directories;
            result.files = summary->files;
            result.threads = summary->threads;
            result.other_records = summary->other_records;
            result.invalid_records_skipped = summary->invalid_records;
            appendConsistencyDetails(*summary, &result.details);
        }
        const auto attributes = scanAttributeRecords(std::max(1, max_records));
        if (attributes.has_value()) {
            result.attributes_present = attributes->present;
            result.attribute_records_scanned = attributes->records;
            result.inline_attribute_records = attributes->inline_records;
            result.fork_attribute_records = attributes->fork_records;
            result.extent_attribute_records = attributes->extent_records;
            result.other_attribute_records = attributes->other_records;
            result.attribute_names = attributes->names;
            result.attribute_metadata = attributes->metadata;
            result.attribute_records = attributeMetadataRecords(*attributes);
            appendAttributeDetails(*attributes, &result.details);
        }
        result.warnings = m_warnings;
        result.blockers = m_blockers;
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsConsistencyCheckResult consistencyFailureResult(
        const QString& fallback_blocker) const {
        PartitionHfsConsistencyCheckResult result;
        result.file_system = m_volume.file_system;
        result.blockers = m_blockers;
        result.warnings = m_warnings;
        if (result.blockers.isEmpty()) {
            result.blockers.append(fallback_blocker);
        }
        return result;
    }

private:
    enum class HfsForkSelector {
        Data,
        Resource,
    };

    struct HfsCatalogMutationTarget {
        QString path;
        QString parent_path;
        QString name;
    };

    struct HfsCatalogLeafMutation {
        uint32_t node_number{0};
        QByteArray node;
        QVector<HfsRawCatalogRecord> records;
    };

    struct HfsCatalogCounterUpdate {
        int leaf_record_delta{0};
        int file_count_delta{0};
        int folder_count_delta{0};
        uint32_t next_catalog_id{0};
    };

    struct HfsBTreeNodeWrite {
        uint32_t node_number{0};
        QByteArray bytes;
    };

    // One continuation map node (BTNodeDescriptor kind == kBTMapNode) chained off the header
    // node's forward link. Its single record is a bitmap segment covering node numbers past the
    // header node's own map record. Empty on the common single-map-node tree.
    struct HfsBTreeMapNodeSegment {
        uint32_t node_number{0};
        QByteArray node;
        qsizetype map_offset{0};
        qsizetype map_end{0};
        bool dirty{false};
    };

    struct HfsBTreeHeaderNodeContext {
        QByteArray node;
        qsizetype map_offset{0};
        qsizetype map_end{0};
        // Continuation map nodes (arbitrary-width B-trees, > ~32000 nodes). The header's own
        // map record covers node numbers [0, headerMapBits); each segment covers the next
        // contiguous run. Empty when the whole node map fits the header node (byte-identical
        // to the pre-multi-map behavior).
        QVector<HfsBTreeMapNodeSegment> map_nodes;
    };

    // Bit capacity of one map record (header or continuation map node).
    [[nodiscard]] static uint64_t mapSegmentBits(qsizetype mapOffset, qsizetype mapEnd) {
        return static_cast<uint64_t>(mapEnd - mapOffset) * kBitsPerByte;
    }

    // Total node-map bit capacity across the header record and every continuation map node.
    [[nodiscard]] static uint64_t headerMapCapacityBits(const HfsBTreeHeaderNodeContext& header) {
        uint64_t bits = mapSegmentBits(header.map_offset, header.map_end);
        for (const auto& segment : header.map_nodes) {
            bits += mapSegmentBits(segment.map_offset, segment.map_end);
        }
        return bits;
    }

    // Emit a node write for every continuation map node whose bitmap this mutation changed.
    // A single-map-node tree has no segments, so this appends nothing (byte-identical).
    template <class AppendWriteFn>
    static void appendDirtyMapNodeWrites(const HfsBTreeHeaderNodeContext& header,
                                         AppendWriteFn append_write) {
        for (const auto& segment : header.map_nodes) {
            if (segment.dirty) {
                append_write(segment.node_number, segment.node);
            }
        }
    }

    struct HfsExtentsTreeMutation {
        bool materialize{false};
        bool split{false};
        bool free_tree{false};
        QVector<HfsBTreeNodeWrite> node_writes;
        QVector<HfsBTreeNodeWrite> post_commit_writes;
        std::optional<HfsBTreeNodeWrite> leaf_rewrite;
        QByteArray header_node;
        HfsBTreeHeader updated_header;
        QVector<HfsOverflowExtentRecord> final_records;
    };

    // H-d: working model for the multi-leaf extents-overflow B-tree, mirroring the
    // catalog tree model. Records are fixed-size, so leaf packing/splitting is by
    // record count; the extents tree collapses to depth 0 (no leaf) when emptied,
    // unlike the catalog tree which keeps an empty root leaf.
    struct HfsExtentsWorkingLeaf {
        uint32_t node_number{0};
        QVector<HfsOverflowExtentRecord> records;
        bool is_new{false};
    };

    struct HfsExtentsTreeModel {
        HfsBTreeHeaderNodeContext header;
        QVector<HfsExtentsWorkingLeaf> leaves;
        QVector<uint32_t> old_index_nodes;
        int working_free_nodes{0};
        QVector<uint32_t> freed_nodes;
    };

    struct HfsCatalogWorkingLeaf {
        uint32_t node_number{0};
        QVector<HfsRawCatalogRecord> records;
        bool dirty{false};
        bool is_new{false};
    };

    struct HfsCatalogTreeModel {
        HfsBTreeHeaderNodeContext header;
        QVector<HfsCatalogWorkingLeaf> leaves;
        QVector<uint32_t> old_index_nodes;
        int working_free_nodes{0};
        QVector<uint32_t> freed_nodes;
    };

    struct HfsCatalogValenceUpdate {
        uint32_t folder_id{0};
        int delta{0};
    };

    struct HfsCatalogTreeEdit {
        QVector<HfsRawCatalogRecord> insertions;
        QVector<QPair<uint32_t, QString>> removals;
        QVector<QPair<uint32_t, QString>> optional_removals;
        QSet<QString> removal_tokens;
        QVector<HfsRawCatalogRecord> replacements;
        QVector<HfsCatalogValenceUpdate> valence_updates;
        uint32_t read_back_parent_id{0};
        QString read_back_name;
    };

    struct HfsCatalogTreeMutation {
        QVector<HfsBTreeNodeWrite> orphan_writes;
        QVector<HfsBTreeNodeWrite> commit_writes;
        QVector<HfsBTreeNodeWrite> post_commit_writes;
        QByteArray header_node;
        HfsBTreeHeader updated_header;
        QByteArray before_leaf_bytes;
        uint32_t before_leaf_node{0};
        uint32_t insert_node_number{0};
        int removed_records{0};
        int leaf_record_delta{0};
    };

    struct HfsEmptyFileCreatePlan {
        HfsCatalogMutationTarget target;
        HfsCatalogTreeMutation mutation;
        uint32_t file_id{0};
    };

    struct HfsAllocationBitmapByte {
        uint64_t fork_offset{0};
        quint8 original_value{0};
        quint8 updated_value{0};
    };

    struct HfsFileCreatePlan {
        HfsCatalogMutationTarget target;
        HfsCatalogTreeMutation mutation;
        HfsForkData data_fork;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t file_id{0};
        uint32_t allocated_blocks{0};
        QVector<HfsOverflowExtentRecord> overflow_records;
        std::optional<HfsExtentsTreeMutation> extents_mutation;
    };

    struct HfsFileCreateAllocationPlan {
        HfsForkData data_fork;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t allocated_blocks{0};
    };

    struct HfsEmptyFileDeletePlan {
        HfsCatalogRecord record;
        HfsCatalogTreeMutation mutation;
        int removed_records{0};
    };

    struct HfsAllocatedFileDeletePlan {
        HfsCatalogRecord record;
        HfsCatalogTreeMutation mutation;
        QVector<HfsExtent> released_extents;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t released_blocks{0};
        uint64_t released_bytes{0};
        int removed_records{0};
        std::optional<HfsExtentsTreeMutation> extents_mutation;
    };

    struct HfsForkAllocationGrowthPlan {
        HfsCatalogRecord record;
        HfsForkData new_fork;
        QVector<HfsExtent> allocated_extents;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t allocated_blocks{0};
        uint64_t allocated_bytes{0};
        QVector<HfsOverflowExtentRecord> overflow_records;
        std::optional<HfsExtentsTreeMutation> extents_mutation;
    };

    struct HfsForkAttributeAllocationGrowthPlan {
        HfsAttributeRecord record;
        QVector<HfsAttributeRecord> all_records;
        HfsForkData new_fork;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t allocated_blocks{0};
        uint64_t allocated_bytes{0};
    };

    struct HfsFreeExtentScanState {
        uint32_t blocks_needed{0};
        uint32_t found_blocks{0};
        QVector<HfsExtent> extents;
        QStringList* blockers{nullptr};
    };

    [[nodiscard]] PartitionHfsAttributeWriteResult
    replaceForkAttributeValueWithAllocationGrowthImpl(uint32_t fileId,
                                                      const QString& name,
                                                      const QByteArray& data,
                                                      const PartitionHfsFileWriteOptions& options) {
        PartitionHfsAttributeWriteResult result;
        result.file_system = m_volume.file_system;
        result.file_id = fileId;
        result.attribute_name = name.trimmed();
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockers(data, options, &result.blockers);
        appendAttributeWriteRequestBlockers(fileId, name, data, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }

        const auto plan =
            prepareForkAttributeAllocationGrowth(fileId, name, data, options, &result);
        if (!plan.has_value()) {
            return result;
        }
        const auto before = readAttributeForkBytes(
            plan->record, plan->all_records, 0, plan->record.fork_logical_size);
        if (!before.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.before_sha256 = sha256Hex(*before);

        const HfsAttributeRecord grown_record = grownAttributeRecord(plan->record, plan->new_fork);
        const auto chunksWritten = writeForkAttributeAllocationGrowth(
            grown_record, plan->all_records, data, *plan, &result.blockers);
        if (!chunksWritten.has_value()) {
            return result;
        }
        const auto read_back =
            readAttributeValue(result.file_id, result.attribute_name, options.max_write_bytes);
        if (!read_back.ok || read_back.storage != QStringLiteral("fork") ||
            read_back.data != data) {
            result.blockers.append(QStringLiteral(
                "HFS+ fork attribute allocation-growth read-back verification failed"));
            result.blockers.append(read_back.blockers);
            result.blockers.append(m_blockers);
            return result;
        }
        if (!appendForkGrowthCounterReadBack(plan->allocated_blocks, &result)) {
            return result;
        }

        result.after_sha256 = sha256Hex(read_back.data);
        result.bytes_written = static_cast<uint64_t>(data.size());
        result.chunks_written = *chunksWritten;
        result.warnings = m_warnings;
        result.warnings.append(QStringLiteral("HFS+ fork attribute grew by allocating %1 "
                                              "inside initial extent records")
                                   .arg(newBlocksCount(plan->allocated_blocks)));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] std::optional<HfsForkAttributeAllocationGrowthPlan>
    prepareForkAttributeAllocationGrowth(uint32_t fileId,
                                         const QString& name,
                                         const QByteArray& data,
                                         const PartitionHfsFileWriteOptions& options,
                                         PartitionHfsAttributeWriteResult* result) {
        const auto attributes = scanAttributeRecords(kPartitionHfsDefaultCheckRecordLimit);
        if (!attributes.has_value()) {
            result->blockers.append(m_blockers);
            return std::nullopt;
        }
        const auto record = findAttributeByIdAndName(*attributes, fileId, name.trimmed());
        if (!record.has_value()) {
            result->blockers.append(QStringLiteral("HFS+ fork attribute was not found"));
            result->blockers.append(m_blockers);
            return std::nullopt;
        }
        appendForkAttributeAllocationGrowthBlockers(
            *record, attributes->parsed_records, data, options, &result->blockers);
        if (!result->blockers.isEmpty()) {
            result->blockers.append(m_blockers);
            return std::nullopt;
        }

        const auto oldExtents = initialForkExtentsForAllocatedBlocks(
            record->fork_data, QStringLiteral("fork attribute"), &result->blockers);
        const auto requiredBlocks = requiredAllocationBlocksForBytes(data, &result->blockers);
        if (!oldExtents.has_value() || !requiredBlocks.has_value()) {
            return std::nullopt;
        }
        const uint32_t newBlocks = *requiredBlocks - record->fork_data.total_blocks;
        const auto newExtents = findFreeAllocationExtents(newBlocks,
                                                          QStringLiteral("fork attribute"),
                                                          &result->blockers);
        if (!newExtents.has_value()) {
            return std::nullopt;
        }
        auto combinedExtents = *oldExtents;
        appendExtentsCoalesced(&combinedExtents, *newExtents);
        if (combinedExtents.size() > kHfsExtentCount) {
            result->blockers.append(QStringLiteral(
                "HFS+ fork attribute growth needs more than eight initial extent records"));
            return std::nullopt;
        }
        const auto allocationBytes = prepareAllocationBitmapSet(*newExtents, &result->blockers);
        if (!allocationBytes.has_value()) {
            return std::nullopt;
        }
        return HfsForkAttributeAllocationGrowthPlan{
            .record = *record,
            .all_records = attributes->parsed_records,
            .new_fork =
                HfsForkData{
                    .logical_size = static_cast<uint64_t>(data.size()),
                    .total_blocks = *requiredBlocks,
                    .extents = combinedExtents,
                },
            .allocation_bytes = *allocationBytes,
            .allocated_blocks = newBlocks,
            .allocated_bytes = static_cast<uint64_t>(newBlocks) * m_volume.block_size,
        };
    }

    void appendForkAttributeAllocationGrowthBlockers(const HfsAttributeRecord& record,
                                                     const QVector<HfsAttributeRecord>& allRecords,
                                                     const QByteArray& data,
                                                     const PartitionHfsFileWriteOptions& options,
                                                     QStringList* blockers) {
        appendForkAttributeTypeBlockers(record, options, blockers);
        if (!blockers->isEmpty()) {
            return;
        }
        if (record.attribute_data_offset == 0) {
            blockers->append(QStringLiteral("HFS+ fork attribute record location is unavailable"));
        }
        appendAllocationForkGrowthBlockers(blockers);
        appendForkAttributeGrowthSizeBlockers(record, data, options, blockers);
        appendForkAttributeGrowthMapBlockers(record, allRecords, blockers);
    }

    void appendForkAttributeGrowthSizeBlockers(const HfsAttributeRecord& record,
                                               const QByteArray& data,
                                               const PartitionHfsFileWriteOptions& options,
                                               QStringList* blockers) const {
        if (record.fork_logical_size > options.max_write_bytes) {
            blockers->append(
                QStringLiteral("HFS+ fork attribute existing value exceeds configured write cap"));
        }
        const auto required_blocks = requiredAllocationBlocksForBytes(data, blockers);
        if (!required_blocks.has_value()) {
            return;
        }
        if (*required_blocks <= record.fork_data.total_blocks) {
            blockers->append(QStringLiteral(
                "HFS+ fork attribute replacement does not require allocation growth"));
            return;
        }
        if (*required_blocks - record.fork_data.total_blocks > m_volume.free_blocks) {
            blockers->append(QStringLiteral("HFS+ volume does not have enough free blocks"));
        }
    }

    void appendForkAttributeGrowthMapBlockers(const HfsAttributeRecord& record,
                                              const QVector<HfsAttributeRecord>& allRecords,
                                              QStringList* blockers) {
        if (record.fork_data.total_blocks > 0 && record.fork_data.extents.isEmpty()) {
            blockers->append(
                QStringLiteral("HFS+ existing fork attribute extents are not available"));
            return;
        }
        const auto old_extents = initialForkExtentsForAllocatedBlocks(
            record.fork_data, QStringLiteral("fork attribute"), blockers);
        if (!old_extents.has_value()) {
            return;
        }
        const auto allocatedBytes = forkAllocatedBytes(record.fork_data);
        if (!allocatedBytes.has_value()) {
            blockers->append(QStringLiteral("HFS+ fork attribute allocation byte count overflow"));
            return;
        }
        appendAttributeForkPhysicalMapBlockers(record, allRecords, *allocatedBytes, blockers);
    }

    [[nodiscard]] static HfsAttributeRecord grownAttributeRecord(const HfsAttributeRecord& record,
                                                                 const HfsForkData& fork) {
        HfsAttributeRecord grown = record;
        grown.fork_data = fork;
        grown.fork_logical_size = fork.logical_size;
        grown.fork_total_blocks = fork.total_blocks;
        grown.fork_extent_count = fork.extents.size();
        return grown;
    }

    [[nodiscard]] std::optional<int> writeForkAttributeAllocationGrowth(
        const HfsAttributeRecord& grown_record,
        const QVector<HfsAttributeRecord>& allRecords,
        const QByteArray& data,
        const HfsForkAttributeAllocationGrowthPlan& plan,
        QStringList* blockers) {
        const auto data_chunks =
            writeAttributeForkBytesWithinAllocated(grown_record, allRecords, 0, data);
        if (!data_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto slack_chunks = zeroForkAttributeAllocationSlack(
            grown_record, allRecords, static_cast<uint64_t>(data.size()));
        if (!slack_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto bitmap_chunks = writeUpdatedAllocationBitmapBytes(plan.allocation_bytes);
        if (!bitmap_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto metadata_chunks = updateForkAttributeForkData(plan.record, plan.new_fork);
        if (!metadata_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto free_block_chunks =
            writeVolumeHeaderCounter(kHfsFreeBlocksOffset,
                                     m_volume.free_blocks,
                                     -static_cast<int>(plan.allocated_blocks),
                                     blockers);
        if (!free_block_chunks.has_value()) {
            return std::nullopt;
        }
        return *data_chunks + *slack_chunks + *bitmap_chunks + *metadata_chunks +
               *free_block_chunks;
    }

    [[nodiscard]] std::optional<int> zeroForkAttributeAllocationSlack(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t logicalSize) {
        const auto allocatedBytes = forkAllocatedBytes(record.fork_data);
        if (!allocatedBytes.has_value()) {
            m_blockers.append(QStringLiteral("HFS+ fork attribute allocation byte count overflow"));
            return std::nullopt;
        }
        if (logicalSize >= *allocatedBytes) {
            return 0;
        }
        const uint64_t slack_bytes = *allocatedBytes - logicalSize;
        if (slack_bytes > m_volume.block_size ||
            slack_bytes > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
            m_blockers.append(
                QStringLiteral("HFS+ fork attribute allocation slack zeroing is too large"));
            return std::nullopt;
        }
        const QByteArray zeros(static_cast<qsizetype>(slack_bytes), '\0');
        return writeAttributeForkBytesWithinAllocated(record, allRecords, logicalSize, zeros);
    }

    [[nodiscard]] std::optional<int> updateForkAttributeForkData(const HfsAttributeRecord& record,
                                                                 const HfsForkData& fork) {
        uint64_t fork_base_offset = 0;
        if (!checkedAdd(
                record.attribute_data_offset, kHfsAttributeForkDataOffset, &fork_base_offset)) {
            m_blockers.append(QStringLiteral("HFS+ fork attribute data offset overflow"));
            return std::nullopt;
        }
        int chunks = 0;
        const auto logical_size_chunks =
            writeForkBytes(m_volume.attributes_fork,
                           kHfsAttributesFileId,
                           kHfsDataForkType,
                           fork_base_offset + kHfsForkLogicalSizeOffset,
                           be64Bytes(fork.logical_size));
        if (!logical_size_chunks.has_value()) {
            return std::nullopt;
        }
        chunks += *logical_size_chunks;
        const auto total_block_chunks = writeForkBytes(m_volume.attributes_fork,
                                                       kHfsAttributesFileId,
                                                       kHfsDataForkType,
                                                       fork_base_offset + kHfsForkTotalBlocksOffset,
                                                       be32Bytes(fork.total_blocks));
        if (!total_block_chunks.has_value()) {
            return std::nullopt;
        }
        chunks += *total_block_chunks;
        const auto extent_chunks = writeForkBytes(m_volume.attributes_fork,
                                                  kHfsAttributesFileId,
                                                  kHfsDataForkType,
                                                  fork_base_offset + kHfsForkExtentsOffset,
                                                  hfsForkExtentBytes(fork.extents));
        if (!extent_chunks.has_value()) {
            return std::nullopt;
        }
        return chunks + *extent_chunks;
    }

    struct HfsFolderTreeDeletePlan {
        HfsCatalogRecord record;
        HfsCatalogTreeMutation mutation;
        QVector<HfsExtent> released_extents;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t released_blocks{0};
        uint64_t released_bytes{0};
        int removed_records{0};
        int removed_files{0};
        int removed_folders{0};
        std::optional<HfsExtentsTreeMutation> extents_mutation;
    };

    struct HfsFolderTreeDeleteSelection {
        QVector<HfsCatalogRecord> records;
        QVector<HfsExtent> released_extents;
        QSet<QString> keys_to_remove;
        int removed_records{0};
        int removed_files{0};
        int removed_folders{0};
    };

    struct HfsFolderTreeSelectionContext {
        const HfsCatalogLeafMutation& leaf;
        const PartitionHfsFileWriteOptions& options;
        QSet<uint32_t>* folder_ids{nullptr};
        HfsFolderTreeDeleteSelection* selection{nullptr};
        QStringList* blockers{nullptr};
        QStringList* warnings{nullptr};
    };

    struct HfsFolderTreeReleasePlan {
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t released_blocks{0};
        uint64_t released_bytes{0};
    };

    struct HfsOverflowForkExtentAppendContext {
        const HfsForkData& fork;
        uint32_t file_id{0};
        uint8_t fork_type{0};
        uint32_t covered_blocks{0};
        QVector<HfsExtent>* extents{nullptr};
        QStringList* blockers{nullptr};
    };

    using HfsEmptyFolderCreatePlan = HfsEmptyFileCreatePlan;
    using HfsEmptyFolderDeletePlan = HfsEmptyFileDeletePlan;

    struct HfsCatalogRenameMovePlan {
        HfsCatalogRecord source_record;
        HfsCatalogMutationTarget destination;
        HfsCatalogTreeMutation mutation;
        uint32_t destination_parent_id{0};
        bool parent_changed{false};
    };

    struct HfsCatalogRenameMoveResolved {
        HfsCatalogRecord source_record;
        HfsCatalogMutationTarget destination;
        uint32_t destination_parent_id{0};
    };

    void appendCatalogMutationOptionBlockers(const PartitionHfsFileWriteOptions& options,
                                             QStringList* blockers) {
        appendWriterActivationBlockers(options, blockers);
        appendWriterDeviceBlockers(blockers);
        if (options.max_write_bytes == 0) {
            blockers->append(QStringLiteral("HFS+ catalog mutation requires a nonzero write cap"));
        }
        appendWriterVolumeBlockers(options, blockers);
    }

    [[nodiscard]] static std::optional<HfsCatalogMutationTarget> catalogMutationTarget(
        const QString& path, QStringList* blockers) {
        QStringList path_blockers;
        const QStringList parts = hfsPathParts(path, &path_blockers);
        blockers->append(path_blockers);
        if (!path_blockers.isEmpty()) {
            return std::nullopt;
        }
        if (parts.isEmpty()) {
            blockers->append(QStringLiteral("HFS+ file path is required"));
            return std::nullopt;
        }
        const QString name = parts.last().trimmed();
        if (name.isEmpty() || name.size() > kHfsMaximumNameChars || name.contains(QChar::Null) ||
            name.contains(QLatin1Char('/')) || name.contains(QLatin1Char(':'))) {
            blockers->append(QStringLiteral("Unsupported HFS+ file name"));
            return std::nullopt;
        }
        const QString parentPath =
            parts.size() == 1
                ? QStringLiteral("/")
                : QStringLiteral("/%1").arg(parts.mid(0, parts.size() - 1).join(QLatin1Char('/')));
        return HfsCatalogMutationTarget{
            .path = QStringLiteral("/%1").arg(parts.join(QLatin1Char('/'))),
            .parent_path = parentPath,
            .name = name,
        };
    }

    struct HfsCatalogCreateContext {
        HfsCatalogMutationTarget target;
        HfsCatalogTreeModel model;
        uint32_t parent_id{0};
        uint32_t new_id{0};
    };

    [[nodiscard]] std::optional<HfsCatalogCreateContext> prepareCatalogCreateContext(
        const QString& path, QStringList* blockers) {
        const auto target = catalogMutationTarget(path, blockers);
        if (!target.has_value()) {
            return std::nullopt;
        }
        const auto parentId = resolveEmptyFileCreateParent(*target, blockers);
        if (!parentId.has_value()) {
            return std::nullopt;
        }
        auto model = loadCatalogTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        const uint32_t newId = nextSafeCatalogId(flattenedCatalogModelRecords(*model), blockers);
        if (!blockers->isEmpty()) {
            return std::nullopt;
        }
        return HfsCatalogCreateContext{
            .target = *target,
            .model = std::move(*model),
            .parent_id = *parentId,
            .new_id = newId,
        };
    }

    [[nodiscard]] std::optional<HfsEmptyFileCreatePlan> prepareEmptyFileCreate(
        const QString& path, QStringList* blockers, QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* b, QStringList* w) { return prepareEmptyFileCreateOnce(path, b, w); },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<HfsEmptyFileCreatePlan> prepareEmptyFileCreateOnce(
        const QString& path, QStringList* blockers, QStringList* warnings) {
        auto context = prepareCatalogCreateContext(path, blockers);
        if (!context.has_value()) {
            return std::nullopt;
        }
        HfsCatalogTreeEdit edit;
        appendEmptyFileCatalogRecords(
            &edit.insertions, context->parent_id, context->target.name, context->new_id);
        edit.valence_updates.append({.folder_id = context->parent_id, .delta = 1});
        edit.read_back_parent_id = context->parent_id;
        edit.read_back_name = context->target.name;
        const auto mutation = finishCatalogTreeMutation(&context->model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return HfsEmptyFileCreatePlan{
            .target = context->target,
            .mutation = *mutation,
            .file_id = context->new_id,
        };
    }

    [[nodiscard]] std::optional<HfsFileCreatePlan> prepareFileCreate(const QString& path,
                                                                     uint64_t dataSize,
                                                                     QStringList* blockers,
                                                                     QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* b, QStringList* w) {
                return prepareFileCreateOnce(path, dataSize, b, w);
            },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<HfsFileCreatePlan> prepareFileCreateOnce(const QString& path,
                                                                         uint64_t dataSize,
                                                                         QStringList* blockers,
                                                                         QStringList* warnings) {
        const auto allocation = prepareFileCreateAllocation(dataSize, blockers);
        if (!allocation.has_value()) {
            return std::nullopt;
        }
        auto context = prepareCatalogCreateContext(path, blockers);
        if (!context.has_value()) {
            return std::nullopt;
        }
        HfsCatalogTreeEdit edit;
        appendDataFileCatalogRecords(&edit.insertions,
                                     context->parent_id,
                                     context->target.name,
                                     context->new_id,
                                     allocation->data_fork);
        edit.valence_updates.append({.folder_id = context->parent_id, .delta = 1});
        edit.read_back_parent_id = context->parent_id;
        edit.read_back_name = context->target.name;
        const auto mutation = finishCatalogTreeMutation(&context->model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        HfsFileCreatePlan plan;
        plan.target = context->target;
        plan.mutation = *mutation;
        plan.data_fork = allocation->data_fork;
        plan.allocation_bytes = allocation->allocation_bytes;
        plan.file_id = context->new_id;
        plan.allocated_blocks = allocation->allocated_blocks;
        if (plan.data_fork.extents.size() > kHfsExtentCount) {
            plan.overflow_records = overflowRecordsForCombinedExtents(plan.data_fork.extents,
                                                                      plan.file_id,
                                                                      kHfsDataForkType);
            const auto extentsMutation =
                prepareExtentsTreeMutation({}, plan.overflow_records, blockers);
            if (!extentsMutation.has_value()) {
                return std::nullopt;
            }
            plan.extents_mutation = *extentsMutation;
        }
        return plan;
    }

    [[nodiscard]] std::optional<HfsFileCreatePlan> prepareSymlinkCreate(const QString& path,
                                                                        const QByteArray& target,
                                                                        QStringList* blockers,
                                                                        QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* b, QStringList* w) {
                return prepareSymlinkCreateOnce(path, target, b, w);
            },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<HfsFileCreatePlan> prepareSymlinkCreateOnce(
        const QString& path,
        const QByteArray& target,
        QStringList* blockers,
        QStringList* warnings) {
        const auto allocation = prepareFileCreateAllocation(static_cast<uint64_t>(target.size()),
                                                            blockers);
        if (!allocation.has_value()) {
            return std::nullopt;
        }
        auto context = prepareCatalogCreateContext(path, blockers);
        if (!context.has_value()) {
            return std::nullopt;
        }
        HfsCatalogTreeEdit edit;
        appendSymlinkCatalogRecords(&edit.insertions,
                                    context->parent_id,
                                    context->target.name,
                                    context->new_id,
                                    allocation->data_fork);
        edit.valence_updates.append({.folder_id = context->parent_id, .delta = 1});
        edit.read_back_parent_id = context->parent_id;
        edit.read_back_name = context->target.name;
        const auto mutation = finishCatalogTreeMutation(&context->model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        HfsFileCreatePlan plan;
        plan.target = context->target;
        plan.mutation = *mutation;
        plan.data_fork = allocation->data_fork;
        plan.allocation_bytes = allocation->allocation_bytes;
        plan.file_id = context->new_id;
        plan.allocated_blocks = allocation->allocated_blocks;
        return plan;
    }

    // ---- H5: hard links -------------------------------------------------------
    struct HfsHardlinkPlan {
        HfsCatalogTreeMutation mutation;
        int file_count_delta{0};
        int folder_count_delta{0};
        uint32_t next_catalog_id{0};
        uint32_t inode_cnid{0};
        uint32_t link_count{0};
        HfsCatalogMutationTarget link_target;
    };

    // The 248-byte file payload for the catalog key (parent, name) in the model.
    [[nodiscard]] std::optional<QByteArray> catalogModelFilePayloadByKey(
        const HfsCatalogTreeModel& model,
        uint32_t parentId,
        const QString& name,
        QStringList* blockers) const {
        const int leaf = catalogModelLeafContainingKey(model, parentId, name);
        if (leaf < 0) {
            blockers->append(QStringLiteral("HFS+ hard-link catalog record was not found"));
            return std::nullopt;
        }
        const auto& records = model.leaves.at(leaf).records;
        const int index = findRawCatalogRecord(records, parentId, name);
        if (index < 0) {
            blockers->append(QStringLiteral("HFS+ hard-link catalog record was not found"));
            return std::nullopt;
        }
        return catalogRecordPayload(records.at(index), kHfsCatalogFileRecord, blockers);
    }

    // Resolve a file CNID to its catalog key (parent, name) through its thread record.
    [[nodiscard]] std::optional<QPair<uint32_t, QString>> catalogModelKeyForCnid(
        const HfsCatalogTreeModel& model, uint32_t cnid, QStringList* blockers) const {
        const int leaf = catalogModelLeafContainingKey(model, cnid, QString());
        if (leaf < 0) {
            blockers->append(QStringLiteral("HFS+ hard-link thread record was not found"));
            return std::nullopt;
        }
        const auto& records = model.leaves.at(leaf).records;
        const int index = findRawCatalogRecord(records, cnid, QString());
        if (index < 0) {
            blockers->append(QStringLiteral("HFS+ hard-link thread record was not found"));
            return std::nullopt;
        }
        const QByteArray& bytes = records.at(index).bytes;
        const qsizetype payload = kUint16Size + be16(bytes, 0);
        if (!hasBytes(bytes, payload + kHfsCatalogThreadNameOffset, 0)) {
            blockers->append(QStringLiteral("HFS+ hard-link thread record is truncated"));
            return std::nullopt;
        }
        const uint32_t parentId = be32(bytes, payload + kHfsCatalogThreadParentIdOffset);
        const uint16_t name_length = be16(bytes, payload + kHfsCatalogThreadNameLengthOffset);
        QString name;
        name.reserve(name_length);
        for (uint16_t i = 0; i < name_length; ++i) {
            name.append(
                QChar(be16(bytes, payload + kHfsCatalogThreadNameOffset + (i * kUint16Size))));
        }
        return QPair<uint32_t, QString>{parentId, name};
    }

    struct HfsHardlinkAliasParams {
        uint32_t parent_id{0};
        QString name;
        uint32_t alias_id{0};
        uint32_t inode_id{0};
        uint16_t inode_mode{0};
        uint32_t prev_link_id{0};
        uint32_t next_link_id{0};
    };

    struct HfsHardlinkBuildContext {
        HfsCatalogTreeModel* model{nullptr};
        uint32_t link_parent{0};
        QString link_name;
        uint32_t base_id{0};
    };

    struct HfsChainFieldUpdate {
        uint32_t cnid{0};
        qsizetype field_offset{0};
        uint32_t value{0};
    };

    struct HfsHardlinkCreateInputs {
        HfsCatalogRecord existing;
        HfsCatalogMutationTarget link_target;
        uint32_t link_parent{0};
    };

    static void appendHardLinkAliasRecords(QVector<HfsRawCatalogRecord>* records,
                                           const HfsHardlinkAliasParams& p) {
        records->append(HfsRawCatalogRecord{
            .parent_id = p.parent_id,
            .name = p.name,
            .record_type = kHfsCatalogFileRecord,
            .catalog_id = p.alias_id,
            .bytes = hfsCatalogRecordBytes(
                p.parent_id,
                p.name,
                hfsCatalogHardLinkAliasRecord(
                    p.alias_id, p.inode_id, p.inode_mode, p.prev_link_id, p.next_link_id)),
        });
        records->append(HfsRawCatalogRecord{
            .parent_id = p.alias_id,
            .name = QString(),
            .record_type = kHfsCatalogFileThreadRecord,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(
                p.alias_id, QString(), hfsCatalogFileThreadRecord(p.parent_id, p.name)),
        });
    }

    // Set a be32 chain field (hl_prevLinkID @32 / hl_nextLinkID @36) of the file
    // record with CNID update.cnid to update.value, queued as a replacement.
    [[nodiscard]] bool appendHardlinkChainFieldUpdate(const HfsCatalogTreeModel& model,
                                                      const HfsChainFieldUpdate& update,
                                                      HfsCatalogTreeEdit* edit,
                                                      QStringList* blockers) const {
        const auto key = catalogModelKeyForCnid(model, update.cnid, blockers);
        if (!key.has_value()) {
            return false;
        }
        auto payload = catalogModelFilePayloadByKey(model, key->first, key->second, blockers);
        if (!payload.has_value()) {
            return false;
        }
        writeBe32(&*payload, update.field_offset, update.value);
        edit->replacements.append(HfsRawCatalogRecord{
            .parent_id = key->first,
            .name = key->second,
            .record_type = kHfsCatalogFileRecord,
            .catalog_id = update.cnid,
            .bytes = hfsCatalogRecordBytes(key->first, key->second, *payload),
        });
        return true;
    }

    static void appendPrivateDirRecords(QVector<HfsRawCatalogRecord>* records,
                                        uint32_t privDirCnid,
                                        uint32_t valence) {
        const QString privName = hfsPrivateDataDirName();
        records->append(HfsRawCatalogRecord{
            .parent_id = kHfsRootFolderId,
            .name = privName,
            .record_type = kHfsCatalogFolderRecord,
            .catalog_id = privDirCnid,
            .bytes = hfsCatalogRecordBytes(
                kHfsRootFolderId, privName, hfsCatalogPrivateDirRecord(privDirCnid, valence)),
        });
        records->append(HfsRawCatalogRecord{
            .parent_id = privDirCnid,
            .name = QString(),
            .record_type = kHfsCatalogFolderThreadRecord,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(
                privDirCnid, QString(), hfsCatalogFolderThreadRecord(kHfsRootFolderId, privName)),
        });
    }

    // First hard link to a regular file: keep its CNID but move it into the private
    // metadata directory as iNode<CNID> (the data blocks stay put), turn the original
    // name into an alias, and add the new link. Inode link count becomes 2.
    [[nodiscard]] std::optional<HfsHardlinkPlan> prepareHardlinkFirstLink(
        const HfsHardlinkBuildContext& ctx,
        const HfsCatalogRecord& existing,
        const QByteArray& existingPayload,
        QStringList* blockers,
        QStringList* warnings) {
        const uint16_t mode = be16(existingPayload, kHfsCatalogBsdFileModeOffset);
        const auto existingPriv = findChild(kHfsRootFolderId, hfsPrivateDataDirName());
        const bool createPriv = !existingPriv.has_value();
        uint32_t nextId = ctx.base_id;
        const uint32_t privDirCnid = createPriv ? nextId++ : existingPriv->catalog_id;
        const uint32_t inodeCnid = existing.catalog_id;
        const uint32_t aliasA = nextId++;  // original name becomes this alias
        const uint32_t aliasB = nextId++;  // the new link
        const QString inodeName = QStringLiteral("iNode%1").arg(inodeCnid);
        QByteArray inodePayload = existingPayload;
        hfsStampHardLinkInodeFields(&inodePayload, aliasB, 2);  // firstLink = aliasB

        HfsCatalogTreeEdit edit;
        edit.removals.append({existing.parent_id, existing.name});
        edit.insertions.append(HfsRawCatalogRecord{
            .parent_id = privDirCnid,
            .name = inodeName,
            .record_type = kHfsCatalogFileRecord,
            .catalog_id = inodeCnid,
            .bytes = hfsCatalogRecordBytes(privDirCnid, inodeName, inodePayload)});
        edit.replacements.append(HfsRawCatalogRecord{
            .parent_id = inodeCnid,
            .name = QString(),
            .record_type = kHfsCatalogFileThreadRecord,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(
                inodeCnid, QString(), hfsCatalogFileThreadRecord(privDirCnid, inodeName))});
        // chain: aliasB(prev 0, next aliasA) -> aliasA(prev aliasB, next 0)
        appendHardLinkAliasRecords(
            &edit.insertions,
            {existing.parent_id, existing.name, aliasA, inodeCnid, mode, aliasB, 0});
        appendHardLinkAliasRecords(
            &edit.insertions, {ctx.link_parent, ctx.link_name, aliasB, inodeCnid, mode, 0, aliasA});
        if (createPriv) {
            appendPrivateDirRecords(&edit.insertions, privDirCnid, 1);
            edit.valence_updates.append({kHfsRootFolderId, 1});
        } else {
            edit.valence_updates.append({privDirCnid, 1});
        }
        edit.valence_updates.append({ctx.link_parent, 1});
        edit.read_back_parent_id = ctx.link_parent;
        edit.read_back_name = ctx.link_name;
        const auto mutation = finishCatalogTreeMutation(ctx.model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return HfsHardlinkPlan{
            *mutation, 2, createPriv ? 1 : 0, nextId, inodeCnid, 2, HfsCatalogMutationTarget{}};
    }

    // Additional hard link to an existing inode: prepend a new alias to the chain and
    // bump the inode's link count.
    [[nodiscard]] std::optional<HfsHardlinkPlan> prepareHardlinkAddLink(
        const HfsHardlinkBuildContext& ctx,
        const QByteArray& aliasPayload,
        QStringList* blockers,
        QStringList* warnings) {
        const uint32_t inodeCnid = be32(aliasPayload, kHfsCatalogBsdSpecialOffset);
        const auto priv = findChild(kHfsRootFolderId, hfsPrivateDataDirName());
        if (!priv.has_value()) {
            blockers->append(QStringLiteral("HFS+ hard-link metadata directory is missing"));
            return std::nullopt;
        }
        const uint32_t privDirCnid = priv->catalog_id;
        const QString inodeName = QStringLiteral("iNode%1").arg(inodeCnid);
        auto inodePayload =
            catalogModelFilePayloadByKey(*ctx.model, privDirCnid, inodeName, blockers);
        if (!inodePayload.has_value()) {
            return std::nullopt;
        }
        const uint16_t inodeMode = be16(*inodePayload, kHfsCatalogBsdFileModeOffset);
        const uint32_t oldFirst = be32(*inodePayload, kHfsCatalogFirstLinkIdOffset);
        const uint32_t oldCount = be32(*inodePayload, kHfsCatalogBsdSpecialOffset);
        const uint32_t newAlias = ctx.base_id;
        hfsStampHardLinkInodeFields(&*inodePayload, newAlias, oldCount + 1);

        HfsCatalogTreeEdit edit;
        edit.replacements.append(HfsRawCatalogRecord{
            .parent_id = privDirCnid,
            .name = inodeName,
            .record_type = kHfsCatalogFileRecord,
            .catalog_id = inodeCnid,
            .bytes = hfsCatalogRecordBytes(privDirCnid, inodeName, *inodePayload),
        });
        if (oldFirst != 0 &&
            !appendHardlinkChainFieldUpdate(
                *ctx.model,
                {.cnid = oldFirst, .field_offset = kHfsCatalogBsdOwnerIdOffset, .value = newAlias},
                &edit,
                blockers)) {
            return std::nullopt;
        }
        appendHardLinkAliasRecords(&edit.insertions,
                                   {
                                       .parent_id = ctx.link_parent,
                                       .name = ctx.link_name,
                                       .alias_id = newAlias,
                                       .inode_id = inodeCnid,
                                       .inode_mode = inodeMode,
                                       .prev_link_id = 0,
                                       .next_link_id = oldFirst,
                                   });
        edit.valence_updates.append({.folder_id = ctx.link_parent, .delta = 1});
        edit.read_back_parent_id = ctx.link_parent;
        edit.read_back_name = ctx.link_name;
        const auto mutation = finishCatalogTreeMutation(ctx.model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return HfsHardlinkPlan{
            .mutation = *mutation,
            .file_count_delta = 1,
            .folder_count_delta = 0,
            .next_catalog_id = ctx.base_id + 1,
            .inode_cnid = inodeCnid,
            .link_count = oldCount + 1,
            .link_target = {.path = {}, .parent_path = {}, .name = {}},
        };
    }

    [[nodiscard]] std::optional<HfsHardlinkCreateInputs> resolveHardlinkCreateInputs(
        const QString& existingPath, const QString& linkPath, QStringList* blockers) {
        const auto existing = resolveCatalogPath(existingPath);
        if (!existing.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (!existing->regularFile()) {
            blockers->append(QStringLiteral("HFS+ hard-link source must be a file"));
            return std::nullopt;
        }
        const auto linkTarget = catalogMutationTarget(linkPath, blockers);
        if (!linkTarget.has_value()) {
            return std::nullopt;
        }
        const auto linkParent = resolveFolderPath(linkTarget->parent_path);
        if (!linkParent.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (findChild(*linkParent, linkTarget->name).has_value()) {
            blockers->append(QStringLiteral("HFS+ hard-link destination already exists"));
            return std::nullopt;
        }
        return HfsHardlinkCreateInputs{
            .existing = *existing,
            .link_target = *linkTarget,
            .link_parent = *linkParent,
        };
    }

    [[nodiscard]] std::optional<HfsHardlinkPlan> prepareHardlinkCreate(const QString& existingPath,
                                                                       const QString& linkPath,
                                                                       QStringList* blockers,
                                                                       QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* b, QStringList* w) {
                return prepareHardlinkCreateOnce(existingPath, linkPath, b, w);
            },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<HfsHardlinkPlan> prepareHardlinkCreateOnce(
        const QString& existingPath,
        const QString& linkPath,
        QStringList* blockers,
        QStringList* warnings) {
        const auto inputs = resolveHardlinkCreateInputs(existingPath, linkPath, blockers);
        if (!inputs.has_value()) {
            return std::nullopt;
        }
        auto model = loadCatalogTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        const uint32_t baseId = nextSafeCatalogId(flattenedCatalogModelRecords(*model), blockers);
        if (!blockers->isEmpty()) {
            return std::nullopt;
        }
        const auto payload = catalogModelFilePayloadByKey(
            *model, inputs->existing.parent_id, inputs->existing.name, blockers);
        if (!payload.has_value()) {
            return std::nullopt;
        }
        const bool is_alias =
            (be16(*payload, kHfsCatalogRecordFlagsOffset) & kHfsCatalogHasLinkChainMask) != 0 &&
            be32(*payload, kHfsCatalogFileTypeOffset) == kHfsHardLinkFileType;
        const HfsHardlinkBuildContext ctx{
            .model = &*model,
            .link_parent = inputs->link_parent,
            .link_name = inputs->link_target.name,
            .base_id = baseId,
        };
        auto plan =
            is_alias
                ? prepareHardlinkAddLink(ctx, *payload, blockers, warnings)
                : prepareHardlinkFirstLink(ctx, inputs->existing, *payload, blockers, warnings);
        if (plan.has_value()) {
            plan->link_target = inputs->link_target;
        }
        return plan;
    }

    // ---- H5: hard-link delete -------------------------------------------------
    struct HfsHardlinkDeletePlan {
        HfsCatalogTreeMutation mutation;
        int file_count_delta{0};
        bool inode_removed{false};
        QVector<HfsExtent> released_extents;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t released_blocks{0};
        uint32_t inode_cnid{0};
        uint32_t link_count{0};
        HfsCatalogRecord alias_record;
    };

    struct HfsHardlinkDeleteSource {
        HfsCatalogRecord alias;
        QByteArray alias_payload;
    };

    // Inode rewrite/removal step inputs for a hard-link delete.
    struct HfsInodeDeleteStep {
        uint32_t priv_dir_cnid{0};
        QString inode_name;
        QByteArray inode_payload;
        uint32_t link_count{0};
        uint32_t first_link{0};
    };

    [[nodiscard]] std::optional<HfsHardlinkDeletePlan> prepareHardlinkDelete(
        const QString& linkPath,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers,
        QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* b, QStringList* w) {
                return prepareHardlinkDeleteOnce(linkPath, options, b, w);
            },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<HfsHardlinkDeletePlan> prepareHardlinkDeleteOnce(
        const QString& linkPath,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers,
        QStringList* warnings) {
        const auto alias = resolveCatalogPath(linkPath);
        if (!alias.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (!alias->regularFile()) {
            blockers->append(QStringLiteral("HFS+ hard-link delete target must be a file"));
            return std::nullopt;
        }
        auto model = loadCatalogTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        const auto aliasPayload =
            catalogModelFilePayloadByKey(*model, alias->parent_id, alias->name, blockers);
        if (!aliasPayload.has_value()) {
            return std::nullopt;
        }
        const uint16_t flags = be16(*aliasPayload, kHfsCatalogRecordFlagsOffset);
        const uint32_t fd_type = be32(*aliasPayload, kHfsCatalogFileTypeOffset);
        if ((flags & kHfsCatalogHasLinkChainMask) == 0 || fd_type != kHfsHardLinkFileType) {
            blockers->append(QStringLiteral("HFS+ hard-link delete target is not a hard link"));
            return std::nullopt;
        }
        return buildHardlinkDeletePlan(&*model,
                                       {.alias = *alias, .alias_payload = *aliasPayload},
                                       options,
                                       blockers,
                                       warnings);
    }

    [[nodiscard]] std::optional<HfsHardlinkDeletePlan> buildHardlinkDeletePlan(
        HfsCatalogTreeModel* model,
        const HfsHardlinkDeleteSource& source,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers,
        QStringList* warnings) {
        const uint32_t inodeCnid = be32(source.alias_payload, kHfsCatalogBsdSpecialOffset);
        const uint32_t prev = be32(source.alias_payload, kHfsCatalogBsdOwnerIdOffset);
        const uint32_t next = be32(source.alias_payload, kHfsCatalogBsdGroupIdOffset);
        const auto priv = findChild(kHfsRootFolderId, hfsPrivateDataDirName());
        if (!priv.has_value()) {
            blockers->append(QStringLiteral("HFS+ hard-link metadata directory is missing"));
            return std::nullopt;
        }
        const uint32_t privDirCnid = priv->catalog_id;
        const QString inodeName = QStringLiteral("iNode%1").arg(inodeCnid);
        auto inodePayload = catalogModelFilePayloadByKey(*model, privDirCnid, inodeName, blockers);
        if (!inodePayload.has_value()) {
            return std::nullopt;
        }
        const uint32_t newCount = be32(*inodePayload, kHfsCatalogBsdSpecialOffset) - 1;
        const uint32_t firstLink = be32(*inodePayload, kHfsCatalogFirstLinkIdOffset);

        HfsHardlinkDeletePlan plan;
        plan.inode_cnid = inodeCnid;
        plan.link_count = newCount;
        plan.alias_record = source.alias;
        plan.file_count_delta = -1;

        HfsCatalogTreeEdit edit;
        edit.removals.append({source.alias.parent_id, source.alias.name});
        edit.optional_removals.append({source.alias.catalog_id, QString()});
        edit.valence_updates.append({.folder_id = source.alias.parent_id, .delta = -1});
        if (next != 0 &&
            !appendHardlinkChainFieldUpdate(
                *model,
                {.cnid = next, .field_offset = kHfsCatalogBsdOwnerIdOffset, .value = prev},
                &edit,
                blockers)) {
            return std::nullopt;
        }
        if (prev != 0 &&
            !appendHardlinkChainFieldUpdate(
                *model,
                {.cnid = prev, .field_offset = kHfsCatalogBsdGroupIdOffset, .value = next},
                &edit,
                blockers)) {
            return std::nullopt;
        }
        if (!appendHardlinkInodeDeleteStep(
                {privDirCnid, inodeName, *inodePayload, newCount, prev == 0 ? next : firstLink},
                options,
                &edit,
                &plan,
                blockers)) {
            return std::nullopt;
        }
        edit.read_back_parent_id = source.alias.parent_id;
        edit.read_back_name = source.alias.name;
        const auto mutation = finishCatalogTreeMutation(model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        plan.mutation = *mutation;
        return plan;
    }

    // When the deleted alias was not the last link, rewrite the inode's link count and
    // chain head; otherwise remove the inode and release its data blocks.
    [[nodiscard]] bool appendHardlinkInodeDeleteStep(const HfsInodeDeleteStep& step,
                                                     const PartitionHfsFileWriteOptions& options,
                                                     HfsCatalogTreeEdit* edit,
                                                     HfsHardlinkDeletePlan* plan,
                                                     QStringList* blockers) {
        if (step.link_count >= 1) {
            QByteArray ip = step.inode_payload;
            hfsStampHardLinkInodeFields(&ip, step.first_link, step.link_count);
            edit->replacements.append(HfsRawCatalogRecord{
                .parent_id = step.priv_dir_cnid,
                .name = step.inode_name,
                .record_type = kHfsCatalogFileRecord,
                .catalog_id = plan->inode_cnid,
                .bytes = hfsCatalogRecordBytes(step.priv_dir_cnid, step.inode_name, ip),
            });
            return true;
        }
        edit->removals.append({step.priv_dir_cnid, step.inode_name});
        edit->optional_removals.append({plan->inode_cnid, QString()});
        edit->valence_updates.append({.folder_id = step.priv_dir_cnid, .delta = -1});
        plan->inode_removed = true;
        plan->file_count_delta = -2;
        HfsCatalogRecord inode_record;
        inode_record.catalog_id = plan->inode_cnid;
        inode_record.record_type = kHfsCatalogFileRecord;
        inode_record.data_fork = parseFork(step.inode_payload, kHfsCatalogFileDataForkOffset);
        inode_record.resource_fork = parseFork(step.inode_payload,
                                               kHfsCatalogFileResourceForkOffset);
        const auto release = prepareFileReleaseAllocation(inode_record, options, blockers);
        if (!release.has_value()) {
            return false;
        }
        plan->released_extents = release->extents;
        plan->allocation_bytes = release->allocation_bytes;
        plan->released_blocks = release->released_blocks;
        return true;
    }

    [[nodiscard]] std::optional<int> writeHardlinkInodeReclaim(const HfsHardlinkDeletePlan& plan,
                                                               QStringList* blockers) {
        const auto bitmap_chunks = writeUpdatedAllocationBitmapBytes(plan.allocation_bytes);
        if (!bitmap_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto free_block_chunks =
            writeVolumeHeaderCounter(kHfsFreeBlocksOffset,
                                     m_volume.free_blocks,
                                     static_cast<int>(plan.released_blocks),
                                     blockers);
        if (!free_block_chunks.has_value()) {
            return std::nullopt;
        }
        return *bitmap_chunks + *free_block_chunks;
    }

    // Reclaim the inode once the last alias is gone: honor a requested secure wipe of its released
    // data blocks (with read-back), then free the inode record and its allocation via
    // writeHardlinkInodeReclaim. Returns the extra chunk count on success, or std::nullopt (with
    // blockers appended) on failure. When the inode survives -- another alias still points at it --
    // there is nothing to reclaim; returns 0.
    [[nodiscard]] std::optional<int> reclaimRemovedHardlinkInode(
        const HfsHardlinkDeletePlan& plan,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers) {
        if (!plan.inode_removed) {
            return 0;
        }
        // Honor an explicitly-requested secure delete on the LAST hard link too: reclaiming the
        // inode frees its data blocks, and without this those blocks keep their plaintext on
        // the medium. Zero them (with read-back) before the bitmap marks them free, exactly as
        // the single-file delete path does.
        const auto wipe_chunks = wipeReleasedExtentsIfRequested(options.secure_wipe_deleted_blocks,
                                                                plan.released_extents,
                                                                blockers);
        if (!wipe_chunks.has_value()) {
            return std::nullopt;
        }
        const auto reclaimed = writeHardlinkInodeReclaim(plan, blockers);
        if (!reclaimed.has_value()) {
            return std::nullopt;
        }
        return *wipe_chunks + *reclaimed;
    }

    [[nodiscard]] std::optional<HfsFileCreateAllocationPlan> prepareFileCreateAllocation(
        uint64_t dataSize, QStringList* blockers) {
        appendAllocationForkGrowthBlockers(blockers);
        const auto required_blocks = requiredAllocationBlocksForBytes(dataSize, blockers);
        if (!required_blocks.has_value()) {
            return std::nullopt;
        }
        if (*required_blocks > m_volume.free_blocks) {
            blockers->append(QStringLiteral("HFS+ volume does not have enough free blocks"));
            return std::nullopt;
        }
        const auto extents =
            findFreeAllocationExtents(*required_blocks, QStringLiteral("created file"), blockers);
        if (!extents.has_value()) {
            return std::nullopt;
        }
        const auto allocationBytes = prepareAllocationBitmapSet(*extents, blockers);
        if (!allocationBytes.has_value()) {
            return std::nullopt;
        }
        HfsFileCreateAllocationPlan plan;
        plan.data_fork.logical_size = dataSize;
        plan.data_fork.total_blocks = *required_blocks;
        plan.data_fork.extents = *extents;
        plan.allocation_bytes = *allocationBytes;
        plan.allocated_blocks = *required_blocks;
        return plan;
    }

    [[nodiscard]] std::optional<int> writeCreatedFileDataAndMetadata(const HfsFileCreatePlan& plan,
                                                                     HfsForkDataSource& source,
                                                                     QStringList* blockers) {
        const auto data_chunks =
            writeForkBytesFromSource(plan.data_fork, plan.file_id, kHfsDataForkType, 0, source);
        if (!data_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto slack_chunks =
            zeroForkAllocationSlack(plan.data_fork, plan.file_id, kHfsDataForkType, source.size());
        if (!slack_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto bitmap_chunks = writeUpdatedAllocationBitmapBytes(plan.allocation_bytes);
        if (!bitmap_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        int extents_chunks = 0;
        if (plan.extents_mutation.has_value()) {
            const auto tree_chunks = applyExtentsTreeMutation(*plan.extents_mutation, blockers);
            if (!tree_chunks.has_value()) {
                return std::nullopt;
            }
            extents_chunks = *tree_chunks;
        }
        const auto catalog_chunks =
            applyCatalogTreeMutation(plan.mutation,
                                     HfsCatalogCounterUpdate{
                                         .leaf_record_delta = plan.mutation.leaf_record_delta,
                                         .file_count_delta = kHfsEmptyFileCreateFileCountDelta,
                                         .folder_count_delta = 0,
                                         .next_catalog_id = plan.file_id + 1,
                                     },
                                     blockers);
        if (!catalog_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto free_block_chunks =
            writeVolumeHeaderCounter(kHfsFreeBlocksOffset,
                                     m_volume.free_blocks,
                                     -static_cast<int>(plan.allocated_blocks),
                                     blockers);
        if (!free_block_chunks.has_value()) {
            return std::nullopt;
        }
        return *data_chunks + *slack_chunks + *bitmap_chunks + extents_chunks + *catalog_chunks +
               *free_block_chunks;
    }

    // Self-check the freshly created fork and return its after-image SHA-256 hex. A memory
    // source keeps the certified whole-file readFile()==bytes compare (byte-identical). A
    // file source streams the fork back block-by-block against the host file (peak RAM one
    // block), never buffering the whole payload. The on-disk image is untouched either way.
    [[nodiscard]] std::optional<QString> readBackCreatedFileData(const HfsFileCreatePlan& plan,
                                                                 const HfsForkDataSource& source,
                                                                 uint64_t maxBytes,
                                                                 QStringList* blockers) {
        if (source.isFile()) {
            return streamedReadBackHash(plan, source, blockers);
        }
        const auto read_back = readFile(plan.target.path, maxBytes);
        if (read_back.ok && read_back.data == source.bytes()) {
            return sha256Hex(read_back.data);
        }
        blockers->append(QStringLiteral("HFS+ file create read-back failed"));
        blockers->append(read_back.blockers);
        blockers->append(m_blockers);
        return std::nullopt;
    }

    [[nodiscard]] std::optional<QString> streamedReadBackHash(const HfsFileCreatePlan& plan,
                                                              const HfsForkDataSource& source,
                                                              QStringList* blockers) {
        QFile host(source.path());
        if (!host.open(QIODevice::ReadOnly)) {
            blockers->append(QStringLiteral("HFS+ file create read-back failed"));
            blockers->append(m_blockers);
            return std::nullopt;
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        uint64_t cursor = 0;
        uint64_t remaining = source.size();
        while (remaining > 0) {
            const auto chunk =
                readForkChunk(plan.data_fork, plan.file_id, kHfsDataForkType, cursor, remaining);
            if (!chunk.has_value()) {
                blockers->append(QStringLiteral("HFS+ file create read-back failed"));
                blockers->append(m_blockers);
                return std::nullopt;
            }
            const QByteArray expected = host.read(static_cast<qsizetype>(chunk->size));
            if (static_cast<uint64_t>(expected.size()) != chunk->size || expected != chunk->bytes) {
                blockers->append(QStringLiteral("HFS+ file create read-back failed"));
                return std::nullopt;
            }
            hash.addData(chunk->bytes);
            cursor += chunk->size;
            remaining -= chunk->size;
        }
        return QString::fromLatin1(hash.result().toHex());
    }

    [[nodiscard]] std::optional<uint32_t> resolveEmptyFileCreateParent(
        const HfsCatalogMutationTarget& target, QStringList* blockers) {
        const auto parentId = resolveFolderPath(target.parent_path);
        if (!parentId.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (findChild(*parentId, target.name).has_value()) {
            blockers->append(QStringLiteral("HFS+ catalog entry already exists"));
            blockers->append(m_blockers);
            return std::nullopt;
        }
        return parentId;
    }

    static void appendDataFileCatalogRecords(QVector<HfsRawCatalogRecord>* records,
                                             uint32_t parentId,
                                             const QString& name,
                                             uint32_t fileId,
                                             const HfsForkData& dataFork) {
        records->append(HfsRawCatalogRecord{
            .parent_id = parentId,
            .name = name,
            .record_type = kHfsCatalogFileRecord,
            .catalog_id = fileId,
            .bytes = hfsCatalogRecordBytes(
                parentId, name, hfsCatalogFileRecordWithDataFork(fileId, dataFork)),
        });
        records->append(HfsRawCatalogRecord{
            .parent_id = fileId,
            .name = QString(),
            .record_type = kHfsCatalogFileThreadRecord,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(
                fileId, QString(), hfsCatalogFileThreadRecord(parentId, name)),
        });
    }

    // H5: symlink records -- a file record carrying the S_IFLNK/'slnk' bytes plus its
    // thread record. The target path lives in the data fork (written separately).
    static void appendSymlinkCatalogRecords(QVector<HfsRawCatalogRecord>* records,
                                            uint32_t parentId,
                                            const QString& name,
                                            uint32_t fileId,
                                            const HfsForkData& dataFork) {
        records->append(HfsRawCatalogRecord{
            .parent_id = parentId,
            .name = name,
            .record_type = kHfsCatalogFileRecord,
            .catalog_id = fileId,
            .bytes =
                hfsCatalogRecordBytes(parentId, name, hfsCatalogSymlinkRecord(fileId, dataFork)),
        });
        records->append(HfsRawCatalogRecord{
            .parent_id = fileId,
            .name = QString(),
            .record_type = kHfsCatalogFileThreadRecord,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(
                fileId, QString(), hfsCatalogFileThreadRecord(parentId, name)),
        });
    }

    static void appendEmptyFileCatalogRecords(QVector<HfsRawCatalogRecord>* records,
                                              uint32_t parentId,
                                              const QString& name,
                                              uint32_t fileId) {
        records->append(HfsRawCatalogRecord{
            .parent_id = parentId,
            .name = name,
            .record_type = kHfsCatalogFileRecord,
            .catalog_id = fileId,
            .bytes = hfsCatalogRecordBytes(parentId, name, hfsCatalogEmptyFileRecord(fileId)),
        });
        records->append(HfsRawCatalogRecord{
            .parent_id = fileId,
            .name = QString(),
            .record_type = kHfsCatalogFileThreadRecord,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(
                fileId, QString(), hfsCatalogFileThreadRecord(parentId, name)),
        });
    }

    bool appendEmptyFileCreateReadBack(const QString& path,
                                       uint32_t leaf_node,
                                       PartitionHfsFileWriteResult* result) {
        const auto read_back = readFile(path, 1);
        if (!read_back.ok || !read_back.data.isEmpty()) {
            result->blockers.append(QStringLiteral("HFS+ empty-file create read-back failed"));
            result->blockers.append(read_back.blockers);
            result->blockers.append(m_blockers);
            return false;
        }
        return appendCatalogLeafAfterHash(leaf_node, result);
    }

    [[nodiscard]] std::optional<HfsEmptyFolderCreatePlan> prepareEmptyFolderCreate(
        const QString& path, QStringList* blockers, QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* b, QStringList* w) {
                return prepareEmptyFolderCreateOnce(path, b, w);
            },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<HfsEmptyFolderCreatePlan> prepareEmptyFolderCreateOnce(
        const QString& path, QStringList* blockers, QStringList* warnings) {
        auto context = prepareCatalogCreateContext(path, blockers);
        if (!context.has_value()) {
            return std::nullopt;
        }
        HfsCatalogTreeEdit edit;
        appendEmptyFolderCatalogRecords(
            &edit.insertions, context->parent_id, context->target.name, context->new_id);
        edit.valence_updates.append({.folder_id = context->parent_id, .delta = 1});
        edit.read_back_parent_id = context->parent_id;
        edit.read_back_name = context->target.name;
        const auto mutation = finishCatalogTreeMutation(&context->model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return HfsEmptyFolderCreatePlan{
            .target = context->target,
            .mutation = *mutation,
            .file_id = context->new_id,
        };
    }

    static void appendEmptyFolderCatalogRecords(QVector<HfsRawCatalogRecord>* records,
                                                uint32_t parentId,
                                                const QString& name,
                                                uint32_t folderId) {
        records->append(HfsRawCatalogRecord{
            .parent_id = parentId,
            .name = name,
            .record_type = kHfsCatalogFolderRecord,
            .catalog_id = folderId,
            .bytes = hfsCatalogRecordBytes(parentId, name, hfsCatalogEmptyFolderRecord(folderId)),
        });
        records->append(HfsRawCatalogRecord{
            .parent_id = folderId,
            .name = QString(),
            .record_type = kHfsCatalogFolderThreadRecord,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(
                folderId, QString(), hfsCatalogFolderThreadRecord(parentId, name)),
        });
    }

    bool appendEmptyFolderCreateReadBack(const QString& path,
                                         uint32_t leaf_node,
                                         PartitionHfsFileWriteResult* result) {
        const auto folderId = resolveFolderPath(path);
        if (!folderId.has_value()) {
            result->blockers.append(QStringLiteral("HFS+ empty-folder create read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        const auto children = childRecords(*folderId, 1);
        if (!children.has_value() || !children->isEmpty()) {
            result->blockers.append(QStringLiteral("HFS+ empty-folder child scan failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        return appendCatalogLeafAfterHash(leaf_node, result);
    }

    [[nodiscard]] static HfsCatalogTreeEdit catalogDeleteEdit(const HfsCatalogRecord& record) {
        HfsCatalogTreeEdit edit;
        edit.removals.append({record.parent_id, record.name});
        edit.optional_removals.append({record.catalog_id, QString()});
        edit.valence_updates.append({.folder_id = record.parent_id, .delta = -1});
        edit.read_back_parent_id = record.parent_id;
        edit.read_back_name = record.name;
        return edit;
    }

    [[nodiscard]] std::optional<HfsEmptyFileDeletePlan> prepareEmptyFileDelete(
        const QString& path,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers,
        QStringList* warnings) {
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        appendDeleteEmptyFileBlockers(*record, options, blockers);
        if (!blockers->isEmpty()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto mutation =
            prepareCatalogTreeMutation(catalogDeleteEdit(*record), blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return HfsEmptyFileDeletePlan{
            .record = *record,
            .mutation = *mutation,
            .removed_records = mutation->removed_records,
        };
    }

    struct HfsReleasableAllocation {
        QVector<HfsExtent> extents;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t released_blocks{0};
        uint64_t released_bytes{0};
    };

    [[nodiscard]] std::optional<HfsReleasableAllocation> prepareFileReleaseAllocation(
        const HfsCatalogRecord& record,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers) {
        const auto extents = releasableFileExtents(record, blockers);
        if (!extents.has_value()) {
            return std::nullopt;
        }
        const auto releasedBlocks = extentBlockSum(*extents);
        const auto releasedBytes = bytesForReleasedBlocks(releasedBlocks, blockers);
        if (!releasedBytes.has_value() ||
            !releasedBlocksWithinCap(*releasedBytes, options, blockers)) {
            return std::nullopt;
        }
        const auto allocationBytes = prepareAllocationBitmapClear(*extents, blockers);
        if (!allocationBytes.has_value()) {
            return std::nullopt;
        }
        return HfsReleasableAllocation{
            .extents = *extents,
            .allocation_bytes = *allocationBytes,
            .released_blocks = releasedBlocks,
            .released_bytes = *releasedBytes,
        };
    }

    [[nodiscard]] std::optional<HfsAllocatedFileDeletePlan> prepareAllocatedFileDelete(
        const QString& path,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers,
        QStringList* warnings) {
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        appendDeleteAllocatedFileBlockers(*record, options, blockers);
        if (!blockers->isEmpty()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto release = prepareFileReleaseAllocation(*record, options, blockers);
        if (!release.has_value()) {
            return std::nullopt;
        }
        const auto mutation =
            prepareCatalogTreeMutation(catalogDeleteEdit(*record), blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        std::optional<HfsExtentsTreeMutation> extentsMutation;
        if (!prepareOverflowRemovalMutation(
                overflowRemovalsForFile(record->catalog_id), &extentsMutation, blockers)) {
            return std::nullopt;
        }
        return HfsAllocatedFileDeletePlan{
            .record = *record,
            .mutation = *mutation,
            .released_extents = release->extents,
            .allocation_bytes = release->allocation_bytes,
            .released_blocks = release->released_blocks,
            .released_bytes = release->released_bytes,
            .removed_records = mutation->removed_records,
            .extents_mutation = extentsMutation,
        };
    }

    [[nodiscard]] bool prepareOverflowRemovalMutation(
        const QVector<QPair<uint32_t, uint8_t>>& removals,
        std::optional<HfsExtentsTreeMutation>* mutation,
        QStringList* blockers) {
        if (removals.isEmpty()) {
            return true;
        }
        const auto prepared = prepareExtentsTreeMutation(removals, {}, blockers);
        if (!prepared.has_value()) {
            return false;
        }
        *mutation = *prepared;
        return true;
    }

    [[nodiscard]] std::optional<int> applyDeleteExtentsMutationStep(
        const std::optional<HfsExtentsTreeMutation>& mutation,
        const QString& warning,
        PartitionHfsFileWriteResult* result) {
        if (!mutation.has_value()) {
            return 0;
        }
        const auto chunks = applyExtentsTreeMutation(*mutation, &result->blockers);
        if (!chunks.has_value()) {
            return std::nullopt;
        }
        result->warnings.append(warning);
        return chunks;
    }

    [[nodiscard]] QVector<QPair<uint32_t, uint8_t>> folderTreeOverflowRemovals(
        const QVector<HfsCatalogRecord>& deleted_records) const {
        QVector<QPair<uint32_t, uint8_t>> removals;
        for (const auto& deleted : deleted_records) {
            if (deleted.regularFile()) {
                removals.append(overflowRemovalsForFile(deleted.catalog_id));
            }
        }
        return removals;
    }

    [[nodiscard]] QVector<QPair<uint32_t, uint8_t>> overflowRemovalsForFile(uint32_t fileId) const {
        bool has_data = false;
        bool has_resource = false;
        for (const auto& record : m_overflow_extents) {
            if (record.file_id != fileId) {
                continue;
            }
            if (record.fork_type == kHfsDataForkType) {
                has_data = true;
            } else if (record.fork_type == kHfsResourceForkType) {
                has_resource = true;
            }
        }
        QVector<QPair<uint32_t, uint8_t>> removals;
        if (has_data) {
            removals.append({fileId, kHfsDataForkType});
        }
        if (has_resource) {
            removals.append({fileId, kHfsResourceForkType});
        }
        return removals;
    }

    [[nodiscard]] std::optional<HfsEmptyFolderDeletePlan> prepareEmptyFolderDelete(
        const QString& path, QStringList* blockers, QStringList* warnings) {
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        appendDeleteEmptyFolderBlockers(*record, blockers);
        if (!blockers->isEmpty()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto mutation =
            prepareCatalogTreeMutation(catalogDeleteEdit(*record), blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return HfsEmptyFolderDeletePlan{
            .record = *record,
            .mutation = *mutation,
            .removed_records = mutation->removed_records,
        };
    }

    [[nodiscard]] std::optional<HfsFolderTreeDeletePlan> prepareFolderTreeDelete(
        const QString& path,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers,
        QStringList* warnings) {
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        appendDeleteFolderTreeBlockers(*record, blockers);
        if (!blockers->isEmpty()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        auto model = loadCatalogTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        const HfsCatalogLeafMutation flattened{
            .node_number = 0,
            .node = QByteArray(),
            .records = flattenedCatalogModelRecords(*model),
        };
        const auto selection =
            folderTreeDeleteSelection(*record, flattened, options, blockers, warnings);
        if (!selection.has_value()) {
            return std::nullopt;
        }
        const auto release = folderTreeReleasePlan(*selection, options, blockers);
        if (!release.has_value()) {
            return std::nullopt;
        }
        HfsCatalogTreeEdit edit;
        edit.removal_tokens = selection->keys_to_remove;
        edit.valence_updates.append({.folder_id = record->parent_id, .delta = -1});
        edit.read_back_parent_id = record->parent_id;
        edit.read_back_name = record->name;
        const auto mutation = finishCatalogTreeMutation(&*model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        std::optional<HfsExtentsTreeMutation> extentsMutation;
        if (!prepareOverflowRemovalMutation(
                folderTreeOverflowRemovals(selection->records), &extentsMutation, blockers)) {
            return std::nullopt;
        }
        return HfsFolderTreeDeletePlan{
            .record = *record,
            .mutation = *mutation,
            .released_extents = selection->released_extents,
            .allocation_bytes = release->allocation_bytes,
            .released_blocks = release->released_blocks,
            .released_bytes = release->released_bytes,
            .removed_records = mutation->removed_records,
            .removed_files = selection->removed_files,
            .removed_folders = selection->removed_folders,
            .extents_mutation = extentsMutation,
        };
    }

    [[nodiscard]] std::optional<HfsCatalogRenameMoveResolved> resolveCatalogRenameMoveTargets(
        const QString& sourcePath, const QString& destinationPath, QStringList* blockers) {
        const auto sourceRecord = resolveCatalogPath(sourcePath);
        if (!sourceRecord.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (sourceRecord->catalog_id == kHfsRootFolderId) {
            blockers->append(QStringLiteral("HFS+ root folder rename/move is blocked"));
            return std::nullopt;
        }
        const auto destination = catalogMutationTarget(destinationPath, blockers);
        if (!destination.has_value()) {
            return std::nullopt;
        }
        const auto destinationParentId = resolveFolderPath(destination->parent_path);
        if (!destinationParentId.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (catalogKeysEqual(sourceRecord->parent_id,
                             sourceRecord->name,
                             *destinationParentId,
                             destination->name,
                             m_catalog.key_compare_type)) {
            blockers->append(
                QStringLiteral("HFS+ rename/move destination must change the catalog key"));
            return std::nullopt;
        }
        if (findChild(*destinationParentId, destination->name).has_value()) {
            blockers->append(QStringLiteral("HFS+ rename/move destination already exists"));
            blockers->append(m_blockers);
            return std::nullopt;
        }
        return HfsCatalogRenameMoveResolved{
            .source_record = *sourceRecord,
            .destination = *destination,
            .destination_parent_id = *destinationParentId,
        };
    }

    [[nodiscard]] bool catalogRenameMoveLeafIsSafe(const HfsCatalogRecord& source,
                                                   uint32_t destinationParentId,
                                                   const HfsCatalogLeafMutation& leaf,
                                                   QStringList* blockers) const {
        if (!source.directory()) {
            return true;
        }
        if (catalogParentChainContains(
                leaf.records, destinationParentId, source.catalog_id, blockers)) {
            blockers->append(
                QStringLiteral("HFS+ folder cannot be moved into itself or a descendant"));
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<HfsCatalogRenameMovePlan> prepareCatalogRenameMove(
        const QString& sourcePath,
        const QString& destinationPath,
        QStringList* blockers,
        QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* b, QStringList* w) {
                return prepareCatalogRenameMoveOnce(sourcePath, destinationPath, b, w);
            },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<HfsCatalogRenameMovePlan> prepareCatalogRenameMoveOnce(
        const QString& sourcePath,
        const QString& destinationPath,
        QStringList* blockers,
        QStringList* warnings) {
        const auto resolved =
            resolveCatalogRenameMoveTargets(sourcePath, destinationPath, blockers);
        if (!resolved.has_value()) {
            return std::nullopt;
        }
        auto model = loadCatalogTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        const HfsCatalogLeafMutation flattened{
            .node_number = 0,
            .node = QByteArray(),
            .records = flattenedCatalogModelRecords(*model),
        };
        if (!catalogRenameMoveLeafIsSafe(
                resolved->source_record, resolved->destination_parent_id, flattened, blockers)) {
            return std::nullopt;
        }

        const auto& source = resolved->source_record;
        const int source_leaf =
            catalogModelLeafContainingKey(*model, source.parent_id, source.name);
        const int thread_leaf = catalogModelLeafContainingKey(*model, source.catalog_id, QString());
        if (source_leaf < 0 || thread_leaf < 0) {
            blockers->append(
                QStringLiteral("HFS+ rename/move source catalog records were not found"));
            return std::nullopt;
        }
        const auto& source_records = model->leaves.at(source_leaf).records;
        const auto source_raw =
            source_records.at(findRawCatalogRecord(source_records, source.parent_id, source.name));
        const auto main_payload = catalogRecordPayload(source_raw, source.record_type, blockers);
        if (!main_payload.has_value()) {
            return std::nullopt;
        }

        const HfsCatalogTreeEdit edit =
            buildCatalogRenameMoveEdit(source, *resolved, *main_payload);
        const auto mutation = finishCatalogTreeMutation(&*model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return HfsCatalogRenameMovePlan{
            .source_record = resolved->source_record,
            .destination = resolved->destination,
            .mutation = *mutation,
            .destination_parent_id = resolved->destination_parent_id,
            .parent_changed = resolved->source_record.parent_id != resolved->destination_parent_id,
        };
    }

    // Builds the catalog B-tree edit for a rename/move: drop the source key, insert the renamed
    // record under the destination parent, replace the file/folder thread record with one pointing
    // at the new parent+name, and (when the parent changes) adjust both folders' valence. The exact
    // record bytes and operation set are load-bearing for fsck certification.
    [[nodiscard]] static HfsCatalogTreeEdit buildCatalogRenameMoveEdit(
        const HfsCatalogRecord& source,
        const HfsCatalogRenameMoveResolved& resolved,
        const QByteArray& mainPayload) {
        const uint16_t thread_type = source.directory() ? kHfsCatalogFolderThreadRecord
                                                        : kHfsCatalogFileThreadRecord;

        HfsCatalogTreeEdit edit;
        edit.removals.append({source.parent_id, source.name});
        edit.insertions.append(HfsRawCatalogRecord{
            .parent_id = resolved.destination_parent_id,
            .name = resolved.destination.name,
            .record_type = source.record_type,
            .catalog_id = source.catalog_id,
            .bytes = hfsCatalogRecordBytes(
                resolved.destination_parent_id, resolved.destination.name, mainPayload),
        });
        edit.replacements.append(HfsRawCatalogRecord{
            .parent_id = source.catalog_id,
            .name = QString(),
            .record_type = thread_type,
            .catalog_id = 0,
            .bytes = hfsCatalogRecordBytes(source.catalog_id,
                                           QString(),
                                           hfsCatalogThreadRecord(thread_type,
                                                                  resolved.destination_parent_id,
                                                                  resolved.destination.name)),
        });
        if (source.parent_id != resolved.destination_parent_id) {
            edit.valence_updates.append({.folder_id = source.parent_id, .delta = -1});
            edit.valence_updates.append({.folder_id = resolved.destination_parent_id, .delta = 1});
        }
        edit.read_back_parent_id = resolved.destination_parent_id;
        edit.read_back_name = resolved.destination.name;
        return edit;
    }

    [[nodiscard]] static std::optional<QByteArray> catalogRecordPayload(
        const HfsRawCatalogRecord& raw, uint16_t recordType, QStringList* blockers) {
        const qsizetype payload_size = recordType == kHfsCatalogFileRecord
                                           ? kHfsCatalogFileRecordBytes
                                           : kHfsCatalogFolderRecordBytes;
        if (!catalogRecordTypeIsPayload(recordType)) {
            blockers->append(QStringLiteral("HFS+ rename/move source record type is unsupported"));
            return std::nullopt;
        }
        const uint16_t key_length = be16(raw.bytes, 0);
        const qsizetype payload_offset = kUint16Size + key_length;
        if (!hasBytes(raw.bytes, payload_offset, payload_size)) {
            blockers->append(QStringLiteral("HFS+ rename/move source record payload is truncated"));
            return std::nullopt;
        }
        return raw.bytes.mid(payload_offset, payload_size);
    }

    [[nodiscard]] bool catalogParentChainContains(const QVector<HfsRawCatalogRecord>& records,
                                                  uint32_t start_parent_id,
                                                  uint32_t searched_ancestor_id,
                                                  QStringList* blockers) const {
        uint32_t current = start_parent_id;
        QSet<uint32_t> visited;
        while (current != 0 && current != kHfsRootFolderId) {
            if (current == searched_ancestor_id) {
                return true;
            }
            if (visited.contains(current)) {
                blockers->append(QStringLiteral("HFS+ folder thread parent chain loops"));
                return true;
            }
            visited.insert(current);
            const auto next = threadParentId(records, current, blockers);
            if (!next.has_value()) {
                return true;
            }
            current = *next;
        }
        return current == searched_ancestor_id;
    }

    [[nodiscard]] std::optional<uint32_t> threadParentId(
        const QVector<HfsRawCatalogRecord>& records,
        uint32_t catalogId,
        QStringList* blockers) const {
        const int index = findRawCatalogRecord(records, catalogId, QString());
        if (index < 0) {
            blockers->append(QStringLiteral("HFS+ folder thread record was not found"));
            return std::nullopt;
        }
        const auto& raw = records.at(index);
        if (raw.record_type != kHfsCatalogFolderThreadRecord &&
            raw.record_type != kHfsCatalogFileThreadRecord) {
            blockers->append(QStringLiteral("HFS+ catalog thread record type is invalid"));
            return std::nullopt;
        }
        const uint16_t key_length = be16(raw.bytes, 0);
        const qsizetype payload_offset = kUint16Size + key_length;
        if (!hasBytes(raw.bytes, payload_offset + kHfsCatalogThreadParentIdOffset, kUint32Size)) {
            blockers->append(QStringLiteral("HFS+ catalog thread parent ID is unavailable"));
            return std::nullopt;
        }
        return be32(raw.bytes, payload_offset + kHfsCatalogThreadParentIdOffset);
    }

    bool appendCatalogRenameMoveReadBack(const QString& sourcePath,
                                         const HfsCatalogRenameMovePlan& plan,
                                         PartitionHfsFileWriteResult* result) {
        const auto renamed = resolveCatalogPath(plan.destination.path);
        if (!renamed.has_value() || renamed->catalog_id != plan.source_record.catalog_id ||
            renamed->record_type != plan.source_record.record_type) {
            result->blockers.append(QStringLiteral("HFS+ rename/move read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        if (!appendCatalogLeafAfterHash(plan.mutation.insert_node_number, result)) {
            return false;
        }
        result->before_sha256 = result->before_sha256.isEmpty()
                                    ? sha256Hex(plan.mutation.before_leaf_bytes)
                                    : result->before_sha256;
        result->path = normalizedDisplayPath(plan.destination.path);
        result->bytes_written = sourcePath == plan.destination.path ? 0 : 1;
        return true;
    }

    [[nodiscard]] std::optional<HfsFolderTreeReleasePlan> folderTreeReleasePlan(
        const HfsFolderTreeDeleteSelection& selection,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers) {
        const uint32_t releasedBlocks = extentBlockSum(selection.released_extents);
        const auto releasedBytes = bytesForReleasedBlocks(releasedBlocks, blockers);
        if (!releasedBytes.has_value()) {
            return std::nullopt;
        }
        if (releasedBlocks > 0 && !releasedBlocksWithinCap(*releasedBytes, options, blockers)) {
            return std::nullopt;
        }
        const auto allocationBytes = selection.released_extents.isEmpty()
                                         ? std::optional<QVector<HfsAllocationBitmapByte>>(
                                               QVector<HfsAllocationBitmapByte>())
                                         : prepareAllocationBitmapClear(selection.released_extents,
                                                                        blockers);
        if (!allocationBytes.has_value()) {
            return std::nullopt;
        }
        return HfsFolderTreeReleasePlan{
            .allocation_bytes = *allocationBytes,
            .released_blocks = releasedBlocks,
            .released_bytes = *releasedBytes,
        };
    }

    static void appendDeleteFolderTreeBlockers(const HfsCatalogRecord& record,
                                               QStringList* blockers) {
        if (record.catalog_id == kHfsRootFolderId) {
            blockers->append(QStringLiteral("HFS+ root folder tree delete is blocked"));
            return;
        }
        if (!record.directory()) {
            blockers->append(QStringLiteral("Selected HFS+ path is not a directory"));
        }
    }

    [[nodiscard]] std::optional<HfsFolderTreeDeleteSelection> folderTreeDeleteSelection(
        const HfsCatalogRecord& root,
        const HfsCatalogLeafMutation& leaf,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers,
        QStringList* warnings) {
        HfsFolderTreeDeleteSelection selection;
        selection.keys_to_remove.insert(catalogKeyToken(root.parent_id, root.name));
        selection.keys_to_remove.insert(catalogKeyToken(root.catalog_id, QString()));
        selection.records.append(root);
        selection.removed_folders = 1;
        appendAttributeRecordDeleteBlocker(root.catalog_id, blockers);
        if (!blockers->isEmpty()) {
            return std::nullopt;
        }

        QSet<uint32_t> folderIds;
        folderIds.insert(root.catalog_id);
        if (!appendDescendantFolderTreeRecords(HfsFolderTreeSelectionContext{
                .leaf = leaf,
                .options = options,
                .folder_ids = &folderIds,
                .selection = &selection,
                .blockers = blockers,
                .warnings = warnings,
            })) {
            return std::nullopt;
        }
        if (!releaseExtentsAreSafe(selection.released_extents, blockers)) {
            return std::nullopt;
        }
        selection.removed_records =
            countRemovedFolderTreeRecords(leaf.records, selection.keys_to_remove, warnings);
        if (selection.removed_records <= 0) {
            blockers->append(QStringLiteral("HFS+ folder tree delete found no catalog records"));
            return std::nullopt;
        }
        return selection;
    }

    [[nodiscard]] bool appendDescendantFolderTreeRecords(
        const HfsFolderTreeSelectionContext& context) {
        bool changed = true;
        while (changed) {
            changed = false;
            for (const auto& raw : context.leaf.records) {
                if (!catalogRecordTypeIsPayload(raw.record_type) ||
                    !context.folder_ids->contains(raw.parent_id) ||
                    context.selection->keys_to_remove.contains(
                        catalogKeyToken(raw.parent_id, raw.name))) {
                    continue;
                }
                const auto record = catalogRecordFromRaw(raw, context.blockers);
                if (!record.has_value() || !appendFolderTreeRecord(*record,
                                                                   context.options,
                                                                   context.folder_ids,
                                                                   context.selection,
                                                                   context.blockers)) {
                    return false;
                }
                changed = true;
            }
        }
        appendFolderTreeThreadKeys(context.selection);
        return true;
    }

    [[nodiscard]] bool appendFolderTreeRecord(const HfsCatalogRecord& record,
                                              const PartitionHfsFileWriteOptions& options,
                                              QSet<uint32_t>* folderIds,
                                              HfsFolderTreeDeleteSelection* selection,
                                              QStringList* blockers) {
        selection->keys_to_remove.insert(catalogKeyToken(record.parent_id, record.name));
        selection->keys_to_remove.insert(catalogKeyToken(record.catalog_id, QString()));
        selection->records.append(record);
        if (record.directory()) {
            // A descendant directory carrying a reserved CNID (<= the root folder id) or a CNID
            // already in the selection is corrupt or crafted: injecting catalog_id 2 makes every
            // top-level record match parent_id==2 and get swept into the delete (a whole-volume
            // wipe from deleting one subfolder), and a duplicate CNID sweeps an out-of-tree
            // folder's children. Fail closed.
            if (record.catalog_id <= kHfsRootFolderId || folderIds->contains(record.catalog_id)) {
                blockers->append(QStringLiteral("HFS+ folder tree delete found a directory with a "
                                                "reserved or duplicate catalog id (%1)")
                                     .arg(record.catalog_id));
                return false;
            }
            folderIds->insert(record.catalog_id);
            ++selection->removed_folders;
            appendAttributeRecordDeleteBlocker(record.catalog_id, blockers);
            return blockers->isEmpty();
        }
        // A hard-link alias is a regularFile(), so it would fall through to the ordinary-file
        // branch and be removed WITHOUT decrementing the shared inode's link count, repairing the
        // alias chain, or reclaiming the inode when its last alias goes -- leaking the inode and
        // all its data blocks and leaving stale link fields. The folder-tree engine cannot yet do
        // that bookkeeping, so refuse a tree containing an alias; the single-file delete path
        // handles it.
        if (record.hardLinkAlias()) {
            blockers->append(QStringLiteral("HFS+ folder tree delete does not support a hard-link "
                                            "alias inside the tree (%1); delete the alias "
                                            "individually first")
                                 .arg(record.name));
            return false;
        }
        if (!record.regularFile()) {
            blockers->append(
                QStringLiteral("HFS+ folder tree delete found unsupported catalog record"));
            return false;
        }
        ++selection->removed_files;
        appendFolderTreeFileBlockers(record, options, blockers);
        if (!blockers->isEmpty()) {
            return false;
        }
        if (!recordHasNoAllocatedForks(record)) {
            const auto extents = releasableFileExtents(record, blockers);
            if (!extents.has_value()) {
                return false;
            }
            selection->released_extents.append(*extents);
        }
        return true;
    }

    void appendFolderTreeFileBlockers(const HfsCatalogRecord& record,
                                      const PartitionHfsFileWriteOptions& options,
                                      QStringList* blockers) {
        appendCompressedFileDeleteBlocker(record.catalog_id, options, blockers);
        appendAttributeRecordDeleteBlocker(record.catalog_id, blockers);
        if (!recordHasNoAllocatedForks(record)) {
            appendAllocationForkBlockers(blockers);
        }
    }

    static void appendFolderTreeThreadKeys(HfsFolderTreeDeleteSelection* selection) {
        for (const auto& record : selection->records) {
            selection->keys_to_remove.insert(catalogKeyToken(record.catalog_id, QString()));
        }
    }

    [[nodiscard]] static int countRemovedFolderTreeRecords(
        const QVector<HfsRawCatalogRecord>& records,
        const QSet<QString>& keysToRemove,
        QStringList* warnings) {
        int removed = 0;
        for (const auto& raw : records) {
            if (keysToRemove.contains(catalogKeyToken(raw.parent_id, raw.name))) {
                ++removed;
            }
        }
        if (removed < keysToRemove.size()) {
            warnings->append(
                QStringLiteral("HFS+ folder tree delete did not find every thread record"));
        }
        return removed;
    }


    void appendDeleteEmptyFolderBlockers(const HfsCatalogRecord& record, QStringList* blockers) {
        if (record.catalog_id == kHfsRootFolderId) {
            blockers->append(QStringLiteral("HFS+ root folder delete is blocked"));
            return;
        }
        if (!record.directory()) {
            blockers->append(QStringLiteral("Selected HFS+ path is not a directory"));
            return;
        }
        const auto children = childRecords(record.catalog_id, 1);
        if (!children.has_value()) {
            blockers->append(QStringLiteral("HFS+ folder children could not be verified"));
        } else if (!children->isEmpty()) {
            blockers->append(
                QStringLiteral("HFS+ folder delete currently supports only empty folders"));
        }
    }

    bool appendEmptyFileDeleteReadBack(const HfsCatalogRecord& record,
                                       uint32_t leaf_node,
                                       PartitionHfsFileWriteResult* result) {
        if (findChild(record.parent_id, record.name).has_value()) {
            result->blockers.append(QStringLiteral("HFS+ empty-file delete read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        return appendCatalogLeafAfterHash(leaf_node, result);
    }

    bool appendAllocatedFileDeleteReadBack(const HfsCatalogRecord& record,
                                           uint32_t leaf_node,
                                           uint32_t releasedBlocks,
                                           PartitionHfsFileWriteResult* result) {
        if (findChild(record.parent_id, record.name).has_value()) {
            result->blockers.append(QStringLiteral("HFS+ allocated-file delete read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        const auto header = readVolumeHeaderAt(m_volume.volume_offset);
        if (!header.has_value() || be32(*header, kHfsFreeBlocksOffset) != m_volume.free_blocks ||
            m_volume.free_blocks < releasedBlocks) {
            result->blockers.append(QStringLiteral("HFS+ free-block counter read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        return appendCatalogLeafAfterHash(leaf_node, result);
    }

    bool appendFolderTreeDeleteReadBack(const HfsCatalogRecord& record,
                                        uint32_t leaf_node,
                                        uint32_t releasedBlocks,
                                        PartitionHfsFileWriteResult* result) {
        if (findChild(record.parent_id, record.name).has_value()) {
            result->blockers.append(QStringLiteral("HFS+ folder tree delete read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        if (releasedBlocks == 0) {
            return appendCatalogLeafAfterHash(leaf_node, result);
        }
        const auto header = readVolumeHeaderAt(m_volume.volume_offset);
        if (!header.has_value() || be32(*header, kHfsFreeBlocksOffset) != m_volume.free_blocks ||
            m_volume.free_blocks < releasedBlocks) {
            result->blockers.append(
                QStringLiteral("HFS+ folder tree free-block counter read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        return appendCatalogLeafAfterHash(leaf_node, result);
    }

    bool appendCatalogLeafAfterHash(uint32_t leaf_node, PartitionHfsFileWriteResult* result) {
        const auto after_leaf = readCatalogNode(leaf_node);
        if (!after_leaf.has_value()) {
            result->blockers.append(m_blockers);
            return false;
        }
        result->after_sha256 = sha256Hex(*after_leaf);
        return true;
    }

    void appendDeleteEmptyFileBlockers(const HfsCatalogRecord& record,
                                       const PartitionHfsFileWriteOptions& options,
                                       QStringList* blockers) {
        if (!record.regularFile()) {
            blockers->append(QStringLiteral("Selected HFS+ path is not a regular file"));
            return;
        }
        if (!recordHasNoAllocatedForks(record)) {
            blockers->append(QStringLiteral(
                "HFS+ delete currently supports only zero-byte files with no allocated forks"));
        }
        appendCompressedFileDeleteBlocker(record.catalog_id, options, blockers);
        appendAttributeRecordDeleteBlocker(record.catalog_id, blockers);
    }

    [[nodiscard]] static bool recordHasNoAllocatedForks(const HfsCatalogRecord& record) {
        return record.data_size == 0 && record.resource_size == 0 &&
               record.data_fork.logical_size == 0 && record.resource_fork.logical_size == 0 &&
               record.data_fork.total_blocks == 0 && record.resource_fork.total_blocks == 0 &&
               record.data_fork.extents.isEmpty() && record.resource_fork.extents.isEmpty();
    }

    void appendDeleteAllocatedFileBlockers(const HfsCatalogRecord& record,
                                           const PartitionHfsFileWriteOptions& options,
                                           QStringList* blockers) {
        if (!record.regularFile()) {
            blockers->append(QStringLiteral("Selected HFS+ path is not a regular file"));
            return;
        }
        if (recordHasNoAllocatedForks(record)) {
            blockers->append(QStringLiteral(
                "HFS+ allocated-file delete requires a file with allocated fork blocks"));
        }
        appendCompressedFileDeleteBlocker(record.catalog_id, options, blockers);
        appendAttributeRecordDeleteBlocker(record.catalog_id, blockers);
        appendAllocationForkBlockers(blockers);
    }

    void appendAllocationForkBlockers(QStringList* blockers) const {
        if (m_volume.allocation_fork.logical_size == 0 ||
            m_volume.allocation_fork.total_blocks == 0 ||
            m_volume.allocation_fork.extents.isEmpty()) {
            blockers->append(QStringLiteral(
                "HFS+ allocation bitmap fork is required for allocated-file delete"));
        }
    }

    [[nodiscard]] std::optional<QVector<HfsExtent>> releasableFileExtents(
        const HfsCatalogRecord& record, QStringList* blockers) const {
        QVector<HfsExtent> extents;
        if (!appendReleasableForkExtents(
                record.data_fork, record.catalog_id, kHfsDataForkType, &extents, blockers) ||
            !appendReleasableForkExtents(record.resource_fork,
                                         record.catalog_id,
                                         kHfsResourceForkType,
                                         &extents,
                                         blockers)) {
            return std::nullopt;
        }
        if (extents.isEmpty()) {
            blockers->append(
                QStringLiteral("HFS+ allocated-file delete found no allocated extents"));
            return std::nullopt;
        }
        if (!releaseExtentsAreSafe(extents, blockers)) {
            return std::nullopt;
        }
        return extents;
    }

    [[nodiscard]] bool appendReleasableForkExtents(const HfsForkData& fork,
                                                   uint32_t fileId,
                                                   uint8_t forkType,
                                                   QVector<HfsExtent>* output,
                                                   QStringList* blockers) const {
        if (fork.total_blocks == 0) {
            return true;
        }
        const auto extents = materializedForkExtents(fork, fileId, forkType, blockers);
        if (!extents.has_value()) {
            return false;
        }
        output->append(*extents);
        return true;
    }

    [[nodiscard]] std::optional<QVector<HfsExtent>> materializedForkExtents(
        const HfsForkData& fork, uint32_t fileId, uint8_t forkType, QStringList* blockers) const {
        QVector<HfsExtent> extents;
        uint32_t coveredBlocks = appendInitialForkExtents(fork, &extents);
        if (coveredBlocks < fork.total_blocks &&
            !appendOverflowForkExtents(HfsOverflowForkExtentAppendContext{
                .fork = fork,
                .file_id = fileId,
                .fork_type = forkType,
                .covered_blocks = coveredBlocks,
                .extents = &extents,
                .blockers = blockers,
            })) {
            return std::nullopt;
        }
        if (extentBlockSum(extents) != fork.total_blocks) {
            blockers->append(QStringLiteral("HFS+ fork extents do not cover all allocated blocks"));
            return std::nullopt;
        }
        return extents;
    }

    [[nodiscard]] uint32_t appendInitialForkExtents(const HfsForkData& fork,
                                                    QVector<HfsExtent>* extents) const {
        uint32_t coveredBlocks = 0;
        for (const auto& extent : fork.extents) {
            if (coveredBlocks >= fork.total_blocks || extent.block_count == 0) {
                continue;
            }
            const uint32_t blockCount = std::min<uint32_t>(extent.block_count,
                                                           fork.total_blocks - coveredBlocks);
            extents->append(
                HfsExtent{.start_block = extent.start_block, .block_count = blockCount});
            coveredBlocks += blockCount;
        }
        return coveredBlocks;
    }

    [[nodiscard]] bool appendOverflowForkExtents(
        const HfsOverflowForkExtentAppendContext& context) const {
        if (m_overflow_extents.isEmpty()) {
            context.blockers->append(
                QStringLiteral("HFS+ overflow extents are required for allocated-file delete"));
            return false;
        }
        uint32_t cursor = context.covered_blocks;
        for (const auto& record : sortedOverflowExtentsFor(context.file_id, context.fork_type)) {
            if (record.start_block != cursor) {
                continue;
            }
            for (const auto& extent : record.extents) {
                if (cursor >= context.fork.total_blocks || extent.block_count == 0) {
                    continue;
                }
                const uint32_t blockCount = std::min<uint32_t>(extent.block_count,
                                                               context.fork.total_blocks - cursor);
                context.extents->append(
                    HfsExtent{.start_block = extent.start_block, .block_count = blockCount});
                cursor += blockCount;
            }
        }
        if (cursor != context.fork.total_blocks) {
            context.blockers->append(
                QStringLiteral("HFS+ allocated-file delete cannot materialize overflow extents"));
            return false;
        }
        return true;
    }

    [[nodiscard]] QVector<HfsOverflowExtentRecord> sortedOverflowExtentsFor(
        uint32_t fileId, uint8_t forkType) const {
        QVector<HfsOverflowExtentRecord> records;
        for (const auto& record : m_overflow_extents) {
            if (record.file_id == fileId && record.fork_type == forkType) {
                records.append(record);
            }
        }
        std::sort(records.begin(), records.end(), [](const auto& left, const auto& right) {
            return left.start_block < right.start_block;
        });
        return records;
    }

    [[nodiscard]] static uint32_t extentBlockSum(const QVector<HfsExtent>& extents) {
        uint64_t blocks = 0;
        for (const auto& extent : extents) {
            blocks += extent.block_count;
        }
        return blocks > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max()
                                                             : static_cast<uint32_t>(blocks);
    }

    [[nodiscard]] std::optional<uint64_t> bytesForReleasedBlocks(uint32_t blocks,
                                                                 QStringList* blockers) const {
        uint64_t bytes = 0;
        if (!checkedMul(blocks, m_volume.block_size, &bytes)) {
            blockers->append(QStringLiteral("HFS+ released byte count overflow"));
            return std::nullopt;
        }
        return bytes;
    }

    [[nodiscard]] bool releasedBlocksWithinCap(uint64_t releasedBytes,
                                               const PartitionHfsFileWriteOptions& options,
                                               QStringList* blockers) const {
        if (m_volume.block_size == 0) {
            blockers->append(QStringLiteral("HFS+ block size is invalid"));
            return false;
        }
        if (releasedBytes / m_volume.block_size >
            static_cast<uint64_t>(m_volume.total_blocks -
                                  std::min(m_volume.free_blocks, m_volume.total_blocks))) {
            blockers->append(
                QStringLiteral("HFS+ free-block counter cannot accept released blocks"));
            return false;
        }
        if (releasedBytes / m_volume.block_size >
            static_cast<uint64_t>(std::numeric_limits<int>::max())) {
            blockers->append(QStringLiteral("HFS+ allocated-file delete releases too many blocks"));
            return false;
        }
        if (releasedBytes > options.max_write_bytes) {
            blockers->append(QStringLiteral(
                "HFS+ allocated-file delete released bytes exceed configured write cap"));
            return false;
        }
        if (releasedBytes == 0) {
            blockers->append(QStringLiteral("HFS+ allocated-file delete requires allocated bytes"));
            return false;
        }
        return true;
    }

    [[nodiscard]] bool releaseExtentsAreSafe(const QVector<HfsExtent>& extents,
                                             QStringList* blockers) const {
        for (int index = 0; index < extents.size(); ++index) {
            if (!releaseExtentLooksSafe(extents.at(index), blockers) ||
                releaseExtentOverlapsEarlier(extents, index, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool releaseExtentLooksSafe(const HfsExtent& extent,
                                              QStringList* blockers) const {
        uint64_t end_block = 0;
        if (extent.block_count == 0 ||
            !checkedAdd(extent.start_block, extent.block_count, &end_block) ||
            end_block > m_volume.total_blocks) {
            blockers->append(QStringLiteral("HFS+ allocated-file delete extent is out of range"));
            return false;
        }
        if (extent.start_block == 0) {
            blockers->append(QStringLiteral(
                "HFS+ allocated-file delete blocks extents that include allocation block 0"));
            return false;
        }
        if (extentOverlapsMetadata(extent)) {
            blockers->append(QStringLiteral(
                "HFS+ allocated-file delete refuses extents that overlap metadata forks"));
            return false;
        }
        return true;
    }

    [[nodiscard]] static bool releaseExtentOverlapsEarlier(const QVector<HfsExtent>& extents,
                                                           int index,
                                                           QStringList* blockers) {
        for (int earlier = 0; earlier < index; ++earlier) {
            if (extentsOverlap(extents.at(earlier), extents.at(index))) {
                blockers->append(
                    QStringLiteral("HFS+ allocated-file delete refuses overlapping file extents"));
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool extentOverlapsMetadata(const HfsExtent& extent) const {
        return extentOverlapsFork(extent, m_volume.allocation_fork) ||
               extentOverlapsFork(extent, m_volume.extents_fork) ||
               extentOverlapsFork(extent, m_volume.catalog_fork) ||
               extentOverlapsFork(extent, m_volume.attributes_fork);
    }

    [[nodiscard]] static bool extentOverlapsFork(const HfsExtent& extent, const HfsForkData& fork) {
        for (const auto& forkExtent : fork.extents) {
            if (extentsOverlap(extent, forkExtent)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] static bool extentsOverlap(const HfsExtent& left, const HfsExtent& right) {
        const uint64_t left_end = static_cast<uint64_t>(left.start_block) + left.block_count;
        const uint64_t right_end = static_cast<uint64_t>(right.start_block) + right.block_count;
        return left.block_count != 0 && right.block_count != 0 && left.start_block < right_end &&
               right.start_block < left_end;
    }

    [[nodiscard]] std::optional<int> wipeReleasedExtentsWithReadBack(
        const QVector<HfsExtent>& extents, QStringList* blockers) {
        int chunks = 0;
        for (const auto& extent : extents) {
            const auto extent_chunks = wipeReleasedExtentWithReadBack(extent, blockers);
            if (!extent_chunks.has_value()) {
                return std::nullopt;
            }
            chunks += *extent_chunks;
        }
        return chunks;
    }

    [[nodiscard]] std::optional<int> wipeReleasedExtentsIfRequested(
        bool secure_wipe, const QVector<HfsExtent>& extents, QStringList* blockers) {
        if (!secure_wipe) {
            return 0;
        }
        return wipeReleasedExtentsWithReadBack(extents, blockers);
    }

    // Persists the freed allocation for a single-file delete: writes the updated allocation-bitmap
    // bytes, then decrements the volume-header free-block counter by the released-block count.
    // Returns the combined chunk count, or std::nullopt (with blockers appended) on failure. The
    // free-block write is issued unconditionally (matching the original delta=0 behavior).
    [[nodiscard]] std::optional<int> writeAllocationRelease(
        const QVector<HfsAllocationBitmapByte>& allocationBytes,
        uint64_t releasedBlocks,
        QStringList* blockers) {
        const auto bitmap_chunks = writeUpdatedAllocationBitmapBytes(allocationBytes);
        if (!bitmap_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto free_block_chunks = writeVolumeHeaderCounter(
            kHfsFreeBlocksOffset, m_volume.free_blocks, static_cast<int>(releasedBlocks), blockers);
        if (!free_block_chunks.has_value()) {
            return std::nullopt;
        }
        return *bitmap_chunks + *free_block_chunks;
    }

    [[nodiscard]] std::optional<int> writeReleasedFreeBlockCounter(uint64_t releasedBlocks,
                                                                   QStringList* blockers) {
        if (releasedBlocks == 0) {
            return 0;
        }
        return writeVolumeHeaderCounter(
            kHfsFreeBlocksOffset, m_volume.free_blocks, static_cast<int>(releasedBlocks), blockers);
    }

    [[nodiscard]] static QString folderTreeDeleteWarning(bool secureWipe, uint64_t releasedBlocks) {
        if (secureWipe && releasedBlocks > 0) {
            return QStringLiteral(
                "HFS+ folder tree deleted after zeroing released file blocks with read-back "
                "verification");
        }
        return QStringLiteral(
            "HFS+ folder tree deleted; allocated file blocks released without secure block wiping");
    }

    [[nodiscard]] std::optional<int> wipeReleasedExtentWithReadBack(const HfsExtent& extent,
                                                                    QStringList* blockers) {
        uint64_t remaining = 0;
        if (!checkedMul(extent.block_count, m_volume.block_size, &remaining)) {
            blockers->append(QStringLiteral("HFS+ secure delete byte count overflow"));
            return std::nullopt;
        }
        uint64_t cursor = 0;
        int chunks = 0;
        while (remaining > 0) {
            const uint64_t chunk_size = std::min<uint64_t>(remaining, kHfsSecureWipeChunkBytes);
            const auto device_offset = deviceOffsetForReleasedExtentCursor(extent, cursor);
            if (!device_offset.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            const QByteArray zeros(static_cast<qsizetype>(chunk_size), '\0');
            if (!writeAt(*device_offset, zeros.constData(), chunk_size)) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            const auto read_back = readAt(*device_offset, zeros.size());
            if (!read_back.has_value() || *read_back != zeros) {
                blockers->append(QStringLiteral("HFS+ secure delete zero read-back failed"));
                blockers->append(m_blockers);
                return std::nullopt;
            }
            cursor += chunk_size;
            remaining -= chunk_size;
            ++chunks;
        }
        return chunks;
    }

    [[nodiscard]] std::optional<uint64_t> deviceOffsetForReleasedExtentCursor(
        const HfsExtent& extent, uint64_t cursor) {
        const uint64_t block_delta = cursor / m_volume.block_size;
        const uint64_t within_block = cursor % m_volume.block_size;
        uint64_t block = 0;
        if (!checkedAdd(extent.start_block, block_delta, &block)) {
            m_blockers.append(QStringLiteral("HFS+ secure delete extent offset overflow"));
            return std::nullopt;
        }
        return deviceOffsetForPhysicalBlock(block, within_block);
    }

    [[nodiscard]] std::optional<QVector<HfsAllocationBitmapByte>> prepareAllocationBitmapClear(
        const QVector<HfsExtent>& extents, QStringList* blockers) {
        const auto bytes = loadAllocationBitmapBytes(extents, blockers);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        auto updated_bytes = *bytes;
        if (!clearAllocationBits(extents, &updated_bytes, blockers)) {
            return std::nullopt;
        }
        return updated_bytes;
    }

    [[nodiscard]] std::optional<QVector<HfsAllocationBitmapByte>> loadAllocationBitmapBytes(
        const QVector<HfsExtent>& extents, QStringList* blockers) {
        const auto offsets = allocationBitmapByteOffsets(extents, blockers);
        if (!offsets.has_value()) {
            return std::nullopt;
        }
        QVector<HfsAllocationBitmapByte> bytes;
        bytes.reserve(offsets->size());
        for (const uint64_t offset : *offsets) {
            const auto byte = readForkBytes(
                m_volume.allocation_fork, kHfsAllocationFileId, kHfsDataForkType, offset, 1);
            if (!byte.has_value() || byte->size() != 1) {
                blockers->append(QStringLiteral("Unable to read HFS+ allocation bitmap byte"));
                blockers->append(m_blockers);
                return std::nullopt;
            }
            bytes.append(HfsAllocationBitmapByte{
                .fork_offset = offset,
                .original_value = static_cast<quint8>(byte->at(0)),
                .updated_value = static_cast<quint8>(byte->at(0)),
            });
        }
        return bytes;
    }

    [[nodiscard]] std::optional<QVector<uint64_t>> allocationBitmapByteOffsets(
        const QVector<HfsExtent>& extents, QStringList* blockers) const {
        QVector<uint64_t> offsets;
        for (const auto& extent : extents) {
            if (!appendAllocationBitmapByteOffsets(extent, &offsets, blockers)) {
                return std::nullopt;
            }
        }
        std::sort(offsets.begin(), offsets.end());
        offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
        return offsets;
    }

    [[nodiscard]] bool appendAllocationBitmapByteOffsets(const HfsExtent& extent,
                                                         QVector<uint64_t>* offsets,
                                                         QStringList* blockers) const {
        for (uint32_t block = 0; block < extent.block_count; ++block) {
            const uint64_t allocation_block = static_cast<uint64_t>(extent.start_block) + block;
            const uint64_t byte_offset = allocation_block / 8U;
            if (byte_offset >= m_volume.allocation_fork.logical_size) {
                blockers->append(
                    QStringLiteral("HFS+ allocation bitmap does not cover file extent"));
                return false;
            }
            offsets->append(byte_offset);
        }
        return true;
    }

    [[nodiscard]] static bool clearAllocationBits(const QVector<HfsExtent>& extents,
                                                  QVector<HfsAllocationBitmapByte>* bytes,
                                                  QStringList* blockers) {
        for (const auto& extent : extents) {
            if (!clearAllocationExtentBits(extent, bytes, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static bool clearAllocationExtentBits(const HfsExtent& extent,
                                                        QVector<HfsAllocationBitmapByte>* bytes,
                                                        QStringList* blockers) {
        for (uint32_t block = 0; block < extent.block_count; ++block) {
            const uint64_t allocation_block = static_cast<uint64_t>(extent.start_block) + block;
            if (!clearAllocationBlockBit(allocation_block, bytes, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static bool clearAllocationBlockBit(uint64_t allocationBlock,
                                                      QVector<HfsAllocationBitmapByte>* bytes,
                                                      QStringList* blockers) {
        const uint64_t byte_offset = allocationBlock / 8U;
        const auto mask = static_cast<quint8>(0x80U >> (allocationBlock % 8U));
        auto* byte = allocationBitmapByte(bytes, byte_offset);
        if (!byte) {
            blockers->append(QStringLiteral("HFS+ allocation bitmap byte was not staged"));
            return false;
        }
        if ((byte->updated_value & mask) == 0) {
            blockers->append(
                QStringLiteral("HFS+ allocation bitmap did not mark file block allocated"));
            return false;
        }
        byte->updated_value = static_cast<quint8>(byte->updated_value & ~mask);
        return true;
    }

    [[nodiscard]] static HfsAllocationBitmapByte* allocationBitmapByte(
        QVector<HfsAllocationBitmapByte>* bytes, uint64_t byte_offset) {
        auto it = std::lower_bound(bytes->begin(),
                                   bytes->end(),
                                   byte_offset,
                                   [](const HfsAllocationBitmapByte& byte, uint64_t offset) {
                                       return byte.fork_offset < offset;
                                   });
        return it != bytes->end() && it->fork_offset == byte_offset ? &(*it) : nullptr;
    }

    [[nodiscard]] std::optional<int> writeUpdatedAllocationBitmapBytes(
        const QVector<HfsAllocationBitmapByte>& bytes) {
        int chunks = 0;
        for (const auto& byte : bytes) {
            if (byte.original_value == byte.updated_value) {
                continue;
            }
            // Re-read the CURRENT on-disk byte rather than trusting the plan-time snapshot: an
            // intervening same-process node-pool growth can have SET a bit in this same byte for a
            // freshly allocated block. This plan owns only the bits it changed (ownedMask); write
            // those onto the live byte and preserve every other bit, so a neighbor's allocation is
            // not cleared back to free. Fail closed if a bit this plan owns no longer holds its
            // planned-from value on disk (a conflicting writer touched a block we are changing).
            const auto liveByte = readForkBytes(m_volume.allocation_fork,
                                                kHfsAllocationFileId,
                                                kHfsDataForkType,
                                                byte.fork_offset,
                                                1);
            if (!liveByte.has_value() || liveByte->size() != 1) {
                m_blockers.append(QStringLiteral("Unable to re-read HFS+ allocation bitmap byte"));
                return std::nullopt;
            }
            const auto current = static_cast<quint8>(liveByte->at(0));
            const quint8 ownedMask = static_cast<quint8>(byte.original_value ^ byte.updated_value);
            if ((current & ownedMask) != (byte.original_value & ownedMask)) {
                m_blockers.append(
                    QStringLiteral("HFS+ allocation bitmap byte changed after "
                                   "planning; refusing to write a stale value"));
                return std::nullopt;
            }
            const auto merged =
                static_cast<quint8>((current & ~ownedMask) | (byte.updated_value & ownedMask));
            if (merged == current) {
                continue;
            }
            const QByteArray payload(1, static_cast<char>(merged));
            const auto written = writeForkBytes(m_volume.allocation_fork,
                                                kHfsAllocationFileId,
                                                kHfsDataForkType,
                                                byte.fork_offset,
                                                payload);
            if (!written.has_value()) {
                return std::nullopt;
            }
            chunks += *written;
        }
        return chunks;
    }

    void appendCompressedFileDeleteBlocker(uint32_t catalogId,
                                           const PartitionHfsFileWriteOptions& options,
                                           QStringList* blockers) {
        if (options.allow_compressed_file_mutation) {
            return;
        }
        if (fileHasAttribute(catalogId, QStringLiteral("com.apple.decmpfs"))) {
            blockers->append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
    }

    void appendAttributeRecordDeleteBlocker(uint32_t catalogId, QStringList* blockers) {
        if (fileHasAnyAttribute(catalogId)) {
            blockers->append(QStringLiteral("HFS+ delete blocks files with attribute records"));
        }
    }

    [[nodiscard]] std::optional<QVector<HfsRawCatalogRecord>> rawCatalogRecordsFromLeaf(
        const QByteArray& node, uint32_t nodeNumber) {
        const uint16_t num_records = be16(node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(node, num_records);
        if (!offsets.has_value()) {
            return std::nullopt;
        }
        QVector<HfsRawCatalogRecord> records;
        records.reserve(offsets->size());
        for (int index = 0; index < offsets->size(); ++index) {
            const qsizetype start = offsets->at(index);
            const qsizetype end = recordEnd(node, *offsets, index);
            if (end <= start || end > node.size()) {
                m_blockers.append(QStringLiteral("Invalid HFS+ catalog record length"));
                return std::nullopt;
            }
            const auto parsed = parseCatalogRecord(node, start, end, nodeNumber);
            if (!parsed.has_value()) {
                m_blockers.append(QStringLiteral("Invalid HFS+ catalog record"));
                return std::nullopt;
            }
            records.append(HfsRawCatalogRecord{
                .parent_id = parsed->parent_id,
                .name = parsed->name,
                .record_type = parsed->record_type,
                .catalog_id = parsed->catalog_id,
                .bytes = node.mid(start, end - start),
            });
        }
        return records;
    }

    [[nodiscard]] static std::optional<HfsCatalogRecord> catalogRecordFromRaw(
        const HfsRawCatalogRecord& raw, QStringList* blockers) {
        if (raw.bytes.size() < kUint16Size) {
            blockers->append(QStringLiteral("Invalid HFS+ raw catalog record"));
            return std::nullopt;
        }
        const uint16_t keyLength = be16(raw.bytes, 0);
        const qsizetype dataOffset = kUint16Size + keyLength;
        if (!hasBytes(raw.bytes, dataOffset, kUint16Size)) {
            blockers->append(QStringLiteral("Invalid HFS+ raw catalog record payload"));
            return std::nullopt;
        }
        const auto parsed = parseCatalogDataRecord(raw.bytes,
                                                   HfsCatalogKeyInfo{
                                                       .parent_id = raw.parent_id,
                                                       .name = raw.name,
                                                       .data_offset = dataOffset,
                                                       .catalog_data_offset = 0,
                                                   });
        if (!parsed.has_value()) {
            blockers->append(QStringLiteral("Unsupported HFS+ catalog record in folder tree"));
            return std::nullopt;
        }
        return parsed;
    }

    [[nodiscard]] static QString catalogKeyToken(uint32_t parentId, const QString& name) {
        return QStringLiteral("%1\n%2").arg(parentId).arg(name);
    }

    [[nodiscard]] int findRawCatalogRecord(const QVector<HfsRawCatalogRecord>& records,
                                           uint32_t parentId,
                                           const QString& name) const {
        for (int index = 0; index < records.size(); ++index) {
            const auto& record = records.at(index);
            if (catalogKeysEqual(
                    record.parent_id, record.name, parentId, name, m_catalog.key_compare_type)) {
                return index;
            }
        }
        return -1;
    }

    void updateParentFolderValence(QVector<HfsRawCatalogRecord>* records,
                                   uint32_t parentId,
                                   int delta,
                                   QStringList* warnings) const {
        if (!records) {
            return;
        }
        for (auto& record : *records) {
            if (record.record_type != kHfsCatalogFolderRecord || record.catalog_id != parentId) {
                continue;
            }
            const uint16_t keyLength = be16(record.bytes, 0);
            const qsizetype dataOffset = kUint16Size + keyLength;
            const qsizetype valence_offset = dataOffset + kHfsCatalogFolderValenceOffset;
            if (!hasBytes(record.bytes, valence_offset, kUint32Size)) {
                warnings->append(
                    QStringLiteral("HFS+ parent folder valence field was unavailable"));
                return;
            }
            const uint32_t old_valence = be32(record.bytes, valence_offset);
            const uint32_t new_valence =
                delta < 0
                    ? old_valence - std::min<uint32_t>(old_valence, static_cast<uint32_t>(-delta))
                    : old_valence + static_cast<uint32_t>(delta);
            writeBe32(&record.bytes, valence_offset, new_valence);
            return;
        }
        warnings->append(
            QStringLiteral("HFS+ parent folder record was not present for valence update"));
    }

    [[nodiscard]] uint32_t nextSafeCatalogId(const QVector<HfsRawCatalogRecord>& records,
                                             QStringList* blockers) const {
        uint32_t max_catalog_id = kHfsRootFolderId;
        for (const auto& record : records) {
            max_catalog_id = std::max(max_catalog_id, record.catalog_id);
        }
        uint32_t nextId = std::max(m_volume.next_catalog_id,
                                   std::max(kHfsMinimumUserCatalogId, max_catalog_id + 1));
        if (nextId <= max_catalog_id || nextId == 0 ||
            nextId == std::numeric_limits<uint32_t>::max()) {
            blockers->append(QStringLiteral("HFS+ next catalog ID is unavailable"));
            return 0;
        }
        return nextId;
    }

    void sortRawCatalogRecords(QVector<HfsRawCatalogRecord>* records) const {
        std::sort(records->begin(),
                  records->end(),
                  [&](const HfsRawCatalogRecord& left, const HfsRawCatalogRecord& right) {
                      return compareCatalogKeys(left.parent_id,
                                                left.name,
                                                right.parent_id,
                                                right.name,
                                                m_catalog.key_compare_type) < 0;
                  });
    }

    [[nodiscard]] std::optional<HfsBTreeHeaderNodeContext> parseBTreeHeaderNodeForMutation(
        const QByteArray& node, const QString& label, QStringList* blockers) {
        if (static_cast<int8_t>(node.at(kBTreeKindOffset)) != kBTreeHeaderNode) {
            blockers->append(QStringLiteral("HFS+ %1 header node is invalid").arg(label));
            return std::nullopt;
        }
        const uint16_t num_records = be16(node, kBTreeNumRecordsOffset);
        if (num_records < kBTreeHeaderNodeRecordCount) {
            blockers->append(
                QStringLiteral("HFS+ %1 header node record table is invalid").arg(label));
            return std::nullopt;
        }
        const auto offsets = recordOffsets(node, num_records);
        if (!offsets.has_value() || offsets->size() <= kBTreeHeaderMapRecordIndex) {
            blockers->append(m_blockers);
            blockers->append(QStringLiteral("HFS+ %1 header node offsets are invalid").arg(label));
            return std::nullopt;
        }
        const qsizetype mapOffset = offsets->at(kBTreeHeaderMapRecordIndex);
        const qsizetype mapEnd = recordEnd(node, *offsets, kBTreeHeaderMapRecordIndex);
        if (mapEnd <= mapOffset || mapEnd > node.size()) {
            blockers->append(QStringLiteral("HFS+ %1 header map record is invalid").arg(label));
            return std::nullopt;
        }
        return HfsBTreeHeaderNodeContext{
            .node = node,
            .map_offset = mapOffset,
            .map_end = mapEnd,
            .map_nodes = {},
        };
    }

    // Follow the header node's forward-link chain of continuation map nodes (arbitrary-width
    // B-trees). Each is a kBTreeMapNode whose single record extends the node-allocation bitmap.
    // A tree whose map fits the header node has a zero forward link, so this is a no-op there
    // (byte-identical to the pre-multi-map behavior). @p readNode reads a node by number.
    template <class ReaderFn>
    [[nodiscard]] bool loadHeaderMapNodeChain(HfsBTreeHeaderNodeContext* ctx,
                                              ReaderFn read_node,
                                              const QString& label,
                                              QStringList* blockers) {
        uint32_t next = be32(ctx->node, kBTreeNodeForwardLinkOffset);
        QSet<uint32_t> visited;
        while (next != 0) {
            if (visited.contains(next)) {
                blockers->append(QStringLiteral("HFS+ %1 map-node chain is cyclic").arg(label));
                return false;
            }
            visited.insert(next);
            const auto node = read_node(next);
            if (!node.has_value()) {
                blockers->append(m_blockers);
                return false;
            }
            if (static_cast<int8_t>(node->at(kBTreeKindOffset)) != kBTreeMapNode) {
                blockers->append(
                    QStringLiteral("HFS+ %1 map node %2 is invalid").arg(label).arg(next));
                return false;
            }
            const uint16_t num_records = be16(*node, kBTreeNumRecordsOffset);
            const auto offsets = recordOffsets(*node, num_records);
            if (num_records < 1 || !offsets.has_value() || offsets->isEmpty()) {
                blockers->append(QStringLiteral("HFS+ %1 map node %2 record table is invalid")
                                     .arg(label)
                                     .arg(next));
                return false;
            }
            const qsizetype mapOffset = offsets->at(0);
            const qsizetype mapEnd = recordEnd(*node, *offsets, 0);
            if (mapEnd <= mapOffset || mapEnd > node->size()) {
                blockers->append(QStringLiteral("HFS+ %1 map node %2 map record is invalid")
                                     .arg(label)
                                     .arg(next));
                return false;
            }
            ctx->map_nodes.append(HfsBTreeMapNodeSegment{next, *node, mapOffset, mapEnd, false});
            next = be32(*node, kBTreeNodeForwardLinkOffset);
        }
        return true;
    }

    [[nodiscard]] std::optional<HfsBTreeHeaderNodeContext> loadCatalogHeaderNodeForMutation(
        QStringList* blockers) {
        const auto node = readCatalogNode(0);
        if (!node.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        auto ctx = parseBTreeHeaderNodeForMutation(*node, QStringLiteral("catalog"), blockers);
        if (ctx.has_value() && !loadHeaderMapNodeChain(
                                   &*ctx,
                                   [this](uint32_t n) { return readCatalogNode(n); },
                                   QStringLiteral("catalog"),
                                   blockers)) {
            return std::nullopt;
        }
        return ctx;
    }

    [[nodiscard]] std::optional<HfsBTreeHeaderNodeContext> loadExtentsHeaderNodeForMutation(
        QStringList* blockers) {
        const auto node = readExtentsNode(0);
        if (!node.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        auto ctx =
            parseBTreeHeaderNodeForMutation(*node, QStringLiteral("extents overflow"), blockers);
        if (ctx.has_value() && !loadHeaderMapNodeChain(
                                   &*ctx,
                                   [this](uint32_t n) { return readExtentsNode(n); },
                                   QStringLiteral("extents overflow"),
                                   blockers)) {
            return std::nullopt;
        }
        return ctx;
    }

    [[nodiscard]] static bool headerMapBitSet(const HfsBTreeHeaderNodeContext& header,
                                              uint32_t nodeNumber) {
        const uint64_t header_bits = mapSegmentBits(header.map_offset, header.map_end);
        if (nodeNumber < header_bits) {
            const qsizetype byte_offset = header.map_offset +
                                          static_cast<qsizetype>(nodeNumber / kBitsPerByte);
            const auto value = static_cast<quint8>(header.node.at(byte_offset));
            const auto mask = static_cast<quint8>(0x80U >> (nodeNumber % kBitsPerByte));
            return (value & mask) != 0;
        }
        // Continuation map node: locate the segment that covers this node number.
        uint64_t base = header_bits;
        for (const auto& segment : header.map_nodes) {
            const uint64_t seg_bits = mapSegmentBits(segment.map_offset, segment.map_end);
            if (nodeNumber < base + seg_bits) {
                const auto rel = static_cast<qsizetype>(nodeNumber - base);
                const qsizetype byteOffset = segment.map_offset + rel / kBitsPerByte;
                const auto value = static_cast<quint8>(segment.node.at(byteOffset));
                const auto mask = static_cast<quint8>(0x80U >> (rel % kBitsPerByte));
                return (value & mask) != 0;
            }
            base += seg_bits;
        }
        return false;
    }

    static void writeHeaderMapBit(HfsBTreeHeaderNodeContext* header,
                                  uint32_t nodeNumber,
                                  bool set) {
        const uint64_t header_bits = mapSegmentBits(header->map_offset, header->map_end);
        if (nodeNumber < header_bits) {
            const qsizetype byteOffset = header->map_offset +
                                         static_cast<qsizetype>(nodeNumber / kBitsPerByte);
            const auto value = static_cast<quint8>(header->node.at(byteOffset));
            const auto mask = static_cast<quint8>(0x80U >> (nodeNumber % kBitsPerByte));
            header->node[byteOffset] =
                static_cast<char>(set ? (value | mask) : (value & static_cast<quint8>(~mask)));
            return;
        }
        uint64_t base = header_bits;
        for (auto& segment : header->map_nodes) {
            const uint64_t seg_bits = mapSegmentBits(segment.map_offset, segment.map_end);
            if (nodeNumber < base + seg_bits) {
                const auto rel = static_cast<qsizetype>(nodeNumber - base);
                const qsizetype byteOffset = segment.map_offset + rel / kBitsPerByte;
                const auto value = static_cast<quint8>(segment.node.at(byteOffset));
                const auto mask = static_cast<quint8>(0x80U >> (rel % kBitsPerByte));
                segment.node[byteOffset] =
                    static_cast<char>(set ? (value | mask) : (value & static_cast<quint8>(~mask)));
                segment.dirty = true;
                return;
            }
            base += seg_bits;
        }
    }

    [[nodiscard]] static std::optional<QByteArray> rawRecordKeyBytes(
        const QByteArray& record_bytes) {
        const uint16_t key_length = be16(record_bytes, 0);
        const qsizetype total = kUint16Size + key_length;
        if (key_length == 0 || !hasBytes(record_bytes, 0, total)) {
            return std::nullopt;
        }
        QByteArray key = record_bytes.left(total);
        if ((key.size() % kHfsRecordAlignmentBytes) != 0) {
            key.append('\0');
        }
        return key;
    }

    [[nodiscard]] std::optional<QByteArray> buildCatalogLeafNodeBytes(
        uint32_t forward_link,
        uint32_t backward_link,
        const QVector<HfsRawCatalogRecord>& records) const {
        QByteArray node(m_catalog.node_size, '\0');
        writeBe32(&node, kBTreeNodeForwardLinkOffset, forward_link);
        writeBe32(&node, kBTreeNodeBackwardLinkOffset, backward_link);
        node[kBTreeKindOffset] = static_cast<char>(kBTreeLeafNode);
        node[kBTreeHeightOffset] = static_cast<char>(kHfsLeafNodeHeight);
        writeBe16(&node, kBTreeNumRecordsOffset, static_cast<uint16_t>(records.size()));
        QVector<qsizetype> offsets;
        offsets.reserve(records.size());
        qsizetype cursor = kBTreeNodeDescriptorBytes;
        for (const auto& record : records) {
            if (!appendCatalogRecordToNode(&node, record.bytes, &offsets, &cursor)) {
                return std::nullopt;
            }
        }
        writeCatalogNodeOffsets(&node, offsets, cursor);
        return node;
    }

    [[nodiscard]] static std::optional<QByteArray> buildIndexNodeBytes(
        uint16_t nodeSize,
        const QVector<QPair<QByteArray, uint32_t>>& children,
        uint8_t height,
        const QString& label,
        QStringList* blockers) {
        QByteArray node(nodeSize, '\0');
        node[kBTreeKindOffset] = static_cast<char>(kBTreeIndexNode);
        node[kBTreeHeightOffset] = static_cast<char>(height);
        writeBe16(&node, kBTreeNumRecordsOffset, static_cast<uint16_t>(children.size()));
        QVector<qsizetype> offsets;
        offsets.reserve(children.size());
        qsizetype cursor = kBTreeNodeDescriptorBytes;
        for (const auto& child : children) {
            QByteArray record = child.first;
            record.append(be32Bytes(child.second));
            if (!appendCatalogRecordToNode(&node, record, &offsets, &cursor)) {
                blockers->append(
                    QStringLiteral("HFS+ %1 index node lacks record space").arg(label));
                return std::nullopt;
            }
        }
        writeCatalogNodeOffsets(&node, offsets, cursor);
        return node;
    }

    [[nodiscard]] static std::optional<int> catalogRootLeafSplitIndex(
        const QVector<HfsRawCatalogRecord>& records, QStringList* blockers) {
        if (records.size() < kHfsRootLeafSplitMinimumRecords) {
            blockers->append(
                QStringLiteral("HFS+ catalog root-leaf split needs at least two records"));
            return std::nullopt;
        }
        qsizetype total = 0;
        for (const auto& record : records) {
            total += record.bytes.size() + kUint16Size;
        }
        qsizetype left = 0;
        int split = -1;
        for (int index = 0; index < records.size() - 1; ++index) {
            left += records.at(index).bytes.size() + kUint16Size;
            if (left * kHfsRootLeafSplitHalves >= total) {
                split = index + 1;
                break;
            }
        }
        if (split < 1) {
            split = records.size() / kHfsRootLeafSplitHalves;
        }
        return std::max(1, std::min(split, static_cast<int>(records.size()) - 1));
    }


    // ---- Unified HFS+ catalog tree mutation engine (one- and two-level trees) ----

    [[nodiscard]] static qsizetype catalogLeafUsedBytes(
        const QVector<HfsRawCatalogRecord>& records) {
        qsizetype total = kBTreeNodeDescriptorBytes;
        for (const auto& record : records) {
            total += record.bytes.size();
        }
        // Descriptor + every record's bytes + one record-offset slot per record
        // plus the trailing free-space offset slot.
        return total + ((records.size() + 1) * kUint16Size);
    }

    [[nodiscard]] bool catalogLeafRecordsFit(const QVector<HfsRawCatalogRecord>& records) const {
        return records.size() <= std::numeric_limits<uint16_t>::max() &&
               catalogLeafUsedBytes(records) <= static_cast<qsizetype>(m_catalog.node_size);
    }

    // A leaf whose used bytes fall below half the node is a merge candidate. The
    // half-full floor sits a full band below the overflow split threshold, so a
    // leaf that was just split (~half full) is not immediately re-merged: this
    // hysteresis keeps create/delete churn from thrashing between split and
    // merge at a key boundary.
    [[nodiscard]] bool catalogLeafUnderfull(const QVector<HfsRawCatalogRecord>& records) const {
        return catalogLeafUsedBytes(records) * 2 < static_cast<qsizetype>(m_catalog.node_size);
    }

    [[nodiscard]] std::optional<QVector<QPair<QByteArray, uint32_t>>> parseCatalogIndexEntries(
        const QByteArray& node, QStringList* blockers) {
        const uint16_t num_records = be16(node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(node, num_records);
        if (!offsets.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        QVector<QPair<QByteArray, uint32_t>> entries;
        entries.reserve(offsets->size());
        for (int index = 0; index < offsets->size(); ++index) {
            const qsizetype start = offsets->at(index);
            const qsizetype end = recordEnd(node, *offsets, index);
            const uint16_t key_length = be16(node, start);
            qsizetype key_total = kUint16Size + key_length;
            if ((key_total % kHfsRecordAlignmentBytes) != 0) {
                ++key_total;
            }
            if (end <= start || !hasBytes(node, start + key_total, kUint32Size)) {
                blockers->append(QStringLiteral("Invalid HFS+ catalog index record"));
                return std::nullopt;
            }
            entries.append({node.mid(start, key_total), be32(node, start + key_total)});
        }
        return entries;
    }

    [[nodiscard]] bool loadCatalogModelLeaf(uint32_t nodeNumber,
                                            HfsCatalogTreeModel* model,
                                            QStringList* blockers) {
        const auto node = readCatalogNode(nodeNumber);
        if (!node.has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        if (static_cast<int8_t>(node->at(kBTreeKindOffset)) != kBTreeLeafNode ||
            static_cast<uint8_t>(node->at(kBTreeHeightOffset)) != kHfsLeafNodeHeight) {
            blockers->append(QStringLiteral("Invalid HFS+ catalog leaf node"));
            return false;
        }
        const auto records = rawCatalogRecordsFromLeaf(*node, nodeNumber);
        if (!records.has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        if (!headerMapBitSet(model->header, nodeNumber)) {
            blockers->append(QStringLiteral(
                "HFS+ catalog B-tree node map is inconsistent with allocated nodes"));
            return false;
        }
        model->leaves.append(HfsCatalogWorkingLeaf{.node_number = nodeNumber, .records = *records});
        return true;
    }

    [[nodiscard]] bool validateCatalogModelMap(const HfsCatalogTreeModel& model,
                                               QStringList* blockers) const {
        // Node-map bit capacity now includes any continuation map nodes loaded off the header
        // (arbitrary-width trees). A node count exceeding even that is a genuine inconsistency.
        const uint64_t map_capacity_bits = headerMapCapacityBits(model.header);
        if (static_cast<uint64_t>(m_catalog.total_nodes) > map_capacity_bits) {
            blockers->append(QStringLiteral(
                "HFS+ catalog B-tree node map is larger than the header and map-node bitmaps"));
            return false;
        }
        if (!headerMapBitSet(model.header, 0) ||
            !headerMapBitSet(model.header, m_catalog.root_node)) {
            blockers->append(QStringLiteral(
                "HFS+ catalog B-tree node map is inconsistent with allocated nodes"));
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<QVector<QPair<QByteArray, uint32_t>>>
    readCatalogIndexEntriesChecked(uint32_t nodeNumber,
                                   uint8_t expected_height,
                                   const HfsCatalogTreeModel& model,
                                   QStringList* blockers) {
        const auto index_node = readCatalogNode(nodeNumber);
        if (!index_node.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (static_cast<int8_t>(index_node->at(kBTreeKindOffset)) != kBTreeIndexNode ||
            static_cast<uint8_t>(index_node->at(kBTreeHeightOffset)) != expected_height) {
            blockers->append(QStringLiteral("Invalid HFS+ catalog index node"));
            return std::nullopt;
        }
        if (!headerMapBitSet(model.header, nodeNumber)) {
            blockers->append(QStringLiteral(
                "HFS+ catalog B-tree node map is inconsistent with allocated nodes"));
            return std::nullopt;
        }
        auto entries = parseCatalogIndexEntries(*index_node, blockers);
        if (entries.has_value() && entries->isEmpty()) {
            blockers->append(QStringLiteral("Invalid HFS+ catalog index node"));
            return std::nullopt;
        }
        return entries;
    }

    [[nodiscard]] bool loadCatalogModelIndexLevel(uint32_t nodeNumber,
                                                  uint8_t expected_height,
                                                  HfsCatalogTreeModel* model,
                                                  QStringList* blockers) {
        const auto entries =
            readCatalogIndexEntriesChecked(nodeNumber, expected_height, *model, blockers);
        if (!entries.has_value()) {
            return false;
        }
        model->old_index_nodes.append(nodeNumber);
        for (const auto& entry : *entries) {
            if (model->leaves.size() > kHfsMaxMutationLeaves) {
                blockers->append(
                    QStringLiteral("HFS+ catalog mutation supports at most %1 leaf nodes")
                        .arg(kHfsMaxMutationLeaves));
                return false;
            }
            const bool child_ok = expected_height == kHfsRootIndexNodeHeight
                                      ? loadCatalogModelLeaf(entry.second, model, blockers)
                                      : loadCatalogModelIndexLevel(
                                            entry.second, expected_height - 1, model, blockers);
            if (!child_ok) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] std::optional<HfsCatalogTreeModel> loadCatalogTreeForMutation(
        QStringList* blockers) {
        if (m_catalog.tree_depth == 0 || m_catalog.tree_depth > kHfsMaxMutationTreeDepth) {
            blockers->append(
                QStringLiteral("HFS+ catalog mutation supports B-trees up to %1 levels deep")
                    .arg(kHfsMaxMutationTreeDepth));
            return std::nullopt;
        }
        auto header = loadCatalogHeaderNodeForMutation(blockers);
        if (!header.has_value()) {
            return std::nullopt;
        }
        HfsCatalogTreeModel model;
        model.header = *header;
        model.working_free_nodes = static_cast<int>(m_catalog.free_nodes);
        if (!validateCatalogModelMap(model, blockers)) {
            return std::nullopt;
        }
        if (!loadCatalogModelLevels(&model, blockers)) {
            return std::nullopt;
        }
        return model;
    }

    [[nodiscard]] bool loadCatalogModelLevels(HfsCatalogTreeModel* model, QStringList* blockers) {
        if (m_catalog.tree_depth == 1) {
            if (m_catalog.root_node != m_catalog.first_leaf_node ||
                m_catalog.first_leaf_node != m_catalog.last_leaf_node) {
                blockers->append(QStringLiteral("Invalid HFS+ catalog B-tree geometry"));
                return false;
            }
            return loadCatalogModelLeaf(m_catalog.root_node, model, blockers);
        }
        if (!loadCatalogModelIndexLevel(
                m_catalog.root_node, static_cast<uint8_t>(m_catalog.tree_depth), model, blockers)) {
            return false;
        }
        if (model->leaves.isEmpty() || model->leaves.size() > kHfsMaxMutationLeaves ||
            model->leaves.first().node_number != m_catalog.first_leaf_node ||
            model->leaves.last().node_number != m_catalog.last_leaf_node) {
            blockers->append(QStringLiteral("Invalid HFS+ catalog B-tree geometry"));
            return false;
        }
        return true;
    }

    [[nodiscard]] static QVector<HfsRawCatalogRecord> flattenedCatalogModelRecords(
        const HfsCatalogTreeModel& model) {
        QVector<HfsRawCatalogRecord> records;
        for (const auto& leaf : model.leaves) {
            records.append(leaf.records);
        }
        return records;
    }

    [[nodiscard]] int catalogModelLeafForKey(const HfsCatalogTreeModel& model,
                                             uint32_t parentId,
                                             const QString& name) const {
        int target = 0;
        for (int index = 1; index < model.leaves.size(); ++index) {
            const auto& records = model.leaves.at(index).records;
            if (records.isEmpty()) {
                continue;
            }
            if (compareCatalogKeys(records.first().parent_id,
                                   records.first().name,
                                   parentId,
                                   name,
                                   m_catalog.key_compare_type) <= 0) {
                target = index;
            }
        }
        return target;
    }

    [[nodiscard]] int catalogModelLeafContainingKey(const HfsCatalogTreeModel& model,
                                                    uint32_t parentId,
                                                    const QString& name) const {
        for (int index = 0; index < model.leaves.size(); ++index) {
            if (findRawCatalogRecord(model.leaves.at(index).records, parentId, name) >= 0) {
                return index;
            }
        }
        return -1;
    }

    struct HfsCatalogKeyRemoval {
        uint32_t parent_id{0};
        QString name;
        bool required{false};
    };

    [[nodiscard]] bool removeCatalogModelKey(HfsCatalogTreeModel* model,
                                             const HfsCatalogKeyRemoval& removal,
                                             int* removed_count,
                                             QStringList* warnings,
                                             QStringList* blockers) const {
        const int leafIndex =
            catalogModelLeafContainingKey(*model, removal.parent_id, removal.name);
        if (leafIndex < 0) {
            if (removal.required) {
                blockers->append(QStringLiteral("HFS+ catalog record for delete was not found"));
                return false;
            }
            warnings->append(QStringLiteral("HFS+ file thread record was not present"));
            return true;
        }
        auto& leaf = (*model).leaves[leafIndex];
        const int record_index =
            findRawCatalogRecord(leaf.records, removal.parent_id, removal.name);
        leaf.records.removeAt(record_index);
        leaf.dirty = true;
        ++(*removed_count);
        return true;
    }

    void applyCatalogModelValence(HfsCatalogTreeModel* model,
                                  const HfsCatalogValenceUpdate& update,
                                  QStringList* warnings) const {
        for (auto& leaf : model->leaves) {
            for (const auto& record : leaf.records) {
                if (record.record_type == kHfsCatalogFolderRecord &&
                    record.catalog_id == update.folder_id) {
                    QStringList local_warnings;
                    updateParentFolderValence(
                        &leaf.records, update.folder_id, update.delta, &local_warnings);
                    warnings->append(local_warnings);
                    leaf.dirty = true;
                    return;
                }
            }
        }
        warnings->append(
            QStringLiteral("HFS+ parent folder record was not present for valence update"));
    }

    static void applyCatalogModelTokenRemovals(HfsCatalogTreeModel* model,
                                               const QSet<QString>& removalTokens,
                                               int* removed_count) {
        for (auto& leaf : model->leaves) {
            for (int index = leaf.records.size() - 1; index >= 0; --index) {
                const auto& record = leaf.records.at(index);
                if (removalTokens.contains(catalogKeyToken(record.parent_id, record.name))) {
                    leaf.records.removeAt(index);
                    leaf.dirty = true;
                    ++(*removed_count);
                }
            }
        }
    }

    [[nodiscard]] bool applyCatalogModelReplacements(
        HfsCatalogTreeModel* model,
        const QVector<HfsRawCatalogRecord>& replacements,
        QStringList* blockers) const {
        for (const auto& replacement : replacements) {
            const int leafIndex =
                catalogModelLeafContainingKey(*model, replacement.parent_id, replacement.name);
            if (leafIndex < 0) {
                blockers->append(QStringLiteral("HFS+ catalog record for update was not found"));
                return false;
            }
            auto& leaf = (*model).leaves[leafIndex];
            const int recordIndex =
                findRawCatalogRecord(leaf.records, replacement.parent_id, replacement.name);
            leaf.records[recordIndex] = replacement;
            leaf.dirty = true;
        }
        return true;
    }

    [[nodiscard]] bool applyCatalogModelInsertions(HfsCatalogTreeModel* model,
                                                   const QVector<HfsRawCatalogRecord>& insertions,
                                                   QStringList* blockers) const {
        for (const auto& insertion : insertions) {
            if (catalogModelLeafContainingKey(*model, insertion.parent_id, insertion.name) >= 0) {
                blockers->append(QStringLiteral("HFS+ catalog entry already exists"));
                return false;
            }
            const int leafIndex =
                catalogModelLeafForKey(*model, insertion.parent_id, insertion.name);
            auto& leaf = (*model).leaves[leafIndex];
            leaf.records.append(insertion);
            sortRawCatalogRecords(&leaf.records);
            leaf.dirty = true;
        }
        return true;
    }

    [[nodiscard]] bool applyCatalogEditToModel(HfsCatalogTreeModel* model,
                                               const HfsCatalogTreeEdit& edit,
                                               int* removed_count,
                                               QStringList* warnings,
                                               QStringList* blockers) const {
        for (const auto& removal : edit.removals) {
            if (!removeCatalogModelKey(
                    model,
                    {.parent_id = removal.first, .name = removal.second, .required = true},
                    removed_count,
                    warnings,
                    blockers)) {
                return false;
            }
        }
        for (const auto& removal : edit.optional_removals) {
            if (!removeCatalogModelKey(
                    model,
                    {.parent_id = removal.first, .name = removal.second, .required = false},
                    removed_count,
                    warnings,
                    blockers)) {
                return false;
            }
        }
        applyCatalogModelTokenRemovals(model, edit.removal_tokens, removed_count);
        if (!applyCatalogModelReplacements(model, edit.replacements, blockers)) {
            return false;
        }
        for (const auto& update : edit.valence_updates) {
            // An absent parent record remains a warning: normal creates can update a parent that
            // is outside the scanned leaf set.
            applyCatalogModelValence(model, update, warnings);
        }
        return applyCatalogModelInsertions(model, edit.insertions, blockers);
    }

    [[nodiscard]] std::optional<uint32_t> allocateCatalogModelNode(HfsCatalogTreeModel* model,
                                                                   QStringList* blockers) const {
        if (model->working_free_nodes < 1) {
            blockers->append(
                QStringLiteral("HFS+ catalog B-tree does not have enough free nodes for a split"));
            return std::nullopt;
        }
        for (uint32_t nodeNumber = 1; nodeNumber < m_catalog.total_nodes; ++nodeNumber) {
            if (!headerMapBitSet(model->header, nodeNumber) &&
                !model->freed_nodes.contains(nodeNumber)) {
                writeHeaderMapBit(&model->header, nodeNumber, true);
                --model->working_free_nodes;
                return nodeNumber;
            }
        }
        // Nodes freed within this mutation are reserved until the post-commit
        // erase, so a nonzero counter can still mean no node is available.
        blockers->append(
            model->freed_nodes.isEmpty()
                ? QStringLiteral(
                      "HFS+ catalog B-tree node map is inconsistent with the free-node counter")
                : QStringLiteral(
                      "HFS+ catalog B-tree does not have enough free nodes for this mutation"));
        return std::nullopt;
    }

    static void freeCatalogModelNode(HfsCatalogTreeModel* model, uint32_t nodeNumber) {
        writeHeaderMapBit(&model->header, nodeNumber, false);
        ++model->working_free_nodes;
        model->freed_nodes.append(nodeNumber);
    }

    // Reclaims a working leaf's node. A node allocated earlier in this same
    // mutation (is_new) was never written to the live tree, so its map bit is
    // simply cleared; an existing on-disk node is queued for the post-commit
    // erase by freeCatalogModelNode.
    static void freeWorkingLeafNode(HfsCatalogTreeModel* model, const HfsCatalogWorkingLeaf& leaf) {
        if (leaf.is_new) {
            writeHeaderMapBit(&model->header, leaf.node_number, false);
            ++model->working_free_nodes;
        } else {
            freeCatalogModelNode(model, leaf.node_number);
        }
    }

    // Delete-side rebalance: coalesces adjacent leaves when one is underfull and
    // their records fit a single node, then frees the absorbed node. Records in
    // the left leaf all sort before the right leaf's, so concatenation stays
    // ordered. The whole leaf set is rewritten with fresh sibling links and the
    // index is rebuilt bottom-up afterwards, so merging here also lets the tree
    // shrink in depth as heavy deletes empty it out.
    void mergeUnderfullCatalogLeaves(HfsCatalogTreeModel* model) const {
        for (int index = 0; index + 1 < model->leaves.size();) {
            const auto& left = model->leaves.at(index);
            const auto& right = model->leaves.at(index + 1);
            QVector<HfsRawCatalogRecord> combined = left.records;
            combined.append(right.records);
            const bool either_underfull = catalogLeafUnderfull(left.records) ||
                                          catalogLeafUnderfull(right.records);
            if (!either_underfull || !catalogLeafRecordsFit(combined)) {
                ++index;
                continue;
            }
            model->leaves[index].records = combined;
            model->leaves[index].dirty = true;
            freeWorkingLeafNode(model, right);
            model->leaves.removeAt(index + 1);
            // Stay on the merged leaf so it can keep absorbing further siblings.
        }
    }

    [[nodiscard]] bool splitCatalogModelLeaf(HfsCatalogTreeModel* model,
                                             int leafIndex,
                                             QStringList* blockers) const {
        auto& leaf = (*model).leaves[leafIndex];
        if (model->old_index_nodes.isEmpty() && !leaf.is_new) {
            // Splitting the depth-1 root leaf: move the surviving left half to a
            // fresh node so the old root leaf stays intact until the header-node
            // commit write switches the tree to the new root index node.
            if ((m_catalog.attributes_mask & kBTreeBigKeysMask) == 0 ||
                (m_catalog.attributes_mask & kBTreeVariableIndexKeysMask) == 0) {
                blockers->append(QStringLiteral(
                    "HFS+ catalog B-tree split requires big keys and variable-length index keys"));
                return false;
            }
            const auto new_left = allocateCatalogModelNode(model, blockers);
            if (!new_left.has_value()) {
                return false;
            }
            freeCatalogModelNode(model, leaf.node_number);
            leaf.node_number = *new_left;
            leaf.is_new = true;
        }
        const auto splitIndex = catalogRootLeafSplitIndex(leaf.records, blockers);
        if (!splitIndex.has_value()) {
            return false;
        }
        const auto right_node = allocateCatalogModelNode(model, blockers);
        if (!right_node.has_value()) {
            return false;
        }
        HfsCatalogWorkingLeaf right;
        right.node_number = *right_node;
        right.records = leaf.records.mid(*splitIndex);
        right.dirty = true;
        right.is_new = true;
        (*model).leaves[leafIndex].records = (*model).leaves[leafIndex].records.mid(0, *splitIndex);
        (*model).leaves[leafIndex].dirty = true;
        model->leaves.insert(leafIndex + 1, right);
        return true;
    }

    [[nodiscard]] bool rebalanceCatalogModel(HfsCatalogTreeModel* model,
                                             QStringList* blockers) const {
        for (int index = 0; index < model->leaves.size(); ++index) {
            int guard = 0;
            while (!catalogLeafRecordsFit(model->leaves.at(index).records)) {
                if (++guard > kHfsMaxMutationLeaves) {
                    blockers->append(QStringLiteral("HFS+ catalog leaf split limit reached"));
                    return false;
                }
                if (!splitCatalogModelLeaf(model, index, blockers)) {
                    return false;
                }
            }
        }
        for (int index = model->leaves.size() - 1; index >= 0; --index) {
            if (!model->leaves.at(index).records.isEmpty()) {
                continue;
            }
            if (model->leaves.size() == 1) {
                // A one-level catalog keeps its (now empty) root leaf in place.
                break;
            }
            freeWorkingLeafNode(model, model->leaves.at(index));
            model->leaves.removeAt(index);
        }
        mergeUnderfullCatalogLeaves(model);
        if (model->leaves.size() > kHfsMaxMutationLeaves) {
            blockers->append(QStringLiteral("HFS+ catalog mutation supports at most %1 leaf nodes")
                                 .arg(kHfsMaxMutationLeaves));
            return false;
        }
        return true;
    }

    struct HfsCatalogTreeShape {
        uint32_t root_node{0};
        uint16_t tree_depth{1};
    };

    [[nodiscard]] bool emitCatalogLeafWrites(HfsCatalogTreeModel* model,
                                             HfsCatalogTreeMutation* mutation,
                                             QStringList* blockers) const {
        for (int index = 0; index < model->leaves.size(); ++index) {
            auto& leaf = (*model).leaves[index];
            const uint32_t forward =
                index + 1 < model->leaves.size() ? model->leaves.at(index + 1).node_number : 0;
            const uint32_t backward = index > 0 ? model->leaves.at(index - 1).node_number : 0;
            const auto bytes = buildCatalogLeafNodeBytes(forward, backward, leaf.records);
            if (!bytes.has_value()) {
                blockers->append(QStringLiteral("HFS+ catalog leaf rebuild failed"));
                return false;
            }
            // Sibling links can change even on untouched leaves, so every leaf in
            // the working model is rewritten.
            if (leaf.is_new) {
                mutation->orphan_writes.append(
                    HfsBTreeNodeWrite{.node_number = leaf.node_number, .bytes = *bytes});
            } else {
                mutation->commit_writes.append(
                    HfsBTreeNodeWrite{.node_number = leaf.node_number, .bytes = *bytes});
            }
        }
        return true;
    }

    // Packs one level of (key, child) entries into as few index nodes as fit,
    // appending each new node as an orphan write (new index nodes are never
    // referenced by the old tree, so they are safe to write before commit).
    [[nodiscard]] std::optional<QVector<QPair<QByteArray, uint32_t>>> emitCatalogIndexLevel(
        HfsCatalogTreeModel* model,
        const QVector<QPair<QByteArray, uint32_t>>& entries,
        uint8_t height,
        HfsCatalogTreeMutation* mutation,
        QStringList* blockers) const {
        QVector<QPair<QByteArray, uint32_t>> parents;
        QVector<HfsBTreeNodeWrite> levelWrites;
        int cursor = 0;
        while (cursor < entries.size()) {
            // Reserve the descriptor plus one trailing free-space offset slot;
            // each entry costs its key, a child pointer, and an offset slot.
            qsizetype used_bytes = kBTreeNodeDescriptorBytes + kUint16Size;
            int count = 0;
            while (cursor + count < entries.size()) {
                const auto& entry = entries.at(cursor + count);
                const qsizetype entry_bytes = entry.first.size() + kUint32Size + kUint16Size;
                if (count > 0 && used_bytes + entry_bytes > m_catalog.node_size) {
                    break;
                }
                used_bytes += entry_bytes;
                ++count;
            }
            const QVector<QPair<QByteArray, uint32_t>> group = entries.mid(cursor, count);
            const auto indexBytes = buildIndexNodeBytes(
                m_catalog.node_size, group, height, QStringLiteral("catalog"), blockers);
            if (!indexBytes.has_value()) {
                return std::nullopt;
            }
            const auto nodeNumber = allocateCatalogModelNode(model, blockers);
            if (!nodeNumber.has_value()) {
                return std::nullopt;
            }
            levelWrites.append(HfsBTreeNodeWrite{.node_number = *nodeNumber, .bytes = *indexBytes});
            parents.append({group.first().first, *nodeNumber});
            cursor += count;
        }
        // Index nodes within one level form a sibling chain just like leaves.
        for (int index = 0; index < levelWrites.size(); ++index) {
            writeBe32(&levelWrites[index].bytes,
                      kBTreeNodeForwardLinkOffset,
                      index + 1 < levelWrites.size() ? levelWrites.at(index + 1).node_number : 0);
            writeBe32(&levelWrites[index].bytes,
                      kBTreeNodeBackwardLinkOffset,
                      index > 0 ? levelWrites.at(index - 1).node_number : 0);
            mutation->orphan_writes.append(levelWrites.at(index));
        }
        return parents;
    }

    [[nodiscard]] std::optional<HfsCatalogTreeShape> emitCatalogIndexLevels(
        HfsCatalogTreeModel* model, HfsCatalogTreeMutation* mutation, QStringList* blockers) const {
        if ((m_catalog.attributes_mask & kBTreeBigKeysMask) == 0 ||
            (m_catalog.attributes_mask & kBTreeVariableIndexKeysMask) == 0) {
            blockers->append(QStringLiteral(
                "HFS+ catalog B-tree split requires big keys and variable-length index keys"));
            return std::nullopt;
        }
        QVector<QPair<QByteArray, uint32_t>> entries;
        entries.reserve(model->leaves.size());
        for (const auto& leaf : model->leaves) {
            const auto key = rawRecordKeyBytes(leaf.records.first().bytes);
            if (!key.has_value()) {
                blockers->append(QStringLiteral("HFS+ catalog index keys are invalid"));
                return std::nullopt;
            }
            entries.append({*key, leaf.node_number});
        }
        uint8_t height = kHfsRootIndexNodeHeight;
        while (true) {
            if (height > kHfsMaxMutationTreeDepth) {
                blockers->append(
                    QStringLiteral("HFS+ catalog mutation supports B-trees up to %1 levels deep")
                        .arg(kHfsMaxMutationTreeDepth));
                return std::nullopt;
            }
            const auto parents = emitCatalogIndexLevel(model, entries, height, mutation, blockers);
            if (!parents.has_value()) {
                return std::nullopt;
            }
            if (parents->size() == 1) {
                return HfsCatalogTreeShape{
                    .root_node = parents->first().second,
                    .tree_depth = height,
                };
            }
            entries = *parents;
            ++height;
        }
    }

    void composeCatalogTreeHeader(const HfsCatalogTreeModel& model,
                                  const HfsCatalogTreeShape& shape,
                                  HfsCatalogTreeMutation* mutation) {
        const uint32_t new_leaf_records =
            mutation->leaf_record_delta < 0
                ? m_catalog.leaf_records -
                      std::min<uint32_t>(m_catalog.leaf_records,
                                         static_cast<uint32_t>(-mutation->leaf_record_delta))
                : m_catalog.leaf_records + static_cast<uint32_t>(mutation->leaf_record_delta);
        HfsBTreeHeaderNodeContext updatedHeader = model.header;
        const qsizetype header_record = kBTreeHeaderRecordOffset;
        writeBe16(&updatedHeader.node,
                  header_record + kBTreeHeaderTreeDepthOffset,
                  shape.tree_depth);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderRootNodeOffset, shape.root_node);
        writeBe32(&updatedHeader.node,
                  header_record + kBTreeHeaderLeafRecordsOffset,
                  new_leaf_records);
        writeBe32(&updatedHeader.node,
                  header_record + kBTreeHeaderFirstLeafNodeOffset,
                  model.leaves.first().node_number);
        writeBe32(&updatedHeader.node,
                  header_record + kBTreeHeaderLastLeafNodeOffset,
                  model.leaves.last().node_number);
        writeBe32(&updatedHeader.node,
                  header_record + kBTreeHeaderFreeNodesOffset,
                  static_cast<uint32_t>(model.working_free_nodes));
        mutation->header_node = updatedHeader.node;
        appendDirtyMapNodeWrites(model.header, [&](uint32_t nodeNumber, const QByteArray& bytes) {
            mutation->commit_writes.append(
                HfsBTreeNodeWrite{.node_number = nodeNumber, .bytes = bytes});
        });

        mutation->updated_header = m_catalog;
        mutation->updated_header.tree_depth = shape.tree_depth;
        mutation->updated_header.root_node = shape.root_node;
        mutation->updated_header.leaf_records = new_leaf_records;
        mutation->updated_header.first_leaf_node = model.leaves.first().node_number;
        mutation->updated_header.last_leaf_node = model.leaves.last().node_number;
        mutation->updated_header.free_nodes = static_cast<uint32_t>(model.working_free_nodes);
    }

    [[nodiscard]] std::optional<HfsCatalogTreeMutation> emitCatalogTreeMutation(
        HfsCatalogTreeModel* model,
        const HfsCatalogTreeEdit& edit,
        int removed_count,
        QStringList* blockers) {
        HfsCatalogTreeMutation mutation;
        mutation.removed_records = removed_count;
        mutation.leaf_record_delta = static_cast<int>(edit.insertions.size()) - removed_count;

        // Index levels are rebuilt from scratch on every mutation: the old
        // index nodes stay intact until the header-node commit write switches
        // the root, then are erased post-commit.
        for (uint32_t oldIndexNode : model->old_index_nodes) {
            freeCatalogModelNode(model, oldIndexNode);
        }
        if (!emitCatalogLeafWrites(model, &mutation, blockers)) {
            return std::nullopt;
        }
        HfsCatalogTreeShape shape{.root_node = model->leaves.first().node_number, .tree_depth = 1};
        if (model->leaves.size() > 1) {
            const auto index_shape = emitCatalogIndexLevels(model, &mutation, blockers);
            if (!index_shape.has_value()) {
                return std::nullopt;
            }
            shape = *index_shape;
        }
        for (const uint32_t freed : model->freed_nodes) {
            mutation.post_commit_writes.append(HfsBTreeNodeWrite{
                .node_number = freed,
                .bytes = QByteArray(m_catalog.node_size, '\0'),
            });
        }
        composeCatalogTreeHeader(*model, shape, &mutation);

        const int read_back_leaf =
            edit.read_back_name.isEmpty() && edit.read_back_parent_id == 0
                ? 0
                : catalogModelLeafForKey(*model, edit.read_back_parent_id, edit.read_back_name);
        mutation.insert_node_number = model->leaves.at(read_back_leaf).node_number;
        return mutation;
    }

    [[nodiscard]] int catalogModelReadBackLeaf(const HfsCatalogTreeModel& model,
                                               const HfsCatalogTreeEdit& edit) const {
        if (edit.read_back_name.isEmpty() && edit.read_back_parent_id == 0) {
            return 0;
        }
        const int containing =
            catalogModelLeafContainingKey(model, edit.read_back_parent_id, edit.read_back_name);
        if (containing >= 0) {
            return containing;
        }
        return catalogModelLeafForKey(model, edit.read_back_parent_id, edit.read_back_name);
    }

    [[nodiscard]] std::optional<HfsCatalogTreeMutation> finishCatalogTreeMutation(
        HfsCatalogTreeModel* model,
        const HfsCatalogTreeEdit& edit,
        QStringList* blockers,
        QStringList* warnings) {
        const uint32_t before_node =
            model->leaves.at(catalogModelReadBackLeaf(*model, edit)).node_number;
        QByteArray beforeBytes;
        const auto before_read = readCatalogNode(before_node);
        if (before_read.has_value()) {
            beforeBytes = *before_read;
        }
        int removed_count = 0;
        if (!applyCatalogEditToModel(model, edit, &removed_count, warnings, blockers)) {
            return std::nullopt;
        }
        if (!rebalanceCatalogModel(model, blockers)) {
            return std::nullopt;
        }
        auto mutation = emitCatalogTreeMutation(model, edit, removed_count, blockers);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        mutation->before_leaf_bytes = beforeBytes;
        mutation->before_leaf_node = before_node;
        if (m_catalog.tree_depth == 1 &&
            mutation->updated_header.tree_depth == kHfsRootLeafSplitTreeDepth) {
            warnings->append(QStringLiteral(
                "HFS+ catalog root leaf was split into two leaf nodes with a new index root"));
        }
        return mutation;
    }

    // H-a: special-file B-tree node-pool growth ------------------------------
    struct HfsNodePoolGrowthPlan {
        HfsForkData new_fork;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        QByteArray header_node;
        uint32_t add_blocks{0};
        uint32_t new_total_nodes{0};
        uint32_t new_nodes{0};
        uint64_t old_fork_bytes{0};
    };

    // Identifies one of the three special-file B-trees for generic node-pool
    // growth: its in-memory header + fork, the volume-header fork offset, the
    // reserved CNID, and a label for blockers.
    struct HfsSpecialTreeTarget {
        HfsBTreeHeader* header{nullptr};
        HfsForkData* fork{nullptr};
        qsizetype vh_fork_offset{0};
        uint32_t file_id{0};
        QString label;
    };

    // Writes a special-file (catalog/extents/attributes) fork descriptor back to
    // the on-disk volume header. The caller's syncAlternateVolumeHeader mirrors
    // the change to the alternate header.
    [[nodiscard]] bool writeSpecialFileForkToVolumeHeader(qsizetype forkOffset,
                                                          const HfsForkData& fork,
                                                          QStringList* blockers) {
        uint64_t header_offset = 0;
        if (!checkedAdd(m_volume.volume_offset, kHfsVolumeHeaderOffset, &header_offset)) {
            blockers->append(QStringLiteral("HFS+ volume header offset overflow"));
            return false;
        }
        const auto descriptor = readAt(header_offset + static_cast<uint64_t>(forkOffset),
                                       kHfsForkDataBytes);
        if (!descriptor.has_value() || descriptor->size() != kHfsForkDataBytes) {
            blockers->append(QStringLiteral("HFS+ special-file fork descriptor read failed"));
            return false;
        }
        QByteArray bytes = *descriptor;
        const QByteArray logical = be64Bytes(fork.logical_size);
        bytes.replace(kHfsForkLogicalSizeOffset, logical.size(), logical);
        writeBe32(&bytes, kHfsForkTotalBlocksOffset, fork.total_blocks);
        bytes.replace(kHfsForkExtentsOffset,
                      kHfsExtentsRecordBytes,
                      hfsForkExtentBytes(fork.extents));
        if (!writeTopLevelAt(header_offset + static_cast<uint64_t>(forkOffset),
                             bytes,
                             HfsTopLevelHeader::VolumeHeader,
                             blockers)) {
            blockers->append(QStringLiteral("HFS+ special-file fork descriptor write failed"));
            return false;
        }
        return true;
    }

    // The extents-overflow file cannot describe its own overflow extents (TN1150)
    // - it is permanently capped at the eight volume-header extents. Other special
    // files could spill into the extents tree, but that growth is not implemented.
    [[nodiscard]] static QString specialTreeForkOverflowBlocker(const HfsSpecialTreeTarget& tree) {
        if (tree.file_id == kHfsExtentsFileId) {
            return QStringLiteral(
                "HFS+ extents overflow file fork would need a ninth extent; the "
                "extents file is capped at eight volume-header extents");
        }
        return QStringLiteral(
                   "HFS+ %1 node-pool growth needs an extents-overflow record; not yet "
                   "supported")
            .arg(tree.label);
    }

    // Reads a special-file B-tree's header node (node 0) and loads its continuation
    // map-node chain, so callers see the full node-allocation bitmap capacity.
    [[nodiscard]] std::optional<HfsBTreeHeaderNodeContext> loadSpecialTreeHeaderWithMapChain(
        const HfsSpecialTreeTarget& tree, uint32_t nodeSize, QStringList* blockers) {
        const auto headerNode =
            readForkBytes(*tree.fork, tree.file_id, kHfsDataForkType, 0, nodeSize);
        if (!headerNode.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        auto ctx = parseBTreeHeaderNodeForMutation(*headerNode, tree.label, blockers);
        // The map-node links come from the disk: bound each by the tree's node count and widen
        // the offset (hfsTreeNodeOffset), as readCatalogNode, readExtentsNode and
        // readAttributesNode do. A 32-bit n * nodeSize wraps once a link points 4 GiB into the
        // fork, and growth would then read another node.
        if (ctx.has_value() &&
            !loadHeaderMapNodeChain(
                &*ctx,
                [&](uint32_t n) -> std::optional<QByteArray> {
                    const auto offset = hfsTreeNodeOffset(n, nodeSize, tree.header->total_nodes);
                    if (!offset.has_value()) {
                        m_blockers.append(
                            QStringLiteral("HFS+ %1 node is out of range").arg(tree.label));
                        return std::nullopt;
                    }
                    return readForkBytes(
                        *tree.fork, tree.file_id, kHfsDataForkType, *offset, nodeSize);
                },
                tree.label,
                blockers)) {
            return std::nullopt;
        }
        return ctx;
    }

    // H-a: plans how many allocation blocks to add to a special-file B-tree so it
    // gains at least minNewNodes free nodes, keeping the fork byte size a whole
    // multiple of the node size and staying inside the header node's map record.
    [[nodiscard]] std::optional<HfsNodePoolGrowthPlan> planSpecialTreeNodePoolGrowth(
        const HfsSpecialTreeTarget& tree, uint32_t minNewNodes, QStringList* blockers) {
        const uint32_t nodeSize = tree.header->node_size;
        const uint32_t blockSize = m_volume.block_size;
        if (nodeSize == 0 || blockSize == 0) {
            blockers->append(
                QStringLiteral("HFS+ %1 node-pool growth: invalid geometry").arg(tree.label));
            return std::nullopt;
        }
        // Includes any existing continuation map nodes so growth of a tree that already spans
        // map nodes is permitted up to their combined bitmap size.
        auto header_ctx = loadSpecialTreeHeaderWithMapChain(tree, nodeSize, blockers);
        if (!header_ctx.has_value()) {
            return std::nullopt;
        }
        const uint64_t oldForkBytes = static_cast<uint64_t>(tree.fork->total_blocks) * blockSize;
        uint32_t addBlocks = static_cast<uint32_t>(
            ((static_cast<uint64_t>(minNewNodes) * nodeSize) + blockSize - 1) / blockSize);
        addBlocks = std::max<uint32_t>(addBlocks, 1);
        while (((oldForkBytes + (static_cast<uint64_t>(addBlocks) * blockSize)) % nodeSize) != 0) {
            ++addBlocks;
        }
        const uint64_t newForkBytes = oldForkBytes + static_cast<uint64_t>(addBlocks) * blockSize;
        const uint32_t newTotalNodes = static_cast<uint32_t>(newForkBytes / nodeSize);
        const uint64_t map_capacity_bits = headerMapCapacityBits(*header_ctx);
        if (static_cast<uint64_t>(newTotalNodes) > map_capacity_bits) {
            blockers->append(QStringLiteral("HFS+ %1 node-pool growth past the header and map-node "
                                            "bitmap capacity is not supported")
                                 .arg(tree.label));
            return std::nullopt;
        }
        // Fail closed if the volume header does not even claim enough free blocks:
        // findFreeAllocation Extents scans the bitmap, not this counter, so a header whose
        // freeBlocks understates the bitmap would otherwise let growth proceed and then underflow
        // the counter on commit.
        if (addBlocks > m_volume.free_blocks) {
            blockers->append(QStringLiteral("HFS+ %1 node-pool growth needs %2 but the "
                                            "volume header reports only %3")
                                 .arg(tree.label)
                                 .arg(countOf(addBlocks,
                                              QStringLiteral("free block"),
                                              QStringLiteral("free blocks")))
                                 .arg(m_volume.free_blocks));
            return std::nullopt;
        }
        const auto newExtents = findFreeAllocationExtents(addBlocks, tree.label, blockers);
        if (!newExtents.has_value()) {
            return std::nullopt;
        }
        QVector<HfsExtent> combined = tree.fork->extents;
        appendExtentsCoalesced(&combined, *newExtents);
        if (combined.size() > kHfsExtentCount) {
            blockers->append(specialTreeForkOverflowBlocker(tree));
            return std::nullopt;
        }
        const auto allocationBytes = prepareAllocationBitmapSet(*newExtents, blockers);
        if (!allocationBytes.has_value()) {
            return std::nullopt;
        }
        return HfsNodePoolGrowthPlan{
            .new_fork = HfsForkData{.logical_size = newForkBytes,
                                    .total_blocks = tree.fork->total_blocks + addBlocks,
                                    .extents = combined},
            .allocation_bytes = *allocationBytes,
            .header_node = header_ctx->node,
            .add_blocks = addBlocks,
            .new_total_nodes = newTotalNodes,
            .new_nodes = newTotalNodes - tree.header->total_nodes,
            .old_fork_bytes = oldForkBytes};
    }

    // Commits a planned special-file node-pool growth: zero the new node region,
    // persist the allocation bitmap, volume-header fork descriptor, free-block
    // counter and B-tree header node counts, then update in-memory state.
    [[nodiscard]] bool applySpecialTreeNodePoolGrowth(const HfsNodePoolGrowthPlan& plan,
                                                      const HfsSpecialTreeTarget& tree,
                                                      QStringList* blockers) {
        const QByteArray zeros(
            static_cast<qsizetype>(plan.new_fork.logical_size - plan.old_fork_bytes), '\0');
        if (!writeForkBytes(
                 plan.new_fork, tree.file_id, kHfsDataForkType, plan.old_fork_bytes, zeros)
                 .has_value() ||
            !writeUpdatedAllocationBitmapBytes(plan.allocation_bytes).has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        QByteArray headerNode = plan.header_node;
        writeBe32(&headerNode,
                  kBTreeHeaderRecordOffset + kBTreeHeaderTotalNodesOffset,
                  plan.new_total_nodes);
        writeBe32(&headerNode,
                  kBTreeHeaderRecordOffset + kBTreeHeaderFreeNodesOffset,
                  tree.header->free_nodes + plan.new_nodes);
        if (!writeSpecialFileForkToVolumeHeader(tree.vh_fork_offset, plan.new_fork, blockers) ||
            !writeVolumeHeaderCounter(kHfsFreeBlocksOffset,
                                      m_volume.free_blocks,
                                      -static_cast<int>(plan.add_blocks),
                                      blockers)
                 .has_value() ||
            !writeForkBytes(plan.new_fork, tree.file_id, kHfsDataForkType, 0, headerNode)
                 .has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        *tree.fork = plan.new_fork;
        // writeVolumeHeaderCounter above already wrote m_volume.free_blocks = current - add_blocks
        // (clamped), so a second manual subtraction here double-decremented in memory (and could
        // underflow) -- persisting a free-block count add_blocks too low on the next header write.
        tree.header->total_nodes = plan.new_total_nodes;
        tree.header->free_nodes += plan.new_nodes;
        return true;
    }

    [[nodiscard]] bool ensureSpecialTreeFreeNodes(const HfsSpecialTreeTarget& tree,
                                                  uint32_t needed,
                                                  QStringList* blockers) {
        if (tree.header->free_nodes >= needed) {
            return true;
        }
        const auto plan =
            planSpecialTreeNodePoolGrowth(tree, needed - tree.header->free_nodes, blockers);
        if (!plan.has_value()) {
            return false;
        }
        return applySpecialTreeNodePoolGrowth(*plan, tree, blockers);
    }

    [[nodiscard]] bool ensureCatalogFreeNodes(uint32_t needed, QStringList* blockers) {
        const HfsSpecialTreeTarget tree{
            .header = &m_catalog,
            .fork = &m_volume.catalog_fork,
            .vh_fork_offset = kHfsCatalogForkOffset,
            .file_id = kHfsCatalogFileId,
            .label = QStringLiteral("catalog"),
        };
        return ensureSpecialTreeFreeNodes(tree, needed, blockers);
    }

    [[nodiscard]] bool ensureExtentsFreeNodes(uint32_t needed, QStringList* blockers) {
        const HfsSpecialTreeTarget tree{
            .header = &m_extents,
            .fork = &m_volume.extents_fork,
            .vh_fork_offset = kHfsExtentsForkOffset,
            .file_id = kHfsExtentsFileId,
            .label = QStringLiteral("extents overflow"),
        };
        return ensureSpecialTreeFreeNodes(tree, needed, blockers);
    }

    // The attributes B-tree header is parsed on demand (no persistent member), so
    // growth updates a local header copy + the on-disk header node; the next
    // attributes mutation re-parses the grown header.
    [[nodiscard]] bool ensureAttributesFreeNodes(const HfsBTreeHeader& attributes,
                                                 uint32_t needed,
                                                 QStringList* blockers) {
        if (attributes.free_nodes >= needed) {
            return true;
        }
        HfsBTreeHeader header = attributes;
        const HfsSpecialTreeTarget tree{
            .header = &header,
            .fork = &m_volume.attributes_fork,
            .vh_fork_offset = kHfsAttributesForkOffset,
            .file_id = kHfsAttributesFileId,
            .label = QStringLiteral("attributes"),
        };
        return ensureSpecialTreeFreeNodes(tree, needed, blockers);
    }

    [[nodiscard]] static bool blockersIndicateNodeExhaustion(const QStringList& blockers) {
        for (const auto& blocker : blockers) {
            if (blocker.contains(QStringLiteral("does not have enough free nodes"))) {
                return true;
            }
        }
        return false;
    }

    // H-a/H-b: runs a catalog-mutation "prepare" closure; if it fails purely because
    // the B-tree node pool is exhausted, grows the pool and retries. Building a
    // prepare plan only stages in-memory/idempotent work, so a failed attempt is
    // safe to discard. A mutation rebuilds the whole index level set, so a deep/wide
    // tree needs far more free nodes than a single split path - the free-node target
    // doubles each retry until the prepare fits or the volume cannot grow further.
    // prepareOnce(blockers, warnings) -> optional<Plan>.
    template <typename PrepareOnce>
    [[nodiscard]] auto withCatalogNodePoolGrowth(PrepareOnce prepare_once,
                                                 QStringList* blockers,
                                                 QStringList* warnings)
        -> decltype(prepare_once(blockers, warnings)) {
        const QStringList saved_blockers = m_blockers;
        QStringList attempt;
        QStringList attempt_warnings;
        auto plan = prepare_once(&attempt, &attempt_warnings);
        if (plan.has_value()) {
            warnings->append(attempt_warnings);
            return plan;
        }
        if (!blockersIndicateNodeExhaustion(attempt)) {
            blockers->append(attempt);
            return std::nullopt;
        }
        uint32_t target = m_catalog.free_nodes + static_cast<uint32_t>(m_catalog.tree_depth) +
                          kHfsNodePoolGrowthReserve;
        while (true) {
            m_blockers = saved_blockers;
            if (!ensureCatalogFreeNodes(target, blockers)) {
                return std::nullopt;
            }
            m_blockers = saved_blockers;
            QStringList retry;
            QStringList retry_warnings;
            plan = prepare_once(&retry, &retry_warnings);
            if (plan.has_value()) {
                warnings->append(retry_warnings);
                return plan;
            }
            if (!blockersIndicateNodeExhaustion(retry) || target > kHfsMaxNodePoolGrowthTarget) {
                blockers->append(retry);
                return std::nullopt;
            }
            target *= 2;
        }
    }

    [[nodiscard]] std::optional<HfsCatalogTreeMutation> prepareCatalogTreeMutationOnce(
        const HfsCatalogTreeEdit& edit, QStringList* blockers, QStringList* warnings) {
        auto model = loadCatalogTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        return finishCatalogTreeMutation(&*model, edit, blockers, warnings);
    }

    [[nodiscard]] std::optional<HfsCatalogTreeMutation> prepareCatalogTreeMutation(
        const HfsCatalogTreeEdit& edit, QStringList* blockers, QStringList* warnings) {
        return withCatalogNodePoolGrowth(
            [&](QStringList* attempt_blockers, QStringList* attempt_warnings) {
                return prepareCatalogTreeMutationOnce(edit, attempt_blockers, attempt_warnings);
            },
            blockers,
            warnings);
    }

    [[nodiscard]] std::optional<int> applyCatalogTreeMutation(
        const HfsCatalogTreeMutation& mutation,
        const HfsCatalogCounterUpdate& update,
        QStringList* blockers) {
        int chunks = 0;
        for (const auto& node_write : mutation.orphan_writes) {
            const auto node_chunks = writeCatalogLeafNode(node_write.node_number, node_write.bytes);
            if (!node_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *node_chunks;
        }
        for (const auto& node_write : mutation.commit_writes) {
            const auto node_chunks = writeCatalogLeafNode(node_write.node_number, node_write.bytes);
            if (!node_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *node_chunks;
        }
        const auto header_chunks = writeCatalogLeafNode(0, mutation.header_node);
        if (!header_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        chunks += *header_chunks;
        m_catalog = mutation.updated_header;
        for (const auto& node_write : mutation.post_commit_writes) {
            const auto erase_chunks = writeCatalogLeafNode(node_write.node_number,
                                                           node_write.bytes);
            if (!erase_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *erase_chunks;
        }
        const auto counter_chunks = applyCatalogVolumeCounters(update, blockers);
        if (!counter_chunks.has_value()) {
            return std::nullopt;
        }
        return chunks + *counter_chunks;
    }

    [[nodiscard]] std::optional<int> applyCatalogVolumeCounters(
        const HfsCatalogCounterUpdate& update, QStringList* blockers) {
        int chunks = 0;
        const auto file_count_chunks = writeVolumeHeaderCounter(
            kHfsFileCountOffset, m_volume.file_count, update.file_count_delta, blockers);
        if (!file_count_chunks.has_value()) {
            return std::nullopt;
        }
        chunks += *file_count_chunks;
        if (update.folder_count_delta != 0) {
            const auto folder_count_chunks = writeVolumeHeaderCounter(
                kHfsFolderCountOffset, m_volume.folder_count, update.folder_count_delta, blockers);
            if (!folder_count_chunks.has_value()) {
                return std::nullopt;
            }
            chunks += *folder_count_chunks;
        }
        if (update.next_catalog_id != m_volume.next_catalog_id) {
            const auto next_id_chunks = writeVolumeHeaderU32(kHfsNextCatalogIdOffset,
                                                             update.next_catalog_id);
            if (!next_id_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *next_id_chunks;
        }
        return chunks;
    }

    [[nodiscard]] static int compareOverflowExtentKeys(const HfsOverflowExtentRecord& left,
                                                       const HfsOverflowExtentRecord& right) {
        if (left.file_id != right.file_id) {
            return left.file_id < right.file_id ? -1 : 1;
        }
        if (left.fork_type != right.fork_type) {
            return left.fork_type < right.fork_type ? -1 : 1;
        }
        if (left.start_block != right.start_block) {
            return left.start_block < right.start_block ? -1 : 1;
        }
        return 0;
    }

    [[nodiscard]] static QByteArray overflowExtentKeyBytes(const HfsOverflowExtentRecord& record) {
        QByteArray key(kUint16Size + kHfsExtentsKeyLength, '\0');
        writeBe16(&key, 0, static_cast<uint16_t>(kHfsExtentsKeyLength));
        key[kHfsExtentsKeyForkTypeOffset] = static_cast<char>(record.fork_type);
        writeBe32(&key, kHfsExtentsKeyFileIdOffset, record.file_id);
        writeBe32(&key, kHfsExtentsKeyStartBlockOffset, record.start_block);
        return key;
    }

    [[nodiscard]] static QByteArray overflowExtentRecordBytes(
        const HfsOverflowExtentRecord& record) {
        QByteArray bytes = overflowExtentKeyBytes(record);
        QByteArray payload(kHfsExtentsRecordBytes, '\0');
        const int count = std::min<int>(static_cast<int>(record.extents.size()), kHfsExtentCount);
        for (int index = 0; index < count; ++index) {
            const qsizetype offset = index * kHfsExtentBytes;
            writeBe32(&payload,
                      offset + kHfsExtentStartBlockOffset,
                      record.extents.at(index).start_block);
            writeBe32(&payload,
                      offset + kHfsExtentBlockCountOffset,
                      record.extents.at(index).block_count);
        }
        bytes.append(payload);
        return bytes;
    }

    [[nodiscard]] std::optional<QByteArray> buildExtentsLeafNodeBytes(
        uint32_t forward_link,
        uint32_t backward_link,
        const QVector<HfsOverflowExtentRecord>& records) const {
        QByteArray node(m_extents.node_size, '\0');
        writeBe32(&node, kBTreeNodeForwardLinkOffset, forward_link);
        writeBe32(&node, kBTreeNodeBackwardLinkOffset, backward_link);
        node[kBTreeKindOffset] = static_cast<char>(kBTreeLeafNode);
        node[kBTreeHeightOffset] = static_cast<char>(kHfsLeafNodeHeight);
        writeBe16(&node, kBTreeNumRecordsOffset, static_cast<uint16_t>(records.size()));
        QVector<qsizetype> offsets;
        offsets.reserve(records.size());
        qsizetype cursor = kBTreeNodeDescriptorBytes;
        for (const auto& record : records) {
            if (!appendCatalogRecordToNode(
                    &node, overflowExtentRecordBytes(record), &offsets, &cursor)) {
                return std::nullopt;
            }
        }
        writeCatalogNodeOffsets(&node, offsets, cursor);
        return node;
    }

    // ---- H-d: multi-leaf extents-overflow B-tree mutation engine ----
    // Fixed-size records, so leaf-fit and split are by serialized record bytes,
    // mirroring the catalog tree model (load -> edit -> split/merge -> rebuild
    // index levels bottom-up -> compose header).

    [[nodiscard]] static qsizetype extentsLeafUsedBytes(
        const QVector<HfsOverflowExtentRecord>& records) {
        qsizetype total = kBTreeNodeDescriptorBytes;
        for (const auto& record : records) {
            total += overflowExtentRecordBytes(record).size();
        }
        // Descriptor + every record's bytes + one record-offset slot per record
        // plus the trailing free-space offset slot.
        return total + ((records.size() + 1) * kUint16Size);
    }

    [[nodiscard]] bool extentsLeafRecordsFit(
        const QVector<HfsOverflowExtentRecord>& records) const {
        return records.size() <= std::numeric_limits<uint16_t>::max() &&
               extentsLeafUsedBytes(records) <= static_cast<qsizetype>(m_extents.node_size);
    }

    [[nodiscard]] bool extentsLeafUnderfull(const QVector<HfsOverflowExtentRecord>& records) const {
        return extentsLeafUsedBytes(records) * 2 < static_cast<qsizetype>(m_extents.node_size);
    }

    [[nodiscard]] bool loadExtentsModelLeaf(uint32_t nodeNumber,
                                            HfsExtentsTreeModel* model,
                                            QStringList* blockers) {
        const auto node = readExtentsNode(nodeNumber);
        if (!node.has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        if (static_cast<int8_t>(node->at(kBTreeKindOffset)) != kBTreeLeafNode ||
            static_cast<uint8_t>(node->at(kBTreeHeightOffset)) != kHfsLeafNodeHeight) {
            blockers->append(QStringLiteral("Invalid HFS+ extents overflow leaf node"));
            return false;
        }
        const uint16_t num_records = be16(*node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(*node, num_records);
        if (!offsets.has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        QVector<HfsOverflowExtentRecord> records;
        records.reserve(offsets->size());
        for (int index = 0; index < offsets->size(); ++index) {
            const qsizetype start = offsets->at(index);
            const qsizetype end = recordEnd(*node, *offsets, index);
            if (end <= start || end > node->size()) {
                blockers->append(QStringLiteral("Invalid HFS+ extents overflow record length"));
                return false;
            }
            const auto record = parseOverflowExtentRecord(*node, start, end);
            if (!record.has_value()) {
                blockers->append(
                    QStringLiteral("HFS+ extents overflow mutation requires only supported "
                                   "data/resource records"));
                return false;
            }
            records.append(*record);
        }
        if (!headerMapBitSet(model->header, nodeNumber)) {
            blockers->append(QStringLiteral(
                "HFS+ extents overflow B-tree node map is inconsistent with allocated nodes"));
            return false;
        }
        model->leaves.append(HfsExtentsWorkingLeaf{.node_number = nodeNumber, .records = records});
        return true;
    }

    [[nodiscard]] bool loadExtentsModelChild(uint32_t child_node,
                                             uint8_t parent_height,
                                             HfsExtentsTreeModel* model,
                                             QStringList* blockers) {
        if (model->leaves.size() > kHfsMaxMutationLeaves) {
            blockers->append(
                QStringLiteral("HFS+ extents overflow mutation supports at most %1 leaf nodes")
                    .arg(kHfsMaxMutationLeaves));
            return false;
        }
        return parent_height == kHfsRootIndexNodeHeight
                   ? loadExtentsModelLeaf(child_node, model, blockers)
                   : loadExtentsModelIndexLevel(child_node, parent_height - 1, model, blockers);
    }

    [[nodiscard]] bool loadExtentsModelIndexLevel(uint32_t nodeNumber,
                                                  uint8_t expected_height,
                                                  HfsExtentsTreeModel* model,
                                                  QStringList* blockers) {
        const auto index_node = readExtentsNode(nodeNumber);
        if (!index_node.has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        if (static_cast<int8_t>(index_node->at(kBTreeKindOffset)) != kBTreeIndexNode ||
            static_cast<uint8_t>(index_node->at(kBTreeHeightOffset)) != expected_height) {
            blockers->append(QStringLiteral("Invalid HFS+ extents overflow index node"));
            return false;
        }
        if (!headerMapBitSet(model->header, nodeNumber)) {
            blockers->append(QStringLiteral(
                "HFS+ extents overflow B-tree node map is inconsistent with allocated nodes"));
            return false;
        }
        const auto entries = parseCatalogIndexEntries(*index_node, blockers);
        if (!entries.has_value() || entries->isEmpty()) {
            if (entries.has_value()) {
                blockers->append(QStringLiteral("Invalid HFS+ extents overflow index node"));
            }
            return false;
        }
        model->old_index_nodes.append(nodeNumber);
        for (const auto& entry : *entries) {
            if (!loadExtentsModelChild(entry.second, expected_height, model, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool validateExtentsModelMap(const HfsExtentsTreeModel& model,
                                               QStringList* blockers) const {
        const uint64_t map_capacity_bits = headerMapCapacityBits(model.header);
        if (static_cast<uint64_t>(m_extents.total_nodes) > map_capacity_bits) {
            blockers->append(QStringLiteral(
                "HFS+ extents overflow B-tree node map is larger than the header and map-node "
                "bitmaps"));
            return false;
        }
        if (!headerMapBitSet(model.header, 0)) {
            blockers->append(QStringLiteral(
                "HFS+ extents overflow B-tree node map is inconsistent with allocated nodes"));
            return false;
        }
        return true;
    }

    [[nodiscard]] bool loadExtentsDepthOneLeaf(HfsExtentsTreeModel* model, QStringList* blockers) {
        if (m_extents.root_node != m_extents.first_leaf_node ||
            m_extents.first_leaf_node != m_extents.last_leaf_node) {
            blockers->append(QStringLiteral("Invalid HFS+ extents overflow B-tree geometry"));
            return false;
        }
        return loadExtentsModelLeaf(m_extents.root_node, model, blockers);
    }

    [[nodiscard]] bool loadExtentsDeepLevels(HfsExtentsTreeModel* model, QStringList* blockers) {
        if (!loadExtentsModelIndexLevel(
                m_extents.root_node, static_cast<uint8_t>(m_extents.tree_depth), model, blockers)) {
            return false;
        }
        if (model->leaves.isEmpty() || model->leaves.size() > kHfsMaxMutationLeaves ||
            model->leaves.first().node_number != m_extents.first_leaf_node ||
            model->leaves.last().node_number != m_extents.last_leaf_node) {
            blockers->append(QStringLiteral("Invalid HFS+ extents overflow B-tree geometry"));
            return false;
        }
        return true;
    }

    [[nodiscard]] bool loadExtentsModelLevels(HfsExtentsTreeModel* model, QStringList* blockers) {
        // The three header fields must AGREE. OR-ing them into an "empty" verdict treated a header
        // that says tree_depth==0 while a real leaf chain hangs off first_leaf_node
        // (leaf_records>0) as empty -- the mutation then materialized a fresh tree and orphaned
        // every existing overflow-extent record. Only a fully-empty header is empty; any
        // disagreement fails closed.
        const bool all_empty = m_extents.tree_depth == 0 && m_extents.leaf_records == 0 &&
                               m_extents.first_leaf_node == 0;
        if (all_empty) {
            return true;
        }
        if (m_extents.tree_depth == 0 || m_extents.leaf_records == 0 ||
            m_extents.first_leaf_node == 0) {
            blockers->append(
                QStringLiteral("HFS+ extents overflow B-tree header is inconsistent "
                               "(tree_depth, leaf_records and first_leaf_node "
                               "disagree)"));
            return false;
        }
        if (m_extents.tree_depth == 1) {
            return loadExtentsDepthOneLeaf(model, blockers);
        }
        return loadExtentsDeepLevels(model, blockers);
    }

    [[nodiscard]] std::optional<HfsExtentsTreeModel> loadExtentsTreeForMutation(
        QStringList* blockers) {
        if (m_extents.node_size < kMinimumHfsBTreeNodeSize) {
            blockers->append(QStringLiteral("HFS+ extents overflow B-tree header is unavailable"));
            return std::nullopt;
        }
        if (m_extents.tree_depth > kHfsMaxMutationTreeDepth) {
            blockers->append(
                QStringLiteral("HFS+ extents overflow mutation supports B-trees up to %1 levels "
                               "deep")
                    .arg(kHfsMaxMutationTreeDepth));
            return std::nullopt;
        }
        auto header = loadExtentsHeaderNodeForMutation(blockers);
        if (!header.has_value()) {
            return std::nullopt;
        }
        HfsExtentsTreeModel model;
        model.header = *header;
        model.working_free_nodes = static_cast<int>(m_extents.free_nodes);
        if (!validateExtentsModelMap(model, blockers)) {
            return std::nullopt;
        }
        if (!loadExtentsModelLevels(&model, blockers)) {
            return std::nullopt;
        }
        return model;
    }

    [[nodiscard]] static int extentsModelLeafForKey(const HfsExtentsTreeModel& model,
                                                    const HfsOverflowExtentRecord& key) {
        int target = 0;
        for (int index = 1; index < model.leaves.size(); ++index) {
            const auto& records = model.leaves.at(index).records;
            if (records.isEmpty()) {
                continue;
            }
            if (compareOverflowExtentKeys(records.first(), key) <= 0) {
                target = index;
            }
        }
        return target;
    }

    [[nodiscard]] static int extentsModelLeafContainingKey(const HfsExtentsTreeModel& model,
                                                           const HfsOverflowExtentRecord& key) {
        for (int index = 0; index < model.leaves.size(); ++index) {
            for (const auto& record : model.leaves.at(index).records) {
                if (compareOverflowExtentKeys(record, key) == 0) {
                    return index;
                }
            }
        }
        return -1;
    }

    [[nodiscard]] std::optional<uint32_t> allocateExtentsModelNode(HfsExtentsTreeModel* model,
                                                                   QStringList* blockers) const {
        if (model->working_free_nodes < 1) {
            blockers->append(QStringLiteral(
                "HFS+ extents overflow B-tree does not have enough free nodes for a split"));
            return std::nullopt;
        }
        for (uint32_t nodeNumber = 1; nodeNumber < m_extents.total_nodes; ++nodeNumber) {
            if (!headerMapBitSet(model->header, nodeNumber) &&
                !model->freed_nodes.contains(nodeNumber)) {
                writeHeaderMapBit(&model->header, nodeNumber, true);
                --model->working_free_nodes;
                return nodeNumber;
            }
        }
        blockers->append(
            model->freed_nodes.isEmpty()
                ? QStringLiteral("HFS+ extents overflow B-tree node map is inconsistent with the "
                                 "free-node counter")
                : QStringLiteral("HFS+ extents overflow B-tree does not have enough free nodes for "
                                 "this mutation"));
        return std::nullopt;
    }

    static void freeExtentsModelNode(HfsExtentsTreeModel* model, uint32_t nodeNumber) {
        writeHeaderMapBit(&model->header, nodeNumber, false);
        ++model->working_free_nodes;
        model->freed_nodes.append(nodeNumber);
    }

    static void freeWorkingExtentsLeaf(HfsExtentsTreeModel* model,
                                       const HfsExtentsWorkingLeaf& leaf) {
        if (leaf.is_new) {
            writeHeaderMapBit(&model->header, leaf.node_number, false);
            ++model->working_free_nodes;
        } else {
            freeExtentsModelNode(model, leaf.node_number);
        }
    }

    static void removeExtentsModelForks(HfsExtentsTreeModel* model,
                                        const QVector<QPair<uint32_t, uint8_t>>& remove_forks) {
        for (const auto& removal : remove_forks) {
            for (auto& leaf : model->leaves) {
                leaf.records.erase(
                    std::remove_if(leaf.records.begin(),
                                   leaf.records.end(),
                                   [&removal](const HfsOverflowExtentRecord& record) {
                                       return record.file_id == removal.first &&
                                              record.fork_type == removal.second;
                                   }),
                    leaf.records.end());
            }
        }
    }

    [[nodiscard]] static bool extentsInsertionValid(const HfsOverflowExtentRecord& insertion) {
        return !insertion.extents.isEmpty() && insertion.extents.size() <= kHfsExtentCount &&
               (insertion.fork_type == kHfsDataForkType ||
                insertion.fork_type == kHfsResourceForkType);
    }

    [[nodiscard]] bool applyExtentsModelInsertion(HfsExtentsTreeModel* model,
                                                  const HfsOverflowExtentRecord& insertion,
                                                  QStringList* blockers) const {
        if (!extentsInsertionValid(insertion)) {
            blockers->append(QStringLiteral("HFS+ extents overflow insertion record is invalid"));
            return false;
        }
        if (extentsModelLeafContainingKey(*model, insertion) >= 0) {
            blockers->append(QStringLiteral("HFS+ extents overflow insertion key already exists"));
            return false;
        }
        if (model->leaves.isEmpty()) {
            const auto node = allocateExtentsModelNode(model, blockers);
            if (!node.has_value()) {
                return false;
            }
            model->leaves.append(
                HfsExtentsWorkingLeaf{.node_number = *node, .records = {}, .is_new = true});
        }
        auto& leaf = (*model).leaves[extentsModelLeafForKey(*model, insertion)];
        leaf.records.append(insertion);
        std::sort(leaf.records.begin(),
                  leaf.records.end(),
                  [](const HfsOverflowExtentRecord& left, const HfsOverflowExtentRecord& right) {
                      return compareOverflowExtentKeys(left, right) < 0;
                  });
        return true;
    }

    [[nodiscard]] bool applyExtentsEditToModel(
        HfsExtentsTreeModel* model,
        const QVector<QPair<uint32_t, uint8_t>>& remove_forks,
        const QVector<HfsOverflowExtentRecord>& insertions,
        QStringList* blockers) const {
        removeExtentsModelForks(model, remove_forks);
        for (const auto& insertion : insertions) {
            if (!applyExtentsModelInsertion(model, insertion, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static std::optional<int> extentsRootLeafSplitIndex(
        const QVector<HfsOverflowExtentRecord>& records, QStringList* blockers) {
        if (records.size() < kHfsRootLeafSplitMinimumRecords) {
            blockers->append(
                QStringLiteral("HFS+ extents overflow root-leaf split needs at least two records"));
            return std::nullopt;
        }
        const int split = static_cast<int>(records.size()) / kHfsRootLeafSplitHalves;
        return std::max(1, std::min(split, static_cast<int>(records.size()) - 1));
    }

    [[nodiscard]] bool splitExtentsModelLeaf(HfsExtentsTreeModel* model,
                                             int leafIndex,
                                             QStringList* blockers) const {
        auto& leaf = (*model).leaves[leafIndex];
        if (model->old_index_nodes.isEmpty() && !leaf.is_new) {
            // Splitting the depth-1 root leaf: relocate the surviving half to a
            // fresh node so the old root leaf stays intact until the header-node
            // commit write switches the tree to the new root index node.
            const auto new_left = allocateExtentsModelNode(model, blockers);
            if (!new_left.has_value()) {
                return false;
            }
            freeExtentsModelNode(model, leaf.node_number);
            leaf.node_number = *new_left;
            leaf.is_new = true;
        }
        const auto splitIndex = extentsRootLeafSplitIndex(leaf.records, blockers);
        if (!splitIndex.has_value()) {
            return false;
        }
        const auto right_node = allocateExtentsModelNode(model, blockers);
        if (!right_node.has_value()) {
            return false;
        }
        HfsExtentsWorkingLeaf right;
        right.node_number = *right_node;
        right.records = leaf.records.mid(*splitIndex);
        right.is_new = true;
        (*model).leaves[leafIndex].records = (*model).leaves[leafIndex].records.mid(0, *splitIndex);
        model->leaves.insert(leafIndex + 1, right);
        return true;
    }

    // Coalesces adjacent leaves when one is underfull and their records fit a
    // single node, then frees the absorbed node. Records in the left leaf all
    // sort before the right leaf's, so concatenation stays ordered.
    void mergeUnderfullExtentsLeaves(HfsExtentsTreeModel* model) const {
        for (int index = 0; index + 1 < model->leaves.size();) {
            const auto& left = model->leaves.at(index);
            const auto& right = model->leaves.at(index + 1);
            QVector<HfsOverflowExtentRecord> combined = left.records;
            combined.append(right.records);
            const bool either_underfull = extentsLeafUnderfull(left.records) ||
                                          extentsLeafUnderfull(right.records);
            if (!either_underfull || !extentsLeafRecordsFit(combined)) {
                ++index;
                continue;
            }
            model->leaves[index].records = combined;
            freeWorkingExtentsLeaf(model, right);
            model->leaves.removeAt(index + 1);
        }
    }

    [[nodiscard]] bool rebalanceExtentsModel(HfsExtentsTreeModel* model,
                                             QStringList* blockers) const {
        for (int index = 0; index < model->leaves.size(); ++index) {
            int guard = 0;
            while (!extentsLeafRecordsFit(model->leaves.at(index).records)) {
                if (++guard > kHfsMaxMutationLeaves) {
                    blockers->append(
                        QStringLiteral("HFS+ extents overflow leaf split limit reached"));
                    return false;
                }
                if (!splitExtentsModelLeaf(model, index, blockers)) {
                    return false;
                }
            }
        }
        // The extents tree collapses fully when emptied: drop every empty leaf,
        // including the last one (unlike the catalog tree).
        for (int index = model->leaves.size() - 1; index >= 0; --index) {
            if (model->leaves.at(index).records.isEmpty()) {
                freeWorkingExtentsLeaf(model, model->leaves.at(index));
                model->leaves.removeAt(index);
            }
        }
        mergeUnderfullExtentsLeaves(model);
        if (model->leaves.size() > kHfsMaxMutationLeaves) {
            blockers->append(
                QStringLiteral("HFS+ extents overflow mutation supports at most %1 leaf nodes")
                    .arg(kHfsMaxMutationLeaves));
            return false;
        }
        return true;
    }

    [[nodiscard]] bool emitExtentsLeafWrites(HfsExtentsTreeModel* model,
                                             HfsExtentsTreeMutation* mutation) const {
        for (int index = 0; index < model->leaves.size(); ++index) {
            const auto& leaf = model->leaves.at(index);
            const uint32_t forward =
                index + 1 < model->leaves.size() ? model->leaves.at(index + 1).node_number : 0;
            const uint32_t backward = index > 0 ? model->leaves.at(index - 1).node_number : 0;
            const auto bytes = buildExtentsLeafNodeBytes(forward, backward, leaf.records);
            if (!bytes.has_value()) {
                return false;
            }
            mutation->node_writes.append(
                HfsBTreeNodeWrite{.node_number = leaf.node_number, .bytes = *bytes});
        }
        return true;
    }

    [[nodiscard]] std::optional<QVector<QPair<QByteArray, uint32_t>>> emitExtentsIndexLevel(
        HfsExtentsTreeModel* model,
        const QVector<QPair<QByteArray, uint32_t>>& entries,
        uint8_t height,
        HfsExtentsTreeMutation* mutation,
        QStringList* blockers) const {
        QVector<QPair<QByteArray, uint32_t>> parents;
        QVector<HfsBTreeNodeWrite> levelWrites;
        int cursor = 0;
        while (cursor < entries.size()) {
            qsizetype used_bytes = kBTreeNodeDescriptorBytes + kUint16Size;
            int count = 0;
            while (cursor + count < entries.size()) {
                const auto& entry = entries.at(cursor + count);
                const qsizetype entry_bytes = entry.first.size() + kUint32Size + kUint16Size;
                if (count > 0 && used_bytes + entry_bytes > m_extents.node_size) {
                    break;
                }
                used_bytes += entry_bytes;
                ++count;
            }
            const QVector<QPair<QByteArray, uint32_t>> group = entries.mid(cursor, count);
            const auto indexBytes = buildIndexNodeBytes(
                m_extents.node_size, group, height, QStringLiteral("extents overflow"), blockers);
            if (!indexBytes.has_value()) {
                return std::nullopt;
            }
            const auto nodeNumber = allocateExtentsModelNode(model, blockers);
            if (!nodeNumber.has_value()) {
                return std::nullopt;
            }
            levelWrites.append(HfsBTreeNodeWrite{.node_number = *nodeNumber, .bytes = *indexBytes});
            parents.append({group.first().first, *nodeNumber});
            cursor += count;
        }
        for (int index = 0; index < levelWrites.size(); ++index) {
            writeBe32(&levelWrites[index].bytes,
                      kBTreeNodeForwardLinkOffset,
                      index + 1 < levelWrites.size() ? levelWrites.at(index + 1).node_number : 0);
            writeBe32(&levelWrites[index].bytes,
                      kBTreeNodeBackwardLinkOffset,
                      index > 0 ? levelWrites.at(index - 1).node_number : 0);
            mutation->node_writes.append(levelWrites.at(index));
        }
        return parents;
    }

    [[nodiscard]] std::optional<HfsCatalogTreeShape> emitExtentsIndexLevels(
        HfsExtentsTreeModel* model, HfsExtentsTreeMutation* mutation, QStringList* blockers) const {
        QVector<QPair<QByteArray, uint32_t>> entries;
        entries.reserve(model->leaves.size());
        for (const auto& leaf : model->leaves) {
            entries.append({overflowExtentKeyBytes(leaf.records.first()), leaf.node_number});
        }
        uint8_t height = kHfsRootIndexNodeHeight;
        while (true) {
            if (height > kHfsMaxMutationTreeDepth) {
                blockers->append(
                    QStringLiteral("HFS+ extents overflow mutation supports B-trees up to %1 "
                                   "levels deep")
                        .arg(kHfsMaxMutationTreeDepth));
                return std::nullopt;
            }
            const auto parents = emitExtentsIndexLevel(model, entries, height, mutation, blockers);
            if (!parents.has_value()) {
                return std::nullopt;
            }
            if (parents->size() == 1) {
                return HfsCatalogTreeShape{
                    .root_node = parents->first().second,
                    .tree_depth = height,
                };
            }
            entries = *parents;
            ++height;
        }
    }

    void composeExtentsTreeHeader(const HfsExtentsTreeModel& model,
                                  const HfsCatalogTreeShape& shape,
                                  uint32_t leafRecords,
                                  HfsExtentsTreeMutation* mutation) const {
        const bool empty = model.leaves.isEmpty();
        HfsBTreeHeaderNodeContext updatedHeader = model.header;
        const qsizetype header_record = kBTreeHeaderRecordOffset;
        const uint16_t treeDepth = empty ? 0 : shape.tree_depth;
        const uint32_t rootNode = empty ? 0 : shape.root_node;
        const uint32_t first_leaf = empty ? 0 : model.leaves.first().node_number;
        const uint32_t last_leaf = empty ? 0 : model.leaves.last().node_number;
        writeBe16(&updatedHeader.node, header_record + kBTreeHeaderTreeDepthOffset, treeDepth);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderRootNodeOffset, rootNode);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderLeafRecordsOffset, leafRecords);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderFirstLeafNodeOffset, first_leaf);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderLastLeafNodeOffset, last_leaf);
        writeBe32(&updatedHeader.node,
                  header_record + kBTreeHeaderFreeNodesOffset,
                  static_cast<uint32_t>(model.working_free_nodes));
        mutation->header_node = updatedHeader.node;
        appendDirtyMapNodeWrites(model.header, [&](uint32_t nodeNumber, const QByteArray& bytes) {
            mutation->node_writes.append(
                HfsBTreeNodeWrite{.node_number = nodeNumber, .bytes = bytes});
        });
        mutation->updated_header = m_extents;
        mutation->updated_header.tree_depth = treeDepth;
        mutation->updated_header.root_node = rootNode;
        mutation->updated_header.leaf_records = leafRecords;
        mutation->updated_header.first_leaf_node = first_leaf;
        mutation->updated_header.last_leaf_node = last_leaf;
        mutation->updated_header.free_nodes = static_cast<uint32_t>(model.working_free_nodes);
    }

    [[nodiscard]] std::optional<HfsExtentsTreeMutation> emitExtentsTreeMutation(
        HfsExtentsTreeModel* model, QStringList* blockers) {
        HfsExtentsTreeMutation mutation;
        for (uint32_t oldIndexNode : model->old_index_nodes) {
            freeExtentsModelNode(model, oldIndexNode);
        }
        uint32_t leafRecords = 0;
        for (const auto& leaf : model->leaves) {
            leafRecords += static_cast<uint32_t>(leaf.records.size());
            mutation.final_records.append(leaf.records);
        }
        if (!emitExtentsLeafWrites(model, &mutation)) {
            blockers->append(QStringLiteral("HFS+ extents overflow leaf rebuild failed"));
            return std::nullopt;
        }
        HfsCatalogTreeShape shape{
            .root_node = model->leaves.isEmpty() ? 0 : model->leaves.first().node_number,
            .tree_depth = 1,
        };
        if (model->leaves.size() > 1) {
            const auto index_shape = emitExtentsIndexLevels(model, &mutation, blockers);
            if (!index_shape.has_value()) {
                return std::nullopt;
            }
            shape = *index_shape;
        }
        for (const uint32_t freed : model->freed_nodes) {
            mutation.post_commit_writes.append(HfsBTreeNodeWrite{
                .node_number = freed,
                .bytes = QByteArray(m_extents.node_size, '\0'),
            });
        }
        composeExtentsTreeHeader(*model, shape, leafRecords, &mutation);
        return mutation;
    }

    [[nodiscard]] std::optional<HfsExtentsTreeMutation> prepareExtentsTreeMutation(
        const QVector<QPair<uint32_t, uint8_t>>& remove_forks,
        const QVector<HfsOverflowExtentRecord>& insertions,
        QStringList* blockers) {
        const QStringList saved = m_blockers;
        QStringList first_attempt;
        auto mutation = prepareExtentsTreeMutationOnce(remove_forks, insertions, &first_attempt);
        if (mutation.has_value()) {
            return mutation;
        }
        if (!blockersIndicateNodeExhaustion(first_attempt)) {
            blockers->append(first_attempt);
            return std::nullopt;
        }
        m_blockers = saved;
        if (!ensureExtentsFreeNodes(static_cast<uint32_t>(m_extents.tree_depth) +
                                        kHfsNodePoolGrowthReserve,
                                    blockers)) {
            return std::nullopt;
        }
        return prepareExtentsTreeMutationOnce(remove_forks, insertions, blockers);
    }

    [[nodiscard]] std::optional<HfsExtentsTreeMutation> prepareExtentsTreeMutationOnce(
        const QVector<QPair<uint32_t, uint8_t>>& remove_forks,
        const QVector<HfsOverflowExtentRecord>& insertions,
        QStringList* blockers) {
        auto model = loadExtentsTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        if (!applyExtentsEditToModel(&*model, remove_forks, insertions, blockers)) {
            return std::nullopt;
        }
        if (!rebalanceExtentsModel(&*model, blockers)) {
            return std::nullopt;
        }
        return emitExtentsTreeMutation(&*model, blockers);
    }

    // ---- Bounded HFS+ attributes B-tree insertion (new inline attributes) ----

    struct HfsAttributeRawRecord {
        uint32_t file_id{0};
        QString name;
        // The attribute key's startBlock: 0 for inline/fork-data records, and the
        // cumulative block offset for each kHFSPlusAttrExtents overflow record of a
        // fork-backed attribute. Orders records within one (file_id, name).
        uint32_t start_block{0};
        QByteArray bytes;
    };

    // Mirrors Apple's CompareAttributeKeys: fileID, then attrName (binary Unicode).
    [[nodiscard]] static int compareAttributeRawKeys(uint32_t left_id,
                                                     const QString& left_name,
                                                     uint32_t right_id,
                                                     const QString& right_name) {
        if (left_id != right_id) {
            return left_id < right_id ? -1 : 1;
        }
        return compareCatalogNames(left_name, right_name, kHfsBinaryCompare);
    }

    // Full record order: the attribute key, then startBlock (so a fork-data record
    // at startBlock 0 sorts before its overflow extents records).
    [[nodiscard]] static int compareAttributeRawRecords(const HfsAttributeRawRecord& left,
                                                        const HfsAttributeRawRecord& right) {
        const int by_key =
            compareAttributeRawKeys(left.file_id, left.name, right.file_id, right.name);
        if (by_key != 0) {
            return by_key;
        }
        if (left.start_block != right.start_block) {
            return left.start_block < right.start_block ? -1 : 1;
        }
        return 0;
    }

    // ---- H-f: multi-leaf attributes B-tree mutation engine ----
    // Mirrors the extents-overflow engine (load -> edit -> split/merge -> rebuild
    // index levels bottom-up -> compose header). Records are variable length, so
    // leaf fit/split is by serialized record bytes (like the catalog tree). The
    // engine carries the attributes B-tree header in the model, and reuses the
    // HfsExtentsTreeMutation output type + applyAttributesTreeMutation writer.

    struct HfsAttributesWorkingLeaf {
        uint32_t node_number{0};
        QVector<HfsAttributeRawRecord> records;
        bool is_new{false};
    };

    struct HfsAttributesTreeModel {
        HfsBTreeHeader tree;
        HfsBTreeHeaderNodeContext header;
        QVector<HfsAttributesWorkingLeaf> leaves;
        QVector<uint32_t> old_index_nodes;
        int working_free_nodes{0};
        QVector<uint32_t> freed_nodes;
    };

    struct HfsAttributesTreeEdit {
        // Remove every record for these (file_id, name) attributes (the fork-data
        // record plus any overflow-extents records), then insert these records.
        QVector<QPair<uint32_t, QString>> removals;
        QVector<HfsAttributeRawRecord> insertions;
    };

    [[nodiscard]] static qsizetype attributesLeafUsedBytes(
        const QVector<HfsAttributeRawRecord>& records) {
        qsizetype total = kBTreeNodeDescriptorBytes;
        for (const auto& record : records) {
            total += record.bytes.size();
        }
        return total + ((records.size() + 1) * kUint16Size);
    }

    [[nodiscard]] static bool attributesLeafRecordsFit(
        const HfsBTreeHeader& tree, const QVector<HfsAttributeRawRecord>& records) {
        return records.size() <= std::numeric_limits<uint16_t>::max() &&
               attributesLeafUsedBytes(records) <= static_cast<qsizetype>(tree.node_size);
    }

    [[nodiscard]] static bool attributesLeafUnderfull(
        const HfsBTreeHeader& tree, const QVector<HfsAttributeRawRecord>& records) {
        return attributesLeafUsedBytes(records) * 2 < static_cast<qsizetype>(tree.node_size);
    }

    [[nodiscard]] bool loadAttributesModelLeaf(uint32_t nodeNumber,
                                               HfsAttributesTreeModel* model,
                                               QStringList* blockers) {
        const auto records = loadSingleAttributesLeafRecords(model->tree, nodeNumber, blockers);
        if (!records.has_value()) {
            return false;
        }
        if (!headerMapBitSet(model->header, nodeNumber)) {
            blockers->append(QStringLiteral(
                "HFS+ attributes B-tree node map is inconsistent with allocated nodes"));
            return false;
        }
        model->leaves.append(
            HfsAttributesWorkingLeaf{.node_number = nodeNumber, .records = *records});
        return true;
    }

    [[nodiscard]] bool loadAttributesModelChild(uint32_t child_node,
                                                uint8_t parent_height,
                                                HfsAttributesTreeModel* model,
                                                QStringList* blockers) {
        if (model->leaves.size() > kHfsMaxMutationLeaves) {
            blockers->append(
                QStringLiteral("HFS+ attributes mutation supports at most %1 leaf nodes")
                    .arg(kHfsMaxMutationLeaves));
            return false;
        }
        return parent_height == kHfsRootIndexNodeHeight
                   ? loadAttributesModelLeaf(child_node, model, blockers)
                   : loadAttributesModelIndexLevel(child_node, parent_height - 1, model, blockers);
    }

    [[nodiscard]] bool loadAttributesModelIndexLevel(uint32_t nodeNumber,
                                                     uint8_t expected_height,
                                                     HfsAttributesTreeModel* model,
                                                     QStringList* blockers) {
        const auto index_node = readAttributesNode(model->tree, nodeNumber);
        if (!index_node.has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        if (static_cast<int8_t>(index_node->at(kBTreeKindOffset)) != kBTreeIndexNode ||
            static_cast<uint8_t>(index_node->at(kBTreeHeightOffset)) != expected_height) {
            blockers->append(QStringLiteral("Invalid HFS+ attributes index node"));
            return false;
        }
        if (!headerMapBitSet(model->header, nodeNumber)) {
            blockers->append(QStringLiteral(
                "HFS+ attributes B-tree node map is inconsistent with allocated nodes"));
            return false;
        }
        const auto entries = parseCatalogIndexEntries(*index_node, blockers);
        if (!entries.has_value() || entries->isEmpty()) {
            if (entries.has_value()) {
                blockers->append(QStringLiteral("Invalid HFS+ attributes index node"));
            }
            return false;
        }
        model->old_index_nodes.append(nodeNumber);
        for (const auto& entry : *entries) {
            if (!loadAttributesModelChild(entry.second, expected_height, model, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool loadAttributesDepthOneLeaf(HfsAttributesTreeModel* model,
                                                  QStringList* blockers) {
        const HfsBTreeHeader& tree = model->tree;
        if (tree.root_node != tree.first_leaf_node || tree.first_leaf_node != tree.last_leaf_node) {
            blockers->append(QStringLiteral("Invalid HFS+ attributes B-tree geometry"));
            return false;
        }
        return loadAttributesModelLeaf(tree.root_node, model, blockers);
    }

    [[nodiscard]] bool loadAttributesDeepLevels(HfsAttributesTreeModel* model,
                                                QStringList* blockers) {
        const HfsBTreeHeader& tree = model->tree;
        if (!loadAttributesModelIndexLevel(
                tree.root_node, static_cast<uint8_t>(tree.tree_depth), model, blockers)) {
            return false;
        }
        if (model->leaves.isEmpty() || model->leaves.size() > kHfsMaxMutationLeaves ||
            model->leaves.first().node_number != tree.first_leaf_node ||
            model->leaves.last().node_number != tree.last_leaf_node) {
            blockers->append(QStringLiteral("Invalid HFS+ attributes B-tree geometry"));
            return false;
        }
        return true;
    }

    [[nodiscard]] bool loadAttributesModelLevels(HfsAttributesTreeModel* model,
                                                 QStringList* blockers) {
        const HfsBTreeHeader& tree = model->tree;
        // The three header fields must AGREE. scanAttributeRecords walks the leaf chain from
        // first_leaf_node without consulting tree_depth or leaf_records, so a header that reads
        // empty via tree_depth==0 or leaf_records==0 while first_leaf_node heads a real chain would
        // let the mutation rebuild a fresh tree and orphan every existing xattr. Only a fully-empty
        // header is empty; any disagreement fails closed.
        const bool all_empty = tree.tree_depth == 0 && tree.leaf_records == 0 &&
                               tree.first_leaf_node == 0;
        if (all_empty) {
            return true;
        }
        if (tree.tree_depth == 0 || tree.leaf_records == 0 || tree.first_leaf_node == 0) {
            blockers->append(
                QStringLiteral("HFS+ attributes B-tree header is inconsistent "
                               "(tree_depth, leaf_records and first_leaf_node "
                               "disagree)"));
            return false;
        }
        return tree.tree_depth == 1 ? loadAttributesDepthOneLeaf(model, blockers)
                                    : loadAttributesDeepLevels(model, blockers);
    }

    [[nodiscard]] std::optional<HfsAttributesTreeModel> loadAttributesTreeForMutation(
        const HfsBTreeHeader& tree, QStringList* blockers) {
        if (tree.node_size < kMinimumHfsBTreeNodeSize) {
            blockers->append(QStringLiteral("HFS+ attributes B-tree header is unavailable"));
            return std::nullopt;
        }
        if (tree.tree_depth > kHfsMaxMutationTreeDepth) {
            blockers->append(
                QStringLiteral("HFS+ attributes mutation supports B-trees up to %1 levels deep")
                    .arg(kHfsMaxMutationTreeDepth));
            return std::nullopt;
        }
        auto header = loadAttributesHeaderNodeForMutation(tree, blockers);
        if (!header.has_value()) {
            return std::nullopt;
        }
        HfsAttributesTreeModel model;
        model.tree = tree;
        model.header = *header;
        model.working_free_nodes = static_cast<int>(tree.free_nodes);
        const uint64_t map_capacity_bits = headerMapCapacityBits(model.header);
        if (static_cast<uint64_t>(tree.total_nodes) > map_capacity_bits) {
            blockers->append(QStringLiteral(
                "HFS+ attributes B-tree node map is larger than the header and map-node bitmaps"));
            return std::nullopt;
        }
        if (!headerMapBitSet(model.header, 0)) {
            blockers->append(QStringLiteral(
                "HFS+ attributes B-tree node map is inconsistent with allocated nodes"));
            return std::nullopt;
        }
        if (!loadAttributesModelLevels(&model, blockers)) {
            return std::nullopt;
        }
        return model;
    }

    [[nodiscard]] static int attributesModelLeafForKey(const HfsAttributesTreeModel& model,
                                                       const HfsAttributeRawRecord& key) {
        int target = 0;
        for (int index = 1; index < model.leaves.size(); ++index) {
            const auto& records = model.leaves.at(index).records;
            if (records.isEmpty()) {
                continue;
            }
            if (compareAttributeRawRecords(records.first(), key) <= 0) {
                target = index;
            }
        }
        return target;
    }

    [[nodiscard]] static int attributesModelLeafContainingKey(const HfsAttributesTreeModel& model,
                                                              const HfsAttributeRawRecord& key) {
        for (int index = 0; index < model.leaves.size(); ++index) {
            for (const auto& record : model.leaves.at(index).records) {
                if (compareAttributeRawRecords(record, key) == 0) {
                    return index;
                }
            }
        }
        return -1;
    }

    [[nodiscard]] static std::optional<uint32_t> allocateAttributesModelNode(
        HfsAttributesTreeModel* model, QStringList* blockers) {
        if (model->working_free_nodes < 1) {
            blockers->append(QStringLiteral(
                "HFS+ attributes B-tree does not have enough free nodes for a split"));
            return std::nullopt;
        }
        for (uint32_t nodeNumber = 1; nodeNumber < model->tree.total_nodes; ++nodeNumber) {
            if (!headerMapBitSet(model->header, nodeNumber) &&
                !model->freed_nodes.contains(nodeNumber)) {
                writeHeaderMapBit(&model->header, nodeNumber, true);
                --model->working_free_nodes;
                return nodeNumber;
            }
        }
        // The free-node counter is positive but every unset map bit belongs to a
        // node freed earlier in this same mutation (not reusable until commit), so
        // the rebuild needs more total nodes -- phrased as exhaustion to trigger the
        // node-pool growth retry.
        blockers->append(QStringLiteral(
            "HFS+ attributes B-tree does not have enough free nodes for the rebuild"));
        return std::nullopt;
    }

    static void freeAttributesModelNode(HfsAttributesTreeModel* model, uint32_t nodeNumber) {
        writeHeaderMapBit(&model->header, nodeNumber, false);
        ++model->working_free_nodes;
        model->freed_nodes.append(nodeNumber);
    }

    static void freeWorkingAttributesLeaf(HfsAttributesTreeModel* model,
                                          const HfsAttributesWorkingLeaf& leaf) {
        if (leaf.is_new) {
            writeHeaderMapBit(&model->header, leaf.node_number, false);
            ++model->working_free_nodes;
        } else {
            freeAttributesModelNode(model, leaf.node_number);
        }
    }

    static void removeAttributesModelAttrs(HfsAttributesTreeModel* model,
                                           const QVector<QPair<uint32_t, QString>>& removals) {
        for (const auto& removal : removals) {
            for (auto& leaf : model->leaves) {
                leaf.records.erase(std::remove_if(leaf.records.begin(),
                                                  leaf.records.end(),
                                                  [&removal](const HfsAttributeRawRecord& record) {
                                                      return record.file_id == removal.first &&
                                                             record.name == removal.second;
                                                  }),
                                   leaf.records.end());
            }
        }
    }

    [[nodiscard]] static bool applyAttributesModelInsertion(HfsAttributesTreeModel* model,
                                                            const HfsAttributeRawRecord& insertion,
                                                            QStringList* blockers) {
        if (attributesModelLeafContainingKey(*model, insertion) >= 0) {
            blockers->append(QStringLiteral("HFS+ attribute insertion key already exists"));
            return false;
        }
        if (model->leaves.isEmpty()) {
            const auto node = allocateAttributesModelNode(model, blockers);
            if (!node.has_value()) {
                return false;
            }
            model->leaves.append(
                HfsAttributesWorkingLeaf{.node_number = *node, .records = {}, .is_new = true});
        }
        auto& leaf = (*model).leaves[attributesModelLeafForKey(*model, insertion)];
        leaf.records.append(insertion);
        std::sort(leaf.records.begin(),
                  leaf.records.end(),
                  [](const HfsAttributeRawRecord& left, const HfsAttributeRawRecord& right) {
                      return compareAttributeRawRecords(left, right) < 0;
                  });
        return true;
    }

    [[nodiscard]] static bool applyAttributesEditToModel(HfsAttributesTreeModel* model,
                                                         const HfsAttributesTreeEdit& edit,
                                                         QStringList* blockers) {
        removeAttributesModelAttrs(model, edit.removals);
        for (const auto& insertion : edit.insertions) {
            if (!applyAttributesModelInsertion(model, insertion, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static std::optional<int> attributesRootLeafSplitIndex(
        const QVector<HfsAttributeRawRecord>& records, QStringList* blockers) {
        if (records.size() < kHfsRootLeafSplitMinimumRecords) {
            blockers->append(
                QStringLiteral("HFS+ attributes root-leaf split needs at least two records"));
            return std::nullopt;
        }
        const int split = static_cast<int>(records.size()) / kHfsRootLeafSplitHalves;
        return std::max(1, std::min(split, static_cast<int>(records.size()) - 1));
    }

    [[nodiscard]] static bool splitAttributesModelLeaf(HfsAttributesTreeModel* model,
                                                       int leafIndex,
                                                       QStringList* blockers) {
        auto& leaf = (*model).leaves[leafIndex];
        if (model->old_index_nodes.isEmpty() && !leaf.is_new) {
            const auto new_left = allocateAttributesModelNode(model, blockers);
            if (!new_left.has_value()) {
                return false;
            }
            freeAttributesModelNode(model, leaf.node_number);
            leaf.node_number = *new_left;
            leaf.is_new = true;
        }
        const auto splitIndex = attributesRootLeafSplitIndex(leaf.records, blockers);
        if (!splitIndex.has_value()) {
            return false;
        }
        const auto right_node = allocateAttributesModelNode(model, blockers);
        if (!right_node.has_value()) {
            return false;
        }
        HfsAttributesWorkingLeaf right;
        right.node_number = *right_node;
        right.records = leaf.records.mid(*splitIndex);
        right.is_new = true;
        (*model).leaves[leafIndex].records = (*model).leaves[leafIndex].records.mid(0, *splitIndex);
        model->leaves.insert(leafIndex + 1, right);
        return true;
    }

    static void mergeUnderfullAttributesLeaves(HfsAttributesTreeModel* model) {
        for (int index = 0; index + 1 < model->leaves.size();) {
            const auto& left = model->leaves.at(index);
            const auto& right = model->leaves.at(index + 1);
            QVector<HfsAttributeRawRecord> combined = left.records;
            combined.append(right.records);
            const bool either_underfull = attributesLeafUnderfull(model->tree, left.records) ||
                                          attributesLeafUnderfull(model->tree, right.records);
            if (!either_underfull || !attributesLeafRecordsFit(model->tree, combined)) {
                ++index;
                continue;
            }
            model->leaves[index].records = combined;
            freeWorkingAttributesLeaf(model, right);
            model->leaves.removeAt(index + 1);
        }
    }

    [[nodiscard]] static bool rebalanceAttributesModel(HfsAttributesTreeModel* model,
                                                       QStringList* blockers) {
        for (int index = 0; index < model->leaves.size(); ++index) {
            int guard = 0;
            while (!attributesLeafRecordsFit(model->tree, model->leaves.at(index).records)) {
                if (++guard > kHfsMaxMutationLeaves) {
                    blockers->append(QStringLiteral("HFS+ attributes leaf split limit reached"));
                    return false;
                }
                if (!splitAttributesModelLeaf(model, index, blockers)) {
                    return false;
                }
            }
        }
        for (int index = model->leaves.size() - 1; index >= 0; --index) {
            if (model->leaves.at(index).records.isEmpty()) {
                freeWorkingAttributesLeaf(model, model->leaves.at(index));
                model->leaves.removeAt(index);
            }
        }
        mergeUnderfullAttributesLeaves(model);
        if (model->leaves.size() > kHfsMaxMutationLeaves) {
            blockers->append(
                QStringLiteral("HFS+ attributes mutation supports at most %1 leaf nodes")
                    .arg(kHfsMaxMutationLeaves));
            return false;
        }
        return true;
    }

    [[nodiscard]] static bool emitAttributesLeafWrites(HfsAttributesTreeModel* model,
                                                       HfsExtentsTreeMutation* mutation) {
        for (int index = 0; index < model->leaves.size(); ++index) {
            const auto& leaf = model->leaves.at(index);
            const uint32_t forward =
                index + 1 < model->leaves.size() ? model->leaves.at(index + 1).node_number : 0;
            const uint32_t backward = index > 0 ? model->leaves.at(index - 1).node_number : 0;
            const auto bytes =
                buildAttributesLeafNodeBytes(model->tree, forward, backward, leaf.records);
            if (!bytes.has_value()) {
                return false;
            }
            mutation->node_writes.append(
                HfsBTreeNodeWrite{.node_number = leaf.node_number, .bytes = *bytes});
        }
        return true;
    }

    [[nodiscard]] static std::optional<QVector<QPair<QByteArray, uint32_t>>>
    emitAttributesIndexLevel(HfsAttributesTreeModel* model,
                             const QVector<QPair<QByteArray, uint32_t>>& entries,
                             uint8_t height,
                             HfsExtentsTreeMutation* mutation,
                             QStringList* blockers) {
        QVector<QPair<QByteArray, uint32_t>> parents;
        QVector<HfsBTreeNodeWrite> levelWrites;
        int cursor = 0;
        while (cursor < entries.size()) {
            qsizetype used_bytes = kBTreeNodeDescriptorBytes + kUint16Size;
            int count = 0;
            while (cursor + count < entries.size()) {
                const auto& entry = entries.at(cursor + count);
                const qsizetype entry_bytes = entry.first.size() + kUint32Size + kUint16Size;
                if (count > 0 && used_bytes + entry_bytes > model->tree.node_size) {
                    break;
                }
                used_bytes += entry_bytes;
                ++count;
            }
            const QVector<QPair<QByteArray, uint32_t>> group = entries.mid(cursor, count);
            const auto indexBytes = buildIndexNodeBytes(
                model->tree.node_size, group, height, QStringLiteral("attributes"), blockers);
            if (!indexBytes.has_value()) {
                return std::nullopt;
            }
            const auto nodeNumber = allocateAttributesModelNode(model, blockers);
            if (!nodeNumber.has_value()) {
                return std::nullopt;
            }
            levelWrites.append(HfsBTreeNodeWrite{.node_number = *nodeNumber, .bytes = *indexBytes});
            parents.append({group.first().first, *nodeNumber});
            cursor += count;
        }
        for (int index = 0; index < levelWrites.size(); ++index) {
            writeBe32(&levelWrites[index].bytes,
                      kBTreeNodeForwardLinkOffset,
                      index + 1 < levelWrites.size() ? levelWrites.at(index + 1).node_number : 0);
            writeBe32(&levelWrites[index].bytes,
                      kBTreeNodeBackwardLinkOffset,
                      index > 0 ? levelWrites.at(index - 1).node_number : 0);
            mutation->node_writes.append(levelWrites.at(index));
        }
        return parents;
    }

    [[nodiscard]] static std::optional<HfsCatalogTreeShape> emitAttributesIndexLevels(
        HfsAttributesTreeModel* model, HfsExtentsTreeMutation* mutation, QStringList* blockers) {
        QVector<QPair<QByteArray, uint32_t>> entries;
        entries.reserve(model->leaves.size());
        for (const auto& leaf : model->leaves) {
            const auto key = rawRecordKeyBytes(leaf.records.first().bytes);
            if (!key.has_value()) {
                blockers->append(QStringLiteral("HFS+ attributes index key is invalid"));
                return std::nullopt;
            }
            entries.append({*key, leaf.node_number});
        }
        uint8_t height = kHfsRootIndexNodeHeight;
        while (true) {
            if (height > kHfsMaxMutationTreeDepth) {
                blockers->append(
                    QStringLiteral("HFS+ attributes mutation supports B-trees up to %1 levels deep")
                        .arg(kHfsMaxMutationTreeDepth));
                return std::nullopt;
            }
            const auto parents =
                emitAttributesIndexLevel(model, entries, height, mutation, blockers);
            if (!parents.has_value()) {
                return std::nullopt;
            }
            if (parents->size() == 1) {
                return HfsCatalogTreeShape{
                    .root_node = parents->first().second,
                    .tree_depth = height,
                };
            }
            entries = *parents;
            ++height;
        }
    }

    static void composeAttributesTreeHeader(const HfsAttributesTreeModel& model,
                                            const HfsCatalogTreeShape& shape,
                                            uint32_t leafRecords,
                                            HfsExtentsTreeMutation* mutation) {
        const bool empty = model.leaves.isEmpty();
        HfsBTreeHeaderNodeContext updatedHeader = model.header;
        const qsizetype header_record = kBTreeHeaderRecordOffset;
        const uint16_t treeDepth = empty ? 0 : shape.tree_depth;
        const uint32_t rootNode = empty ? 0 : shape.root_node;
        const uint32_t first_leaf = empty ? 0 : model.leaves.first().node_number;
        const uint32_t last_leaf = empty ? 0 : model.leaves.last().node_number;
        writeBe16(&updatedHeader.node, header_record + kBTreeHeaderTreeDepthOffset, treeDepth);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderRootNodeOffset, rootNode);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderLeafRecordsOffset, leafRecords);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderFirstLeafNodeOffset, first_leaf);
        writeBe32(&updatedHeader.node, header_record + kBTreeHeaderLastLeafNodeOffset, last_leaf);
        writeBe32(&updatedHeader.node,
                  header_record + kBTreeHeaderFreeNodesOffset,
                  static_cast<uint32_t>(model.working_free_nodes));
        mutation->header_node = updatedHeader.node;
        appendDirtyMapNodeWrites(model.header, [&](uint32_t nodeNumber, const QByteArray& bytes) {
            mutation->node_writes.append(
                HfsBTreeNodeWrite{.node_number = nodeNumber, .bytes = bytes});
        });
        mutation->updated_header = model.tree;
        mutation->updated_header.tree_depth = treeDepth;
        mutation->updated_header.root_node = rootNode;
        mutation->updated_header.leaf_records = leafRecords;
        mutation->updated_header.first_leaf_node = first_leaf;
        mutation->updated_header.last_leaf_node = last_leaf;
        mutation->updated_header.free_nodes = static_cast<uint32_t>(model.working_free_nodes);
    }

    [[nodiscard]] static std::optional<HfsExtentsTreeMutation> emitAttributesTreeMutation(
        HfsAttributesTreeModel* model, QStringList* blockers) {
        HfsExtentsTreeMutation mutation;
        for (uint32_t oldIndexNode : model->old_index_nodes) {
            freeAttributesModelNode(model, oldIndexNode);
        }
        uint32_t leafRecords = 0;
        for (const auto& leaf : model->leaves) {
            leafRecords += static_cast<uint32_t>(leaf.records.size());
        }
        if (!emitAttributesLeafWrites(model, &mutation)) {
            blockers->append(QStringLiteral("HFS+ attributes leaf rebuild failed"));
            return std::nullopt;
        }
        HfsCatalogTreeShape shape{
            .root_node = model->leaves.isEmpty() ? 0 : model->leaves.first().node_number,
            .tree_depth = 1,
        };
        if (model->leaves.size() > 1) {
            const auto index_shape = emitAttributesIndexLevels(model, &mutation, blockers);
            if (!index_shape.has_value()) {
                return std::nullopt;
            }
            shape = *index_shape;
        }
        for (const uint32_t freed : model->freed_nodes) {
            mutation.post_commit_writes.append(HfsBTreeNodeWrite{
                .node_number = freed,
                .bytes = QByteArray(model->tree.node_size, '\0'),
            });
        }
        // The delete drained the final leaf: the tree collapsed to no records and
        // the emptied leaf node was returned to the B-tree free-node pool. A delete
        // that leaves other attributes keeps at least one leaf, so free_tree stays
        // false and the "leaf was freed" warning is not emitted.
        mutation.free_tree = model->leaves.isEmpty() && !model->freed_nodes.isEmpty();
        composeAttributesTreeHeader(*model, shape, leafRecords, &mutation);
        return mutation;
    }

    [[nodiscard]] std::optional<HfsExtentsTreeMutation> prepareAttributesStreamingMutationOnce(
        const HfsBTreeHeader& tree, const HfsAttributesTreeEdit& edit, QStringList* blockers) {
        auto model = loadAttributesTreeForMutation(tree, blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        if (!applyAttributesEditToModel(&*model, edit, blockers)) {
            return std::nullopt;
        }
        if (!rebalanceAttributesModel(&*model, blockers)) {
            return std::nullopt;
        }
        return emitAttributesTreeMutation(&*model, blockers);
    }

    // Like withCatalogNodePoolGrowth, but for the attributes B-tree (whose header is
    // parsed on demand rather than held in a member). A streaming rebuild rewrites
    // every index level, so a deep/wide tree needs far more free nodes than a single
    // split path; the target doubles each retry until the prepare fits or the volume
    // cannot grow further.
    [[nodiscard]] std::optional<HfsExtentsTreeMutation> prepareAttributesStreamingMutation(
        const HfsBTreeHeader& tree, const HfsAttributesTreeEdit& edit, QStringList* blockers) {
        const QStringList saved = m_blockers;
        QStringList first_attempt;
        auto mutation = prepareAttributesStreamingMutationOnce(tree, edit, &first_attempt);
        if (mutation.has_value()) {
            return mutation;
        }
        if (!blockersIndicateNodeExhaustion(first_attempt)) {
            blockers->append(first_attempt);
            return std::nullopt;
        }
        uint32_t target = tree.free_nodes + static_cast<uint32_t>(tree.tree_depth) +
                          kHfsNodePoolGrowthReserve;
        while (true) {
            m_blockers = saved;
            HfsBTreeHeader header;
            if (!loadAttributeHeader(&header)) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            if (!ensureAttributesFreeNodes(header, target, blockers)) {
                return std::nullopt;
            }
            m_blockers = saved;
            HfsBTreeHeader grown;
            if (!loadAttributeHeader(&grown)) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            QStringList retry;
            mutation = prepareAttributesStreamingMutationOnce(grown, edit, &retry);
            if (mutation.has_value()) {
                return mutation;
            }
            if (!blockersIndicateNodeExhaustion(retry) || target > kHfsMaxNodePoolGrowthTarget) {
                blockers->append(retry);
                return std::nullopt;
            }
            target *= 2;
        }
    }

    // Single-record insert routed through the streaming multi-leaf engine (H-f),
    // so inline + fork-data inserts grow the attributes B-tree to arbitrary depth.
    [[nodiscard]] std::optional<HfsExtentsTreeMutation> prepareAttributesTreeInsert(
        const HfsBTreeHeader& tree, const HfsAttributeRawRecord& insertion, QStringList* blockers) {
        HfsAttributesTreeEdit edit;
        edit.insertions.append(insertion);
        return prepareAttributesStreamingMutation(tree, edit, blockers);
    }

    [[nodiscard]] static QByteArray attributeKeyBytes(uint32_t fileId,
                                                      const QString& name,
                                                      uint32_t startBlock = 0) {
        const auto key_length = static_cast<uint16_t>(kHfsAttributeKeyNameOffset - kUint16Size +
                                                      (name.size() * kUint16Size));
        QByteArray key(kUint16Size + key_length, '\0');
        writeBe16(&key, 0, key_length);
        writeBe32(&key, kHfsAttributeKeyFileIdOffset, fileId);
        writeBe32(&key, kHfsAttributeKeyStartBlockOffset, startBlock);
        writeBe16(&key, kHfsAttributeKeyNameLengthOffset, static_cast<uint16_t>(name.size()));
        for (qsizetype index = 0; index < name.size(); ++index) {
            writeBe16(&key,
                      kHfsAttributeKeyNameOffset + (index * kUint16Size),
                      name.at(index).unicode());
        }
        return key;
    }

    [[nodiscard]] static QByteArray inlineAttributeRecordBytes(uint32_t fileId,
                                                               const QString& name,
                                                               const QByteArray& value) {
        QByteArray record = attributeKeyBytes(fileId, name);
        QByteArray payload(kHfsAttributeInlineDataOffset + value.size(), '\0');
        writeBe32(&payload, 0, kHfsAttributeInlineDataRecord);
        writeBe32(&payload, kHfsAttributeInlineSizeOffset, static_cast<uint32_t>(value.size()));
        std::copy(value.cbegin(), value.cend(), payload.begin() + kHfsAttributeInlineDataOffset);
        record.append(payload);
        if ((record.size() % kHfsRecordAlignmentBytes) != 0) {
            record.append('\0');
        }
        return record;
    }

    [[nodiscard]] std::optional<QByteArray> readAttributesNode(const HfsBTreeHeader& tree,
                                                               uint32_t nodeNumber) {
        uint64_t offset = 0;
        if (nodeNumber >= tree.total_nodes || !checkedMul(nodeNumber, tree.node_size, &offset)) {
            m_blockers.append(QStringLiteral("HFS+ attributes node is out of range"));
            return std::nullopt;
        }
        return readForkBytes(m_volume.attributes_fork,
                             kHfsAttributesFileId,
                             kHfsDataForkType,
                             offset,
                             tree.node_size);
    }

    [[nodiscard]] std::optional<int> writeAttributesNode(const HfsBTreeHeader& tree,
                                                         uint32_t nodeNumber,
                                                         const QByteArray& node) {
        uint64_t offset = 0;
        if (!checkedMul(nodeNumber, tree.node_size, &offset)) {
            m_blockers.append(QStringLiteral("HFS+ attributes node offset overflow"));
            return std::nullopt;
        }
        return writeForkBytes(
            m_volume.attributes_fork, kHfsAttributesFileId, kHfsDataForkType, offset, node);
    }

    [[nodiscard]] std::optional<QVector<HfsAttributeRawRecord>> loadSingleAttributesLeafRecords(
        const HfsBTreeHeader& tree, uint32_t nodeNumber, QStringList* blockers) {
        const auto node = readAttributesNode(tree, nodeNumber);
        if (!node.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (static_cast<int8_t>(node->at(kBTreeKindOffset)) != kBTreeLeafNode ||
            static_cast<uint8_t>(node->at(kBTreeHeightOffset)) != kHfsLeafNodeHeight) {
            blockers->append(QStringLiteral("Invalid HFS+ attributes leaf node"));
            return std::nullopt;
        }
        const uint16_t num_records = be16(*node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(*node, num_records);
        if (!offsets.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        QVector<HfsAttributeRawRecord> records;
        records.reserve(offsets->size());
        for (int index = 0; index < offsets->size(); ++index) {
            const qsizetype start = offsets->at(index);
            const qsizetype end = recordEnd(*node, *offsets, index);
            const uint16_t key_length = be16(*node, start);
            const uint16_t nameLength = be16(*node, start + kHfsAttributeKeyNameLengthOffset);
            if (end <= start || key_length < kHfsAttributeMinimumKeyBytes ||
                !hasBytes(*node,
                          start + kHfsAttributeKeyNameOffset,
                          static_cast<qsizetype>(nameLength) * kUint16Size)) {
                blockers->append(QStringLiteral("Invalid HFS+ attributes record"));
                return std::nullopt;
            }
            QString name;
            name.reserve(nameLength);
            for (uint16_t charIndex = 0; charIndex < nameLength; ++charIndex) {
                name.append(QChar(be16(*node,
                                       start + kHfsAttributeKeyNameOffset +
                                           (static_cast<qsizetype>(charIndex) * kUint16Size))));
            }
            records.append(HfsAttributeRawRecord{
                .file_id = be32(*node, start + kHfsAttributeKeyFileIdOffset),
                .name = name,
                .start_block = be32(*node, start + kHfsAttributeKeyStartBlockOffset),
                .bytes = node->mid(start, end - start),
            });
        }
        return records;
    }

    [[nodiscard]] static std::optional<QByteArray> buildAttributesLeafNodeBytes(
        const HfsBTreeHeader& tree,
        uint32_t forward_link,
        uint32_t backward_link,
        const QVector<HfsAttributeRawRecord>& records) {
        QByteArray node(tree.node_size, '\0');
        writeBe32(&node, kBTreeNodeForwardLinkOffset, forward_link);
        writeBe32(&node, kBTreeNodeBackwardLinkOffset, backward_link);
        node[kBTreeKindOffset] = static_cast<char>(kBTreeLeafNode);
        node[kBTreeHeightOffset] = static_cast<char>(kHfsLeafNodeHeight);
        writeBe16(&node, kBTreeNumRecordsOffset, static_cast<uint16_t>(records.size()));
        QVector<qsizetype> offsets;
        offsets.reserve(records.size());
        qsizetype cursor = kBTreeNodeDescriptorBytes;
        for (const auto& record : records) {
            if (!appendCatalogRecordToNode(&node, record.bytes, &offsets, &cursor)) {
                return std::nullopt;
            }
        }
        writeCatalogNodeOffsets(&node, offsets, cursor);
        return node;
    }

    [[nodiscard]] std::optional<HfsBTreeHeaderNodeContext> loadAttributesHeaderNodeForMutation(
        const HfsBTreeHeader& tree, QStringList* blockers) {
        const auto node = readAttributesNode(tree, 0);
        if (!node.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        auto ctx = parseBTreeHeaderNodeForMutation(*node, QStringLiteral("attributes"), blockers);
        if (ctx.has_value() &&
            !loadHeaderMapNodeChain(
                &*ctx,
                [this, &tree](uint32_t n) { return readAttributesNode(tree, n); },
                QStringLiteral("attributes"),
                blockers)) {
            return std::nullopt;
        }
        return ctx;
    }


    [[nodiscard]] static std::optional<HfsRawCatalogRecord> findCatalogModelFileOrFolderRecord(
        const HfsCatalogTreeModel& model, uint32_t fileId) {
        for (const auto& leaf : model.leaves) {
            for (const auto& record : leaf.records) {
                if (record.catalog_id == fileId &&
                    (record.record_type == kHfsCatalogFileRecord ||
                     record.record_type == kHfsCatalogFolderRecord)) {
                    return record;
                }
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<int> setCatalogRecordAttributesFlag(uint32_t fileId,
                                                                    bool set,
                                                                    QStringList* blockers,
                                                                    QStringList* warnings) {
        auto model = loadCatalogTreeForMutation(blockers);
        if (!model.has_value()) {
            return std::nullopt;
        }
        const auto record = findCatalogModelFileOrFolderRecord(*model, fileId);
        if (!record.has_value()) {
            blockers->append(QStringLiteral("HFS+ catalog ID for attribute create was not found"));
            return std::nullopt;
        }
        const uint16_t key_length = be16(record->bytes, 0);
        const qsizetype flags_offset = kUint16Size + key_length + kHfsCatalogRecordFlagsOffset;
        if (!hasBytes(record->bytes, flags_offset, kUint16Size)) {
            blockers->append(QStringLiteral("HFS+ catalog record flags field is unavailable"));
            return std::nullopt;
        }
        const uint16_t flags = be16(record->bytes, flags_offset);
        if (((flags & kHfsCatalogHasAttributesMask) != 0) == set) {
            return 0;
        }
        HfsRawCatalogRecord replacement = *record;
        writeBe16(&replacement.bytes,
                  flags_offset,
                  set ? flags | kHfsCatalogHasAttributesMask
                      : flags & ~kHfsCatalogHasAttributesMask);
        HfsCatalogTreeEdit edit;
        edit.replacements.append(replacement);
        edit.read_back_parent_id = record->parent_id;
        edit.read_back_name = record->name;
        const auto mutation = finishCatalogTreeMutation(&*model, edit, blockers, warnings);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        return applyCatalogTreeMutation(*mutation,
                                        HfsCatalogCounterUpdate{
                                            .leaf_record_delta = 0,
                                            .file_count_delta = 0,
                                            .folder_count_delta = 0,
                                            .next_catalog_id = m_volume.next_catalog_id,
                                        },
                                        blockers);
    }

    [[nodiscard]] std::optional<int> applyAttributesTreeMutation(
        const HfsBTreeHeader& tree, const HfsExtentsTreeMutation& mutation, QStringList* blockers) {
        int chunks = 0;
        for (const auto& node_write : mutation.node_writes) {
            const auto node_chunks =
                writeAttributesNode(tree, node_write.node_number, node_write.bytes);
            if (!node_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *node_chunks;
        }
        if (mutation.leaf_rewrite.has_value()) {
            const auto leaf_chunks = writeAttributesNode(tree,
                                                         mutation.leaf_rewrite->node_number,
                                                         mutation.leaf_rewrite->bytes);
            if (!leaf_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *leaf_chunks;
        }
        const auto header_chunks = writeAttributesNode(tree, 0, mutation.header_node);
        if (!header_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        chunks += *header_chunks;
        for (const auto& node_write : mutation.post_commit_writes) {
            const auto erase_chunks =
                writeAttributesNode(tree, node_write.node_number, node_write.bytes);
            if (!erase_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *erase_chunks;
        }
        return chunks;
    }

private:
    void appendAttributeCreateBlockers(uint32_t fileId,
                                       const QString& name,
                                       const QByteArray& data,
                                       const PartitionHfsFileWriteOptions& options,
                                       QStringList* blockers) {
        appendWriterOptionBlockers(data, options, blockers);
        appendAttributeWriteRequestBlockers(fileId, name, data, options, blockers);
        if (!options.allow_compressed_file_mutation &&
            name.trimmed() == QLatin1String(kHfsDecmpfsAttributeName)) {
            blockers->append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
        if (m_volume.attributes_fork.logical_size == 0 ||
            m_volume.attributes_fork.extents.isEmpty()) {
            blockers->append(
                QStringLiteral("HFS+ volume has no attributes B-tree for attribute create"));
        }
    }

    [[nodiscard]] bool attributeCreateTargetExists(uint32_t fileId, QStringList* blockers) {
        auto catalog_model = loadCatalogTreeForMutation(blockers);
        if (!catalog_model.has_value()) {
            return false;
        }
        const auto flattened = flattenedCatalogModelRecords(*catalog_model);
        const bool targetExists = std::any_of(
            flattened.cbegin(), flattened.cend(), [fileId](const HfsRawCatalogRecord& record) {
                return record.catalog_id == fileId &&
                       (record.record_type == kHfsCatalogFileRecord ||
                        record.record_type == kHfsCatalogFolderRecord);
            });
        if (!targetExists) {
            blockers->append(QStringLiteral("HFS+ catalog ID for attribute create was not found"));
        }
        return targetExists;
    }

public:
    [[nodiscard]] PartitionHfsAttributeWriteResult createInlineAttributeValue(
        uint32_t fileId,
        const QString& name,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsAttributeWriteResult result;
        result.file_system = m_volume.file_system;
        result.file_id = fileId;
        result.attribute_name = name.trimmed();
        result.evidence_id = options.evidence_id;
        appendAttributeCreateBlockers(fileId, name, data, options, &result.blockers);
        if (!result.blockers.isEmpty()) {
            return result;
        }
        if (fileHasAttribute(fileId, result.attribute_name)) {
            result.blockers.append(QStringLiteral("HFS+ attribute already exists"));
            return result;
        }
        if (!attributeCreateTargetExists(fileId, &result.blockers)) {
            return result;
        }
        HfsBTreeHeader tree;
        if (!loadAttributeHeader(&tree)) {
            result.blockers.append(m_blockers);
            return result;
        }
        const HfsAttributeRawRecord insertion{
            .file_id = fileId,
            .name = result.attribute_name,
            .bytes = inlineAttributeRecordBytes(fileId, result.attribute_name, data),
        };
        const auto mutation = prepareAttributesTreeInsert(tree, insertion, &result.blockers);
        if (!mutation.has_value()) {
            return result;
        }
        result.before_sha256 = sha256Hex(QByteArray());
        const auto chunks = applyAttributesTreeMutation(tree, *mutation, &result.blockers);
        if (!chunks.has_value()) {
            return result;
        }
        const auto flag_chunks =
            setCatalogRecordAttributesFlag(fileId, true, &result.blockers, &result.warnings);
        if (!flag_chunks.has_value()) {
            return result;
        }
        finishAttributeCreateResult(data, options, *mutation, *chunks + *flag_chunks, &result);
        return result;
    }

private:
    void finishAttributeCreateResult(const QByteArray& data,
                                     const PartitionHfsFileWriteOptions& options,
                                     const HfsExtentsTreeMutation& mutation,
                                     int chunks,
                                     PartitionHfsAttributeWriteResult* result) {
        const auto read_back =
            readAttributeValue(result->file_id, result->attribute_name, options.max_write_bytes);
        if (!read_back.ok || read_back.storage != QStringLiteral("inline") ||
            read_back.data != data) {
            result->blockers.append(
                QStringLiteral("HFS+ attribute create read-back verification failed"));
            result->blockers.append(read_back.blockers);
            result->blockers.append(m_blockers);
            return;
        }
        result->after_sha256 = sha256Hex(read_back.data);
        result->bytes_written = static_cast<uint64_t>(data.size());
        result->chunks_written = chunks;
        result->warnings = m_warnings;
        result->warnings.append(
            mutation.materialize
                ? QStringLiteral("HFS+ inline attribute created in a new attributes B-tree leaf")
            : mutation.split
                ? QStringLiteral("HFS+ inline attribute created with an attributes root-leaf split")
                : QStringLiteral("HFS+ inline attribute created"));
        syncAlternateVolumeHeader(result);
        result->ok = result->blockers.isEmpty();
    }

    [[nodiscard]] static QByteArray forkAttributeRecordBytes(uint32_t fileId,
                                                             const QString& name,
                                                             const HfsForkData& fork) {
        QByteArray record = attributeKeyBytes(fileId, name);
        QByteArray payload(kHfsAttributeForkDataOffset + kHfsForkDataBytes, '\0');
        writeBe32(&payload, 0, kHfsAttributeForkDataRecord);
        const QByteArray fork_bytes = hfsForkDataRecordBytes(fork);
        payload.replace(kHfsAttributeForkDataOffset, fork_bytes.size(), fork_bytes);
        record.append(payload);
        return record;
    }

    // A kHFSPlusAttrExtents overflow record (recordType 0x30): the attribute key
    // carries the cumulative startBlock, the payload an 8-slot HFSPlusExtentRecord
    // of the overflow extents. Up to eight extents per record.
    [[nodiscard]] static QByteArray attributeExtentsRecordBytes(uint32_t fileId,
                                                                const QString& name,
                                                                uint32_t startBlock,
                                                                const QVector<HfsExtent>& extents) {
        QByteArray record = attributeKeyBytes(fileId, name, startBlock);
        QByteArray payload(kHfsAttributeForkDataOffset + kHfsExtentsRecordBytes, '\0');
        writeBe32(&payload, 0, kHfsAttributeExtentsRecord);
        const int count = std::min<int>(static_cast<int>(extents.size()), kHfsExtentCount);
        for (int index = 0; index < count; ++index) {
            const qsizetype offset = kHfsAttributeForkDataOffset + (index * kHfsExtentBytes);
            writeBe32(&payload, offset + kHfsExtentStartBlockOffset, extents.at(index).start_block);
            writeBe32(&payload, offset + kHfsExtentBlockCountOffset, extents.at(index).block_count);
        }
        record.append(payload);
        return record;
    }

    // Build the full attribute record set for a fork-backed attribute: the
    // fork-data record (startBlock 0, theFork.totalBlocks = ALL blocks, first 8
    // extents) plus one kHFSPlusAttrExtents overflow record per additional group
    // of up to 8 extents, keyed by the cumulative block offset. Mirrors the
    // catalog file extents-overflow accounting (fsck_hfs CheckAttributeRecord
    // requires forkData.totalBlocks == sum of every extent across these records).
    [[nodiscard]] static QVector<HfsAttributeRawRecord> buildForkAttributeRecordSet(
        uint32_t fileId, const QString& name, const HfsForkData& fork) {
        HfsForkData head = fork;
        if (head.extents.size() > kHfsExtentCount) {
            head.extents = head.extents.mid(0, kHfsExtentCount);
        }
        QVector<HfsAttributeRawRecord> records{
            HfsAttributeRawRecord{
                .file_id = fileId,
                .name = name,
                .start_block = 0,
                .bytes = forkAttributeRecordBytes(fileId, name, head),
            },
        };
        uint32_t covered = 0;
        QVector<HfsExtent> group;
        uint32_t groupStart = 0;
        for (int index = 0; index < fork.extents.size(); ++index) {
            if (index >= kHfsExtentCount) {
                if (((index - kHfsExtentCount) % kHfsExtentCount) == 0) {
                    group.clear();
                    groupStart = covered;
                }
                group.append(fork.extents.at(index));
                const bool last_in_group = group.size() == kHfsExtentCount ||
                                           index + 1 == fork.extents.size();
                if (last_in_group) {
                    records.append(HfsAttributeRawRecord{
                        .file_id = fileId,
                        .name = name,
                        .start_block = groupStart,
                        .bytes = attributeExtentsRecordBytes(fileId, name, groupStart, group),
                    });
                }
            }
            covered += fork.extents.at(index).block_count;
        }
        return records;
    }

    struct HfsForkAttributeCreatePlan {
        HfsForkData fork;
        QVector<HfsAllocationBitmapByte> allocation_bytes;
        uint32_t allocated_blocks{0};
        HfsExtentsTreeMutation tree_mutation;
    };

    [[nodiscard]] std::optional<HfsForkAttributeCreatePlan> prepareForkAttributeCreate(
        const HfsBTreeHeader& tree,
        uint32_t fileId,
        const QString& name,
        const QByteArray& data,
        QStringList* blockers) {
        appendAllocationForkGrowthBlockers(blockers);
        const auto required_blocks = requiredAllocationBlocksForBytes(data, blockers);
        if (!required_blocks.has_value()) {
            return std::nullopt;
        }
        if (*required_blocks > m_volume.free_blocks) {
            blockers->append(QStringLiteral("HFS+ volume does not have enough free blocks"));
            return std::nullopt;
        }
        const auto extents = findFreeAllocationExtents(*required_blocks,
                                                       QStringLiteral("created attribute fork"),
                                                       blockers);
        if (!extents.has_value()) {
            return std::nullopt;
        }
        const auto allocationBytes = prepareAllocationBitmapSet(*extents, blockers);
        if (!allocationBytes.has_value()) {
            return std::nullopt;
        }
        HfsForkAttributeCreatePlan plan;
        plan.fork.logical_size = static_cast<uint64_t>(data.size());
        plan.fork.total_blocks = *required_blocks;
        plan.fork.extents = *extents;
        plan.allocation_bytes = *allocationBytes;
        plan.allocated_blocks = *required_blocks;
        // A fork attribute with more than 8 fragments needs kHFSPlusAttrExtents
        // overflow records (fork-data record holds the first 8; overflow records
        // hold the rest, keyed by cumulative startBlock). The streaming engine
        // inserts the whole record set across as many leaves as needed.
        HfsAttributesTreeEdit edit;
        edit.insertions = buildForkAttributeRecordSet(fileId, name, plan.fork);
        const auto mutation = prepareAttributesStreamingMutation(tree, edit, blockers);
        if (!mutation.has_value()) {
            return std::nullopt;
        }
        plan.tree_mutation = *mutation;
        return plan;
    }

    [[nodiscard]] std::optional<int> applyForkAttributeCreate(
        const HfsBTreeHeader& tree,
        const HfsForkAttributeCreatePlan& plan,
        const QByteArray& data,
        QStringList* blockers) {
        const auto data_chunks = writeForkBytesWithinAllocated(
            plan.fork, kHfsAttributesFileId, kHfsDataForkType, 0, data);
        if (!data_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto slack_chunks =
            zeroForkAllocationSlack(plan.fork, kHfsAttributesFileId, kHfsDataForkType, data.size());
        if (!slack_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto bitmap_chunks = writeUpdatedAllocationBitmapBytes(plan.allocation_bytes);
        if (!bitmap_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto tree_chunks = applyAttributesTreeMutation(tree, plan.tree_mutation, blockers);
        if (!tree_chunks.has_value()) {
            return std::nullopt;
        }
        const auto free_block_chunks =
            writeVolumeHeaderCounter(kHfsFreeBlocksOffset,
                                     m_volume.free_blocks,
                                     -static_cast<int>(plan.allocated_blocks),
                                     blockers);
        if (!free_block_chunks.has_value()) {
            return std::nullopt;
        }
        // writeVolumeHeaderCounter above already updated m_volume.free_blocks; a second manual
        // subtraction here double-decremented it in memory (same defect as the node-pool growth).
        return *data_chunks + *slack_chunks + *bitmap_chunks + *tree_chunks + *free_block_chunks;
    }

public:
    [[nodiscard]] PartitionHfsAttributeWriteResult createForkAttributeValue(
        uint32_t fileId,
        const QString& name,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsAttributeWriteResult result;
        result.file_system = m_volume.file_system;
        result.file_id = fileId;
        result.attribute_name = name.trimmed();
        result.evidence_id = options.evidence_id;
        appendAttributeCreateBlockers(fileId, name, data, options, &result.blockers);
        if (data.isEmpty()) {
            result.blockers.append(
                QStringLiteral("HFS+ fork-backed attribute create requires a nonempty payload"));
        }
        if (!result.blockers.isEmpty()) {
            return result;
        }
        if (fileHasAttribute(fileId, result.attribute_name)) {
            result.blockers.append(QStringLiteral("HFS+ attribute already exists"));
            return result;
        }
        if (!attributeCreateTargetExists(fileId, &result.blockers)) {
            return result;
        }
        HfsBTreeHeader tree;
        if (!loadAttributeHeader(&tree)) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto plan =
            prepareForkAttributeCreate(tree, fileId, result.attribute_name, data, &result.blockers);
        if (!plan.has_value()) {
            return result;
        }
        result.before_sha256 = sha256Hex(QByteArray());
        const auto chunks = applyForkAttributeCreate(tree, *plan, data, &result.blockers);
        if (!chunks.has_value()) {
            return result;
        }
        const auto flag_chunks =
            setCatalogRecordAttributesFlag(fileId, true, &result.blockers, &result.warnings);
        if (!flag_chunks.has_value()) {
            return result;
        }
        if (!verifyAttributeCreateReadBack(QStringLiteral("fork"), data, options, &result)) {
            return result;
        }
        result.bytes_written = static_cast<uint64_t>(data.size());
        result.chunks_written = *chunks + *flag_chunks;
        result.warnings = m_warnings;
        result.warnings.append(
            QStringLiteral("HFS+ fork-backed attribute created with %1 allocated blocks")
                .arg(plan->allocated_blocks));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

private:
    [[nodiscard]] bool verifyAttributeCreateReadBack(const QString& expected_storage,
                                                     const QByteArray& data,
                                                     const PartitionHfsFileWriteOptions& options,
                                                     PartitionHfsAttributeWriteResult* result) {
        const auto read_back =
            readAttributeValue(result->file_id, result->attribute_name, options.max_write_bytes);
        if (!read_back.ok || read_back.storage != expected_storage || read_back.data != data) {
            result->blockers.append(
                QStringLiteral("HFS+ attribute create read-back verification failed"));
            result->blockers.append(read_back.blockers);
            result->blockers.append(m_blockers);
            return false;
        }
        result->after_sha256 = sha256Hex(read_back.data);
        return true;
    }

public:
private:
    struct HfsAttributeDeleteSelection {
        HfsForkData removed_fork;
        bool found{false};
        bool fork_backed{false};
        bool last_attribute_for_file{false};
    };


public:
    [[nodiscard]] PartitionHfsAttributeWriteResult deleteAttributeValue(
        uint32_t fileId, const QString& name, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsAttributeWriteResult result;
        result.file_system = m_volume.file_system;
        result.file_id = fileId;
        result.attribute_name = name.trimmed();
        result.evidence_id = options.evidence_id;
        if (!beginAttributeDelete(options, &result)) {
            return result;
        }
        HfsBTreeHeader tree;
        if (!loadAttributeHeader(&tree)) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto selection =
            gatherStreamingAttributeDelete(fileId, result.attribute_name, &result.blockers);
        if (!selection.has_value()) {
            return result;
        }
        if (!selection->found) {
            result.blockers.append(QStringLiteral("HFS+ attribute for delete was not found"));
            return result;
        }
        // Remove every record for this attribute (fork-data plus any overflow
        // extents records) through the streaming engine, which collapses the
        // attributes B-tree as leaves drain.
        HfsAttributesTreeEdit edit;
        edit.removals.append({fileId, result.attribute_name});
        const auto mutation = prepareAttributesStreamingMutation(tree, edit, &result.blockers);
        if (!mutation.has_value()) {
            return result;
        }
        std::optional<QVector<HfsAllocationBitmapByte>> release_bytes;
        if (selection->fork_backed) {
            release_bytes = prepareAllocationBitmapClear(selection->removed_fork.extents,
                                                         &result.blockers);
            if (!release_bytes.has_value()) {
                return result;
            }
        }
        const auto chunks = applyAttributesTreeMutation(tree, *mutation, &result.blockers);
        if (!chunks.has_value()) {
            return result;
        }
        const auto release_chunks =
            applyDeletedForkRelease(*selection, release_bytes, &result.blockers);
        if (!release_chunks.has_value()) {
            return result;
        }
        finishAttributeDeleteResult(
            *selection, mutation->free_tree, *chunks + *release_chunks, &result);
        return result;
    }

private:
    // Gather, across every leaf of the attributes B-tree, the full state needed to
    // delete an attribute: whether it is fork-backed, the complete fork (logical
    // size, total blocks, and ALL extents from the fork-data record plus every
    // overflow extents record), and whether it is the file's last attribute.
    [[nodiscard]] std::optional<HfsAttributeDeleteSelection> gatherStreamingAttributeDelete(
        uint32_t fileId, const QString& name, QStringList* blockers) {
        const auto attributes = scanAttributeRecords(kPartitionHfsDefaultCheckRecordLimit);
        if (!attributes.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        HfsAttributeDeleteSelection selection;
        bool found = false;
        QSet<QString> other_names_for_file;
        for (const auto& record : attributes->parsed_records) {
            const bool same_attr = record.file_id == fileId && record.name == name;
            if (same_attr) {
                found = true;
                if (record.record_type == kHfsAttributeForkDataRecord && record.has_fork_data) {
                    selection.fork_backed = true;
                    selection.removed_fork.logical_size = record.fork_logical_size;
                    selection.removed_fork.total_blocks = record.fork_data.total_blocks;
                    selection.removed_fork.extents = record.fork_data.extents;
                } else if (record.record_type == kHfsAttributeExtentsRecord &&
                           record.has_extent_data) {
                    selection.removed_fork.extents.append(record.extents);
                }
            } else if (record.file_id == fileId) {
                other_names_for_file.insert(record.name);
            }
        }
        selection.found = found;
        selection.last_attribute_for_file = other_names_for_file.isEmpty();
        return selection;
    }

public:
private:
    [[nodiscard]] bool beginAttributeDelete(const PartitionHfsFileWriteOptions& options,
                                            PartitionHfsAttributeWriteResult* result) {
        appendAttributeWriteRequestBlockers(
            result->file_id, result->attribute_name, QByteArray(), options, &result->blockers);
        appendWriterActivationBlockers(options, &result->blockers);
        appendWriterDeviceBlockers(&result->blockers);
        if (!options.allow_compressed_file_mutation &&
            result->attribute_name == QLatin1String(kHfsDecmpfsAttributeName)) {
            result->blockers.append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
        if (!result->blockers.isEmpty()) {
            return false;
        }
        const auto before =
            readAttributeValue(result->file_id, result->attribute_name, options.max_write_bytes);
        if (!before.ok) {
            result->blockers.append(QStringLiteral("HFS+ attribute for delete was not found"));
            result->blockers.append(before.blockers);
            return false;
        }
        result->before_sha256 = sha256Hex(before.data);
        return true;
    }

    [[nodiscard]] std::optional<int> applyDeletedForkRelease(
        const HfsAttributeDeleteSelection& selection,
        const std::optional<QVector<HfsAllocationBitmapByte>>& releaseBytes,
        QStringList* blockers) {
        if (!selection.fork_backed) {
            return 0;
        }
        const auto bitmapChunks = writeUpdatedAllocationBitmapBytes(*releaseBytes);
        if (!bitmapChunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto free_block_chunks =
            writeVolumeHeaderCounter(kHfsFreeBlocksOffset,
                                     m_volume.free_blocks,
                                     static_cast<int>(selection.removed_fork.total_blocks),
                                     blockers);
        if (!free_block_chunks.has_value()) {
            return std::nullopt;
        }
        // writeVolumeHeaderCounter above already updated m_volume.free_blocks; a second manual
        // addition here double-counted the released blocks in memory (same defect as the
        // node-pool growth and the attribute-fork growth).
        return *bitmapChunks + *free_block_chunks;
    }

    void finishAttributeDeleteResult(const HfsAttributeDeleteSelection& selection,
                                     bool tree_freed,
                                     int chunks,
                                     PartitionHfsAttributeWriteResult* result) {
        int flag_chunks = 0;
        if (selection.last_attribute_for_file) {
            const auto cleared = setCatalogRecordAttributesFlag(
                result->file_id, false, &result->blockers, &result->warnings);
            if (!cleared.has_value()) {
                return;
            }
            flag_chunks = *cleared;
        }
        if (fileHasAttribute(result->file_id, result->attribute_name)) {
            result->blockers.append(
                QStringLiteral("HFS+ attribute delete read-back verification failed"));
            result->blockers.append(m_blockers);
            return;
        }
        result->after_sha256 = sha256Hex(QByteArray());
        result->bytes_written = 0;
        result->chunks_written = chunks + flag_chunks;
        result->warnings = m_warnings;
        result->warnings.append(
            tree_freed
                ? QStringLiteral("HFS+ attribute deleted; empty attributes B-tree leaf was freed")
                : QStringLiteral("HFS+ attribute deleted"));
        if (selection.fork_backed) {
            result->warnings.append(
                QStringLiteral("HFS+ attribute fork released %1 allocation blocks")
                    .arg(selection.removed_fork.total_blocks));
        }
        syncAlternateVolumeHeader(result);
        result->ok = result->blockers.isEmpty();
    }

public:
private:
private:
    // ---- HFS+ journal replay (little-endian journals, in-filesystem only) ----

    [[nodiscard]] static uint32_t hfsJournalChecksum(const QByteArray& data) {
        uint32_t cksum = 0;
        for (const char byte : data) {
            cksum = (cksum << kBitsPerByte) ^ (cksum + static_cast<uint8_t>(byte));
        }
        return ~cksum;
    }

    struct HfsJournalRegion {
        uint64_t journal_offset{0};
        uint64_t header_bytes{0};
        uint64_t size{0};
    };

    [[nodiscard]] static uint64_t journalAdvance(const HfsJournalRegion& region,
                                                 uint64_t position,
                                                 uint64_t delta) {
        uint64_t next = position + delta;
        const uint64_t data_bytes = region.size - region.header_bytes;
        while (next >= region.size) {
            next = region.header_bytes + (next - region.size);
            if (data_bytes == 0) {
                break;
            }
        }
        return next;
    }

    // Largest single circular read a well-formed journal ever needs (a block-list header or
    // one journaled block); a malformed header/block-info length past this is rejected rather
    // than driving an attacker-controlled allocation.
    static constexpr uint64_t kHfsJournalMaxCircularReadBytes = 16ULL * 1024ULL * 1024ULL;

    [[nodiscard]] std::optional<QByteArray> readJournalCircular(const HfsJournalRegion& region,
                                                                uint64_t position,
                                                                uint64_t length) {
        // Bound the read by the circular data region: past it the read could never terminate
        // (a region whose size equals its header makes zero progress per pass), and the
        // up-front reserve below would materialize a malformed length verbatim.
        if (length > kHfsJournalMaxCircularReadBytes || region.size <= region.header_bytes ||
            length > region.size - region.header_bytes) {
            m_blockers.append(QStringLiteral("HFS+ journal read exceeds the journal data region"));
            return std::nullopt;
        }
        QByteArray output;
        output.reserve(static_cast<qsizetype>(length));
        uint64_t cursor = position;
        uint64_t remaining = length;
        while (remaining > 0) {
            const uint64_t available = region.size - cursor;
            const uint64_t take = std::min(remaining, available);
            const auto bytes = readAt(m_volume.volume_offset + region.journal_offset + cursor,
                                      take);
            if (!bytes.has_value()) {
                return std::nullopt;
            }
            output.append(*bytes);
            remaining -= take;
            cursor = take == available ? region.header_bytes : cursor + take;
        }
        return output;
    }

    struct HfsJournalState {
        HfsJournalRegion region;
        uint64_t start{0};
        uint64_t end{0};
        uint32_t blhdr_size{0};
        QByteArray header;
        bool needs_init{false};
        // PowerPC-era journals store every header/block-info field big-endian. The
        // endian magic at offset 4 selects how all journal metadata is decoded; the
        // journaled block payloads are copied verbatim either way (H-g).
        bool big_endian{false};
    };

    // Decode a journal metadata field in the journal's own byte order.
    [[nodiscard]] static uint16_t ju16(const HfsJournalState& s, const QByteArray& b, qsizetype o) {
        return s.big_endian ? be16(b, o) : le16(b, o);
    }
    [[nodiscard]] static uint32_t ju32(const HfsJournalState& s, const QByteArray& b, qsizetype o) {
        return s.big_endian ? be32(b, o) : le32(b, o);
    }
    [[nodiscard]] static uint64_t ju64(const HfsJournalState& s, const QByteArray& b, qsizetype o) {
        return s.big_endian ? be64(b, o) : le64(b, o);
    }
    static void writeJu32(const HfsJournalState& s, QByteArray* b, qsizetype o, uint32_t v) {
        s.big_endian ? writeBe32(b, o, v) : writeLe32(b, o, v);
    }
    static void writeJu64(const HfsJournalState& s, QByteArray* b, qsizetype o, uint64_t v) {
        s.big_endian ? writeBe64(b, o, v) : writeLe64(b, o, v);
    }

    [[nodiscard]] std::optional<HfsJournalState> loadJournalInfoBlock(QStringList* blockers) {
        if ((m_volume.attributes & kHfsVolumeJournaledMask) == 0) {
            blockers->append(QStringLiteral("HFS+ volume is not journaled"));
            return std::nullopt;
        }
        const auto volume_header = readVolumeHeaderAt(m_volume.volume_offset);
        if (!volume_header.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const uint32_t jib_block = be32(*volume_header, kHfsVolumeJournalInfoBlockOffset);
        // A journaled-flagged volume whose journalInfoBlock field is 0 has no journal region
        // allocated at all: there is no journal, hence no logged transaction that a mount could
        // replay over our write. Treat it exactly like a needs-init journal (nothing to replay)
        // rather than refusing -- the pending-transaction hazard this check exists for cannot
        // arise when no journal exists. A NON-zero pointer that then fails to resolve is a real
        // read/arithmetic failure and still fails closed below.
        if (jib_block == 0) {
            HfsJournalState state;
            state.needs_init = true;
            return state;
        }
        uint64_t jib_offset = 0;
        if (!checkedMul(jib_block, m_volume.block_size, &jib_offset)) {
            blockers->append(QStringLiteral("HFS+ journal info block offset overflowed"));
            return std::nullopt;
        }
        const auto jib = readAt(m_volume.volume_offset + jib_offset,
                                kHfsJournalInfoSizeField + kUint64Size);
        if (!jib.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        return journalStateFromInfoBlock(*jib, blockers);
    }

    [[nodiscard]] std::optional<HfsJournalState> journalStateFromInfoBlock(
        const QByteArray& jib, QStringList* blockers) const {
        const uint32_t flags = be32(jib, 0);
        HfsJournalState state;
        // A journal awaiting initialization has never logged a transaction, so there is
        // nothing to replay regardless of where its (unused) region would live - including
        // an on-other-device journal. Check this before the location gate so a freshly
        // created external-journal volume replays as a clean no-op instead of failing.
        if ((flags & kHfsJournalNeedInitMask) != 0) {
            state.needs_init = true;
            return state;
        }
        // The journal region fields (offset/size) address the volume's own bytes only for an
        // in-filesystem journal. An on-other-device journal keeps its transactions on a
        // separate device that is not present in this volume image, so its pending
        // transactions cannot be replayed from the volume alone. (Read and write mutations do
        // not depend on replay and work on such a volume; only this explicit replay does not.)
        if ((flags & kHfsJournalOnOtherDeviceMask) != 0) {
            blockers->append(QStringLiteral(
                "HFS+ on-other-device journal keeps its transactions on a separate device that is "
                "not part of this volume image, so they cannot be replayed from the volume alone"));
            return std::nullopt;
        }
        if ((flags & kHfsJournalInFsMask) == 0) {
            blockers->append(
                QStringLiteral("HFS+ journal info block does not locate an in-filesystem journal"));
            return std::nullopt;
        }
        state.region.journal_offset = be64(jib, kHfsJournalInfoOffsetField);
        state.region.size = be64(jib, kHfsJournalInfoSizeField);
        uint64_t totalBytes = 0;
        uint64_t journal_end = 0;
        if (!checkedMul(m_volume.total_blocks, m_volume.block_size, &totalBytes) ||
            !checkedAdd(state.region.journal_offset, state.region.size, &journal_end) ||
            state.region.size < kHfsJournalHeaderBytes || journal_end > totalBytes) {
            blockers->append(QStringLiteral("HFS+ journal location is invalid"));
            return std::nullopt;
        }
        return state;
    }

    [[nodiscard]] bool parseJournalHeaderState(HfsJournalState* state, QStringList* blockers) {
        const auto header = readAt(m_volume.volume_offset + state->region.journal_offset,
                                   kHfsJournalHeaderBytes);
        if (!header.has_value()) {
            blockers->append(m_blockers);
            return false;
        }
        // The endian magic (offset 4) is the constant 0x12345678 stored in the
        // journal's own byte order, so it selects little- vs big-endian decoding for
        // every header/block-info field (H-g; PowerPC-era journals are big-endian).
        if (le32(*header, kUint32Size) == kHfsJournalEndianMagic) {
            state->big_endian = false;
        } else if (be32(*header, kUint32Size) == kHfsJournalEndianMagic) {
            state->big_endian = true;
        } else {
            blockers->append(QStringLiteral("HFS+ journal endian magic is invalid"));
            return false;
        }
        if (ju32(*state, *header, 0) != kHfsJournalHeaderMagic) {
            blockers->append(QStringLiteral("HFS+ journal header magic is invalid"));
            return false;
        }
        QByteArray checksum_input = *header;
        writeLe32(&checksum_input, kHfsJournalHeaderChecksumField, 0);  // zero = endian-agnostic
        if (hfsJournalChecksum(checksum_input) !=
            ju32(*state, *header, kHfsJournalHeaderChecksumField)) {
            blockers->append(QStringLiteral("HFS+ journal header checksum is invalid"));
            return false;
        }
        state->start = ju64(*state, *header, kHfsJournalHeaderStartField);
        state->end = ju64(*state, *header, kHfsJournalHeaderEndField);
        state->blhdr_size = ju32(*state, *header, kHfsJournalHeaderBlhdrSizeField);
        state->region.header_bytes = ju32(*state, *header, kHfsJournalHeaderJhdrSizeField);
        state->header = *header;
        return validateJournalHeaderGeometry(*state, blockers);
    }

    [[nodiscard]] static bool journalPointerInRange(const HfsJournalState& state,
                                                    uint64_t pointer) {
        return pointer >= state.region.header_bytes && pointer <= state.region.size;
    }

    [[nodiscard]] static bool validateJournalHeaderGeometry(const HfsJournalState& state,
                                                            QStringList* blockers) {
        if (ju64(state, state.header, kHfsJournalHeaderSizeField) != state.region.size ||
            state.region.header_bytes < kHfsJournalHeaderBytes ||
            state.region.header_bytes >= state.region.size ||
            state.blhdr_size < kHfsJournalBlockInfoOffset + kHfsJournalBlockInfoBytes ||
            !journalPointerInRange(state, state.start) ||
            !journalPointerInRange(state, state.end)) {
            blockers->append(QStringLiteral("HFS+ journal header geometry is invalid"));
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<HfsJournalState> loadJournalState(QStringList* blockers) {
        auto state = loadJournalInfoBlock(blockers);
        if (!state.has_value() || state->needs_init) {
            return state;
        }
        if (!parseJournalHeaderState(&*state, blockers)) {
            return std::nullopt;
        }
        return state;
    }

    struct HfsJournalReplayProgress {
        uint64_t position{0};
        uint64_t written{0};
        uint64_t volume_bytes{0};
        uint64_t max_write_bytes{0};
        int blocks{0};
    };

    [[nodiscard]] std::optional<QByteArray> readJournalTransactionHeader(
        const HfsJournalState& state, uint64_t position, QStringList* blockers) {
        const auto blhdr = readJournalCircular(state.region, position, state.blhdr_size);
        if (!blhdr.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        QByteArray checksum_input = blhdr->left(kHfsJournalBlhdrChecksumBytes);
        writeLe32(&checksum_input, kHfsJournalBlhdrChecksumField, 0);  // zero = endian-agnostic
        if (hfsJournalChecksum(checksum_input) !=
            ju32(state, *blhdr, kHfsJournalBlhdrChecksumField)) {
            blockers->append(QStringLiteral("HFS+ journal transaction checksum is invalid"));
            return std::nullopt;
        }
        const uint16_t numBlocks = ju16(state, *blhdr, kHfsJournalBlhdrNumBlocksField);
        const uint32_t bytesUsed = ju32(state, *blhdr, kHfsJournalBlhdrBytesUsedField);
        const qsizetype infoCapacity =
            (static_cast<qsizetype>(state.blhdr_size) - kHfsJournalBlockInfoOffset) /
            kHfsJournalBlockInfoBytes;
        if (numBlocks == 0 || numBlocks > infoCapacity ||
            numBlocks > kHfsJournalMaxBlocksPerTransaction || bytesUsed < state.blhdr_size) {
            blockers->append(QStringLiteral("HFS+ journal transaction header is invalid"));
            return std::nullopt;
        }
        return blhdr;
    }

    [[nodiscard]] bool replayJournalBlock(const QByteArray& data,
                                          uint64_t block_number,
                                          HfsJournalReplayProgress* progress,
                                          QStringList* blockers) {
        uint64_t destination = 0;
        uint64_t destination_end = 0;
        if (!checkedMul(block_number, kHfsJournalSectorBytes, &destination) ||
            !checkedAdd(destination, static_cast<uint64_t>(data.size()), &destination_end) ||
            destination_end > progress->volume_bytes) {
            blockers->append(
                QStringLiteral("HFS+ journal transaction targets blocks outside the volume"));
            return false;
        }
        progress->written += static_cast<uint64_t>(data.size());
        if (progress->written > progress->max_write_bytes) {
            blockers->append(
                QStringLiteral("HFS+ journal replay exceeds the configured write cap"));
            return false;
        }
        if (!writeAt(m_volume.volume_offset + destination,
                     data.constData(),
                     static_cast<uint64_t>(data.size()))) {
            blockers->append(m_blockers);
            return false;
        }
        ++progress->blocks;
        return true;
    }

    [[nodiscard]] bool replayJournalTransaction(const HfsJournalState& state,
                                                const QByteArray& blhdr,
                                                HfsJournalReplayProgress* progress,
                                                QStringList* blockers) {
        const uint16_t num_blocks = ju16(state, blhdr, kHfsJournalBlhdrNumBlocksField);
        const uint32_t bytesUsed = ju32(state, blhdr, kHfsJournalBlhdrBytesUsedField);
        uint64_t consumed = state.blhdr_size;
        uint64_t data_position = journalAdvance(state.region, progress->position, state.blhdr_size);
        for (uint16_t index = 1; index < num_blocks; ++index) {
            const qsizetype info = kHfsJournalBlockInfoOffset + (index * kHfsJournalBlockInfoBytes);
            const uint64_t block_number = ju64(state, blhdr, info);
            const uint32_t blockSize = ju32(state, blhdr, info + kHfsJournalBlockInfoSizeField);
            if (blockSize == 0) {
                continue;
            }
            // The transaction's payload must stay inside its declared bytes_used:
            // crafted per-block sizes that overrun it would read the NEXT
            // transaction's bytes here while the position advance below (by
            // bytes_used) desynchronizes, replaying garbage into the volume.
            consumed += blockSize;
            if (consumed > bytesUsed) {
                blockers->append(
                    QStringLiteral("HFS+ journal transaction block sizes exceed its bytes_used"));
                return false;
            }
            const auto data = readJournalCircular(state.region, data_position, blockSize);
            if (!data.has_value()) {
                blockers->append(m_blockers);
                return false;
            }
            data_position = journalAdvance(state.region, data_position, blockSize);
            if (block_number == std::numeric_limits<uint64_t>::max()) {
                continue;
            }
            if (!replayJournalBlock(*data, block_number, progress, blockers)) {
                return false;
            }
        }
        progress->position = journalAdvance(state.region,
                                            progress->position,
                                            ju32(state, blhdr, kHfsJournalBlhdrBytesUsedField));
        return true;
    }

    [[nodiscard]] std::optional<QPair<int, int>> replayJournalTransactions(
        const HfsJournalState& state, uint64_t maxWriteBytes, QStringList* blockers) {
        HfsJournalReplayProgress progress;
        progress.position = state.start;
        progress.max_write_bytes = maxWriteBytes;
        if (!checkedMul(m_volume.total_blocks, m_volume.block_size, &progress.volume_bytes)) {
            blockers->append(QStringLiteral("HFS+ volume size overflow"));
            return std::nullopt;
        }
        int transactions = 0;
        while (progress.position != state.end) {
            if (++transactions > kHfsJournalMaxTransactions) {
                blockers->append(QStringLiteral("HFS+ journal transaction limit exceeded"));
                return std::nullopt;
            }
            const auto blhdr = readJournalTransactionHeader(state, progress.position, blockers);
            if (!blhdr.has_value()) {
                return std::nullopt;
            }
            if (!replayJournalTransaction(state, *blhdr, &progress, blockers)) {
                return std::nullopt;
            }
        }
        return QPair<int, int>{transactions, progress.blocks};
    }

    [[nodiscard]] bool writeCleanJournalHeader(const HfsJournalState& state,
                                               QStringList* blockers) {
        QByteArray updatedHeader = state.header;
        writeJu64(state, &updatedHeader, kHfsJournalHeaderStartField, state.end);
        writeLe32(&updatedHeader, kHfsJournalHeaderChecksumField, 0);  // zero = endian-agnostic
        writeJu32(state,
                  &updatedHeader,
                  kHfsJournalHeaderChecksumField,
                  hfsJournalChecksum(updatedHeader));
        // The replayed blocks must be durable before the journal says they no longer need
        // replaying (issue #9 barrier).
        if (!writeTopLevelAt(m_volume.volume_offset + state.region.journal_offset,
                             updatedHeader,
                             HfsTopLevelHeader::JournalHeader,
                             blockers)) {
            blockers->append(m_blockers);
            return false;
        }
        const auto verify = readAt(m_volume.volume_offset + state.region.journal_offset,
                                   kHfsJournalHeaderBytes);
        if (!verify.has_value() || ju64(state, *verify, kHfsJournalHeaderStartField) !=
                                       ju64(state, *verify, kHfsJournalHeaderEndField)) {
            blockers->append(QStringLiteral("HFS+ journal replay read-back verification failed"));
            return false;
        }
        return true;
    }

public:
    [[nodiscard]] PartitionHfsFileWriteResult replayJournal(
        const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = QStringLiteral("(journal)");
        result.evidence_id = options.evidence_id;
        appendWriterActivationBlockers(options, &result.blockers);
        appendWriterDeviceBlockers(&result.blockers);
        if (options.max_write_bytes == 0) {
            result.blockers.append(
                QStringLiteral("HFS+ journal replay requires a nonzero write cap"));
        }
        if (!result.blockers.isEmpty()) {
            return result;
        }
        const auto state = loadJournalState(&result.blockers);
        if (!state.has_value()) {
            if (result.blockers.isEmpty()) {
                result.blockers.append(QStringLiteral("HFS+ journal read failed"));
            }
            return result;
        }
        if (state->needs_init) {
            result.warnings.append(
                QStringLiteral("HFS+ journal awaits initialization; nothing to replay"));
            result.ok = true;
            return result;
        }
        if (state->start == state->end) {
            result.warnings.append(QStringLiteral("HFS+ journal is clean; nothing to replay"));
            result.ok = true;
            return result;
        }
        const auto replayed =
            replayJournalTransactions(*state, options.max_write_bytes, &result.blockers);
        if (!replayed.has_value()) {
            if (result.blockers.isEmpty()) {
                result.blockers.append(QStringLiteral("HFS+ journal replay failed"));
            }
            return result;
        }
        if (!writeCleanJournalHeader(*state, &result.blockers)) {
            return result;
        }
        result.chunks_written = replayed->second + 1;
        result.warnings.append(QStringLiteral("HFS+ journal replayed: %1 transactions, %2 blocks")
                                   .arg(replayed->first)
                                   .arg(replayed->second));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

private:
    [[nodiscard]] std::optional<int> writeExtentsNode(uint32_t nodeNumber, const QByteArray& node) {
        uint64_t offset = 0;
        if (!checkedMul(nodeNumber, m_extents.node_size, &offset)) {
            m_blockers.append(QStringLiteral("HFS+ extents overflow node offset overflow"));
            return std::nullopt;
        }
        return writeForkBytes(
            m_volume.extents_fork, kHfsExtentsFileId, kHfsDataForkType, offset, node);
    }

    [[nodiscard]] std::optional<int> applyExtentsTreeMutation(
        const HfsExtentsTreeMutation& mutation, QStringList* blockers) {
        int chunks = 0;
        for (const auto& node_write : mutation.node_writes) {
            const auto node_chunks = writeExtentsNode(node_write.node_number, node_write.bytes);
            if (!node_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *node_chunks;
        }
        if (mutation.leaf_rewrite.has_value()) {
            const auto leaf_chunks = writeExtentsNode(mutation.leaf_rewrite->node_number,
                                                      mutation.leaf_rewrite->bytes);
            if (!leaf_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *leaf_chunks;
        }
        if (!mutation.header_node.isEmpty()) {
            const auto header_chunks = writeExtentsNode(0, mutation.header_node);
            if (!header_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *header_chunks;
        }
        m_extents = mutation.updated_header;
        m_overflow_extents = mutation.final_records;
        for (const auto& node_write : mutation.post_commit_writes) {
            const auto erase_chunks = writeExtentsNode(node_write.node_number, node_write.bytes);
            if (!erase_chunks.has_value()) {
                blockers->append(m_blockers);
                return std::nullopt;
            }
            chunks += *erase_chunks;
        }
        return chunks;
    }

    template <typename ResultType>
    void syncAlternateVolumeHeader(ResultType* result) {
        const auto primary = readAt(m_volume.volume_offset + kHfsVolumeHeaderOffset,
                                    kHfsVolumeHeaderSize);
        uint64_t totalBytes = 0;
        if (!primary.has_value() ||
            !checkedMul(m_volume.total_blocks, m_volume.block_size, &totalBytes)) {
            // Could not read the primary header, or the geometry overflowed. This is a
            // genuine failure, not a "no alternate header here" case: leaving the backup
            // header stale while reporting success invites fsck_hfs to later "repair" the
            // volume from the outdated copy. Fail closed so the caller's
            // ok = blockers.isEmpty() marks the mutation failed.
            result->blockers.append(
                QStringLiteral("HFS+ alternate volume header synchronization failed"));
            return;
        }
        if (totalBytes < kHfsMinimumVolumeBytesForAlternateHeader) {
            // A sub-threshold volume has no alternate-volume-header region (the alternate
            // slot would overlap the primary), so there is genuinely nothing to sync. Not
            // an error -- record it and leave ok unaffected.
            result->warnings.append(QStringLiteral(
                "HFS+ volume too small for an alternate volume header; none to synchronize"));
            flushAfterTopLevelWrites(&result->blockers);
            return;
        }
        const uint64_t alternate_offset = m_volume.volume_offset + totalBytes -
                                          kHfsVolumeHeaderOffset;
        if (!writeTopLevelAt(
                alternate_offset, *primary, HfsTopLevelHeader::VolumeHeader, &result->blockers)) {
            // The backup write itself failed: fail closed for the same reason as above.
            result->blockers.append(
                QStringLiteral("HFS+ alternate volume header synchronization failed"));
            return;
        }
        result->chunks_written += 1;
        result->warnings.append(QStringLiteral("HFS+ alternate volume header synchronized"));
        flushAfterTopLevelWrites(&result->blockers);
    }

    [[nodiscard]] std::optional<int> writeVolumeHeaderCounter(qsizetype offset,
                                                              uint32_t current,
                                                              int delta,
                                                              QStringList* blockers) {
        if (delta > 0 &&
            static_cast<uint32_t>(delta) > std::numeric_limits<uint32_t>::max() - current) {
            blockers->append(QStringLiteral("HFS+ volume header counter overflow"));
            return std::nullopt;
        }
        const uint32_t updated =
            delta < 0 ? current - std::min<uint32_t>(current, static_cast<uint32_t>(-delta))
                      : current + static_cast<uint32_t>(delta);
        const auto chunks = writeVolumeHeaderU32(offset, updated);
        if (!chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        return chunks;
    }

    [[nodiscard]] std::optional<int> writeCatalogLeafNode(uint32_t nodeNumber,
                                                          const QByteArray& node) {
        uint64_t offset = 0;
        if (!checkedMul(nodeNumber, m_catalog.node_size, &offset)) {
            m_blockers.append(QStringLiteral("HFS+ catalog node offset overflow"));
            return std::nullopt;
        }
        return writeForkBytes(
            m_volume.catalog_fork, kHfsCatalogFileId, kHfsDataForkType, offset, node);
    }

    [[nodiscard]] std::optional<int> writeVolumeHeaderU32(qsizetype fieldOffset, uint32_t value) {
        uint64_t header_offset = 0;
        if (!checkedAdd(m_volume.volume_offset, kHfsVolumeHeaderOffset, &header_offset) ||
            !checkedAdd(header_offset, static_cast<uint64_t>(fieldOffset), &header_offset)) {
            m_blockers.append(QStringLiteral("HFS+ volume header field offset overflow"));
            return std::nullopt;
        }
        const QByteArray bytes = be32Bytes(value);
        if (!writeTopLevelAt(header_offset, bytes, HfsTopLevelHeader::VolumeHeader, &m_blockers)) {
            return std::nullopt;
        }
        if (fieldOffset == kHfsFileCountOffset) {
            m_volume.file_count = value;
        } else if (fieldOffset == kHfsFolderCountOffset) {
            m_volume.folder_count = value;
        } else if (fieldOffset == kHfsNextCatalogIdOffset) {
            m_volume.next_catalog_id = value;
        } else if (fieldOffset == kHfsFreeBlocksOffset) {
            m_volume.free_blocks = value;
        }
        return 1;
    }

    [[nodiscard]] PartitionHfsFileWriteResult replaceCatalogForkWithinAllocatedBlocks(
        const QString& path,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options,
        HfsForkSelector selector) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockers(data, options, &result.blockers);
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.catalog_id = record->catalog_id;
        appendWriterResizeRecordBlockers(*record, data, options, selector, &result.blockers);
        if (!result.blockers.isEmpty()) {
            result.blockers.append(m_blockers);
            return result;
        }

        const auto& fork = catalogForkFor(*record, selector);
        const uint8_t forkType = catalogForkType(selector);
        const uint64_t fork_size = catalogForkSize(*record, selector);
        const auto before = readForkBytes(fork, record->catalog_id, forkType, 0, fork_size);
        if (!before.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.before_sha256 = sha256Hex(*before);

        const HfsAllocatedForkWriteTarget forkTarget{*record, selector, fork, forkType};
        if (!writeCatalogForkWithinAllocatedBlocks(forkTarget, data, &result)) {
            return result;
        }

        result.warnings = m_warnings;
        result.warnings.append(allocatedForkResizeWarning(selector));
        result.ok = result.blockers.isEmpty();
        return result;
    }

    // Bundles the fork-target arguments (catalog record, selector, fork data, and fork-type byte)
    // for writeCatalogForkWithinAllocatedBlocks so the helper stays within the parameter limit.
    // Members are const-references to the caller's live values: no copies, byte-identical behavior.
    struct HfsAllocatedForkWriteTarget {
        const HfsCatalogRecord& record;
        HfsForkSelector selector{};
        const HfsForkData& fork;
        uint8_t forkType{};
    };

    // Writes the new fork payload into the file's existing allocation (data, then stale-tail
    // zeroing, then logical-size metadata), read-back-verifies it, and records bytes/chunks on
    // `result`. Returns false (with blockers appended) on any failure. The order of writes is
    // load-bearing for fsck certification and must not change.
    [[nodiscard]] bool writeCatalogForkWithinAllocatedBlocks(
        const HfsAllocatedForkWriteTarget& target,
        const QByteArray& data,
        PartitionHfsFileWriteResult* result) {
        const auto data_chunks = writeForkBytesWithinAllocated(
            target.fork, target.record.catalog_id, target.forkType, 0, data);
        if (!data_chunks.has_value()) {
            result->blockers.append(m_blockers);
            return false;
        }
        const auto zero_chunks =
            zeroStaleTail(target.record, target.selector, static_cast<uint64_t>(data.size()));
        if (!zero_chunks.has_value()) {
            result->blockers.append(m_blockers);
            return false;
        }
        const auto metadata_chunks = updateCatalogFileForkLogicalSize(
            target.record, target.selector, static_cast<uint64_t>(data.size()));
        if (!metadata_chunks.has_value()) {
            result->blockers.append(m_blockers);
            return false;
        }

        HfsForkData resized_fork = target.fork;
        resized_fork.logical_size = static_cast<uint64_t>(data.size());
        const auto after = readForkBytes(
            resized_fork, target.record.catalog_id, target.forkType, 0, resized_fork.logical_size);
        if (!after.has_value()) {
            result->blockers.append(m_blockers);
            return false;
        }
        if (*after != data) {
            result->blockers.append(
                QStringLiteral("HFS+ resize write read-back verification failed"));
            result->blockers.append(m_blockers);
            return false;
        }

        result->after_sha256 = sha256Hex(*after);
        result->bytes_written = static_cast<uint64_t>(data.size());
        result->chunks_written = *data_chunks + *zero_chunks + *metadata_chunks;
        return true;
    }

    [[nodiscard]] PartitionHfsFileWriteResult replaceCatalogForkWithAllocationGrowth(
        const QString& path,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options,
        HfsForkSelector selector) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockers(data, options, &result.blockers);
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.catalog_id = record->catalog_id;
        const auto plan =
            prepareForkAllocationGrowth(*record, data, options, selector, &result.blockers);
        if (!plan.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }

        const auto before = readCatalogForkBytes(*record, selector, &result.blockers);
        if (!before.has_value()) {
            return result;
        }
        result.before_sha256 = sha256Hex(*before);

        const auto chunksWritten =
            writeForkAllocationGrowthPlan(*record, selector, data, *plan, &result.blockers);
        if (!chunksWritten.has_value()) {
            return result;
        }

        const auto after =
            readBackForkAllocationGrowth(*record, selector, data, *plan, &result.blockers);
        if (!after.has_value()) {
            return result;
        }
        if (!appendForkGrowthCounterReadBack(plan->allocated_blocks, &result)) {
            return result;
        }

        result.after_sha256 = sha256Hex(*after);
        result.bytes_written = static_cast<uint64_t>(data.size());
        result.chunks_written = *chunksWritten;
        result.warnings = m_warnings;
        result.warnings.append(
            plan->extents_mutation.has_value()
                ? QStringLiteral("HFS+ %1 grew by allocating %2 with %3")
                      .arg(hfsForkLabel(selector),
                           newBlocksCount(plan->allocated_blocks),
                           extentsOverflowRecords(plan->overflow_records.size()))
                : QStringLiteral("HFS+ %1 grew by allocating %2 inside initial extent records")
                      .arg(hfsForkLabel(selector), newBlocksCount(plan->allocated_blocks)));
        syncAlternateVolumeHeader(&result);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] std::optional<QByteArray> readCatalogForkBytes(const HfsCatalogRecord& record,
                                                                 HfsForkSelector selector,
                                                                 QStringList* blockers) {
        const auto& fork = catalogForkFor(record, selector);
        const uint8_t forkType = catalogForkType(selector);
        const uint64_t size = catalogForkSize(record, selector);
        const auto bytes = readForkBytes(fork, record.catalog_id, forkType, 0, size);
        if (!bytes.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        return bytes;
    }

    [[nodiscard]] std::optional<int> writeForkAllocationGrowthPlan(
        const HfsCatalogRecord& record,
        HfsForkSelector selector,
        const QByteArray& data,
        const HfsForkAllocationGrowthPlan& plan,
        QStringList* blockers) {
        const uint8_t forkType = catalogForkType(selector);
        const auto data_chunks =
            writeForkBytesWithinAllocated(plan.new_fork, record.catalog_id, forkType, 0, data);
        if (!data_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto slack_chunks = zeroForkAllocationSlack(
            plan.new_fork, record.catalog_id, forkType, static_cast<uint64_t>(data.size()));
        if (!slack_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto bitmap_chunks = writeUpdatedAllocationBitmapBytes(plan.allocation_bytes);
        if (!bitmap_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        int extents_chunks = 0;
        if (plan.extents_mutation.has_value()) {
            const auto tree_chunks = applyExtentsTreeMutation(*plan.extents_mutation, blockers);
            if (!tree_chunks.has_value()) {
                return std::nullopt;
            }
            extents_chunks = *tree_chunks;
        }
        const auto metadata_chunks = updateCatalogFileForkData(record, selector, plan.new_fork);
        if (!metadata_chunks.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        const auto free_block_chunks =
            writeVolumeHeaderCounter(kHfsFreeBlocksOffset,
                                     m_volume.free_blocks,
                                     -static_cast<int>(plan.allocated_blocks),
                                     blockers);
        if (!free_block_chunks.has_value()) {
            return std::nullopt;
        }
        return *data_chunks + *slack_chunks + *bitmap_chunks + extents_chunks + *metadata_chunks +
               *free_block_chunks;
    }

    [[nodiscard]] std::optional<QByteArray> readBackForkAllocationGrowth(
        const HfsCatalogRecord& record,
        HfsForkSelector selector,
        const QByteArray& expected,
        const HfsForkAllocationGrowthPlan& plan,
        QStringList* blockers) {
        const uint8_t forkType = catalogForkType(selector);
        const auto after = readForkBytes(
            plan.new_fork, record.catalog_id, forkType, 0, plan.new_fork.logical_size);
        if (!after.has_value()) {
            blockers->append(m_blockers);
            return std::nullopt;
        }
        if (*after != expected) {
            blockers->append(
                QStringLiteral("HFS+ allocation-growth read-back verification failed"));
            blockers->append(m_blockers);
            return std::nullopt;
        }
        return after;
    }

    [[nodiscard]] PartitionHfsFileWriteResult truncateCatalogForkWithinAllocatedBlocks(
        const QString& path,
        const PartitionHfsFileWriteOptions& options,
        HfsForkSelector selector) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendTruncateOptionBlockers(options, &result.blockers);
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.catalog_id = record->catalog_id;
        appendWriterResizeRecordBlockers(
            *record, QByteArray(), options, selector, &result.blockers);
        if (!result.blockers.isEmpty()) {
            result.blockers.append(m_blockers);
            return result;
        }

        const auto& fork = catalogForkFor(*record, selector);
        const uint8_t forkType = catalogForkType(selector);
        const uint64_t fork_size = catalogForkSize(*record, selector);
        const auto before = readForkBytes(fork, record->catalog_id, forkType, 0, fork_size);
        if (!before.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        result.before_sha256 = sha256Hex(*before);
        const auto zero_chunks = zeroStaleTail(*record, selector, 0);
        if (!zero_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }
        const auto metadata_chunks = updateCatalogFileForkLogicalSize(*record, selector, 0);
        if (!metadata_chunks.has_value()) {
            result.blockers.append(m_blockers);
            return result;
        }

        HfsForkData truncated_fork = fork;
        truncated_fork.logical_size = 0;
        const auto after = readForkBytes(truncated_fork, record->catalog_id, forkType, 0, 0);
        if (!after.has_value() || !after->isEmpty()) {
            result.blockers.append(QStringLiteral("HFS+ truncate read-back verification failed"));
            result.blockers.append(m_blockers);
            return result;
        }
        result.after_sha256 = sha256Hex(*after);
        result.chunks_written = *zero_chunks + *metadata_chunks;
        result.warnings = m_warnings;
        result.warnings.append(
            QStringLiteral("HFS+ %1 truncated to zero bytes inside already allocated blocks")
                .arg(hfsForkLabel(selector)));
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsAttributeReadResult attributeBaseResult(uint32_t fileId,
                                                                      const QString& name) const {
        PartitionHfsAttributeReadResult result;
        result.file_system = m_volume.file_system;
        result.warnings = m_warnings;
        result.file_id = fileId;
        result.attribute_name = name.trimmed();
        return result;
    }

    static void appendAttributeReadRequestBlockers(uint32_t fileId,
                                                   const QString& name,
                                                   uint64_t maxBytes,
                                                   QStringList* blockers) {
        if (fileId == 0) {
            blockers->append(QStringLiteral("HFS+ attribute file ID is required"));
        }
        const QString trimmed = name.trimmed();
        if (trimmed.isEmpty()) {
            blockers->append(QStringLiteral("HFS+ attribute name is required"));
        }
        if (trimmed.size() > kHfsMaximumAttributeNameChars || trimmed.contains(QChar::Null)) {
            blockers->append(QStringLiteral("Unsupported HFS+ attribute name"));
        }
        if (maxBytes == 0 || maxBytes > kMaxForkReadBytes) {
            blockers->append(QStringLiteral("HFS+ attribute read cap is invalid"));
        }
    }

    static void appendAttributeWriteRequestBlockers(uint32_t fileId,
                                                    const QString& name,
                                                    const QByteArray& data,
                                                    const PartitionHfsFileWriteOptions& options,
                                                    QStringList* blockers) {
        appendAttributeReadRequestBlockers(fileId, name, options.max_write_bytes, blockers);
        if (static_cast<uint64_t>(data.size()) > options.max_write_bytes ||
            options.max_write_bytes == 0) {
            blockers->append(
                QStringLiteral("HFS+ attribute write payload exceeds configured write cap"));
        }
    }

    [[nodiscard]] std::optional<HfsDecmpfsHeader> readDecmpfsHeaderForRecord(
        const HfsCatalogRecord& record,
        uint64_t maxBytes,
        QByteArray* attributeData,
        QStringList* blockers) {
        const auto attribute = readAttributeValue(record.catalog_id,
                                                  QLatin1String(kHfsDecmpfsAttributeName),
                                                  kMaxForkReadBytes);
        if (!attribute.ok) {
            blockers->append(QStringLiteral("HFS+ decmpfs attribute read failed"));
            blockers->append(attribute.blockers);
            return std::nullopt;
        }
        const auto header = parseDecmpfsHeader(attribute.data);
        if (!header.has_value()) {
            blockers->append(QStringLiteral("HFS+ decmpfs attribute header is invalid"));
            return std::nullopt;
        }
        if (header->uncompressed_size > maxBytes) {
            blockers->append(
                QStringLiteral(
                    "Selected HFS+ compressed file is larger than the read cap (%1 > %2 bytes)")
                    .arg(header->uncompressed_size)
                    .arg(maxBytes));
            return std::nullopt;
        }
        if (header->uncompressed_size > kHfsDecmpfsMaxSupportedBytes) {
            blockers->append(QStringLiteral("HFS+ decmpfs payload exceeds supported size"));
            return std::nullopt;
        }
        if (attributeData) {
            *attributeData = attribute.data;
        }
        return header;
    }

    [[nodiscard]] static std::optional<QByteArray> decodeCompressedInlineFile(
        const HfsDecmpfsHeader& header,
        const QByteArray& attribute_data,
        PartitionHfsFileReadResult* result) {
        const QByteArray payload = attribute_data.mid(kHfsDecmpfsHeaderBytes);
        const auto decoded = decodeDecmpfsCodecChunk(
            header.compression_type, payload, static_cast<uint32_t>(header.uncompressed_size));
        if (!decoded.has_value()) {
            result->blockers.append(
                QStringLiteral("HFS+ decmpfs inline payload failed to decompress"));
            return std::nullopt;
        }
        result->warnings.append(
            QStringLiteral("HFS+ decmpfs type-%1 compressed file was decompressed (%2 bytes)")
                .arg(header.compression_type)
                .arg(header.uncompressed_size));
        return decoded;
    }

    [[nodiscard]] std::optional<QByteArray> decodeCompressedResourceFile(
        const HfsCatalogRecord& record,
        const HfsDecmpfsHeader& header,
        PartitionHfsFileReadResult* result) {
        const auto fork =
            readCatalogForkBytes(record, HfsForkSelector::Resource, &result->blockers);
        if (!fork.has_value()) {
            return std::nullopt;
        }
        QString decode_error;
        const auto decoded =
            decmpfsTypeUsesChunkedOffsetTable(header.compression_type)
                ? decodeDecmpfsChunkedResourceFork(
                      header.compression_type, *fork, header.uncompressed_size, &decode_error)
                : decodeDecmpfsResourceFork(*fork, header.uncompressed_size, &decode_error);
        if (!decoded.has_value()) {
            result->blockers.append(QStringLiteral("HFS+ %1").arg(decode_error));
            return std::nullopt;
        }
        result->warnings.append(
            QStringLiteral("HFS+ decmpfs type-%1 compressed file was decompressed (%2 bytes)")
                .arg(header.compression_type)
                .arg(header.uncompressed_size));
        return decoded;
    }

    [[nodiscard]] bool maybeReadCompressedCatalogFile(const HfsCatalogRecord& record,
                                                      HfsForkSelector selector,
                                                      uint64_t maxBytes,
                                                      PartitionHfsFileReadResult* result) {
        if (selector != HfsForkSelector::Data || record.data_size != 0 ||
            record.data_fork.total_blocks != 0) {
            return false;
        }
        const auto compressed = tryReadCompressedFile(record, maxBytes, result);
        if (compressed.has_value()) {
            result->data = *compressed;
            result->blockers.append(m_blockers);
            result->ok = result->blockers.isEmpty();
            return true;
        }
        if (!result->blockers.isEmpty()) {
            result->blockers.append(m_blockers);
            return true;
        }
        return false;
    }

    [[nodiscard]] std::optional<QByteArray> tryReadCompressedFile(
        const HfsCatalogRecord& record, uint64_t maxBytes, PartitionHfsFileReadResult* result) {
        if (!fileHasAttribute(record.catalog_id, QLatin1String(kHfsDecmpfsAttributeName))) {
            return std::nullopt;
        }
        QByteArray attribute_data;
        const auto header =
            readDecmpfsHeaderForRecord(record, maxBytes, &attribute_data, &result->blockers);
        if (!header.has_value()) {
            return std::nullopt;
        }
        if (decmpfsTypeIsInline(header->compression_type)) {
            return decodeCompressedInlineFile(*header, attribute_data, result);
        }
        if (decmpfsTypeIsResource(header->compression_type)) {
            return decodeCompressedResourceFile(record, *header, result);
        }
        result->blockers.append(QStringLiteral("HFS+ decmpfs compression type %1 is not supported")
                                    .arg(header->compression_type));
        return std::nullopt;
    }

    [[nodiscard]] std::optional<HfsCatalogRecord> resolveCompressedReplaceTarget(
        const QString& path, PartitionHfsFileWriteResult* result) {
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            result->blockers.append(m_blockers);
            return std::nullopt;
        }
        result->catalog_id = record->catalog_id;
        if (!record->regularFile() || record->data_size != 0 ||
            record->data_fork.total_blocks != 0) {
            result->blockers.append(QStringLiteral(
                "HFS+ compressed-file replacement requires a decmpfs-compressed file"));
            return std::nullopt;
        }
        PartitionHfsFileReadResult before = baseResult();
        const auto before_data =
            tryReadCompressedFile(*record, kHfsDecmpfsMaxSupportedBytes, &before);
        if (!before_data.has_value()) {
            result->blockers.append(QStringLiteral(
                "HFS+ compressed-file replacement requires a readable supported decmpfs payload"));
            result->blockers.append(before.blockers);
            return std::nullopt;
        }
        result->before_sha256 = sha256Hex(*before_data);
        return record;
    }

    struct HfsCompressedReplaceRequest {
        QString path;
        const HfsCatalogRecord* record{nullptr};
        const QByteArray* data{nullptr};
        const PartitionHfsFileWriteOptions* options{nullptr};
    };

    [[nodiscard]] std::optional<int> writeCompressedInlineReplacement(
        uint32_t compressionType,
        const HfsCatalogRecord& record,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options,
        QStringList* blockers) {
        QByteArray new_attribute = decmpfsHeaderBytes(compressionType,
                                                      static_cast<uint64_t>(data.size()));
        new_attribute.append(encodeDecmpfsCodecChunk(compressionType, data));
        const auto attr_write = replaceInlineAttributeValue(
            record.catalog_id, QLatin1String(kHfsDecmpfsAttributeName), new_attribute, options);
        if (!attr_write.ok) {
            blockers->append(attr_write.blockers);
            return std::nullopt;
        }
        return attr_write.chunks_written;
    }

    [[nodiscard]] std::optional<int> writeCompressedResourceReplacement(
        uint32_t compressionType,
        const HfsCompressedReplaceRequest& request,
        QStringList* blockers) {
        const QByteArray& data = *request.data;
        const QByteArray forkBytes = decmpfsTypeUsesChunkedOffsetTable(compressionType)
                                         ? buildDecmpfsChunkedResourceFork(compressionType, data)
                                         : buildDecmpfsResourceFork(data);
        const auto allocatedBytes = forkAllocatedBytes(request.record->resource_fork);
        if (!allocatedBytes.has_value()) {
            blockers->append(
                QStringLiteral("HFS+ compressed resource fork allocation is unavailable"));
            return std::nullopt;
        }
        const auto fork_write =
            static_cast<uint64_t>(forkBytes.size()) <= *allocatedBytes
                ? replaceCatalogForkWithinAllocatedBlocks(
                      request.path, forkBytes, *request.options, HfsForkSelector::Resource)
                : replaceCatalogForkWithAllocationGrowth(
                      request.path, forkBytes, *request.options, HfsForkSelector::Resource);
        if (!fork_write.ok) {
            blockers->append(fork_write.blockers);
            return std::nullopt;
        }
        const QByteArray new_attribute = decmpfsHeaderBytes(compressionType,
                                                            static_cast<uint64_t>(data.size()));
        const auto attr_write = replaceInlineAttributeValue(request.record->catalog_id,
                                                            QLatin1String(kHfsDecmpfsAttributeName),
                                                            new_attribute,
                                                            *request.options);
        if (!attr_write.ok) {
            blockers->append(attr_write.blockers);
            return std::nullopt;
        }
        return fork_write.chunks_written + attr_write.chunks_written;
    }

    [[nodiscard]] std::optional<int> writeCompressedReplacementForType(
        uint32_t compressionType,
        const HfsCompressedReplaceRequest& request,
        QStringList* blockers) {
        if (decmpfsTypeIsInline(compressionType)) {
            return writeCompressedInlineReplacement(
                compressionType, *request.record, *request.data, *request.options, blockers);
        }
        if (decmpfsTypeIsResource(compressionType)) {
            return writeCompressedResourceReplacement(compressionType, request, blockers);
        }
        blockers->append(QStringLiteral("HFS+ decmpfs compression type %1 is not supported")
                             .arg(compressionType));
        return std::nullopt;
    }

public:
    [[nodiscard]] PartitionHfsFileWriteResult replaceCompressedFileContent(
        const QString& path, const QByteArray& data, const PartitionHfsFileWriteOptions& options) {
        PartitionHfsFileWriteResult result;
        result.file_system = m_volume.file_system;
        result.path = normalizedDisplayPath(path);
        result.evidence_id = options.evidence_id;
        appendWriterOptionBlockers(data, options, &result.blockers);
        if (!options.allow_compressed_file_mutation) {
            result.blockers.append(
                QStringLiteral("HFS+ compressed-file replacement requires explicit compressed-file "
                               "mutation opt-in"));
        }
        if (static_cast<uint64_t>(data.size()) > kHfsDecmpfsMaxSupportedBytes) {
            result.blockers.append(QStringLiteral("HFS+ decmpfs payload exceeds supported size"));
        }
        if (!result.blockers.isEmpty()) {
            return result;
        }
        const auto record = resolveCompressedReplaceTarget(path, &result);
        if (!record.has_value()) {
            return result;
        }
        QByteArray attribute_data;
        const auto header = readDecmpfsHeaderForRecord(
            *record, kHfsDecmpfsMaxSupportedBytes, &attribute_data, &result.blockers);
        if (!header.has_value()) {
            return result;
        }
        const auto chunks = writeCompressedReplacementForType(
            header->compression_type,
            {.path = path, .record = &*record, .data = &data, .options = &options},
            &result.blockers);
        if (!chunks.has_value()) {
            return result;
        }

        const auto read_back = readCatalogFileFork(
            result.path,
            std::max<uint64_t>(options.max_write_bytes, static_cast<uint64_t>(data.size())),
            HfsForkSelector::Data);
        if (!read_back.ok || read_back.data != data) {
            result.blockers.append(
                QStringLiteral("HFS+ compressed-file replacement read-back verification failed"));
            result.blockers.append(read_back.blockers);
            result.blockers.append(m_blockers);
            return result;
        }
        result.after_sha256 = sha256Hex(read_back.data);
        result.bytes_written = static_cast<uint64_t>(data.size());
        result.chunks_written = *chunks;
        result.warnings.append(m_warnings);
        result.warnings.append(QStringLiteral("HFS+ decmpfs type-%1 compressed file content was "
                                              "replaced with read-back decompression proof")
                                   .arg(header->compression_type));
        result.ok = result.blockers.isEmpty();
        return result;
    }

private:
    // Resolve a hard-link alias ('hlnk'/'hfs+') to the inode that holds the real
    // data. The inode is the file named iNode<special> inside the reserved
    // `\0\0\0\0HFS+ Private Data` metadata directory at the volume root. Mirrors the
    // macOS kernel, which reads every alias's content through this indirection.
    [[nodiscard]] std::optional<HfsCatalogRecord> resolveHardLinkInode(
        const HfsCatalogRecord& alias) {
        const auto private_dir = findChild(kHfsRootFolderId, hfsPrivateDataDirName());
        if (!private_dir.has_value() || !private_dir->directory()) {
            m_blockers.append(
                QStringLiteral("HFS+ hard-link metadata directory is missing for alias %1")
                    .arg(alias.name));
            return std::nullopt;
        }
        const QString inodeName = QStringLiteral("iNode%1").arg(alias.bsd_special);
        const auto inode = findChild(private_dir->catalog_id, inodeName);
        if (!inode.has_value()) {
            m_blockers.append(
                QStringLiteral("HFS+ hard-link inode %1 referenced by alias %2 was not found")
                    .arg(inodeName, alias.name));
            return std::nullopt;
        }
        if (!inode->regularFile()) {
            m_blockers.append(
                QStringLiteral("HFS+ hard-link inode %1 is not a regular file").arg(inodeName));
            return std::nullopt;
        }
        return inode;
    }

    // Resolve a path to the record whose fork a read should return: the file
    // itself, or - for a hard-link alias, which carries no data of its own - the
    // shared inode in the private metadata directory (the same indirection the
    // macOS kernel follows). Sets result blockers and returns nullopt on failure.
    [[nodiscard]] std::optional<HfsCatalogRecord> resolveReadTargetRecord(
        const QString& path, PartitionHfsFileReadResult* result) {
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            result->blockers = m_blockers;
            return std::nullopt;
        }
        if (!record->regularFile()) {
            result->blockers.append(QStringLiteral("Selected HFS+ path is not a regular file"));
            result->blockers.append(m_blockers);
            return std::nullopt;
        }
        if (!record->hardLinkAlias()) {
            return record;
        }
        const auto inode = resolveHardLinkInode(*record);
        if (!inode.has_value()) {
            result->blockers = m_blockers;
            return std::nullopt;
        }
        return inode;
    }

    [[nodiscard]] PartitionHfsFileReadResult readCatalogFileFork(const QString& path,
                                                                 uint64_t maxBytes,
                                                                 HfsForkSelector selector) {
        PartitionHfsFileReadResult result = baseResult();
        // The effective record may be the inode behind a hard-link alias; it can
        // itself be decmpfs-compressed, so run the normal compression + fork path.
        const auto target = resolveReadTargetRecord(path, &result);
        if (!target.has_value()) {
            return result;
        }
        const HfsCatalogRecord& effective = *target;
        if (maybeReadCompressedCatalogFile(effective, selector, maxBytes, &result)) {
            return result;
        }
        const bool resource = selector == HfsForkSelector::Resource;
        const uint64_t fork_size = resource ? effective.resource_size : effective.data_size;
        if (fork_size > maxBytes) {
            result.blockers.append(
                QStringLiteral("Selected HFS+ %1 is larger than the read cap (%2 > %3 bytes)")
                    .arg(resource ? QStringLiteral("resource fork") : QStringLiteral("file"))
                    .arg(fork_size)
                    .arg(maxBytes));
            result.blockers.append(m_blockers);
            return result;
        }
        const auto bytes = readForkBytes(resource ? effective.resource_fork : effective.data_fork,
                                         effective.catalog_id,
                                         resource ? kHfsResourceForkType : kHfsDataForkType,
                                         0,
                                         fork_size);
        if (!bytes.has_value()) {
            result.blockers = m_blockers;
            return result;
        }
        result.data = *bytes;
        result.blockers = m_blockers;
        result.warnings.append(m_warnings);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    void appendWriterOptionBlockers(const QByteArray& data,
                                    const PartitionHfsFileWriteOptions& options,
                                    QStringList* blockers) {
        appendWriterActivationBlockers(options, blockers);
        appendWriterDeviceBlockers(blockers);
        appendWriterPayloadBlockers(data, options, blockers);
        appendWriterVolumeBlockers(options, blockers);
    }

    void appendWriterOptionBlockersForSource(const HfsForkDataSource& source,
                                             const PartitionHfsFileWriteOptions& options,
                                             QStringList* blockers) {
        appendWriterActivationBlockers(options, blockers);
        appendWriterDeviceBlockers(blockers);
        appendWriterPayloadBlockersForSize(source.size(), options, blockers);
        appendWriterVolumeBlockers(options, blockers);
    }

    void appendTruncateOptionBlockers(const PartitionHfsFileWriteOptions& options,
                                      QStringList* blockers) {
        appendWriterActivationBlockers(options, blockers);
        appendWriterDeviceBlockers(blockers);
        if (options.max_write_bytes == 0) {
            blockers->append(QStringLiteral("HFS+ truncate requires a nonzero write cap"));
        }
        appendWriterVolumeBlockers(options, blockers);
    }

    static void appendWriterActivationBlockers(const PartitionHfsFileWriteOptions& options,
                                               QStringList* blockers) {
        if (!options.enable_writer) {
            blockers->append(QStringLiteral("HFS+ writer is not enabled"));
        }
        if (!options.target_write_confirmed) {
            blockers->append(QStringLiteral("HFS+ write requires explicit target confirmation"));
        }
        if (options.evidence_id.trimmed().isEmpty()) {
            blockers->append(QStringLiteral("HFS+ write requires an evidence ID"));
        }
    }

    void appendWriterDeviceBlockers(QStringList* blockers) const {
        if (!m_device || !m_device->isWritable()) {
            blockers->append(QStringLiteral("Writable HFS+ device or image is required"));
        }
    }

    static void appendWriterPayloadBlockers(const QByteArray& data,
                                            const PartitionHfsFileWriteOptions& options,
                                            QStringList* blockers) {
        appendWriterPayloadBlockersForSize(static_cast<uint64_t>(data.size()), options, blockers);
    }

    static void appendWriterPayloadBlockersForSize(uint64_t size,
                                                   const PartitionHfsFileWriteOptions& options,
                                                   QStringList* blockers) {
        if (size == 0) {
            blockers->append(QStringLiteral("HFS+ write payload is empty"));
        }
        if (size > options.max_write_bytes || options.max_write_bytes == 0) {
            blockers->append(QStringLiteral("HFS+ write payload exceeds configured write cap"));
        }
    }

    void appendWriterVolumeBlockers(const PartitionHfsFileWriteOptions& options,
                                    QStringList* blockers) {
        if ((m_volume.attributes & kHfsVolumeJournaledMask) != 0) {
            if (!options.allow_journaled_volume) {
                blockers->append(QStringLiteral(
                    "HFS+ journaled volume write requires explicit journal override"));
            } else {
                // allow_journaled_volume is a required opt-in, NOT proof that the journal has
                // nothing pending. On a volume that was not cleanly unmounted (start != end) macOS
                // replays its queued transactions over the very blocks we are about to commit, at
                // the next mount -- silently reverting the write. Prove the journal is empty; fail
                // closed if it has pending transactions or cannot be read.
                QStringList journal_blockers;
                const auto state = loadJournalState(&journal_blockers);
                if (!state.has_value()) {
                    blockers->append(
                        QStringLiteral("HFS+ journaled volume write refused: the "
                                       "journal state could not be read"));
                    blockers->append(journal_blockers);
                } else if (!state->needs_init && state->start != state->end) {
                    blockers->append(QStringLiteral(
                        "HFS+ journaled volume has pending transactions (the journal is not "
                        "empty); "
                        "writing now would be reverted by journal replay at the next mount"));
                }
            }
        }
        if ((m_volume.attributes & kHfsVolumeInconsistentMask) != 0) {
            blockers->append(QStringLiteral("HFS+ inconsistent volume writes are blocked"));
        }
        if (m_volume.wrapped && !options.allow_wrapped_volume) {
            blockers->append(QStringLiteral("Wrapped HFS+ volume writes are blocked by default"));
        }
    }

    [[nodiscard]] static const HfsForkData& catalogForkFor(const HfsCatalogRecord& record,
                                                           HfsForkSelector selector) {
        return selector == HfsForkSelector::Resource ? record.resource_fork : record.data_fork;
    }

    [[nodiscard]] static uint64_t catalogForkSize(const HfsCatalogRecord& record,
                                                  HfsForkSelector selector) {
        return selector == HfsForkSelector::Resource ? record.resource_size : record.data_size;
    }

    [[nodiscard]] static uint8_t catalogForkType(HfsForkSelector selector) {
        return selector == HfsForkSelector::Resource ? kHfsResourceForkType : kHfsDataForkType;
    }

    [[nodiscard]] static qsizetype catalogForkRecordOffset(HfsForkSelector selector) {
        return selector == HfsForkSelector::Resource ? kHfsCatalogFileResourceForkOffset
                                                     : kHfsCatalogFileDataForkOffset;
    }

    [[nodiscard]] static QString hfsForkLabel(HfsForkSelector selector) {
        return selector == HfsForkSelector::Resource ? QStringLiteral("resource fork")
                                                     : QStringLiteral("data fork");
    }

    [[nodiscard]] static QString allocatedDataForkBlocks(qint64 count) {
        return countOf(count,
                       QStringLiteral("allocated data-fork block"),
                       QStringLiteral("allocated data-fork blocks"));
    }

    [[nodiscard]] static QString extentsOverflowRecords(qint64 count) {
        return countOf(count,
                       QStringLiteral("extents-overflow record"),
                       QStringLiteral("extents-overflow records"));
    }

    [[nodiscard]] static QString newBlocksCount(qint64 count) {
        return countOf(count, QStringLiteral("new block"), QStringLiteral("new blocks"));
    }

    [[nodiscard]] static QString allocatedForkResizeWarning(HfsForkSelector selector) {
        return QStringLiteral("HFS+ %1 length changed only within already allocated blocks")
            .arg(hfsForkLabel(selector));
    }

    // True when the data fork can be overwritten in place: its stored logical size matches the
    // catalog data size, the fork is non-empty, and it actually carries extents. Any of these
    // failing means a same-size in-place write has no safe target -- the caller reports it blocked.
    [[nodiscard]] static bool dataForkWritableInPlace(const HfsCatalogRecord& record) {
        return record.data_fork.logical_size == record.data_size &&
               record.data_fork.logical_size != 0 && !record.data_fork.extents.isEmpty();
    }

    void appendWriterRecordBlockers(const HfsCatalogRecord& record,
                                    const QByteArray& data,
                                    const PartitionHfsFileWriteOptions& options,
                                    QStringList* blockers) {
        if (!record.regularFile()) {
            blockers->append(QStringLiteral("Selected HFS+ path is not a regular file"));
            return;
        }
        if (record.data_size != static_cast<uint64_t>(data.size())) {
            blockers->append(QStringLiteral(
                "HFS+ arbitrary write currently requires exact same-size data-fork replacement"));
        }
        if (!dataForkWritableInPlace(record)) {
            blockers->append(QStringLiteral("HFS+ data fork is not writable in-place"));
        }
        if (!forkCoveredByInitialExtents(record.data_fork) && m_overflow_extents.isEmpty()) {
            blockers->append(QStringLiteral("HFS+ overflow extents are required for this file"));
        }
        if (!options.allow_compressed_file_mutation &&
            fileHasAttribute(record.catalog_id, QStringLiteral("com.apple.decmpfs"))) {
            blockers->append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
        // Preflight the data-fork extents: every extent must be in range, must not be allocation
        // block 0 (the boot blocks / volume header live there), and must not overlap metadata. A
        // crafted catalog record could otherwise point the fork at block 0 and this same-size
        // in-place write would land caller bytes over the volume header. Same check the growth and
        // fork-attribute paths already run; the read-back re-reads through the SAME extents, so it
        // cannot catch this on its own.
        if (!writableForkExtentsForGrowth(record, HfsForkSelector::Data, blockers).has_value()) {
            return;
        }
    }

    void appendWriterResizeRecordBlockers(const HfsCatalogRecord& record,
                                          const QByteArray& data,
                                          const PartitionHfsFileWriteOptions& options,
                                          HfsForkSelector selector,
                                          QStringList* blockers) {
        appendWriterRecordSharedBlockers(record, options, selector, blockers);
        if (!blockers->isEmpty()) {
            return;
        }
        const uint64_t payloadBytes = static_cast<uint64_t>(data.size());
        const auto& fork = catalogForkFor(record, selector);
        const uint64_t fork_size = catalogForkSize(record, selector);
        const QString fork_label = hfsForkLabel(selector);
        const auto allocatedBytes = forkAllocatedBytes(fork);
        if (!allocatedBytes.has_value() || *allocatedBytes == 0) {
            blockers->append(QStringLiteral("HFS+ %1 allocation is not writable").arg(fork_label));
            return;
        }
        if (payloadBytes > *allocatedBytes) {
            blockers->append(
                QStringLiteral(
                    "HFS+ %1 allocated-block replacement cannot grow beyond existing allocation")
                    .arg(fork_label));
        }
        if (record.catalog_data_offset == 0) {
            blockers->append(QStringLiteral("HFS+ catalog file record location is unavailable"));
        }
        if (payloadBytes < fork_size && fork_size - payloadBytes > options.max_write_bytes) {
            blockers->append(
                QStringLiteral("HFS+ stale-tail zeroing exceeds configured write cap"));
        }
    }

    void appendWriterRecordSharedBlockers(const HfsCatalogRecord& record,
                                          const PartitionHfsFileWriteOptions& options,
                                          HfsForkSelector selector,
                                          QStringList* blockers) {
        if (!record.regularFile()) {
            blockers->append(QStringLiteral("Selected HFS+ path is not a regular file"));
            return;
        }
        const auto& fork = catalogForkFor(record, selector);
        const QString fork_label = hfsForkLabel(selector);
        if (fork.logical_size == 0 || fork.extents.isEmpty()) {
            blockers->append(QStringLiteral("HFS+ %1 is not writable in-place").arg(fork_label));
        }
        if (!forkCoveredByInitialExtents(fork) && m_overflow_extents.isEmpty()) {
            blockers->append(QStringLiteral("HFS+ overflow extents are required for this file"));
        }
        if (!options.allow_compressed_file_mutation &&
            fileHasAttribute(record.catalog_id, QStringLiteral("com.apple.decmpfs"))) {
            blockers->append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
        // Preflight the fork's extents (in range, not allocation block 0, no metadata overlap) so a
        // crafted record cannot redirect this allocated-block replacement over the boot blocks or
        // volume header. Same check the growth and fork-attribute paths run.
        if (!writableForkExtentsForGrowth(record, selector, blockers).has_value()) {
            return;
        }
    }

    [[nodiscard]] std::optional<QVector<HfsExtent>> writableForkExtentsForGrowth(
        const HfsCatalogRecord& record, HfsForkSelector selector, QStringList* blockers) const {
        const auto& fork = catalogForkFor(record, selector);
        if (fork.total_blocks == 0) {
            return QVector<HfsExtent>();
        }
        const auto materialized =
            materializedForkExtents(fork, record.catalog_id, catalogForkType(selector), blockers);
        if (!materialized.has_value()) {
            return std::nullopt;
        }
        for (const auto& extent : *materialized) {
            if (!forkExtentLooksWritable(extent, hfsForkLabel(selector), blockers)) {
                return std::nullopt;
            }
        }
        return materialized;
    }

    [[nodiscard]] static QVector<HfsOverflowExtentRecord> overflowRecordsForCombinedExtents(
        const QVector<HfsExtent>& combinedExtents, uint32_t fileId, uint8_t forkType) {
        QVector<HfsOverflowExtentRecord> records;
        uint32_t coveredBlocks = 0;
        for (int index = 0; index < combinedExtents.size(); ++index) {
            if (index >= kHfsExtentCount) {
                const int group_offset = (index - kHfsExtentCount) % kHfsExtentCount;
                if (group_offset == 0) {
                    records.append(HfsOverflowExtentRecord{
                        .fork_type = forkType,
                        .file_id = fileId,
                        .start_block = coveredBlocks,
                        .extents = {},
                    });
                }
                records.last().extents.append(combinedExtents.at(index));
            }
            coveredBlocks += combinedExtents.at(index).block_count;
        }
        return records;
    }

    [[nodiscard]] std::optional<HfsForkAllocationGrowthPlan> prepareForkAllocationGrowth(
        const HfsCatalogRecord& record,
        const QByteArray& data,
        const PartitionHfsFileWriteOptions& options,
        HfsForkSelector selector,
        QStringList* blockers) {
        appendWriterAllocationGrowthRecordBlockers(record, data, options, selector, blockers);
        if (!blockers->isEmpty()) {
            return std::nullopt;
        }
        const auto oldExtents = writableForkExtentsForGrowth(record, selector, blockers);
        const auto required_blocks = requiredAllocationBlocksForBytes(data, blockers);
        if (!oldExtents.has_value() || !required_blocks.has_value()) {
            return std::nullopt;
        }
        const uint32_t old_blocks = catalogForkFor(record, selector).total_blocks;
        const uint32_t new_blocks = *required_blocks - old_blocks;
        const auto newExtents =
            findFreeAllocationExtents(new_blocks, hfsForkLabel(selector), blockers);
        if (!newExtents.has_value()) {
            return std::nullopt;
        }
        auto combinedExtents = *oldExtents;
        appendExtentsCoalesced(&combinedExtents, *newExtents);
        const auto allocationBytes = prepareAllocationBitmapSet(*newExtents, blockers);
        if (!allocationBytes.has_value()) {
            return std::nullopt;
        }
        HfsForkAllocationGrowthPlan plan{
            .record = record,
            .new_fork =
                HfsForkData{
                    .logical_size = static_cast<uint64_t>(data.size()),
                    .total_blocks = *required_blocks,
                    .extents = combinedExtents,
                },
            .allocated_extents = *newExtents,
            .allocation_bytes = *allocationBytes,
            .allocated_blocks = new_blocks,
            .allocated_bytes = static_cast<uint64_t>(new_blocks) * m_volume.block_size,
            .overflow_records = {},
            .extents_mutation = std::nullopt,
        };
        if (combinedExtents.size() > kHfsExtentCount) {
            plan.overflow_records = overflowRecordsForCombinedExtents(combinedExtents,
                                                                      record.catalog_id,
                                                                      catalogForkType(selector));
            const QVector<QPair<uint32_t, uint8_t>> removals{
                {record.catalog_id, catalogForkType(selector)},
            };
            const auto mutation =
                prepareExtentsTreeMutation(removals, plan.overflow_records, blockers);
            if (!mutation.has_value()) {
                return std::nullopt;
            }
            plan.extents_mutation = *mutation;
        }
        return plan;
    }

    void appendWriterAllocationGrowthRecordBlockers(const HfsCatalogRecord& record,
                                                    const QByteArray& data,
                                                    const PartitionHfsFileWriteOptions& options,
                                                    HfsForkSelector selector,
                                                    QStringList* blockers) {
        if (!record.regularFile()) {
            blockers->append(QStringLiteral("Selected HFS+ path is not a regular file"));
            return;
        }
        // A hard-link alias IS a regularFile(), and its own fork is empty (total_blocks == 0), so
        // the growth blockers below would sail through and stamp the newly allocated fork into the
        // ALIAS record while every reader keeps resolving the shared inode. Refuse -- an alias
        // write must target the inode (resolveHardLinkInode), exactly as the delete/read paths do.
        if (record.hardLinkAlias()) {
            blockers->append(
                QStringLiteral("HFS+ hard-link alias write must target the shared "
                               "inode, not the alias record"));
            return;
        }
        const auto& fork = catalogForkFor(record, selector);
        if (record.catalog_data_offset == 0) {
            blockers->append(QStringLiteral("HFS+ catalog file record location is unavailable"));
        }
        appendAllocationForkGrowthBlockers(blockers);
        appendRequiredAllocationGrowthBlockers(fork, data, selector, blockers);
        appendInitialExtentGrowthBlockers(fork, selector, blockers);
        appendCompressedFileGrowthBlocker(record, options, blockers);
    }

    void appendRequiredAllocationGrowthBlockers(const HfsForkData& fork,
                                                const QByteArray& data,
                                                HfsForkSelector selector,
                                                QStringList* blockers) const {
        const auto required_blocks = requiredAllocationBlocksForBytes(data, blockers);
        if (!required_blocks.has_value()) {
            return;
        }
        if (*required_blocks <= fork.total_blocks) {
            blockers->append(
                QStringLiteral("HFS+ %1 replacement does not require allocation growth")
                    .arg(hfsForkLabel(selector)));
            return;
        }
        if (*required_blocks - fork.total_blocks > m_volume.free_blocks) {
            blockers->append(QStringLiteral("HFS+ volume does not have enough free blocks"));
        }
    }

    static void appendInitialExtentGrowthBlockers(const HfsForkData& fork,
                                                  HfsForkSelector selector,
                                                  QStringList* blockers) {
        if (fork.total_blocks > 0 && fork.extents.isEmpty()) {
            blockers->append(QStringLiteral("HFS+ existing %1 extents are not available")
                                 .arg(hfsForkLabel(selector)));
        }
    }

    void appendCompressedFileGrowthBlocker(const HfsCatalogRecord& record,
                                           const PartitionHfsFileWriteOptions& options,
                                           QStringList* blockers) {
        if (!options.allow_compressed_file_mutation &&
            fileHasAttribute(record.catalog_id, QStringLiteral("com.apple.decmpfs"))) {
            blockers->append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
    }

    void appendAllocationForkGrowthBlockers(QStringList* blockers) const {
        if (m_volume.allocation_fork.logical_size == 0 ||
            m_volume.allocation_fork.total_blocks == 0 ||
            m_volume.allocation_fork.extents.isEmpty()) {
            blockers->append(
                QStringLiteral("HFS+ allocation bitmap fork is required for allocation growth"));
        }
    }

    [[nodiscard]] std::optional<uint32_t> requiredAllocationBlocksForBytes(
        const QByteArray& data, QStringList* blockers) const {
        return requiredAllocationBlocksForBytes(static_cast<uint64_t>(data.size()), blockers);
    }

    // Allocation block count is a pure function of the byte count, so the streamed create
    // path sizes its allocation from the payload size alone (no resident payload).
    [[nodiscard]] std::optional<uint32_t> requiredAllocationBlocksForBytes(
        uint64_t byte_count, QStringList* blockers) const {
        uint64_t rounded = 0;
        if (m_volume.block_size == 0 ||
            !checkedAdd(byte_count, m_volume.block_size - 1, &rounded)) {
            blockers->append(QStringLiteral("HFS+ allocation-growth size overflow"));
            return std::nullopt;
        }
        const uint64_t blocks = rounded / m_volume.block_size;
        if (blocks == 0 || blocks > std::numeric_limits<uint32_t>::max()) {
            blockers->append(QStringLiteral("HFS+ allocation-growth block count is unsupported"));
            return std::nullopt;
        }
        return static_cast<uint32_t>(blocks);
    }

    [[nodiscard]] std::optional<QVector<HfsExtent>> initialForkExtentsForAllocatedBlocks(
        const HfsForkData& fork, const QString& label, QStringList* blockers) const {
        QVector<HfsExtent> extents;
        if (fork.total_blocks == 0) {
            return extents;
        }
        uint32_t covered = 0;
        for (const auto& extent : fork.extents) {
            if (covered >= fork.total_blocks || extent.block_count == 0) {
                continue;
            }
            const uint32_t blockCount = std::min(extent.block_count, fork.total_blocks - covered);
            HfsExtent trimmed{extent.start_block, blockCount};
            if (!forkExtentLooksWritable(trimmed, label, blockers)) {
                return std::nullopt;
            }
            extents.append(trimmed);
            covered += blockCount;
        }
        if (covered != fork.total_blocks) {
            blockers->append(QStringLiteral("HFS+ %1 allocation growth requires existing "
                                            "allocation in initial extent records")
                                 .arg(label));
            return std::nullopt;
        }
        return extents;
    }

    [[nodiscard]] bool forkExtentLooksWritable(const HfsExtent& extent,
                                               const QString& label,
                                               QStringList* blockers) const {
        uint64_t end_block = 0;
        if (extent.block_count == 0 ||
            !checkedAdd(extent.start_block, extent.block_count, &end_block) ||
            end_block > m_volume.total_blocks) {
            blockers->append(QStringLiteral("HFS+ %1 extent is out of range").arg(label));
            return false;
        }
        if (extent.start_block == 0) {
            blockers->append(
                QStringLiteral(
                    "HFS+ %1 allocation growth blocks extents that include allocation block 0")
                    .arg(label));
            return false;
        }
        if (extentOverlapsMetadata(extent)) {
            blockers->append(
                QStringLiteral(
                    "HFS+ %1 allocation growth refuses extents that overlap metadata forks")
                    .arg(label));
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<QVector<HfsExtent>> findFreeAllocationExtents(
        uint32_t blocksNeeded, const QString& label, QStringList* blockers) {
        HfsFreeExtentScanState scan{
            .blocks_needed = blocksNeeded,
            .found_blocks = 0,
            .extents = {},
            .blockers = blockers,
        };
        uint64_t bitmap_offset = 0;
        const uint64_t bitmap_bytes = std::min<uint64_t>(m_volume.allocation_fork.logical_size,
                                                         (m_volume.total_blocks + 7ULL) / 8ULL);
        while (bitmap_offset < bitmap_bytes && scan.found_blocks < scan.blocks_needed) {
            const uint64_t chunk_size = std::min<uint64_t>(kHfsAllocationBitmapScanChunkBytes,
                                                           bitmap_bytes - bitmap_offset);
            const auto bytes = readForkBytes(m_volume.allocation_fork,
                                             kHfsAllocationFileId,
                                             kHfsDataForkType,
                                             bitmap_offset,
                                             chunk_size);
            if (!bytes.has_value()) {
                blockers->append(QStringLiteral("Unable to scan HFS+ allocation bitmap"));
                blockers->append(m_blockers);
                return std::nullopt;
            }
            appendFreeExtentsFromBitmapChunk(*bytes, bitmap_offset, label, &scan);
            if (!blockers->isEmpty()) {
                return std::nullopt;
            }
            bitmap_offset += chunk_size;
        }
        if (scan.found_blocks != scan.blocks_needed) {
            blockers->append(
                QStringLiteral("HFS+ allocation bitmap does not contain enough free blocks"));
            return std::nullopt;
        }
        return scan.extents;
    }

    void appendFreeExtentsFromBitmapChunk(const QByteArray& bytes,
                                          uint64_t bitmap_offset,
                                          const QString& label,
                                          HfsFreeExtentScanState* scan) const {
        for (qsizetype byte_index = 0;
             byte_index < bytes.size() && scan->found_blocks < scan->blocks_needed;
             ++byte_index) {
            const auto value = static_cast<quint8>(bytes.at(byte_index));
            const uint64_t byte_block_base = (bitmap_offset + static_cast<uint64_t>(byte_index)) *
                                             8ULL;
            for (uint32_t bit = 0; bit < kBitsPerByte && scan->found_blocks < scan->blocks_needed;
                 ++bit) {
                const uint64_t block = byte_block_base + bit;
                if (block >= m_volume.total_blocks) {
                    return;
                }
                const auto mask = static_cast<quint8>(0x80U >> bit);
                if (block == 0 || (value & mask) != 0) {
                    continue;
                }
                const HfsExtent candidate{
                    .start_block = static_cast<uint32_t>(block),
                    .block_count = 1,
                };
                if (!forkExtentLooksWritable(candidate, label, scan->blockers)) {
                    continue;
                }
                appendExtentCoalesced(&scan->extents, candidate);
                ++scan->found_blocks;
            }
        }
    }

    static void appendExtentsCoalesced(QVector<HfsExtent>* target,
                                       const QVector<HfsExtent>& extents) {
        for (const auto& extent : extents) {
            appendExtentCoalesced(target, extent);
        }
    }

    static void appendExtentCoalesced(QVector<HfsExtent>* target, const HfsExtent& extent) {
        if (extent.block_count == 0) {
            return;
        }
        if (!target->isEmpty()) {
            auto& last = target->last();
            const uint64_t last_end = static_cast<uint64_t>(last.start_block) + last.block_count;
            if (last_end == extent.start_block) {
                last.block_count += extent.block_count;
                return;
            }
        }
        target->append(extent);
    }

    [[nodiscard]] std::optional<QVector<HfsAllocationBitmapByte>> prepareAllocationBitmapSet(
        const QVector<HfsExtent>& extents, QStringList* blockers) {
        const auto bytes = loadAllocationBitmapBytes(extents, blockers);
        if (!bytes.has_value()) {
            return std::nullopt;
        }
        auto updated_bytes = *bytes;
        if (!setAllocationBits(extents, &updated_bytes, blockers)) {
            return std::nullopt;
        }
        return updated_bytes;
    }

    [[nodiscard]] static bool setAllocationBits(const QVector<HfsExtent>& extents,
                                                QVector<HfsAllocationBitmapByte>* bytes,
                                                QStringList* blockers) {
        for (const auto& extent : extents) {
            if (!setAllocationExtentBits(extent, bytes, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static bool setAllocationExtentBits(const HfsExtent& extent,
                                                      QVector<HfsAllocationBitmapByte>* bytes,
                                                      QStringList* blockers) {
        for (uint32_t block = 0; block < extent.block_count; ++block) {
            const uint64_t allocation_block = static_cast<uint64_t>(extent.start_block) + block;
            if (!setAllocationBlockBit(allocation_block, bytes, blockers)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static bool setAllocationBlockBit(uint64_t allocationBlock,
                                                    QVector<HfsAllocationBitmapByte>* bytes,
                                                    QStringList* blockers) {
        const uint64_t byte_offset = allocationBlock / 8U;
        const auto mask = static_cast<quint8>(0x80U >> (allocationBlock % 8U));
        auto* byte = allocationBitmapByte(bytes, byte_offset);
        if (!byte) {
            blockers->append(QStringLiteral("HFS+ allocation bitmap byte was not staged"));
            return false;
        }
        if ((byte->updated_value & mask) != 0) {
            blockers->append(QStringLiteral("HFS+ allocation bitmap block is already allocated"));
            return false;
        }
        byte->updated_value = static_cast<quint8>(byte->updated_value | mask);
        return true;
    }

    [[nodiscard]] bool fileHasAttribute(uint32_t fileId, const QString& name) {
        if (m_volume.attributes_fork.logical_size == 0 ||
            m_volume.attributes_fork.extents.isEmpty()) {
            return false;
        }
        const auto attributes = scanAttributeRecords(kPartitionHfsDefaultCheckRecordLimit);
        if (!attributes.has_value()) {
            // Fail CLOSED, by design: the mutation callers block when this returns true, so an
            // unscannable attributes tree must read as "assume the attribute is present" and
            // refuse the risky mutation rather than clobber a file whose attributes we could
            // not verify. (A blocker is recorded so the caller also fails on the scan error.)
            m_blockers.append(QStringLiteral("Unable to scan HFS+ attributes"));
            return true;
        }
        return std::any_of(attributes->parsed_records.cbegin(),
                           attributes->parsed_records.cend(),
                           [&](const HfsAttributeRecord& record) {
                               return record.file_id == fileId && record.name == name;
                           });
    }

    [[nodiscard]] bool fileHasAnyAttribute(uint32_t fileId) {
        if (m_volume.attributes_fork.logical_size == 0 ||
            m_volume.attributes_fork.extents.isEmpty()) {
            return false;
        }
        const auto attributes = scanAttributeRecords(kPartitionHfsDefaultCheckRecordLimit);
        if (!attributes.has_value()) {
            // Fail CLOSED, by design (see fileHasAttribute): the delete caller blocks when this
            // returns true, so an unscannable attributes tree reads as "assume attributes exist"
            // and refuses the delete rather than dropping a file whose attribute records we
            // could not enumerate.
            m_blockers.append(QStringLiteral("Unable to scan HFS+ attributes"));
            return true;
        }
        return std::any_of(attributes->parsed_records.cbegin(),
                           attributes->parsed_records.cend(),
                           [fileId](const HfsAttributeRecord& record) {
                               return record.file_id == fileId;
                           });
    }

    [[nodiscard]] std::optional<int> writeForkBytes(const HfsForkData& fork,
                                                    uint32_t fileId,
                                                    uint8_t forkType,
                                                    uint64_t offset,
                                                    const QByteArray& data) {
        if (!forkReadRequestIsValid(fork, offset, static_cast<uint64_t>(data.size()))) {
            m_blockers.append(QStringLiteral("Requested HFS+ fork write is out of range"));
            return std::nullopt;
        }
        if (!orderForkWrite(fork, fileId)) {
            return std::nullopt;
        }

        int chunks = 0;
        auto remaining = static_cast<uint64_t>(data.size());
        uint64_t cursor = offset;
        qsizetype dataOffset = 0;
        while (remaining > 0) {
            const uint64_t within_block = cursor % m_volume.block_size;
            const uint64_t chunk_size = std::min<uint64_t>(remaining,
                                                           m_volume.block_size - within_block);
            const auto device_offset =
                deviceOffsetForForkCursor(fork, fileId, forkType, cursor, within_block);
            if (!device_offset.has_value() ||
                !writeAt(*device_offset, data.constData() + dataOffset, chunk_size)) {
                return std::nullopt;
            }
            cursor += chunk_size;
            remaining -= chunk_size;
            dataOffset += static_cast<qsizetype>(chunk_size);
            ++chunks;
        }
        return chunks;
    }

    // In-memory fork write: byte-identical to the streaming writer, just fed from a
    // memory source, so every existing caller (slack zeroing, bitmap, symlink) is
    // unchanged on disk.
    [[nodiscard]] std::optional<int> writeForkBytesWithinAllocated(const HfsForkData& fork,
                                                                   uint32_t fileId,
                                                                   uint8_t forkType,
                                                                   uint64_t offset,
                                                                   const QByteArray& data) {
        auto source = HfsForkDataSource::fromBytes(data);
        return writeForkBytesFromSource(fork, fileId, forkType, offset, source);
    }

    // Streaming fork write: each allocation-block-sized chunk is pulled from @p source in
    // sequence (peak RAM one block) and written to its device offset. The destination
    // blocks may be non-contiguous, but the source is read strictly sequentially, so an
    // arbitrarily large file streams in a single pass.
    [[nodiscard]] std::optional<int> writeForkBytesFromSource(const HfsForkData& fork,
                                                              uint32_t fileId,
                                                              uint8_t forkType,
                                                              uint64_t offset,
                                                              HfsForkDataSource& source) {
        if (!forkWriteRequestFitsAllocation(fork, offset, source.size())) {
            m_blockers.append(QStringLiteral("Requested HFS+ fork write exceeds allocation"));
            return std::nullopt;
        }
        if (!orderForkWrite(fork, fileId)) {
            return std::nullopt;
        }

        int chunks = 0;
        uint64_t remaining = source.size();
        uint64_t cursor = offset;
        while (remaining > 0) {
            const uint64_t within_block = cursor % m_volume.block_size;
            const uint64_t chunk_size = std::min<uint64_t>(remaining,
                                                           m_volume.block_size - within_block);
            const auto chunk = source.nextChunk(chunk_size);
            const auto device_offset =
                deviceOffsetForForkCursor(fork, fileId, forkType, cursor, within_block);
            if (!chunk.has_value() || !device_offset.has_value() ||
                !writeAt(*device_offset, chunk->constData(), chunk_size)) {
                return std::nullopt;
            }
            cursor += chunk_size;
            remaining -= chunk_size;
            ++chunks;
        }
        return chunks;
    }

    [[nodiscard]] std::optional<int> zeroStaleTail(const HfsCatalogRecord& record,
                                                   HfsForkSelector selector,
                                                   uint64_t new_size) {
        const uint64_t fork_size = catalogForkSize(record, selector);
        if (new_size >= fork_size) {
            return 0;
        }
        const uint64_t stale_bytes = fork_size - new_size;
        if (stale_bytes > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
            m_blockers.append(QStringLiteral("HFS+ stale-tail zeroing is too large"));
            return std::nullopt;
        }
        const QByteArray zeros(static_cast<qsizetype>(stale_bytes), '\0');
        return writeForkBytes(catalogForkFor(record, selector),
                              record.catalog_id,
                              catalogForkType(selector),
                              new_size,
                              zeros);
    }

    [[nodiscard]] std::optional<int> updateCatalogFileForkLogicalSize(
        const HfsCatalogRecord& record, HfsForkSelector selector, uint64_t new_size) {
        uint64_t size_field_offset = 0;
        if (!checkedAdd(record.catalog_data_offset,
                        catalogForkRecordOffset(selector) + kHfsForkLogicalSizeOffset,
                        &size_field_offset)) {
            m_blockers.append(QStringLiteral("HFS+ catalog size-field offset overflow"));
            return std::nullopt;
        }
        return writeForkBytes(m_volume.catalog_fork,
                              kHfsCatalogFileId,
                              kHfsDataForkType,
                              size_field_offset,
                              be64Bytes(new_size));
    }

    [[nodiscard]] std::optional<int> updateCatalogFileForkData(const HfsCatalogRecord& record,
                                                               HfsForkSelector selector,
                                                               const HfsForkData& fork) {
        uint64_t fork_base_offset = 0;
        if (!checkedAdd(
                record.catalog_data_offset, catalogForkRecordOffset(selector), &fork_base_offset)) {
            m_blockers.append(QStringLiteral("HFS+ catalog fork-data offset overflow"));
            return std::nullopt;
        }
        int chunks = 0;
        const auto logical_size_chunks =
            writeForkBytes(m_volume.catalog_fork,
                           kHfsCatalogFileId,
                           kHfsDataForkType,
                           fork_base_offset + kHfsForkLogicalSizeOffset,
                           be64Bytes(fork.logical_size));
        if (!logical_size_chunks.has_value()) {
            return std::nullopt;
        }
        chunks += *logical_size_chunks;
        const auto total_block_chunks = writeForkBytes(m_volume.catalog_fork,
                                                       kHfsCatalogFileId,
                                                       kHfsDataForkType,
                                                       fork_base_offset + kHfsForkTotalBlocksOffset,
                                                       be32Bytes(fork.total_blocks));
        if (!total_block_chunks.has_value()) {
            return std::nullopt;
        }
        chunks += *total_block_chunks;
        const auto extent_chunks = writeForkBytes(m_volume.catalog_fork,
                                                  kHfsCatalogFileId,
                                                  kHfsDataForkType,
                                                  fork_base_offset + kHfsForkExtentsOffset,
                                                  hfsForkExtentBytes(fork.extents));
        if (!extent_chunks.has_value()) {
            return std::nullopt;
        }
        return chunks + *extent_chunks;
    }

    [[nodiscard]] static QByteArray hfsForkExtentBytes(const QVector<HfsExtent>& extents) {
        QByteArray bytes(kHfsExtentCount * kHfsExtentBytes, '\0');
        const int count = std::min<int>(static_cast<int>(extents.size()), kHfsExtentCount);
        for (int index = 0; index < count; ++index) {
            const qsizetype offset = index * kHfsExtentBytes;
            const auto& extent = extents.at(index);
            writeBe32(&bytes, offset + kHfsExtentStartBlockOffset, extent.start_block);
            writeBe32(&bytes, offset + kHfsExtentBlockCountOffset, extent.block_count);
        }
        return bytes;
    }

    [[nodiscard]] std::optional<int> zeroForkAllocationSlack(const HfsForkData& fork,
                                                             uint32_t fileId,
                                                             uint8_t forkType,
                                                             uint64_t logicalSize) {
        const auto allocatedBytes = forkAllocatedBytes(fork);
        if (!allocatedBytes.has_value()) {
            m_blockers.append(QStringLiteral("HFS+ allocation-growth byte count overflow"));
            return std::nullopt;
        }
        if (logicalSize >= *allocatedBytes) {
            return 0;
        }
        const uint64_t slack_bytes = *allocatedBytes - logicalSize;
        if (slack_bytes > m_volume.block_size ||
            slack_bytes > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
            m_blockers.append(QStringLiteral("HFS+ allocation-growth slack zeroing is too large"));
            return std::nullopt;
        }
        const QByteArray zeros(static_cast<qsizetype>(slack_bytes), '\0');
        return writeForkBytesWithinAllocated(fork, fileId, forkType, logicalSize, zeros);
    }

    bool appendForkGrowthCounterReadBack(uint32_t allocatedBlocks,
                                         PartitionHfsFileWriteResult* result) {
        const auto header = readVolumeHeaderAt(m_volume.volume_offset);
        if (!header.has_value() || be32(*header, kHfsFreeBlocksOffset) != m_volume.free_blocks ||
            m_volume.free_blocks + allocatedBlocks > m_volume.total_blocks) {
            result->blockers.append(
                QStringLiteral("HFS+ allocation-growth free-block counter read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        return true;
    }

    bool appendForkGrowthCounterReadBack(uint32_t allocatedBlocks,
                                         PartitionHfsAttributeWriteResult* result) {
        const auto header = readVolumeHeaderAt(m_volume.volume_offset);
        if (!header.has_value() || be32(*header, kHfsFreeBlocksOffset) != m_volume.free_blocks ||
            m_volume.free_blocks + allocatedBlocks > m_volume.total_blocks) {
            result->blockers.append(
                QStringLiteral("HFS+ allocation-growth free-block counter read-back failed"));
            result->blockers.append(m_blockers);
            return false;
        }
        return true;
    }

    [[nodiscard]] bool writeAt(uint64_t offset, const char* data, uint64_t length) {
        if (!data || length > static_cast<uint64_t>(std::numeric_limits<qint64>::max()) ||
            offset > static_cast<uint64_t>(std::numeric_limits<qint64>::max())) {
            m_blockers.append(QStringLiteral("HFS+ write request is out of range"));
            return false;
        }
        // From here the device may hold bytes that are not yet durable.
        m_unflushed_writes = true;
        m_unflushed_body_writes = true;
        if (!m_device->seek(static_cast<qint64>(offset))) {
            m_blockers.append(
                QStringLiteral("Unable to seek HFS+ fork data for write at byte %1: %2")
                    .arg(offset)
                    .arg(m_device->errorString()));
            return false;
        }
        const qint64 written = m_device->write(data, static_cast<qint64>(length));
        if (written != static_cast<qint64>(length)) {
            m_blockers.append(QStringLiteral("Unable to write HFS+ fork data"));
            return false;
        }
        return true;
    }

    // Which top-level structure a write barrier guards.
    enum class HfsTopLevelHeader : std::uint8_t {
        VolumeHeader,
        JournalHeader,
    };

    // Issue #9 write barrier. The volume header (with its alternate copy) and, during a journal
    // replay, the journal header are the structures a reader trusts first: the volume header
    // holds the special files' extents and the volume counters, and the journal header says
    // whether the logged blocks still need replaying. The engine writes in place on an image file
    // or a raw whole-disk handle, neither of which is write-through, and the OS and drive caches
    // may reorder writes; so every write made before a top-level header write is made durable
    // first. Writes since the last flush that were themselves header writes need no flush (the
    // header is not ordered against itself). A failed flush fails the operation before the header
    // is written.
    [[nodiscard]] bool flushBeforeTopLevelWrite(HfsTopLevelHeader header, QStringList* blockers) {
        if (!m_unflushed_body_writes) {
            return true;
        }
        QString flush_error;
        if (!m_durable_flush(m_device, &flush_error)) {
            blockers->append(QStringLiteral("HFS+ write barrier: the durable flush before the "
                                            "%1 write failed: %2")
                                 .arg(header == HfsTopLevelHeader::VolumeHeader
                                          ? QStringLiteral("volume header")
                                          : QStringLiteral("journal header"),
                                      flush_error));
            return false;
        }
        m_unflushed_body_writes = false;
        m_unflushed_writes = false;
        m_unflushed_file_data_writes = false;
        return true;
    }

    // True when a fork write lands in a B-tree special file -- the catalog, the extents overflow
    // file or the attributes file -- whose records name file data. A fork attribute's own blocks
    // are written under the attributes file's id too, so the attributes file is told apart by its
    // first extent (a B-tree's grown fork keeps that extent; file data never shares a block).
    [[nodiscard]] bool isBTreeForkWrite(const HfsForkData& fork, uint32_t file_id) const {
        if (file_id == kHfsCatalogFileId || file_id == kHfsExtentsFileId) {
            return true;
        }
        const QVector<HfsExtent>& attributes = m_volume.attributes_fork.extents;
        return file_id == kHfsAttributesFileId && !fork.extents.isEmpty() &&
               !attributes.isEmpty() && attributes.constFirst().block_count != 0 &&
               fork.extents.constFirst().start_block == attributes.constFirst().start_block;
    }

    // Issue #9 data barrier (found by the crash replayer, lane ENGINEP1 round 2). Every HFS+
    // data-writing operation writes a file's new data blocks and then the catalog (or extents or
    // attributes B-tree) record that names them, in place, through caches that may reorder
    // writes: a power cut could leave the record on the media and not the data, so the file is
    // listed at its new size with stale bytes, silently. So a B-tree write that follows file-data
    // writes waits for a checked durable flush; a failed flush fails the operation before the
    // record is written. Allocation-bitmap writes are neither (a bitmap bit without its record
    // only leaks blocks). Run before each fork write; returns false when the operation must stop.
    [[nodiscard]] bool orderForkWrite(const HfsForkData& fork, uint32_t file_id) {
        if (file_id == kHfsAllocationFileId) {
            return true;
        }
        if (!isBTreeForkWrite(fork, file_id)) {
            m_unflushed_file_data_writes = true;
            return true;
        }
        if (!m_unflushed_file_data_writes) {
            return true;
        }
        QString flush_error;
        if (!m_durable_flush(m_device, &flush_error)) {
            m_blockers.append(QStringLiteral("HFS+ write barrier: the durable flush between a "
                                             "file's data and the catalog record that names it "
                                             "failed: %1")
                                  .arg(flush_error));
            return false;
        }
        m_unflushed_file_data_writes = false;
        m_unflushed_body_writes = false;
        m_unflushed_writes = false;
        return true;
    }

    // Write a top-level header region behind the barrier above. The bytes written here are
    // header bytes, so they do not count as body writes a later header write must wait for.
    [[nodiscard]] bool writeTopLevelAt(uint64_t offset,
                                       const QByteArray& bytes,
                                       HfsTopLevelHeader header,
                                       QStringList* blockers) {
        if (!flushBeforeTopLevelWrite(header, blockers)) {
            return false;
        }
        const bool written =
            writeAt(offset, bytes.constData(), static_cast<uint64_t>(bytes.size()));
        m_unflushed_body_writes = false;
        return written;
    }

    // The second barrier: once an operation's last top-level header write (the alternate volume
    // header) is issued, flush it so the operation is not reported done while its headers sit in
    // a cache.
    void flushAfterTopLevelWrites(QStringList* blockers) {
        if (!m_unflushed_writes) {
            return;
        }
        QString flush_error;
        if (!m_durable_flush(m_device, &flush_error)) {
            blockers->append(QStringLiteral("HFS+ write barrier: the durable flush after the "
                                            "volume header write failed: %1")
                                 .arg(flush_error));
            return;
        }
        m_unflushed_body_writes = false;
        m_unflushed_writes = false;
        m_unflushed_file_data_writes = false;
    }

    [[nodiscard]] static QString sha256Hex(const QByteArray& data) {
        return QString::fromLatin1(
            QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
    }

    [[nodiscard]] PartitionHfsFileReadResult baseResult() const {
        PartitionHfsFileReadResult result;
        result.file_system = m_volume.file_system;
        result.warnings = m_warnings;
        return result;
    }

    [[nodiscard]] bool loadDirectVolumeHeader() {
        const auto bytes = readAt(kHfsVolumeHeaderOffset, kHfsVolumeHeaderSize);
        if (!bytes.has_value() || hfsFamilyName(*bytes, 0).isEmpty()) {
            return false;
        }
        parseVolumeHeader(*bytes, 0, false);
        return true;
    }

    // Where the HFS wrapper's embedded HFS+ volume starts and how many bytes of the
    // wrapper it may occupy (embeddedExtentBlockCount allocation blocks). The length is
    // carried, not discarded: it is the only bound that confines the inner volume to its
    // extent instead of to the whole backing device.
    struct HfsWrapperExtent {
        uint64_t offset{0};
        uint64_t length_bytes{0};
    };

    [[nodiscard]] bool loadWrappedVolumeHeader() {
        const auto mdb = readAt(kHfsWrapperMdbOffset, kHfsWrapperMdbSize);
        if (!mdb.has_value()) {
            return false;
        }

        const auto embedded = wrappedVolumeExtent(*mdb);
        if (!embedded.has_value()) {
            return false;
        }
        const auto header = readVolumeHeaderAt(embedded->offset);
        if (!header.has_value()) {
            return false;
        }
        parseVolumeHeader(*header, embedded->offset, true);
        m_volume.embedded_extent_bytes = embedded->length_bytes;
        return true;
    }

    [[nodiscard]] static std::optional<HfsWrapperExtent> wrappedVolumeExtent(
        const QByteArray& mdb) {
        if (!wrapperHeaderLooksLikeHfsPlus(mdb)) {
            return std::nullopt;
        }
        const uint32_t allocationBlockSize = be32(mdb, kHfsWrapperAllocationBlockSizeOffset);
        const uint16_t allocation_start_sector = be16(mdb, kHfsWrapperAllocationBlockStartOffset);
        const uint16_t extentStartBlock = be16(mdb, kHfsWrapperEmbeddedExtentStartOffset);
        const uint16_t extentBlockCount = be16(mdb, kHfsWrapperEmbeddedExtentCountOffset);
        if (!wrapperGeometryLooksValid(allocationBlockSize, extentBlockCount)) {
            return std::nullopt;
        }
        const auto offset =
            wrapperEmbeddedOffset(allocation_start_sector, extentStartBlock, allocationBlockSize);
        uint64_t extent_bytes = 0;
        if (!offset.has_value() ||
            !checkedMul(extentBlockCount, allocationBlockSize, &extent_bytes)) {
            return std::nullopt;
        }
        return HfsWrapperExtent{.offset = *offset, .length_bytes = extent_bytes};
    }

    [[nodiscard]] static bool wrapperHeaderLooksLikeHfsPlus(const QByteArray& mdb) {
        return matchesBytes(mdb, 0, "BD", kHfsSignatureSize) &&
               !hfsFamilyName(mdb, kHfsWrapperEmbeddedSignatureOffset).isEmpty();
    }

    [[nodiscard]] static bool wrapperGeometryLooksValid(uint32_t allocationBlockSize,
                                                        uint16_t extentBlockCount) {
        return extentBlockCount != 0 && allocationBlockSize >= kMinimumHfsBlockSize &&
               isPowerOfTwo(allocationBlockSize);
    }

    [[nodiscard]] static std::optional<uint64_t> wrapperEmbeddedOffset(
        uint16_t allocationStartSector, uint16_t extentStartBlock, uint32_t allocationBlockSize) {
        uint64_t allocation_start_bytes = 0;
        uint64_t extent_start_bytes = 0;
        uint64_t embedded_offset = 0;
        if (!checkedMul(allocationStartSector, kHfsWrapperSectorBytes, &allocation_start_bytes) ||
            !checkedMul(extentStartBlock, allocationBlockSize, &extent_start_bytes) ||
            !checkedAdd(allocation_start_bytes, extent_start_bytes, &embedded_offset)) {
            return std::nullopt;
        }
        return embedded_offset;
    }

    [[nodiscard]] std::optional<QByteArray> readVolumeHeaderAt(uint64_t volumeOffset) {
        uint64_t header_offset = 0;
        if (!checkedAdd(volumeOffset, kHfsVolumeHeaderOffset, &header_offset)) {
            return std::nullopt;
        }
        const auto header = readAt(header_offset, kHfsVolumeHeaderSize);
        if (!header.has_value() || hfsFamilyName(*header, 0).isEmpty()) {
            return std::nullopt;
        }
        return header;
    }

    void parseVolumeHeader(const QByteArray& bytes, uint64_t volumeOffset, bool wrapped) {
        m_volume.file_system = hfsFamilyName(bytes, 0);
        m_volume.volume_offset = volumeOffset;
        m_volume.wrapped = wrapped;
        m_volume.attributes = be32(bytes, kHfsAttributesOffset);
        m_volume.file_count = be32(bytes, kHfsFileCountOffset);
        m_volume.folder_count = be32(bytes, kHfsFolderCountOffset);
        m_volume.next_catalog_id = be32(bytes, kHfsNextCatalogIdOffset);
        m_volume.block_size = be32(bytes, kHfsBlockSizeOffset);
        m_volume.total_blocks = be32(bytes, kHfsTotalBlocksOffset);
        m_volume.free_blocks = be32(bytes, kHfsFreeBlocksOffset);
        m_volume.allocation_fork = parseFork(bytes, kHfsAllocationForkOffset);
        m_volume.extents_fork = parseFork(bytes, kHfsExtentsForkOffset);
        m_volume.catalog_fork = parseFork(bytes, kHfsCatalogForkOffset);
        m_volume.attributes_fork = parseFork(bytes, kHfsAttributesForkOffset);

        const uint16_t version = be16(bytes, kHfsVersionOffset);
        if (m_volume.file_system == QStringLiteral("HFS+") && version != kHfsPlusVersion) {
            m_blockers.append(QStringLiteral("Unsupported HFS+ version"));
        }
        if (m_volume.file_system == QStringLiteral("HFSX") && version < kHfsXMinimumVersion) {
            m_blockers.append(QStringLiteral("Unsupported HFSX version"));
        }
    }

    [[nodiscard]] static HfsForkData parseFork(const QByteArray& bytes, qsizetype offset) {
        HfsForkData fork;
        fork.logical_size = be64(bytes, offset + kHfsForkLogicalSizeOffset);
        fork.total_blocks = be32(bytes, offset + kHfsForkTotalBlocksOffset);
        for (int index = 0; index < kHfsExtentCount; ++index) {
            const qsizetype extentOffset = offset + kHfsForkExtentsOffset + index * kHfsExtentBytes;
            const uint32_t start = be32(bytes, extentOffset + kHfsExtentStartBlockOffset);
            const uint32_t count = be32(bytes, extentOffset + kHfsExtentBlockCountOffset);
            if (count == 0) {
                // The first zero-count entry TERMINATES the extent list; anything after it is
                // garbage. Skipping-and-continuing would compact a malformed record and mismap
                // every later extent onto the wrong logical blocks.
                break;
            }
            fork.extents.append(HfsExtent{.start_block = start, .block_count = count});
        }
        return fork;
    }

    void validateVolume() {
        appendVolumeGeometryBlockers();
        appendCatalogForkBlockers();
        appendVolumeWarnings();
    }

    void appendVolumeGeometryBlockers() {
        if (m_volume.block_size < kMinimumHfsBlockSize ||
            m_volume.block_size > kMaximumHfsBlockSize || !isPowerOfTwo(m_volume.block_size) ||
            m_volume.total_blocks == 0 || m_volume.free_blocks > m_volume.total_blocks) {
            m_blockers.append(QStringLiteral("Unsupported HFS+ volume geometry"));
            return;
        }
        if (volumeExceedsDeviceLength()) {
            m_blockers.append(
                QStringLiteral("HFS+ volume geometry exceeds the backing device length"));
            return;
        }
        if (volumeExceedsEmbeddedExtent()) {
            m_blockers.append(
                QStringLiteral("HFS+ volume geometry exceeds the HFS wrapper embedded extent"));
        }
    }

    // Fail closed: a volume whose claimed extent (offset + total_blocks * block_size)
    // runs past the backing device would be partially mutated before an end-of-device
    // failure, so refuse when the capacity cannot be verified or does not fit.
    [[nodiscard]] bool volumeExceedsDeviceLength() const {
        const qint64 deviceLength = m_device ? m_device->size() : -1;
        if (deviceLength < 0) {
            return true;
        }
        uint64_t volumeBytes = 0;
        uint64_t volumeEnd = 0;
        if (!checkedMul(m_volume.total_blocks, m_volume.block_size, &volumeBytes) ||
            !checkedAdd(m_volume.volume_offset, volumeBytes, &volumeEnd)) {
            return true;
        }
        return volumeEnd > static_cast<uint64_t>(deviceLength);
    }

    // Fail closed: a wrapped volume is confined to the wrapper's embedded extent, so the
    // device length alone is NOT a bound -- a header claiming more allocation blocks than
    // embeddedExtentBlockCount covers would read (and on the gated write path mutate)
    // wrapper metadata or media that surrounds the embedded volume. A wrapped volume whose
    // extent length could not be measured is refused rather than device-bounded.
    [[nodiscard]] bool volumeExceedsEmbeddedExtent() const {
        if (!m_volume.wrapped) {
            return false;
        }
        if (m_volume.embedded_extent_bytes == 0) {
            return true;
        }
        uint64_t volumeBytes = 0;
        uint64_t volume_end = 0;
        uint64_t extent_end = 0;
        if (!checkedMul(m_volume.total_blocks, m_volume.block_size, &volumeBytes) ||
            !checkedAdd(m_volume.volume_offset, volumeBytes, &volume_end) ||
            !checkedAdd(m_volume.volume_offset, m_volume.embedded_extent_bytes, &extent_end)) {
            return true;
        }
        return volume_end > extent_end;
    }

    void appendCatalogForkBlockers() {
        if (m_volume.catalog_fork.logical_size == 0 || m_volume.catalog_fork.extents.isEmpty()) {
            m_blockers.append(QStringLiteral("HFS+ catalog fork is not available"));
        }
        if (forkNeedsOverflow(m_volume.catalog_fork) &&
            (m_volume.extents_fork.logical_size == 0 || m_volume.extents_fork.extents.isEmpty())) {
            m_blockers.append(QStringLiteral(
                "HFS+ catalog overflow extents require a readable extents overflow file"));
        }
        if (m_volume.extents_fork.logical_size > 0 &&
            !forkCoveredByInitialExtents(m_volume.extents_fork)) {
            m_blockers.append(QStringLiteral(
                "HFS+ extents overflow file recursive overflow extents are not supported"));
        }
    }

    void appendVolumeWarnings() {
        if ((m_volume.attributes & kHfsVolumeJournaledMask) != 0) {
            m_warnings.append(
                QStringLiteral("HFS+ journal replay is not performed in read-only browser mode"));
        }
        if ((m_volume.attributes & kHfsVolumeInconsistentMask) != 0) {
            m_warnings.append(QStringLiteral("HFS+ volume is marked inconsistent"));
        }
        if (m_volume.wrapped) {
            m_warnings.append(QStringLiteral("HFS wrapper volume was detected"));
        }
    }

    [[nodiscard]] bool forkCoveredByInitialExtents(const HfsForkData& fork) const {
        return fork.logical_size <= extentCoverageBytes(fork, m_volume.block_size);
    }

    [[nodiscard]] bool forkNeedsOverflow(const HfsForkData& fork) const {
        return fork.logical_size > extentCoverageBytes(fork, m_volume.block_size);
    }

    void loadExtentsOverflowRecords() {
        if (m_volume.extents_fork.logical_size == 0 || m_volume.extents_fork.extents.isEmpty()) {
            return;
        }

        const auto bytes =
            readForkBytesInitialExtents(m_volume.extents_fork, 0, kBTreeHeaderMinimumReadBytes);
        if (!bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read HFS+ extents overflow B-tree header"));
            return;
        }
        if (!parseBTreeHeader(*bytes, QStringLiteral("extents overflow"), &m_extents)) {
            return;
        }
        validateExtentsHeader();
        if (!m_blockers.isEmpty() || m_extents.leaf_records == 0) {
            return;
        }
        loadExtentsOverflowLeafRecords();
    }

    // A B-tree's leaves form a list through each node's forward link. A node reached a second time
    // is a loop -- corruption or a hostile image -- and following it would read the same records
    // again and again, up to the 200,000-node scan cap, repeating them in whatever the walk builds.
    [[nodiscard]] bool enterLeafNode(QSet<uint32_t>* visited,
                                     uint32_t nodeNumber,
                                     const QString& tree) {
        if (visited->contains(nodeNumber)) {
            m_blockers.append(QStringLiteral("HFS+ %1 leaf chain loops back to node %2")
                                  .arg(tree)
                                  .arg(nodeNumber));
            return false;
        }
        visited->insert(nodeNumber);
        return true;
    }

    void loadExtentsOverflowLeafRecords() {
        uint32_t nodeNumber = m_extents.first_leaf_node;
        int visited = 0;
        QSet<uint32_t> seen;
        while (nodeNumber != 0 && visited < kMaxCatalogLeafNodesToScan) {
            if (!enterLeafNode(&seen, nodeNumber, QStringLiteral("extents overflow"))) {
                return;
            }
            const auto node = readExtentsNode(nodeNumber);
            if (!node.has_value()) {
                return;
            }
            if (static_cast<int8_t>(node->at(kBTreeKindOffset)) != kBTreeLeafNode ||
                static_cast<uint8_t>(node->at(kBTreeHeightOffset)) != 1) {
                m_blockers.append(QStringLiteral("Invalid HFS+ extents overflow leaf node"));
                return;
            }
            appendExtentsOverflowRecords(*node);
            if (!m_blockers.isEmpty()) {
                return;
            }
            nodeNumber = be32(*node, 0);
            ++visited;
        }
        if (visited >= kMaxCatalogLeafNodesToScan) {
            m_blockers.append(QStringLiteral("HFS+ extents overflow scan limit reached"));
        }
    }

    void loadCatalogHeader() {
        const auto bytes = readForkBytes(m_volume.catalog_fork,
                                         kHfsCatalogFileId,
                                         kHfsDataForkType,
                                         0,
                                         kBTreeHeaderMinimumReadBytes);
        if (!bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read HFS+ catalog B-tree header"));
            return;
        }
        if (!parseBTreeHeader(*bytes, QStringLiteral("catalog"), &m_catalog)) {
            return;
        }
        validateCatalogHeader();
    }

    [[nodiscard]] bool parseBTreeHeader(const QByteArray& bytes,
                                        const QString& label,
                                        HfsBTreeHeader* headerRecord) {
        if (!headerRecord) {
            return false;
        }
        if (static_cast<int8_t>(bytes.at(kBTreeKindOffset)) != kBTreeHeaderNode) {
            m_blockers.append(
                QStringLiteral("HFS+ %1 B-tree header node is invalid (kind=%2, bytes=%3)")
                    .arg(label)
                    .arg(static_cast<int>(static_cast<uint8_t>(bytes.at(kBTreeKindOffset))))
                    .arg(QString::fromLatin1(bytes.left(16).toHex())));
            return false;
        }
        const qsizetype header = kBTreeHeaderRecordOffset;
        headerRecord->tree_depth = be16(bytes, header + kBTreeHeaderTreeDepthOffset);
        headerRecord->root_node = be32(bytes, header + kBTreeHeaderRootNodeOffset);
        headerRecord->leaf_records = be32(bytes, header + kBTreeHeaderLeafRecordsOffset);
        headerRecord->first_leaf_node = be32(bytes, header + kBTreeHeaderFirstLeafNodeOffset);
        headerRecord->last_leaf_node = be32(bytes, header + kBTreeHeaderLastLeafNodeOffset);
        headerRecord->node_size = be16(bytes, header + kBTreeHeaderNodeSizeOffset);
        headerRecord->max_key_length = be16(bytes, header + kBTreeHeaderMaxKeyLengthOffset);
        headerRecord->total_nodes = be32(bytes, header + kBTreeHeaderTotalNodesOffset);
        headerRecord->free_nodes = be32(bytes, header + kBTreeHeaderFreeNodesOffset);
        headerRecord->key_compare_type =
            static_cast<uint8_t>(bytes.at(header + kBTreeHeaderKeyCompareTypeOffset));
        headerRecord->attributes_mask = be32(bytes, header + kBTreeHeaderAttributesOffset);
        return true;
    }

    void validateCatalogHeader() {
        if (m_catalog.node_size < kMinimumHfsCatalogNodeSize ||
            m_catalog.node_size > kMaximumHfsCatalogNodeSize ||
            !isPowerOfTwo(m_catalog.node_size)) {
            m_blockers.append(QStringLiteral("Unsupported HFS+ catalog node size"));
        }
        if (m_catalog.total_nodes == 0 ||
            (m_catalog.leaf_records > 0 && m_catalog.first_leaf_node == 0) ||
            m_catalog.first_leaf_node >= m_catalog.total_nodes ||
            m_catalog.last_leaf_node >= m_catalog.total_nodes ||
            m_catalog.root_node >= m_catalog.total_nodes) {
            m_blockers.append(QStringLiteral("Invalid HFS+ catalog B-tree geometry"));
        }
    }

    void validateExtentsHeader() {
        if (m_extents.node_size < kMinimumHfsBTreeNodeSize ||
            m_extents.node_size > kMaximumHfsCatalogNodeSize ||
            !isPowerOfTwo(m_extents.node_size)) {
            m_blockers.append(QStringLiteral("Unsupported HFS+ extents overflow node size"));
        }
        if (extentsHeaderGeometryInvalid()) {
            m_blockers.append(QStringLiteral("Invalid HFS+ extents overflow B-tree geometry"));
        }
    }

    [[nodiscard]] bool extentsHeaderGeometryInvalid() const {
        return m_extents.total_nodes == 0 || extentsLeafRangeInvalid() || extentsRootNodeInvalid();
    }

    [[nodiscard]] bool extentsLeafRangeInvalid() const {
        return (m_extents.leaf_records > 0 && m_extents.first_leaf_node == 0) ||
               extentsNodeNumberOutOfRange(m_extents.first_leaf_node) ||
               extentsNodeNumberOutOfRange(m_extents.last_leaf_node);
    }

    [[nodiscard]] bool extentsRootNodeInvalid() const {
        return m_extents.root_node >= m_extents.total_nodes &&
               !(m_extents.leaf_records == 0 && m_extents.root_node == 0);
    }

    [[nodiscard]] bool extentsNodeNumberOutOfRange(uint32_t nodeNumber) const {
        return nodeNumber != 0 && nodeNumber >= m_extents.total_nodes;
    }

    [[nodiscard]] std::optional<QByteArray> readAt(uint64_t offset, qsizetype length) {
        if (length < 0 || offset > static_cast<uint64_t>(std::numeric_limits<qint64>::max())) {
            return std::nullopt;
        }
        if (!m_device->seek(static_cast<qint64>(offset))) {
            return std::nullopt;
        }
        QByteArray bytes = m_device->read(length);
        if (bytes.size() != length) {
            return std::nullopt;
        }
        return bytes;
    }

    [[nodiscard]] std::optional<QByteArray> readForkBytes(const HfsForkData& fork,
                                                          uint32_t fileId,
                                                          uint8_t forkType,
                                                          uint64_t offset,
                                                          uint64_t length) {
        if (!forkReadRequestIsValid(fork, offset, length)) {
            m_blockers.append(QStringLiteral("Requested HFS+ fork read is out of range"));
            return std::nullopt;
        }

        QByteArray output;
        output.reserve(static_cast<qsizetype>(length));
        uint64_t remaining = length;
        uint64_t cursor = offset;
        while (remaining > 0) {
            const auto chunk = readForkChunk(fork, fileId, forkType, cursor, remaining);
            if (!chunk.has_value()) {
                return std::nullopt;
            }
            output.append(chunk->bytes);
            cursor += chunk->size;
            remaining -= chunk->size;
        }
        return output;
    }

    [[nodiscard]] std::optional<QByteArray> readForkBytesInitialExtents(const HfsForkData& fork,
                                                                        uint64_t offset,
                                                                        uint64_t length) {
        if (!forkReadRequestIsValid(fork, offset, length)) {
            m_blockers.append(QStringLiteral("Requested HFS+ fork read is out of range"));
            return std::nullopt;
        }

        QByteArray output;
        output.reserve(static_cast<qsizetype>(length));
        uint64_t remaining = length;
        uint64_t cursor = offset;
        while (remaining > 0) {
            const auto chunk = readForkChunkInitialExtents(fork, cursor, remaining);
            if (!chunk.has_value()) {
                return std::nullopt;
            }
            output.append(chunk->bytes);
            cursor += chunk->size;
            remaining -= chunk->size;
        }
        return output;
    }

    [[nodiscard]] static bool forkReadRequestIsValid(const HfsForkData& fork,
                                                     uint64_t offset,
                                                     uint64_t length) {
        return length <= kMaxForkReadBytes &&
               length <= static_cast<uint64_t>(std::numeric_limits<qsizetype>::max()) &&
               offset <= fork.logical_size && length <= fork.logical_size - offset;
    }

    [[nodiscard]] bool forkWriteRequestFitsAllocation(const HfsForkData& fork,
                                                      uint64_t offset,
                                                      uint64_t length) const {
        const auto allocatedBytes = forkAllocatedBytes(fork);
        return allocatedBytes.has_value() && length <= kMaxForkReadBytes &&
               length <= static_cast<uint64_t>(std::numeric_limits<qsizetype>::max()) &&
               offset <= *allocatedBytes && length <= *allocatedBytes - offset;
    }

    [[nodiscard]] std::optional<uint64_t> forkAllocatedBytes(const HfsForkData& fork) const {
        uint64_t bytes = 0;
        if (!checkedMul(fork.total_blocks, m_volume.block_size, &bytes)) {
            return std::nullopt;
        }
        return bytes;
    }

    [[nodiscard]] std::optional<HfsForkReadChunk> readForkChunk(const HfsForkData& fork,
                                                                uint32_t fileId,
                                                                uint8_t forkType,
                                                                uint64_t cursor,
                                                                uint64_t remaining) {
        const uint64_t within_block = cursor % m_volume.block_size;
        const uint64_t chunk_size = std::min<uint64_t>(remaining,
                                                       m_volume.block_size - within_block);
        const auto device_offset =
            deviceOffsetForForkCursor(fork, fileId, forkType, cursor, within_block);
        if (!device_offset.has_value()) {
            return std::nullopt;
        }
        const auto bytes = readAt(*device_offset, static_cast<qsizetype>(chunk_size));
        if (!bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read HFS+ fork data"));
            return std::nullopt;
        }
        return HfsForkReadChunk{.bytes = *bytes, .size = chunk_size};
    }

    [[nodiscard]] std::optional<HfsForkReadChunk> readForkChunkInitialExtents(
        const HfsForkData& fork, uint64_t cursor, uint64_t remaining) {
        const uint64_t within_block = cursor % m_volume.block_size;
        const uint64_t chunk_size = std::min<uint64_t>(remaining,
                                                       m_volume.block_size - within_block);
        const auto device_offset = deviceOffsetForInitialForkCursor(fork, cursor, within_block);
        if (!device_offset.has_value()) {
            return std::nullopt;
        }
        const auto bytes = readAt(*device_offset, static_cast<qsizetype>(chunk_size));
        if (!bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read HFS+ fork data"));
            return std::nullopt;
        }
        return HfsForkReadChunk{.bytes = *bytes, .size = chunk_size};
    }

    [[nodiscard]] std::optional<uint64_t> deviceOffsetForForkCursor(const HfsForkData& fork,
                                                                    uint32_t fileId,
                                                                    uint8_t forkType,
                                                                    uint64_t cursor,
                                                                    uint64_t within_block) {
        const auto block = physicalBlockForForkOffset(fork, fileId, forkType, cursor);
        if (!block.has_value()) {
            return std::nullopt;
        }
        return deviceOffsetForPhysicalBlock(*block, within_block);
    }

    [[nodiscard]] std::optional<uint64_t> deviceOffsetForInitialForkCursor(const HfsForkData& fork,
                                                                           uint64_t cursor,
                                                                           uint64_t within_block) {
        const uint64_t logical_block = cursor / m_volume.block_size;
        const auto block = physicalBlockInExtents(fork.extents, 0, logical_block);
        if (!block.has_value()) {
            m_blockers.append(
                QStringLiteral("HFS+ initial extents do not cover requested fork read"));
            return std::nullopt;
        }
        return deviceOffsetForPhysicalBlock(*block, within_block);
    }

    [[nodiscard]] std::optional<uint64_t> deviceOffsetForPhysicalBlock(uint64_t block,
                                                                       uint64_t within_block) {
        // Bound the block to the volume: a malformed extent's start block would otherwise
        // read PAST the volume into unrelated device regions (a raw-device mount reads other
        // partitions' bytes as file content).
        if (m_volume.total_blocks != 0 && block >= m_volume.total_blocks) {
            m_blockers.append(
                QStringLiteral("HFS+ extent block %1 lies outside the volume").arg(block));
            return std::nullopt;
        }
        uint64_t device_offset = 0;
        uint64_t block_offset = 0;
        if (!checkedMul(block, m_volume.block_size, &block_offset) ||
            !checkedAdd(m_volume.volume_offset, block_offset, &device_offset) ||
            !checkedAdd(device_offset, within_block, &device_offset)) {
            m_blockers.append(QStringLiteral("HFS+ device offset overflow"));
            return std::nullopt;
        }
        return device_offset;
    }

    [[nodiscard]] std::optional<uint64_t> physicalBlockForForkOffset(const HfsForkData& fork,
                                                                     uint32_t fileId,
                                                                     uint8_t forkType,
                                                                     uint64_t offset) {
        const uint64_t logical_block = offset / m_volume.block_size;
        const auto initial_block = physicalBlockInExtents(fork.extents, 0, logical_block);
        if (initial_block.has_value()) {
            return initial_block;
        }
        const auto overflow_block =
            physicalBlockFromOverflowExtents(fileId, forkType, logical_block);
        if (overflow_block.has_value()) {
            return overflow_block;
        }
        m_blockers.append(QStringLiteral("HFS+ overflow extent record was not found"));
        return std::nullopt;
    }

    [[nodiscard]] static std::optional<uint64_t> physicalBlockInExtents(
        const QVector<HfsExtent>& extents, uint64_t logical_base, uint64_t logical_block) {
        for (const auto& extent : extents) {
            uint64_t extent_end = 0;
            if (!checkedAdd(logical_base, extent.block_count, &extent_end)) {
                return std::nullopt;
            }
            if (logical_block >= logical_base && logical_block < extent_end) {
                return static_cast<uint64_t>(extent.start_block) + (logical_block - logical_base);
            }
            logical_base = extent_end;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<uint64_t> physicalBlockFromOverflowExtents(
        uint32_t fileId, uint8_t forkType, uint64_t logicalBlock) const {
        const HfsOverflowExtentRecord* best = nullptr;
        for (const auto& record : m_overflow_extents) {
            if (record.file_id != fileId || record.fork_type != forkType ||
                record.start_block > logicalBlock) {
                continue;
            }
            if (!best || record.start_block > best->start_block) {
                best = &record;
            }
        }
        if (!best) {
            return std::nullopt;
        }
        return physicalBlockInExtents(best->extents, best->start_block, logicalBlock);
    }

    [[nodiscard]] std::optional<QByteArray> readCatalogNode(uint32_t nodeNumber) {
        if (nodeNumber >= m_catalog.total_nodes) {
            m_blockers.append(QStringLiteral("HFS+ catalog node is out of range"));
            return std::nullopt;
        }
        uint64_t offset = 0;
        if (!checkedMul(nodeNumber, m_catalog.node_size, &offset)) {
            m_blockers.append(QStringLiteral("HFS+ catalog node offset overflow"));
            return std::nullopt;
        }
        return readForkBytes(m_volume.catalog_fork,
                             kHfsCatalogFileId,
                             kHfsDataForkType,
                             offset,
                             m_catalog.node_size);
    }

    [[nodiscard]] std::optional<HfsCatalogScanSummary> scanCatalogRecords(int max_records) {
        HfsCatalogScanSummary summary;
        uint32_t nodeNumber = m_catalog.first_leaf_node;
        int visited = 0;
        QSet<uint32_t> seen;
        while (nodeNumber != 0 && visited < kMaxCatalogLeafNodesToScan) {
            if (!enterLeafNode(&seen, nodeNumber, QStringLiteral("catalog"))) {
                return std::nullopt;
            }
            const auto node = readCatalogNode(nodeNumber);
            if (!node.has_value() ||
                !scanCatalogLeafNode(*node, nodeNumber, max_records, &summary)) {
                return std::nullopt;
            }
            nodeNumber = be32(*node, 0);
            ++visited;
        }
        summary.leaf_nodes = visited;
        appendCatalogScanWarnings(summary);
        if (visited >= kMaxCatalogLeafNodesToScan) {
            m_blockers.append(QStringLiteral("HFS+ catalog scan limit reached"));
            return std::nullopt;
        }
        return m_blockers.isEmpty() ? std::optional<HfsCatalogScanSummary>(summary) : std::nullopt;
    }

    [[nodiscard]] bool scanCatalogLeafNode(const QByteArray& node,
                                           uint32_t nodeNumber,
                                           int max_records,
                                           HfsCatalogScanSummary* summary) {
        if (static_cast<int8_t>(node.at(kBTreeKindOffset)) != kBTreeLeafNode ||
            static_cast<uint8_t>(node.at(kBTreeHeightOffset)) != 1) {
            m_blockers.append(QStringLiteral("Invalid HFS+ catalog leaf node"));
            return false;
        }
        const uint16_t num_records = be16(node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(node, num_records);
        if (!offsets.has_value()) {
            return false;
        }
        for (int index = 0; index < offsets->size(); ++index) {
            if (summary->records >= max_records) {
                m_blockers.append(QStringLiteral("HFS+ catalog consistency record cap reached"));
                return false;
            }
            // Invalid records remain soft-skips counted in the summary and surfaced as warnings.
            scanCatalogRecord(node, nodeNumber, *offsets, index, summary);
        }
        return true;
    }

    void scanCatalogRecord(const QByteArray& node,
                           uint32_t nodeNumber,
                           const QVector<qsizetype>& offsets,
                           int index,
                           HfsCatalogScanSummary* summary) const {
        const qsizetype start = offsets.at(index);
        const qsizetype end = recordEnd(node, offsets, index);
        if (end <= start || end > node.size()) {
            ++summary->invalid_records;
            return;
        }
        const auto record = parseCatalogRecord(node, start, end, nodeNumber);
        if (!record.has_value()) {
            ++summary->invalid_records;
            return;
        }
        ++summary->records;
        appendCatalogRecordSummary(*record, summary);
    }

    static void appendCatalogRecordSummary(const HfsCatalogRecord& record,
                                           HfsCatalogScanSummary* summary) {
        if (record.directory()) {
            ++summary->directories;
        } else if (record.regularFile()) {
            ++summary->files;
        } else if (record.record_type == kHfsCatalogFolderThreadRecord ||
                   record.record_type == kHfsCatalogFileThreadRecord) {
            ++summary->threads;
        } else {
            ++summary->other_records;
        }
    }

    void appendCatalogScanWarnings(const HfsCatalogScanSummary& summary) {
        const int scannedRecords = summary.records + summary.invalid_records;
        if (scannedRecords != static_cast<int>(m_catalog.leaf_records)) {
            m_warnings.append(
                QStringLiteral("HFS+ catalog leaf record count mismatch: header=%1 scanned=%2")
                    .arg(m_catalog.leaf_records)
                    .arg(scannedRecords));
        }
        if (summary.invalid_records > 0) {
            m_warnings.append(QStringLiteral("Skipped %1 invalid HFS+ catalog records")
                                  .arg(summary.invalid_records));
        }
    }

    void appendConsistencyDetails(const HfsCatalogScanSummary& summary,
                                  QStringList* details) const {
        details->append(QStringLiteral("Volume header: valid %1").arg(m_volume.file_system));
        details->append(QStringLiteral("Volume offset: %1").arg(m_volume.volume_offset));
        details->append(QStringLiteral("Block size: %1").arg(m_volume.block_size));
        details->append(QStringLiteral("Total blocks: %1").arg(m_volume.total_blocks));
        details->append(QStringLiteral("Free blocks: %1").arg(m_volume.free_blocks));
        details->append(QStringLiteral("Catalog node size: %1").arg(m_catalog.node_size));
        details->append(
            QStringLiteral("Catalog leaf records expected: %1").arg(m_catalog.leaf_records));
        details->append(QStringLiteral("Catalog records scanned: %1").arg(summary.records));
        details->append(
            QStringLiteral("Invalid catalog records skipped: %1").arg(summary.invalid_records));
        details->append(QStringLiteral("Catalog leaf nodes scanned: %1").arg(summary.leaf_nodes));
        details->append(QStringLiteral("Directories: %1").arg(summary.directories));
        details->append(QStringLiteral("Files: %1").arg(summary.files));
        details->append(QStringLiteral("Thread records: %1").arg(summary.threads));
        details->append(QStringLiteral("Other records: %1").arg(summary.other_records));
    }

    [[nodiscard]] std::optional<HfsAttributeScanSummary> scanAttributeRecords(int max_records) {
        HfsAttributeScanSummary summary;
        if (m_volume.attributes_fork.logical_size == 0 ||
            m_volume.attributes_fork.extents.isEmpty()) {
            return summary;
        }
        summary.present = true;

        HfsBTreeHeader attributes;
        if (!loadAttributeHeader(&attributes)) {
            return std::nullopt;
        }
        uint32_t nodeNumber = attributes.first_leaf_node;
        int visited = 0;
        QSet<uint32_t> seen;
        while (nodeNumber != 0 && visited < kMaxCatalogLeafNodesToScan) {
            if (!enterLeafNode(&seen, nodeNumber, QStringLiteral("attributes"))) {
                return std::nullopt;
            }
            const auto node = readAttributeNode(attributes, nodeNumber);
            if (!node.has_value() ||
                !scanAttributeLeafNode(
                    *node, attributes.node_size, nodeNumber, max_records, &summary)) {
                return std::nullopt;
            }
            nodeNumber = be32(*node, 0);
            ++visited;
        }
        summary.leaf_nodes = visited;
        if (visited >= kMaxCatalogLeafNodesToScan) {
            m_blockers.append(QStringLiteral("HFS+ attributes B-tree scan limit reached"));
            return std::nullopt;
        }
        return summary;
    }

    [[nodiscard]] bool loadAttributeHeader(HfsBTreeHeader* attributes) {
        const auto bytes = readForkBytes(m_volume.attributes_fork,
                                         kHfsAttributesFileId,
                                         kHfsDataForkType,
                                         0,
                                         kBTreeHeaderMinimumReadBytes);
        if (!bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read HFS+ attributes B-tree header"));
            return false;
        }
        if (!parseBTreeHeader(*bytes, QStringLiteral("attributes"), attributes)) {
            return false;
        }
        return validateAttributeHeader(*attributes);
    }

    [[nodiscard]] bool validateAttributeHeader(const HfsBTreeHeader& attributes) {
        if (attributes.node_size < kMinimumHfsCatalogNodeSize ||
            attributes.node_size > kMaximumHfsCatalogNodeSize ||
            !isPowerOfTwo(attributes.node_size)) {
            m_blockers.append(QStringLiteral("Unsupported HFS+ attributes node size"));
            return false;
        }
        if (attributes.total_nodes == 0 ||
            (attributes.leaf_records > 0 && attributes.first_leaf_node == 0) ||
            attributes.first_leaf_node >= attributes.total_nodes ||
            attributes.last_leaf_node >= attributes.total_nodes ||
            attributes.root_node >= attributes.total_nodes) {
            m_blockers.append(QStringLiteral("Invalid HFS+ attributes B-tree geometry"));
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<QByteArray> readAttributeNode(const HfsBTreeHeader& attributes,
                                                              uint32_t nodeNumber) {
        if (nodeNumber >= attributes.total_nodes) {
            m_blockers.append(QStringLiteral("HFS+ attributes node is out of range"));
            return std::nullopt;
        }
        uint64_t offset = 0;
        if (!checkedMul(nodeNumber, attributes.node_size, &offset)) {
            m_blockers.append(QStringLiteral("HFS+ attributes node offset overflow"));
            return std::nullopt;
        }
        return readForkBytes(m_volume.attributes_fork,
                             kHfsAttributesFileId,
                             kHfsDataForkType,
                             offset,
                             attributes.node_size);
    }

    [[nodiscard]] bool scanAttributeLeafNode(const QByteArray& node,
                                             uint16_t nodeSize,
                                             uint32_t nodeNumber,
                                             int max_records,
                                             HfsAttributeScanSummary* summary) {
        if (static_cast<int8_t>(node.at(kBTreeKindOffset)) != kBTreeLeafNode ||
            static_cast<uint8_t>(node.at(kBTreeHeightOffset)) != 1) {
            m_blockers.append(QStringLiteral("Invalid HFS+ attributes leaf node"));
            return false;
        }
        const uint16_t num_records = be16(node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(node, num_records);
        if (!offsets.has_value()) {
            return false;
        }
        for (int index = 0; index < offsets->size(); ++index) {
            if (summary->records >= max_records) {
                m_blockers.append(QStringLiteral("HFS+ attributes consistency record cap reached"));
                return false;
            }
            const HfsAttributeLeafContext context{
                .node = node,
                .offsets = *offsets,
                .node_size = nodeSize,
                .node_number = nodeNumber,
            };
            scanAttributeRecord(context, index, summary);
            if (!m_blockers.isEmpty()) {
                return false;
            }
        }
        return true;
    }

    void scanAttributeRecord(const HfsAttributeLeafContext& context,
                             int index,
                             HfsAttributeScanSummary* summary) {
        const qsizetype start = context.offsets.at(index);
        const qsizetype end = recordEnd(context.node, context.offsets, index);
        if (end <= start || end > context.node.size()) {
            m_blockers.append(QStringLiteral("Invalid HFS+ attributes record length"));
            return;
        }
        const auto record = parseAttributeRecord(context.node,
                                                 HfsAttributeRecordBounds{
                                                     .offset = start,
                                                     .end = end,
                                                     .node_size = context.node_size,
                                                     .node_number = context.node_number,
                                                 });
        ++summary->records;
        if (!record.has_value()) {
            ++summary->other_records;
            m_warnings.append(QStringLiteral(
                "Skipped unsupported HFS+ attributes record key while scanning read-only"));
            return;
        }
        summary->parsed_records.append(*record);
        appendAttributeRecordSummary(*record, summary);
    }

    [[nodiscard]] std::optional<HfsAttributeRecord> parseAttributeRecord(
        const QByteArray& node, const HfsAttributeRecordBounds& bounds) const {
        const auto key = parseAttributeKey(node, bounds.offset, bounds.end);
        if (!key.has_value()) {
            return std::nullopt;
        }

        HfsAttributeRecord record;
        record.file_id = key->file_id;
        record.start_block = key->start_block;
        if (!attributeDataOffset(bounds, key->data_offset, &record.attribute_data_offset)) {
            return std::nullopt;
        }
        record.record_type = be32(node, key->data_offset);
        record.name = key->name;
        parseAttributePayload(node, key->data_offset, bounds.end, &record);
        return record;
    }

    [[nodiscard]] static std::optional<HfsAttributeKeyInfo> parseAttributeKey(
        const QByteArray& node, qsizetype offset, qsizetype end) {
        if (!hasBytes(node, offset, kUint16Size)) {
            return std::nullopt;
        }
        const uint16_t keyLength = be16(node, offset);
        if (keyLength < kHfsAttributeMinimumKeyBytes || keyLength > kHfsAttributeMaximumKeyBytes ||
            !hasBytes(node, offset, kUint16Size + keyLength)) {
            return std::nullopt;
        }
        const qsizetype dataOffset = offset + kUint16Size + keyLength;
        if (dataOffset + kHfsAttributeRecordTypeBytes > end) {
            return std::nullopt;
        }
        const uint16_t name_length = be16(node, offset + kHfsAttributeKeyNameLengthOffset);
        if (name_length > kHfsMaximumNameChars) {
            return std::nullopt;
        }
        const qsizetype name_bytes = static_cast<qsizetype>(name_length) * kUint16Size;
        const qsizetype name_offset = offset + kHfsAttributeKeyNameOffset;
        if (name_offset > dataOffset || dataOffset - name_offset < name_bytes) {
            return std::nullopt;
        }

        HfsAttributeKeyInfo key;
        key.file_id = be32(node, offset + kHfsAttributeKeyFileIdOffset);
        key.start_block = be32(node, offset + kHfsAttributeKeyStartBlockOffset);
        key.data_offset = dataOffset;
        key.name = unicodeField(node, name_offset, name_length);
        if (key.name.contains(QChar::Null)) {
            return std::nullopt;
        }
        return key;
    }

    [[nodiscard]] static bool attributeDataOffset(const HfsAttributeRecordBounds& bounds,
                                                  qsizetype dataOffset,
                                                  uint64_t* output) {
        uint64_t node_base = 0;
        return dataOffset >= 0 && checkedMul(bounds.node_number, bounds.node_size, &node_base) &&
               checkedAdd(node_base, static_cast<uint64_t>(dataOffset), output);
    }

    void parseAttributePayload(const QByteArray& node,
                               qsizetype dataOffset,
                               qsizetype end,
                               HfsAttributeRecord* record) const {
        if (record->record_type == kHfsAttributeInlineDataRecord) {
            parseInlineAttributePayload(node, dataOffset, end, record);
            return;
        }

        const qsizetype typed_payload_offset = dataOffset + kHfsAttributeForkDataOffset;
        if (record->record_type == kHfsAttributeForkDataRecord) {
            if (!hasBytes(node, typed_payload_offset, kHfsForkDataBytes) ||
                typed_payload_offset + kHfsForkDataBytes > end) {
                record->payload_complete = false;
                return;
            }
            const HfsForkData fork = parseFork(node, typed_payload_offset);
            record->has_fork_data = true;
            record->fork_data = fork;
            record->fork_logical_size = fork.logical_size;
            record->fork_total_blocks = fork.total_blocks;
            record->fork_extent_count = fork.extents.size();
            return;
        }

        if (record->record_type == kHfsAttributeExtentsRecord) {
            if (!hasBytes(node, typed_payload_offset, kHfsExtentsRecordBytes) ||
                typed_payload_offset + kHfsExtentsRecordBytes > end) {
                record->payload_complete = false;
                return;
            }
            record->has_extent_data = true;
            record->extent_count = countExtents(node, typed_payload_offset);
            record->extents = parseExtents(node, typed_payload_offset);
        }
    }

    void parseInlineAttributePayload(const QByteArray& node,
                                     qsizetype dataOffset,
                                     qsizetype end,
                                     HfsAttributeRecord* record) const {
        const qsizetype size_offset = dataOffset + kHfsAttributeInlineSizeOffset;
        const qsizetype value_offset = dataOffset + kHfsAttributeInlineDataOffset;
        if (!hasBytes(node, size_offset, kUint32Size) || value_offset > end) {
            record->payload_complete = false;
            record->inline_available_bytes =
                std::max<qsizetype>(0, end - (dataOffset + kHfsAttributeRecordTypeBytes));
            return;
        }
        record->inline_size = be32(node, size_offset);
        if (!checkedAdd(record->attribute_data_offset,
                        kHfsAttributeInlineSizeOffset,
                        &record->inline_size_offset) ||
            !checkedAdd(record->attribute_data_offset,
                        kHfsAttributeInlineDataOffset,
                        &record->inline_data_offset)) {
            record->payload_complete = false;
            return;
        }
        record->inline_available_bytes = std::max<qsizetype>(0, end - value_offset);
        if (record->inline_size > static_cast<uint32_t>(record->inline_available_bytes)) {
            record->payload_complete = false;
            return;
        }
        record->has_inline_data = true;
        record->inline_data = node.mid(value_offset, static_cast<qsizetype>(record->inline_size));
    }

    [[nodiscard]] static int countExtents(const QByteArray& node, qsizetype offset) {
        return parseExtents(node, offset).size();
    }

    [[nodiscard]] static QVector<HfsExtent> parseExtents(const QByteArray& node, qsizetype offset) {
        QVector<HfsExtent> extents;
        for (int index = 0; index < kHfsExtentCount; ++index) {
            const qsizetype extentOffset = offset + index * kHfsExtentBytes;
            const uint32_t start = be32(node, extentOffset + kHfsExtentStartBlockOffset);
            const uint32_t blockCount = be32(node, extentOffset + kHfsExtentBlockCountOffset);
            if (blockCount == 0) {
                // The first zero-count entry TERMINATES the list (matching parseFork); skipping
                // it and continuing would compact a malformed record and mismap every later
                // extent onto the wrong logical blocks.
                break;
            }
            extents.append(HfsExtent{.start_block = start, .block_count = blockCount});
        }
        return extents;
    }

    [[nodiscard]] static QString unicodeField(const QByteArray& node,
                                              qsizetype offset,
                                              uint16_t length) {
        QString value;
        value.reserve(length);
        for (uint16_t index = 0; index < length; ++index) {
            value.append(QChar(be16(node, offset + (index * kUint16Size))));
        }
        return value;
    }

    static void appendAttributeRecordSummary(const HfsAttributeRecord& record,
                                             HfsAttributeScanSummary* summary) {
        if (record.record_type == kHfsAttributeInlineDataRecord) {
            ++summary->inline_records;
        } else if (record.record_type == kHfsAttributeForkDataRecord) {
            ++summary->fork_records;
        } else if (record.record_type == kHfsAttributeExtentsRecord) {
            ++summary->extent_records;
        } else {
            ++summary->other_records;
        }
        const QString name = record.name.trimmed();
        if (!name.isEmpty() && !summary->names.contains(name)) {
            summary->names.append(name);
        }
        const QString metadata = attributeRecordMetadata(record);
        if (!metadata.isEmpty()) {
            summary->metadata.append(metadata);
        }
    }

    [[nodiscard]] static QString attributeRecordMetadata(const HfsAttributeRecord& record) {
        const QString label =
            record.name.trimmed().isEmpty()
                ? QStringLiteral("file-id %1").arg(record.file_id)
                : QStringLiteral("%1 on file-id %2").arg(record.name.trimmed()).arg(record.file_id);
        if (!record.payload_complete) {
            return QStringLiteral("%1: record metadata truncated").arg(label);
        }
        if (record.record_type == kHfsAttributeInlineDataRecord) {
            // The record.payload_complete guard above already returned for truncated records,
            // so no redundant re-check is needed here (it was dead code -- always false).
            return QStringLiteral("%1: inline attribute size %2 bytes")
                .arg(label)
                .arg(record.inline_size);
        }
        if (record.record_type == kHfsAttributeForkDataRecord && record.has_fork_data) {
            return QStringLiteral("%1: fork attribute size %2 bytes, blocks %3, extents %4")
                .arg(label)
                .arg(record.fork_logical_size)
                .arg(record.fork_total_blocks)
                .arg(record.fork_extent_count);
        }
        if (record.record_type == kHfsAttributeExtentsRecord && record.has_extent_data) {
            return QStringLiteral("%1: extent attribute records %2")
                .arg(label)
                .arg(record.extent_count);
        }
        return {};
    }

    [[nodiscard]] static QVector<PartitionHfsAttributeMetadata> attributeMetadataRecords(
        const HfsAttributeScanSummary& summary) {
        QVector<PartitionHfsAttributeMetadata> records;
        records.reserve(summary.parsed_records.size());
        for (const auto& record : summary.parsed_records) {
            PartitionHfsAttributeMetadata metadata;
            metadata.file_id = record.file_id;
            metadata.start_block = record.start_block;
            metadata.name = record.name;
            if (record.record_type == kHfsAttributeInlineDataRecord) {
                metadata.storage = QStringLiteral("inline");
                metadata.size_bytes = record.inline_size;
                metadata.readable = record.payload_complete && record.has_inline_data;
            } else if (record.record_type == kHfsAttributeForkDataRecord) {
                metadata.storage = QStringLiteral("fork");
                metadata.size_bytes = record.fork_logical_size;
                metadata.extent_count = record.fork_extent_count;
                metadata.readable = record.payload_complete && record.has_fork_data;
            } else if (record.record_type == kHfsAttributeExtentsRecord) {
                metadata.storage = QStringLiteral("extents");
                metadata.extent_count = record.extent_count;
            } else {
                metadata.storage = QStringLiteral("other");
            }
            records.append(metadata);
        }
        return records;
    }

    static void appendAttributeDetails(const HfsAttributeScanSummary& summary,
                                       QStringList* details) {
        details->append(
            QStringLiteral("Attributes file: %1")
                .arg(summary.present ? QStringLiteral("present") : QStringLiteral("not present")));
        if (!summary.present) {
            return;
        }
        details->append(QStringLiteral("Attribute records scanned: %1").arg(summary.records));
        details->append(QStringLiteral("Attribute leaf nodes scanned: %1").arg(summary.leaf_nodes));
        details->append(QStringLiteral("Inline attribute records: %1").arg(summary.inline_records));
        details->append(QStringLiteral("Fork attribute records: %1").arg(summary.fork_records));
        details->append(QStringLiteral("Extent attribute records: %1").arg(summary.extent_records));
        details->append(QStringLiteral("Other attribute records: %1").arg(summary.other_records));
        if (!summary.names.isEmpty()) {
            details->append(QStringLiteral("Attribute names: %1")
                                .arg(summary.names.join(QStringLiteral(", "))));
        }
        if (!summary.metadata.isEmpty()) {
            details->append(QStringLiteral("Attribute metadata: %1")
                                .arg(summary.metadata.join(QStringLiteral("; "))));
        }
    }

    [[nodiscard]] static std::optional<HfsAttributeRecord> findReadableAttribute(
        const HfsAttributeScanSummary& summary, uint32_t fileId, const QString& name) {
        const QString trimmed = name.trimmed();
        for (const auto& record : summary.parsed_records) {
            if (record.file_id == fileId && record.name == trimmed &&
                (record.record_type == kHfsAttributeInlineDataRecord ||
                 record.record_type == kHfsAttributeForkDataRecord)) {
                return record;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] static std::optional<HfsAttributeRecord> findAttributeByIdAndName(
        const HfsAttributeScanSummary& summary, uint32_t fileId, const QString& name) {
        for (const auto& record : summary.parsed_records) {
            if (record.file_id == fileId && record.name == name) {
                return record;
            }
        }
        return std::nullopt;
    }

    static void appendInlineAttributeRecordBlockers(const HfsAttributeRecord& record,
                                                    const QByteArray& data,
                                                    const PartitionHfsFileWriteOptions& options,
                                                    QStringList* blockers) {
        if (record.record_type != kHfsAttributeInlineDataRecord || !record.payload_complete ||
            !record.has_inline_data) {
            blockers->append(
                QStringLiteral("Only complete inline HFS+ attribute records are writable"));
            return;
        }
        if (!options.allow_compressed_file_mutation &&
            record.name == QStringLiteral("com.apple.decmpfs")) {
            blockers->append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
        if (static_cast<uint64_t>(data.size()) >
            static_cast<uint64_t>(record.inline_available_bytes)) {
            blockers->append(QStringLiteral(
                "HFS+ inline attribute replacement exceeds existing record capacity"));
        }
        if (record.inline_size_offset == 0 || record.inline_data_offset == 0) {
            blockers->append(
                QStringLiteral("HFS+ inline attribute record location is unavailable"));
        }
    }

    [[nodiscard]] std::optional<int> zeroInlineAttributeTail(const HfsAttributeRecord& record,
                                                             uint64_t new_size) {
        if (new_size >= record.inline_size) {
            return 0;
        }
        const uint64_t stale_bytes = record.inline_size - new_size;
        if (stale_bytes > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
            m_blockers.append(
                QStringLiteral("HFS+ inline attribute stale-tail zeroing is too large"));
            return std::nullopt;
        }
        const QByteArray zeros(static_cast<qsizetype>(stale_bytes), '\0');
        return writeForkBytes(m_volume.attributes_fork,
                              kHfsAttributesFileId,
                              kHfsDataForkType,
                              record.inline_data_offset + new_size,
                              zeros);
    }

    void appendForkAttributeRecordBlockers(const HfsAttributeRecord& record,
                                           const QVector<HfsAttributeRecord>& allRecords,
                                           const QByteArray& data,
                                           const PartitionHfsFileWriteOptions& options,
                                           QStringList* blockers) {
        appendForkAttributeTypeBlockers(record, options, blockers);
        if (!blockers->isEmpty()) {
            return;
        }
        appendForkAttributeSizeBlockers(record, data, options, blockers);
        const uint64_t bytes_to_cover = std::max(static_cast<uint64_t>(data.size()),
                                                 record.fork_logical_size);
        appendAttributeForkPhysicalMapBlockers(record, allRecords, bytes_to_cover, blockers);
    }

    static void appendForkAttributeTypeBlockers(const HfsAttributeRecord& record,
                                                const PartitionHfsFileWriteOptions& options,
                                                QStringList* blockers) {
        if (record.record_type != kHfsAttributeForkDataRecord || !record.payload_complete ||
            !record.has_fork_data) {
            blockers->append(
                QStringLiteral("Only complete fork-backed HFS+ attribute records are writable"));
            return;
        }
        if (!options.allow_compressed_file_mutation &&
            record.name == QStringLiteral("com.apple.decmpfs")) {
            blockers->append(QStringLiteral("HFS+ compressed-file mutation is blocked"));
        }
    }

    void appendForkAttributeSizeBlockers(const HfsAttributeRecord& record,
                                         const QByteArray& data,
                                         const PartitionHfsFileWriteOptions& options,
                                         QStringList* blockers) const {
        const uint64_t payloadBytes = static_cast<uint64_t>(data.size());
        const auto allocatedBytes = forkAllocatedBytes(record.fork_data);
        if (!allocatedBytes.has_value() || *allocatedBytes == 0) {
            blockers->append(QStringLiteral("HFS+ fork attribute allocation is not writable"));
            return;
        }
        if (payloadBytes > *allocatedBytes) {
            blockers->append(QStringLiteral(
                "HFS+ fork attribute replacement cannot grow beyond existing allocation"));
        }
        if (record.attribute_data_offset == 0) {
            blockers->append(QStringLiteral("HFS+ fork attribute record location is unavailable"));
        }
        if (record.fork_logical_size > options.max_write_bytes) {
            blockers->append(
                QStringLiteral("HFS+ fork attribute existing value exceeds configured write cap"));
        }
        if (payloadBytes < record.fork_logical_size &&
            record.fork_logical_size - payloadBytes > options.max_write_bytes) {
            blockers->append(QStringLiteral(
                "HFS+ fork attribute stale-tail zeroing exceeds configured write cap"));
        }
    }

    void appendAttributeForkPhysicalMapBlockers(const HfsAttributeRecord& record,
                                                const QVector<HfsAttributeRecord>& allRecords,
                                                uint64_t bytes_to_cover,
                                                QStringList* blockers) {
        if (bytes_to_cover == 0) {
            return;
        }
        uint64_t logical_blocks = bytes_to_cover / m_volume.block_size;
        if ((bytes_to_cover % m_volume.block_size) != 0) {
            ++logical_blocks;
        }
        QSet<uint64_t> seen_blocks;
        for (uint64_t logical_block = 0; logical_block < logical_blocks; ++logical_block) {
            const auto physical_block =
                physicalBlockForAttributeLogicalBlock(record, allRecords, logical_block);
            if (!physical_block.has_value()) {
                blockers->append(QStringLiteral(
                    "HFS+ fork attribute extent map does not cover existing allocation"));
                return;
            }
            if (!attributePhysicalBlockIsWritable(*physical_block, &seen_blocks, blockers)) {
                return;
            }
        }
    }

    [[nodiscard]] static std::optional<uint64_t> physicalBlockForAttributeLogicalBlock(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t logical_block) {
        const auto initial_block =
            physicalBlockInExtents(record.fork_data.extents, 0, logical_block);
        if (initial_block.has_value()) {
            return initial_block;
        }
        return physicalBlockFromAttributeExtents(record, allRecords, logical_block);
    }

    [[nodiscard]] bool attributePhysicalBlockIsWritable(uint64_t physical_block,
                                                        QSet<uint64_t>* seen_blocks,
                                                        QStringList* blockers) {
        if (physical_block == 0 || physical_block >= m_volume.total_blocks ||
            physical_block > std::numeric_limits<uint32_t>::max()) {
            blockers->append(QStringLiteral("HFS+ fork attribute extent is out of range"));
            return false;
        }
        const HfsExtent one_block{
            .start_block = static_cast<uint32_t>(physical_block),
            .block_count = 1,
        };
        if (extentOverlapsMetadata(one_block)) {
            blockers->append(QStringLiteral(
                "HFS+ fork attribute write refuses extents that overlap metadata forks"));
            return false;
        }
        if (seen_blocks->contains(physical_block)) {
            blockers->append(
                QStringLiteral("HFS+ fork attribute write refuses overlapping attribute extents"));
            return false;
        }
        seen_blocks->insert(physical_block);
        return allocationBlockIsMarked(physical_block, blockers);
    }

    [[nodiscard]] bool allocationBlockIsMarked(uint64_t physicalBlock, QStringList* blockers) {
        const uint64_t byte_offset = physicalBlock / 8U;
        if (byte_offset >= m_volume.allocation_fork.logical_size) {
            blockers->append(
                QStringLiteral("HFS+ allocation bitmap does not cover attribute extent"));
            return false;
        }
        const auto byte = readForkBytes(
            m_volume.allocation_fork, kHfsAllocationFileId, kHfsDataForkType, byte_offset, 1);
        if (!byte.has_value() || byte->size() != 1) {
            blockers->append(QStringLiteral("Unable to read HFS+ allocation bitmap byte"));
            blockers->append(m_blockers);
            return false;
        }
        const auto mask = static_cast<quint8>(0x80U >> (physicalBlock % 8U));
        if ((static_cast<quint8>(byte->at(0)) & mask) == 0) {
            blockers->append(
                QStringLiteral("HFS+ allocation bitmap did not mark attribute block allocated"));
            return false;
        }
        return true;
    }

    [[nodiscard]] std::optional<int> writeAttributeForkBytesWithinAllocated(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t offset,
        const QByteArray& data) {
        if (!forkWriteRequestFitsAllocation(
                record.fork_data, offset, static_cast<uint64_t>(data.size()))) {
            m_blockers.append(QStringLiteral("Requested HFS+ attribute write exceeds allocation"));
            return std::nullopt;
        }
        // A fork attribute's blocks are file data: the attributes B-tree record that names them
        // waits for a flush (the data barrier, orderForkWrite).
        m_unflushed_file_data_writes = true;

        int chunks = 0;
        auto remaining = static_cast<uint64_t>(data.size());
        uint64_t cursor = offset;
        qsizetype dataOffset = 0;
        while (remaining > 0) {
            const uint64_t within_block = cursor % m_volume.block_size;
            const uint64_t chunk_size = std::min<uint64_t>(remaining,
                                                           m_volume.block_size - within_block);
            const auto device_offset =
                deviceOffsetForAttributeForkCursor(record, allRecords, cursor, within_block);
            if (!device_offset.has_value() ||
                !writeAt(*device_offset, data.constData() + dataOffset, chunk_size)) {
                return std::nullopt;
            }
            cursor += chunk_size;
            remaining -= chunk_size;
            dataOffset += static_cast<qsizetype>(chunk_size);
            ++chunks;
        }
        return chunks;
    }

    [[nodiscard]] std::optional<int> zeroForkAttributeTail(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t new_size) {
        if (new_size >= record.fork_logical_size) {
            return 0;
        }
        const uint64_t stale_bytes = record.fork_logical_size - new_size;
        if (stale_bytes > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
            m_blockers.append(
                QStringLiteral("HFS+ fork attribute stale-tail zeroing is too large"));
            return std::nullopt;
        }
        const QByteArray zeros(static_cast<qsizetype>(stale_bytes), '\0');
        return writeAttributeForkBytesWithinAllocated(record, allRecords, new_size, zeros);
    }

    [[nodiscard]] std::optional<int> updateForkAttributeLogicalSize(
        const HfsAttributeRecord& record, uint64_t new_size) {
        uint64_t size_field_offset = 0;
        if (!checkedAdd(record.attribute_data_offset,
                        kHfsAttributeForkDataOffset + kHfsForkLogicalSizeOffset,
                        &size_field_offset)) {
            m_blockers.append(QStringLiteral("HFS+ fork attribute size-field offset overflow"));
            return std::nullopt;
        }
        return writeForkBytes(m_volume.attributes_fork,
                              kHfsAttributesFileId,
                              kHfsDataForkType,
                              size_field_offset,
                              be64Bytes(new_size));
    }

    [[nodiscard]] PartitionHfsAttributeReadResult readAttributeRecordValue(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t maxBytes,
        PartitionHfsAttributeReadResult result) {
        result.warnings = m_warnings;
        if (record.record_type == kHfsAttributeInlineDataRecord) {
            return readInlineAttributeValue(record, maxBytes, std::move(result));
        }
        if (record.record_type == kHfsAttributeForkDataRecord) {
            return readForkAttributeValue(record, allRecords, maxBytes, std::move(result));
        }
        result.blockers.append(QStringLiteral("Unsupported HFS+ attribute record type"));
        result.blockers.append(m_blockers);
        return result;
    }

    [[nodiscard]] PartitionHfsAttributeReadResult readInlineAttributeValue(
        const HfsAttributeRecord& record,
        uint64_t maxBytes,
        PartitionHfsAttributeReadResult result) const {
        if (!record.payload_complete || !record.has_inline_data) {
            result.blockers.append(QStringLiteral("HFS+ inline attribute payload is incomplete"));
            return result;
        }
        if (record.inline_size > maxBytes) {
            result.blockers.append(
                QStringLiteral(
                    "Selected HFS+ attribute is larger than the read cap (%1 > %2 bytes)")
                    .arg(record.inline_size)
                    .arg(maxBytes));
            return result;
        }
        result.storage = QStringLiteral("inline");
        result.data = record.inline_data;
        result.blockers = m_blockers;
        result.warnings = m_warnings;
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionHfsAttributeReadResult readForkAttributeValue(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t maxBytes,
        PartitionHfsAttributeReadResult result) {
        if (!record.payload_complete || !record.has_fork_data) {
            result.blockers.append(QStringLiteral("HFS+ fork attribute payload is incomplete"));
            return result;
        }
        if (record.fork_logical_size > maxBytes) {
            result.blockers.append(
                QStringLiteral(
                    "Selected HFS+ attribute is larger than the read cap (%1 > %2 bytes)")
                    .arg(record.fork_logical_size)
                    .arg(maxBytes));
            return result;
        }
        const auto bytes = readAttributeForkBytes(record, allRecords, 0, record.fork_logical_size);
        if (!bytes.has_value()) {
            result.blockers = m_blockers;
            return result;
        }
        result.storage = QStringLiteral("fork");
        result.data = *bytes;
        result.blockers = m_blockers;
        result.warnings = m_warnings;
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] std::optional<QByteArray> readAttributeForkBytes(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t offset,
        uint64_t length) {
        if (!forkReadRequestIsValid(record.fork_data, offset, length)) {
            m_blockers.append(QStringLiteral("Requested HFS+ attribute read is out of range"));
            return std::nullopt;
        }

        QByteArray output;
        output.reserve(static_cast<qsizetype>(length));
        uint64_t remaining = length;
        uint64_t cursor = offset;
        while (remaining > 0) {
            const auto chunk = readAttributeForkChunk(record, allRecords, cursor, remaining);
            if (!chunk.has_value()) {
                return std::nullopt;
            }
            output.append(chunk->bytes);
            cursor += chunk->size;
            remaining -= chunk->size;
        }
        return output;
    }

    [[nodiscard]] std::optional<HfsForkReadChunk> readAttributeForkChunk(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t cursor,
        uint64_t remaining) {
        const uint64_t within_block = cursor % m_volume.block_size;
        const uint64_t chunk_size = std::min<uint64_t>(remaining,
                                                       m_volume.block_size - within_block);
        const auto device_offset =
            deviceOffsetForAttributeForkCursor(record, allRecords, cursor, within_block);
        if (!device_offset.has_value()) {
            return std::nullopt;
        }
        const auto bytes = readAt(*device_offset, static_cast<qsizetype>(chunk_size));
        if (!bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read HFS+ attribute data"));
            return std::nullopt;
        }
        return HfsForkReadChunk{.bytes = *bytes, .size = chunk_size};
    }

    [[nodiscard]] std::optional<uint64_t> deviceOffsetForAttributeForkCursor(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t cursor,
        uint64_t within_block) {
        const auto block = physicalBlockForAttributeForkOffset(record, allRecords, cursor);
        if (!block.has_value()) {
            return std::nullopt;
        }
        return deviceOffsetForPhysicalBlock(*block, within_block);
    }

    [[nodiscard]] std::optional<uint64_t> physicalBlockForAttributeForkOffset(
        const HfsAttributeRecord& record,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t offset) {
        const uint64_t logical_block = offset / m_volume.block_size;
        const auto initial_block =
            physicalBlockInExtents(record.fork_data.extents, 0, logical_block);
        if (initial_block.has_value()) {
            return initial_block;
        }
        const auto overflow_block =
            physicalBlockFromAttributeExtents(record, allRecords, logical_block);
        if (overflow_block.has_value()) {
            return overflow_block;
        }
        m_blockers.append(QStringLiteral("HFS+ attribute overflow extent record was not found"));
        return std::nullopt;
    }

    [[nodiscard]] static std::optional<uint64_t> physicalBlockFromAttributeExtents(
        const HfsAttributeRecord& owner,
        const QVector<HfsAttributeRecord>& allRecords,
        uint64_t logical_block) {
        const HfsAttributeRecord* best = nullptr;
        for (const auto& record : allRecords) {
            if (record.record_type != kHfsAttributeExtentsRecord || !record.has_extent_data ||
                record.file_id != owner.file_id || record.name != owner.name ||
                record.start_block > logical_block) {
                continue;
            }
            if (!best || record.start_block > best->start_block) {
                best = &record;
            }
        }
        if (!best) {
            return std::nullopt;
        }
        return physicalBlockInExtents(best->extents, best->start_block, logical_block);
    }

    [[nodiscard]] std::optional<QByteArray> readExtentsNode(uint32_t nodeNumber) {
        if (nodeNumber >= m_extents.total_nodes) {
            m_blockers.append(QStringLiteral("HFS+ extents overflow node is out of range"));
            return std::nullopt;
        }
        uint64_t offset = 0;
        if (!checkedMul(nodeNumber, m_extents.node_size, &offset)) {
            m_blockers.append(QStringLiteral("HFS+ extents overflow node offset overflow"));
            return std::nullopt;
        }
        return readForkBytesInitialExtents(m_volume.extents_fork, offset, m_extents.node_size);
    }

    [[nodiscard]] std::optional<QVector<qsizetype>> recordOffsets(const QByteArray& node,
                                                                  uint16_t num_records) {
        const qsizetype nodeSize = node.size();
        if (num_records == 0 ||
            nodeSize < kBTreeNodeDescriptorBytes + (num_records * kUint16Size)) {
            return QVector<qsizetype>();
        }

        QVector<qsizetype> offsets;
        offsets.reserve(num_records);
        for (uint16_t index = 0; index < num_records; ++index) {
            const qsizetype table_offset = nodeSize - ((index + 1) * kUint16Size);
            const uint16_t offset = be16(node, table_offset);
            if (offset < kBTreeNodeDescriptorBytes || offset >= nodeSize) {
                m_blockers.append(QStringLiteral("Invalid HFS+ B-tree record offset"));
                return std::nullopt;
            }
            offsets.append(offset);
        }
        if (!std::is_sorted(offsets.cbegin(), offsets.cend())) {
            m_blockers.append(QStringLiteral("Unsorted HFS+ B-tree record offsets"));
            return std::nullopt;
        }
        return offsets;
    }

    [[nodiscard]] static qsizetype recordEnd(const QByteArray& node,
                                             const QVector<qsizetype>& offsets,
                                             int index) {
        if (index + 1 < offsets.size()) {
            return offsets.at(index + 1);
        }
        const qsizetype offsetTableStart = node.size() - ((offsets.size() + 1) * kUint16Size);
        const uint16_t freeOffset = be16(node, offsetTableStart);
        if (freeOffset > offsets.at(index) && freeOffset <= offsetTableStart) {
            return freeOffset;
        }
        return node.size() - (offsets.size() * kUint16Size);
    }

    void appendExtentsOverflowRecords(const QByteArray& node) {
        const uint16_t num_records = be16(node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(node, num_records);
        if (!offsets.has_value()) {
            return;
        }
        for (int index = 0; index < offsets->size(); ++index) {
            const qsizetype start = offsets->at(index);
            const qsizetype end = recordEnd(node, *offsets, index);
            if (end <= start || end > node.size()) {
                m_blockers.append(QStringLiteral("Invalid HFS+ extents overflow record length"));
                return;
            }
            const auto record = parseOverflowExtentRecord(node, start, end);
            if (record.has_value() && !record->extents.isEmpty()) {
                m_overflow_extents.append(*record);
            }
        }
    }

    [[nodiscard]] static std::optional<HfsOverflowExtentRecord> parseOverflowExtentRecord(
        const QByteArray& node, qsizetype offset, qsizetype end) {
        const uint16_t keyLength = be16(node, offset);
        if (keyLength != kHfsExtentsKeyLength || !hasBytes(node, offset, kUint16Size + keyLength)) {
            return std::nullopt;
        }

        const qsizetype dataOffset = offset + kUint16Size + keyLength;
        if (dataOffset > end || end - dataOffset < kHfsExtentsRecordBytes) {
            return std::nullopt;
        }
        const uint8_t forkType =
            static_cast<uint8_t>(node.at(offset + kHfsExtentsKeyForkTypeOffset));
        if (forkType != kHfsDataForkType && forkType != kHfsResourceForkType) {
            return std::nullopt;
        }

        HfsOverflowExtentRecord record;
        record.fork_type = forkType;
        record.file_id = be32(node, offset + kHfsExtentsKeyFileIdOffset);
        record.start_block = be32(node, offset + kHfsExtentsKeyStartBlockOffset);
        for (int index = 0; index < kHfsExtentCount; ++index) {
            const qsizetype extentOffset = dataOffset + index * kHfsExtentBytes;
            const uint32_t start = be32(node, extentOffset + kHfsExtentStartBlockOffset);
            const uint32_t count = be32(node, extentOffset + kHfsExtentBlockCountOffset);
            if (count == 0) {
                // First zero-count descriptor terminates the record (matching parseFork);
                // continuing would mismap later extents onto the wrong logical blocks.
                break;
            }
            record.extents.append(HfsExtent{.start_block = start, .block_count = count});
        }
        return record;
    }

    [[nodiscard]] static std::optional<QString> catalogName(const QByteArray& node,
                                                            qsizetype offset,
                                                            qsizetype end) {
        if (!hasBytes(node, offset + kHfsCatalogKeyNameLengthOffset, kUint16Size)) {
            return std::nullopt;
        }
        const uint16_t length = be16(node, offset + kHfsCatalogKeyNameLengthOffset);
        if (length > kHfsMaximumNameChars) {
            return std::nullopt;
        }
        const qsizetype name_bytes = static_cast<qsizetype>(length) * kUint16Size;
        const qsizetype nameOffset = offset + kHfsCatalogKeyNameOffset;
        if (nameOffset > end || end - nameOffset < name_bytes) {
            return std::nullopt;
        }

        QString name;
        name.reserve(length);
        for (uint16_t index = 0; index < length; ++index) {
            name.append(QChar(be16(node, nameOffset + (index * kUint16Size))));
        }
        // NUL and '/' are valid in an HFS+ on-disk catalog name: the kernel's POSIX
        // layer maps on-disk '/' to ':' and back, and the reserved hard-link metadata
        // directory is named with leading NULs ("\0\0\0\0HFS+ Private Data"). Rejecting
        // them broke mutation of any Apple-written volume that has hard links. Keep them
        // so existing records round-trip; callers that build host paths translate.
        return name;
    }

    [[nodiscard]] std::optional<HfsCatalogRecord> parseCatalogRecord(const QByteArray& node,
                                                                     qsizetype offset,
                                                                     qsizetype end,
                                                                     uint32_t nodeNumber) const {
        const auto key = parseCatalogKey(node, offset, end, nodeNumber);
        if (!key.has_value()) {
            return std::nullopt;
        }
        return parseCatalogDataRecord(node, *key);
    }

    [[nodiscard]] std::optional<HfsCatalogKeyInfo> parseCatalogKey(const QByteArray& node,
                                                                   qsizetype offset,
                                                                   qsizetype end,
                                                                   uint32_t nodeNumber) const {
        const uint16_t keyLength = be16(node, offset);
        if (keyLength < kHfsCatalogMinimumKeyBytes || keyLength > kHfsCatalogMaximumKeyBytes ||
            !hasBytes(node, offset, kUint16Size + keyLength)) {
            return std::nullopt;
        }

        const qsizetype dataOffset = offset + kUint16Size + keyLength;
        if (dataOffset + kUint16Size > end) {
            return std::nullopt;
        }
        const auto name = catalogName(node, offset, dataOffset);
        if (!name.has_value()) {
            return std::nullopt;
        }
        uint64_t node_base = 0;
        uint64_t catalogDataOffset = 0;
        if (!checkedMul(nodeNumber, m_catalog.node_size, &node_base) ||
            !checkedAdd(node_base, static_cast<uint64_t>(dataOffset), &catalogDataOffset)) {
            return std::nullopt;
        }
        return HfsCatalogKeyInfo{
            .parent_id = be32(node, offset + kHfsCatalogKeyParentIdOffset),
            .name = *name,
            .data_offset = dataOffset,
            .catalog_data_offset = catalogDataOffset,
        };
    }

    [[nodiscard]] static std::optional<HfsCatalogRecord> parseCatalogDataRecord(
        const QByteArray& node, const HfsCatalogKeyInfo& key) {
        HfsCatalogRecord record;
        record.parent_id = key.parent_id;
        record.name = key.name;
        record.catalog_data_offset = key.catalog_data_offset;
        record.record_type = be16(node, key.data_offset + kHfsCatalogRecordTypeOffset);
        if (record.record_type == kHfsCatalogFolderThreadRecord ||
            record.record_type == kHfsCatalogFileThreadRecord) {
            return record;
        }
        if (!catalogRecordTypeIsPayload(record.record_type)) {
            return std::nullopt;
        }
        if (!hasBytes(node, key.data_offset + kHfsCatalogRecordIdOffset, kUint32Size)) {
            return std::nullopt;
        }
        record.catalog_id = be32(node, key.data_offset + kHfsCatalogRecordIdOffset);
        if (record.regularFile()) {
            const qsizetype data_fork_offset = key.data_offset + kHfsCatalogFileDataForkOffset;
            const qsizetype resource_fork_offset = key.data_offset +
                                                   kHfsCatalogFileResourceForkOffset;
            if (!hasBytes(node, data_fork_offset, kHfsForkDataBytes) ||
                !hasBytes(node, resource_fork_offset, kHfsForkDataBytes)) {
                return std::nullopt;
            }
            record.data_fork = parseFork(node, data_fork_offset);
            record.data_size = record.data_fork.logical_size;
            record.resource_fork = parseFork(node, resource_fork_offset);
            record.resource_size = record.resource_fork.logical_size;
            // userInfo fdType/fdCreator @48/@52 and BSDInfo.special @44 identify
            // hard-link aliases ('hlnk'/'hfs+', special = iNodeNum) and symlinks
            // ('slnk'). All three offsets are < kHfsCatalogFileDataForkOffset (88),
            // which the fork bounds check above already validated as present.
            record.bsd_special = be32(node, key.data_offset + kHfsCatalogBsdSpecialOffset);
            record.file_type = be32(node, key.data_offset + kHfsCatalogFileTypeOffset);
            record.file_creator = be32(node, key.data_offset + kHfsCatalogFileCreatorOffset);
        }
        return record;
    }

    [[nodiscard]] static bool catalogRecordTypeIsPayload(uint16_t recordType) {
        return recordType == kHfsCatalogFolderRecord || recordType == kHfsCatalogFileRecord;
    }

    // The catalog leaf @p nodeNumber, next in a leaf-chain walk; nullopt (blocker appended) when
    // the walk has been there already, the node cannot be read, or it is not a leaf.
    [[nodiscard]] std::optional<QByteArray> nextCatalogLeaf(QSet<uint32_t>* seen,
                                                            uint32_t nodeNumber) {
        if (!enterLeafNode(seen, nodeNumber, QStringLiteral("catalog"))) {
            return std::nullopt;
        }
        auto node = readCatalogNode(nodeNumber);
        if (!node.has_value()) {
            return std::nullopt;
        }
        if (static_cast<int8_t>(node->at(kBTreeKindOffset)) != kBTreeLeafNode ||
            static_cast<uint8_t>(node->at(kBTreeHeightOffset)) != 1) {
            m_blockers.append(QStringLiteral("Invalid HFS+ catalog leaf node"));
            return std::nullopt;
        }
        return node;
    }

    [[nodiscard]] std::optional<QVector<HfsCatalogRecord>> childRecords(uint32_t folderId,
                                                                        int maxEntries) {
        QVector<HfsCatalogRecord> records;
        // Scan one past the cap so a folder with MORE children than the budget is detected and
        // surfaced as a truncation warning, rather than pre-truncated to exactly the budget and
        // reported as a complete listing (the exporter's cap detector never fires on a listing
        // that already fits, so the drop was silent).
        const int scan_cap = maxEntries < std::numeric_limits<int>::max() ? maxEntries + 1
                                                                          : maxEntries;
        uint32_t nodeNumber = m_catalog.first_leaf_node;
        int visited = 0;
        QSet<uint32_t> seen;
        while (nodeNumber != 0 && visited < kMaxCatalogLeafNodesToScan) {
            const auto node = nextCatalogLeaf(&seen, nodeNumber);
            if (!node.has_value()) {
                return std::nullopt;
            }
            appendChildRecords(*node, nodeNumber, folderId, scan_cap, &records);
            if (!m_blockers.isEmpty() || records.size() >= scan_cap) {
                break;
            }
            nodeNumber = be32(*node, 0);
            ++visited;
        }
        if (visited >= kMaxCatalogLeafNodesToScan) {
            m_blockers.append(QStringLiteral("HFS+ catalog scan limit reached"));
            return std::nullopt;
        }
        return finishChildRecords(records, maxEntries);
    }

    // Trim a one-past-the-cap scan back to the budget, warning when entries were dropped, and
    // return the listing (or nullopt on any recorded blocker).
    [[nodiscard]] std::optional<QVector<HfsCatalogRecord>> finishChildRecords(
        QVector<HfsCatalogRecord>& records, int maxEntries) {
        if (records.size() > maxEntries) {
            records.resize(maxEntries);
            m_warnings.append(QStringLiteral(
                "HFS+ directory listing truncated at the entry cap; some entries were not listed"));
        }
        return m_blockers.isEmpty() ? std::optional<QVector<HfsCatalogRecord>>(records)
                                    : std::nullopt;
    }

    void appendChildRecords(const QByteArray& node,
                            uint32_t nodeNumber,
                            uint32_t folderId,
                            int maxEntries,
                            QVector<HfsCatalogRecord>* records) {
        const uint16_t num_records = be16(node, kBTreeNumRecordsOffset);
        const auto offsets = recordOffsets(node, num_records);
        if (!offsets.has_value()) {
            return;
        }
        for (int index = 0; index < offsets->size() && records->size() < maxEntries; ++index) {
            const qsizetype start = offsets->at(index);
            const qsizetype end = recordEnd(node, *offsets, index);
            if (end <= start || end > node.size()) {
                m_blockers.append(QStringLiteral("Invalid HFS+ catalog record length"));
                return;
            }
            const auto record = parseCatalogRecord(node, start, end, nodeNumber);
            if (!record.has_value() || record->record_type == kHfsCatalogFolderThreadRecord ||
                record->record_type == kHfsCatalogFileThreadRecord) {
                continue;
            }
            if (record->parent_id == folderId) {
                records->append(*record);
            }
        }
    }

    [[nodiscard]] std::optional<uint32_t> resolveFolderPath(const QString& path) {
        const auto record = resolveCatalogPath(path);
        if (!record.has_value()) {
            if (normalizedDisplayPath(path) == QStringLiteral("/")) {
                return kHfsRootFolderId;
            }
            return std::nullopt;
        }
        if (!record->directory()) {
            m_blockers.append(QStringLiteral("Selected HFS+ path is not a directory"));
            return std::nullopt;
        }
        return record->catalog_id;
    }

    [[nodiscard]] std::optional<HfsCatalogRecord> resolveCatalogPath(const QString& path) {
        QStringList local_blockers;
        const QStringList parts = hfsPathParts(path, &local_blockers);
        if (!local_blockers.isEmpty()) {
            m_blockers.append(local_blockers);
            return std::nullopt;
        }
        if (parts.isEmpty()) {
            return HfsCatalogRecord{.parent_id = kHfsRootParentId,
                                    .name = QStringLiteral("/"),
                                    .record_type = kHfsCatalogFolderRecord,
                                    .catalog_id = kHfsRootFolderId,
                                    .data_fork = {},
                                    .resource_fork = {}};
        }

        uint32_t folderId = kHfsRootFolderId;
        HfsCatalogRecord current;
        for (int index = 0; index < parts.size(); ++index) {
            const auto match = findChild(folderId, parts.at(index));
            if (!match.has_value()) {
                m_blockers.append(QStringLiteral("HFS+ path not found: %1").arg(parts.at(index)));
                return std::nullopt;
            }
            current = *match;
            if (index + 1 < parts.size()) {
                if (!current.directory()) {
                    m_blockers.append(QStringLiteral("HFS+ path component is not a directory: %1")
                                          .arg(parts.at(index)));
                    return std::nullopt;
                }
                folderId = current.catalog_id;
            }
        }
        return current;
    }

    [[nodiscard]] std::optional<HfsCatalogRecord> findChild(uint32_t folderId,
                                                            const QString& name) {
        const auto records = childRecords(folderId, kDefaultPathResolveEntryLimit);
        if (!records.has_value()) {
            return std::nullopt;
        }
        for (const auto& record : *records) {
            if (record.name == name) {
                return record;
            }
        }
        if (m_catalog.key_compare_type == kHfsBinaryCompare) {
            return std::nullopt;
        }
        for (const auto& record : *records) {
            if (QString::compare(record.name, name, Qt::CaseInsensitive) == 0) {
                return record;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] static QString normalizedDisplayPath(const QString& path) {
        QStringList local_blockers;
        const QStringList parts = hfsPathParts(path, &local_blockers);
        if (parts.isEmpty()) {
            return QStringLiteral("/");
        }
        return QStringLiteral("/%1").arg(parts.join(QLatin1Char('/')));
    }

    [[nodiscard]] static PartitionHfsFileEntry entryFor(const HfsCatalogRecord& record,
                                                        const QString& parentPath) {
        return {
            .path = makeEntryPath(parentPath, record.name),
            .name = record.name,
            .type = typeNameForRecord(record.record_type),
            .catalog_id = record.catalog_id,
            .size_bytes = record.data_size,
            .resource_fork_size_bytes = record.resource_size,
            .directory = record.directory(),
            .regular_file = record.regularFile(),
            .hard_link = record.hardLinkAlias(),
            .symbolic_link = record.symlink(),
            .link_target_id = record.hardLinkAlias() ? record.bsd_special : 0,
        };
    }

    // Fill a hard-link alias entry's size from its shared inode. A dangling alias
    // must not fail the whole listing, so a failed resolution downgrades to a
    // warning rather than a blocker.
    void enrichHardLinkEntrySize(const HfsCatalogRecord& alias, PartitionHfsFileEntry* entry) {
        const qsizetype blocker_mark = m_blockers.size();
        const auto inode = resolveHardLinkInode(alias);
        if (inode.has_value()) {
            entry->size_bytes = inode->data_size;
            entry->resource_fork_size_bytes = inode->resource_size;
            return;
        }
        while (m_blockers.size() > blocker_mark) {
            m_warnings.append(m_blockers.takeLast());
        }
    }

    QIODevice* m_device{nullptr};
    HfsDurableFlush m_durable_flush{&flushDeviceBuffers};
    // Issue #9 write barriers: any write since the last durable flush, and any such write that
    // was not itself a top-level header write.
    bool m_unflushed_writes{false};
    bool m_unflushed_body_writes{false};
    // Issue #9 data barrier: a file's data (a data or resource fork, or a fork attribute's
    // blocks) was written since the last durable flush, so the next catalog, extents or
    // attributes B-tree write must wait for a flush.
    bool m_unflushed_file_data_writes{false};
    HfsVolume m_volume;
    HfsBTreeHeader m_catalog;
    HfsBTreeHeader m_extents;
    QVector<HfsOverflowExtentRecord> m_overflow_extents;
    QStringList m_blockers;
    QStringList m_warnings;
};

}  // namespace


}  // namespace sak
