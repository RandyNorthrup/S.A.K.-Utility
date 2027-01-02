// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file partition_raw_device_io.cpp
/// @brief File/raw-device openers for Partition Manager parsers and certified writers.

#include "sak/partition_raw_device_io.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QIODevice>
#include <QRegularExpression>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <io.h>
#include <winioctl.h>

namespace sak {

namespace {

void setError(QString* errorMessage, const QString& value) {
    if (errorMessage != nullptr) {
        *errorMessage = value;
    }
}

QString win32ErrorMessage(DWORD error_code) {
    LPWSTR buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(flags,
                                        nullptr,
                                        error_code,
                                        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                        reinterpret_cast<LPWSTR>(&buffer),
                                        0,
                                        nullptr);
    QString message;
    if (length > 0 && buffer != nullptr) {
        message = QString::fromWCharArray(buffer, static_cast<int>(length)).trimmed();
    }
    if (buffer != nullptr) {
        LocalFree(buffer);
    }
    return message.isEmpty() ? QStringLiteral("Win32 error %1").arg(error_code) : message;
}

class WindowsRawDevice final : public QIODevice {
public:
    WindowsRawDevice(QString path, bool writable, bool takes_volume = false)
        : m_path(std::move(path)), m_writable(writable), m_takes_volume(writable && takes_volume) {}

    ~WindowsRawDevice() override { close(); }

    bool open(OpenMode mode) override {
        const bool wants_write = (mode & QIODevice::WriteOnly) != 0;
        if (wants_write && !m_writable) {
            setErrorString(QStringLiteral("Raw device helper is read-only"));
            return false;
        }
        const DWORD open_error = openHandle();
        if (m_handle == INVALID_HANDLE_VALUE) {
            setErrorString(m_takes_volume && open_error == ERROR_SHARING_VIOLATION
                               ? partitionInUseMessage(open_error)
                               : win32ErrorMessage(open_error));
            return false;
        }
        if (m_takes_volume && !takeVolume()) {
            CloseHandle(m_handle);
            m_handle = INVALID_HANDLE_VALUE;
            return false;
        }
        position_ = 0;
        return QIODevice::open(m_writable ? QIODevice::ReadWrite : QIODevice::ReadOnly);
    }

    void close() override {
        if (m_handle != INVALID_HANDLE_VALUE) {
            // Best-effort final flush on teardown; QIODevice::close() cannot report a
            // failure. Callers that must surface a durable-flush failure call
            // syncToDevice() (via flushDeviceBuffers) BEFORE close while the handle lives.
            if (m_writable) {
                FlushFileBuffers(m_handle);
            }
            CloseHandle(m_handle);
            m_handle = INVALID_HANDLE_VALUE;
        }
        position_ = 0;
        QIODevice::close();
    }

    // Flush written blocks to durable storage, returning false (with the Win32 error
    // recorded) when FlushFileBuffers fails, so a caller never reports a durable write it
    // could not flush. A read-only or closed device has nothing to flush and succeeds.
    [[nodiscard]] bool syncToDevice() {
        if (m_handle == INVALID_HANDLE_VALUE || !m_writable) {
            return true;
        }
        if (FlushFileBuffers(m_handle) == 0) {
            const DWORD error = GetLastError();
            // Once this handle has dismounted it, a FAT or exFAT partition answers a flush with
            // "The device is not ready" (ERROR_NOT_READY). That one answer, only on a partition
            // this handle took and dismounted, is accepted only when every block written since
            // the last flush reads back exactly as written: a write that did not reach the
            // device fails here instead of passing as a tolerated flush. Any other error fails.
            if (m_takes_volume && error == ERROR_NOT_READY) {
                return verifyWrittenBlocks();
            }
            setErrorString(win32ErrorMessage(error));
            return false;
        }
        m_written_blocks.clear();
        return true;
    }

    [[nodiscard]] bool isSequential() const override { return false; }

    [[nodiscard]] qint64 pos() const override { return position_; }

    bool seek(qint64 pos) override {
        if (m_handle == INVALID_HANDLE_VALUE || pos < 0) {
            return false;
        }
        LARGE_INTEGER target{};
        target.QuadPart = pos;
        if (SetFilePointerEx(m_handle, target, nullptr, FILE_BEGIN) == 0) {
            // A volume handle refuses a position off a sector boundary, read-only or not. The
            // aligned start is set instead and readUnaligned/writeUnaligned cut out the bytes.
            if ((pos % kRawAlignment) == 0) {
                setErrorString(win32ErrorMessage(GetLastError()));
                return false;
            }
            target.QuadPart = alignedStartFor(pos);
            if (SetFilePointerEx(m_handle, target, nullptr, FILE_BEGIN) == 0) {
                setErrorString(win32ErrorMessage(GetLastError()));
                return false;
            }
            setErrorString(QString());
        }
        QIODevice::seek(pos);
        position_ = pos;
        return true;
    }

    [[nodiscard]] qint64 size() const override {
        if (m_handle == INVALID_HANDLE_VALUE) {
            return -1;
        }
        LARGE_INTEGER fileSize{};
        if (GetFileSizeEx(m_handle, &fileSize) != 0) {
            return fileSize.QuadPart;
        }
        // A physical-drive / partition / volume handle rejects GetFileSizeEx; ask the
        // device for its true length so a caller can fail closed on an oversized request
        // instead of treating an unknown size as sufficient.
        return rawDeviceLength();
    }

protected:
    qint64 readData(char* data, qint64 maxSize) override {
        if (m_handle == INVALID_HANDLE_VALUE || (data == nullptr) || maxSize < 0) {
            return -1;
        }
        if (maxSize == 0) {
            return 0;
        }

        return isAlignedRawRequest(maxSize) ? readAligned(data, maxSize)
                                            : readUnaligned(data, maxSize);
    }

    qint64 writeData(const char* data, qint64 maxSize) override {
        if (!m_writable) {
            setErrorString(QStringLiteral("Raw device helper is read-only"));
            return -1;
        }
        if (m_handle == INVALID_HANDLE_VALUE || (data == nullptr) || maxSize < 0) {
            return -1;
        }
        if (maxSize == 0) {
            return 0;
        }

        return isAlignedRawRequest(maxSize) ? writeAligned(data, maxSize)
                                            : writeUnaligned(data, maxSize);
    }

private:
    static constexpr qint64 kRawAlignment = 4096;
    // The largest alignment-multiple byte count that still fits in a DWORD. A raw
    // volume ReadFile/WriteFile count must be an alignment multiple, and DWORD_MAX
    // itself is not one, so every clamped request is rounded down to this bound and a
    // larger transfer is satisfied as a short read/write that QIODevice loops over.
    static constexpr qint64 kMaxAlignedRequest =
        (static_cast<qint64>(std::numeric_limits<DWORD>::max()) / kRawAlignment) * kRawAlignment;

    // The device's true byte length via IOCTL_DISK_GET_LENGTH_INFO (works on both disk and
    // volume/partition handles), or -1 if it cannot be determined -- callers fail closed on -1.
    [[nodiscard]] qint64 rawDeviceLength() const {
        GET_LENGTH_INFORMATION info{};
        DWORD returned = 0;
        if (DeviceIoControl(m_handle,
                            IOCTL_DISK_GET_LENGTH_INFO,
                            nullptr,
                            0,
                            &info,
                            sizeof(info),
                            &returned,
                            nullptr) != 0) {
            return info.Length.QuadPart;
        }
        return -1;
    }

    [[nodiscard]] bool isAlignedRawRequest(qint64 maxSize) const {
        const qint64 prefix_bytes = position_ - alignedStart();
        return prefix_bytes == 0 && (maxSize % kRawAlignment) == 0;
    }

    [[nodiscard]] qint64 alignedStart() const { return alignedStartFor(position_); }

    [[nodiscard]] static qint64 alignedStartFor(qint64 position) {
        return (position / kRawAlignment) * kRawAlignment;
    }

    [[nodiscard]] qint64 readAligned(char* data, qint64 maxSize) {
        const DWORD bytes_requested = clampedDword(maxSize);
        DWORD bytes_read = 0;
        if (ReadFile(m_handle, data, bytes_requested, &bytes_read, nullptr) == 0) {
            setErrorString(win32ErrorMessage(GetLastError()));
            return -1;
        }
        position_ += static_cast<qint64>(bytes_read);
        return static_cast<qint64>(bytes_read);
    }

    [[nodiscard]] qint64 readUnaligned(char* data, qint64 maxSize) {
        const qint64 start = alignedStart();
        const qint64 prefixBytes = position_ - start;
        // Bound the request before adding prefixBytes so prefix + span can never overflow
        // qint64 (an absurd maxSize would wrap negative in alignedReadSize). A larger read is
        // satisfied as a short read the caller loops over; the single scratch ReadFile is
        // already capped to kMaxAlignedRequest via clampedDword.
        const qint64 span = std::min<qint64>(maxSize, kMaxAlignedRequest);
        const qint64 aligned_bytes = alignedReadSize(prefixBytes + span);
        const DWORD bytes_requested = clampedDword(aligned_bytes);
        if (!seekHandle(start)) {
            return -1;
        }

        std::vector<char> scratch(bytes_requested);
        DWORD bytesRead = 0;
        if (ReadFile(m_handle, scratch.data(), bytes_requested, &bytesRead, nullptr) == 0) {
            setErrorString(win32ErrorMessage(GetLastError()));
            return -1;
        }
        if (std::cmp_less_equal(bytesRead, prefixBytes)) {
            return 0;
        }

        const qint64 copied = std::min<qint64>(span, static_cast<qint64>(bytesRead) - prefixBytes);
        std::copy_n(scratch.data() + prefixBytes, copied, data);
        position_ += copied;
        return copied;
    }

    [[nodiscard]] static qint64 alignedReadSize(qint64 wanted_bytes) {
        return ((wanted_bytes + kRawAlignment - 1) / kRawAlignment) * kRawAlignment;
    }

    [[nodiscard]] static DWORD clampedDword(qint64 size) {
        return static_cast<DWORD>(std::min<qint64>(size, kMaxAlignedRequest));
    }

    [[nodiscard]] bool seekHandle(qint64 offset) {
        LARGE_INTEGER target{};
        target.QuadPart = offset;
        if (SetFilePointerEx(m_handle, target, nullptr, FILE_BEGIN) != 0) {
            return true;
        }
        setErrorString(win32ErrorMessage(GetLastError()));
        return false;
    }

    [[nodiscard]] qint64 writeAligned(const char* data, qint64 maxSize) {
        const DWORD bytes_requested = clampedDword(maxSize);
        DWORD bytes_written = 0;
        recordWrittenBlocks(position_, data, bytes_requested);
        if (WriteFile(m_handle, data, bytes_requested, &bytes_written, nullptr) == 0) {
            setErrorString(win32ErrorMessage(GetLastError()));
            return -1;
        }
        if (bytes_written != bytes_requested) {
            // Windows reports success for a write that runs past the end of what the handle
            // reaches; say so instead of leaving the caller an empty error ("Unknown error").
            setErrorString(QStringLiteral("Windows wrote only %1 of %2 bytes at offset %3: the "
                                          "rest is past the end of the partition as this handle "
                                          "sees it")
                               .arg(bytes_written)
                               .arg(bytes_requested)
                               .arg(position_));
        }
        position_ += static_cast<qint64>(bytes_written);
        return static_cast<qint64>(bytes_written);
    }

    // Windows mounts the file system it recognizes (NTFS, FAT32, exFAT) on a partition as soon
    // as it is opened, drive letter or not. Through that file system's handle the partition's
    // last sectors are out of reach (a write there comes back short), and the file system can
    // still write its own metadata over what this handle writes. So a writable partition handle
    // takes the volume first: whole-partition (extended DASD) access, the lock, which Windows
    // refuses while anything else has the partition open, and a dismount, so the file system
    // lets go now and Windows mounts whatever is there afresh once the handle closes. A volume
    // with no file system Windows knows (RAW: HFS+, APFS, ext4) takes the same lock.
    [[nodiscard]] static QString partitionInUseMessage(DWORD error) {
        return QStringLiteral(
                   "The partition is in use, so Windows will not hand it over: close "
                   "File Explorer windows and programs using it, then try again (%1)")
            .arg(win32ErrorMessage(error));
    }

    /// Opens m_handle for m_path; returns the error when it could not.
    [[nodiscard]] DWORD openHandle() {
        const DWORD desired_access = m_writable ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ;
        // A writable commit takes the device with write access UNshared so a concurrent
        // third-party writer cannot open it for writing and corrupt an APFS/HFS commit
        // mid-flight; readers are still permitted. A read-only opener shares fully. The
        // app's own post-commit read-back opens only after the write handle is closed, so
        // the tighter share mode never blocks it.
        const DWORD share_mode = m_writable ? FILE_SHARE_READ
                                            : (FILE_SHARE_READ | FILE_SHARE_WRITE);
        // A partition taken for writing is written through to the device. Windows or the
        // antivirus often holds a partition it has just mounted or formatted for a moment, so a
        // sharing violation there is tried again, as the lock is.
        const DWORD flags = m_takes_volume ? FILE_FLAG_WRITE_THROUGH : FILE_ATTRIBUTE_NORMAL;
        DWORD open_error = ERROR_SUCCESS;
        for (int attempt = 0; attempt < kVolumeLockAttempts; ++attempt) {
            if (attempt > 0) {
                Sleep(kVolumeLockRetryMs);
            }
            m_handle = CreateFileW(reinterpret_cast<LPCWSTR>(m_path.utf16()),
                                   desired_access,
                                   share_mode,
                                   nullptr,
                                   OPEN_EXISTING,
                                   flags,
                                   nullptr);
            open_error = m_handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
            if (!m_takes_volume || open_error != ERROR_SHARING_VIOLATION) {
                break;
            }
        }
        return open_error;
    }

    [[nodiscard]] bool takeVolume() {
        DWORD returned = 0;
        // Best effort: RAW may decline it, and needs no extension. A short write still fails.
        (void)DeviceIoControl(
            m_handle, FSCTL_ALLOW_EXTENDED_DASD_IO, nullptr, 0, nullptr, 0, &returned, nullptr);
        bool locked = false;
        DWORD lock_error = ERROR_SUCCESS;
        for (int attempt = 0; attempt < kVolumeLockAttempts && !locked; ++attempt) {
            if (attempt > 0) {
                Sleep(kVolumeLockRetryMs);
            }
            locked = DeviceIoControl(
                         m_handle, FSCTL_LOCK_VOLUME, nullptr, 0, nullptr, 0, &returned, nullptr) !=
                     0;
            lock_error = locked ? ERROR_SUCCESS : GetLastError();
        }
        if (!locked) {
            setErrorString(partitionInUseMessage(lock_error));
            return false;
        }
        if (DeviceIoControl(
                m_handle, FSCTL_DISMOUNT_VOLUME, nullptr, 0, nullptr, 0, &returned, nullptr) == 0) {
            setErrorString(QStringLiteral("Windows would not let go of the partition's file "
                                          "system: %1")
                               .arg(win32ErrorMessage(GetLastError())));
            return false;
        }
        return true;
    }

    [[nodiscard]] qint64 writeUnaligned(const char* data, qint64 maxSize) {
        const qint64 start = alignedStart();
        const qint64 prefix_bytes = position_ - start;
        // The scratch buffer is read/written in one ReadFile/WriteFile whose byte count
        // must fit in a DWORD and be an alignment multiple (kMaxAlignedRequest). Cap the
        // payload so prefix + payload never rounds past it; a larger request returns a
        // short write and QIODevice::write() loops for the remainder. Without this cap a
        // clamped scratch would be smaller than prefix + maxSize and std::copy_n below
        // would write past the buffer (heap overflow).
        const qint64 payload = std::min<qint64>(maxSize, kMaxAlignedRequest - prefix_bytes);
        if (payload <= 0) {
            setErrorString(QStringLiteral("Raw device unaligned write prefix exceeds request cap"));
            return -1;
        }
        const qint64 aligned_bytes = alignedReadSize(prefix_bytes + payload);
        const auto bytes_requested = static_cast<DWORD>(aligned_bytes);
        if (!seekHandle(start)) {
            return -1;
        }

        std::vector<char> scratch(bytes_requested);
        DWORD bytes_read = 0;
        if (ReadFile(m_handle, scratch.data(), bytes_requested, &bytes_read, nullptr) == 0) {
            setErrorString(win32ErrorMessage(GetLastError()));
            return -1;
        }
        if (bytes_read != bytes_requested) {
            setErrorString(QStringLiteral("Raw device short read before unaligned write"));
            return -1;
        }
        std::copy_n(data, payload, scratch.data() + prefix_bytes);
        if (!seekHandle(start)) {
            return -1;
        }

        DWORD bytes_written = 0;
        recordWrittenBlocks(start, scratch.data(), bytes_requested);
        if (WriteFile(m_handle, scratch.data(), bytes_requested, &bytes_written, nullptr) == 0) {
            setErrorString(win32ErrorMessage(GetLastError()));
            return -1;
        }
        if (bytes_written != bytes_requested) {
            setErrorString(QStringLiteral("Raw device short unaligned write"));
            return -1;
        }
        position_ += payload;
        return payload;
    }

    // What each whole block written since the last flush should hold (SHA-256), for the
    // read-back a tolerated flush needs. Writes reach here block-aligned (the unaligned path
    // writes the whole blocks it read and patched); a later write of a block replaces its entry.
    void recordWrittenBlocks(qint64 offset, const char* data, DWORD bytes) {
        if (!m_takes_volume || (offset % kRawAlignment) != 0) {
            return;
        }
        constexpr auto kBlockBytes = static_cast<DWORD>(kRawAlignment);
        for (DWORD done = 0; done + kBlockBytes <= bytes; done += kBlockBytes) {
            m_written_blocks[(offset + done) / kRawAlignment] = QCryptographicHash::hash(
                QByteArrayView(data + done, kRawAlignment), QCryptographicHash::Sha256);
        }
    }

    [[nodiscard]] bool verifyWrittenBlocks() {
        std::vector<char> block(static_cast<size_t>(kRawAlignment));
        for (const auto& [index, expected] : m_written_blocks) {
            DWORD bytes_read = 0;
            if (!seekHandle(index * kRawAlignment) ||
                ReadFile(m_handle,
                         block.data(),
                         static_cast<DWORD>(kRawAlignment),
                         &bytes_read,
                         nullptr) == 0 ||
                bytes_read != static_cast<DWORD>(kRawAlignment) ||
                QCryptographicHash::hash(QByteArrayView(block.data(), kRawAlignment),
                                         QCryptographicHash::Sha256) != expected) {
                setErrorString(QStringLiteral("The partition did not flush, and the block at "
                                              "offset %1 does not read back as written")
                                   .arg(index * kRawAlignment));
                return false;
            }
        }
        m_written_blocks.clear();
        return seekHandle(position_);
    }

    // Ten seconds in all: a FAT32 volume refused the lock for about three seconds after a file
    // on it was closed (testpc1, 2026-11-11), longer than the two seconds tried before.
    static constexpr int kVolumeLockAttempts = 50;
    static constexpr DWORD kVolumeLockRetryMs = 200;
    std::map<qint64, QByteArray> m_written_blocks;

    QString m_path;
    bool m_writable{false};
    bool m_takes_volume{false};
    HANDLE m_handle{INVALID_HANDLE_VALUE};
    qint64 position_{0};
};

}  // namespace

namespace {

// Copy a byte range from src to dst in chunks. Sparse mode calls this only for allocated
// ranges; dense mode calls it for the whole source. Returns false on any short read/write.
bool copyHandleRange(HANDLE src, HANDLE dst, qint64 offset, qint64 length) {
    constexpr DWORD kChunk = 4u * 1024u * 1024u;
    std::vector<char> buffer(kChunk);
    qint64 remaining = length;
    qint64 position = offset;
    while (remaining > 0) {
        LARGE_INTEGER seek{};
        seek.QuadPart = position;
        if ((SetFilePointerEx(src, seek, nullptr, FILE_BEGIN) == 0) ||
            (SetFilePointerEx(dst, seek, nullptr, FILE_BEGIN) == 0)) {
            return false;
        }
        const DWORD want =
            static_cast<DWORD>(std::min<qint64>(remaining, static_cast<qint64>(kChunk)));
        DWORD got = 0;
        if (ReadFile(src, buffer.data(), want, &got, nullptr) == 0) {
            return false;
        }
        if (got == 0) {
            SetLastError(ERROR_HANDLE_EOF);
            return false;
        }
        DWORD wrote = 0;
        if (WriteFile(dst, buffer.data(), got, &wrote, nullptr) == 0) {
            return false;
        }
        if (wrote != got) {
            SetLastError(ERROR_WRITE_FAULT);
            return false;
        }
        position += got;
        remaining -= got;
    }
    return true;
}

enum class ImageCopyMode : std::uint8_t {
    Sparse,
    Dense,
};

std::optional<ImageCopyMode> chooseImageCopyMode(
    HANDLE src, HANDLE dst, const QString& destination, qint64 size, QString* errorMessage) {
    DWORD source_flags = 0;
    DWORD destination_flags = 0;
    if ((GetVolumeInformationByHandleW(
             src, nullptr, 0, nullptr, nullptr, &source_flags, nullptr, 0) == 0) ||
        (GetVolumeInformationByHandleW(
             dst, nullptr, 0, nullptr, nullptr, &destination_flags, nullptr, 0) == 0)) {
        setError(errorMessage,
                 QStringLiteral("Unable to inspect image-copy volume: %1")
                     .arg(win32ErrorMessage(GetLastError())));
        return std::nullopt;
    }
    if ((source_flags & FILE_SUPPORTS_SPARSE_FILES) != 0 &&
        (destination_flags & FILE_SUPPORTS_SPARSE_FILES) != 0) {
        DWORD returned = 0;
        if (DeviceIoControl(dst, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) ==
            0) {
            setError(errorMessage,
                     QStringLiteral("Unable to mark image-copy destination sparse: %1")
                         .arg(win32ErrorMessage(GetLastError())));
            return std::nullopt;
        }
        return ImageCopyMode::Sparse;
    }
    const QString destination_directory =
        QDir::toNativeSeparators(QFileInfo(destination).absolutePath());
    ULARGE_INTEGER available{};
    if (GetDiskFreeSpaceExW(reinterpret_cast<LPCWSTR>(destination_directory.utf16()),
                            &available,
                            nullptr,
                            nullptr) == 0) {
        setError(errorMessage,
                 QStringLiteral("Unable to inspect dense image-copy capacity: %1")
                     .arg(win32ErrorMessage(GetLastError())));
        return std::nullopt;
    }
    if (size < 0 || std::cmp_greater(size, available.QuadPart)) {
        setError(errorMessage,
                 QStringLiteral("Dense image copy requires %1 bytes but only %2 bytes are "
                                "available on the destination volume")
                     .arg(size)
                     .arg(available.QuadPart));
        return std::nullopt;
    }
    return ImageCopyMode::Dense;
}

bool copyAllocatedRanges(HANDLE src, HANDLE dst, qint64 size) {
    FILE_ALLOCATED_RANGE_BUFFER query{};
    query.FileOffset.QuadPart = 0;
    query.Length.QuadPart = size;
    constexpr int kInitialAllocatedRangeCount = 1024;
    std::vector<FILE_ALLOCATED_RANGE_BUFFER> ranges(kInitialAllocatedRangeCount);
    qint64 scan_start = 0;
    while (scan_start < size) {
        query.FileOffset.QuadPart = scan_start;
        query.Length.QuadPart = size - scan_start;
        DWORD returned = 0;
        const BOOL ok = DeviceIoControl(src,
                                        FSCTL_QUERY_ALLOCATED_RANGES,
                                        &query,
                                        sizeof(query),
                                        ranges.data(),
                                        static_cast<DWORD>(ranges.size() * sizeof(ranges[0])),
                                        &returned,
                                        nullptr);
        const DWORD error = GetLastError();
        if ((ok == 0) && error != ERROR_MORE_DATA) {
            return false;
        }
        const size_t count = returned / sizeof(FILE_ALLOCATED_RANGE_BUFFER);
        if (count == 0) {
            break;
        }
        for (size_t i = 0; i < count; ++i) {
            if (!copyHandleRange(
                    src, dst, ranges[i].FileOffset.QuadPart, ranges[i].Length.QuadPart)) {
                return false;
            }
        }
        const auto& last = ranges[count - 1];
        scan_start = last.FileOffset.QuadPart + last.Length.QuadPart;
        if (ok != 0) {
            break;
        }
    }
    return true;
}

bool copyImageContent(HANDLE src, HANDLE dst, qint64 size, ImageCopyMode mode) {
    LARGE_INTEGER end{};
    end.QuadPart = size;
    if (mode == ImageCopyMode::Sparse) {
        return (SetFilePointerEx(dst, end, nullptr, FILE_BEGIN) != 0) && (SetEndOfFile(dst) != 0) &&
               copyAllocatedRanges(src, dst, size);
    }
    return copyHandleRange(src, dst, 0, size) &&
           (SetFilePointerEx(dst, end, nullptr, FILE_BEGIN) != 0) && (SetEndOfFile(dst) != 0);
}

void disposeFailedImageCopy(HANDLE dst, QString* errorMessage) {
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile = TRUE;
    if (SetFileInformationByHandle(dst, FileDispositionInfo, &disposition, sizeof(disposition)) !=
        0) {
        return;
    }
    const QString cleanup_error = win32ErrorMessage(GetLastError());
    const QString copy_error = errorMessage == nullptr ? QStringLiteral("Image copy failed")
                                                       : *errorMessage;
    setError(errorMessage,
             QStringLiteral("%1; partial destination could not be disposed: %2")
                 .arg(copy_error, cleanup_error));
}

bool copyFileSparseWindows(const QString& source,
                           const QString& destination,
                           QString* errorMessage) {
    const HANDLE src = CreateFileW(reinterpret_cast<LPCWSTR>(source.utf16()),
                                   GENERIC_READ,
                                   FILE_SHARE_READ,
                                   nullptr,
                                   OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
    LARGE_INTEGER size{};
    if (src == INVALID_HANDLE_VALUE || (GetFileSizeEx(src, &size) == 0)) {
        setError(errorMessage, win32ErrorMessage(GetLastError()));
        if (src != INVALID_HANDLE_VALUE) {
            CloseHandle(src);
        }
        return false;
    }
    const HANDLE dst = CreateFileW(reinterpret_cast<LPCWSTR>(destination.utf16()),
                                   GENERIC_READ | GENERIC_WRITE | DELETE,
                                   0,
                                   nullptr,
                                   CREATE_NEW,
                                   FILE_ATTRIBUTE_NORMAL,
                                   nullptr);
    if (dst == INVALID_HANDLE_VALUE) {
        setError(errorMessage, win32ErrorMessage(GetLastError()));
        CloseHandle(src);
        return false;
    }
    const auto mode = chooseImageCopyMode(src, dst, destination, size.QuadPart, errorMessage);
    const bool ok = mode.has_value() && copyImageContent(src, dst, size.QuadPart, *mode) &&
                    (FlushFileBuffers(dst) != 0);
    if (mode.has_value() && !ok) {
        setError(errorMessage, win32ErrorMessage(GetLastError()));
    }
    if (!ok) {
        disposeFailedImageCopy(dst, errorMessage);
    }
    CloseHandle(src);
    CloseHandle(dst);
    return ok;
}

[[nodiscard]] HANDLE nativeFileHandle(int fileDescriptor) {
    return fileDescriptor < 0 ? INVALID_HANDLE_VALUE
                              : reinterpret_cast<HANDLE>(_get_osfhandle(fileDescriptor));
}

}  // namespace

bool copyFileSparse(const QString& source, const QString& destination, QString* errorMessage) {
    return copyFileSparseWindows(source, destination, errorMessage);
}

std::expected<no_follow::UniqueHandle, QString> pinCreatedFile(const QString& path) {
    const QString native = QDir::toNativeSeparators(path);
    no_follow::UniqueHandle pin(CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                                            FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                                            nullptr,
                                            OPEN_EXISTING,
                                            FILE_FLAG_OPEN_REPARSE_POINT,
                                            nullptr));
    if (!pin.valid()) {
        return std::unexpected(
            QStringLiteral("Unable to hold %1: %2").arg(native, win32ErrorMessage(GetLastError())));
    }
    const auto kind = no_follow::entryKindOfHandle(pin.get());
    if (!kind.has_value()) {
        return std::unexpected(kind.error());
    }
    if (*kind != no_follow::EntryKind::File) {
        return std::unexpected(
            QStringLiteral("%1 is not an ordinary file, so it was not used").arg(native));
    }
    return pin;
}

void markFileSparse(int fileDescriptor) {
    HANDLE handle = nativeFileHandle(fileDescriptor);
    if (handle == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD returned = 0;
    DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
}

namespace {
// Every raw-device rule below tests the same normalized text, so a target spelled with
// forward slashes or surrounding whitespace cannot be classified differently by two callers.
[[nodiscard]] QString normalizedDevicePath(const QString& path) {
    QString normalized = path.trimmed();
    normalized.replace(QLatin1Char('/'), QLatin1Char('\\'));
    return normalized;
}

// A BARE \\?\Volume{GUID} is a device handle. A \\?\Volume{GUID}\path\file form is an
// extended-length FILE path (it has a separator after the closing brace), not a raw device,
// and must stay classified as a file so it is not routed through the aligned raw writer.
[[nodiscard]] bool isBareVolumeGuidDevice(const QString& path) {
    if (!path.startsWith(QStringLiteral("\\\\?\\Volume{"), Qt::CaseInsensitive)) {
        return false;
    }
    const qsizetype closing = path.indexOf(QLatin1Char('}'));
    return closing >= 0 && path.indexOf(QLatin1Char('\\'), closing) < 0;
}

// Raw-device spellings the \\.\ prefix misses: \\?\PhysicalDriveN, the \\?\GLOBALROOT\
// device namespace, and a bare \\?\Volume{GUID} handle. The generic \\?\ prefix is
// deliberately NOT matched (it is also the long-path prefix for ordinary files, e.g.
// \\?\C:\dir\x.img).
[[nodiscard]] bool isExtendedWindowsRawDevice(const QString& path) {
    return path.startsWith(QStringLiteral("\\\\?\\PhysicalDrive"), Qt::CaseInsensitive) ||
           path.startsWith(QStringLiteral("\\\\?\\GLOBALROOT\\"), Qt::CaseInsensitive) ||
           isBareVolumeGuidDevice(path);
}

constexpr qsizetype kExtendedDevicePrefixLength = 4;  // "\\?\"
}  // namespace

bool isWindowsRawDevicePath(const QString& path) {
    // Windows device paths are case-insensitive. The validator and executor share their raw
    // classification. A root-relative dev path (any case or slash dialect) is also raw-looking
    // hostile input on Windows: image-only gates refuse it, and the raw openers reject it.
    const QString normalized = normalizedDevicePath(path);
    return normalized.startsWith(QStringLiteral("\\\\.\\"), Qt::CaseInsensitive) ||
           isExtendedWindowsRawDevice(normalized) ||
           normalized.startsWith(QStringLiteral("\\dev\\"), Qt::CaseInsensitive);
}

QString canonicalRawDevicePath(const QString& path) {
    const QString normalized = normalizedDevicePath(path);
    if (normalized.startsWith(QStringLiteral("\\\\.\\"), Qt::CaseInsensitive)) {
        return normalized;
    }
    if (isExtendedWindowsRawDevice(normalized)) {
        // The same device object addressed through the \\.\ namespace the executor guards test.
        return QStringLiteral("\\\\.\\") + normalized.mid(kExtendedDevicePrefixLength);
    }
    return {};
}

bool rawDevicePathIsPartition(const QString& path) {
    const QString canonical = canonicalRawDevicePath(path);
    if (canonical.isEmpty() ||
        canonical.startsWith(QStringLiteral("\\\\.\\PhysicalDrive"), Qt::CaseInsensitive)) {
        return false;
    }
    // \Device\HarddiskN\Partition0 and \Device\HarddiskN\DRn are the whole disk.
    static const QRegularExpression kWholeDisk(
        QStringLiteral(R"(^\\\\\.\\GLOBALROOT\\Device\\Harddisk\d+\\(Partition0|DR\d+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    return !kWholeDisk.match(canonical).hasMatch();
}

std::optional<uint32_t> rawDevicePhysicalDriveNumber(const QString& path) {
    const QString canonical = canonicalRawDevicePath(path);
    const QString prefix = QStringLiteral("\\\\.\\PhysicalDrive");
    if (!canonical.startsWith(prefix, Qt::CaseInsensitive)) {
        return std::nullopt;
    }
    bool ok = false;
    const uint value = canonical.mid(prefix.size()).toUInt(&ok);
    return ok ? std::optional<uint32_t>(static_cast<uint32_t>(value)) : std::nullopt;
}

namespace {
[[nodiscard]] bool requireCanonicalRawOpenPath(const QString& path, QString* errorMessage) {
    if (!canonicalRawDevicePath(path).isEmpty()) {
        return true;
    }
    setError(errorMessage, QStringLiteral("Unsupported raw device path on Windows"));
    return false;
}
}  // namespace

bool flushDeviceBuffers(QIODevice* device, QString* errorMessage) {
    if (device == nullptr) {
        setError(errorMessage, QStringLiteral("No open device to flush"));
        return false;
    }
    if (auto* raw = dynamic_cast<WindowsRawDevice*>(device)) {
        if (!raw->syncToDevice()) {
            setError(errorMessage, raw->errorString());
            return false;
        }
        return true;
    }
    if (auto* file = qobject_cast<QFileDevice*>(device)) {
        if (!file->flush()) {
            setError(errorMessage, file->errorString());
            return false;
        }
        // QFileDevice::flush drains Qt buffers but does not force the Windows file cache
        // to storage. The APFS/HFS+ commit callers require a checked OS flush as well.
        HANDLE handle = nativeFileHandle(file->handle());
        if (handle == INVALID_HANDLE_VALUE) {
            setError(errorMessage, QStringLiteral("No native file handle for durable flush"));
            return false;
        }
        if (FlushFileBuffers(handle) == 0) {
            setError(errorMessage,
                     QStringLiteral("Windows file flush failed: %1")
                         .arg(win32ErrorMessage(GetLastError())));
            return false;
        }
        return true;
    }
    // openFileOrRawDevice* only ever hands back a WindowsRawDevice or a QFile, both handled
    // above. An unrecognized QIODevice subtype cannot be proven durably flushed, so fail
    // closed rather than reporting a success we did not perform.
    setError(errorMessage, QStringLiteral("Cannot flush unrecognized device type"));
    return false;
}

std::unique_ptr<QIODevice> openFileOrRawDeviceReadOnly(const QString& path, QString* errorMessage) {
    if (path.trimmed().isEmpty()) {
        setError(errorMessage, QStringLiteral("Path is required"));
        return {};
    }

    if (isWindowsRawDevicePath(path)) {
        if (!requireCanonicalRawOpenPath(path, errorMessage)) {
            return {};
        }
        auto device = std::make_unique<WindowsRawDevice>(path, false);
        if (!device->open(QIODevice::ReadOnly)) {
            setError(errorMessage, device->errorString());
            return {};
        }
        return device;
    }

    auto file = std::make_unique<QFile>(path);
    if (!file->open(QIODevice::ReadOnly)) {
        setError(errorMessage, file->errorString());
        return {};
    }
    return file;
}

std::unique_ptr<QIODevice> openFileOrRawDeviceReadWrite(const QString& path,
                                                        QString* errorMessage) {
    if (path.trimmed().isEmpty()) {
        setError(errorMessage, QStringLiteral("Path is required"));
        return {};
    }

    if (isWindowsRawDevicePath(path)) {
        if (!requireCanonicalRawOpenPath(path, errorMessage)) {
            return {};
        }
        auto device =
            std::make_unique<WindowsRawDevice>(path, true, rawDevicePathIsPartition(path));
        if (!device->open(QIODevice::ReadWrite)) {
            setError(errorMessage, device->errorString());
            return {};
        }
        return device;
    }

    auto file = std::make_unique<QFile>(path);
    if (!file->open(QIODevice::ReadWrite)) {
        setError(errorMessage, file->errorString());
        return {};
    }
    return file;
}

}  // namespace sak
