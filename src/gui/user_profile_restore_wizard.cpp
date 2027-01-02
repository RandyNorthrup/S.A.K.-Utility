// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/user_profile_restore_wizard.h"

#include "sak/layout_constants.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QtConcurrent>
#include <QTimer>
#include <QVBoxLayout>

#include <cstdint>

namespace sak {

namespace {

QString restoreWelcomeInfoHtml() {
    return QStringLiteral(
               "<h3>%1</h3><p>%2</p><ul><li>%3</li><li>%4</li><li>%5</li>"
               "<li>%6</li><li>%7</li></ul>")
        .arg(
            QCoreApplication::translate("UserProfileRestoreWelcomePage",
                                        "Welcome to User Profile Restore"),
            QCoreApplication::translate(
                "UserProfileRestoreWelcomePage",
                "This wizard will guide you through restoring user profile data from a backup."),
            QCoreApplication::translate(
                "UserProfileRestoreWelcomePage",
                "<b>User Mapping</b>: Map backup users to destination users"),
            QCoreApplication::translate(
                "UserProfileRestoreWelcomePage",
                "<b>Existing Files</b>: Choose how to handle files already there"),
            QCoreApplication::translate("UserProfileRestoreWelcomePage",
                                        "<b>Folder Selection</b>: Select which folders to restore"),
            QCoreApplication::translate(
                "UserProfileRestoreWelcomePage",
                "<b>App Data & Apps</b>: Restore application data and reinstall apps (optional)"),
            QCoreApplication::translate(
                "UserProfileRestoreWelcomePage",
                "<b>Wi-Fi & Network Adapters</b>: Restore Wi-Fi profiles and "
                "adapter settings (optional)"));
}
/// How long typing in the backup location has to pause before the path is checked: a path to
/// a server that is not there can take seconds to answer, and each keystroke used to ask.
constexpr int kBackupPathSettleMs = 300;
}  // namespace

/// What checking a typed backup location found, read on a worker thread.
struct BackupLocationProbe {
    enum class Kind : std::uint8_t {
        Folder,        ///< A folder: its manifest.json was read
        ManifestFile,  ///< manifest.json itself: read, and the location becomes its folder
        Invalid,       ///< Neither
    };
    QString path;
    Kind kind{Kind::Invalid};
    QString folder;
    BackupManifest manifest;
};

namespace {
BackupLocationProbe probeBackupLocation(const QString& path) {
    BackupLocationProbe probe;
    probe.path = path;
    const QFileInfo file_info(path);
    QString manifest_path;
    if (file_info.isDir()) {
        probe.kind = BackupLocationProbe::Kind::Folder;
        manifest_path = path + "/manifest.json";
    } else if (file_info.fileName() == "manifest.json") {
        probe.kind = BackupLocationProbe::Kind::ManifestFile;
        probe.folder = file_info.absolutePath();
        manifest_path = path;
    } else {
        return probe;
    }
    probe.manifest = BackupManifest::loadFromFile(manifest_path);
    return probe;
}
}  // namespace

// ============================================================================
// Page 1: Welcome and Select Backup
// ============================================================================

UserProfileRestoreWelcomePage::UserProfileRestoreWelcomePage(QWidget* parent)
    : QWizardPage(parent)
    , m_path_settle(new QTimer(this))
    , m_probe_watcher(new QFutureWatcher<BackupLocationProbe>(this)) {
    setTitle(tr("Restore User Profiles"));
    setSubTitle(tr("Select a backup to restore user profile data"));

    setupUi();

    registerField("backupPath*", m_backupPathEdit);

    m_path_settle->setSingleShot(true);
    m_path_settle->setInterval(kBackupPathSettleMs);
    connect(m_path_settle, &QTimer::timeout, this, &UserProfileRestoreWelcomePage::checkBackupPath);
    connect(m_probe_watcher,
            &QFutureWatcherBase::finished,
            this,
            &UserProfileRestoreWelcomePage::onBackupPathChecked);
}

UserProfileRestoreWelcomePage::~UserProfileRestoreWelcomePage() {
    // A check in flight holds only its copy of the path; it is not waited for.
    m_probe_watcher->disconnect(this);
}

bool UserProfileRestoreWelcomePage::isComplete() const {
    // Next waits for the location being checked, so the later pages never see a half-read backup.
    return !m_checking_path && QWizardPage::isComplete();
}

void UserProfileRestoreWelcomePage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    m_infoLabel = new QLabel(restoreWelcomeInfoHtml(), this);
    m_infoLabel->setWordWrap(true);
    m_infoLabel->setTextFormat(Qt::RichText);
    layout->addWidget(m_infoLabel);

    layout->addSpacing(sak::ui::kMarginXLarge);

    auto* select_group = new QWidget(this);
    auto* select_layout = new QHBoxLayout(select_group);
    select_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* backup_label = new QLabel(tr("Backup Location:"), select_group);
    m_backupPathEdit = new QLineEdit(select_group);
    m_backupPathEdit->setAccessibleName(tr("Backup location"));
    m_backupPathEdit->setPlaceholderText(tr("Select backup directory or manifest.json file..."));

    m_browseButton = new QPushButton(tr("Browse..."), select_group);
    m_browseButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);  // Next is the page's blue one

    select_layout->addWidget(backup_label);
    select_layout->addWidget(m_backupPathEdit, 1);
    select_layout->addWidget(m_browseButton);

    layout->addWidget(select_group);

    m_manifestInfoLabel = new QLabel(this);
    m_manifestInfoLabel->setWordWrap(true);
    m_manifestInfoLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgSurface,
                                                               sak::ui::kColorTextBody,
                                                               sak::ui::kCssPaddingXXLargePx,
                                                               sak::ui::kCssRadiusXLargePx));
    m_manifestInfoLabel->hide();
    layout->addWidget(m_manifestInfoLabel);

    layout->addStretch(1);

    connect(m_browseButton,
            &QPushButton::clicked,
            this,
            &UserProfileRestoreWelcomePage::onBrowseBackup,
            Qt::QueuedConnection);
    connect(m_backupPathEdit,
            &QLineEdit::textChanged,
            this,
            &UserProfileRestoreWelcomePage::onBackupPathChanged);

    Q_ASSERT(m_infoLabel);
}

void UserProfileRestoreWelcomePage::onBrowseBackup() {
    Q_ASSERT(m_backupPathEdit);
    const QString path = QFileDialog::getExistingDirectory(this,
                                                           tr("Select Backup Directory"),
                                                           QDir::homePath(),
                                                           QFileDialog::ShowDirsOnly |
                                                               QFileDialog::DontResolveSymlinks);

    if (!path.isEmpty()) {
        m_backupPathEdit->setText(path);
    }
}

void UserProfileRestoreWelcomePage::clearStoredBackup() {
    // Drop any backup/manifest previously stored in the wizard. A path that is empty,
    // invalid, or fails to load must not leave a stale valid manifest from an earlier
    // selection behind for the later pages to restore.
    if (auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard())) {
        wiz->setBackupPath(QString());
        wiz->setManifest(BackupManifest{});
    }
}

void UserProfileRestoreWelcomePage::onBackupPathChanged() {
    Q_ASSERT(m_backupPathEdit);
    Q_ASSERT(m_manifestInfoLabel);
    clearStoredBackup();
    if (m_backupPathEdit->text().isEmpty()) {
        m_path_settle->stop();
        m_checking_path = false;
        m_manifestInfoLabel->hide();
        Q_EMIT completeChanged();
        return;
    }
    // The location is checked once typing pauses, on a worker thread: on a path to a server
    // that is not there, each check can take seconds.
    m_checking_path = true;
    m_manifestInfoLabel->setText(tr("Checking the backup location..."));
    m_manifestInfoLabel->show();
    m_path_settle->start();
    Q_EMIT completeChanged();
}

void UserProfileRestoreWelcomePage::checkBackupPath() {
    const QString path = m_backupPathEdit->text();
    m_probe_watcher->setFuture(QtConcurrent::run(&probeBackupLocation, path));
}

void UserProfileRestoreWelcomePage::onBackupPathChecked() {
    const BackupLocationProbe probe = m_probe_watcher->result();
    if (probe.path != m_backupPathEdit->text() || m_path_settle->isActive()) {
        return;  // The location changed while it was checked; its own check follows.
    }
    m_checking_path = false;
    if (probe.kind == BackupLocationProbe::Kind::Invalid) {
        m_manifestInfoLabel->setText(
            tr("[X] Invalid backup path. Please select a backup directory "
               "or manifest.json file."));
        Q_EMIT completeChanged();
        return;
    }
    if (probe.kind == BackupLocationProbe::Kind::ManifestFile) {
        // The location is the backup's folder; this check already read its manifest.
        const QSignalBlocker blocker(m_backupPathEdit);
        m_backupPathEdit->setText(probe.folder);
    }
    if (probe.manifest.version.isEmpty()) {
        m_manifestInfoLabel->setText(
            tr("[X] Failed to load backup manifest. The backup may be "
               "corrupted."));
        Q_EMIT completeChanged();
        return;
    }
    showLoadedManifest(probe.manifest);
}

void UserProfileRestoreWelcomePage::showLoadedManifest(const BackupManifest& manifest) {
    // version/source_machine are read straight out of the selected backup's manifest.json, which
    // anyone who can hand the technician a .sakbackup controls. This label is explicitly
    // Qt::RichText (setupUi), so both must be escaped before they enter the template.
    const QString info = QString(
                             "<b>Valid Backup Found</b><br>"
                             "<b>Version:</b> %1<br>"
                             "<b>Created:</b> %2<br>"
                             "<b>Source Machine:</b> %3<br>"
                             "<b>Users:</b> %4<br>"
                             "<b>Total Size:</b> %5")
                             .arg(manifest.version.toHtmlEscaped(),
                                  manifest.created.toString("yyyy-MM-dd hh:mm:ss"),
                                  manifest.source_machine.toHtmlEscaped(),
                                  QString::number(manifest.users.size()),
                                  sak::formatBytes(manifest.total_backup_size_bytes));

    m_manifestInfoLabel->setText(info);
    m_manifestInfoLabel->show();

    // Store manifest in wizard
    auto* wiz = qobject_cast<UserProfileRestoreWizard*>(wizard());
    if (wiz != nullptr) {
        wiz->setBackupPath(m_backupPathEdit->text());
        wiz->setManifest(manifest);
    }

    Q_EMIT completeChanged();
}

// ============================================================================
// Main Wizard
// ============================================================================

UserProfileRestoreWizard::UserProfileRestoreWizard(QWidget* parent)
    : QWizard(parent)
    , m_conflictResolution(ConflictResolution::RenameWithSuffix)
    , m_permissionMode(PermissionMode::StripAll)
    , m_verifyFiles(true)
    , m_createBackup(false) {
    setWindowTitle(tr("Restore User Profiles"));
    useAppWizardStyle(this);
    // Plain "Back" and "Next", with no arrows (owner ruling 2026-11-20); Qt's own read "< Back" and
    // "Next >".
    setButtonText(QWizard::BackButton, tr("Back"));
    setButtonText(QWizard::NextButton, tr("Next"));
    setOption(QWizard::HaveHelpButton, false);
    setOption(QWizard::NoBackButtonOnStartPage, true);
    setOption(QWizard::NoCancelButton, false);

    // Add pages
    addPage(new UserProfileRestoreWelcomePage(this));
    addPage(new UserProfileRestoreUserMappingPage(this));
    addPage(new UserProfileRestoreFolderSelectionPage(this));
    addPage(new UserProfileRestoreAppDataPage(this));
    addPage(new UserProfileRestoreAppRestorePage(this));
    addPage(new UserProfileRestoreNetworksPage(this));
    addPage(new UserProfileRestoreEthernetPage(this));
    addPage(new UserProfileRestorePermissionSettingsPage(this));
    addPage(new UserProfileRestoreExecutePage(this));

    resize(sak::kWizardLargeWidth, sak::kWizardLargeHeight);
}

}  // namespace sak
