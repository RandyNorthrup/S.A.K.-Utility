// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QFile>
#include <QObject>
#include <QString>

#include <cstdint>

namespace sak {

/**
 * @brief Base class for streaming decompression (Template Method pattern)
 *
 * Implements the common open/close/read/progress logic once. Derived
 * classes override only the library-specific hooks:
 *   - initStream() / cleanupStream()
 *   - setInputFromBuffer() / setOutput()
 *   - outputRemaining() / inputEmpty()
 *   - decompressStep()
 *
 * Every subclass calls close() in its own destructor. This class's destructor runs after the
 * subclass is gone, so it cannot reach cleanupStream(): it closes the file and logs the leak.
 *
 * Supported Formats (via subclasses):
 * - Gzip (.gz) - via zlib
 * - Bzip2 (.bz2) - via libbz2
 * - XZ (.xz) - via liblzma
 *
 * Thread-Safety: NOT thread-safe. Use one instance per thread.
 */
class StreamingDecompressor : public QObject {
    Q_OBJECT

public:
    explicit StreamingDecompressor(QObject* parent = nullptr);
    ~StreamingDecompressor() override;

    /// @brief Open the compressed file for reading
    bool open(const QString& filePath);

    /// @brief Close the decompressor and release resources
    void close();

    /// @brief Check if decompressor is open
    [[nodiscard]] bool isOpen() const;

    /// @brief Read decompressed data into buffer
    /// @param data Destination buffer; must not be null
    /// @param maxSize Buffer capacity; must be > 0 and <= the decoders' 32-bit output
    ///        limit (zlib/bzip2 avail_out is a uInt, so a larger request would be
    ///        truncated by setOutput() while the full request was credited as produced).
    ///        A 0-size request is refused too: returning 0 for it is indistinguishable
    ///        from the clean end-of-stream 0 below.
    /// @return Bytes produced, 0 at end, -1 on error. Once a read fails the decompressor
    ///         is TERMINALLY failed (see m_failed): every later read returns -1 rather
    ///         than decoding against a library stream left in an undefined state.
    qint64 read(char* data, qint64 maxSize);

    /// @brief Cap the total decompressed output this stream may produce.
    /// @param maxBytes Positive to enforce a ceiling; <= 0 disables it (the default).
    ///        The default-off behavior preserves the unbounded reads the fixed-capacity
    ///        flash consumer relies on -- that consumer writes to a bounded device and
    ///        must not set a cap. A file-target consumer, whose destination has no such
    ///        bound, sets a positive limit so a decompression bomb cannot exhaust
    ///        storage: read() fails closed once the running total exceeds it.
    void setMaxDecompressedBytes(qint64 maxBytes);

    /// @brief Check if at end of decompressed data
    [[nodiscard]] bool atEnd() const;

    /// @brief Get total compressed bytes read
    [[nodiscard]] qint64 compressedBytesRead() const;

    /// @brief Get total decompressed bytes produced
    [[nodiscard]] qint64 decompressedBytesProduced() const;

    /// @brief Get uncompressed size (if known)
    /// @return -1 if unknown (most formats)
    [[nodiscard]] virtual qint64 uncompressedSize() const = 0;

    /// @brief Last error message
    [[nodiscard]] QString lastError() const { return m_last_error; }

    /// @brief Format name (e.g. "gzip", "bzip2", "xz")
    [[nodiscard]] virtual QString formatName() const = 0;

Q_SIGNALS:
    void progressUpdated(qint64 compressed_bytes, qint64 decompressed_bytes);

protected:
    /// @brief Result from one decompression step
    enum class StepResult {
        ok,
        stream_end,
        error
    };

    // ---- Library-specific hooks (derived classes implement) ----

    /// @brief Initialize the library stream (inflate, bz2, lzma)
    virtual bool initStream() = 0;

    /// @brief Free the library stream resources
    virtual void cleanupStream() = 0;

    /// @brief Point the stream's input at m_inputBuffer[0..bytes)
    virtual void setInputFromBuffer(size_t bytes) = 0;

    /// @brief Point the stream's output at the caller's buffer
    virtual void setOutput(char* data, size_t max_size) = 0;

    /// @brief How many output bytes the stream can still produce
    [[nodiscard]] virtual size_t outputRemaining() const = 0;

    /// @brief True when the stream has consumed all input
    [[nodiscard]] virtual bool inputEmpty() const = 0;

    /// @brief Run one decompression step; update stream pointers
    virtual StepResult decompressStep() = 0;

    /// @brief Reset the library stream to decode the NEXT concatenated member,
    ///        preserving the current input/output pointers so leftover bytes feed
    ///        the new member. Called by the base loop after a member's stream-end
    ///        when more input remains (concatenated gzip/xz/bz2). Returns false on a
    ///        library reset failure. See @ref pumpDecoder (B8-12).
    virtual bool resetStreamForNextMember() = 0;

    // ---- Common state (available to derived classes) ----

    static constexpr int CHUNK_SIZE = 128 * 1024;  ///< 128 KB input buffer
    uint8_t m_inputBuffer[CHUNK_SIZE]{};
    QString m_last_error;

private:
    /// @brief What a decoder-reported member end resolved to.
    enum class MemberBoundary {
        finished,   ///< No more input: a true end of stream (EOF).
        continued,  ///< More input remains: reset done, keep decoding the next member.
        failed,     ///< The library reset failed.
    };

    /// @brief Decode into the current output buffer until it fills or the stream
    ///        ends.
    /// @return false on a decode/read error or a detected truncated stream.
    bool pumpDecoder();

    /// @brief Resolve a decoder-reported member end: EOF when no input remains,
    ///        otherwise reset for the next concatenated member (B8-12).
    MemberBoundary onMemberEnd();

    /// @brief True (and records the error) when the decoder stalled with input
    ///        exhausted before end-of-stream: a truncated stream.
    bool isTruncatedStream(size_t output_before);

    /// @brief True (and records the error) when an output ceiling is configured and the
    ///        running decompressed total has passed it. Always false when no ceiling is
    ///        set (the default), so the fixed-capacity flash consumer is unaffected.
    bool exceededMaxOutput();

    /// @brief Attempt to refill input; marks the input exhausted at end of file
    /// @return true if input available or file exhausted, false on read error
    bool tryRefillInput();

    /// @brief Fill m_inputBuffer from m_file and call setInputFromBuffer()
    bool fillInputBuffer();

    QFile m_file;
    bool m_initialized{false};
    /// Terminal success: the decoder reported end-of-stream. Distinct from
    /// m_input_exhausted so a file that ends before the decoder finishes (a
    /// truncated stream) is reported as an error instead of a clean EOF.
    bool m_eof{false};
    /// The compressed input file has been fully read (no more bytes on disk).
    bool m_input_exhausted{false};
    /// Terminal failure: a decode error, a file read error or a detected truncated
    /// stream. Sticky until the next open()/close(), so a caller that ignores one -1
    /// cannot keep pumping a broken library stream -- and can never be handed the 0 that
    /// means "clean end of file" for a stream that in fact failed.
    bool m_failed{false};
    qint64 m_compressed_bytes_read{0};
    qint64 m_decompressed_bytes_produced{0};
    /// Optional ceiling on total decompressed output; <= 0 disables it (the default,
    /// which keeps reads unbounded for the fixed-capacity flash consumer). A file-target
    /// consumer sets a positive bound via setMaxDecompressedBytes() so read() fails
    /// closed once the running total exceeds it.
    qint64 m_max_decompressed_bytes{0};
};

}  // namespace sak
