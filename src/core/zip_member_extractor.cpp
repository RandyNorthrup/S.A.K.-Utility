// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file zip_member_extractor.cpp
/// @brief Streaming single-member zip extraction (stored, deflate, ZIP64) with CRC-32 checks.

#include "sak/zip_member_extractor.h"

#include <QFile>

#include <algorithm>
#include <limits>

// next_in is a const pointer under ZLIB_CONST: inflate never writes its input.
#define ZLIB_CONST
#include <zlib.h>

namespace sak {

namespace {

// ============================================================================
// Zip format constants (PKWARE APPNOTE 6.3)
// ============================================================================

constexpr quint32 kEndOfCentralDirSignature = 0x06'05'4b'50;
constexpr quint32 kZip64LocatorSignature = 0x07'06'4b'50;
constexpr quint32 kZip64EndSignature = 0x06'06'4b'50;
constexpr quint32 kCentralEntrySignature = 0x02'01'4b'50;
constexpr quint32 kLocalHeaderSignature = 0x04'03'4b'50;
constexpr quint16 kZip64ExtraId = 0x0001;
constexpr quint16 kMethodStored = 0;
constexpr quint16 kMethodDeflate = 8;
constexpr quint16 kFlagEncrypted = 0x0001;
constexpr quint32 kSaturated32 = 0xFF'FF'FF'FF;
constexpr quint16 kSaturated16 = 0xFFFF;

constexpr qint64 kEndRecordBytes = 22;
constexpr qint64 kMaxCommentBytes = 0xFFFF;
constexpr qint64 kZip64LocatorBytes = 20;
constexpr qint64 kZip64EndRecordBytes = 56;
constexpr qint64 kCentralEntryFixedBytes = 46;
constexpr qint64 kLocalHeaderFixedBytes = 30;
constexpr qint64 kMaxCentralDirectoryBytes = 64LL * 1024 * 1024;
constexpr qint64 kChunkBytes = 4LL * 1024 * 1024;

// Field offsets within the records above.
constexpr qsizetype kEocdEntriesOffset = 10;
constexpr qsizetype kEocdSizeOffset = 12;
constexpr qsizetype kEocdOffsetOffset = 16;
constexpr qsizetype kLocatorEndOffset = 8;
constexpr qsizetype kZip64EndSizeOffset = 40;
constexpr qsizetype kZip64EndOffsetOffset = 48;
constexpr qsizetype kCentralFlagsOffset = 8;
constexpr qsizetype kCentralMethodOffset = 10;
constexpr qsizetype kCentralCrcOffset = 16;
constexpr qsizetype kCentralCompressedOffset = 20;
constexpr qsizetype kCentralUncompressedOffset = 24;
constexpr qsizetype kCentralNameLengthOffset = 28;
constexpr qsizetype kCentralExtraLengthOffset = 30;
constexpr qsizetype kCentralCommentLengthOffset = 32;
constexpr qsizetype kCentralLocalOffsetOffset = 42;
constexpr qsizetype kLocalNameLengthOffset = 26;
constexpr qsizetype kLocalExtraLengthOffset = 28;
constexpr qsizetype kExtraHeaderBytes = 4;
constexpr qsizetype kU64Bytes = 8;
constexpr int kRawDeflateWindowBits = -15;
constexpr unsigned kShift8 = 8;
constexpr unsigned kShift16 = 16;
constexpr unsigned kShift32 = 32;
constexpr qsizetype kSecondHalf16 = 2;
constexpr qsizetype kSecondHalf32 = 4;

quint16 le16(const QByteArray& data, qsizetype at) {
    return static_cast<quint16>(
        static_cast<quint32>(static_cast<quint8>(data.at(at))) |
        (static_cast<quint32>(static_cast<quint8>(data.at(at + 1))) << kShift8));
}

quint32 le32(const QByteArray& data, qsizetype at) {
    return static_cast<quint32>(le16(data, at)) |
           (static_cast<quint32>(le16(data, at + kSecondHalf16)) << kShift16);
}

quint64 le64(const QByteArray& data, qsizetype at) {
    return static_cast<quint64>(le32(data, at)) |
           (static_cast<quint64>(le32(data, at + kSecondHalf32)) << kShift32);
}

/// What the central directory says about the member.
struct MemberRecord {
    quint16 flags{0};
    quint16 method{0};
    quint32 crc{0};
    quint64 compressed{0};
    quint64 uncompressed{0};
    quint64 local_offset{0};
};

struct CentralDirectory {
    quint64 offset{0};
    quint64 size{0};
};

std::expected<QByteArray, QString> readAt(QFile& file, qint64 offset, qint64 length) {
    if (offset < 0 || length < 0 || offset + length > file.size() || !file.seek(offset)) {
        return std::unexpected(QStringLiteral("the archive is truncated"));
    }
    QByteArray data = file.read(length);
    if (data.size() != length) {
        return std::unexpected(QStringLiteral("the archive could not be read"));
    }
    return data;
}

std::expected<CentralDirectory, QString> locateZip64Directory(QFile& file, qint64 end_position);

/// Where the end-of-central-directory record starts in @p tail, the archive's last bytes; -1 when
/// there is none (the record may be followed by a comment, so it is searched for backwards).
qsizetype findEndRecord(const QByteArray& tail) {
    for (qsizetype at = tail.size() - kEndRecordBytes; at >= 0; --at) {
        if (le32(tail, at) == kEndOfCentralDirSignature) {
            return at;
        }
    }
    return -1;
}

/// The central directory's place, from the end record (and its ZIP64 twin when saturated).
std::expected<CentralDirectory, QString> locateCentralDirectory(QFile& file) {
    const qint64 tail_length = std::min(file.size(), kEndRecordBytes + kMaxCommentBytes);
    const auto tail = readAt(file, file.size() - tail_length, tail_length);
    if (!tail) {
        return std::unexpected(tail.error());
    }
    const qsizetype end = findEndRecord(*tail);
    if (end < 0) {
        return std::unexpected(QStringLiteral("the file is not a zip archive"));
    }
    CentralDirectory directory{
        .offset = le32(*tail, end + kEocdOffsetOffset),
        .size = le32(*tail, end + kEocdSizeOffset),
    };
    const bool saturated = le16(*tail, end + kEocdEntriesOffset) == kSaturated16 ||
                           directory.offset == kSaturated32 || directory.size == kSaturated32;
    if (!saturated) {
        return directory;
    }
    return locateZip64Directory(file, file.size() - tail_length + end);
}

/// A ZIP64 archive's central directory, through the locator just before the end record at
/// @p end_position.
std::expected<CentralDirectory, QString> locateZip64Directory(QFile& file, qint64 end_position) {
    const auto locator = readAt(file, end_position - kZip64LocatorBytes, kZip64LocatorBytes);
    if (!locator || le32(*locator, 0) != kZip64LocatorSignature) {
        return std::unexpected(QStringLiteral("the ZIP64 end record is missing"));
    }
    const auto record =
        readAt(file, static_cast<qint64>(le64(*locator, kLocatorEndOffset)), kZip64EndRecordBytes);
    if (!record || le32(*record, 0) != kZip64EndSignature) {
        return std::unexpected(QStringLiteral("the ZIP64 end record is damaged"));
    }
    return CentralDirectory{
        .offset = le64(*record, kZip64EndOffsetOffset),
        .size = le64(*record, kZip64EndSizeOffset),
    };
}

/// The 64-bit values a ZIP64 extra field carries for the fields saturated in the entry, in order.
void applyZip64Extra(const QByteArray& extra, MemberRecord& record) {
    for (qsizetype at = 0; at + kExtraHeaderBytes <= extra.size();) {
        const quint16 id = le16(extra, at);
        const quint16 length = le16(extra, at + kSecondHalf16);
        qsizetype field = at + kExtraHeaderBytes;
        const qsizetype end = field + length;
        if (id == kZip64ExtraId && end <= extra.size()) {
            for (quint64* value :
                 {&record.uncompressed, &record.compressed, &record.local_offset}) {
                if (*value == kSaturated32 && field + kU64Bytes <= end) {
                    *value = le64(extra, field);
                    field += kU64Bytes;
                }
            }
            return;
        }
        at = end;
    }
}

std::expected<MemberRecord, QString> findMember(QFile& file, const QString& member_name) {
    const auto directory = locateCentralDirectory(file);
    if (!directory) {
        return std::unexpected(directory.error());
    }
    if (directory->size > static_cast<quint64>(kMaxCentralDirectoryBytes)) {
        return std::unexpected(QStringLiteral("the archive's directory is implausibly large"));
    }
    const auto central =
        readAt(file, static_cast<qint64>(directory->offset), static_cast<qint64>(directory->size));
    if (!central) {
        return std::unexpected(central.error());
    }
    for (qsizetype at = 0; at + kCentralEntryFixedBytes <= central->size();) {
        if (le32(*central, at) != kCentralEntrySignature) {
            return std::unexpected(QStringLiteral("the archive's directory is damaged"));
        }
        const quint16 name_length = le16(*central, at + kCentralNameLengthOffset);
        const quint16 extra_length = le16(*central, at + kCentralExtraLengthOffset);
        const quint16 comment_length = le16(*central, at + kCentralCommentLengthOffset);
        const qsizetype name_at = at + kCentralEntryFixedBytes;
        if (name_at + name_length + extra_length > central->size()) {
            return std::unexpected(QStringLiteral("the archive's directory is damaged"));
        }
        const QString name = QString::fromUtf8(central->mid(name_at, name_length));
        if (name.compare(member_name, Qt::CaseInsensitive) == 0) {
            MemberRecord record{
                .flags = le16(*central, at + kCentralFlagsOffset),
                .method = le16(*central, at + kCentralMethodOffset),
                .crc = le32(*central, at + kCentralCrcOffset),
                .compressed = le32(*central, at + kCentralCompressedOffset),
                .uncompressed = le32(*central, at + kCentralUncompressedOffset),
                .local_offset = le32(*central, at + kCentralLocalOffsetOffset),
            };
            applyZip64Extra(central->mid(name_at + name_length, extra_length), record);
            return record;
        }
        at = name_at + name_length + extra_length + comment_length;
    }
    return std::unexpected(QStringLiteral("the archive has no %1").arg(member_name));
}

/// Where the member's data starts: after its local header, whose own lengths can differ.
std::expected<qint64, QString> dataOffset(QFile& file, const MemberRecord& record) {
    const auto header =
        readAt(file, static_cast<qint64>(record.local_offset), kLocalHeaderFixedBytes);
    if (!header || le32(*header, 0) != kLocalHeaderSignature) {
        return std::unexpected(QStringLiteral("the member's local header is damaged"));
    }
    return static_cast<qint64>(record.local_offset) + kLocalHeaderFixedBytes +
           le16(*header, kLocalNameLengthOffset) + le16(*header, kLocalExtraLengthOffset);
}

/// Copies or inflates the member's data into @p out, with a running CRC-32 and byte count.
class MemberStream {
public:
    MemberStream(QFile& out, const std::function<void(QByteArrayView)>& on_data)
        : m_out(out), m_on_data(on_data) {}
    ~MemberStream() {
        if (m_inflating) {
            inflateEnd(&m_zstream);
        }
    }
    MemberStream(const MemberStream&) = delete;
    MemberStream& operator=(const MemberStream&) = delete;
    MemberStream(MemberStream&&) = delete;
    MemberStream& operator=(MemberStream&&) = delete;

    [[nodiscard]] bool startInflate() {
        m_inflating = inflateInit2(&m_zstream, kRawDeflateWindowBits) == Z_OK;
        return m_inflating;
    }

    /// Feed one chunk of member data; false on a write or decode error.
    [[nodiscard]] bool feed(const QByteArray& chunk) {
        if (!m_inflating) {
            return deliver(chunk);
        }
        m_zstream.next_in = reinterpret_cast<const Bytef*>(chunk.constData());
        m_zstream.avail_in = static_cast<uInt>(chunk.size());
        QByteArray output(kChunkBytes, Qt::Uninitialized);
        while (m_zstream.avail_in > 0 && !m_finished) {
            m_zstream.next_out = reinterpret_cast<Bytef*>(output.data());
            m_zstream.avail_out = static_cast<uInt>(output.size());
            const int status = inflate(&m_zstream, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END) {
                return false;
            }
            m_finished = status == Z_STREAM_END;
            if (!deliver(
                    output.left(output.size() - static_cast<qsizetype>(m_zstream.avail_out)))) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool finished() const { return !m_inflating || m_finished; }
    [[nodiscard]] quint32 crc() const { return m_crc; }
    [[nodiscard]] quint64 bytes() const { return m_bytes; }

private:
    bool deliver(const QByteArray& data) {
        if (data.isEmpty()) {
            return true;
        }
        m_crc = static_cast<quint32>(crc32(m_crc,
                                           reinterpret_cast<const Bytef*>(data.constData()),
                                           static_cast<uInt>(data.size())));
        m_bytes += static_cast<quint64>(data.size());
        if (m_on_data) {
            m_on_data(data);
        }
        return m_out.write(data) == data.size();
    }

    QFile& m_out;
    const std::function<void(QByteArrayView)>& m_on_data;
    z_stream m_zstream{};
    bool m_inflating{false};
    bool m_finished{false};
    quint32 m_crc{0};
    quint64 m_bytes{0};
};

/// The member as it sits in the archive: its directory record and where its data starts.
struct MemberData {
    QFile* zip{nullptr};
    MemberRecord record;
    qint64 offset{0};
};

/// Did the stream produce exactly what the directory declared?
bool streamMatches(const MemberStream& stream, const MemberRecord& record) {
    return stream.finished() && stream.bytes() == record.uncompressed && stream.crc() == record.crc;
}

std::expected<qint64, QString> copyMember(const MemberData& member,
                                          QFile& out,
                                          const std::function<void(QByteArrayView)>& on_data,
                                          const std::function<bool()>& cancelled) {
    MemberStream stream(out, on_data);
    if (member.record.method == kMethodDeflate && !stream.startInflate()) {
        return std::unexpected(QStringLiteral("zlib could not start"));
    }
    if (!member.zip->seek(member.offset)) {
        return std::unexpected(QStringLiteral("the archive could not be read"));
    }
    quint64 remaining = member.record.compressed;
    while (remaining > 0) {
        if (cancelled && cancelled()) {
            return std::unexpected(QStringLiteral("cancelled"));
        }
        const QByteArray chunk = member.zip->read(
            static_cast<qint64>(std::min<quint64>(remaining, static_cast<quint64>(kChunkBytes))));
        if (chunk.isEmpty() || !stream.feed(chunk)) {
            return std::unexpected(QStringLiteral("the member could not be unpacked or written"));
        }
        remaining -= static_cast<quint64>(chunk.size());
    }
    if (!streamMatches(stream, member.record)) {
        return std::unexpected(
            QStringLiteral("the unpacked member fails its CRC-32 or size check"));
    }
    return static_cast<qint64>(stream.bytes());
}

/// Stored or deflated, not encrypted, and sizes that fit: what this extractor reads.
bool isUnpackable(const MemberRecord& record) {
    const bool method_known = record.method == kMethodStored || record.method == kMethodDeflate;
    const bool stored_consistent = record.method != kMethodStored ||
                                   record.compressed == record.uncompressed;
    return (record.flags & kFlagEncrypted) == 0 && method_known && stored_consistent &&
           record.uncompressed <= static_cast<quint64>(std::numeric_limits<qint64>::max());
}

}  // namespace

std::expected<qint64, QString> extractZipMember(const QString& zip_path,
                                                const QString& member_name,
                                                const QString& out_path,
                                                const std::function<void(QByteArrayView)>& on_data,
                                                const std::function<bool()>& cancelled) {
    QFile zip(zip_path);
    if (!zip.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("Could not open %1").arg(zip_path));
    }
    const auto record = findMember(zip, member_name);
    if (!record) {
        return std::unexpected(QStringLiteral("%1: %2").arg(zip_path, record.error()));
    }
    if (!isUnpackable(*record)) {
        return std::unexpected(QStringLiteral("%1: %2 is stored in a way this cannot unpack")
                                   .arg(zip_path, member_name));
    }
    const auto offset = dataOffset(zip, *record);
    if (!offset) {
        return std::unexpected(offset.error());
    }
    QFile out(out_path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return std::unexpected(QStringLiteral("Could not create %1").arg(out_path));
    }
    auto written = copyMember(
        MemberData{.zip = &zip, .record = *record, .offset = *offset}, out, on_data, cancelled);
    out.close();
    if (!written) {
        out.remove();
        return std::unexpected(QStringLiteral("%1: %2").arg(member_name, written.error()));
    }
    return written;
}

}  // namespace sak
