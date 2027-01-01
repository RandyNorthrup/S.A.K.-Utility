// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_sse_decoder.h"

#include <utility>

namespace sak::ai {

namespace {

constexpr char kCarriageReturn = '\r';
constexpr char kLineFeed = '\n';
constexpr char kFieldSeparator = ':';

/// Index of the first CR or LF at or after @p from, or -1.
qsizetype lineBreakAt(const QByteArray& buffer, qsizetype from) {
    for (qsizetype i = from; i < buffer.size(); ++i) {
        if (buffer.at(i) == kCarriageReturn || buffer.at(i) == kLineFeed) {
            return i;
        }
    }
    return -1;
}

}  // namespace

SseDecoder::SseDecoder(SseLimits limits) : m_limits(limits) {}

std::expected<void, QString> SseDecoder::fail(const QString& reason) {
    m_failed = true;
    m_buffer.clear();
    m_data.clear();
    return std::unexpected(QStringLiteral("The model's event stream was refused: %1").arg(reason));
}

std::expected<void, QString> SseDecoder::applyLine(QByteArrayView line,
                                                   qsizetype terminator_bytes,
                                                   QVector<SseEvent>* events) {
    m_frame_bytes += line.size() + terminator_bytes;
    if (m_frame_bytes > m_limits.frame_bytes) {
        return fail(QStringLiteral("one event is larger than its limit"));
    }
    if (line.isEmpty()) {
        m_frame_bytes = 0;
        if (m_data.isEmpty()) {
            m_event.clear();  // a block with no data is not an event
            return {};
        }
        if (++m_frames > m_limits.frames) {
            return fail(QStringLiteral("more events than the limit"));
        }
        events->append({.event = m_event, .data = m_data.join(kLineFeed)});
        m_event.clear();
        m_data.clear();
        return {};
    }
    if (line.front() != kFieldSeparator) {  // a line starting with ':' is a comment (keep-alive)
        applyField(line);
    }
    return {};
}

void SseDecoder::applyField(QByteArrayView line) {
    const qsizetype separator = line.indexOf(kFieldSeparator);
    const QByteArrayView field = separator < 0 ? line : line.first(separator);
    QByteArrayView value = separator < 0 ? QByteArrayView() : line.sliced(separator + 1);
    if (value.startsWith(' ')) {
        value = value.sliced(1);
    }
    if (field == "event") {
        m_event = value.toByteArray();
    } else if (field == "data") {
        m_data.append(value.toByteArray());
    }
}

std::expected<void, QString> SseDecoder::feed(QByteArrayView chunk, QVector<SseEvent>* events) {
    if (m_failed) {
        return std::unexpected(QStringLiteral("The model's event stream was already refused"));
    }
    m_total += chunk.size();
    if (m_total > m_limits.total_bytes) {
        return fail(QStringLiteral("the stream is larger than its limit"));
    }
    m_buffer.append(chunk);
    qsizetype start = 0;
    for (qsizetype at = lineBreakAt(m_buffer, start); at >= 0; at = lineBreakAt(m_buffer, start)) {
        const bool is_cr = m_buffer.at(at) == kCarriageReturn;
        if (is_cr && at + 1 == m_buffer.size()) {
            break;  // half of a CRLF, perhaps: hold the CR until the next chunk says
        }
        const qsizetype terminator = (is_cr && m_buffer.at(at + 1) == kLineFeed) ? qsizetype{2}
                                                                                 : qsizetype{1};
        auto applied =
            applyLine(QByteArrayView(m_buffer).sliced(start, at - start), terminator, events);
        if (!applied) {
            return applied;
        }
        start = at + terminator;
    }
    m_buffer.remove(0, start);
    if (m_frame_bytes + m_buffer.size() > m_limits.frame_bytes) {
        return fail(QStringLiteral("one event is larger than its limit"));
    }
    return {};
}

std::expected<void, QString> SseDecoder::finish(QVector<SseEvent>* events) {
    if (m_failed) {
        return std::unexpected(QStringLiteral("The model's event stream was already refused"));
    }
    QByteArray tail = std::exchange(m_buffer, {});
    if (tail.endsWith(kCarriageReturn)) {
        tail.chop(1);  // the stream ended on a CR: it was a line end after all
    }
    if (!tail.isEmpty()) {
        if (auto applied = applyLine(tail, 0, events); !applied) {
            return applied;
        }
    }
    return applyLine(QByteArrayView(), 0, events);  // the implied blank line
}

JsonLinesDecoder::JsonLinesDecoder(SseLimits limits) : m_limits(limits) {}

std::expected<void, QString> JsonLinesDecoder::fail(const QString& reason) {
    m_failed = true;
    m_buffer.clear();
    return std::unexpected(QStringLiteral("The model's line stream was refused: %1").arg(reason));
}

std::expected<void, QString> JsonLinesDecoder::deliver(QByteArrayView line,
                                                       QVector<SseEvent>* events) {
    if (line.trimmed().isEmpty()) {
        return {};
    }
    if (++m_lines > m_limits.frames) {
        return fail(QStringLiteral("more lines than the limit"));
    }
    events->append({.event = QByteArray(), .data = line.toByteArray()});
    return {};
}

std::expected<void, QString> JsonLinesDecoder::feed(QByteArrayView chunk,
                                                    QVector<SseEvent>* events) {
    if (m_failed) {
        return std::unexpected(QStringLiteral("The model's line stream was already refused"));
    }
    m_total += chunk.size();
    if (m_total > m_limits.total_bytes) {
        return fail(QStringLiteral("the stream is larger than its limit"));
    }
    m_buffer.append(chunk);
    qsizetype start = 0;
    for (qsizetype at = lineBreakAt(m_buffer, start); at >= 0; at = lineBreakAt(m_buffer, start)) {
        if (at + 1 - start > m_limits.frame_bytes) {
            return fail(QStringLiteral("one line is larger than its limit"));
        }
        if (auto delivered = deliver(QByteArrayView(m_buffer).sliced(start, at - start), events);
            !delivered) {
            return delivered;
        }
        start = at + 1;  // a CRLF's LF is then a blank line, which is skipped
    }
    m_buffer.remove(0, start);
    if (m_buffer.size() > m_limits.frame_bytes) {
        return fail(QStringLiteral("one line is larger than its limit"));
    }
    return {};
}

std::expected<void, QString> JsonLinesDecoder::finish(QVector<SseEvent>* events) {
    if (m_failed) {
        return std::unexpected(QStringLiteral("The model's line stream was already refused"));
    }
    return deliver(std::exchange(m_buffer, {}), events);
}

}  // namespace sak::ai
