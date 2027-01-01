// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_conversation_record_log.h
/// @brief The one writer and reader of an AI session's JSONL record files (transcript.jsonl,
/// commands.jsonl, context.jsonl, turns.jsonl, items.jsonl). ConversationStore owns which file
/// and which session; this owns how a record reaches the disk and how it is read back:
///   - append: the record gets its timestamp and schema_version, is refused past the line cap or
///     the file's cap, and is appended in the session folder held without following a link, never
///     through a link at the file's name, and only while the file is still the length measured
///     (owner ruling 2026-11-11, F-L4-1);
///   - visit: every line is checked (cap, newline, JSON object, schema_version) and a file that
///     changes while it is read is refused, so a partial read is never presented as the file.

#include <QJsonObject>
#include <QString>

#include <functional>

namespace sak::ai::detail {

/// The schema_version every session record carries.
inline constexpr int kSessionRecordSchemaVersion = 1;
/// One record line, its newline included, is at most this long.
inline constexpr qint64 kMaxSessionRecordLineBytes = 4LL * 1024LL * 1024LL;
/// What one session search may read across all the files it visits.
inline constexpr qint64 kMaxSessionSearchAggregateBytes = 128LL * 1024LL * 1024LL;

/// One read of a record file.
struct SessionRecordVisit {
    QString path;
    /// The file's name in messages ("Transcript", "Turn history").
    QString label;
    qint64 file_cap{0};
    QString* error_message{nullptr};
    /// A search's running total of bytes read (capped at kMaxSessionSearchAggregateBytes); null
    /// outside a search.
    qint64* aggregate_bytes{nullptr};
};

using SessionRecordConsumer = std::function<void(const QJsonObject& record)>;

/// Hands every record of @p request's file to @p consume, in order. True when the file was read
/// whole, or does not exist; false, with the reason, on any refused line or read failure.
[[nodiscard]] bool visitSessionRecords(const SessionRecordVisit& request,
                                       const SessionRecordConsumer& consume);

/// Appends @p record to @p filename in @p session_path, at most @p file_cap bytes in all (0: the
/// file is not a session record file, refused).
[[nodiscard]] bool appendSessionRecord(const QString& session_path,
                                       const QString& filename,
                                       qint64 file_cap,
                                       QJsonObject record,
                                       QString* error_message);

}  // namespace sak::ai::detail
