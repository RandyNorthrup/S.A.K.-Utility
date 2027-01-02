// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_diagnostic_controller.cpp
/// @brief Unit tests for DiagnosticController suite state machine, skip guard, and error handling

#include "sak/diagnostic_controller.h"
#include "sak/disk_benchmark_worker.h"
#include "sak/hardware_inventory_scanner.h"
#include "sak/process_runner.h"
#include "sak/stress_test_worker.h"
#include "sak/thermal_monitor.h"
#include "sak/thread_custody.h"

#include "../support/temp_dir_check.h"

#include <QMutex>
#include <QScopeGuard>
#include <QSemaphore>
#include <QtConcurrent>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtTest/QtTest>

#include <atomic>
#include <memory>
#include <optional>
#include <tuple>

using namespace sak;

class DiagnosticControllerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void oneScanIsNotAllTestsPassed();
    void drivesThatCouldNotBeReadAreNotAPass();
    void aStoppedStressTestIsNotAFailure();
    void everyStepPassingIsAllPassed();
    void aStressRunWithNoSensorSaysSo();
    // Owner decision 2026-12-06 ("Ask for admin"): with S.A.K. run from another drive and not as
    // administrator, a disk test of the Windows drive failed with "Read error" (benchmark) or "1
    // error detected" (stress): Windows refuses a new file in that drive's root. It is now refused
    // before it starts, in plain words, with the restart as administrator offered.
    void aTestFileWindowsRefusesIsRefusedUpFrontAndLeavesNothing();
    void aRefusedDiskTestNeverStarts();
    void aRefusedSuiteStepIsReportedAsThatRefusal();
    void initialState();
    void suiteStateEnum();
    void cancelCurrentResetsState();
    void reportDataAccess();
    void generateReportRefusesEachPreconditionByItsOwnMessage();
    void thermalReadingsAreForwardedToTheController();
    void aRescanAsksEveryDiskForItsTemperatureAgain();
    // B5-14: stale-completion guard and fail-open aggregate status.
    void suiteAdvanceAllowed_onlyForCurrentStep();
    void statusWithStepFailures_failClosed();

    // B5-16: report format require-output + collision-free names.
    void requestedReportFormats_requiresKnownFormat();
    void uniqueReportBaseName_neverCollides();

    // Item 7: the scan futures are never joined on the GUI thread.
    void cancelDoesNotWaitForAScanAndTeardownRetainsIt();
};

void DiagnosticControllerTests::initialState() {
    DiagnosticController controller;

    QCOMPARE(controller.currentState(), DiagnosticController::SuiteState::Idle);
}

void DiagnosticControllerTests::suiteStateEnum() {
    // The ordinal is indexed in production: onSuiteStateChanged does static_cast<int>(state) into
    // kStateToStep (std::array<int,9>), so a reorder silently maps each state to the wrong step.
    // Pin the exact ordinals, not just adjacent-pair distinctness (a language guarantee).
    using S = DiagnosticController::SuiteState;
    QCOMPARE(static_cast<int>(S::Idle), 0);
    QCOMPARE(static_cast<int>(S::HardwareScan), 1);
    QCOMPARE(static_cast<int>(S::SmartAnalysis), 2);
    QCOMPARE(static_cast<int>(S::CpuBenchmark), 3);
    QCOMPARE(static_cast<int>(S::DiskBenchmark), 4);
    QCOMPARE(static_cast<int>(S::MemoryBenchmark), 5);
    QCOMPARE(static_cast<int>(S::StressTest), 6);
    QCOMPARE(static_cast<int>(S::ReportGeneration), 7);
    QCOMPARE(static_cast<int>(S::Complete), 8);
}

void DiagnosticControllerTests::cancelCurrentResetsState() {
    DiagnosticController controller;
    QSignalSpy state_spy(&controller, &DiagnosticController::suiteStateChanged);

    // Cancel when idle should still emit Idle state
    controller.cancelCurrent();

    QCOMPARE(state_spy.count(), 1);  // one synchronous emit; no worker running to fire more
    const auto last_state = state_spy.last()[0].value<DiagnosticController::SuiteState>();
    QCOMPARE(last_state, DiagnosticController::SuiteState::Idle);
    QCOMPARE(controller.currentState(), DiagnosticController::SuiteState::Idle);

    // The test is named for RESETTING state, and the controller is Idle on construction -- so
    // both assertions above held BEFORE cancelCurrent() was called and the emitted payload was
    // just that same untouched member. Only "one emit happened" was genuinely proved; the
    // assignment that takes a suite OUT of a mid-run state was unobserved. Drive it from a
    // non-Idle state: runFullSuite sets HardwareScan and emits before dispatching, and the
    // dispatched scan hits its own canceled checkpoint before its first query. Should the worker
    // get a query in first, the fake answers it: the real scan asks about every disk.
    const sak::ScopedProcessFaultInjector no_real_scan(
        [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
            sak::ProcessResult result;
            result.exit_code = 0;
            return result;
        });
    controller.runFullSuite(sak::StressTestConfig{}, sak::DiskBenchmarkConfig{});
    QVERIFY2(controller.currentState() != DiagnosticController::SuiteState::Idle,
             "control: the suite must actually leave Idle before the reset is meaningful");
    controller.cancelCurrent();
    QCOMPARE(controller.currentState(), DiagnosticController::SuiteState::Idle);
    QCOMPARE(state_spy.last()[0].value<DiagnosticController::SuiteState>(),
             DiagnosticController::SuiteState::Idle);
}

// The controller owns the ThermalMonitor and forwards its readings as its own
// signal; that forwarding is the ONLY way a panel sees live temperatures. This
// replaces an older test that merely asserted a thermalMonitor() getter returned
// non-null -- which proved the object existed but not that anything reached the
// caller, and which existed only for that test.
//
// The sensor script is answered by a fake: the real one asks every disk for its reliability
// counters. The reading that comes out is the fake's, which proves the forwarding carries it.
void DiagnosticControllerTests::thermalReadingsAreForwardedToTheController() {
    const sak::ScopedProcessFaultInjector fake_sensors(
        [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
            sak::ProcessResult result;
            result.exit_code = 0;
            result.std_out = QStringLiteral("disk0=38");
            return result;
        });
    DiagnosticController controller;
    QSignalSpy spy(&controller, &DiagnosticController::thermalReadingsUpdated);
    QVERIFY(spy.isValid());

    controller.startThermalMonitoring(500);
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 30'000);
    controller.stopThermalMonitoring();
    const auto readings = spy.first().first().value<QVector<sak::ThermalReading>>();
    QCOMPARE(readings.size(), 1);
    QCOMPARE(readings.first().component, QStringLiteral("Disk 0"));
}

// The thermal monitor stops asking a disk that gave no reading. A drive that was asleep, or was
// just plugged in, gets asked again when the technician scans. The scans themselves never start
// here: each is already "running", so the controller takes the request and ignores it, and the
// sensor script is a fake.
void DiagnosticControllerTests::aRescanAsksEveryDiskForItsTemperatureAgain() {
    const QString skips_enclosure = QStringLiteral("$r=@{};$skip=@('USB-NVME-B');");
    const QString asks_all = QStringLiteral("$r=@{};$skip=@();");
    QMutex mutex;
    QStringList scripts;
    const sak::ScopedProcessFaultInjector fake_sensors(
        [&](const QString&, const QStringList& args) -> std::optional<sak::ProcessResult> {
            const QMutexLocker lock(&mutex);
            const QString script = args.isEmpty() ? QString() : args.constLast();
            scripts.append(script);
            sak::ProcessResult result;
            result.exit_code = 0;
            result.std_out =
                QStringLiteral("identity_disk0=NVME-A\nidentity_disk1=USB-NVME-B\ndisk0=36");
            if (!script.startsWith(skips_enclosure)) {
                result.std_out += QStringLiteral("\nstatus_disk1=unavailable:no_answer");
            }
            return result;
        });
    const auto lastScriptStartsWith = [&](const QString& prefix) {
        const QMutexLocker lock(&mutex);
        return !scripts.isEmpty() && scripts.constLast().startsWith(prefix);
    };

    // The stand-in scans hold threads of their own pool until the test ends, so neither a real
    // scan nor the sensor poll's pool is involved.
    QThreadPool stand_in_pool;
    stand_in_pool.setMaxThreadCount(2);
    QSemaphore scans_may_end;
    DiagnosticController controller;
    const auto end_scans = qScopeGuard([&] {
        controller.stopThermalMonitoring();
        scans_may_end.release(2);
        // The stand-ins end before the controller does, so its teardown never hands them to
        // custody: custody is process-wide, and what a later test counts there must be its own.
        controller.m_hw_scan_future.waitForFinished();
        controller.m_smart_analysis_future.waitForFinished();
    });
    controller.m_hw_scan_future = QtConcurrent::run(&stand_in_pool,
                                                    [&scans_may_end] { scans_may_end.acquire(); });
    controller.m_smart_analysis_future =
        QtConcurrent::run(&stand_in_pool, [&scans_may_end] { scans_may_end.acquire(); });
    controller.startThermalMonitoring(kMinThermalPollIntervalMs);
    QTRY_VERIFY_WITH_TIMEOUT(lastScriptStartsWith(skips_enclosure), 10'000);

    QVERIFY(controller.m_hw_scan_future.isRunning());
    controller.runHardwareScan();
    QTRY_VERIFY_WITH_TIMEOUT(lastScriptStartsWith(asks_all), 10'000);
    QTRY_VERIFY_WITH_TIMEOUT(lastScriptStartsWith(skips_enclosure), 10'000);

    QVERIFY(controller.m_smart_analysis_future.isRunning());
    controller.runSmartAnalysis();
    QTRY_VERIFY_WITH_TIMEOUT(lastScriptStartsWith(asks_all), 10'000);
}

void DiagnosticControllerTests::reportDataAccess() {
    DiagnosticController controller;
    const auto& data = controller.reportData();
    QCOMPARE(data.overall_status, DiagnosticStatus::AllPassed);
    QVERIFY(data.smart_reports.isEmpty());
    QVERIFY(!data.cpu_benchmark.has_value());
    // The other three result slots, siblings of cpu_benchmark and equally load-bearing for the
    // "empty data set" claim this test is built on.
    QVERIFY(!data.disk_benchmark.has_value());
    QVERIFY(!data.memory_benchmark.has_value());
    QVERIFY(!data.stress_test.has_value());

    // This fixture IS the hazard the m_has_results guard exists for -- a fresh controller
    // aggregates to AllPassed over nothing, which is a valid-looking passed report -- and the
    // test asserted the dangerous shape and then never the refusal that shape mandates. Nothing
    // anywhere in tests/ exercised that guard.
    QSignalSpy error_spy(&controller, &DiagnosticController::errorOccurred);
    QSignalSpy generated_spy(&controller, &DiagnosticController::reportsGenerated);
    QVERIFY(error_spy.isValid());
    QVERIFY(generated_spy.isValid());
    controller.generateReport(QDir::tempPath(),
                              QStringLiteral("tech"),
                              QStringLiteral("ticket"),
                              QStringLiteral("notes"),
                              QStringLiteral("json"));
    QCOMPARE(generated_spy.count(), 0);
    QCOMPARE(error_spy.count(), 1);
    QCOMPARE(error_spy.first()[0].toString(),
             QStringLiteral("No diagnostic results to report -- run a scan or the full suite "
                            "first"));
}

void DiagnosticControllerTests::generateReportRefusesEachPreconditionByItsOwnMessage() {
    // The format test stops at the pure parser: nothing in the tree called generateReport, so the
    // FIRST guard of the three-guard refuser was completely unobserved. Losing it re-opens
    // exactly the bug the production comment records -- with an empty `requested`, none of the
    // three writer blocks run, `success` stays true, and reportsGenerated fires having written no
    // files at all. Each guard is pinned by its OWN message, so one cannot stand in for another.
    DiagnosticController controller;
    QSignalSpy error_spy(&controller, &DiagnosticController::errorOccurred);
    QSignalSpy generated_spy(&controller, &DiagnosticController::reportsGenerated);

    // Guard 1: no known format. Checked before the directory and results guards, so it is
    // deterministic on a fresh controller.
    controller.generateReport(
        QDir::tempPath(), QString(), QString(), QString(), QStringLiteral("pdf"));
    QCOMPARE(generated_spy.count(), 0);
    QCOMPARE(error_spy.count(), 1);
    QCOMPARE(error_spy.last()[0].toString(),
             QStringLiteral("No report format requested (expected html/json/csv): 'pdf'"));

    // Guard 2: an empty output directory, which would resolve report paths to a filesystem-root
    // or relative target.
    controller.generateReport(
        QStringLiteral("   "), QString(), QString(), QString(), QStringLiteral("json"));
    QCOMPARE(generated_spy.count(), 0);
    QCOMPARE(error_spy.count(), 2);
    QCOMPARE(error_spy.last()[0].toString(), QStringLiteral("Report output directory is empty"));
}

// B5-14: only the worker for the step currently in progress may advance the
// suite. A stale completion (canceled/skipped worker, or skip's own queued
// advance) that no longer matches the current step must be ignored, preventing
// a double-advance that would silently skip the following step.
void DiagnosticControllerTests::suiteAdvanceAllowed_onlyForCurrentStep() {
    using S = DiagnosticController::SuiteState;
    // Running + step matches the current state -> advance.
    QVERIFY(DiagnosticController::suiteAdvanceAllowed(true, S::CpuBenchmark, S::CpuBenchmark));
    // Running but the completing step is NOT the current one -> stale, ignore.
    QVERIFY(!DiagnosticController::suiteAdvanceAllowed(true, S::DiskBenchmark, S::CpuBenchmark));
    // ... and the OTHER direction, where the completing step is LATER than the current one. The
    // only mismatch probed had current after completedStep, so any relaxation of `==` into an
    // ordering compare in that direction survived every assertion. It is a real arrangement: a
    // worker for a step the suite has not reached yet can emit -- the stress-test cancellation
    // handler advances unconditionally while the suite is running -- and accepting it would jump
    // the suite forward from the wrong state, skipping everything in between.
    QVERIFY(!DiagnosticController::suiteAdvanceAllowed(true, S::CpuBenchmark, S::StressTest));
    QVERIFY(!DiagnosticController::suiteAdvanceAllowed(true, S::HardwareScan, S::Complete));
    // Not running -> never advance, even on a match.
    QVERIFY(!DiagnosticController::suiteAdvanceAllowed(false, S::CpuBenchmark, S::CpuBenchmark));
}

// B5-14: a suite with a failed step must not report AllPassed; a critical
// finding is never downgraded to a mere warning by the same rule.
void DiagnosticControllerTests::statusWithStepFailures_failClosed() {
    // No failures -> status unchanged. Probed with ALL THREE values, not just AllPassed: that is
    // the one input for which "return current" and "return AllPassed" are indistinguishable, so
    // two of the three no-failure cases were unclaimed. This arm matters more than the tested one
    // -- aggregateResults calls it on every aggregation with anyStepFailed == false for every
    // standalone scan and every clean suite run, exactly the runs where the SMART and stress
    // aggregators have just written CriticalIssues into overall_status.
    QCOMPARE(DiagnosticController::statusWithStepFailures(DiagnosticStatus::AllPassed, false),
             DiagnosticStatus::AllPassed);
    QCOMPARE(DiagnosticController::statusWithStepFailures(DiagnosticStatus::Warnings, false),
             DiagnosticStatus::Warnings);
    QCOMPARE(DiagnosticController::statusWithStepFailures(DiagnosticStatus::CriticalIssues, false),
             DiagnosticStatus::CriticalIssues);
    // A failed step turns AllPassed into Warnings.
    QCOMPARE(DiagnosticController::statusWithStepFailures(DiagnosticStatus::AllPassed, true),
             DiagnosticStatus::Warnings);
    // Never upgrades: an existing critical status stays critical.
    QCOMPARE(DiagnosticController::statusWithStepFailures(DiagnosticStatus::CriticalIssues, true),
             DiagnosticStatus::CriticalIssues);
    // An existing warning stays a warning.
    QCOMPARE(DiagnosticController::statusWithStepFailures(DiagnosticStatus::Warnings, true),
             DiagnosticStatus::Warnings);
}

// B5-16: an empty/unknown format spec must produce NO output and must not be
// reported as success. requestedReportFormats is what generateReport requires
// to be non-empty.
void DiagnosticControllerTests::requestedReportFormats_requiresKnownFormat() {
    // Known formats are recognized, case-insensitively, in html/json/csv order.
    const auto all = DiagnosticController::requestedReportFormats("HTML,json,Csv");
    QCOMPARE(all, QStringList({"html", "json", "csv"}));

    const auto one = DiagnosticController::requestedReportFormats("json");
    QCOMPARE(one, QStringList({"json"}));

    // The accept path's other two behaviors. No fixture had whitespace INSIDE a token or a
    // repeated token, so the per-token trim and the de-dup arm were unconstrained. The "   " case
    // below looks like it covers the trim, but it is scored by isEmpty() and stays empty either
    // way -- an untrimmed "   " is simply an unknown token, which also returns {}. Only an
    // ACCEPT-side probe reaches the trim.
    QCOMPARE(DiagnosticController::requestedReportFormats("  json  "), QStringList({"json"}));
    QCOMPARE(DiagnosticController::requestedReportFormats(" HTML , csv "),
             QStringList({"html", "csv"}));
    QCOMPARE(DiagnosticController::requestedReportFormats("json,json,JSON"), QStringList({"json"}));

    // No known format -> empty, so generateReport refuses instead of "succeeding".
    QVERIFY(DiagnosticController::requestedReportFormats("").isEmpty());
    QVERIFY(DiagnosticController::requestedReportFormats("pdf").isEmpty());
    QVERIFY(DiagnosticController::requestedReportFormats("   ").isEmpty());

    // NEAR MISSES. "pdf" shares nothing with html/json/csv, so a loosened compare stays green --
    // and the production comment names the exact prior defect a substring matcher caused:
    // "xhtml" -> html, "notjson" -> json. Re-introducing that matcher passes every other
    // assertion in this test.
    const QStringList near_misses{QStringLiteral("xhtml"),
                                  QStringLiteral("htmlx"),
                                  QStringLiteral("notjson"),
                                  QStringLiteral("jsonl"),
                                  QStringLiteral("csvx"),
                                  QStringLiteral("tsv"),
                                  QStringLiteral("ht")};
    for (const QString& token : near_misses) {
        QVERIFY2(DiagnosticController::requestedReportFormats(token).isEmpty(),
                 qPrintable(QStringLiteral("'%1' was accepted as a known format").arg(token)));
    }

    // ONE bad token voids the whole spec -- the difference between `return {}` and `continue`,
    // i.e. between refusing and silently writing a partial report. The unknown-token arm was only
    // ever reached with specs whose tokens were ALL unknown, so this fail-closed-as-a-whole
    // behavior was unclaimed.
    QVERIFY(DiagnosticController::requestedReportFormats("html,pdf").isEmpty());
    QVERIFY(DiagnosticController::requestedReportFormats("pdf,html").isEmpty());
    QVERIFY(DiagnosticController::requestedReportFormats("html,json,xhtml,csv").isEmpty());
}

// B5-16: two reports produced in the same second must not share a base name.
void DiagnosticControllerTests::uniqueReportBaseName_neverCollides() {
    const QDateTime when = QDateTime::fromString("2026-07-30T12:00:00.500", Qt::ISODateWithMs);
    const QString a = DiagnosticController::uniqueReportBaseName("C:/out", when, 0);
    const QString b = DiagnosticController::uniqueReportBaseName("C:/out", when, 1);
    // Both names are byte-deterministic (dir + local-time yyyyMMdd_HHmmss_zzz + counter); the exact
    // pins prove distinctness AND the format/millisecond/counter placement the loose checks missed.
    QCOMPARE(a, QStringLiteral("C:/out/SAK_Diagnostic_20260730_120000_500_0"));
    QCOMPARE(b, QStringLiteral("C:/out/SAK_Diagnostic_20260730_120000_500_1"));
}

namespace {
// Every step with a good result, which is the only thing "all tests passed" may mean.
DiagnosticReportData everyStepPassed() {
    DiagnosticReportData data;
    data.inventory.cpu.name = QStringLiteral("Test CPU");
    SmartReport drive;
    drive.overall_health = SmartHealthStatus::Healthy;
    data.smart_reports = {drive};
    data.cpu_benchmark = CpuBenchmarkResult{};
    data.disk_benchmark = DiskBenchmarkResult{};
    data.memory_benchmark = MemoryBenchmarkResult{};
    StressTestResult stress;
    stress.passed = true;
    stress.max_cpu_temp = 71.0;
    data.stress_test = stress;
    return data;
}
}  // namespace

void DiagnosticControllerTests::oneScanIsNotAllTestsPassed() {
    DiagnosticController controller;
    controller.m_report_data = DiagnosticReportData{};
    controller.m_report_data.inventory.cpu.name = QStringLiteral("Test CPU");
    controller.aggregateResults();
    QCOMPARE(controller.m_report_data.overall_status, DiagnosticStatus::Warnings);
    const QString warnings = controller.m_report_data.warnings.join(QLatin1Char('\n'));
    QVERIFY2(warnings.contains(QStringLiteral("CPU benchmark has no result")),
             qPrintable(warnings));
    QVERIFY2(!warnings.contains(QStringLiteral("Hardware scan")), qPrintable(warnings));
}

// Review 3: closing the app during a stress run reported "Stress test FAILED". A stop is neither a
// failure nor a pass.
void DiagnosticControllerTests::aStoppedStressTestIsNotAFailure() {
    DiagnosticController controller;
    controller.m_report_data = everyStepPassed();
    StressTestResult stopped;
    stopped.stopped = true;
    stopped.abort_reason = QStringLiteral("Canceled by user");
    stopped.duration_seconds = 13;
    stopped.max_cpu_temp = 70.0;
    controller.m_report_data.stress_test = stopped;
    controller.aggregateResults();
    QCOMPARE(controller.m_report_data.overall_status, DiagnosticStatus::Warnings);
    const QString critical = controller.m_report_data.critical_issues.join(QLatin1Char('|'));
    QVERIFY2(!critical.contains(QStringLiteral("Stress test FAILED")), qPrintable(critical));
    const QString warnings = controller.m_report_data.warnings.join(QLatin1Char('|'));
    QVERIFY2(warnings.contains(QStringLiteral("Stress test stopped after 13 s")),
             qPrintable(warnings));
}

void DiagnosticControllerTests::drivesThatCouldNotBeReadAreNotAPass() {
    DiagnosticController controller;
    controller.m_report_data = everyStepPassed();
    controller.m_report_data.smart_reports.first().overall_health = SmartHealthStatus::Unknown;
    controller.aggregateResults();
    QCOMPARE(controller.m_report_data.overall_status, DiagnosticStatus::Warnings);
    const QString warnings = controller.m_report_data.warnings.join(QLatin1Char('\n'));
    QVERIFY2(warnings.contains(QStringLiteral("SMART analysis has no result")),
             qPrintable(warnings));

    // One readable drive among unreadable ones is a SMART result, and the unreadable one still
    // keeps the run from reading as a clean pass.
    SmartReport readable;
    readable.overall_health = SmartHealthStatus::Healthy;
    controller.m_report_data.smart_reports.append(readable);
    QVERIFY(!DiagnosticController::stepsWithNoResult(controller.m_report_data)
                 .contains(QStringLiteral("SMART analysis")));
    controller.aggregateResults();
    QCOMPARE(controller.m_report_data.overall_status, DiagnosticStatus::Warnings);
}

void DiagnosticControllerTests::everyStepPassingIsAllPassed() {
    DiagnosticController controller;
    controller.m_report_data = everyStepPassed();
    QCOMPARE(DiagnosticController::stepsWithNoResult(controller.m_report_data), QStringList());
    controller.aggregateResults();
    QCOMPARE(controller.m_report_data.overall_status, DiagnosticStatus::AllPassed);
    QCOMPARE(controller.m_report_data.warnings, QStringList());
}

void DiagnosticControllerTests::aStressRunWithNoSensorSaysSo() {
    DiagnosticController controller;
    controller.m_report_data = everyStepPassed();
    controller.m_report_data.stress_test->max_cpu_temp = 0.0;  // Nothing was ever read.
    controller.aggregateResults();
    const QString warnings = controller.m_report_data.warnings.join(QLatin1Char('\n'));
    QVERIFY2(warnings.contains(QStringLiteral("thermal limit was not enforced")),
             qPrintable(warnings));
}

namespace {

/// A folder in which this account may not create a file (a DENY of FILE_ADD_FILE on its own SID,
/// everything else allowed): Windows refuses the create there as it refuses a standard user's in
/// the root of the Windows drive.
bool makeFolderRefusingNewFiles(const QString& path) {
    const QString sid = sak::test::currentUserSidText();
    if (sid.isEmpty()) {
        return false;
    }
    const std::wstring sddl =
        QStringLiteral("D:P(D;;0x2;;;%1)(A;OICI;FA;;;%1)").arg(sid).toStdWString();
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr) == 0) {
        return false;
    }
    SECURITY_ATTRIBUTES attributes{.nLength = sizeof(SECURITY_ATTRIBUTES),
                                   .lpSecurityDescriptor = descriptor,
                                   .bInheritHandle = FALSE};
    const bool made = CreateDirectoryW(QDir::toNativeSeparators(path).toStdWString().c_str(),
                                       &attributes) != 0;
    LocalFree(descriptor);
    return made;
}

/// Everything in @p folder, hidden and system entries included.
QStringList entriesIn(const QString& folder) {
    return QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                  QDir::NoDotAndDotDot);
}

/// The root of a drive letter no volume has here ("Q:\\"): a disk test that did start there
/// would fail at once instead of writing to a real disk. Empty when every letter is taken.
QString unusedDriveRoot() {
    const DWORD used = GetLogicalDrives();
    for (char letter = 'Z'; letter >= 'D'; --letter) {
        if ((used & (1UL << static_cast<unsigned>(letter - 'A'))) == 0) {
            return QStringLiteral("%1:\\").arg(QLatin1Char(letter));
        }
    }
    return {};
}

QString needsAdministratorText(const QString& drive_root) {
    return QStringLiteral(
               "Testing %1 needs administrator rights when S.A.K. runs from another "
               "drive. Run S.A.K. as administrator, or run it from %1.")
        .arg(drive_root.left(2));
}

/// A disk stress of @p drive_root alone, one minute long.
StressTestConfig diskStressOf(const QString& drive_root) {
    StressTestConfig config;
    config.stress_cpu = false;
    config.stress_memory = false;
    config.stress_gpu = false;
    config.stress_disk = true;
    config.disk_test_drive = drive_root;
    config.duration_minutes = 1;
    return config;
}

}  // namespace

void DiagnosticControllerTests::aTestFileWindowsRefusesIsRefusedUpFrontAndLeavesNothing() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString refused = temp.filePath(QStringLiteral("no_new_files"));
    QVERIFY(makeFolderRefusingNewFiles(refused));
    const auto restore =
        qScopeGuard([&refused] { std::ignore = sak::test::grantCurrentUserFullControl(refused); });

    // Not as administrator, in the drive's root: the plain words, with the drive's own letter.
    const auto refusal = DiagnosticController::refuseDiskTestUpFront(
        QStringLiteral("c:\\"), refused, /*in_drive_root=*/true, /*elevated=*/false);
    QVERIFY(refusal.has_value());
    QCOMPARE(refusal->message, needsAdministratorText(QStringLiteral("C:\\")));
    QVERIFY(refusal->administrator_would_help);
    QCOMPARE(entriesIn(refused), QStringList());

    // As administrator, or in S.A.K.'s own run folder, rights are not what is missing: it says
    // what Windows answered, and offers no restart.
    for (const bool elevated : {true, false}) {
        const auto other = DiagnosticController::refuseDiskTestUpFront(
            QStringLiteral("C:\\"), refused, /*in_drive_root=*/elevated, elevated);
        QVERIFY(other.has_value());
        QVERIFY(!other->administrator_would_help);
        QVERIFY2(other->message.startsWith(
                     QStringLiteral("Testing C: cannot start: Windows did not "
                                    "let S.A.K. create its test file in ")),
                 qPrintable(other->message));
        QVERIFY2(other->message.endsWith(QStringLiteral("(error 5).")), qPrintable(other->message));
    }
    QCOMPARE(entriesIn(refused), QStringList());

    // A folder it may write in: nothing to refuse, and the check's own file is gone again.
    const QString writable = temp.filePath(QStringLiteral("writable"));
    QVERIFY(QDir().mkpath(writable));
    QVERIFY(!DiagnosticController::refuseDiskTestUpFront(
                 QStringLiteral("C:\\"), writable, /*in_drive_root=*/true, /*elevated=*/false)
                 .has_value());
    QCOMPARE(entriesIn(writable), QStringList());
}

void DiagnosticControllerTests::aRefusedDiskTestNeverStarts() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString refused = temp.filePath(QStringLiteral("no_new_files"));
    QVERIFY(makeFolderRefusingNewFiles(refused));
    const auto restore =
        qScopeGuard([&refused] { std::ignore = sak::test::grantCurrentUserFullControl(refused); });
    const QString drive = unusedDriveRoot();
    QVERIFY2(!drive.isEmpty(), "every drive letter is taken");

    DiagnosticController controller;
    // The drive's root, as a standard user meets it.
    controller.m_disk_test_check = [&refused](const QString& drive_path) {
        return DiagnosticController::refuseDiskTestUpFront(
            drive_path, refused, /*in_drive_root=*/true, /*elevated=*/false);
    };
    QSignalSpy refused_spy(&controller, &DiagnosticController::diskTestRefused);
    QSignalSpy step_spy(&controller, &DiagnosticController::suiteStepRefused);
    QSignalSpy error_spy(&controller, &DiagnosticController::errorOccurred);

    DiskBenchmarkConfig benchmark;
    benchmark.drive_path = drive;
    QVERIFY(!controller.runDiskBenchmark(benchmark));
    QVERIFY(!controller.m_disk_benchmark->isRunning());
    QVERIFY(!controller.runStressTest(diskStressOf(drive)));
    QVERIFY(!controller.m_stress_test->isRunning());

    QCOMPARE(refused_spy.count(), 2);
    for (const QList<QVariant>& refusal : refused_spy) {
        QCOMPARE(refusal.at(0).toString(), needsAdministratorText(drive));
        QVERIFY(refusal.at(1).toBool());  // No suite runs: the restart is offered.
    }
    QCOMPARE(step_spy.count(), 0);        // No suite, so no step of one.
    QCOMPARE(error_spy.count(), 0);       // Not "Disk benchmark failed: Read error".
    QCOMPARE(entriesIn(refused), QStringList());
}

void DiagnosticControllerTests::aRefusedSuiteStepIsReportedAsThatRefusal() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString refused = temp.filePath(QStringLiteral("no_new_files"));
    QVERIFY(makeFolderRefusingNewFiles(refused));
    const auto restore =
        qScopeGuard([&refused] { std::ignore = sak::test::grantCurrentUserFullControl(refused); });
    const QString drive = unusedDriveRoot();
    QVERIFY2(!drive.isEmpty(), "every drive letter is taken");

    DiagnosticController controller;
    controller.m_disk_test_check = [&refused](const QString& drive_path) {
        return DiagnosticController::refuseDiskTestUpFront(
            drive_path, refused, /*in_drive_root=*/true, /*elevated=*/false);
    };
    QSignalSpy refused_spy(&controller, &DiagnosticController::diskTestRefused);
    QSignalSpy step_spy(&controller, &DiagnosticController::suiteStepRefused);
    QSignalSpy complete_spy(&controller, &DiagnosticController::suiteComplete);

    // The suite has reached its stress step, which includes the disk.
    controller.m_running_suite = true;
    controller.m_suite_state = DiagnosticController::SuiteState::MemoryBenchmark;
    controller.m_suite_stress_config = diskStressOf(drive);
    controller.advanceSuiteStep(DiagnosticController::SuiteState::MemoryBenchmark);

    QVERIFY(!controller.m_stress_test->isRunning());
    QCOMPARE(complete_spy.count(), 1);
    QCOMPARE(refused_spy.count(), 1);
    QVERIFY(!refused_spy.first().at(1).toBool());  // No question in the middle of a suite.
    // Which step it was, for the list of steps.
    QCOMPARE(step_spy.count(), 1);
    QCOMPARE(step_spy.first().at(0).value<DiagnosticController::SuiteState>(),
             DiagnosticController::SuiteState::StressTest);
    const QString warnings = controller.m_report_data.warnings.join(QLatin1Char('\n'));
    QVERIFY2(warnings.contains(QStringLiteral("Stress test was not run: ") +
                               needsAdministratorText(drive)),
             qPrintable(warnings));
    QVERIFY2(!warnings.contains(QStringLiteral("Stress test did not complete successfully")),
             qPrintable(warnings));
    QVERIFY2(!warnings.contains(QStringLiteral("Stress test has no result")), qPrintable(warnings));
    const QString critical = controller.m_report_data.critical_issues.join(QLatin1Char('\n'));
    QVERIFY2(!critical.contains(QStringLiteral("Stress test")), qPrintable(critical));
    QCOMPARE(controller.m_report_data.overall_status, DiagnosticStatus::Warnings);
}

// Cancel and teardown joined the scan futures on the GUI thread without bound: a scan stuck in a
// slow WMI or SMART query froze the window on Cancel and at exit. Cancel now only asks, and
// teardown hands a running scan, with the scanner it uses, to custody.
void DiagnosticControllerTests::cancelDoesNotWaitForAScanAndTeardownRetainsIt() {
    constexpr qint64 kSafetyMs = 60'000;
    constexpr int kReapTimeoutMs = 60'000;
    struct Facts {
        std::atomic<bool> entered{false};
        std::atomic<bool> may_return{false};
        std::atomic<bool> returned{false};
    };
    auto facts = std::make_shared<Facts>();
    // Custody is process-wide and reaps on the event loop: state an earlier teardown left there
    // may still be in it. Start from an empty custody, so the counts below are this test's alone
    // whatever the scheduling (2026-11-29: a run that caught two earlier entries waited for a
    // count they had already left).
    QTRY_COMPARE_WITH_TIMEOUT(ThreadCustody::retainedCount(), 0, kReapTimeoutMs);
    auto controller = std::make_unique<DiagnosticController>();
    QPointer<HardwareInventoryScanner> scanner(controller->m_hardware_scanner.get());
    // Stands for a scan stuck in a query that does not look at the cancel flag; it holds the
    // scanner by raw pointer, as runHardwareScan's task does.
    controller->m_hw_scan_future =
        QtConcurrent::run([facts, raw = controller->m_hardware_scanner.get()]() {
            facts->entered.store(true);
            QElapsedTimer safety;
            safety.start();
            while (!facts->may_return.load() && safety.elapsed() < kSafetyMs) {
                QThread::msleep(5);
            }
            facts->returned.store(true);
            Q_UNUSED(raw);
        });
    // A failed check below returns early: the stand-in still ends, and before the process does.
    // Left running into process exit, it ended there in a heap-corruption crash, and ctest then
    // reported no result at all where the check had failed.
    QFuture<void> scan = controller->m_hw_scan_future;
    const auto end_scan = qScopeGuard([&facts, &scan] {
        facts->may_return.store(true);
        scan.waitForFinished();
    });
    QTRY_VERIFY_WITH_TIMEOUT(facts->entered.load(), kReapTimeoutMs);
    controller->cancelCurrent();
    QVERIFY2(!facts->returned.load(), "Cancel waited for the scan on the GUI thread");

    const int custody_before = ThreadCustody::retainedCount();
    controller.reset();
    QVERIFY2(!facts->returned.load(), "teardown waited for the scan on the GUI thread");
    QCOMPARE(ThreadCustody::retainedCount(), custody_before + 1);
    QVERIFY2(!scanner.isNull(), "the scanner was freed underneath its running scan");

    facts->may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(ThreadCustody::retainedCount(), custody_before, kReapTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(scanner.isNull(), kReapTimeoutMs);
}

QTEST_MAIN(DiagnosticControllerTests)
#include "test_diagnostic_controller.moc"
