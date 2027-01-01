// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_aws_event_stream.h"

#include <array>

namespace sak::ai {

namespace {

constexpr quint32 kCrc32Polynomial = 0xED'B8'83'20U;  // IEEE 802.3, reflected
constexpr int kBitsPerByte = 8;
constexpr qsizetype kPreludeBytes = 12;
constexpr qsizetype kLengthFieldsBytes = 8;
constexpr qsizetype kCrcBytes = 4;
constexpr qsizetype kUuidBytes = 16;
constexpr unsigned kByteMask = 0xFFU;
/// One table entry per byte value.
constexpr size_t kCrcTableSize = 256;
/// The widths of the encoding's 16- and 32-bit fields.
constexpr qsizetype kUint16Bytes = 2;
constexpr qsizetype kUint32Bytes = 4;

// The header value types of the event-stream encoding.
constexpr std::uint8_t kBoolTrue = 0;
constexpr std::uint8_t kBoolFalse = 1;
constexpr std::uint8_t kByte = 2;
constexpr std::uint8_t kInt16 = 3;
constexpr std::uint8_t kInt32 = 4;
constexpr std::uint8_t kInt64 = 5;
constexpr std::uint8_t kBytes = 6;
constexpr std::uint8_t kString = 7;
constexpr std::uint8_t kTimestamp = 8;
constexpr std::uint8_t kUuid = 9;

constexpr std::array<quint32, kCrcTableSize> makeCrcTable() {
    std::array<quint32, kCrcTableSize> table{};
    for (quint32 index = 0; index < table.size(); ++index) {
        quint32 value = index;
        for (int bit = 0; bit < kBitsPerByte; ++bit) {
            value = (value & 1U) != 0 ? (value >> 1U) ^ kCrc32Polynomial : value >> 1U;
        }
        table.at(index) = value;
    }
    return table;
}

constexpr std::array<quint32, kCrcTableSize> kCrcTable = makeCrcTable();

/// The unsigned big-endian integer of @p count bytes at @p data.
quint64 readBigEndian(const char* data, qsizetype count) {
    quint64 value = 0;
    for (qsizetype index = 0; index < count; ++index) {
        value = (value << static_cast<unsigned>(kBitsPerByte)) |
                (static_cast<unsigned char>(data[index]) & kByteMask);
    }
    return value;
}

/// The size of a fixed-size value of @p type; -1 for a type that carries its own length or is
/// unknown.
qsizetype fixedValueBytes(std::uint8_t type) {
    switch (type) {
    case kBoolTrue:
    case kBoolFalse:
        return 0;
    case kByte:
        return 1;
    case kInt16:
        return kUint16Bytes;
    case kInt32:
        return kUint32Bytes;
    case kInt64:
    case kTimestamp:
        return kBitsPerByte;
    case kUuid:
        return kUuidBytes;
    default:
        return -1;
    }
}

/// A fixed-size value as text: booleans by name, numbers as signed decimals, a UUID as hex.
QByteArray fixedValueText(std::uint8_t type, QByteArrayView bytes) {
    switch (type) {
    case kBoolTrue:
        return QByteArrayLiteral("true");
    case kBoolFalse:
        return QByteArrayLiteral("false");
    case kByte:
        return QByteArray::number(static_cast<qint8>(bytes.at(0)));
    case kInt16:
        return QByteArray::number(static_cast<qint16>(readBigEndian(bytes.data(), kUint16Bytes)));
    case kInt32:
        return QByteArray::number(static_cast<qint32>(readBigEndian(bytes.data(), kUint32Bytes)));
    case kUuid:
        return bytes.toByteArray().toHex();
    default:
        return QByteArray::number(static_cast<qint64>(readBigEndian(bytes.data(), kBitsPerByte)));
    }
}

/// Why a prelude may not be trusted: its checksum, a total outside the framing and @p frame_limit,
/// or headers the message cannot hold; empty when it may.
QString preludeRefusal(QByteArrayView prelude, qint64 frame_limit);

}  // namespace

quint32 awsEventStreamCrc32(QByteArrayView data, quint32 crc) {
    quint32 value = ~crc;
    for (const char byte : data) {
        value = kCrcTable.at((value ^ static_cast<unsigned char>(byte)) & kByteMask) ^
                (value >> static_cast<unsigned>(kBitsPerByte));
    }
    return ~value;
}

QByteArray AwsEventStreamMessage::header(QByteArrayView name) const {
    for (const AwsEventStreamHeader& entry : headers) {
        if (entry.name == name) {
            return entry.value;
        }
    }
    return {};
}

SseEvent awsEventStreamSseEvent(const AwsEventStreamMessage& message) {
    const QByteArray type = message.header(":message-type");
    if (type == "exception") {
        return {.event = "exception:" + message.header(":exception-type"), .data = message.payload};
    }
    if (type == "error") {
        return {
            .event = "error:" + message.header(":error-code"),
            .data = message.header(":error-message"),
        };
    }
    return {.event = message.header(":event-type"), .data = message.payload};
}

std::expected<QList<AwsEventStreamHeader>, QString> parseAwsEventStreamHeaders(
    QByteArrayView block) {
    QList<AwsEventStreamHeader> headers;
    qsizetype at = 0;
    const auto overrun = [] {
        return std::unexpected(QStringLiteral("An event-stream header runs past its block"));
    };
    while (at < block.size()) {
        const auto name_bytes = static_cast<qsizetype>(static_cast<unsigned char>(block.at(at)));
        if (name_bytes == 0 || at + 1 + name_bytes + 1 > block.size()) {
            return overrun();
        }
        AwsEventStreamHeader header;
        header.name = block.mid(at + 1, name_bytes).toByteArray();
        at += 1 + name_bytes;
        header.type = static_cast<std::uint8_t>(block.at(at));
        ++at;
        if (header.type == kBytes || header.type == kString) {
            if (at + kUint16Bytes > block.size()) {
                return overrun();
            }
            const auto value_bytes =
                static_cast<qsizetype>(readBigEndian(block.data() + at, kUint16Bytes));
            at += kUint16Bytes;
            if (at + value_bytes > block.size()) {
                return overrun();
            }
            header.value = block.mid(at, value_bytes).toByteArray();
            at += value_bytes;
        } else {
            const qsizetype value_bytes = fixedValueBytes(header.type);
            if (value_bytes < 0) {
                return std::unexpected(
                    QStringLiteral("An event-stream header has an unknown type %1")
                        .arg(int{header.type}));
            }
            if (at + value_bytes > block.size()) {
                return overrun();
            }
            header.value = fixedValueText(header.type, block.mid(at, value_bytes));
            at += value_bytes;
        }
        headers.append(header);
    }
    return headers;
}

namespace {

QString preludeRefusal(QByteArrayView prelude, qint64 frame_limit) {
    const auto total = static_cast<qint64>(readBigEndian(prelude.data(), 4));
    const auto header_bytes = static_cast<qint64>(readBigEndian(prelude.data() + 4, 4));
    const auto prelude_crc =
        static_cast<quint32>(readBigEndian(prelude.data() + kLengthFieldsBytes, kCrcBytes));
    // The prelude is checked before its lengths are trusted for anything.
    if (awsEventStreamCrc32(prelude.first(kLengthFieldsBytes)) != prelude_crc) {
        return QStringLiteral("An event-stream message's prelude checksum failed");
    }
    if (total < kAwsEventStreamFramingBytes || total > frame_limit) {
        return QStringLiteral("An event-stream message's length is outside its limits");
    }
    if (header_bytes > kAwsEventStreamMaxHeaderBytes ||
        header_bytes > total - kAwsEventStreamFramingBytes) {
        return QStringLiteral("An event-stream message's headers do not fit in the message");
    }
    return {};
}

}  // namespace

AwsEventStreamDecoder::AwsEventStreamDecoder(SseLimits limits) : m_limits(limits) {}

std::expected<void, QString> AwsEventStreamDecoder::fail(const QString& reason) {
    m_failed = true;
    m_buffer.clear();
    return std::unexpected(reason);
}

std::expected<void, QString> AwsEventStreamDecoder::feed(QByteArrayView chunk,
                                                         QVector<AwsEventStreamMessage>* messages) {
    if (m_failed) {
        return std::unexpected(QStringLiteral("The event stream was already refused"));
    }
    m_total += chunk.size();
    if (m_total > m_limits.total_bytes) {
        return fail(QStringLiteral("The event stream is larger than its limit"));
    }
    m_buffer.append(chunk.data(), chunk.size());
    for (;;) {
        const std::expected<bool, QString> taken = takeMessage(messages);
        if (!taken) {
            return fail(taken.error());
        }
        if (!*taken) {
            return {};
        }
    }
}

std::expected<bool, QString> AwsEventStreamDecoder::takeMessage(
    QVector<AwsEventStreamMessage>* messages) {
    if (m_buffer.size() < kPreludeBytes) {
        return false;
    }
    const QByteArrayView prelude(m_buffer.constData(), kPreludeBytes);
    if (const QString refusal = preludeRefusal(prelude, m_limits.frame_bytes); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    const auto total = static_cast<qint64>(readBigEndian(m_buffer.constData(), 4));
    const auto header_bytes = static_cast<qint64>(readBigEndian(m_buffer.constData() + 4, 4));
    if (m_buffer.size() < total) {
        return false;
    }
    const auto message_crc =
        static_cast<quint32>(readBigEndian(m_buffer.constData() + total - kCrcBytes, kCrcBytes));
    if (awsEventStreamCrc32(QByteArrayView(m_buffer.constData(), total - kCrcBytes)) !=
        message_crc) {
        return std::unexpected(QStringLiteral("An event-stream message's checksum failed"));
    }
    if (++m_messages > m_limits.frames) {
        return std::unexpected(QStringLiteral("The event stream has more messages than its limit"));
    }
    const QByteArrayView body(m_buffer.constData() + kPreludeBytes,
                              total - kAwsEventStreamFramingBytes);
    auto headers = parseAwsEventStreamHeaders(body.first(header_bytes));
    if (!headers) {
        return std::unexpected(headers.error());
    }
    AwsEventStreamMessage message;
    message.headers = std::move(*headers);
    message.payload = body.sliced(header_bytes).toByteArray();
    messages->append(message);
    m_buffer.remove(0, total);
    return true;
}

std::expected<void, QString> AwsEventStreamDecoder::finish() {
    if (m_failed) {
        return std::unexpected(QStringLiteral("The event stream was already refused"));
    }
    if (!m_buffer.isEmpty()) {
        return fail(QStringLiteral("The event stream ended inside a message"));
    }
    return {};
}

}  // namespace sak::ai
