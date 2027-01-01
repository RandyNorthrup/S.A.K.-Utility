// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_sse_decoder.h
/// @brief Bounded readers for a model vendor's streamed response: `text/event-stream`, and the
/// newline-delimited JSON of Ollama's native API.
///
/// The wire is the WHATWG EventSource format: `event:` / `data:` / `id:` / `:comment` lines,
/// events separated by a blank line, several `data:` lines joined with '\n', and any of CRLF, CR
/// or LF as the line end. It is push-based so the transport feeds it each network chunk as it
/// arrives, and pure (no network, no clock) so tests feed it recorded chunks.
///
/// Every limit fails closed with an error rather than truncating: the whole stream (comments and
/// keep-alives included), one event, and the number of events. A partial event is never
/// delivered. Port of prior research's bounded SSE parser (MIT, same owner), including its rule
/// that a chunk ending in CR holds that CR until the next chunk
/// shows whether an LF follows, so a CRLF split across two chunks is one line end, not two.

#include <QByteArray>
#include <QByteArrayList>
#include <QByteArrayView>
#include <QString>
#include <QVector>

#include <expected>

namespace sak::ai {

struct SseEvent {
    QByteArray event;  ///< the `event:` field, empty when the block named none
    QByteArray data;   ///< the `data:` lines joined with '\n'
};

/// One event's bytes, terminators included (prior research's bound).
inline constexpr qint64 kSseDefaultFrameBytes = 16LL * 1024 * 1024;
/// The whole stream: S.A.K.'s model response body cap (kModelResponseMaxBodyBytes, 64 MiB), lower
/// than prior research's 128 MiB.
inline constexpr qint64 kSseDefaultTotalBytes = 64LL * 1024 * 1024;
/// Events in one stream (prior research's bound).
inline constexpr int kSseDefaultFrames = 100'000;

struct SseLimits {
    qint64 frame_bytes{kSseDefaultFrameBytes};
    qint64 total_bytes{kSseDefaultTotalBytes};
    int frames{kSseDefaultFrames};
};

class SseDecoder {
public:
    explicit SseDecoder(SseLimits limits = {});

    /// Feed the next chunk; every event it completes is appended to @p events. After an error the
    /// decoder refuses further input.
    [[nodiscard]] std::expected<void, QString> feed(QByteArrayView chunk,
                                                    QVector<SseEvent>* events);
    /// The stream ended: a last block with no blank line after it is still delivered.
    [[nodiscard]] std::expected<void, QString> finish(QVector<SseEvent>* events);

private:
    [[nodiscard]] std::expected<void, QString> applyLine(QByteArrayView line,
                                                         qsizetype terminator_bytes,
                                                         QVector<SseEvent>* events);
    /// One `event:` / `data:` line (other fields, `id:` and `retry:`, are not used and ignored).
    void applyField(QByteArrayView line);
    [[nodiscard]] std::expected<void, QString> fail(const QString& reason);

    SseLimits m_limits;
    QByteArray m_buffer;
    QByteArray m_event;
    QByteArrayList m_data;
    qint64 m_total{0};
    qint64 m_frame_bytes{0};
    int m_frames{0};
    bool m_failed{false};
};

/// A bounded reader for a stream of newline-delimited JSON (Ollama's native /api/chat: one JSON
/// object per line, as prior research reads them). Each non-empty line is
/// delivered as an SseEvent whose data is the line (the event name stays empty), so a wire's
/// assembler reads both framings the same way. A line ends at LF, CR or CRLF; blank lines are
/// skipped. The limits are SseDecoder's and fail closed the same way: the whole stream, one line
/// (its terminator included) and the number of lines; a partial line is delivered only by
/// finish(), when the stream ended without a last line end.
class JsonLinesDecoder {
public:
    explicit JsonLinesDecoder(SseLimits limits = {});

    /// Feed the next chunk; every line it completes is appended to @p events. After an error the
    /// decoder refuses further input.
    [[nodiscard]] std::expected<void, QString> feed(QByteArrayView chunk,
                                                    QVector<SseEvent>* events);
    /// The stream ended: a last line with no line end after it is still delivered.
    [[nodiscard]] std::expected<void, QString> finish(QVector<SseEvent>* events);

private:
    [[nodiscard]] std::expected<void, QString> deliver(QByteArrayView line,
                                                       QVector<SseEvent>* events);
    [[nodiscard]] std::expected<void, QString> fail(const QString& reason);

    SseLimits m_limits;
    QByteArray m_buffer;
    qint64 m_total{0};
    int m_lines{0};
    bool m_failed{false};
};

}  // namespace sak::ai
