// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file network_diagnostic_controller.cpp
/// @brief Orchestrates all network diagnostic workers and manages state

#include "sak/network_diagnostic_controller.h"

#include "sak/active_connections_monitor.h"
#include "sak/bandwidth_tester.h"
#include "sak/connectivity_tester.h"
#include "sak/dns_diagnostic_tool.h"
#include "sak/ethernet_config_manager.h"
#include "sak/firewall_rule_auditor.h"
#include "sak/format_utils.h"
#include "sak/hosted_job_thread.h"
#include "sak/layout_constants.h"
#include "sak/network_adapter_inspector.h"
#include "sak/network_diagnostic_report_generator.h"
#include "sak/network_share_browser.h"
#include "sak/port_scanner.h"
#include "sak/thread_custody.h"
#include "sak/wifi_analyzer.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QMetaObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <utility>

namespace sak {

namespace {
constexpr int kNetworkMetricPrecision = 2;
constexpr int kLanReportIntervalMs = sak::kTimerProgressPollMs;
constexpr double kNetworkMillisecondsPerSecond = 1000.0;
constexpr double kBitsPerByte = 8.0;
constexpr double kMegabit = 1'000'000.0;
constexpr unsigned char kBytePatternMask = 0xFF;
constexpr int kLanUploadPumpIntervalMs = 20;
// How long teardown waits, for every operation thread together, after cancel() before it hands a
// thread still running to ThreadCustody (cleanupAllThreads).
constexpr int kWorkerStopWaitMs = 5000;
constexpr int kLanUploadConnectTimeoutMs = sak::kTimeoutProcessShortMs;
// Past an upload's duration and connect timeout, how long its job may still take before it is
// asked to stop, and how long it then has (it polls the cancel flag every pump interval).
constexpr int kLanUploadOverrunGraceMs = 30'000;
constexpr int kLanUploadStopGraceMs = 5000;
constexpr int kLanSocketQueueBlocks = 64;
// Upper bounds for LAN transfer parameters. A non-GUI API caller (the GUI spinboxes are
// already bounded) must not pass values that overflow the int block buffer
// (blockSizeKB * 1024), the int socket-queue threshold (blockSize * kLanSocketQueueBlocks),
// or the int duration-ms (durationSec * 1000). These caps keep every product well inside
// INT_MAX: 8192 KB * 1024 * 64 blocks == 536'870'912 < 2^31, 3600 s * 1000 == 3'600'000.
constexpr int kMaxLanDurationSec = 3600;
constexpr int kMaxLanBlockSizeKb = 8192;
// A silent (idle) LAN client socket is closed after this long so an unauthenticated peer
// cannot hold the single accepted slot open indefinitely without sending data.
constexpr int kLanIdleTimeoutMs = 30'000;
// Cap the per-session speed-sample history so a long-lived transfer cannot grow the sample
// vector without bound; once reached, further samples are measured but not retained.
constexpr int kLanMaxSpeedSamples = 100'000;
// Absolute per-session ceiling for a received transfer, independent of activity. The idle
// timeout closes a silent peer; this additionally bounds a peer that streams continuously, so an
// unauthenticated client cannot hold the single accepted slot indefinitely (and the received
// total is bounded by link-speed times this ceiling). Sized well above the longest legitimate
// client run (kMaxLanDurationSec == 3600 s) so a full-length test never trips it.
constexpr int kLanReceiveMaxSessionSec = 7200;
constexpr int kLanReceiveMaxSessionMs = kLanReceiveMaxSessionSec *
                                        static_cast<int>(kNetworkMillisecondsPerSecond);

// Set true by NetworkDiagnosticController::cancel() to abort an in-flight LAN upload
// cooperatively; the upload worker polls this in pump() and finishes fail-closed. Only one LAN
// upload runs at a time (State::RunningLanTransfer is a single-instance worker group), so one
// TU-local flag suffices; runLanUpload() clears it before each new transfer.
std::atomic<bool> g_lanUploadCancelled{false};

// Posts each report to the application object, where it runs against @p controller only if that
// still exists: a worker thread can outlive its controller (retained in ThreadCustody), so it must
// never reach it directly. The controller lives on the application thread, where the guarded
// pointer is read.
using ControllerReport = std::function<void(NetworkDiagnosticController&)>;
std::function<void(ControllerReport)> controllerReporter(NetworkDiagnosticController* controller) {
    Q_ASSERT(controller->thread() == QCoreApplication::instance()->thread());
    const QPointer<NetworkDiagnosticController> guarded(controller);
    return [guarded](ControllerReport report) {
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [guarded, report = std::move(report)] {
                if (guarded) {
                    report(*guarded);
                }
            },
            Qt::QueuedConnection);
    };
}

// Drain and drop any client sockets queued behind the one already being served, enforcing the
// single-client cap even if several peers connect within one event-loop turn.
void rejectExtraPendingClients(QTcpServer* server) {
    for (auto* extra = server->nextPendingConnection(); extra != nullptr;
         extra = server->nextPendingConnection()) {
        extra->abort();
        extra->deleteLater();
    }
}
}  // namespace

// The worker objects live in this thread initially; long-running operations use runOnThread()
// to execute on a worker thread. They are listed here in member declaration order.
NetworkDiagnosticController::NetworkDiagnosticController(QObject* parent)
    : QObject(parent)
    , m_adapter_inspector(std::make_shared<NetworkAdapterInspector>())
    , m_connectivity_tester(std::make_shared<ConnectivityTester>())
    , m_dns_tool(std::make_shared<DnsDiagnosticTool>())
    , m_port_scanner(std::make_shared<PortScanner>())
    , m_bandwidth_tester(std::make_shared<BandwidthTester>())
    , m_wifi_analyzer(std::make_shared<WiFiAnalyzer>())
    , m_connectionMonitor(std::make_unique<ActiveConnectionsMonitor>())
    , m_firewall_auditor(std::make_shared<FirewallRuleAuditor>())
    , m_share_browser(std::make_shared<NetworkShareBrowser>())
    , m_report_generator(std::make_shared<NetworkDiagnosticReportGenerator>()) {
    // Left in the body deliberately, and NOT because the init list could not take it: this is
    // the last unique_ptr member declared, so an init-list entry would construct at exactly the
    // same point. It is the one worker with a QObject parent, and moving a `this`-parented
    // construction into an init list hands the child a partially constructed parent. cppcheck
    // does not flag it, and the useInitializationList findings above were all parentless.
    m_ethernetConfigManager = std::make_unique<EthernetConfigManager>(this);

    connectWorkerSignals();
}

NetworkDiagnosticController::~NetworkDiagnosticController() {
    cancel();
    cleanupAllThreads();

    // Ensure workers with timers are stopped
    m_connectionMonitor->stopMonitoring();
    m_wifi_analyzer->stopContinuousScan();
}

NetworkDiagnosticController::State NetworkDiagnosticController::currentState() const {
    if (m_activeOps.isEmpty()) {
        return State::Idle;
    }
    return *m_activeOps.constBegin();
}

bool NetworkDiagnosticController::isOperationActive(State op) const {
    return m_activeOps.contains(op);
}

bool NetworkDiagnosticController::hasActiveOperations() const {
    return !m_activeOps.isEmpty();
}

void NetworkDiagnosticController::setState(State s) {
    // Legacy compat: Idle means remove all ops, else add the op
    if (s == State::Idle) {
        const auto ops = m_activeOps;
        for (const auto op : ops) {
            removeOperation(op);
        }
    } else {
        addOperation(s);
    }
}

void NetworkDiagnosticController::addOperation(State op) {
    if (op == State::Idle) {
        return;
    }
    m_activeOps.insert(op);
    m_state = op;
    Q_EMIT operationStarted(static_cast<int>(op));
    Q_EMIT stateChanged(static_cast<int>(op));
}

void NetworkDiagnosticController::removeOperation(State op) {
    if (!m_activeOps.remove(op)) {
        return;  // Already removed (e.g., by both completion signal and QThread::finished)
    }
    Q_EMIT operationFinished(static_cast<int>(op));
    if (m_activeOps.isEmpty()) {
        m_state = State::Idle;
        Q_EMIT stateChanged(static_cast<int>(State::Idle));
    } else {
        m_state = *m_activeOps.constBegin();
    }
}

bool NetworkDiagnosticController::isWorkerGroupBusy(State op) const {
    // Operations sharing a worker instance cannot run concurrently
    // because they share a cancel flag and internal state.
    switch (op) {
    case State::RunningPing:
    case State::RunningTraceroute:
    case State::RunningMtr:
        return m_activeOps.contains(State::RunningPing) ||
               m_activeOps.contains(State::RunningTraceroute) ||
               m_activeOps.contains(State::RunningMtr);
    default:
        return m_activeOps.contains(op);
    }
}

void NetworkDiagnosticController::runOnThread(std::function<void()> work,
                                              State operation_state,
                                              std::function<void()> after_finished) {
    if (isWorkerGroupBusy(operation_state)) {
        Q_EMIT errorOccurred(QStringLiteral("That operation is already in progress"));
        return;
    }

    // Drop any prior cached result for this op BEFORE it runs: if this run fails or is
    // canceled, the stale prior-run data must not remain eligible for the next report.
    clearCacheFor(operation_state);
    // Record that this diagnostic was attempted so the report can render an explicit
    // "not run" marker if the run fails or yields nothing, instead of silently omitting it.
    m_attemptedOps.insert(operation_state);

    cleanupThread(operation_state, kWorkerStopWaitMs);
    addOperation(operation_state);

    // The thread owns `work` and everything it captured: released past its stop deadline, it is
    // retained in ThreadCustody with them, never terminated and never waited on without bound.
    // By design the worker QObject keeps this thread's affinity while work() runs synchronously
    // on the worker thread; results cross back through queued AutoConnection signals.
    QThread* const thread = QThread::create(std::move(work));
    m_worker_threads.insert(operation_state, thread);

    // Auto-cleanup when thread finishes, then the caller's continuation (on this thread).
    QObject::connect(thread,
                     &QThread::finished,
                     this,
                     [this, operation_state, after_finished = std::move(after_finished)] {
                         removeOperation(operation_state);
                         if (after_finished) {
                             after_finished();
                         }
                     });

    thread->start();
}

void NetworkDiagnosticController::cleanupThread(State op, int stop_wait_ms) {
    QThread* const thread = m_worker_threads.take(op);
    if (thread == nullptr) {
        return;
    }
    // Every worker polls the cancel issued before teardown and has a bounded internal timeout,
    // so a thread normally finishes well within stop_wait_ms. One that does not is reported and
    // retained with the work it runs -- which holds the worker object it uses -- instead of being
    // joined without bound on this (the GUI) thread; terminate() is never used.
    ThreadCustody::release(std::unique_ptr<QThread>(thread), {}, stop_wait_ms);
}

void NetworkDiagnosticController::cleanupAllThreads() {
    const QDeadlineTimer deadline(kWorkerStopWaitMs);
    const auto states = m_worker_threads.keys();
    for (const auto op : states) {
        cleanupThread(op, static_cast<int>(std::max<qint64>(deadline.remainingTime(), 0)));
    }
}

void NetworkDiagnosticController::clearCacheFor(State op) {
    switch (op) {
    case State::ScanningAdapters:
        m_cachedAdapters.clear();
        break;
    case State::RunningPing:
        m_cachedPing = PingResult{};
        break;
    case State::RunningTraceroute:
        m_cachedTraceroute = TracerouteResult{};
        break;
    case State::ScanningPorts:
        m_cachedPortScan.clear();
        break;
    case State::RunningBandwidthTest:
        m_cachedBandwidth = BandwidthTestResult{};
        break;
    case State::ScanningWiFi:
        m_cachedWifi.clear();
        break;
    case State::AuditingFirewall:
        m_cachedFirewallRules.clear();
        m_cachedFirewallConflicts.clear();
        m_cachedFirewallGaps.clear();
        break;
    case State::MonitoringConnections:
        m_cachedConnections.clear();
        break;
    case State::BrowsingShares:
        m_cachedShares.clear();
        break;
    default:
        // RunningDnsQuery deliberately accumulates across queries (append-on-success), and
        // Idle/report/LAN ops own no result cache -- nothing to clear.
        break;
    }
}

bool NetworkDiagnosticController::canGenerateReport() const {
    return std::ranges::all_of(m_activeOps,
                               [](State op) { return op == State::MonitoringConnections; });
}

void NetworkDiagnosticController::connectWorkerSignals() {
    connectAdapterInspectorSignals();
    connectConnectivityTesterSignals();
    connectDnsToolSignals();
    connectPortScannerSignals();
    connectBandwidthTesterSignals();
    connectWifiAnalyzerSignals();
    connectConnectionMonitorSignals();
    connectFirewallAuditorSignals();
    connectShareBrowserSignals();
    connectReportGeneratorSignals();
    connectEthernetConfigManagerSignals();
}

void NetworkDiagnosticController::connectAdapterInspectorSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_adapter_inspector);
    connect(
        m_adapter_inspector.get(),
        &NetworkAdapterInspector::scanComplete,
        this,
        [this](const QVector<NetworkAdapterInfo>& adapters) {
            m_cachedAdapters = adapters;
            Q_EMIT adaptersScanComplete(adapters);
            Q_EMIT logOutput(
                QStringLiteral("Adapter scan complete: %1 adapters found").arg(adapters.size()));
            removeOperation(State::ScanningAdapters);
        });
    connect(m_adapter_inspector.get(),
            &NetworkAdapterInspector::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectConnectivityTesterSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_connectivity_tester);
    connect(m_connectivity_tester.get(),
            &ConnectivityTester::pingReply,
            this,
            &NetworkDiagnosticController::pingReplyReceived);
    connect(m_connectivity_tester.get(),
            &ConnectivityTester::pingComplete,
            this,
            [this](const PingResult& result) {
                m_cachedPing = result;
                Q_EMIT pingComplete(result);
                Q_EMIT logOutput(QStringLiteral("Ping complete: %1/%2 received, avg %3 ms")
                                     .arg(result.received)
                                     .arg(result.sent)
                                     .arg(result.avgRtt, 0, 'f', 1));
                removeOperation(State::RunningPing);
            });

    connect(m_connectivity_tester.get(),
            &ConnectivityTester::tracerouteHop,
            this,
            &NetworkDiagnosticController::tracerouteHopReceived);
    connect(m_connectivity_tester.get(),
            &ConnectivityTester::tracerouteComplete,
            this,
            [this](const TracerouteResult& result) {
                m_cachedTraceroute = result;
                Q_EMIT tracerouteComplete(result);
                Q_EMIT logOutput(QStringLiteral("Traceroute to %1 complete: %2 hops")
                                     .arg(result.target)
                                     .arg(result.hops.size()));
                removeOperation(State::RunningTraceroute);
            });

    connect(m_connectivity_tester.get(),
            &ConnectivityTester::mtrUpdate,
            this,
            &NetworkDiagnosticController::mtrUpdateReceived);
    connect(m_connectivity_tester.get(),
            &ConnectivityTester::mtrComplete,
            this,
            [this](const MtrResult& result) {
                Q_EMIT mtrComplete(result);
                Q_EMIT logOutput(QStringLiteral("MTR to %1 complete: %2 cycles")
                                     .arg(result.target)
                                     .arg(result.totalCycles));
                removeOperation(State::RunningMtr);
            });

    connect(m_connectivity_tester.get(),
            &ConnectivityTester::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectDnsToolSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_dns_tool);
    connect(m_dns_tool.get(),
            &DnsDiagnosticTool::queryComplete,
            this,
            [this](const DnsQueryResult& result) {
                m_cachedDns.append(result);
                Q_EMIT dnsQueryComplete(result);
                Q_EMIT logOutput(QStringLiteral("DNS query for %1 (%2): %3 answers in %4 ms")
                                     .arg(result.queryName, result.recordType)
                                     .arg(result.answers.size())
                                     .arg(result.responseTimeMs, 0, 'f', 1));
                removeOperation(State::RunningDnsQuery);
            });
    connect(m_dns_tool.get(),
            &DnsDiagnosticTool::comparisonComplete,
            this,
            [this](const DnsServerComparison& comparison) {
                Q_EMIT dnsComparisonComplete(comparison);
                Q_EMIT logOutput(
                    QStringLiteral("DNS comparison complete: %1 servers, "
                                   "agreement: %2")
                        .arg(comparison.results.size())
                        .arg(comparison.allAgree ? QStringLiteral("YES") : QStringLiteral("NO")));
                removeOperation(State::RunningDnsQuery);
            });
    connect(m_dns_tool.get(),
            &DnsDiagnosticTool::dnsCacheResults,
            this,
            &NetworkDiagnosticController::dnsCacheResults);
    connect(m_dns_tool.get(),
            &DnsDiagnosticTool::dnsCacheFlushed,
            this,
            &NetworkDiagnosticController::dnsCacheFlushed);
    connect(m_dns_tool.get(),
            &DnsDiagnosticTool::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectPortScannerSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_port_scanner);
    connect(m_port_scanner.get(),
            &PortScanner::portScanned,
            this,
            &NetworkDiagnosticController::portScannedResult);
    connect(m_port_scanner.get(),
            &PortScanner::scanProgress,
            this,
            &NetworkDiagnosticController::portScanProgress);
    connect(m_port_scanner.get(),
            &PortScanner::scanComplete,
            this,
            [this](const QVector<PortScanResult>& results) {
                m_cachedPortScan = results;
                Q_EMIT portScanComplete(results);
                int openCount = 0;
                for (const auto& r : results) {
                    if (r.state == PortScanResult::State::Open) {
                        ++openCount;
                    }
                }
                Q_EMIT logOutput(QStringLiteral("Port scan complete: %1 ports scanned, %2 open")
                                     .arg(results.size())
                                     .arg(openCount));
                removeOperation(State::ScanningPorts);
            });
    connect(m_port_scanner.get(),
            &PortScanner::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectBandwidthTesterSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_bandwidth_tester);
    connect(m_bandwidth_tester.get(),
            &BandwidthTester::serverStarted,
            this,
            &NetworkDiagnosticController::iperfServerStarted);
    connect(m_bandwidth_tester.get(),
            &BandwidthTester::serverStopped,
            this,
            &NetworkDiagnosticController::iperfServerStopped);
    connect(m_bandwidth_tester.get(),
            &BandwidthTester::serverTestServed,
            this,
            [this](const IperfServedTest& test) {
                Q_EMIT logOutput(QStringLiteral("iPerf3 server: %1").arg(servedTestText(test)));
                Q_EMIT iperfServerTestServed(test);
            });
    connect(m_bandwidth_tester.get(),
            &BandwidthTester::testProgress,
            this,
            &NetworkDiagnosticController::bandwidthProgress);
    connect(m_bandwidth_tester.get(),
            &BandwidthTester::testComplete,
            this,
            [this](const BandwidthTestResult& result) {
                m_cachedBandwidth = result;
                Q_EMIT bandwidthComplete(result);
                Q_EMIT logOutput(iperfLogLine(result));
                removeOperation(State::RunningBandwidthTest);
            });
    connect(m_bandwidth_tester.get(),
            &BandwidthTester::httpSpeedTestComplete,
            this,
            [this](double dl, double ul, double latency) {
                Q_EMIT httpSpeedComplete(dl, ul, latency);
                Q_EMIT logOutput(httpSpeedLogLine(dl, ul, latency));
                removeOperation(State::RunningBandwidthTest);
            });
    // Connected to the public signal so a speed test's numbers reach the report by the same route
    // they reach the panel. Without this the report listed a finished test as not run.
    connect(this,
            &NetworkDiagnosticController::httpSpeedComplete,
            this,
            &NetworkDiagnosticController::cacheHttpSpeedResult);
    connect(m_bandwidth_tester.get(),
            &BandwidthTester::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

QString NetworkDiagnosticController::iperfLogLine(const BandwidthTestResult& result) {
    // A stopped or failed run completes with an empty result. Never log that as a speed.
    if (!result.hasMeasurement()) {
        return QStringLiteral("Bandwidth test ended without a result");
    }
    return QStringLiteral("Bandwidth test: DL %1 Mbps, UL %2 Mbps")
        .arg(result.downloadMbps, 0, 'f', kNetworkMetricPrecision)
        .arg(result.uploadMbps, 0, 'f', kNetworkMetricPrecision);
}

QString NetworkDiagnosticController::servedTestText(const IperfServedTest& test) {
    return QStringLiteral("served a %1 test from %2: received %3 Mbps, sent %4 Mbps over %5 s")
        .arg(test.protocol, test.client_address)
        .arg(test.received_mbps, 0, 'f', 1)
        .arg(test.sent_mbps, 0, 'f', 1)
        .arg(test.duration_sec, 0, 'f', 1);
}

QString NetworkDiagnosticController::httpSpeedLogLine(double downloadMbps,
                                                      double uploadMbps,
                                                      double latencyMs) {
    // A stopped or failed run completes with zeros. Never log those as a speed.
    if (downloadMbps <= 0.0 && uploadMbps <= 0.0) {
        return QStringLiteral("HTTP speed test ended without a result");
    }
    // A negative latency means the probe could not measure one. Say so rather than printing it as
    // a number: it used to arrive here coerced to 0.0 and was logged as "latency 0.0 ms", which
    // reads as an ideal connection.
    const QString latency_text = latencyMs < 0.0
                                     ? QStringLiteral("unknown")
                                     : QStringLiteral("%1 ms").arg(latencyMs, 0, 'f', 1);
    return QStringLiteral("HTTP speed test: DL %1 Mbps, UL %2 Mbps, latency %3")
        .arg(downloadMbps, 0, 'f', kNetworkMetricPrecision)
        .arg(uploadMbps, 0, 'f', kNetworkMetricPrecision)
        .arg(latency_text);
}

void NetworkDiagnosticController::cacheHttpSpeedResult(double downloadMbps,
                                                       double uploadMbps,
                                                       double latencyMs) {
    BandwidthTestResult result;
    result.mode = BandwidthTestResult::TestMode::WanHttp;
    result.target = QString::fromLatin1(BandwidthTester::kHttpSpeedTestHost);
    result.downloadMbps = downloadMbps;
    result.uploadMbps = uploadMbps;
    result.latencyMs = latencyMs;
    result.timestamp = QDateTime::currentDateTime();
    m_cachedBandwidth = std::move(result);
}

void NetworkDiagnosticController::connectWifiAnalyzerSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_wifi_analyzer);
    connect(m_wifi_analyzer.get(),
            &WiFiAnalyzer::scanComplete,
            this,
            [this](const QVector<WiFiNetworkInfo>& networks) {
                m_cachedWifi = networks;
                Q_EMIT wifiScanComplete(networks);

                const auto channels = WiFiAnalyzer::calculateChannelUtilization(networks);
                Q_EMIT wifiChannelUtilization(channels);

                Q_EMIT logOutput(
                    QStringLiteral("Wi-Fi scan complete: %1 networks found").arg(networks.size()));
                removeOperation(State::ScanningWiFi);
            });
    connect(m_wifi_analyzer.get(),
            &WiFiAnalyzer::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectConnectionMonitorSignals() {
    connect(m_connectionMonitor.get(),
            &ActiveConnectionsMonitor::connectionsUpdated,
            this,
            [this](const QVector<ConnectionInfo>& connections) {
                m_cachedConnections = connections;
                Q_EMIT connectionsUpdated(connections);
            });
    connect(m_connectionMonitor.get(),
            &ActiveConnectionsMonitor::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectFirewallAuditorSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_firewall_auditor);
    connect(m_firewall_auditor.get(),
            &FirewallRuleAuditor::auditComplete,
            this,
            [this](const QVector<FirewallRule>& rules,
                   const QVector<FirewallConflict>& conflicts,
                   const QVector<FirewallGap>& gaps) {
                m_cachedFirewallRules = rules;
                m_cachedFirewallConflicts = conflicts;
                m_cachedFirewallGaps = gaps;
                Q_EMIT firewallAuditComplete(rules, conflicts, gaps);
                Q_EMIT logOutput(QStringLiteral("Firewall audit: %1 rules, %2 conflicts, %3 gaps")
                                     .arg(rules.size())
                                     .arg(conflicts.size())
                                     .arg(gaps.size()));
                removeOperation(State::AuditingFirewall);
            });
    connect(m_firewall_auditor.get(),
            &FirewallRuleAuditor::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectShareBrowserSignals() {
    // The constructor make_unique's every worker before it calls connectWorkerSignals().
    Q_ASSERT(m_share_browser);
    connect(m_share_browser.get(),
            &NetworkShareBrowser::discoveryComplete,
            this,
            [this](const QVector<NetworkShareInfo>& shares) {
                m_cachedShares = shares;
                Q_EMIT sharesDiscovered(shares);
                Q_EMIT logOutput(
                    QStringLiteral("Share discovery: %1 shares found").arg(shares.size()));
                removeOperation(State::BrowsingShares);
            });
    // A discovery that did NOT complete must not populate the share cache: m_cachedShares feeds
    // the report, which would then present a truncated list as this host's share inventory. The
    // cache was already dropped by clearCacheFor() when the run started, so leaving it untouched
    // is the fail-closed action -- surface the reason and end the operation.
    connect(m_share_browser.get(),
            &NetworkShareBrowser::discoveryFailed,
            this,
            [this](const QVector<NetworkShareInfo>& partial_shares, const QString& reason) {
                Q_EMIT errorOccurred(reason);
                Q_EMIT logOutput(QStringLiteral("Share discovery incomplete: %1 (%2 partial "
                                                "entries discarded)")
                                     .arg(reason)
                                     .arg(partial_shares.size()));
                removeOperation(State::BrowsingShares);
            });
    connect(m_share_browser.get(),
            &NetworkShareBrowser::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectReportGeneratorSignals() {
    connect(m_report_generator.get(),
            &NetworkDiagnosticReportGenerator::reportGenerated,
            this,
            [this](QString path) {
                Q_EMIT reportGenerated(path);
                Q_EMIT logOutput(QStringLiteral("Report generated: %1").arg(path));
                removeOperation(State::GeneratingReport);
            });
    connect(m_report_generator.get(),
            &NetworkDiagnosticReportGenerator::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

void NetworkDiagnosticController::connectEthernetConfigManagerSignals() {
    connect(m_ethernetConfigManager.get(),
            &EthernetConfigManager::logOutput,
            this,
            &NetworkDiagnosticController::logOutput);
    connect(m_ethernetConfigManager.get(),
            &EthernetConfigManager::errorOccurred,
            this,
            &NetworkDiagnosticController::errorOccurred);
}

// ===================================================================
// Diagnostic Methods
// ===================================================================

void NetworkDiagnosticController::scanAdapters() {
    Q_EMIT statusMessage(QStringLiteral("Scanning network adapters..."), 0);
    // Only a scan that will start clears a cancel: one still running stays canceled.
    if (!isWorkerGroupBusy(State::ScanningAdapters)) {
        m_adapter_inspector->resetCancel();
    }
    runOnThread([inspector = m_adapter_inspector] { inspector->scan(); }, State::ScanningAdapters);
}

void NetworkDiagnosticController::ping(const PingParams& params) {
    if (params.target.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Ping target cannot be empty"));
        return;
    }

    Q_EMIT statusMessage(QStringLiteral("Pinging %1...").arg(params.target), 0);
    Q_EMIT logOutput(QStringLiteral("Starting ping to %1 (%2 packets, %3 ms timeout)")
                         .arg(params.target)
                         .arg(params.count)
                         .arg(params.timeout_ms));

    ConnectivityTester::PingConfig config;
    config.target = params.target;
    config.count = params.count;
    config.intervalMs = params.interval_ms;
    config.timeoutMs = params.timeout_ms;
    config.packetSizeBytes = params.packet_size;
    config.ttl = params.ttl;

    runOnThread([tester = m_connectivity_tester, config] { tester->ping(config); },
                State::RunningPing);
}

void NetworkDiagnosticController::traceroute(
    const QString& target, int maxHops, int timeoutMs, int probesPerHop, bool resolveHostnames) {
    if (target.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Traceroute target cannot be empty"));
        return;
    }

    Q_EMIT statusMessage(QStringLiteral("Tracing route to %1...").arg(target), 0);
    Q_EMIT logOutput(
        QStringLiteral("Starting traceroute to %1 (max %2 hops)").arg(target).arg(maxHops));

    ConnectivityTester::TracerouteConfig config;
    config.target = target;
    config.maxHops = maxHops;
    config.timeoutMs = timeoutMs;
    config.probesPerHop = probesPerHop;
    config.resolveHostnames = resolveHostnames;

    runOnThread([tester = m_connectivity_tester, config] { tester->traceroute(config); },
                State::RunningTraceroute);
}

void NetworkDiagnosticController::mtr(
    const QString& target, int cycles, int intervalMs, int maxHops, int timeoutMs) {
    if (target.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("MTR target cannot be empty"));
        return;
    }

    Q_EMIT statusMessage(QStringLiteral("Running MTR to %1...").arg(target), 0);
    Q_EMIT logOutput(QStringLiteral("Starting MTR to %1 (%2 cycles)").arg(target).arg(cycles));

    ConnectivityTester::MtrConfig config;
    config.target = target;
    config.cycles = cycles;
    config.intervalMs = intervalMs;
    config.maxHops = maxHops;
    config.timeoutMs = timeoutMs;

    runOnThread([tester = m_connectivity_tester, config] { tester->mtr(config); },
                State::RunningMtr);
}

void NetworkDiagnosticController::dnsQuery(const QString& hostname,
                                           const QString& recordType,
                                           const QString& dnsServer) {
    if (hostname.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("DNS hostname cannot be empty"));
        return;
    }

    Q_EMIT statusMessage(QStringLiteral("Querying DNS for %1...").arg(hostname), 0);

    runOnThread(
        [dns = m_dns_tool, hostname, recordType, dnsServer] {
            dns->query(hostname, recordType, dnsServer);
        },
        State::RunningDnsQuery);
}

void NetworkDiagnosticController::dnsReverseLookup(const QString& ipAddress,
                                                   const QString& dnsServer) {
    if (ipAddress.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("IP address cannot be empty"));
        return;
    }

    Q_EMIT statusMessage(QStringLiteral("Reverse DNS lookup for %1...").arg(ipAddress), 0);

    runOnThread(
        [dns = m_dns_tool, ipAddress, dnsServer] { dns->reverseLookup(ipAddress, dnsServer); },
        State::RunningDnsQuery);
}

void NetworkDiagnosticController::dnsCompare(const QString& hostname,
                                             const QString& recordType,
                                             const QStringList& servers) {
    if (hostname.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("DNS hostname cannot be empty"));
        return;
    }

    Q_EMIT statusMessage(QStringLiteral("Comparing DNS servers for %1...").arg(hostname), 0);
    Q_EMIT logOutput(
        QStringLiteral("Comparing %1 DNS servers for %2").arg(servers.size()).arg(hostname));

    runOnThread(
        [dns = m_dns_tool, hostname, recordType, servers] {
            dns->compareServers(hostname, recordType, servers);
        },
        State::RunningDnsQuery);
}

void NetworkDiagnosticController::dnsInspectCache() {
    Q_EMIT statusMessage(QStringLiteral("Inspecting DNS cache..."), 0);

    runOnThread([dns = m_dns_tool] { dns->inspectDnsCache(); }, State::RunningDnsQuery);
}

void NetworkDiagnosticController::dnsFlushCache() {
    Q_EMIT statusMessage(QStringLiteral("Flushing DNS cache..."), 0);

    runOnThread([dns = m_dns_tool] { dns->flushDnsCache(); }, State::RunningDnsQuery);
}

void NetworkDiagnosticController::scanPorts(const PortScanParams& params) {
    if (params.target.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Port scan target cannot be empty"));
        return;
    }

    PortScanner::ScanConfig config;
    config.target = params.target;
    config.ports = params.ports;
    config.portRangeStart = params.range_start;
    config.portRangeEnd = params.range_end;
    config.timeoutMs = params.timeout_ms;
    config.maxConcurrent = params.max_concurrent;
    config.grabBanners = params.grab_banners;

    Q_EMIT statusMessage(QStringLiteral("Scanning ports on %1...").arg(params.target), 0);
    Q_EMIT logOutput(QStringLiteral("Starting port scan on %1").arg(params.target));

    runOnThread([scanner = m_port_scanner, config] { scanner->scan(config); },
                State::ScanningPorts);
}

void NetworkDiagnosticController::startIperfServer(uint16_t port,
                                                   const QHostAddress& bind_address) {
    if (m_serverStartRecorder) {
        m_serverStartRecorder(QStringLiteral("iPerf3"), port, bind_address);
        return;
    }
    m_bandwidth_tester->startIperfServer(port, bind_address);
}

QVector<NetworkDiagnosticController::ServerListenChoice>
NetworkDiagnosticController::serverListenChoices(const QVector<NetworkAdapterInfo>& adapters) {
    QVector<ServerListenChoice> choices;
    for (const auto& adapter : adapters) {
        if (!adapter.isConnected) {
            continue;
        }
        const QString gateway = adapter.ipv4Gateway.trimmed();
        const bool default_route = !gateway.isEmpty() && gateway != QStringLiteral("0.0.0.0");
        for (const auto& address : adapter.ipv4Addresses) {
            if (!BandwidthTester::isSpecificListenAddress(QHostAddress(address))) {
                continue;
            }
            choices.append({
                .label = QStringLiteral("%1 - %2").arg(adapter.name, address),
                .address = address,
                .default_route = default_route,
            });
        }
    }
    return choices;
}

int NetworkDiagnosticController::preferredListenChoice(const QVector<ServerListenChoice>& choices,
                                                       const QString& remembered) {
    const auto by_address =
        std::ranges::find_if(choices, [&remembered](const ServerListenChoice& choice) {
            return !remembered.isEmpty() && choice.address == remembered;
        });
    if (by_address != choices.cend()) {
        return static_cast<int>(std::distance(choices.cbegin(), by_address));
    }
    const auto by_route = std::ranges::find_if(choices, [](const ServerListenChoice& choice) {
        return choice.default_route;
    });
    if (by_route != choices.cend()) {
        return static_cast<int>(std::distance(choices.cbegin(), by_route));
    }
    return choices.isEmpty() ? -1 : 0;
}

void NetworkDiagnosticController::stopIperfServer() {
    m_bandwidth_tester->stopIperfServer();
}

bool NetworkDiagnosticController::isIperfServerRunning() const {
    return m_bandwidth_tester->isServerRunning();
}

void NetworkDiagnosticController::runBandwidthTest(const BandwidthTestParams& params) {
    if (params.server_addr.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Bandwidth test server address cannot be empty"));
        return;
    }

    BandwidthTester::IperfConfig config;
    config.serverAddress = params.server_addr;
    config.port = params.port;
    config.durationSec = params.duration_sec;
    config.parallelStreams = params.streams;
    config.bidirectional = params.bidirectional;
    config.udpMode = params.udp;

    Q_EMIT statusMessage(
        QStringLiteral("Running bandwidth test against %1...").arg(params.server_addr), 0);
    Q_EMIT logOutput(QStringLiteral("Starting iPerf3 test to %1:%2 (%3s, %4 streams)")
                         .arg(params.server_addr)
                         .arg(params.port)
                         .arg(params.duration_sec)
                         .arg(params.streams));

    runOnThread([tester = m_bandwidth_tester, config] { tester->runIperfTest(config); },
                State::RunningBandwidthTest);
}

void NetworkDiagnosticController::runHttpSpeedTest() {
    Q_EMIT statusMessage(QStringLiteral("Running HTTP speed test..."), 0);
    Q_EMIT logOutput(QStringLiteral("Starting HTTP-based speed test"));

    runOnThread([tester = m_bandwidth_tester] { tester->runHttpSpeedTest(); },
                State::RunningBandwidthTest);
}

void NetworkDiagnosticController::scanWiFi() {
    Q_EMIT statusMessage(QStringLiteral("Scanning Wi-Fi networks..."), 0);

    runOnThread([analyzer = m_wifi_analyzer] { analyzer->scan(); }, State::ScanningWiFi);
}

void NetworkDiagnosticController::startContinuousWiFiScan(int intervalMs) {
    // The one-shot scanWiFi() runs WiFiAnalyzer::scan() on a WORKER thread, while this continuous
    // path and its GUI-thread timer write the same (unsynchronized) WiFiAnalyzer::m_lastScan and
    // drive the same WLAN handle. Register ScanningWiFi and gate on the shared-worker busy check so
    // the two are mutually exclusive: an in-flight one-shot scan blocks starting continuous, and an
    // active continuous scan blocks a one-shot (scanWiFi already routes through the same gate).
    // Without this the two threads race the QVector d-pointer -> double-free / use-after-free.
    if (isWorkerGroupBusy(State::ScanningWiFi)) {
        Q_EMIT errorOccurred(QStringLiteral("A Wi-Fi scan is already in progress"));
        return;
    }
    Q_EMIT logOutput(
        QStringLiteral("Starting continuous Wi-Fi scan (interval: %1 ms)").arg(intervalMs));
    // The first scan is a full WlanScan plus a wait for the driver's completion notification, so
    // it runs on the worker exactly like a one-off scanWiFi(); it used to run inline here, on the
    // GUI thread. The periodic refresh (a quick cached-list read) starts only once it has landed,
    // so the worker and the GUI-thread timer never touch the analyzer at the same time.
    m_continuousWiFiIntervalMs = intervalMs;
    m_continuousWiFiRequested = true;
    runOnThread([analyzer = m_wifi_analyzer] { analyzer->scan(); },
                State::ScanningWiFi,
                [this] { beginContinuousWiFiRefresh(); });
}

void NetworkDiagnosticController::beginContinuousWiFiRefresh() {
    if (!m_continuousWiFiRequested) {
        return;  // stopped while the first scan was still running
    }
    addOperation(State::ScanningWiFi);
    m_wifi_analyzer->startContinuousScan(m_continuousWiFiIntervalMs);
}

void NetworkDiagnosticController::stopContinuousWiFiScan() {
    m_continuousWiFiRequested = false;
    m_wifi_analyzer->stopContinuousScan();
    removeOperation(State::ScanningWiFi);
    Q_EMIT logOutput(QStringLiteral("Continuous Wi-Fi scan stopped"));
}

bool NetworkDiagnosticController::isWiFiAvailable() const {
    return m_wifi_analyzer->isWiFiAvailable();
}

void NetworkDiagnosticController::startConnectionMonitor(
    int refreshMs, bool showTcp, bool showUdp, const QString& processFilter, uint16_t portFilter) {
    ActiveConnectionsMonitor::MonitorConfig config;
    config.refreshIntervalMs = refreshMs;
    config.showTcp = showTcp;
    config.showUdp = showUdp;
    config.filterProcessName = processFilter;
    config.filterPort = portFilter;

    Q_EMIT logOutput(QStringLiteral("Starting connection monitor (refresh: %1 ms)").arg(refreshMs));
    // Drop any stale prior-run connections so a monitor that yields nothing this run cannot
    // surface a previous run's connections in a report.
    clearCacheFor(State::MonitoringConnections);
    // The monitor does not run through runOnThread(); record its attempt here so an empty
    // result renders a "not run" marker in the report rather than being omitted.
    m_attemptedOps.insert(State::MonitoringConnections);
    setState(State::MonitoringConnections);
    m_connectionMonitor->startMonitoring(config);
}

void NetworkDiagnosticController::stopConnectionMonitor() {
    m_connectionMonitor->stopMonitoring();
    Q_EMIT logOutput(QStringLiteral("Connection monitor stopped"));
    removeOperation(State::MonitoringConnections);
}

void NetworkDiagnosticController::auditFirewall() {
    Q_EMIT statusMessage(QStringLiteral("Auditing firewall rules..."), 0);
    Q_EMIT logOutput(QStringLiteral("Starting firewall audit"));

    runOnThread([auditor = m_firewall_auditor] { auditor->fullAudit(); }, State::AuditingFirewall);
}

void NetworkDiagnosticController::discoverShares(const QString& hostname) {
    // The constructor make_unique's m_shareBrowser and nothing ever resets it.
    Q_ASSERT(m_share_browser);
    if (hostname.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Share discovery hostname cannot be empty"));
        return;
    }

    Q_EMIT statusMessage(QStringLiteral("Discovering shares on %1...").arg(hostname), 0);
    Q_EMIT logOutput(QStringLiteral("Discovering network shares on %1").arg(hostname));

    runOnThread([browser = m_share_browser, hostname] { browser->discoverShares(hostname); },
                State::BrowsingShares);
}

// -- LAN File Transfer Speed Test --------------------------------------------

void NetworkDiagnosticController::startLanTransferServer(uint16_t port,
                                                         const QHostAddress& bind_address) {
    if (m_serverStartRecorder) {
        m_serverStartRecorder(QStringLiteral("LAN transfer"), port, bind_address);
        return;
    }
    if (m_lanTransferServerRunning.load(std::memory_order_acquire)) {
        Q_EMIT errorOccurred(QStringLiteral("LAN transfer server is already running"));
        return;
    }
    // One interface, never every address the PC has: it listened on all of them, so a laptop
    // on a public network accepted connections there too.
    if (!BandwidthTester::isSpecificListenAddress(bind_address)) {
        Q_EMIT errorOccurred(QStringLiteral(
            "Choose the network adapter address the LAN transfer server listens on"));
        return;
    }

    if (m_lanTransferServer == nullptr) {
        m_lanTransferServer = new QTcpServer(this);
    }

    m_lanTransferServer->setMaxPendingConnections(1);
    if (!m_lanTransferServer->listen(bind_address, port)) {
        Q_EMIT errorOccurred(QStringLiteral("Failed to start LAN transfer server "
                                            "on port %1: %2")
                                 .arg(port)
                                 .arg(m_lanTransferServer->errorString()));
        return;
    }

    m_lanTransferServerRunning.store(true, std::memory_order_release);
    // Report the actual bound port, not the caller's request: a port==0 request binds an
    // ephemeral port the OS chooses, and the peer must be told the real port to connect to.
    const uint16_t bound_port = m_lanTransferServer->serverPort();
    Q_EMIT lanTransferServerStarted(bound_port);
    Q_EMIT logOutput(QStringLiteral("LAN transfer server listening on %1 port %2")
                         .arg(bind_address.toString())
                         .arg(bound_port));

    connect(m_lanTransferServer, &QTcpServer::newConnection, this, [this] {
        auto* socket = m_lanTransferServer->nextPendingConnection();
        if (!socket) {
            return;
        }
        // Single-client cap: stop accepting new peers while one transfer is in flight (the
        // socket is re-opened for accepting on disconnect) and drop any that already queued.
        m_lanTransferServer->pauseAccepting();
        rejectExtraPendingClients(m_lanTransferServer);
        handleLanClientConnection(socket);
    });
}

void NetworkDiagnosticController::handleLanClientConnection(QTcpSocket* socket) {
    // The sole caller (the newConnection lambda above) returns early on a null socket.
    Q_ASSERT(socket);
    Q_EMIT logOutput(QStringLiteral("LAN transfer: peer connected from %1")
                         .arg(socket->peerAddress().toString()));

    auto* ctx = new LanClientContext();
    ctx->timer.start();

    // Idle-timeout: an unauthenticated peer that connects but goes silent must not hold the
    // single accepted slot open forever. The timer (parented to the socket, so it dies with
    // it) aborts a socket that sends nothing for kLanIdleTimeoutMs; each read resets it.
    auto* idle_timer = new QTimer(socket);
    idle_timer->setSingleShot(true);
    connect(idle_timer, &QTimer::timeout, this, [this, socket] {
        Q_EMIT logOutput(QStringLiteral("LAN transfer: closing idle peer %1")
                             .arg(socket->peerAddress().toString()));
        socket->abort();
    });
    idle_timer->start(kLanIdleTimeoutMs);

    // Absolute-session cap: unlike the idle timer (reset on every read), this one is never
    // restarted, so even a peer that streams continuously cannot hold the single accepted slot
    // past kLanReceiveMaxSessionMs. Parented to the socket, so it dies with it.
    auto* session_timer = new QTimer(socket);
    session_timer->setSingleShot(true);
    connect(session_timer, &QTimer::timeout, this, [this, socket] {
        Q_EMIT logOutput(QStringLiteral("LAN transfer: session limit reached, closing peer %1")
                             .arg(socket->peerAddress().toString()));
        socket->abort();
    });
    session_timer->start(kLanReceiveMaxSessionMs);

    connect(socket, &QTcpSocket::readyRead, this, [this, socket, ctx, idle_timer] {
        idle_timer->start(kLanIdleTimeoutMs);
        const qint64 bytes = socket->bytesAvailable();
        const QByteArray received_data = socket->read(bytes);
        ctx->total_received += received_data.size();

        const qint64 elapsed = ctx->timer.elapsed();
        if (elapsed - ctx->last_report_time >= kLanReportIntervalMs) {
            const qint64 deltaBytes = ctx->total_received - ctx->last_report_bytes;
            const double deltaSec = static_cast<double>(elapsed - ctx->last_report_time) /
                                    kNetworkMillisecondsPerSecond;
            const double currentMbps = deltaSec > 0 ? (static_cast<double>(deltaBytes) *
                                                       kBitsPerByte / (deltaSec * kMegabit))
                                                    : 0.0;
            ctx->peak_mbps = std::max(ctx->peak_mbps, currentMbps);
            if (ctx->speed_samples.size() < kLanMaxSpeedSamples) {
                ctx->speed_samples.append(currentMbps);
            }
            ctx->last_report_time = elapsed;
            ctx->last_report_bytes = ctx->total_received;

            Q_EMIT lanTransferProgress(currentMbps,
                                       static_cast<double>(elapsed) / kNetworkMillisecondsPerSecond,
                                       ctx->total_received);
        }
    });

    connect(socket, &QTcpSocket::disconnected, this, [this, socket, ctx] {
        handleLanClientDisconnected(socket, ctx);
    });
}

void NetworkDiagnosticController::handleLanClientDisconnected(QTcpSocket* socket,
                                                              LanClientContext* ctx) {
    // Both come from handleLanClientConnection(): the socket it was handed was already
    // null-checked by its caller, and ctx is its own `new` (which throws, never returns null).
    Q_ASSERT(socket);
    Q_ASSERT(ctx);

    const double elapsed_sec = static_cast<double>(ctx->timer.elapsed()) /
                               kNetworkMillisecondsPerSecond;

    LanTransferResult result;
    result.remoteAddress = socket->peerAddress().toString();
    result.port = socket->localPort();
    result.bytesTransferred = ctx->total_received;
    result.durationSec = elapsed_sec;
    result.avgSpeedMbps = elapsed_sec > 0 ? (static_cast<double>(ctx->total_received) *
                                             kBitsPerByte / (elapsed_sec * kMegabit))
                                          : 0.0;
    result.peakSpeedMbps = ctx->peak_mbps;
    result.isUpload = false;
    result.timestamp = QDateTime::currentDateTime();
    result.speedSamplesMbps = ctx->speed_samples;

    Q_EMIT lanTransferComplete(result);
    Q_EMIT logOutput(QStringLiteral("LAN transfer receive complete: "
                                    "%1 in %2s (%3 Mbps avg)")
                         .arg(sak::formatBytes(ctx->total_received))
                         .arg(elapsed_sec, 0, 'f', 1)
                         .arg(result.avgSpeedMbps, 0, 'f', 1));

    delete ctx;
    socket->deleteLater();

    // The single served client is gone: re-open the server for the next peer.
    if ((m_lanTransferServer != nullptr) && m_lanTransferServer->isListening()) {
        m_lanTransferServer->resumeAccepting();
    }
}

void NetworkDiagnosticController::stopLanTransferServer() {
    if (m_lanTransferServer != nullptr) {
        // Abort any in-flight served client (nextPendingConnection() parents the socket to the
        // server) so a stop/cancel tears the transfer down at once instead of waiting for the
        // idle/session timeout. abort() emits disconnected -> handleLanClientDisconnected, which
        // deleteLater()s the socket; the isListening() guard below then skips its resumeAccepting.
        const auto served = m_lanTransferServer->findChildren<QTcpSocket*>();
        for (auto* socket : served) {
            socket->abort();
        }
        if (m_lanTransferServer->isListening()) {
            m_lanTransferServer->close();
        }
    }
    m_lanTransferServerRunning.store(false, std::memory_order_release);
    Q_EMIT lanTransferServerStopped();
    Q_EMIT logOutput(QStringLiteral("LAN transfer server stopped"));
}

bool NetworkDiagnosticController::isLanTransferServerRunning() const {
    return m_lanTransferServerRunning.load(std::memory_order_acquire);
}

namespace {

QByteArray createPatternBuffer(int block_size_kb) {
    const int block_size = block_size_kb * static_cast<int>(sak::kBytesPerKB);
    QByteArray buffer(block_size, '\0');
    for (int idx = 0; idx < block_size; ++idx) {
        buffer[idx] = static_cast<char>(idx & kBytePatternMask);
    }
    return buffer;
}

struct LanUploadOutcome {
    bool success{false};
    QString error;
    qint64 total_sent{0};
    qint64 elapsed_ms{0};
    double peak_mbps{0.0};
    QVector<double> speed_samples;
};

struct LanUploadRequest {
    QString target_addr;
    uint16_t port{0};
    int duration_sec{0};
    int block_size_kb{0};
    std::function<void(double, double, qint64)> progress;
};

// Where the upload writes its outcome (state runLanUpload shares with the job) and how it says
// it is done.
struct LanUploadSinks {
    LanUploadOutcome* outcome{nullptr};
    HostedJobDone done;
};

class LanUploadWorker final : public QObject {
public:
    LanUploadWorker(LanUploadRequest request, LanUploadSinks sinks)
        : m_request(std::move(request))
        , m_sinks(std::move(std::move(sinks)))
        , m_socket(new QTcpSocket(this))
        , m_connectTimer(new QTimer(this))
        , m_durationTimer(new QTimer(this))
        , m_pumpTimer(new QTimer(this))
        , m_sendBuffer(createPatternBuffer(m_request.block_size_kb))
        , m_blockSize(m_request.block_size_kb * static_cast<int>(sak::kBytesPerKB)) {
        m_connectTimer->setSingleShot(true);
        m_durationTimer->setSingleShot(true);
        m_pumpTimer->setInterval(kLanUploadPumpIntervalMs);
    }

    void start() {
        connectSignals();
        // Run the pump timer from the start (not just post-connect): pump() polls the cancel
        // flag and returns early until the socket is connected, so a cancel during the connect
        // window is honored within one pump interval instead of waiting on the connect timeout.
        m_pumpTimer->start();
        m_connectTimer->start(kLanUploadConnectTimeoutMs);
        m_socket->connectToHost(m_request.target_addr, m_request.port);
    }

private:
    void finish(bool success, const QString& error = {}) {
        if (m_finished) {
            return;
        }
        m_finished = true;
        m_sinks.outcome->success = success;
        m_sinks.outcome->error = error;
        m_sinks.outcome->total_sent = m_totalSent;
        m_sinks.outcome->elapsed_ms = m_timer.isValid() ? m_timer.elapsed() : 0;
        m_sinks.outcome->peak_mbps = m_peakMbps;
        m_sinks.outcome->speed_samples = m_speedSamples;
        m_socket->disconnectFromHost();
        m_socket->deleteLater();
        m_sinks.done();
    }

    void report() {
        const qint64 elapsed = m_timer.elapsed();
        if (elapsed - m_lastReportTime < kLanReportIntervalMs) {
            return;
        }
        const qint64 deltaBytes = m_totalSent - m_lastReportBytes;
        const double deltaSec = static_cast<double>(elapsed - m_lastReportTime) /
                                kNetworkMillisecondsPerSecond;
        const double currentMbps =
            deltaSec > 0 ? (static_cast<double>(deltaBytes) * kBitsPerByte / (deltaSec * kMegabit))
                         : 0.0;
        m_peakMbps = std::max(m_peakMbps, currentMbps);
        if (m_speedSamples.size() < kLanMaxSpeedSamples) {
            m_speedSamples.append(currentMbps);
        }
        m_lastReportTime = elapsed;
        m_lastReportBytes = m_totalSent;
        if (m_request.progress) {
            m_request.progress(currentMbps,
                               static_cast<double>(elapsed) / kNetworkMillisecondsPerSecond,
                               m_totalSent);
        }
    }

    void pump() {
        if (m_finished) {
            return;
        }
        // Cooperative cancel: controller cancel()/teardown sets this so an in-flight upload
        // aborts promptly instead of blocking on the duration timer (up to kMaxLanDurationSec).
        // The transfer never reached its measured duration, so finish fail-closed.
        if (g_lanUploadCancelled.load(std::memory_order_acquire)) {
            finish(false, QStringLiteral("LAN transfer test canceled"));
            return;
        }
        if (m_socket->state() != QAbstractSocket::ConnectedState) {
            return;
        }
        while (m_socket->bytesToWrite() < m_blockSize * kLanSocketQueueBlocks) {
            const qint64 written = m_socket->write(m_sendBuffer);
            if (written < 0) {
                finish(false,
                       QStringLiteral("LAN transfer write error: %1").arg(m_socket->errorString()));
                return;
            }
            if (written == 0) {
                // The socket accepted no bytes this iteration; break rather than spin. The
                // pump/bytesWritten timers resume the transfer once the buffer drains.
                break;
            }
            m_totalSent += written;
            report();
        }
    }

    void connectSignals() {
        QObject::connect(m_connectTimer, &QTimer::timeout, this, [this] {
            finish(false,
                   QStringLiteral("Failed to connect to %1:%2 -- connection timed out. Ensure the "
                                  "remote device is running the LAN Transfer server.")
                       .arg(m_request.target_addr)
                       .arg(m_request.port));
        });
        QObject::connect(m_durationTimer, &QTimer::timeout, this, [this] { finish(true); });
        QObject::connect(m_pumpTimer, &QTimer::timeout, this, [this] { pump(); });
        QObject::connect(m_socket, &QTcpSocket::bytesWritten, this, [this](qint64) { pump(); });
        QObject::connect(m_socket, &QTcpSocket::connected, this, [this] { onConnected(); });
        QObject::connect(m_socket, &QTcpSocket::disconnected, this, [this] {
            // The peer closed before the duration elapsed (we close ourselves from finish()).
            // A premature close means the measured transfer never completed -- fail closed.
            finish(false,
                   QStringLiteral("LAN transfer failed: %1:%2 closed the connection before the "
                                  "test completed")
                       .arg(m_request.target_addr)
                       .arg(m_request.port));
        });
        QObject::connect(m_socket,
                         &QTcpSocket::errorOccurred,
                         this,
                         [this](QAbstractSocket::SocketError error) { onSocketError(error); });
    }

    void onConnected() {
        m_connectTimer->stop();
        m_timer.start();
        m_durationTimer->start(m_request.duration_sec *
                               static_cast<int>(kNetworkMillisecondsPerSecond));
        // m_pumpTimer is already running (started in start()); pump once now to begin sending.
        pump();
    }

    void onSocketError(QAbstractSocket::SocketError /*unused*/) {
        // Every pre-finish socket error (including RemoteHostClosedError -- a peer that closed
        // early) is a real failure: the transfer never reached its measured duration. Once
        // finish() has run, m_finished short-circuits the errors our own disconnect emits.
        if (m_finished) {
            return;
        }
        finish(false, m_socket->errorString());
    }

    LanUploadRequest m_request;
    LanUploadSinks m_sinks;
    QTcpSocket* m_socket{nullptr};
    QTimer* m_connectTimer{nullptr};
    QTimer* m_durationTimer{nullptr};
    QTimer* m_pumpTimer{nullptr};
    QElapsedTimer m_timer;
    QByteArray m_sendBuffer;
    int m_blockSize{0};
    qint64 m_totalSent{0};
    double m_peakMbps{0.0};
    qint64 m_lastReportTime{0};
    qint64 m_lastReportBytes{0};
    QVector<double> m_speedSamples;
    bool m_finished{false};
};

LanUploadOutcome runLanUpload(const QString& target_addr,
                              uint16_t port,
                              int duration_sec,
                              int block_size_kb,
                              const std::function<void(double, double, qint64)>& progress) {
    // Clear any cancel request left from a prior transfer so this run starts uncanceled; only
    // one LAN upload runs at a time, so this cannot race a concurrent transfer.
    g_lanUploadCancelled.store(false, std::memory_order_release);
    // The job ends itself: at its duration, at its connect timeout, on a socket error, or within
    // one pump interval of a cancel. The budget covers a job stuck past all of those, which is
    // then reported and contained rather than joined. `progress` only posts to the controller's
    // thread, so it needs no gate.
    const auto outcome = std::make_shared<LanUploadOutcome>();
    const LanUploadRequest request{
        .target_addr = target_addr,
        .port = port,
        .duration_sec = duration_sec,
        .block_size_kb = block_size_kb,
        .progress = progress,
    };
    const HostedJobEnd end = runHostedJob(
        [outcome, request](QObject* context, const HostedJobDone& done) {
            auto* worker = new LanUploadWorker(request, {.outcome = outcome.get(), .done = done});
            worker->setParent(context);
            worker->start();
        },
        outcome,
        {
            .budget_ms = (duration_sec * static_cast<int>(kNetworkMillisecondsPerSecond)) +
                         kLanUploadConnectTimeoutMs + kLanUploadOverrunGraceMs,
            .should_cancel = [] { return g_lanUploadCancelled.load(std::memory_order_acquire); },
            .request_stop = nullptr,
            .stop_grace_ms = kLanUploadStopGraceMs,
            .what = QStringLiteral("LAN upload to %1:%2").arg(target_addr).arg(port),
            .gate = nullptr,
        });
    if (end == HostedJobEnd::Finished) {
        return std::move(*outcome);
    }
    LanUploadOutcome abandoned;
    abandoned.error = g_lanUploadCancelled.load(std::memory_order_acquire)
                          ? QStringLiteral("LAN transfer test canceled")
                          : QStringLiteral("LAN transfer test did not finish in time");
    return abandoned;
}

}  // namespace

void NetworkDiagnosticController::finalizeLanTransfer(const LanTransferData& data) {
    // Both are guaranteed by the sole caller, runLanTransferTest(): it rejects an empty
    // targetAddr before starting the upload, and LanUploadWorker::pump() only ever adds
    // non-negative write() returns to the total it reports back.
    Q_ASSERT(data.total_sent >= 0);
    Q_ASSERT(!data.target_addr.isEmpty());

    const double elapsed_sec = static_cast<double>(data.elapsed_ms) / kNetworkMillisecondsPerSecond;

    LanTransferResult result;
    result.remoteAddress = data.target_addr;
    result.port = data.port;
    result.bytesTransferred = data.total_sent;
    result.durationSec = elapsed_sec;
    result.avgSpeedMbps = elapsed_sec > 0 ? (static_cast<double>(data.total_sent) * kBitsPerByte /
                                             (elapsed_sec * kMegabit))
                                          : 0.0;
    result.peakSpeedMbps = data.peak_mbps;
    result.isUpload = true;
    result.timestamp = QDateTime::currentDateTime();
    result.speedSamplesMbps = data.speed_samples;

    Q_EMIT lanTransferComplete(result);
    Q_EMIT logOutput(QStringLiteral("LAN transfer complete: "
                                    "%1 in %2s (%3 Mbps avg)")
                         .arg(sak::formatBytes(static_cast<qint64>(data.total_sent)))
                         .arg(elapsed_sec, 0, 'f', 1)
                         .arg(result.avgSpeedMbps, 0, 'f', 1));
    Q_EMIT statusMessage(QStringLiteral("LAN transfer test complete"), sak::kTimerStatusDefaultMs);
}

void NetworkDiagnosticController::runLanTransferTest(const QString& targetAddr,
                                                     uint16_t port,
                                                     int durationSec,
                                                     int blockSizeKB) {
    if (targetAddr.trimmed().isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Target address cannot be empty"));
        return;
    }
    // Fail closed on out-of-range parameters (surface the real error) rather than coercing
    // to a default: an oversized value would overflow the int block/queue/duration math.
    if (durationSec < 1 || durationSec > kMaxLanDurationSec) {
        Q_EMIT errorOccurred(
            QStringLiteral("LAN transfer duration must be between 1 and %1 seconds")
                .arg(kMaxLanDurationSec));
        return;
    }
    if (blockSizeKB < 1 || blockSizeKB > kMaxLanBlockSizeKb) {
        Q_EMIT errorOccurred(QStringLiteral("LAN transfer block size must be between 1 and %1 KB")
                                 .arg(kMaxLanBlockSizeKb));
        return;
    }

    Q_EMIT logOutput(QStringLiteral("Starting LAN transfer test to %1:%2 (%3s, %4 KB blocks)")
                         .arg(targetAddr)
                         .arg(port)
                         .arg(durationSec)
                         .arg(blockSizeKB));
    Q_EMIT statusMessage(QStringLiteral("Running LAN transfer speed test..."), 0);

    // The upload's thread may outlive this controller (a thread past its stop deadline at
    // teardown is retained in ThreadCustody), so it reports through controllerReporter(), never
    // through `this`.
    const auto post = controllerReporter(this);
    runOnThread(
        [post, targetAddr, port, durationSec, blockSizeKB] {
            const LanUploadOutcome outcome = runLanUpload(
                targetAddr,
                port,
                durationSec,
                blockSizeKB,
                [post](double current_mbps, double elapsed_sec, qint64 bytes) {
                    post([=](NetworkDiagnosticController& owner) {
                        Q_EMIT owner.lanTransferProgress(current_mbps, elapsed_sec, bytes);
                    });
                });
            if (!outcome.success) {
                post([error = outcome.error](NetworkDiagnosticController& owner) {
                    Q_EMIT owner.errorOccurred(error);
                });
                return;
            }
            post([data = LanTransferData{
                      .target_addr = targetAddr,
                      .port = port,
                      .total_sent = outcome.total_sent,
                      .elapsed_ms = outcome.elapsed_ms,
                      .peak_mbps = outcome.peak_mbps,
                      .speed_samples = outcome.speed_samples,
                  }](NetworkDiagnosticController& owner) { owner.finalizeLanTransfer(data); });
        },
        State::RunningLanTransfer);
}

QSet<NetworkDiagnosticReportGenerator::Section>
NetworkDiagnosticController::populateReportSections() {
    using S = NetworkDiagnosticReportGenerator::Section;
    QSet<S> sections;
    populateBasicReportSections(sections);
    populateAdvancedReportSections(sections);
    return sections;
}

QSet<NetworkDiagnosticReportGenerator::Section>
NetworkDiagnosticController::attemptedReportSections() const {
    using S = NetworkDiagnosticReportGenerator::Section;
    // Table (not a switch) so this stays well under the lizard CCN limit. Ops with no report
    // section (MTR, LAN transfer, report generation) simply have no entry and are skipped.
    static const QHash<State, S> kOpToSection = {
        {State::ScanningAdapters, S::AdapterConfig},
        {State::RunningPing, S::PingResults},
        {State::RunningTraceroute, S::TracerouteResults},
        {State::RunningDnsQuery, S::DnsResults},
        {State::ScanningPorts, S::PortScanResults},
        {State::RunningBandwidthTest, S::BandwidthResults},
        {State::ScanningWiFi, S::WiFiAnalysis},
        {State::AuditingFirewall, S::FirewallAudit},
        {State::MonitoringConnections, S::ActiveConnections},
        {State::BrowsingShares, S::NetworkShares},
    };
    QSet<S> sections;
    for (const auto op : m_attemptedOps) {
        const auto it = kOpToSection.constFind(op);
        if (it != kOpToSection.constEnd()) {
            sections.insert(it.value());
        }
    }
    return sections;
}

void NetworkDiagnosticController::populateBasicReportSections(
    QSet<NetworkDiagnosticReportGenerator::Section>& sections) {
    using S = NetworkDiagnosticReportGenerator::Section;

    if (!m_cachedAdapters.isEmpty()) {
        sections.insert(S::AdapterConfig);
        m_report_generator->setAdapterData(m_cachedAdapters);
    }
    if (m_cachedPing.sent > 0) {
        sections.insert(S::PingResults);
        m_report_generator->setPingData(m_cachedPing);
    }
    if (!m_cachedTraceroute.hops.isEmpty()) {
        sections.insert(S::TracerouteResults);
        m_report_generator->setTracerouteData(m_cachedTraceroute);
    }
    if (!m_cachedDns.isEmpty()) {
        sections.insert(S::DnsResults);
        m_report_generator->setDnsData(m_cachedDns);
    }
    if (!m_cachedPortScan.isEmpty()) {
        sections.insert(S::PortScanResults);
        m_report_generator->setPortScanData(m_cachedPortScan);
    }
}

void NetworkDiagnosticController::populateAdvancedReportSections(
    QSet<NetworkDiagnosticReportGenerator::Section>& sections) {
    using S = NetworkDiagnosticReportGenerator::Section;

    if (m_cachedBandwidth.hasMeasurement()) {
        sections.insert(S::BandwidthResults);
        m_report_generator->setBandwidthData(m_cachedBandwidth);
    }
    if (!m_cachedWifi.isEmpty()) {
        sections.insert(S::WiFiAnalysis);
        m_report_generator->setWiFiData(m_cachedWifi);
    }
    if (!m_cachedFirewallRules.isEmpty()) {
        sections.insert(S::FirewallAudit);
        m_report_generator->setFirewallData(m_cachedFirewallRules,
                                            m_cachedFirewallConflicts,
                                            m_cachedFirewallGaps);
    }
    if (!m_cachedConnections.isEmpty()) {
        sections.insert(S::ActiveConnections);
        m_report_generator->setConnectionData(m_cachedConnections);
    }
    if (!m_cachedShares.isEmpty()) {
        sections.insert(S::NetworkShares);
        m_report_generator->setShareData(m_cachedShares);
    }
}

void NetworkDiagnosticController::generateReport(const QString& outputPath,
                                                 const QString& format,
                                                 const QString& technician,
                                                 const QString& ticket,
                                                 const QString& notes) {
    if (!canGenerateReport()) {
        Q_EMIT errorOccurred(QStringLiteral("Another operation is in progress"));
        return;
    }

    // Fail closed on an unrecognized format rather than silently defaulting to HTML: an
    // unsupported request must surface an error, not produce a wrong-format report.
    const bool is_json = (format.compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0);
    const bool is_html = (format.compare(QStringLiteral("html"), Qt::CaseInsensitive) == 0);
    if (!is_json && !is_html) {
        Q_EMIT errorOccurred(
            QStringLiteral("Unsupported report format '%1' (expected 'html' or 'json')")
                .arg(format));
        return;
    }

    m_report_generator->setTechnicianName(technician);
    m_report_generator->setTicketNumber(ticket);
    m_report_generator->setNotes(notes);

    // Sections with data render fully; sections whose diagnostic was attempted but produced
    // nothing (failed / empty) render an explicit "not run" marker instead of vanishing.
    const auto withData = populateReportSections();
    auto notRun = attemptedReportSections();
    notRun.subtract(withData);
    m_report_generator->setIncludedSections(withData);
    m_report_generator->setNotRunSections(notRun);

    Q_EMIT statusMessage(QStringLiteral("Generating report..."), 0);

    runOnThread(
        [generator = m_report_generator, outputPath, is_json] {
            if (is_json) {
                generator->generateJson(outputPath);
            } else {
                generator->generateHtml(outputPath);
            }
        },
        State::GeneratingReport);
}

// -- Ethernet Config Backup/Restore ------------------------------------------

void NetworkDiagnosticController::backupEthernetSettings(const QString& adapterName,
                                                         const QString& filePath,
                                                         const QString& adapterType) {
    if (adapterName.isEmpty() || filePath.isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("Adapter name and file path are required for backup"));
        return;
    }

    Q_EMIT logOutput(QStringLiteral("Backing up settings for: %1").arg(adapterName));

    auto snapshot = m_ethernetConfigManager->captureSettings(adapterName);
    if (!snapshot.isValid()) {
        Q_EMIT errorOccurred(
            QStringLiteral("Failed to capture settings for adapter: %1").arg(adapterName));
        return;
    }
    snapshot.adapterType = adapterType;

    if (m_ethernetConfigManager->saveToFile(snapshot, filePath)) {
        Q_EMIT ethernetBackupComplete(filePath);
        Q_EMIT statusMessage(QStringLiteral("Adapter settings backed up to: %1").arg(filePath),
                             sak::kTimerStatusDefaultMs);
    } else {
        Q_EMIT errorOccurred(QStringLiteral("Failed to save backup to: %1").arg(filePath));
    }
}

void NetworkDiagnosticController::restoreEthernetSettings(const QString& filePath,
                                                          const QString& targetAdapter) {
    if (filePath.isEmpty() || targetAdapter.isEmpty()) {
        Q_EMIT errorOccurred(
            QStringLiteral("Backup file and target adapter are required for restore"));
        return;
    }

    Q_EMIT logOutput(
        QStringLiteral("Restoring settings from: %1 to adapter: %2").arg(filePath, targetAdapter));

    const EthernetConfigSnapshot snapshot = m_ethernetConfigManager->loadFromFile(filePath);
    if (!snapshot.isValid()) {
        Q_EMIT errorOccurred(QStringLiteral("Failed to load backup from: %1").arg(filePath));
        return;
    }

    // The netsh calls, and a DHCP restore's renew and wait for a lease, run off the GUI thread,
    // on a manager of their own; the thread may outlive this controller (retained in
    // ThreadCustody), so it reports through controllerReporter(), never through `this`.
    const auto post = controllerReporter(this);
    runOnThread(
        [post, snapshot, targetAdapter] {
            EthernetConfigManager restorer;
            QObject::connect(
                &restorer, &EthernetConfigManager::logOutput, &restorer, [post](QString line) {
                    post([line](NetworkDiagnosticController& owner) {
                        Q_EMIT owner.logOutput(line);
                    });
                });
            QObject::connect(
                &restorer, &EthernetConfigManager::errorOccurred, &restorer, [post](QString error) {
                    post([error](NetworkDiagnosticController& owner) {
                        Q_EMIT owner.errorOccurred(error);
                    });
                });
            const bool success = restorer.restoreSettings(snapshot, targetAdapter);
            post([success](NetworkDiagnosticController& owner) {
                owner.finishEthernetRestore(success);
            });
        },
        State::RestoringEthernet);
}

void NetworkDiagnosticController::finishEthernetRestore(bool success) {
    Q_EMIT ethernetRestoreComplete(success);
    Q_EMIT statusMessage(success ? QStringLiteral("Adapter settings restored successfully")
                                 : QStringLiteral("Some settings failed to restore -- check log "
                                                  "for details"),
                         sak::kTimerStatusDefaultMs);
}

QPair<QString, QString> NetworkDiagnosticController::ethernetBackupIdentity(
    const QString& filePath) {
    const EthernetConfigSnapshot snapshot = m_ethernetConfigManager->loadFromFile(filePath);
    return {snapshot.adapterName, snapshot.adapterType};
}

QStringList NetworkDiagnosticController::listEthernetAdapters() const {
    return m_ethernetConfigManager->listEthernetAdapters();
}

void NetworkDiagnosticController::cancel() {
    // Both are make_unique'd by the constructor and are never reset, so they outlive every
    // call to cancel() (including the one in the destructor body).
    Q_ASSERT(m_connectivity_tester);
    Q_ASSERT(m_dns_tool);
    m_adapter_inspector->cancel();
    m_connectivity_tester->cancel();
    m_dns_tool->cancel();
    m_port_scanner->cancel();
    m_bandwidth_tester->cancel();
    m_firewall_auditor->cancel();
    m_share_browser->cancel();
    m_wifi_analyzer->stopContinuousScan();
    m_connectionMonitor->stopMonitoring();
    // Signal any in-flight LAN upload worker to abort promptly (it polls this in pump());
    // otherwise teardown would block on cleanupThread()'s join until the duration timer fires
    // (up to kMaxLanDurationSec). runLanUpload() clears the flag before the next transfer.
    g_lanUploadCancelled.store(true, std::memory_order_release);
    if (m_lanTransferServerRunning.load(std::memory_order_acquire)) {
        stopLanTransferServer();
    }

    // Clear operations that have no worker thread (monitors, etc.)
    // Worker threads will removeOperation via QThread::finished.
    const auto ops = m_activeOps;
    for (const auto op : ops) {
        if (!m_worker_threads.contains(op) || !m_worker_threads.value(op)->isRunning()) {
            removeOperation(op);
        }
    }

    Q_EMIT logOutput(QStringLiteral("Operation canceled"));
    Q_EMIT statusMessage(QStringLiteral("Canceled"), sak::kTimerStatusMessageMs);
}

}  // namespace sak
