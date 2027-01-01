// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/xz_decompressor.h"

namespace sak {

namespace {
// Decoder memory ceiling. lzma_auto_decoder allocates the dictionary declared in
// the stream/block header BEFORE decoding any data, so an unlimited (UINT64_MAX)
// limit lets a crafted header (dictionary up to xz's 1.5 GiB maximum) allocate
// gigabytes from a tiny file. 512 MiB comfortably covers every standard preset
// (xz -9/-9e use a 64 MiB dictionary) plus large custom dictionaries, while a
// hostile oversized dictionary trips LZMA_MEMLIMIT_ERROR and fails closed (B8-11).
constexpr uint64_t kXzDecoderMemLimitBytes = 512ULL * 1024 * 1024;
}  // namespace

XzDecompressor::XzDecompressor(QObject* parent)
    : StreamingDecompressor(parent), m_lzma_stream(LZMA_STREAM_INIT) {}

XzDecompressor::~XzDecompressor() {
    close();
}

bool XzDecompressor::initStream() {
    // Automatic format detection (XZ or legacy .lzma-alone), bounded decoder
    // memory (kXzDecoderMemLimitBytes) so a crafted oversized-dictionary header
    // fails closed with LZMA_MEMLIMIT_ERROR instead of allocating gigabytes.
    // lzma_stream_decoder only decodes .xz containers and fails with
    // LZMA_FORMAT_ERROR on a valid legacy .lzma file; lzma_auto_decoder handles
    // both, matching what the decompressor factory already advertises.
    // LZMA_TELL_UNSUPPORTED_CHECK makes lzma_code return LZMA_UNSUPPORTED_CHECK (which
    // decompressStep treats as a fatal error) when a member declares an integrity check
    // this build cannot verify, so an unverifiable stream fails closed instead of decoding
    // to a "successful" end with its integrity silently unchecked.
    const lzma_ret ret =
        lzma_auto_decoder(&m_lzma_stream, kXzDecoderMemLimitBytes, LZMA_TELL_UNSUPPORTED_CHECK);
    if (ret != LZMA_OK) {
        m_last_error =
            QString("Failed to initialize lzma: error code %1").arg(static_cast<int>(ret));
        return false;
    }
    m_lzma_stream.avail_in = 0;
    m_lzma_stream.next_in = nullptr;
    return true;
}

void XzDecompressor::cleanupStream() {
    lzma_end(&m_lzma_stream);
}

void XzDecompressor::setInputFromBuffer(size_t bytes) {
    m_lzma_stream.next_in = m_input_buffer.data();
    m_lzma_stream.avail_in = bytes;
}

void XzDecompressor::setOutput(char* data, size_t max_size) {
    m_lzma_stream.next_out = reinterpret_cast<uint8_t*>(data);
    m_lzma_stream.avail_out = max_size;
}

size_t XzDecompressor::outputRemaining() const {
    return m_lzma_stream.avail_out;
}

bool XzDecompressor::inputEmpty() const {
    return m_lzma_stream.avail_in == 0;
}

XzDecompressor::StepResult XzDecompressor::decompressStep() {
    const lzma_ret ret = lzma_code(&m_lzma_stream, LZMA_RUN);
    if (ret == LZMA_STREAM_END) {
        return StepResult::stream_end;
    }
    if (ret != LZMA_OK) {
        m_last_error =
            QString("Decompression error: lzma error code %1").arg(static_cast<int>(ret));
        return StepResult::error;
    }
    return StepResult::ok;
}

bool XzDecompressor::resetStreamForNextMember() {
    // liblzma has no in-place reset: end and re-init the auto decoder. lzma_end frees
    // only the internal coder state, leaving next_in/avail_in/next_out/avail_out
    // untouched, so the bytes after the previous stream feed the next one. The memory
    // limit is re-applied so a later concatenated member is bounded too (B8-12).
    lzma_end(&m_lzma_stream);
    const lzma_ret ret =
        lzma_auto_decoder(&m_lzma_stream, kXzDecoderMemLimitBytes, LZMA_TELL_UNSUPPORTED_CHECK);
    if (ret != LZMA_OK) {
        m_last_error = QString("Failed to reset lzma for the next member: error code %1")
                           .arg(static_cast<int>(ret));
        return false;
    }
    return true;
}

}  // namespace sak
