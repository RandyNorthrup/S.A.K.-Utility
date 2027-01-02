// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/per_user_customization_dialog.h"

#include "sak/busy_feedback.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/section_separator.h"
#include "sak/style_constants.h"
#include "sak/user_profile_backup_worker.h"
#include "sak/widget_helpers.h"

#include <QDir>
#include <QFileDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLocale>
#include <QMessageBox>
#include <QPromise>
#include <QSignalBlocker>
#include <QtConcurrent>
#include <QTimer>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <numeric>

namespace sak {

namespace {

constexpr int kFolderNameColumnWidth = 500;
constexpr int kFolderSizeColumnWidth = 100;
constexpr int kFolderFilesColumnWidth = 80;
constexpr int kFolderTreeIndentationPx = 20;
/// How often the busy strip's count is brought up to date while folders are read.
constexpr int kReadProgressIntervalMs = 100;
/// Marks a top-level folder row whose contents have not arrived yet.
constexpr int kPendingFolderRole = Qt::UserRole + 2;
/// Marks a top-level folder row whose rows are still being added.
constexpr int kFillingFolderRole = Qt::UserRole + 3;
/// Rows added per event-loop turn while a read folder's rows go in: a few milliseconds of work.
constexpr int kFillSliceRows = 2000;

enum FolderColumn {
    FolderColName = 0,
    FolderColSize,
    FolderColFiles,
    FolderColCount,
};

/// Reads @p relative_paths one after another on a pool thread, handing each folder to the dialog
/// as soon as it is read. Holds only copies and the shared progress, never the dialog.
void readFolders(QPromise<FolderReadResult>& promise,
                 const QString& profile_path,
                 const QStringList& relative_paths,
                 const ProfileFolderReader& reader,
                 const std::shared_ptr<FolderReadProgress>& progress) {
    ProfileFolderReadControl control;
    control.is_cancelled = [&promise] {
        return promise.isCanceled();
    };
    int read_before = 0;
    control.on_entry = [&progress, &read_before](int entries) {
        progress->entries.store(read_before + entries);
    };
    for (int index = 0; index < relative_paths.size() && !promise.isCanceled(); ++index) {
        progress->folder_index.store(index);
        FolderReadResult result;
        result.listing = reader(profile_path, relative_paths.at(index), control);
        read_before = progress->entries.load();
        if (result.listing.cancelled) {
            return;
        }
        promise.addResult(std::move(result));
    }
}

/// Sizes a custom folder being added, then reads it as the tree lists it.
void readCustomFolder(QPromise<FolderReadResult>& promise,
                      const QString& profile_path,
                      const QString& relative_path,
                      const ProfileFolderReader& reader,
                      const std::shared_ptr<FolderReadProgress>& progress) {
    const auto cancelled = [&promise] {
        return promise.isCanceled();
    };
    FolderReadResult result;
    result.custom = true;
    result.custom_totals = sumCustomFolder(QDir(profile_path).filePath(relative_path), cancelled);
    if (result.custom_totals.cancelled) {
        return;
    }
    ProfileFolderReadControl control;
    control.is_cancelled = cancelled;
    control.on_entry = [&progress](int entries) {
        progress->entries.store(entries);
    };
    result.listing = reader(profile_path, relative_path, control);
    if (!result.listing.cancelled) {
        promise.addResult(std::move(result));
    }
}

/// Sets the checkable flags, the check state, the name and the folder mark of a row.
void setCheckableRow(QTreeWidgetItem* item,
                     Qt::ItemFlags extra,
                     Qt::CheckState state,
                     const QString& name,
                     bool folder) {
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable | extra);
    item->setCheckState(FolderColName, state);
    item->setText(FolderColName, name);
    item->setData(FolderColName, Qt::UserRole + 1, folder);
}

/// The rows @p entry makes: itself and everything listed under it.
int rowCountOf(const ProfileFolderEntry& entry) {
    int rows = 1;
    for (const ProfileFolderEntry& child : entry.children) {
        rows += rowCountOf(child);
    }
    return rows;
}

/// One tree row for @p entry, built before it joins the tree, children included.
QTreeWidgetItem* entryItem(const ProfileFolderEntry& entry, Qt::CheckState state) {
    auto* item = new QTreeWidgetItem();
    using Kind = ProfileFolderEntry::Kind;
    switch (entry.kind) {
    case Kind::Link:
        setCheckableRow(item, {}, state, QString("[LINK] %1").arg(entry.name), true);
        item->setText(FolderColSize, "-");
        item->setText(FolderColFiles, "-");
        break;
    case Kind::Directory:
        setCheckableRow(
            item, Qt::ItemIsAutoTristate, state, QString("[DIR] %1").arg(entry.name), true);
        for (const ProfileFolderEntry& child : entry.children) {
            item->addChild(entryItem(child, state));
        }
        item->setText(FolderColSize, sak::formatBytes(entry.size_bytes));
        item->setText(FolderColFiles, QString::number(entry.file_count));
        break;
    case Kind::File:
        setCheckableRow(item, {}, state, entry.name, false);
        item->setText(FolderColSize, sak::formatBytes(entry.size_bytes));
        item->setText(FolderColFiles, "-");
        break;
    case Kind::More:
        item->setText(FolderColName,
                      QString("... (%1)")
                          .arg(countOf(entry.more_count,
                                       QObject::tr("more item"),
                                       QObject::tr("more items"))));
        item->setFlags(Qt::ItemIsEnabled);
        // It follows its folder's choice, and says so: a row with no check state among the
        // children made Qt's tri-state folder show no check box at all, so a Downloads with more
        // than 500 entries could not be ticked or unticked.
        item->setCheckState(FolderColName, state);
        break;
    case Kind::Other:
        item->setCheckState(FolderColName, state);
        break;
    }
    return item;
}

}  // namespace

PerUserCustomizationDialog::PerUserCustomizationDialog(UserProfile& profile,
                                                       QWidget* parent,
                                                       ProfileFolderReader reader)
    : QDialog(parent)
    , m_target(profile)
    , m_profile(profile)
    , m_reader(reader ? std::move(reader) : ProfileFolderReader(&readProfileFolder)) {
    // The dialog edits m_profile (a copy); the caller's live profile is only
    // updated in accept(), so Cancel discards all changes.
    setupUi();
    populateTree();
    updateSummary();

    setWindowTitle(QString("Customize Backup for %1").arg(profile.username));
    resize(sak::kWizardLargeWidth, sak::kWizardLargeHeight);
}

PerUserCustomizationDialog::~PerUserCustomizationDialog() {
    // Ask every read to stop and return without waiting: a read holds copies and its own shared
    // progress, never the dialog, and its watcher goes with the dialog, so no result arrives after.
    for (const ReadJob& job : m_reads) {
        job.watcher->disconnect(this);
        job.watcher->cancel();
    }
}

bool PerUserCustomizationDialog::isReadingFolders() const {
    return !m_reads.empty() || !m_fills.empty();
}

void PerUserCustomizationDialog::accept() {
    stopReads();
    m_target = m_profile;  // Commit the working copy only when the user clicks OK.
    QDialog::accept();
}

void PerUserCustomizationDialog::reject() {
    stopReads();
    QDialog::reject();
}

void PerUserCustomizationDialog::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* main_layout = new QVBoxLayout(this);
    main_layout->setSpacing(sak::ui::kSpacingSmall);
    main_layout->setContentsMargins(
        sak::ui::kMarginLarge, sak::ui::kMarginLarge, sak::ui::kMarginLarge, sak::ui::kMarginLarge);

    // User info header (compact). username/profile_path are enumerated off disk, so the name is
    // escaped into the bold template and the path label carries no markup of its own.
    m_usernameLabel =
        new QLabel(QString("<b>User: %1</b>").arg(m_profile.username.toHtmlEscaped()));
    main_layout->addWidget(m_usernameLabel);

    m_profilePathLabel =
        sak::plainTextLabel(QString("Profile Path: %1").arg(m_profile.profile_path));
    m_profilePathLabel->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    main_layout->addWidget(m_profilePathLabel);

    setupUi_foldersSection(main_layout);
    setupUi_appDataSection(main_layout);
    setupUi_dialogButtons(main_layout);

    Q_ASSERT(m_profilePathLabel);
}

void PerUserCustomizationDialog::setupUi_foldersSection(QVBoxLayout* main_layout) {
    // Standard folders section
    auto* folders_group = new QGroupBox("Standard Folders");
    auto* folders_layout = new QVBoxLayout(folders_group);
    useGroupBoxPadding(folders_layout);
    folders_layout->setSpacing(sak::ui::kSpacingTight);

    // Selection buttons
    auto* selection_layout = new QHBoxLayout();
    m_selectAllButton = new QPushButton("Select All");
    m_selectAllButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    m_selectNoneButton = new QPushButton("Select None");
    m_selectNoneButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    m_selectRecommendedButton = new QPushButton("Select Recommended");
    m_selectRecommendedButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    m_selectRecommendedButton->setToolTip("Selects Documents, Desktop, Pictures, and Downloads");

    selection_layout->addWidget(m_selectAllButton);
    selection_layout->addWidget(m_selectNoneButton);
    selection_layout->addWidget(m_selectRecommendedButton);
    selection_layout->addStretch();

    folders_layout->addLayout(selection_layout);

    setupReadFeedback(folders_layout);

    // Folder tree
    m_folderTree = new QTreeWidget();
    m_folderTree->setAccessibleName(tr("Folders"));
    m_folderTree->setColumnCount(FolderColCount);
    m_folderTree->setHeaderLabels({"Folder", "Size", "Files"});
    m_folderTree->setColumnWidth(FolderColName, kFolderNameColumnWidth);
    m_folderTree->setColumnWidth(FolderColSize, kFolderSizeColumnWidth);
    m_folderTree->setColumnWidth(FolderColFiles, kFolderFilesColumnWidth);
    m_folderTree->setAlternatingRowColors(true);
    m_folderTree->setSelectionMode(QAbstractItemView::NoSelection);
    m_folderTree->setRootIsDecorated(true);
    m_folderTree->setIndentation(kFolderTreeIndentationPx);
    m_folderTree->header()->setStretchLastSection(false);
    m_folderTree->header()->setSectionResizeMode(FolderColName, QHeaderView::Stretch);

    folders_layout->addWidget(m_folderTree, 1);

    // All action buttons in one row: left pair + stretch + right pair
    auto* action_buttons_layout = new QHBoxLayout();
    auto* expand_all_btn = new QPushButton("Expand All");
    expand_all_btn->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    auto* collapse_all_btn = new QPushButton("Collapse All");
    collapse_all_btn->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(expand_all_btn, &QPushButton::clicked, this, &PerUserCustomizationDialog::onExpandAll);
    connect(
        collapse_all_btn, &QPushButton::clicked, this, &PerUserCustomizationDialog::onCollapseAll);

    m_addCustomButton = new QPushButton("Add Custom Folder...");
    m_addCustomButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    m_removeButton = new QPushButton("Remove Selected");
    m_removeButton->setEnabled(false);
    m_removeButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);

    action_buttons_layout->addWidget(expand_all_btn);
    action_buttons_layout->addWidget(collapse_all_btn);
    action_buttons_layout->addStretch();
    action_buttons_layout->addWidget(m_addCustomButton);
    action_buttons_layout->addWidget(m_removeButton);

    folders_layout->addLayout(action_buttons_layout);

    main_layout->addWidget(folders_group, 1);
}

void PerUserCustomizationDialog::setupReadFeedback(QVBoxLayout* folders_layout) {
    // Says the folders are being read, with a count and Stop, until the tree is whole.
    m_busy_strip = new BusyStrip(this);
    connect(m_busy_strip, &BusyStrip::stopRequested, this, &PerUserCustomizationDialog::stopReads);
    folders_layout->addWidget(m_busy_strip);
    m_progress_timer = new QTimer(this);
    m_progress_timer->setInterval(kReadProgressIntervalMs);
    connect(
        m_progress_timer, &QTimer::timeout, this, &PerUserCustomizationDialog::showReadProgress);
}

void PerUserCustomizationDialog::setupUi_appDataSection(QVBoxLayout* main_layout) {
    // Warning about AppData -- selection is handled on the wizard's App Data page
    auto* warning_label = new QLabel(
        "<b>Warning:</b> Full AppData backup is NOT recommended. "
        "It contains machine-specific files that can corrupt profiles. "
        "Application data is selected on the <b>Application Data</b> wizard step.");
    warning_label->setWordWrap(true);
    warning_label->setStyleSheet(sak::ui::warningPanelStyle());
    main_layout->addWidget(warning_label);

    // Summary
    m_summaryLabel = new QLabel();
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    main_layout->addWidget(m_summaryLabel);
}

void PerUserCustomizationDialog::setupUi_dialogButtons(QVBoxLayout* main_layout) {
    // Separator
    sak::ui::addSeparatorLine(main_layout);

    // Dialog buttons
    auto* button_layout = new QHBoxLayout();
    button_layout->addStretch();

    m_okButton = new QPushButton("OK");
    m_okButton->setDefault(true);
    m_okButton->setMinimumWidth(sak::kButtonWidthSmall);
    m_okButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);

    m_cancelButton = new QPushButton("Cancel");
    m_cancelButton->setMinimumWidth(sak::kButtonWidthSmall);
    m_cancelButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);

    button_layout->addWidget(m_okButton);
    button_layout->addWidget(m_cancelButton);

    main_layout->addLayout(button_layout);

    // Connections
    connect(
        m_selectAllButton, &QPushButton::clicked, this, &PerUserCustomizationDialog::onSelectAll);
    connect(
        m_selectNoneButton, &QPushButton::clicked, this, &PerUserCustomizationDialog::onSelectNone);
    connect(m_selectRecommendedButton,
            &QPushButton::clicked,
            this,
            &PerUserCustomizationDialog::onSelectRecommended);
    connect(m_addCustomButton,
            &QPushButton::clicked,
            this,
            &PerUserCustomizationDialog::onAddCustomFolder,
            Qt::QueuedConnection);
    connect(m_removeButton,
            &QPushButton::clicked,
            this,
            &PerUserCustomizationDialog::onRemoveFolder,
            Qt::QueuedConnection);

    connect(m_folderTree,
            &QTreeWidget::itemChanged,
            this,
            &PerUserCustomizationDialog::onTreeItemChanged);

    connect(m_okButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_cancelButton, &QPushButton::clicked, this, &QDialog::reject);
}

void PerUserCustomizationDialog::populateTree() {
    Q_ASSERT(m_folderTree);
    m_folderTree->clear();

    // Every folder gets its row at once, so the dialog opens with the list it will have; the
    // contents and sizes arrive from the read below, one folder at a time.
    QStringList relative_paths;
    for (const auto& selection : m_profile.folder_selections) {
        addPendingFolderItem(selection);
        relative_paths.append(selection.relative_path);
    }
    if (!relative_paths.isEmpty()) {
        startRead(relative_paths, false);
    }
}

QTreeWidgetItem* PerUserCustomizationDialog::addPendingFolderItem(
    const FolderSelection& selection) {
    const QSignalBlocker blocker(m_folderTree);
    auto* folder_item = new QTreeWidgetItem(m_folderTree);
    // Column 0: Tri-state checkbox for folder (Qt handles checkbox in column 0)
    setCheckableRow(folder_item,
                    Qt::ItemIsAutoTristate,
                    selection.selected ? Qt::Checked : Qt::Unchecked,
                    selection.display_name,
                    true);
    folder_item->setData(FolderColName, Qt::UserRole, selection.relative_path);
    folder_item->setData(FolderColName, kPendingFolderRole, true);
    folder_item->setText(FolderColSize, tr("Waiting"));
    return folder_item;
}

QString PerUserCustomizationDialog::displayNameOf(const QString& relative_path) const {
    const auto it = std::ranges::find_if(m_profile.folder_selections, [&](const auto& sel) {
        return sel.relative_path == relative_path;
    });
    return it != m_profile.folder_selections.end() ? it->display_name : relative_path;
}

void PerUserCustomizationDialog::startRead(const QStringList& relative_paths, bool custom) {
    ReadJob job;
    job.custom = custom;
    job.relative_paths = relative_paths;
    for (const QString& relative_path : relative_paths) {
        job.display_names.append(displayNameOf(relative_path));
    }
    job.progress = std::make_shared<FolderReadProgress>();
    job.watcher = new QFutureWatcher<FolderReadResult>(this);
    auto* watcher = job.watcher;
    connect(watcher, &QFutureWatcherBase::resultReadyAt, this, [this, watcher](int index) {
        onFolderRead(watcher->resultAt(index));
    });
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        onReadJobFinished(watcher);
    });
    if (custom) {
        watcher->setFuture(QtConcurrent::run(&readCustomFolder,
                                             m_profile.profile_path,
                                             relative_paths.constFirst(),
                                             m_reader,
                                             job.progress));
    } else {
        watcher->setFuture(QtConcurrent::run(
            &readFolders, m_profile.profile_path, relative_paths, m_reader, job.progress));
    }
    m_reads.push_back(std::move(job));
    if (!m_busy_strip->isBusy()) {
        m_read_stopped = false;
        m_busy_strip->start(tr("Reading folders in %1...").arg(m_profile.username), tr("Stop"));
    }
    showReadProgress();
    m_progress_timer->start();
    updateOkButton();
}

void PerUserCustomizationDialog::showReadProgress() {
    if (m_reads.empty()) {
        return;
    }
    // The standard folders' read while it runs, else the oldest custom folder's.
    const ReadJob& job = m_reads.front();
    const int last = static_cast<int>(job.display_names.size()) - 1;
    const int index = qBound(0, job.progress->folder_index.load(), last);
    const QString items = QLocale().toString(job.progress->entries.load());
    if (job.custom) {
        m_busy_strip->setText(tr("Measuring %1 in %2's profile... %3 items listed")
                                  .arg(job.display_names.at(index), m_profile.username, items));
        m_busy_strip->setProgress(0, 0);
        return;
    }
    m_busy_strip->setText(tr("Reading folders in %1: %2 (%3 of %4), %5 items so far")
                              .arg(m_profile.username,
                                   job.display_names.at(index),
                                   QString::number(index + 1),
                                   QString::number(job.display_names.size()),
                                   items));
    m_busy_strip->setProgress(index, static_cast<int>(job.display_names.size()));
    const QSignalBlocker blocker(m_folderTree);
    for (int row = 0; row <= last; ++row) {
        if (QTreeWidgetItem* item = pendingItemFor(job.relative_paths.at(row)); item != nullptr) {
            item->setText(FolderColSize, row == index ? tr("Reading...") : tr("Waiting"));
        }
    }
}

QTreeWidgetItem* PerUserCustomizationDialog::pendingItemFor(const QString& relative_path) const {
    for (int i = 0; i < m_folderTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_folderTree->topLevelItem(i);
        if (item->data(FolderColName, kPendingFolderRole).toBool() &&
            item->data(FolderColName, Qt::UserRole).toString() == relative_path) {
            return item;
        }
    }
    return nullptr;
}

void PerUserCustomizationDialog::onFolderRead(const FolderReadResult& result) {
    QTreeWidgetItem* item = pendingItemFor(result.listing.relative_path);
    if (item == nullptr) {
        return;  // The folder was removed from the list while it was read.
    }
    if (result.custom) {
        applyCustomTotals(result);
    }
    fillFolderItem(item, result.listing);
    updateSummary();
}

void PerUserCustomizationDialog::fillFolderItem(QTreeWidgetItem* item,
                                                const ProfileFolderListing& listing) {
    const QSignalBlocker blocker(m_folderTree);
    item->setData(FolderColName, kPendingFolderRole, QVariant());
    if (!listing.exists) {
        // Folder doesn't exist, just a placeholder
        item->setText(FolderColSize, "Not Found");
        item->setText(FolderColFiles, "-");
        return;
    }
    if (!listing.error.isEmpty()) {
        // A folder the backup cannot open is not an empty one: say so on its row.
        item->setText(FolderColSize, tr("Can't open"));
        item->setText(FolderColFiles, "-");
        item->setToolTip(FolderColName, listing.error);
        item->setToolTip(FolderColSize, listing.error);
        m_read_errors.append(tr("%1 (%2)").arg(item->text(FolderColName), listing.error));
        return;
    }
    item->setIcon(FolderColName,
                  themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-folder.svg")));
    // One byte format in the dialog, the app's (review 3, X7: "0.00 GB" beside KB folders).
    item->setText(FolderColSize, sak::formatBytes(listing.size_bytes));
    item->setText(FolderColFiles, QString::number(listing.file_count));
    if (listing.children.isEmpty()) {
        return;
    }
    // The rows go in a slice at a time from the event loop (fillNextSlice).
    item->setData(FolderColName, kFillingFolderRole, true);
    m_fills.push_back({
        .relative_path = listing.relative_path,
        .children = std::make_shared<const QVector<ProfileFolderEntry>>(listing.children),
        .next = 0,
    });
    if (!m_fill_scheduled) {
        m_fill_scheduled = true;
        QTimer::singleShot(0, this, &PerUserCustomizationDialog::fillNextSlice);
    }
}

QTreeWidgetItem* PerUserCustomizationDialog::fillingItemFor(const QString& relative_path) const {
    for (int i = 0; i < m_folderTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_folderTree->topLevelItem(i);
        if (item->data(FolderColName, kFillingFolderRole).toBool() &&
            item->data(FolderColName, Qt::UserRole).toString() == relative_path) {
            return item;
        }
    }
    return nullptr;
}

bool PerUserCustomizationDialog::selectionOf(const QString& relative_path) const {
    const auto it = std::ranges::find_if(m_profile.folder_selections, [&](const auto& sel) {
        return sel.relative_path == relative_path;
    });
    return it != m_profile.folder_selections.end() && it->selected;
}

void PerUserCustomizationDialog::fillNextSlice() {
    m_fill_scheduled = false;
    if (m_fills.empty()) {
        return;
    }
    PendingFill& fill = m_fills.front();
    QTreeWidgetItem* item = fillingItemFor(fill.relative_path);
    bool done = item == nullptr;  // The folder was removed from the list meanwhile.
    if (item != nullptr) {
        const QSignalBlocker blocker(m_folderTree);
        // The rows take the folder's choice as it is now: the person may have changed it while
        // the folder was read.
        const Qt::CheckState state = selectionOf(fill.relative_path) ? Qt::Checked : Qt::Unchecked;
        QList<QTreeWidgetItem*> slice;
        int rows = 0;
        while (fill.next < fill.children->size() && rows < kFillSliceRows) {
            const ProfileFolderEntry& entry = fill.children->at(fill.next++);
            rows += rowCountOf(entry);
            slice.append(entryItem(entry, state));
        }
        item->addChildren(slice);
        done = fill.next >= fill.children->size();
        if (done) {
            item->setData(FolderColName, kFillingFolderRole, QVariant());
        }
    }
    if (done) {
        m_fills.pop_front();
    }
    if (m_fills.empty()) {
        finishReadsIfDone();
        return;
    }
    m_fill_scheduled = true;
    QTimer::singleShot(0, this, &PerUserCustomizationDialog::fillNextSlice);
}

void PerUserCustomizationDialog::finishReadsIfDone() {
    if (m_reads.empty() && m_fills.empty() && m_progress_timer->isActive()) {
        finishReadFeedback();
    }
}

void PerUserCustomizationDialog::applyCustomTotals(const FolderReadResult& result) {
    const auto it = std::ranges::find_if(m_profile.folder_selections, [&](const auto& sel) {
        return sel.relative_path == result.listing.relative_path;
    });
    if (it != m_profile.folder_selections.end()) {
        it->size_bytes = result.custom_totals.size_bytes;
        it->file_count = result.custom_totals.file_count;
    }
}

void PerUserCustomizationDialog::onReadJobFinished(QFutureWatcher<FolderReadResult>* watcher) {
    const auto it = std::ranges::find_if(m_reads, [watcher](const ReadJob& job) {
        return job.watcher == watcher;
    });
    if (it == m_reads.end()) {
        return;
    }
    // A folder still waiting here was never read: the read was stopped first.
    const ReadJob job = std::move(*it);
    m_reads.erase(it);
    watcher->deleteLater();
    for (const QString& relative_path : job.relative_paths) {
        QTreeWidgetItem* item = pendingItemFor(relative_path);
        if (item == nullptr) {
            continue;
        }
        if (job.custom) {
            dropUnfinishedCustomFolder(relative_path);
            continue;
        }
        const QSignalBlocker blocker(m_folderTree);
        item->setData(FolderColName, kPendingFolderRole, QVariant());
        item->setText(FolderColSize, tr("Not read"));
        item->setText(FolderColFiles, "-");
    }
    finishReadsIfDone();
    updateOkButton();
}

void PerUserCustomizationDialog::dropUnfinishedCustomFolder(const QString& relative_path) {
    // A custom folder joins the list with its size; one whose size was never read is not added.
    const QString name = displayNameOf(relative_path);
    const auto it = std::ranges::find_if(m_profile.folder_selections, [&](const auto& sel) {
        return sel.relative_path == relative_path;
    });
    if (it != m_profile.folder_selections.end()) {
        m_profile.folder_selections.erase(it);
    }
    delete pendingItemFor(relative_path);
    m_stopped_notes.append(tr("%1 was not added, because its size was not read").arg(name));
    updateSummary();
}

void PerUserCustomizationDialog::finishReadFeedback() {
    m_progress_timer->stop();
    if (!m_read_errors.isEmpty()) {
        m_busy_strip->fail(tr("Some folders could not be opened: %1")
                               .arg(m_read_errors.join(QStringLiteral("; "))));
    } else if (m_read_stopped) {
        QStringList notes{
            tr("Stopped. Folders marked \"Not read\" were not listed; their check "
               "boxes still choose them for the backup."),
        };
        notes << m_stopped_notes;
        m_busy_strip->finish(notes.join(QLatin1Char(' ')));
    } else {
        m_busy_strip->finish();
    }
    m_read_errors.clear();
    m_stopped_notes.clear();
    Q_EMIT folderReadingFinished();
}

void PerUserCustomizationDialog::stopReads() {
    if (m_reads.empty()) {
        return;
    }
    m_read_stopped = true;
    for (const ReadJob& job : m_reads) {
        job.watcher->cancel();
    }
}

void PerUserCustomizationDialog::stopCustomRead(const QString& relative_path) const {
    for (const ReadJob& job : m_reads) {
        if (job.custom && job.relative_paths.contains(relative_path)) {
            job.watcher->cancel();
        }
    }
}

void PerUserCustomizationDialog::updateOkButton() {
    // The working copy is whole except for a custom folder whose size is still being read;
    // committing then would carry that folder into the backup estimate as empty.
    const bool sizing = std::ranges::any_of(m_reads, [](const ReadJob& job) { return job.custom; });
    m_okButton->setEnabled(!sizing);
    m_okButton->setToolTip(sizing ? tr("Waiting for the custom folder's size") : QString());
}

void PerUserCustomizationDialog::setAllFolderSelected(bool selected) {
    for (auto& sel : m_profile.folder_selections) {
        sel.selected = selected;
    }
}

void PerUserCustomizationDialog::applyProfileSelectionsToTree() {
    Q_ASSERT(m_folderTree);
    m_folderTree->blockSignals(true);
    for (int i = 0; i < m_folderTree->topLevelItemCount(); ++i) {
        auto* item = m_folderTree->topLevelItem(i);
        const QString rel = item->data(0, Qt::UserRole).toString();
        const auto it =
            std::ranges::find_if(m_profile.folder_selections,

                                 [&rel](const auto& s) { return s.relative_path == rel; });
        const bool sel = (it != m_profile.folder_selections.end()) && it->selected;
        const Qt::CheckState state = sel ? Qt::Checked : Qt::Unchecked;
        item->setCheckState(0, state);
        setChildrenCheckState(item, state);
    }
    m_folderTree->blockSignals(false);
}

void PerUserCustomizationDialog::onSelectAll() {
    // Update the profile (source of truth), then reflect into the tree -- the old
    // code only toggled checkboxes, leaving folder_selections unchanged.
    setAllFolderSelected(true);
    applyProfileSelectionsToTree();
    updateSummary();
}

void PerUserCustomizationDialog::onSelectNone() {
    setAllFolderSelected(false);
    applyProfileSelectionsToTree();
    updateSummary();
}

void PerUserCustomizationDialog::onSelectRecommended() {
    static const QStringList kRecommended = {"Documents", "Desktop", "Pictures", "Downloads"};
    for (auto& sel : m_profile.folder_selections) {
        sel.selected = kRecommended.contains(sel.display_name);
    }
    applyProfileSelectionsToTree();
    updateSummary();
}

QString PerUserCustomizationDialog::pathInsideProfile(const QString& profile_path,
                                                      const QString& folder_path) {
    const QString relative = QDir(profile_path).relativeFilePath(folder_path);
    return relative != QStringLiteral(".") && UserProfileBackupWorker::isSafeRelativePath(relative)
               ? relative
               : QString();
}

void PerUserCustomizationDialog::onAddCustomFolder() {
    const QString folder_path = QFileDialog::getExistingDirectory(
        this,
        "Select Custom Folder to Backup",
        m_profile.profile_path,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    if (folder_path.isEmpty()) {
        return;
    }

    const QString relative_path = pathInsideProfile(m_profile.profile_path, folder_path);
    if (relative_path.isEmpty()) {
        sak::logWarning("Custom folder outside the profile refused: {}", folder_path.toStdString());
        sak::showWarningLogged(this,
                               tr("Folder Outside This Profile"),
                               tr("%1 is not inside %2's profile folder, so it cannot be added. "
                                  "A backup stores each person's files by where they sit in their "
                                  "profile.")
                                   .arg(QDir::toNativeSeparators(folder_path), m_profile.username));
        return;
    }

    // Check if already exists
    const bool duplicate = std::ranges::any_of(m_profile.folder_selections,

                                               [&relative_path](const auto& sel) {
                                                   return sel.relative_path == relative_path;
                                               });
    if (duplicate) {
        sak::logWarning("Duplicate folder rejected in backup profile: {}",
                        relative_path.toStdString());
        sak::showWarningLogged(this,
                               "Duplicate Folder",
                               "This folder is already in the backup list.");
        return;
    }

    // The new folder joins the list at once; its size and contents are read in the background,
    // and OK waits for its size.
    FolderSelection new_selection;
    new_selection.type = FolderType::Custom;
    new_selection.display_name = QDir(folder_path).dirName();
    new_selection.relative_path = relative_path;
    new_selection.selected = true;
    new_selection.include_patterns = QStringList{"*"};

    m_profile.folder_selections.append(new_selection);
    addPendingFolderItem(new_selection)->setText(FolderColSize, tr("Reading..."));
    startRead({relative_path}, true);
    updateSummary();
}

void PerUserCustomizationDialog::onRemoveFolder() {
    Q_ASSERT(m_folderTree);
    const QTreeWidgetItem* current_item = m_folderTree->currentItem();
    if (current_item == nullptr) {
        sak::showInformationLogged(this, "Remove Folder", "Please select a folder to remove.");
        return;
    }

    // Get the folder information
    const QString display_text = current_item->text(0);
    QString relative_path = current_item->data(0, Qt::UserRole).toString();

    // Only allow removal of top-level custom folders
    if (relative_path.isEmpty() || current_item->parent() != nullptr) {
        sak::showInformationLogged(
            this,
            "Remove Folder",
            "Only top-level custom folders can be removed.\n"
            "Standard folders (Documents, Desktop, etc.) cannot be removed.");
        return;
    }

    // Find the folder selection
    const auto it = std::ranges::find_if(m_profile.folder_selections,

                                         [&relative_path](const FolderSelection& sel) {
                                             return sel.relative_path == relative_path;
                                         });

    if (it == m_profile.folder_selections.end()) {
        sak::logWarning("Attempted to remove folder not found in profile: {}",
                        relative_path.toStdString());
        sak::showWarningLogged(this, "Remove Folder", "Folder not found in profile.");
        return;
    }

    // Only allow removal of custom folders
    if (it->type != FolderType::Custom) {
        sak::showInformationLogged(
            this,
            "Remove Folder",
            "Only custom folders can be removed.\n"
            "Standard folders (Documents, Desktop, etc.) are part of the default profile.");
        return;
    }

    // Confirm removal
    const auto reply = sak::showQuestionLogged(
        this,
        "Confirm Removal",
        QString("Remove folder \"%1\" from backup?\n\nThis will not delete the actual folder from "
                "disk.")
            .arg(display_text),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    if (reply != QMessageBox::Yes) {
        return;
    }

    // Remove from profile, and stop measuring it if it was still being added
    m_profile.folder_selections.erase(it);
    stopCustomRead(relative_path);

    // Remove from tree
    delete current_item;

    // Update summary
    updateSummary();
}

void PerUserCustomizationDialog::onTreeItemChanged(QTreeWidgetItem* item, int column) {
    Q_ASSERT(m_folderTree);
    Q_ASSERT(item);
    if (column != 0) {
        return;
    }

    // Manually propagate state changes from parent to children
    // Qt's AutoTristate updates parents based on children, but not the reverse
    if (item->childCount() > 0) {
        m_folderTree->blockSignals(true);
        const Qt::CheckState state = item->checkState(0);
        setChildrenCheckState(item, state);
        m_folderTree->blockSignals(false);
    }

    // Update corresponding folder selection for top-level folders
    QString relative_path = item->data(0, Qt::UserRole).toString();
    if (!relative_path.isEmpty()) {
        const auto it =
            std::ranges::find_if(m_profile.folder_selections,

                                 [&](const auto& s) { return s.relative_path == relative_path; });
        if (it != m_profile.folder_selections.end()) {
            it->selected = (item->checkState(0) == Qt::Checked);
        }
    }

    updateSummary();
}

void PerUserCustomizationDialog::onExpandAll() {
    m_folderTree->expandAll();
}

void PerUserCustomizationDialog::onCollapseAll() {
    m_folderTree->collapseAll();
}

void PerUserCustomizationDialog::setChildrenCheckState(QTreeWidgetItem* item,
                                                       Qt::CheckState state) const {
    if (item == nullptr) {
        return;
    }

    // Only propagate Checked or Unchecked states (not PartiallyChecked)
    if (state == Qt::PartiallyChecked) {
        return;
    }

    for (int i = 0; i < item->childCount(); ++i) {
        QTreeWidgetItem* child = item->child(i);
        child->setCheckState(0, state);
        setChildrenCheckState(child, state);  // Recursively update all descendants
    }
}

void PerUserCustomizationDialog::updateParentCheckState(QTreeWidgetItem* item) {
    if (item == nullptr) {
        return;
    }

    int checked_count = 0;
    int unchecked_count = 0;
    const int child_count = item->childCount();

    if (child_count == 0) {
        return;
    }

    for (int i = 0; i < child_count; ++i) {
        const Qt::CheckState child_state = item->child(i)->checkState(0);
        if (child_state == Qt::Checked) {
            checked_count++;
        } else if (child_state == Qt::Unchecked) {
            unchecked_count++;
        }
    }

    if (checked_count == child_count) {
        item->setCheckState(0, Qt::Checked);
    } else if (unchecked_count == child_count) {
        item->setCheckState(0, Qt::Unchecked);
    } else {
        item->setCheckState(0, Qt::PartiallyChecked);
    }

    // Recursively update parent
    updateParentCheckState(item->parent());
}

void PerUserCustomizationDialog::updateFolderCheckStates(QTreeWidgetItem* item) {
    // Tri-state checkbox logic for parent/child relationships
    if (item == nullptr) {
        return;
    }

    // Update children when parent changes
    const Qt::CheckState parent_state = item->checkState(0);
    for (int i = 0; i < item->childCount(); ++i) {
        item->child(i)->setCheckState(0, parent_state);
    }

    // Update parent based on children
    QTreeWidgetItem* parent = item->parent();
    if (parent == nullptr) {
        return;
    }

    int checked_count = 0;
    int unchecked_count = 0;

    for (int i = 0; i < parent->childCount(); ++i) {
        const Qt::CheckState child_state = parent->child(i)->checkState(0);
        if (child_state == Qt::Checked) {
            checked_count++;
        } else if (child_state == Qt::Unchecked) {
            unchecked_count++;
        }
    }

    if (checked_count == parent->childCount()) {
        parent->setCheckState(0, Qt::Checked);
    } else if (unchecked_count == parent->childCount()) {
        parent->setCheckState(0, Qt::Unchecked);
    } else {
        parent->setCheckState(0, Qt::PartiallyChecked);
    }
}

void PerUserCustomizationDialog::updateSummary() {
    const qint64 total_size = calculateTotalSize();
    const int selected_count =
        static_cast<int>(std::count_if(m_profile.folder_selections.begin(),
                                       m_profile.folder_selections.end(),
                                       [](const auto& sel) { return sel.selected; }));

    QString summary = QString("<b>Backup Summary:</b> %1 selected")
                          .arg(countOf(selected_count, tr("folder"), tr("folders")));

    if (total_size > 0) {
        summary += QString(" | Estimated size: <b>%1</b>")
                       .arg(sak::formatBytes(static_cast<qint64>(total_size)));
    }

    m_summaryLabel->setText(summary);
}

qint64 PerUserCustomizationDialog::calculateTotalSize() const {
    return std::accumulate(m_profile.folder_selections.begin(),
                           m_profile.folder_selections.end(),
                           qint64{0},
                           [](qint64 acc, const auto& sel) {
                               return sel.selected ? acc + sel.size_bytes : acc;
                           });
}

QVector<FolderSelection> PerUserCustomizationDialog::getFolderSelections() const {
    // Return updated selections from tree
    // Note: selections are already updated in onTreeItemChanged
    return m_profile.folder_selections;
}

}  // namespace sak
