// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/offline_profile_source_page.h"

#include "sak/elevation_manager.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/style_constants.h"
#include "sak/user_profile_backup_wizard.h"
#include "sak/widget_helpers.h"

#include <QAbstractItemView>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QRadioButton>
#include <QtConcurrent/QtConcurrentRun>
#include <QVBoxLayout>
#include <QWizard>

#include <algorithm>
#include <memory>

namespace sak {

namespace {

/// @brief Runs @p work on the thread pool and hands its result to @p done on @p owner's thread.
///        Scans, hive reads, mounts and unlocks take seconds to minutes (the elevated helper
///        allows 120 s), so none of them may run on the GUI thread. The watcher is owned by
///        @p owner, so @p done never runs after the page is gone; the work holds only copies.
template <typename T, typename Done>
void runOffGuiThread(QObject* owner, std::function<T()> work, Done done) {
    auto* watcher = new QFutureWatcher<T>(owner);
    QObject::connect(
        watcher, &QFutureWatcher<T>::finished, owner, [watcher, done = std::move(done)]() mutable {
            done(watcher->result());
            watcher->deleteLater();
        });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}

// Column layouts and the one sentinel number this page needs, named rather than inline.
enum VolumeColumn {
    VolumeColName = 0,
    VolumeColComputer,
    VolumeColStatus,
    VolumeColCount,
};

enum ProfileColumn {
    ProfileColSelect = 0,
    ProfileColFolder,
    ProfileColPath,
    ProfileColSize,
    ProfileColNote,
    ProfileColCount,
};

constexpr qint64 kUnknownSizeSentinel = -1;

/// @brief The volume row's third column: a count, or WHY there is none. An unreadable volume
///        says why it could not be read and never reads "0 profiles" -- an empty success is the
///        failure the whole offline seam exists to prevent.
QString volumeStatusText(const OfflineVolumeSource& source) {
    if (!source.readable) {
        return source.unread_reason.isEmpty() ? QObject::tr("Could not be read")
                                              : source.unread_reason;
    }
    if (!source.windows_found) {
        return QObject::tr("No Windows installation found");
    }
    const int rescuable = static_cast<int>(std::ranges::count_if(
        source.profiles, [](const OfflineProfileEntry& entry) { return entry.included; }));
    return QObject::tr("%1 of %2 folders rescuable").arg(rescuable).arg(source.profiles.size());
}

/// @brief The size column. A walk that hit its cap says Unknown rather than printing a number
///        that looks exact; a genuinely empty profile says Empty rather than 0 bytes.
QString profileSizeText(qint64 estimated_bytes) {
    if (estimated_bytes == kUnknownSizeSentinel) {
        return QObject::tr("Unknown");
    }
    if (estimated_bytes == 0) {
        return QObject::tr("Empty");
    }
    return formatBytes(estimated_bytes);
}

/// @brief The default recovery-key prompt: the dialog, modal to the page that asked.
std::optional<QString> promptForKey(const QString& volume_display_name, QWidget* parent) {
    BitLockerRecoveryKeyDialog dialog(volume_display_name, parent);
    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }
    return dialog.recoveryKey();
}

}  // namespace

// ============================================================================
// UserProfileBackupSourcePage
// ============================================================================

UserProfileBackupSourcePage::UserProfileBackupSourcePage(QWidget* parent) : QWizardPage(parent) {
    setTitle(tr("Choose the Windows Installation to Back Up"));
    setSubTitle(tr("This computer, or another Windows installation on a disk attached to it"));

    setupUi();
}

void UserProfileBackupSourcePage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    auto* instruction = new QLabel(
        tr("<h3>What do you want to back up?</h3>"
           "<ul>"
           "<li><b>This PC</b> - the Windows accounts on the computer running S.A.K. Utility. "
           "This is the normal backup.</li>"
           "<li><b>Another Windows installation</b> - the profiles on a disk from a computer "
           "that is not running: a drive from a dead PC, or a second installation on this "
           "machine. S.A.K. reads that disk as data; it does not start the Windows on it.</li>"
           "</ul>"
           "<p>Rescuing another installation needs S.A.K. Utility running as administrator, "
           "and gives files and settings only: a registry hive is never copied from a machine "
           "that is not running.</p>"),
        this);
    instruction->setWordWrap(true);
    layout->addWidget(instruction);

    m_thisPcRadio = new QRadioButton(tr("This PC"), this);
    m_thisPcRadio->setAccessibleName(tr("Back up this PC"));
    m_thisPcRadio->setChecked(true);  // today's behavior stays the default
    layout->addWidget(m_thisPcRadio);

    m_otherRadio = new QRadioButton(tr("Another Windows installation"), this);
    m_otherRadio->setAccessibleName(tr("Back up another Windows installation on an attached disk"));
    layout->addWidget(m_otherRadio);

    auto* note = new QLabel(
        tr("A BitLocker-encrypted disk can be unlocked on the next page with its recovery key. "
           "The key is used once and never stored."),
        this);
    note->setWordWrap(true);
    note->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    layout->addWidget(note);

    layout->addStretch();

    // The radios decide where Next goes, so a change re-runs the page's completeness.
    connect(m_thisPcRadio, &QRadioButton::toggled, this, [this]() { Q_EMIT completeChanged(); });
    connect(m_otherRadio, &QRadioButton::toggled, this, [this]() { Q_EMIT completeChanged(); });
}

UserProfileBackupSourcePage::Source UserProfileBackupSourcePage::selectedSource() const {
    return (m_otherRadio != nullptr && m_otherRadio->isChecked()) ? SourceOtherWindows
                                                                  : SourceThisPc;
}

void UserProfileBackupSourcePage::setSourceSelected(Source source) {
    Q_ASSERT(m_thisPcRadio != nullptr);
    Q_ASSERT(m_otherRadio != nullptr);
    m_otherRadio->setChecked(source == SourceOtherWindows);
    m_thisPcRadio->setChecked(source == SourceThisPc);
    Q_EMIT completeChanged();
}

int UserProfileBackupSourcePage::nextId() const {
    const auto* wiz = qobject_cast<const UserProfileBackupWizard*>(wizard());
    if (wiz == nullptr) {
        return -1;  // Without its wizard there is nowhere to route; finish rather than guess.
    }
    return selectedSource() == SourceOtherWindows ? UserProfileBackupWizard::Page_OfflineProfiles
                                                  : UserProfileBackupWizard::Page_SelectUsers;
}

// ============================================================================
// BitLockerRecoveryKeyDialog
// ============================================================================

QString BitLockerRecoveryKeyDialog::keyProblem(const QString& typed) {
    const auto normalized = OfflineProfileSource::normalizeRecoveryKey(typed);
    return normalized ? QString() : normalized.error();
}

BitLockerRecoveryKeyDialog::BitLockerRecoveryKeyDialog(const QString& volume_display_name,
                                                       QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Unlock Encrypted Drive"));
    auto* layout = new QVBoxLayout(this);

    auto* explanation = new QLabel(
        tr("<p>Enter the BitLocker recovery key for <b>%1</b>.</p>"
           "<p>The key is 48 digits, shown in 8 groups of 6 when the disk was encrypted. S.A.K. "
           "uses it once to unlock the drive, never stores it, and never writes it to the "
           "log.</p>")
            .arg(volume_display_name.toHtmlEscaped()),
        this);
    explanation->setWordWrap(true);
    layout->addWidget(explanation);

    m_keyEdit = new QLineEdit(this);
    m_keyEdit->setEchoMode(QLineEdit::Password);
    m_keyEdit->setAccessibleName(tr("BitLocker recovery key"));
    m_keyEdit->setPlaceholderText(tr("6 digits, 8 groups"));
    layout->addWidget(m_keyEdit);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("bitlockerKeyError"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setTextFormat(Qt::PlainText);
    m_errorLabel->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorError));
    layout->addWidget(m_errorLabel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &BitLockerRecoveryKeyDialog::onAccept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void BitLockerRecoveryKeyDialog::onAccept() {
    Q_ASSERT(m_keyEdit);
    Q_ASSERT(m_errorLabel);
    const QString typed = m_keyEdit->text();
    const QString problem = keyProblem(typed);
    if (!problem.isEmpty()) {
        // Said on the spot so a key of the wrong shape never reaches the elevation helper, and
        // the reason never repeats the digits that were typed.
        m_errorLabel->setText(problem);
        m_keyEdit->setFocus();
        return;
    }
    m_key = typed;
    accept();
}

// ============================================================================
// UserProfileBackupOfflineProfilesPage
// ============================================================================

UserProfileBackupOfflineProfilesPage::UserProfileBackupOfflineProfilesPage(
    QVector<UserProfile>& users, QWidget* parent)
    : QWizardPage(parent)
    , m_users(users)
    , m_scan_stopped(std::make_shared<std::atomic_bool>(false))
    , m_scanner([](bool elevated, const OfflineScanCancel& cancelled) {
        return OfflineProfileSource::discover(elevated, cancelled);
    })
    , m_rescan([](const QString& volume_name, bool elevated) {
        return OfflineProfileSource::discoverVolume(volume_name, elevated);
    })
    , m_preparer([](const QString& wanted) {
        return OfflineProfileSource::prepareVolume(wanted,
                                                   QStringLiteral("profile rescue"),
                                                   ElevationManager::isElevated());
    })
    , m_unlock([](const QString& volume_name, const QString& typed_key) {
        return OfflineProfileSource::unlockEncryptedVolume(
            volume_name, typed_key, OfflineProfileSource::sessionScriptRunner());
    })
    , m_keyPrompt(promptForKey)
    , m_elevated([] { return ElevationManager::isElevated(); }) {
    setTitle(tr("Profiles on Another Windows Installation"));
    setSubTitle(tr("S.A.K. reads that disk as data; it does not start the Windows on it"));

    setupUi();
}

UserProfileBackupOfflineProfilesPage::~UserProfileBackupOfflineProfilesPage() {
    // Work already off the GUI thread keeps only copies, so it can outlive this widget until its
    // next check. Telling it to stop is what keeps a closed wizard from reading a dying disk for
    // another 250,000 files per profile.
    m_scan_stopped->store(true);
}

void UserProfileBackupOfflineProfilesPage::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* layout = new QVBoxLayout(this);

    m_statusLabel = new QLabel(tr("Click Rescan to look for other Windows installations."), this);
    m_statusLabel->setWordWrap(true);
    // Volume labels and Windows' own messages reach this label; it never reads them as markup.
    m_statusLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(m_statusLabel);

    auto* controls = new QHBoxLayout();
    m_scanButton = new QPushButton(tr("Rescan"), this);
    m_scanButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    connect(m_scanButton,
            &QPushButton::clicked,
            this,
            &UserProfileBackupOfflineProfilesPage::onScanClicked);
    controls->addWidget(m_scanButton);

    // Only while a scan walks a disk. It says "Stop" and the status line says what stopping
    // leaves behind (nothing changed on the disk); a press never refuses the technician's disk.
    m_stopButton = new QPushButton(tr("Stop"), this);
    m_stopButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    m_stopButton->setAccessibleName(tr("Stop scanning the attached disks"));
    m_stopButton->setVisible(false);
    connect(m_stopButton,
            &QPushButton::clicked,
            this,
            &UserProfileBackupOfflineProfilesPage::onStopClicked);
    controls->addWidget(m_stopButton);

    m_unlockButton = new QPushButton(tr("Unlock with Recovery Key..."), this);
    m_unlockButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    m_unlockButton->setEnabled(false);
    // The audit rule (accessible_name_rule.h) is that the name must HOLD the words on the button:
    // someone using voice control says what they see. The extra words tell this Unlock apart from
    // any other.
    m_unlockButton->setAccessibleName(
        tr("Unlock with Recovery Key for the selected encrypted drive"));
    connect(m_unlockButton,
            &QPushButton::clicked,
            this,
            &UserProfileBackupOfflineProfilesPage::onUnlockClicked);
    controls->addWidget(m_unlockButton);
    controls->addStretch();
    layout->addLayout(controls);

    m_volumeTable = buildVolumeTableWidget();
    layout->addWidget(m_volumeTable);

    m_profileTable = buildProfileTableWidget();
    layout->addWidget(m_profileTable);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setWordWrap(true);
    m_summaryLabel->setTextFormat(Qt::PlainText);
    m_summaryLabel->setStyleSheet(sak::ui::notePanelStyle(sak::ui::kColorBgInfoPanel));
    layout->addWidget(m_summaryLabel);
    updateSummary();
}

/// @brief The volumes table: one row per installation the scan read, with what S.A.K. found about
///        it. Split out from setupUi the same way as the profile table, so the page's arrangement
///        stays readable and each control is configured in one place.
QTableWidget* UserProfileBackupOfflineProfilesPage::buildVolumeTableWidget() {
    auto* table = new QTableWidget(0, VolumeColCount, this);
    table->setAccessibleName(tr("Offline Windows installations found"));
    table->setHorizontalHeaderLabels({tr("Drive"), tr("Computer"), tr("What S.A.K. found")});
    table->horizontalHeader()->setSectionResizeMode(VolumeColName, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(VolumeColComputer,
                                                    QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(VolumeColStatus, QHeaderView::Stretch);
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setMaximumHeight(sak::kLogAreaSmallMaxH);
    connect(table,
            &QTableWidget::itemSelectionChanged,
            this,
            &UserProfileBackupOfflineProfilesPage::onVolumeRowChanged);
    return table;
}

/// @brief The profile table: a checkable box only where the technician's decision is real, and
///        a "Why not" column beside every folder that cannot go in.
QTableWidget* UserProfileBackupOfflineProfilesPage::buildProfileTableWidget() {
    auto* table = new QTableWidget(0, ProfileColCount, this);
    table->setAccessibleName(tr("Profiles to rescue"));
    table->setHorizontalHeaderLabels(
        {tr("Rescue"), tr("Folder"), tr("Path"), tr("Est. Size"), tr("Why not")});
    table->horizontalHeader()->setSectionResizeMode(ProfileColSelect,
                                                    QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(ProfileColFolder,
                                                    QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(ProfileColPath, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(ProfileColSize, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(ProfileColNote, QHeaderView::ResizeToContents);
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(table,
            &QTableWidget::itemChanged,
            this,
            &UserProfileBackupOfflineProfilesPage::onProfileCheckChanged);
    return table;
}

#ifdef SAK_GUI_TEST_HOOKS
// Compiled only into the test that drives this page (see the header and tests/CMakeLists.txt);
// the shipped sak_gui never sees a definition, so its binary carries no ForTesting symbol.
void UserProfileBackupOfflineProfilesPage::setSeamsForTesting(TestSeams seams) {
    m_scanner = std::move(seams.scanner);
    m_rescan = std::move(seams.rescan);
    m_preparer = std::move(seams.preparer);
    m_unlock = std::move(seams.unlock);
    m_keyPrompt = std::move(seams.key_prompt);
    m_elevated = std::move(seams.elevated);
}
#endif

void UserProfileBackupOfflineProfilesPage::initializePage() {
    Q_ASSERT(m_statusLabel);
    if (!m_elevated()) {
        // The scan is refused before it opens a volume, so it is not run at all: the page says
        // what the technician needs and what unlocks the step (the wizard is not modal, so the
        // status bar's Run as Admin stays one click away).
        updateSummary();
        m_statusLabel->setText(OfflineProfileSource::elevationRequiredMessage());
        return;
    }
    // The scan walks every volume on the machine, so it runs once per visit and on an explicit
    // Rescan -- not on every click that lands back here.
    if (m_volumes.isEmpty()) {
        onScanClicked();
    } else {
        updateSummary();
    }
}

void UserProfileBackupOfflineProfilesPage::cleanupPage() {
    QWizardPage::cleanupPage();
    ++m_visit;
    // A scan still walking a disk belongs to a visit the technician left: stop it here rather
    // than let it read on for a result m_visit will drop anyway.
    m_scan_stopped->store(true);
    if (m_busy) {
        setBusy(false, QString());
    }
    // Leaving this page backward abandons the prepared source, so the mount that came with it
    // goes with it. A release that could not be proven is reported: the technician needs to know
    // the mount point is still on their PC.
    dropPrepared();
    m_checked.clear();
    m_volumes.clear();
    if (m_profileTable != nullptr) {
        m_profileTable->setRowCount(0);
    }
    if (m_volumeTable != nullptr) {
        m_volumeTable->setRowCount(0);
    }
    Q_EMIT completeChanged();
}

QString UserProfileBackupOfflineProfilesPage::statusText() const {
    return m_statusLabel == nullptr ? QString() : m_statusLabel->text();
}

bool UserProfileBackupOfflineProfilesPage::unlockOffered() const {
    return m_unlockButton != nullptr && m_unlockButton->isEnabled();
}

int UserProfileBackupOfflineProfilesPage::selectedVolumeRow() const {
    return m_volumeTable == nullptr ? -1 : m_volumeTable->currentRow();
}

bool UserProfileBackupOfflineProfilesPage::isFolderChecked(const QString& folder_name) const {
    for (const QString& checked : m_checked) {
        if (checked.compare(folder_name, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

QStringList UserProfileBackupOfflineProfilesPage::rescuableFolders() const {
    QStringList folders;
    const int row = selectedVolumeRow();
    if (row < 0 || row >= m_volumes.size()) {
        return folders;
    }
    for (const OfflineProfileEntry& entry : m_volumes[row].profiles) {
        if (entry.included) {
            folders.append(entry.folder_name);
        }
    }
    return folders;
}

QString UserProfileBackupOfflineProfilesPage::sourceComputerName() const {
    if (!m_prepared.has_value()) {
        return {};
    }
    // An offline machine's name comes from its SYSTEM hive; when that could not be read, the
    // volume label is what a technician can still recognize. Never a guess.
    return m_prepared->computer_name.isEmpty() ? m_prepared->display_name
                                               : m_prepared->computer_name;
}

void UserProfileBackupOfflineProfilesPage::sayNoProfiles(const QString& reason) {
    Q_ASSERT(m_statusLabel);
    m_statusLabel->setText(reason);
    sak::logWarning("Offline profile scan refused: {}", reason.toStdString());
    if (m_volumeTable != nullptr) {
        m_volumeTable->setRowCount(0);
    }
    if (m_profileTable != nullptr) {
        m_profileTable->setRowCount(0);
    }
    m_volumes.clear();
    m_checked.clear();
    updateSummary();
    Q_EMIT completeChanged();
}

void UserProfileBackupOfflineProfilesPage::onScanClicked() {
    Q_ASSERT(m_statusLabel);
    if (m_busy) {
        return;
    }
    if (!m_elevated()) {
        // Running the scan here would be refused before it opened a volume and would re-set the
        // same refusal, so the button read as dead. Say what the press needs instead.
        m_statusLabel->setText(
            tr("S.A.K. is still running as a standard user, so it cannot read another "
               "installation's registry. Choose Run as Admin in the status bar to restart it as "
               "administrator, then press Rescan again."));
        Q_EMIT completeChanged();
        return;
    }
    // A rescan can change every row, so a source prepared before it is let go first.
    dropPrepared();
    m_scan_stopped->store(false);  // a previous Stop must not end this scan on its first volume
    setBusy(true, tr("Looking for Windows installations on other volumes..."));
    setScanStoppable(true);
    const bool elevated = m_elevated();
    std::function<OfflineSourceDiscovery()> work =
        [scanner = m_scanner, elevated, cancelled = scanCancelCheck()] {
            return scanner(elevated, cancelled);
        };
    runOffGuiThread(this,
                    std::move(work),
                    [this, visit = m_visit](const OfflineSourceDiscovery& found) {
                        if (visit != m_visit) {
                            return;
                        }
                        setBusy(false, QString());  // also takes the Stop control away
                        showScanResult(found);
                    });
}

void UserProfileBackupOfflineProfilesPage::onStopClicked() {
    Q_ASSERT(m_statusLabel);
    if (!m_scan_stoppable) {
        return;
    }
    // The walk leaves at its next boundary, which on a slow disk is the difference between
    // seconds and minutes. The result still has to come back through showScanResult: only then
    // is the page free again, so the control and the status line say what is happening meanwhile.
    m_scan_stopped->store(true);
    m_stopButton->setEnabled(false);  // a second press must not look like the first did nothing
    m_stopButton->setText(tr("Stopping..."));
    m_statusLabel->setText(tr("Stopping the scan..."));
}

OfflineScanCancel UserProfileBackupOfflineProfilesPage::scanCancelCheck() const {
    return [stopped = m_scan_stopped] {
        return stopped->load(std::memory_order_relaxed);
    };
}

void UserProfileBackupOfflineProfilesPage::showScanResult(const OfflineSourceDiscovery& found) {
    // A stopped scan is checked before anything else: its volume list is empty by construction,
    // and reading that as "no offline system found" would blame the technician's disk for a
    // choice they made.
    if (found.cancelled) {
        // The list on screen was prepared from the source this scan's start already let go of, so
        // it cannot be offered: a row whose profiles and mount are gone is a lie about what Next
        // would rescue. An empty page plus what happened is the only honest pair.
        m_volumes.clear();
        m_checked.clear();
        if (m_volumeTable != nullptr) {
            m_volumeTable->setRowCount(0);
        }
        if (m_profileTable != nullptr) {
            m_profileTable->setRowCount(0);
        }
        updateSummary();
        m_statusLabel->setText(
            tr("The scan was stopped before it finished. Nothing on the disk "
               "was changed. Press Rescan to look again."));
        Q_EMIT completeChanged();
        return;
    }
    if (!found.enumeration_ok) {
        // The standard "run as administrator" refusal arrives through here too, in its own words.
        sayNoProfiles(found.error.isEmpty() ? tr("The offline scan could not run.") : found.error);
        return;
    }
    m_volumes = found.volumes;
    populateVolumeTable();
    if (m_volumes.isEmpty()) {
        m_statusLabel->setText(
            tr("No other Windows installation was found. The disk may not be attached, or Windows "
               "may not be installed on it."));
    } else {
        // The first row is already picked and listed, so its own sentence (a refusal to read
        // its hives, say) stays on screen instead of a generic prompt.
        populateProfileTable();
        const int row = std::max(selectedVolumeRow(), 0);
        m_statusLabel->setText(tr("Found %1. %2")
                                   .arg(countOf(m_volumes.size(),
                                                tr("Windows installation"),
                                                tr("Windows installations")),
                                        sourceStatusText(m_volumes[row])));
    }
    Q_EMIT completeChanged();
}

void UserProfileBackupOfflineProfilesPage::populateVolumeTable() {
    Q_ASSERT(m_volumeTable);
    m_volumeTable->blockSignals(true);
    m_volumeTable->setRowCount(static_cast<int>(m_volumes.size()));
    for (int row = 0; row < m_volumes.size(); ++row) {
        const OfflineVolumeSource& source = m_volumes[row];
        m_volumeTable->setItem(row,
                               VolumeColName,
                               new QTableWidgetItem(source.display_name.isEmpty()
                                                        ? tr("(unnamed volume)")
                                                        : source.display_name));
        m_volumeTable->setItem(row,
                               VolumeColComputer,
                               new QTableWidgetItem(source.computer_name.isEmpty()
                                                        ? tr("Unknown")
                                                        : source.computer_name));
        m_volumeTable->setItem(row,
                               VolumeColStatus,
                               new QTableWidgetItem(volumeStatusText(source)));
    }
    m_volumeTable->blockSignals(false);
    if (!m_volumes.isEmpty()) {
        m_volumeTable->selectRow(0);
    }
}

void UserProfileBackupOfflineProfilesPage::onVolumeRowChanged() {
    populateProfileTable();
    Q_EMIT completeChanged();
}

void UserProfileBackupOfflineProfilesPage::populateProfileTable() {
    Q_ASSERT(m_profileTable);
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_unlockButton);
    const int row = selectedVolumeRow();
    if (row < 0 || row >= m_volumes.size()) {
        m_profileTable->setRowCount(0);
        m_unlockButton->setEnabled(false);
        updateSummary();
        return;
    }
    const OfflineVolumeSource& source = m_volumes[row];
    // Unlock only makes sense for a volume S.A.K. could not read at all and can name by GUID:
    // Unlock-BitLocker takes a mount point, and a GUID path is the only one it has here.
    m_unlockButton->setEnabled(!m_busy && !source.readable && !source.no_media &&
                               OfflineProfileSource::isVolumeGuidPath(source.volume_name));

    m_profileTable->blockSignals(true);
    m_profileTable->setRowCount(static_cast<int>(source.profiles.size()));
    m_checked.clear();
    for (int index = 0; index < source.profiles.size(); ++index) {
        const OfflineProfileEntry& entry = source.profiles[index];
        auto* check_item = new QTableWidgetItem();
        if (entry.included) {
            check_item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            check_item->setCheckState(Qt::Checked);  // a technician rescues; unchecking is the edit
            m_checked.insert(entry.folder_name);
        } else {
            // Not a box left unticked: this folder CANNOT go in, and the reason stands beside it.
            check_item->setFlags(Qt::ItemIsEnabled);
            check_item->setCheckState(Qt::Unchecked);
        }
        m_profileTable->setItem(index, ProfileColSelect, check_item);
        m_profileTable->setItem(index, ProfileColFolder, new QTableWidgetItem(entry.folder_name));
        m_profileTable->setItem(index, ProfileColPath, new QTableWidgetItem(entry.profile_path));
        auto* size_item = new QTableWidgetItem(profileSizeText(entry.estimated_size_bytes));
        size_item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_profileTable->setItem(index, ProfileColSize, size_item);
        m_profileTable->setItem(index,
                                ProfileColNote,
                                new QTableWidgetItem(
                                    entry.skip_reason.isEmpty() ? QString() : entry.skip_reason));
    }
    m_profileTable->blockSignals(false);

    m_statusLabel->setText(sourceStatusText(source));
    rebuildUsersFromChecks();
    updateSummary();
}

/// @brief The sentence under the tables, chosen by what the scan could and could not do. Each
///        branch names the NEXT thing the technician can do: read the reason, pick profiles, or
///        accept that this volume holds nothing to rescue.
QString UserProfileBackupOfflineProfilesPage::sourceStatusText(
    const OfflineVolumeSource& source) const {
    if (!source.readable) {
        return source.unread_reason.isEmpty() ? tr("This volume could not be read.")
                                              : source.unread_reason;
    }
    if (!source.hive_error.isEmpty()) {
        return tr("Some registry facts could not be read (%1). Only a folder proven to belong to "
                  "a local account can be rescued; every other folder says why not.")
            .arg(source.hive_error);
    }
    if (source.profiles.isEmpty()) {
        return tr("That volume holds a Windows installation but no user profiles to rescue.");
    }
    return tr("Pick the profiles to rescue.");
}

void UserProfileBackupOfflineProfilesPage::onProfileCheckChanged() {
    Q_ASSERT(m_profileTable);
    const int row = selectedVolumeRow();
    if (row < 0 || row >= m_volumes.size()) {
        return;
    }
    const QVector<OfflineProfileEntry>& profiles = m_volumes[row].profiles;
    for (int index = 0; index < m_profileTable->rowCount() && index < profiles.size(); ++index) {
        QTableWidgetItem* check_item = m_profileTable->item(index, ProfileColSelect);
        if (check_item == nullptr || !profiles[index].included) {
            continue;  // a folder that cannot be rescued has no box and no decision to read
        }
        if (check_item->checkState() == Qt::Checked) {
            m_checked.insert(profiles[index].folder_name);
        } else {
            m_checked.remove(profiles[index].folder_name);
        }
    }
    rebuildUsersFromChecks();
    updateSummary();
    Q_EMIT completeChanged();
}

void UserProfileBackupOfflineProfilesPage::rebuildUsersFromChecks() {
    const int row = selectedVolumeRow();
    if (row < 0 || row >= m_volumes.size()) {
        m_users.clear();
        return;
    }
    // Once the SELECTED volume is prepared its paths are the mounted ones; until then they are
    // what the scan reported. A source prepared for another row never supplies this row's users.
    const bool prepared_is_selected = m_prepared.has_value() &&
                                      m_prepared->volume_name.compare(m_volumes[row].volume_name,
                                                                      Qt::CaseInsensitive) == 0;
    const QVector<OfflineProfileEntry>& profiles = prepared_is_selected ? m_prepared->profiles
                                                                        : m_volumes[row].profiles;
    m_users.clear();
    for (const OfflineProfileEntry& entry : profiles) {
        if (!entry.included) {
            continue;
        }
        UserProfile user = OfflineProfileSource::toUserProfile(entry);
        user.is_selected = isFolderChecked(entry.folder_name);
        m_users.append(user);
    }
}

void UserProfileBackupOfflineProfilesPage::updateSummary() {
    Q_ASSERT(m_summaryLabel);
    int selected_count = 0;
    qint64 total_bytes = 0;
    for (const UserProfile& user : m_users) {
        if (user.is_selected) {
            ++selected_count;
            total_bytes += user.total_size_estimated;
        }
    }
    if (selected_count == 0) {
        m_summaryLabel->setText(tr("No profiles selected."));
        return;
    }
    const QString size_text = total_bytes > 0 ? formatBytes(total_bytes) : tr("unknown size");
    m_summaryLabel->setText(tr("%1 selected | about %2")
                                .arg(countOf(selected_count, tr("profile"), tr("profiles")))
                                .arg(size_text));
}

void UserProfileBackupOfflineProfilesPage::setBusy(const bool busy, const QString& status) {
    m_busy = busy;
    if (busy) {
        setCursor(Qt::BusyCursor);
        m_statusLabel->setText(status);
    } else {
        unsetCursor();
    }
    m_scanButton->setEnabled(!busy);
    m_volumeTable->setEnabled(!busy);
    m_profileTable->setEnabled(!busy);
    if (!busy) {
        setScanStoppable(false);  // nothing is running, so nothing can be stopped
    }
    if (busy) {
        m_unlockButton->setEnabled(false);
    }
    Q_EMIT completeChanged();
}

void UserProfileBackupOfflineProfilesPage::setScanStoppable(const bool stoppable) {
    m_scan_stoppable = stoppable;
    // Visible AND enabled: a hidden button that still answered clicks would be a dead control the
    // wrong way round, so the flag the slot checks and the widget agree at every step. The label
    // comes back to "Stop" here, because a previous scan's "Stopping..." must not outlive it.
    if (stoppable) {
        m_stopButton->setText(tr("Stop"));
    }
    m_stopButton->setVisible(stoppable);
    m_stopButton->setEnabled(stoppable);
}

bool UserProfileBackupOfflineProfilesPage::isComplete() const {
    return !m_busy &&
           std::ranges::any_of(m_users, [](const UserProfile& user) { return user.is_selected; });
}

bool UserProfileBackupOfflineProfilesPage::validatePage() {
    Q_ASSERT(m_statusLabel);
    if (m_busy) {
        return false;
    }
    const int row = selectedVolumeRow();
    if (row < 0 || row >= m_volumes.size()) {
        m_statusLabel->setText(tr("Pick the Windows installation to rescue from."));
        return false;
    }
    const OfflineVolumeSource chosen = m_volumes[row];
    if (!chosen.readable) {
        m_statusLabel->setText(tr("%1 is still not readable. Unlock it with its recovery key, or "
                                  "go back and choose another source.")
                                   .arg(chosen.display_name));
        return false;
    }
    // Back from Customize and Next again: the source this page prepared is still live and the
    // wizard's users point beneath its mount, so it is reused, never torn down and re-made.
    if (m_prepared.has_value() &&
        m_prepared->volume_name.compare(chosen.volume_name, Qt::CaseInsensitive) == 0) {
        rebuildUsersFromChecks();
        if (!isComplete()) {
            m_statusLabel->setText(tr("Select at least one profile to rescue."));
            return false;
        }
        return true;
    }
    startPrepare(chosen);
    return false;
}

void UserProfileBackupOfflineProfilesPage::startPrepare(const OfflineVolumeSource& chosen) {
    using PrepResult = std::shared_ptr<std::expected<OfflineVolumePrep, QString>>;
    setBusy(true, tr("Reading %1...").arg(chosen.display_name));
    std::function<PrepResult()> work =
        [preparer = m_preparer, wanted = chosen.volume_name, pending = m_releases]() mutable {
            // A release still taking an earlier mount of this volume down would otherwise let
            // the prepare see that mount, skip mounting, and adopt paths that vanish a moment
            // later.
            for (QFuture<QString>& release : pending) {
                // SAK-ALLOW-BLOCKING: runs on the worker thread, never the GUI thread; the wait
                // is for one DeleteVolumeMountPointW call, which returns or fails on its own.
                release.waitForFinished();
            }
            return std::make_shared<std::expected<OfflineVolumePrep, QString>>(preparer(wanted));
        };
    runOffGuiThread(this, std::move(work), [this, visit = m_visit](const PrepResult& prepared) {
        if (visit != m_visit) {
            return;  // the abandoned result's mount is released by its destructor
        }
        setBusy(false, QString());
        if (!*prepared) {
            m_statusLabel->setText(prepared->error());
            sak::logWarning("Offline source preparation refused: {}",
                            prepared->error().toStdString());
            return;
        }
        adoptPrepared(**prepared);
        if (!isComplete()) {
            m_statusLabel->setText(tr("Select at least one profile to rescue."));
            return;
        }
        // The technician pressed Next on this page; finish that press now the source is ready.
        // validatePage takes the reuse path, so this never prepares twice.
        if (QWizard* owner = wizard(); owner != nullptr && owner->currentPage() == this) {
            owner->next();
        }
    });
}

void UserProfileBackupOfflineProfilesPage::adoptPrepared(OfflineVolumePrep& prepared) {
    // The previous mount (another volume) is held aside until the users are rebuilt from the
    // new source, so nothing still points beneath it when it comes down.
    std::optional<OfflineVolumeMount> previous;
    if (m_mount.has_value()) {
        previous.emplace(std::move(*m_mount));
        m_mount.reset();
    }
    if (prepared.mount.has_value()) {
        // emplace, not operator=: OfflineVolumeMount is move-constructible only.
        m_mount.emplace(std::move(*prepared.mount));
    }
    m_prepared = prepared.source;
    rebuildUsersFromChecks();
    releaseInBackground(std::move(previous));
}

void UserProfileBackupOfflineProfilesPage::dropPrepared() {
    m_prepared.reset();
    m_users.clear();  // nothing may still point beneath the mount when it comes down
    std::optional<OfflineVolumeMount> mount;
    if (m_mount.has_value()) {
        mount.emplace(std::move(*m_mount));
        m_mount.reset();
    }
    releaseInBackground(std::move(mount));
}

void UserProfileBackupOfflineProfilesPage::releaseInBackground(
    std::optional<OfflineVolumeMount> mount) {
    if (!mount.has_value()) {
        return;
    }
    // Removing a mount point touches the disk, so it never runs on the GUI thread. A release
    // that could not be proven is reported: the technician needs to know it is still there.
    auto held = std::make_shared<OfflineVolumeMount>(std::move(*mount));
    std::function<QString()> work = [held] {
        const QString directory = held->directory();
        const auto released = held->release();
        return released ? QString() : QStringLiteral("'%1': %2").arg(directory, released.error());
    };
    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [watcher] {
        if (const QString problem = watcher->result(); !problem.isEmpty()) {
            sak::logWarning("The offline mount {} could not be removed", problem.toStdString());
        }
        watcher->deleteLater();
    });
    QFuture<QString> release = QtConcurrent::run(std::move(work));
    watcher->setFuture(release);
    m_releases.removeIf([](const QFuture<QString>& done) { return done.isFinished(); });
    m_releases.append(release);
}

void UserProfileBackupOfflineProfilesPage::onUnlockClicked() {
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_volumeTable);
    if (m_busy) {
        return;
    }
    const int row = selectedVolumeRow();
    if (row < 0 || row >= m_volumes.size()) {
        m_statusLabel->setText(tr("Pick the encrypted drive to unlock first."));
        return;
    }
    const OfflineVolumeSource target = m_volumes[row];
    const std::optional<QString> typed = m_keyPrompt(target.display_name, this);
    if (!typed.has_value()) {
        m_statusLabel->setText(tr("Unlock canceled. Nothing was changed on the disk."));
        return;
    }
    struct UnlockOutcome {
        std::expected<QString, QString> unlocked;
        OfflineVolumeSource refreshed;
    };
    setBusy(true, tr("Unlocking %1...").arg(target.display_name));
    const bool elevated = m_elevated();
    std::function<UnlockOutcome()> work =
        [unlock = m_unlock, rescan = m_rescan, target, key = *typed, elevated] {
            UnlockOutcome outcome{unlock(target.volume_name, key), {}};
            if (outcome.unlocked) {
                outcome.refreshed = rescan(target.volume_name, elevated);
            }
            return outcome;
        };
    runOffGuiThread(
        this, std::move(work), [this, row, target, visit = m_visit](const UnlockOutcome& outcome) {
            if (visit != m_visit) {
                return;
            }
            setBusy(false, QString());
            if (!outcome.unlocked) {
                // The reason is Windows' own and never carries the key. A wrong key is a fact the
                // technician needs, not a generic failure.
                populateProfileTable();
                m_statusLabel->setText(
                    tr("%1 did not unlock: %2").arg(target.display_name, outcome.unlocked.error()));
                return;
            }
            showUnlocked(row, target, outcome.refreshed);
        });
}

void UserProfileBackupOfflineProfilesPage::showUnlocked(int row,
                                                        const OfflineVolumeSource& target,
                                                        OfflineVolumeSource refreshed) {
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_volumeTable);
    if (refreshed.volume_name.isEmpty()) {
        refreshed.volume_name = target.volume_name;  // the row must still name what it is
    }
    if (row >= m_volumes.size()) {
        return;
    }
    m_volumes[row] = refreshed;
    populateVolumeTable();
    m_volumeTable->selectRow(row);
    populateProfileTable();
    m_statusLabel->setText(
        refreshed.readable
            ? tr("%1 unlocked. Its profiles are listed below.").arg(target.display_name)
            : refreshed.unread_reason);
    Q_EMIT completeChanged();
}

int UserProfileBackupOfflineProfilesPage::nextId() const {
    const auto* wiz = qobject_cast<const UserProfileBackupWizard*>(wizard());
    if (wiz == nullptr) {
        return -1;
    }
    // The this-PC pages describe the machine running S.A.K., so an offline run goes straight to
    // per-user customization and skips installed apps, application data, Wi-Fi and adapters.
    return UserProfileBackupWizard::Page_CustomizeData;
}

}  // namespace sak
