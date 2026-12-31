// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_change_log.h"

#include "sak/ai/ai_secret_redaction.h"
#include "sak/flow/flow_file_io.h"
#include "sak/flow/flow_json.h"

#include <QCryptographicHash>
#include <QDateTime>

#include <algorithm>

namespace sak::flow {

namespace {

constexpr int kLineHashLength = 24;
constexpr int kNoteLength = 400;

QString now() {
    const QDateTime time = QDateTime::currentDateTime();
    return time.toOffsetFromUtc(time.offsetFromUtc()).toString(Qt::ISODate);
}

QString lineHash(const QByteArray& line) {
    return QString::fromLatin1(
        QCryptographicHash::hash(line, QCryptographicHash::Sha256).toHex().left(kLineHashLength));
}

QString fileName() {
    return QString::fromLatin1(FlowChangeLog::kFileName);
}

FlowChangeItem itemFromJson(const QJsonObject& object) {
    FlowChangeItem item;
    item.id = object.value(QStringLiteral("id")).toString();
    item.at = object.value(QStringLiteral("at")).toString();
    item.run_id = object.value(QStringLiteral("run")).toString();
    item.flow_id = object.value(QStringLiteral("flow")).toString();
    item.node_id = object.value(QStringLiteral("node")).toString();
    item.tool = object.value(QStringLiteral("tool")).toString();
    item.operation = object.value(QStringLiteral("operation")).toString();
    item.command = object.value(QStringLiteral("command")).toString();
    item.elevated = object.value(QStringLiteral("elevated")).toBool();
    item.exit_code = object.value(QStringLiteral("exit")).toInt(-1);
    item.policy_class = object.value(QStringLiteral("class")).toString();
    item.approval = object.value(QStringLiteral("approval")).toString();
    item.restore_point = object.value(QStringLiteral("restorePoint")).toString();
    item.target = object.value(QStringLiteral("target")).toString();
    item.undo = object.value(QStringLiteral("undo")).toString();
    item.status = object.value(QStringLiteral("status")).toString();
    return item;
}

/// The log's lines, each checked against the hash its successor carries.
std::expected<QList<QByteArray>, QString> chainedLines(const no_follow::HeldDirectory& folder) {
    const FlowFileRead read = readFlowFile(folder, fileName(), FlowChangeLog::kMaxLogBytes);
    if (read.status == FlowReadStatus::Missing) {
        return QList<QByteArray>();
    }
    if (read.status == FlowReadStatus::Failed) {
        return std::unexpected(read.error);
    }
    QList<QByteArray> lines = read.bytes.split('\n');
    if (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    QString previous;
    for (qsizetype index = 0; index < lines.size(); ++index) {
        const std::expected<QJsonObject, QString> record = FlowJson::parseObject(lines.at(index));
        if (!record || record->value(QStringLiteral("prev")).toString() != previous) {
            return std::unexpected(
                QStringLiteral("the change log was altered at line %1: it no longer matches the "
                               "line before it")
                    .arg(index + 1));
        }
        previous = lineHash(lines.at(index));
    }
    return lines;
}

}  // namespace

QJsonObject FlowChangeItem::toJson() const {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("item")},
        {QStringLiteral("id"), id},
        {QStringLiteral("at"), at},
        {QStringLiteral("run"), run_id},
        {QStringLiteral("flow"), flow_id},
        {QStringLiteral("node"), node_id},
        {QStringLiteral("tool"), tool},
        {QStringLiteral("operation"), operation},
        {QStringLiteral("command"), command},
        {QStringLiteral("elevated"), elevated},
        {QStringLiteral("exit"), exit_code},
        {QStringLiteral("class"), policy_class},
        {QStringLiteral("approval"), approval},
        {QStringLiteral("restorePoint"), restore_point},
        {QStringLiteral("target"), target},
        {QStringLiteral("undo"), undo},
        {QStringLiteral("status"), status},
    };
}

bool FlowChangeLog::validUpdateStatus(const QString& status) {
    return status == QLatin1String("verified") || status == QLatin1String("reverted") ||
           status == QLatin1String("failed");
}

std::expected<QString, QString> FlowChangeLog::lastHash(int* count) const {
    const std::expected<QList<QByteArray>, QString> lines = chainedLines(m_folder);
    if (!lines) {
        return std::unexpected(lines.error());
    }
    *count = static_cast<int>(lines->size());
    return lines->isEmpty() ? QString() : lineHash(lines->last());
}

std::expected<void, QString> FlowChangeLog::appendRecord(QJsonObject record) const {
    int count = 0;
    const std::expected<QString, QString> previous = lastHash(&count);
    if (!previous) {
        return std::unexpected(previous.error());
    }
    record.insert(QStringLiteral("prev"), *previous);
    return appendFlowLines(m_folder, fileName(), {FlowJson::line(record)});
}

std::expected<QString, QString> FlowChangeLog::append(FlowChangeItem item) const {
    if (item.status != QLatin1String("succeeded") && item.status != QLatin1String("failed")) {
        return std::unexpected(QStringLiteral("a change is recorded as succeeded or failed"));
    }
    int count = 0;
    if (auto previous = lastHash(&count); !previous) {
        return std::unexpected(previous.error());
    }
    item.id = QStringLiteral("c%1").arg(count + 1);
    item.at = now();
    item.command = ai::redactSecrets(item.command);
    if (auto written = appendRecord(item.toJson()); !written) {
        return std::unexpected(written.error());
    }
    return item.id;
}

std::expected<void, QString> FlowChangeLog::update(const QString& item_id,
                                                   const QString& status,
                                                   const QString& note) const {
    if (!validUpdateStatus(status)) {
        return std::unexpected(
            QStringLiteral("a change can be marked verified, reverted or failed"));
    }
    const std::expected<QVector<FlowChangeItem>, QString> items = read();
    if (!items) {
        return std::unexpected(items.error());
    }
    const bool known =
        std::any_of(items->cbegin(), items->cend(), [&item_id](const FlowChangeItem& item) {
            return item.id == item_id;
        });
    if (!known) {
        return std::unexpected(QStringLiteral("the change log has no change %1").arg(item_id));
    }
    const QString clean_note = ai::redactSecrets(note.simplified().left(kNoteLength));
    return appendRecord(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("update")},
        {QStringLiteral("item"), item_id},
        {QStringLiteral("at"), now()},
        {QStringLiteral("status"), status},
        {QStringLiteral("note"), clean_note},
    });
}

std::expected<QVector<FlowChangeItem>, QString> FlowChangeLog::read() const {
    const std::expected<QList<QByteArray>, QString> lines = chainedLines(m_folder);
    if (!lines) {
        return std::unexpected(lines.error());
    }
    QVector<FlowChangeItem> items;
    for (const QByteArray& line : *lines) {
        const QJsonObject record = FlowJson::parseObject(line).value_or(QJsonObject());
        if (record.value(QStringLiteral("type")) == QJsonValue(QStringLiteral("item"))) {
            items.append(itemFromJson(record));
            continue;
        }
        const QString target = record.value(QStringLiteral("item")).toString();
        for (FlowChangeItem& item : items) {
            if (item.id == target) {
                item.status = record.value(QStringLiteral("status")).toString();
                item.updates.append(record);
            }
        }
    }
    return items;
}

}  // namespace sak::flow
