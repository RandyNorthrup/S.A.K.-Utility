// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_apfs_import.cpp
/// @brief Arbitrary APFS import: rebuild a foreign volume into a fresh S.A.K. container.

#include "sak/partition_apfs_import.h"

#include "sak/apfs_compression.h"
#include "sak/app_paths.h"
#include "sak/format_utils.h"
#include "sak/no_follow_fs.h"
#include "sak/partition_apfs_file_system_reader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

namespace sak {
namespace {

// Entries read per directory: one past the reader's browse cap, so an over-cap directory is
// seen and refused rather than imported short.
constexpr int kImportDirectoryEntryCap = kPartitionApfsDefaultBrowseEntryLimit;
// Nesting the import walks before refusing (a corrupt or hostile cycle cannot recurse forever).
constexpr int kImportMaxDirectoryDepth = 64;
constexpr uint16_t kModeTypeMask = 0170000;
constexpr uint16_t kModeDirectory = 0040000;
constexpr uint16_t kModeRegularFile = 0100000;
constexpr uint16_t kModeSymlink = 0120000;
constexpr int kModeTextBase = 8;  ///< A mode is shown in octal, as Unix tools show it
constexpr qint64 kPublishCopyChunkBytes = qint64{1024} * 1024;
constexpr auto kSymlinkAttribute = "com.apple.fs.symlink";

enum class ImportKind : std::uint8_t {
    Directory,
    File,
    Symlink,
    Hardlink,
};

// One re-emitted entry, in creation order (a directory always precedes its children).
struct ImportStep {
    ImportKind kind{ImportKind::File};
    QString parent_path;  // "" = the volume root, else "/a/b"
    QString name;
    PartitionApfsFileEntry identity;
    QByteArray data;
    QVector<QPair<QByteArray, QByteArray>> xattrs;
    QString symlink_target;
    QString link_source_name;  // Hardlink: the root name that already holds the inode
};

struct ImportPlan {
    QString volume_name;
    PartitionApfsFileEntry root_identity;
    QVector<QPair<QByteArray, QByteArray>> root_xattrs;
    QVector<ImportStep> steps;
};

struct ImportWalk {
    QString source;
    ImportPlan* plan{nullptr};
    PartitionApfsImportResult* result{nullptr};
    QSet<uint64_t> visited_directories;
    QHash<uint64_t, QString> first_name_by_inode;  // regular file inode -> first imported path
};

QVector<QPair<QByteArray, QByteArray>> embeddedAttributes(
    const QVector<QPair<QString, QByteArray>>& xattrs, const QString& skip = {}) {
    QVector<QPair<QByteArray, QByteArray>> out;
    for (const auto& [name, value] : xattrs) {
        if (name != skip) {
            out.append({name.toUtf8(), value});
        }
    }
    return out;
}

// The volume facts that make a faithful rebuild impossible.
bool appendVolumeBlockers(const PartitionApfsFileReadResult& root, QStringList* blockers) {
    if (root.volume_count > 1) {
        blockers->append(QStringLiteral("APFS import: the source container holds %1 volumes; "
                                        "import rebuilds one volume and would drop the others")
                             .arg(root.volume_count));
    }
    if (root.case_sensitive) {
        blockers->append(QStringLiteral(
            "APFS import: the source volume is case-sensitive; S.A.K. formats case-insensitive "
            "volumes, so names that differ only by case cannot be reproduced"));
    }
    if (root.snapshot_count > 0) {
        blockers->append(
            QStringLiteral("APFS import: the source volume has %1; import copies the live tree "
                           "only and would drop %2")
                .arg(countOf(static_cast<qint64>(root.snapshot_count),
                             QStringLiteral("snapshot"),
                             QStringLiteral("snapshots")),
                     root.snapshot_count == 1 ? QStringLiteral("it") : QStringLiteral("them")));
    }
    return blockers->isEmpty();
}

// The refusal for an entry holding data-stream attributes, which the rebuild cannot carry.
QString streamAttributesBlocker(const QString& path, const QStringList& names) {
    return QStringLiteral("APFS import: '%1' has %2 the rebuild cannot carry: %3")
        .arg(path,
             countOf(names.size(),
                     QStringLiteral("data-stream attribute"),
                     QStringLiteral("data-stream attributes")),
             names.join(QStringLiteral(", ")));
}

// The attributes of `path` (any type), refusing data-stream attributes the rebuild cannot carry.
std::optional<PartitionApfsFileReadResult> readEntryAttributes(const ImportWalk& walk,
                                                               const QString& path) {
    auto attrs = PartitionApfsFileSystemReader::readAttributesFromImage(walk.source, path);
    if (!attrs.ok) {
        walk.result->blockers.append(QStringLiteral("APFS import: unable to read '%1': %2")
                                         .arg(path, attrs.blockers.join(QStringLiteral("; "))));
        return std::nullopt;
    }
    if (!attrs.stream_xattr_names.isEmpty()) {
        walk.result->blockers.append(streamAttributesBlocker(path, attrs.stream_xattr_names));
        return std::nullopt;
    }
    return attrs;
}

bool planRoot(const ImportWalk* walk) {
    const auto attrs = readEntryAttributes(*walk, QStringLiteral("/"));
    if (!attrs.has_value() || !appendVolumeBlockers(*attrs, &walk->result->blockers)) {
        return false;
    }
    walk->plan->volume_name = attrs->volume_name;
    walk->plan->root_identity = attrs->entries.constFirst();
    walk->plan->root_xattrs = embeddedAttributes(attrs->xattrs);
    return true;
}

QString importParentPath(const QString& dir_path) {
    return dir_path == QStringLiteral("/") ? QString() : dir_path;
}

bool planSymlink(const ImportWalk* walk,
                 const QString& dir_path,
                 const PartitionApfsFileEntry& entry) {
    const auto attrs = readEntryAttributes(*walk, entry.path);
    if (!attrs.has_value()) {
        return false;
    }
    QByteArray target;
    for (const auto& [name, value] : attrs->xattrs) {
        if (name == QLatin1StringView(kSymlinkAttribute)) {
            target = value;
        }
    }
    while (target.endsWith('\0')) {
        target.chop(1);
    }
    if (target.isEmpty()) {
        walk->result->blockers.append(
            QStringLiteral("APFS import: symlink '%1' has no target").arg(entry.path));
        return false;
    }
    walk->plan->steps.append({
        .kind = ImportKind::Symlink,
        .parent_path = importParentPath(dir_path),
        .name = entry.name,
        .identity = entry,
        .data = QByteArray(),
        .xattrs = embeddedAttributes(attrs->xattrs, QString::fromLatin1(kSymlinkAttribute)),
        .symlink_target = QString::fromUtf8(target),
        .link_source_name = QString(),
    });
    ++walk->result->imported_symlink_count;
    return true;
}

// A second name of an already-imported inode. Only root names can be linked by the writer.
bool planHardlink(const ImportWalk* walk,
                  const QString& dir_path,
                  const PartitionApfsFileEntry& entry) {
    const QString first = walk->first_name_by_inode.value(entry.object_id);
    if (dir_path != QStringLiteral("/") || first.count(QLatin1Char('/')) != 1) {
        walk->result->blockers.append(
            QStringLiteral("APFS import: hard link '%1' (also '%2') is below the volume root; "
                           "only root hard links can be rebuilt")
                .arg(entry.path, first));
        return false;
    }
    walk->plan->steps.append({
        .kind = ImportKind::Hardlink,
        .parent_path = QString(),
        .name = entry.name,
        .identity = entry,
        .data = QByteArray(),
        .xattrs = decltype(ImportStep::xattrs)(),
        .symlink_target = QString(),
        .link_source_name = first.mid(1),
    });
    ++walk->result->imported_hardlink_count;
    return true;
}

bool planFile(ImportWalk* walk, const QString& dir_path, const PartitionApfsFileEntry& entry) {
    if (walk->first_name_by_inode.contains(entry.object_id)) {
        return planHardlink(walk, dir_path, entry);
    }
    const auto read = PartitionApfsFileSystemReader::readFileFromImage(walk->source,
                                                                       entry.path,
                                                                       entry.size_bytes);
    if (!read.ok || read.truncated || std::cmp_not_equal(read.data.size(), entry.size_bytes)) {
        walk->result->blockers.append(
            QStringLiteral("APFS import: unable to read '%1' whole: %2")
                .arg(entry.path, read.blockers.join(QStringLiteral("; "))));
        return false;
    }
    if (!read.stream_xattr_names.isEmpty()) {
        walk->result->blockers.append(streamAttributesBlocker(entry.path, read.stream_xattr_names));
        return false;
    }
    PartitionApfsFileEntry identity = entry;
    if (entry.compressed) {
        // Re-emitted uncompressed with identical content: the flag would otherwise send the
        // kernel looking for a decmpfs attribute that is not there.
        identity.bsd_flags &= ~kApfsInodeBsdCompressed;
        ++walk->result->decompressed_file_count;
    }
    walk->result->densified_file_count += entry.sparse ? 1 : 0;
    walk->first_name_by_inode.insert(entry.object_id, entry.path);
    walk->plan->steps.append({
        .kind = ImportKind::File,
        .parent_path = importParentPath(dir_path),
        .name = entry.name,
        .identity = identity,
        .data = read.data,
        .xattrs = embeddedAttributes(read.xattrs),
        .symlink_target = QString(),
        .link_source_name = QString(),
    });
    ++walk->result->imported_file_count;
    return true;
}

bool planDirectory(ImportWalk* walk, const QString& dir_path, int depth);

bool planEntry(ImportWalk* walk,
               const QString& dir_path,
               const PartitionApfsFileEntry& entry,
               int depth) {
    const uint16_t type = entry.mode & kModeTypeMask;
    if (entry.directory && type == kModeDirectory) {
        const auto attrs = readEntryAttributes(*walk, entry.path);
        if (!attrs.has_value()) {
            return false;
        }
        walk->plan->steps.append({
            .kind = ImportKind::Directory,
            .parent_path = importParentPath(dir_path),
            .name = entry.name,
            .identity = entry,
            .data = QByteArray(),
            .xattrs = embeddedAttributes(attrs->xattrs),
            .symlink_target = QString(),
            .link_source_name = QString(),
        });
        ++walk->result->imported_directory_count;
        return planDirectory(walk, entry.path, depth + 1);
    }
    if (entry.symlink && type == kModeSymlink) {
        return planSymlink(walk, dir_path, entry);
    }
    if (entry.regular_file && type == kModeRegularFile) {
        return planFile(walk, dir_path, entry);
    }
    walk->result->blockers.append(
        QStringLiteral("APFS import: '%1' is a special file (mode %2) the rebuild cannot carry")
            .arg(entry.path)
            .arg(entry.mode, 0, kModeTextBase));
    return false;
}

bool planDirectory(ImportWalk* walk, const QString& dir_path, int depth) {
    const auto listing = PartitionApfsFileSystemReader::listDirectoryFromImage(
        walk->source, dir_path, kImportDirectoryEntryCap + 1);
    if (!listing.ok) {
        walk->result->blockers.append(
            QStringLiteral("APFS import: unable to list '%1': %2")
                .arg(dir_path, listing.blockers.join(QStringLiteral("; "))));
        return false;
    }
    const uint64_t dir_id = listing.listed_directory.object_id;
    if (listing.entries.size() > kImportDirectoryEntryCap || depth > kImportMaxDirectoryDepth ||
        walk->visited_directories.contains(dir_id)) {
        walk->result->blockers.append(
            QStringLiteral("APFS import: '%1' is over the %2-entry or %3-level cap, or reached "
                           "twice; refusing a partial import")
                .arg(dir_path)
                .arg(kImportDirectoryEntryCap)
                .arg(kImportMaxDirectoryDepth));
        return false;
    }
    walk->visited_directories.insert(dir_id);
    // A loop, not std::ranges::all_of: planEntry plans each entry (and its subtree) in listing
    // order and the walk stops at the first refusal; the standard does not promise all_of either.
    // NOLINTNEXTLINE(readability-use-anyofallof) ; the calls have effects that must run in order
    for (const auto& entry : listing.entries) {
        if (!planEntry(walk, dir_path, entry, depth)) {
            return false;
        }
    }
    return true;
}

// ---- Applying the plan: every step is one in-place commit into the next scratch image. ----

// The import's scratch folder: a new folder in this run's temporary folder (QDir::tempPath(),
// which app_paths points at data/temp/run-...), made fail-if-exists, with both folders held
// without following a link for the whole import (owner ruling 2026-11-11, F-L4-3; holdFolder, so
// a portable copy reached through a junction above its own folder still works). No link can
// redirect a scratch image's write or delete, and neither folder can be swapped meanwhile.
struct ImportScratch {
    no_follow::HeldDirectory parent;
    no_follow::HeldDirectory folder;
};

std::expected<ImportScratch, QString> openImportScratch() {
    auto parent = app_paths::holdFolder(QDir::tempPath(), false);
    if (!parent) {
        return std::unexpected(parent.error());
    }
    auto folder = parent->createUniqueChild(QStringLiteral("apfs-import-"), QString());
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return ImportScratch{.parent = std::move(*parent), .folder = std::move(*folder)};
}

// The scratch folder and every image left in it go, by removeTree (a link inside is removed
// itself), while the temporary folder is still held so the scratch folder's name cannot be
// swapped first. A folder that will not go is a warning: the container is already published or
// refused, and the run folder is removed when S.A.K. exits.
void removeImportScratch(ImportScratch scratch, QStringList* warnings) {
    const QString path = scratch.parent.filePath(QFileInfo(scratch.folder.path()).fileName());
    {
        // Closed first: Windows removes no folder that is open without delete sharing.
        const no_follow::HeldDirectory released = std::move(scratch.folder);
    }
    const auto removed = no_follow::removeTree(path);
    if (!removed) {
        warnings->append(QStringLiteral("APFS import: unable to remove its scratch folder %1: %2")
                             .arg(path, removed.error()));
    }
}

struct StagedImage {
    const no_follow::HeldDirectory* scratch{nullptr};
    QString current;
    int stage{0};

    QString next() { return scratch->filePath(QStringLiteral("import-%1.apfs").arg(stage++)); }
};

// The superseded image is deleted by its name in the held scratch folder (no_follow::removeFile:
// a link there would be removed itself, never what it points at), and `next` becomes current.
bool supersede(StagedImage* staged, const QString& next, QStringList* blockers) {
    const auto removed = no_follow::removeFile(*staged->scratch,
                                               QFileInfo(staged->current).fileName());
    if (!removed) {
        blockers->append(QStringLiteral("APFS import: unable to remove scratch image %1: %2")
                             .arg(staged->current, removed.error()));
        return false;
    }
    staged->current = next;
    return true;
}

bool advance(StagedImage* staged,
             const QString& next,
             const PartitionApfsImageCheckpointCommitResult& commit,
             const QString& what,
             QStringList* blockers) {
    if (!commit.ok) {
        blockers->append(QStringLiteral("APFS import: unable to re-emit %1: %2")
                             .arg(what, commit.blockers.join(QStringLiteral("; "))));
        return false;
    }
    return supersede(staged, next, blockers);
}

PartitionApfsImageFileInsertCommitRequest insertRequest(const ImportStep& step,
                                                        const PartitionApfsWriteOptions& options) {
    const auto& id = step.identity;
    return {
        .file_name = step.name,
        .file_data = step.data,
        .parent_directory_path = step.parent_path,
        .xattrs = step.xattrs,
        .preserve_inode_metadata = true,
        .inode_owner = id.uid,
        .inode_group = id.gid,
        .inode_mode = id.mode,
        .inode_bsd_flags = id.bsd_flags,
        .inode_create_time = id.create_time,
        .inode_mod_time = id.mod_time,
        .inode_change_time = id.change_time,
        .inode_access_time = id.access_time,
        .options = options,
        .symlink_target = step.symlink_target,
        .date_added = id.date_added,
    };
}

PartitionApfsImageRootDirectoryMutationRequest directoryRequest(
    const ImportStep& step, const PartitionApfsWriteOptions& options) {
    const auto& id = step.identity;
    return {
        .directory_name = step.name,
        .parent_directory_path = step.parent_path,
        .options = options,
        .preserve_inode_metadata = true,
        .inode_owner = id.uid,
        .inode_group = id.gid,
        .inode_mode = id.mode,
        .inode_bsd_flags = id.bsd_flags,
        .inode_create_time = id.create_time,
        .inode_mod_time = id.mod_time,
        .inode_change_time = id.change_time,
        .inode_access_time = id.access_time,
        .xattrs = step.xattrs,
        .date_added = id.date_added,
    };
}

PartitionApfsImageCheckpointCommitResult applyStep(const ImportStep& step,
                                                   const QString& source,
                                                   const QString& written,
                                                   const PartitionApfsWriteOptions& options) {
    if (step.kind == ImportKind::Directory) {
        auto request = directoryRequest(step, options);
        request.source_image_path = source;
        request.written_image_path = written;
        return PartitionApfsWriter::commitImageOnlyDirectoryCreate(request);
    }
    if (step.kind == ImportKind::Hardlink) {
        return PartitionApfsWriter::commitImageOnlyFileHardlink({
            .source_image_path = source,
            .written_image_path = written,
            .source_file_name = step.link_source_name,
            .link_file_name = step.name,
            .options = options,
            .date_added = step.identity.date_added,
        });
    }
    auto request = insertRequest(step, options);
    request.source_image_path = source;
    request.written_image_path = written;
    return PartitionApfsWriter::commitImageOnlyFileInsert(request);
}

bool formatFresh(const PartitionApfsImportRequest& request,
                 const ImportPlan& plan,
                 StagedImage* staged,
                 QStringList* blockers) {
    const QString fresh = staged->next();
    const auto format = PartitionApfsWriter::buildImageOnlyFormatImage({
        .image_path = fresh,
        .target_container_bytes = request.target_container_bytes,
        .block_size_bytes = request.block_size_bytes,
        .volume_name = plan.volume_name,
        .options = request.options,
    });
    if (!format.ok) {
        blockers->append(format.blockers.join(QStringLiteral("; ")));
        return false;
    }
    staged->current = fresh;
    return true;
}

// The volume root's identity rides on a label commit (same label) that replaces the root inode.
bool applyRootIdentity(const PartitionApfsImportRequest& request,
                       const ImportPlan& plan,
                       StagedImage* staged,
                       QStringList* blockers) {
    const auto& id = plan.root_identity;
    const QString next = staged->next();
    const auto label = PartitionApfsWriter::changeImageOnlyVolumeLabel({
        .source_image_path = staged->current,
        .written_image_path = next,
        .volume_name = plan.volume_name,
        .options = request.options,
        .preserve_root_metadata = true,
        .root_owner = id.uid,
        .root_group = id.gid,
        .root_mode = id.mode,
        .root_bsd_flags = id.bsd_flags,
        .root_create_time = id.create_time,
        .root_mod_time = id.mod_time,
        .root_change_time = id.change_time,
        .root_access_time = id.access_time,
        .root_xattrs = plan.root_xattrs,
    });
    if (!label.ok) {
        blockers->append(QStringLiteral("APFS import: unable to re-emit the volume root: %1")
                             .arg(label.blockers.join(QStringLiteral("; "))));
        return false;
    }
    return supersede(staged, next, blockers);
}

bool applyPlan(const PartitionApfsImportRequest& request,
               const ImportPlan& plan,
               StagedImage* staged,
               QStringList* blockers) {
    if (!formatFresh(request, plan, staged, blockers)) {
        return false;
    }
    for (const ImportStep& step : plan.steps) {
        const QString next = staged->next();
        const QString what = (step.parent_path.isEmpty() ? QString() : step.parent_path) +
                             QStringLiteral("/") + step.name;
        if (!advance(staged,
                     next,
                     applyStep(step, staged->current, next, request.options),
                     QStringLiteral("'%1'").arg(what),
                     blockers)) {
            return false;
        }
    }
    if (!request.added_file_name.trimmed().isEmpty()) {
        const QString next = staged->next();
        const auto added = PartitionApfsWriter::commitImageOnlyFileWrite({
            .source_image_path = staged->current,
            .written_image_path = next,
            .file_name = request.added_file_name,
            .file_data = request.added_file_data,
            .options = request.options,
        });
        if (!advance(staged, next, added, QStringLiteral("the added file"), blockers)) {
            return false;
        }
    }
    // Last, so the root keeps its adopted times after every child commit.
    return applyRootIdentity(request, plan, staged, blockers);
}

#ifdef SAK_PARTITION_FS_TEST_HOOKS
// Test-only seam (PartitionApfsImporter::setPublishChunkWriterForTesting): when set, it writes
// each chunk of the finished container to the staged output instead of the plain write below, so
// a test can see the bytes published and make the copy fail part-way. Not in the product.
std::function<bool(QIODevice*, const QByteArray&)>& publishChunkWriter() {
    static std::function<bool(QIODevice*, const QByteArray&)> injected;
    return injected;
}
#endif

// One chunk of the finished container written to the staged output, with the test-only seam.
bool writePublishChunk(QIODevice* sink, const QByteArray& chunk) {
#ifdef SAK_PARTITION_FS_TEST_HOOKS
    if (const auto& injected = publishChunkWriter()) {
        return injected(sink, chunk);
    }
#endif
    return sink->write(chunk) == chunk.size();
}

// Copy the finished container into a no_follow::StagedFile in the output's folder, held without
// following a link (app_paths::stageFile), and give it the output's name by a rename relative to
// that folder only after the whole copy (F-L4-3). As with QSaveFile, an existing output is
// replaced only by a complete container and a failure leaves no partial output (the staged file is
// deleted); unlike it, a link at the output's folder or name is never written through: a folder on
// the way that is a link refuses, a file link at the name is replaced, a junction there refuses.
std::expected<void, QString> copyAndPublish(const QString& staged, const QString& output) {
    QFile source(staged);
    if (!source.open(QIODevice::ReadOnly)) {
        return std::unexpected(source.errorString());
    }
    auto sink = app_paths::stageFile(output);
    if (!sink) {
        return std::unexpected(sink.error());
    }
    qint64 copied = 0;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(kPublishCopyChunkBytes);
        if (chunk.isEmpty() || !writePublishChunk(&sink->device(), chunk)) {
            return std::unexpected(QStringLiteral("the copy stopped after %1 bytes").arg(copied));
        }
        copied += chunk.size();
    }
    // ReplaceName: an earlier output at that name is replaced, as QSaveFile::commit() did.
    return sink->publish(no_follow::Publish::ReplaceName);
}

bool publish(const QString& staged, const QString& output, QStringList* blockers) {
    const auto published = copyAndPublish(staged, output);
    if (!published) {
        blockers->append(QStringLiteral("Unable to write imported container to %1: %2")
                             .arg(output, published.error()));
        return false;
    }
    return true;
}

}  // namespace

PartitionApfsImportResult PartitionApfsImporter::importImage(
    const PartitionApfsImportRequest& request) {
    PartitionApfsImportResult result;
    ImportPlan plan;
    ImportWalk walk{
        .source = request.source_image_path,
        .plan = &plan,
        .result = &result,
        .visited_directories = QSet<uint64_t>(),
        .first_name_by_inode = QHash<uint64_t, QString>(),
    };
    if (!planRoot(&walk) || !planDirectory(&walk, QStringLiteral("/"), 0)) {
        return result;
    }
    result.volume_name = plan.volume_name;
    auto scratch = openImportScratch();
    if (!scratch) {
        result.blockers.append(
            QStringLiteral("Unable to create scratch directory for APFS import: %1")
                .arg(scratch.error()));
        return result;
    }
    StagedImage staged{.scratch = &scratch->folder, .current = QString(), .stage = 0};
    const bool published = applyPlan(request, plan, &staged, &result.blockers) &&
                           publish(staged.current, request.output_image_path, &result.blockers);
    removeImportScratch(std::move(*scratch), &result.warnings);
    if (!published) {
        return result;
    }
    if (result.decompressed_file_count > 0 || result.densified_file_count > 0) {
        result.warnings.append(
            QStringLiteral("APFS import re-emitted %1 and %2 as plain files with identical content")
                .arg(countOf(result.decompressed_file_count,
                             QStringLiteral("compressed file"),
                             QStringLiteral("compressed files")),
                     countOf(result.densified_file_count,
                             QStringLiteral("sparse file"),
                             QStringLiteral("sparse files"))));
    }
    result.ok = true;
    return result;
}

#ifdef SAK_PARTITION_FS_TEST_HOOKS
void PartitionApfsImporter::setPublishChunkWriterForTesting(
    std::function<bool(QIODevice* sink, const QByteArray& chunk)> writer) {
    publishChunkWriter() = std::move(writer);
}
#endif

}  // namespace sak
