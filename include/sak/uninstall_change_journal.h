// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/advanced_uninstall_types.h"
#include "sak/no_follow_fs.h"
#include "sak/system_records.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <memory>

/// @file uninstall_change_journal.h
/// @brief What a leftover cleanup changed, recorded BEFORE each change, and an undo that is safe to
///        run again.
///
/// Before CleanupWorker deletes a registry key it exports the whole tree (every value's type and
/// bytes); before a value, that value; before a service, its definition and its registry key;
/// before a scheduled task, its XML; before a firewall rule, every rule definition the delete will
/// remove; before a file or folder, what it was and whether it went to the Recycle Bin. When the
/// record cannot be made, the item is left in place: nothing is changed that could not be put back.
///
/// The journal is a folder in S.A.K.'s own data folder (data\uninstall-journal\run-<random>), as a
/// portable tool keeps its state, written through sak::no_follow. Undo puts back what is not there,
/// newest change first, and does nothing to what already is, so running it twice is the same as
/// once. A file deleted permanently cannot be put back; one sent to the Recycle Bin is restored
/// from there by the person; a firewall rule written back takes effect when Windows Firewall next
/// starts.
namespace sak {

/// A service as the Service Control Manager needs it to create it again.
struct ServiceDefinition {
    QString name;
    QString display_name;
    QString image_path;
    std::uint32_t type = 0;
    std::uint32_t start = 0;
    std::uint32_t error_control = 0;
    QString account;  ///< ObjectName; empty or a built-in account (LocalSystem, LocalService, ...)
};

/// The live changes undo makes that are not registry writes: creating a service through the
/// Service Control Manager and registering a task through the Task Scheduler.
class SystemChanges {
public:
    SystemChanges() = default;
    virtual ~SystemChanges() = default;
    SystemChanges(const SystemChanges&) = delete;
    SystemChanges& operator=(const SystemChanges&) = delete;
    SystemChanges(SystemChanges&&) = delete;
    SystemChanges& operator=(SystemChanges&&) = delete;

    [[nodiscard]] virtual bool serviceExists(const QString& name) const = 0;
    /// Create @p service. Empty on success, otherwise why not.
    [[nodiscard]] virtual QString createService(const ServiceDefinition& service) = 0;
    /// Register the task @p taskPath from @p xml (create or replace). Empty on success.
    [[nodiscard]] virtual QString registerTask(const QString& task_path, const QByteArray& xml) = 0;
};

class LiveSystemChanges final : public SystemChanges {
public:
    LiveSystemChanges() = default;
    ~LiveSystemChanges() override = default;
    LiveSystemChanges(const LiveSystemChanges&) = delete;
    LiveSystemChanges& operator=(const LiveSystemChanges&) = delete;
    LiveSystemChanges(LiveSystemChanges&&) = delete;
    LiveSystemChanges& operator=(LiveSystemChanges&&) = delete;

    [[nodiscard]] bool serviceExists(const QString& name) const override;
    [[nodiscard]] QString createService(const ServiceDefinition& service) override;
    [[nodiscard]] QString registerTask(const QString& task_path, const QByteArray& xml) override;
};

/// One undo step's result.
struct JournalUndoStep {
    QString target;
    bool ok = false;
    QString message;
};

/// The journal of one cleanup run.
class UninstallChangeJournal {
public:
    /// A new journal in a fresh folder "run-<random>" inside @p parentFolder (which must exist).
    [[nodiscard]] static std::expected<std::unique_ptr<UninstallChangeJournal>, QString> create(
        const QString& parent_folder);
    /// A new journal in S.A.K.'s data folder (data\uninstall-journal).
    [[nodiscard]] static std::expected<std::unique_ptr<UninstallChangeJournal>, QString>
    createInDataFolder();

    UninstallChangeJournal(const UninstallChangeJournal&) = delete;
    UninstallChangeJournal& operator=(const UninstallChangeJournal&) = delete;
    UninstallChangeJournal(UninstallChangeJournal&&) = delete;
    UninstallChangeJournal& operator=(UninstallChangeJournal&&) = delete;
    ~UninstallChangeJournal() = default;

    /// The journal file ("...\run-<random>\journal.json").
    [[nodiscard]] QString filePath() const;
    /// Whether anything has been recorded.
    [[nodiscard]] bool isEmpty() const { return m_entries.isEmpty(); }

    /// Record what deleting @p item will change, read from @p records, and write the journal,
    /// all before anything is changed. Empty on success; otherwise why it could not be recorded,
    /// and the item must be left in place.
    [[nodiscard]] QString recordBefore(const LeftoverItem& item, const SystemRecords& records);
    /// Say whether the change just recorded was made.
    void recordOutcome(bool changed);

    /// The other accounts (SIDs) whose keys the journal at @p journalFile changed, so their hives
    /// can be leased for an undo when nobody is signed in to them (owner ruling 2026-11-17).
    [[nodiscard]] static QStringList accountsIn(const QString& journal_file);

    /// Undo the journal at @p journalFile: put back what each made change removed, newest first,
    /// skipping what is already there. Safe to run any number of times.
    [[nodiscard]] static QVector<JournalUndoStep> undo(const QString& journal_file,
                                                       SystemRecords& records,
                                                       SystemChanges& changes);

    /// The registry tree at @p fullKeyPath, every key and value, as the journal stores it, or why
    /// it could not all be read (a key or value that cannot be read fails the whole export).
    [[nodiscard]] static std::expected<QJsonObject, QString> exportRegistryTree(
        const SystemRecords& records, const QString& full_key_path);
    /// Put @p tree (from exportRegistryTree) back: create each key and write each value it does
    /// not have; a value there now is left as it is. @p written, when given, counts the values
    /// written.
    [[nodiscard]] static QString restoreRegistryTree(SystemRecords& records,
                                                     const QJsonObject& tree,
                                                     int* written = nullptr);

private:
    explicit UninstallChangeJournal(no_follow::HeldDirectory folder);
    [[nodiscard]] QString write();

    no_follow::HeldDirectory m_folder;
    QJsonArray m_entries;
};

}  // namespace sak
