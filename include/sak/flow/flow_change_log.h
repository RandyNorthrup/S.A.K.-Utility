// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_change_log.h
/// @brief What S.A.K. changed on the customer's PC: an append-only JSON Lines file per run
/// (runs/<run-id>/changes.jsonl). An "item" line records one change the moment the tool runner
/// settles it; "update" lines record later verification, a revert or a failure. Nothing is ever
/// rewritten: each line carries the hash of the line before it, so an edited or removed line is
/// found on the next read.
///
/// Only the tool runner's settlements write items: FlowHarnessHost's IAiToolSettlementObserver,
/// for each mutating call of its own run (the harness binding, B4). A plain step, a model tool or
/// a page cannot: they have no way to reach append().

#include "sak/no_follow_fs.h"

#include <QJsonObject>
#include <QString>
#include <QVector>

#include <expected>

namespace sak::flow {

/// One change, as the settle point records it.
struct FlowChangeItem {
    QString id;  ///< assigned by append()
    QString at;
    QString run_id;
    QString flow_id;
    QString node_id;
    QString tool;
    QString operation;
    QString command;  ///< redacted before it is written
    bool elevated{false};
    int exit_code{-1};
    QString policy_class;
    QString approval;  ///< "approval <id>: approve", or "unattended session <id>"
    QString restore_point;
    QString target;
    QString undo;
    QString status;  ///< succeeded or failed when recorded; the latest update's status after
    QVector<QJsonObject> updates;

    [[nodiscard]] QJsonObject toJson() const;
};

class FlowChangeLog {
public:
    /// Largest log read, in bytes.
    static constexpr qint64 kMaxLogBytes = 16LL * 1024 * 1024;
    static constexpr const char* kFileName = "changes.jsonl";

    explicit FlowChangeLog(no_follow::HeldDirectory folder) : m_folder(std::move(folder)) {}

    /// Record one change. The command is redacted here, whatever the caller passed. const: it
    /// changes the file, not this object.
    [[nodiscard]] std::expected<QString, QString> append(FlowChangeItem item) const;
    /// Record that change @p item_id was verified, reverted or failed.
    [[nodiscard]] std::expected<void, QString> update(const QString& item_id,
                                                      const QString& status,
                                                      const QString& note) const;
    /// Every change with its updates folded in. Refused when a line was changed or removed.
    [[nodiscard]] std::expected<QVector<FlowChangeItem>, QString> read() const;

    /// The statuses an update may record.
    [[nodiscard]] static bool validUpdateStatus(const QString& status);

private:
    [[nodiscard]] std::expected<QString, QString> lastHash(int* count) const;
    [[nodiscard]] std::expected<void, QString> appendRecord(QJsonObject record) const;

    no_follow::HeldDirectory m_folder;
};

}  // namespace sak::flow
