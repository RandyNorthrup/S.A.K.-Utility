// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_aws_event_stream.h
/// @brief AWS's binary event stream (application/vnd.amazon.eventstream), bounded and checked.
///
/// Bedrock's ConverseStream answers in AWS's event-stream framing (docs.aws.amazon.com, the
/// event stream encoding of the AWS SDKs; plan 3, the Bedrock row). Each message is:
///   total length (uint32, big-endian), headers length (uint32), prelude CRC32 (over those 8
///   bytes), the headers, the payload, the message CRC32 (over everything before it).
/// A header is a name (uint8 length + bytes), a type byte and a value: 0 true, 1 false, 2 byte,
/// 3 int16, 4 int32, 5 int64, 6 bytes (uint16 length), 7 string (uint16 length), 8 timestamp
/// (int64 ms), 9 UUID (16 bytes).
///
/// Fail closed: a prelude or message CRC that does not match, a total length under the 16 bytes
/// of framing or over the frame limit (checked from the prelude, before the message is buffered),
/// a headers length the message cannot hold or over kAwsEventStreamMaxHeaderBytes, a header that
/// runs past its block or has an unknown type, more messages or more bytes than the limits, or a
/// stream that ends inside a message refuses the stream for good. The limits are SseDecoder's
/// (ai_sse_decoder.h), so the transport bounds every stream the same way.
///
/// A message becomes the SseEvent the wires read (awsEventStreamSseEvent): an "event" message is
/// its :event-type with the JSON payload as data; an "exception" message is
/// "exception:<:exception-type>" with its payload; an "error" message is "error:<:error-code>"
/// with :error-message as data.

#include "sak/ai/ai_sse_decoder.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QList>
#include <QString>
#include <QVector>

#include <cstdint>
#include <expected>

namespace sak::ai {

/// The framing around a message: the 12-byte prelude and the 4-byte message CRC.
inline constexpr qint64 kAwsEventStreamFramingBytes = 16;
/// AWS's limit for one message's headers (128 KiB).
inline constexpr qint64 kAwsEventStreamMaxHeaderBytes = 128LL * 1024;

/// CRC-32 (IEEE 802.3, reflected, the one zlib computes), as the event stream uses it.
[[nodiscard]] quint32 awsEventStreamCrc32(QByteArrayView data, quint32 crc = 0);

struct AwsEventStreamHeader {
    QByteArray name;
    std::uint8_t type{0};
    /// A string or bytes value as it came; a number as decimal text; a boolean "true"/"false"; a
    /// UUID as 32 hex digits.
    QByteArray value;
};

struct AwsEventStreamMessage {
    QList<AwsEventStreamHeader> headers;
    QByteArray payload;

    /// The value of the header named @p name; empty when there is none.
    [[nodiscard]] QByteArray header(QByteArrayView name) const;
};

/// The SseEvent a wire reads for @p message (see the file comment).
[[nodiscard]] SseEvent awsEventStreamSseEvent(const AwsEventStreamMessage& message);

class AwsEventStreamDecoder {
public:
    explicit AwsEventStreamDecoder(SseLimits limits = {});

    /// Feed the next chunk; every message it completes is appended to @p messages. After an error
    /// the decoder refuses further input.
    [[nodiscard]] std::expected<void, QString> feed(QByteArrayView chunk,
                                                    QVector<AwsEventStreamMessage>* messages);
    /// The stream ended: refused when it ended inside a message.
    [[nodiscard]] std::expected<void, QString> finish();

private:
    /// The next whole message from the front of the buffer; empty (no error) while it is not all
    /// there yet.
    [[nodiscard]] std::expected<bool, QString> takeMessage(
        QVector<AwsEventStreamMessage>* messages);
    [[nodiscard]] std::expected<void, QString> fail(const QString& reason);

    SseLimits m_limits;
    QByteArray m_buffer;
    qint64 m_total{0};
    int m_messages{0};
    bool m_failed{false};
};

/// Parses the header block of one message (exposed for the decoder's tests).
[[nodiscard]] std::expected<QList<AwsEventStreamHeader>, QString> parseAwsEventStreamHeaders(
    QByteArrayView block);

}  // namespace sak::ai
