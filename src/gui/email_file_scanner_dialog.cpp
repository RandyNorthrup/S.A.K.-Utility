// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_file_scanner_dialog.cpp
/// @brief Scans common Windows locations for PST/OST/MBOX files

#include "sak/email_file_scanner_dialog.h"

#include "sak/busy_feedback.h"
#include "sak/email_constants.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/mbox_parser.h"
#include "sak/message_box_helpers.h"
#include "sak/path_view_policy.h"
#include "sak/process_runner.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTableWidget>
#include <QtConcurrent/QtConcurrent>
#include <QVBoxLayout>

namespace sak {

namespace {

// Result of scanning a single directory off the GUI thread.
struct ScannedFile {
    QString path;
    qint64 size_bytes{0};
    QString type;
};

enum FileScanColumn {
    FileScanColPath = 0,
    FileScanColType,
    FileScanColSize,
    FileScanColCount,
};

constexpr qsizetype kExpectedEmailFileScanResults = 64;

QString classifySuffix(const QString& suffix) {
    if (suffix == QLatin1String("pst")) {
        return QStringLiteral("PST");
    }
    if (suffix == QLatin1String("ost")) {
        return QStringLiteral("OST");
    }
    if (suffix == QLatin1String("nst")) {
        return QStringLiteral("NST");
    }
    return QStringLiteral("MBOX");
}

QVector<ScannedFile> scanPathsWorker(const QStringList& paths) {
    const QStringList filters = EmailFileScannerDialog::mailFilePatterns();
    QVector<ScannedFile> results;
    results.reserve(kExpectedEmailFileScanResults);

    const auto harvest = [&](const QDir& dir) {
        const auto entries = dir.entryInfoList(filters, QDir::Files | QDir::Readable);
        for (const auto& entry : entries) {
            results.append(ScannedFile{
                .path = entry.absoluteFilePath(),
                .size_bytes = entry.size(),
                .type = classifySuffix(entry.suffix().toLower()),
            });
        }
    };

    for (const auto& path : paths) {
        const QDir dir(path);
        if (!dir.exists()) {
            continue;
        }
        if (dir.dirName() == QLatin1String("Profiles") &&
            dir.absolutePath().contains(QLatin1String("Thunderbird"))) {
            for (const QString& mailbox : EmailFileScannerDialog::thunderbirdMailboxes(path)) {
                const QFileInfo info(mailbox);
                results.append(ScannedFile{
                    .path = info.absoluteFilePath(),
                    .size_bytes = info.size(),
                    .type = QStringLiteral("MBOX"),
                });
            }
            continue;
        }
        harvest(dir);
        // Recurse one level.
        const auto subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable);
        for (const auto& subdir : subdirs) {
            harvest(QDir(subdir.absoluteFilePath()));
        }
    }
    return results;
}

// Batch-populate the table in a single pass so sort/repaint only run
// once regardless of how many hits we found.
void populateResultsTable(QTableWidget* table, const QVector<ScannedFile>& results) {
    table->setUpdatesEnabled(false);
    table->setSortingEnabled(false);
    table->setRowCount(static_cast<int>(results.size()));
    for (int row = 0; row < results.size(); ++row) {
        const auto& r = results.at(row);
        table->setItem(row,
                       FileScanColPath,
                       new QTableWidgetItem(QDir::toNativeSeparators(r.path)));
        table->setItem(row, FileScanColType, new QTableWidgetItem(r.type));
        // The app's one byte format: "60 KB" here against "60.0 KB" in Email Inspector (F38).
        table->setItem(row,
                       FileScanColSize,
                       new QTableWidgetItem(
                           EmailFileScannerDialog::sizeText(static_cast<qint64>(r.size_bytes))));
    }
    table->setSortingEnabled(true);
    table->setUpdatesEnabled(true);
}

}  // namespace

// ============================================================================
// Construction
// ============================================================================

EmailFileScannerDialog::EmailFileScannerDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Scan for Email Files"));
    setModal(true);
    resize(kDialogWidthXLarge, kDialogHeightLarge);
    setupUi();
}

EmailFileScannerDialog::~EmailFileScannerDialog() = default;

void EmailFileScannerDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!m_has_scanned) {
        m_has_scanned = true;
        QMetaObject::invokeMethod(this,
                                  &EmailFileScannerDialog::onScanClicked,
                                  Qt::QueuedConnection);
    }
}

QString EmailFileScannerDialog::selectedFilePath() const {
    return m_selected_path;
}

// ============================================================================
// UI Setup
// ============================================================================

// The results sit in a group titled with what a scan found, "Email files (12)", as Email Tools'
// own lists sit in titled groups: the count stays in view in the dialog, where a status-bar message
// behind it could go unseen (coordinator, 2026-11-24).
void EmailFileScannerDialog::setupResultsTable(QVBoxLayout* layout) {
    m_results_group = new QGroupBox(tr("Email files"), this);
    auto* group_layout = new QVBoxLayout(m_results_group);
    group_layout->setContentsMargins(
        ui::kMarginTight, ui::kMarginMedium, ui::kMarginTight, ui::kMarginTight);
    group_layout->setSpacing(ui::kSpacingTight);
    m_results_table = new QTableWidget(m_results_group);
    m_results_table->setAccessibleName(tr("Email files found"));
    m_results_table->setColumnCount(FileScanColCount);
    m_results_table->setHorizontalHeaderLabels({tr("File Path"), tr("Type"), tr("Size")});
    m_results_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_results_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_results_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // Every column the user's to resize, the last filling the row, the path the room left
    // (docs/UI_STANDARD.md section 8; the path was fixed to Stretch and the last did not fill: L14b
    // gate).
    fitColumnsToContents(m_results_table->horizontalHeader(), FileScanColPath);
    m_results_table->verticalHeader()->setVisible(false);
    // Every path read "C:..." in a 400 px column: word wrap broke it after the drive and elided the
    // rest (owner, 2026-11-19). One line, shortened in the middle, whole in the tooltip and on
    // copy.
    showWholePaths(m_results_table, {FileScanColPath});
    connect(m_results_table,
            &QTableWidget::cellDoubleClicked,
            this,
            &EmailFileScannerDialog::onFileDoubleClicked);
    connect(m_results_table, &QTableWidget::currentCellChanged, this, [this](int row) {
        const bool has_selection = (row >= 0);
        m_open_button->setEnabled(has_selection);
        m_open_folder_button->setEnabled(has_selection);
    });
    group_layout->addWidget(m_results_table, 1);
    layout->addWidget(m_results_group, 1);
}

// A scan shows in the app's one busy look while it runs and goes when it ends; its count goes to
// the main window's status bar (statusMessage) and the results group's title, not to a label of
// the dialog's own (UI standard section 17; the "Found N email files" label was the uniformity
// gate's last pending row).
void EmailFileScannerDialog::setupScanStrip(QVBoxLayout* layout) {
    m_scan_strip = new BusyStrip(this);
    layout->addWidget(m_scan_strip);
}

void EmailFileScannerDialog::setupButtonRow(QVBoxLayout* layout) {
    auto* button_row = new QHBoxLayout();

    // Open Selected is the dialog's one primary button; Rescan was a second (review 4, Y12).
    m_scan_button = new QPushButton(tr("Rescan"), this);
    m_scan_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(m_scan_button, &QPushButton::clicked, this, &EmailFileScannerDialog::onScanClicked);
    button_row->addWidget(m_scan_button);

    m_open_folder_button = new QPushButton(tr("Open Containing Folder"), this);
    m_open_folder_button->setEnabled(false);
    m_open_folder_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_open_folder_button->setToolTip(tr("Open the folder containing the selected file"));
    connect(m_open_folder_button,
            &QPushButton::clicked,
            this,
            &EmailFileScannerDialog::onOpenContainingFolderClicked);
    button_row->addWidget(m_open_folder_button);

    button_row->addStretch();

    m_open_button = new QPushButton(tr("Open Selected"), this);
    m_open_button->setEnabled(false);
    m_open_button->setStyleSheet(ui::kPrimaryButtonStyle);
    connect(m_open_button, &QPushButton::clicked, this, &EmailFileScannerDialog::onOpenClicked);
    button_row->addWidget(m_open_button);

    m_cancel_button = new QPushButton(tr("Cancel"), this);
    m_cancel_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(m_cancel_button, &QPushButton::clicked, this, &QDialog::reject);
    button_row->addWidget(m_cancel_button);

    layout->addLayout(button_row);
}

void EmailFileScannerDialog::setupUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(
        ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge);
    layout->setSpacing(ui::kSpacingDefault);

    auto* heading = new QLabel(tr("Scan common locations for PST, OST, and MBOX files"), this);
    heading->setStyleSheet(ui::fontSizeWeightColorStyle(
        ui::kFontSizeSection, ui::kFontWeightSemibold, ui::kColorTextHeading));
    layout->addWidget(heading);
    setupResultsTable(layout);
    setupScanStrip(layout);
    setupButtonRow(layout);
}

// ============================================================================
// Slots
// ============================================================================

// Restore the dialog to its idle state after a scan aborts. Both fail-closed
// catch paths funnel through here so the recovery stays identical.
void EmailFileScannerDialog::showScanFailure(const QString& message) {
    m_scan_button->setEnabled(true);
    m_scan_strip->fail(message);
}

void EmailFileScannerDialog::onScanClicked() {
    m_results_table->setRowCount(0);
    m_files_found = 0;
    m_results_group->setTitle(tr("Email files"));
    m_scan_button->setEnabled(false);
    m_open_button->setEnabled(false);
    m_open_folder_button->setEnabled(false);
    m_scan_strip->start(tr("Scanning for email files..."));

    // Run the actual filesystem traversal off the GUI thread. The previous
    // implementation manually pumped UI events from this slot, which re-entered
    // the event loop and could crash when a fresh rescan was triggered mid-loop.
    // `QtConcurrent::run` + `QFutureWatcher` is the idiomatic replacement.
    auto* watcher = new QFutureWatcher<QVector<ScannedFile>>(this);
    connect(watcher, &QFutureWatcher<QVector<ScannedFile>>::finished, this, [this, watcher] {
        QVector<ScannedFile> results;
        try {
            // result() rethrows anything the worker threw (std::bad_alloc on a
            // pathological directory being the realistic case). This runs inside Qt
            // event delivery, so an escaping exception would terminate the process --
            // fail closed by surfacing the failure and restoring the UI instead.
            results = watcher->result();
        } catch (const std::exception& e) {
            watcher->deleteLater();
            showScanFailure(tr("Scan failed: %1").arg(QString::fromUtf8(e.what())));
            return;
        } catch (...) {
            watcher->deleteLater();
            showScanFailure(tr("Scan failed"));
            return;
        }
        watcher->deleteLater();

        populateResultsTable(m_results_table, results);
        m_files_found = static_cast<int>(results.size());

        m_scan_button->setEnabled(true);
        const bool has_rows = (m_results_table->rowCount() > 0);
        m_open_button->setEnabled(has_rows);
        m_open_folder_button->setEnabled(has_rows);
        m_results_group->setTitle(tr("Email files (%1)").arg(m_files_found));
        m_scan_strip->finish();
        Q_EMIT statusMessage(
            tr("Found %1").arg(countOf(m_files_found, tr("email file"), tr("email files"))),
            kTimerStatusMessageMs);
    });
    watcher->setFuture(QtConcurrent::run(scanPathsWorker, commonScanPaths()));
}

void EmailFileScannerDialog::onOpenClicked() {
    const int row = m_results_table->currentRow();
    if (row < 0) {
        return;
    }
    const auto* item = m_results_table->item(row, 0);
    if (item == nullptr) {
        return;
    }
    m_selected_path = item->text();
    accept();
}

void EmailFileScannerDialog::onFileDoubleClicked(int row, int /*column*/) {
    const auto* item = m_results_table->item(row, 0);
    if (item == nullptr) {
        return;
    }
    m_selected_path = item->text();
    accept();
}

void EmailFileScannerDialog::onOpenContainingFolderClicked() {
    const int row = m_results_table->currentRow();
    if (row < 0) {
        return;
    }
    const auto* item = m_results_table->item(row, 0);
    if (item == nullptr) {
        return;
    }
    const QFileInfo file_info(item->text());
    if (auto opened = sak::openLocalPathInShell(file_info.absolutePath()); !opened) {
        sak::showOpenFailureLogged(this, opened.error());
    }
}

// ============================================================================
// Helpers
// ============================================================================

// static
QString EmailFileScannerDialog::sizeText(qint64 bytes) {
    return sak::formatBytes(bytes);
}

QStringList EmailFileScannerDialog::mailFilePatterns() {
    return {
        QStringLiteral("*.pst"),
        QStringLiteral("*.ost"),
        QStringLiteral("*.nst"),
        QStringLiteral("*.mbox"),
    };
}

QStringList EmailFileScannerDialog::thunderbirdMailboxes(const QString& profiles_dir) {
    QStringList mailboxes;
    const auto profiles = QDir(profiles_dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto& profile : profiles) {
        for (const auto* store : {"Mail", "ImapMail"}) {
            QDirIterator files(profile.absoluteFilePath() + QLatin1Char('/') + QLatin1String(store),
                               QDir::Files | QDir::Readable,
                               QDirIterator::Subdirectories);
            while (files.hasNext()) {
                const QFileInfo file(files.next());
                // Index files (.msf), filters (.dat) and settings all have extensions. An empty
                // mailbox, which every new folder starts as, has nothing to open.
                if (file.suffix().isEmpty() && file.size() > 0 &&
                    MboxParser::looksLikeMailbox(file.absoluteFilePath())) {
                    mailboxes.append(file.absoluteFilePath());
                }
            }
        }
    }
    return mailboxes;
}

// static
QStringList EmailFileScannerDialog::commonScanPaths() {
    QStringList paths;
    const QString home = QDir::homePath();

    // Outlook default data locations
    paths << home + QStringLiteral("/AppData/Local/Microsoft/Outlook");
    paths << home + QStringLiteral("/Documents/Outlook Files");
    paths << home + QStringLiteral("/Documents");
    paths << home + QStringLiteral("/Desktop");
    paths << home + QStringLiteral("/Downloads");

    // Thunderbird profile directory
    paths << home + QStringLiteral("/AppData/Roaming/Thunderbird/Profiles");

    // Common backup locations on every writable drive, the system drive included: the home
    // paths above cover the profile, not <drive>:/Backups (C: used to be skipped as if they did).
    for (const auto& storage : QStorageInfo::mountedVolumes()) {
        if (!storage.isReady() || storage.isReadOnly()) {
            continue;
        }
        const QString root = storage.rootPath();
        paths << root + QStringLiteral("Backups");
        paths << root + QStringLiteral("Email Backups");
    }

    return paths;
}

}  // namespace sak
