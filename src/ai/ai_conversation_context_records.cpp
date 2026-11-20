// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_conversation_context_records.cpp
/// @brief ConversationStore's context.jsonl records as given (AiChatContextStore's own rows), in
/// a translation unit of their own so ai_conversation_store.cpp does not grow.

#include "sak/ai/ai_conversation_files.h"
#include "sak/ai/ai_conversation_store.h"

#include <QDateTime>
#include <QJsonObject>
#include <QReadWriteLock>

namespace sak::ai {

using conversation_files::kContextFile;
using conversation_files::kMaxContextJsonlBytes;

bool ConversationStore::appendContextRecord(const QJsonObject& record, QString* error_message) {
    const QWriteLocker locker(&m_lock);
    if (!appendJsonLine(QString::fromLatin1(kContextFile), record, error_message)) {
        return false;
    }
    m_current_session.updated_at = QDateTime::currentDateTimeUtc();
    return writeManifest(error_message);
}

std::optional<QVector<QJsonObject>> ConversationStore::loadContextRecords(
    const QString& session_id, QString* error_message) const {
    const QString session_path = sessionPath(session_id);
    if (session_path.isEmpty()) {
        if (error_message != nullptr) {
            *error_message =
                QStringLiteral("Invalid AI session id for the chat's context: %1").arg(session_id);
        }
        return std::nullopt;
    }
    return loadSessionRecords(session_path,
                              QString::fromLatin1(kContextFile),
                              QStringLiteral("Chat context"),
                              kMaxContextJsonlBytes,
                              error_message);
}

}  // namespace sak::ai
