// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/app_data_program_prompt.h"
#include "sak/app_data_sources.h"
#include "sak/backup_file_codec.h"
#include "sak/busy_feedback.h"
#include "sak/chocolatey_manager.h"
#include "sak/elevation_gate.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/style_constants.h"
#include "sak/user_profile_restore_selection.h"
#include "sak/user_profile_restore_wizard.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"
#include "sak/windows_user_scanner.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QSet>
#include <QSignalBlocker>
#include <QtConcurrent>
#include <QVBoxLayout>

#include <algorithm>

namespace sak {
namespace {
QString appDataSourcesCount(qint64 count) {
    return countOf(count,
                   QObject::tr("application data source"),
                   QObject::tr("application data sources"));
}

QString ethernetConfigsCount(qint64 count) {
    return countOf(count,
                   QObject::tr("network adapter setting"),
                   QObject::tr("network adapter settings"));
}

QString applicationsCount(qint64 count) {
    return countOf(count, QObject::tr("application"), QObject::tr("applications"));
}

enum MappingColumn {
    KMappingColumnSelect,
    KMappingColumnSource,
    KMappingColumnArrow,
    KMappingColumnDestination,
    KMappingColumnMergeMode,
    KMappingColumnCount,
};


enum FolderColumn {
    KFolderColumnSelect,
    KFolderColumnPath,
    KFolderColumnFolder,
    KFolderColumnSize,
    KFolderColumnFiles,
    KFolderColumnCount,
};

enum EthernetColumn {
    KEthernetColumnSelect,
    KEthernetColumnAdapter,
    KEthernetColumnDhcp,
    KEthernetColumnIpAddress,
    KEthernetColumnSubnet,
    KEthernetColumnGateway,
    KEthernetColumnDns,
    KEthernetColumnCount,
};

constexpr int kTreePackageColumn = 2;
constexpr int kTreeDetailColumn = 2;
constexpr int kAppDataIncludeRole = Qt::UserRole + 1;
constexpr int kAppDataExcludeRole = Qt::UserRole + 2;
// The source's own path, with forward slashes, as the manifest spells it; the row shows it with
// Windows separators (review 2: "AppData/Local/Microsoft/Edge/User Data").
constexpr int kAppDataPathRole = Qt::UserRole + 3;

QString bundledChocolateyRoot() {
    return QApplication::applicationDirPath() + QStringLiteral("/tools/chocolatey");
}

// Select the merge-mode combo entry whose data equals `mode` (no-op if absent).
void setMergeModeValue(QComboBox* mode_combo, MergeMode mode) {
    const int index = mode_combo->findData(static_cast<int>(mode));
    if (index >= 0) {
        mode_combo->setCurrentIndex(index);
    }
}

// Keep the merge mode consistent with the destination selection (R5-P11-17): the new-folder
// entry (empty data) can only pair with CreateNewUser, and an existing destination can only pair
// with a replace/merge mode. This overrides only an incompatible mode, so it never blocks a
// legitimate manual Replace-vs-Merge choice. Picking an account lands on Merge, because Replace
// overwrites that person's files and should be asked for.
void syncMergeModeToDestination(const QComboBox* dest_combo, QComboBox* mode_combo) {
    if ((dest_combo == nullptr) || (mode_combo == nullptr)) {
        return;
    }
    const bool create_new = dest_combo->currentData().toString().isEmpty();
    const auto current_mode = static_cast<MergeMode>(mode_combo->currentData().toInt());
    if (create_new) {
        setMergeModeValue(mode_combo, MergeMode::CreateNewUser);
    } else if (current_mode == MergeMode::CreateNewUser) {
        setMergeModeValue(mode_combo, MergeMode::MergeIntoDestination);
    }
}

// A new-user destination requires CreateNewUser; an existing destination forbids it.
bool isMappingPairValid(const QString& dest_username, MergeMode mode) {
    if (dest_username.isEmpty()) {
        return mode == MergeMode::CreateNewUser;
    }
    return mode != MergeMode::CreateNewUser;
}
}  // namespace

// ============================================================================
// Page 2: User Mapping
// ============================================================================

UserProfileRestoreUserMappingPage::UserProfileRestoreUserMappingPage(QWidget* parent)
    : QWizardPage(parent), m_account_watcher(new QFutureWatcher<UserScanResult>(this)) {
    setTitle(tr("Map Users"));
    setSubTitle(tr("Map backup users to destination users on this system"));

    setupUi();
    connect(m_account_watcher,
            &QFutureWatcherBase::finished,
            this,
            &UserProfileRestoreUserMappingPage::onAccountsRead);
}

void UserProfileRestoreUserMappingPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    // Instructions
    auto* info_label = new QLabel(
        tr("Map each user from the backup to a user on this system. "
           "<b>Merge Into Destination</b> follows the conflict rule on the last page for files "
           "that are already there. <b>Replace Destination</b> overwrites them. Neither removes "
           "other files. <b>New Folder Only</b> makes a folder under Users and does not create a "
           "Windows account: create the account first if this person will sign in here."),
        this);
    info_label->setWordWrap(true);
    layout->addWidget(info_label);

    // Auto-map button
    auto* button_layout = new QHBoxLayout();
    m_autoMapButton = new QPushButton(tr("Auto-Map by Username"), this);
    m_autoMapButton->setToolTip(
        tr("Pairs each backup user to a local account with the same "
           "username"));
    m_autoMapButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button_layout->addWidget(m_autoMapButton);
    button_layout->addStretch(1);
    layout->addLayout(button_layout);

    // Mapping table
    m_mappingTable = new QTableWidget(0, KMappingColumnCount, this);
    m_mappingTable->setAccessibleName(tr("User mapping"));
    m_mappingTable->setHorizontalHeaderLabels(
        {tr("Select"), tr("Source User"), tr("->"), tr("Destination User"), tr("Merge Mode")});
    // The names take the room; the check box, arrow and merge mode what they need: five
    // equal columns cut "Merge Into Destinati" (review 3, N2). Every column is the user's
    // to resize, and the last fills the row (UI standard, column sizing).
    fitColumnsToContents(m_mappingTable->horizontalHeader(), KMappingColumnSource);
    m_mappingTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_mappingTable->verticalHeader()->setVisible(false);
    // The destination and merge-mode combos are cell widgets: in the padded text area they were
    // 17 px tall and cut their text (UI re-check N2).
    sak::placeCellWidgetsInWholeCells(m_mappingTable);
    // The rows come from the backup at once; this PC's accounts for the destination lists are read
    // in the background, and the strip says so until they arrive.
    m_account_strip = new BusyStrip(this);
    layout->addWidget(m_account_strip);
    layout->addWidget(m_mappingTable);
    // Designed empty-state overlay (R5-G20-7), for a backup with no users. The rows come from the
    // backup at once, so the account read's busy state is the strip above, not this overlay.
    m_mappingEmptyState = new sak::ui::ViewEmptyState(m_mappingTable, tr("No users to map"));

    // Summary
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    layout->addWidget(m_summaryLabel);

    // Connections
    connect(m_autoMapButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreUserMappingPage::onAutoMap);
    connect(m_mappingTable,
            &QTableWidget::cellChanged,
            this,
            &UserProfileRestoreUserMappingPage::onMappingChanged);

    Q_ASSERT(m_autoMapButton);
}

UserProfileRestoreUserMappingPage::~UserProfileRestoreUserMappingPage() {
    // The account read holds nothing of the page; stop it and do not wait.
    m_account_watcher->disconnect(this);
    m_account_watcher->cancel();
}

void UserProfileRestoreUserMappingPage::initializePage() {
    Q_ASSERT(m_mappingEmptyState);
    // The accounts only fill the destination lists, so the read skips sizing every profile
    // (scanUserAccounts), and it runs on a worker thread: Next waits for it, the page does not.
    m_destinationUsers.clear();
    m_accounts_read = false;
    loadMappingTable();
    updateSummary();
    setDestinationChoicesEnabled(false);
    m_account_strip->start(tr("Reading the user accounts on this PC..."));
    Q_EMIT completeChanged();
    m_account_watcher->setFuture(QtConcurrent::run([] {
        WindowsUserScanner scanner;
        UserScanResult result;
        result.users = scanner.scanUserAccounts(result.query_ok);
        return result;
    }));
}

bool UserProfileRestoreUserMappingPage::isComplete() const {
    return m_accounts_read && QWizardPage::isComplete();
}

void UserProfileRestoreUserMappingPage::onAccountsRead() {
    const UserScanResult result = m_account_watcher->result();
    m_accounts_read = true;
    if (result.query_ok) {
        m_destinationUsers = result.users;
        m_account_strip->finish();
    } else {
        // A failed read is not a PC with no accounts: say so, and offer what still works.
        m_account_strip->fail(
            tr("Could not read this PC's user accounts, so only a new folder is "
               "offered as a destination. The log has the Windows error."));
    }
    for (int row = 0; row < m_mappingTable->rowCount(); ++row) {
        auto* dest_combo =
            qobject_cast<QComboBox*>(m_mappingTable->cellWidget(row, KMappingColumnDestination));
        if (dest_combo == nullptr) {
            continue;
        }
        for (const auto& dest_user : std::as_const(m_destinationUsers)) {
            dest_combo->addItem(dest_user.username, dest_user.username);
        }
    }
    setDestinationChoicesEnabled(true);
    updateSummary();
    Q_EMIT completeChanged();
}

void UserProfileRestoreUserMappingPage::setDestinationChoicesEnabled(bool enabled) {
    m_autoMapButton->setEnabled(enabled);
    for (int row = 0; row < m_mappingTable->rowCount(); ++row) {
        if (QWidget* dest = m_mappingTable->cellWidget(row, KMappingColumnDestination);
            dest != nullptr) {
            dest->setEnabled(enabled);
        }
    }
}

void UserProfileRestoreUserMappingPage::loadMappingTable() {
    Q_ASSERT(m_mappingTable);
    const auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return;
    }

    const BackupManifest manifest = wiz->manifest();

    m_mappingTable->setRowCount(0);

    for (const auto& backup_user : manifest.users) {
        const int row = m_mappingTable->rowCount();
        m_mappingTable->insertRow(row);

        // Checkbox
        auto* check_item = new QTableWidgetItem();
        check_item->setCheckState(Qt::Checked);
        m_mappingTable->setItem(row, 0, check_item);

        // Source user
        auto* source_item = new QTableWidgetItem(backup_user.username);
        source_item->setFlags(source_item->flags() & ~Qt::ItemIsEditable);
        m_mappingTable->setItem(row, 1, source_item);

        // Arrow
        auto* arrow_item = new QTableWidgetItem("->");
        arrow_item->setFlags(arrow_item->flags() & ~Qt::ItemIsEditable);
        arrow_item->setTextAlignment(Qt::AlignCenter);
        m_mappingTable->setItem(row, KMappingColumnArrow, arrow_item);

        // Destination user combo
        auto* dest_combo = new QComboBox();
        dest_combo->setAccessibleName(tr("Destination user"));
        dest_combo->addItem(tr("(New Folder, No Account)"), QString());
        for (const auto& dest_user : m_destinationUsers) {
            dest_combo->addItem(dest_user.username, dest_user.username);
        }
        m_mappingTable->setCellWidget(row, KMappingColumnDestination, dest_combo);

        // Merge mode combo
        auto* mode_combo = new QComboBox();
        mode_combo->setAccessibleName(tr("Merge mode"));
        mode_combo->addItem(tr("Replace Destination"),
                            static_cast<int>(MergeMode::ReplaceDestination));
        mode_combo->addItem(tr("Merge Into Destination"),
                            static_cast<int>(MergeMode::MergeIntoDestination));
        mode_combo->addItem(tr("New Folder Only"), static_cast<int>(MergeMode::CreateNewUser));
        m_mappingTable->setCellWidget(row, KMappingColumnMergeMode, mode_combo);

        // Destination defaults to the new-folder entry (empty data), so start the merge mode on
        // CreateNewUser to keep the dest/mode pair consistent for a plain click-through.
        syncMergeModeToDestination(dest_combo, mode_combo);

        // Connect signals
        connect(dest_combo,
                QOverload<int>::of(&QComboBox::currentIndexChanged),
                this,
                [this, row](int) { onMappingChanged(row, KMappingColumnDestination); });
        connect(mode_combo,
                QOverload<int>::of(&QComboBox::currentIndexChanged),
                this,
                [this, row](int) { onMappingChanged(row, KMappingColumnMergeMode); });
    }
}

void UserProfileRestoreUserMappingPage::onAutoMap() {
    Q_ASSERT(m_mappingTable);
    const auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return;
    }

    const BackupManifest manifest = wiz->manifest();

    for (int row = 0; row < m_mappingTable->rowCount(); ++row) {
        auto* dest_combo =
            qobject_cast<QComboBox*>(m_mappingTable->cellWidget(row, KMappingColumnDestination));
        if (dest_combo == nullptr) {
            continue;
        }

        const QString source_username = m_mappingTable->item(row, 1)->text();
        const int match_index = dest_combo->findText(source_username);
        if (match_index >= 0) {
            dest_combo->setCurrentIndex(match_index);
        }
    }

    updateSummary();
}

void UserProfileRestoreUserMappingPage::onMappingChanged(int row, int column) {
    if (column == KMappingColumnDestination) {
        // Realign the merge mode with the newly chosen destination (also covers Auto-Map,
        // which drives the destination combo for matched rows).
        auto* dest_combo =
            qobject_cast<QComboBox*>(m_mappingTable->cellWidget(row, KMappingColumnDestination));
        auto* mode_combo =
            qobject_cast<QComboBox*>(m_mappingTable->cellWidget(row, KMappingColumnMergeMode));
        syncMergeModeToDestination(dest_combo, mode_combo);
    }
    updateSummary();
}

void UserProfileRestoreUserMappingPage::updateSummary() {
    Q_ASSERT(m_summaryLabel);
    Q_ASSERT(m_mappingTable);
    const int total_mappings = m_mappingTable->rowCount();
    int selected_mappings = 0;
    int new_users = 0;
    int merges = 0;

    for (int row = 0; row < m_mappingTable->rowCount(); ++row) {
        if (m_mappingTable->item(row, 0)->checkState() != Qt::Checked) {
            continue;
        }
        selected_mappings++;

        const auto* dest_combo =
            qobject_cast<QComboBox*>(m_mappingTable->cellWidget(row, KMappingColumnDestination));
        if ((dest_combo != nullptr) && dest_combo->currentData().toString().isEmpty()) {
            new_users++;
        } else {
            merges++;
        }
    }

    m_summaryLabel->setText(tr("Summary: %1 of %2 selected | %3 into accounts, %4")
                                .arg(selected_mappings)
                                .arg(countOf(total_mappings, tr("user"), tr("users")))
                                .arg(merges)
                                .arg(countOf(new_users, tr("new folder"), tr("new folders"))));
}

UserMapping UserProfileRestoreUserMappingPage::buildMappingForRow(
    int row, const BackupManifest& manifest) const {
    UserMapping mapping;
    mapping.source_username = m_mappingTable->item(row, 1)->text();
    mapping.selected = true;

    // Find source SID
    const auto src_it = std::ranges::find_if(manifest.users, [&](const auto& u) {
        return u.username == mapping.source_username;
    });
    if (src_it != manifest.users.end()) {
        mapping.source_sid = src_it->sid;
    }

    // Get destination user
    const auto* dest_combo =
        qobject_cast<QComboBox*>(m_mappingTable->cellWidget(row, KMappingColumnDestination));
    if (dest_combo != nullptr) {
        mapping.destination_username = dest_combo->currentData().toString();
    }

    // Find destination SID
    if (!mapping.destination_username.isEmpty()) {
        const auto dest_it = std::ranges::find_if(m_destinationUsers, [&](const auto& u) {
            return u.username == mapping.destination_username;
        });
        if (dest_it != m_destinationUsers.end()) {
            mapping.destination_sid = dest_it->sid;
        }
    }

    // Get merge mode
    const auto* mode_combo =
        qobject_cast<QComboBox*>(m_mappingTable->cellWidget(row, KMappingColumnMergeMode));
    if (mode_combo != nullptr) {
        mapping.mode = static_cast<MergeMode>(mode_combo->currentData().toInt());
    }

    return mapping;
}

bool UserProfileRestoreUserMappingPage::validatePage() {
    Q_ASSERT(m_mappingTable);
    auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return false;
    }

    const BackupManifest manifest = wiz->manifest();
    QVector<UserMapping> mappings;

    for (int row = 0; row < m_mappingTable->rowCount(); ++row) {
        if (m_mappingTable->item(row, 0)->checkState() != Qt::Checked) {
            continue;
        }
        mappings.append(buildMappingForRow(row, manifest));
    }

    if (mappings.isEmpty()) {
        sak::logWarning("No users selected for restore operation");
        sak::showWarningLogged(this,
                               tr("No Users Selected"),
                               tr("Please select at least one user to restore."));
        return false;
    }

    for (const auto& mapping : mappings) {
        if (isMappingPairValid(mapping.destination_username, mapping.mode)) {
            continue;
        }
        sak::logWarning("Restore mapping has an incompatible destination/merge-mode pair");
        sak::showWarningLogged(
            this,
            tr("Incompatible Merge Mode"),
            tr("Cannot restore '%1': its merge mode does not match its destination. Choose "
               "'New Folder Only' for a new folder, or Replace/Merge for an existing account.")
                .arg(mapping.source_username));
        return false;
    }

    wiz->setUserMappings(mappings);
    return true;
}

// ============================================================================
// Page 4: Folder Selection
// ============================================================================

UserProfileRestoreFolderSelectionPage::UserProfileRestoreFolderSelectionPage(QWidget* parent)
    : QWizardPage(parent) {
    setTitle(tr("Select Folders"));
    setSubTitle(tr("Choose which folders to restore for each user"));

    setupUi();
}

void UserProfileRestoreFolderSelectionPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    // Instructions
    auto* info_label = new QLabel(
        tr("Select the folders you want to restore. Uncheck folders to skip them."), this);
    info_label->setWordWrap(true);
    layout->addWidget(info_label);

    // Buttons
    auto* button_layout = new QHBoxLayout();
    m_selectAllButton = new QPushButton(tr("Select All"), this);
    m_selectNoneButton = new QPushButton(tr("Select None"), this);
    m_selectAllButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    m_selectNoneButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button_layout->addWidget(m_selectAllButton);
    button_layout->addWidget(m_selectNoneButton);
    button_layout->addStretch(1);
    layout->addLayout(button_layout);

    // Folder table
    m_folderTable = new QTableWidget(0, KFolderColumnCount, this);
    m_folderTable->setAccessibleName(tr("Folders"));
    // Its check boxes are its selection: rows light on hover only (sak/item_view_rows.h).
    m_folderTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_folderTable->setHorizontalHeaderLabels(
        {tr("Select"), tr("User"), tr("Folder"), tr("Size"), tr("Files")});
    sak::fitColumnsToContents(m_folderTable->horizontalHeader(), KFolderColumnFolder);
    m_folderTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_folderTable->verticalHeader()->setVisible(false);
    layout->addWidget(m_folderTable);
    // Empty-only overlay (R5-G20-7): filled synchronously from the in-memory manifest,
    // so no loading state; parented to the table, which owns its lifetime.
    new sak::ui::ViewEmptyState(m_folderTable, tr("No folders available to restore"));

    // Summary
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    layout->addWidget(m_summaryLabel);

    // Connections
    connect(m_selectAllButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreFolderSelectionPage::onSelectAll);
    connect(m_selectNoneButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreFolderSelectionPage::onSelectNone);
    connect(m_folderTable,
            &QTableWidget::cellChanged,
            this,
            &UserProfileRestoreFolderSelectionPage::onFolderSelectionChanged);
}

void UserProfileRestoreFolderSelectionPage::initializePage() {
    loadFolderTable();
    updateSummary();
}

void UserProfileRestoreFolderSelectionPage::loadFolderTable() {
    Q_ASSERT(m_folderTable);
    const auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return;
    }

    BackupManifest manifest = wiz->manifest();
    const QVector<UserMapping> mappings = wiz->userMappings();

    // Filling a row reports each cell as changed, and the summary this drives reads the whole row.
    // Reached with a row half filled, it dereferenced the missing Size cell and crashed the app.
    const QSignalBlocker no_summary_until_filled(m_folderTable);
    m_folderTable->setRowCount(0);

    for (const auto& mapping : mappings) {
        const auto user_it = std::ranges::find_if(manifest.users, [&](const auto& u) {
            return u.username == mapping.source_username;
        });
        if (user_it == manifest.users.end()) {
            continue;
        }

        for (const auto& folder : user_it->backed_up_folders) {
            // Chosen on the Application Data page, which is where a person looks for them.
            if (folder.type == FolderType::ApplicationData) {
                continue;
            }
            const int row = m_folderTable->rowCount();
            m_folderTable->insertRow(row);

            // Checkbox. Stash the folder's relative path so validatePage can
            // persist the selection back onto the manifest without depending on
            // row order or the human-readable display name.
            auto* check_item = new QTableWidgetItem();
            check_item->setCheckState(folder.selected ? Qt::Checked : Qt::Unchecked);
            check_item->setData(Qt::UserRole, folder.relative_path);
            m_folderTable->setItem(row, 0, check_item);

            // User
            auto* user_item = new QTableWidgetItem(mapping.source_username);
            user_item->setFlags(user_item->flags() & ~Qt::ItemIsEditable);
            m_folderTable->setItem(row, 1, user_item);

            // Folder name
            auto* folder_item = new QTableWidgetItem(folder.display_name);
            folder_item->setFlags(folder_item->flags() & ~Qt::ItemIsEditable);
            m_folderTable->setItem(row, KFolderColumnFolder, folder_item);

            // Size
            // One byte format on the page, the app's (review 3, X7: "4996.4 MB" beside "4.88 GB").
            auto* size_item = new QTableWidgetItem(sak::formatBytes(folder.size_bytes));
            size_item->setData(Qt::UserRole, folder.size_bytes);
            size_item->setFlags(size_item->flags() & ~Qt::ItemIsEditable);
            m_folderTable->setItem(row, KFolderColumnSize, size_item);

            // File count
            auto* files_item = new QTableWidgetItem(QString::number(folder.file_count));
            files_item->setFlags(files_item->flags() & ~Qt::ItemIsEditable);
            m_folderTable->setItem(row, KFolderColumnFiles, files_item);
        }
    }
}

void UserProfileRestoreFolderSelectionPage::onSelectAll() {
    for (int row = 0; row < m_folderTable->rowCount(); ++row) {
        m_folderTable->item(row, 0)->setCheckState(Qt::Checked);
    }
    updateSummary();
}

void UserProfileRestoreFolderSelectionPage::onSelectNone() {
    for (int row = 0; row < m_folderTable->rowCount(); ++row) {
        m_folderTable->item(row, 0)->setCheckState(Qt::Unchecked);
    }
    updateSummary();
}

void UserProfileRestoreFolderSelectionPage::onFolderSelectionChanged(int /*unused*/,
                                                                     int /*unused*/) {
    updateSummary();
}

void UserProfileRestoreFolderSelectionPage::updateSummary() {
    Q_ASSERT(m_summaryLabel);
    Q_ASSERT(m_folderTable);
    const int total_folders = m_folderTable->rowCount();
    int selected_folders = 0;
    qint64 total_size = 0;
    int total_files = 0;

    for (int row = 0; row < m_folderTable->rowCount(); ++row) {
        if (m_folderTable->item(row, 0)->checkState() == Qt::Checked) {
            selected_folders++;

            total_size +=
                m_folderTable->item(row, KFolderColumnSize)->data(Qt::UserRole).toLongLong();

            total_files += m_folderTable->item(row, KFolderColumnFiles)->text().toInt();
        }
    }

    m_summaryLabel->setText(tr("Selected: %1 of %2 | %3 | %4")
                                .arg(selected_folders)
                                .arg(countOf(total_folders, tr("folder"), tr("folders")))
                                .arg(countOf(total_files, tr("file"), tr("files")))
                                .arg(sak::formatBytes(total_size)));
}

bool UserProfileRestoreFolderSelectionPage::validatePage() {
    Q_ASSERT(m_folderTable);
    // Check if at least one folder is selected
    int selected_count = 0;
    for (int row = 0; row < m_folderTable->rowCount(); ++row) {
        if (m_folderTable->item(row, 0)->checkState() == Qt::Checked) {
            selected_count++;
        }
    }

    auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return false;
    }
    if (selected_count == 0 && appDataStoredInBackup(wiz->manifest()).isEmpty()) {
        sak::logWarning("No folders selected for restore operation");
        sak::showWarningLogged(this,
                               tr("No Folders Selected"),
                               tr("Please select at least one folder to restore."));
        return false;
    }

    // Hand the per-folder selection to the restore worker, so it skips unchecked folders. Not onto
    // the wizard's manifest: its checksum covers these flags, so changing them makes the restore
    // refuse the backup as damaged.
    QVector<FolderRestoreChoice> choices;
    choices.reserve(m_folderTable->rowCount());
    for (int row = 0; row < m_folderTable->rowCount(); ++row) {
        FolderRestoreChoice choice;
        choice.username = m_folderTable->item(row, 1)->text();
        choice.relative_path = m_folderTable->item(row, 0)->data(Qt::UserRole).toString();
        choice.selected = m_folderTable->item(row, 0)->checkState() == Qt::Checked;
        choices.append(choice);
    }
    wiz->setFolderChoices(choices);
    return true;
}

// ============================================================================
// Page 5: Permission Settings
// ============================================================================
// Page 4a: Application Data Restore
// ============================================================================

UserProfileRestoreAppDataPage::UserProfileRestoreAppDataPage(QWidget* parent)
    : QWizardPage(parent) {
    setTitle(tr("Restore Application Data"));
    setSubTitle(tr("Select application data and settings to restore (all selected by default)"));

    setupUi();
}

void UserProfileRestoreAppDataPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    auto* instruction_label =
        new QLabel(tr("The backup contains application data and settings. "
                      "Select the items you want to restore. All items are selected by default."),
                   this);
    instruction_label->setWordWrap(true);
    layout->addWidget(instruction_label);

    m_statusLabel = new QLabel(this);
    layout->addWidget(m_statusLabel);

    m_appDataTree = new QTreeWidget(this);
    m_appDataTree->setAccessibleName(tr("Application data"));
    // Its check boxes are its selection: rows light on hover only (sak/item_view_rows.h).
    m_appDataTree->setSelectionMode(QAbstractItemView::NoSelection);
    m_appDataTree->setHeaderLabels({tr("Application Data"), tr("Path"), tr("Size")});
    m_appDataTree->setAlternatingRowColors(true);
    m_appDataTree->setRootIsDecorated(true);
    sak::fitColumnsToContents(m_appDataTree->header(), 1);
    // A path cut short keeps its start and its end.
    m_appDataTree->setTextElideMode(Qt::ElideMiddle);
    m_appDataTree->setEnabled(false);
    connect(m_appDataTree,
            &QTreeWidget::itemChanged,
            this,
            &UserProfileRestoreAppDataPage::onItemChanged);
    layout->addWidget(m_appDataTree);
    // Designed empty/loading overlay (R5-G20-7); loadAppDataSources() populates it.
    m_appDataEmptyState = new sak::ui::ViewEmptyState(m_appDataTree,
                                                      tr("No application data to restore"));

    auto* button_layout = new QHBoxLayout();
    m_selectAllButton = new QPushButton(tr("Select All"), this);
    m_selectAllButton->setEnabled(false);
    m_selectAllButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectAllButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreAppDataPage::onSelectAll);
    button_layout->addWidget(m_selectAllButton);

    m_selectNoneButton = new QPushButton(tr("Select None"), this);
    m_selectNoneButton->setEnabled(false);
    m_selectNoneButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectNoneButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreAppDataPage::onSelectNone);
    button_layout->addWidget(m_selectNoneButton);
    button_layout->addStretch();
    layout->addLayout(button_layout);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    m_summaryLabel->setText(tr("No application data found in backup"));
    layout->addWidget(m_summaryLabel);
}

void UserProfileRestoreAppDataPage::initializePage() {
    if (!m_loaded) {
        Q_ASSERT(m_appDataEmptyState);
        m_appDataEmptyState->setLoading(tr("Reading application data from the backup..."));
        loadAppDataSources();
        m_appDataEmptyState->clearLoading();
    }
}

void UserProfileRestoreAppDataPage::cleanupPage() {
    // A Back navigation can precede the user selecting a DIFFERENT backup on the
    // welcome page. Drop the one-time load state and clear the populated rows so the
    // next forward visit reloads from the current verified manifest and never
    // persists a previous backup's app-data selections into the restore. Fail closed.
    m_loaded = false;
    if (m_appDataTree != nullptr) {
        m_appDataTree->blockSignals(true);
        m_appDataTree->clear();
        m_appDataTree->blockSignals(false);
        m_appDataTree->setEnabled(false);
    }
    if (m_selectAllButton != nullptr) {
        m_selectAllButton->setEnabled(false);
    }
    if (m_selectNoneButton != nullptr) {
        m_selectNoneButton->setEnabled(false);
    }
    QWizardPage::cleanupPage();
}

bool UserProfileRestoreAppDataPage::isComplete() const {
    return true;  // Always complete -- app data restore is optional
}

void UserProfileRestoreAppDataPage::loadAppDataSources() {
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_summaryLabel);
    const auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return;
    }

    // Trust ONLY the checksum-verified manifest's embedded copy; the standalone
    // app_data_sources.json sidecar is not integrity protected. Without a verified
    // manifest the per-source exclusion UI is disabled (fail closed).
    const BackupManifest& manifest = wiz->manifest();
    if (manifest.manifest_checksum.isEmpty() || !manifest.verifyManifestChecksum()) {
        m_statusLabel->setText(
            tr("Backup has no verified integrity checksum - app-data selection is disabled"));
        m_summaryLabel->setText(
            tr("Application-data restore requires an integrity-checked backup"));
        return;
    }

    QVector<AppDataSourceInfo> sources = appDataStoredInBackup(manifest);
    for (auto& info : sources) {
        info.selected = true;  // All selected by default for restore
    }

    m_loaded = true;

    if (sources.isEmpty()) {
        m_statusLabel->setText(
            manifest.app_data_sources.isEmpty()
                ? tr("No application data found in backup")
                : tr("This backup lists application data but holds no copy of it. It was made by "
                     "an older version that recorded the choice without copying the files."));
        return;
    }

    m_statusLabel->setText(tr("Found %1 in backup").arg(appDataSourcesCount(sources.size())));
    m_appDataTree->setEnabled(true);
    m_selectAllButton->setEnabled(true);
    m_selectNoneButton->setEnabled(true);

    populateTree(sources);
}

bool UserProfileRestoreAppDataPage::validatePage() {
    auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return false;
    }
    // Reconstruct the selection directly from the tree: each category's leaf items
    // carry the source name (col 0) and profile-relative path (col 1). The worker
    // uses the unchecked paths to skip those app-data subtrees during restore.
    QVector<AppDataSourceInfo> sources;
    for (int c = 0; c < m_appDataTree->topLevelItemCount(); ++c) {
        const auto* category = m_appDataTree->topLevelItem(c);
        for (int i = 0; i < category->childCount(); ++i) {
            const auto* leaf = category->child(i);
            AppDataSourceInfo info;
            info.name = leaf->text(0);
            info.relative_path = leaf->data(0, kAppDataPathRole).toString();
            info.category = category->text(0);
            info.include_patterns = leaf->data(0, kAppDataIncludeRole).toStringList();
            info.exclude_patterns = leaf->data(0, kAppDataExcludeRole).toStringList();
            info.selected = leaf->checkState(0) == Qt::Checked;
            sources.append(info);
        }
    }
    wiz->setAppDataSources(sources);
    return true;
}

void UserProfileRestoreAppDataPage::populateTree(const QVector<AppDataSourceInfo>& sources) {
    Q_ASSERT(m_appDataTree);
    Q_ASSERT(m_summaryLabel);
    m_appDataTree->blockSignals(true);
    m_appDataTree->clear();

    QMap<QString, QVector<const AppDataSourceInfo*>> categories;
    for (const auto& source : sources) {
        const QString cat = source.category.isEmpty() ? tr("Other") : source.category;
        categories[cat].append(&source);
    }

    int total_selected = 0;
    int total = 0;

    for (auto it = categories.constBegin(); it != categories.constEnd(); ++it) {
        auto* category_item = new QTreeWidgetItem(m_appDataTree);
        category_item->setText(0, it.key());
        category_item->setFlags(category_item->flags() | Qt::ItemIsUserCheckable);

        int cat_selected = 0;
        for (const auto* source : it.value()) {
            auto* item = new QTreeWidgetItem(category_item);
            item->setText(0, source->name);
            item->setText(1, QDir::toNativeSeparators(source->relative_path));
            item->setData(0, kAppDataPathRole, source->relative_path);
            item->setText(kTreeDetailColumn, formatBytes(source->size_bytes));
            item->setData(0, kAppDataIncludeRole, source->include_patterns);
            item->setData(0, kAppDataExcludeRole, source->exclude_patterns);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(0, Qt::Checked);  // All selected by default
            cat_selected++;
            total++;
        }

        total_selected += cat_selected;
        category_item->setCheckState(0, Qt::Checked);
        category_item->setExpanded(true);
    }

    m_appDataTree->blockSignals(false);
    m_summaryLabel->setText(
        tr("%1 of %2 selected for restore").arg(total_selected).arg(appDataSourcesCount(total)));
}

void UserProfileRestoreAppDataPage::updateParentCheckState(QTreeWidgetItem* parent) {
    int checked_count = 0;
    const int total_count = parent->childCount();

    for (int i = 0; i < total_count; ++i) {
        if (parent->child(i)->checkState(0) == Qt::Checked) {
            checked_count++;
        }
    }

    if (checked_count == 0) {
        parent->setCheckState(0, Qt::Unchecked);
    } else if (checked_count == total_count) {
        parent->setCheckState(0, Qt::Checked);
    } else {
        parent->setCheckState(0, Qt::PartiallyChecked);
    }
}

void UserProfileRestoreAppDataPage::onItemChanged(QTreeWidgetItem* item, int column) {
    Q_ASSERT(m_summaryLabel);
    Q_ASSERT(m_appDataTree);
    if (column != 0) {
        return;
    }

    m_appDataTree->blockSignals(true);

    if (item->childCount() > 0) {
        const Qt::CheckState state = item->checkState(0);
        for (int i = 0; i < item->childCount(); ++i) {
            item->child(i)->setCheckState(0, state);
        }
    } else if (item->parent() != nullptr) {
        updateParentCheckState(item->parent());
    }

    m_appDataTree->blockSignals(false);

    int total = 0;
    int selected = 0;
    for (int i = 0; i < m_appDataTree->topLevelItemCount(); ++i) {
        const auto* category = m_appDataTree->topLevelItem(i);
        for (int j = 0; j < category->childCount(); ++j) {
            total++;
            if (category->child(j)->checkState(0) == Qt::Checked) {
                selected++;
            }
        }
    }

    m_summaryLabel->setText(
        tr("%1 of %2 selected for restore").arg(selected).arg(appDataSourcesCount(total)));
}

void UserProfileRestoreAppDataPage::onSelectAll() {
    Q_ASSERT(m_appDataTree);
    m_appDataTree->blockSignals(true);
    for (int i = 0; i < m_appDataTree->topLevelItemCount(); ++i) {
        auto* category = m_appDataTree->topLevelItem(i);
        category->setCheckState(0, Qt::Checked);
        for (int j = 0; j < category->childCount(); ++j) {
            category->child(j)->setCheckState(0, Qt::Checked);
        }
    }
    m_appDataTree->blockSignals(false);
    if (m_appDataTree->topLevelItemCount() > 0) {
        onItemChanged(m_appDataTree->topLevelItem(0), 0);
    }
}

void UserProfileRestoreAppDataPage::onSelectNone() {
    Q_ASSERT(m_appDataTree);
    m_appDataTree->blockSignals(true);
    for (int i = 0; i < m_appDataTree->topLevelItemCount(); ++i) {
        auto* category = m_appDataTree->topLevelItem(i);
        category->setCheckState(0, Qt::Unchecked);
        for (int j = 0; j < category->childCount(); ++j) {
            category->child(j)->setCheckState(0, Qt::Unchecked);
        }
    }
    m_appDataTree->blockSignals(false);
    if (m_appDataTree->topLevelItemCount() > 0) {
        onItemChanged(m_appDataTree->topLevelItem(0), 0);
    }
}

// ============================================================================
// Page 5a: Restore WiFi Networks
// ============================================================================

UserProfileRestoreNetworksPage::UserProfileRestoreNetworksPage(QWidget* parent)
    : QWizardPage(parent) {
    setTitle(tr("Restore Wi-Fi Networks"));
    setSubTitle(tr("Select Wi-Fi network profiles to restore (all selected by default)"));

    setupUi();
}

void UserProfileRestoreNetworksPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    // Said whether or not the backup has any: the empty case is the list's own message, once
    // (review 3, X20: three empty messages in two wordings).
    auto* instruction_label = new QLabel(tr("Select the saved Wi-Fi profiles to add to this PC. "
                                            "All profiles are selected by default."),
                                         this);
    instruction_label->setWordWrap(true);
    layout->addWidget(instruction_label);

    m_statusLabel = new QLabel(this);
    layout->addWidget(m_statusLabel);

    m_networkTree = new QTreeWidget(this);
    m_networkTree->setAccessibleName(tr("Known networks"));
    // Its check boxes are its selection: rows light on hover only (sak/item_view_rows.h).
    m_networkTree->setSelectionMode(QAbstractItemView::NoSelection);
    m_networkTree->setHeaderLabels({tr("Network Name (SSID)"), tr("Security Type")});
    m_networkTree->setAlternatingRowColors(true);
    // Every column as wide as what it holds and the user's to resize; the last fills the row and
    // the network name takes what is left (UI standard, column sizing).
    fitColumnsToContents(m_networkTree->header(), 0);
    m_networkTree->setEnabled(false);
    connect(m_networkTree,
            &QTreeWidget::itemChanged,
            this,
            &UserProfileRestoreNetworksPage::onItemChanged);
    layout->addWidget(m_networkTree);
    // Designed empty/loading overlay (R5-G20-7); loadNetworkProfiles() populates it.
    m_networkEmptyState =
        new sak::ui::ViewEmptyState(m_networkTree, tr("This backup has no saved Wi-Fi profiles."));

    auto* button_layout = new QHBoxLayout();
    m_selectAllButton = new QPushButton(tr("Select All"), this);
    m_selectAllButton->setEnabled(false);
    m_selectAllButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectAllButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreNetworksPage::onSelectAll);
    button_layout->addWidget(m_selectAllButton);

    m_selectNoneButton = new QPushButton(tr("Select None"), this);
    m_selectNoneButton->setEnabled(false);
    m_selectNoneButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectNoneButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreNetworksPage::onSelectNone);
    button_layout->addWidget(m_selectNoneButton);
    button_layout->addStretch();
    layout->addLayout(button_layout);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    m_summaryLabel->setVisible(false);
    layout->addWidget(m_summaryLabel);
}

void UserProfileRestoreNetworksPage::initializePage() {
    if (!m_loaded) {
        Q_ASSERT(m_networkEmptyState);
        m_networkEmptyState->setLoading(tr("Reading Wi-Fi profiles from the backup..."));
        loadNetworkProfiles();
        m_networkEmptyState->clearLoading();
    }
}

void UserProfileRestoreNetworksPage::cleanupPage() {
    // See UserProfileRestoreAppDataPage::cleanupPage. A Back navigation may precede
    // choosing a different backup, so drop the one-time load state (including the
    // retained xml_data) and clear the tree. Fail closed against stale profiles that
    // would otherwise be re-imported via an elevated netsh wlan add profile.
    m_loaded = false;
    m_profiles.clear();
    if (m_networkTree != nullptr) {
        m_networkTree->blockSignals(true);
        m_networkTree->clear();
        m_networkTree->blockSignals(false);
        m_networkTree->setEnabled(false);
    }
    if (m_selectAllButton != nullptr) {
        m_selectAllButton->setEnabled(false);
    }
    if (m_selectNoneButton != nullptr) {
        m_selectNoneButton->setEnabled(false);
    }
    QWizardPage::cleanupPage();
}

bool UserProfileRestoreNetworksPage::isComplete() const {
    return true;  // Always complete -- network restore is optional
}

void UserProfileRestoreNetworksPage::loadNetworkProfiles() {
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_summaryLabel);
    const auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return;
    }

    // Trust ONLY the checksum-verified manifest's embedded copy of the WiFi
    // selections; the standalone wifi_profiles.json sidecar is not integrity
    // protected and could be tampered before an elevated `netsh wlan add profile`
    // apply. A backup with no manifest checksum, or one whose checksum does not
    // verify, gets no network restore (fail closed).
    const BackupManifest& manifest = wiz->manifest();
    if (manifest.manifest_checksum.isEmpty() || !manifest.verifyManifestChecksum()) {
        m_statusLabel->setText(
            tr("Backup has no verified integrity checksum - Wi-Fi restore is disabled"));
        m_summaryLabel->setText(tr("Network restore requires an integrity-checked backup"));
        return;
    }

    QVector<WifiProfileInfo> profiles = manifest.wifi_profiles;
    for (auto& info : profiles) {
        info.selected = true;  // All selected by default
    }

    m_loaded = true;

    if (profiles.isEmpty()) {
        m_statusLabel->clear();
        return;
    }

    m_statusLabel->setText(tr("This backup has %1.")
                               .arg(sak::countOf(profiles.size(),
                                                 tr("saved Wi-Fi profile"),
                                                 tr("saved Wi-Fi profiles"))));
    m_summaryLabel->setVisible(true);
    m_networkTree->setEnabled(true);
    m_selectAllButton->setEnabled(true);
    m_selectNoneButton->setEnabled(true);

    // Retain the full profiles (with xml_data) so validatePage() can forward them.
    m_profiles = profiles;
    populateTree(profiles);
}

bool UserProfileRestoreNetworksPage::validatePage() {
    auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return false;
    }
    // Tree row order matches m_profiles; carry each profile's checkbox state
    // (with its xml_data) back to the wizard for the worker to re-import.
    QVector<WifiProfileInfo> selected = m_profiles;
    const int rows = m_networkTree->topLevelItemCount();
    for (int i = 0; i < selected.size() && i < rows; ++i) {
        selected[i].selected = m_networkTree->topLevelItem(i)->checkState(0) == Qt::Checked;
    }
    wiz->setWifiProfiles(selected);
    return true;
}

void UserProfileRestoreNetworksPage::populateTree(const QVector<WifiProfileInfo>& profiles) {
    Q_ASSERT(m_summaryLabel);
    Q_ASSERT(m_networkTree);
    m_networkTree->blockSignals(true);
    m_networkTree->clear();

    for (const auto& profile : profiles) {
        auto* item = new QTreeWidgetItem(m_networkTree);
        item->setText(0, profile.profile_name);
        item->setText(1, profile.security_type.isEmpty() ? tr("Unknown") : profile.security_type);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, Qt::Checked);  // All selected by default
    }

    m_networkTree->blockSignals(false);
    m_summaryLabel->setText(tr("%1 of %2 Wi-Fi profiles selected for restore")
                                .arg(profiles.size())
                                .arg(profiles.size()));
}

void UserProfileRestoreNetworksPage::onItemChanged(QTreeWidgetItem* /*unused*/, int column) {
    Q_ASSERT(m_summaryLabel);
    Q_ASSERT(m_networkTree);
    if (column != 0) {
        return;
    }

    int selected = 0;
    const int total = m_networkTree->topLevelItemCount();
    for (int i = 0; i < total; ++i) {
        if (m_networkTree->topLevelItem(i)->checkState(0) == Qt::Checked) {
            selected++;
        }
    }

    m_summaryLabel->setText(
        tr("%1 of %2 Wi-Fi profiles selected for restore").arg(selected).arg(total));
}

void UserProfileRestoreNetworksPage::onSelectAll() {
    m_networkTree->blockSignals(true);
    for (int i = 0; i < m_networkTree->topLevelItemCount(); ++i) {
        m_networkTree->topLevelItem(i)->setCheckState(0, Qt::Checked);
    }
    m_networkTree->blockSignals(false);
    if (m_networkTree->topLevelItemCount() > 0) {
        onItemChanged(m_networkTree->topLevelItem(0), 0);
    }
}

void UserProfileRestoreNetworksPage::onSelectNone() {
    m_networkTree->blockSignals(true);
    for (int i = 0; i < m_networkTree->topLevelItemCount(); ++i) {
        m_networkTree->topLevelItem(i)->setCheckState(0, Qt::Unchecked);
    }
    m_networkTree->blockSignals(false);
    if (m_networkTree->topLevelItemCount() > 0) {
        onItemChanged(m_networkTree->topLevelItem(0), 0);
    }
}

// ============================================================================
// Page 5b: Restore Ethernet Settings
// ============================================================================

UserProfileRestoreEthernetPage::UserProfileRestoreEthernetPage(QWidget* parent)
    : QWizardPage(parent) {
    setTitle(tr("Restore Network Adapter Settings"));
    setSubTitle(tr("Select the network adapter settings to restore (all selected by default)"));

    setupUi();
}

void UserProfileRestoreEthernetPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    auto* instruction_label =
        new QLabel(tr("The backup contains saved network adapter settings. "
                      "Select which settings to apply. All are selected by default. "
                      "Static IP settings will be applied using netsh."),
                   this);
    instruction_label->setWordWrap(true);
    layout->addWidget(instruction_label);

    m_statusLabel = new QLabel(this);
    layout->addWidget(m_statusLabel);

    m_ethernetTable = new QTableWidget(0, KEthernetColumnCount, this);
    m_ethernetTable->setAccessibleName(tr("Network adapter settings"));
    m_ethernetTable->setHorizontalHeaderLabels({
        tr("Select"),
        tr("Adapter"),
        tr("DHCP"),
        tr("IP Address"),
        tr("Subnet"),
        tr("Gateway"),
        tr("DNS"),
    });
    sak::fitColumnsToContents(m_ethernetTable->horizontalHeader(), KEthernetColumnCount - 1);
    m_ethernetTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ethernetTable->verticalHeader()->setVisible(false);
    m_ethernetTable->setEnabled(false);
    layout->addWidget(m_ethernetTable);
    // Empty-only overlay (R5-G20-7): filled synchronously from the in-memory manifest,
    // so no loading state; parented to the table, which owns its lifetime.
    new sak::ui::ViewEmptyState(m_ethernetTable, tr("No network adapters in the backup"));

    auto* button_layout = new QHBoxLayout();
    m_selectAllButton = new QPushButton(tr("Select All"), this);
    m_selectAllButton->setEnabled(false);
    m_selectAllButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectAllButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreEthernetPage::onSelectAll);
    button_layout->addWidget(m_selectAllButton);

    m_selectNoneButton = new QPushButton(tr("Select None"), this);
    m_selectNoneButton->setEnabled(false);
    m_selectNoneButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectNoneButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreEthernetPage::onSelectNone);
    button_layout->addWidget(m_selectNoneButton);
    button_layout->addStretch();
    layout->addLayout(button_layout);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    m_summaryLabel->setText(tr("No network adapter settings found in the backup"));
    layout->addWidget(m_summaryLabel);
}

void UserProfileRestoreEthernetPage::initializePage() {
    if (!m_loaded) {
        loadEthernetConfigs();
    }
}

void UserProfileRestoreEthernetPage::cleanupPage() {
    // See UserProfileRestoreAppDataPage::cleanupPage. Drop the one-time load state
    // and the retained IP/DNS fields on Back so a later backup change cannot re-apply
    // a previous backup's adapter settings via an elevated netsh interface ip set.
    m_loaded = false;
    m_configs.clear();
    if (m_ethernetTable != nullptr) {
        m_ethernetTable->setRowCount(0);
        m_ethernetTable->setEnabled(false);
    }
    if (m_selectAllButton != nullptr) {
        m_selectAllButton->setEnabled(false);
    }
    if (m_selectNoneButton != nullptr) {
        m_selectNoneButton->setEnabled(false);
    }
    QWizardPage::cleanupPage();
}

bool UserProfileRestoreEthernetPage::isComplete() const {
    return true;  // Always complete -- ethernet restore is optional
}

void UserProfileRestoreEthernetPage::loadEthernetConfigs() {
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_summaryLabel);
    const auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return;
    }

    // Trust ONLY the checksum-verified manifest's embedded copy; the standalone
    // ethernet_configs.json sidecar is not integrity protected and could be tampered
    // before an elevated `netsh interface ip set` apply. Without a verified manifest
    // the Ethernet restore is disabled (fail closed).
    const BackupManifest& manifest = wiz->manifest();
    if (manifest.manifest_checksum.isEmpty() || !manifest.verifyManifestChecksum()) {
        m_statusLabel->setText(
            tr("Backup has no verified integrity checksum - network adapter restore is disabled"));
        m_summaryLabel->setText(tr("Network restore requires an integrity-checked backup"));
        return;
    }

    QVector<EthernetConfigInfo> configs = manifest.ethernet_configs;
    for (auto& info : configs) {
        info.selected = true;  // All selected by default
    }

    m_loaded = true;

    if (configs.isEmpty()) {
        m_statusLabel->setText(tr("No network adapter settings found in the backup"));
        return;
    }

    m_statusLabel->setText(tr("Found %1 in backup").arg(ethernetConfigsCount(configs.size())));
    m_ethernetTable->setEnabled(true);
    m_selectAllButton->setEnabled(true);
    m_selectNoneButton->setEnabled(true);

    // Retain the full configs (IP/DNS fields) so validatePage() can forward them.
    m_configs = configs;
    populateTable(configs);
}

bool UserProfileRestoreEthernetPage::validatePage() {
    auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return false;
    }
    // Table row order matches m_configs; carry each adapter's checkbox state
    // (with its full static-IP/DNS fields) back to the wizard.
    QVector<EthernetConfigInfo> selected = m_configs;
    const int rows = m_ethernetTable->rowCount();
    for (int i = 0; i < selected.size() && i < rows; ++i) {
        const auto* check_item = m_ethernetTable->item(i, 0);
        selected[i].selected = check_item != nullptr && check_item->checkState() == Qt::Checked;
    }
    wiz->setEthernetConfigs(selected);
    return true;
}

void UserProfileRestoreEthernetPage::populateTable(const QVector<EthernetConfigInfo>& configs) {
    Q_ASSERT(m_summaryLabel);
    Q_ASSERT(m_ethernetTable);
    m_ethernetTable->setRowCount(0);

    for (const auto& config : configs) {
        const int row = m_ethernetTable->rowCount();
        m_ethernetTable->insertRow(row);

        auto* check_item = new QTableWidgetItem();
        check_item->setCheckState(Qt::Checked);  // All selected by default
        m_ethernetTable->setItem(row, 0, check_item);

        auto* name_item = new QTableWidgetItem(config.adapter_name);
        name_item->setFlags(name_item->flags() & ~Qt::ItemIsEditable);
        m_ethernetTable->setItem(row, 1, name_item);

        auto* dhcp_item = new QTableWidgetItem(config.dhcp_enabled ? tr("Yes") : tr("No"));
        dhcp_item->setFlags(dhcp_item->flags() & ~Qt::ItemIsEditable);
        m_ethernetTable->setItem(row, KEthernetColumnDhcp, dhcp_item);

        auto* ip_item = new QTableWidgetItem(config.ip_address);
        ip_item->setFlags(ip_item->flags() & ~Qt::ItemIsEditable);
        m_ethernetTable->setItem(row, KEthernetColumnIpAddress, ip_item);

        auto* subnet_item = new QTableWidgetItem(config.subnet_mask);
        subnet_item->setFlags(subnet_item->flags() & ~Qt::ItemIsEditable);
        m_ethernetTable->setItem(row, KEthernetColumnSubnet, subnet_item);

        auto* gw_item = new QTableWidgetItem(config.default_gateway);
        gw_item->setFlags(gw_item->flags() & ~Qt::ItemIsEditable);
        m_ethernetTable->setItem(row, KEthernetColumnGateway, gw_item);

        QString dns = config.dns_primary;
        if (!config.dns_secondary.isEmpty()) {
            dns += ", " + config.dns_secondary;
        }
        auto* dns_item = new QTableWidgetItem(dns);
        dns_item->setFlags(dns_item->flags() & ~Qt::ItemIsEditable);
        m_ethernetTable->setItem(row, KEthernetColumnDns, dns_item);
    }

    const int total = m_ethernetTable->rowCount();
    m_summaryLabel->setText(tr("%1 selected for restore").arg(ethernetConfigsCount(total)));
}

void UserProfileRestoreEthernetPage::onSelectAll() {
    for (int i = 0; i < m_ethernetTable->rowCount(); ++i) {
        m_ethernetTable->item(i, 0)->setCheckState(Qt::Checked);
    }
    m_summaryLabel->setText(
        tr("%1 selected for restore").arg(ethernetConfigsCount(m_ethernetTable->rowCount())));
}

void UserProfileRestoreEthernetPage::onSelectNone() {
    for (int i = 0; i < m_ethernetTable->rowCount(); ++i) {
        m_ethernetTable->item(i, 0)->setCheckState(Qt::Unchecked);
    }
    m_summaryLabel->setText(tr("%1 selected for restore").arg(ethernetConfigsCount(0)));
}

// ============================================================================
// Page 5: Permission Settings
// ============================================================================

UserProfileRestorePermissionSettingsPage::UserProfileRestorePermissionSettingsPage(QWidget* parent)
    : QWizardPage(parent) {
    setTitle(tr("Review and Start Restore"));
    setSubTitle(
        tr("Files start changing when you click Start Restore. There is no step after "
           "this one."));
    // The wizard's own way of saying this page is the point of no return: Next becomes the named
    // action, and Back is gone once it is pressed.
    setCommitPage(true);
    setButtonText(QWizard::CommitButton, tr("Start Restore"));

    setupUi();
}

void UserProfileRestorePermissionSettingsPage::initializePage() {
    equalizeOptionWidths();
    updateSummary();
}

void UserProfileRestorePermissionSettingsPage::equalizeOptionWidths() {
    // One width for the two option boxes, the wider one's: each took its own, 205 px and 159 px
    // (review 4, Y24). Read once the theme's style sheet has polished them: before that their size
    // hints lack its padding, and the boxes again came out 145 px and 115 px (review 5).
    m_permissionModeCombo->ensurePolished();
    m_conflictResolutionCombo->ensurePolished();
    const int options_width = std::max(m_permissionModeCombo->sizeHint().width(),
                                       m_conflictResolutionCombo->sizeHint().width());
    m_permissionModeCombo->setMinimumWidth(options_width);
    m_conflictResolutionCombo->setMinimumWidth(options_width);
}

void UserProfileRestorePermissionSettingsPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    // Permission mode
    // One form for both options, so each box sits beside its label: two grids with nothing to
    // stretch put the boxes about 430 px right of their labels (review 3, X11).
    auto* perm_group = new QWidget(this);
    auto* perm_layout = new QFormLayout(perm_group);
    perm_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    perm_layout->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);

    m_permissionModeCombo = new QComboBox(perm_group);
    m_permissionModeCombo->setAccessibleName(tr("Permission handling"));
    m_permissionModeCombo->addItem(tr("Strip All ACLs (Safest)"),
                                   static_cast<int>(PermissionMode::StripAll));
    m_permissionModeCombo->addItem(tr("Assign to Destination User"),
                                   static_cast<int>(PermissionMode::AssignToDestination));
    m_permissionModeCombo->addItem(tr("Preserve Original"),
                                   static_cast<int>(PermissionMode::PreserveOriginal));
    perm_layout->addRow(tr("Permission Mode:"), m_permissionModeCombo);

    // Conflict resolution
    m_conflictResolutionCombo = new QComboBox(perm_group);
    m_conflictResolutionCombo->setAccessibleName(tr("Conflict resolution"));
    m_conflictResolutionCombo->addItem(tr("Skip Duplicate"),
                                       static_cast<int>(ConflictResolution::SkipDuplicate));
    m_conflictResolutionCombo->addItem(tr("Rename with Suffix"),
                                       static_cast<int>(ConflictResolution::RenameWithSuffix));
    m_conflictResolutionCombo->addItem(tr("Keep Newer"),
                                       static_cast<int>(ConflictResolution::KeepNewer));
    m_conflictResolutionCombo->addItem(tr("Keep Larger"),
                                       static_cast<int>(ConflictResolution::KeepLarger));
    m_conflictResolutionCombo->setCurrentIndex(1);  // Default to RenameWithSuffix
    perm_layout->addRow(tr("Conflict Resolution:"), m_conflictResolutionCombo);

    layout->addWidget(perm_group);

    setupUi_optionsAndConnections(layout);
}

void UserProfileRestorePermissionSettingsPage::setupUi_optionsAndConnections(QVBoxLayout* layout) {
    Q_ASSERT(layout);
    layout->addSpacing(sak::ui::kMarginXLarge);

    // Options
    m_verifyCheckBox = new QCheckBox(tr("Verify file integrity after restore"), this);
    m_verifyCheckBox->setToolTip(
        tr("Checks each restored file against the backup, including compressed and encrypted "
           "ones. If a file does not match, what was there before is put back."));
    m_verifyCheckBox->setChecked(true);
    layout->addWidget(m_verifyCheckBox);

    m_createBackupCheckBox = new QCheckBox(tr("Create backup of existing files before overwriting"),
                                           this);
    m_createBackupCheckBox->setChecked(false);
    layout->addWidget(m_createBackupCheckBox);

    layout->addSpacing(sak::ui::kMarginXLarge);

    // Summary
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgWarningPanel,
                                                          sak::ui::kColorTextBody,
                                                          sak::ui::kCssPaddingXXLargePx,
                                                          sak::ui::kCssRadiusXLargePx));
    m_summaryLabel->setWordWrap(true);
    layout->addWidget(m_summaryLabel);

    layout->addStretch(1);

    // Connections
    connect(m_permissionModeCombo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            &UserProfileRestorePermissionSettingsPage::onSettingsChanged);
    connect(m_conflictResolutionCombo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            &UserProfileRestorePermissionSettingsPage::onSettingsChanged);
    const auto check_box_changed_signal = &QCheckBox::toggled;
    connect(m_verifyCheckBox,
            check_box_changed_signal,
            this,
            &UserProfileRestorePermissionSettingsPage::onSettingsChanged);
    connect(m_createBackupCheckBox,
            check_box_changed_signal,
            this,
            &UserProfileRestorePermissionSettingsPage::onSettingsChanged);

    onSettingsChanged();
}

void UserProfileRestorePermissionSettingsPage::onSettingsChanged() {
    updateSummary();
}

void UserProfileRestorePermissionSettingsPage::updateSummary() {
    Q_ASSERT(m_permissionModeCombo);
    Q_ASSERT(m_conflictResolutionCombo);
    const QString perm_mode = m_permissionModeCombo->currentText();
    const QString conflict_mode = m_conflictResolutionCombo->currentText();

    QString warning;
    const PermissionMode mode =
        static_cast<PermissionMode>(m_permissionModeCombo->currentData().toInt());

    if (mode == PermissionMode::PreserveOriginal) {
        warning = tr(
            "<b>Warning:</b> Preserving original permissions may cause access issues "
            "if SIDs don't match.");
    } else if (mode == PermissionMode::StripAll) {
        warning = tr(
            "<b>Recommended:</b> Stripping ACLs ensures files inherit safe permissions "
            "from parent folders.");
    } else if (mode == PermissionMode::AssignToDestination) {
        warning = tr("<b>Info:</b> Files will be owned by the destination user.");
    }

    const QString summary = QString(
                                "<b>This restore will:</b><br>%1%2"
                                "<br><b>Settings:</b><br>"
                                "\u2022 Permission Mode: %3<br>"
                                "\u2022 Conflict Resolution: %4<br>"
                                "\u2022 Verify Integrity: %5<br>"
                                "\u2022 Backup Existing: %6<br><br>"
                                "%7")
                                .arg(mappingSummary(),
                                     selectionSummary(),
                                     perm_mode,
                                     conflict_mode,
                                     m_verifyCheckBox->isChecked() ? tr("Yes") : tr("No"),
                                     m_createBackupCheckBox->isChecked() ? tr("Yes") : tr("No"),
                                     warning);

    m_summaryLabel->setText(summary);
}

QString UserProfileRestorePermissionSettingsPage::mappingSummary() const {
    const auto* wiz = qobject_cast<const UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return {};
    }
    QString lines;
    for (const UserMapping& mapping : wiz->userMappings()) {
        const QString source = mapping.source_username.toHtmlEscaped();
        switch (mapping.mode) {
        case MergeMode::ReplaceDestination:
            lines += tr("\u2022 %1 to %2: <b>overwrite</b> files that are already there<br>")
                         .arg(source, mapping.destination_username.toHtmlEscaped());
            break;
        case MergeMode::MergeIntoDestination:
            lines += tr("\u2022 %1 to %2: files already there follow the conflict rule below<br>")
                         .arg(source, mapping.destination_username.toHtmlEscaped());
            break;
        case MergeMode::CreateNewUser:
            lines += tr("\u2022 %1: make a new folder under Users, with no Windows account<br>")
                         .arg(source);
            break;
        }
    }
    return lines;
}

QString UserProfileRestorePermissionSettingsPage::selectionSummary() const {
    const auto* wiz = qobject_cast<const UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return {};
    }
    QString lines;
    const auto app_data = wiz->appDataSources();
    const auto selected_app_data = std::ranges::count_if(
        app_data, [](const AppDataSourceInfo& source) { return source.selected; });
    if (selected_app_data > 0) {
        lines +=
            tr("\u2022 Application data (%1): replaces what is there, keeping each old file with "
               ".sakbak on the end of its name<br>")
                .arg(selected_app_data);
    }
    const auto wifi = wiz->wifiProfiles();
    const auto selected_wifi = std::ranges::count_if(wifi, [](const WifiProfileInfo& profile) {
        return profile.selected;
    });
    if (selected_wifi > 0) {
        lines += tr("\u2022 Wi-Fi networks (%1): added to this PC<br>").arg(selected_wifi);
    }
    const auto ethernet = wiz->ethernetConfigs();
    const auto selected_ethernet = std::ranges::count_if(
        ethernet, [](const EthernetConfigInfo& config) { return config.selected; });
    if (selected_ethernet > 0) {
        // Every adapter's settings, Wi-Fi and Bluetooth ones too, as the adapter page says
        // (review 4, Y19; review 5 found this line).
        lines += tr("\u2022 Network adapters (%1): settings changed, which can drop this PC's "
                    "connection<br>")
                     .arg(selected_ethernet);
    }
    return lines;
}

bool UserProfileRestorePermissionSettingsPage::permissionModeFitsDestinations(
    const UserProfileRestoreWizard* wiz) {
    const auto mode = static_cast<PermissionMode>(m_permissionModeCombo->currentData().toInt());
    const auto mappings = wiz->userMappings();
    const bool new_folder = std::ranges::any_of(mappings, [](const UserMapping& mapping) {
        return mapping.destination_username.isEmpty();
    });
    if (mode != PermissionMode::AssignToDestination || !new_folder) {
        return true;
    }
    sak::showWarningLogged(this,
                           tr("No Account to Assign"),
                           tr("Assign to Destination User needs a Windows account, and a new "
                              "folder does not have one. Choose another Permission Mode, or go "
                              "back and map this person to an account."));
    return false;
}

bool UserProfileRestorePermissionSettingsPage::hasRightsForThisRestore(
    const UserProfileRestoreWizard* wiz) {
    if (ElevationManager::isElevated()) {
        return true;
    }
    const auto wifi = wiz->wifiProfiles();
    const auto ethernet = wiz->ethernetConfigs();
    const bool network =
        std::ranges::any_of(wifi, [](const WifiProfileInfo& p) { return p.selected; }) ||
        std::ranges::any_of(ethernet, [](const EthernetConfigInfo& c) { return c.selected; });
    const auto mappings = wiz->userMappings();
    const QString self = WindowsUserScanner::getCurrentUsername();
    const bool other_person = std::ranges::any_of(mappings, [&self](const UserMapping& mapping) {
        return mapping.destination_username.compare(self, Qt::CaseInsensitive) != 0;
    });
    if (!network && !other_person) {
        return true;
    }
    // Restarting loses this wizard, so saying No stays here to change the choices instead.
    const auto gate = sak::showElevationGate(
        this,
        tr("This restore"),
        tr("Changing network settings, and writing into another person's profile or a new folder "
           "under Users, need administrator rights. Without them those parts fail. Choose No to "
           "stay here and change your choices."));
    return gate == sak::ElevationGateResult::AlreadyElevated;
}

bool UserProfileRestorePermissionSettingsPage::collectPassword(UserProfileRestoreWizard* wiz) {
    const BackupManifest manifest = wiz->manifest();
    if (!manifest.encrypted) {
        return true;
    }
    bool accepted = false;
    const QString password = QInputDialog::getText(
        this,
        tr("Encrypted Backup"),
        tr("This backup is encrypted.\nEnter the password used when it was created:"),
        QLineEdit::Password,
        QString(),
        &accepted);
    if (!accepted || password.isEmpty()) {
        return false;
    }
    // The check derives the key and decrypts a block of the backup, which on a slow drive takes
    // seconds: it runs on a worker thread under a busy dialog the person can cancel.
    const QString backup_path = wiz->backupPath();
    const std::optional<bool> opens = sak::runWithBusyDialog<bool>(
        this,
        tr("Encrypted Backup"),
        tr("Checking the password against the backup..."),
        [backup_path, password] { return backupPasswordOpens(backup_path, password); });
    if (!opens.has_value()) {
        return false;  // Canceled: nothing was changed, and the page stays as it was.
    }
    if (!*opens) {
        sak::showWarningLogged(this,
                               tr("Wrong Password"),
                               tr("That password does not open this backup. Nothing was changed."));
        return false;
    }
    wiz->setPassword(password);
    return true;
}

bool UserProfileRestorePermissionSettingsPage::readyToStart(UserProfileRestoreWizard* wiz) {
    return permissionModeFitsDestinations(wiz) && hasRightsForThisRestore(wiz) &&
           askToCloseProgramsHolding(this, wiz->appDataSources()) && collectPassword(wiz);
}

bool UserProfileRestorePermissionSettingsPage::validatePage() {
    Q_ASSERT(m_permissionModeCombo);
    Q_ASSERT(m_conflictResolutionCombo);
    auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return false;
    }

    if (!readyToStart(wiz)) {
        return false;
    }

    wiz->setPermissionMode(
        static_cast<PermissionMode>(m_permissionModeCombo->currentData().toInt()));
    wiz->setConflictResolution(
        static_cast<ConflictResolution>(m_conflictResolutionCombo->currentData().toInt()));
    wiz->setVerifyFiles(m_verifyCheckBox->isChecked());
    wiz->setCreateBackup(m_createBackupCheckBox->isChecked());

    return true;
}

// ============================================================================
// Page 5: App Restore
// ============================================================================

UserProfileRestoreAppRestorePage::UserProfileRestoreAppRestorePage(QWidget* parent)
    : QWizardPage(parent) {
    setTitle(tr("Restore Applications"));
    setSubTitle(tr("Install applications that were saved during backup (optional)"));

    setupUi();
    // Designed empty/loading overlay (R5-G20-7); loadApps() populates m_appTree. Built here
    // rather than in setupUi() (which is at the function-length limit) -- the widget already
    // exists and is configured once setupUi() returns.
    m_appEmptyState = new sak::ui::ViewEmptyState(m_appTree, tr("No apps found in the backup"));
}

void UserProfileRestoreAppRestorePage::setupAppTree(QVBoxLayout* layout) {
    m_appTree = new QTreeWidget(this);
    m_appTree->setAccessibleName(tr("Applications"));
    // Its check boxes are its selection: rows light on hover only (sak/item_view_rows.h).
    m_appTree->setSelectionMode(QAbstractItemView::NoSelection);
    m_appTree->setHeaderLabels({tr("Application"), tr("Version"), tr("Chocolatey Package")});
    m_appTree->setAlternatingRowColors(true);
    m_appTree->setRootIsDecorated(true);
    sak::fitColumnsToContents(m_appTree->header(), kTreePackageColumn);
    m_appTree->setEnabled(false);
    connect(m_appTree,
            &QTreeWidget::itemChanged,
            this,
            &UserProfileRestoreAppRestorePage::onItemChanged);
    layout->addWidget(m_appTree);
}

void UserProfileRestoreAppRestorePage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    auto* instruction_label =
        new QLabel(tr("The backup contains a list of installed applications. "
                      "Select the ones you want to install on this machine via Chocolatey. "
                      "You can also skip this step by clicking Next."),
                   this);
    instruction_label->setWordWrap(true);
    layout->addWidget(instruction_label);

    m_statusLabel = new QLabel(this);
    layout->addWidget(m_statusLabel);

    setupAppTree(layout);

    auto* button_layout = new QHBoxLayout();
    m_selectAllButton = new QPushButton(tr("Select All"), this);
    m_selectAllButton->setEnabled(false);
    m_selectAllButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectAllButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreAppRestorePage::onSelectAll);
    button_layout->addWidget(m_selectAllButton);

    m_selectNoneButton = new QPushButton(tr("Select None"), this);
    m_selectNoneButton->setEnabled(false);
    m_selectNoneButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectNoneButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreAppRestorePage::onSelectNone);
    button_layout->addWidget(m_selectNoneButton);

    button_layout->addStretch();

    m_installButton = new QPushButton(tr("Install Selected Apps"), this);
    m_installButton->setEnabled(false);
    m_installButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    connect(m_installButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreAppRestorePage::onInstallApps,
            Qt::QueuedConnection);
    button_layout->addWidget(m_installButton);

    layout->addLayout(button_layout);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setVisible(false);
    layout->addWidget(m_progressBar);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    m_summaryLabel->setText(tr("No list of applications found in this backup"));
    layout->addWidget(m_summaryLabel);
}

void UserProfileRestoreAppRestorePage::initializePage() {
    if (!m_loaded) {
        Q_ASSERT(m_appEmptyState);
        m_appEmptyState->setLoading(tr("Reading the installed-apps list from the backup..."));
        loadApps();
        m_appEmptyState->clearLoading();
    }
}

void UserProfileRestoreAppRestorePage::cleanupPage() {
    // A Back navigation may precede a backup change on the welcome page. Drop the
    // one-time load state and the loaded app list so the next forward visit reloads
    // installed_apps.json from the CURRENT backup path -- never offering a previous
    // backup's apps for install. Skip while an install is in flight: the detached
    // task still posts progress to this page's widgets. Fail closed.
    if (m_installing) {
        QWizardPage::cleanupPage();
        return;
    }
    m_loaded = false;
    m_apps.clear();
    if (m_appTree != nullptr) {
        m_appTree->blockSignals(true);
        m_appTree->clear();
        m_appTree->blockSignals(false);
        m_appTree->setEnabled(false);
    }
    if (m_selectAllButton != nullptr) {
        m_selectAllButton->setEnabled(false);
    }
    if (m_selectNoneButton != nullptr) {
        m_selectNoneButton->setEnabled(false);
    }
    if (m_installButton != nullptr) {
        m_installButton->setEnabled(false);
    }
    QWizardPage::cleanupPage();
}

bool UserProfileRestoreAppRestorePage::isComplete() const {
    // Always complete -- app installation is optional
    return !m_installing;
}

void UserProfileRestoreAppRestorePage::loadApps() {
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_summaryLabel);
    const auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz == nullptr) {
        return;
    }

    const QString apps_file_path = wiz->backupPath() + "/installed_apps.json";
    QFile file(apps_file_path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_statusLabel->setText(tr("This backup has no list of applications to install again"));
        m_summaryLabel->setText(tr("No list of applications found in this backup"));
        return;
    }

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();

    if (!doc.isArray()) {
        m_statusLabel->setText(tr("Invalid installed_apps.json format"));
        m_summaryLabel->setText(
            tr("The backup's application list is corrupted - no apps are available to restore"));
        return;
    }

    const QJsonArray apps_array = doc.array();
    m_apps.clear();
    m_apps.reserve(apps_array.size());

    for (const auto& val : apps_array) {
        QJsonObject obj = val.toObject();
        RestoreAppInfo info;
        info.name = obj["name"].toString();
        info.version = obj["version"].toString();
        info.publisher = obj["publisher"].toString();
        info.choco_package = obj["choco_package"].toString();
        // The list is a file on the backup drive. An id Chocolatey would refuse is not an offer.
        if (!info.choco_package.isEmpty() &&
            !ChocolateyManager::validatePackageName(info.choco_package)) {
            sak::logWarning("Ignoring invalid Chocolatey id for {} in installed_apps.json",
                            info.name.toStdString());
            info.choco_package.clear();
        }
        info.category = obj["category"].toString();
        info.selected = !info.choco_package.isEmpty();
        m_apps.append(info);
    }

    m_loaded = true;

    if (m_apps.isEmpty()) {
        m_statusLabel->setText(tr("No applications found in backup"));
        m_summaryLabel->setText(tr("The backup's list of applications is empty"));
        return;
    }

    m_statusLabel->setText(tr("Found %1 in backup").arg(applicationsCount(m_apps.size())));
    m_appTree->setEnabled(true);
    m_selectAllButton->setEnabled(true);
    m_selectNoneButton->setEnabled(true);
    m_installButton->setEnabled(true);

    populateTree(m_apps);
}

/// @brief Count enabled apps in a single category for summary
static QPair<int, int> countEnabledCategoryApps(QTreeWidgetItem* category) {
    int total = 0, selected = 0;
    for (int child_index = 0; child_index < category->childCount(); ++child_index) {
        const auto* item = category->child(child_index);
        if (!(item->flags() & Qt::ItemIsEnabled)) {
            continue;
        }
        total++;
        if (item->checkState(0) == Qt::Checked) {
            selected++;
        }
    }
    return {total, selected};
}

int UserProfileRestoreAppRestorePage::populateCategoryApps(
    QTreeWidgetItem* category_item,
    const QVector<const RestoreAppInfo*>& apps,
    int& total_with_package) {
    int cat_selected = 0;
    for (const auto* app : apps) {
        auto* app_item = new QTreeWidgetItem(category_item);
        app_item->setText(0, app->name);
        app_item->setText(1, app->version);
        app_item->setText(kTreePackageColumn,
                          app->choco_package.isEmpty() ? tr("(no match)") : app->choco_package);
        app_item->setFlags(app_item->flags() | Qt::ItemIsUserCheckable);

        if (app->choco_package.isEmpty()) {
            app_item->setCheckState(0, Qt::Unchecked);
            app_item->setForeground(kTreePackageColumn, QBrush(Qt::gray));
            app_item->setFlags(app_item->flags() & ~Qt::ItemIsEnabled);
            continue;
        }

        app_item->setCheckState(0, app->selected ? Qt::Checked : Qt::Unchecked);
        total_with_package++;
        cat_selected += app->selected ? 1 : 0;
    }
    return cat_selected;
}

void UserProfileRestoreAppRestorePage::populateTree(const QVector<RestoreAppInfo>& apps) {
    Q_ASSERT(m_appTree);
    Q_ASSERT(m_summaryLabel);
    m_appTree->blockSignals(true);
    m_appTree->clear();

    // Group by category
    QMap<QString, QVector<const RestoreAppInfo*>> categories;
    for (const auto& app : apps) {
        const QString cat = app.category.isEmpty() ? tr("Other") : app.category;
        categories[cat].append(&app);
    }

    int total_selected = 0;
    int total_with_package = 0;

    for (auto it = categories.constBegin(); it != categories.constEnd(); ++it) {
        auto* category_item = new QTreeWidgetItem(m_appTree);
        category_item->setText(0, it.key());
        category_item->setFlags(category_item->flags() | Qt::ItemIsUserCheckable);

        const int cat_selected =
            populateCategoryApps(category_item, it.value(), total_with_package);
        total_selected += cat_selected;

        // Set parent check state
        if (cat_selected == 0) {
            category_item->setCheckState(0, Qt::Unchecked);
        } else if (cat_selected == it.value().size()) {
            category_item->setCheckState(0, Qt::Checked);
        } else {
            category_item->setCheckState(0, Qt::PartiallyChecked);
        }

        category_item->setExpanded(true);
    }

    m_appTree->blockSignals(false);
    m_summaryLabel->setText(tr("%1 selected for installation (%2 with a Chocolatey "
                               "package)")
                                .arg(applicationsCount(total_selected))
                                .arg(total_with_package));
}

void UserProfileRestoreAppRestorePage::onItemChanged(QTreeWidgetItem* item, int column) {
    Q_ASSERT(m_appTree);
    Q_ASSERT(m_summaryLabel);
    if (column != 0) {
        return;
    }

    m_appTree->blockSignals(true);

    if (item->childCount() > 0) {
        // Parent item -- propagate to enabled children
        const Qt::CheckState state = item->checkState(0);
        for (int i = 0; i < item->childCount(); ++i) {
            auto* child = item->child(i);
            if (!(child->flags() & Qt::ItemIsEnabled)) {
                continue;
            }
            child->setCheckState(0, state);
        }
    } else if (item->parent() != nullptr) {
        updateParentCheckState(item->parent());
    }

    m_appTree->blockSignals(false);

    // Count selected
    int total = 0;
    int selected = 0;
    for (int category_index = 0; category_index < m_appTree->topLevelItemCount();
         ++category_index) {
        auto [t, s] = countEnabledCategoryApps(m_appTree->topLevelItem(category_index));
        total += t;
        selected += s;
    }

    m_summaryLabel->setText(tr("%1 selected for installation out of %2 available")
                                .arg(applicationsCount(selected))
                                .arg(total));
}

void UserProfileRestoreAppRestorePage::updateParentCheckState(QTreeWidgetItem* parent) {
    int checked_count = 0;
    int enabled_count = 0;

    for (int i = 0; i < parent->childCount(); ++i) {
        const auto* child = parent->child(i);
        if (!(child->flags() & Qt::ItemIsEnabled)) {
            continue;
        }
        enabled_count++;
        if (child->checkState(0) == Qt::Checked) {
            checked_count++;
        }
    }

    if (enabled_count == 0 || checked_count == 0) {
        parent->setCheckState(0, Qt::Unchecked);
    } else if (checked_count == enabled_count) {
        parent->setCheckState(0, Qt::Checked);
    } else {
        parent->setCheckState(0, Qt::PartiallyChecked);
    }
}

void UserProfileRestoreAppRestorePage::onSelectAll() {
    Q_ASSERT(m_appTree);
    m_appTree->blockSignals(true);
    for (int category_index = 0; category_index < m_appTree->topLevelItemCount();
         ++category_index) {
        auto* category = m_appTree->topLevelItem(category_index);
        for (int child_index = 0; child_index < category->childCount(); ++child_index) {
            auto* child = category->child(child_index);
            if (!(child->flags() & Qt::ItemIsEnabled)) {
                continue;
            }
            child->setCheckState(0, Qt::Checked);
        }
        updateParentCheckState(category);
    }
    m_appTree->blockSignals(false);

    if (m_appTree->topLevelItemCount() > 0) {
        onItemChanged(m_appTree->topLevelItem(0), 0);
    }
}

void UserProfileRestoreAppRestorePage::onSelectNone() {
    Q_ASSERT(m_appTree);
    m_appTree->blockSignals(true);
    for (int category_index = 0; category_index < m_appTree->topLevelItemCount();
         ++category_index) {
        auto* category = m_appTree->topLevelItem(category_index);
        for (int child_index = 0; child_index < category->childCount(); ++child_index) {
            auto* child = category->child(child_index);
            if (!(child->flags() & Qt::ItemIsEnabled)) {
                continue;
            }
            child->setCheckState(0, Qt::Unchecked);
        }
        category->setCheckState(0, Qt::Unchecked);
    }
    m_appTree->blockSignals(false);

    if (m_appTree->topLevelItemCount() > 0) {
        onItemChanged(m_appTree->topLevelItem(0), 0);
    }
}

void UserProfileRestoreAppRestorePage::onInstallApps() {
    Q_ASSERT(m_installButton);
    Q_ASSERT(m_selectAllButton);
    // Collect selected apps
    const QVector<RestoreAppInfo> selected_apps = collectSelectedApps();

    if (selected_apps.isEmpty()) {
        sak::showInformationLogged(this,
                                   tr("No Apps Selected"),
                                   tr("Please select at least one application to install."));
        return;
    }

    if (!installPrerequisitesMet()) {
        return;
    }

    // Disable controls during install
    m_installing = true;
    m_installButton->setEnabled(false);
    m_selectAllButton->setEnabled(false);
    m_selectNoneButton->setEnabled(false);
    m_appTree->setEnabled(false);
    Q_EMIT completeChanged();

    m_progressBar->setVisible(true);
    m_progressBar->setRange(0, static_cast<int>(selected_apps.size()));
    m_progressBar->setValue(0);

    auto* watcher = new QFutureWatcher<QPair<int, int>>(this);
    connect(watcher, &QFutureWatcher<QPair<int, int>>::finished, this, [this, watcher] {
        const auto [installed, failed] = watcher->result();
        watcher->deleteLater();

        m_installing = false;
        m_installButton->setEnabled(true);
        m_selectAllButton->setEnabled(true);
        m_selectNoneButton->setEnabled(true);
        m_appTree->setEnabled(true);
        Q_EMIT completeChanged();

        m_statusLabel->setText(
            tr("Installation complete: %1 succeeded, %2 failed").arg(installed).arg(failed));
        m_summaryLabel->setText(
            tr("App installation finished - %1 installed, %2 failed. Click Next to "
               "continue.")
                .arg(installed)
                .arg(failed));
    });

    const QPointer<UserProfileRestoreAppRestorePage> self(this);
    watcher->setFuture(QtConcurrent::run([self, selected_apps] -> QPair<int, int> {
        // Task is page-agnostic: it captures only a QPointer and posts UI updates
        // through it, so a page destroyed mid-install cannot be dereferenced.
        return installAppsSequentially(selected_apps, self);
    }));
    // B3-15 detached-mutation decision: this is a Chocolatey install that can run for MINUTES, so
    // the wizard-page destructor deliberately does NOT waitForFinished() (that would freeze
    // teardown for the whole install). It is safe to leave running detached: the background task
    // derefs only the QPointer above (dropped once the page is gone) and the finished handler is
    // bound to a child QFutureWatcher that Qt tears down with the page, so no slot fires on a dead
    // page. The install self-completes; aborting a half-done package install would be worse than
    // letting it finish. (Short, bounded mutations -- netsh/copy/archive -- ARE joined at teardown
    // instead.)
}

bool UserProfileRestoreAppRestorePage::installPrerequisitesMet() {
    // Installers write to system locations: the same gate as App Installation.
    const auto gate = sak::showElevationGate(
        this,
        tr("Application Restore"),
        tr("Installing applications via Chocolatey requires administrator privileges."));
    if (gate != sak::ElevationGateResult::AlreadyElevated) {
        return false;
    }

    ChocolateyManager bundled_choco;
    if (!bundled_choco.initialize(bundledChocolateyRoot())) {
        sak::showWarningLogged(
            this,
            tr("Chocolatey Not Available"),
            tr("This copy of S.A.K. Utility has no bundled Chocolatey, so applications cannot be "
               "installed from here."));
        return false;
    }
    return true;
}

QVector<RestoreAppInfo> UserProfileRestoreAppRestorePage::collectSelectedApps() const {
    Q_ASSERT(m_appTree);
    QVector<RestoreAppInfo> selected_apps;
    QSet<QString> seen_packages;
    for (int category_index = 0; category_index < m_appTree->topLevelItemCount();
         ++category_index) {
        const auto* category = m_appTree->topLevelItem(category_index);
        for (int child_index = 0; child_index < category->childCount(); ++child_index) {
            const auto* app_item = category->child(child_index);
            if ((app_item->flags() & Qt::ItemIsEnabled) == 0 ||
                app_item->checkState(0) != Qt::Checked) {
                continue;
            }
            const QString package = app_item->text(kTreePackageColumn);
            if (seen_packages.contains(package.toLower())) {
                continue;
            }
            seen_packages.insert(package.toLower());
            RestoreAppInfo info;
            info.name = app_item->text(0);
            info.choco_package = package;
            selected_apps.append(info);
        }
    }
    return selected_apps;
}

QPair<int, int> UserProfileRestoreAppRestorePage::installAppsSequentially(
    const QVector<RestoreAppInfo>& apps, QPointer<UserProfileRestoreAppRestorePage> page) {
    const int total = static_cast<int>(apps.size());
    const auto choco_manager = std::make_shared<ChocolateyManager>();
    if (!choco_manager->initialize(bundledChocolateyRoot())) {
        return {0, total};
    }

    int installed = 0;
    int failed = 0;

    for (int i = 0; i < apps.size(); ++i) {
        const auto& app = apps[i];
        // Post to the page only while it is alive; the inner QPointer re-check
        // covers destruction between posting and delivery.
        if (auto* live = page.data()) {
            QMetaObject::invokeMethod(
                live,
                [page, name = app.name, index = i, total] {
                    if (page) {
                        page->m_statusLabel->setText(page->tr("Installing %1 (%2/%3)...")
                                                         .arg(name)
                                                         .arg(index + 1)
                                                         .arg(total));
                    }
                },
                Qt::QueuedConnection);
        }

        ChocolateyManager::InstallConfig config;
        config.package_name = app.choco_package;
        config.auto_confirm = true;

        const auto result = choco_manager->installPackage(config);
        if (result.success) {
            installed++;
        } else {
            failed++;
            sak::logWarning("Restore could not install {}: {}",
                            app.choco_package.toStdString(),
                            result.error_message.toStdString());
        }

        if (auto* live = page.data()) {
            QMetaObject::invokeMethod(
                live,
                [page, value = i + 1] {
                    if (page) {
                        page->m_progressBar->setValue(value);
                    }
                },
                Qt::QueuedConnection);
        }
    }

    return {installed, failed};
}

}  // namespace sak
