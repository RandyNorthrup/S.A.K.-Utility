// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_inspector_controller.h
/// @brief Orchestrates all email inspection workers and panel state

#pragma once

#include "sak/email_types.h"

#include <QFuture>
#include <QFutureWatcher>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>

#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>

class PstParser;
class MboxParser;
class EmailSearchWorker;
class EmailExportWorker;
class EmailProfileManager;
class EmailReportGenerator;
class EmailAttachmentsBrowserDialogTests;
class EmailToolsViewsTests;

/// A background read of the first page of several folders and the full records of chosen kinds
/// of item, for a view that needs them all at once (the Calendar and Contacts dialogs).
struct EmailFolderReadRequest {
    QVector<uint64_t> folder_ids;
    int per_folder_limit{0};
    /// The kinds of item whose full record is read too.
    QVector<sak::EmailItemType> detail_types;
    /// At most this many records are read, in folder order; 0 for no limit.
    int max_details{0};
};

/// One folder's page, as folderItemsLoaded hands it out.
struct EmailFolderReadPage {
    uint64_t folder_id{0};
    QVector<sak::PstItemSummary> items;
    int total{0};
};

/// What a background folder read found. Records that could not be read are left out, as a
/// failed single read was.
struct EmailFolderReadResult {
    QVector<EmailFolderReadPage> pages;
    QHash<uint64_t, sak::PstItemDetail> details;
    /// Why a folder could not be read; nothing else here is complete then.
    QString error;
    /// The read was stopped before it finished.
    bool stopped{false};
};

class EmailInspectorController : public QObject {
    Q_OBJECT
    friend class EmailAttachmentsBrowserDialogTests;
    friend class EmailToolsViewsTests;

public:
    /// Controller state machine
    enum class State : std::uint8_t {
        Idle,
        Opening,
        LoadingFolderItems,
        LoadingItemDetail,
        LoadingProperties,
        Searching,
        Exporting,
        DiscoveringProfiles,
        BackingUp,
        Restoring,
        GeneratingReport,
        ReadingFolders,
    };
    Q_ENUM(State)

    explicit EmailInspectorController(QObject* parent = nullptr);
    ~EmailInspectorController() override;

    // Non-copyable, non-movable
    EmailInspectorController(const EmailInspectorController&) = delete;
    EmailInspectorController& operator=(const EmailInspectorController&) = delete;
    EmailInspectorController(EmailInspectorController&&) = delete;
    EmailInspectorController& operator=(EmailInspectorController&&) = delete;

    // ====================================================================
    // File Operations
    // ====================================================================

    /// Open a PST, OST, or MBOX file
    void openFile(const QString& file_path);

    /// Close the currently opened file
    void closeFile();

    /// Whether a file is currently open
    [[nodiscard]] bool isFileOpen() const;

    /// Get info about the currently open file
    [[nodiscard]] sak::PstFileInfo fileInfo() const;

    // ====================================================================
    // Folder / Item Navigation
    // ====================================================================

    /// Load items for a specific folder
    void loadFolderItems(uint64_t folder_node_id, int offset, int limit);

    /// Load full detail for a specific item
    void loadItemDetail(uint64_t item_node_id);

    /// Load raw MAPI properties for an item
    void loadItemProperties(uint64_t item_node_id);

    /// Load attachment content
    void loadAttachmentContent(uint64_t message_node_id, int attachment_index);

    /// Read several folders' first pages and the records @p request names on a worker thread,
    /// reporting foldersReadProgress and then foldersRead. PST and OST files only. While it runs
    /// the controller is ReadingFolders, so navigation waits for it.
    void readFoldersWithDetails(const EmailFolderReadRequest& request);

    /// Ask the read readFoldersWithDetails started to stop; it reports foldersRead, stopped.
    void stopFolderRead();

    // ====================================================================
    // Search
    // ====================================================================

    /// Start a search across the currently open file
    void startSearch(const sak::EmailSearchCriteria& criteria);

    // ====================================================================
    // Export
    // ====================================================================

    /// Export items from PST/OST
    void exportItems(const sak::EmailExportConfig& config);

    // ====================================================================
    // Profile Manager
    // ====================================================================

    /// Discover all email client profiles
    void discoverProfiles();

    /// Backup selected profiles
    void backupProfiles(const QVector<int>& profile_indices, const QString& backup_path);

    /// Restore profiles from a manifest
    void restoreProfiles(const QString& manifest_path);

    // ====================================================================
    // Report
    // ====================================================================

    /// Generate an inspection report
    void generateReport(const QString& output_path,
                        const QString& technician,
                        const QString& ticket,
                        const QString& customer);

    // ====================================================================
    // Cancel / State
    // ====================================================================

    /// Cancel the current operation.
    ///
    /// Never waits on the calling (GUI) thread: the parsers and workers are told to stop, and
    /// while a background task is still returning the controller keeps its current state, so
    /// new work stays refused, and settles at Idle once the last task has returned.
    void cancelOperation();

    /// Get the current state
    [[nodiscard]] State currentState() const;

Q_SIGNALS:
    // State
    void stateChanged(EmailInspectorController::State state);

    // File
    void fileOpened(sak::PstFileInfo info);
    void folderTreeLoaded(sak::PstFolderTree tree);
    void fileClosed();

    // Navigation
    void folderItemsLoaded(uint64_t folder_id, QVector<sak::PstItemSummary> items, int total_count);
    /// Terminal failure for the exact folder page requested by loadFolderItems.
    void folderItemsFailed(uint64_t folder_id, int offset, QString error);
    void itemDetailLoaded(sak::PstItemDetail detail);
    /// Terminal failure for the exact item requested by loadItemDetail.
    void itemDetailFailed(uint64_t item_id, QString error);
    void itemPropertiesLoaded(uint64_t item_id, QVector<sak::MapiProperty> properties);
    /// readFoldersWithDetails' progress: @p done of @p total records read.
    void foldersReadProgress(int done, int total);
    /// readFoldersWithDetails' outcome.
    void foldersRead(EmailFolderReadResult result);
    void attachmentContentReady(uint64_t message_id, int index, QByteArray data, QString filename);
    /// Emitted when a specific attachment's content could NOT be produced (extract
    /// failure, or a request refused because an operation was already in progress).
    /// Carries the same (message_id, index) identity as attachmentContentReady so a
    /// batch save correlates the failure to the exact request it issued. Every
    /// loadAttachmentContent call resolves to exactly one of ready/failed, so a batch
    /// never hangs on an unresolved request and never miscounts an unrelated error.
    void attachmentContentFailed(uint64_t message_id, int index, QString error);

    // Search
    void searchHit(sak::EmailSearchHit hit);
    void searchComplete(int total_hits);
    /// Terminal outcome for a canceled search: partial_hits were found before the user stopped
    /// it. Distinct from searchComplete so the UI reports a cancel as a cancel (R5-P6-18).
    void searchCancelled(int partial_hits);

    // Export
    void exportStarted(int total_items);
    void exportProgress(int done, int total, qint64 bytes);
    void exportComplete(sak::EmailExportResult result);

    // Profile Manager
    void profilesDiscovered(QVector<sak::EmailClientProfile> profiles);
    void backupProgress(int files_done, int total, qint64 bytes);
    void backupComplete(QString path, int files, qint64 bytes);
    void restoreComplete(int profiles_restored);

    // Report
    void reportGenerated(QString output_path);

    // Common
    void progressUpdated(int percent, QString status);
    void errorOccurred(QString error);
    void logOutput(QString message);

    // MBOX-specific
    void mboxOpened(int message_count);
    void mboxMessagesLoaded(QVector<sak::MboxMessage> messages, int total_count);
    void mboxMessageDetailLoaded(sak::MboxMessageDetail detail);

private:
    void setState(State new_state);
    void finishFolderRead(const EmailFolderReadResult& result);
    /// True when a tracked background task (search/export/profile/report) or a file
    /// open is in flight. Navigation must be refused in these states because it would
    /// race the same parser QFile that the background task is reading (B7-B).
    [[nodiscard]] bool isBusyWithBackgroundOp() const;
    void runTracked(std::function<void()> task);
    [[nodiscard]] bool hasRunningTasks() const;
    /// Idle with no background task still returning: a file may be opened.
    [[nodiscard]] bool isQuiescent() const;
    void onTrackedTaskFinished();
    void cancelEngines();
    void finishCancel();
    void closeParsers();
    void connectPstSignals();
    void connectMboxSignals();
    void connectSearchSignals();
    void connectExportSignals();
    void connectProfileSignals();
    void handleParserError(const QString& error);
    /// The parser's open results, queued from the worker thread the open runs on.
    void onPstFileOpened(const sak::PstFileInfo& info);
    void onPstFolderTreeLoaded(const sak::PstFolderTree& tree);
    [[nodiscard]] bool pstOpenStillWanted() const;
    State m_state = State::Idle;

    // Identity of the one in-flight navigation request. Parser errorOccurred carries
    // no request identity, so the controller restores it before forwarding a failure.
    bool m_folder_request_pending{false};
    uint64_t m_pending_folder_id{0};
    int m_pending_folder_offset{0};
    bool m_detail_request_pending{false};
    uint64_t m_pending_detail_id{0};

    // File type tracking
    enum class FileType : std::uint8_t {
        None,
        Pst,
        Ost,
        Mbox
    };
    FileType m_file_type = FileType::None;

    // Workers. Shared and parentless: a background task reaches them through raw pointers, so a
    // controller going away while one still runs hands them to sak::ThreadCustody with the task.
    std::shared_ptr<PstParser> m_pst_parser;
    std::shared_ptr<MboxParser> m_mbox_parser;
    std::shared_ptr<EmailSearchWorker> m_search_worker;
    std::shared_ptr<EmailExportWorker> m_export_worker;
    std::shared_ptr<EmailProfileManager> m_profile_manager;
    std::unique_ptr<EmailReportGenerator> m_report_generator;

    /// Every background task's future, so Cancel, Close and teardown know what still runs. None
    /// is ever waited for on this thread: a task still running at teardown goes to custody.
    QList<QFuture<void>> m_tasks;
    /// One watcher per tracked task, erased once its finished signal has been handled; a list,
    /// so each keeps its place while others come and go.
    std::list<QFutureWatcher<void>> m_task_watchers;
    /// A Cancel is settling: Idle once the last task returns.
    bool m_cancelling{false};
    /// That Cancel stopped an open (a store's or a mailbox's), which is abandoned when it settles.
    bool m_abandon_open{false};
    /// A Close is waiting for the last task to return before it closes the parsers.
    bool m_close_pending{false};

    // Cached data for reports
    sak::PstFileInfo m_cached_file_info;
    sak::PstFolderTree m_cached_folder_tree;
    QVector<sak::EmailClientProfile> m_cached_profiles;
    QVector<sak::EmailExportResult> m_cached_exports;
    int m_search_count = 0;
    int m_total_search_hits = 0;
    /// Set by stopFolderRead(); shared with the read in flight, never the controller itself.
    std::shared_ptr<std::atomic_bool> m_folder_read_stop;
};
