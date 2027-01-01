// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file aws_event_stream_frames.h
/// @brief AWS event-stream messages built for tests (ai_aws_event_stream.h's framing).
///
/// A message is the prelude (total length, headers length, their CRC32), string headers, the
/// payload and the message CRC32, all big-endian, as the AWS SDKs' event stream encoding writes
/// it. The CRC is the product's awsEventStreamCrc32, which test_ai_aws_event_stream proves on its
/// own against AWS's published encoded messages first.

#pragma once

#include "sak/ai/ai_aws_event_stream.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>

#include <utility>

namespace sak::test {

inline constexpr char kAwsStringHeaderType = 7;
inline constexpr unsigned kAwsByteMask = 0xFFU;
inline constexpr int kAwsBitsPerByte = 8;

/// @p value as @p bytes big-endian bytes.
[[nodiscard]] inline QByteArray awsBigEndian(quint64 value, int bytes) {
    QByteArray out(bytes, '\0');
    for (int index = bytes - 1; index >= 0; --index) {
        out[index] = static_cast<char>(value & kAwsByteMask);
        value >>= static_cast<unsigned>(kAwsBitsPerByte);
    }
    return out;
}

/// One header block of string headers.
[[nodiscard]] inline QByteArray awsStringHeaders(
    const QList<std::pair<QByteArray, QByteArray>>& headers) {
    QByteArray block;
    for (const auto& [name, value] : headers) {
        block += static_cast<char>(name.size());
        block += name;
        block += kAwsStringHeaderType;
        block += awsBigEndian(static_cast<quint64>(value.size()), 2);
        block += value;
    }
    return block;
}

/// A whole message around @p header_block and @p payload, with both CRCs right. @p total_override
/// replaces the total length written in the prelude (its CRC still matching), for bounds tests.
[[nodiscard]] inline QByteArray awsFrame(const QByteArray& header_block,
                                         const QByteArray& payload,
                                         qint64 total_override = -1) {
    const qint64 total = total_override >= 0 ? total_override
                                             : sak::ai::kAwsEventStreamFramingBytes +
                                                   header_block.size() + payload.size();
    QByteArray message = awsBigEndian(static_cast<quint64>(total), 4) +
                         awsBigEndian(static_cast<quint64>(header_block.size()), 4);
    message += awsBigEndian(sak::ai::awsEventStreamCrc32(message), 4);
    message += header_block;
    message += payload;
    message += awsBigEndian(sak::ai::awsEventStreamCrc32(message), 4);
    return message;
}

/// An "event" message of @p event_type carrying @p payload (Bedrock's ConverseStream form).
[[nodiscard]] inline QByteArray awsEventFrame(const QByteArray& event_type,
                                              const QByteArray& payload) {
    return awsFrame(awsStringHeaders({{":event-type", event_type},
                                      {":content-type", "application/json"},
                                      {":message-type", "event"}}),
                    payload);
}

/// An "exception" message of @p exception_type with a {"message": ...} payload.
[[nodiscard]] inline QByteArray awsExceptionFrame(const QByteArray& exception_type,
                                                  const QByteArray& message) {
    const QByteArray payload =
        QJsonDocument(QJsonObject{{QStringLiteral("message"), QString::fromUtf8(message)}})
            .toJson(QJsonDocument::Compact);
    return awsFrame(awsStringHeaders({{":exception-type", exception_type},
                                      {":content-type", "application/json"},
                                      {":message-type", "exception"}}),
                    payload);
}

/// A capture's events ({"event": type, "data": {...}}) as the event-stream bytes Bedrock sends.
[[nodiscard]] inline QByteArray awsEventStreamOf(const QJsonArray& events) {
    QByteArray bytes;
    for (const QJsonValue& value : events) {
        const QJsonObject event = value.toObject();
        bytes += awsEventFrame(event.value(QStringLiteral("event")).toString().toUtf8(),
                               QJsonDocument(event.value(QStringLiteral("data")).toObject())
                                   .toJson(QJsonDocument::Compact));
    }
    return bytes;
}

}  // namespace sak::test
