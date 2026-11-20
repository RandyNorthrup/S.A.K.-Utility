// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_human_gate_store.h"

#include "sak/app_paths.h"
#include "sak/format_utils.h"
#include "sak/no_follow_fs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QUuid>

#include <utility>

namespace sak::ai {
namespace {

constexpr auto kHumanGatesFile = "human_gates.jsonl";
constexpr qsizetype kGeneratedGateIdChars = 12;
// A human-gate log holds a handful of small JSONL records. A file larger than this is
// corruption or a resource-exhaustion attempt against the elevated app; refuse to read it
// wholesale rather than risk an unbounded allocation.
constexpr qint64 kMaxGateLogBytes = 32LL * 1024 * 1024;

bool appendJsonLine(const QString& path, const QJsonObject& object, QString& error_message) {
    // The folder is created and held without following a link, and the record is appended
    // without following a link at the file's name (owner ruling 2026-11-11, F-L4-1). A partial
    // record is cut back by appendToFile: otherwise loadGates skips the malformed line and an
    // already-approved gate resolves back to its older pending record on next start.
    const QFileInfo info(path);
    const auto folder = sak::app_paths::holdFolder(info.absolutePath(), true);
    if (!folder) {
        error_message = QStringLiteral("Could not create human-gate directory: %1 (%2)")
                            .arg(info.absolutePath(), folder.error());
        return false;
    }
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n';
    if (const auto appended = sak::no_follow::appendToFile(*folder, info.fileName(), payload);
        !appended) {
        error_message = QStringLiteral("Could not append human-gate log: %1").arg(appended.error());
        return false;
    }
    return true;
}

// Parse every non-blank JSONL record from an already-open, size-checked log. A corrupt record
// is not silently dropped: it is counted so the caller learns the load was incomplete instead
// of trusting a truncated gate history.
QVector<AiHumanGate> parseGateLog(QFile& file, qint64& malformed_lines) {
    QVector<AiHumanGate> gates;
    while (!file.atEnd()) {
        const QByteArray trimmed = file.readLine().trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }
        QJsonParseError parse_error{};
        const auto doc = QJsonDocument::fromJson(trimmed, &parse_error);
        if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
            ++malformed_lines;
            continue;
        }
        gates.append(AiHumanGate::fromJson(doc.object()));
    }
    return gates;
}

}  // namespace

AiHumanGateStore::AiHumanGateStore(QString session_dir) : m_session_dir(std::move(session_dir)) {}

void AiHumanGateStore::setSessionDirectory(const QString& session_dir) {
    m_session_dir = session_dir;
}

QString AiHumanGateStore::sessionDirectory() const {
    return m_session_dir;
}

QString AiHumanGateStore::gateLogPath() const {
    return m_session_dir.isEmpty()
               ? QString()
               : QDir(m_session_dir).filePath(QString::fromLatin1(kHumanGatesFile));
}

bool AiHumanGateStore::appendGate(AiHumanGate& gate, QString& error_message) const {
    error_message.clear();
    if (m_session_dir.isEmpty()) {
        error_message = QStringLiteral("Human-gate store has no session directory");
        return false;
    }
    if (gate.gate_id.isEmpty()) {
        gate.gate_id = QStringLiteral("gate_%1").arg(
            QUuid::createUuid().toString(QUuid::WithoutBraces).left(kGeneratedGateIdChars));
    }
    if (!gate.created_utc.isValid()) {
        gate.created_utc = QDateTime::currentDateTimeUtc();
    }
    if (!gate.isPending() && !gate.resolved_utc.isValid()) {
        gate.resolved_utc = QDateTime::currentDateTimeUtc();
    }
    return appendJsonLine(gateLogPath(), gate.toJson(), error_message);
}

QVector<AiHumanGate> AiHumanGateStore::loadGates(QString& error_message) const {
    error_message.clear();
    QVector<AiHumanGate> gates;
    if (m_session_dir.isEmpty()) {
        // A store with no session directory cannot be read; surface it rather than returning
        // an empty set that is indistinguishable from a legitimately empty log.
        error_message = QStringLiteral("Human-gate store has no session directory");
        return gates;
    }
    QFile file(gateLogPath());
    if (!file.exists()) {
        return gates;
    }
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        error_message = QStringLiteral("Could not read human-gate log: %1").arg(file.errorString());
        return gates;
    }
    if (file.size() > kMaxGateLogBytes) {
        error_message =
            QStringLiteral("Human-gate log is too large to read: %1 bytes").arg(file.size());
        return gates;
    }
    qint64 malformed_lines = 0;
    gates = parseGateLog(file, malformed_lines);
    if (file.error() != QFileDevice::NoError) {
        // A mid-stream I/O failure means the returned set is incomplete; do not present a
        // truncated read as a complete, authoritative gate history.
        error_message = QStringLiteral("Human-gate log read failed: %1").arg(file.errorString());
        return gates;
    }
    if (malformed_lines > 0) {
        error_message = QStringLiteral("Human-gate log has %1")
                            .arg(countOf(malformed_lines,
                                         QStringLiteral("unreadable record"),
                                         QStringLiteral("unreadable records")));
    }
    return gates;
}

AiHumanGate AiHumanGateStore::latestPendingGate(QString& error_message) const {
    const QVector<AiHumanGate> gates = loadGates(error_message);
    QHash<QString, AiHumanGate> latest_by_id;
    for (const auto& gate : gates) {
        // Only a record with a recognized lifecycle status may become the latest state for
        // a gate_id. A record whose status is missing/empty/unknown is malformed and is
        // ignored, so it cannot silently overwrite (resolve) a valid pending gate.
        if (!gate.gate_id.isEmpty() && isKnownHumanGateStatus(gate.status)) {
            latest_by_id.insert(gate.gate_id, gate);
        }
    }
    for (auto it = gates.crbegin(); it != gates.crend(); ++it) {
        if (it->gate_id.isEmpty()) {
            continue;
        }
        const AiHumanGate latest = latest_by_id.value(it->gate_id);
        if (latest.isPending()) {
            return latest;
        }
    }
    return {};
}

}  // namespace sak::ai
