// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_stress_test_worker.cpp
/// @brief Unit tests for StressTestWorker construction, config, result defaults

#include "sak/process_runner.h"
#include "sak/stress_test_worker.h"

#include "../support/thread_pool_probe.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QScopeGuard>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <thread>
#include <vector>

#include <Windows.h>

using namespace sak;

namespace {
// How long a test waits for the worker's temperature reader to start. It starts at once on an
// idle PC; 5 s left no room on a loaded hosted runner. A passing run returns as soon as the
// reader starts, so the room costs it nothing.
constexpr int kReaderStartWaitMs = 30'000;

// Exposes the protected execute() so a test can drive the config-validation fast
// path. Every config used here is INVALID, so execute() fails closed and returns
// before launching any stress thread -- no CPU/memory/disk/GPU work is done.
class StressExecProbe : public StressTestWorker {
public:
    std::expected<void, sak::error_code> runExecute() { return execute(); }
};

// A temperature read that does not answer on its own, as a PowerShell process held up on a
// starved or paging machine: it returns when the run tells it to give up, or after a minute, so
// a run that waits for it shows.
double hangingTemperatureRead(const std::function<bool()>& run_ending) {
    constexpr qint64 kGiveUpMs = 60'000;
    QElapsedTimer waited;
    waited.start();
    while (!run_ending() && waited.elapsed() < kGiveUpMs) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return -1.0;
}

// CPU only, so a test run never takes the memory component's share of free RAM. The run length
// comes from the test; the whole minute here only has to pass validation.
StressTestConfig cpuOnlyConfig(int cpu_threads) {
    StressTestConfig config;
    config.stress_cpu = true;
    config.cpu_threads = cpu_threads;
    config.stress_memory = false;
    config.duration_minutes = 1;
    return config;
}
}  // namespace

class TestStressTestWorker : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aSystemDriveRunWritesToTheTempFolder();
    void construction_default();
    void construction_isWorkerBase();
    void construction_nonCopyable();
    void config_defaults();
    void config_setConfig();
    void config_fieldRoundTrip();
    void result_initialDefaults();
    void result_passed_initiallyFalse();
    void result_errors_initiallyZero();
    void result_temperatures_initiallyZero();
    void result_fieldAssignment();
    void computeStressPassed_cleanRun_passes();
    void computeStressPassed_diskErrors_fails();
    void computeStressPassed_memoryErrors_fails();
    void computeStressPassed_gpuErrors_fails();
    void computeStressPassed_abortReason_fails();
    // B5-13: a requested component that could not run must not report PASSED.
    void computeStressPassed_errorsDetected_fails();
    void resolveCpuThreadCount_neverZero();
    // Codex-3 stress:176-220: a no-work / bad-duration / bad-memory config must fail
    // closed in execute() rather than run nothing yet report PASSED.
    void execute_allComponentsDisabled_failsClosed();
    void execute_nonPositiveDuration_failsClosed();
    void execute_excessiveDuration_failsClosed();
    void execute_invalidMemoryPercent_failsClosed();
    // A 1-minute run kept going: one memory pass over gigabytes never looked for the end of the
    // run, and the stress threads crowded out the window and the run's clock.
    void memoryPassStopsWithinOneChunk();
    void memoryPassCountsAMismatch();
    void stressThreadsRunAtIdlePriority();
    void aBelowNormalThreadKeepsRunningWhileTheStressRuns();
    // Round 1's fix was not enough: a 1-minute run took 266 s to stop, and a Full Suite run never
    // did. The spinning children filled Windows' shared thread pool, and the temperature read --
    // a process the run's clock waited for -- could not return until they stopped.
    void aProcessReturnsWhileTheStressRuns();
    void aRunEndsOnTimeWhileTheTemperatureReadHangs();
    void stopEndsARunWithinAFewSeconds();
};

void TestStressTestWorker::construction_default() {
    StressTestWorker worker;
    QVERIFY(worker.parent() == nullptr);
    QVERIFY(!worker.isRunning());
}

void TestStressTestWorker::construction_isWorkerBase() {
    StressTestWorker worker;
    auto* base = qobject_cast<WorkerBase*>(&worker);
    QVERIFY(base != nullptr);
}

void TestStressTestWorker::construction_nonCopyable() {
    QVERIFY(!std::is_copy_constructible_v<StressTestWorker>);
    QVERIFY(!std::is_move_constructible_v<StressTestWorker>);
}

void TestStressTestWorker::config_defaults() {
    StressTestConfig config;
    QCOMPARE(config.stress_cpu, true);
    QCOMPARE(config.stress_memory, true);
    QCOMPARE(config.stress_disk, false);
    QCOMPARE(config.stress_gpu, false);
    QCOMPARE(config.duration_minutes, kStressTestDefaultDurationMinutes);
    QCOMPARE(config.thermal_limit_celsius, kStressTestDefaultThermalLimitCelsius);
}

void TestStressTestWorker::config_setConfig() {
    StressTestWorker worker;
    StressTestConfig config;
    config.stress_cpu = true;
    config.stress_memory = true;
    config.duration_minutes = 5;
    worker.setConfig(config);
    QVERIFY(!worker.isRunning());
}

void TestStressTestWorker::config_fieldRoundTrip() {
    StressTestConfig config;
    config.stress_cpu = false;
    config.stress_memory = false;
    config.stress_disk = true;
    config.stress_gpu = true;
    config.duration_minutes = 30;
    config.thermal_limit_celsius = 90;

    QVERIFY(!config.stress_cpu);
    QVERIFY(!config.stress_memory);
    QVERIFY(config.stress_disk);
    QVERIFY(config.stress_gpu);
    QCOMPARE(config.duration_minutes, 30);
    QCOMPARE(config.thermal_limit_celsius, 90);
}

void TestStressTestWorker::result_initialDefaults() {
    StressTestWorker worker;
    const auto& result = worker.result();
    QCOMPARE(result.duration_seconds, 0);
    QVERIFY(result.abort_reason.isEmpty());
}

void TestStressTestWorker::result_passed_initiallyFalse() {
    StressTestWorker worker;
    const auto& result = worker.result();
    QCOMPARE(result.passed, false);
}

void TestStressTestWorker::result_errors_initiallyZero() {
    StressTestWorker worker;
    const auto& result = worker.result();
    QCOMPARE(result.errors_detected, 0);
    QCOMPARE(result.memory_pattern_errors, 0);
    QCOMPARE(result.disk_errors, 0);
    QCOMPARE(result.gpu_errors, 0);
}

void TestStressTestWorker::result_temperatures_initiallyZero() {
    StressTestWorker worker;
    const auto& result = worker.result();
    QCOMPARE(result.avg_cpu_temp, 0.0);
    QCOMPARE(result.max_cpu_temp, 0.0);
}

void TestStressTestWorker::result_fieldAssignment() {
    StressTestResult result;
    result.passed = true;
    result.duration_seconds = 600;
    result.errors_detected = 0;
    result.memory_pattern_errors = 0;
    result.disk_errors = 0;
    result.gpu_errors = 0;
    result.avg_cpu_temp = 72.5;
    result.max_cpu_temp = 85.0;
    result.abort_reason = QString();

    QVERIFY(result.passed);
    QCOMPARE(result.duration_seconds, 600);
    QCOMPARE(result.errors_detected, 0);
    // The three per-component counters were assigned above but never read back, so a struct
    // that dropped or aliased any of them was invisible here -- and disk_errors in particular
    // is never folded into errors_detected, so it is the only record of a disk fault.
    QCOMPARE(result.memory_pattern_errors, 0);
    QCOMPARE(result.disk_errors, 0);
    QCOMPARE(result.gpu_errors, 0);
    QCOMPARE(result.avg_cpu_temp, 72.5);
    QCOMPARE(result.max_cpu_temp, 85.0);
    QVERIFY(result.abort_reason.isEmpty());
}

// P07-44: the verdict must fail closed on any per-component error, including disk_errors, which
// are never counted into errors_detected.
void TestStressTestWorker::computeStressPassed_cleanRun_passes() {
    StressTestResult result;
    result.errors_detected = 0;
    result.disk_errors = 0;
    result.memory_pattern_errors = 0;
    result.gpu_errors = 0;
    QVERIFY(StressTestWorker::computeStressPassed(result));
}

void TestStressTestWorker::computeStressPassed_diskErrors_fails() {
    StressTestResult result;
    result.errors_detected = 0;  // disk failures do NOT feed errors_detected
    result.disk_errors = 5;
    QVERIFY(!StressTestWorker::computeStressPassed(result));
}

void TestStressTestWorker::computeStressPassed_memoryErrors_fails() {
    StressTestResult result;
    result.errors_detected = 0;
    result.memory_pattern_errors = 1;
    QVERIFY(!StressTestWorker::computeStressPassed(result));
}

void TestStressTestWorker::computeStressPassed_gpuErrors_fails() {
    StressTestResult result;
    result.errors_detected = 0;
    result.gpu_errors = 1;
    QVERIFY(!StressTestWorker::computeStressPassed(result));
}

void TestStressTestWorker::computeStressPassed_abortReason_fails() {
    StressTestResult result;
    result.errors_detected = 0;
    result.abort_reason = "thermal limit exceeded";
    QVERIFY(!StressTestWorker::computeStressPassed(result));
}

// B5-13: a memory allocation failure folds into errors_detected; the verdict
// must fail closed on it (the memory component never actually ran).
void TestStressTestWorker::computeStressPassed_errorsDetected_fails() {
    StressTestResult result;
    result.errors_detected = 1;
    QVERIFY(!StressTestWorker::computeStressPassed(result));
}

// B5-13: hardware_concurrency() can report 0; a requested CPU stress must still
// launch at least one thread rather than skipping the component and passing.
void TestStressTestWorker::resolveCpuThreadCount_neverZero() {
    // Explicit positive request is honored verbatim.
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(4, 8), 4);
    // ...but only up to the internal ceiling (kMaxCpuStressThreads == 4096 in
    // src/core/stress_test_worker.cpp): a bogus or hostile cpu_threads value is CLAMPED,
    // not honored, so it cannot spawn an unbounded number of stress threads
    // (launchStressThreads starts one thread per count). Pin the exact boundary --
    // "honored verbatim" alone stays green with the clamp deleted.
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(4096, 8), 4096);
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(4097, 8), 4096);
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(std::numeric_limits<int>::max(), 1), 4096);
    // "All CPUs" (<=0) uses the detected count when known.
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(0, 8), 8);
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(-1, 8), 8);
    // Detection failure (0) must never yield 0 threads -> clamp to 1.
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(0, 0), 1);
    QCOMPARE(StressTestWorker::resolveCpuThreadCount(-5, 0), 1);
}

// Every stress_* flag false does no work, yet computeStressPassed() would report
// PASSED. execute() must reject it up front with invalid_configuration.
void TestStressTestWorker::execute_allComponentsDisabled_failsClosed() {
    StressExecProbe worker;
    StressTestConfig config;
    config.stress_cpu = false;
    config.stress_memory = false;
    config.stress_disk = false;
    config.stress_gpu = false;
    config.duration_minutes = 10;
    worker.setConfig(config);

    const auto result = worker.runExecute();
    QVERIFY(!result.has_value());
    QCOMPARE(static_cast<int>(result.error()),
             static_cast<int>(sak::error_code::invalid_configuration));
}

// duration_minutes <= 0 exits the monitor loop immediately (no work) yet passes.
// execute() must reject it with invalid_argument.
void TestStressTestWorker::execute_nonPositiveDuration_failsClosed() {
    StressExecProbe worker;
    StressTestConfig config;
    config.stress_cpu = true;
    config.duration_minutes = 0;
    worker.setConfig(config);

    const auto result = worker.runExecute();
    QVERIFY(!result.has_value());
    QCOMPARE(static_cast<int>(result.error()), static_cast<int>(sak::error_code::invalid_argument));
}

// An absurd duration would overflow duration_minutes * kSecondsPerMinute (int).
// execute() must reject it rather than run with a wrapped monitor bound.
void TestStressTestWorker::execute_excessiveDuration_failsClosed() {
    StressExecProbe worker;
    StressTestConfig config;
    config.stress_cpu = true;
    config.duration_minutes = std::numeric_limits<int>::max();
    worker.setConfig(config);

    const auto result = worker.runExecute();
    QVERIFY(!result.has_value());
    QCOMPARE(static_cast<int>(result.error()), static_cast<int>(sak::error_code::invalid_argument));
}

// A negative/NaN/over-100 memory_usage_percent would corrupt the target-bytes cast.
// With memory stress requested, execute() must reject an invalid percentage.
void TestStressTestWorker::execute_invalidMemoryPercent_failsClosed() {
    StressExecProbe worker;
    StressTestConfig config;
    config.stress_cpu = false;
    config.stress_memory = true;
    config.duration_minutes = 10;
    config.memory_usage_percent = std::nan("");
    worker.setConfig(config);

    const auto nan_result = worker.runExecute();
    QVERIFY(!nan_result.has_value());
    QCOMPARE(static_cast<int>(nan_result.error()),
             static_cast<int>(sak::error_code::invalid_argument));

    config.memory_usage_percent = -5.0;
    worker.setConfig(config);
    const auto neg_result = worker.runExecute();
    QVERIFY(!neg_result.has_value());
    QCOMPARE(static_cast<int>(neg_result.error()),
             static_cast<int>(sak::error_code::invalid_argument));

    config.memory_usage_percent = 150.0;
    worker.setConfig(config);
    const auto over_result = worker.runExecute();
    QVERIFY(!over_result.has_value());
    QCOMPARE(static_cast<int>(over_result.error()),
             static_cast<int>(sak::error_code::invalid_argument));

    // The remaining two validateStressConfig() guards are reached by NO case in this file,
    // so deleting either one stays green. Reach them here (duration is 1 minute, the smallest
    // value the duration guard accepts, so a regression fails fast instead of burning a full run).
    // (a) thermal limit: a NaN / +Inf / <= 0 limit makes the "temp >= thermal_limit_celsius"
    //     abort comparison never fire, silently disabling thermal protection.
    StressExecProbe thermal_probe;
    StressTestConfig thermal_config;
    thermal_config.stress_cpu = true;
    thermal_config.stress_memory = false;
    thermal_config.duration_minutes = 1;
    for (const double bad_limit :
         {std::nan(""), std::numeric_limits<double>::infinity(), 0.0, -1.0}) {
        thermal_config.thermal_limit_celsius = bad_limit;
        thermal_probe.setConfig(thermal_config);
        const auto thermal_result = thermal_probe.runExecute();
        QVERIFY(!thermal_result.has_value());
        QCOMPARE(static_cast<int>(thermal_result.error()),
                 static_cast<int>(sak::error_code::invalid_argument));
    }

    // (b) disk target: an empty/whitespace/relative disk_test_drive resolves against the
    //     process working directory (a guessed target), so it must be refused, not guessed.
    //     The config names no drive of its own either (it defaulted to a fixed C:\).
    QVERIFY(StressTestConfig{}.disk_test_drive.isEmpty());
    StressExecProbe disk_probe;
    StressTestConfig disk_config;
    disk_config.stress_cpu = false;
    disk_config.stress_memory = false;
    disk_config.stress_disk = true;
    disk_config.duration_minutes = 1;
    for (const QString& bad_drive :
         {QString(), QStringLiteral("   "), QStringLiteral("relative_dir")}) {
        disk_config.disk_test_drive = bad_drive;
        disk_probe.setConfig(disk_config);
        const auto disk_result = disk_probe.runExecute();
        QVERIFY(!disk_result.has_value());
        QCOMPARE(static_cast<int>(disk_result.error()),
                 static_cast<int>(sak::error_code::invalid_argument));
    }
}

// Writing to the root of the Windows drive needs an administrator, so a run on that drive uses the
// temp folder. Nothing is written, and the file deletes itself.
void TestStressTestWorker::aSystemDriveRunWritesToTheTempFolder() {
    const QString temp = QDir::tempPath();
    const QString path =
        sak::StressTestWorker::stressFilePathForTesting(temp.left(2) + QStringLiteral("\\"));

    QVERIFY(!path.isEmpty());
    // GetFinalPathNameByHandle names it with the \\?\ prefix and the canonical folder.
    const QString folder = QFileInfo(path.mid(4)).absolutePath();
    QCOMPARE(QFileInfo(folder).canonicalFilePath().toLower(),
             QFileInfo(temp).canonicalFilePath().toLower());
}

namespace {
// Four 8 MiB chunks: big enough that a pass has to stop part way, small enough for any machine.
constexpr size_t kChunkWords = (8ULL * 1024 * 1024) / sizeof(uint64_t);
constexpr size_t kPassWords = 4 * kChunkWords;
}  // namespace

// The run's end (or Stop) is asked about before every chunk, so a pass ends within one chunk
// instead of finishing the whole buffer first.
void TestStressTestWorker::memoryPassStopsWithinOneChunk() {
    std::vector<uint64_t> buffer(kPassWords, 0);
    int asked = 0;
    const auto stop_after_first_chunk = [&asked]() {
        ++asked;
        return asked > 1;
    };
    const auto outcome = StressTestWorker::memoryPatternPass(
        buffer.data(), buffer.size(), 1, stop_after_first_chunk);
    QVERIFY(!outcome.completed);
    QCOMPARE(outcome.words_written, kChunkWords);
    QCOMPARE(outcome.words_checked, size_t{0});
    QCOMPARE(asked, 2);
}

// The check half still compares every word: one word changed between writing and checking is
// one error, and a pass that was not stopped says it completed.
void TestStressTestWorker::memoryPassCountsAMismatch() {
    std::vector<uint64_t> buffer(kPassWords, 0);
    int asked = 0;
    const auto corrupt_once_written = [&asked, &buffer]() {
        ++asked;
        if (asked == 5) {  // four fill chunks, then the first check chunk
            buffer[kChunkWords + 3] ^= 1ULL;
        }
        return false;
    };
    const auto outcome =
        StressTestWorker::memoryPatternPass(buffer.data(), buffer.size(), 7, corrupt_once_written);
    QVERIFY(outcome.completed);
    QCOMPARE(outcome.words_written, kPassWords);
    QCOMPARE(outcome.words_checked, kPassWords);
    QCOMPARE(outcome.errors, size_t{1});
}

void TestStressTestWorker::stressThreadsRunAtIdlePriority() {
    int priority = THREAD_PRIORITY_ERROR_RETURN;
    BOOL boost_disabled = FALSE;
    std::thread child([&priority, &boost_disabled]() {
        StressTestWorker::runAtStressPriority([&priority, &boost_disabled]() {
            priority = GetThreadPriority(GetCurrentThread());
            (void)GetThreadPriorityBoost(GetCurrentThread(), &boost_disabled);
        });
    });
    child.join();
    QCOMPARE(priority, THREAD_PRIORITY_IDLE);
    QVERIFY2(boost_disabled != FALSE, "Windows must not boost a stress thread");
}

// testpc1: below-normal stress threads, boosted while the app had the foreground, ran above every
// below-normal process, and a UI Automation client and the app's own PowerShell waited 20 to 35 s
// for the CPU. Here a thread one step below normal (where a below-normal process's threads run)
// stands for them. With both of the test's cores held by the stress, it still gets its work done
// at once. "At once" is measured against the same work at the same priority on the same cores
// just before the stress starts, so other programs on a busy test PC slow both alike (T2 r5: 150
// ms of work took 6.4 s on testpc2 with other lanes building); a boosted stress starves the thread
// for the whole run instead, and the run outlasts any bound the baseline gives.
void TestStressTestWorker::aBelowNormalThreadKeepsRunningWhileTheStressRuns() {
    const sak::test::TwoCoreAffinity two_cores;
    // About 150 ms of work on this machine, measured before the stress starts: several of
    // Windows' time slices, so the work cannot finish inside the one it starts with.
    const auto spin = [](std::uint64_t rounds) {
        volatile std::uint64_t sink = 0;
        for (std::uint64_t i = 0; i < rounds; ++i) {
            sink = sink + i;
        }
    };
    std::uint64_t rounds = 1'000'000;
    for (;;) {
        QElapsedTimer calibrate;
        calibrate.start();
        spin(rounds);
        if (calibrate.elapsed() >= 150 || rounds > (std::uint64_t{1} << 40)) {
            break;
        }
        rounds *= 2;
    }
    const auto below_normal_ms = [&spin, rounds]() {
        qint64 took_ms = -1;
        std::thread below_normal([&spin, rounds, &took_ms]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
            Sleep(20);  // give up the slice it started with: from here it runs at its own priority
            QElapsedTimer took;
            took.start();
            spin(rounds);
            took_ms = took.elapsed();
        });
        below_normal.join();
        return took_ms;
    };
    const qint64 bound_ms = 1500 + (3 * below_normal_ms());
    // At least four bounds long, so a starved thread always overruns the bound, however busy the
    // machine; a healthy run ends as soon as the measurement does (the guard below stops it).
    const qint64 run_ms = (4 * bound_ms > 60'000) ? 4 * bound_ms : qint64{60'000};

    StressTestWorker worker;
    worker.setConfig(cpuOnlyConfig(static_cast<int>(std::thread::hardware_concurrency()) + 1));
    std::atomic<bool> reader_started{false};
    const auto note_reader_started = [&reader_started](const std::function<bool()>&) {
        reader_started.store(true);
        return -1.0;
    };
    std::thread run([&worker, &note_reader_started, run_ms]() {
        (void)worker.executeForTesting(std::chrono::milliseconds(run_ms), note_reader_started);
    });
    const auto end_run = qScopeGuard([&worker, &run]() {
        worker.requestStop();
        run.join();
    });
    QTRY_VERIFY_WITH_TIMEOUT(reader_started.load(), kReaderStartWaitMs);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    const qint64 took_ms = below_normal_ms();
    QVERIFY2(took_ms >= 0 && took_ms < bound_ms,
             qPrintable(
                 QStringLiteral("150 ms of below-normal work took %1 ms while the stress ran "
                                "(the bound from the same work just before: %2 ms)")
                     .arg(took_ms)
                     .arg(bound_ms)));
}

// A process started while the stress runs comes back at once. The run starts one spinning thread
// more than the machine has logical CPUs, as the default run's CPU and memory components do; held
// to two cores, that loads two cores, and the thread pool still sees every one of them busy.
void TestStressTestWorker::aProcessReturnsWhileTheStressRuns() {
    const sak::test::TwoCoreAffinity two_cores;
    StressTestWorker worker;
    worker.setConfig(cpuOnlyConfig(static_cast<int>(std::thread::hardware_concurrency()) + 1));

    // The temperature reader starts after every stress thread, so its first read says they all
    // run.
    std::atomic<bool> reader_started{false};
    const auto note_reader_started = [&reader_started](const std::function<bool()>&) {
        reader_started.store(true);
        return -1.0;
    };
    std::thread run([&worker, &note_reader_started]() {
        (void)worker.executeForTesting(std::chrono::seconds(4), note_reader_started);
    });
    const auto end_run = qScopeGuard([&worker, &run]() {
        worker.requestStop();
        run.join();
    });
    QTRY_VERIFY_WITH_TIMEOUT(reader_started.load(), kReaderStartWaitMs);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    QElapsedTimer took;
    took.start();
    const ProcessResult result =
        runProcess(system32Path(QStringLiteral("cmd.exe")),
                   {QStringLiteral("/c"), QStringLiteral("echo"), QStringLiteral("ready")},
                   10'000);
    const qint64 took_ms = took.elapsed();

    QVERIFY2(result.succeeded(), qPrintable(result.std_err));
    QCOMPARE(result.std_out.trimmed(), QStringLiteral("ready"));
    QVERIFY2(took_ms < 2000,
             qPrintable(QStringLiteral("a process took %1 ms while the stress ran").arg(took_ms)));
}

// The run's clock never waits for the temperature read: a run of N ends within moments of N
// however long the read takes.
void TestStressTestWorker::aRunEndsOnTimeWhileTheTemperatureReadHangs() {
    const sak::test::TwoCoreAffinity two_cores;
    StressTestWorker worker;
    worker.setConfig(cpuOnlyConfig(1));

    constexpr qint64 kRunMs = 6000;  // past the first status update at 5 s
    constexpr qint64 kMsPerSecond = 1000;
    QElapsedTimer wall;
    wall.start();
    const auto status = worker.executeForTesting(std::chrono::milliseconds(kRunMs),
                                                 hangingTemperatureRead);
    const qint64 took_ms = wall.elapsed();

    QVERIFY(status.has_value());
    // Waiting for the read would take its whole minute; a loaded PC adds seconds, not that.
    QVERIFY2(took_ms >= kRunMs && took_ms < kRunMs + 10'000,
             qPrintable(QStringLiteral("a %1 ms run ended after %2 ms").arg(kRunMs).arg(took_ms)));
    // The duration is the run's own clock in whole seconds: at least the run's length, and no more
    // than this test's clock around it (on a loaded PC the run ends 6.x s in, and says 6 or 7).
    const int duration = worker.result().duration_seconds;
    QVERIFY2(duration >= kRunMs / kMsPerSecond && duration <= took_ms / kMsPerSecond,
             qPrintable(QStringLiteral("a run of %1 ms that took %2 ms says %3 s")
                            .arg(kRunMs)
                            .arg(took_ms)
                            .arg(duration)));
    QVERIFY(worker.result().abort_reason.isEmpty());
    QVERIFY(worker.result().passed);
}

// Stop ends a run within moments, even while the temperature read hangs and the PC is busy. The
// stress threads run at idle priority, so anything above it on their cores left them no time to
// see the stop until Windows' starvation boost reached them: T2 on GitHub's runner, 2026-11-28,
// Stop at 1000 ms ended the run at 3051 ms, and with four busy processes beside it a stop took 4
// to 5 s. Here the load is two threads per core one step below normal (where a below-normal
// process's threads run): with two per core one is always ready, so an idle thread gets nothing
// (one per core still let it run now and then, on a workstation, 2026-11-28).
void TestStressTestWorker::stopEndsARunWithinAFewSeconds() {
    const sak::test::TwoCoreAffinity two_cores;
    StressTestWorker worker;
    worker.setConfig(cpuOnlyConfig(1));

    static constexpr int kStopAfterMs = 1000;
    // The load holds both of the test's cores until the run returns, or for this long, so a run
    // that waits for a starved thread still ends, and shows.
    static constexpr qint64 kLoadCapMs = 10'000;
    static constexpr int kLoadThreads = 4;  // two for each of the test's two cores
    std::atomic<bool> run_returned{false};
    std::vector<std::jthread> load;
    // Declared after `load`, so a failed check that leaves early ends the load before its join.
    const auto end_load = qScopeGuard([&run_returned]() { run_returned.store(true); });
    for (int i = 0; i < kLoadThreads; ++i) {
        load.emplace_back([&run_returned]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            QElapsedTimer held;
            held.start();
            volatile std::uint64_t sink = 0;
            while (!run_returned.load() && held.elapsed() < kLoadCapMs) {
                sink = sink + 1;
            }
        });
    }
    std::thread stopper([&worker]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(kStopAfterMs));
        worker.requestStop();
    });
    QElapsedTimer wall;
    wall.start();
    const auto status = worker.executeForTesting(std::chrono::minutes(1), hangingTemperatureRead);
    const qint64 took_ms = wall.elapsed();
    run_returned.store(true);
    stopper.join();
    qInfo("Stop at %d ms ended the run at %lld ms", kStopAfterMs, static_cast<long long>(took_ms));

    QVERIFY(status.has_value());
    QVERIFY2(
        took_ms < kStopAfterMs + 2000,
        qPrintable(
            QStringLiteral("Stop at %1 ms ended the run at %2 ms").arg(kStopAfterMs).arg(took_ms)));
    QCOMPARE(worker.result().abort_reason, QStringLiteral("Cancelled by user"));
    QVERIFY(!worker.result().passed);
}

QTEST_MAIN(TestStressTestWorker)
#include "test_stress_test_worker.moc"
