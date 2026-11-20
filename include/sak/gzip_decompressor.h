// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/streaming_decompressor.h"

#include <zlib.h>

namespace sak {

/// @brief Gzip decompressor using zlib
///
/// Library-specific hooks for zlib inflate. All common logic
/// (open, close, read, progress) lives in StreamingDecompressor.
class GzipDecompressor : public StreamingDecompressor {
    Q_OBJECT

public:
    explicit GzipDecompressor(QObject* parent = nullptr);
    ~GzipDecompressor() override;

    [[nodiscard]] qint64 uncompressedSize() const override { return -1; }
    [[nodiscard]] QString formatName() const override { return "gzip"; }

protected:
    bool initStream() override;
    void cleanupStream() override;
    void setInputFromBuffer(size_t bytes) override;
    void setOutput(char* data, size_t max_size) override;
    [[nodiscard]] size_t outputRemaining() const override;
    [[nodiscard]] bool inputEmpty() const override;
    StepResult decompressStep() override;
    bool resetStreamForNextMember() override;

private:
    z_stream m_zstream{};
};

}  // namespace sak
