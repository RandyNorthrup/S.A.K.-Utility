// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/streaming_decompressor.h"

#include "sak/layout_constants.h"
#include "sak/logger.h"

#include <QtGlobal>

namespace sak {

namespace {
/// The zlib and bzip2 output capacities are 32-bit (avail_out is a uInt), so
/// setOutput() TRUNCATES anything larger while read() would still credit the whole
/// request as produced -- gigabytes of never-written buffer reported as decompressed
/// bytes. Refuse such a request instead of silently clamping it.
constexpr qint64 kMaxSingleReadBytes = 0xFF'FF'FF'FFLL;
}  // namespace

StreamingDecompressor::StreamingDecompressor(QObject* parent) : QObject(parent) {}

StreamingDecompressor::~StreamingDecompressor() {
    // The subclass is already gone here, and cleanupStream() with it, so the library stream can
    // only be freed by a close() in the subclass's own destructor. One that forgot it has leaked
    // that stream: say so, and let go of the file.
    if (m_initialized) {
        logError(
            "A decompressor was destroyed while open: its class must call close() in its own "
            "destructor, or the decoder's memory is not freed");
    }
    m_file.close();
}

bool StreamingDecompressor::open(const QString& filePath) {
    // An empty path makes QFile::open() below fail, which is the rejection.
    close();

    m_file.setFileName(filePath);
    if (!m_file.open(QIODevice::ReadOnly)) {
        m_last_error = QString("Failed to open file: %1").arg(m_file.errorString());
        return false;
    }

    if (!initStream()) {
        m_file.close();
        return false;
    }

    m_compressed_bytes_read = 0;
    m_decompressed_bytes_produced = 0;
    m_eof = false;
    m_input_exhausted = false;
    m_failed = false;
    m_initialized = true;

    logInfo("Opened {} file: {}", formatName().toStdString(), filePath.toStdString());
    return true;
}

void StreamingDecompressor::close() {
    if (m_initialized) {
        cleanupStream();
        m_initialized = false;
    }
    if (m_file.isOpen()) {
        m_file.close();
    }
    m_eof = false;
    m_input_exhausted = false;
    m_failed = false;
}

bool StreamingDecompressor::isOpen() const {
    return m_file.isOpen() && m_initialized;
}

qint64 StreamingDecompressor::read(char* data, qint64 maxSize) {
    // setOutput() hands the buffer straight to the decoder, so a null buffer or a
    // negative size (which would widen to an enormous size_t) has to be refused
    // here; there is no later check between this point and the decoder writing.
    if (data == nullptr || maxSize <= 0 || maxSize > kMaxSingleReadBytes) {
        m_last_error = QStringLiteral(
            "Invalid read request: the buffer is null, the size is not positive, or it "
            "exceeds the decoder's 32-bit output limit");
        logError(m_last_error.toStdString());
        return -1;
    }
    if (m_failed) {
        // Terminal: an earlier read hit a decode/read error or a truncated stream, which
        // leaves the library stream in an undefined state. Refuse rather than decode
        // against it -- and never return the 0 a caller would read as a clean EOF.
        return -1;
    }
    if (!isOpen()) {
        m_last_error = "Decompressor not open";
        return -1;
    }
    if (m_eof) {
        return 0;
    }

    setOutput(data, static_cast<size_t>(maxSize));

    if (!pumpDecoder()) {
        m_failed = true;
        return -1;
    }

    const qint64 bytes_produced = maxSize - static_cast<qint64>(outputRemaining());
    m_decompressed_bytes_produced += bytes_produced;

    if (exceededMaxOutput()) {
        m_failed = true;
        return -1;
    }

    // Emit progress every ~1 MB
    if (m_decompressed_bytes_produced % sak::kBytesPerMB < bytes_produced) {
        Q_EMIT progressUpdated(m_compressed_bytes_read, m_decompressed_bytes_produced);
    }

    return bytes_produced;
}

bool StreamingDecompressor::atEnd() const {
    return m_eof;
}

qint64 StreamingDecompressor::compressedBytesRead() const {
    return m_compressed_bytes_read;
}

qint64 StreamingDecompressor::decompressedBytesProduced() const {
    return m_decompressed_bytes_produced;
}

void StreamingDecompressor::setMaxDecompressedBytes(qint64 maxBytes) {
    // <= 0 stores 0 (disabled): a file-target consumer opts in with a positive bound,
    // while the flash consumer leaves it unset and keeps its unbounded reads.
    m_max_decompressed_bytes = (maxBytes > 0) ? maxBytes : 0;
}

StreamingDecompressor::MemberBoundary StreamingDecompressor::onMemberEnd() {
    // A compressed member ended. Concatenated formats put more members after it
    // (pigz emits multi-member gzip; cat'd .xz/.bz2 streams), so only a true end of
    // input is EOF. When input remains (buffered leftover or more on disk), reset the
    // decoder and keep decoding so members are never dropped and trailing bytes are
    // not silently accepted -- if what follows is not a valid next member, the
    // continued decode fails closed (B8-12).
    if (inputEmpty() && m_file.atEnd()) {
        m_eof = true;
        return MemberBoundary::finished;
    }
    if (!resetStreamForNextMember()) {
        logError(m_last_error.toStdString());
        return MemberBoundary::failed;
    }
    return MemberBoundary::continued;
}

bool StreamingDecompressor::isTruncatedStream(size_t output_before) {
    // The decoder reported ok but made no progress and there is no more compressed
    // input to give it: the stream ended before the decoder reached end-of-stream,
    // i.e. it is truncated. Fail closed rather than returning the partial output as a
    // clean EOF (which would, e.g., flash a truncated disk image with no warning).
    if (!(m_input_exhausted && inputEmpty() && outputRemaining() == output_before)) {
        return false;
    }
    m_last_error = QStringLiteral(
        "Compressed stream is truncated: the input ended before the decoder "
        "reached end-of-stream");
    logError(m_last_error.toStdString());
    return true;
}

bool StreamingDecompressor::exceededMaxOutput() {
    // No ceiling configured (the default): reads stay unbounded, as the fixed-capacity
    // flash consumer requires. An expansion RATIO is deliberately not used: a mostly-zero
    // disk image legitimately expands thousandsfold, so only an absolute total avoids
    // false-closing a real image while still bounding storage for a file target.
    if (m_max_decompressed_bytes <= 0 ||
        m_decompressed_bytes_produced <= m_max_decompressed_bytes) {
        return false;
    }
    m_last_error = QStringLiteral(
        "Decompressed output exceeded the configured maximum: the stream expands "
        "beyond the allowed size");
    logError(m_last_error.toStdString());
    return true;
}

bool StreamingDecompressor::pumpDecoder() {
    while (outputRemaining() > 0 && !m_eof) {
        if (!tryRefillInput()) {
            return false;
        }

        const size_t output_before = outputRemaining();
        const StepResult result = decompressStep();
        if (result == StepResult::stream_end) {
            const MemberBoundary boundary = onMemberEnd();
            if (boundary == MemberBoundary::failed) {
                return false;
            }
            if (boundary == MemberBoundary::finished) {
                return true;
            }
            continue;
        }
        if (result == StepResult::error) {
            logError(m_last_error.toStdString());
            return false;
        }
        if (isTruncatedStream(output_before)) {
            return false;
        }
    }
    return true;
}

bool StreamingDecompressor::tryRefillInput() {
    if (!inputEmpty()) {
        return true;
    }
    if (fillInputBuffer()) {
        return true;
    }
    if (m_file.atEnd()) {
        // No more compressed bytes on disk. This is NOT end-of-stream: only the
        // decoder confirming stream_end sets m_eof. Marking the input exhausted
        // lets read() detect a truncated stream (input gone, decoder not done).
        m_input_exhausted = true;
        return true;
    }
    return false;
}

bool StreamingDecompressor::fillInputBuffer() {
    const qint64 bytes_read = m_file.read(reinterpret_cast<char*>(m_inputBuffer), CHUNK_SIZE);
    if (bytes_read < 0) {
        m_last_error = QString("File read error: %1").arg(m_file.errorString());
        logError(m_last_error.toStdString());
        return false;
    }
    if (bytes_read == 0) {
        return false;
    }
    setInputFromBuffer(static_cast<size_t>(bytes_read));
    m_compressed_bytes_read += bytes_read;
    return true;
}

}  // namespace sak
