// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file diagnostic_controller.h
/// @brief Orchestrates all diagnostic workers and coordinates the full suite

#pragma once

#include "sak/diagnostic_types.h"
#include "sak/layout_constants.h"
#include "sak/worker_base.h"

#include <QFuture>
#include <QObject>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

class DiagnosticControllerTests;

namespace sak {

inline constexpr int kDefaultThermalMonitoringIntervalMs = kThermalReadoutPollIntervalMs;

// Forward declarations
class HardwareInventoryScanner;
class SmartDiskAnalyzer;
class CpuBenchmarkWorker;
class DiskBenchmarkWorker;
class MemoryBenchmarkWorker;
class StressTestWorker;
class ThermalMonitor;
class DiagnosticReportGenerator;

/// @brief Why a disk benchmark or disk stress test was refused before it started
///        (DiagnosticController::refuseDiskTestUpFront).
struct DiskTestRefusal {
    QString message;                       ///< Plain words for the person, naming the drive
    bool administrator_would_help{false};  ///< S.A.K. run as administrator could run the test
};

/// @brief Central orchestrator for all diagnostic and benchmarking operations
///
/// Coordinates the lifecycle of all diagnostic workers, manages the full
/// diagnostic suite sequence, and aggregates results for report generation.
/// Acts as the single point of contact between the UI panel and the
/// backend workers.
///
/// Owns all worker instances and manages their lifetime via std::unique_ptr.
///
/// Usage:
/// @code
///   auto controller = std::make_unique<DiagnosticController>(this);
///   connect(controller.get(), &DiagnosticController::hardwareScanComplete, ...);
///   controller->runHardwareScan();
///   // or
///   controller->runFullSuite(config);
/// @endcode
class DiagnosticController : public QObject {
    Q_OBJECT

public:
    /// @brief Current state of the full diagnostic suite
    enum class SuiteState {
        Idle,
        HardwareScan,
        SmartAnalysis,
        CpuBenchmark,
        DiskBenchmark,
        MemoryBenchmark,
        StressTest,
        ReportGeneration,
        Complete
    };
    Q_ENUM(SuiteState)

    /// @brief Construct a DiagnosticController
    /// @param parent Parent QObject
    explicit DiagnosticController(QObject* parent = nullptr);
    ~DiagnosticController() override;

    // Non-copyable, non-movable
    DiagnosticController(const DiagnosticController&) = delete;
    DiagnosticController& operator=(const DiagnosticController&) = delete;
    DiagnosticController(DiagnosticController&&) = delete;
    DiagnosticController& operator=(DiagnosticController&&) = delete;

    // -- Individual Operations -----------------------------------

    /// @brief Run hardware inventory scan
    void runHardwareScan();

    /// @brief Run SMART analysis on all drives
    void runSmartAnalysis();

    /// @brief Run CPU benchmark
    void runCpuBenchmark();

    /// @brief Run disk benchmark on a specific drive
    /// @param config Benchmark configuration
    /// @return false when it did not start: one already runs, or it was refused up front
    ///         (diskTestRefused).
    [[nodiscard]] bool runDiskBenchmark(const DiskBenchmarkConfig& config);

    /// @brief Run memory benchmark
    void runMemoryBenchmark();

    /// @brief Run stress test
    /// @param config Stress test configuration
    /// @return false when it did not start: one already runs, or its disk part was refused up
    ///         front (diskTestRefused).
    [[nodiscard]] bool runStressTest(const StressTestConfig& config);

    // -- Full Suite ----------------------------------------------

    /// @brief Run the complete diagnostic suite in sequence
    /// @param stress_config Stress test configuration (optional; skipped if duration is 0)
    /// @param disk_config Disk benchmark configuration
    void runFullSuite(const StressTestConfig& stress_config,
                      const DiskBenchmarkConfig& disk_config);

    /// @brief Cancel the currently running operation or suite
    void cancelCurrent();

    /// @brief Stop only the stress test worker (does not affect other operations)
    void stopStressTest();

    /// @brief Skip the current step in the full suite (advance to next)
    void skipCurrentStep();

    // -- Thermal Monitor -----------------------------------------

    /// @brief Start thermal monitoring
    /// @param interval_ms Poll interval in milliseconds
    void startThermalMonitoring(int interval_ms = kDefaultThermalMonitoringIntervalMs);

    /// @brief Stop thermal monitoring
    void stopThermalMonitoring();

    // -- Report Generation ---------------------------------------

    /// @brief Generate report from all collected data
    /// @param output_dir Directory to save reports
    /// @param technician Technician name
    /// @param ticket Ticket number
    /// @param notes Additional notes
    /// @param formats Comma-separated: "html,json,csv"
    void generateReport(const QString& output_dir,
                        const QString& technician,
                        const QString& ticket,
                        const QString& notes,
                        const QString& formats = "html,json,csv");

    // -- Accessors -----------------------------------------------

    /// @brief Get the current suite state
    [[nodiscard]] SuiteState currentState() const { return m_suite_state; }

    /// @brief Get the aggregated report data
    [[nodiscard]] const DiagnosticReportData& reportData() const { return m_report_data; }

    // There is deliberately no thermalMonitor() accessor. The controller already
    // forwards ThermalMonitor::readingsUpdated as its own thermalReadingsUpdated
    // signal, so a caller has nothing to connect directly to; handing out the raw
    // pointer to an owned unique_ptr only let a caller start and stop the monitor
    // behind the controller's back.

    // -- Pure decision helpers (public + static for unit testing) -----

    /// @brief Whether a completion for @p completedStep may advance the suite.
    /// @return true only while a suite is running AND the completed step is the
    ///         one still in progress.
    /// @note Guards against stale completions: a canceled/skipped worker can
    ///       emit its completion after the suite moved on, and skipCurrentStep
    ///       queues its own advance -- ignoring non-matching completions prevents
    ///       a double-advance that would silently skip the following step.
    [[nodiscard]] static bool suiteAdvanceAllowed(bool runningSuite,
                                                  SuiteState current,
                                                  SuiteState completedStep);

    /// @brief The steps with no result in @p data, by the names the suite reports them under. A
    ///        drive report whose health could not be read is not a SMART result. Pure.
    [[nodiscard]] static QStringList stepsWithNoResult(const DiagnosticReportData& data);

    /// @brief Downgrade an aggregate status when a suite step failed to run.
    /// @return @p current when no step failed; otherwise at least Warnings.
    /// @note Never upgrades (a CriticalIssues status stays critical). Ensures a
    ///       suite in which a benchmark failed is not reported AllPassed with no
    ///       successful result.
    [[nodiscard]] static DiagnosticStatus statusWithStepFailures(DiagnosticStatus current,
                                                                 bool anyStepFailed);

    /// @brief Which report formats a comma/anything-separated spec requests.
    /// @param formats free-form text (e.g. "html,json"); matched case-insensitively.
    /// @return the subset of {"html","json","csv"} present, in that order.
    /// @note Lets generateReport require at least one real output instead of
    ///       reporting success when the spec names no known format. Pure + static
    ///       for unit testing.
    [[nodiscard]] static QStringList requestedReportFormats(const QString& formats);

    /// @brief Build a collision-free base path for a report set.
    /// @param output_dir destination directory.
    /// @param when the report timestamp.
    /// @param counter a per-run monotonically increasing value.
    /// @return "<dir>/SAK_Diagnostic_<yyyyMMdd_HHmmss_zzz>_<counter>".
    /// @note Millisecond resolution + a counter so two reports generated in the
    ///       same second (previously second-resolution) never overwrite each
    ///       other. Pure + static for unit testing.
    [[nodiscard]] static QString uniqueReportBaseName(const QString& output_dir,
                                                      const QDateTime& when,
                                                      quint64 counter);

    /// @brief Make a disk test's file in @p folder up front and let it go at once (it is made
    ///        delete-on-close, so nothing stays): nothing when Windows let it be made, otherwise
    ///        why the test on @p drive_path cannot start.
    /// @param in_drive_root @p folder is the drive's root, not S.A.K.'s run folder
    ///        (diskTestFolder).
    /// @param elevated S.A.K. runs as administrator.
    /// @note Windows refuses a new file in the root of the Windows drive to a standard user. With
    ///       S.A.K. run from another drive the test said "Read error" (benchmark) or "1 error
    ///       detected" (stress) once it had begun; it is now refused before it starts, saying it
    ///       needs administrator rights.
    [[nodiscard]] static std::optional<DiskTestRefusal> refuseDiskTestUpFront(
        const QString& drive_path, const QString& folder, bool in_drive_root, bool elevated);

Q_SIGNALS:
    // -- Scan / Analysis Results ---------------------------------

    /// @brief Emitted when hardware scan completes
    void hardwareScanComplete(const sak::HardwareInventory& inventory);

    /// @brief Emitted when SMART analysis completes
    void smartAnalysisComplete(const QVector<sak::SmartReport>& reports);

    /// @brief Emitted when CPU benchmark completes
    void cpuBenchmarkComplete(const sak::CpuBenchmarkResult& result);

    /// @brief Emitted when disk benchmark completes
    void diskBenchmarkComplete(const sak::DiskBenchmarkResult& result);

    /// @brief Emitted when memory benchmark completes
    void memoryBenchmarkComplete(const sak::MemoryBenchmarkResult& result);

    /// @brief Emitted when stress test completes
    void stressTestComplete(const sak::StressTestResult& result);

    // -- Suite Signals -------------------------------------------

    /// @brief Emitted when suite state changes
    void suiteStateChanged(sak::DiagnosticController::SuiteState state);

    /// @brief Emitted with overall progress of the full suite
    /// @param percent Progress percentage (0-100)
    /// @param message Current step description
    void suiteProgress(int percent, const QString& message);

    /// @brief Emitted when the full suite completes
    void suiteComplete();

    // -- Progress & Status ---------------------------------------

    /// @brief Progress for the current individual operation
    void operationProgress(int percent, const QString& message);

    /// @brief Error from any worker
    void errorOccurred(const QString& message);

    /// @brief A disk benchmark or disk stress test was refused before it started
    ///        (refuseDiskTestUpFront): nothing ran and no test file was left.
    /// @param offer_restart restarting S.A.K. as administrator would let it run, and no suite is
    ///        running that the question would interrupt.
    void diskTestRefused(const QString& message, bool offer_restart);

    /// @brief The suite's @p step was refused before it started (diskTestRefused says why): it is
    ///        neither done nor skipped. Comes before the suite moves on to the next step.
    void suiteStepRefused(DiagnosticController::SuiteState step);

    /// @brief A drive the SMART scan kept with a warning (SmartDiskAnalyzer::driveWarning)
    void driveWarning(const QString& message);

    /// @brief Reports generated successfully
    void reportsGenerated(const QString& output_dir);

    /// @brief Thermal readings for UI update
    void thermalReadingsUpdated(const QVector<sak::ThermalReading>& readings);

    /// @brief Each thermal poll's unavailable-sensor status lines, before its readings
    void thermalSensorStatusesUpdated(const QStringList& statuses);

    /// @brief Stress test live status
    void stressTestStatus(int elapsed_seconds, double cpu_temp, int errors);

private Q_SLOTS:
    /// @brief Handle hardware scan completion
    void onHardwareScanComplete(const sak::HardwareInventory& inventory);

    /// @brief Handle SMART analysis completion
    void onSmartAnalysisComplete(const QVector<sak::SmartReport>& reports);

    /// @brief Handle CPU benchmark completion
    void onCpuBenchmarkComplete(const sak::CpuBenchmarkResult& result);

    /// @brief Handle disk benchmark completion
    void onDiskBenchmarkComplete(const sak::DiskBenchmarkResult& result);

    /// @brief Handle memory benchmark completion
    void onMemoryBenchmarkComplete(const sak::MemoryBenchmarkResult& result);

    /// @brief Handle stress test completion
    void onStressTestComplete(const sak::StressTestResult& result);

private:
    void connectHardwareScanner();
    void connectSmartAnalyzer();
    void connectCpuBenchmark();
    void connectDiskBenchmark();
    void connectMemoryBenchmark();
    void connectStressTest();
    void connectThermalMonitor();
    void connectReportGenerator();

    /// @brief Advance the full suite, but only if @p completedStep is the step
    ///        currently in progress.
    /// @param completedStep the suite step whose worker just finished/failed.
    /// @note Guards against stale completions: a canceled or skipped worker can
    ///       still emit its completion signal AFTER the suite has moved on (and
    ///       skipCurrentStep queues its own advance). Ignoring completions that
    ///       do not match the current step prevents a double-advance that would
    ///       silently skip the following step.
    void advanceSuiteStep(SuiteState completedStep);

    /// @brief Run report generation + emit the terminal Complete state/signals.
    /// @note Shared by the stress-test and stress-skipped suite-end paths.
    void finalizeSuiteAndComplete();

    /// @brief Start the suite's disk benchmark or stress test. One refused before it started
    ///        sends no completion, so the suite moves on at once.
    void startSuiteDiskBenchmark();
    void startSuiteStressTest();

    /// @brief Refuse @p step on @p drive_path before it starts when its test file cannot be made
    ///        there (m_disk_test_check): diskTestRefused, and in a suite the step is recorded as
    ///        refused, not failed. True when refused.
    [[nodiscard]] bool refuseDiskTest(const QString& step, const QString& drive_path);

    /// @brief Check the fail-closed preconditions for generateReport.
    /// @param requested the report formats parsed from the spec.
    /// @param dir the trimmed output directory.
    /// @param formats the original spec (for the diagnostic on an empty result).
    /// @return an empty string when a report may be generated; otherwise the
    ///         user-facing reason (already logged) the caller emits and aborts on.
    /// @note Refuses a spec that names no known format, an empty directory, and a
    ///       controller that has produced no result (which would aggregate to a
    ///       valid-looking "passed" report over an empty data set).
    [[nodiscard]] QString reportPreconditionError(const QStringList& requested,
                                                  const QString& dir,
                                                  const QString& formats) const;

    /// @brief Aggregate all data and determine overall status
    friend class ::DiagnosticControllerTests;  // aggregates a part-run report with no real scan

    void aggregateResults();
    void aggregateSmartHealth();
    void aggregateStressTest();

    // Workers (created on-demand). The two scanners run as pool tasks that cannot be joined
    // within a bound, so they are shared and parentless: a scan still running when the controller
    // goes away keeps its scanner alive in sak::ThreadCustody (retainFuture) until it ends.
    std::shared_ptr<HardwareInventoryScanner> m_hardware_scanner;
    std::shared_ptr<SmartDiskAnalyzer> m_smart_analyzer;
    WorkerPtr<CpuBenchmarkWorker> m_cpu_benchmark;
    WorkerPtr<DiskBenchmarkWorker> m_disk_benchmark;
    WorkerPtr<MemoryBenchmarkWorker> m_memory_benchmark;
    WorkerPtr<StressTestWorker> m_stress_test;
    std::unique_ptr<ThermalMonitor> m_thermal_monitor;
    std::unique_ptr<DiagnosticReportGenerator> m_report_generator;

    // State
    SuiteState m_suite_state{SuiteState::Idle};
    std::atomic<bool> m_running_suite{false};
    std::atomic<bool> m_skipping_step{false};  ///< Guards skipCurrentStep from double-advance
    DiagnosticReportData m_report_data;

    /// @brief Set once any diagnostic completion has populated m_report_data. A fresh
    ///        controller aggregates to AllPassed over an empty data set, so generateReport
    ///        refuses to emit a valid-looking "passed" report before any scan/benchmark
    ///        has produced a result.
    std::atomic<bool> m_has_results{false};

    /// @brief Names of suite steps that failed to complete this run. A failed
    ///        benchmark records no result, so aggregateResults uses this to
    ///        avoid reporting AllPassed over a run with unsuccessful steps.
    QStringList m_suite_failures;

    /// @brief Suite steps refused before they started, each with why (refuseDiskTest). Reported
    ///        as that refusal, not as a failed step or a disk fault.
    QList<std::pair<QString, QString>> m_suite_refusals;

    /// @brief The up-front check of a disk test's drive (refuseDiskTestUpFront on the drive's
    ///        diskTestFolder). DiagnosticControllerTests replaces it.
    std::function<std::optional<DiskTestRefusal>(const QString& drive_path)> m_disk_test_check;

    // Async operation futures (prevent fire-and-forget). Each task holds only a raw pointer to
    // its scanner; the controller -- or custody, after it -- owns the scanner.
    QFuture<void> m_hw_scan_future;
    QFuture<void> m_smart_analysis_future;

    // Suite configuration (saved when runFullSuite is called)
    StressTestConfig m_suite_stress_config;
    DiskBenchmarkConfig m_suite_disk_config;
};

}  // namespace sak
