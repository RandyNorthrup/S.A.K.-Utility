// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_store.h
/// @brief The technician's own workflows and parts on disk, in the program's data folder:
/// one JSON file per document under store/, with versions and the change journal in history/.
///
/// Every write goes through write(), remove() or restore(), all under one lock shared by every
/// S.A.K. window: the id is checked, the document is checked against the schema and refused when
/// it breaks it, the caller's base revision is compared with what is on disk (a stale save is
/// refused, never merged over), removing steps or connections needs a reason, the replaced
/// content is kept as a version, and the file is written in canonical bytes and swapped in whole.

#include "sak/flow/flow_history.h"
#include "sak/flow/flow_ids.h"
#include "sak/flow/flow_schema.h"
#include "sak/no_follow_fs.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <optional>

namespace sak::flow {

/// Why a store operation was refused.
enum class FlowStoreErrorCode : std::uint8_t {
    BadId,
    NotFound,
    Unreadable,
    Invalid,
    Stale,
    ReasonRequired,
    BuiltInReadOnly,
    IdClash,
    Io,
};

struct FlowStoreError {
    FlowStoreErrorCode code{FlowStoreErrorCode::Io};
    QString message;
    QVector<FlowFinding> findings;  ///< Invalid: every finding
    QString current_rev;            ///< Stale: what is stored now (empty when it is gone)
    QStringList removed;            ///< ReasonRequired: the steps and connections removed
};

struct FlowWriteResult {
    QString rev;  ///< empty after a delete
    bool changed{false};
    bool created{false};
    QStringList removed;
};

struct FlowStoredDoc {
    QJsonObject document;
    QString rev;
};

/// Everything readable in the store, and what is not.
struct FlowStoreContents {
    QHash<QString, FlowStoredDoc> flows;
    QHash<QString, FlowStoredDoc> parts;
    QVector<FlowFinding> errors;

    [[nodiscard]] const QHash<QString, FlowStoredDoc>& of(FlowCollection collection) const {
        return collection == FlowCollection::Flows ? flows : parts;
    }
};

/// What the caller believed it was changing.
struct FlowBase {
    /// Empty: no check. kNew: "this does not exist yet". Otherwise the revision read.
    QString rev;
    static constexpr const char* kNew = "new";
};

/// Who changes a document and why.
struct FlowChangeNote {
    QString by;
    QString reason;
};

class FlowStore {
public:
    /// How long a writer waits for another one, in milliseconds.
    static constexpr int kLockTimeoutMs = 20'000;
    /// Largest document file read, in bytes.
    static constexpr qint64 kMaxDocumentBytes = qint64{1024} * 1024;
    /// Most documents in one collection.
    static constexpr int kMaxDocuments = 2000;

    /// The store under @p root (created when missing): store/flows, store/parts, store/.trash
    /// and history/ are opened and held.
    [[nodiscard]] static std::expected<FlowStore, QString> open(no_follow::HeldDirectory root);
    /// The store in the program's data folder (data/flows), created when missing.
    [[nodiscard]] static std::expected<FlowStore, QString> openInDataFolder();
    /// Whether a store is in @p folder yet, read without creating or following anything: false
    /// when @p folder, or the store/ folder in it, is missing (nothing was saved yet). True for
    /// anything else there, a link or a file included, which open() then opens strictly or
    /// refuses.
    [[nodiscard]] static bool isPresent(const QString& folder);

    [[nodiscard]] std::expected<FlowStoredDoc, FlowStoreError> read(FlowCollection collection,
                                                                    const QString& id) const;
    [[nodiscard]] bool exists(FlowCollection collection, const QString& id) const;
    /// Every document, plus a finding for each file that cannot be read or is badly named.
    [[nodiscard]] FlowStoreContents loadAll() const;
    /// Changes whenever a stored file is added, removed or rewritten.
    [[nodiscard]] QString stamp() const;

    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> write(
        FlowCollection collection,
        const QString& id,
        const QJsonObject& document,
        const FlowChangeNote& note,
        const FlowBase& base = {}) const;
    /// Move a document to store/.trash. A reason is always required.
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> remove(
        FlowCollection collection,
        const QString& id,
        const FlowChangeNote& note,
        const FlowBase& base = {}) const;
    /// Put a kept version back (the current content is kept as a version first).
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> restore(
        FlowCollection collection,
        const QString& id,
        const QString& version,
        const FlowChangeNote& note,
        const FlowBase& base = {}) const;
    /// Remove staging files a killed writer left in the store folders. Returns how many.
    [[nodiscard]] int sweepTemp() const;

    [[nodiscard]] const FlowHistory& history() const { return m_history; }
    [[nodiscard]] const QString& rootPath() const { return m_root.path(); }
    /// The store's folder (data/flows), held: what else S.A.K. keeps beside the store (the old
    /// workflows' conversion report and legacy/) is written through it, never by name.
    [[nodiscard]] const no_follow::HeldDirectory& rootFolder() const { return m_root; }

    /// A validated save waiting for the lock.
    struct PendingWrite {
        FlowCollection collection{FlowCollection::Flows};
        QString id;
        QJsonObject document;
        FlowChangeNote note;  ///< reason already cleaned
        FlowBase base;
        QByteArray bytes;     ///< canonical
    };
    /// Steps and connections in @p old_flow that @p new_flow no longer has. A connection counts
    /// when both its steps remain but nothing links them any more.
    [[nodiscard]] static QStringList removedItems(const QJsonObject& old_flow,
                                                  const QJsonObject& new_flow);
    /// The reason on one line, at most 500 characters.
    [[nodiscard]] static QString cleanReason(const QString& reason);
    /// A document's display title (name or title).
    [[nodiscard]] static QString titleOf(const QJsonObject& document);

private:
    struct Current {
        std::optional<QJsonObject> document;
        QString rev;
        std::optional<QByteArray> raw;
    };

    FlowStore(no_follow::HeldDirectory root,
              no_follow::HeldDirectory flows,
              no_follow::HeldDirectory parts,
              no_follow::HeldDirectory trash,
              FlowHistory history);

    [[nodiscard]] const no_follow::HeldDirectory& folder(FlowCollection collection) const;
    [[nodiscard]] std::expected<Current, FlowStoreError> current(FlowCollection collection,
                                                                 const QString& id) const;
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> writeLocked(
        const PendingWrite& pending) const;
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> removeLocked(
        FlowCollection collection,
        const QString& id,
        const FlowChangeNote& note,
        const FlowBase& base) const;
    [[nodiscard]] std::expected<void, FlowStoreError> commit(FlowCollection collection,
                                                             const QString& id,
                                                             const Current& now,
                                                             const QByteArray& bytes) const;

    no_follow::HeldDirectory m_root;
    no_follow::HeldDirectory m_flows;
    no_follow::HeldDirectory m_parts;
    no_follow::HeldDirectory m_trash;
    FlowHistory m_history;
};

/// The error for an id that breaks the id rule (shared by the store and the catalog).
[[nodiscard]] FlowStoreError flowBadIdError(FlowCollection collection, const QString& id);

}  // namespace sak::flow
