// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_user_profile_backup_offline_source.cpp
/// @brief The wizard's offline source step and profile list: where the flow goes, what an
///        unreadable volume says, what a rescue stamps on the manifest, and that the recovery
///        key reaches the unlock seam and nothing else. Every disk, elevation and process touch
///        is replaced, so none of this needs a drive, a helper or administrator rights.

#include "sak/app_paths.h"
#include "sak/offline_profile_source.h"
#include "sak/offline_profile_source_page.h"
#include "sak/user_profile_backup_wizard.h"

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QSemaphore>
#include <QSysInfo>
#include <QTableWidgetItem>
#include <QThread>
#include <QtTest/QtTest>

#include <atomic>
#include <optional>

using namespace sak;

namespace {

const QString kGuidA = QStringLiteral("\\\\?\\Volume{aaaa0000-0000-0000-0000-000000000001}");
const QString kGuidB = QStringLiteral("\\\\?\\Volume{bbbb0000-0000-0000-0000-000000000002}");
const QString kTypedKey = QStringLiteral("000000-111111-222222-333333-444444-555555-666666-777777");

OfflineProfileEntry makeEntry(const QString& folder,
                              const QString& sid,
                              bool sid_from_hive,
                              bool included,
                              const QString& skip_reason = QString()) {
    OfflineProfileEntry entry;
    entry.folder_name = folder;
    entry.profile_path = QStringLiteral("E:\\Users\\") + folder;
    entry.sid = sid;
    entry.sid_from_hive = sid_from_hive;
    entry.included = included;
    entry.skip_reason = skip_reason;
    entry.estimated_size_bytes = 2048;
    return entry;
}

OfflineVolumeSource makeReadableVolume() {
    OfflineVolumeSource source;
    source.volume_name = kGuidA;
    source.root_path = QStringLiteral("E:\\");
    source.display_name = QStringLiteral("Dead Laptop (E:)");
    source.windows_found = true;
    source.readable = true;
    source.computer_name = QStringLiteral("OLD-PC-NAME");
    source.machine_sid = QStringLiteral("S-1-5-21-1-2-3");
    // The skip reasons are the core seam's own words (OfflineProfileSource::profileSkipReason),
    // so the page is proved against what the scan really says, not against invented text.
    source.profiles = {
        makeEntry(QStringLiteral("bob"), QStringLiteral("S-1-5-21-1-2-3-1000"), true, true),
        makeEntry(QStringLiteral("carol"), QStringLiteral("S-1-5-21-1-2-3-1001"), true, true),
        makeEntry(QStringLiteral("Public"),
                  QString(),
                  false,
                  false,
                  QStringLiteral("Built-in Windows folder, not a user account.")),
        makeEntry(QStringLiteral("CORP\\alice"),
                  QStringLiteral("S-1-5-21-9-9-9-1001"),
                  true,
                  false,
                  QStringLiteral(
                      "Domain or network-account profile; offline rescue covers local accounts "
                      "only.")),
    };
    return source;
}

OfflineVolumeSource makeLockedVolume() {
    OfflineVolumeSource source;
    source.volume_name = kGuidB;
    source.display_name = QStringLiteral("Encrypted Disk");
    source.readable = false;
    source.unread_reason =
        QStringLiteral("This volume could not be read: Windows refused to open it.");
    return source;
}

/// @brief Seam bookkeeping: how often each touch point ran, with what, and what it returned.
struct SeamLog {
    int scan_calls = 0;
    int rescan_calls = 0;
    int prepare_calls = 0;
    int unlock_calls = 0;
    bool last_scan_elevated = false;
    QString prepared_volume;
    QString unlocked_volume;
    QString unlocked_key;
};

OfflineSourceDiscovery makeDiscovery(const QVector<OfflineVolumeSource>& volumes) {
    OfflineSourceDiscovery discovery;
    discovery.enumeration_ok = true;
    discovery.volumes = volumes;
    return discovery;
}

UserProfileBackupOfflineProfilesPage* offlinePage(UserProfileBackupWizard& wizard) {
    return qobject_cast<UserProfileBackupOfflineProfilesPage*>(
        wizard.page(UserProfileBackupWizard::Page_OfflineProfiles));
}

/// @brief Waits for the page's off-GUI-thread work (scan, prepare, unlock) to hand back.
bool settle(UserProfileBackupOfflineProfilesPage* page) {
    return QTest::qWaitFor([page] { return !page->isBusy(); }, 10'000);
}

/// @brief One Next press as the wizard sees it: the first validatePage starts the prepare off the
///        GUI thread and refuses; once it lands, Next succeeds on the prepared source.
/// @brief Mount operations that touch no disk and count the removals; the page releases a
///        mount on the thread pool, so the count is atomic.
OfflineMountOps countingMountOps(std::atomic<int>& unmount_attempts) {
    return {[](const QString&, const QString&) -> std::expected<void, QString> { return {}; },
            [&unmount_attempts](const QString&, const QString&) -> std::expected<void, QString> {
                ++unmount_attempts;
                return {};
            }};
}

bool nextCompletes(UserProfileBackupOfflineProfilesPage* page) {
    if (page->validatePage()) {
        return true;
    }
    return settle(page) && page->validatePage();
}

UserProfileBackupSourcePage* sourcePage(UserProfileBackupWizard& wizard) {
    return qobject_cast<UserProfileBackupSourcePage*>(
        wizard.page(UserProfileBackupWizard::Page_Source));
}

}  // namespace

class TestOfflineSourceWizard : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void sourceStepDefaultsToThisPc();
    void offlineSourceSkipsThisPcPages();
    void unelevatedRefusesWithoutTouchingADisk();
    void scanShowsTheFirstVolumesHiveRefusal();
    void lockedVolumeIsListedWithItsReasonAndOfferedForUnlock();
    void unlockSendsTheKeyToTheUnlockSeamOnly();
    void wrongKeyRefusesAndKeepsTheRowUnreadable();
    void preparedSourceNamesTheMachineAndFeedsTheUserList();
    void goingBackReleasesTheMount();
    void secondNextReusesTheLiveMount();
    void anotherRowNeverGetsThePreparedUsers();
    void rescanDropsThePreparedSource();
    void stoppedScanSaysSoInsteadOfNoInstallationFound();
    void stoppedRescanLeavesNoRowsFromTheDroppedList();
    void stoppedBackStopsTheRunningScan();
    void stopIsOfferedOnlyWhileScanningAndTheWalkSeesIt();
    void preparingRunsOffTheGuiThreadAndShowsBusy();
    void skippedFolderCannotBeSelectedAndNeverReachesTheBackup();
    void recoveryKeyDialogRefusesAWrongShapeWithoutClosing();
    void manifestStampsTheOfflineMachineName();
};

void TestOfflineSourceWizard::sourceStepDefaultsToThisPc() {
    UserProfileBackupWizard wizard;
    auto* source = sourcePage(wizard);
    QVERIFY(source != nullptr);
    // Today's flow is the default: a technician who clicks Next without choosing gets a live scan.
    QCOMPARE(static_cast<int>(source->selectedSource()),
             static_cast<int>(UserProfileBackupSourcePage::SourceThisPc));
    QCOMPARE(source->nextId(), static_cast<int>(UserProfileBackupWizard::Page_SelectUsers));
    QVERIFY(!wizard.isOfflineSource());

    source->setSourceSelected(UserProfileBackupSourcePage::SourceOtherWindows);
    QCOMPARE(static_cast<int>(source->selectedSource()),
             static_cast<int>(UserProfileBackupSourcePage::SourceOtherWindows));
    QCOMPARE(source->nextId(), static_cast<int>(UserProfileBackupWizard::Page_OfflineProfiles));
    QVERIFY(wizard.isOfflineSource());
}

void TestOfflineSourceWizard::offlineSourceSkipsThisPcPages() {
    UserProfileBackupWizard wizard;
    auto* customize = qobject_cast<const UserProfileBackupCustomizeDataPage*>(
        wizard.page(UserProfileBackupWizard::Page_CustomizeData));
    auto* filters = qobject_cast<const UserProfileBackupSmartFiltersPage*>(
        wizard.page(UserProfileBackupWizard::Page_SmartFilters));
    QVERIFY(customize != nullptr);
    QVERIFY(filters != nullptr);

    // Live: the flow that shipped, page for page.
    QCOMPARE(customize->nextId(), static_cast<int>(UserProfileBackupWizard::Page_InstalledApps));
    QCOMPARE(filters->nextId(), static_cast<int>(UserProfileBackupWizard::Page_KnownNetworks));

    sourcePage(wizard)->setSourceSelected(UserProfileBackupSourcePage::SourceOtherWindows);
    auto* offline = offlinePage(wizard);
    QVERIFY(offline != nullptr);
    QCOMPARE(offline->nextId(), static_cast<int>(UserProfileBackupWizard::Page_CustomizeData));
    // Installed apps, app data, Wi-Fi and adapters describe the PC running S.A.K., so an
    // offline run must not walk through them.
    QCOMPARE(customize->nextId(), static_cast<int>(UserProfileBackupWizard::Page_SmartFilters));
    QCOMPARE(filters->nextId(), static_cast<int>(UserProfileBackupWizard::Page_BackupSettings));
}

void TestOfflineSourceWizard::unelevatedRefusesWithoutTouchingADisk() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool elevated, const OfflineScanCancel&) {
             ++log.scan_calls;
             log.last_scan_elevated = elevated;
             OfflineSourceDiscovery refused;
             refused.error = OfflineProfileSource::elevationRequiredMessage();
             return refused;
         },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString&) { return std::unexpected(QStringLiteral("must not run")); },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return false; }});

    page->initializePage();
    QVERIFY(settle(page));
    // The scan is refused before it can open a volume, so the page does not run one at all.
    QCOMPARE(log.scan_calls, 0);
    QCOMPARE(page->statusText(), OfflineProfileSource::elevationRequiredMessage());
    QVERIFY(!page->isComplete());
    QVERIFY(!page->validatePage());
    QCOMPARE(log.prepare_calls, 0);
    QVERIFY(wizard.scannedUsers().isEmpty());

    // Pressing Rescan says what unlocks it instead of re-setting the refusal, so a press is never
    // silently a no-op on a page that cannot scan.
    QVERIFY(QMetaObject::invokeMethod(page, "onScanClicked"));
    QVERIFY(settle(page));
    QCOMPARE(log.scan_calls, 0);
    const QString pressed = page->statusText();
    QVERIFY(pressed != OfflineProfileSource::elevationRequiredMessage());
    QVERIFY(pressed.contains(QStringLiteral("Run as Admin"), Qt::CaseInsensitive));
    QVERIFY(pressed.contains(QStringLiteral("Rescan"), Qt::CaseInsensitive));
    QVERIFY(wizard.scannedUsers().isEmpty());
}

void TestOfflineSourceWizard::scanShowsTheFirstVolumesHiveRefusal() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    SeamLog log;
    OfflineVolumeSource refused = makeReadableVolume();
    refused.hive_error = QStringLiteral("the run folder cannot hold permissions");
    for (OfflineProfileEntry& entry : refused.profiles) {
        entry.included = false;
    }
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) { return makeDiscovery({refused}); },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString&) { return std::unexpected(QStringLiteral("must not run")); },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    // The only volume is listed at once, so why none of its folders can go in is said at once,
    // not only after the technician picks the row again.
    QVERIFY2(page->statusText().contains(refused.hive_error), qPrintable(page->statusText()));
    QVERIFY(!page->isComplete());
    QCOMPARE(log.prepare_calls, 0);
}

void TestOfflineSourceWizard::lockedVolumeIsListedWithItsReasonAndOfferedForUnlock() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) {
             return makeDiscovery({makeReadableVolume(), makeLockedVolume()});
         },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString&) { return std::unexpected(QStringLiteral("must not run")); },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(page->volumeTable() != nullptr);
    QCOMPARE(page->volumeTable()->rowCount(), 2);
    // The locked row says WHY. A row that read "0 profiles" would be an empty success.
    const QString locked_status = page->volumeTable()->item(1, 2)->text();
    QVERIFY(locked_status.contains(QStringLiteral("could not be read"), Qt::CaseInsensitive));
    // The readable row is picked first, so its folders are listed and no unlock is offered.
    QCOMPARE(page->profileTable()->rowCount(), 4);
    QVERIFY(!page->unlockOffered());

    // Pick the locked one: it lists nothing, offers the unlock, and refuses to be Next'd.
    page->volumeTable()->selectRow(1);
    QCOMPARE(page->profileTable()->rowCount(), 0);
    QVERIFY(page->unlockOffered());
    QVERIFY(!page->isComplete());
    QVERIFY(!page->validatePage());
    QVERIFY(page->statusText().contains(QStringLiteral("recovery key"), Qt::CaseInsensitive));
    QCOMPARE(log.prepare_calls, 0);
}

void TestOfflineSourceWizard::unlockSendsTheKeyToTheUnlockSeamOnly() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) { return makeDiscovery({makeLockedVolume()}); },
         [&](const QString& volume_name, bool) {
             ++log.rescan_calls;
             OfflineVolumeSource after = makeReadableVolume();
             after.volume_name = volume_name;
             after.display_name = QStringLiteral("Encrypted Disk");
             after.root_path = QStringLiteral("F:\\");
             return after;
         },
         [&](const QString&) { return std::unexpected(QStringLiteral("must not run")); },
         [&](const QString& volume_name, const QString& typed_key) {
             ++log.unlock_calls;
             log.unlocked_volume = volume_name;
             log.unlocked_key = typed_key;
             return QStringLiteral("SAK-OFFLINE-UNLOCK-OK");
         },
         [](const QString&, QWidget*) { return std::optional<QString>(kTypedKey); },
         [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    page->volumeTable()->selectRow(0);
    // onUnlockClicked is a private slot; the meta-object is how a test presses a button.
    QMetaObject::invokeMethod(page, "onUnlockClicked");
    QVERIFY(settle(page));

    QCOMPARE(log.unlock_calls, 1);
    QCOMPARE(log.unlocked_volume, kGuidB);
    QCOMPARE(log.unlocked_key, kTypedKey);  // as typed: the core seam normalizes it, not the page
    QCOMPARE(log.rescan_calls, 1);
    QVERIFY(page->statusText().contains(QStringLiteral("unlocked"), Qt::CaseInsensitive));
    QVERIFY(page->isComplete());

    // The digits must appear nowhere the technician did not type them.
    QVERIFY(!page->statusText().contains(QStringLiteral("444444")));
    for (QLabel* label : page->findChildren<QLabel*>()) {
        QVERIFY2(!label->text().contains(QStringLiteral("444444")), qPrintable(label->text()));
    }
}

void TestOfflineSourceWizard::wrongKeyRefusesAndKeepsTheRowUnreadable() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) { return makeDiscovery({makeLockedVolume()}); },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString&) { return std::unexpected(QStringLiteral("must not run")); },
         [&](const QString&, const QString&) {
             ++log.unlock_calls;  // the seam must record the call itself, not just answer it
             return std::unexpected(QStringLiteral("Windows refused the recovery key."));
         },
         [](const QString&, QWidget*) { return std::optional<QString>(kTypedKey); },
         [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    QMetaObject::invokeMethod(page, "onUnlockClicked");
    QVERIFY(settle(page));
    QCOMPARE(log.unlock_calls, 1);
    QCOMPARE(log.rescan_calls, 0);  // nothing was re-read, because nothing was unlocked
    QVERIFY(page->statusText().contains(QStringLiteral("refused"), Qt::CaseInsensitive));
    // A refusal is where a key leaks: Windows' reason is shown beside the attempt, so the typed
    // digits must appear in NO label on this page.
    QVERIFY(!page->statusText().contains(QStringLiteral("444444")));
    for (QLabel* label : page->findChildren<QLabel*>()) {
        QVERIFY2(!label->text().contains(QStringLiteral("444444")),
                 qPrintable(QStringLiteral("[%1] ").arg(label->text()) + label->text()));
    }
    QVERIFY(!page->isComplete());
}

void TestOfflineSourceWizard::preparedSourceNamesTheMachineAndFeedsTheUserList() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) { return makeDiscovery({makeReadableVolume()}); },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString& wanted) {
             ++log.prepare_calls;
             log.prepared_volume = wanted;
             OfflineVolumePrep prep;
             prep.source = makeReadableVolume();
             prep.source.computer_name = QStringLiteral("OLD-PC-NAME");
             return prep;
         },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return true; }});

    QVERIFY(page->sourceComputerName().isEmpty());  // nothing prepared yet, so nothing to stamp
    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(nextCompletes(page));
    QCOMPARE(log.prepare_calls, 1);
    QCOMPARE(log.prepared_volume, kGuidA);
    QVERIFY(page->preparedSource().has_value());
    QCOMPARE(page->sourceComputerName(), QStringLiteral("OLD-PC-NAME"));
    // An offline rescue stamps where the files came FROM, not this PC.
    QCOMPARE(wizard.manifestSourceMachine(), QStringLiteral("OLD-PC-NAME"));

    const QVector<UserProfile> users = wizard.scannedUsers();
    QCOMPARE(users.size(), 2);  // the skipped folders are listed on screen, never carried forward
    QCOMPARE(users[0].username, QStringLiteral("bob"));
    QCOMPARE(users[0].sid, QStringLiteral("S-1-5-21-1-2-3-1000"));
    QVERIFY(users[0].is_selected);
    QCOMPARE(users[1].username, QStringLiteral("carol"));
    QCOMPARE(users[1].sid, QStringLiteral("S-1-5-21-1-2-3-1001"));
    QVERIFY(users[1].is_selected);
}

namespace {

/// @brief Volume B, readable at F:, its folders under F:.
OfflineVolumeSource makeSecondVolume() {
    OfflineVolumeSource second = makeReadableVolume();
    second.volume_name = kGuidB;
    second.root_path = QStringLiteral("F:\\");
    second.display_name = QStringLiteral("Second Disk (F:)");
    for (OfflineProfileEntry& entry : second.profiles) {
        entry.profile_path = QStringLiteral("F:\\Users\\") + entry.folder_name;
    }
    return second;
}

/// @brief Seams whose prepare hands back volume A with its folders under the mount M:.
UserProfileBackupOfflineProfilesPage::TestSeams twoVolumeSeams(int& scans) {
    return {[&scans](bool, const OfflineScanCancel&) {
                ++scans;
                return makeDiscovery({makeReadableVolume(), makeSecondVolume()});
            },
            [](const QString&, bool) { return OfflineVolumeSource{}; },
            [](const QString&) -> std::expected<OfflineVolumePrep, QString> {
                OfflineVolumePrep prep;
                prep.source = makeReadableVolume();
                for (OfflineProfileEntry& entry : prep.source.profiles) {
                    entry.profile_path = QStringLiteral("M:\\Users\\") + entry.folder_name;
                }
                return prep;
            },
            [](const QString&, const QString&) {
                return std::unexpected(QStringLiteral("must not run"));
            },
            [](const QString&, QWidget*) { return std::optional<QString>{}; },
            [] { return true; }};
}

}  // namespace

void TestOfflineSourceWizard::goingBackReleasesTheMount() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());

    std::atomic<int> unmount_attempts{0};
    const OfflineMountOps mount_ops = countingMountOps(unmount_attempts);

    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) { return makeDiscovery({makeReadableVolume()}); },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString& wanted) -> std::expected<OfflineVolumePrep, QString> {
             ++log.prepare_calls;
             OfflineVolumePrep prep;
             prep.source = makeReadableVolume();
             prep.source.root_path = QStringLiteral("mounted");  // a mounted spelling
             auto mount = OfflineVolumeMount::acquire(wanted, mount_ops);
             if (!mount) {
                 return std::unexpected(mount.error());
             }
             prep.mount.emplace(std::move(*mount));  // emplace: the mount is move-only by design
             return prep;
         },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(nextCompletes(page));
    QCOMPARE(log.prepare_calls, 1);
    QCOMPARE(unmount_attempts.load(), 0);      // still mounted while the run needs it

    page->cleanupPage();                       // what Back does to the page being left
    QTRY_COMPARE(unmount_attempts.load(), 1);  // released on the thread pool, not the GUI thread
    QVERIFY(!page->preparedSource().has_value());
    QVERIFY(wizard.scannedUsers().isEmpty());
}

void TestOfflineSourceWizard::secondNextReusesTheLiveMount() {
    // Back from Customize and Next again: the wizard's users still point beneath the mount this
    // page made, so the second Next must reuse it -- never tear it down and mount again. Picking
    // a DIFFERENT volume does replace it, and the old mount comes down only after the users were
    // rebuilt from the new one.
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());

    std::atomic<int> unmount_attempts{0};
    const OfflineMountOps mount_ops = countingMountOps(unmount_attempts);
    const OfflineVolumeSource second = makeSecondVolume();

    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) {
             return makeDiscovery({makeReadableVolume(), second});
         },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString& wanted) -> std::expected<OfflineVolumePrep, QString> {
             ++log.prepare_calls;
             log.prepared_volume = wanted;
             OfflineVolumePrep prep;
             prep.source = wanted == kGuidB ? second : makeReadableVolume();
             auto mount = OfflineVolumeMount::acquire(wanted, mount_ops);
             if (!mount) {
                 return std::unexpected(mount.error());
             }
             prep.mount.emplace(std::move(*mount));
             return prep;
         },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(nextCompletes(page));
    QCOMPARE(log.prepare_calls, 1);
    const QVector<UserProfile> first_users = wizard.scannedUsers();
    QCOMPARE(first_users.size(), 2);

    QVERIFY(page->validatePage());  // the second Next: no prepare, no teardown
    QCOMPARE(log.prepare_calls, 1);
    QCOMPARE(unmount_attempts.load(), 0);
    QVERIFY(page->preparedSource().has_value());
    QCOMPARE(wizard.scannedUsers().size(), first_users.size());

    page->volumeTable()->selectRow(1);  // another installation: this one is prepared instead
    QVERIFY(nextCompletes(page));
    QCOMPARE(log.prepare_calls, 2);
    QCOMPARE(log.prepared_volume, kGuidB);
    QTRY_COMPARE(unmount_attempts.load(), 1);  // the first came down; the second is still held
    QCOMPARE(page->preparedSource()->volume_name, kGuidB);
}

void TestOfflineSourceWizard::anotherRowNeverGetsThePreparedUsers() {
    // Volume A is prepared; the technician then picks volume B. B's rows must be B's folders,
    // never A's prepared (mounted) folders under B's name.
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    int scans = 0;
    page->setSeamsForTesting(twoVolumeSeams(scans));
    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(nextCompletes(page));
    QVERIFY(page->preparedSource().has_value());
    QVERIFY(wizard.scannedUsers().first().profile_path.startsWith(QStringLiteral("M:")));

    page->volumeTable()->selectRow(1);
    const QVector<UserProfile> users = wizard.scannedUsers();
    QVERIFY(!users.isEmpty());
    for (const UserProfile& user : users) {
        QVERIFY2(user.profile_path.startsWith(QStringLiteral("F:")), qPrintable(user.profile_path));
    }
}

void TestOfflineSourceWizard::rescanDropsThePreparedSource() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    int scans = 0;
    page->setSeamsForTesting(twoVolumeSeams(scans));
    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(nextCompletes(page));
    QVERIFY(page->preparedSource().has_value());

    QVERIFY(QMetaObject::invokeMethod(page, "onScanClicked"));
    QVERIFY(!page->preparedSource().has_value());  // dropped before the rescan starts
    QVERIFY(settle(page));
    QCOMPARE(scans, 2);
    QVERIFY(!page->preparedSource().has_value());
    for (const UserProfile& user : wizard.scannedUsers()) {
        QVERIFY2(!user.profile_path.startsWith(QStringLiteral("M:")),
                 qPrintable(user.profile_path));
    }
}

void TestOfflineSourceWizard::stoppedScanSaysSoInsteadOfNoInstallationFound() {
    // A stopped scan returns no volumes at all -- a half-walked volume reads as "0 rescuable" --
    // so the page must say it was stopped. Reporting "No other Windows installation was found"
    // would blame the technician's disk for a choice the technician made.
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    page->setSeamsForTesting({[&](bool, const OfflineScanCancel&) {
                                  OfflineSourceDiscovery stopped;
                                  stopped.cancelled = true;
                                  return stopped;
                              },
                              [&](const QString&, bool) { return OfflineVolumeSource{}; },
                              [&](const QString&) -> std::expected<OfflineVolumePrep, QString> {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [&](const QString&, const QString&) {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [](const QString&, QWidget*) { return std::optional<QString>{}; },
                              [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(page->statusText().contains(QStringLiteral("was stopped")));
    QVERIFY(!page->statusText().contains(QStringLiteral("No other Windows installation")));
    QCOMPARE(page->volumeTable()->rowCount(), 0);
    QVERIFY(!page->isComplete());  // there is no source to pick, which is why it is incomplete
}

void TestOfflineSourceWizard::stoppedRescanLeavesNoRowsFromTheDroppedList() {
    // Rescan lets go of the prepared source before it starts, so once it runs the rows on screen
    // are backed by nothing. A stop must then leave no rows at all: offering a volume whose
    // profiles and mount are gone would describe a rescue that cannot happen, and the status line
    // would be the only part of the page telling the truth.
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    int scans = 0;
    page->setSeamsForTesting(twoVolumeSeams(scans));
    page->initializePage();
    QVERIFY(settle(page));
    QCOMPARE(page->volumeTable()->rowCount(), 2);
    QVERIFY(page->profileTable()->rowCount() > 0);  // the rows a stop must not leave behind
    QVERIFY(!page->rescuableFolders().isEmpty());

    page->setSeamsForTesting({[&](bool, const OfflineScanCancel&) {
                                  ++scans;
                                  OfflineSourceDiscovery stopped;
                                  stopped.cancelled = true;
                                  return stopped;
                              },
                              [&](const QString&, bool) { return OfflineVolumeSource{}; },
                              [&](const QString&) -> std::expected<OfflineVolumePrep, QString> {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [&](const QString&, const QString&) {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [](const QString&, QWidget*) { return std::optional<QString>{}; },
                              [] { return true; }});
    QVERIFY(QMetaObject::invokeMethod(page, "onScanClicked"));
    QVERIFY(settle(page));
    QCOMPARE(scans, 2);
    QCOMPARE(page->volumeTable()->rowCount(), 0);
    // Emptying the volume table also refreshes the profile table through the selection change, so
    // this assert cannot tell the page's own clear apart from that signal. Both are cleared
    // explicitly: "no rows" is the page's invariant, not a side effect of a signal it does not own.
    QCOMPARE(page->profileTable()->rowCount(), 0);
    QVERIFY(page->rescuableFolders().isEmpty());
    QVERIFY(page->statusText().contains(QStringLiteral("was stopped")));
    QVERIFY(!page->isComplete());
    // Nothing was kept behind to paint again: coming back to this step scans instead of
    // re-showing a list whose prepared source was already let go.
    page->initializePage();
    QVERIFY(settle(page));
    QCOMPARE(scans, 3);
}

void TestOfflineSourceWizard::stoppedBackStopsTheRunningScan() {
    // Leaving the page abandons the visit, so its result is dropped either way; the walk must not
    // keep reading a dying disk for a page nobody will see again. cleanupPage is what the wizard
    // calls on Back, and this is the only test proving the request reaches the thread that is
    // still running after the widget that started it is gone.
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    std::atomic<bool> scan_started{false};
    std::atomic<bool> walk_saw_the_request{false};
    page->setSeamsForTesting({[&](bool, const OfflineScanCancel& cancelled) {
                                  scan_started = true;
                                  // Stands in for the walk: leaves at a check, the way the real
                                  // one does, and records that it was the page's check.
                                  for (int i = 0; i < 5000 && !(cancelled && cancelled()); ++i) {
                                      QThread::msleep(1);
                                  }
                                  walk_saw_the_request = cancelled && cancelled();
                                  OfflineSourceDiscovery stopped;
                                  stopped.cancelled = walk_saw_the_request.load();
                                  return stopped;
                              },
                              [&](const QString&, bool) { return OfflineVolumeSource{}; },
                              [&](const QString&) -> std::expected<OfflineVolumePrep, QString> {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [&](const QString&, const QString&) {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [](const QString&, QWidget*) { return std::optional<QString>{}; },
                              [] { return true; }});

    page->initializePage();
    QVERIFY(QTest::qWaitFor([&] { return scan_started.load(); }, 5000));
    QVERIFY(page->isBusy());
    page->cleanupPage();  // the technician pressed Back while the scan was walking
    QVERIFY(QTest::qWaitFor([&] { return walk_saw_the_request.load(); }, 5000));
    QVERIFY(!page->isBusy());
    // The abandoned result is dropped, and the page it belonged to is empty rather than populated.
    QCOMPARE(page->volumeTable()->rowCount(), 0);
    QVERIFY(!page->statusText().contains(QStringLiteral("was stopped")));
}

void TestOfflineSourceWizard::stopIsOfferedOnlyWhileScanningAndTheWalkSeesIt() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    QVERIFY(page->stopButton()->isHidden());  // nothing is running yet

    std::atomic<bool> scan_started{false};
    std::atomic<bool> walk_saw_the_request{false};
    page->setSeamsForTesting({[&](bool, const OfflineScanCancel& cancelled) {
                                  scan_started = true;
                                  // Stands in for the walk: leaves the way the real one does, at
                                  // a check, and records that it was the page's check.
                                  for (int i = 0; i < 5000 && !(cancelled && cancelled()); ++i) {
                                      QThread::msleep(1);
                                  }
                                  walk_saw_the_request = cancelled && cancelled();
                                  OfflineSourceDiscovery stopped;
                                  stopped.cancelled = walk_saw_the_request.load();
                                  return stopped;
                              },
                              [&](const QString&, bool) { return OfflineVolumeSource{}; },
                              [&](const QString&) -> std::expected<OfflineVolumePrep, QString> {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [&](const QString&, const QString&) {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [](const QString&, QWidget*) { return std::optional<QString>{}; },
                              [] { return true; }});

    page->initializePage();
    QVERIFY(QTest::qWaitFor([&] { return scan_started.load(); }, 5000));
    QVERIFY(page->isBusy());
    QVERIFY(!page->stopButton()->isHidden());
    QVERIFY(page->stopButton()->isEnabled());

    page->stopButton()->click();
    // The control answers the press itself: on a disk that takes minutes to leave a walk, a Stop
    // that looks untouched invites a second press that appears to have done nothing.
    QVERIFY(!page->stopButton()->isEnabled());
    QVERIFY(page->stopButton()->text().contains(QStringLiteral("Stopping")));
    QVERIFY(QTest::qWaitFor([&] { return walk_saw_the_request.load(); }, 5000));
    QVERIFY(settle(page));
    QVERIFY(!page->isBusy());
    // Idle again: the control is gone and cannot be pressed, so it never looks like a live Stop.
    QVERIFY(page->stopButton()->isHidden());
    QVERIFY(!page->stopButton()->isEnabled());
}

void TestOfflineSourceWizard::preparingRunsOffTheGuiThreadAndShowsBusy() {
    // Preparing loads the hives and, when the volume has no mount point, mounts it in this
    // process (up to 120 s), so it runs off the GUI thread: the page says it is busy, cannot be
    // completed, and refuses a second press.
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    QSemaphore release_prepare;
    QThread* prepare_thread = nullptr;
    QThread* scan_thread = nullptr;
    SeamLog log;
    page->setSeamsForTesting({[&](bool, const OfflineScanCancel&) {
                                  scan_thread = QThread::currentThread();
                                  return makeDiscovery({makeReadableVolume()});
                              },
                              [&](const QString&, bool) { return OfflineVolumeSource{}; },
                              [&](const QString&) {
                                  prepare_thread = QThread::currentThread();
                                  ++log.prepare_calls;
                                  release_prepare.acquire();
                                  OfflineVolumePrep prep;
                                  prep.source = makeReadableVolume();
                                  return prep;
                              },
                              [&](const QString&, const QString&) {
                                  return std::unexpected(QStringLiteral("must not run"));
                              },
                              [](const QString&, QWidget*) { return std::optional<QString>{}; },
                              [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(scan_thread != nullptr);
    QVERIFY(scan_thread != QThread::currentThread());
    QVERIFY(page->isComplete());

    QVERIFY(!page->validatePage());  // the prepare started; Next waits for it
    QVERIFY(page->isBusy());
    QVERIFY(!page->isComplete());
    QVERIFY(!page->volumeTable()->isEnabled());
    QVERIFY(!page->validatePage());  // a second press while busy starts nothing more
    QVERIFY(QTest::qWaitFor([&] { return log.prepare_calls == 1; }, 5000));

    release_prepare.release();
    QVERIFY(settle(page));
    QVERIFY(prepare_thread != nullptr);
    QVERIFY(prepare_thread != QThread::currentThread());
    QCOMPARE(log.prepare_calls, 1);
    QVERIFY(page->volumeTable()->isEnabled());
    QVERIFY(nextCompletes(page));
    QCOMPARE(page->sourceComputerName(), QStringLiteral("OLD-PC-NAME"));
}

void TestOfflineSourceWizard::skippedFolderCannotBeSelectedAndNeverReachesTheBackup() {
    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    SeamLog log;
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) { return makeDiscovery({makeReadableVolume()}); },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString&) {
             OfflineVolumePrep prep;
             prep.source = makeReadableVolume();
             return prep;
         },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return true; }});

    page->initializePage();
    QVERIFY(settle(page));
    QCOMPARE(page->profileTable()->rowCount(), 4);
    QCOMPARE(page->rescuableFolders(),
             QStringList({QStringLiteral("bob"), QStringLiteral("carol")}));

    // A folder that cannot go in carries no checkable box: unticking it is not the decision,
    // it cannot go in -- and the reason stands in its own column.
    for (int skipped_row : {2, 3}) {
        auto* skipped_check = page->profileTable()->item(skipped_row, 0);
        QVERIFY(!skipped_check->flags().testFlag(Qt::ItemIsUserCheckable));
        QCOMPARE(skipped_check->checkState(), Qt::Unchecked);
        QVERIFY(!page->profileTable()->item(skipped_row, 4)->text().isEmpty());
    }
    QVERIFY(page->profileTable()->item(2, 4)->text().contains(QStringLiteral("Built-in"),
                                                              Qt::CaseInsensitive));
    QVERIFY(page->profileTable()->item(3, 4)->text().contains(QStringLiteral("local accounts"),
                                                              Qt::CaseInsensitive));

    // Untick carol: only bob remains, and that is what the wizard carries forward.
    auto* carol_check = page->profileTable()->item(1, 0);
    carol_check->setCheckState(Qt::Unchecked);
    QVERIFY(page->isComplete());
    QVERIFY(nextCompletes(page));
    QCOMPARE(wizard.scannedUsers().size(), 2);  // both rescuable folders listed, honest selection
    int selected = 0;
    for (const UserProfile& user : wizard.scannedUsers()) {
        if (user.is_selected) {
            ++selected;
            QCOMPARE(user.username, QStringLiteral("bob"));
        }
    }
    QCOMPARE(selected, 1);
}

void TestOfflineSourceWizard::recoveryKeyDialogRefusesAWrongShapeWithoutClosing() {
    QVERIFY(BitLockerRecoveryKeyDialog::keyProblem(kTypedKey).isEmpty());
    QVERIFY(BitLockerRecoveryKeyDialog::keyProblem(QStringLiteral("00000-111111-222222-333333-"
                                                                  "444444-555555-666666-777777"))
                .contains(QStringLiteral("48")));
    QVERIFY(!BitLockerRecoveryKeyDialog::keyProblem(QStringLiteral("not a key")).isEmpty());

    BitLockerRecoveryKeyDialog dialog(QStringLiteral("Encrypted Disk"));
    dialog.findChild<QLineEdit*>()->setText(QStringLiteral("12345"));
    QMetaObject::invokeMethod(&dialog, "onAccept");
    QCOMPARE(dialog.result(), 0);  // refused on the spot: a bad key never leaves the window
    QCOMPARE(dialog.recoveryKey(), QString());
    auto* error = dialog.findChild<QLabel*>(QStringLiteral("bitlockerKeyError"));
    QVERIFY(error != nullptr);
    QVERIFY(error->text().contains(QStringLiteral("48")));
    // The reason must not repeat the digits that were typed.
    QVERIFY(!error->text().contains(QStringLiteral("12345")));

    dialog.findChild<QLineEdit*>()->setText(kTypedKey);
    QMetaObject::invokeMethod(&dialog, "onAccept");
    QCOMPARE(dialog.result(), QDialog::Accepted);
    QCOMPARE(dialog.recoveryKey(), kTypedKey);
}

void TestOfflineSourceWizard::manifestStampsTheOfflineMachineName() {
    // A this-PC run stamps this PC; an offline run must stamp the machine the files came FROM,
    // or the restore welcome page would call a dead laptop this machine.
    UserProfileBackupWizard this_pc;
    QCOMPARE(this_pc.manifestSourceMachine(), QSysInfo::machineHostName());

    UserProfileBackupWizard wizard;
    auto* page = offlinePage(wizard);
    page->setSeamsForTesting(
        {[&](bool, const OfflineScanCancel&) { return makeDiscovery({makeReadableVolume()}); },
         [&](const QString&, bool) { return OfflineVolumeSource{}; },
         [&](const QString&) {
             OfflineVolumePrep prep;
             prep.source = makeReadableVolume();
             return prep;
         },
         [&](const QString&, const QString&) {
             return std::unexpected(QStringLiteral("must not run"));
         },
         [](const QString&, QWidget*) { return std::optional<QString>{}; },
         [] { return true; }});
    page->initializePage();
    QVERIFY(settle(page));
    QVERIFY(nextCompletes(page));
    QCOMPARE(wizard.offlineSourceName(), QStringLiteral("OLD-PC-NAME"));
    QCOMPARE(wizard.manifestSourceMachine(), QStringLiteral("OLD-PC-NAME"));
}

QTEST_MAIN(TestOfflineSourceWizard)
#include "test_user_profile_backup_offline_source.moc"
