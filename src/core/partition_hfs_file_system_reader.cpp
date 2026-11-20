// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_hfs_file_system_reader.cpp
/// @brief Read-only HFS+/HFSX file browser for Partition Manager.

#include "sak/partition_hfs_file_system_reader.h"

#include "sak/partition_export_containment.h"
#include "sak/partition_hfs_internal.h"
#include "sak/partition_raw_device_io.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <functional>

namespace sak {

namespace {
PartitionHfsFileReadResult withOpenImage(
    const QString& imagePath,
    const std::function<PartitionHfsFileReadResult(QIODevice*)>& callback) {
    PartitionHfsFileReadResult result;
    if (imagePath.trimmed().isEmpty()) {
        result.blockers.append(QStringLiteral("Image path is required"));
        return result;
    }
    QString open_error;
    const auto image = openFileOrRawDeviceReadOnly(imagePath, &open_error);
    if (!image) {
        result.blockers.append(
            QStringLiteral("Unable to open HFS+ image read-only: %1").arg(open_error));
        return result;
    }
    return callback(image.get());
}

QString safeExportName(QString name, const QString& fallback_id) {
    name = name.trimmed();
    static const QRegularExpression kUnsafeChars(QStringLiteral(R"([<>:"/\\|?*\x00-\x1F])"));
    name.replace(kUnsafeChars, QStringLiteral("_"));
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        name.chop(1);
    }
    if (name.isEmpty()) {
        name = QStringLiteral("entry_%1").arg(fallback_id);
    }
    return name.left(kExportNameMaxCharacters);
}

QString uniquePath(const QDir& dir, const QString& safe_name, const QString& suffix_id) {
    QString candidate = dir.filePath(safe_name);
    if (!QFileInfo::exists(candidate)) {
        return candidate;
    }

    const QFileInfo info(safe_name);
    const QString base = info.completeBaseName().isEmpty() ? safe_name : info.completeBaseName();
    const QString suffix = info.suffix().isEmpty() ? QString()
                                                   : QStringLiteral(".%1").arg(info.suffix());
    for (int index = kFirstExportNameCollisionIndex; index < kMaxExportNameCollisionAttempts;
         ++index) {
        candidate =
            dir.filePath(QStringLiteral("%1_%2_%3%4").arg(base, suffix_id).arg(index).arg(suffix));
        if (!QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return {};
}

// The containment guard is defined once, in sak/partition_export_containment.h, and shared
// with the other raw-filesystem exporters. It used to be copied into each of the three,
// which is exactly how HFS+ came to ship without it (R5-P4-44).
using sak::partition_export::pathWithinRoot;
using sak::partition_export::writeFile;

struct HfsExportFrame {
    QString source_path;
    QString output_directory;
    uint32_t catalog_id{0};  // CNID of this directory; 0 = the export root
};

void appendHfsExportRequestBlockers(const QString& imagePath,
                                    const QString& outputDirectory,
                                    const PartitionHfsDirectoryExportOptions& options,
                                    QStringList* blockers) {
    if (imagePath.trimmed().isEmpty()) {
        blockers->append(QStringLiteral("Image path is required"));
    }
    if (outputDirectory.trimmed().isEmpty()) {
        blockers->append(QStringLiteral("Output directory is required"));
    }
    if (options.max_entries <= 0) {
        blockers->append(QStringLiteral("Export entry cap must be positive"));
    }
    if (options.max_file_bytes == 0 || options.max_total_bytes == 0) {
        blockers->append(QStringLiteral("Export byte caps must be positive"));
    }
}

class HfsDirectoryExporter {
public:
    HfsDirectoryExporter(QIODevice* image,
                         const PartitionHfsDirectoryExportOptions& options,
                         const QString& canonicalRoot)
        : m_image(image), m_options(options), canonical_root_(canonicalRoot) {}

    PartitionHfsDirectoryExportResult run(const QString& sourcePath,
                                          const QString& outputDirectory) {
        m_pending.append({
            .source_path = sourcePath.trimmed().isEmpty() ? QStringLiteral("/")
                                                          : sourcePath.trimmed(),
            .output_directory = outputDirectory,
        });
        while (!m_pending.isEmpty()) {
            if (!processFrame(m_pending.takeLast())) {
                break;
            }
        }
        m_result.ok = m_result.blockers.isEmpty();
        return m_result;
    }

private:
    bool processFrame(const HfsExportFrame& frame) {
        // Dedupe by CNID, not a folded path: on an HFSX (binary-compare) volume /Foo and /foo
        // are genuinely distinct directories that a lowercased path key would collide (dropping
        // one subtree), and HFS+ directory hard links reach one CNID by several paths (a path
        // key would re-export it or loop). The catalog id is unambiguous under either compare.
        if (m_visited_directories.contains(frame.catalog_id)) {
            return true;
        }
        m_visited_directories.insert(frame.catalog_id);

        const auto listing = PartitionHfsFileSystemReader::listDirectory(
            m_image,
            frame.source_path,
            std::max(1, m_options.max_entries - m_result.entries_scanned));
        m_result.warnings.append(listing.warnings);
        if (!listing.ok) {
            m_result.blockers.append(listing.blockers);
            return false;
        }
        return processEntries(listing.entries, QDir(frame.output_directory));
    }

    bool processEntries(const QVector<PartitionHfsFileEntry>& entries, const QDir& target_dir) {
        for (const auto& entry : entries) {
            if (!processEntry(entry, target_dir)) {
                return false;
            }
        }
        return true;
    }

    bool processEntry(const PartitionHfsFileEntry& entry, const QDir& targetDir) {
        if (!consumeEntrySlot()) {
            return false;
        }
        const QString suffixId = QString::number(entry.catalog_id, kExportNameFallbackBase);
        const QString safeName = safeExportName(entry.name, suffixId);
        const QString targetPath = uniquePath(targetDir, safeName, suffixId);
        if (targetPath.isEmpty()) {
            m_result.blockers.append(
                QStringLiteral("Unable to allocate unique output path for %1").arg(entry.path));
            return false;
        }
        if (entry.directory) {
            return exportDirectory(entry, targetPath);
        }
        if (!entry.regular_file) {
            m_result.warnings.append(
                QStringLiteral("Skipped unsupported HFS+ entry: %1").arg(entry.path));
            return true;
        }
        return exportFile(entry, targetDir, safeName, suffixId, targetPath);
    }

    bool consumeEntrySlot() {
        if (m_result.entries_scanned >= m_options.max_entries) {
            m_result.blockers.append(QStringLiteral("Export entry cap reached"));
            return false;
        }
        ++m_result.entries_scanned;
        return true;
    }

    bool exportDirectory(const PartitionHfsFileEntry& entry, const QString& targetPath) {
        if (!QDir().mkpath(targetPath)) {
            m_result.blockers.append(
                QStringLiteral("Unable to create exported directory: %1").arg(targetPath));
            return false;
        }
        // mkpath follows an existing reparse point instead of failing, so prove the realized
        // directory is still under the export root before anything is written beneath it.
        if (!pathWithinRoot(canonical_root_, targetPath)) {
            m_result.blockers.append(
                QStringLiteral("Exported directory escapes the export root (reparse point): %1")
                    .arg(targetPath));
            return false;
        }
        ++m_result.directories_exported;
        m_pending.append({
            .source_path = entry.path,
            .output_directory = targetPath,
            .catalog_id = entry.catalog_id,
        });
        return true;
    }

    bool exportFile(const PartitionHfsFileEntry& entry,
                    const QDir& target_dir,
                    const QString& safe_name,
                    const QString& suffix_id,
                    const QString& targetPath) {
        if (!fitsByteCaps(entry, entry.path)) {
            return false;
        }
        if (!exportDataFork(entry, targetPath)) {
            return false;
        }
        return entry.resource_fork_size_bytes == 0 ||
               exportResourceFork(entry, target_dir, safe_name, suffix_id);
    }

    bool exportDataFork(const PartitionHfsFileEntry& entry, const QString& targetPath) {
        const auto data_fork =
            PartitionHfsFileSystemReader::readFile(m_image, entry.path, m_options.max_file_bytes);
        m_result.warnings.append(data_fork.warnings);
        if (!data_fork.ok) {
            m_result.blockers.append(data_fork.blockers);
            return false;
        }
        if (!writeFile(
                targetPath, data_fork.data, &m_result.blockers, entry.path, canonical_root_)) {
            return false;
        }
        ++m_result.files_exported;
        m_result.bytes_exported += static_cast<uint64_t>(data_fork.data.size());
        return true;
    }

    bool exportResourceFork(const PartitionHfsFileEntry& entry,
                            const QDir& target_dir,
                            const QString& safe_name,
                            const QString& suffix_id) {
        const auto resource_fork = PartitionHfsFileSystemReader::readResourceFork(
            m_image, entry.path, m_options.max_file_bytes);
        m_result.warnings.append(resource_fork.warnings);
        if (!resource_fork.ok) {
            m_result.blockers.append(resource_fork.blockers);
            return false;
        }
        const QString resource_path =
            uniquePath(target_dir, QStringLiteral("%1.rsrc").arg(safe_name), suffix_id);
        if (resource_path.isEmpty()) {
            m_result.blockers.append(
                QStringLiteral("Unable to allocate resource-fork output path for %1")
                    .arg(entry.path));
            return false;
        }
        if (!writeFile(resource_path,
                       resource_fork.data,
                       &m_result.blockers,
                       QStringLiteral("%1 resource fork").arg(entry.path),
                       canonical_root_)) {
            return false;
        }
        ++m_result.resource_forks_exported;
        m_result.bytes_exported += static_cast<uint64_t>(resource_fork.data.size());
        return true;
    }

    bool fitsByteCaps(const PartitionHfsFileEntry& entry, const QString& entry_path) {
        const uint64_t entry_bytes = entry.size_bytes + entry.resource_fork_size_bytes;
        const bool file_too_large = entry.size_bytes > m_options.max_file_bytes ||
                                    entry.resource_fork_size_bytes > m_options.max_file_bytes;
        const bool total_too_large = m_result.bytes_exported > m_options.max_total_bytes ||
                                     entry_bytes >
                                         m_options.max_total_bytes - m_result.bytes_exported;
        if (file_too_large || total_too_large) {
            m_result.blockers.append(
                QStringLiteral("Export byte cap reached before %1").arg(entry_path));
            return false;
        }
        return true;
    }

    QIODevice* m_image;
    PartitionHfsDirectoryExportOptions m_options;
    PartitionHfsDirectoryExportResult m_result;
    QVector<HfsExportFrame> m_pending;
    QSet<uint32_t> m_visited_directories;
    const QString canonical_root_;
};

// Why a load() failed, as the reader itself recorded it. The public entry points used to replace
// that detail with a single generic sentence, so "no readable device", "volume header not found"
// and every specific validateVolume rejection reached the operator as the same unactionable
// string. The ext reader already surfaces its own blockers(); this brings HFS+ into line. The
// generic line is kept as a suffix -- it names which operation was refused -- and as the sole
// message if the reader somehow failed without recording a reason, so the result is never an
// empty blocker list claiming failure.
QStringList hfsLoadFailureBlockers(const HfsReader& reader, const QString& context) {
    QStringList blockers = reader.blockers();
    blockers.append(context);
    return blockers;
}

}  // namespace

PartitionHfsConsistencyCheckResult PartitionHfsFileSystemReader::checkConsistency(QIODevice* device,
                                                                                  int max_records) {
    HfsReader reader(device);
    if (!reader.load()) {
        PartitionHfsConsistencyCheckResult result = reader.consistencyFailureResult(
            QStringLiteral("Unable to open HFS+ filesystem for consistency check"));
        result.blockers = hfsLoadFailureBlockers(
            reader, QStringLiteral("Unable to open HFS+ filesystem for consistency check"));
        return result;
    }
    return reader.checkConsistency(max_records);
}

PartitionHfsConsistencyCheckResult PartitionHfsFileSystemReader::checkConsistencyFromImage(
    const QString& image_path, int max_records) {
    PartitionHfsConsistencyCheckResult result;
    if (image_path.trimmed().isEmpty()) {
        result.blockers.append(QStringLiteral("Image path is required"));
        return result;
    }
    QString open_error;
    const auto image = openFileOrRawDeviceReadOnly(image_path, &open_error);
    if (!image) {
        result.blockers.append(
            QStringLiteral("Unable to open HFS+ image read-only: %1").arg(open_error));
        return result;
    }
    return checkConsistency(image.get(), max_records);
}

PartitionHfsFileReadResult PartitionHfsFileSystemReader::listDirectory(QIODevice* device,
                                                                       const QString& path,
                                                                       int max_entries) {
    HfsReader reader(device);
    if (!reader.load()) {
        PartitionHfsFileReadResult result;
        result.blockers = hfsLoadFailureBlockers(
            reader, QStringLiteral("Unable to open HFS+ filesystem for listing"));
        return result;
    }
    return reader.listDirectory(path, max_entries);
}

PartitionHfsFileReadResult PartitionHfsFileSystemReader::listDirectoryFromImage(
    const QString& image_path, const QString& path, int max_entries) {
    return withOpenImage(image_path, [path, max_entries](QIODevice* device) {
        return PartitionHfsFileSystemReader::listDirectory(device, path, max_entries);
    });
}

PartitionHfsFileReadResult PartitionHfsFileSystemReader::readFile(QIODevice* device,
                                                                  const QString& path,
                                                                  uint64_t max_bytes) {
    HfsReader reader(device);
    if (!reader.load()) {
        PartitionHfsFileReadResult result;
        result.blockers = hfsLoadFailureBlockers(
            reader, QStringLiteral("Unable to open HFS+ filesystem for reading"));
        return result;
    }
    return reader.readFile(path, max_bytes);
}

PartitionHfsFileReadResult PartitionHfsFileSystemReader::readFileFromImage(
    const QString& image_path, const QString& path, uint64_t max_bytes) {
    return withOpenImage(image_path, [path, max_bytes](QIODevice* device) {
        return PartitionHfsFileSystemReader::readFile(device, path, max_bytes);
    });
}

PartitionHfsFileReadResult PartitionHfsFileSystemReader::readResourceFork(QIODevice* device,
                                                                          const QString& path,
                                                                          uint64_t max_bytes) {
    HfsReader reader(device);
    if (!reader.load()) {
        PartitionHfsFileReadResult result;
        result.blockers = hfsLoadFailureBlockers(
            reader, QStringLiteral("Unable to open HFS+ filesystem for reading"));
        return result;
    }
    return reader.readResourceFork(path, max_bytes);
}

PartitionHfsFileReadResult PartitionHfsFileSystemReader::readResourceForkFromImage(
    const QString& image_path, const QString& path, uint64_t max_bytes) {
    return withOpenImage(image_path, [path, max_bytes](QIODevice* device) {
        return PartitionHfsFileSystemReader::readResourceFork(device, path, max_bytes);
    });
}

PartitionHfsAttributeReadResult PartitionHfsFileSystemReader::readAttributeValue(
    QIODevice* device, uint32_t file_id, const QString& attribute_name, uint64_t max_bytes) {
    HfsReader reader(device);
    if (!reader.load()) {
        PartitionHfsAttributeReadResult result;
        result.file_id = file_id;
        result.attribute_name = attribute_name.trimmed();
        result.blockers = hfsLoadFailureBlockers(
            reader, QStringLiteral("Unable to open HFS+ filesystem for attribute reading"));
        return result;
    }
    return reader.readAttributeValue(file_id, attribute_name, max_bytes);
}

PartitionHfsAttributeReadResult PartitionHfsFileSystemReader::readAttributeValueFromImage(
    const QString& image_path,
    uint32_t file_id,
    const QString& attribute_name,
    uint64_t max_bytes) {
    PartitionHfsAttributeReadResult result;
    result.file_id = file_id;
    result.attribute_name = attribute_name.trimmed();
    if (image_path.trimmed().isEmpty()) {
        result.blockers.append(QStringLiteral("Image path is required"));
        return result;
    }
    QString open_error;
    const auto image = openFileOrRawDeviceReadOnly(image_path, &open_error);
    if (!image) {
        result.blockers.append(
            QStringLiteral("Unable to open HFS+ image read-only: %1").arg(open_error));
        return result;
    }
    return readAttributeValue(image.get(), file_id, attribute_name, max_bytes);
}

PartitionHfsDirectoryExportResult PartitionHfsFileSystemReader::exportDirectoryFromImage(
    const QString& image_path,
    const QString& source_path,
    const QString& output_directory,
    const PartitionHfsDirectoryExportOptions& options) {
    PartitionHfsDirectoryExportResult export_result;
    appendHfsExportRequestBlockers(image_path, output_directory, options, &export_result.blockers);
    if (!export_result.blockers.isEmpty()) {
        return export_result;
    }

    QString open_error;
    const auto image = openFileOrRawDeviceReadOnly(image_path, &open_error);
    if (!image) {
        export_result.blockers.append(
            QStringLiteral("Unable to open HFS+ image read-only: %1").arg(open_error));
        return export_result;
    }

    const QDir root(output_directory);
    if (!root.mkpath(QStringLiteral("."))) {
        export_result.blockers.append(QStringLiteral("Unable to create output directory"));
        return export_result;
    }
    // Resolve the export root ONCE: every realized directory and file target is proved to sit
    // under this canonical path, so an image-supplied name or a reparse point planted at an
    // ancestor cannot redirect a write outside it.
    const QString canonicalRoot = QFileInfo(root.absolutePath()).canonicalFilePath();
    if (canonicalRoot.isEmpty()) {
        export_result.blockers.append(QStringLiteral("Unable to resolve export root path"));
        return export_result;
    }

    return HfsDirectoryExporter(image.get(), options, canonicalRoot)
        .run(source_path, root.absolutePath());
}

#ifdef SAK_PARTITION_FS_TEST_HOOKS
bool PartitionHfsFileSystemReader::exportPathWithinRootForTesting(const QString& canonical_root,
                                                                  const QString& child) {
    return pathWithinRoot(canonical_root, child);
}
#endif  // SAK_PARTITION_FS_TEST_HOOKS

}  // namespace sak
