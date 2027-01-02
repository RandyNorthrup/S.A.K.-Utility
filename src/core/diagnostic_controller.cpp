// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file diagnostic_controller.cpp
/// @brief Orchestrates all diagnostic workers and the full suite sequence

#include "sak/diagnostic_controller.h"

#include "sak/cpu_benchmark_worker.h"
#include "sak/diagnostic_report_generator.h"
#include "sak/disk_benchmark_worker.h"
#include "sak/elevation_manager.h"
#include "sak/format_utils.h"
#include "sak/hardware_inventory_scanner.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/memory_benchmark_worker.h"
#include "sak/smart_disk_analyzer.h"
#include "sak/stress_test_worker.h"
#include "sak/thermal_monitor.h"
#include "sak/thread_custody.h"
#include "sak/worker_base.h"

#include <QDateTime>
#include <QDir>
#include <QtConcurrent>

#include <atomic>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace sak {

namespace {

constexpr int kWorkerShutdownWaitMs = kTimeoutProcessShortMs;
constexpr int kSuiteSmartAnalysisProgress = 14;
constexpr int kSuiteCpuBenchmarkProgress = 28;
constexpr int kSuiteDiskBenchmarkProgress = 42;
constexpr int kSuiteMemoryBenchmarkProgress = 56;
constexpr int kSuiteStressTestProgress = 70;
constexpr int kSuiteReportGenerationProgress = 90;

/// @brief Request-stop a worker and wait for it, logging if it does not stop.
/// @return true if the worker stopped (or was not running); false on a wait
///         timeout -- a stuck worker the caller must not assume is gone (it may
///         still hold raw pointers into the controller being torn down).
bool stopWorkerAndWait(WorkerBase* worker, const char* name) {
    if (!worker->isRunning()) {
        return true;
    }
    worker->requestStop();
    if (!worker->wait(kWorkerShutdownWaitMs)) {
        logError("{} worker did not stop within {} ms during teardown -- still running",
                 name,
                 kWorkerShutdownWaitMs);
        return false;
    }
    return true;
}

}  // namespace

// ============================================================================
// Construction / Destruction
// ============================================================================

DiagnosticController::DiagnosticController(QObject* parent)
    : QObject(parent)
    , m_hardware_scanner(std::make_shared<HardwareInventoryScanner>())
    , m_smart_analyzer(std::make_shared<SmartDiskAnalyzer>())
    , m_cpu_benchmark(makeWorker<CpuBenchmarkWorker>(this))
    , m_disk_benchmark(makeWorker<DiskBenchmarkWorker>(this))
    , m_memory_benchmark(makeWorker<MemoryBenchmarkWorker>(this))
    , m_stress_test(makeWorker<StressTestWorker>(this))
    , m_thermal_monitor(std::make_unique<ThermalMonitor>(this))
    , m_report_generator(std::make_unique<DiagnosticReportGenerator>(this))
    , m_disk_test_check([](const QString& drive_path) {
        const QString folder = diskTestFolder(drive_path);
        return refuseDiskTestUpFront(drive_path,
                                     folder,
                                     folder.compare(drive_path, Qt::CaseInsensitive) == 0,
                                     ElevationManager::isElevated());
    }) {
    connectHardwareScanner();
    connectSmartAnalyzer();
    connectCpuBenchmark();
    connectDiskBenchmark();
    connectMemoryBenchmark();
    connectStressTest();
    connectThermalMonitor();
    connectReportGenerator();
}

void DiagnosticController::connectHardwareScanner() {
    connect(m_hardware_scanner.get(),
            &HardwareInventoryScanner::scanComplete,
            this,
            &DiagnosticController::onHardwareScanComplete);
    connect(m_hardware_scanner.get(),
            &HardwareInventoryScanner::scanProgress,
            this,
            [this](int percent, const QString& msg) { Q_EMIT operationProgress(percent, msg); });
    connect(m_hardware_scanner.get(),
            &HardwareInventoryScanner::errorOccurred,
            this,
            &DiagnosticController::errorOccurred);
}

void DiagnosticController::connectSmartAnalyzer() {
    connect(m_smart_analyzer.get(),
            &SmartDiskAnalyzer::analysisComplete,
            this,
            &DiagnosticController::onSmartAnalysisComplete);
    connect(m_smart_analyzer.get(),
            &SmartDiskAnalyzer::analysisProgress,
            this,
            [this](int percent, const QString& msg) { Q_EMIT operationProgress(percent, msg); });
    connect(m_smart_analyzer.get(),
            &SmartDiskAnalyzer::errorOccurred,
            this,
            &DiagnosticController::errorOccurred);
    connect(m_smart_analyzer.get(),
            &SmartDiskAnalyzer::driveWarning,
            this,
            &DiagnosticController::driveWarning);
}

void DiagnosticController::connectCpuBenchmark() {
    connect(m_cpu_benchmark.get(),
            &CpuBenchmarkWorker::benchmarkComplete,
            this,
            &DiagnosticController::onCpuBenchmarkComplete);
    connect(m_cpu_benchmark.get(),
            &WorkerBase::progress,
            this,
            [this](int current, int total, const QString& msg) {
                const int percent = total > 0 ? (current * kPercentMax / total) : 0;
                Q_EMIT operationProgress(percent, msg);
            });
    connect(
        m_cpu_benchmark.get(), &WorkerBase::failed, this, [this](int /*code*/, const QString& msg) {
            Q_EMIT errorOccurred(QString("CPU benchmark failed: %1").arg(msg));
            if (m_running_suite) {
                m_suite_failures.append("CPU benchmark");
                advanceSuiteStep(SuiteState::CpuBenchmark);
            }
        });
}

void DiagnosticController::connectDiskBenchmark() {
    connect(m_disk_benchmark.get(),
            &DiskBenchmarkWorker::benchmarkComplete,
            this,
            &DiagnosticController::onDiskBenchmarkComplete);
    connect(m_disk_benchmark.get(),
            &WorkerBase::progress,
            this,
            [this](int current, int total, const QString& msg) {
                const int percent = total > 0 ? (current * kPercentMax / total) : 0;
                Q_EMIT operationProgress(percent, msg);
            });
    connect(m_disk_benchmark.get(),
            &WorkerBase::failed,
            this,
            [this](int /*code*/, const QString& msg) {
                Q_EMIT errorOccurred(QString("Disk benchmark failed: %1").arg(msg));
                if (m_running_suite) {
                    m_suite_failures.append("Disk benchmark");
                    advanceSuiteStep(SuiteState::DiskBenchmark);
                }
            });
}

void DiagnosticController::connectMemoryBenchmark() {
    connect(m_memory_benchmark.get(),
            &MemoryBenchmarkWorker::benchmarkComplete,
            this,
            &DiagnosticController::onMemoryBenchmarkComplete);
    connect(m_memory_benchmark.get(),
            &WorkerBase::progress,
            this,
            [this](int current, int total, const QString& msg) {
                const int percent = total > 0 ? (current * kPercentMax / total) : 0;
                Q_EMIT operationProgress(percent, msg);
            });
    connect(m_memory_benchmark.get(),
            &WorkerBase::failed,
            this,
            [this](int /*code*/, const QString& msg) {
                Q_EMIT errorOccurred(QString("Memory benchmark failed: %1").arg(msg));
                if (m_running_suite) {
                    m_suite_failures.append("Memory benchmark");
                    advanceSuiteStep(SuiteState::MemoryBenchmark);
                }
            });
}

void DiagnosticController::connectStressTest() {
    connect(m_stress_test.get(),
            &StressTestWorker::stressTestComplete,
            this,
            &DiagnosticController::onStressTestComplete);
    connect(m_stress_test.get(),
            &StressTestWorker::stressTestStatus,
            this,
            &DiagnosticController::stressTestStatus);
    connect(
        m_stress_test.get(), &WorkerBase::failed, this, [this](int /*code*/, const QString& msg) {
            Q_EMIT errorOccurred(QString("Stress test failed: %1").arg(msg));
            if (m_running_suite) {
                m_suite_failures.append("Stress test");
                advanceSuiteStep(SuiteState::StressTest);
            }
        });
    connect(m_stress_test.get(), &WorkerBase::cancelled, this, [this]() {
        // A user skip/cancel of the stress step emits cancelled(). Treat as
        // completion so the suite advances (state-matched, so a stale cancel
        // after the suite already moved on is ignored).
        if (m_running_suite) {
            advanceSuiteStep(SuiteState::StressTest);
        }
    });
}

void DiagnosticController::connectThermalMonitor() {
    connect(m_thermal_monitor.get(),
            &ThermalMonitor::readingsUpdated,
            this,
            &DiagnosticController::thermalReadingsUpdated);
    connect(m_thermal_monitor.get(),
            &ThermalMonitor::sensorStatusesUpdated,
            this,
            &DiagnosticController::thermalSensorStatusesUpdated);
}

void DiagnosticController::connectReportGenerator() {
    connect(m_report_generator.get(),
            &DiagnosticReportGenerator::errorOccurred,
            this,
            &DiagnosticController::errorOccurred);
}

DiagnosticController::~DiagnosticController() {
    cancelCurrent();
    m_thermal_monitor->stop();
    // cancelCurrent() asked both scanners to stop and did not wait: a pool task cannot be joined
    // within a bound. A scan still running keeps its scanner alive in custody until it returns,
    // instead of this (the GUI) thread waiting for it.
    if (m_hw_scan_future.isRunning()) {
        ThreadCustody::retainFuture(m_hw_scan_future,
                                    m_hardware_scanner,
                                    QStringLiteral(
                                        "Hardware scan running at Diagnostics teardown"));
    }
    if (m_smart_analysis_future.isRunning()) {
        ThreadCustody::retainFuture(m_smart_analysis_future,
                                    m_smart_analyzer,
                                    QStringLiteral(
                                        "SMART analysis running at Diagnostics teardown"));
    }
}

// ============================================================================
// Individual Operations
// ============================================================================

void DiagnosticController::runHardwareScan() {
    // A re-scan is when a drive that was spun down, or was just plugged in, gets asked again.
    m_thermal_monitor->askEveryDiskAgain();
    // Reassigning a running QFuture orphans it (never joined), which both races scan() on the
    // shared scanner and leaves the orphan running past teardown -> UAF. Ignore redundant starts.
    if (m_hw_scan_future.isRunning()) {
        logWarning("Hardware scan already running -- ignoring request");
        return;
    }
    logInfo("Starting hardware inventory scan");
    // Run on a background thread to avoid blocking the UI
    m_hw_scan_future =
        QtConcurrent::run([scanner = m_hardware_scanner.get()]() { scanner->scan(); });
}

void DiagnosticController::runSmartAnalysis() {
    m_thermal_monitor->askEveryDiskAgain();  // as a hardware scan does
    if (m_smart_analysis_future.isRunning()) {
        logWarning("SMART analysis already running -- ignoring request");
        return;
    }
    logInfo("Starting SMART disk analysis");
    // Run on a background thread to avoid blocking the UI
    m_smart_analysis_future =
        QtConcurrent::run([analyzer = m_smart_analyzer.get()]() { analyzer->analyzeAll(); });
}

void DiagnosticController::runCpuBenchmark() {
    logInfo("Starting CPU benchmark");
    if (!m_cpu_benchmark->isRunning()) {
        m_cpu_benchmark->start();
    }
}

bool DiagnosticController::runDiskBenchmark(const DiskBenchmarkConfig& config) {
    logInfo("Starting disk benchmark on {}", config.drive_path.toStdString());
    // setConfig writes m_config (a QString) unsynchronized; the worker thread reads it during a
    // run, so mutate it only when the worker is stopped. Ignore a duplicate start otherwise.
    if (m_disk_benchmark->isRunning()) {
        logWarning("Disk benchmark already running -- ignoring request");
        return false;
    }
    if (refuseDiskTest(QStringLiteral("Disk benchmark"), config.drive_path)) {
        return false;
    }
    m_disk_benchmark->setConfig(config);
    m_disk_benchmark->start();
    return true;
}

void DiagnosticController::runMemoryBenchmark() {
    logInfo("Starting memory benchmark");
    if (!m_memory_benchmark->isRunning()) {
        m_memory_benchmark->start();
    }
}

bool DiagnosticController::runStressTest(const StressTestConfig& config) {
    logInfo("Starting stress test ({} minutes)", config.duration_minutes);
    // Same unsynchronized-setConfig race as runDiskBenchmark: only mutate config while stopped.
    if (m_stress_test->isRunning()) {
        logWarning("Stress test already running -- ignoring request");
        return false;
    }
    if (config.stress_disk &&
        refuseDiskTest(QStringLiteral("Stress test"), config.disk_test_drive)) {
        return false;
    }
    m_stress_test->setConfig(config);
    m_stress_test->start();
    return true;
}

bool DiagnosticController::refuseDiskTest(const QString& step, const QString& drive_path) {
    const std::optional<DiskTestRefusal> refusal = m_disk_test_check(drive_path);
    if (!refusal) {
        return false;
    }
    logWarning("{} refused before it started: {}",
               step.toStdString(),
               refusal->message.toStdString());
    if (m_running_suite) {
        m_suite_refusals.append({step, refusal->message});
        Q_EMIT suiteStepRefused(m_suite_state);
    }
    Q_EMIT diskTestRefused(refusal->message, refusal->administrator_would_help && !m_running_suite);
    return true;
}

std::optional<DiskTestRefusal> DiagnosticController::refuseDiskTestUpFront(
    const QString& drive_path, const QString& folder, bool in_drive_root, bool elevated) {
    constexpr qsizetype kDriveLetterLength = 2;  // "C:"
    const QString drive = drive_path.left(kDriveLetterLength).toUpper();
    static std::atomic<quint64> s_counter{0};
    const QString name = QStringLiteral("sak_disk_test_check_%1_%2_%3.tmp")
                             .arg(GetCurrentProcessId())
                             .arg(QDateTime::currentMSecsSinceEpoch())
                             .arg(s_counter.fetch_add(1, std::memory_order_relaxed));
    const std::wstring path = QDir::toNativeSeparators(QDir(folder).filePath(name)).toStdWString();
    // Made as the test makes its own file (a new name, never through a link), and delete-on-close:
    // closing the handle removes it, so the check leaves nothing on the drive.
    HANDLE probe = CreateFileW(path.c_str(),
                               GENERIC_WRITE | DELETE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr,
                               CREATE_NEW,
                               FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT,
                               nullptr);
    if (probe != INVALID_HANDLE_VALUE) {
        CloseHandle(probe);
        return std::nullopt;
    }
    const DWORD error = GetLastError();
    if (error == ERROR_ACCESS_DENIED && in_drive_root && !elevated) {
        return DiskTestRefusal{
            .message = QStringLiteral("Testing %1 needs administrator rights when S.A.K. runs "
                                      "from another drive. Run S.A.K. as administrator, or run "
                                      "it from %1.")
                           .arg(drive),
            .administrator_would_help = true,
        };
    }
    return DiskTestRefusal{
        .message = QStringLiteral("Testing %1 cannot start: Windows did not let S.A.K. create "
                                  "its test file in %2 (error %3).")
                       .arg(drive, QDir::toNativeSeparators(folder))
                       .arg(error),
        .administrator_would_help = false,
    };
}

// ============================================================================
// Full Suite
// ============================================================================

void DiagnosticController::runFullSuite(const StressTestConfig& stress_config,
                                        const DiskBenchmarkConfig& disk_config) {
    if (m_running_suite) {
        logWarning("Full suite already running -- ignoring request");
        return;
    }
    // Exclusivity: the suite adopts a worker's completion purely by SuiteState, so a
    // standalone scan/benchmark overlapping the suite could have its (wrong-config or
    // stale) result adopted as a suite step. Refuse to start while any operation runs.
    if (m_hw_scan_future.isRunning() || m_smart_analysis_future.isRunning() ||
        m_cpu_benchmark->isRunning() || m_disk_benchmark->isRunning() ||
        m_memory_benchmark->isRunning() || m_stress_test->isRunning()) {
        logWarning("A diagnostic operation is already running -- refusing to start full suite");
        Q_EMIT errorOccurred(
            QStringLiteral("Cannot start the full suite while another operation is running"));
        return;
    }

    logInfo("Starting full diagnostic suite");
    m_running_suite = true;
    m_report_data = DiagnosticReportData{};
    m_has_results = false;
    m_suite_failures.clear();
    m_suite_refusals.clear();
    m_suite_stress_config = stress_config;
    m_suite_disk_config = disk_config;

    // Start with hardware scan
    m_suite_state = SuiteState::HardwareScan;
    Q_EMIT suiteStateChanged(m_suite_state);
    Q_EMIT suiteProgress(0, "Scanning hardware...");
    runHardwareScan();
}

void DiagnosticController::cancelCurrent() {
    // Invariant: both workers are make_unique'd in the constructor's member-init list and
    // never reset or released, so they are non-null for this object's whole lifetime.
    Q_ASSERT(m_hardware_scanner);
    Q_ASSERT(m_smart_analyzer);
    logInfo("Canceling current diagnostic operation");

    // Both scans poll these flags and end on their own. Nothing waits for them here: Cancel is a
    // button on the GUI thread, and a scan stuck in a slow WMI or SMART query would freeze the
    // window until it returned. A new scan is refused while the old task still runs
    // (runHardwareScan, runSmartAnalysis), and teardown hands a running one to custody.
    m_hardware_scanner->cancel();
    m_smart_analyzer->cancel();

    // Check each wait(): a worker that does not stop within the timeout is still
    // running, and proceeding to teardown while it holds raw pointers into this
    // controller risks a use-after-free. Surface it instead of ignoring it.
    bool all_stopped = true;
    all_stopped &= stopWorkerAndWait(m_cpu_benchmark.get(), "CPU benchmark");
    all_stopped &= stopWorkerAndWait(m_disk_benchmark.get(), "Disk benchmark");
    all_stopped &= stopWorkerAndWait(m_memory_benchmark.get(), "Memory benchmark");
    all_stopped &= stopWorkerAndWait(m_stress_test.get(), "Stress test");

    if (!all_stopped) {
        // A worker that missed its shutdown wait is still running and still holds raw
        // pointers into this controller. Do not silently report a clean cancellation --
        // surface it. No signal is emitted here because cancelCurrent also runs from the
        // destructor; runFullSuite's exclusivity guard and each run* isRunning() check
        // already prevent conflicting new work while such a worker winds down.
        logError(
            "Diagnostic cancellation incomplete -- one or more workers did not stop; "
            "the operation may still be running");
    }

    m_running_suite = false;
    m_skipping_step = false;
    m_suite_state = SuiteState::Idle;
    Q_EMIT suiteStateChanged(m_suite_state);
}

void DiagnosticController::stopStressTest() {
    logInfo("Stopping stress test");
    if (m_stress_test->isRunning()) {
        m_stress_test->requestStop();
        // Stopping the stress step early inside a suite omits the rest of its work.
        // The worker emits cancelled() (not failed()), which the suite treats as an
        // advance but not a failure, so record the omission here or the aggregate
        // verdict would read AllPassed over a shortened run.
        if (m_running_suite && m_suite_state == SuiteState::StressTest) {
            m_suite_failures.append("Stress test");
        }
    }
}

void DiagnosticController::skipCurrentStep() {
    // Invariant: both workers are make_unique'd in the constructor's member-init list and
    // never reset or released, so they are non-null for this object's whole lifetime.
    Q_ASSERT(m_hardware_scanner);
    Q_ASSERT(m_smart_analyzer);
    if (!m_running_suite || m_skipping_step) {
        return;
    }
    m_skipping_step = true;

    logInfo("Skipping current suite step: {}", static_cast<int>(m_suite_state));

    // Cancel the current worker and record the omission. A skipped step ran no
    // work and produced no result; the worker emits cancelled() (which the
    // benchmark connections do not treat as a failure), so without recording it
    // here aggregateResults would report AllPassed over a suite with a skipped
    // step. Recording is conservative: in the rare race where the worker actually
    // completes as it is skipped, the run is downgraded to Warnings rather than
    // falsely reading AllPassed.
    switch (m_suite_state) {
    case SuiteState::HardwareScan:
        m_hardware_scanner->cancel();
        m_suite_failures.append("Hardware scan");
        break;
    case SuiteState::SmartAnalysis:
        m_smart_analyzer->cancel();
        m_suite_failures.append("SMART analysis");
        break;
    case SuiteState::CpuBenchmark:
        m_cpu_benchmark->requestStop();
        m_suite_failures.append("CPU benchmark");
        break;
    case SuiteState::DiskBenchmark:
        m_disk_benchmark->requestStop();
        m_suite_failures.append("Disk benchmark");
        break;
    case SuiteState::MemoryBenchmark:
        m_memory_benchmark->requestStop();
        m_suite_failures.append("Memory benchmark");
        break;
    case SuiteState::StressTest:
        m_stress_test->requestStop();
        m_suite_failures.append("Stress test");
        break;
    default:
        break;
    }

    // Advance to the next step after a brief delay for cleanup. Capture the step
    // being skipped so the queued advance is state-matched: if the canceled
    // worker's own completion advances first, this queued call sees a mismatch
    // and no-ops (no double-advance).
    const SuiteState skipped_step = m_suite_state;
    QMetaObject::invokeMethod(
        this, [this, skipped_step]() { advanceSuiteStep(skipped_step); }, Qt::QueuedConnection);
}

// ============================================================================
// Thermal Monitor
// ============================================================================

void DiagnosticController::startThermalMonitoring(int interval_ms) {
    m_thermal_monitor->start(interval_ms);
}

void DiagnosticController::stopThermalMonitoring() {
    m_thermal_monitor->stop();
}

// ============================================================================
// Report Generation
// ============================================================================

QStringList DiagnosticController::requestedReportFormats(const QString& formats) {
    // Exact, comma-separated token matching. Substring matching accepted malformed specs
    // ("xhtml" -> html, "notjson" -> json) and silently dropped unsupported tokens
    // ("html,pdf" -> html); an unknown token now fails closed (empty result) so
    // generateReport refuses rather than reporting a partial/coerced success.
    static const QStringList known{QStringLiteral("html"),
                                   QStringLiteral("json"),
                                   QStringLiteral("csv")};
    QStringList requested;
    const QStringList tokens = formats.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& raw : tokens) {
        const QString token = raw.trimmed().toLower();
        if (token.isEmpty()) {
            continue;
        }
        if (!known.contains(token)) {
            return {};
        }
        if (!requested.contains(token)) {
            requested.append(token);
        }
    }
    return requested;
}

QString DiagnosticController::uniqueReportBaseName(const QString& output_dir,
                                                   const QDateTime& when,
                                                   quint64 counter) {
    return QString("%1/SAK_Diagnostic_%2_%3")
        .arg(output_dir, when.toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")))
        .arg(counter);
}

QString DiagnosticController::reportPreconditionError(const QStringList& requested,
                                                      const QString& dir,
                                                      const QString& formats) const {
    // Require at least one real output. Previously a spec naming no known format
    // wrote nothing yet still reported success.
    if (requested.isEmpty()) {
        logError("Report generation requested with no valid format: '{}'", formats.toStdString());
        return QString("No report format requested (expected html/json/csv): '%1'").arg(formats);
    }
    if (dir.isEmpty()) {
        // A blank directory would resolve report paths to "/SAK_Diagnostic_..." -- an
        // unintended (filesystem-root or relative) target. Fail closed.
        logError("Report generation requested with an empty output directory");
        return QStringLiteral("Report output directory is empty");
    }
    if (!m_has_results) {
        // Aggregation resets status to AllPassed over an empty data set, so a controller
        // that has run no diagnostics would emit a valid-looking "passed" report. Refuse.
        logError("Report generation requested before any diagnostic produced a result");
        return QStringLiteral(
            "No diagnostic results to report -- run a scan or the full suite first");
    }
    return {};
}

void DiagnosticController::generateReport(const QString& output_dir,
                                          const QString& technician,
                                          const QString& ticket,
                                          const QString& notes,
                                          const QString& formats) {
    const QStringList requested = requestedReportFormats(formats);
    const QString dir = output_dir.trimmed();
    const QString precondition_error = reportPreconditionError(requested, dir, formats);
    if (!precondition_error.isEmpty()) {
        Q_EMIT errorOccurred(precondition_error);
        return;
    }

    aggregateResults();

    m_report_data.technician_name = technician;
    m_report_data.ticket_number = ticket;
    m_report_data.notes = notes;
    m_report_data.report_timestamp = QDateTime::currentDateTime();

    m_report_generator->setReportData(m_report_data);

    if (!QDir().mkpath(dir)) {
        // Without a real output directory the writers below would fail or land reports
        // somewhere unintended. Fail closed instead of warning and proceeding.
        logError("Failed to create report output directory: {}", dir.toStdString());
        Q_EMIT errorOccurred(QString("Failed to create report output directory: %1").arg(dir));
        return;
    }
    // Millisecond timestamp + a monotonic counter so reports generated in quick
    // succession never collide on a second-resolution name.
    static std::atomic<quint64> s_report_counter{0};
    const QString base_name =
        uniqueReportBaseName(dir, m_report_data.report_timestamp, s_report_counter.fetch_add(1));

    bool success = true;
    if (requested.contains("html")) {
        success &= m_report_generator->generateHtml(base_name + ".html");
    }
    if (requested.contains("json")) {
        success &= m_report_generator->generateJson(base_name + ".json");
    }
    if (requested.contains("csv")) {
        success &= m_report_generator->generateCsv(base_name + ".csv");
    }

    if (success) {
        logInfo("Reports generated in {}", dir.toStdString());
        Q_EMIT reportsGenerated(dir);
    } else {
        logError("Report generation failed for {}", dir.toStdString());
        Q_EMIT errorOccurred(QString("Report generation failed in %1").arg(dir));
    }
}

// ============================================================================
// Completion Handlers
// ============================================================================

void DiagnosticController::onHardwareScanComplete(const HardwareInventory& inventory) {
    m_has_results = true;
    m_report_data.inventory = inventory;
    Q_EMIT hardwareScanComplete(inventory);
    advanceSuiteStep(SuiteState::HardwareScan);
}

void DiagnosticController::onSmartAnalysisComplete(const QVector<SmartReport>& reports) {
    m_has_results = true;
    m_report_data.smart_reports = reports;
    Q_EMIT smartAnalysisComplete(reports);
    advanceSuiteStep(SuiteState::SmartAnalysis);
}

void DiagnosticController::onCpuBenchmarkComplete(const CpuBenchmarkResult& result) {
    m_has_results = true;
    m_report_data.cpu_benchmark = result;
    Q_EMIT cpuBenchmarkComplete(result);
    advanceSuiteStep(SuiteState::CpuBenchmark);
}

void DiagnosticController::onDiskBenchmarkComplete(const DiskBenchmarkResult& result) {
    m_has_results = true;
    m_report_data.disk_benchmark = result;
    Q_EMIT diskBenchmarkComplete(result);
    advanceSuiteStep(SuiteState::DiskBenchmark);
}

void DiagnosticController::onMemoryBenchmarkComplete(const MemoryBenchmarkResult& result) {
    m_has_results = true;
    m_report_data.memory_benchmark = result;
    Q_EMIT memoryBenchmarkComplete(result);
    advanceSuiteStep(SuiteState::MemoryBenchmark);
}

void DiagnosticController::onStressTestComplete(const StressTestResult& result) {
    m_has_results = true;
    m_report_data.stress_test = result;
    Q_EMIT stressTestComplete(result);
    advanceSuiteStep(SuiteState::StressTest);
}

// ============================================================================
// Suite State Machine
// ============================================================================

bool DiagnosticController::suiteAdvanceAllowed(bool runningSuite,
                                               SuiteState current,
                                               SuiteState completedStep) {
    // Only the worker for the step currently in progress may advance the suite.
    // A stale completion (a canceled/skipped worker whose signal arrives after
    // the suite already moved on, or skipCurrentStep's own queued advance) will
    // not match and is ignored -- preventing a double-advance that skips a step.
    return runningSuite && current == completedStep;
}

void DiagnosticController::advanceSuiteStep(SuiteState completedStep) {
    if (!suiteAdvanceAllowed(m_running_suite, m_suite_state, completedStep)) {
        return;
    }
    m_skipping_step = false;  // Reset skip guard (this advance is the accepted one)

    // State transition table: HW -> SMART -> CPU -> Disk -> Memory -> Stress -> Report -> Complete
    switch (m_suite_state) {
    case SuiteState::HardwareScan:
        m_suite_state = SuiteState::SmartAnalysis;
        Q_EMIT suiteStateChanged(m_suite_state);
        Q_EMIT suiteProgress(kSuiteSmartAnalysisProgress, "Analyzing disk health...");
        runSmartAnalysis();
        break;

    case SuiteState::SmartAnalysis:
        m_suite_state = SuiteState::CpuBenchmark;
        Q_EMIT suiteStateChanged(m_suite_state);
        Q_EMIT suiteProgress(kSuiteCpuBenchmarkProgress, "Running CPU benchmark...");
        runCpuBenchmark();
        break;

    case SuiteState::CpuBenchmark:
        m_suite_state = SuiteState::DiskBenchmark;
        Q_EMIT suiteStateChanged(m_suite_state);
        Q_EMIT suiteProgress(kSuiteDiskBenchmarkProgress, "Running disk benchmark...");
        startSuiteDiskBenchmark();
        break;

    case SuiteState::DiskBenchmark:
        m_suite_state = SuiteState::MemoryBenchmark;
        Q_EMIT suiteStateChanged(m_suite_state);
        Q_EMIT suiteProgress(kSuiteMemoryBenchmarkProgress, "Running memory benchmark...");
        runMemoryBenchmark();
        break;

    case SuiteState::MemoryBenchmark:
        if (m_suite_stress_config.duration_minutes > 0) {
            m_suite_state = SuiteState::StressTest;
            Q_EMIT suiteStateChanged(m_suite_state);
            Q_EMIT suiteProgress(kSuiteStressTestProgress, "Running stress test...");
            startSuiteStressTest();
        } else {
            finalizeSuiteAndComplete();  // stress test skipped (duration 0)
        }
        break;

    case SuiteState::StressTest:
        finalizeSuiteAndComplete();
        break;

    default:
        m_running_suite = false;
        break;
    }
}

void DiagnosticController::startSuiteDiskBenchmark() {
    // A worker already running sends its own completion; only a refusal leaves none.
    if (!runDiskBenchmark(m_suite_disk_config) && !m_disk_benchmark->isRunning()) {
        advanceSuiteStep(SuiteState::DiskBenchmark);
    }
}

void DiagnosticController::startSuiteStressTest() {
    if (!runStressTest(m_suite_stress_config) && !m_stress_test->isRunning()) {
        advanceSuiteStep(SuiteState::StressTest);
    }
}

void DiagnosticController::finalizeSuiteAndComplete() {
    m_suite_state = SuiteState::ReportGeneration;
    Q_EMIT suiteStateChanged(m_suite_state);
    // This phase only aggregates the collected results; it writes no report file.
    // Report files are produced separately by generateReport() once the user supplies
    // an output directory and formats. Announce what actually happens here so progress
    // text does not promise a report that this step never writes.
    Q_EMIT suiteProgress(kSuiteReportGenerationProgress, "Aggregating results...");
    aggregateResults();
    m_suite_state = SuiteState::Complete;
    Q_EMIT suiteStateChanged(m_suite_state);
    Q_EMIT suiteProgress(kPercentMax, "Suite complete");
    m_running_suite = false;
    Q_EMIT suiteComplete();
}

// ============================================================================
// Result Aggregation
// ============================================================================

void DiagnosticController::aggregateSmartHealth() {
    for (const auto& report : m_report_data.smart_reports) {
        if (report.overall_health == SmartHealthStatus::Critical) {
            m_report_data.overall_status = DiagnosticStatus::CriticalIssues;
            m_report_data.critical_issues.append(QString("Drive %1 (%2): CRITICAL health status")
                                                     .arg(report.device_path, report.model));
        }

        const bool is_warning = (report.overall_health == SmartHealthStatus::Warning);
        if (is_warning && m_report_data.overall_status == DiagnosticStatus::AllPassed) {
            m_report_data.overall_status = DiagnosticStatus::Warnings;
        }
        if (is_warning) {
            m_report_data.warnings.append(QString("Drive %1 (%2): Warning health status")
                                              .arg(report.device_path, report.model));
        }
        // No reading is not a good reading.
        if (report.overall_health == SmartHealthStatus::Unknown &&
            m_report_data.overall_status == DiagnosticStatus::AllPassed) {
            m_report_data.overall_status = DiagnosticStatus::Warnings;
        }
        m_report_data.warnings.append(report.warnings);
        m_report_data.recommendations.append(report.recommendations);
    }
}

void DiagnosticController::aggregateStressTest() {
    if (!m_report_data.stress_test.has_value()) {
        return;
    }
    const auto& stress = m_report_data.stress_test.value();
    if (!stress.cpuTemperatureRead()) {
        m_report_data.warnings.append(
            "CPU temperature could not be read during the stress test, so the thermal limit "
            "was not enforced");
    }
    if (stress.stopped) {
        // Not a failure, and not a pass either: the report must not read as all passed.
        if (m_report_data.overall_status == DiagnosticStatus::AllPassed) {
            m_report_data.overall_status = DiagnosticStatus::Warnings;
        }
        m_report_data.warnings.append(
            QString("Stress test stopped after %1 s, before its time ran out: not judged")
                .arg(stress.duration_seconds));
    } else if (!stress.passed) {
        m_report_data.overall_status = DiagnosticStatus::CriticalIssues;
        m_report_data.critical_issues.append(
            QString("Stress test FAILED: %1").arg(stress.abort_reason));
    }
    if (stress.memory_pattern_errors > 0) {
        m_report_data.critical_issues.append(QString("Memory pattern errors detected: %1"
                                                     " -- possible RAM hardware issue")
                                                 .arg(stress.memory_pattern_errors));
        m_report_data.recommendations.append(
            "Run a full memory diagnostic with Windows Memory Diagnostic");
    }
    if (stress.thermal_throttle_events > 0) {
        m_report_data.warnings.append(
            QString("Thermal throttling detected (%1)")
                .arg(countOf(stress.thermal_throttle_events, tr("event"), tr("events"))));
        m_report_data.recommendations.append(
            "Improve system cooling"
            " -- check thermal paste, fans, and airflow");
    }
}

QStringList DiagnosticController::stepsWithNoResult(const DiagnosticReportData& data) {
    QStringList missing;
    if (data.inventory.cpu.name.isEmpty()) {
        missing << QStringLiteral("Hardware scan");
    }
    if (std::ranges::none_of(data.smart_reports, [](const SmartReport& report) {
            return report.overall_health != SmartHealthStatus::Unknown;
        })) {
        missing << QStringLiteral("SMART analysis");
    }
    if (!data.cpu_benchmark.has_value()) {
        missing << QStringLiteral("CPU benchmark");
    }
    if (!data.disk_benchmark.has_value()) {
        missing << QStringLiteral("Disk benchmark");
    }
    if (!data.memory_benchmark.has_value()) {
        missing << QStringLiteral("Memory benchmark");
    }
    if (!data.stress_test.has_value()) {
        missing << QStringLiteral("Stress test");
    }
    return missing;
}

DiagnosticStatus DiagnosticController::statusWithStepFailures(DiagnosticStatus current,
                                                              bool anyStepFailed) {
    if (!anyStepFailed) {
        return current;
    }
    // A failed step means a result is missing -- the run cannot be "all passed".
    // Never upgrade: a critical finding elsewhere outranks a missing benchmark.
    return current == DiagnosticStatus::AllPassed ? DiagnosticStatus::Warnings : current;
}

void DiagnosticController::aggregateResults() {
    m_report_data.overall_status = DiagnosticStatus::AllPassed;
    m_report_data.critical_issues.clear();
    m_report_data.warnings.clear();
    m_report_data.recommendations.clear();

    aggregateSmartHealth();
    aggregateStressTest();

    // A suite step that failed produced no result -- do not let the aggregate
    // read AllPassed as though every component succeeded.
    for (const QString& step : m_suite_failures) {
        m_report_data.warnings.append(
            QString("%1 did not complete successfully -- results unavailable").arg(step));
    }
    // A step refused before it started says why, in its own words: nothing ran, so nothing failed.
    QStringList refused_steps;
    for (const auto& [step, why] : m_suite_refusals) {
        m_report_data.warnings.append(QString("%1 was not run: %2").arg(step, why));
        refused_steps.append(step);
    }
    // "All tests passed" is a claim about all of them. A report of one scan, or of a run where no
    // drive could be read, has not passed the rest; it has not looked at them.
    const QStringList no_result = stepsWithNoResult(m_report_data);
    for (const QString& step : no_result) {
        if (!m_suite_failures.contains(step) && !refused_steps.contains(step)) {
            m_report_data.warnings.append(
                QString("%1 has no result in this report -- it was not run or could not read "
                        "anything")
                    .arg(step));
        }
    }
    m_report_data.overall_status = statusWithStepFailures(
        m_report_data.overall_status, !m_suite_failures.isEmpty() || !no_result.isEmpty());

    constexpr double kBatteryWarningThreshold = 50.0;
    if (m_report_data.inventory.battery.present && m_report_data.inventory.battery.health_known &&
        m_report_data.inventory.battery.health_percent < kBatteryWarningThreshold) {
        m_report_data.warnings.append(
            QString("Battery health is degraded: %1%")
                .arg(m_report_data.inventory.battery.health_percent, 0, 'f', 1));
        m_report_data.recommendations.append("Consider replacing the battery");
    }

    logInfo(
        "Aggregation complete -- status: {}, {} critical,"
        " {} warnings",
        static_cast<int>(m_report_data.overall_status),
        m_report_data.critical_issues.size(),
        m_report_data.warnings.size());
}

}  // namespace sak
