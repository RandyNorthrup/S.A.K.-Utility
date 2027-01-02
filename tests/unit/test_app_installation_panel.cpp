// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_app_installation_panel.cpp
/// @brief App Installation is built the same way in every run mode.

#include "sak/app_installation_panel.h"
#include "sak/app_installation_worker.h"
#include "sak/chocolatey_manager.h"
#include "sak/migration_report.h"
#include "sak/offline_deployment_worker.h"
#include "sak/package_internalization_engine.h"
#include "sak/process_runner.h"
#include "sak/style_constants.h"
#include "sak/thread_custody.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include <algorithm>
#include <atomic>
#include <limits>
#include <optional>

namespace {

constexpr int kDialogPollMs = 20;
constexpr int kDialogTimeoutMs = 5000;
// The smallest screen the app is laid out for.
constexpr int kSmallScreenWidth = 1024;
constexpr int kSmallScreenHeight = 768;

/// Records and dismisses the next message box that opens. Polls, because the box runs its own
/// nested event loop inside the click that opened it.
class MessageBoxRecorder : public QObject {
public:
    MessageBoxRecorder() {
        m_timer.setInterval(kDialogPollMs);
        connect(&m_timer, &QTimer::timeout, this, [this]() { closeIfOpen(); });
        m_timer.start();
        m_deadline.start();
    }
    QString text;
    QString title;
    QSize size;
    QMessageBox::Icon icon{QMessageBox::NoIcon};
    bool seen{false};

private:
    void closeIfOpen() {
        if (m_deadline.elapsed() > kDialogTimeoutMs) {
            m_timer.stop();
            return;
        }
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box == nullptr) {
            return;
        }
        text = box->text();
        title = box->windowTitle();
        size = box->frameGeometry().size();
        icon = box->icon();
        seen = true;
        m_timer.stop();
        box->done(QMessageBox::Ok);
    }
    QTimer m_timer;
    QElapsedTimer m_deadline;
};

// The online and offline tabs each have a "Search Packages" button; the tooltip tells them apart.
QPushButton* onlineSearchButton(const QWidget& root) {
    const auto buttons = root.findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button->accessibleName() == QStringLiteral("Search Packages") &&
            button->toolTip() == QStringLiteral("Search the Chocolatey repository")) {
            return button;
        }
    }
    return nullptr;
}

/// A free-space reading that Windows could not make.
qint64 freeSpaceUnknown(const QString& /*folder*/) {
    return -1;
}

}  // namespace

class AppInstallationPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();
    void startupWorkRunsInEveryMode_data();
    void startupWorkRunsInEveryMode();
    void offlineBundleNamesWhatFailedAndEndsTheProgress();
    void offlineFailureTextNeverWidensThePage();
    void offlineRefusalIsSaidInView_data();
    void offlineRefusalIsSaidInView();
    void offlineDeployFillsOnlyItsBuildButton();
    void anOnlineRunThatInstalledNothingLeavesNoProgressBar();
    void teardownLeavesARunningSearchToCustody();
    void teardownLeavesARunningInstallQueueToCustody();
    void teardownLeavesARunningOfflineInstallToCustody();
    void uninstallSelectedFollowsTheSelectionAndAnyRunningOperation();
    void noElevationBannerAboveTheTabs();
    void aPublisherIsNamedByTheWholePackageId_data();
    void aPublisherIsNamedByTheWholePackageId();
};

void AppInstallationPanelTests::cleanup() {
    qApp->setProperty("sakStartupSmokeTest", QVariant());
    qApp->setProperty("sakAccessibilityAudit", QVariant());
}

// A publisher was guessed from an id's first letters, so KeePassXC was by KeePass's author and
// TeamSpeak by Microsoft (screen check, 2027-01-01). It is named for the package itself and for
// Chocolatey's own variants of it; for any other it is left empty.
void AppInstallationPanelTests::aPublisherIsNamedByTheWholePackageId_data() {
    QTest::addColumn<QString>("package_id");
    QTest::addColumn<QString>("publisher");
    const auto row = [](const char* id, const char* publisher) {
        QTest::newRow(id) << QString::fromLatin1(id) << QString::fromLatin1(publisher);
    };
    row("keepass", "Dominik Reichl");
    row("keepassxc", "KeePassXC Team");
    row("teamspeak", "TeamSpeak Systems");
    row("GoogleChrome", "Google");
    row("vlc.install", "VideoLAN");
    row("7zip.portable", "Igor Pavlov");
    row("python313", "Python Software Foundation");
    row("sublimetext4", "Sublime HQ");
    row("git-cola", "");
    row("vlc-nightly", "");
    row("steamcmd", "");
    row("313", "");
    row("", "");
}

void AppInstallationPanelTests::aPublisherIsNamedByTheWholePackageId() {
    QFETCH(QString, package_id);
    QFETCH(QString, publisher);
    QCOMPARE(sak::AppInstallationPanel::lookupPublisher(package_id), publisher);
}

void AppInstallationPanelTests::startupWorkRunsInEveryMode_data() {
    QTest::addColumn<QByteArray>("mode");
    QTest::newRow("interactive") << QByteArray();
    QTest::newRow("startup smoke") << QByteArray("sakStartupSmokeTest");
    QTest::newRow("accessibility audit") << QByteArray("sakAccessibilityAudit");
}

// The accessibility audit used to stop the panel's constructor after its widgets were built:
// no signal connections and no Chocolatey initialization, so the gate that exists to look at
// the startup a user gets looked at a panel whose buttons did nothing. A Search click with an
// empty query proves both now run in every mode: the click reaches onSearch only through
// setupConnections, and onSearch asks for a search term only once the bundled choco.exe
// (staged beside every test executable) has been initialized; without it the answer is
// "Chocolatey is not initialized".
void AppInstallationPanelTests::startupWorkRunsInEveryMode() {
    QFETCH(QByteArray, mode);
    if (!mode.isEmpty()) {
        qApp->setProperty(mode.constData(), true);
    }
    sak::AppInstallationPanel panel;
    QPushButton* search = onlineSearchButton(panel);
    QVERIFY(search != nullptr);

    MessageBoxRecorder recorder;
    search->click();
    QTRY_VERIFY_WITH_TIMEOUT(recorder.seen, kDialogTimeoutMs);
    QCOMPARE(recorder.text, QStringLiteral("Please enter a search term."));
}

// "Complete: 9 succeeded, 1 failed" without saying which package or why, and the status-bar
// progress left at 80%, because it follows successes and the run had a failure.
void AppInstallationPanelTests::offlineBundleNamesWhatFailedAndEndsTheProgress() {
    sak::AppInstallationPanel panel;
    QSignalSpy progress(&panel, &sak::AppInstallationPanel::progressUpdated);
    QSignalSpy status_bar(&panel, &sak::AppInstallationPanel::statusMessage);
    Q_EMIT panel.m_offline_worker->operationStarted(10);
    Q_EMIT panel.m_offline_worker->batchProgress(8, 10, QStringLiteral("vlc"));
    Q_EMIT panel.m_offline_worker->packageProgress(QStringLiteral("adobereader"),
                                                   false,
                                                   QStringLiteral("Download failed: HTTP 404"));
    sak::BatchStats stats;
    stats.total = 10;
    stats.completed = 9;
    stats.failed = 1;
    MessageBoxRecorder recorder;
    Q_EMIT panel.m_offline_worker->operationCompleted(stats);

    const QString status = panel.m_offlineStatusLabel->text();
    QVERIFY2(status.startsWith(QStringLiteral("Incomplete: 9 succeeded, 1 failed")),
             qPrintable(status));
    QVERIFY2(status.contains(QStringLiteral("adobereader (Download failed: HTTP 404)")),
             qPrintable(status));
    QVERIFY(!progress.isEmpty());
    const auto last = progress.last();
    QCOMPARE(last.at(0).toInt(), last.at(1).toInt());
    // The label is below the buttons, out of view at 1280x860: a run with a failure says so in a
    // warning box too (fix batch 4, A).
    QVERIFY(recorder.seen);
    QCOMPARE(recorder.icon, QMessageBox::Warning);
    QCOMPARE(recorder.text, status);
    // Fix batch 5 (E): the box names what failed and why; the status bar says the counts under
    // the action's name. With the names too, it ran past the bar's first permanent widget.
    QVERIFY(!status_bar.isEmpty());
    QCOMPARE(status_bar.last().at(0).toString(),
             QStringLiteral("Offline Deploy: 9 succeeded, 1 failed"));
}

// Review 3 (RG1): the failure named in the status label carried a download URL, and unwrapped at
// its own width it made Offline Deploy about 2200 px wide, with its buttons off screen.
void AppInstallationPanelTests::offlineFailureTextNeverWidensThePage() {
    sak::AppInstallationPanel panel;
    panel.resize(1280, 800);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    for (int index = 0; index < panel.m_tabWidget->count(); ++index) {
        if (panel.m_tabWidget->tabText(index) == QStringLiteral("Offline Deploy")) {
            panel.m_tabWidget->setCurrentIndex(index);
        }
    }
    QCOMPARE(panel.m_tabWidget->tabText(panel.m_tabWidget->currentIndex()),
             QStringLiteral("Offline Deploy"));
    // The page as a scroll area holds it: its minimum width is what the horizontal bar shows.
    QWidget* page = panel.m_offlineStatusLabel;
    while (page->parentWidget() != nullptr &&
           qobject_cast<QScrollArea*>(page->parentWidget()->parentWidget()) == nullptr) {
        page = page->parentWidget();
    }
    const int before = page->minimumSizeHint().width();

    Q_EMIT panel.m_offline_worker->operationStarted(2);
    Q_EMIT panel.m_offline_worker->packageProgress(
        QStringLiteral("adobereader"),
        false,
        QStringLiteral("Not bundled: the installer at "
                       "https://ardownload3.adobe.com/pub/adobe/acrobat/win/AcrobatDC/2500120756/"
                       "AcroRdrDCx642500120756_MUI.exe does not match the SHA-256 checksum the "
                       "adobereader package declares, so it was left out of the bundle"));
    sak::BatchStats stats;
    stats.total = 2;
    stats.completed = 1;
    stats.failed = 1;
    MessageBoxRecorder recorder;
    Q_EMIT panel.m_offline_worker->operationCompleted(stats);
    QCoreApplication::processEvents();

    QVERIFY(recorder.seen);
    QVERIFY(panel.m_offlineStatusLabel->isVisible());
    QVERIFY(panel.m_offlineStatusLabel->toolTip().contains(QStringLiteral("AcroRdrDCx64")));
    const int after = page->minimumSizeHint().width();
    QVERIFY2(after <= before, qPrintable(QStringLiteral("%1 -> %2 px").arg(before).arg(after)));
}

void AppInstallationPanelTests::offlineRefusalIsSaidInView_data() {
    QTest::addColumn<QString>("action");
    QTest::addColumn<bool>("space_unknown");
    QTest::addColumn<QString>("reason");
    QTest::addColumn<QString>("status_lead");
    QTest::newRow("Build Offline Bundle, short of space")
        << QStringLiteral("Build Offline Bundle") << false
        << QStringLiteral("Not enough free space for the work files")
        << QStringLiteral("not enough free space on ");
    QTest::newRow("Build Offline Bundle, free space unknown")
        << QStringLiteral("Build Offline Bundle") << true
        << QStringLiteral("could not tell how much free space")
        << QStringLiteral("cannot read free space on ");
    QTest::newRow("Direct Download, short of space")
        << QStringLiteral("Direct Download") << false
        << QStringLiteral("Not enough free space for the work files")
        << QStringLiteral("not enough free space on ");
    QTest::newRow("Install from Bundle, unreadable manifest")
        << QStringLiteral("Install from Bundle") << false
        << QStringLiteral("Manifest is empty or unreadable")
        << QStringLiteral("Manifest is empty or unreadable");
}

// Fix batch 4 (A): Build Offline Bundle refused for want of space, and said so only in the log and
// in a "Failed:" line below the buttons, out of view at 1280x860, while the status bar read
// "Ready". A refused or failed run is now reported as Partition Manager and the network panel
// report one: a warning box titled with the action, which needs no scrolling at 1024x768, and the
// status bar. The box names the drive and S.A.K.'s work folder; the log keeps the folder itself.
void AppInstallationPanelTests::offlineRefusalIsSaidInView() {
    QFETCH(QString, action);
    QFETCH(bool, space_unknown);
    QFETCH(QString, reason);
    QFETCH(QString, status_lead);
    QTemporaryDir out;
    QVERIFY(out.isValid());
    const auto previous = sak::PackageInternalizationEngine::setFreeSpaceProbeForTesting(
        space_unknown ? sak::PackageInternalizationEngine::FreeSpaceProbe(freeSpaceUnknown)
                      : sak::PackageInternalizationEngine::FreeSpaceProbe());
    const auto restore = qScopeGuard([&previous] {
        (void)sak::PackageInternalizationEngine::setFreeSpaceProbeForTesting(previous);
    });
    sak::AppInstallationPanel panel;
    panel.resize(kSmallScreenWidth, kSmallScreenHeight);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* item = new QListWidgetItem(QStringLiteral("sak-no-such-package-for-tests"),
                                     panel.m_offlineListWidget);
    item->setData(Qt::UserRole, QStringLiteral("sak-no-such-package-for-tests"));
    item->setData(Qt::UserRole + 1, QStringLiteral("1.0.0"));
    panel.m_offline_worker->setMinimumWorkSpaceForTesting(std::numeric_limits<qint64>::max());
    QSignalSpy status(&panel, &sak::AppInstallationPanel::statusMessage);
    QSignalSpy logged(&panel, &sak::AppInstallationPanel::logOutput);
    QSignalSpy progress(&panel, &sak::AppInstallationPanel::progressUpdated);
    QSignalSpy reset(&panel, &sak::AppInstallationPanel::progressReset);

    MessageBoxRecorder recorder;
    if (action == panel.m_buildBundleButton->text()) {
        panel.startBuildBundle(out.path());
    } else if (action == panel.m_directDownloadButton->text()) {
        panel.startDirectDownload(out.filePath(QStringLiteral("installers")));
    } else {
        panel.startInstallFromBundle(out.filePath(QStringLiteral("no-such-manifest.json")),
                                     out.path());
    }
    QTRY_VERIFY_WITH_TIMEOUT(recorder.seen, kDialogTimeoutMs);

    QCOMPARE(recorder.title, action);
    QCOMPARE(recorder.icon, QMessageBox::Warning);
    QVERIFY2(recorder.text.contains(reason), qPrintable(recorder.text));
    QVERIFY2(
        recorder.size.width() <= kSmallScreenWidth && recorder.size.height() <= kSmallScreenHeight,
        qPrintable(QStringLiteral("%1x%2").arg(recorder.size.width()).arg(recorder.size.height())));
    const QString run_folder = QDir::toNativeSeparators(QDir::tempPath());
    QVERIFY2(!recorder.text.contains(run_folder, Qt::CaseInsensitive), qPrintable(recorder.text));
    // The status bar says the refusal's short form, which fits at 1024 px (test_main_window_help
    // measures it); the box says it whole (fix batch 5, E).
    QVERIFY(!status.isEmpty());
    const QString status_text = status.last().at(0).toString();
    QVERIFY2(status_text.startsWith(action + QStringLiteral(": ") + status_lead),
             qPrintable(status_text));
    QVERIFY2(status_text == sak::AppInstallationPanel::offlineErrorStatus(action, recorder.text),
             qPrintable(status_text));
    if (reason.contains(QStringLiteral("free space"))) {
        QVERIFY2(recorder.text.contains(QStringLiteral("S.A.K.'s work folder is on ")),
                 qPrintable(recorder.text));
        const bool folder_logged = std::ranges::any_of(logged, [&run_folder](const auto& line) {
            return line.at(0).toString().contains(run_folder, Qt::CaseInsensitive);
        });
        QVERIFY2(folder_logged, "the log does not have S.A.K.'s work folder");
    }
    QVERIFY(!panel.packageOperationInFlight());
    // Fix batch 5 (F): nothing ran, so the status bar's bar is reset, as when idle. It was ended
    // at its maximum, and read 100%: the worker says a run started before it checks the space.
    QCOMPARE(reset.count(), 1);
    QVERIFY(std::ranges::none_of(progress, [](const QList<QVariant>& arguments) {
        return arguments.at(1).toInt() > 0 && arguments.at(0).toInt() >= arguments.at(1).toInt();
    }));
}

// Fix batch 5 (F): an online install whose every entry was skipped left the status bar's bar
// busy, as its start sent a run of none; one canceled before its first package ended it full.
// A run that installed nothing resets the bar, as when idle; one that installed ends as before.
void AppInstallationPanelTests::anOnlineRunThatInstalledNothingLeavesNoProgressBar() {
    sak::AppInstallationPanel panel;
    QSignalSpy reset(&panel, &sak::AppInstallationPanel::progressReset);
    QTimer closer;
    closer.setInterval(kDialogPollMs);
    connect(&closer, &QTimer::timeout, &panel, []() {
        if (auto* summary = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            summary->reject();
        }
    });
    closer.start();
    Q_EMIT panel.m_worker->migrationStarted(0);
    Q_EMIT panel.m_worker->migrationCompleted(sak::AppInstallationWorker::Stats{});
    QCOMPARE(reset.count(), 1);
    sak::AppInstallationWorker::Stats installed;
    installed.total = 1;
    installed.success = 1;
    Q_EMIT panel.m_worker->migrationCompleted(installed);
    QCOMPARE(reset.count(), 1);
}

// Review 5 (Z6e): Offline Deploy's "Install from Bundle" was a second filled button, green with
// white at 4.2:1, beside the filled Build Offline Bundle. Build is the tab's one filled button;
// Direct Download and Install from Bundle are secondary, enabled or not.
void AppInstallationPanelTests::offlineDeployFillsOnlyItsBuildButton() {
    sak::AppInstallationPanel panel;
    QCOMPARE(panel.m_buildBundleButton->styleSheet(), sak::ui::kPrimaryButtonStyle);
    QCOMPARE(panel.m_installFromBundleButton->styleSheet(), sak::ui::kSecondaryButtonStyle);
}

// Teardown joined the search futures on the GUI thread without bound, and their tasks reached the
// panel through `this`. A search stuck in choco now leaves teardown at once: it is canceled and
// kept, with the manager it uses, in custody until it returns.
void AppInstallationPanelTests::teardownLeavesARunningSearchToCustody() {
    constexpr qint64 kSafetyMs = 60'000;
    constexpr int kReapTimeoutMs = 60'000;
    std::atomic<bool> entered{false};
    std::atomic<bool> may_return{false};
    std::atomic<bool> returned{false};
    // A choco search that does not return until the test lets it: a process stuck past its
    // own cancel.
    const sak::ScopedProcessFaultInjector stuck_search(
        [&entered, &may_return, &returned](
            const QString&, const QStringList& args) -> std::optional<sak::ProcessResult> {
            if (!args.contains(QStringLiteral("search"))) {
                return std::nullopt;
            }
            entered.store(true);
            QElapsedTimer safety;
            safety.start();
            while (!may_return.load() && safety.elapsed() < kSafetyMs) {
                QThread::msleep(5);
            }
            returned.store(true);
            return sak::ProcessResult{};
        });
    auto panel = std::make_unique<sak::AppInstallationPanel>();
    QVERIFY2(panel->m_choco_manager->isInitialized(), "the staged choco.exe did not initialize");
    QPointer<sak::ChocolateyManager> manager(panel->m_choco_manager.get());
    panel->m_searchEdit->setText(QStringLiteral("git"));
    panel->onSearch();
    QTRY_VERIFY_WITH_TIMEOUT(entered.load(), kReapTimeoutMs);

    const int custody_before = sak::ThreadCustody::retainedCount();
    panel.reset();
    QVERIFY2(!returned.load(), "teardown waited for the search");
    QCOMPARE(sak::ThreadCustody::retainedCount(), custody_before + 1);
    QVERIFY2(!manager.isNull(), "the manager was freed underneath its running search");

    may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(sak::ThreadCustody::retainedCount(), custody_before, kReapTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(manager.isNull(), kReapTimeoutMs);
}

// The install worker's destructor joined its queue on the GUI thread without bound once the panel
// let go of it, and the queue's task reaches the worker through `this`. A queue still installing
// at teardown now stays, with the worker, in custody until it returns.
void AppInstallationPanelTests::teardownLeavesARunningInstallQueueToCustody() {
    constexpr qint64 kSafetyMs = 60'000;
    constexpr int kEnterTimeoutMs = 60'000;
    constexpr int kReapTimeoutMs = 60'000;
    std::atomic<bool> entered{false};
    std::atomic<bool> may_return{false};
    std::atomic<bool> returned{false};
    // A choco install that does not return until the test lets it.
    const sak::ScopedProcessFaultInjector stuck_install(
        [&entered, &may_return, &returned](
            const QString&, const QStringList& args) -> std::optional<sak::ProcessResult> {
            if (!args.contains(QStringLiteral("install"))) {
                return std::nullopt;
            }
            entered.store(true);
            QElapsedTimer safety;
            safety.start();
            while (!may_return.load() && safety.elapsed() < kSafetyMs) {
                QThread::msleep(5);
            }
            returned.store(true);
            return sak::ProcessResult{};
        });
    auto panel = std::make_unique<sak::AppInstallationPanel>();
    QPointer<sak::AppInstallationWorker> worker(panel->m_worker.get());
    auto report = std::make_shared<sak::MigrationReport>();
    sak::MigrationReport::MigrationEntry entry;
    entry.app_name = QStringLiteral("L2 Test App");
    entry.choco_package = QStringLiteral("l2-test-package");
    entry.selected = true;
    entry.available = true;
    entry.status = QStringLiteral("pending");
    report->addEntry(entry);
    QCOMPARE(panel->m_worker->startMigration(report, 1), 1);
    QTRY_VERIFY_WITH_TIMEOUT(entered.load(), kEnterTimeoutMs);

    const int custody_before = sak::ThreadCustody::retainedCount();
    panel.reset();
    QVERIFY2(!returned.load(), "teardown waited for the install queue");
    QCOMPARE(sak::ThreadCustody::retainedCount(), custody_before + 1);
    QVERIFY2(!worker.isNull(), "the worker was freed underneath its running queue");

    may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(sak::ThreadCustody::retainedCount(), custody_before, kReapTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(worker.isNull(), kReapTimeoutMs);
}

// The offline deployment worker's destructor joined its operation on the GUI thread without bound
// once the panel let go of it, and the operation reaches the worker through `this`. An offline
// install stuck in choco at teardown now stays, with the worker, in custody until it returns.
void AppInstallationPanelTests::teardownLeavesARunningOfflineInstallToCustody() {
    constexpr qint64 kSafetyMs = 60'000;
    constexpr int kEnterTimeoutMs = 60'000;
    constexpr int kReapTimeoutMs = 60'000;
    std::atomic<bool> entered{false};
    std::atomic<bool> may_return{false};
    std::atomic<bool> returned{false};
    const sak::ScopedProcessFaultInjector stuck_install(
        [&entered, &may_return, &returned](
            const QString&, const QStringList& args) -> std::optional<sak::ProcessResult> {
            if (!args.contains(QStringLiteral("install"))) {
                return std::nullopt;
            }
            entered.store(true);
            QElapsedTimer safety;
            safety.start();
            while (!may_return.load() && safety.elapsed() < kSafetyMs) {
                QThread::msleep(5);
            }
            returned.store(true);
            return sak::ProcessResult{};
        });
    // A Thin Bundle of one package: its install is one choco install from the feed.
    QTemporaryDir bundle;
    QVERIFY(bundle.isValid());
    const QString manifest = bundle.filePath(QStringLiteral("manifest.json"));
    {
        QFile file(manifest);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(
            "{\"manifest_version\":\"1.0\",\"payload_mode\":\"list\","
            "\"packages\":[{\"package_id\":\"7zip\",\"version\":\"24.0\"}]}");
    }
    auto panel = std::make_unique<sak::AppInstallationPanel>();
    QPointer<sak::OfflineDeploymentWorker> worker(panel->m_offline_worker.get());
    panel->m_offline_worker->installFromBundle(manifest, QString(), false);
    QTRY_VERIFY_WITH_TIMEOUT(entered.load(), kEnterTimeoutMs);

    const int custody_before = sak::ThreadCustody::retainedCount();
    panel.reset();
    QVERIFY2(!returned.load(), "teardown waited for the offline install");
    QCOMPARE(sak::ThreadCustody::retainedCount(), custody_before + 1);
    QVERIFY2(!worker.isNull(), "the worker was freed underneath its running install");

    may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(sak::ThreadCustody::retainedCount(), custody_before, kReapTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(worker.isNull(), kReapTimeoutMs);
}

// L5's live run (v0.9.3): Application Management could install a Chocolatey package but not
// uninstall one. The button acts on the selected search result, and like every package control it
// is off while any package operation runs (an uninstall included).
void AppInstallationPanelTests::uninstallSelectedFollowsTheSelectionAndAnyRunningOperation() {
    sak::AppInstallationPanel panel;
    QVERIFY(panel.m_uninstall_selected_button != nullptr);
    QVERIFY(!panel.m_uninstall_selected_button->isEnabled());
    QList<QStandardItem*> row;
    for (int column = 0; column < panel.m_onlineResultsModel->columnCount(); ++column) {
        row.append(new QStandardItem(column == 0 ? QStringLiteral("jq") : QString()));
    }
    panel.m_onlineResultsModel->appendRow(row);
    panel.m_onlineResultsTable->selectRow(0);
    QVERIFY(panel.m_uninstall_selected_button->isEnabled());

    panel.m_uninstall_in_progress = true;
    QVERIFY(panel.packageOperationInFlight());
    panel.refreshPackageOperationControls();
    QVERIFY(!panel.m_uninstall_selected_button->isEnabled());
    QVERIFY(!panel.m_addToQueueButton->isEnabled());

    // When it ends, the row is still selected and its buttons come back (the live run found them
    // left off until the selection changed).
    panel.m_uninstall_in_progress = false;
    panel.refreshPackageOperationControls();
    QVERIFY(panel.m_uninstall_selected_button->isEnabled());
    QVERIFY(panel.m_addToQueueButton->isEnabled());
}

// The "Some operations on this tab require administrator privileges" banner above the tabs is gone
// (owner, 2026-11-19): the status bar's elevation indicator and Run as Admin say it. It showed only
// when not elevated, so the text is checked too: that holds on an elevated run as well.
void AppInstallationPanelTests::noElevationBannerAboveTheTabs() {
    sak::AppInstallationPanel panel;
    QVERIFY(panel.findChild<QWidget*>(QStringLiteral("elevationBanner")) == nullptr);
    for (const QLabel* label : panel.findChildren<QLabel*>()) {
        QVERIFY2(!label->text().contains(QStringLiteral("require administrator")),
                 qPrintable(label->text()));
    }
}

QTEST_MAIN(AppInstallationPanelTests)
#include "test_app_installation_panel.moc"
