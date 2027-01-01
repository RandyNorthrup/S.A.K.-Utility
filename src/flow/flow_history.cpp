// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_history.h"

#include "sak/flow/flow_file_io.h"
#include "sak/flow/flow_json.h"
#include "sak/flow/flow_schema.h"

#include <QDateTime>
#include <QJsonArray>

#include <algorithm>
#include <atomic>
#include <functional>
#include <string_view>

namespace sak::flow {

namespace {

constexpr int kRevisionTailLength = 8;
constexpr int kMicrosPerMilli = 1000;
constexpr int kMicroDigits = 6;
constexpr int kMaxVersionFiles = FlowHistory::kKeepVersions * 2;
/// Largest stored version read back, in bytes.
constexpr qint64 kMaxVersionBytes = qint64{1024} * 1024;

QString kJournalName() {
    return QStringLiteral("changes.jsonl");
}
QString kJsonSuffix() {
    return QStringLiteral(".json");
}

QString revisionTail(const QString& rev) {
    QString hex;
    for (const QChar ch : rev) {
        if ((ch >= u'0' && ch <= u'9') || (ch >= u'a' && ch <= u'f')) {
            hex.append(ch);
        }
    }
    return hex.right(kRevisionTailLength).rightJustified(kRevisionTailLength, u'0');
}

QJsonObject journalObject(const FlowJournalEntry& entry) {
    QJsonObject record{
        {QStringLiteral("at"), FlowHistory::nowIso()},
        {QStringLiteral("col"), collectionName(entry.collection)},
        {QStringLiteral("id"), entry.id},
        {QStringLiteral("action"), entry.action},
        {QStringLiteral("by"), entry.by},
        {QStringLiteral("title"), entry.title},
    };
    if (!entry.rev.isEmpty()) {
        record.insert(QStringLiteral("rev"), entry.rev);
    }
    if (!entry.prev.isEmpty()) {
        record.insert(QStringLiteral("prev"), entry.prev);
    }
    if (!entry.removed.isEmpty()) {
        record.insert(QStringLiteral("removed"), QJsonArray::fromStringList(entry.removed));
    }
    if (!entry.reason.isEmpty()) {
        record.insert(QStringLiteral("reason"), entry.reason);
    }
    return record;
}

/// A journal record as readChanges() returns it, or nothing for a line that is not one.
std::optional<QJsonObject> changeFromLine(const QByteArray& line) {
    const std::expected<QJsonObject, QString> parsed = FlowJson::parseObject(line);
    if (!parsed || !parsed->value(QStringLiteral("col")).isString() ||
        !parsed->value(QStringLiteral("id")).isString()) {
        return std::nullopt;
    }
    QJsonObject record = *parsed;
    for (const char* key : {"at", "action", "by"}) {
        if (!record.contains(QLatin1String(key))) {
            record.insert(QLatin1String(key),
                          key == std::string_view("action") ? QStringLiteral("edit") : QString());
        }
    }
    return record;
}

}  // namespace

QString FlowHistory::nowIso() {
    const QDateTime now = QDateTime::currentDateTime();
    return now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODate);
}

QString FlowHistory::versionName(const QString& rev) {
    static std::atomic<int> counter{0};
    const QDateTime now = QDateTime::currentDateTime();
    const int micros = (now.time().msec() * kMicrosPerMilli) + (counter++ % kMicrosPerMilli);
    return now.toString(QStringLiteral("yyyyMMdd-HHmmss-")) +
           QString::number(micros).rightJustified(kMicroDigits, u'0') + u'-' + revisionTail(rev);
}

std::expected<no_follow::HeldDirectory, QString> FlowHistory::documentFolder(
    FlowCollection collection, const QString& id, bool create) const {
    if (!FlowIds::valid(id)) {
        return std::unexpected(QStringLiteral("no such version"));
    }
    return m_root.descend(collectionName(collection) + u'/' + id, create);
}

std::expected<QStringList, QString> FlowHistory::versions(FlowCollection collection,
                                                          const QString& id) const {
    const QString path = m_root.filePath(collectionName(collection) + u'\\' + id);
    if (!FlowIds::valid(id) || no_follow::entryKind(path) == no_follow::EntryKind::Missing) {
        return QStringList();
    }
    const std::expected<no_follow::HeldDirectory, QString> folder =
        documentFolder(collection, id, false);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    const std::expected<QList<FlowFileEntry>, QString> files =
        listFlowFiles(*folder, kJsonSuffix(), kMaxVersionFiles);
    if (!files) {
        return std::unexpected(files.error());
    }
    QStringList names;
    for (const FlowFileEntry& file : *files) {
        const QString name = file.name.chopped(kJsonSuffix().size());
        if (FlowIds::validVersionName(name)) {
            names.append(name);
        }
    }
    std::ranges::sort(names, std::greater<>());
    return names;
}

bool FlowHistory::newestHolds(FlowCollection collection,
                              const QString& id,
                              const QStringList& have,
                              const QJsonObject& document,
                              const QString& rev) const {
    if (have.isEmpty() || !have.first().endsWith(u'-' + revisionTail(rev))) {
        return false;
    }
    const std::expected<QJsonObject, QString> newest = readVersion(collection, id, have.first());
    return newest && *newest == document;
}

std::expected<QString, QString> FlowHistory::keepVersion(FlowCollection collection,
                                                         const QString& id,
                                                         const std::optional<QJsonObject>& document,
                                                         const QByteArray& raw,
                                                         const QString& rev) const {
    const std::expected<QStringList, QString> have = versions(collection, id);
    if (!have) {
        return std::unexpected(have.error());
    }
    if (document && newestHolds(collection, id, *have, *document, rev)) {
        return QString();
    }
    const std::expected<no_follow::HeldDirectory, QString> folder =
        documentFolder(collection, id, true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    QString name = versionName(rev);
    const QByteArray bytes = document ? FlowSchema::canonicalBytes(collection, *document) : raw;
    if (auto wrote =
            writeFlowFile(*folder, name + kJsonSuffix(), bytes, no_follow::Publish::NoReplace);
        !wrote) {
        return std::unexpected(wrote.error());
    }
    for (qsizetype index = kKeepVersions - 1; index < have->size(); ++index) {
        if (auto removed = removeFlowFile(*folder, have->at(index) + kJsonSuffix()); !removed) {
            return std::unexpected(removed.error());
        }
    }
    return name;
}

std::expected<QJsonObject, QString> FlowHistory::readVersion(FlowCollection collection,
                                                             const QString& id,
                                                             const QString& version) const {
    if (!FlowIds::validVersionName(version)) {
        return std::unexpected(QStringLiteral("no such version"));
    }
    const std::expected<no_follow::HeldDirectory, QString> folder =
        documentFolder(collection, id, false);
    if (!folder) {
        return std::unexpected(QStringLiteral("no such version"));
    }
    const FlowFileRead read = readFlowFile(*folder, version + kJsonSuffix(), kMaxVersionBytes);
    if (read.status == FlowReadStatus::Missing) {
        return std::unexpected(QStringLiteral("no such version"));
    }
    if (read.status == FlowReadStatus::Failed) {
        return std::unexpected(read.error);
    }
    return FlowJson::parseObject(read.bytes);
}

std::expected<void, QString> FlowHistory::journal(const FlowJournalEntry& entry) const {
    return appendFlowLines(m_root, kJournalName(), {FlowJson::line(journalObject(entry))});
}

std::expected<QVector<QJsonObject>, QString> FlowHistory::readChanges(int limit) const {
    const FlowFileRead read = readFlowFile(m_root, kJournalName(), kMaxJournalBytes);
    if (read.status == FlowReadStatus::Missing) {
        return QVector<QJsonObject>();
    }
    if (read.status == FlowReadStatus::Failed) {
        return std::unexpected(read.error);
    }
    // Only LF ends a record: a record's text may hold U+2028, which other splitters break on.
    QList<QByteArray> lines = read.bytes.split('\n');
    if (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    QVector<QJsonObject> rows;
    const qsizetype first = std::max<qsizetype>(0, lines.size() - std::max(limit, 0));
    for (qsizetype index = lines.size() - 1; index >= first; --index) {
        QByteArray line = lines.at(index);
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        if (std::optional<QJsonObject> record = changeFromLine(line)) {
            rows.append(*record);
        }
    }
    return rows;
}

}  // namespace sak::flow
