// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_inspector_controller.cpp
/// @brief Orchestrates all email inspection workers

#include "sak/email_inspector_controller.h"

#include "sak/email_export_worker.h"
#include "sak/email_profile_manager.h"
#include "sak/email_report_generator.h"
#include "sak/email_search_worker.h"
#include "sak/format_utils.h"
#include "sak/io_write_utils.h"
#include "sak/logger.h"
#include "sak/mbox_parser.h"
#include "sak/pst_parser.h"
#include "sak/thread_custody.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QMetaObject>
#include <QPointer>
#include <QtConcurrent>

#include <algorithm>
#include <climits>
#include <optional>

namespace {
bool writeReportFile(const QString& path, const QByteArray& content, const char* label) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        sak::logWarning("Report: could not write {}: {}", label, path.toStdString());
        return false;
    }

    // Reject a short write, not just an error return: a partial report file read as
    // a completed one is worse than none (B7-18).
    const bool ok = sak::writeFully(file, content);
    file.close();
    if (!ok) {
        sak::logWarning("Report: {} write error: {}", label, path.toStdString());
        return false;
    }
    return true;
}

/// Accumulate per-item-type totals from the folder tree into the report statistics.
/// Folders are classified by their container class (mail folders -- IPF.Note or an
/// unset class -- count as emails); walked recursively so subfolders are included.
void accumulateFolderStats(const sak::PstFolderTree& tree, EmailReportGenerator::ReportData& data) {
    for (const auto& folder : tree) {
        const QString& cls = folder.container_class;
        if (cls.startsWith(QStringLiteral("IPF.Contact"), Qt::CaseInsensitive)) {
            data.total_contacts += folder.content_count;
        } else if (cls.startsWith(QStringLiteral("IPF.Appointment"), Qt::CaseInsensitive)) {
            data.total_calendar_items += folder.content_count;
        } else if (cls.startsWith(QStringLiteral("IPF.Task"), Qt::CaseInsensitive)) {
            data.total_tasks += folder.content_count;
        } else if (cls.startsWith(QStringLiteral("IPF.StickyNote"), Qt::CaseInsensitive)) {
            data.total_notes += folder.content_count;
        } else if (!cls.startsWith(QStringLiteral("IPF.Journal"), Qt::CaseInsensitive)) {
            // A journal entry is no email, and the report has no line of its own for them.
            data.total_emails += folder.content_count;
        }
        accumulateFolderStats(folder.children, data);
    }
}

/// Clean up a partial HTML/JSON report pair and build its failure message.
/// If one output was written before the other failed, remove the written file so no
/// misleading half-pair is left behind, then return the "could not write ..." message
/// naming the outputs that failed (B7-B). Removals happen in html-then-json order to
/// match the original inline side-effect order.
QString cleanupPartialReport(const QString& html_path,
                             bool html_ok,
                             const QString& json_path,
                             bool json_ok) {
    if (html_ok) {
        QFile::remove(html_path);
    }
    if (json_ok) {
        QFile::remove(json_path);
    }
    QStringList failed;
    if (!html_ok) {
        failed.append(QStringLiteral("HTML"));
    }
    if (!json_ok) {
        failed.append(QStringLiteral("JSON"));
    }
    return QStringLiteral("Report generation failed: could not write %1")
        .arg(failed.join(QStringLiteral(", ")));
}

QString itemsCount(qint64 count) {
    return sak::countOf(count, QStringLiteral("item"), QStringLiteral("items"));
}

/// What a teardown hands to custody with a task still running: everything a task reaches.
struct EmailEngines {
    std::shared_ptr<PstParser> pst;
    std::shared_ptr<MboxParser> mbox;
    std::shared_ptr<EmailSearchWorker> search;
    std::shared_ptr<EmailExportWorker> exporter;
    std::shared_ptr<EmailProfileManager> profiles;
};

/// One MBOX attachment read on a pool thread: its bytes (none when it could not be read) and name.
struct MboxAttachmentRead {
    std::optional<QByteArray> data;
    QString filename;
};

MboxAttachmentRead readMboxAttachment(MboxParser* mbox, int msg_idx, int attachment_index) {
    MboxAttachmentRead read;
    auto result = mbox->readAttachmentData(sak::MboxMessageIndex{msg_idx},
                                           sak::MboxAttachmentIndex{attachment_index});
    if (!result) {
        return read;
    }
    read.data = *result;
    auto detail = mbox->readMessageDetail(msg_idx);
    if (detail && attachment_index >= 0 && attachment_index < detail->attachments.size()) {
        read.filename = detail->attachments.at(attachment_index).long_filename;
    }
    return read;
}
}  // namespace

// ============================================================================
// Construction / Destruction
// ============================================================================

EmailInspectorController::EmailInspectorController(QObject* parent)
    : QObject(parent)
    , m_pst_parser(std::make_shared<PstParser>())
    , m_mbox_parser(std::make_shared<MboxParser>())
    , m_search_worker(std::make_shared<EmailSearchWorker>())
    , m_export_worker(std::make_shared<EmailExportWorker>())
    , m_profile_manager(std::make_shared<EmailProfileManager>())
    , m_report_generator(std::make_unique<EmailReportGenerator>(this)) {
    connectPstSignals();
    connectMboxSignals();
    connectSearchSignals();
    connectExportSignals();
    connectProfileSignals();
}

EmailInspectorController::~EmailInspectorController() {
    // Not joined: every parser and worker is told to stop, and a task still returning keeps
    // them, in custody, until it has, instead of holding the GUI thread.
    cancelEngines();
    if (!hasRunningTasks()) {
        return;
    }
    const auto engines = std::make_shared<EmailEngines>(EmailEngines{
        .pst = m_pst_parser,
        .mbox = m_mbox_parser,
        .search = m_search_worker,
        .exporter = m_export_worker,
        .profiles = m_profile_manager,
    });
    for (const QFuture<void>& task : std::as_const(m_tasks)) {
        if (!task.isFinished()) {
            sak::ThreadCustody::retainFuture(
                task, engines, QStringLiteral("Email Inspector task running at teardown"));
        }
    }
}

// ============================================================================
// State Management
// ============================================================================

EmailInspectorController::State EmailInspectorController::currentState() const {
    return m_state;
}

void EmailInspectorController::setState(State new_state) {
    if (m_state != new_state) {
        m_state = new_state;
        Q_EMIT stateChanged(new_state);
    }
}

bool EmailInspectorController::isBusyWithBackgroundOp() const {
    switch (m_state) {
    case State::Idle:
    case State::LoadingFolderItems:
    case State::LoadingItemDetail:
    case State::LoadingProperties:
        // Idle, or a parser-serialized navigation load already in flight: safe to
        // dispatch the next navigation call.
        return false;
    default:
        // Opening / Searching / Exporting / profile ops / report: a background task
        // or file open is reading the parser; navigating now would race its QFile.
        return true;
    }
}

// ============================================================================
// File Operations
// ============================================================================

void EmailInspectorController::openFile(const QString& file_path) {
    // A task still returning from a Cancel reads the parser that this would reopen.
    if (!isQuiescent()) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot open file: another operation in progress"));
        return;
    }

    closeFile();
    setState(State::Opening);

    const QFileInfo fi(file_path);
    const QString suffix = fi.suffix().toLower();

    if (suffix == QStringLiteral("pst") || suffix == QStringLiteral("ost") ||
        suffix == QStringLiteral("nst")) {
        // An NST, Outlook's cache of Microsoft 365 group mail, has the same layout as an OST.
        const bool is_ost = (suffix != QStringLiteral("pst"));
        m_file_type = is_ost ? FileType::Ost : FileType::Pst;
        sak::logInfo("Opening {} file: {}", is_ost ? "OST" : "PST", file_path.toStdString());
        Q_EMIT logOutput(QStringLiteral("Opening %1...").arg(fi.fileName()));
        // Reading a store's structure takes seconds to a minute on a large or remote one: it runs
        // on a worker thread, so the panel paints and offers Stop meanwhile, and the parser's
        // signals arrive queued. The state stays Opening until the folder tree is in (L15).
        runTracked([pst = m_pst_parser.get(), file_path] { pst->open(file_path); });
    } else if (suffix == QStringLiteral("mbox") ||
               (suffix.isEmpty() && MboxParser::looksLikeMailbox(file_path))) {
        // Thunderbird's mailboxes have no extension, so those are recognized by their contents.
        m_file_type = FileType::Mbox;
        sak::logInfo("Opening MBOX file: {}", file_path.toStdString());
        Q_EMIT logOutput(QStringLiteral("Opening %1...").arg(fi.fileName()));
        m_mbox_parser->open(file_path);
    } else {
        // Also the rejection for an empty path: it has no suffix, so it can never
        // match a supported format.
        m_file_type = FileType::None;
        setState(State::Idle);
        Q_EMIT errorOccurred(QStringLiteral("Unsupported file format: %1").arg(suffix));
    }
}

void EmailInspectorController::closeFile() {
    // Cancel any in-flight background task BEFORE tearing down the parser it may still be
    // reading through: close() otherwise races a QtConcurrent pool thread still inside the
    // parser (use-after-close). (B7-15) Not waited for here: while a task is still returning,
    // the close happens when the last one has.
    cancelOperation();
    if (hasRunningTasks()) {
        m_close_pending = true;
        return;
    }
    closeParsers();
}

void EmailInspectorController::closeParsers() {
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        m_pst_parser->close();
    } else if (m_file_type == FileType::Mbox) {
        m_mbox_parser->close();
    }

    m_file_type = FileType::None;
    m_cached_file_info = {};
    m_cached_folder_tree.clear();
    setState(State::Idle);
    Q_EMIT fileClosed();
}

bool EmailInspectorController::isFileOpen() const {
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        return m_pst_parser->isOpen();
    }
    if (m_file_type == FileType::Mbox) {
        return m_mbox_parser->isOpen();
    }
    return false;
}

sak::PstFileInfo EmailInspectorController::fileInfo() const {
    return m_cached_file_info;
}

// ============================================================================
// Folder / Item Navigation
// ============================================================================

void EmailInspectorController::loadFolderItems(uint64_t folder_node_id, int offset, int limit) {
    if (isBusyWithBackgroundOp()) {
        const QString error = QStringLiteral("Cannot navigate: operation in progress");
        Q_EMIT folderItemsFailed(folder_node_id, offset, error);
        Q_EMIT errorOccurred(error);
        return;
    }
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        m_folder_request_pending = true;
        m_pending_folder_id = folder_node_id;
        m_pending_folder_offset = offset;
        setState(State::LoadingFolderItems);
        m_pst_parser->loadFolderItems(folder_node_id, offset, limit);
    } else if (m_file_type == FileType::Mbox) {
        m_folder_request_pending = true;
        m_pending_folder_id = folder_node_id;
        m_pending_folder_offset = offset;
        setState(State::LoadingFolderItems);
        m_mbox_parser->loadMessages(offset, limit);
    } else {
        const QString error = QStringLiteral("Cannot navigate: no file is open");
        Q_EMIT folderItemsFailed(folder_node_id, offset, error);
        Q_EMIT errorOccurred(error);
    }
}

void EmailInspectorController::loadItemDetail(uint64_t item_node_id) {
    if (isBusyWithBackgroundOp()) {
        const QString error = QStringLiteral("Cannot navigate: operation in progress");
        Q_EMIT itemDetailFailed(item_node_id, error);
        Q_EMIT errorOccurred(error);
        return;
    }
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        m_detail_request_pending = true;
        m_pending_detail_id = item_node_id;
        setState(State::LoadingItemDetail);
        m_pst_parser->loadItemDetail(item_node_id);
    } else if (m_file_type == FileType::Mbox) {
        // MBOX item ids are message indices. Narrowing an id above INT_MAX would
        // wrap to a different, in-range index and silently load the wrong
        // message, so reject it here instead of casting.
        if (item_node_id > static_cast<uint64_t>(INT_MAX)) {
            const QString error = QStringLiteral("Invalid MBOX message id: %1").arg(item_node_id);
            Q_EMIT itemDetailFailed(item_node_id, error);
            Q_EMIT errorOccurred(error);
            return;
        }
        m_detail_request_pending = true;
        m_pending_detail_id = item_node_id;
        setState(State::LoadingItemDetail);
        m_mbox_parser->loadMessageDetail(static_cast<int>(item_node_id));
    } else {
        const QString error = QStringLiteral("Cannot navigate: no file is open");
        Q_EMIT itemDetailFailed(item_node_id, error);
        Q_EMIT errorOccurred(error);
    }
}

void EmailInspectorController::loadItemProperties(uint64_t item_node_id) {
    if (isBusyWithBackgroundOp()) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot navigate: operation in progress"));
        return;
    }
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        setState(State::LoadingProperties);
        m_pst_parser->loadItemProperties(item_node_id);
    } else if (m_file_type == FileType::Mbox) {
        // MBOX has no MAPI properties; emit empty result
        Q_EMIT itemPropertiesLoaded(item_node_id, {});
    }
}

void EmailInspectorController::loadAttachmentContent(uint64_t message_node_id,
                                                     int attachment_index) {
    if (isBusyWithBackgroundOp()) {
        // Refused, but the caller still asked for THIS attachment, so the rejection must
        // carry its identity: a batch save has to be able to resolve every request it
        // issued (via ready or failed) or it would hang with the save controls latched.
        const QString message = QStringLiteral("Cannot load attachment: operation in progress");
        Q_EMIT attachmentContentFailed(message_node_id, attachment_index, message);
        Q_EMIT errorOccurred(message);
        return;
    }
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        m_pst_parser->loadAttachmentContent(message_node_id, attachment_index);
    } else if (m_file_type == FileType::Mbox) {
        const int msg_idx = static_cast<int>(message_node_id);
        // The task reaches the parser, never the controller: its answer is posted to the
        // application thread and given only to a controller that still exists.
        const QPointer<EmailInspectorController> self(this);
        MboxParser* mbox = m_mbox_parser.get();
        runTracked([self, mbox, msg_idx, attachment_index] {
            const MboxAttachmentRead read = readMboxAttachment(mbox, msg_idx, attachment_index);
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [self, msg_idx, attachment_index, read] {
                    if (self.isNull()) {
                        return;
                    }
                    const auto id = static_cast<uint64_t>(msg_idx);
                    if (read.data) {
                        Q_EMIT self->attachmentContentReady(
                            id, attachment_index, *read.data, read.filename);
                        return;
                    }
                    const QString message = QStringLiteral("Failed to extract attachment");
                    Q_EMIT self->attachmentContentFailed(id, attachment_index, message);
                    Q_EMIT self->errorOccurred(message);
                },
                Qt::QueuedConnection);
        });
    } else {
        const QString message = QStringLiteral("Cannot load attachment: no file is open");
        Q_EMIT attachmentContentFailed(message_node_id, attachment_index, message);
        Q_EMIT errorOccurred(message);
    }
}

// ============================================================================
// Background folder reads (Calendar, Contacts)
// ============================================================================

namespace {

/// The node ids whose records @p request asks for, in folder order, up to its limit.
QVector<uint64_t> recordsToRead(const EmailFolderReadRequest& request,
                                const QVector<EmailFolderReadPage>& pages) {
    QVector<uint64_t> wanted;
    for (const EmailFolderReadPage& page : pages) {
        for (const sak::PstItemSummary& item : page.items) {
            if (!request.detail_types.contains(item.item_type)) {
                continue;
            }
            if (request.max_details > 0 && wanted.size() >= request.max_details) {
                return wanted;
            }
            wanted.append(item.node_id);
        }
    }
    return wanted;
}

/// The whole read, on a pool thread: the same page and record reads the panel's navigation
/// makes, one after another.
EmailFolderReadResult readFolderPagesAndDetails(PstParser* pst,
                                                const EmailFolderReadRequest& request,
                                                const std::atomic_bool& stop,
                                                const std::function<void(int, int)>& progress) {
    EmailFolderReadResult result;
    for (const uint64_t folder_id : request.folder_ids) {
        if (stop.load()) {
            result.stopped = true;
            return result;
        }
        auto page = pst->readFolderPage(folder_id, 0, request.per_folder_limit);
        if (!page) {
            result.error = PstParser::folderItemsError(page.error());
            return result;
        }
        result.pages.append({
            .folder_id = folder_id,
            .items = std::move(page->items),
            .total = page->total,
        });
    }
    const QVector<uint64_t> wanted = recordsToRead(request, result.pages);
    const int total = static_cast<int>(wanted.size());
    for (int index = 0; index < total; ++index) {
        if (stop.load()) {
            result.stopped = true;
            return result;
        }
        progress(index, total);
        auto detail = pst->readItemDetail(wanted.at(index));
        if (detail) {
            result.details.insert(wanted.at(index), std::move(*detail));
        }
    }
    return result;
}

}  // namespace

void EmailInspectorController::readFoldersWithDetails(const EmailFolderReadRequest& request) {
    EmailFolderReadResult refused;
    if (m_state != State::Idle) {
        refused.error = QStringLiteral("Cannot read the folders: operation in progress");
    } else if (!isFileOpen() || (m_file_type != FileType::Pst && m_file_type != FileType::Ost)) {
        refused.error = QStringLiteral("Cannot read the folders: no PST or OST file is open");
    }
    if (!refused.error.isEmpty()) {
        Q_EMIT foldersRead(refused);
        return;
    }
    setState(State::ReadingFolders);
    m_folder_read_stop = std::make_shared<std::atomic_bool>(false);
    // The task reaches the parser and its stop flag, never the controller: progress and the
    // answer are posted to the application thread and given only to a controller that exists.
    const QPointer<EmailInspectorController> self(this);
    PstParser* pst = m_pst_parser.get();
    runTracked([self, pst, request, stop = m_folder_read_stop] {
        const auto progress = [self](int done, int total) {
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [self, done, total] {
                    if (!self.isNull()) {
                        Q_EMIT self->foldersReadProgress(done, total);
                    }
                },
                Qt::QueuedConnection);
        };
        const EmailFolderReadResult result =
            readFolderPagesAndDetails(pst, request, *stop, progress);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, result] {
                if (!self.isNull()) {
                    self->finishFolderRead(result);
                }
            },
            Qt::QueuedConnection);
    });
}

void EmailInspectorController::stopFolderRead() {
    if (m_folder_read_stop) {
        m_folder_read_stop->store(true);
    }
}

void EmailInspectorController::finishFolderRead(const EmailFolderReadResult& result) {
    m_folder_read_stop.reset();
    if (m_state == State::ReadingFolders) {
        setState(State::Idle);
    }
    Q_EMIT foldersRead(result);
}

// ============================================================================
// Search
// ============================================================================

void EmailInspectorController::startSearch(const sak::EmailSearchCriteria& criteria) {
    if (m_state != State::Idle && m_state != State::LoadingFolderItems) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot search: operation in progress"));
        return;
    }
    // With no file open, neither branch below launches a task, so the state would
    // latch at Searching forever. Refuse without changing state (B7-23).
    if (!isFileOpen()) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot search: no file is open"));
        return;
    }

    setState(State::Searching);
    m_search_count++;

    Q_EMIT logOutput(QStringLiteral("Searching for \"%1\"...").arg(criteria.query_text));

    EmailSearchWorker* search = m_search_worker.get();
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        runTracked([search, pst = m_pst_parser.get(), criteria] { search->search(pst, criteria); });
    } else if (m_file_type == FileType::Mbox) {
        runTracked(
            [search, mbox = m_mbox_parser.get(), criteria] { search->searchMbox(mbox, criteria); });
    }
}

// ============================================================================
// Export
// ============================================================================

void EmailInspectorController::exportItems(const sak::EmailExportConfig& config) {
    if (m_state != State::Idle) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot export: operation in progress"));
        return;
    }
    // No open file -> no export task is launched; refuse rather than latch the state
    // at Exporting forever (B7-23).
    if (!isFileOpen()) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot export: no file is open"));
        return;
    }

    setState(State::Exporting);
    Q_EMIT logOutput(QStringLiteral("Starting export to %1...").arg(config.output_path));

    EmailExportWorker* exporter = m_export_worker.get();
    if (m_file_type == FileType::Pst || m_file_type == FileType::Ost) {
        runTracked(
            [exporter, pst = m_pst_parser.get(), config] { exporter->exportItems(pst, config); });
    } else if (m_file_type == FileType::Mbox) {
        runTracked([exporter, mbox = m_mbox_parser.get(), config] {
            exporter->exportMboxItems(mbox, config);
        });
    }
}

// ============================================================================
// Profile Manager
// ============================================================================

void EmailInspectorController::discoverProfiles() {
    // Single-flight (B7-16): discovery/backup/restore share the profile manager's
    // m_profiles / m_backup_dest_names / m_cancelled, so refuse to launch a second
    // background operation while any is running instead of racing those members.
    if (m_state != State::Idle) {
        Q_EMIT errorOccurred(
            QStringLiteral("Cannot discover profiles: another operation in progress"));
        return;
    }
    setState(State::DiscoveringProfiles);
    Q_EMIT logOutput(QStringLiteral("Discovering email client profiles..."));

    runTracked([profiles = m_profile_manager.get()] { profiles->discoverProfiles(); });
}

void EmailInspectorController::backupProfiles(const QVector<int>& profile_indices,
                                              const QString& backup_path) {
    if (m_state != State::Idle) {
        Q_EMIT errorOccurred(
            QStringLiteral("Cannot back up profiles: another operation in progress"));
        return;
    }
    setState(State::BackingUp);
    Q_EMIT logOutput(QStringLiteral("Backing up profiles to %1...").arg(backup_path));

    runTracked([profiles = m_profile_manager.get(), profile_indices, backup_path] {
        profiles->backupProfiles(profile_indices, backup_path);
    });
}

void EmailInspectorController::restoreProfiles(const QString& manifest_path) {
    if (m_state != State::Idle) {
        Q_EMIT errorOccurred(
            QStringLiteral("Cannot restore profiles: another operation in progress"));
        return;
    }
    setState(State::Restoring);
    Q_EMIT logOutput(QStringLiteral("Restoring profiles from %1...").arg(manifest_path));

    runTracked([profiles = m_profile_manager.get(), manifest_path] {
        profiles->restoreProfiles(manifest_path);
    });
}

// ============================================================================
// Report Generation
// ============================================================================

void EmailInspectorController::generateReport(const QString& output_path,
                                              const QString& technician,
                                              const QString& ticket,
                                              const QString& customer) {
    if (m_state != State::Idle) {
        Q_EMIT errorOccurred(
            QStringLiteral("Cannot generate report: another operation in progress"));
        return;
    }
    setState(State::GeneratingReport);

    const QDir output_dir(output_path);
    if (!output_dir.mkpath(QStringLiteral("."))) {
        const auto message = QStringLiteral("Cannot create report directory: %1").arg(output_path);
        sak::logError("Report: {}", message.toStdString());
        Q_EMIT errorOccurred(message);
        setState(State::Idle);
        return;
    }

    EmailReportGenerator::ReportData data;
    data.technician_name = technician;
    data.ticket_number = ticket;
    data.customer_name = customer;
    data.report_date = QDateTime::currentDateTime();
    data.file_info = m_cached_file_info;
    data.folder_tree = m_cached_folder_tree;
    data.export_results = m_cached_exports;
    data.discovered_profiles = m_cached_profiles;
    data.searches_performed = m_search_count;
    data.total_search_hits = m_total_search_hits;
    // Populate the per-item-type totals from the cached folder tree so the report's
    // statistics section is not left at zero (B7-B).
    accumulateFolderStats(m_cached_folder_tree, data);

    // Both outputs must succeed: a report where only one of HTML/JSON was written is a
    // partial, misleading deliverable, so surface which output failed and fail closed
    // rather than reporting the report generated (B7-B).
    const QString html_path = output_path + QStringLiteral("/email_report.html");
    const bool html_ok =
        writeReportFile(html_path, m_report_generator->generateHtml(data).toUtf8(), "HTML");

    const QString json_path = output_path + QStringLiteral("/email_report.json");
    const bool json_ok = writeReportFile(json_path, m_report_generator->generateJson(data), "JSON");

    if (html_ok && json_ok) {
        sak::logInfo("Report generated at: {}", output_path.toStdString());
        Q_EMIT logOutput(QStringLiteral("Report saved to %1").arg(output_path));
        Q_EMIT reportGenerated(output_path);
    } else {
        // A partial HTML/JSON pair is a misleading deliverable: remove whichever file was
        // written and fail closed, naming the output(s) that failed (B7-B).
        const auto message = cleanupPartialReport(html_path, html_ok, json_path, json_ok);
        sak::logError("Report: {}", message.toStdString());
        Q_EMIT errorOccurred(message);
    }
    setState(State::Idle);
}

// ============================================================================
// Cancel
// ============================================================================

void EmailInspectorController::runTracked(std::function<void()> task) {
    // Kept so Cancel, Close and teardown know what still runs. A task reaches the parsers and
    // workers through raw pointers, never `this`, so teardown can hand them to custody with it.
    m_tasks.removeIf([](const QFuture<void>& done) { return done.isFinished(); });
    const QFuture<void> future = QtConcurrent::run(std::move(task));
    m_tasks.append(future);
    // Each watcher is a member, so it ends with the controller at the latest; once its task has
    // finished it is erased after its own signal returns (a watcher must outlive its emission).
    QFutureWatcher<void>& watcher = m_task_watchers.emplace_back();
    const auto entry = std::prev(m_task_watchers.end());
    connect(&watcher, &QFutureWatcherBase::finished, this, [this, entry] {
        QMetaObject::invokeMethod(
            this, [this, entry] { m_task_watchers.erase(entry); }, Qt::QueuedConnection);
        onTrackedTaskFinished();
    });
    watcher.setFuture(future);
}

bool EmailInspectorController::hasRunningTasks() const {
    return std::ranges::any_of(m_tasks,
                               [](const QFuture<void>& task) { return !task.isFinished(); });
}

bool EmailInspectorController::isQuiescent() const {
    return m_state == State::Idle && !hasRunningTasks();
}

void EmailInspectorController::onTrackedTaskFinished() {
    if (hasRunningTasks()) {
        return;
    }
    m_tasks.clear();
    if (m_cancelling) {
        finishCancel();
    }
    if (m_close_pending) {
        m_close_pending = false;
        closeParsers();
    }
}

void EmailInspectorController::cancelEngines() {
    stopFolderRead();
    m_pst_parser->cancel();
    m_mbox_parser->cancel();
    m_search_worker->cancel();
    m_export_worker->cancel();
    m_profile_manager->cancel();
}

void EmailInspectorController::cancelOperation() {
    // Stopping while a mailbox is still being counted abandons the open: it has no message list
    // to show, and leaving it half-open would leave the panel believing nothing is loaded.
    if (m_state == State::Opening && m_file_type != FileType::None) {
        m_abandon_open = true;
    }
    cancelEngines();
    if (hasRunningTasks()) {
        // Not waited for: every task polls the flags set above. Until the last one returns the
        // state stays as it is, so new work is refused, and onTrackedTaskFinished settles it.
        m_cancelling = true;
        return;
    }
    finishCancel();
}

void EmailInspectorController::finishCancel() {
    m_cancelling = false;
    if (m_abandon_open) {
        m_abandon_open = false;
        if (m_file_type == FileType::Mbox) {
            m_mbox_parser->close();
        } else {
            m_pst_parser->close();
        }
        m_file_type = FileType::None;
        m_cached_file_info = {};
        m_cached_folder_tree.clear();
    }
    m_folder_request_pending = false;
    m_detail_request_pending = false;
    setState(State::Idle);
}

// ============================================================================
// Signal Connections
// ============================================================================

bool EmailInspectorController::pstOpenStillWanted() const {
    // Stopped while opening: the open's results may still be queued, and the store is closed (or
    // is closed when the open returns), so they are dropped (L15).
    return m_state == State::Opening && !m_abandon_open;
}

void EmailInspectorController::onPstFileOpened(const sak::PstFileInfo& info) {
    if (!pstOpenStillWanted()) {
        return;
    }
    m_cached_file_info = info;
    Q_EMIT fileOpened(info);
    Q_EMIT logOutput(
        QStringLiteral("Opened: %1 (%2)")
            .arg(info.display_name,
                 sak::countOf(info.total_items, QStringLiteral("item"), QStringLiteral("items"))));
}

void EmailInspectorController::onPstFolderTreeLoaded(const sak::PstFolderTree& tree) {
    if (!pstOpenStillWanted()) {
        return;
    }
    m_cached_folder_tree = tree;
    Q_EMIT folderTreeLoaded(tree);
    setState(State::Idle);
}

void EmailInspectorController::connectPstSignals() {
    connect(m_pst_parser.get(),
            &PstParser::fileOpened,
            this,
            &EmailInspectorController::onPstFileOpened);
    connect(m_pst_parser.get(),
            &PstParser::folderTreeLoaded,
            this,
            &EmailInspectorController::onPstFolderTreeLoaded);

    connect(m_pst_parser.get(),
            &PstParser::folderItemsLoaded,
            this,
            [this](uint64_t fid, QVector<sak::PstItemSummary> items, int total) {
                m_folder_request_pending = false;
                Q_EMIT folderItemsLoaded(fid, items, total);
                setState(State::Idle);
            });

    connect(m_pst_parser.get(),
            &PstParser::itemDetailLoaded,
            this,
            [this](const sak::PstItemDetail& detail) {
                m_detail_request_pending = false;
                Q_EMIT itemDetailLoaded(detail);
                setState(State::Idle);
            });

    connect(m_pst_parser.get(),
            &PstParser::itemPropertiesLoaded,
            this,
            [this](uint64_t id, QVector<sak::MapiProperty> props) {
                Q_EMIT itemPropertiesLoaded(id, props);
                setState(State::Idle);
            });

    connect(m_pst_parser.get(),
            &PstParser::attachmentContentReady,
            this,
            [this](uint64_t mid, int idx, QByteArray data, QString name) {
                Q_EMIT attachmentContentReady(mid, idx, data, name);
            });

    connect(m_pst_parser.get(),
            &PstParser::attachmentContentFailed,
            this,
            [this](uint64_t mid, int idx, QString err) {
                Q_EMIT attachmentContentFailed(mid, idx, err);
            });

    connect(m_pst_parser.get(),
            &PstParser::progressUpdated,
            this,
            &EmailInspectorController::progressUpdated);

    connect(m_pst_parser.get(),
            &PstParser::errorOccurred,
            this,
            &EmailInspectorController::handleParserError);
}

void EmailInspectorController::connectMboxSignals() {
    // Opening checks the file is a mailbox; counting its messages means reading all of it, which
    // on a large mailbox is not something to do on the GUI thread. The state stays Opening until
    // the count is in, and the file is announced only then, with the real number.
    connect(m_mbox_parser.get(), &MboxParser::fileOpened, this, [this](const QString& path) {
        m_cached_file_info = {};
        m_cached_file_info.file_path = path;
        runTracked([this]() { m_mbox_parser->indexMessages(); });
    });

    connect(m_mbox_parser.get(), &MboxParser::indexingComplete, this, [this](int count) {
        if (m_state != State::Opening) {
            return;
        }
        const QFileInfo file(m_cached_file_info.file_path);
        sak::PstFileInfo info;
        info.file_path = m_cached_file_info.file_path;
        info.display_name = file.fileName();
        info.file_size_bytes = file.size();
        info.total_items = count;
        info.is_unicode = true;
        info.last_modified = file.lastModified();
        m_cached_file_info = info;
        Q_EMIT mboxOpened(count);
        Q_EMIT fileOpened(info);
        setState(State::Idle);
    });

    connect(m_mbox_parser.get(),
            &MboxParser::messagesLoaded,
            this,
            [this](QVector<sak::MboxMessage> msgs, int total) {
                m_folder_request_pending = false;
                Q_EMIT mboxMessagesLoaded(msgs, total);
                setState(State::Idle);
            });

    connect(m_mbox_parser.get(),
            &MboxParser::messageDetailLoaded,
            this,
            [this](sak::MboxMessageDetail detail) {
                m_detail_request_pending = false;
                Q_EMIT mboxMessageDetailLoaded(detail);
                setState(State::Idle);
            });

    connect(m_mbox_parser.get(),
            &MboxParser::progressUpdated,
            this,
            &EmailInspectorController::progressUpdated);

    connect(m_mbox_parser.get(),
            &MboxParser::errorOccurred,
            this,
            &EmailInspectorController::handleParserError);
}

void EmailInspectorController::handleParserError(const QString& error) {
    if (m_state == State::Opening && m_file_type == FileType::Mbox) {
        // The mailbox could not be read through: nothing can be listed from it.
        m_mbox_parser->close();
        m_file_type = FileType::None;
    }
    if (m_state == State::LoadingFolderItems && m_folder_request_pending) {
        Q_EMIT folderItemsFailed(m_pending_folder_id, m_pending_folder_offset, error);
    } else if (m_state == State::LoadingItemDetail && m_detail_request_pending) {
        Q_EMIT itemDetailFailed(m_pending_detail_id, error);
    }
    m_folder_request_pending = false;
    m_detail_request_pending = false;
    Q_EMIT errorOccurred(error);
    setState(State::Idle);
}

void EmailInspectorController::connectSearchSignals() {
    connect(m_search_worker.get(),
            &EmailSearchWorker::searchHit,
            this,
            &EmailInspectorController::searchHit);

    connect(m_search_worker.get(), &EmailSearchWorker::searchComplete, this, [this](int total) {
        m_total_search_hits += total;
        Q_EMIT searchComplete(total);
        Q_EMIT logOutput(QStringLiteral("Search complete: %1 hits").arg(total));
        setState(State::Idle);
    });

    // searchCancelled is the OTHER terminal event (the worker emits exactly one of the two per
    // run). It must also return the controller to Idle -- otherwise a canceled search would
    // latch the busy state forever and block every later operation. The partial hits are real
    // matches found before the stop, so they still count toward m_total_search_hits.
    connect(m_search_worker.get(), &EmailSearchWorker::searchCancelled, this, [this](int partial) {
        m_total_search_hits += partial;
        Q_EMIT searchCancelled(partial);
        Q_EMIT logOutput(QStringLiteral("Search canceled: %1")
                             .arg(sak::countOf(partial,
                                               QStringLiteral("partial hit"),
                                               QStringLiteral("partial hits"))));
        setState(State::Idle);
    });

    connect(m_search_worker.get(), &EmailSearchWorker::errorOccurred, this, [this](QString err) {
        // A search errorOccurred is NON-terminal: EmailSearchWorker reports a per-folder read
        // failure and keeps scanning the remaining folders, then always emits searchComplete on
        // exit. Clearing the busy state here would drop m_state to Idle mid-scan and let a second
        // operation (export/search) enter the unsynchronized parser while the pool thread is still
        // reading it. Forward the error only; the terminal searchComplete handler is the single
        // place that returns to Idle.
        Q_EMIT errorOccurred(err);
    });
}

void EmailInspectorController::connectExportSignals() {
    connect(m_export_worker.get(),
            &EmailExportWorker::exportStarted,
            this,
            &EmailInspectorController::exportStarted);

    connect(m_export_worker.get(),
            &EmailExportWorker::exportProgress,
            this,
            &EmailInspectorController::exportProgress);

    connect(m_export_worker.get(),
            &EmailExportWorker::exportComplete,
            this,
            [this](sak::EmailExportResult result) {
                m_cached_exports.append(result);
                Q_EMIT exportComplete(result);
                // EmailExportWorker delivers outright failures, cancellations and partial exports
                // through this SAME exportComplete channel (its errorOccurred is declared but never
                // emitted), recording the reason in result.errors / result.items_failed. Logging
                // every one as "Export complete" reports failures as successes, so branch on the
                // real outcome and surface an error when nothing (or not everything) was exported.
                if (result.items_exported == 0 &&
                    (!result.errors.isEmpty() || result.items_failed > 0)) {
                    Q_EMIT errorOccurred(
                        result.errors.isEmpty()
                            ? QStringLiteral("Export failed: %1 could not be exported")
                                  .arg(itemsCount(result.items_failed))
                            : QStringLiteral("Export failed: %1")
                                  .arg(result.errors.join(QStringLiteral("; "))));
                } else if (result.items_failed > 0 || !result.errors.isEmpty()) {
                    Q_EMIT errorOccurred(
                        QStringLiteral("Export incomplete: %1 exported, %2 failed -- %3")
                            .arg(itemsCount(result.items_exported))
                            .arg(result.items_failed)
                            .arg(result.errors.join(QStringLiteral("; "))));
                } else {
                    Q_EMIT logOutput(QStringLiteral("Export complete: %1 (%2)")
                                         .arg(itemsCount(result.items_exported))
                                         .arg(result.export_format));
                }
                setState(State::Idle);
            });

    connect(m_export_worker.get(), &EmailExportWorker::errorOccurred, this, [this](QString err) {
        Q_EMIT errorOccurred(err);
        setState(State::Idle);
    });
}

void EmailInspectorController::connectProfileSignals() {
    connect(m_profile_manager.get(),
            &EmailProfileManager::profilesDiscovered,
            this,
            [this](QVector<sak::EmailClientProfile> profiles) {
                m_cached_profiles = profiles;
                Q_EMIT profilesDiscovered(profiles);
                Q_EMIT logOutput(QStringLiteral("Found %1 email profiles").arg(profiles.size()));
                setState(State::Idle);
            });

    connect(m_profile_manager.get(),
            &EmailProfileManager::backupProgress,
            this,
            &EmailInspectorController::backupProgress);

    connect(m_profile_manager.get(),
            &EmailProfileManager::backupComplete,
            this,
            [this](QString path, int files, qint64 bytes) {
                Q_EMIT backupComplete(path, files, bytes);
                setState(State::Idle);
            });

    connect(
        m_profile_manager.get(), &EmailProfileManager::restoreComplete, this, [this](int count) {
            Q_EMIT restoreComplete(count);
            setState(State::Idle);
        });

    connect(
        m_profile_manager.get(), &EmailProfileManager::errorOccurred, this, [this](QString err) {
            Q_EMIT errorOccurred(err);
            setState(State::Idle);
        });
}
