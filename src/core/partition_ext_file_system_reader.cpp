// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_ext_file_system_reader.cpp
/// @brief Read-only ext2/ext3/ext4 file browser for Partition Manager.

#include "sak/partition_ext_file_system_reader.h"

#include "sak/partition_export_containment.h"
#include "sak/partition_raw_device_io.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QRegularExpression>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <utility>

namespace sak {

namespace {

constexpr uint64_t kExtSuperblockOffset = 1024;
// A raw volume opened by Windows takes only seeks and reads on whole sectors. 4096 is a multiple
// of every sector size in use, so a read is widened to it and the bytes asked for cut out.
constexpr uint64_t kExtDeviceAlignment = 4096;
constexpr qsizetype kExtSuperblockSize = 1024;
constexpr qsizetype kExtMagicOffset = 0x38;
constexpr qsizetype kExtInodesCountOffset = 0x0;
constexpr qsizetype kExtBlocksCountLoOffset = 0x4;
constexpr qsizetype kExtFirstDataBlockOffset = 0x14;
constexpr qsizetype kExtLogBlockSizeOffset = 0x18;
constexpr qsizetype kExtBlocksPerGroupOffset = 0x20;
constexpr qsizetype kExtInodesPerGroupOffset = 0x28;
constexpr qsizetype kExtFeatureCompatOffset = 0x5C;
constexpr qsizetype kExtFeatureIncompatOffset = 0x60;
constexpr qsizetype kExtFeatureRoCompatOffset = 0x64;
constexpr qsizetype kExtInodeSizeOffset = 0x58;
constexpr qsizetype kExtBlocksCountHiOffset = 0x150;
constexpr qsizetype kExtGroupDescSizeOffset = 0xFE;
constexpr uint16_t kExtMagic = 0xEF53;
constexpr uint16_t kExtExtentMagic = 0xF30A;
constexpr uint32_t kExtCompatHasJournal = 0x0004;
constexpr uint32_t kExtIncompatCompression = 0x0001;
constexpr uint32_t kExtIncompatFiletype = 0x0002;
constexpr uint32_t kExtIncompatNeedsRecovery = 0x0004;
constexpr uint32_t kExtIncompatJournalDevice = 0x0008;
constexpr uint32_t kExtIncompatMetaBg = 0x0010;
constexpr uint32_t kExtIncompatExtents = 0x0040;
constexpr uint32_t kExtIncompat64Bit = 0x0080;
constexpr uint32_t kExtIncompatMmp = 0x0100;
constexpr uint32_t kExtIncompatFlexBg = 0x0200;
constexpr uint32_t kExtIncompatEaInode = 0x0400;
constexpr uint32_t kExtIncompatCsumSeed = 0x2000;
constexpr uint32_t kExtIncompatLargedir = 0x4000;
constexpr uint32_t kExtIncompatInlineData = 0x8000;
constexpr uint32_t kExtIncompatEncrypt = 0x10000;
// Every incompat bit this reader recognizes -- whether it traverses the volume anyway (dir
// filetype byte, journal recovery, extents, 64-bit, MMP, flex-bg, EA-in-inode, csum-seed,
// large dirs) or refuses it with a specific message below (compression, external journal,
// meta-bg, inline-data, encryption). Any bit outside this set means the volume relies on a
// feature we do not understand, so it is rejected fail-closed rather than misread.
constexpr uint32_t kExtRecognizedIncompat =
    kExtIncompatCompression | kExtIncompatFiletype | kExtIncompatNeedsRecovery |
    kExtIncompatJournalDevice | kExtIncompatMetaBg | kExtIncompatExtents | kExtIncompat64Bit |
    kExtIncompatMmp | kExtIncompatFlexBg | kExtIncompatEaInode | kExtIncompatCsumSeed |
    kExtIncompatLargedir | kExtIncompatInlineData | kExtIncompatEncrypt;
constexpr uint32_t kExtRoCompatHugeFile = 0x0008;
constexpr uint32_t kExtRoCompatGdtCsum = 0x0010;
constexpr uint32_t kExtRoCompatDirNlink = 0x0020;
constexpr uint32_t kExtRoCompatExtraIsize = 0x0040;
constexpr uint32_t kExtRoCompatBigAlloc = 0x0200;
constexpr uint32_t kExtRoCompatMetadataCsum = 0x0400;
constexpr uint32_t kExtInodeModeDirectory = 0x4000;
constexpr uint32_t kExtInodeModeRegular = 0x8000;
constexpr uint32_t kExtInodeModeSymlink = 0xA000;
constexpr uint32_t kExtInodeModeTypeMask = 0xF000;
constexpr uint32_t kExtInodeFlagExtents = 0x00'08'00'00;
constexpr qsizetype kExtGroupDescInodeTableLoOffset = 0x08;
constexpr qsizetype kExtGroupDescInodeTableHiOffset = 0x28;
constexpr qsizetype kExtInodeModeOffset = 0x00;
constexpr qsizetype kExtInodeSizeLoOffset = 0x04;
constexpr qsizetype kExtInodeBlockCountLoOffset = 0x1C;
constexpr qsizetype kExtInodeBlocksOffset = 0x28;
constexpr qsizetype kExtInodeFlagsOffset = 0x20;
constexpr qsizetype kExtInodeSizeHiOffset = 0x6C;
constexpr qsizetype kExtInodeBlockBytes = 60;
constexpr qsizetype kExtDirectBlockCount = 12;
constexpr qsizetype kExtSingleIndirectIndex = 12;
constexpr qsizetype kExtDoubleIndirectIndex = 13;
constexpr qsizetype kUint16Size = 2;
constexpr qsizetype kUint32Size = 4;
constexpr uint32_t kRootInode = 2;
constexpr uint32_t kMinimumBlockSize = 1024;
constexpr uint32_t kMaximumBlockSize = 64 * 1024;
constexpr uint32_t kMinimumInodeSize = 128;
constexpr uint32_t kDefaultInodeSize = 128;
constexpr uint32_t kMinimumGroupDescriptorSize = 32;
constexpr uint64_t kMaxDirectoryBytes = 64ULL * 1024ULL * 1024ULL;
constexpr int kDefaultPathResolveEntryLimit = 100'000;
constexpr qsizetype kDirEntryHeaderBytes = 8;
constexpr int kDirEntryTypeRegular = 1;
constexpr int kDirEntryTypeDirectory = 2;
constexpr int kDirEntryTypeSymlink = 7;
constexpr int kHexBase = 16;
constexpr unsigned int kBitsPerUint32 = 32;
constexpr uint32_t kMaxExtLogBlockSizeShift = 31;
constexpr int kExtentHeaderBytes = 12;
constexpr int kExtentRecordBytes = 12;
constexpr qsizetype kExtentHeaderEntriesOffset = 2;  // eh_entries
constexpr qsizetype kExtentHeaderMaxOffset = 4;      // eh_max
constexpr qsizetype kExtentHeaderDepthOffset = 6;    // eh_depth
constexpr int kExtentRootDepth = -1;                 // sentinel: root node's depth is authoritative
constexpr qsizetype kExtentLogicalBlockOffset = 0;
constexpr qsizetype kExtentLengthOffset = 4;
constexpr qsizetype kExtentPhysicalHighOffset = 6;
constexpr qsizetype kExtentPhysicalLowOffset = 8;
constexpr qsizetype kExtentIndexLeafLowOffset = 4;
constexpr qsizetype kExtentIndexLeafHighOffset = 8;
constexpr int kExtentTreeMaxDepth = 5;
// Global budget on the number of extent-tree nodes visited while mapping ONE inode. The per-node
// entry/depth caps do not stop a crafted "diamond" tree whose many index entries all point at the
// SAME child block: with no visited/global bound that fans out multiplicatively (e.g. 4*84^4 leaf
// visits from a ~10-block image) into an unbounded ExtentRecord vector -> OOM. A real file's tree
// has a handful of nodes; this ceiling is far above any legitimate file yet stops the blow-up.
constexpr int kExtentTreeNodeBudget = 8192;
// ext4 ee_len: values > 32768 mark an uninitialized extent whose real block
// count is (ee_len - 32768); ee_len <= 32768 is initialized with length ee_len.
constexpr uint16_t kExtentMaxInitializedLength = 0x8000;
constexpr uint64_t kZeroPhysicalBlock = 0;
constexpr int kExportNameFallbackBase = 10;
constexpr qsizetype kExportNameMaxCharacters = 180;
constexpr int kFirstExportNameCollisionIndex = 2;
constexpr int kMaxExportNameCollisionAttempts = 1000;
constexpr uint64_t kMaxSymlinkTargetBytes = 16ULL * 1024ULL;

struct ExtSuperblock {
    QString file_system;
    uint32_t block_size{0};
    uint32_t inode_size{kDefaultInodeSize};
    uint32_t group_desc_size{kMinimumGroupDescriptorSize};
    uint32_t blocks_per_group{0};
    uint32_t inodes_per_group{0};
    uint32_t first_data_block{0};
    uint32_t compat{0};
    uint32_t incompat{0};
    uint32_t ro_compat{0};
    uint64_t blocks_count{0};
    uint32_t inodes_count{0};
};

struct ExtInode {
    uint32_t inode_number{0};
    uint16_t mode{0};
    uint32_t flags{0};
    uint32_t allocated_512_byte_blocks{0};
    uint64_t size_bytes{0};
    QByteArray blocks;

    [[nodiscard]] bool directory() const noexcept {
        return (mode & kExtInodeModeTypeMask) == kExtInodeModeDirectory;
    }

    [[nodiscard]] bool regularFile() const noexcept {
        return (mode & kExtInodeModeTypeMask) == kExtInodeModeRegular;
    }

    [[nodiscard]] bool symlink() const noexcept {
        return (mode & kExtInodeModeTypeMask) == kExtInodeModeSymlink;
    }

    [[nodiscard]] bool extentMapped() const noexcept { return (flags & kExtInodeFlagExtents) != 0; }
};

struct ExtentRecord {
    uint32_t logical_start{0};
    uint32_t length{0};
    uint64_t physical_start{0};
    bool initialized{true};
};

struct DirectoryRecord {
    QString name;
    uint32_t inode{0};
    int file_type{0};
};

bool hasBytes(const QByteArray& bytes, qsizetype offset, qsizetype length) {
    return offset >= 0 && length >= 0 && offset <= bytes.size() && bytes.size() - offset >= length;
}

uint16_t le16(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint16Size)) {
        return 0;
    }
    return qFromLittleEndian<uint16_t>(bytes.constData() + offset);
}

uint32_t le32(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint32Size)) {
        return 0;
    }
    return qFromLittleEndian<uint32_t>(bytes.constData() + offset);
}

uint64_t joinLowHigh32(uint32_t low, uint32_t high, bool use_high) {
    if (!use_high) {
        return low;
    }
    return (static_cast<uint64_t>(high) << kBitsPerUint32) | low;
}

bool isPowerOfTwo(uint32_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

bool checkedMul(uint64_t left, uint64_t right, uint64_t* output) {
    if (output == nullptr) {
        return false;
    }
    if (left != 0 && right > std::numeric_limits<uint64_t>::max() / left) {
        return false;
    }
    *output = left * right;
    return true;
}

bool checkedAdd(uint64_t left, uint64_t right, uint64_t* output) {
    if (output == nullptr) {
        return false;
    }
    if (right > std::numeric_limits<uint64_t>::max() - left) {
        return false;
    }
    *output = left + right;
    return true;
}

QString extFamilyName(uint32_t compat, uint32_t incompat, uint32_t roCompat) {
    const bool ext4_feature =
        (incompat & (kExtIncompatExtents | kExtIncompat64Bit)) != 0 ||
        (roCompat & (kExtRoCompatHugeFile | kExtRoCompatGdtCsum | kExtRoCompatDirNlink |
                     kExtRoCompatExtraIsize | kExtRoCompatMetadataCsum)) != 0;
    if (ext4_feature) {
        return QStringLiteral("ext4");
    }
    if ((compat & kExtCompatHasJournal) != 0) {
        return QStringLiteral("ext3");
    }
    return QStringLiteral("ext2");
}

QString cleanEntryName(const QByteArray& bytes) {
    QString name = QString::fromUtf8(bytes);
    if (name.contains(QChar::ReplacementCharacter)) {
        name = QString::fromLatin1(bytes);
    }
    return name;
}

QStringList pathParts(const QString& input, QStringList* blockers) {
    // Only a whitespace-only input collapses to root; a non-empty path is split UNTRIMMED so a
    // component with a legitimate leading/trailing space (valid in ext, and emitted verbatim by
    // this reader's own listings) round-trips instead of losing its edge space to trimmed().
    const QString path = input.trimmed().isEmpty() ? QStringLiteral("/") : input;
    if (path.contains(QChar::Null) || path.contains(QLatin1Char('\\'))) {
        blockers->append(QStringLiteral("ext path contains unsupported control or backslash text"));
        return {};
    }

    QStringList parts;
    for (const auto& part : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (part == QStringLiteral(".")) {
            continue;
        }
        if (part == QStringLiteral("..")) {
            blockers->append(QStringLiteral("ext path traversal is not allowed"));
            return {};
        }
        parts.append(part);
    }
    return parts;
}

QString makeEntryPath(const QString& parent, const QString& name) {
    if (parent.trimmed().isEmpty() || parent == QStringLiteral("/")) {
        return QStringLiteral("/%1").arg(name);
    }
    return QStringLiteral("%1/%2").arg(parent, name);
}

QString typeNameFromMode(uint16_t mode) {
    const uint16_t kind = mode & kExtInodeModeTypeMask;
    if (kind == kExtInodeModeDirectory) {
        return QStringLiteral("Directory");
    }
    if (kind == kExtInodeModeRegular) {
        return QStringLiteral("File");
    }
    if (kind == kExtInodeModeSymlink) {
        return QStringLiteral("Symlink");
    }
    return QStringLiteral("Other");
}

class ExtReader {
public:
    explicit ExtReader(QIODevice* device) : m_device(device) {}

    // Detailed load-time blockers (bad geometry, unknown incompat feature, ...). Callers surface
    // these instead of discarding them behind a generic "unable to open" so the fail-closed
    // reason reaches the user rather than being silently flattened.
    [[nodiscard]] const QStringList& blockers() const { return m_blockers; }

    [[nodiscard]] bool load() {
        if ((m_device == nullptr) || !m_device->isReadable()) {
            m_blockers.append(QStringLiteral("Readable ext device or image is required"));
            return false;
        }

        const auto superblock_bytes = readAt(kExtSuperblockOffset, kExtSuperblockSize);
        if (!superblock_bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read ext superblock"));
            return false;
        }
        parseSuperblock(*superblock_bytes);
        validateSuperblock();
        return m_blockers.isEmpty();
    }

    [[nodiscard]] PartitionExtFileReadResult listDirectory(const QString& path, int maxEntries) {
        PartitionExtFileReadResult result = baseResult();
        const auto inode = resolvePath(path);
        if (!inode.has_value()) {
            result.blockers = m_blockers;
            return result;
        }
        if (!inode->directory()) {
            result.blockers.append(QStringLiteral("Selected ext path is not a directory"));
            result.blockers.append(m_blockers);
            return result;
        }

        const QString parent = normalizedDisplayPath(path);
        // Read one past the cap so a directory with MORE entries than the budget is detected
        // and surfaced as a truncation warning, instead of pre-truncated to exactly the cap and
        // reported as a complete listing (the exporter's cap detector never fires on a listing
        // that already fits, so the drop was silent).
        const int requested = std::max(1, maxEntries);
        const int scan_cap = requested < std::numeric_limits<int>::max() ? requested + 1
                                                                         : requested;
        auto records = readDirectoryRecords(*inode, scan_cap);
        if (!records.has_value()) {
            result.blockers = m_blockers;
            return result;
        }
        if (records->size() > requested) {
            records->resize(requested);
            result.warnings.append(QStringLiteral(
                "Ext directory listing truncated at the entry cap; some entries were not listed"));
        }
        for (const auto& record : *records) {
            const auto child = readInode(record.inode);
            if (!child.has_value()) {
                result.warnings.append(QStringLiteral("Skipped inode %1 while listing %2")
                                           .arg(record.inode)
                                           .arg(parent));
                continue;
            }
            result.entries.append(entryFor(record, *child, parent));
        }
        result.blockers = m_blockers;
        result.warnings.append(m_warnings);
        result.ok = result.blockers.isEmpty();
        return result;
    }

    [[nodiscard]] PartitionExtFileReadResult readFile(const QString& path, uint64_t maxBytes) {
        PartitionExtFileReadResult result = baseResult();
        const auto inode = resolvePath(path);
        if (!inode.has_value()) {
            result.blockers = m_blockers;
            return result;
        }
        if (!inode->regularFile()) {
            result.blockers.append(QStringLiteral("Selected ext path is not a regular file"));
            result.blockers.append(m_blockers);
            return result;
        }
        if (inode->size_bytes > maxBytes) {
            result.blockers.append(
                QStringLiteral("Selected ext file is larger than the read cap (%1 > %2 bytes)")
                    .arg(inode->size_bytes)
                    .arg(maxBytes));
            result.blockers.append(m_blockers);
            return result;
        }

        const auto bytes = readInodeData(*inode, maxBytes);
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

private:
    [[nodiscard]] PartitionExtFileReadResult baseResult() const {
        PartitionExtFileReadResult result;
        result.file_system = m_superblock.file_system;
        // Do NOT seed warnings here: both callers append the full m_warnings at their final
        // success path, so seeding a snapshot would duplicate every warning that already
        // existed when the operation began.
        return result;
    }

    void parseSuperblock(const QByteArray& bytes) {
        const uint32_t log_block_size = le32(bytes, kExtLogBlockSizeOffset);
        m_superblock.compat = le32(bytes, kExtFeatureCompatOffset);
        m_superblock.incompat = le32(bytes, kExtFeatureIncompatOffset);
        m_superblock.ro_compat = le32(bytes, kExtFeatureRoCompatOffset);
        m_superblock.file_system =
            extFamilyName(m_superblock.compat, m_superblock.incompat, m_superblock.ro_compat);
        m_superblock.block_size =
            log_block_size <= kMaxExtLogBlockSizeShift ? kMinimumBlockSize << log_block_size : 0;
        // Do NOT coerce a zero/undersized on-disk value to a default: that would mask a
        // malformed superblock and let the reader compute inode/group offsets from an invented
        // geometry. Store the raw value and let the geometry blockers below fail closed.
        m_superblock.inode_size = le16(bytes, kExtInodeSizeOffset);
        m_superblock.group_desc_size = (m_superblock.incompat & kExtIncompat64Bit) != 0
                                           ? le16(bytes, kExtGroupDescSizeOffset)
                                           : kMinimumGroupDescriptorSize;
        m_superblock.blocks_per_group = le32(bytes, kExtBlocksPerGroupOffset);
        m_superblock.inodes_per_group = le32(bytes, kExtInodesPerGroupOffset);
        m_superblock.first_data_block = le32(bytes, kExtFirstDataBlockOffset);
        m_superblock.blocks_count = joinLowHigh32(le32(bytes, kExtBlocksCountLoOffset),
                                                  le32(bytes, kExtBlocksCountHiOffset),
                                                  (m_superblock.incompat & kExtIncompat64Bit) != 0);
        m_superblock.inodes_count = le32(bytes, kExtInodesCountOffset);

        if (le16(bytes, kExtMagicOffset) != kExtMagic) {
            m_blockers.append(QStringLiteral("Ext superblock magic not found"));
        }
    }

    void validateSuperblock() {
        appendSuperblockGeometryBlockers();
        appendSuperblockExtentBlockers();
        appendGroupDescriptorSizeBlocker();
        appendUnsupportedIncompatBlockers();
        appendUnsupportedRoCompatBlockers();
        appendSuperblockWarnings();
    }

    void appendGroupDescriptorSizeBlocker() {
        // A 64-bit volume stores an on-disk s_desc_size; a legacy volume uses the fixed 32-byte
        // descriptor. Either way the value must be a power of two, at least the 32-byte minimum,
        // and fit within a block. Reject anything else instead of bumping it to the minimum.
        if (m_superblock.group_desc_size < kMinimumGroupDescriptorSize ||
            m_superblock.group_desc_size > m_superblock.block_size ||
            !isPowerOfTwo(m_superblock.group_desc_size)) {
            m_blockers.append(QStringLiteral("Unsupported ext group descriptor size"));
        }
    }

    void appendSuperblockGeometryBlockers() {
        if (m_superblock.block_size < kMinimumBlockSize ||
            m_superblock.block_size > kMaximumBlockSize || !isPowerOfTwo(m_superblock.block_size)) {
            m_blockers.append(QStringLiteral("Unsupported ext block size"));
        }
        if (m_superblock.inode_size < kMinimumInodeSize || !isPowerOfTwo(m_superblock.inode_size)) {
            m_blockers.append(QStringLiteral("Unsupported ext inode size"));
        }
        if (m_superblock.blocks_per_group == 0 || m_superblock.inodes_per_group == 0) {
            m_blockers.append(QStringLiteral("Ext group sizing is invalid"));
        }
        // An inode has to fit inside a block; a larger one would make the inode table's own
        // arithmetic describe a layout the volume cannot have.
        if (m_superblock.inode_size > m_superblock.block_size) {
            m_blockers.append(QStringLiteral("Ext inode size exceeds the block size"));
        }
    }

    // The volume's own declared extent, and where its blocks start. Without the counts there is
    // no upper bound to check a block or inode reference against, and every such reference is
    // then bounded only by the DEVICE -- which on a whole-disk image means a neighboring
    // partition's bytes come back as this filesystem's content. Refuse rather than treat zero as
    // unbounded; readBlock and readInode rely on these being non-zero.
    void appendSuperblockExtentBlockers() {
        if (m_superblock.blocks_count == 0) {
            m_blockers.append(QStringLiteral("Ext volume declares no blocks"));
        }
        if (m_superblock.inodes_count == 0) {
            m_blockers.append(QStringLiteral("Ext volume declares no inodes"));
        }
        // first_data_block is 1 on a 1 KiB-block volume (the superblock occupies block 0) and 0
        // on every larger block size, because there the superblock shares block 0. Any other
        // value shifts every group descriptor and inode table this reader computes. Confirmed
        // against mke2fs 1.47.4 output for ext2/ext3/ext4 at 1K, 2K and 4K blocks.
        const uint32_t expected_first_data_block = m_superblock.block_size == kMinimumBlockSize ? 1
                                                                                                : 0;
        if (m_superblock.first_data_block != expected_first_data_block) {
            m_blockers.append(QStringLiteral("Ext first data block is %1, expected %2")
                                  .arg(m_superblock.first_data_block)
                                  .arg(expected_first_data_block));
        }
    }

    void appendUnsupportedIncompatBlockers() {
        if ((m_superblock.incompat & ~kExtRecognizedIncompat) != 0) {
            m_blockers.append(
                QStringLiteral("Ext volume has unknown incompatible feature bits 0x%1")
                    .arg(m_superblock.incompat, 0, kHexBase));
        }
        if ((m_superblock.incompat & kExtIncompatCompression) != 0) {
            m_blockers.append(QStringLiteral("Compressed ext volumes are not supported"));
        }
        if ((m_superblock.incompat & kExtIncompatJournalDevice) != 0) {
            m_blockers.append(QStringLiteral("External journal ext volumes are not supported"));
        }
        if ((m_superblock.incompat & kExtIncompatInlineData) != 0) {
            m_blockers.append(QStringLiteral("Inline-data ext volumes are not supported"));
        }
        if ((m_superblock.incompat & kExtIncompatEncrypt) != 0) {
            m_blockers.append(QStringLiteral("Encrypted ext volumes are not supported"));
        }
        if ((m_superblock.incompat & kExtIncompatMetaBg) != 0) {
            // META_BG relocates the group-descriptor table into per-meta-group blocks;
            // groupDescriptorOffset assumes one flat table at block 1/2, so it would read
            // descriptors from the wrong blocks. Fail closed rather than mismap every group.
            m_blockers.append(QStringLiteral("Meta-block-group ext volumes are not supported"));
        }
    }

    void appendUnsupportedRoCompatBlockers() {
        if ((m_superblock.ro_compat & kExtRoCompatBigAlloc) != 0) {
            m_blockers.append(QStringLiteral("Bigalloc ext volumes are not supported"));
        }
    }

    void appendSuperblockWarnings() {
        if ((m_superblock.incompat & kExtIncompatNeedsRecovery) != 0) {
            m_warnings.append(
                QStringLiteral("Ext journal replay is not performed in read-only browser mode"));
        }
    }

    [[nodiscard]] std::optional<QByteArray> readAt(uint64_t offset, qsizetype length) {
        if (length < 0 || offset > static_cast<uint64_t>(std::numeric_limits<qint64>::max())) {
            return std::nullopt;
        }
        // Inode 2, the root directory, sits 256 bytes into its sector, so Browse of a real ext4
        // partition failed "Unable to read ext inode" while Inspect, which reads only whole
        // sectors, saw the file system fine. Widen every read to whole aligned blocks.
        const uint64_t start = offset - (offset % kExtDeviceAlignment);
        const uint64_t prefix = offset - start;
        uint64_t end = 0;
        if (!checkedAdd(offset, static_cast<uint64_t>(length), &end) ||
            end > static_cast<uint64_t>(std::numeric_limits<qint64>::max()) - kExtDeviceAlignment) {
            return std::nullopt;
        }
        const uint64_t rounded_end = ((end + kExtDeviceAlignment - 1) / kExtDeviceAlignment) *
                                     kExtDeviceAlignment;
        if (!m_device->seek(static_cast<qint64>(start))) {
            return std::nullopt;
        }
        // The last block of an image file may be short; only the bytes asked for must be there.
        const QByteArray window = m_device->read(static_cast<qint64>(rounded_end - start));
        if (static_cast<uint64_t>(window.size()) < prefix + static_cast<uint64_t>(length)) {
            return std::nullopt;
        }
        return window.mid(static_cast<qsizetype>(prefix), length);
    }

    [[nodiscard]] std::optional<QByteArray> readBlock(uint64_t block_number) {
        // Bound against the volume's declared size, not just against arithmetic overflow. The
        // ext4 EXTENT path already does this; the legacy direct/indirect map did not, so a
        // crafted inode could name a block past the end of the filesystem. readAt would still
        // service it whenever the DEVICE is larger than the volume -- which is the normal case
        // for a whole-disk image -- and the adjacent partition's bytes would be returned as this
        // file's content. blocks_count is guaranteed non-zero by the geometry blockers.
        if (block_number >= m_superblock.blocks_count) {
            m_blockers.append(QStringLiteral("Ext block %1 is past the declared volume size (%2)")
                                  .arg(block_number)
                                  .arg(m_superblock.blocks_count));
            return std::nullopt;
        }
        uint64_t offset = 0;
        if (!checkedMul(block_number, m_superblock.block_size, &offset)) {
            m_blockers.append(QStringLiteral("Ext block offset overflow"));
            return std::nullopt;
        }
        return readAt(offset, static_cast<qsizetype>(m_superblock.block_size));
    }

    [[nodiscard]] std::optional<ExtInode> readInode(uint32_t inodeNumber) {
        if (inodeNumber == 0 || m_superblock.inodes_per_group == 0) {
            m_blockers.append(QStringLiteral("Invalid ext inode reference"));
            return std::nullopt;
        }
        // Inodes are numbered from 1 up to s_inodes_count. Without this the group index derived
        // below is unbounded, and a directory entry naming a nonexistent inode reads whatever
        // lies past the inode table -- returned as a parsed inode rather than as a rejection.
        if (inodeNumber > m_superblock.inodes_count) {
            m_blockers.append(QStringLiteral("Ext inode %1 is past the declared inode count (%2)")
                                  .arg(inodeNumber)
                                  .arg(m_superblock.inodes_count));
            return std::nullopt;
        }

        const uint32_t group = (inodeNumber - 1) / m_superblock.inodes_per_group;
        const uint32_t index = (inodeNumber - 1) % m_superblock.inodes_per_group;
        uint64_t desc_offset = 0;
        if (!groupDescriptorOffset(group, &desc_offset)) {
            return std::nullopt;
        }
        const auto descriptor = readAt(desc_offset,
                                       static_cast<qsizetype>(m_superblock.group_desc_size));
        if (!descriptor.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read ext group descriptor"));
            return std::nullopt;
        }

        const uint64_t inode_table_block =
            joinLowHigh32(le32(*descriptor, kExtGroupDescInodeTableLoOffset),
                          le32(*descriptor, kExtGroupDescInodeTableHiOffset),
                          (m_superblock.incompat & kExtIncompat64Bit) != 0);
        uint64_t inode_table_offset = 0;
        uint64_t inode_offset = 0;
        if (!checkedMul(inode_table_block, m_superblock.block_size, &inode_table_offset) ||
            !checkedAdd(inode_table_offset,
                        static_cast<uint64_t>(index) * m_superblock.inode_size,
                        &inode_offset)) {
            m_blockers.append(QStringLiteral("Ext inode offset overflow"));
            return std::nullopt;
        }

        const auto inode_bytes = readAt(inode_offset,
                                        static_cast<qsizetype>(m_superblock.inode_size));
        if (!inode_bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read ext inode"));
            return std::nullopt;
        }
        return parseInode(inodeNumber, *inode_bytes);
    }

    [[nodiscard]] bool groupDescriptorOffset(uint32_t group, uint64_t* output) const {
        const uint64_t descriptor_table_block = m_superblock.block_size == kMinimumBlockSize ? 2
                                                                                             : 1;
        uint64_t table_offset = 0;
        uint64_t group_offset = 0;
        if (!checkedMul(descriptor_table_block, m_superblock.block_size, &table_offset) ||
            !checkedMul(group, m_superblock.group_desc_size, &group_offset) ||
            !checkedAdd(table_offset, group_offset, output)) {
            return false;
        }
        return true;
    }

    [[nodiscard]] static ExtInode parseInode(uint32_t inodeNumber, const QByteArray& bytes) {
        ExtInode inode;
        inode.inode_number = inodeNumber;
        inode.mode = le16(bytes, kExtInodeModeOffset);
        inode.flags = le32(bytes, kExtInodeFlagsOffset);
        inode.allocated_512_byte_blocks = le32(bytes, kExtInodeBlockCountLoOffset);
        inode.size_bytes = joinLowHigh32(le32(bytes, kExtInodeSizeLoOffset),
                                         le32(bytes, kExtInodeSizeHiOffset),
                                         true);
        inode.blocks = bytes.mid(kExtInodeBlocksOffset, kExtInodeBlockBytes);
        return inode;
    }

    [[nodiscard]] std::optional<ExtInode> resolvePath(const QString& path) {
        QStringList local_blockers;
        const QStringList parts = pathParts(path, &local_blockers);
        if (!local_blockers.isEmpty()) {
            m_blockers.append(local_blockers);
            return std::nullopt;
        }

        auto current = readInode(kRootInode);
        for (const auto& part : parts) {
            if (!current.has_value() || !current->directory()) {
                m_blockers.append(
                    QStringLiteral("Ext path component is not a directory: %1").arg(part));
                return std::nullopt;
            }
            const auto records = readDirectoryRecords(*current, kDefaultPathResolveEntryLimit);
            if (!records.has_value()) {
                return std::nullopt;
            }
            const auto match = std::find_if(records->cbegin(),
                                            records->cend(),
                                            [&part](const DirectoryRecord& record) {
                                                return record.name == part;
                                            });
            if (match == records->cend()) {
                m_blockers.append(QStringLiteral("Ext path not found: %1").arg(part));
                return std::nullopt;
            }
            current = readInode(match->inode);
        }
        return current;
    }

    [[nodiscard]] static QString normalizedDisplayPath(const QString& path) {
        QStringList local_blockers;
        const QStringList parts = pathParts(path, &local_blockers);
        if (parts.isEmpty()) {
            return QStringLiteral("/");
        }
        return QStringLiteral("/%1").arg(parts.join(QLatin1Char('/')));
    }

    [[nodiscard]] std::optional<QVector<DirectoryRecord>> readDirectoryRecords(
        const ExtInode& inode, int maxEntries) {
        if (inode.size_bytes > kMaxDirectoryBytes) {
            m_blockers.append(QStringLiteral("Ext directory is too large for read-only listing"));
            return std::nullopt;
        }
        const auto bytes = readInodeData(inode, kMaxDirectoryBytes);
        if (!bytes.has_value()) {
            return std::nullopt;
        }

        QVector<DirectoryRecord> records;
        for (qsizetype block_offset = 0; block_offset < bytes->size();
             block_offset += m_superblock.block_size) {
            parseDirectoryBlock(*bytes, block_offset, maxEntries, &records);
            if (records.size() >= maxEntries || !m_blockers.isEmpty()) {
                break;
            }
        }
        return m_blockers.isEmpty() ? std::optional<QVector<DirectoryRecord>>(records)
                                    : std::nullopt;
    }

    void parseDirectoryBlock(const QByteArray& bytes,
                             qsizetype block_offset,
                             int maxEntries,
                             QVector<DirectoryRecord>* records) {
        const qsizetype block_end = std::min<qsizetype>(block_offset + m_superblock.block_size,
                                                        bytes.size());
        qsizetype offset = block_offset;
        while (offset + kDirEntryHeaderBytes <= block_end && records->size() < maxEntries) {
            const uint16_t rec_len = le16(bytes, offset + 4);
            const auto nameLen = static_cast<unsigned char>(bytes.at(offset + 6));
            if (!directoryRecordIsValid(offset, block_end, rec_len, nameLen)) {
                m_blockers.append(QStringLiteral("Invalid ext directory record"));
                return;
            }
            appendDirectoryRecord(bytes, offset, nameLen, records);
            offset += rec_len;
        }
    }

    [[nodiscard]] static bool directoryRecordIsValid(qsizetype offset,
                                                     qsizetype block_end,
                                                     uint16_t rec_len,
                                                     unsigned char nameLen) {
        return rec_len >= kDirEntryHeaderBytes && offset + rec_len <= block_end &&
               nameLen <= rec_len - kDirEntryHeaderBytes;
    }

    static void appendDirectoryRecord(const QByteArray& bytes,
                                      qsizetype offset,
                                      unsigned char nameLen,
                                      QVector<DirectoryRecord>* records) {
        const uint32_t inode = le32(bytes, offset);
        if (inode == 0 || nameLen == 0) {
            return;
        }
        const QString name = cleanEntryName(bytes.mid(offset + kDirEntryHeaderBytes, nameLen));
        if (name == QStringLiteral(".") || name == QStringLiteral("..") ||
            name.contains(QLatin1Char('/')) || name.contains(QChar::Null)) {
            return;
        }
        const auto fileType = static_cast<unsigned char>(bytes.at(offset + 7));
        records->append(DirectoryRecord{.name = name, .inode = inode, .file_type = fileType});
    }

    [[nodiscard]] PartitionExtFileEntry entryFor(const DirectoryRecord& record,
                                                 const ExtInode& inode,
                                                 const QString& parentPath) {
        const bool is_directory = record.file_type == kDirEntryTypeDirectory || inode.directory();
        const bool is_regular = record.file_type == kDirEntryTypeRegular || inode.regularFile();
        const bool is_symlink = record.file_type == kDirEntryTypeSymlink || inode.symlink();
        PartitionExtFileEntry entry{
            .path = makeEntryPath(parentPath, record.name),
            .name = record.name,
            .type = typeNameFromMode(inode.mode),
            .inode = inode.inode_number,
            .size_bytes = inode.size_bytes,
            .directory = is_directory,
            .regular_file = is_regular,
            .symlink = is_symlink,
        };
        if (is_symlink) {
            entry.symlink_target = readSymlinkTarget(inode).value_or(QString());
        }
        return entry;
    }

    [[nodiscard]] std::optional<QString> readSymlinkTarget(const ExtInode& inode) {
        if (!inode.symlink()) {
            return std::nullopt;
        }
        if (inode.size_bytes > kMaxSymlinkTargetBytes) {
            m_warnings.append(QStringLiteral("Skipped oversized ext symlink target: inode %1")
                                  .arg(inode.inode_number));
            return std::nullopt;
        }

        std::optional<QByteArray> bytes;
        if (std::cmp_less_equal(inode.size_bytes, inode.blocks.size()) &&
            inode.allocated_512_byte_blocks == 0) {
            bytes = inode.blocks.left(static_cast<qsizetype>(inode.size_bytes));
        } else {
            bytes = readInodeData(inode, kMaxSymlinkTargetBytes);
        }
        if (!bytes.has_value()) {
            m_warnings.append(QStringLiteral("Unable to read ext symlink target: inode %1")
                                  .arg(inode.inode_number));
            return std::nullopt;
        }
        if (bytes->contains('\0')) {
            m_warnings.append(QStringLiteral("Skipped binary ext symlink target: inode %1")
                                  .arg(inode.inode_number));
            return std::nullopt;
        }
        QString target = QString::fromUtf8(*bytes);
        if (target.contains(QChar::ReplacementCharacter)) {
            target = QString::fromLatin1(*bytes);
        }
        return target;
    }

    [[nodiscard]] std::optional<QByteArray> readInodeData(const ExtInode& inode,
                                                          uint64_t maxBytes) {
        if (!fileSizeWithinReadCap(inode, maxBytes)) {
            m_blockers.append(QStringLiteral("Ext file exceeds configured read cap"));
            return std::nullopt;
        }

        QByteArray output;
        output.reserve(static_cast<qsizetype>(inode.size_bytes));
        const uint64_t blockCount = (inode.size_bytes + m_superblock.block_size - 1) /
                                    m_superblock.block_size;
        const auto extents = optionalExtentMap(inode);
        if (inode.extentMapped() && !extents.has_value()) {
            return std::nullopt;
        }

        for (uint64_t logical = 0; logical < blockCount; ++logical) {
            const auto block_bytes = readLogicalDataBlock(inode, extents, logical);
            if (!block_bytes.has_value()) {
                return std::nullopt;
            }
            appendInodeDataBlock(&output, *block_bytes, inode.size_bytes);
        }
        return output;
    }

    [[nodiscard]] static bool fileSizeWithinReadCap(const ExtInode& inode, uint64_t maxBytes) {
        return inode.size_bytes <= maxBytes &&
               inode.size_bytes <= static_cast<uint64_t>(std::numeric_limits<qsizetype>::max());
    }

    [[nodiscard]] std::optional<QVector<ExtentRecord>> optionalExtentMap(const ExtInode& inode) {
        return inode.extentMapped() ? collectExtents(inode)
                                    : std::optional<QVector<ExtentRecord>>();
    }

    [[nodiscard]] std::optional<QByteArray> readLogicalDataBlock(
        const ExtInode& inode,
        const std::optional<QVector<ExtentRecord>>& extents,
        uint64_t logical) {
        // The caller has read the extent map of an inode that has one, and of no other.
        const auto block = extents.has_value() ? physicalBlockFromExtents(*extents, logical)
                                               : physicalBlockFromLegacyMap(inode, logical);
        if (!block.has_value()) {
            return std::nullopt;
        }
        if (*block == kZeroPhysicalBlock) {
            return QByteArray(static_cast<qsizetype>(m_superblock.block_size), '\0');
        }
        const auto read = readBlock(*block);
        if (!read.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read ext data block"));
            return std::nullopt;
        }
        return read;
    }

    void appendInodeDataBlock(QByteArray* output,
                              const QByteArray& block_bytes,
                              uint64_t fileSize) const {
        const uint64_t remaining = fileSize - output->size();
        output->append(block_bytes.left(
            static_cast<qsizetype>(std::min<uint64_t>(remaining, m_superblock.block_size))));
    }

    [[nodiscard]] std::optional<uint64_t> physicalBlockFromLegacyMap(const ExtInode& inode,
                                                                     uint64_t logical) {
        if (logical < kExtDirectBlockCount) {
            return le32(inode.blocks, static_cast<qsizetype>(logical) * kUint32Size);
        }

        const uint64_t pointers_per_block = m_superblock.block_size / kUint32Size;
        if (logical < kExtDirectBlockCount + pointers_per_block) {
            return indirectPointer(le32(inode.blocks, kExtSingleIndirectIndex * kUint32Size),
                                   logical - kExtDirectBlockCount);
        }

        const uint64_t double_base = kExtDirectBlockCount + pointers_per_block;
        const uint64_t double_span = pointers_per_block * pointers_per_block;
        if (logical < double_base + double_span) {
            const uint64_t relative = logical - double_base;
            const auto first =
                indirectPointer(le32(inode.blocks, kExtDoubleIndirectIndex * kUint32Size),
                                relative / pointers_per_block);
            if (!first.has_value()) {
                return std::nullopt;
            }
            return indirectPointer(*first, relative % pointers_per_block);
        }

        m_blockers.append(QStringLiteral("Triple-indirect ext files are not supported yet"));
        return std::nullopt;
    }

    [[nodiscard]] std::optional<uint64_t> indirectPointer(uint64_t block_number, uint64_t index) {
        if (block_number == 0) {
            return kZeroPhysicalBlock;
        }
        if (std::cmp_greater_equal(index, m_superblock.block_size / kUint32Size)) {
            m_blockers.append(QStringLiteral("Ext indirect block index is out of range"));
            return std::nullopt;
        }
        const auto bytes = readBlock(block_number);
        if (!bytes.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read ext indirect block"));
            return std::nullopt;
        }
        return le32(*bytes, static_cast<qsizetype>(index * kUint32Size));
    }

    [[nodiscard]] std::optional<QVector<ExtentRecord>> collectExtents(const ExtInode& inode) {
        QVector<ExtentRecord> extents;
        m_extent_node_budget = kExtentTreeNodeBudget;  // per-inode: reset before each mapping
        if (!collectExtentsFromNode(inode.blocks, 0, kExtentRootDepth, &extents)) {
            return std::nullopt;
        }
        std::ranges::sort(extents, [](const auto& left, const auto& right) {
            return left.logical_start < right.logical_start;
        });
        if (!extentsNonOverlapping(extents)) {
            return std::nullopt;
        }
        return extents;
    }

    // expectedDepth is the on-disk eh_depth this node must carry (kExtentRootDepth on the root,
    // where the value is authoritative and used to validate children). Rejecting a mismatch
    // catches a forged index that points a "leaf" at deeper structure or vice versa.
    [[nodiscard]] bool validateExtentNode(const QByteArray& node,
                                          int recursion_depth,
                                          int expected_depth) {
        if (recursion_depth > kExtentTreeMaxDepth || !hasBytes(node, 0, kExtentHeaderBytes) ||
            le16(node, 0) != kExtExtentMagic) {
            m_blockers.append(QStringLiteral("Invalid ext extent tree"));
            return false;
        }
        const uint16_t entries = le16(node, kExtentHeaderEntriesOffset);
        const uint16_t maxEntries = le16(node, kExtentHeaderMaxOffset);
        const uint16_t depth = le16(node, kExtentHeaderDepthOffset);
        if (expected_depth != kExtentRootDepth && depth != static_cast<uint16_t>(expected_depth)) {
            m_blockers.append(QStringLiteral("Ext extent tree depth is inconsistent"));
            return false;
        }
        if (maxEntries == 0 || entries > maxEntries ||
            !hasBytes(node, kExtentHeaderBytes, qsizetype{entries} * kExtentRecordBytes)) {
            m_blockers.append(QStringLiteral("Ext extent entry count exceeds node capacity"));
            return false;
        }
        return true;
    }

    bool collectExtentsFromNode(const QByteArray& node,
                                int recursion_depth,
                                int expected_depth,
                                QVector<ExtentRecord>* extents) {
        // Global node-visit budget: a diamond tree (many index entries pointing at the same child
        // block) revisits the same blocks exponentially, which the per-path depth/entry caps do not
        // catch. Bounding the total node count fails closed before the ExtentRecord vector can grow
        // without bound.
        if (--m_extent_node_budget < 0) {
            m_blockers.append(QStringLiteral("Ext extent tree exceeds the node-visit budget"));
            return false;
        }
        if (!validateExtentNode(node, recursion_depth, expected_depth)) {
            return false;
        }
        const uint16_t entries = le16(node, kExtentHeaderEntriesOffset);
        const uint16_t depth = le16(node, kExtentHeaderDepthOffset);
        for (uint16_t index = 0; index < entries; ++index) {
            const qsizetype offset = kExtentHeaderBytes + (index * kExtentRecordBytes);
            if (depth == 0) {
                if (!appendLeafExtent(node, offset, extents)) {
                    return false;
                }
                continue;
            }
            if (!collectExtentsFromIndex(node, offset, recursion_depth, depth, extents)) {
                return false;
            }
        }
        return true;
    }

    bool appendLeafExtent(const QByteArray& node,
                          qsizetype offset,
                          QVector<ExtentRecord>* extents) {
        const uint16_t raw_length = le16(node, offset + kExtentLengthOffset);
        // Only ee_len STRICTLY greater than 32768 is uninitialized. ee_len == 32768
        // is a fully-written 32768-block run; the old `& ~0x8000` decoded it as
        // length 0 + uninitialized, so 128 MiB read back as zeros (data loss).
        const bool uninitialized = raw_length > kExtentMaxInitializedLength;
        const uint32_t length =
            uninitialized ? static_cast<uint32_t>(raw_length - kExtentMaxInitializedLength)
                          : raw_length;
        const uint64_t physical = joinLowHigh32(le32(node, offset + kExtentPhysicalLowOffset),
                                                le16(node, offset + kExtentPhysicalHighOffset),
                                                true);
        if (length == 0 || physical == 0 || length > m_superblock.blocks_count ||
            physical > m_superblock.blocks_count - length) {
            m_blockers.append(
                QStringLiteral("Ext extent has zero length or an out-of-range "
                               "physical range"));
            return false;
        }
        extents->append(ExtentRecord{
            .logical_start = le32(node, offset + kExtentLogicalBlockOffset),
            .length = length,
            .physical_start = physical,
            .initialized = !uninitialized,
        });
        return true;
    }

    bool collectExtentsFromIndex(const QByteArray& node,
                                 qsizetype offset,
                                 int recursion_depth,
                                 uint16_t parent_depth,
                                 QVector<ExtentRecord>* extents) {
        const uint64_t leaf_block = joinLowHigh32(le32(node, offset + kExtentIndexLeafLowOffset),
                                                  le16(node, offset + kExtentIndexLeafHighOffset),
                                                  true);
        const auto leaf = readBlock(leaf_block);
        if (!leaf.has_value()) {
            m_blockers.append(QStringLiteral("Unable to read ext extent leaf"));
            return false;
        }
        return collectExtentsFromNode(
            *leaf, recursion_depth + 1, static_cast<int>(parent_depth) - 1, extents);
    }

    // Post-sort overlap guard: two extents must not both claim the same logical block, which
    // would make the exported file content depend on iteration order (a real hostile-tree risk).
    // Contiguous ranges (cur.start == prev end) are fine.
    [[nodiscard]] bool extentsNonOverlapping(const QVector<ExtentRecord>& extents) {
        for (qsizetype index = 1; index < extents.size(); ++index) {
            const auto& prev = extents[index - 1];
            const uint64_t prevEnd = static_cast<uint64_t>(prev.logical_start) + prev.length;
            if (extents[index].logical_start < prevEnd) {
                m_blockers.append(QStringLiteral("Ext extent tree has overlapping logical ranges"));
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static std::optional<uint64_t> physicalBlockFromExtents(
        const QVector<ExtentRecord>& extents, uint64_t logical) {
        // Binary search the sorted, non-overlapping extents (O(log n) per block instead of the old
        // linear scan, which was O(blocks * extents) across a whole file read). Find the last
        // extent whose logical_start <= logical, then confirm it actually covers the block.
        // Classic upper_bound: the comparator is heterogeneous (uint64_t vs ExtentRecord), which
        // std::ranges::upper_bound's indirect_strict_weak_order constraint rejects on MSVC.
        const auto after = std::upper_bound(extents.cbegin(),
                                            extents.cend(),
                                            logical,
                                            [](uint64_t value, const ExtentRecord& extent) {
                                                return value < extent.logical_start;
                                            });
        if (after == extents.cbegin()) {
            return kZeroPhysicalBlock;
        }
        const auto& match = *(after - 1);
        if (logical >= match.logical_start &&
            logical < static_cast<uint64_t>(match.logical_start) + match.length) {
            if (!match.initialized) {
                return kZeroPhysicalBlock;
            }
            return match.physical_start + (logical - match.logical_start);
        }
        return kZeroPhysicalBlock;
    }

    QIODevice* m_device{nullptr};
    ExtSuperblock m_superblock;
    QStringList m_blockers;
    QStringList m_warnings;
    int m_extent_node_budget{0};  // remaining extent-tree nodes for the current inode mapping
};

PartitionExtFileReadResult withOpenImage(
    const QString& imagePath,
    const std::function<PartitionExtFileReadResult(QIODevice*)>& callback) {
    PartitionExtFileReadResult result;
    if (imagePath.trimmed().isEmpty()) {
        result.blockers.append(QStringLiteral("Image path is required"));
        return result;
    }
    QString open_error;
    const auto image = openFileOrRawDeviceReadOnly(imagePath, &open_error);
    if (!image) {
        result.blockers.append(
            QStringLiteral("Unable to open ext image read-only: %1").arg(open_error));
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

struct ExtExportFrame {
    QString source_path;
    QString output_directory;
    uint32_t inode{0};  // inode number of this directory; 0 = the export root
};

void appendExtExportRequestBlockers(const QString& imagePath,
                                    const QString& outputDirectory,
                                    const PartitionExtDirectoryExportOptions& options,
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

class ExtDirectoryExporter {
public:
    ExtDirectoryExporter(QIODevice* image,
                         const PartitionExtDirectoryExportOptions& options,
                         const QString& canonicalRoot)
        : m_image(image), m_options(options), canonical_root_(canonicalRoot) {}

    PartitionExtDirectoryExportResult run(const QString& sourcePath,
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
    bool processFrame(const ExtExportFrame& frame) {
        // Dedupe by inode number, not a folded path: ext2/3/4 names are case-SENSITIVE, so
        // sibling dirs /Foo and /foo are distinct but a lowercased path key collides them and
        // drops one subtree. The inode number is unambiguous (and dedups hard-link cycles).
        if (m_visited_directories.contains(frame.inode)) {
            return true;
        }
        m_visited_directories.insert(frame.inode);

        const auto listing = PartitionExtFileSystemReader::listDirectory(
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

    bool processEntries(const QVector<PartitionExtFileEntry>& entries, const QDir& target_dir) {
        for (const auto& entry : entries) {
            if (!processEntry(entry, target_dir)) {
                return false;
            }
        }
        return true;
    }

    bool processEntry(const PartitionExtFileEntry& entry, const QDir& targetDir) {
        if (!consumeEntrySlot()) {
            return false;
        }
        const QString suffixId = QString::number(entry.inode, kExportNameFallbackBase);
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
        if (entry.symlink) {
            return exportSymlink(entry, targetDir, safeName, suffixId);
        }
        if (!entry.regular_file) {
            m_result.warnings.append(
                QStringLiteral("Skipped unsupported ext entry: %1").arg(entry.path));
            return true;
        }
        return exportFile(entry, targetPath);
    }

    bool consumeEntrySlot() {
        if (m_result.entries_scanned >= m_options.max_entries) {
            m_result.blockers.append(QStringLiteral("Export entry cap reached"));
            return false;
        }
        ++m_result.entries_scanned;
        return true;
    }

    bool exportDirectory(const PartitionExtFileEntry& entry, const QString& targetPath) {
        if (!QDir().mkpath(targetPath)) {
            m_result.blockers.append(
                QStringLiteral("Unable to create exported directory: %1").arg(targetPath));
            return false;
        }
        if (!pathWithinRoot(canonical_root_, targetPath)) {
            m_result.blockers.append(
                QStringLiteral("Exported directory escapes the export root (reparse point): %1")
                    .arg(targetPath));
            return false;
        }
        ++m_result.directories_exported;
        m_pending.append(
            {.source_path = entry.path, .output_directory = targetPath, .inode = entry.inode});
        return true;
    }

    bool exportSymlink(const PartitionExtFileEntry& entry,
                       const QDir& target_dir,
                       const QString& safe_name,
                       const QString& suffix_id) {
        if (entry.symlink_target.isEmpty()) {
            m_result.warnings.append(
                QStringLiteral("Skipped ext symlink with missing target: %1").arg(entry.path));
            return true;
        }
        const QByteArray target_bytes = entry.symlink_target.toUtf8();
        if (!fitsByteCaps(static_cast<uint64_t>(target_bytes.size()), entry.path)) {
            return false;
        }
        const QString sidecar_name = QStringLiteral("%1.symlink.txt").arg(safe_name);
        const QString sidecar_path = uniquePath(target_dir, sidecar_name, suffix_id);
        if (sidecar_path.isEmpty()) {
            m_result.blockers.append(
                QStringLiteral("Unable to allocate unique symlink sidecar for %1").arg(entry.path));
            return false;
        }
        if (!writeFile(
                sidecar_path, target_bytes, &m_result.blockers, entry.path, canonical_root_)) {
            return false;
        }
        ++m_result.symlinks_exported;
        m_result.bytes_exported += static_cast<uint64_t>(target_bytes.size());
        return true;
    }

    bool exportFile(const PartitionExtFileEntry& entry, const QString& targetPath) {
        if (!fitsByteCaps(entry.size_bytes, entry.path)) {
            return false;
        }
        const auto file =
            PartitionExtFileSystemReader::readFile(m_image, entry.path, m_options.max_file_bytes);
        m_result.warnings.append(file.warnings);
        if (!file.ok) {
            m_result.blockers.append(file.blockers);
            return false;
        }
        if (!writeFile(targetPath, file.data, &m_result.blockers, entry.path, canonical_root_)) {
            return false;
        }
        ++m_result.files_exported;
        m_result.bytes_exported += static_cast<uint64_t>(file.data.size());
        return true;
    }

    bool fitsByteCaps(uint64_t entry_bytes, const QString& entry_path) {
        const bool would_overflow_total = m_result.bytes_exported > m_options.max_total_bytes ||
                                          entry_bytes >
                                              m_options.max_total_bytes - m_result.bytes_exported;
        if (entry_bytes > m_options.max_file_bytes || would_overflow_total) {
            m_result.blockers.append(
                QStringLiteral("Export byte cap reached before %1").arg(entry_path));
            return false;
        }
        return true;
    }

    QIODevice* m_image;
    PartitionExtDirectoryExportOptions m_options;
    PartitionExtDirectoryExportResult m_result;
    QVector<ExtExportFrame> m_pending;
    QSet<uint32_t> m_visited_directories;
    const QString canonical_root_;
};

}  // namespace

PartitionExtFileReadResult PartitionExtFileSystemReader::listDirectory(QIODevice* device,
                                                                       const QString& path,
                                                                       int max_entries) {
    ExtReader reader(device);
    if (!reader.load()) {
        PartitionExtFileReadResult result;
        result.blockers = reader.blockers();
        result.blockers.append(QStringLiteral("Unable to open ext filesystem for listing"));
        return result;
    }
    return reader.listDirectory(path, max_entries);
}

PartitionExtFileReadResult PartitionExtFileSystemReader::listDirectoryFromImage(
    const QString& image_path, const QString& path, int max_entries) {
    return withOpenImage(image_path, [path, max_entries](QIODevice* device) {
        return PartitionExtFileSystemReader::listDirectory(device, path, max_entries);
    });
}

PartitionExtFileReadResult PartitionExtFileSystemReader::readFile(QIODevice* device,
                                                                  const QString& path,
                                                                  uint64_t max_bytes) {
    ExtReader reader(device);
    if (!reader.load()) {
        PartitionExtFileReadResult result;
        result.blockers = reader.blockers();
        result.blockers.append(QStringLiteral("Unable to open ext filesystem for reading"));
        return result;
    }
    return reader.readFile(path, max_bytes);
}

PartitionExtFileReadResult PartitionExtFileSystemReader::readFileFromImage(
    const QString& image_path, const QString& path, uint64_t max_bytes) {
    return withOpenImage(image_path, [path, max_bytes](QIODevice* device) {
        return PartitionExtFileSystemReader::readFile(device, path, max_bytes);
    });
}

PartitionExtDirectoryExportResult PartitionExtFileSystemReader::exportDirectoryFromImage(
    const QString& image_path,
    const QString& source_path,
    const QString& output_directory,
    const PartitionExtDirectoryExportOptions& options) {
    PartitionExtDirectoryExportResult export_result;
    appendExtExportRequestBlockers(image_path, output_directory, options, &export_result.blockers);
    if (!export_result.blockers.isEmpty()) {
        return export_result;
    }

    QString open_error;
    const auto image = openFileOrRawDeviceReadOnly(image_path, &open_error);
    if (!image) {
        export_result.blockers.append(
            QStringLiteral("Unable to open ext image read-only: %1").arg(open_error));
        return export_result;
    }

    const QDir root(output_directory);
    if (!root.mkpath(QStringLiteral("."))) {
        export_result.blockers.append(QStringLiteral("Unable to create output directory"));
        return export_result;
    }
    const QString canonicalRoot = QFileInfo(root.absolutePath()).canonicalFilePath();
    if (canonicalRoot.isEmpty()) {
        export_result.blockers.append(QStringLiteral("Unable to resolve export root path"));
        return export_result;
    }

    return ExtDirectoryExporter(image.get(), options, canonicalRoot)
        .run(source_path, root.absolutePath());
}

#ifdef SAK_PARTITION_FS_TEST_HOOKS
bool PartitionExtFileSystemReader::exportPathWithinRootForTesting(const QString& canonical_root,
                                                                  const QString& child) {
    return pathWithinRoot(canonical_root, child);
}
#endif  // SAK_PARTITION_FS_TEST_HOOKS

}  // namespace sak
