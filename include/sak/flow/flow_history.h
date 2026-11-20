// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_history.h
/// @brief Versions of every workflow and part, and the change journal.
///
///   history/<collection>/<id>/<version>.json   the content a save replaced
///   history/changes.jsonl                      who changed what, when and why (append-only)
///
/// A version's name is local time to the microsecond plus the last 8 hex digits of its
/// revision, so two saves in the same second never share a file. FlowStore calls these with its
/// lock held.

#include "sak/flow/flow_ids.h"
#include "sak/no_follow_fs.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <optional>
#include <utility>

namespace sak::flow {

/// One line of the change journal.
struct FlowJournalEntry {
    FlowCollection collection{FlowCollection::Flows};
    QString id;
    QString action;  ///< "create", "edit", "delete"
    QString by;
    QString title;
    QString reason;
    QStringList removed;
    QString rev;
    QString prev;
};

class FlowHistory {
public:
    /// Versions kept per document; older ones are removed.
    static constexpr int kKeepVersions = 300;
    /// Largest journal read back, in bytes.
    static constexpr qint64 kMaxJournalBytes = 64LL * 1024 * 1024;
    /// Newest changes read back by default.
    static constexpr int kDefaultChangeLimit = 400;
    /// The lock file every writer of the store takes.
    static constexpr const char* kLockFileName = ".lock";

    explicit FlowHistory(no_follow::HeldDirectory root) : m_root(std::move(root)) {}

    [[nodiscard]] const no_follow::HeldDirectory& root() const { return m_root; }

    /// Version names of one document, newest first (empty when it has none).
    [[nodiscard]] std::expected<QStringList, QString> versions(FlowCollection collection,
                                                               const QString& id) const;
    /// Keep the content about to be replaced. Returns the version name, or an empty string when
    /// the newest version already holds exactly this content.
    [[nodiscard]] std::expected<QString, QString> keepVersion(
        FlowCollection collection,
        const QString& id,
        const std::optional<QJsonObject>& document,
        const QByteArray& raw,
        const QString& rev) const;
    /// The document saved as @p version.
    [[nodiscard]] std::expected<QJsonObject, QString> readVersion(FlowCollection collection,
                                                                  const QString& id,
                                                                  const QString& version) const;
    /// Append one line to the journal.
    [[nodiscard]] std::expected<void, QString> journal(const FlowJournalEntry& entry) const;
    /// The latest @p limit changes, newest first. Lines that are not JSON objects are skipped.
    [[nodiscard]] std::expected<QVector<QJsonObject>, QString> readChanges(
        int limit = kDefaultChangeLimit) const;

    /// Local time with its UTC offset, to the second: 2026-11-19T21:14:00-08:00.
    [[nodiscard]] static QString nowIso();
    /// A fresh version name for content with revision @p rev.
    [[nodiscard]] static QString versionName(const QString& rev);

private:
    /// True when the newest of @p have already holds exactly @p document.
    [[nodiscard]] bool newestHolds(FlowCollection collection,
                                   const QString& id,
                                   const QStringList& have,
                                   const QJsonObject& document,
                                   const QString& rev) const;
    [[nodiscard]] std::expected<no_follow::HeldDirectory, QString> documentFolder(
        FlowCollection collection, const QString& id, bool create) const;

    no_follow::HeldDirectory m_root;
};

}  // namespace sak::flow
