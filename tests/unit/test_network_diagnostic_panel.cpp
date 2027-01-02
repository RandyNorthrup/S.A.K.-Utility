// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_network_diagnostic_panel.cpp
/// @brief The Network panel's start-up adapter scan runs, off-thread, in every run mode.

#include "sak/accessible_name_rule.h"
#include "sak/bandwidth_tester.h"
#include "sak/elevation_manager.h"
#include "sak/network_diagnostic_controller.h"
#include "sak/network_diagnostic_panel.h"
#include "sak/panel_chrome.h"
#include "sak/portable_settings.h"
#include "sak/process_runner.h"
#include "sak/quick_action_controller.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/windows11_theme.h"

#include "../support/junction_fixture.h"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QtTest/QtTest>

#include <memory>

namespace {
// One read-only adapter enumeration (GetAdaptersAddresses plus the per-adapter details). Its
// disabled-adapter list is a PowerShell query with a 30 s budget of its own
// (network_adapter_inspector.cpp kDisabledAdaptersTimeoutMs), so a 30 s wait here could run out
// before the scan did: it did, twice, on loaded testpc2 (2026-11-21, a 151 s run). Three times that
// ceiling.
constexpr int kAdapterScanTimeoutMs = 90'000;
constexpr int kDialogPollMs = 20;
constexpr int kDialogTimeoutMs = 30'000;
constexpr int kReportTimeoutMs = 30'000;
// A refused loopback connection or a missing tool ends at once; this bounds a slow test machine.
constexpr int kIperfRefusedTimeoutMs = 30'000;

QPushButton* reportButton(const QWidget& panel) {
    const auto buttons = panel.findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button->text() == QStringLiteral("Generate Report...")) {
            return button;
        }
    }
    return nullptr;
}

/// Answers the two dialogs Generate Report opens, in order. Polls, because each one runs its own
/// nested event loop inside the click that opened it.
class ReportDialogDriver : public QObject {
public:
    explicit ReportDialogDriver(QString report_path) : m_report_path(std::move(report_path)) {
        m_timer.setInterval(kDialogPollMs);
        connect(&m_timer, &QTimer::timeout, this, [this]() { answerOpenDialog(); });
        m_timer.start();
        QTimer::singleShot(kDialogTimeoutMs, &m_timer, &QTimer::stop);
    }
    bool details_answered{false};
    bool file_answered{false};
    bool saw_message_box{false};

private:
    void answerOpenDialog() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* file_dialog = qobject_cast<QFileDialog*>(modal)) {
            // As a technician does: the folder, then the name typed over the suggested one.
            // selectFile() leaves the suggested name in place on this dialog.
            const QFileInfo target(m_report_path);
            file_dialog->setDirectory(target.absolutePath());
            auto* name_edit = file_dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
            if (name_edit == nullptr) {
                return;
            }
            name_edit->setText(target.fileName());
            file_answered = true;
            // QFileDialog::accept is protected; through QDialog it still dispatches to it.
            static_cast<QDialog*>(file_dialog)->accept();
            return;
        }
        if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            saw_message_box = true;
            box->accept();
            return;
        }
        auto* dialog = qobject_cast<QDialog*>(modal);
        if (dialog == nullptr || details_answered) {
            return;
        }
        fillDetails(*dialog);
        details_answered = true;
        dialog->accept();
    }

    static void fillDetails(QDialog& dialog) {
        const auto edits = dialog.findChildren<QLineEdit*>();
        for (QLineEdit* edit : edits) {
            if (edit->accessibleName() == QStringLiteral("Technician Name")) {
                edit->setText(QStringLiteral("Pat Tech"));
            } else if (edit->accessibleName() == QStringLiteral("Ticket Number")) {
                edit->setText(QStringLiteral("TKT-4242"));
            }
        }
        auto* notes = dialog.findChild<QTextEdit*>();
        if (notes != nullptr) {
            notes->setPlainText(QStringLiteral("Note for the customer"));
        }
    }

    QString m_report_path;
    QTimer m_timer;
};

/// Stands in for the PowerShell scans and netsh, so a click on an adapter's menu goes all the way
/// through and nothing on this PC is read or changed.
class FakeAdapterCommands {
public:
    FakeAdapterCommands()
        : m_injector([this](const QString& program,
                            const QStringList& args) -> std::optional<sak::ProcessResult> {
            return answer(program, args);
        }) {}

    [[nodiscard]] QList<QStringList> netshCalls() const { return m_netsh_calls; }

private:
    std::optional<sak::ProcessResult> answer(const QString& program, const QStringList& args) {
        sak::ProcessResult result;
        result.exit_code = 0;
        if (program.endsWith(QStringLiteral("netsh.exe"), Qt::CaseInsensitive)) {
            m_netsh_calls.append(args);
            result.std_out = QStringLiteral("Ok.");
            return result;
        }
        const QString script = args.join(QLatin1Char(' '));
        if (script.contains(QStringLiteral("Get-NetIPConfiguration"))) {
            result.std_out = QStringLiteral(
                R"([{"Name":"Ethernet","Dhcp":"Disabled","IPv4":"192.168.1.50","Prefix":24,)"
                R"("Gateway":"192.168.1.1","Dns":["1.1.1.1"]},)"
                R"({"Name":"Wi-Fi","Dhcp":"Enabled","IPv4":"10.0.0.9","Prefix":16,)"
                R"("Gateway":"10.0.0.1","Dns":["10.0.0.1"]}])");
            return result;
        }
        if (script.contains(QStringLiteral("Get-NetAdapter"))) {
            result.std_out = QStringLiteral(R"(["Ethernet","Wi-Fi"])");
            return result;
        }
        return std::nullopt;
    }

    QList<QStringList> m_netsh_calls;
    sak::ScopedProcessFaultInjector m_injector;
};

/// A diagnostic the test holds running: the DNS cache read (its one PowerShell call) waits in its
/// worker until release(), then answers an empty cache. Only that call is held; every other launch
/// takes its usual path.
class HeldDnsCacheRead {
public:
    HeldDnsCacheRead()
        : m_injector(
              [this](const QString&, const QStringList& args) -> std::optional<sak::ProcessResult> {
                  if (!args.join(QLatin1Char(' ')).contains(QStringLiteral("Get-DnsClientCache"))) {
                      return std::nullopt;
                  }
                  m_entered.release();
                  m_released.acquire();
                  sak::ProcessResult result;
                  result.exit_code = 0;
                  result.std_out = QStringLiteral("[]");
                  return result;
              }) {}
    ~HeldDnsCacheRead() { release(); }
    HeldDnsCacheRead(const HeldDnsCacheRead&) = delete;
    HeldDnsCacheRead& operator=(const HeldDnsCacheRead&) = delete;
    HeldDnsCacheRead(HeldDnsCacheRead&&) = delete;
    HeldDnsCacheRead& operator=(HeldDnsCacheRead&&) = delete;

    /// True once the read has reached its worker and is waiting there.
    [[nodiscard]] bool waitUntilHeld(int timeout_ms) { return m_entered.tryAcquire(1, timeout_ms); }
    void release() {
        if (!m_let_go) {
            m_let_go = true;
            m_released.release();
        }
    }

private:
    QSemaphore m_entered;
    QSemaphore m_released;
    bool m_let_go{false};
    sak::ScopedProcessFaultInjector m_injector;
};

/// Answers what Backup Settings and Restore Settings open: the file, the target adapter, and the
/// boxes that confirm and report. Polls, because each runs its own event loop inside the click.
class AdapterDialogDriver : public QObject {
public:
    AdapterDialogDriver(QString path, QMessageBox::StandardButton confirm_with)
        : m_path(std::move(path)), m_confirm_with(confirm_with) {
        m_timer.setInterval(kDialogPollMs);
        connect(&m_timer, &QTimer::timeout, this, [this]() { answerOpenDialog(); });
        m_timer.start();
        QTimer::singleShot(kDialogTimeoutMs, &m_timer, &QTimer::stop);
    }
    QStringList boxes_seen;
    QStringList adapters_offered;
    QString adapter_chosen_first;
    QString file_dialog_started_in;

private:
    void answerOpenDialog() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* file_dialog = qobject_cast<QFileDialog*>(modal)) {
            if (file_dialog_started_in.isEmpty()) {
                file_dialog_started_in = file_dialog->directory().absolutePath();
            }
            const QFileInfo target(m_path);
            file_dialog->setDirectory(target.absolutePath());
            auto* name_edit = file_dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
            if (name_edit != nullptr) {
                name_edit->setText(target.fileName());
                static_cast<QDialog*>(file_dialog)->accept();
            }
            return;
        }
        if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            boxes_seen.append(box->windowTitle());
            auto* button = box->button(m_confirm_with);
            if (button != nullptr) {
                button->click();
                QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            } else {
                box->accept();
            }
            return;
        }
        auto* dialog = qobject_cast<QDialog*>(modal);
        auto* combo = dialog != nullptr ? dialog->findChild<QComboBox*>() : nullptr;
        if (combo != nullptr) {
            for (int index = 0; index < combo->count(); ++index) {
                adapters_offered.append(combo->itemText(index));
            }
            adapter_chosen_first = combo->currentText();
            dialog->accept();
        }
    }

    QString m_path;
    QMessageBox::StandardButton m_confirm_with;
    QTimer m_timer;
};

/// Opens the real right-click menu for one adapter and clicks one entry, as a person does.
void clickAdapterMenuEntry(sak::NetworkDiagnosticPanel& panel,
                           const QString& adapter_name,
                           const QString& adapter_type,
                           const QString& entry,
                           bool* found) {
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    sak::NetworkAdapterInfo adapter;
    adapter.name = adapter_name;
    adapter.adapterType = adapter_type;
    adapter.isConnected = true;
    Q_EMIT controller->adaptersScanComplete({adapter});
    auto* table = panel.adapterWidget()->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->selectRow(0);
    QTimer::singleShot(0, &panel, [entry, found]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        for (QAction* action : menu->actions()) {
            if (action->text() == entry) {
                *found = true;
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
                return;
            }
        }
        menu->close();
    });
    QVERIFY(
        QMetaObject::invokeMethod(&panel, "showAdapterContextMenu", Q_ARG(QPoint, QPoint(1, 1))));
}

/// The panel queues an adapter scan as it is built, so "nothing is running" is not yet true until
/// that scan has come back.
bool waitForStartupScan(sak::NetworkDiagnosticPanel& panel) {
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    if (controller == nullptr) {
        return false;
    }
    QSignalSpy scans(controller, &sak::NetworkDiagnosticController::adaptersScanComplete);
    if (!scans.wait(kAdapterScanTimeoutMs)) {
        return false;
    }
    QElapsedTimer waited;
    waited.start();
    while (!controller->canGenerateReport() && waited.elapsed() < kAdapterScanTimeoutMs) {
        QTest::qWait(kDialogPollMs);
    }
    return controller->canGenerateReport();
}

QPushButton* buttonLabelled(const QWidget& panel, const QString& text) {
    const auto buttons = panel.findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

/// Every label on the panel whose text holds @p fragment.
QStringList labelsHolding(const QWidget& panel, const QString& fragment) {
    QStringList texts;
    const auto labels = panel.findChildren<QLabel*>();
    for (const QLabel* label : labels) {
        if (label->text().contains(fragment)) {
            texts << label->text();
        }
    }
    return texts;
}

/// The order the controller reports a finished test in: the result, then the operation's end.
void finishSpeedTest(sak::NetworkDiagnosticController& controller,
                     double down,
                     double up,
                     double latency) {
    Q_EMIT controller.httpSpeedComplete(down, up, latency);
    Q_EMIT controller.operationFinished(
        static_cast<int>(sak::NetworkDiagnosticController::State::RunningBandwidthTest));
}

void finishIperfTest(sak::NetworkDiagnosticController& controller,
                     const sak::BandwidthTestResult& result) {
    Q_EMIT controller.bandwidthComplete(result);
    Q_EMIT controller.operationFinished(
        static_cast<int>(sak::NetworkDiagnosticController::State::RunningBandwidthTest));
}

/// Types into iPerf3's server box, the first box the panel names that way.
bool setIperfServer(const QWidget& panel, const QString& address) {
    const auto edits = panel.findChildren<QLineEdit*>();
    for (QLineEdit* edit : edits) {
        if (edit->accessibleName() == QStringLiteral("iPerf3 server address")) {
            edit->setText(address);
            return true;
        }
    }
    return false;
}

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// Answers Reset Network's read-only adapter capture with what the VM printed, or with a failure.
/// Everything else fails, so nothing on this PC is read or changed.
class ResetCaptureFake {
public:
    explicit ResetCaptureFake(QString capture_json)
        : m_injector([json = std::move(capture_json)](
                         const QString& program,
                         const QStringList& args) -> std::optional<sak::ProcessResult> {
            sak::ProcessResult result;
            const bool capture =
                program.endsWith(QStringLiteral("powershell.exe"), Qt::CaseInsensitive) &&
                args.join(QLatin1Char(' ')).contains(QStringLiteral("sak_network_capture"));
            result.exit_code = capture && !json.isEmpty() ? 0 : 1;
            result.std_out = capture ? json : QString();
            result.std_err = json.isEmpty() ? QStringLiteral("Get-NetAdapter : Access denied")
                                            : QString();
            return result;
        }) {}

private:
    sak::ScopedProcessFaultInjector m_injector;
};

QString networkResetFixture(const QString& name) {
    return QString::fromUtf8(readAll(QDir(QStringLiteral(SAK_TEST_FIXTURE_DIR))
                                         .filePath(QStringLiteral("network_reset/") + name)));
}

/// Clicks Reset Network and returns the text of the box it opens, answering it with @p answer.
QString resetNetworkBoxText(sak::NetworkDiagnosticPanel& panel,
                            QMessageBox::StandardButton answer) {
    QPushButton* reset = nullptr;
    for (QPushButton* button : panel.findChildren<QPushButton*>()) {
        if (button->text() == QStringLiteral("Reset Network")) {
            reset = button;
        }
    }
    if (reset == nullptr) {
        return QStringLiteral("no Reset Network button");
    }
    QString text;
    QTimer poll;
    poll.setInterval(kDialogPollMs);
    QObject::connect(&poll, &QTimer::timeout, &poll, [&text, answer]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box == nullptr || !text.isEmpty()) {
            return;
        }
        text = box->text();
        QAbstractButton* button = box->button(answer);
        if (button != nullptr) {
            button->click();
        } else {
            box->reject();
        }
    });
    poll.start();
    reset->click();
    // An empty answer is the failure the caller reports, so the wait's own result adds nothing.
    static_cast<void>(QTest::qWaitFor([&text]() { return !text.isEmpty(); }, kDialogTimeoutMs));
    return text;
}
}  // namespace

class NetworkDiagnosticPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();
    void listenOnStartsOnTheDefaultRouteAndRemembersEachServer();
    void iperfServerSaysBeforeStartWhenItNeedsRunAsAdmin();
    // Review 5 (Z6): Reset Network, which resets the PC's whole network stack, was drawn as
    // neutral as Copy Config, beside three filled buttons. It takes the danger tone, and Backup
    // and Restore Settings are not filled.
    void resetNetworkLooksDestructive() {
        sak::QuickActionController quick_actions;
        sak::NetworkDiagnosticPanel panel(quick_actions);
        QHash<QString, QString> sheets;
        for (const QPushButton* button : panel.findChildren<QPushButton*>()) {
            sheets.insert(button->text(), button->styleSheet());
        }
        QCOMPARE(sheets.value(QStringLiteral("Reset Network")), sak::ui::kDangerButtonStyle);
        QCOMPARE(sheets.value(QStringLiteral("Backup Settings")), sak::ui::kSecondaryButtonStyle);
        QCOMPARE(sheets.value(QStringLiteral("Restore Settings")), sak::ui::kSecondaryButtonStyle);
    }
    void aListeningConnectionUsesTheTablesTextColour();
    void everyColumnFitsItsHeaderLabel();
    void anEmptyTableSaysNothingWasFoundOnlyAfterLooking();
    void aFinishedShareLookSaysHowManyItFound();
    void theStatusSaysWhatIsRunningUntilItEnds();
    void aRepeatedFirewallConflictIsSaidOnce();
    void aDisconnectedAdapterReadsWhole();
    void theAdapterTableSpellsWiFi();
    void aFinishedPortScanReplacesItsStartMessage();
    void aOneHopTraceSaysHop();
    void adapterScanRunsInEveryMode_data();
    void adapterScanRunsInEveryMode();
    void teardownRightAfterConstructionJoinsTheScan();
    void generateReportWritesAnHtmlReportWithTheDetailsAsked();
    void generateReportWritesJsonWhenThePathSaysJson();
    void generateReportAddsTheExtensionItWasNotGiven();
    void generateReportWaitsForARunningDiagnostic();
    void speedTestResultStaysOnScreenAfterTheRunEnds();
    void tableCsvIsNeverWrittenThroughAJunction();
    void speedTestSaysSoWhenItCouldNotMeasureLatency();
    void stoppedSpeedTestShowsNoResultRatherThanZeros();
    void iperfResultStaysOnScreenAfterTheRunEnds();
    void stoppedIperfTestShowsNoResultRatherThanZeros();
    void onlyOneBandwidthTestCanBeStartedAtATime();
    void stoppingKeepsRunButtonsOffUntilTheWorkerHasStopped();
    void runButtonsComeBackWhenTheOperationEndsWithoutAResult();
    void refreshKeyWorksOnTheAdaptersTab();
    void diagnoseOpensSettingsWhereWindowsHasNoTroubleshooter();
    void flushCacheDoesNotClaimItNeedsAnAdministrator();
    void backupAndRestoreDoNotPromiseEthernetOnly();
    void adapterMenuOffersBackupAndRestoreWhereTheyWork_data();
    void adapterMenuOffersBackupAndRestoreWhereTheyWork();
    void backupOnAWifiAdapterSavesThatAdapter();
    void restoreOnAWifiAdapterAppliesItThereOnceConfirmed();
    void restoreDeclinedChangesNothing();
    void accessibleNameHoldsLabel_data();
    void accessibleNameHoldsLabel();
    void everyButtonsNameHoldsItsLabel();
    // Fix round S (VM smoke): the reset cleared a static IPv4 setup without a word.
    void resetNetworkNamesTheSettingsTypedInByHand();
    void resetNetworkRefusesWhenTheSettingsCannotBeRead();
    // Fix round S: an adapter with only 169.254.x.x read "Connected".
    void aSelfAssignedAddressIsNoValidAddress();
    // Fix round S: an Ethernet backup's restore started on the Bluetooth adapter.
    void toolbarRestoreStartsOnTheBackedUpAdapter_data();
    void toolbarRestoreStartsOnTheBackedUpAdapter();

private:
    static void runReportFlow(const QString& report_path, QByteArray* written);
};

void NetworkDiagnosticPanelTests::cleanup() {
    qApp->setProperty("sakStartupSmokeTest", QVariant());
    qApp->setProperty("sakAccessibilityAudit", QVariant());
}

void NetworkDiagnosticPanelTests::adapterScanRunsInEveryMode_data() {
    QTest::addColumn<QByteArray>("mode");
    QTest::newRow("interactive") << QByteArray();
    QTest::newRow("startup smoke") << QByteArray("sakStartupSmokeTest");
    QTest::newRow("accessibility audit") << QByteArray("sakAccessibilityAudit");
}

// Dark review DF3: a state with no color of its own (LISTEN) was given an invalid QColor, which
// paints black: 1.2:1 on the dark table.
void NetworkDiagnosticPanelTests::aListeningConnectionUsesTheTablesTextColour() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    sak::ConnectionInfo listening;
    listening.state = QStringLiteral("LISTEN");
    listening.localAddress = QStringLiteral("0.0.0.0");
    listening.localPort = 445;
    QVERIFY(QMetaObject::invokeMethod(&panel,
                                      "onConnectionsUpdated",
                                      Qt::DirectConnection,
                                      Q_ARG(QVector<sak::ConnectionInfo>, {listening})));
    const QTableWidgetItem* state = nullptr;
    for (const QTableWidget* table : panel.findChildren<QTableWidget*>()) {
        for (int row = 0; row < table->rowCount(); ++row) {
            for (int column = 0; column < table->columnCount(); ++column) {
                const QTableWidgetItem* item = table->item(row, column);
                if (item != nullptr && item->text() == QStringLiteral("LISTEN")) {
                    state = item;
                }
            }
        }
    }
    QVERIFY(state != nullptr);
    QVERIFY2(!state->data(Qt::ForegroundRole).isValid(),
             qPrintable(state->foreground().color().name()));
}

// Every table said "No open ports found", "No Wi-Fi networks found" and the like before anything
// had been looked for (screen check, 2027-01-01). Before a run it says how to start one; after a
// run that found nothing it says so; a Wi-Fi scan that failed found out nothing and says how to
// start another.
void NetworkDiagnosticPanelTests::anEmptyTableSaysNothingWasFoundOnlyAfterLooking() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    for (const auto* view : {panel.m_portEmptyState,
                             panel.m_wifiEmptyState,
                             panel.m_connEmptyState,
                             panel.m_fwRuleEmptyState,
                             panel.m_shareEmptyState}) {
        const QString text = view->overlayText();
        QVERIFY(view->isOverlayVisible());
        QVERIFY2(text.contains(QStringLiteral("lick ")) && !text.startsWith(QStringLiteral("No ")),
                 qPrintable(text));
    }

    sak::PortScanResult closed;
    closed.state = sak::PortScanResult::State::Closed;
    Q_EMIT controller->portScanComplete({closed});
    QCOMPARE(panel.m_portEmptyState->overlayText(), QStringLiteral("No open ports found"));
    // A refused scan reports no ports at all: nothing was looked at.
    panel.m_portEmptyState->setLoading(QStringLiteral("Scanning..."));
    Q_EMIT controller->portScanComplete({});
    QVERIFY2(panel.m_portEmptyState->overlayText().startsWith(QStringLiteral("Enter a target")),
             qPrintable(panel.m_portEmptyState->overlayText()));

    Q_EMIT controller->wifiScanComplete({});
    QCOMPARE(panel.m_wifiEmptyState->overlayText(), QStringLiteral("No Wi-Fi networks in range"));
    panel.m_wifiEmptyState->setLoading(QStringLiteral("Scanning..."));
    // As a scan that failed leaves it: the panel reads it when the scan ends.
    // cppcheck-suppress unreadVariable ; read by the slot wifiScanComplete calls
    panel.m_wifiScanFailed = true;
    Q_EMIT controller->wifiScanComplete({});
    QVERIFY2(panel.m_wifiEmptyState->overlayText().startsWith(QStringLiteral("Click Scan Wi-Fi")),
             qPrintable(panel.m_wifiEmptyState->overlayText()));

    Q_EMIT controller->connectionsUpdated({});
    QCOMPARE(panel.m_connEmptyState->overlayText(), QStringLiteral("No connections match"));
    Q_EMIT controller->firewallAuditComplete({}, {}, {});
    QCOMPARE(panel.m_fwRuleEmptyState->overlayText(), QStringLiteral("No firewall rules match"));
    Q_EMIT controller->sharesDiscovered({});
    QCOMPARE(panel.m_shareEmptyState->overlayText(), QStringLiteral("No shares found"));
}

// "Discovering shares on localhost..." stayed in the status bar beside the finished list (screen
// check, 2027-01-01). A look that found shares says how many; one that found none or failed adds
// nothing, so its error stays.
void NetworkDiagnosticPanelTests::aFinishedShareLookSaysHowManyItFound() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    const QSignalSpy said(&panel, &sak::NetworkDiagnosticPanel::statusMessage);
    QVERIFY(said.isValid());
    Q_EMIT controller->sharesDiscovered({});
    QCOMPARE(said.count(), 0);
    sak::NetworkShareInfo share;
    share.shareName = QStringLiteral("Public");
    Q_EMIT controller->sharesDiscovered({share, share});
    QCOMPARE(said.count(), 1);
    QCOMPARE(said.first().first().toString(), QStringLiteral("2 shares found"));
    Q_EMIT controller->sharesDiscovered({share});
    QCOMPARE(said.last().first().toString(), QStringLiteral("1 share found"));
}

// "Pinging 127.0.0.1..." went after five seconds and "Ready" stood in the status bar while the ping
// went on (screen check, 2027-01-01).
void NetworkDiagnosticPanelTests::theStatusSaysWhatIsRunningUntilItEnds() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    QVERIFY(waitForStartupScan(panel));
    const sak::PanelChrome* chrome = sak::PanelChrome::of(&panel);
    QTRY_COMPARE_WITH_TIMEOUT(chrome->primary(), QString(), kAdapterScanTimeoutMs);
    HeldDnsCacheRead held;
    controller->dnsInspectCache();
    QVERIFY(held.waitUntilHeld(kAdapterScanTimeoutMs));
    QCOMPARE(chrome->primary(), QStringLiteral("Querying DNS..."));
    held.release();
    QTRY_COMPARE_WITH_TIMEOUT(chrome->primary(), QString(), kAdapterScanTimeoutMs);
}

// The Conflicts box repeated one sentence many times: Windows keeps several rules under one name.
void NetworkDiagnosticPanelTests::aRepeatedFirewallConflictIsSaidOnce() {
    sak::FirewallConflict common;
    common.conflictDescription = QStringLiteral("\"A\" (ALLOW) conflicts with \"B\" (BLOCK)");
    common.severity = sak::FirewallConflict::Severity::Warning;
    sak::FirewallConflict other;
    other.conflictDescription = QStringLiteral("\"C\" (ALLOW) conflicts with \"D\" (BLOCK)");
    other.severity = sak::FirewallConflict::Severity::Critical;
    QCOMPARE(sak::NetworkDiagnosticPanel::firewallConflictsText({common, other, common, common}),
             QStringLiteral("[WARNING] \"A\" (ALLOW) conflicts with \"B\" (BLOCK) "
                            "(3 pairs of rules)\n\n"
                            "[CRITICAL] \"C\" (ALLOW) conflicts with \"D\" (BLOCK)\n\n"));
}

// UI review S15: fixed column widths cut "Response Time" and "Enabled" to fragments.
void NetworkDiagnosticPanelTests::everyColumnFitsItsHeaderLabel() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    // The tables fit their columns to their contents once events run (fitColumnsToContents).
    QCoreApplication::processEvents();
    QStringList cut;
    for (QTableWidget* table : panel.findChildren<QTableWidget*>()) {
        QHeaderView* header = table->horizontalHeader();
        for (int section = 0; section < header->count(); ++section) {
            if (header->isSectionHidden(section) ||
                header->sectionResizeMode(section) == QHeaderView::Stretch ||
                (header->stretchLastSection() && section == header->count() - 1)) {
                continue;
            }
            if (header->sectionSize(section) < header->sectionSizeHint(section)) {
                const auto* item = table->horizontalHeaderItem(section);
                cut << QStringLiteral("%1: %2 px of %3")
                           .arg(item != nullptr ? item->text() : QString::number(section))
                           .arg(header->sectionSize(section))
                           .arg(header->sectionSizeHint(section));
            }
        }
    }
    QVERIFY2(cut.isEmpty(), qPrintable(cut.join(QStringLiteral(", "))));
}

// Review 2: "Reached 127.0.0.1 in 1 hops". Round 2 fixed it with no test.
void NetworkDiagnosticPanelTests::aOneHopTraceSaysHop() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    QSignalSpy status(&panel, &sak::NetworkDiagnosticPanel::statusMessage);
    sak::TracerouteResult result;
    result.target = QStringLiteral("127.0.0.1");
    result.reachedTarget = true;
    result.hops.append(sak::TracerouteHop{});
    Q_EMIT controller->tracerouteComplete(result);
    QVERIFY(status.count() >= 1);
    QCOMPARE(status.last().at(0).toString(), QStringLiteral("Reached 127.0.0.1 in 1 hop"));
    result.hops.append(sak::TracerouteHop{});
    Q_EMIT controller->tracerouteComplete(result);
    QCOMPARE(status.last().at(0).toString(), QStringLiteral("Reached 127.0.0.1 in 2 hops"));
}

// testpc1: "Disconnec..." in the Status column, and a speed Windows does not know read as
// 18446744073709 Mbps.
void NetworkDiagnosticPanelTests::aDisconnectedAdapterReadsWhole() {
    // The theme the app runs with: its style sheet sets the 10 pt font and the item padding.
    const QString previous_style = qApp->styleSheet();
    const auto restore = qScopeGuard([previous_style]() { qApp->setStyleSheet(previous_style); });
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    sak::NetworkAdapterInfo adapter;
    adapter.name = QStringLiteral("Wi-Fi 2");
    adapter.adapterType = QStringLiteral("Wi-Fi");
    adapter.isConnected = false;
    adapter.linkSpeedBps = 0;
    Q_EMIT controller->adaptersScanComplete({adapter});
    auto* table = panel.adapterWidget()->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 1);
    const int status_column = 2;
    const int speed_column = 5;
    QCOMPARE(table->item(0, status_column)->text(), QStringLiteral("Disconnected"));
    // Measured as the theme draws it: the cell's own size hint, with the style sheet's font and
    // item padding. A width taken from the font before the style sheet applied cut it on testpc1.
    panel.show();
    panel.adapterWidget()->show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QCoreApplication::processEvents();
    // QTableView makes its override protected; QAbstractItemView's is public and virtual.
    const int needed = static_cast<QAbstractItemView*>(table)->sizeHintForColumn(status_column);
    QVERIFY2(table->horizontalHeader()->sectionSize(status_column) >= needed,
             qPrintable(QStringLiteral("%1 px for %2")
                            .arg(table->horizontalHeader()->sectionSize(status_column))
                            .arg(needed)));
    QCOMPARE(table->item(0, speed_column)->text(), QStringLiteral("--"));
}

// Review 3 (S22): "Scanning ports on 127.0.0.1..." stayed in the status bar beside the finished
// scan's "Complete: 4 open".
void NetworkDiagnosticPanelTests::aFinishedPortScanReplacesItsStartMessage() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    QSignalSpy status(&panel, &sak::NetworkDiagnosticPanel::statusMessage);
    QVector<sak::PortScanResult> results(4);
    for (auto& result : results) {
        result.state = sak::PortScanResult::State::Open;
    }
    Q_EMIT controller->portScanComplete(results);
    QVERIFY(!status.isEmpty());
    QCOMPARE(status.last().at(0).toString(),
             QStringLiteral("Port scan complete: 4 open, 0 closed, 0 filtered"));
}

// Smoke and audit runs used to skip the adapter scan users get when the panel is created, so the
// gates that exist to exercise start-up work never ran it. It now runs in every mode, on the
// controller's worker thread.
void NetworkDiagnosticPanelTests::adapterScanRunsInEveryMode() {
    QFETCH(QByteArray, mode);
    if (!mode.isEmpty()) {
        qApp->setProperty(mode.constData(), true);
    }
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    int scans = 0;
    QObject::connect(controller,
                     &sak::NetworkDiagnosticController::adaptersScanComplete,
                     &panel,
                     [&scans](const QVector<sak::NetworkAdapterInfo>&) { ++scans; });
    QTRY_VERIFY_WITH_TIMEOUT(scans >= 1, kAdapterScanTimeoutMs);
}

// What the old skip guarded against: a gate tears the panel down moments after building it,
// with the scan still running. The controller's destructor joins its worker, so this returns
// cleanly instead of racing a scan into freed state.
void NetworkDiagnosticPanelTests::teardownRightAfterConstructionJoinsTheScan() {
    qApp->setProperty("sakStartupSmokeTest", true);
    sak::QuickActionController quick_actions;
    for (int round = 0; round < 3; ++round) {
        auto panel = std::make_unique<sak::NetworkDiagnosticPanel>(quick_actions);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);  // dispatch the queued scan
        panel.reset();
    }
}

// Drives the button the technician clicks, through both dialogs, to the file on disk. The
// generator and its controller had tests and no route: nothing could reach them.
void NetworkDiagnosticPanelTests::runReportFlow(const QString& report_path, QByteArray* written) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    QVERIFY(waitForStartupScan(panel));
    QPushButton* button = reportButton(panel);
    QVERIFY(button != nullptr);

    QSignalSpy generated(controller, &sak::NetworkDiagnosticController::reportGenerated);
    QSignalSpy status(&panel, &sak::NetworkDiagnosticPanel::statusMessage);
    ReportDialogDriver driver(report_path);
    button->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(driver.details_answered);
    QVERIFY(driver.file_answered);
    // The finished report also says where it went, in a box of its own that the driver answers.
    QTRY_VERIFY_WITH_TIMEOUT(generated.count() == 1, kReportTimeoutMs);
    QVERIFY(driver.saw_message_box);
    // Fix batch 5 (E): the box says where; the status bar, which the path ran past at 1024 px,
    // says what happened.
    QVERIFY(!status.isEmpty());
    QCOMPARE(status.last().at(0).toString(), QStringLiteral("Network report saved"));
    *written = readAll(generated.first().first().toString());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
}

void NetworkDiagnosticPanelTests::generateReportWritesAnHtmlReportWithTheDetailsAsked() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QByteArray written;
    runReportFlow(dir.filePath(QStringLiteral("net.html")), &written);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(written.contains("<!DOCTYPE html>"));
    QVERIFY(written.contains("Pat Tech"));
    QVERIFY(written.contains("TKT-4242"));
    QVERIFY(written.contains("Note for the customer"));
}

void NetworkDiagnosticPanelTests::generateReportWritesJsonWhenThePathSaysJson() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QByteArray written;
    runReportFlow(dir.filePath(QStringLiteral("net.json")), &written);
    if (QTest::currentTestFailed()) {
        return;
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(written, &error);
    QVERIFY2(error.error == QJsonParseError::NoError, written.left(200).constData());
    QVERIFY(document.isObject());
    QVERIFY(written.contains("Pat Tech"));
    QVERIFY(written.contains("TKT-4242"));
}

void NetworkDiagnosticPanelTests::generateReportAddsTheExtensionItWasNotGiven() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QByteArray written;
    runReportFlow(dir.filePath(QStringLiteral("net")), &written);
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(written.contains("<!DOCTYPE html>"));
    QVERIFY(QFile::exists(dir.filePath(QStringLiteral("net.html"))));
}

// A click on Generate Report while a diagnostic runs says so, and does not ask for details the
// controller would then refuse. The click reaches the panel queued, so a real adapter scan that
// ended first (its end is queued too, and ahead) let the report through: the Debug+ASan nightly on
// 1db87df4 saw no box. The diagnostic here is one the test holds running until the click has been
// answered, however fast or slow this PC is.
void NetworkDiagnosticPanelTests::generateReportWaitsForARunningDiagnostic() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    QVERIFY(waitForStartupScan(panel));
    HeldDnsCacheRead held;
    controller->dnsInspectCache();
    QVERIFY(held.waitUntilHeld(kAdapterScanTimeoutMs));
    QVERIFY(!controller->canGenerateReport());
    QPushButton* button = reportButton(panel);
    QVERIFY(button != nullptr);
    ReportDialogDriver driver(QStringLiteral("unused"));
    button->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(driver.saw_message_box);
    QVERIFY(!driver.details_answered);
    held.release();
    QTRY_VERIFY_WITH_TIMEOUT(controller->canGenerateReport(), kAdapterScanTimeoutMs);
}

// Seen on a VM: the log held DL 171.31 Mbps, UL 26.98 Mbps, latency 227.0 ms and the screen was
// blank, because the operation's end cleared the label the result had just been written to.
void NetworkDiagnosticPanelTests::speedTestResultStaysOnScreenAfterTheRunEnds() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);

    finishSpeedTest(*controller, 171.31, 26.98, 227.0);

    const QStringList shown = labelsHolding(panel, QStringLiteral("171.31"));
    QCOMPARE(shown.size(), 1);
    QVERIFY(shown.first().contains(QStringLiteral("26.98")));
    QVERIFY(shown.first().contains(QStringLiteral("227.0 ms")));
}

void NetworkDiagnosticPanelTests::speedTestSaysSoWhenItCouldNotMeasureLatency() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);

    finishSpeedTest(*controller, 171.31, 26.98, -1.0);

    const QStringList shown = labelsHolding(panel, QStringLiteral("171.31"));
    QCOMPARE(shown.size(), 1);
    QVERIFY(shown.first().contains(QStringLiteral("unknown")));
    QVERIFY2(!shown.first().contains(QStringLiteral("-1")), qPrintable(shown.first()));
}

void NetworkDiagnosticPanelTests::stoppedSpeedTestShowsNoResultRatherThanZeros() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);

    finishSpeedTest(*controller, 0.0, 0.0, 0.0);

    QCOMPARE(labelsHolding(panel, QStringLiteral("No result")).size(), 1);
    QVERIFY(labelsHolding(panel, QStringLiteral("0.00 Mbps")).isEmpty());
}

void NetworkDiagnosticPanelTests::iperfResultStaysOnScreenAfterTheRunEnds() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);

    sak::BandwidthTestResult result;
    result.target = QStringLiteral("192.0.2.10");
    result.downloadMbps = 940.25;
    result.uploadMbps = 912.5;
    finishIperfTest(*controller, result);

    const QStringList shown = labelsHolding(panel, QStringLiteral("940.25"));
    QCOMPARE(shown.size(), 1);
    QVERIFY(shown.first().contains(QStringLiteral("912.50")));
}

void NetworkDiagnosticPanelTests::stoppedIperfTestShowsNoResultRatherThanZeros() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);

    finishIperfTest(*controller, sak::BandwidthTestResult{});

    QCOMPARE(labelsHolding(panel, QStringLiteral("No result")).size(), 1);
    QVERIFY(labelsHolding(panel, QStringLiteral("0.00 Mbps")).isEmpty());
}

// Both tests share one worker and the controller refuses a second, so offering the other one left
// its label saying "Running..." for a run that never started. Loopback, where nothing listens:
// iPerf3 is refused at once (or is not bundled beside the test), with no traffic off this PC.
void NetworkDiagnosticPanelTests::onlyOneBandwidthTestCanBeStartedAtATime() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QPushButton* speed = buttonLabelled(panel, QStringLiteral("Run Speed Test"));
    QPushButton* iperf = buttonLabelled(panel, QStringLiteral("Run Test"));
    QVERIFY(speed != nullptr);
    QVERIFY(iperf != nullptr);
    QVERIFY(setIperfServer(panel, QStringLiteral("127.0.0.1")));

    iperf->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(!speed->isEnabled());
    QVERIFY(!iperf->isEnabled());

    QTRY_VERIFY_WITH_TIMEOUT(speed->isEnabled() && iperf->isEnabled(), kIperfRefusedTimeoutMs);
    QCOMPARE(labelsHolding(panel, QStringLiteral("No result")).size(), 1);
    QVERIFY(labelsHolding(panel, QStringLiteral("Running")).isEmpty());
}

// Stop used to hand the run buttons back while the worker was still unwinding, and starting again
// in that window was refused with its label left saying "Running...".
void NetworkDiagnosticPanelTests::stoppingKeepsRunButtonsOffUntilTheWorkerHasStopped() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QPushButton* speed = buttonLabelled(panel, QStringLiteral("Run Speed Test"));
    QPushButton* iperf = buttonLabelled(panel, QStringLiteral("Run Test"));
    QVERIFY(speed != nullptr);
    QVERIFY(iperf != nullptr);
    QVERIFY(setIperfServer(panel, QStringLiteral("127.0.0.1")));
    QList<QPushButton*> stops;
    const auto buttons = panel.findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button->text() == QStringLiteral("Stop") && button->isEnabled()) {
            stops << button;
        }
    }

    iperf->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QPushButton* stop = nullptr;
    for (QPushButton* button : buttons) {
        if (button->text() == QStringLiteral("Stop") && button->isEnabled() &&
            !stops.contains(button)) {
            stop = button;
        }
    }
    QVERIFY2(stop != nullptr, "the run should have enabled its own Stop button");

    stop->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(!stop->isEnabled());
    QVERIFY2(!speed->isEnabled() && !iperf->isEnabled(),
             "the worker is still stopping, so no run can start yet");

    QTRY_VERIFY_WITH_TIMEOUT(speed->isEnabled() && iperf->isEnabled(), kIperfRefusedTimeoutMs);
    QVERIFY(!stop->isEnabled());
}

// A worker that ends without reporting anything must not strand the buttons: the operation's end
// is what hands them back, whatever came before it.
void NetworkDiagnosticPanelTests::runButtonsComeBackWhenTheOperationEndsWithoutAResult() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    QPushButton* speed = buttonLabelled(panel, QStringLiteral("Run Speed Test"));
    QPushButton* iperf = buttonLabelled(panel, QStringLiteral("Run Test"));
    QVERIFY(speed != nullptr);
    QVERIFY(iperf != nullptr);
    QVERIFY(setIperfServer(panel, QStringLiteral("127.0.0.1")));
    iperf->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(!speed->isEnabled() && !iperf->isEnabled());

    Q_EMIT controller->operationFinished(
        static_cast<int>(sak::NetworkDiagnosticController::State::RunningBandwidthTest));
    QVERIFY(speed->isEnabled() && iperf->isEnabled());

    QTRY_VERIFY_WITH_TIMEOUT(!controller->isOperationActive(
                                 sak::NetworkDiagnosticController::State::RunningBandwidthTest),
                             kIperfRefusedTimeoutMs);
}

// MainWindow moves the adapter section out into a tab of its own, which took it out from under the
// panel's shortcuts. Placed the same way here, with a real key press.
void NetworkDiagnosticPanelTests::refreshKeyWorksOnTheAdaptersTab() {
    sak::QuickActionController quick_actions;
    QTabWidget tabs;
    auto* panel = new sak::NetworkDiagnosticPanel(quick_actions);
    tabs.addTab(panel, QStringLiteral("Network Diagnostics"));
    tabs.addTab(panel->adapterWidget(), QStringLiteral("Network Adapters"));
    auto* controller = panel->findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    QVERIFY(waitForStartupScan(*panel));

    tabs.setCurrentWidget(panel->adapterWidget());
    tabs.show();
    QVERIFY(QTest::qWaitForWindowActive(&tabs));
    auto* table = panel->adapterWidget()->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    table->setFocus();
    QTRY_VERIFY(table->hasFocus());

    QSignalSpy scans(controller, &sak::NetworkDiagnosticController::adaptersScanComplete);
    QTest::keyClick(table, Qt::Key_F5);
    QTRY_COMPARE_WITH_TIMEOUT(scans.count(), 1, kAdapterScanTimeoutMs);
}

void NetworkDiagnosticPanelTests::diagnoseOpensSettingsWhereWindowsHasNoTroubleshooter() {
    const sak::AdapterDiagnosePlan gone = sak::adapterDiagnosePlan(QStringLiteral("Ethernet"),
                                                                   false);
    QVERIFY(gone.use_settings);
    QCOMPARE(gone.settings_page, QStringLiteral("ms-settings:troubleshoot"));
    QVERIFY(gone.diagnostic_id.isEmpty());

    const auto idFor = [](const char* type) {
        const auto plan = sak::adapterDiagnosePlan(QString::fromLatin1(type), true);
        return plan.use_settings ? QString() : plan.diagnostic_id;
    };
    QCOMPARE(idFor("Ethernet"), QStringLiteral("NetworkDiagnosticsNetworkAdapter"));
    QCOMPARE(idFor("WiFi"), QStringLiteral("NetworkDiagnosticsNetworkAdapter"));
    QCOMPARE(idFor("Bluetooth"), QStringLiteral("DeviceDiagnostic"));
    QCOMPARE(idFor("VPN"), QStringLiteral("NetworkDiagnosticsWeb"));
}

// DnsFlushResolverCache needs no elevation, and nothing in the path asks for it.
void NetworkDiagnosticPanelTests::flushCacheDoesNotClaimItNeedsAnAdministrator() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QPushButton* flush = buttonLabelled(panel, QStringLiteral("Flush Cache"));
    QVERIFY(flush != nullptr);
    QVERIFY2(!flush->toolTip().contains(QStringLiteral("admin"), Qt::CaseInsensitive),
             qPrintable(flush->toolTip()));
}

// Capture and restore work on any adapter, and the list they offer holds Wi-Fi too.
void NetworkDiagnosticPanelTests::backupAndRestoreDoNotPromiseEthernetOnly() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    for (const QString& label :
         {QStringLiteral("Backup Settings"), QStringLiteral("Restore Settings")}) {
        QPushButton* button = nullptr;
        const auto buttons = panel.adapterWidget()->findChildren<QPushButton*>();
        for (QPushButton* candidate : buttons) {
            if (candidate->text() == label) {
                button = candidate;
            }
        }
        QVERIFY2(button != nullptr, qPrintable(label));
        for (const QString& text :
             {button->toolTip(), button->accessibleName(), button->accessibleDescription()}) {
            QVERIFY2(!text.contains(QStringLiteral("Ethernet"), Qt::CaseInsensitive),
                     qPrintable(text));
        }
    }
}

void NetworkDiagnosticPanelTests::adapterMenuOffersBackupAndRestoreWhereTheyWork_data() {
    QTest::addColumn<QString>("type");
    QTest::addColumn<bool>("offered");
    QTest::newRow("Ethernet") << QStringLiteral("Ethernet") << true;
    QTest::newRow("WiFi") << QStringLiteral("WiFi") << true;
    QTest::newRow("Loopback") << QStringLiteral("Loopback") << false;
    QTest::newRow("VPN") << QStringLiteral("VPN") << false;
    QTest::newRow("Bluetooth") << QStringLiteral("Bluetooth") << false;
}

// The real right-click: the panel gets an adapter of each type and opens its real menu.
void NetworkDiagnosticPanelTests::adapterMenuOffersBackupAndRestoreWhereTheyWork() {
    QFETCH(QString, type);
    QFETCH(bool, offered);
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    sak::NetworkAdapterInfo adapter;
    adapter.name = QStringLiteral("Test Adapter");
    adapter.adapterType = type;
    adapter.isConnected = true;
    Q_EMIT controller->adaptersScanComplete({adapter});
    auto* table = panel.adapterWidget()->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 1);
    table->selectRow(0);

    QStringList actions;
    QTimer::singleShot(0, &panel, [&actions]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        for (const QAction* action : menu->actions()) {
            actions << action->text();
        }
        menu->close();
    });
    QVERIFY(
        QMetaObject::invokeMethod(&panel, "showAdapterContextMenu", Q_ARG(QPoint, QPoint(1, 1))));
    QVERIFY2(actions.contains(QStringLiteral("Status...")), qPrintable(actions.join(u',')));
    QCOMPARE(actions.contains(QStringLiteral("Backup Settings...")), offered);
    QCOMPARE(actions.contains(QStringLiteral("Restore Settings...")), offered);
}

// The menu entry reached end to end: the file written holds the adapter that was right-clicked,
// read from the scan by its own name, and backing up changes nothing.
void NetworkDiagnosticPanelTests::backupOnAWifiAdapterSavesThatAdapter() {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString backup = dir.filePath(QStringLiteral("wifi.json"));
    FakeAdapterCommands commands;
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));

    AdapterDialogDriver driver(backup, QMessageBox::Ok);
    bool found = false;
    clickAdapterMenuEntry(panel,
                          QStringLiteral("Wi-Fi"),
                          QStringLiteral("WiFi"),
                          QStringLiteral("Backup Settings..."),
                          &found);
    QVERIFY(found);
    QTRY_VERIFY_WITH_TIMEOUT(driver.boxes_seen.contains(QStringLiteral("Backup Complete")),
                             kDialogTimeoutMs);
    // Review 2 (F36): the picker opened in the app's own folder, among Qt's plugin folders.
    QCOMPARE(QDir::cleanPath(driver.file_dialog_started_in),
             QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)));

    QFile written(backup);
    QVERIFY(written.open(QIODevice::ReadOnly));
    const QJsonObject saved = QJsonDocument::fromJson(written.readAll()).object();
    QCOMPARE(saved.value(QStringLiteral("adapterName")).toString(), QStringLiteral("Wi-Fi"));
    QCOMPARE(saved.value(QStringLiteral("dhcpEnabled")).toBool(), true);
    QCOMPARE(saved.value(QStringLiteral("ipv4Address")).toString(), QStringLiteral("10.0.0.9"));
    QVERIFY(commands.netshCalls().isEmpty());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
}

// Restore lists every adapter, asks which, asks to confirm, and only then runs netsh, on the
// adapter chosen.
void NetworkDiagnosticPanelTests::restoreOnAWifiAdapterAppliesItThereOnceConfirmed() {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString backup = dir.filePath(QStringLiteral("wifi.json"));
    QFile file(backup);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(R"({"adapterName":"Wi-Fi","backupTimestamp":"2026-11-02T10:00:00",)"
               R"("dhcpEnabled":true,"computerName":"PC"})");
    file.close();
    FakeAdapterCommands commands;
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));

    AdapterDialogDriver driver(backup, QMessageBox::Yes);
    bool found = false;
    clickAdapterMenuEntry(panel,
                          QStringLiteral("Wi-Fi"),
                          QStringLiteral("WiFi"),
                          QStringLiteral("Restore Settings..."),
                          &found);
    QVERIFY(found);
    QTRY_VERIFY_WITH_TIMEOUT(driver.boxes_seen.contains(QStringLiteral("Restore Complete")),
                             kDialogTimeoutMs);

    QCOMPARE(driver.adapters_offered,
             QStringList({QStringLiteral("Ethernet"), QStringLiteral("Wi-Fi")}));
    // The adapter right-clicked, not the first in the list, which would be the wired one.
    QCOMPARE(driver.adapter_chosen_first, QStringLiteral("Wi-Fi"));
    QVERIFY(driver.boxes_seen.contains(QStringLiteral("Confirm Restore")));
    QVERIFY(!commands.netshCalls().isEmpty());
    const QStringList first_call = commands.netshCalls().first();
    QVERIFY2(first_call.contains(QStringLiteral("name=Wi-Fi")),
             qPrintable(first_call.join(QLatin1Char(' '))));
    QVERIFY2(first_call.contains(QStringLiteral("source=dhcp")),
             qPrintable(first_call.join(QLatin1Char(' '))));
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
}

void NetworkDiagnosticPanelTests::restoreDeclinedChangesNothing() {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString backup = dir.filePath(QStringLiteral("wifi.json"));
    QFile file(backup);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(R"({"adapterName":"Wi-Fi","backupTimestamp":"2026-11-02T10:00:00",)"
               R"("dhcpEnabled":true,"computerName":"PC"})");
    file.close();
    FakeAdapterCommands commands;
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));

    AdapterDialogDriver driver(backup, QMessageBox::No);
    bool found = false;
    clickAdapterMenuEntry(panel,
                          QStringLiteral("Wi-Fi"),
                          QStringLiteral("WiFi"),
                          QStringLiteral("Restore Settings..."),
                          &found);
    QVERIFY(found);
    QTRY_VERIFY_WITH_TIMEOUT(driver.boxes_seen.contains(QStringLiteral("Confirm Restore")),
                             kDialogTimeoutMs);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(commands.netshCalls().isEmpty());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false);
}

void NetworkDiagnosticPanelTests::accessibleNameHoldsLabel_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("label");
    QTest::addColumn<bool>("holds");
    QTest::newRow("the same") << "Run Test" << "Run Test" << true;
    QTest::newRow("adds to it") << "Stop HTTP speed test" << "Stop" << true;
    QTest::newRow("ignores case") << "Start search" << "Search" << true;
    QTest::newRow("access key") << "Save" << "&Save" << true;
    QTest::newRow("trailing dots") << "Generate Report" << "Generate Report..." << true;
    QTest::newRow("leading symbol") << "Add Files" << "+ Add Files" << true;
    QTest::newRow("symbols only") << "Previous match" << QString::fromUtf8("\xE2\x97\x84") << true;
    QTest::newRow("no label") << "Settings" << "" << true;
    QTest::newRow("words changed") << "Add Scan Directory" << "Add Directory" << false;
    QTest::newRow("words moved") << "HTTP speed test" << "Run Speed Test" << false;
    QTest::newRow("no name") << "" << "Run Test" << false;
}

void NetworkDiagnosticPanelTests::accessibleNameHoldsLabel() {
    QFETCH(QString, name);
    QFETCH(QString, label);
    QFETCH(bool, holds);
    QCOMPARE(sak::accessibleNameHoldsLabel(name, label), holds);
}

// Found on a VM: buttons whose accessible names used other words than the ones on them. The
// start-up audit holds this for every panel built with the main window; these two sections are
// checked here as well because this is where most of them were.
void NetworkDiagnosticPanelTests::everyButtonsNameHoldsItsLabel() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto buttons = panel.findChildren<QAbstractButton*>();
    buttons += panel.adapterWidget()->findChildren<QAbstractButton*>();
    QVERIFY(buttons.size() > 20);
    for (const QAbstractButton* button : std::as_const(buttons)) {
        if (button->accessibleName().isEmpty()) {
            continue;  // a Qt internal, or a helper the audit holds to its own rule
        }
        QVERIFY2(sak::accessibleNameHoldsLabel(button->accessibleName(), button->text()),
                 qPrintable(button->accessibleName() + QStringLiteral(" for ") + button->text()));
    }
}

// Review 4 (Y11): the adapter table's Type column read "WiFi". The data keeps the type as it
// was (exports and the AI tools read it); the table says "Wi-Fi".
void NetworkDiagnosticPanelTests::theAdapterTableSpellsWiFi() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    sak::NetworkAdapterInfo adapter;
    adapter.name = QStringLiteral("Wi-Fi");
    adapter.adapterType = QStringLiteral("WiFi");
    adapter.isConnected = true;
    Q_EMIT controller->adaptersScanComplete({adapter});
    auto* table = panel.adapterWidget()->findChild<QTableWidget*>();
    QVERIFY(table != nullptr && table->rowCount() == 1);
    QCOMPARE(table->item(0, 1)->text(), QStringLiteral("Wi-Fi"));
    QCOMPARE(sak::adapterTypeLabel(QStringLiteral("Ethernet")), QStringLiteral("Ethernet"));
}

void NetworkDiagnosticPanelTests::resetNetworkNamesTheSettingsTypedInByHand() {
    const ResetCaptureFake capture(
        networkResetFixture(QStringLiteral("capture_vm_static_before.json")));
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    const QString text = resetNetworkBoxText(panel, QMessageBox::No);
    QVERIFY2(text.startsWith(QStringLiteral("Reset the network stack now?")), qPrintable(text));
    QVERIFY2(text.contains(
                 QStringLiteral("Ethernet: IPv4 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3")),
             qPrintable(text));
    QVERIFY(text.contains(QStringLiteral("puts them back after the reset")));
}

void NetworkDiagnosticPanelTests::resetNetworkRefusesWhenTheSettingsCannotBeRead() {
    const ResetCaptureFake capture{QString()};
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    QSignalSpy finished(&quick_actions, &sak::QuickActionController::runFinished);
    const QString text = resetNetworkBoxText(panel, QMessageBox::Ok);
    QVERIFY2(text.contains(QStringLiteral("so it will not reset the network")), qPrintable(text));
    QVERIFY(text.contains(QStringLiteral("Reading the adapters' settings failed (exit 1)")));
    QTest::qWait(kDialogPollMs);
    QCOMPARE(finished.count(), 0);
}

void NetworkDiagnosticPanelTests::aSelfAssignedAddressIsNoValidAddress() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    sak::NetworkAdapterInfo apipa;
    apipa.name = QStringLiteral("Ethernet");
    apipa.adapterType = QStringLiteral("Ethernet");
    apipa.isConnected = true;
    apipa.ipv4Addresses = {QStringLiteral("169.254.193.132")};
    sak::NetworkAdapterInfo working = apipa;
    working.name = QStringLiteral("Ethernet 2");
    working.ipv4Addresses = {QStringLiteral("10.0.2.15")};
    Q_EMIT controller->adaptersScanComplete({apipa, working});
    auto* table = panel.adapterWidget()->findChild<QTableWidget*>();
    QVERIFY(table != nullptr);
    const int status_column = 2;
    QCOMPARE(table->item(0, status_column)->text(), QStringLiteral("No valid address"));
    QVERIFY2(table->item(0, status_column)
                 ->toolTip()
                 .contains(QStringLiteral("self-assigned address 169.254.193.132")),
             qPrintable(table->item(0, status_column)->toolTip()));
    QCOMPARE(table->item(1, status_column)->text(), QStringLiteral("Connected"));
    QVERIFY(table->item(1, status_column)->toolTip().isEmpty());
}

void NetworkDiagnosticPanelTests::toolbarRestoreStartsOnTheBackedUpAdapter_data() {
    QTest::addColumn<QByteArray>("backup");
    QTest::addColumn<QString>("expected");
    QTest::newRow("by name") << QByteArray(R"({"adapterName":"Wi-Fi","adapterType":"WiFi",)")
                             << QStringLiteral("Wi-Fi");
    QTest::newRow("by type") << QByteArray(R"({"adapterName":"Office WLAN","adapterType":"WiFi",)")
                             << QStringLiteral("Wi-Fi");
    QTest::newRow("neither") << QByteArray(R"({"adapterName":"Office WLAN",)")
                             << QStringLiteral("Ethernet");
}

void NetworkDiagnosticPanelTests::toolbarRestoreStartsOnTheBackedUpAdapter() {
    QFETCH(QByteArray, backup);
    QFETCH(QString, expected);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_dialogs =
        qScopeGuard([]() { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, false); });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("backup.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(
        backup +
        R"("backupTimestamp":"2026-11-09T09:00:00","dhcpEnabled":true,"computerName":"PC"})");
    file.close();
    FakeAdapterCommands commands;
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QVERIFY(waitForStartupScan(panel));
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    sak::NetworkAdapterInfo wired;
    wired.name = QStringLiteral("Ethernet");
    wired.adapterType = QStringLiteral("Ethernet");
    sak::NetworkAdapterInfo wireless;
    wireless.name = QStringLiteral("Wi-Fi");
    wireless.adapterType = QStringLiteral("WiFi");
    Q_EMIT controller->adaptersScanComplete({wired, wireless});

    AdapterDialogDriver driver(path, QMessageBox::No);
    QVERIFY(QMetaObject::invokeMethod(&panel, "onRestoreEthernetSettings", Qt::QueuedConnection));
    QTRY_VERIFY_WITH_TIMEOUT(driver.boxes_seen.contains(QStringLiteral("Confirm Restore")),
                             kDialogTimeoutMs);
    QCOMPARE(driver.adapters_offered,
             QStringList({QStringLiteral("Ethernet"), QStringLiteral("Wi-Fi")}));
    QCOMPARE(driver.adapter_chosen_first, expected);
    QVERIFY(commands.netshCalls().isEmpty());
}

namespace {

// The two adapters the "Listen on" test scans: a VPN without a gateway, and the Ethernet adapter
// holding the default route. Neither address belongs to the PC running the test, so a server
// started on one fails without listening anywhere.
QVector<sak::NetworkAdapterInfo> listenTestAdapters() {
    sak::NetworkAdapterInfo vpn;
    vpn.name = QStringLiteral("VPN");
    vpn.isConnected = true;
    vpn.ipv4Addresses = {QStringLiteral("10.8.0.2")};
    sak::NetworkAdapterInfo ethernet;
    ethernet.name = QStringLiteral("Ethernet");
    ethernet.isConnected = true;
    ethernet.ipv4Addresses = {QStringLiteral("192.168.1.20")};
    ethernet.ipv4Gateway = QStringLiteral("192.168.1.1");
    return {vpn, ethernet};
}

QComboBox* comboNamed(sak::NetworkDiagnosticPanel& panel, const QString& accessible_name) {
    for (auto* combo : panel.findChildren<QComboBox*>()) {
        if (combo->accessibleName() == accessible_name) {
            return combo;
        }
    }
    return nullptr;
}

const QStringList kListenAddressKeys{QStringLiteral("NetworkDiagnostics/iperfServerListenAddress"),
                                     QStringLiteral("NetworkDiagnostics/lanServerListenAddress")};

}  // namespace

// The iPerf3 and LAN transfer servers each listen on one chosen adapter address. A server's list
// starts on the adapter holding the default route; the address a server was started on is
// remembered for that server alone and chosen again the next time the list is filled. Start
// Server reaches the controller's recorder, not a server: it used to start netsh (and, elevated,
// add a real inbound firewall rule) and a LAN server's PowerShell, on this PC, for real.
void NetworkDiagnosticPanelTests::listenOnStartsOnTheDefaultRouteAndRemembersEachServer() {
    for (const QString& key : kListenAddressKeys) {
        sak::PortableSettings().remove(key);
    }
    const auto forget = qScopeGuard([]() {
        for (const QString& key : kListenAddressKeys) {
            sak::PortableSettings().remove(key);
        }
    });
    const QString iperf_name = QStringLiteral("iPerf3 server listen address");
    const QString lan_name = QStringLiteral("LAN transfer server listen address");
    {
        sak::QuickActionController quick_actions;
        sak::NetworkDiagnosticPanel panel(quick_actions);
        auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
        QVERIFY(controller != nullptr);
        Q_EMIT controller->adaptersScanComplete(listenTestAdapters());
        QComboBox* iperf = comboNamed(panel, iperf_name);
        QComboBox* lan = comboNamed(panel, lan_name);
        QVERIFY(iperf != nullptr && lan != nullptr);
        QCOMPARE(iperf->count(), 2);
        QCOMPARE(iperf->currentData().toString(), QStringLiteral("192.168.1.20"));
        QCOMPARE(lan->currentData().toString(), QStringLiteral("192.168.1.20"));

        QStringList starts;
        controller->setServerStartRecorderForTesting(
            [&starts](const QString& server, uint16_t, const QHostAddress& address) {
                starts.append(server + QLatin1Char('@') + address.toString());
            });
        iperf->setCurrentIndex(iperf->findData(QStringLiteral("10.8.0.2")));
        QVERIFY(QMetaObject::invokeMethod(&panel, "onStartIperfServer", Qt::DirectConnection));
        QVERIFY(
            QMetaObject::invokeMethod(&panel, "onStartLanTransferServer", Qt::DirectConnection));
        QCOMPARE(starts,
                 QStringList({QStringLiteral("iPerf3@10.8.0.2"),
                              QStringLiteral("LAN transfer@192.168.1.20")}));
        QVERIFY2(panel.findChildren<QProcess*>().isEmpty(), "Start Server started a process");
    }
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    Q_EMIT controller->adaptersScanComplete(listenTestAdapters());
    QCOMPARE(comboNamed(panel, iperf_name)->currentData().toString(), QStringLiteral("10.8.0.2"));
    QCOMPARE(comboNamed(panel, lan_name)->currentData().toString(), QStringLiteral("192.168.1.20"));
}

// Before Start Server is pressed, the Bandwidth tab says when the chosen address needs Run as
// Admin (a server other PCs can reach needs its firewall rule), on Start Server's tooltip as the
// app's other administrator-only controls do, and on the stopped server's status. This PC only
// (loopback) needs neither. Starting from such an address is refused at once with what to do.
void NetworkDiagnosticPanelTests::iperfServerSaysBeforeStartWhenItNeedsRunAsAdmin() {
    sak::PortableSettings().remove(kListenAddressKeys.first());
    const auto forget =
        qScopeGuard([]() { sak::PortableSettings().remove(kListenAddressKeys.first()); });
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    auto* controller = panel.findChild<sak::NetworkDiagnosticController*>();
    QVERIFY(controller != nullptr);
    auto adapters = listenTestAdapters();
    sak::NetworkAdapterInfo loopback;
    loopback.name = QStringLiteral("Loopback");
    loopback.isConnected = true;
    loopback.ipv4Addresses = {QStringLiteral("127.0.0.1")};
    adapters.append(loopback);
    Q_EMIT controller->adaptersScanComplete(adapters);
    QComboBox* listen = comboNamed(panel, QStringLiteral("iPerf3 server listen address"));
    QVERIFY(listen != nullptr);
    QPushButton* start = nullptr;
    for (auto* button : panel.findChildren<QPushButton*>()) {
        if (button->accessibleDescription() == QStringLiteral("Start iPerf3 server")) {
            start = button;
        }
    }
    QVERIFY(start != nullptr);
    const auto status_text = [&panel]() {
        QStringList texts;
        for (const auto* label : panel.findChildren<QLabel*>()) {
            texts.append(label->text());
        }
        return texts;
    };
    const bool elevated = sak::ElevationManager::isElevated();

    listen->setCurrentIndex(listen->findData(QStringLiteral("192.168.1.20")));
    QCOMPARE(start->toolTip().contains(QStringLiteral("requires admin")), !elevated);
    QCOMPARE(status_text().contains(QStringLiteral("Server: Stopped (needs Run as Admin)")),
             !elevated);

    listen->setCurrentIndex(listen->findData(QStringLiteral("127.0.0.1")));
    QVERIFY2(!start->toolTip().contains(QStringLiteral("requires admin")),
             qPrintable(start->toolTip()));
    QVERIFY(!status_text().contains(QStringLiteral("Server: Stopped (needs Run as Admin)")));
    // What iPerf3's server cannot do here, on either address.
    QVERIFY2(start->toolTip().contains(QStringLiteral("one stream in one direction only")),
             qPrintable(start->toolTip()));

    if (elevated) {
        return;
    }
    listen->setCurrentIndex(listen->findData(QStringLiteral("192.168.1.20")));
    QSignalSpy errors(controller, &sak::NetworkDiagnosticController::errorOccurred);
    QVERIFY(QMetaObject::invokeMethod(&panel, "onStartIperfServer", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 5000);
    QVERIFY2(errors.first().at(0).toString().contains(
                 sak::BandwidthTester::needsElevationMessage()),
             qPrintable(errors.first().at(0).toString()));
}

// F-L4-3 (RELEASE_READINESS item 14): a table's CSV export into a folder planted as a junction
// lands nothing where it points (it was written with QSaveFile, which followed the junction).
void NetworkDiagnosticPanelTests::tableCsvIsNeverWrittenThroughAJunction() {
    sak::QuickActionController quick_actions;
    sak::NetworkDiagnosticPanel panel(quick_actions);
    QTableWidget table(1, 1);
    table.setHorizontalHeaderItem(0, new QTableWidgetItem(QStringLiteral("Host")));
    table.setItem(0, 0, new QTableWidgetItem(QStringLiteral("example-host")));
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString canary = temp.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("the canary must survive");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString link = temp.filePath(QStringLiteral("exports"));
    QVERIFY(sak::test::createJunction(link, canary));

    panel.writeTableCsv(&table, link + QStringLiteral("/hosts.csv"));
    QVERIFY(sak::test::canaryIntact(canary, canary_name, canary_bytes));
    QCOMPARE(QDir(canary).entryList(QDir::Files | QDir::Hidden | QDir::System),
             QStringList{canary_name});

    // An ordinary folder still gets the export.
    const QString plain = temp.filePath(QStringLiteral("hosts.csv"));
    panel.writeTableCsv(&table, plain);
    QFile written(plain);
    QVERIFY(written.open(QIODevice::ReadOnly));
    QVERIFY(written.readAll().contains("example-host"));
}

QTEST_MAIN(NetworkDiagnosticPanelTests)
#include "test_network_diagnostic_panel.moc"
