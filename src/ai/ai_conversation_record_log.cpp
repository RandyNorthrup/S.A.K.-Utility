// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_conversation_record_log.h"

#include "sak/app_paths.h"
#include "sak/no_follow_fs.h"
#include "sak/reused_line_buffer.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>

#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

namespace sak::ai::detail {

namespace {

void setError(QString* error_message, const QString& message) {
    if (error_message != nullptr) {
        *error_message = message;
    }
}

enum class JsonlVisitOpenResult : std::uint8_t {
    Missing,
    Ready,
    Failed,
};

JsonlVisitOpenResult openJsonlForVisit(const SessionRecordVisit& request,
                                       QFile* file,
                                       qint64* initial_size) {
    const QFileInfo info(request.path);
    if (!info.exists()) {
        if (request.error_message != nullptr) {
            request.error_message->clear();
        }
        return JsonlVisitOpenResult::Missing;
    }
    *initial_size = info.size();
    if (*initial_size < 0 || *initial_size > request.file_cap) {
        setError(request.error_message,
                 QStringLiteral("%1 exceeds the %2-byte file cap")
                     .arg(request.label)
                     .arg(request.file_cap));
        return JsonlVisitOpenResult::Failed;
    }
    if (request.aggregate_bytes != nullptr &&
        *request.aggregate_bytes > kMaxSessionSearchAggregateBytes - *initial_size) {
        setError(request.error_message,
                 QStringLiteral("Session search input exceeds the %1-byte aggregate cap")
                     .arg(kMaxSessionSearchAggregateBytes));
        return JsonlVisitOpenResult::Failed;
    }
    file->setFileName(request.path);
    if (!file->open(QIODevice::ReadOnly)) {
        setError(request.error_message,
                 QStringLiteral("Could not read %1: %2")
                     .arg(request.label.toLower(), file->errorString()));
        return JsonlVisitOpenResult::Failed;
    }
    return JsonlVisitOpenResult::Ready;
}

QString validateJsonlLine(const QByteArray& raw_line,
                          const QFile* file,
                          const QString& label,
                          qint64 line_number) {
    if (file->error() != QFileDevice::NoError) {
        return QStringLiteral("Could not read %1 line %2: %3")
            .arg(label.toLower())
            .arg(line_number)
            .arg(file->errorString());
    }
    if (raw_line.size() > kMaxSessionRecordLineBytes ||
        (!raw_line.endsWith('\n') && !file->atEnd())) {
        return QStringLiteral("%1 line %2 exceeds the %3-byte line cap")
            .arg(label)
            .arg(line_number)
            .arg(kMaxSessionRecordLineBytes);
    }
    if (!raw_line.endsWith('\n')) {
        return QStringLiteral("%1 line %2 is truncated (missing newline)")
            .arg(label)
            .arg(line_number);
    }
    return {};
}

std::optional<QJsonObject> parseJsonlObject(const QByteArray& raw_line,
                                            const QString& label,
                                            qint64 line_number,
                                            QString* error_message) {
    QJsonParseError parse_error;
    const QJsonDocument document = QJsonDocument::fromJson(raw_line.trimmed(), &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        setError(
            error_message,
            QStringLiteral("%1 line %2 is not a valid JSON object").arg(label).arg(line_number));
        return std::nullopt;
    }
    QJsonObject object = document.object();
    const QJsonValue schema = object.value(QStringLiteral("schema_version"));
    if (!schema.isDouble() ||
        schema.toDouble() != static_cast<double>(kSessionRecordSchemaVersion)) {
        setError(error_message,
                 QStringLiteral("%1 line %2 has unsupported schema_version")
                     .arg(label)
                     .arg(line_number));
        return std::nullopt;
    }
    return object;
}

bool finishJsonlVisit(const QFile* file,
                      const SessionRecordVisit& request,
                      qint64 initial_size,
                      qint64 loaded_bytes) {
    if (file->size() != initial_size || loaded_bytes != initial_size) {
        setError(request.error_message,
                 QStringLiteral("%1 changed while it was being read").arg(request.label));
        return false;
    }
    if (request.aggregate_bytes != nullptr) {
        *request.aggregate_bytes += initial_size;
    }
    if (request.error_message != nullptr) {
        request.error_message->clear();
    }
    return true;
}

}  // namespace

bool visitSessionRecords(const SessionRecordVisit& request, const SessionRecordConsumer& consume) {
    QFile file;
    qint64 initial_size = 0;
    const JsonlVisitOpenResult opened = openJsonlForVisit(request, &file, &initial_size);
    if (opened != JsonlVisitOpenResult::Ready) {
        return opened == JsonlVisitOpenResult::Missing;
    }
    qint64 loaded_bytes = 0;
    qint64 line_number = 0;
    // One byte past the cap, so a line over it is seen and refused.
    QByteArray line_buffer = sak::makeLineBuffer(kMaxSessionRecordLineBytes + 1);
    while (!file.atEnd()) {
        ++line_number;
        const QByteArray raw_line = sak::readLineIntoBuffer(file, line_buffer);
        loaded_bytes += raw_line.size();
        const QString line_error = validateJsonlLine(raw_line, &file, request.label, line_number);
        if (!line_error.isEmpty()) {
            setError(request.error_message, line_error);
            return false;
        }
        const auto object =
            parseJsonlObject(raw_line, request.label, line_number, request.error_message);
        if (!object.has_value()) {
            return false;
        }
        consume(*object);
    }
    return finishJsonlVisit(&file, request, initial_size, loaded_bytes);
}

namespace {

struct JsonlAppendPlan {
    QString path;
    QByteArray payload;
    qint64 current_size{0};
};

std::optional<JsonlAppendPlan> planJsonlAppend(const QString& session_path,
                                               const QString& filename,
                                               qint64 file_cap,
                                               const QJsonObject& object,
                                               QString* error_message) {
    JsonlAppendPlan plan;
    plan.path = QDir(session_path).filePath(filename);
    plan.payload = QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    if (plan.payload.size() > kMaxSessionRecordLineBytes) {
        setError(error_message,
                 QStringLiteral("%1 exceeds the %2-byte line cap")
                     .arg(filename)
                     .arg(kMaxSessionRecordLineBytes));
        return std::nullopt;
    }
    if (file_cap == 0) {
        setError(error_message,
                 QStringLiteral("Unsupported AI session JSONL file: %1").arg(filename));
        return std::nullopt;
    }
    const QFileInfo info(plan.path);
    plan.current_size = info.exists() ? info.size() : 0;
    if (plan.current_size < 0 || plan.current_size > file_cap - plan.payload.size()) {
        setError(error_message,
                 QStringLiteral("%1 exceeds the %2-byte file cap").arg(filename).arg(file_cap));
        return std::nullopt;
    }
    return plan;
}

bool executeJsonlAppend(const JsonlAppendPlan& plan,
                        const QString& filename,
                        QString* error_message) {
    // In the session folder held without following a link, never through a link at the name,
    // and only while the file is still the length the plan measured (F-L4-1).
    const auto folder = sak::app_paths::holdFolder(QFileInfo(plan.path).absolutePath(), false);
    const std::expected<void, QString> appended =
        folder ? sak::no_follow::appendToFile(
                     *folder, QFileInfo(plan.path).fileName(), plan.payload, plan.current_size)
               : std::expected<void, QString>(std::unexpected(folder.error()));
    if (appended) {
        return true;
    }
    setError(error_message,
             QStringLiteral("Could not append %1: %2").arg(filename, appended.error()));
    return false;
}

}  // namespace

bool appendSessionRecord(const QString& session_path,
                         const QString& filename,
                         qint64 file_cap,
                         QJsonObject record,
                         QString* error_message) {
    record.insert(QStringLiteral("timestamp"),
                  QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    record.insert(QStringLiteral("schema_version"), kSessionRecordSchemaVersion);
    const auto plan = planJsonlAppend(session_path, filename, file_cap, record, error_message);
    return plan.has_value() && executeJsonlAppend(*plan, filename, error_message);
}

}  // namespace sak::ai::detail
