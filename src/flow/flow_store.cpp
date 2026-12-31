// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_store.h"

#include "sak/app_paths.h"
#include "sak/flow/flow_file_io.h"
#include "sak/flow/flow_json.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QSet>

#include <utility>

namespace sak::flow {

namespace {

constexpr int kMaxReasonLength = 500;
constexpr int kRawRevisionLength = 12;
constexpr int kStampLength = 16;
constexpr int kStagingAgeSeconds = 3600;
/// Findings spelled out in an Invalid error's message; the rest are counted.
constexpr qsizetype kShownFindings = 3;

QString kJsonSuffix() {
    return QStringLiteral(".json");
}

FlowStoreError storeError(FlowStoreErrorCode code, const QString& message) {
    FlowStoreError error;
    error.code = code;
    error.message = message;
    return error;
}

FlowStoreError invalidError(const QVector<FlowFinding>& findings) {
    QStringList shown;
    for (qsizetype index = 0; index < findings.size() && index < kShownFindings; ++index) {
        shown.append(findings.at(index).path + QStringLiteral(": ") + findings.at(index).message);
    }
    QString message = QStringLiteral("the workflow is not valid: ") +
                      shown.join(QStringLiteral("; "));
    if (findings.size() > kShownFindings) {
        message += QStringLiteral(" (and %1 more)").arg(findings.size() - kShownFindings);
    }
    FlowStoreError error = storeError(FlowStoreErrorCode::Invalid, message);
    error.findings = findings;
    return error;
}

FlowStoreError reasonRequiredError(const QStringList& removed) {
    QString message = QStringLiteral("a reason is required to delete");
    if (!removed.isEmpty()) {
        message += QStringLiteral(": ") + removed.join(QStringLiteral(", "));
    }
    FlowStoreError error = storeError(FlowStoreErrorCode::ReasonRequired, message);
    error.removed = removed;
    return error;
}

QString docName(FlowCollection collection, const QString& id) {
    return collectionName(collection) + u'/' + id;
}

/// A step's title for the "removed" list: its title, its part, or its id.
QHash<QString, QString> nodeTitles(const QJsonArray& nodes) {
    QHash<QString, QString> titles;
    for (const QJsonValue item : nodes) {
        const QJsonObject node = item.toObject();
        const QString id = node.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) {
            continue;
        }
        QString title = node.value(QStringLiteral("title")).toString();
        if (title.isEmpty() && node.value(QStringLiteral("part")).isString()) {
            title = QStringLiteral("part ") + node.value(QStringLiteral("part")).toString();
        }
        titles.insert(id, title.isEmpty() ? id : title);
    }
    return titles;
}

QSet<QString> linkedPairs(const QJsonArray& edges) {
    QSet<QString> linked;
    for (const QJsonValue item : edges) {
        const QJsonObject edge = item.toObject();
        const QString from = edge.value(QStringLiteral("from")).toString();
        const QString to = edge.value(QStringLiteral("to")).toString();
        linked.insert(from < to ? from + u'|' + to : to + u'|' + from);
    }
    return linked;
}

/// Connections whose two steps both remain but that nothing links any more (a reversed
/// connection still links them; a connection that went with a removed step is covered by it).
QStringList removedConnections(const QJsonObject& old_flow,
                               const QJsonObject& new_flow,
                               const QHash<QString, QString>& titles,
                               const QSet<QString>& keep) {
    const QSet<QString> linked = linkedPairs(new_flow.value(QStringLiteral("edges")).toArray());
    QStringList gone;
    for (const QJsonValue item : old_flow.value(QStringLiteral("edges")).toArray()) {
        const QJsonObject edge = item.toObject();
        const QString from = edge.value(QStringLiteral("from")).toString();
        const QString to = edge.value(QStringLiteral("to")).toString();
        const QString pair = from < to ? from + u'|' + to : to + u'|' + from;
        const bool both_kept = keep.contains(from) && keep.contains(to) && titles.contains(from) &&
                               titles.contains(to);
        if (both_kept && !linked.contains(pair)) {
            gone.append(
                QStringLiteral("connection %1 -> %2").arg(titles.value(from), titles.value(to)));
        }
    }
    return gone;
}

}  // namespace

FlowStoreError flowBadIdError(FlowCollection collection, const QString& id) {
    return storeError(FlowStoreErrorCode::BadId, FlowIds::problem(id, collection));
}

// ======================================================================
// Opening and reading
// ======================================================================

FlowStore::FlowStore(no_follow::HeldDirectory root,
                     no_follow::HeldDirectory flows,
                     no_follow::HeldDirectory parts,
                     no_follow::HeldDirectory trash,
                     FlowHistory history)
    : m_root(std::move(root))
    , m_flows(std::move(flows))
    , m_parts(std::move(parts))
    , m_trash(std::move(trash))
    , m_history(std::move(history)) {}

std::expected<FlowStore, QString> FlowStore::open(no_follow::HeldDirectory root) {
    auto flows = root.descend(QStringLiteral("store/flows"), true);
    auto parts = root.descend(QStringLiteral("store/parts"), true);
    auto trash = root.descend(QStringLiteral("store/.trash"), true);
    auto history = root.child(QStringLiteral("history"), true);
    for (const auto* opened : {&flows, &parts, &trash, &history}) {
        if (!*opened) {
            return std::unexpected(
                QStringLiteral("Cannot open the workflow store: %1").arg(opened->error()));
        }
    }
    return FlowStore(std::move(root),
                     std::move(*flows),
                     std::move(*parts),
                     std::move(*trash),
                     FlowHistory(std::move(*history)));
}

bool FlowStore::isPresent(const QString& folder) {
    const no_follow::EntryKind kind = no_follow::entryKind(folder);
    if (kind == no_follow::EntryKind::Missing) {
        return false;
    }
    // A link, a file or an unreadable entry is "there": open() refuses it, as it always has.
    if (kind != no_follow::EntryKind::Directory) {
        return true;
    }
    // The folder can hold other things (the Export dialog's exports/) before anything is saved.
    return no_follow::entryKind(QDir(folder).filePath(QStringLiteral("store"))) !=
           no_follow::EntryKind::Missing;
}

std::expected<FlowStore, QString> FlowStore::openInDataFolder() {
    std::expected<no_follow::HeldDirectory, QString> root =
        app_paths::openDataSubdirectory(QStringLiteral("flows"));
    if (!root) {
        return std::unexpected(
            QStringLiteral("Cannot open the workflow folder in the data folder: %1")
                .arg(root.error()));
    }
    return open(std::move(*root));
}

const no_follow::HeldDirectory& FlowStore::folder(FlowCollection collection) const {
    return collection == FlowCollection::Flows ? m_flows : m_parts;
}

std::expected<FlowStore::Current, FlowStoreError> FlowStore::current(FlowCollection collection,
                                                                     const QString& id) const {
    const FlowFileRead read =
        readFlowFile(folder(collection), id + kJsonSuffix(), kMaxDocumentBytes);
    if (read.status == FlowReadStatus::Missing) {
        return Current{};
    }
    if (read.status == FlowReadStatus::Failed) {
        return std::unexpected(storeError(FlowStoreErrorCode::Io, read.error));
    }
    const std::expected<QJsonObject, QString> parsed = FlowJson::parseObject(read.bytes);
    if (!parsed) {
        // Unreadable content keeps a revision made from its bytes, so it can still be replaced
        // on purpose by a caller that read it.
        const QByteArray digest =
            QCryptographicHash::hash(read.bytes, QCryptographicHash::Sha256).toHex();
        return Current{
            .document = std::nullopt,
            .rev = QStringLiteral("raw-") + QString::fromLatin1(digest.left(kRawRevisionLength)),
            .raw = read.bytes,
        };
    }
    return Current{
        .document = *parsed,
        .rev = FlowSchema::revision(collection, *parsed),
        .raw = read.bytes,
    };
}

std::expected<FlowStoredDoc, FlowStoreError> FlowStore::read(FlowCollection collection,
                                                             const QString& id) const {
    if (!FlowIds::valid(id, collection)) {
        return std::unexpected(flowBadIdError(collection, id));
    }
    const std::expected<Current, FlowStoreError> now = current(collection, id);
    if (!now) {
        return std::unexpected(now.error());
    }
    if (!now->raw) {
        return std::unexpected(storeError(FlowStoreErrorCode::NotFound,
                                          QStringLiteral("no %1").arg(docName(collection, id))));
    }
    if (!now->document) {
        return std::unexpected(storeError(
            FlowStoreErrorCode::Unreadable,
            QStringLiteral("%1 is not valid JSON").arg(FlowSchema::fileOf(collection, id))));
    }
    return FlowStoredDoc{.document = *now->document, .rev = now->rev};
}

bool FlowStore::exists(FlowCollection collection, const QString& id) const {
    const std::expected<Current, FlowStoreError> now =
        FlowIds::valid(id, collection) ? current(collection, id)
                                       : std::expected<Current, FlowStoreError>(Current{});
    return now && now->raw.has_value();
}

FlowStoreContents FlowStore::loadAll() const {
    FlowStoreContents contents;
    for (const FlowCollection collection : allCollections()) {
        QHash<QString, FlowStoredDoc>& target =
            collection == FlowCollection::Flows ? contents.flows : contents.parts;
        const auto files = listFlowFiles(folder(collection), kJsonSuffix(), kMaxDocuments);
        if (!files) {
            contents.errors.append({
                .file = QStringLiteral("store/") + collectionName(collection),
                .path = QStringLiteral("(folder)"),
                .message = files.error(),
            });
            continue;
        }
        for (const FlowFileEntry& file : *files) {
            const QString id = file.name.chopped(kJsonSuffix().size());
            const QString where = FlowSchema::fileOf(collection, id);
            if (const QString why = FlowIds::problem(id, collection); !why.isEmpty()) {
                contents.errors.append(
                    {.file = where, .path = QStringLiteral("(file name)"), .message = why});
                continue;
            }
            const FlowFileRead read =
                readFlowFile(folder(collection), file.name, kMaxDocumentBytes);
            if (read.status == FlowReadStatus::Missing) {
                continue;  // removed while the folder was being listed
            }
            const auto parsed =
                read.status == FlowReadStatus::Ok
                    ? FlowJson::parseObject(read.bytes)
                    : std::expected<QJsonObject, QString>(std::unexpected(read.error));
            if (!parsed) {
                contents.errors.append({
                    .file = where,
                    .path = QStringLiteral("(document)"),
                    .message = QStringLiteral("cannot be read: ") + parsed.error(),
                });
                continue;
            }
            target.insert(id,
                          {.document = *parsed, .rev = FlowSchema::revision(collection, *parsed)});
        }
    }
    return contents;
}

QString FlowStore::stamp() const {
    QCryptographicHash hash(QCryptographicHash::Sha1);
    for (const FlowCollection collection : allCollections()) {
        const auto files = listFlowFiles(folder(collection), kJsonSuffix(), kMaxDocuments);
        for (const FlowFileEntry& file : files.value_or(QList<FlowFileEntry>())) {
            hash.addData(QStringLiteral("%1/%2:%3:%4;")
                             .arg(collectionName(collection), file.name)
                             .arg(file.size)
                             .arg(file.modified)
                             .toUtf8());
        }
        if (!files) {
            hash.addData(files.error().toUtf8());
        }
    }
    return QString::fromLatin1(hash.result().toHex().left(kStampLength));
}

int FlowStore::sweepTemp() const {
    return sweepFlowStagingFiles(m_flows, kStagingAgeSeconds) +
           sweepFlowStagingFiles(m_parts, kStagingAgeSeconds);
}

// ======================================================================
// Writing
// ======================================================================

namespace {

std::optional<FlowStoreError> staleError(FlowCollection collection,
                                         const QString& id,
                                         const FlowBase& base,
                                         const QString& current_rev,
                                         bool exists) {
    if (base.rev.isEmpty()) {
        return std::nullopt;
    }
    const QString name = docName(collection, id);
    QString message;
    if (base.rev == QLatin1String(FlowBase::kNew)) {
        if (!exists) {
            return std::nullopt;
        }
        message = QStringLiteral("%1 already exists (revision %2)").arg(name, current_rev);
    } else if (!exists) {
        message =
            QStringLiteral("%1 no longer exists (it was deleted after you read it)").arg(name);
    } else if (base.rev != current_rev) {
        message = QStringLiteral(
                      "%1 changed since revision %2; it is now %3. Read it again and "
                      "redo the change")
                      .arg(name, base.rev, current_rev);
    } else {
        return std::nullopt;
    }
    FlowStoreError error = storeError(FlowStoreErrorCode::Stale, message);
    error.current_rev = exists ? current_rev : QString();
    return error;
}

std::expected<FlowFileLock, FlowStoreError> lockStore(const FlowHistory& history) {
    auto lock = FlowFileLock::acquire(history.root(),
                                      QString::fromLatin1(FlowHistory::kLockFileName),
                                      FlowStore::kLockTimeoutMs);
    if (!lock) {
        return std::unexpected(storeError(FlowStoreErrorCode::Io, lock.error()));
    }
    return std::move(*lock);
}

/// Journal a change that is already on disk. A journal that cannot be written is an error the
/// caller sees: the history would otherwise say nothing about a change that happened.
std::expected<void, FlowStoreError> journalChange(const FlowHistory& history,
                                                  const FlowJournalEntry& entry,
                                                  const QString& done) {
    if (auto journalled = history.journal(entry); !journalled) {
        return std::unexpected(
            storeError(FlowStoreErrorCode::Io,
                       QStringLiteral("The workflow was %1, but its change journal was not: %2")
                           .arg(done, journalled.error())));
    }
    return {};
}

}  // namespace

std::expected<void, FlowStoreError> FlowStore::commit(FlowCollection collection,
                                                      const QString& id,
                                                      const Current& now,
                                                      const QByteArray& bytes) const {
    if (now.raw) {
        const auto kept = m_history.keepVersion(collection, id, now.document, *now.raw, now.rev);
        if (!kept) {
            return std::unexpected(storeError(
                FlowStoreErrorCode::Io,
                QStringLiteral("Cannot keep the previous version: %1").arg(kept.error())));
        }
    }
    if (auto wrote = writeFlowFile(
            folder(collection), id + kJsonSuffix(), bytes, no_follow::Publish::ReplaceName);
        !wrote) {
        return std::unexpected(storeError(FlowStoreErrorCode::Io, wrote.error()));
    }
    return {};
}

std::expected<FlowWriteResult, FlowStoreError> FlowStore::write(FlowCollection collection,
                                                                const QString& id,
                                                                const QJsonObject& document,
                                                                const FlowChangeNote& note,
                                                                const FlowBase& base) const {
    if (!FlowIds::valid(id, collection)) {
        return std::unexpected(flowBadIdError(collection, id));
    }
    const QString reason = cleanReason(note.reason);
    if (const auto findings = FlowSchema::validate(collection, id, document); !findings.isEmpty()) {
        return std::unexpected(invalidError(findings));
    }
    const QByteArray bytes = FlowSchema::canonicalBytes(collection, document);
    const auto lock = lockStore(m_history);
    if (!lock) {
        return std::unexpected(lock.error());
    }
    return writeLocked({
        .collection = collection,
        .id = id,
        .document = document,
        .note = {.by = note.by, .reason = reason},
        .base = base,
        .bytes = bytes,
    });
}

namespace {

/// The steps and connections a save of a workflow removes (nothing for a part or a new file).
QStringList goneFrom(const FlowStore::PendingWrite& pending,
                     const std::optional<QJsonObject>& current) {
    if (pending.collection != FlowCollection::Flows || !current) {
        return {};
    }
    return FlowStore::removedItems(*current, pending.document);
}

}  // namespace

std::expected<FlowWriteResult, FlowStoreError> FlowStore::writeLocked(
    const PendingWrite& pending) const {
    const QString rev = FlowJson::revisionOf(pending.bytes);
    const std::expected<Current, FlowStoreError> now = current(pending.collection, pending.id);
    if (!now) {
        return std::unexpected(now.error());
    }
    if (auto stale = staleError(
            pending.collection, pending.id, pending.base, now->rev, now->raw.has_value())) {
        return std::unexpected(*stale);
    }
    const QStringList gone = goneFrom(pending, now->document);
    if (!gone.isEmpty() && pending.note.reason.isEmpty()) {
        return std::unexpected(reasonRequiredError(gone));
    }
    if (now->raw == pending.bytes) {
        return FlowWriteResult{.rev = rev, .changed = false, .created = false, .removed = {}};
    }
    if (auto done = commit(pending.collection, pending.id, *now, pending.bytes); !done) {
        return std::unexpected(done.error());
    }
    const FlowJournalEntry entry{
        .collection = pending.collection,
        .id = pending.id,
        .action = now->raw ? QStringLiteral("edit") : QStringLiteral("create"),
        .by = pending.note.by,
        .title = titleOf(pending.document),
        .reason = pending.note.reason,
        .removed = gone,
        .rev = rev,
        .prev = now->rev,
    };
    if (auto journalled = journalChange(m_history, entry, QStringLiteral("saved")); !journalled) {
        return std::unexpected(journalled.error());
    }
    return FlowWriteResult{
        .rev = rev,
        .changed = true,
        .created = !now->raw.has_value(),
        .removed = gone,
    };
}

std::expected<FlowWriteResult, FlowStoreError> FlowStore::remove(FlowCollection collection,
                                                                 const QString& id,
                                                                 const FlowChangeNote& note,
                                                                 const FlowBase& base) const {
    if (!FlowIds::valid(id, collection)) {
        return std::unexpected(flowBadIdError(collection, id));
    }
    const QString reason = cleanReason(note.reason);
    if (reason.isEmpty()) {
        return std::unexpected(reasonRequiredError({id}));
    }
    const auto lock = lockStore(m_history);
    if (!lock) {
        return std::unexpected(lock.error());
    }
    return removeLocked(collection, id, {.by = note.by, .reason = reason}, base);
}

std::expected<FlowWriteResult, FlowStoreError> FlowStore::removeLocked(FlowCollection collection,
                                                                       const QString& id,
                                                                       const FlowChangeNote& note,
                                                                       const FlowBase& base) const {
    const std::expected<Current, FlowStoreError> now = current(collection, id);
    if (!now) {
        return std::unexpected(now.error());
    }
    if (!now->raw) {
        return std::unexpected(
            storeError(FlowStoreErrorCode::NotFound,
                       QStringLiteral("there is no %1 to delete").arg(docName(collection, id))));
    }
    if (auto stale = staleError(collection, id, base, now->rev, true)) {
        return std::unexpected(*stale);
    }
    const auto kept = m_history.keepVersion(collection, id, now->document, *now->raw, now->rev);
    const QString trash_name =
        QStringLiteral("%1--%2--%3.json")
            .arg(collectionName(collection), id, FlowHistory::versionName(now->rev));
    const auto moved = kept ? no_follow::moveInto(folder(collection).filePath(id + kJsonSuffix()),
                                                  m_trash,
                                                  trash_name,
                                                  no_follow::Publish::NoReplace)
                            : std::expected<void, QString>(std::unexpected(kept.error()));
    if (!moved) {
        return std::unexpected(storeError(FlowStoreErrorCode::Io,
                                          QStringLiteral("Cannot move %1 to the trash: %2")
                                              .arg(docName(collection, id), moved.error())));
    }
    const QString title = now->document ? titleOf(*now->document) : QString();
    const FlowJournalEntry entry{
        .collection = collection,
        .id = id,
        .action = QStringLiteral("delete"),
        .by = note.by,
        .title = title,
        .reason = note.reason,
        .removed = {},
        .rev = {},
        .prev = now->rev,
    };
    if (auto journalled = journalChange(m_history, entry, QStringLiteral("deleted")); !journalled) {
        return std::unexpected(journalled.error());
    }
    return FlowWriteResult{.rev = QString(), .changed = true, .created = false, .removed = {}};
}

std::expected<FlowWriteResult, FlowStoreError> FlowStore::restore(FlowCollection collection,
                                                                  const QString& id,
                                                                  const QString& version,
                                                                  const FlowChangeNote& note,
                                                                  const FlowBase& base) const {
    if (!FlowIds::valid(id, collection)) {
        return std::unexpected(flowBadIdError(collection, id));
    }
    const std::expected<QJsonObject, QString> saved =
        m_history.readVersion(collection, id, version);
    if (!saved) {
        return std::unexpected(
            storeError(FlowStoreErrorCode::NotFound,
                       QStringLiteral("cannot restore %1 version %2: %3")
                           .arg(docName(collection, id), version, saved.error())));
    }
    const QString reason = note.reason.trimmed().isEmpty()
                               ? QStringLiteral("restored the version from %1").arg(version)
                               : note.reason;
    return write(collection,
                 id,
                 FlowSchema::upgrade(collection, *saved),
                 {.by = note.by, .reason = reason},
                 base);
}

// ======================================================================
// Helpers
// ======================================================================

QStringList FlowStore::removedItems(const QJsonObject& old_flow, const QJsonObject& new_flow) {
    const QHash<QString, QString> titles =
        nodeTitles(old_flow.value(QStringLiteral("nodes")).toArray());
    QSet<QString> keep;
    for (const QJsonValue item : new_flow.value(QStringLiteral("nodes")).toArray()) {
        keep.insert(item.toObject().value(QStringLiteral("id")).toString());
    }
    QStringList gone;
    for (const QJsonValue item : old_flow.value(QStringLiteral("nodes")).toArray()) {
        const QString id = item.toObject().value(QStringLiteral("id")).toString();
        if (titles.contains(id) && !keep.contains(id)) {
            gone.append(titles.value(id));
        }
    }
    gone += removedConnections(old_flow, new_flow, titles, keep);
    return gone;
}

QString FlowStore::cleanReason(const QString& reason) {
    return reason.simplified().left(kMaxReasonLength);
}

QString FlowStore::titleOf(const QJsonObject& document) {
    for (const char* key : {"name", "title"}) {
        const QString value = document.value(QLatin1String(key)).toString();
        if (!value.isEmpty()) {
            return value;
        }
    }
    return {};
}

}  // namespace sak::flow
