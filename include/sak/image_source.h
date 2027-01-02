// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/streaming_decompressor.h"

#include <QIODevice>
#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>

namespace sak {

/**
 * @brief Supported image formats
 */
enum class ImageFormat : std::uint8_t {
    Unknown,
    ISO,    // ISO 9660 CD/DVD image
    IMG,    // Raw disk image
    WIC,    // Raw disk image from OpenEmbedded's wic tool
    ZIP,    // ZIP archive containing image
    GZIP,   // GZIP compressed image
    BZIP2,  // BZIP2 compressed image
    XZ,     // XZ compressed image
    DMG,    // .dmg extension. A real UDIF image is refused; see unsupportedImageReason
    DSK,    // Generic disk image
};

/**
 * @brief Metadata about an image file
 */
struct ImageMetadata {
    QString name;                               // Filename
    QString path;                               // Full path
    ImageFormat format = ImageFormat::Unknown;  // Detected format
    qint64 size = 0;                            // File size in bytes
    qint64 uncompressedSize = 0;                // Size after decompression (0 if not compressed)
    bool isCompressed = false;                  // True if compressed format
    QString checksum;                           // SHA-512 hash (if calculated)
    QString compressionType;                    // "gzip", "bzip2", "xz", etc.

    [[nodiscard]] bool isValid() const {
        return !path.isEmpty() && size > 0 && format != ImageFormat::Unknown;
    }
};

/**
 * @brief What decoding a compressed image from start to finish found
 *
 * gzip, bzip2 and xz do not reliably record how large their output is (gzip's trailer keeps it
 * modulo 4 GiB), so the only trustworthy size is the one a full decode produces.
 */
struct CompressedImageMeasurement {
    qint64 uncompressedBytes = -1;  // -1 unless the stream decoded cleanly from start to end
    QString error;                  // Why it could not be measured; empty on success and on cancel
    bool cancelled = false;
};

}  // namespace sak

/**
 * @brief Abstract base class for image sources
 *
 * Provides a unified interface for reading disk images, with support for
 * compressed formats. Based on Etcher SDK's SourceDestination abstraction.
 *
 * Implementations:
 * - FileImageSource: Regular file on disk
 * - CompressedImageSource: Compressed file with streaming decompression
 * - HTTPImageSource: Downloaded file (future)
 *
 * Thread-Safety: Not thread-safe. Create separate instances per thread.
 */
class ImageSource : public QObject {
    Q_OBJECT

public:
    explicit ImageSource(QObject* parent = nullptr);
    ~ImageSource() override = default;

    /**
     * @brief Open the image source
     * @return true if opened successfully
     */
    virtual bool open() = 0;

    /**
     * @brief Close the image source
     */
    virtual void close() = 0;

    /**
     * @brief Check if source is open
     * @return true if open and ready to read
     */
    [[nodiscard]] virtual bool isOpen() const = 0;

    /**
     * @brief Read data from the image
     * @param data Buffer to read into
     * @param maxSize Maximum bytes to read
     * @return Number of bytes actually read, -1 on error
     */
    virtual qint64 read(char* data, qint64 maxSize) = 0;

    /**
     * @brief Get total size of uncompressed image
     * @return Size in bytes
     */
    [[nodiscard]] virtual qint64 size() const = 0;

    /**
     * @brief Get current read position
     * @return Position in bytes
     */
    [[nodiscard]] virtual qint64 position() const = 0;

    /**
     * @brief Seek to position
     * @param pos Position to seek to
     * @return true on success
     */
    virtual bool seek(qint64 pos) = 0;

    /**
     * @brief Check if at end of data
     * @return true if no more data to read
     */
    [[nodiscard]] virtual bool atEnd() const = 0;

    /**
     * @brief Get image metadata
     * @return Metadata structure
     */
    [[nodiscard]] virtual sak::ImageMetadata metadata() const = 0;

    /**
     * @brief Calculate SHA-512 checksum
     * Reads entire image and calculates hash. Resets position after.
     * @return Hex-encoded checksum, empty on error
     */
    virtual QString calculateChecksum() = 0;

Q_SIGNALS:
    /**
     * @brief Emitted during checksum calculation
     * @param percentage Progress 0-100
     */
    void checksumProgress(int percentage);

    /**
     * @brief Emitted on read error
     * @param error Error message
     */
    void readError(const QString& error);
};

/**
 * @brief Image source from a regular file
 */
class FileImageSource : public ImageSource {
    Q_OBJECT

public:
    explicit FileImageSource(const QString& filePath, QObject* parent = nullptr);
    ~FileImageSource() override;

    bool open() override;
    void close() override;
    [[nodiscard]] bool isOpen() const override;
    qint64 read(char* data, qint64 maxSize) override;
    [[nodiscard]] qint64 size() const override;
    [[nodiscard]] qint64 position() const override;
    bool seek(qint64 pos) override;
    [[nodiscard]] bool atEnd() const override;
    [[nodiscard]] sak::ImageMetadata metadata() const override;
    QString calculateChecksum() override;

    /**
     * @brief Detect image format from file
     * @param filePath Path to image file
     * @return Detected format
     */
    static sak::ImageFormat detectFormat(const QString& filePath);

private:
    QString m_file_path;
    std::unique_ptr<QIODevice> m_device;
    sak::ImageMetadata m_metadata;
};

/**
 * @brief Image source with automatic decompression
 *
 * Supports streaming decompression of gzip, bzip2, and xz formats.
 * Uses streaming decompression without temporary files.
 */
class CompressedImageSource : public ImageSource {
    Q_OBJECT

public:
    explicit CompressedImageSource(const QString& filePath, QObject* parent = nullptr);
    ~CompressedImageSource() override;

    bool open() override;
    void close() override;
    [[nodiscard]] bool isOpen() const override;
    qint64 read(char* data, qint64 maxSize) override;
    [[nodiscard]] qint64 size() const override;
    [[nodiscard]] qint64 position() const override;
    bool seek(qint64 pos) override;
    [[nodiscard]] bool atEnd() const override;
    [[nodiscard]] sak::ImageMetadata metadata() const override;
    QString calculateChecksum() override;

    /**
     * @brief Check if file is compressed
     * @param filePath Path to check
     * @return true if supported compression format detected
     */
    static bool isCompressed(const QString& filePath);

    /**
     * @brief Decode the whole file once to learn its true uncompressed size.
     * @param filePath Compressed image to read; nothing is written anywhere.
     * @param shouldStop Polled between reads; true ends the decode as canceled.
     * @param progress Called each time the share of the compressed file read grows by a whole
     *        percent, with the compressed bytes read and the compressed file's size. May be empty.
     *
     * A truncated or corrupt stream comes back as an error, as does a tar archive: a .tar.gz
     * decodes cleanly, but writing its bytes to a drive leaves nothing that can boot.
     */
    [[nodiscard]] static sak::CompressedImageMeasurement measure(
        const QString& filePath,
        const std::function<bool()>& should_stop,
        const std::function<void(qint64, qint64)>& progress = {});

    /**
     * @brief Record the size measure() found, so size() can answer without decoding again.
     * @param bytes Positive size; anything else leaves size() reporting -1 (unknown).
     */
    void setUncompressedSize(qint64 bytes);

Q_SIGNALS:
    /**
     * @brief Emitted during decompression
     * @param percentage Progress 0-100
     */
    void decompressionProgress(int percentage);

private:
    QString m_file_path;
    std::unique_ptr<sak::StreamingDecompressor> m_decompressor;
    sak::ImageMetadata m_metadata;
    qint64 m_totalDecompressed;
};
