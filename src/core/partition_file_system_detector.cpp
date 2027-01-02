// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_file_system_detector.cpp
/// @brief Read-only raw file-system signature detector for Partition Manager.

#include "sak/partition_file_system_detector.h"

#include "sak/partition_raw_device_io.h"

#include <QFile>
#include <QIODevice>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace sak {

namespace {

constexpr qsizetype kExtSuperblockOffset = 1024;
constexpr qsizetype kExtMagicOffset = 0x38;
constexpr qsizetype kExtInodesCountOffset = 0x0;
constexpr qsizetype kExtBlocksCountLoOffset = 0x4;
constexpr qsizetype kExtFreeBlocksCountLoOffset = 0xC;
constexpr qsizetype kExtFreeInodesCountOffset = 0x10;
constexpr qsizetype kExtLogBlockSizeOffset = 0x18;
constexpr qsizetype kExtBlocksPerGroupOffset = 0x20;
constexpr qsizetype kExtInodesPerGroupOffset = 0x28;
constexpr qsizetype kExtFeatureCompatOffset = 0x5C;
constexpr qsizetype kExtFeatureIncompatOffset = 0x60;
constexpr qsizetype kExtFeatureRoCompatOffset = 0x64;
constexpr qsizetype kExtVolumeNameOffset = 0x78;
constexpr qsizetype kExtVolumeNameSize = 16;
constexpr qsizetype kExtBlocksCountHiOffset = 0x150;
constexpr qsizetype kExtFreeBlocksCountHiOffset = 0x158;
constexpr unsigned char kExtMagicFirstByte = 0x53;
constexpr unsigned char kExtMagicSecondByte = 0xEF;
constexpr qsizetype kSecondSignatureByteOffset = 1;
constexpr qsizetype kXfsMagicOffset = 0;
constexpr qsizetype kXfsMagicSize = 4;
constexpr qsizetype kXfsBlockSizeOffset = 4;
constexpr qsizetype kXfsDataBlocksOffset = 8;
constexpr qsizetype kXfsUuidOffset = 32;
constexpr qsizetype kXfsAgBlocksOffset = 84;
constexpr qsizetype kXfsAgCountOffset = 88;
constexpr qsizetype kXfsVersionOffset = 100;
constexpr qsizetype kXfsSectorSizeOffset = 102;
constexpr qsizetype kXfsInodeSizeOffset = 104;
constexpr qsizetype kXfsNameOffset = 108;
constexpr qsizetype kXfsNameSize = 12;
constexpr qsizetype kXfsInodeCountOffset = 128;
constexpr qsizetype kXfsFreeInodeCountOffset = 136;
constexpr qsizetype kXfsFreeDataBlocksOffset = 144;
constexpr qsizetype kXfsFeatures2Offset = 200;
constexpr qsizetype kApfsMagicOffset = 0x20;
constexpr qsizetype kApfsMagicSize = 4;
constexpr qsizetype kApfsBlockSizeOffset = 0x24;
constexpr qsizetype kApfsBlockCountOffset = 0x28;
constexpr qsizetype kApfsFeaturesOffset = 0x30;
constexpr qsizetype kApfsReadOnlyCompatibleFeaturesOffset = 0x38;
constexpr qsizetype kApfsIncompatibleFeaturesOffset = 0x40;
constexpr qsizetype kApfsUuidOffset = 0x48;
constexpr qsizetype kApfsNextObjectIdOffset = 0x58;
constexpr qsizetype kApfsNextTransactionIdOffset = 0x60;
constexpr qsizetype kApfsCheckpointDescriptorBlocksOffset = 0x68;
constexpr qsizetype kApfsCheckpointDataBlocksOffset = 0x6C;
constexpr qsizetype kApfsCheckpointDescriptorBaseOffset = 0x70;
constexpr qsizetype kApfsCheckpointDataBaseOffset = 0x78;
constexpr qsizetype kApfsCheckpointDescriptorNextOffset = 0x80;
constexpr qsizetype kApfsCheckpointDataNextOffset = 0x84;
constexpr qsizetype kApfsCheckpointDescriptorIndexOffset = 0x88;
constexpr qsizetype kApfsCheckpointDescriptorLengthOffset = 0x8C;
constexpr qsizetype kApfsCheckpointDataIndexOffset = 0x90;
constexpr qsizetype kApfsCheckpointDataLengthOffset = 0x94;
constexpr qsizetype kApfsSpacemanOidOffset = 0x98;
constexpr qsizetype kApfsObjectMapOidOffset = 0xA0;
constexpr qsizetype kApfsReaperOidOffset = 0xA8;
constexpr qsizetype kApfsMaxFileSystemsOffset = 0xB4;
constexpr qsizetype kApfsFileSystemOidArrayOffset = 0xB8;
constexpr qsizetype kApfsFileSystemOidCount = 100;
constexpr qsizetype kHfsVolumeHeaderOffset = 1024;
constexpr qsizetype kHfsSignatureSize = 2;
constexpr qsizetype kHfsVersionOffset = 2;
constexpr qsizetype kHfsAttributesOffset = 4;
constexpr qsizetype kHfsFileCountOffset = 32;
constexpr qsizetype kHfsFolderCountOffset = 36;
constexpr qsizetype kHfsBlockSizeOffset = 40;
constexpr qsizetype kHfsTotalBlocksOffset = 44;
constexpr qsizetype kHfsFreeBlocksOffset = 48;
constexpr qsizetype kHfsWrapperMasterDirectoryBlockOffset = 1024;
constexpr qsizetype kHfsWrapperSignatureOffset = 0;
constexpr qsizetype kHfsWrapperAllocationBlockSizeOffset = 0x14;
constexpr qsizetype kHfsWrapperAllocationBlockStartOffset = 0x1C;
constexpr qsizetype kHfsWrapperEmbeddedSignatureOffset = 0x7C;
constexpr qsizetype kHfsWrapperEmbeddedExtentStartOffset = 0x7E;
constexpr qsizetype kHfsWrapperEmbeddedExtentCountOffset = 0x80;
constexpr qsizetype kBtrfsSuperblockOffset = 64LL * 1024;
constexpr qsizetype kBtrfsUuidOffset = 0x20;
constexpr qsizetype kBtrfsMagicOffset = 0x40;
constexpr qsizetype kBtrfsMagicSize = 8;
constexpr qsizetype kBtrfsGenerationOffset = 0x48;
constexpr qsizetype kBtrfsTotalBytesOffset = 0x70;
constexpr qsizetype kBtrfsBytesUsedOffset = 0x78;
constexpr qsizetype kBtrfsNumDevicesOffset = 0x88;
constexpr qsizetype kBtrfsSectorSizeOffset = 0x90;
constexpr qsizetype kBtrfsNodeSizeOffset = 0x94;
constexpr qsizetype kBtrfsLeafSizeOffset = 0x98;
constexpr qsizetype kBtrfsCompatFlagsOffset = 0xAC;
constexpr qsizetype kBtrfsCompatRoFlagsOffset = 0xB4;
constexpr qsizetype kBtrfsIncompatFlagsOffset = 0xBC;
constexpr qsizetype kBtrfsLabelOffset = 0x12B;
constexpr qsizetype kBtrfsLabelSize = 0x100;
constexpr qsizetype kSwapSignatureSize = 10;
constexpr qsizetype kSwapInfoOffset = 1024;
constexpr qsizetype kSwapVersionOffset = kSwapInfoOffset;
constexpr qsizetype kSwapLastPageOffset = kSwapInfoOffset + 4;
constexpr qsizetype kSwapBadPagesOffset = kSwapInfoOffset + 8;
constexpr qsizetype kSwapUuidOffset = kSwapInfoOffset + 12;
constexpr qsizetype kSwapLabelOffset = kSwapInfoOffset + 28;
constexpr qsizetype kSwapLabelSize = 16;
constexpr qsizetype kHfsWrapperProbeBytes = 2LL * 1024 * 1024;
constexpr qsizetype kMaxProbeBytes = kHfsWrapperProbeBytes;
constexpr qsizetype kUint16Size = 2;
constexpr qsizetype kUint32Size = 4;
constexpr qsizetype kUint64Size = 8;
constexpr qsizetype kUuidSize = 16;
constexpr qsizetype kApfsObjectOidOffset = 0x08;
constexpr qsizetype kApfsObjectXidOffset = 0x10;
constexpr qsizetype kApfsObjectTypeOffset = 0x18;
constexpr qsizetype kApfsObjectSubtypeOffset = 0x1C;
constexpr qsizetype kApfsOmapFlagsOffset = 0x20;
constexpr qsizetype kApfsOmapSnapshotCountOffset = 0x24;
constexpr qsizetype kApfsOmapTreeOidOffset = 0x30;
constexpr qsizetype kApfsOmapSnapshotTreeOidOffset = 0x38;
constexpr qsizetype kApfsOmapMostRecentSnapshotOffset = 0x40;
constexpr qsizetype kApfsOmapPendingRevertMinOffset = 0x48;
constexpr qsizetype kApfsOmapPendingRevertMaxOffset = 0x50;
constexpr qsizetype kApfsOmapMinimumBytes = kApfsOmapPendingRevertMaxOffset + kUint64Size;
constexpr qsizetype kApfsSpacemanBlockSizeOffset = 0x20;
constexpr qsizetype kApfsSpacemanBlocksPerChunkOffset = 0x24;
constexpr qsizetype kApfsSpacemanChunksPerCibOffset = 0x28;
constexpr qsizetype kApfsSpacemanMainDeviceOffset = 0x30;
constexpr qsizetype kApfsSpacemanDeviceBlockCountOffset = 0x00;
constexpr qsizetype kApfsSpacemanDeviceChunkCountOffset = 0x08;
constexpr qsizetype kApfsSpacemanDeviceCibCountOffset = 0x10;
constexpr qsizetype kApfsSpacemanDeviceFreeCountOffset = 0x18;
constexpr qsizetype kApfsSpacemanMinimumBytes = kApfsSpacemanMainDeviceOffset +
                                                kApfsSpacemanDeviceFreeCountOffset + kUint64Size;
constexpr qsizetype kApfsBtreeNodeFlagsOffset = 0x20;
constexpr qsizetype kApfsBtreeNodeLevelOffset = 0x22;
constexpr qsizetype kApfsBtreeNodeKeyCountOffset = 0x24;
constexpr qsizetype kApfsBtreeNodeTableSpaceOffsetOffset = 0x28;
constexpr qsizetype kApfsBtreeNodeTableSpaceLengthOffset = 0x2A;
constexpr qsizetype kApfsBtreeNodeFreeSpaceOffsetOffset = 0x2C;
constexpr qsizetype kApfsBtreeNodeFreeSpaceLengthOffset = 0x2E;
constexpr qsizetype kApfsBtreeNodeKeyFreeListOffsetOffset = 0x30;
constexpr qsizetype kApfsBtreeNodeKeyFreeListLengthOffset = 0x32;
constexpr qsizetype kApfsBtreeNodeValueFreeListOffsetOffset = 0x34;
constexpr qsizetype kApfsBtreeNodeValueFreeListLengthOffset = 0x36;
constexpr qsizetype kApfsBtreeNodeMinimumBytes = kApfsBtreeNodeValueFreeListLengthOffset +
                                                 kUint16Size;
constexpr qsizetype kApfsBtreeInfoSize = 40;
constexpr qsizetype kApfsBtreeInfoFlagsOffset = 0x00;
constexpr qsizetype kApfsBtreeInfoNodeSizeOffset = 0x04;
constexpr qsizetype kApfsBtreeInfoKeySizeOffset = 0x08;
constexpr qsizetype kApfsBtreeInfoValueSizeOffset = 0x0C;
constexpr qsizetype kApfsBtreeInfoLongestKeyOffset = 0x10;
constexpr qsizetype kApfsBtreeInfoLongestValueOffset = 0x14;
constexpr qsizetype kApfsBtreeInfoKeyCountOffset = 0x18;
constexpr qsizetype kApfsBtreeInfoNodeCountOffset = 0x20;
constexpr qsizetype kApfsVolumeMagicOffset = kApfsMagicOffset;
constexpr qsizetype kApfsVolumeMagicSize = kApfsMagicSize;
constexpr qsizetype kApfsVolumeIndexOffset = 0x24;
constexpr qsizetype kApfsVolumeReserveBlockCountOffset = 0x48;
constexpr qsizetype kApfsVolumeQuotaBlockCountOffset = 0x50;
constexpr qsizetype kApfsVolumeAllocatedBlockCountOffset = 0x58;
constexpr qsizetype kApfsVolumeObjectMapOidOffset = 0x80;
constexpr qsizetype kApfsVolumeRootTreeOidOffset = 0x88;
constexpr qsizetype kApfsVolumeExtentrefTreeOidOffset = 0x90;
constexpr qsizetype kApfsVolumeSnapshotMetadataTreeOidOffset = 0x98;
constexpr qsizetype kApfsVolumeUuidOffset = 0xF0;
constexpr qsizetype kApfsVolumeNameOffset = 0x2C0;
constexpr qsizetype kApfsVolumeNameSize = 256;
// apfs_formatted_by.id: the program that made the volume (S.A.K.'s writer records its name).
constexpr qsizetype kApfsVolumeFormattedByOffset = 0x110;
constexpr qsizetype kApfsVolumeFormattedBySize = 32;
constexpr qsizetype kApfsVolumeRoleOffset = 0x3C4;
constexpr qsizetype kApfsVolumeRoleSize = 2;
constexpr qsizetype kApfsVolumeMinimumBytes = kApfsVolumeRoleOffset + kApfsVolumeRoleSize;
constexpr int kMaxApfsVolumeCandidates = 16;
constexpr int kMaxApfsReferencedObjectHeaders = 16;
constexpr int kMaxApfsObjectMapDetails = 16;
constexpr int kMaxApfsBtreeNodeDetails = 16;
constexpr qsizetype kUuidHexFirstGroupOffset = 0;
constexpr qsizetype kUuidHexFirstGroupSize = 8;
constexpr qsizetype kUuidHexSecondGroupOffset = 8;
constexpr qsizetype kUuidHexSecondGroupSize = 4;
constexpr qsizetype kUuidHexThirdGroupOffset = 12;
constexpr qsizetype kUuidHexThirdGroupSize = 4;
constexpr qsizetype kUuidHexFourthGroupOffset = 16;
constexpr qsizetype kUuidHexFourthGroupSize = 4;
constexpr qsizetype kUuidHexFifthGroupOffset = 20;
constexpr qsizetype kUuidHexFifthGroupSize = 12;
constexpr int kHex16FieldWidth = 4;
constexpr int kHex32FieldWidth = 8;
constexpr int kHex64FieldWidth = 16;
constexpr int kHexBase = 16;
constexpr unsigned int kBitsPerUint32 = 32;
constexpr qsizetype kBootSectorSignatureOffset = 510;
constexpr qsizetype kBootSectorSignatureSize = 2;
constexpr qsizetype kBootSectorOemOffset = 3;
constexpr qsizetype kNtfsOemSize = 8;
constexpr qsizetype kFat16TypeOffset = 54;
constexpr qsizetype kFat32TypeOffset = 82;
constexpr qsizetype kFatTypeSize = 8;
constexpr unsigned char kBootSectorSignatureFirstByte = 0x55;
constexpr unsigned char kBootSectorSignatureSecondByte = 0xAA;
constexpr uint32_t kExtCompatHasJournal = 0x0004;
constexpr uint32_t kExtIncompatExtents = 0x0040;
constexpr uint32_t kExtIncompat64Bit = 0x0080;
constexpr uint32_t kExtRoCompatHugeFile = 0x0008;
constexpr uint32_t kExtRoCompatGdtCsum = 0x0010;
constexpr uint32_t kExtRoCompatDirNlink = 0x0020;
constexpr uint32_t kExtRoCompatExtraIsize = 0x0040;
constexpr uint32_t kExtRoCompatMetadataCsum = 0x0400;
constexpr uint32_t kHfsVolumeJournaledMask = 0x00'00'20'00;
constexpr uint32_t kApfsObjectTypeMask = 0x00'00'FF'FF;
constexpr uint32_t kApfsObjectTypeBtreeRoot = 0x00'00'00'02;
constexpr uint32_t kApfsObjectTypeBtreeNode = 0x00'00'00'03;
constexpr uint32_t kApfsObjectTypeSpaceman = 0x00'00'00'05;
constexpr uint32_t kApfsObjectTypeObjectMap = 0x00'00'00'0B;
constexpr uint16_t kApfsBtreeNodeRootFlag = 0x0001;
constexpr uint16_t kApfsBtreeNodeLeafFlag = 0x0002;
constexpr uint16_t kApfsBtreeNodeFixedKvFlag = 0x0004;
constexpr uint16_t kApfsBtreeNodeHashedFlag = 0x0008;
constexpr uint16_t kApfsBtreeNodeNoHeaderFlag = 0x0010;
constexpr uint16_t kApfsBtreeNodeCheckKeyOffsetFlag = 0x8000;
constexpr uint32_t kMinimumFileSystemBlockSize = 512;
constexpr uint32_t kMinimumExtBlockSize = 1024;
constexpr uint32_t kMaximumExtBlockSize = 1024 * 1024;
constexpr uint32_t kMinimumApfsBlockSize = 4096;
constexpr uint32_t kMaximumApfsBlockSize = 65'536;
constexpr uint32_t kApfsSupplementalCheckpointScanBlocks = 512;
constexpr uint32_t kMinimumBtrfsTreeBlockSize = 4096;
constexpr uint32_t kMaximumXfsBlockSize = 65'536;
constexpr uint32_t kMinimumXfsInodeSize = 256;
constexpr uint64_t kHfsWrapperSectorBytes = 512;
constexpr uint64_t kMinimumDeviceCount = 1;
constexpr std::array<qsizetype, 4> kSwapPageSizes{4096, 8192, 16'384, 65'536};

struct HfsWrapperInfo {
    uint64_t embedded_offset_bytes{0};
    uint16_t extent_start_block{0};
    uint16_t extent_block_count{0};
    uint32_t allocation_block_size{0};
    uint16_t allocation_block_start_sector{0};
};

struct BtrfsSuperblockValues {
    uint64_t total_bytes{0};
    uint64_t bytes_used{0};
    uint64_t devices{0};
    uint32_t sector_size{0};
    uint32_t node_size{0};
    uint32_t leaf_size{0};
};

struct SwapSignatureInfo {
    qsizetype page_size{0};
    QString signature;
};

struct ApfsCheckpointValues {
    uint32_t descriptor_blocks{0};
    uint32_t data_blocks{0};
    uint64_t descriptor_base{0};
    uint64_t data_base{0};
    uint32_t descriptor_next{0};
    uint32_t data_next{0};
    uint32_t descriptor_index{0};
    uint32_t descriptor_length{0};
    uint32_t data_index{0};
    uint32_t data_length{0};
};

struct ApfsObjectReference {
    QString label;
    uint64_t oid{0};
};

void setProbeError(QString* errorMessage, const QString& message);

bool hasBytes(const QByteArray& bytes, qsizetype offset, qsizetype length) {
    return offset >= 0 && length >= 0 && offset <= bytes.size() && bytes.size() - offset >= length;
}

bool matchesBytes(const QByteArray& bytes,
                  qsizetype offset,
                  const char* expected,
                  qsizetype length) {
    return hasBytes(bytes, offset, length) &&
           std::equal(expected, expected + length, bytes.constData() + offset);
}

bool hasBootSectorSignature(const QByteArray& bytes) {
    return hasBytes(bytes, kBootSectorSignatureOffset, kBootSectorSignatureSize) &&
           static_cast<unsigned char>(bytes.at(kBootSectorSignatureOffset)) ==
               kBootSectorSignatureFirstByte &&
           static_cast<unsigned char>(
               bytes.at(kBootSectorSignatureOffset + kSecondSignatureByteOffset)) ==
               kBootSectorSignatureSecondByte;
}

uint32_t littleEndian32(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint32Size)) {
        return 0;
    }
    return qFromLittleEndian<uint32_t>(bytes.constData() + offset);
}

uint64_t littleEndian64(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint64Size)) {
        return 0;
    }
    return qFromLittleEndian<uint64_t>(bytes.constData() + offset);
}

uint16_t littleEndian16(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint16Size)) {
        return 0;
    }
    return qFromLittleEndian<uint16_t>(bytes.constData() + offset);
}

uint16_t bigEndian16(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint16Size)) {
        return 0;
    }
    return qFromBigEndian<uint16_t>(bytes.constData() + offset);
}

uint32_t bigEndian32(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint32Size)) {
        return 0;
    }
    return qFromBigEndian<uint32_t>(bytes.constData() + offset);
}

uint64_t bigEndian64(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUint64Size)) {
        return 0;
    }
    return qFromBigEndian<uint64_t>(bytes.constData() + offset);
}

bool isPowerOfTwo(uint32_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

std::optional<uint64_t> checkedProduct(uint64_t left, uint64_t right) {
    if (left == 0 || right == 0) {
        return 0;
    }
    if (left > std::numeric_limits<uint64_t>::max() / right) {
        return std::nullopt;
    }
    return left * right;
}

// ASCII control-character boundaries: code points below the first printable character (space,
// U+0020) are C0 controls, and U+007F is DEL.
constexpr char16_t kAsciiControlLimit = 0x20;
constexpr char16_t kAsciiDelete = 0x7F;

// Foreign on-disk name fields (volume labels, etc.) are embedded VERBATIM into human-readable
// detection details that downstream UI renders line-by-line (joined with '\n') and that gates
// parse. A control byte (code point < 0x20 or 0x7F) -- notably an embedded newline -- would let a
// crafted label fabricate additional detail lines in the metadata dialog. Reject any field carrying
// one rather than pass it through; a legitimate name never contains control characters.
bool fieldTextHasControlCharacter(const QString& text) {
    return std::ranges::any_of(text, [](QChar c) {
        const char16_t code = c.unicode();
        return code < kAsciiControlLimit || code == kAsciiDelete;
    });
}

QString fixedAsciiField(const QByteArray& bytes, qsizetype offset, qsizetype length) {
    if (!hasBytes(bytes, offset, length)) {
        return {};
    }
    QByteArray field = bytes.mid(offset, length);
    const qsizetype terminator = field.indexOf('\0');
    if (terminator >= 0) {
        field.truncate(terminator);
    }
    const QString value = QString::fromLatin1(field).trimmed();
    if (fieldTextHasControlCharacter(value)) {
        return {};
    }
    return value;
}

QString fixedUtf8Field(const QByteArray& bytes, qsizetype offset, qsizetype length) {
    if (!hasBytes(bytes, offset, length)) {
        return {};
    }
    QByteArray field = bytes.mid(offset, length);
    const qsizetype terminator = field.indexOf('\0');
    if (terminator >= 0) {
        field.truncate(terminator);
    }
    const QString value = QString::fromUtf8(field).trimmed();
    if (fieldTextHasControlCharacter(value)) {
        return {};
    }
    return value;
}

QString hex32(uint32_t value) {
    return QStringLiteral("0x%1").arg(
        static_cast<qulonglong>(value), kHex32FieldWidth, kHexBase, QLatin1Char('0'));
}

QString hex16(uint16_t value) {
    return QStringLiteral("0x%1").arg(
        static_cast<qulonglong>(value), kHex16FieldWidth, kHexBase, QLatin1Char('0'));
}

QString hex64(uint64_t value) {
    return QStringLiteral("0x%1").arg(
        static_cast<qulonglong>(value), kHex64FieldWidth, kHexBase, QLatin1Char('0'));
}

QString uuidField(const QByteArray& bytes, qsizetype offset) {
    if (!hasBytes(bytes, offset, kUuidSize)) {
        return {};
    }
    const QByteArray hex = bytes.mid(offset, kUuidSize).toHex();
    return QStringLiteral("%1-%2-%3-%4-%5")
        .arg(QString::fromLatin1(hex.mid(kUuidHexFirstGroupOffset, kUuidHexFirstGroupSize)),
             QString::fromLatin1(hex.mid(kUuidHexSecondGroupOffset, kUuidHexSecondGroupSize)),
             QString::fromLatin1(hex.mid(kUuidHexThirdGroupOffset, kUuidHexThirdGroupSize)),
             QString::fromLatin1(hex.mid(kUuidHexFourthGroupOffset, kUuidHexFourthGroupSize)),
             QString::fromLatin1(hex.mid(kUuidHexFifthGroupOffset, kUuidHexFifthGroupSize)));
}

bool isHfsPlusSignatureAt(const QByteArray& bytes, qsizetype offset) {
    return matchesBytes(bytes, offset, "H+", kHfsSignatureSize) ||
           matchesBytes(bytes, offset, "HX", kHfsSignatureSize);
}

QString hfsFamilyNameAt(const QByteArray& bytes, qsizetype offset) {
    if (matchesBytes(bytes, offset, "H+", kHfsSignatureSize)) {
        return QStringLiteral("HFS+");
    }
    if (matchesBytes(bytes, offset, "HX", kHfsSignatureSize)) {
        return QStringLiteral("HFSX");
    }
    return {};
}

std::optional<uint64_t> hfsWrapperEmbeddedOffset(uint16_t allocation_start_sector,
                                                 uint16_t extentStartBlock,
                                                 uint32_t allocationBlockSize) {
    if (allocationBlockSize < kMinimumFileSystemBlockSize || !isPowerOfTwo(allocationBlockSize)) {
        return std::nullopt;
    }

    const uint64_t allocation_start_bytes = static_cast<uint64_t>(allocation_start_sector) *
                                            kHfsWrapperSectorBytes;
    const uint64_t extent_start_bytes = static_cast<uint64_t>(extentStartBlock) *
                                        allocationBlockSize;
    if (allocation_start_bytes > std::numeric_limits<uint64_t>::max() - extent_start_bytes) {
        return std::nullopt;
    }
    return allocation_start_bytes + extent_start_bytes;
}

std::optional<HfsWrapperInfo> hfsWrapperInfo(const QByteArray& bytes) {
    const qsizetype mdb = kHfsWrapperMasterDirectoryBlockOffset;
    if (!matchesBytes(bytes, mdb + kHfsWrapperSignatureOffset, "BD", kHfsSignatureSize) ||
        !isHfsPlusSignatureAt(bytes, mdb + kHfsWrapperEmbeddedSignatureOffset)) {
        return std::nullopt;
    }

    const uint32_t allocationBlockSize = bigEndian32(bytes,
                                                     mdb + kHfsWrapperAllocationBlockSizeOffset);
    const uint16_t allocationStartSector = bigEndian16(bytes,
                                                       mdb + kHfsWrapperAllocationBlockStartOffset);
    const uint16_t extentStartBlock = bigEndian16(bytes,
                                                  mdb + kHfsWrapperEmbeddedExtentStartOffset);
    const uint16_t extentBlockCount = bigEndian16(bytes,
                                                  mdb + kHfsWrapperEmbeddedExtentCountOffset);
    if (extentBlockCount == 0) {
        return std::nullopt;
    }

    const auto embedded_offset =
        hfsWrapperEmbeddedOffset(allocationStartSector, extentStartBlock, allocationBlockSize);
    if (!embedded_offset.has_value() ||
        *embedded_offset > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
        return std::nullopt;
    }
    return HfsWrapperInfo{.embedded_offset_bytes = *embedded_offset,
                          .extent_start_block = extentStartBlock,
                          .extent_block_count = extentBlockCount,
                          .allocation_block_size = allocationBlockSize,
                          .allocation_block_start_sector = allocationStartSector};
}

bool hasExtMagic(const QByteArray& bytes) {
    const qsizetype magic = kExtSuperblockOffset + kExtMagicOffset;
    return hasBytes(bytes, magic, kHfsSignatureSize) &&
           static_cast<unsigned char>(bytes.at(magic)) == kExtMagicFirstByte &&
           static_cast<unsigned char>(bytes.at(magic + kSecondSignatureByteOffset)) ==
               kExtMagicSecondByte;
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

uint64_t ext64BitCount(uint32_t low, uint32_t high, uint32_t incompat) {
    if ((incompat & kExtIncompat64Bit) == 0) {
        return low;
    }
    return (static_cast<uint64_t>(high) << kBitsPerUint32) | low;
}

void appendExtBlockDetails(PartitionFileSystemDetection* detection,
                           uint32_t blockSize,
                           uint64_t totalBlocks,
                           uint64_t freeBlocks) {
    if (blockSize < kMinimumExtBlockSize || blockSize > kMaximumExtBlockSize ||
        !isPowerOfTwo(blockSize) || totalBlocks == 0 || freeBlocks > totalBlocks) {
        return;
    }

    if (const auto totalBytes = checkedProduct(blockSize, totalBlocks); totalBytes.has_value()) {
        detection->total_bytes = *totalBytes;
    }
    if (const auto freeBytes = checkedProduct(blockSize, freeBlocks); freeBytes.has_value()) {
        detection->free_bytes = *freeBytes;
    }
    detection->details.append(QStringLiteral("Block size: %1").arg(blockSize));
    detection->details.append(QStringLiteral("Total blocks: %1").arg(totalBlocks));
    detection->details.append(QStringLiteral("Free blocks: %1").arg(freeBlocks));
}

void appendExtSuperblockDetails(PartitionFileSystemDetection* detection,
                                const QByteArray& bytes,
                                uint32_t compat,
                                uint32_t incompat,
                                uint32_t roCompat) {
    const qsizetype superblock = kExtSuperblockOffset;
    const uint32_t inodes = littleEndian32(bytes, superblock + kExtInodesCountOffset);
    const uint32_t free_inodes = littleEndian32(bytes, superblock + kExtFreeInodesCountOffset);
    const uint32_t logBlockSize = littleEndian32(bytes, superblock + kExtLogBlockSizeOffset);
    const uint32_t blockSize = logBlockSize < 32 ? 1024U << logBlockSize : 0;
    const uint64_t total_blocks =
        ext64BitCount(littleEndian32(bytes, superblock + kExtBlocksCountLoOffset),
                      littleEndian32(bytes, superblock + kExtBlocksCountHiOffset),
                      incompat);
    const uint64_t free_blocks =
        ext64BitCount(littleEndian32(bytes, superblock + kExtFreeBlocksCountLoOffset),
                      littleEndian32(bytes, superblock + kExtFreeBlocksCountHiOffset),
                      incompat);

    appendExtBlockDetails(detection, blockSize, total_blocks, free_blocks);
    detection->details.append(QStringLiteral("Inodes: %1").arg(inodes));
    detection->details.append(QStringLiteral("Free inodes: %1").arg(free_inodes));
    detection->details.append(
        QStringLiteral("Blocks per group: %1")
            .arg(littleEndian32(bytes, superblock + kExtBlocksPerGroupOffset)));
    detection->details.append(
        QStringLiteral("Inodes per group: %1")
            .arg(littleEndian32(bytes, superblock + kExtInodesPerGroupOffset)));
    detection->details.append(QStringLiteral("Journaled: %1")
                                  .arg((compat & kExtCompatHasJournal) != 0
                                           ? QStringLiteral("Yes")
                                           : QStringLiteral("No")));
    detection->details.append(QStringLiteral("Feature compat: %1").arg(hex32(compat)));
    detection->details.append(QStringLiteral("Feature incompat: %1").arg(hex32(incompat)));
    detection->details.append(QStringLiteral("Feature ro compat: %1").arg(hex32(roCompat)));
    const QString label =
        fixedAsciiField(bytes, superblock + kExtVolumeNameOffset, kExtVolumeNameSize);
    if (!label.isEmpty()) {
        detection->details.append(QStringLiteral("Volume label: %1").arg(label));
    }
}

std::optional<PartitionFileSystemDetection> detectExtFamily(const QByteArray& bytes) {
    if (!hasExtMagic(bytes)) {
        return std::nullopt;
    }

    const qsizetype superblock = kExtSuperblockOffset;
    const uint32_t compat = littleEndian32(bytes, superblock + kExtFeatureCompatOffset);
    const uint32_t incompat = littleEndian32(bytes, superblock + kExtFeatureIncompatOffset);
    const uint32_t roCompat = littleEndian32(bytes, superblock + kExtFeatureRoCompatOffset);
    PartitionFileSystemDetection detection{.file_system = extFamilyName(compat, incompat, roCompat),
                                           .source =
                                               PartitionFileSystemDetector::rawSignatureSource(),
                                           .details = {}};
    appendExtSuperblockDetails(&detection, bytes, compat, incompat, roCompat);
    return detection;
}

QString detectWindowsBootSectorFamily(const QByteArray& bytes) {
    if (!hasBootSectorSignature(bytes)) {
        return {};
    }
    if (matchesBytes(bytes, kBootSectorOemOffset, "NTFS    ", kNtfsOemSize)) {
        return QStringLiteral("NTFS");
    }
    if (matchesBytes(bytes, kBootSectorOemOffset, "EXFAT   ", kNtfsOemSize)) {
        return QStringLiteral("exFAT");
    }
    if (matchesBytes(bytes, kFat32TypeOffset, "FAT32   ", kFatTypeSize)) {
        return QStringLiteral("FAT32");
    }
    if (matchesBytes(bytes, kFat16TypeOffset, "FAT16   ", kFatTypeSize)) {
        return QStringLiteral("FAT16");
    }
    if (matchesBytes(bytes, kFat16TypeOffset, "FAT12   ", kFatTypeSize)) {
        return QStringLiteral("FAT12");
    }
    return {};
}

std::optional<PartitionFileSystemDetection> detectHfsHeaderAt(
    const QByteArray& bytes, qsizetype headerOffset, const std::optional<HfsWrapperInfo>& wrapper) {
    const QString family_name = hfsFamilyNameAt(bytes, headerOffset);
    if (family_name.isEmpty()) {
        return std::nullopt;
    }

    PartitionFileSystemDetection detection{.file_system = family_name,
                                           .source =
                                               PartitionFileSystemDetector::rawSignatureSource(),
                                           .details = {}};
    const uint16_t version = bigEndian16(bytes, headerOffset + kHfsVersionOffset);
    const uint32_t attributes = bigEndian32(bytes, headerOffset + kHfsAttributesOffset);
    const uint32_t fileCount = bigEndian32(bytes, headerOffset + kHfsFileCountOffset);
    const uint32_t folder_count = bigEndian32(bytes, headerOffset + kHfsFolderCountOffset);
    const uint32_t blockSize = bigEndian32(bytes, headerOffset + kHfsBlockSizeOffset);
    const uint32_t total_blocks = bigEndian32(bytes, headerOffset + kHfsTotalBlocksOffset);
    const uint32_t free_blocks = bigEndian32(bytes, headerOffset + kHfsFreeBlocksOffset);

    if (wrapper.has_value()) {
        detection.details.append(QStringLiteral("HFS wrapper: Yes"));
        detection.details.append(
            QStringLiteral("Embedded offset: %1").arg(wrapper->embedded_offset_bytes));
        detection.details.append(QStringLiteral("Wrapper allocation block size: %1")
                                     .arg(wrapper->allocation_block_size));
        detection.details.append(QStringLiteral("Wrapper allocation start sector: %1")
                                     .arg(wrapper->allocation_block_start_sector));
        detection.details.append(QStringLiteral("Embedded extent: %1 blocks at block %2")
                                     .arg(wrapper->extent_block_count)
                                     .arg(wrapper->extent_start_block));
    }
    detection.details.append(QStringLiteral("Version: %1").arg(version));
    detection.details.append(QStringLiteral("Files: %1").arg(fileCount));
    detection.details.append(QStringLiteral("Folders: %1").arg(folder_count));
    detection.details.append(QStringLiteral("Journaled: %1")
                                 .arg((attributes & kHfsVolumeJournaledMask) != 0
                                          ? QStringLiteral("Yes")
                                          : QStringLiteral("No")));
    if (blockSize >= kMinimumFileSystemBlockSize && isPowerOfTwo(blockSize) && total_blocks > 0 &&
        free_blocks <= total_blocks) {
        detection.total_bytes = static_cast<uint64_t>(blockSize) * total_blocks;
        detection.free_bytes = static_cast<uint64_t>(blockSize) * free_blocks;
        detection.details.append(QStringLiteral("Block size: %1").arg(blockSize));
        detection.details.append(QStringLiteral("Total blocks: %1").arg(total_blocks));
        detection.details.append(QStringLiteral("Free blocks: %1").arg(free_blocks));
    }
    return detection;
}

std::optional<PartitionFileSystemDetection> detectHfsPlusFamily(const QByteArray& bytes) {
    if (const auto direct_header = detectHfsHeaderAt(bytes, kHfsVolumeHeaderOffset, std::nullopt);
        direct_header.has_value()) {
        return direct_header;
    }

    const auto wrapper = hfsWrapperInfo(bytes);
    if (!wrapper.has_value()) {
        return std::nullopt;
    }
    const uint64_t wrapped_header_offset = wrapper->embedded_offset_bytes + kHfsVolumeHeaderOffset;
    if (wrapped_header_offset > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
        return std::nullopt;
    }
    return detectHfsHeaderAt(bytes, static_cast<qsizetype>(wrapped_header_offset), wrapper);
}

std::optional<SwapSignatureInfo> swapSignatureInfo(const QByteArray& bytes,
                                                   uint64_t partitionSizeBytes) {
    for (const qsizetype pageSize : kSwapPageSizes) {
        if (partitionSizeBytes > 0 && std::cmp_greater(pageSize, partitionSizeBytes)) {
            continue;
        }
        const qsizetype offset = pageSize - kSwapSignatureSize;
        if (matchesBytes(bytes, offset, "SWAPSPACE2", kSwapSignatureSize)) {
            return SwapSignatureInfo{.page_size = pageSize,
                                     .signature = QStringLiteral("SWAPSPACE2")};
        }
        if (matchesBytes(bytes, offset, "SWAP-SPACE", kSwapSignatureSize)) {
            return SwapSignatureInfo{.page_size = pageSize,
                                     .signature = QStringLiteral("SWAP-SPACE")};
        }
    }
    return std::nullopt;
}

void appendDetailIfText(PartitionFileSystemDetection* detection,
                        const QString& label,
                        const QString& value) {
    if (!value.isEmpty()) {
        detection->details.append(QStringLiteral("%1: %2").arg(label, value));
    }
}

void appendDetailIfNonZero(PartitionFileSystemDetection* detection,
                           const QString& label,
                           uint64_t value) {
    if (value > 0) {
        detection->details.append(QStringLiteral("%1: %2").arg(label).arg(value));
    }
}

void appendSummaryPartIfText(QStringList* parts, const QString& label, const QString& value) {
    if (!value.isEmpty()) {
        parts->append(QStringLiteral("%1 %2").arg(label, value));
    }
}

void appendSummaryPartIfNonZero(QStringList* parts, const QString& label, uint64_t value) {
    if (value > 0) {
        parts->append(QStringLiteral("%1 %2").arg(label).arg(value));
    }
}

void appendMetadataSanity(PartitionFileSystemDetection* detection,
                          const QString& ok_message,
                          const QStringList& warnings) {
    if (warnings.isEmpty()) {
        detection->details.append(QStringLiteral("Metadata sanity: %1").arg(ok_message));
        return;
    }
    for (const auto& warning : warnings) {
        detection->details.append(QStringLiteral("Metadata sanity warning: %1").arg(warning));
    }
}

void appendXfsBlockDetails(PartitionFileSystemDetection* detection,
                           uint32_t blockSize,
                           uint64_t dataBlocks,
                           uint64_t freeDataBlocks) {
    if (blockSize < kMinimumFileSystemBlockSize || blockSize > kMaximumXfsBlockSize ||
        !isPowerOfTwo(blockSize) || dataBlocks == 0 || freeDataBlocks > dataBlocks) {
        return;
    }
    if (const auto totalBytes = checkedProduct(blockSize, dataBlocks); totalBytes.has_value()) {
        detection->total_bytes = *totalBytes;
    }
    if (const auto freeBytes = checkedProduct(blockSize, freeDataBlocks); freeBytes.has_value()) {
        detection->free_bytes = *freeBytes;
    }
    detection->details.append(QStringLiteral("Block size: %1").arg(blockSize));
    detection->details.append(QStringLiteral("Data blocks: %1").arg(dataBlocks));
    detection->details.append(QStringLiteral("Free data blocks: %1").arg(freeDataBlocks));
}

QStringList xfsMetadataWarnings(uint32_t blockSize,
                                uint64_t dataBlocks,
                                uint64_t free_data_blocks,
                                uint16_t sectorSize,
                                uint16_t inode_size) {
    QStringList warnings;
    if (blockSize < kMinimumFileSystemBlockSize || blockSize > kMaximumXfsBlockSize ||
        !isPowerOfTwo(blockSize)) {
        warnings.append(QStringLiteral("XFS block size is outside supported sane bounds"));
    }
    if (dataBlocks == 0) {
        warnings.append(QStringLiteral("XFS data block count is zero"));
    }
    if (free_data_blocks > dataBlocks) {
        warnings.append(QStringLiteral("XFS free data blocks exceed total data blocks"));
    }
    if (sectorSize < kMinimumFileSystemBlockSize || !isPowerOfTwo(sectorSize)) {
        warnings.append(QStringLiteral("XFS sector size is outside supported sane bounds"));
    }
    if (inode_size < kMinimumXfsInodeSize || !isPowerOfTwo(inode_size)) {
        warnings.append(QStringLiteral("XFS inode size is outside supported sane bounds"));
    }
    return warnings;
}

void appendXfsIdentityDetails(PartitionFileSystemDetection* detection, const QByteArray& bytes) {
    appendDetailIfText(detection, QStringLiteral("UUID"), uuidField(bytes, kXfsUuidOffset));
    appendDetailIfText(detection,
                       QStringLiteral("File-system name"),
                       fixedAsciiField(bytes, kXfsNameOffset, kXfsNameSize));
}

void appendXfsGeometryDetails(PartitionFileSystemDetection* detection, const QByteArray& bytes) {
    appendDetailIfNonZero(detection,
                          QStringLiteral("AG blocks"),
                          bigEndian32(bytes, kXfsAgBlocksOffset));
    appendDetailIfNonZero(detection,
                          QStringLiteral("Allocation groups"),
                          bigEndian32(bytes, kXfsAgCountOffset));
    appendDetailIfNonZero(detection,
                          QStringLiteral("Sector size"),
                          bigEndian16(bytes, kXfsSectorSizeOffset));
    appendDetailIfNonZero(detection,
                          QStringLiteral("Inode size"),
                          bigEndian16(bytes, kXfsInodeSizeOffset));
    const uint64_t inode_count = bigEndian64(bytes, kXfsInodeCountOffset);
    appendDetailIfNonZero(detection, QStringLiteral("Inodes"), inode_count);
    if (inode_count > 0) {
        detection->details.append(
            QStringLiteral("Free inodes: %1").arg(bigEndian64(bytes, kXfsFreeInodeCountOffset)));
    }
}

std::optional<PartitionFileSystemDetection> detectXfsFamily(const QByteArray& bytes) {
    if (!matchesBytes(bytes, kXfsMagicOffset, "XFSB", kXfsMagicSize)) {
        return std::nullopt;
    }

    PartitionFileSystemDetection detection{.file_system = QStringLiteral("XFS"),
                                           .source =
                                               PartitionFileSystemDetector::rawSignatureSource(),
                                           .details = {}};
    const uint32_t blockSize = bigEndian32(bytes, kXfsBlockSizeOffset);
    const uint64_t dataBlocks = bigEndian64(bytes, kXfsDataBlocksOffset);
    const uint64_t free_data_blocks = bigEndian64(bytes, kXfsFreeDataBlocksOffset);
    const uint16_t sectorSize = bigEndian16(bytes, kXfsSectorSizeOffset);
    const uint16_t inode_size = bigEndian16(bytes, kXfsInodeSizeOffset);
    appendXfsBlockDetails(&detection, blockSize, dataBlocks, free_data_blocks);
    appendXfsIdentityDetails(&detection, bytes);
    appendXfsGeometryDetails(&detection, bytes);
    detection.details.append(
        QStringLiteral("Version flags: %1").arg(hex32(bigEndian16(bytes, kXfsVersionOffset))));
    detection.details.append(
        QStringLiteral("Features2: %1").arg(hex32(bigEndian32(bytes, kXfsFeatures2Offset))));
    appendMetadataSanity(
        &detection,
        QStringLiteral("XFS superblock geometry is internally consistent"),
        xfsMetadataWarnings(blockSize, dataBlocks, free_data_blocks, sectorSize, inode_size));
    return detection;
}

QStringList btrfsMetadataWarnings(const BtrfsSuperblockValues& values) {
    QStringList warnings;
    if (values.total_bytes == 0) {
        warnings.append(QStringLiteral("Btrfs total bytes is zero"));
    }
    if (values.bytes_used > values.total_bytes) {
        warnings.append(QStringLiteral("Btrfs used bytes exceed total bytes"));
    }
    if (values.devices < kMinimumDeviceCount) {
        warnings.append(QStringLiteral("Btrfs device count is zero"));
    }
    if (values.sector_size < kMinimumFileSystemBlockSize || !isPowerOfTwo(values.sector_size)) {
        warnings.append(QStringLiteral("Btrfs sector size is outside supported sane bounds"));
    }
    if (values.node_size < kMinimumBtrfsTreeBlockSize || !isPowerOfTwo(values.node_size)) {
        warnings.append(QStringLiteral("Btrfs node size is outside supported sane bounds"));
    }
    if (values.leaf_size < kMinimumBtrfsTreeBlockSize || !isPowerOfTwo(values.leaf_size)) {
        warnings.append(QStringLiteral("Btrfs leaf size is outside supported sane bounds"));
    }
    return warnings;
}

std::optional<PartitionFileSystemDetection> detectBtrfsFamily(const QByteArray& bytes) {
    if (!matchesBytes(
            bytes, kBtrfsSuperblockOffset + kBtrfsMagicOffset, "_BHRfS_M", kBtrfsMagicSize)) {
        return std::nullopt;
    }

    PartitionFileSystemDetection detection{.file_system = QStringLiteral("Btrfs"),
                                           .source =
                                               PartitionFileSystemDetector::rawSignatureSource(),
                                           .details = {}};
    const qsizetype superblock = kBtrfsSuperblockOffset;
    const BtrfsSuperblockValues values{
        .total_bytes = littleEndian64(bytes, superblock + kBtrfsTotalBytesOffset),
        .bytes_used = littleEndian64(bytes, superblock + kBtrfsBytesUsedOffset),
        .devices = littleEndian64(bytes, superblock + kBtrfsNumDevicesOffset),
        .sector_size = littleEndian32(bytes, superblock + kBtrfsSectorSizeOffset),
        .node_size = littleEndian32(bytes, superblock + kBtrfsNodeSizeOffset),
        .leaf_size = littleEndian32(bytes, superblock + kBtrfsLeafSizeOffset)};
    if (values.total_bytes > 0 && values.bytes_used <= values.total_bytes) {
        detection.total_bytes = values.total_bytes;
        detection.free_bytes = values.total_bytes - values.bytes_used;
        detection.details.append(QStringLiteral("Total bytes: %1").arg(values.total_bytes));
        detection.details.append(QStringLiteral("Bytes used: %1").arg(values.bytes_used));
    }

    const QString uuid = uuidField(bytes, superblock + kBtrfsUuidOffset);
    if (!uuid.isEmpty()) {
        detection.details.append(QStringLiteral("UUID: %1").arg(uuid));
    }
    const QString label = fixedUtf8Field(bytes, superblock + kBtrfsLabelOffset, kBtrfsLabelSize);
    if (!label.isEmpty()) {
        detection.details.append(QStringLiteral("Label: %1").arg(label));
    }
    detection.details.append(QStringLiteral("Generation: %1")
                                 .arg(littleEndian64(bytes, superblock + kBtrfsGenerationOffset)));
    detection.details.append(QStringLiteral("Devices: %1").arg(values.devices));
    detection.details.append(QStringLiteral("Sector size: %1").arg(values.sector_size));
    detection.details.append(QStringLiteral("Node size: %1").arg(values.node_size));
    detection.details.append(QStringLiteral("Leaf size: %1").arg(values.leaf_size));
    detection.details.append(
        QStringLiteral("Compat flags: %1")
            .arg(hex64(littleEndian64(bytes, superblock + kBtrfsCompatFlagsOffset))));
    detection.details.append(
        QStringLiteral("Compat ro flags: %1")
            .arg(hex64(littleEndian64(bytes, superblock + kBtrfsCompatRoFlagsOffset))));
    detection.details.append(
        QStringLiteral("Incompat flags: %1")
            .arg(hex64(littleEndian64(bytes, superblock + kBtrfsIncompatFlagsOffset))));
    appendMetadataSanity(&detection,
                         QStringLiteral("Btrfs superblock counters are internally consistent"),
                         btrfsMetadataWarnings(values));
    return detection;
}

void appendApfsSizeDetails(PartitionFileSystemDetection* detection,
                           uint32_t blockSize,
                           uint64_t blockCount,
                           uint64_t partition_size_bytes) {
    if (blockSize < kMinimumApfsBlockSize || blockSize > kMaximumApfsBlockSize ||
        !isPowerOfTwo(blockSize) || blockCount == 0) {
        return;
    }
    if (const auto totalBytes = checkedProduct(blockSize, blockCount); totalBytes.has_value()) {
        // Reconcile the claimed container size against the validated partition size:
        // a corrupt/hostile nx_block_count can claim more than the partition holds, so
        // never report more than the partition actually provides. 0 = size unknown.
        detection->total_bytes = (partition_size_bytes != 0)
                                     ? std::min<uint64_t>(*totalBytes, partition_size_bytes)
                                     : *totalBytes;
        if (partition_size_bytes != 0 && *totalBytes > partition_size_bytes) {
            detection->details.append(
                QStringLiteral("Warning: APFS claims %1 bytes but the partition holds only %2")
                    .arg(*totalBytes)
                    .arg(partition_size_bytes));
        }
    }
    detection->details.append(QStringLiteral("Block size: %1").arg(blockSize));
    detection->details.append(QStringLiteral("Block count: %1").arg(blockCount));
}

ApfsCheckpointValues apfsCheckpointValues(const QByteArray& bytes) {
    return ApfsCheckpointValues{
        .descriptor_blocks = littleEndian32(bytes, kApfsCheckpointDescriptorBlocksOffset),
        .data_blocks = littleEndian32(bytes, kApfsCheckpointDataBlocksOffset),
        .descriptor_base = littleEndian64(bytes, kApfsCheckpointDescriptorBaseOffset),
        .data_base = littleEndian64(bytes, kApfsCheckpointDataBaseOffset),
        .descriptor_next = littleEndian32(bytes, kApfsCheckpointDescriptorNextOffset),
        .data_next = littleEndian32(bytes, kApfsCheckpointDataNextOffset),
        .descriptor_index = littleEndian32(bytes, kApfsCheckpointDescriptorIndexOffset),
        .descriptor_length = littleEndian32(bytes, kApfsCheckpointDescriptorLengthOffset),
        .data_index = littleEndian32(bytes, kApfsCheckpointDataIndexOffset),
        .data_length = littleEndian32(bytes, kApfsCheckpointDataLengthOffset)};
}

bool apfsCheckpointRangeExceedsContainer(uint64_t base_block,
                                         uint32_t length_blocks,
                                         uint64_t blockCount) {
    if (base_block == 0 || length_blocks == 0 || blockCount == 0) {
        return false;
    }
    return base_block >= blockCount || length_blocks > blockCount - base_block;
}

bool apfsCheckpointLengthExceedsArea(uint32_t area_blocks, uint32_t length_blocks) {
    return area_blocks > 0 && length_blocks > area_blocks;
}

bool apfsCheckpointIndexOutsideArea(uint32_t area_blocks, uint32_t index) {
    return area_blocks > 0 && index >= area_blocks;
}

void appendWarningIf(QStringList* warnings, bool condition, const QString& warning) {
    if (condition) {
        warnings->append(warning);
    }
}

void appendApfsCheckpointWarnings(QStringList* warnings,
                                  const ApfsCheckpointValues& checkpoint,
                                  uint64_t blockCount) {
    appendWarningIf(
        warnings,
        apfsCheckpointLengthExceedsArea(checkpoint.descriptor_blocks, checkpoint.descriptor_length),
        QStringLiteral("APFS checkpoint descriptor length exceeds descriptor block count"));
    appendWarningIf(warnings,
                    apfsCheckpointLengthExceedsArea(checkpoint.data_blocks, checkpoint.data_length),
                    QStringLiteral("APFS checkpoint data length exceeds data block count"));
    appendWarningIf(
        warnings,
        apfsCheckpointIndexOutsideArea(checkpoint.descriptor_blocks, checkpoint.descriptor_index),
        QStringLiteral("APFS checkpoint descriptor start index is outside descriptor area"));
    appendWarningIf(warnings,
                    apfsCheckpointIndexOutsideArea(checkpoint.data_blocks, checkpoint.data_index),
                    QStringLiteral("APFS checkpoint data start index is outside data area"));
    appendWarningIf(
        warnings,
        apfsCheckpointIndexOutsideArea(checkpoint.descriptor_blocks, checkpoint.descriptor_next),
        QStringLiteral("APFS checkpoint descriptor next index is outside descriptor area"));
    appendWarningIf(warnings,
                    apfsCheckpointIndexOutsideArea(checkpoint.data_blocks, checkpoint.data_next),
                    QStringLiteral("APFS checkpoint data next index is outside data area"));
    appendWarningIf(warnings,
                    apfsCheckpointRangeExceedsContainer(
                        checkpoint.descriptor_base, checkpoint.descriptor_length, blockCount),
                    QStringLiteral(
                        "APFS checkpoint descriptor range exceeds container block count"));
    appendWarningIf(warnings,
                    apfsCheckpointRangeExceedsContainer(
                        checkpoint.data_base, checkpoint.data_length, blockCount),
                    QStringLiteral("APFS checkpoint data range exceeds container block count"));
}

QStringList apfsMetadataWarnings(uint32_t blockSize,
                                 uint64_t blockCount,
                                 const ApfsCheckpointValues& checkpoint) {
    QStringList warnings;
    if (blockSize < kMinimumApfsBlockSize || blockSize > kMaximumApfsBlockSize ||
        !isPowerOfTwo(blockSize)) {
        warnings.append(QStringLiteral("APFS block size is outside supported sane bounds"));
    }
    if (blockCount == 0) {
        warnings.append(QStringLiteral("APFS block count is zero"));
    }
    appendApfsCheckpointWarnings(&warnings, checkpoint, blockCount);
    return warnings;
}

QStringList apfsVolumeOids(const QByteArray& bytes, uint32_t max_file_systems) {
    QStringList oids;
    const uint32_t bounded_count = std::min<uint32_t>(max_file_systems, kApfsFileSystemOidCount);
    for (uint32_t index = 0; index < bounded_count; ++index) {
        const qsizetype offset = kApfsFileSystemOidArrayOffset +
                                 (static_cast<qsizetype>(index) * kUint64Size);
        const uint64_t oid = littleEndian64(bytes, offset);
        if (oid != 0) {
            oids.append(QStringLiteral("%1:%2").arg(index).arg(oid));
        }
    }
    return oids;
}

void appendApfsObjectReference(std::vector<ApfsObjectReference>* references,
                               const QString& label,
                               uint64_t oid) {
    if (oid > 0) {
        references->push_back(ApfsObjectReference{.label = label, .oid = oid});
    }
}

void appendApfsContainerObjectReferences(std::vector<ApfsObjectReference>* references,
                                         const QByteArray& bytes,
                                         uint32_t max_file_systems) {
    appendApfsObjectReference(references,
                              QStringLiteral("container space manager OID"),
                              littleEndian64(bytes, kApfsSpacemanOidOffset));
    appendApfsObjectReference(references,
                              QStringLiteral("container object map OID"),
                              littleEndian64(bytes, kApfsObjectMapOidOffset));
    appendApfsObjectReference(references,
                              QStringLiteral("container reaper OID"),
                              littleEndian64(bytes, kApfsReaperOidOffset));

    const uint32_t bounded_count = std::min<uint32_t>(max_file_systems, kApfsFileSystemOidCount);
    for (uint32_t index = 0; index < bounded_count; ++index) {
        const qsizetype offset = kApfsFileSystemOidArrayOffset +
                                 (static_cast<qsizetype>(index) * kUint64Size);
        appendApfsObjectReference(references,
                                  QStringLiteral("volume OID slot %1").arg(index),
                                  littleEndian64(bytes, offset));
    }
}

void appendApfsVolumeCandidateObjectReferences(std::vector<ApfsObjectReference>* references,
                                               const QByteArray& bytes,
                                               qsizetype block_offset,
                                               uint32_t blockSize) {
    const QString block = QString::number(static_cast<qulonglong>(block_offset / blockSize));
    appendApfsObjectReference(references,
                              QStringLiteral("volume candidate block %1 object map OID").arg(block),
                              littleEndian64(bytes, block_offset + kApfsVolumeObjectMapOidOffset));
    appendApfsObjectReference(references,
                              QStringLiteral("volume candidate block %1 root tree OID").arg(block),
                              littleEndian64(bytes, block_offset + kApfsVolumeRootTreeOidOffset));
    appendApfsObjectReference(
        references,
        QStringLiteral("volume candidate block %1 extentref tree OID").arg(block),
        littleEndian64(bytes, block_offset + kApfsVolumeExtentrefTreeOidOffset));
    appendApfsObjectReference(
        references,
        QStringLiteral("volume candidate block %1 snapshot metadata tree OID").arg(block),
        littleEndian64(bytes, block_offset + kApfsVolumeSnapshotMetadataTreeOidOffset));
}

std::vector<ApfsObjectReference> apfsObjectReferences(const QByteArray& bytes,
                                                      uint32_t blockSize,
                                                      uint32_t max_file_systems) {
    std::vector<ApfsObjectReference> references;
    appendApfsContainerObjectReferences(&references, bytes, max_file_systems);
    if (blockSize < kMinimumApfsBlockSize || blockSize > kMaximumApfsBlockSize ||
        !isPowerOfTwo(blockSize) || std::cmp_greater(blockSize, bytes.size())) {
        return references;
    }

    const qsizetype step = static_cast<qsizetype>(blockSize);
    for (qsizetype block_offset = step; block_offset + kApfsVolumeMinimumBytes <= bytes.size();
         block_offset += step) {
        if (matchesBytes(
                bytes, block_offset + kApfsVolumeMagicOffset, "APSB", kApfsVolumeMagicSize)) {
            appendApfsVolumeCandidateObjectReferences(&references, bytes, block_offset, blockSize);
        }
    }
    return references;
}

QStringList apfsLabelsForObjectOid(const std::vector<ApfsObjectReference>& references,
                                   uint64_t oid) {
    QStringList labels;
    for (const auto& reference : references) {
        if (reference.oid == oid && !labels.contains(reference.label)) {
            labels.append(reference.label);
        }
    }
    return labels;
}

QString apfsReferencedObjectHeaderSummary(const QByteArray& bytes,
                                          qsizetype block_offset,
                                          uint32_t blockSize,
                                          const QStringList& labels,
                                          uint64_t oid) {
    QStringList parts;
    parts.append(QStringLiteral("APFS referenced object header block %1")
                     .arg(static_cast<qulonglong>(block_offset / blockSize)));
    parts.append(QStringLiteral("labels %1").arg(labels.join(QStringLiteral(" / "))));
    parts.append(QStringLiteral("OID %1").arg(oid));
    parts.append(
        QStringLiteral("XID %1").arg(littleEndian64(bytes, block_offset + kApfsObjectXidOffset)));
    parts.append(QStringLiteral("object type %1")
                     .arg(hex32(littleEndian32(bytes, block_offset + kApfsObjectTypeOffset))));
    parts.append(QStringLiteral("object subtype %1")
                     .arg(hex32(littleEndian32(bytes, block_offset + kApfsObjectSubtypeOffset))));
    return parts.join(QStringLiteral(", "));
}

bool apfsObjectMapLabels(const QStringList& labels) {
    return std::ranges::any_of(labels, [](const QString& label) {
        return label.contains(QStringLiteral("object map OID"), Qt::CaseInsensitive);
    });
}

bool apfsProbeBlockScanSupported(const QByteArray& bytes, uint32_t blockSize) {
    return blockSize >= kMinimumApfsBlockSize && blockSize <= kMaximumApfsBlockSize &&
           isPowerOfTwo(blockSize) && std::cmp_less_equal(blockSize, bytes.size());
}

QString apfsObjectMapDetailSummary(const QByteArray& bytes,
                                   qsizetype block_offset,
                                   uint32_t blockSize,
                                   const QStringList& labels) {
    if (!hasBytes(bytes, block_offset, kApfsOmapMinimumBytes)) {
        return {};
    }

    QStringList parts;
    parts.append(QStringLiteral("APFS object map detail block %1")
                     .arg(static_cast<qulonglong>(block_offset / blockSize)));
    parts.append(QStringLiteral("labels %1").arg(labels.join(QStringLiteral(" / "))));
    parts.append(QStringLiteral("flags %1")
                     .arg(hex32(littleEndian32(bytes, block_offset + kApfsOmapFlagsOffset))));
    parts.append(QStringLiteral("snapshots %1")
                     .arg(littleEndian32(bytes, block_offset + kApfsOmapSnapshotCountOffset)));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("tree OID"),
                               littleEndian64(bytes, block_offset + kApfsOmapTreeOidOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("snapshot tree OID"),
                               littleEndian64(bytes,
                                              block_offset + kApfsOmapSnapshotTreeOidOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("most recent snapshot XID"),
                               littleEndian64(bytes,
                                              block_offset + kApfsOmapMostRecentSnapshotOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("pending revert min XID"),
                               littleEndian64(bytes,
                                              block_offset + kApfsOmapPendingRevertMinOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("pending revert max XID"),
                               littleEndian64(bytes,
                                              block_offset + kApfsOmapPendingRevertMaxOffset));
    return parts.join(QStringLiteral(", "));
}

bool apfsBlockHasObjectType(const QByteArray& bytes, qsizetype block_offset, uint32_t object_type) {
    if (!hasBytes(bytes, block_offset, kApfsObjectSubtypeOffset + kUint32Size)) {
        return false;
    }
    return (littleEndian32(bytes, block_offset + kApfsObjectTypeOffset) & kApfsObjectTypeMask) ==
           object_type;
}

struct ApfsSpaceManagerCandidate {
    qsizetype block_offset{0};
    uint64_t oid{0};
    uint32_t blockSize{0};
    uint32_t blocksPerChunk{0};
    uint32_t chunks_per_cib{0};
    uint64_t main_block_count{0};
    uint64_t chunkCount{0};
    uint32_t cib_count{0};
    uint64_t free_blocks{0};
    std::optional<uint64_t> freeBytes;
};

struct ApfsSpaceManagerContext {
    uint32_t container_block_size{0};
    uint64_t containerBlockCount{0};
};

QStringList apfsSpaceManagerWarnings(const ApfsSpaceManagerContext& context,
                                     const ApfsSpaceManagerCandidate& candidate) {
    QStringList warnings;
    appendWarningIf(&warnings,
                    candidate.blockSize != 0 && candidate.blockSize != context.container_block_size,
                    QStringLiteral("APFS space manager block size differs from container"));
    appendWarningIf(&warnings,
                    candidate.main_block_count == 0,
                    QStringLiteral("APFS space manager main block count is zero"));
    appendWarningIf(&warnings,
                    candidate.main_block_count > context.containerBlockCount,
                    QStringLiteral("APFS space manager main block count exceeds container"));
    appendWarningIf(&warnings,
                    candidate.blocksPerChunk == 0,
                    QStringLiteral("APFS space manager blocks-per-chunk is zero"));
    appendWarningIf(&warnings,
                    candidate.chunkCount == 0,
                    QStringLiteral("APFS space manager chunk count is zero"));
    if (candidate.blocksPerChunk != 0 && candidate.chunkCount != 0) {
        const auto coveredBlocks = checkedProduct(candidate.blocksPerChunk, candidate.chunkCount);
        appendWarningIf(&warnings,
                        !coveredBlocks.has_value() || candidate.main_block_count > *coveredBlocks,
                        QStringLiteral(
                            "APFS space manager chunk count does not cover main blocks"));
    }
    if (candidate.chunks_per_cib != 0 && candidate.cib_count != 0) {
        const auto covered_chunks = checkedProduct(candidate.chunks_per_cib, candidate.cib_count);
        appendWarningIf(&warnings,
                        !covered_chunks.has_value() || candidate.chunkCount > *covered_chunks,
                        QStringLiteral("APFS space manager CIB count does not cover chunks"));
    }
    appendWarningIf(&warnings,
                    candidate.free_blocks > candidate.main_block_count,
                    QStringLiteral("APFS space manager free blocks exceed main blocks"));
    appendWarningIf(&warnings,
                    !candidate.freeBytes.has_value(),
                    QStringLiteral("APFS space manager free byte count overflows"));
    return warnings;
}

void appendApfsSpaceManagerSuccess(PartitionFileSystemDetection* detection,
                                   const ApfsSpaceManagerContext& context,
                                   const ApfsSpaceManagerCandidate& candidate,
                                   uint64_t free_bytes) {
    detection->free_bytes = free_bytes;
    detection->details.append(
        QStringLiteral("APFS space manager block: %1")
            .arg(static_cast<qulonglong>(candidate.block_offset / context.container_block_size)));
    detection->details.append(QStringLiteral("APFS space manager OID: %1").arg(candidate.oid));
    detection->details.append(
        QStringLiteral("APFS space manager block size: %1")
            .arg(candidate.blockSize == 0 ? context.container_block_size : candidate.blockSize));
    detection->details.append(
        QStringLiteral("APFS space manager main blocks: %1").arg(candidate.main_block_count));
    detection->details.append(
        QStringLiteral("APFS space manager chunks: %1").arg(candidate.chunkCount));
    detection->details.append(
        QStringLiteral("APFS space manager CIBs: %1").arg(candidate.cib_count));
    detection->details.append(
        QStringLiteral("APFS space manager free blocks: %1").arg(candidate.free_blocks));
    detection->details.append(QStringLiteral("APFS free bytes: %1").arg(free_bytes));
}

std::optional<ApfsSpaceManagerCandidate> apfsSpaceManagerCandidateAt(const QByteArray& bytes,
                                                                     qsizetype block_offset,
                                                                     uint64_t expected_oid,
                                                                     uint32_t blockSize) {
    if (!apfsBlockHasObjectType(bytes, block_offset, kApfsObjectTypeSpaceman)) {
        return std::nullopt;
    }

    ApfsSpaceManagerCandidate candidate;
    candidate.block_offset = block_offset;
    candidate.oid = littleEndian64(bytes, block_offset + kApfsObjectOidOffset);
    if (expected_oid != 0 && candidate.oid != expected_oid) {
        return std::nullopt;
    }

    candidate.blockSize = littleEndian32(bytes, block_offset + kApfsSpacemanBlockSizeOffset);
    candidate.blocksPerChunk = littleEndian32(bytes,
                                              block_offset + kApfsSpacemanBlocksPerChunkOffset);
    candidate.chunks_per_cib = littleEndian32(bytes,
                                              block_offset + kApfsSpacemanChunksPerCibOffset);
    candidate.main_block_count = littleEndian64(
        bytes, block_offset + kApfsSpacemanMainDeviceOffset + kApfsSpacemanDeviceBlockCountOffset);
    candidate.chunkCount = littleEndian64(
        bytes, block_offset + kApfsSpacemanMainDeviceOffset + kApfsSpacemanDeviceChunkCountOffset);
    candidate.cib_count = littleEndian32(
        bytes, block_offset + kApfsSpacemanMainDeviceOffset + kApfsSpacemanDeviceCibCountOffset);
    candidate.free_blocks = littleEndian64(
        bytes, block_offset + kApfsSpacemanMainDeviceOffset + kApfsSpacemanDeviceFreeCountOffset);
    candidate.freeBytes = checkedProduct(blockSize, candidate.free_blocks);
    return candidate;
}

std::optional<ApfsSpaceManagerCandidate> findApfsSpaceManagerCandidate(const QByteArray& bytes,
                                                                       uint32_t blockSize) {
    const uint64_t expected_oid = littleEndian64(bytes, kApfsSpacemanOidOffset);
    const qsizetype step = static_cast<qsizetype>(blockSize);
    for (qsizetype block_offset = 0; block_offset + kApfsSpacemanMinimumBytes <= bytes.size();
         block_offset += step) {
        const auto candidate =
            apfsSpaceManagerCandidateAt(bytes, block_offset, expected_oid, blockSize);
        if (candidate.has_value()) {
            return candidate;
        }
    }
    return std::nullopt;
}

bool appendApfsSpaceManagerDetails(PartitionFileSystemDetection* detection,
                                   const QByteArray& bytes,
                                   uint32_t blockSize,
                                   uint64_t blockCount) {
    if ((detection == nullptr) || !apfsProbeBlockScanSupported(bytes, blockSize) ||
        blockCount == 0) {
        return false;
    }

    const auto candidate = findApfsSpaceManagerCandidate(bytes, blockSize);
    if (!candidate.has_value()) {
        return false;
    }

    const ApfsSpaceManagerContext context{.container_block_size = blockSize,
                                          .containerBlockCount = blockCount};
    const QStringList warnings = apfsSpaceManagerWarnings(context, *candidate);
    // A free byte count that overflows is one of the warnings.
    const std::optional<uint64_t> free_bytes = candidate->freeBytes;
    if (!warnings.isEmpty() || !free_bytes.has_value()) {
        detection->details.append(QStringLiteral("APFS space manager block %1 ignored")
                                      .arg(static_cast<qulonglong>(candidate->block_offset /
                                                                   context.container_block_size)));
        appendMetadataSanity(detection,
                             QStringLiteral("APFS space manager counters are usable"),
                             warnings);
        return false;
    }

    appendApfsSpaceManagerSuccess(detection, context, *candidate, *free_bytes);
    return true;
}

bool hasApfsSpaceManagerDetails(const PartitionFileSystemDetection& detection) {
    return std::ranges::any_of(detection.details, [](const QString& detail) {
        return detail.startsWith(QStringLiteral("APFS space manager block:"));
    });
}

std::optional<uint64_t> checkedSum(uint64_t left, uint64_t right) {
    if (left > std::numeric_limits<uint64_t>::max() - right) {
        return std::nullopt;
    }
    return left + right;
}

std::optional<uint64_t> apfsBlockByteOffset(uint64_t partitionOffsetBytes,
                                            uint64_t block_number,
                                            uint32_t blockSize) {
    const auto relative_offset = checkedProduct(block_number, blockSize);
    if (!relative_offset.has_value()) {
        return std::nullopt;
    }
    return checkedSum(partitionOffsetBytes, *relative_offset);
}

bool apfsBlockInsidePartition(uint64_t block_number,
                              uint32_t blockSize,
                              uint64_t partitionSizeBytes) {
    if (partitionSizeBytes == 0) {
        return true;
    }
    if (partitionSizeBytes < blockSize) {
        return false;
    }
    const auto block_offset = checkedProduct(block_number, blockSize);
    if (!block_offset.has_value()) {
        return false;
    }
    return *block_offset <= partitionSizeBytes - blockSize;
}

std::optional<QByteArray> readExactDeviceBytes(QIODevice* device,
                                               uint64_t absolute_offset,
                                               qsizetype byte_count,
                                               QString* errorMessage) {
    if ((device == nullptr) || !device->isOpen()) {
        setProbeError(errorMessage, QStringLiteral("Raw probe device is not open"));
        return std::nullopt;
    }
    if (byte_count < 0) {
        setProbeError(errorMessage, QStringLiteral("Raw probe byte count is invalid"));
        return std::nullopt;
    }
    if (absolute_offset > static_cast<uint64_t>(std::numeric_limits<qint64>::max())) {
        setProbeError(errorMessage, QStringLiteral("Raw probe seek offset is too large"));
        return std::nullopt;
    }
    if (!device->seek(static_cast<qint64>(absolute_offset))) {
        setProbeError(errorMessage,
                      QStringLiteral("Raw probe seek failed: %1").arg(device->errorString()));
        return std::nullopt;
    }

    QByteArray bytes = device->read(byte_count);
    if (bytes.size() == byte_count) {
        return bytes;
    }
    if (bytes.isEmpty() && device->errorString().isEmpty()) {
        setProbeError(errorMessage, QStringLiteral("Raw probe read returned no data"));
    } else {
        setProbeError(errorMessage,
                      QStringLiteral("Raw probe read returned %1 of %2 bytes: %3")
                          .arg(bytes.size())
                          .arg(byte_count)
                          .arg(device->errorString()));
    }
    return std::nullopt;
}

struct ApfsSupplementalReadContext {
    QIODevice* device{nullptr};
    uint64_t partitionOffsetBytes{0};
    uint64_t partitionSizeBytes{0};
    uint32_t blockSize{0};
    uint64_t blockCount{0};
    uint64_t expected_oid{0};
    ApfsCheckpointValues checkpoint;
};

struct ApfsSupplementalInput {
    const QByteArray* probe_bytes{nullptr};
    QIODevice* device{nullptr};
    uint64_t partitionOffsetBytes{0};
    uint64_t partitionSizeBytes{0};
};

std::optional<ApfsSpaceManagerCandidate> apfsSpaceManagerCandidateAtDeviceBlock(
    const ApfsSupplementalReadContext& context, uint64_t blockNumber, QString* errorMessage) {
    const auto absolute_offset =
        apfsBlockByteOffset(context.partitionOffsetBytes, blockNumber, context.blockSize);
    if (!absolute_offset.has_value()) {
        setProbeError(errorMessage, QStringLiteral("APFS checkpoint block offset overflow"));
        return std::nullopt;
    }

    const auto block_bytes = readExactDeviceBytes(
        context.device, *absolute_offset, static_cast<qsizetype>(context.blockSize), errorMessage);
    if (!block_bytes.has_value()) {
        return std::nullopt;
    }

    auto candidate =
        apfsSpaceManagerCandidateAt(*block_bytes, 0, context.expected_oid, context.blockSize);
    if (!candidate.has_value()) {
        return std::nullopt;
    }
    const auto relative_offset = checkedProduct(blockNumber, context.blockSize);
    if (!relative_offset.has_value() ||
        *relative_offset > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
        setProbeError(errorMessage, QStringLiteral("APFS checkpoint block offset is too large"));
        return std::nullopt;
    }
    candidate->block_offset = static_cast<qsizetype>(*relative_offset);
    return candidate;
}

std::optional<ApfsSupplementalReadContext> apfsSupplementalReadContext(
    const QByteArray& probeBytes,
    QIODevice* device,
    uint64_t partitionOffsetBytes,
    uint64_t partitionSizeBytes) {
    const uint32_t blockSize = littleEndian32(probeBytes, kApfsBlockSizeOffset);
    const uint64_t blockCount = littleEndian64(probeBytes, kApfsBlockCountOffset);
    if (blockSize < kMinimumApfsBlockSize || blockSize > kMaximumApfsBlockSize ||
        !isPowerOfTwo(blockSize) || blockCount == 0) {
        return std::nullopt;
    }

    const ApfsCheckpointValues checkpoint = apfsCheckpointValues(probeBytes);
    const uint64_t expected_oid = littleEndian64(probeBytes, kApfsSpacemanOidOffset);
    if (checkpoint.data_base == 0 || checkpoint.data_blocks == 0 || expected_oid == 0) {
        return std::nullopt;
    }

    return ApfsSupplementalReadContext{.device = device,
                                       .partitionOffsetBytes = partitionOffsetBytes,
                                       .partitionSizeBytes = partitionSizeBytes,
                                       .blockSize = blockSize,
                                       .blockCount = blockCount,
                                       .expected_oid = expected_oid,
                                       .checkpoint = checkpoint};
}

void setFirstSupplementalError(QString* target, const QString& error) {
    if ((target != nullptr) && target->isEmpty() && !error.isEmpty()) {
        *target = error;
    }
}

bool appendApfsSupplementalCandidate(PartitionFileSystemDetection* detection,
                                     const ApfsSupplementalReadContext& context,
                                     const ApfsSpaceManagerCandidate& candidate) {
    const ApfsSpaceManagerContext space_context{.container_block_size = context.blockSize,
                                                .containerBlockCount = context.blockCount};
    const QStringList warnings = apfsSpaceManagerWarnings(space_context, candidate);
    // A free byte count that overflows is one of the warnings.
    const std::optional<uint64_t> free_bytes = candidate.freeBytes;
    if (!warnings.isEmpty() || !free_bytes.has_value()) {
        detection->details.append(
            QStringLiteral("APFS supplemental space manager block %1 ignored")
                .arg(static_cast<qulonglong>(candidate.block_offset / context.blockSize)));
        appendMetadataSanity(detection,
                             QStringLiteral("APFS supplemental space manager counters are usable"),
                             warnings);
        return false;
    }

    detection->details.append(
        QStringLiteral("APFS space manager source: checkpoint data random read"));
    appendApfsSpaceManagerSuccess(detection, space_context, candidate, *free_bytes);
    return true;
}

bool scanApfsSupplementalSpaceManager(PartitionFileSystemDetection* detection,
                                      const ApfsSupplementalReadContext& context,
                                      QString* errorMessage) {
    const uint32_t scan_blocks = std::min<uint32_t>(context.checkpoint.data_blocks,
                                                    kApfsSupplementalCheckpointScanBlocks);
    for (uint32_t delta = 0; delta < scan_blocks; ++delta) {
        const auto block_number = checkedSum(context.checkpoint.data_base, delta);
        if (!block_number.has_value() || !apfsBlockInsidePartition(*block_number,
                                                                   context.blockSize,
                                                                   context.partitionSizeBytes)) {
            continue;
        }
        QString read_error;
        auto candidate =
            apfsSpaceManagerCandidateAtDeviceBlock(context, *block_number, &read_error);
        if (!candidate.has_value()) {
            setFirstSupplementalError(errorMessage, read_error);
            continue;
        }
        return appendApfsSupplementalCandidate(detection, context, *candidate);
    }

    return false;
}

bool appendApfsSupplementalSpaceManagerDetails(PartitionFileSystemDetection* detection,
                                               const ApfsSupplementalInput& input,
                                               QString* errorMessage) {
    if ((detection == nullptr) || (input.probe_bytes == nullptr) ||
        detection->file_system != QStringLiteral("APFS") ||
        hasApfsSpaceManagerDetails(*detection)) {
        return false;
    }

    const auto context = apfsSupplementalReadContext(
        *input.probe_bytes, input.device, input.partitionOffsetBytes, input.partitionSizeBytes);
    return context.has_value() ? scanApfsSupplementalSpaceManager(detection, *context, errorMessage)
                               : false;
}

bool apfsBlockIsBtreeObject(const QByteArray& bytes, qsizetype block_offset) {
    if (!hasBytes(bytes, block_offset, kApfsObjectSubtypeOffset + kUint32Size)) {
        return false;
    }
    const uint32_t type = littleEndian32(bytes, block_offset + kApfsObjectTypeOffset) &
                          kApfsObjectTypeMask;
    return type == kApfsObjectTypeBtreeRoot || type == kApfsObjectTypeBtreeNode;
}

QString apfsBlockReferenceLabel(qsizetype block_offset,
                                uint32_t blockSize,
                                const QString& field_label) {
    return QStringLiteral("object map block %1 %2")
        .arg(static_cast<qulonglong>(block_offset / blockSize))
        .arg(field_label);
}

void appendApfsReferenceFromBlockField(std::vector<ApfsObjectReference>* references,
                                       const QByteArray& bytes,
                                       qsizetype block_offset,
                                       qsizetype fieldOffset,
                                       const QString& label) {
    appendApfsObjectReference(references, label, littleEndian64(bytes, block_offset + fieldOffset));
}

void appendApfsVisibleObjectMapTreeReferences(std::vector<ApfsObjectReference>* references,
                                              const QByteArray& bytes,
                                              uint32_t blockSize) {
    if (!apfsProbeBlockScanSupported(bytes, blockSize)) {
        return;
    }

    const qsizetype step = static_cast<qsizetype>(blockSize);
    for (qsizetype block_offset = 0; block_offset + kApfsOmapMinimumBytes <= bytes.size();
         block_offset += step) {
        const uint64_t oid = littleEndian64(bytes, block_offset + kApfsObjectOidOffset);
        const QStringList labels = apfsLabelsForObjectOid(*references, oid);
        if (!apfsObjectMapLabels(labels) ||
            !apfsBlockHasObjectType(bytes, block_offset, kApfsObjectTypeObjectMap)) {
            continue;
        }
        appendApfsReferenceFromBlockField(
            references,
            bytes,
            block_offset,
            kApfsOmapTreeOidOffset,
            apfsBlockReferenceLabel(block_offset, blockSize, QStringLiteral("tree OID")));
        appendApfsReferenceFromBlockField(
            references,
            bytes,
            block_offset,
            kApfsOmapSnapshotTreeOidOffset,
            apfsBlockReferenceLabel(block_offset, blockSize, QStringLiteral("snapshot tree OID")));
    }
}

void appendApfsObjectMapDetailIfVisible(QStringList* object_map_summaries,
                                        const QByteArray& bytes,
                                        qsizetype block_offset,
                                        uint32_t blockSize,
                                        const QStringList& labels) {
    if (!apfsObjectMapLabels(labels) || object_map_summaries->size() >= kMaxApfsObjectMapDetails) {
        return;
    }
    const QString summary = apfsObjectMapDetailSummary(bytes, block_offset, blockSize, labels);
    if (!summary.isEmpty()) {
        object_map_summaries->append(summary);
    }
}

QStringList apfsBtreeNodeFlagNames(uint16_t flags) {
    QStringList names;
    if ((flags & kApfsBtreeNodeRootFlag) != 0) {
        names.append(QStringLiteral("root"));
    }
    if ((flags & kApfsBtreeNodeLeafFlag) != 0) {
        names.append(QStringLiteral("leaf"));
    }
    if ((flags & kApfsBtreeNodeFixedKvFlag) != 0) {
        names.append(QStringLiteral("fixed-kv"));
    }
    if ((flags & kApfsBtreeNodeHashedFlag) != 0) {
        names.append(QStringLiteral("hashed"));
    }
    if ((flags & kApfsBtreeNodeNoHeaderFlag) != 0) {
        names.append(QStringLiteral("no-header"));
    }
    if ((flags & kApfsBtreeNodeCheckKeyOffsetFlag) != 0) {
        names.append(QStringLiteral("check-key-offset"));
    }
    return names;
}

void appendApfsBtreeInfoIfRoot(QStringList* parts,
                               const QByteArray& bytes,
                               qsizetype block_offset,
                               uint32_t blockSize,
                               uint16_t node_flags) {
    if ((node_flags & kApfsBtreeNodeRootFlag) == 0 || blockSize < kApfsBtreeInfoSize) {
        return;
    }
    const qsizetype info_offset = block_offset + static_cast<qsizetype>(blockSize) -
                                  kApfsBtreeInfoSize;
    if (!hasBytes(bytes, info_offset, kApfsBtreeInfoSize)) {
        return;
    }

    parts->append(QStringLiteral("tree flags %1")
                      .arg(hex32(littleEndian32(bytes, info_offset + kApfsBtreeInfoFlagsOffset))));
    parts->append(QStringLiteral("tree node size %1")
                      .arg(littleEndian32(bytes, info_offset + kApfsBtreeInfoNodeSizeOffset)));
    parts->append(QStringLiteral("tree key size %1")
                      .arg(littleEndian32(bytes, info_offset + kApfsBtreeInfoKeySizeOffset)));
    parts->append(QStringLiteral("tree value size %1")
                      .arg(littleEndian32(bytes, info_offset + kApfsBtreeInfoValueSizeOffset)));
    parts->append(QStringLiteral("tree longest key %1")
                      .arg(littleEndian32(bytes, info_offset + kApfsBtreeInfoLongestKeyOffset)));
    parts->append(QStringLiteral("tree longest value %1")
                      .arg(littleEndian32(bytes, info_offset + kApfsBtreeInfoLongestValueOffset)));
    parts->append(QStringLiteral("tree key count %1")
                      .arg(littleEndian64(bytes, info_offset + kApfsBtreeInfoKeyCountOffset)));
    parts->append(QStringLiteral("tree node count %1")
                      .arg(littleEndian64(bytes, info_offset + kApfsBtreeInfoNodeCountOffset)));
}

QString apfsBtreeNodeDetailSummary(const QByteArray& bytes,
                                   qsizetype block_offset,
                                   uint32_t blockSize,
                                   const QStringList& labels) {
    if (!hasBytes(bytes, block_offset, kApfsBtreeNodeMinimumBytes)) {
        return {};
    }

    QStringList parts;
    const uint16_t node_flags = littleEndian16(bytes, block_offset + kApfsBtreeNodeFlagsOffset);
    const QStringList flag_names = apfsBtreeNodeFlagNames(node_flags);
    parts.append(QStringLiteral("APFS B-tree node detail block %1")
                     .arg(static_cast<qulonglong>(block_offset / blockSize)));
    parts.append(QStringLiteral("labels %1").arg(labels.join(QStringLiteral(" / "))));
    parts.append(
        QStringLiteral("OID %1").arg(littleEndian64(bytes, block_offset + kApfsObjectOidOffset)));
    parts.append(QStringLiteral("flags %1").arg(hex16(node_flags)));
    if (!flag_names.isEmpty()) {
        parts.append(QStringLiteral("flag names %1").arg(flag_names.join(QStringLiteral("/"))));
    }
    parts.append(QStringLiteral("level %1")
                     .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeLevelOffset)));
    parts.append(QStringLiteral("keys %1").arg(
        littleEndian32(bytes, block_offset + kApfsBtreeNodeKeyCountOffset)));
    parts.append(
        QStringLiteral("table space %1:%2")
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeTableSpaceOffsetOffset))
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeTableSpaceLengthOffset)));
    parts.append(
        QStringLiteral("free space %1:%2")
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeFreeSpaceOffsetOffset))
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeFreeSpaceLengthOffset)));
    parts.append(
        QStringLiteral("key free list %1:%2")
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeKeyFreeListOffsetOffset))
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeKeyFreeListLengthOffset)));
    parts.append(
        QStringLiteral("value free list %1:%2")
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeValueFreeListOffsetOffset))
            .arg(littleEndian16(bytes, block_offset + kApfsBtreeNodeValueFreeListLengthOffset)));
    appendApfsBtreeInfoIfRoot(&parts, bytes, block_offset, blockSize, node_flags);
    return parts.join(QStringLiteral(", "));
}

void appendApfsBtreeNodeDetails(PartitionFileSystemDetection* detection,
                                const QByteArray& bytes,
                                uint32_t blockSize,
                                const std::vector<ApfsObjectReference>& references) {
    if (references.empty() || !apfsProbeBlockScanSupported(bytes, blockSize)) {
        return;
    }

    QStringList summaries;
    const qsizetype step = static_cast<qsizetype>(blockSize);
    for (qsizetype block_offset = 0; block_offset + kApfsBtreeNodeMinimumBytes <= bytes.size();
         block_offset += step) {
        const uint64_t oid = littleEndian64(bytes, block_offset + kApfsObjectOidOffset);
        const QStringList labels = apfsLabelsForObjectOid(references, oid);
        if (labels.isEmpty() || !apfsBlockIsBtreeObject(bytes, block_offset)) {
            continue;
        }
        if (summaries.size() >= kMaxApfsBtreeNodeDetails) {
            break;
        }
        summaries.append(apfsBtreeNodeDetailSummary(bytes, block_offset, blockSize, labels));
    }
    if (!summaries.isEmpty()) {
        detection->details.append(
            QStringLiteral("APFS B-tree node details in probe window: %1").arg(summaries.size()));
        detection->details.append(summaries);
    }
}

void collectApfsReferencedObjectHeaderDetails(QStringList* summaries,
                                              QStringList* object_map_summaries,
                                              const QByteArray& bytes,
                                              uint32_t blockSize,
                                              const std::vector<ApfsObjectReference>& references) {
    const qsizetype step = static_cast<qsizetype>(blockSize);
    for (qsizetype block_offset = 0;
         block_offset + kApfsObjectSubtypeOffset + kUint32Size <= bytes.size();
         block_offset += step) {
        const uint64_t oid = littleEndian64(bytes, block_offset + kApfsObjectOidOffset);
        const QStringList labels = apfsLabelsForObjectOid(references, oid);
        if (!labels.isEmpty() && summaries->size() < kMaxApfsReferencedObjectHeaders) {
            summaries->append(
                apfsReferencedObjectHeaderSummary(bytes, block_offset, blockSize, labels, oid));
        }
        appendApfsObjectMapDetailIfVisible(
            object_map_summaries, bytes, block_offset, blockSize, labels);
    }
}

void appendApfsReferencedObjectHeaderDetails(PartitionFileSystemDetection* detection,
                                             const QByteArray& bytes,
                                             uint32_t blockSize,
                                             const std::vector<ApfsObjectReference>& references) {
    if (references.empty() || !apfsProbeBlockScanSupported(bytes, blockSize)) {
        return;
    }

    QStringList summaries;
    QStringList object_map_summaries;
    collectApfsReferencedObjectHeaderDetails(
        &summaries, &object_map_summaries, bytes, blockSize, references);
    if (summaries.isEmpty()) {
        return;
    }

    detection->details.append(
        QStringLiteral("APFS referenced object headers in probe window: %1").arg(summaries.size()));
    detection->details.append(summaries);
    if (!object_map_summaries.isEmpty()) {
        detection->details.append(QStringLiteral("APFS object map details in probe window: %1")
                                      .arg(object_map_summaries.size()));
        detection->details.append(object_map_summaries);
    }
}

void appendApfsCheckpointDetails(PartitionFileSystemDetection* detection,
                                 const ApfsCheckpointValues& checkpoint) {
    appendDetailIfNonZero(detection,
                          QStringLiteral("Checkpoint descriptor base block"),
                          checkpoint.descriptor_base);
    appendDetailIfNonZero(detection,
                          QStringLiteral("Checkpoint data base block"),
                          checkpoint.data_base);
    detection->details.append(
        QStringLiteral("Checkpoint descriptor next index: %1").arg(checkpoint.descriptor_next));
    detection->details.append(
        QStringLiteral("Checkpoint data next index: %1").arg(checkpoint.data_next));
    detection->details.append(
        QStringLiteral("Checkpoint descriptor start index: %1").arg(checkpoint.descriptor_index));
    detection->details.append(
        QStringLiteral("Checkpoint data start index: %1").arg(checkpoint.data_index));
    appendDetailIfNonZero(detection,
                          QStringLiteral("Checkpoint descriptor length"),
                          checkpoint.descriptor_length);
    appendDetailIfNonZero(detection,
                          QStringLiteral("Checkpoint data length"),
                          checkpoint.data_length);
}

void appendApfsObjectDetails(PartitionFileSystemDetection* detection,
                             const QByteArray& bytes,
                             uint32_t max_file_systems) {
    appendDetailIfNonZero(detection,
                          QStringLiteral("Space manager OID"),
                          littleEndian64(bytes, kApfsSpacemanOidOffset));
    appendDetailIfNonZero(detection,
                          QStringLiteral("Object map OID"),
                          littleEndian64(bytes, kApfsObjectMapOidOffset));
    appendDetailIfNonZero(detection,
                          QStringLiteral("Reaper OID"),
                          littleEndian64(bytes, kApfsReaperOidOffset));

    const QStringList volume_oids = apfsVolumeOids(bytes, max_file_systems);
    detection->details.append(QStringLiteral("Volume OID slots used: %1").arg(volume_oids.size()));
    if (!volume_oids.isEmpty()) {
        detection->details.append(
            QStringLiteral("Volume OIDs: %1").arg(volume_oids.join(QStringLiteral(", "))));
    }
}

QString apfsVolumeCandidateSummary(const QByteArray& bytes,
                                   qsizetype block_offset,
                                   uint32_t blockSize) {
    QStringList parts;
    parts.append(QStringLiteral("APFS volume candidate block %1")
                     .arg(static_cast<qulonglong>(block_offset / blockSize)));
    parts.append(QStringLiteral("index %1")
                     .arg(littleEndian32(bytes, block_offset + kApfsVolumeIndexOffset)));

    appendSummaryPartIfText(
        &parts,
        QStringLiteral("name"),
        fixedUtf8Field(bytes, block_offset + kApfsVolumeNameOffset, kApfsVolumeNameSize));
    appendSummaryPartIfText(&parts,
                            QStringLiteral("uuid"),
                            uuidField(bytes, block_offset + kApfsVolumeUuidOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("role"),
                               littleEndian16(bytes, block_offset + kApfsVolumeRoleOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("reserve blocks"),
                               littleEndian64(bytes,
                                              block_offset + kApfsVolumeReserveBlockCountOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("quota blocks"),
                               littleEndian64(bytes,
                                              block_offset + kApfsVolumeQuotaBlockCountOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("allocated blocks"),
                               littleEndian64(bytes,
                                              block_offset + kApfsVolumeAllocatedBlockCountOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("volume object map OID"),
                               littleEndian64(bytes, block_offset + kApfsVolumeObjectMapOidOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("root tree OID"),
                               littleEndian64(bytes, block_offset + kApfsVolumeRootTreeOidOffset));
    appendSummaryPartIfNonZero(&parts,
                               QStringLiteral("extentref tree OID"),
                               littleEndian64(bytes,
                                              block_offset + kApfsVolumeExtentrefTreeOidOffset));
    appendSummaryPartIfNonZero(
        &parts,
        QStringLiteral("snapshot metadata tree OID"),
        littleEndian64(bytes, block_offset + kApfsVolumeSnapshotMetadataTreeOidOffset));
    return parts.join(QStringLiteral(", "));
}

/// The program that made the volume at @p blockOffset (apfs_formatted_by), added to
/// @p formatters once.
void appendApfsVolumeFormatter(const QByteArray& bytes,
                               qsizetype block_offset,
                               QStringList* formatters) {
    const QString formatter = fixedUtf8Field(bytes,
                                             block_offset + kApfsVolumeFormattedByOffset,
                                             kApfsVolumeFormattedBySize);
    if (!formatter.isEmpty() && !formatters->contains(formatter)) {
        formatters->append(formatter);
    }
}

/// One "APFS volume formatted by: <name>" detail for each program that made a volume.
void appendApfsFormatterDetails(PartitionFileSystemDetection* detection,
                                const QStringList& formatters) {
    for (const QString& formatter : formatters) {
        detection->details.append(QStringLiteral("APFS volume formatted by: %1").arg(formatter));
    }
}

void appendApfsVolumeCandidateDetails(PartitionFileSystemDetection* detection,
                                      const QByteArray& bytes,
                                      uint32_t blockSize) {
    if (blockSize < kMinimumApfsBlockSize || blockSize > kMaximumApfsBlockSize ||
        !isPowerOfTwo(blockSize) || std::cmp_greater(blockSize, bytes.size())) {
        return;
    }

    const qsizetype step = static_cast<qsizetype>(blockSize);
    int candidate_count = 0;
    QStringList candidate_summaries;
    QStringList formatters;
    for (qsizetype block_offset = step; block_offset + kApfsVolumeMinimumBytes <= bytes.size();
         block_offset += step) {
        if (!matchesBytes(
                bytes, block_offset + kApfsVolumeMagicOffset, "APSB", kApfsVolumeMagicSize)) {
            continue;
        }
        ++candidate_count;
        if (candidate_summaries.size() < kMaxApfsVolumeCandidates) {
            candidate_summaries.append(apfsVolumeCandidateSummary(bytes, block_offset, blockSize));
        }
        appendApfsVolumeFormatter(bytes, block_offset, &formatters);
    }
    if (candidate_count == 0) {
        return;
    }

    detection->details.append(
        QStringLiteral("APFS volume superblock candidates in probe window: %1")
            .arg(candidate_count));
    detection->details.append(candidate_summaries);
    appendApfsFormatterDetails(detection, formatters);
    if (candidate_count > candidate_summaries.size()) {
        detection->details.append(
            QStringLiteral("APFS volume candidate output truncated after %1 entries")
                .arg(candidate_summaries.size()));
    }
}

std::optional<PartitionFileSystemDetection> detectApfsFamily(const QByteArray& bytes,
                                                             uint64_t partition_size_bytes) {
    if (!matchesBytes(bytes, kApfsMagicOffset, "NXSB", kApfsMagicSize)) {
        return std::nullopt;
    }

    PartitionFileSystemDetection detection{.file_system = QStringLiteral("APFS"),
                                           .source =
                                               PartitionFileSystemDetector::rawSignatureSource(),
                                           .details = {}};
    const uint32_t blockSize = littleEndian32(bytes, kApfsBlockSizeOffset);
    const uint64_t blockCount = littleEndian64(bytes, kApfsBlockCountOffset);
    const ApfsCheckpointValues checkpoint = apfsCheckpointValues(bytes);
    const uint32_t max_file_systems = littleEndian32(bytes, kApfsMaxFileSystemsOffset);
    appendApfsSizeDetails(&detection, blockSize, blockCount, partition_size_bytes);
    appendDetailIfText(&detection,
                       QStringLiteral("Container UUID"),
                       uuidField(bytes, kApfsUuidOffset));
    detection.details.append(
        QStringLiteral("Features: %1").arg(hex64(littleEndian64(bytes, kApfsFeaturesOffset))));
    detection.details.append(
        QStringLiteral("Read-only compatible features: %1")
            .arg(hex64(littleEndian64(bytes, kApfsReadOnlyCompatibleFeaturesOffset))));
    detection.details.append(
        QStringLiteral("Incompatible features: %1")
            .arg(hex64(littleEndian64(bytes, kApfsIncompatibleFeaturesOffset))));
    appendDetailIfNonZero(&detection,
                          QStringLiteral("Next object ID"),
                          littleEndian64(bytes, kApfsNextObjectIdOffset));
    appendDetailIfNonZero(&detection,
                          QStringLiteral("Next transaction ID"),
                          littleEndian64(bytes, kApfsNextTransactionIdOffset));
    appendDetailIfNonZero(&detection,
                          QStringLiteral("Checkpoint descriptor blocks"),
                          checkpoint.descriptor_blocks);
    appendDetailIfNonZero(&detection,
                          QStringLiteral("Checkpoint data blocks"),
                          checkpoint.data_blocks);
    appendApfsCheckpointDetails(&detection, checkpoint);
    appendApfsObjectDetails(&detection, bytes, max_file_systems);
    appendApfsSpaceManagerDetails(&detection, bytes, blockSize, blockCount);
    appendApfsVolumeCandidateDetails(&detection, bytes, blockSize);
    auto object_references = apfsObjectReferences(bytes, blockSize, max_file_systems);
    appendApfsVisibleObjectMapTreeReferences(&object_references, bytes, blockSize);
    appendApfsReferencedObjectHeaderDetails(&detection, bytes, blockSize, object_references);
    appendApfsBtreeNodeDetails(&detection, bytes, blockSize, object_references);
    appendDetailIfNonZero(&detection, QStringLiteral("Max file systems"), max_file_systems);
    appendMetadataSanity(&detection,
                         QStringLiteral("APFS container block geometry is internally consistent"),
                         apfsMetadataWarnings(blockSize, blockCount, checkpoint));
    return detection;
}

std::optional<PartitionFileSystemDetection> rawDetection(const QString& fileSystem) {
    if (fileSystem.isEmpty()) {
        return std::nullopt;
    }
    return PartitionFileSystemDetection{.file_system = fileSystem,
                                        .source = PartitionFileSystemDetector::rawSignatureSource(),
                                        .details = {}};
}

std::optional<PartitionFileSystemDetection> detectSwapFamily(const QByteArray& bytes,
                                                             uint64_t partitionSizeBytes) {
    const auto signature = swapSignatureInfo(bytes, partitionSizeBytes);
    if (!signature.has_value()) {
        return std::nullopt;
    }
    auto detection = rawDetection(QStringLiteral("Linux swap"));
    if (!detection.has_value()) {
        return std::nullopt;
    }
    detection->details.append(QStringLiteral("Signature: %1").arg(signature->signature));
    detection->details.append(QStringLiteral("Detected page size: %1").arg(signature->page_size));
    if (signature->signature != QStringLiteral("SWAPSPACE2")) {
        detection->details.append(
            QStringLiteral("Legacy swap signature does not expose modern label/UUID metadata"));
        return detection;
    }
    if (!hasBytes(bytes, kSwapInfoOffset, kSwapLabelOffset + kSwapLabelSize - kSwapInfoOffset)) {
        return detection;
    }

    const uint32_t version = littleEndian32(bytes, kSwapVersionOffset);
    const uint32_t lastPage = littleEndian32(bytes, kSwapLastPageOffset);
    const uint32_t bad_pages = littleEndian32(bytes, kSwapBadPagesOffset);
    detection->details.append(QStringLiteral("Header version: %1").arg(version));
    detection->details.append(QStringLiteral("Last page: %1").arg(lastPage));
    detection->details.append(QStringLiteral("Bad pages: %1").arg(bad_pages));
    appendDetailIfText(&*detection, QStringLiteral("UUID"), uuidField(bytes, kSwapUuidOffset));
    appendDetailIfText(&*detection,
                       QStringLiteral("Volume label"),
                       fixedAsciiField(bytes, kSwapLabelOffset, kSwapLabelSize));
    if (lastPage > 0) {
        const auto totalBytes = checkedProduct(static_cast<uint64_t>(lastPage) + 1ULL,
                                               static_cast<uint64_t>(signature->page_size));
        if (totalBytes.has_value()) {
            detection->total_bytes = *totalBytes;
            detection->details.append(QStringLiteral("Total swap bytes: %1").arg(*totalBytes));
        }
    }
    return detection;
}

void setProbeError(QString* errorMessage, const QString& message) {
    if (errorMessage != nullptr) {
        *errorMessage = message;
    }
}

bool validateProbeReadRequest(const QString& devicePath,
                              uint64_t partitionOffsetBytes,
                              QString* errorMessage) {
    if (devicePath.trimmed().isEmpty()) {
        setProbeError(errorMessage, QStringLiteral("Raw probe device path is empty"));
        return false;
    }
    if (partitionOffsetBytes > static_cast<uint64_t>(std::numeric_limits<qint64>::max())) {
        setProbeError(errorMessage, QStringLiteral("Raw probe partition offset is too large"));
        return false;
    }
    return true;
}

bool seekProbeDevice(QIODevice* device, uint64_t offsetBytes, QString* errorMessage) {
    if (device->seek(static_cast<qint64>(offsetBytes))) {
        return true;
    }
    setProbeError(errorMessage,
                  QStringLiteral("Raw probe seek failed: %1").arg(device->errorString()));
    return false;
}

std::optional<QByteArray> readProbeBytes(QIODevice* device,
                                         qsizetype read_limit,
                                         QString* errorMessage) {
    const QByteArray bytes = device->read(read_limit);
    if (!bytes.isEmpty()) {
        return bytes;
    }
    setProbeError(errorMessage,
                  QStringLiteral("Raw probe read failed: %1").arg(device->errorString()));
    return std::nullopt;
}

}  // namespace

qsizetype PartitionFileSystemDetector::maxProbeBytes() noexcept {
    return kMaxProbeBytes;
}

QString PartitionFileSystemDetector::rawSignatureSource() {
    return QStringLiteral("RawSignature");
}

QString PartitionFileSystemDetector::windowsVolumeSource() {
    return QStringLiteral("WindowsVolume");
}

QString PartitionFileSystemDetector::inferredProtectedSource() {
    return QStringLiteral("InferredProtected");
}

QString PartitionFileSystemDetector::sourceDisplayName(const QString& source) {
    if (source == rawSignatureSource()) {
        return QStringLiteral("read-only raw signature");
    }
    if (source == windowsVolumeSource()) {
        return QStringLiteral("Windows volume metadata");
    }
    if (source == inferredProtectedSource()) {
        return QStringLiteral("protected partition type");
    }
    return {};
}

std::optional<PartitionFileSystemDetection> PartitionFileSystemDetector::detectBytes(
    const QByteArray& bytes, uint64_t partition_size_bytes) {
    if (bytes.isEmpty()) {
        return std::nullopt;
    }

    if (const auto swap_detection = detectSwapFamily(bytes, partition_size_bytes);
        swap_detection.has_value()) {
        return swap_detection;
    }
    if (const QString windows_file_system = detectWindowsBootSectorFamily(bytes);
        !windows_file_system.isEmpty()) {
        return rawDetection(windows_file_system);
    }
    if (const auto xfs_detection = detectXfsFamily(bytes); xfs_detection.has_value()) {
        return xfs_detection;
    }
    if (const auto btrfs_detection = detectBtrfsFamily(bytes); btrfs_detection.has_value()) {
        return btrfs_detection;
    }
    if (const auto apfs_detection = detectApfsFamily(bytes, partition_size_bytes);
        apfs_detection.has_value()) {
        return apfs_detection;
    }
    if (const auto hfs_detection = detectHfsPlusFamily(bytes); hfs_detection.has_value()) {
        return hfs_detection;
    }
    if (const auto ext_detection = detectExtFamily(bytes); ext_detection.has_value()) {
        return ext_detection;
    }
    return std::nullopt;
}

qsizetype PartitionFileSystemDetector::probeReadLimit(uint64_t partition_size_bytes) noexcept {
    if (partition_size_bytes == 0) {
        return kMaxProbeBytes;
    }
    return std::min<qsizetype>(kMaxProbeBytes,
                               static_cast<qsizetype>(std::min<uint64_t>(
                                   partition_size_bytes,
                                   static_cast<uint64_t>(std::numeric_limits<qsizetype>::max()))));
}

std::optional<QByteArray> PartitionFileSystemDetector::readProbeBytesFromDevicePath(
    const QString& device_path,
    uint64_t partition_offset_bytes,
    uint64_t partition_size_bytes,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }
    if (!validateProbeReadRequest(device_path, partition_offset_bytes, error_message)) {
        return std::nullopt;
    }
    QString open_error;
    const auto device = openFileOrRawDeviceReadOnly(device_path, &open_error);
    if (!device) {
        setProbeError(error_message, QStringLiteral("Raw probe open failed: %1").arg(open_error));
        return std::nullopt;
    }
    if (!seekProbeDevice(device.get(), partition_offset_bytes, error_message)) {
        return std::nullopt;
    }

    return readProbeBytes(device.get(), probeReadLimit(partition_size_bytes), error_message);
}

std::optional<PartitionFileSystemDetection> PartitionFileSystemDetector::detectFromDevice(
    QIODevice* device,
    uint64_t partition_offset_bytes,
    uint64_t partition_size_bytes,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }
    if ((device == nullptr) || !device->isOpen()) {
        setProbeError(error_message, QStringLiteral("Raw probe device is not open"));
        return std::nullopt;
    }
    if (partition_offset_bytes > static_cast<uint64_t>(std::numeric_limits<qint64>::max())) {
        setProbeError(error_message, QStringLiteral("Raw probe partition offset is too large"));
        return std::nullopt;
    }
    if (!seekProbeDevice(device, partition_offset_bytes, error_message)) {
        return std::nullopt;
    }

    const auto bytes = readProbeBytes(device, probeReadLimit(partition_size_bytes), error_message);
    if (!bytes.has_value()) {
        return std::nullopt;
    }

    auto detection = detectBytes(*bytes, partition_size_bytes);
    if (!detection.has_value()) {
        setProbeError(error_message, QStringLiteral("No filesystem signature detected"));
        return std::nullopt;
    }
    const ApfsSupplementalInput supplemental_input{.probe_bytes = &*bytes,
                                                   .device = device,
                                                   .partitionOffsetBytes = partition_offset_bytes,
                                                   .partitionSizeBytes = partition_size_bytes};
    appendApfsSupplementalSpaceManagerDetails(&*detection, supplemental_input, error_message);
    if (error_message != nullptr) {
        error_message->clear();
    }
    return detection;
}

std::optional<PartitionFileSystemDetection> PartitionFileSystemDetector::detectFromDevicePath(
    const QString& device_path,
    uint64_t partition_offset_bytes,
    uint64_t partition_size_bytes,
    QString* error_message) {
    if (error_message != nullptr) {
        error_message->clear();
    }
    if (!validateProbeReadRequest(device_path, partition_offset_bytes, error_message)) {
        return std::nullopt;
    }
    QString open_error;
    const auto device = openFileOrRawDeviceReadOnly(device_path, &open_error);
    if (!device) {
        setProbeError(error_message, QStringLiteral("Raw probe open failed: %1").arg(open_error));
        return std::nullopt;
    }
    return detectFromDevice(
        device.get(), partition_offset_bytes, partition_size_bytes, error_message);
}

}  // namespace sak
