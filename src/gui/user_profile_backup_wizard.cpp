// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/user_profile_backup_wizard.h"

#include "sak/busy_feedback.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMessageBox>
#include <QPromise>
#include <QtConcurrent>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace sak {

namespace {
// permissionMode combo index (built in enum order) that maps to AssignToDestination.
constexpr int kPermissionModeIndexAssignToDestination = 2;

enum UserProfileColumn {
    UserProfileColSelect = 0,
    UserProfileColUsername,
    UserProfileColPath,
    UserProfileColEstimatedSize,
    UserProfileColCount,
};

/// Scans this PC's accounts and sizes their profiles on a pool thread. Reports each account as it
/// is done (progress value: accounts found, text: the last name) and stops when cancelled. Holds
/// nothing of the page.
void scanUsersInBackground(QPromise<UserScanResult>& promise) {
    WindowsUserScanner scanner;
    scanner.setCancelCheck([&promise] { return promise.isCanceled(); });
    QObject::connect(&scanner, &WindowsUserScanner::userFound, [&promise](const QString& name) {
        promise.setProgressValueAndText(promise.future().progressValue() + 1, name);
    });
    UserScanResult result;
    result.users = scanner.scanUsers(result.query_ok);
    promise.addResult(std::move(result));
}
}  // namespace

// ============================================================================
// UserProfileBackupWizard
// ============================================================================

UserProfileBackupWizard::UserProfileBackupWizard(QWidget* parent) : QWizard(parent) {
    setWindowTitle(tr("User Profile Backup Wizard"));
    useAppWizardStyle(this);
    // Plain "Back" and "Next", with no arrows (owner ruling 2026-11-20); Qt's own read "< Back" and
    // "Next >".
    setButtonText(QWizard::BackButton, tr("Back"));
    setButtonText(QWizard::NextButton, tr("Next"));
    setOption(QWizard::HaveHelpButton, false);
    setOption(QWizard::NoBackButtonOnStartPage, true);
    setOption(QWizard::NoBackButtonOnLastPage, true);

    // Initialize smart filter with defaults
    m_smartFilter.initializeDefaults();

    // Add pages
    setPage(Page_Welcome, new UserProfileBackupWelcomePage(this));
    setPage(Page_SelectUsers, new UserProfileBackupSelectUsersPage(m_scannedUsers, this));
    setPage(Page_CustomizeData, new UserProfileBackupCustomizeDataPage(m_scannedUsers, this));
    setPage(Page_InstalledApps, new UserProfileBackupInstalledAppsPage(this));
    setPage(Page_AppData, new UserProfileBackupAppDataPage(m_scannedUsers, this));
    setPage(Page_SmartFilters, new UserProfileBackupSmartFiltersPage(m_smartFilter, this));
    setPage(Page_KnownNetworks, new UserProfileBackupKnownNetworksPage(this));
    setPage(Page_EthernetSettings, new UserProfileBackupEthernetSettingsPage(this));
    setPage(Page_BackupSettings, new UserProfileBackupSettingsPage(m_manifest, this));
    // Registered now, not when Backup Settings is accepted: QWizard shows Finish on a page with no
    // page after it, and Finish closes the wizard, so a page added only then was never reached.
    // Backup Settings hands it the users and the screened destination when it is accepted.
    setPage(Page_Execute, new UserProfileBackupExecutePage(m_manifest, {}, QString(), this));

    // Set initial page
    setStartId(Page_Welcome);

    // Resize to comfortable size
    resize(sak::kWizardWidth, sak::kWizardHeight);
}

UserProfileBackupWizard::~UserProfileBackupWizard() = default;

PermissionMode UserProfileBackupWizard::getPermissionMode() const {
    // The settings-page combo is built in enum order; map its index explicitly so
    // an unset or out-of-range field falls back to the safest mode (StripAll).
    switch (field("permissionMode").toInt()) {
    case 1:
        return PermissionMode::PreserveOriginal;
    case kPermissionModeIndexAssignToDestination:
        return PermissionMode::AssignToDestination;
    default:
        return PermissionMode::StripAll;
    }
}

void UserProfileBackupWizard::initializePage(int id) {
    // A page's own initializePage may turn this into Skip. Starting from Next here is what stops
    // one page's Skip carrying over onto the next page, which has nothing to skip.
    setButtonText(QWizard::NextButton, tr("Next"));
    QWizard::initializePage(id);
}

bool UserProfileBackupWizard::verifyAfterBackup() const {
    const auto* settings =
        qobject_cast<const UserProfileBackupSettingsPage*>(page(Page_BackupSettings));
    return settings != nullptr && settings->verifyEnabled();
}

BackupCodecOptions UserProfileBackupWizard::getCodecOptions() const {
    BackupCodecOptions options;
    const auto* settings =
        qobject_cast<const UserProfileBackupSettingsPage*>(page(Page_BackupSettings));
    if (settings == nullptr) {
        // Pass-through: a missing page must mean a verbatim copy, never a claim of
        // protection the run would not deliver.
        return options;
    }
    options.compress = settings->compressionEnabled();
    options.compression_level = settings->compressionLevel();
    options.encrypt = settings->encryptionEnabled();
    options.password = settings->encryptionPassword();
    return options;
}

// ============================================================================
// UserProfileBackupWelcomePage
// ============================================================================

UserProfileBackupWelcomePage::UserProfileBackupWelcomePage(QWidget* parent) : QWizardPage(parent) {
    setTitle(tr("Welcome to User Profile Backup"));
    setSubTitle(tr("This wizard will guide you through backing up Windows user profiles"));

    setupUi();
}

void UserProfileBackupWelcomePage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    // Welcome message
    auto* welcome_label = new QLabel(this);
    welcome_label->setWordWrap(true);
    welcome_label->setText(tr(
        "<h3>What This Wizard Does</h3>"
        "<p>This wizard will help you create a complete backup of Windows user profiles, "
        "including:</p>"
        "<ul>"
        "<li><b>Documents, Desktop, Pictures, Downloads</b> - User data folders</li>"
        "<li><b>Application Data</b> - Browser profiles with their bookmarks, Outlook email "
        "signatures, and settings from other programs</li>"
        "<li><b>Installed Applications</b> - Scan and record installed software for reinstallation "
        "on a new machine</li>"
        "<li><b>Custom Folders</b> - Add any additional folders you need</li>"
        "</ul>"

        "<h3>Smart Filtering</h3>"
        "<p>The wizard automatically excludes dangerous files that can corrupt profiles:</p>"
        "<ul>"
        "<li>Registry hives (NTUSER.DAT, UsrClass.dat)</li>"
        "<li>Lock files and cache directories</li>"
        "<li>Temporary files and system folders</li>"
        "</ul>"

        "<h3>Application Backup</h3>"
        "<p>Optionally scan the system for installed applications and record them in the backup. "
        "During restoration, matched applications can be automatically reinstalled via "
        "Chocolatey.</p>"

        "<h3>Safe Restoration</h3>"
        "<p>Backups include metadata for intelligent restoration:</p>"
        "<ul>"
        "<li>User mapping (source user \u2192 destination user)</li>"
        "<li>Permission handling (strip ACLs to prevent conflicts)</li>"
        "<li>Conflict resolution (skip, rename, keep newer/larger)</li>"
        "<li>Multi-user merge capability</li>"
        "</ul>"

        "<p><b>Click Next to begin scanning for Windows user accounts.</b></p>"));

    layout->addWidget(welcome_label);
    layout->addStretch();
}

// ============================================================================
// UserProfileBackupSelectUsersPage
// ============================================================================

UserProfileBackupSelectUsersPage::UserProfileBackupSelectUsersPage(QVector<UserProfile>& users,
                                                                   QWidget* parent)
    : QWizardPage(parent)
    , m_users(users)
    , m_scan_watcher(new QFutureWatcher<UserScanResult>(this)) {
    setTitle(tr("Select Users to Back Up"));
    setSubTitle(tr("Scan and select which user profiles to include in the backup"));

    setupUi();

    connect(m_scan_watcher,
            &QFutureWatcherBase::finished,
            this,
            &UserProfileBackupSelectUsersPage::onScanFinished);
    connect(m_scan_watcher,
            &QFutureWatcherBase::progressTextChanged,
            this,
            &UserProfileBackupSelectUsersPage::onUserScanned);
    connect(m_scan_strip, &BusyStrip::stopRequested, m_scan_watcher, &QFutureWatcherBase::cancel);
}

UserProfileBackupSelectUsersPage::~UserProfileBackupSelectUsersPage() {
    // Ask a scan in flight to stop and return without waiting: the scan holds nothing of the
    // page, and the watcher goes with it, so no result arrives after.
    m_scan_watcher->disconnect(this);
    m_scan_watcher->cancel();
}

void UserProfileBackupSelectUsersPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);
    auto* instruction_label = new QLabel(
        tr("Click <b>Scan Users</b> to detect all Windows user accounts on this computer. "
           "Then select the users to back up."),
        this);
    instruction_label->setWordWrap(true);
    layout->addWidget(instruction_label);

    setupScanControls(layout);
    setupUserTable(layout);
    setupSelectionControls(layout);

    // Summary
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    layout->addWidget(m_summaryLabel);
    updateSummary();
}

void UserProfileBackupSelectUsersPage::setupScanControls(QVBoxLayout* layout) {
    auto* scan_layout = new QHBoxLayout();
    m_scanButton = new QPushButton(tr("Scan Users"), this);
    m_scanButton->setIcon(QIcon::fromTheme("view-refresh"));
    m_scanButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_scanButton,
            &QPushButton::clicked,
            this,
            &UserProfileBackupSelectUsersPage::onScanUsers,
            Qt::QueuedConnection);
    scan_layout->addWidget(m_scanButton);

    // Says what the scan is doing, with a count and Stop, then what it found.
    m_scan_strip = new BusyStrip(this);
    m_scan_strip->finish(tr("Click Scan Users to begin"));
    scan_layout->addWidget(m_scan_strip, 1);
    layout->addLayout(scan_layout);
}

void UserProfileBackupSelectUsersPage::setupUserTable(QVBoxLayout* layout) {
    m_userTable = new QTableWidget(0, UserProfileColCount, this);
    m_userTable->setAccessibleName(tr("Users to back up"));
    m_userTable->setHorizontalHeaderLabels(
        {tr("Select"), tr("Username"), tr("Profile Path"), tr("Est. Size")});
    // Every column the user's to resize, contents whole; the profile path takes the room.
    sak::fitColumnsToContents(m_userTable->horizontalHeader(), UserProfileColPath);
    m_userTable->verticalHeader()->setVisible(false);
    m_userTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_userTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_userTable->setEnabled(false);
    connect(m_userTable,
            &QTableWidget::itemChanged,
            this,
            &UserProfileBackupSelectUsersPage::updateSummary);
    layout->addWidget(m_userTable);
}

void UserProfileBackupSelectUsersPage::setupSelectionControls(QVBoxLayout* layout) {
    auto* button_layout = new QHBoxLayout();
    m_selectAllButton = new QPushButton(tr("Select All"), this);
    m_selectAllButton->setEnabled(false);
    m_selectAllButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectAllButton,
            &QPushButton::clicked,
            this,
            &UserProfileBackupSelectUsersPage::onSelectAll);
    button_layout->addWidget(m_selectAllButton);

    m_selectNoneButton = new QPushButton(tr("Select None"), this);
    m_selectNoneButton->setEnabled(false);
    m_selectNoneButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_selectNoneButton,
            &QPushButton::clicked,
            this,
            &UserProfileBackupSelectUsersPage::onSelectNone);
    button_layout->addWidget(m_selectNoneButton);
    button_layout->addStretch();
    layout->addLayout(button_layout);
}

void UserProfileBackupSelectUsersPage::initializePage() {
    // Don't auto-scan -- let the user click Scan Users when ready
}

bool UserProfileBackupSelectUsersPage::isComplete() const {
    // At least one user must be selected
    return std::ranges::any_of(m_users, [](const auto& user) { return user.is_selected; });
}

void UserProfileBackupSelectUsersPage::onScanUsers() {
    Q_ASSERT(m_scanButton);
    Q_ASSERT(m_scan_strip);
    if (m_scan_watcher->isRunning()) {
        return;  // A scan is already in flight; ignore re-entry.
    }
    // Everything the person sees changes before the scan starts, so the click answers at once;
    // the scan itself sizes every profile and runs on a worker thread.
    sak::setButtonBusy(m_scanButton, tr("Scanning..."));
    m_selectAllButton->setEnabled(false);
    m_selectNoneButton->setEnabled(false);
    m_userTable->setEnabled(false);
    m_userTable->setRowCount(0);
    m_users.clear();
    updateSummary();
    Q_EMIT completeChanged();
    m_scan_strip->start(tr("Reading the user accounts on this PC and sizing their folders..."),
                        tr("Stop"));
    m_scan_watcher->setFuture(QtConcurrent::run(&scanUsersInBackground));
}

void UserProfileBackupSelectUsersPage::onScanFinished() {
    sak::setButtonIdle(m_scanButton);
    if (m_scan_watcher->isCanceled() || m_scan_watcher->future().resultCount() == 0) {
        m_scan_strip->finish(
            tr("Scan stopped. No users are listed; click Scan Users to scan again."));
        return;
    }
    const UserScanResult result = m_scan_watcher->result();
    if (!result.query_ok) {
        // A failed scan is not an empty PC.
        m_scan_strip->fail(
            tr("Could not read this PC's user accounts. The log has the Windows "
               "error; S.A.K. may need to run as administrator."));
        return;
    }
    m_users = result.users;

    // Process results
    m_scanned = true;
    m_selectAllButton->setEnabled(true);
    m_selectNoneButton->setEnabled(true);
    m_userTable->setEnabled(true);

    if (m_users.isEmpty()) {
        m_scan_strip->finish(tr("No user accounts found"));
        sak::logWarning("No Windows user accounts detected during backup scan");
        sak::showWarningLogged(
            this,
            tr("No Users"),
            tr("No Windows user accounts were detected. Make sure you have permission to scan "
               "users."));
        return;
    }

    m_scan_strip->finish(
        tr("Found %1").arg(countOf(m_users.size(), tr("user account"), tr("user accounts"))));
    populateTable();
    updateSummary();
    Q_EMIT completeChanged();
}

void UserProfileBackupSelectUsersPage::onUserScanned(const QString& username) {
    m_scan_strip->setText(
        tr("Reading the user accounts on this PC: %1 so far, last %2")
            .arg(countOf(m_scan_watcher->progressValue(), tr("account"), tr("accounts")),
                 username));
}

void UserProfileBackupSelectUsersPage::populateTable() {
    Q_ASSERT(m_userTable);
    m_userTable->blockSignals(true);
    m_userTable->setRowCount(static_cast<int>(m_users.size()));

    for (int i = 0; i < m_users.size(); ++i) {
        auto& user = m_users[i];

        // Checkbox
        auto* check_item = new QTableWidgetItem();
        check_item->setCheckState(user.is_selected ? Qt::Checked : Qt::Unchecked);
        check_item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        m_userTable->setItem(i, UserProfileColSelect, check_item);

        // Username (mark current user)
        QString username = user.username;
        if (user.is_current_user) {
            username += tr(" (Current)");
        }
        auto* name_item = new QTableWidgetItem(username);
        m_userTable->setItem(i, UserProfileColUsername, name_item);

        // Profile path
        auto* path_item = new QTableWidgetItem(user.profile_path);
        m_userTable->setItem(i, UserProfileColPath, path_item);

        // Size estimate
        QString size_text = tr("Calculating...");
        if (user.total_size_estimated > 0) {
            size_text = sak::formatBytes(user.total_size_estimated);
        }
        auto* size_item = new QTableWidgetItem(size_text);
        size_item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_userTable->setItem(i, UserProfileColEstimatedSize, size_item);
    }

    m_userTable->blockSignals(false);
}

void UserProfileBackupSelectUsersPage::onSelectAll() {
    m_userTable->blockSignals(true);
    for (int i = 0; i < m_userTable->rowCount(); ++i) {
        m_userTable->item(i, 0)->setCheckState(Qt::Checked);
        m_users[i].is_selected = true;
    }
    m_userTable->blockSignals(false);
    updateSummary();
    Q_EMIT completeChanged();
}

void UserProfileBackupSelectUsersPage::onSelectNone() {
    m_userTable->blockSignals(true);
    for (int i = 0; i < m_userTable->rowCount(); ++i) {
        m_userTable->item(i, 0)->setCheckState(Qt::Unchecked);
        m_users[i].is_selected = false;
    }
    m_userTable->blockSignals(false);
    updateSummary();
    Q_EMIT completeChanged();
}

void UserProfileBackupSelectUsersPage::updateSummary() {
    Q_ASSERT(m_userTable);
    Q_ASSERT(m_summaryLabel);
    // Update is_selected state from checkboxes
    for (int i = 0; i < m_userTable->rowCount(); ++i) {
        m_users[i].is_selected = (m_userTable->item(i, 0)->checkState() == Qt::Checked);
    }

    // Count selected users and total size
    int selected_count = 0;
    qint64 total_size_bytes = 0;
    for (const auto& user : m_users) {
        if (user.is_selected) {
            selected_count++;
            total_size_bytes += user.total_size_estimated;
        }
    }

    if (selected_count == 0) {
        m_summaryLabel->setText(tr("No users selected"));
    } else {
        m_summaryLabel->setText(tr("%1 selected | Estimated total size: %2")
                                    .arg(countOf(selected_count, tr("user"), tr("users")),
                                         sak::formatBytes(total_size_bytes)));
    }

    // Notify wizard that completion state may have changed
    Q_EMIT completeChanged();
}

}  // namespace sak
