// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_process_runner.cpp
/// @brief Unit tests for process execution utilities

#include "sak/app_paths.h"
#include "sak/contained_process_quarantine.h"
#include "sak/process_runner.h"
#include "sak/process_runner_containment.h"
#include "sak/windows_process_job.h"

#include "../support/ai_mcp_native_fixture.h"
#include "../support/test_hardware_guard.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <QUrl>

#include <atomic>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

class ProcessRunnerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void readablePowerShellErrorKeepsOnlyTheMessage();
    void readablePowerShellErrorDropsTheActivityIdAndTheWrapper();
    void elevatedChildStartsInSystem32WithoutCurrentDirectorySearch();
    // runProcess
    void runProcess_echoCommand();
    void runProcess_exitCode();
    void runProcess_stderrCapture();
    void runProcess_nonExistentProgram();
    void runProcess_timeout();
    void runProcess_timeoutKillsChildTree();
    void runProcess_primaryExitWithLiveDescendantFailsAndCleansJob();
    void onlyConsoleHostsRemain_judgesTheProgramAlone();
    void runProcess_startedCallbackExceptionStillCleansJob();
    void runProcess_outputCallbackExceptionStillCleansJob();
    void runProcess_cancellation();
    void runProcess_cancellationKillsChild();
    void unprovedCleanupIsReportedAndRetained();
    void waitForJobEmpty_letsTheRelaunchedChildFinish();
    void waitForJobEmpty_reportsAndStopsAFamilyThatOutlivesTheWait();
    void waitForJobEmpty_cancelStopsTheFamily();
    void installersAndUninstallersWaitForTheirFamily();

    // runPowerShell
    void runPowerShell_simpleScript();
    void runPowerShell_withNoProfile();
    void runPowerShell_scriptError();
    void powerShellInvocation_longScriptReadsItselfFromStandardInput();
    void runProcessStreaming_standardInputReachesTheChild();
    void runProcessStreaming_workingDirectoryIsTheOneAskedFor();
    void runProcess_childStartsInTheChildWorkingDirectoryNotOurs();
    void detachedLaunches_childStartsInTheChildWorkingDirectoryNotOurs();
    void openLocalPathInShell_childStartsInTheChildWorkingDirectoryNotOurs();
    void detachedAndShellLaunches_refuseWhatTheyCannotPlace();
    void guiLaunches_goThroughTheChildWorkingDirectoryHelpers_data();
    void guiLaunches_goThroughTheChildWorkingDirectoryHelpers();
    void openWebUrlInShell_refusesAnythingButAWebAddress_data();
    void openWebUrlInShell_refusesAnythingButAWebAddress();
    void openWebUrlInShell_opensTheAddressInTheChildWorkingDirectory();
    void openMailtoInShell_refusesAnythingButAMailAddress_data();
    void openMailtoInShell_refusesAnythingButAMailAddress();
    void openMailtoInShell_opensTheAddressInTheChildWorkingDirectory();
    void webLinks_goThroughTheChildWorkingDirectoryHelper_data();
    void webLinks_goThroughTheChildWorkingDirectoryHelper();
    void opensForTheUser_elevatedGoThroughTheDesktopShellOrNowhere();
    void openInExplorer_followsTheSameRule();
    void openProgramForTheUser_followsTheSameRule();
    void openWebUrlInShell_anExactAddressReachesBothRoutesUnchanged();
    void runPowerShell_longScriptRunsAndKeepsItsExitCode();
    void runPowerShell_childBuildsItsOwnModulePath();
    void runPowerShell_childTempIsTheRunFolder();
    void stoppedPowerShellFamilyTempIsTheRunFolder();

    // B5-07: bounded output accumulation
    void appendCappedOutput_boundsAccumulation();

    // B5-05: strict success (cancellation counts as failure)
    void completedSuccessfully_strictOutcome();

    // CODEX_REVIEW_4 H14: System32 qualification of system executables
    void system32Path_qualifiesUnderSystem32();

    // R5-P7-22: the shared PowerShell resolver every privileged caller must use
    void systemPowerShellPath_resolvesAbsoluteInterpreter();

    // R5-G14-17: shared process fault-injection seam
    void processFaultInjector_substitutesResultForEveryLauncher();
    void processFaultInjector_scopeRestoresRealLaunch();
    void detachedToolLaunchersConsultFaultInjector();
    void guiDetachedLaunchFailuresAreGuarded();
    void guiTerminalLaunch_hasNoUserWritableFallback();
    void guiTerminalLaunch_failureIsSurfaced();
};

namespace {
using Generation = sak::testfixtures::mcp::ProcessGeneration;

// A family the Job stops lives this long on its own, and its end is waited for this long: far
// longer than a loaded PC needs to end a stopped process (5 s was not, on testpc2), and still
// shorter than the family's own life, so an exit inside the wait is the Job's doing (its exit
// code says so too).
constexpr int kStoppedFamilySeconds = 120;
constexpr DWORD kStoppedFamilyExitWaitMs = 60'000;

// runProcess_timeoutKillsChildTree: the run's timeout, long enough for PowerShell's cold start
// and Start-Process on a loaded runner (over 15 s once), and the life of the parent and its
// child, which outlive that timeout so the timeout is what ends the run.
constexpr int kTimeoutAfterChildStartsMs = 45'000;
constexpr int kOutlivesTheTimeoutSeconds = 180;

// The bound on a short command that must FINISH (cmd's echo, a one-line PowerShell script). The
// runner returns as soon as it exits, so the bound costs a passing run nothing; 10 s was not
// enough for a Windows PowerShell cold start on a loaded test PC (T2 r4: exit -1, "did not finish
// before cleanup deadline"). Tests whose timeout must FIRE keep their own short bound.
constexpr int kFinishesWithinMs = 120'000;

QString readRepoSource(const QString& relative_path) {
    const QDir repo_root(QStringLiteral(SAK_REPO_ROOT));
    QFile file(repo_root.filePath(relative_path));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

QString sleepingChildScript(const QString& parent_tail, int child_seconds = 30) {
    return QStringLiteral(
               "$child = Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') "
               "-WindowStyle Hidden -ArgumentList @('-NoProfile','-NonInteractive',"
               "'-Command','Start-Sleep -Seconds %2') -PassThru; "
               "Write-Output ('CHILD_PID=' + $child.Id); %1")
        .arg(parent_tail)
        .arg(child_seconds);
}

void captureChildGeneration(const QString& chunk,
                            bool is_stderr,
                            QString* transcript,
                            std::optional<Generation>* generation,
                            QString* error);

/// A program that starts a child which outlives it by @p child_seconds, then exits 0 at once --
/// the shape of an NSIS uninstaller relaunching itself from %TEMP%.
sak::ProcessStreamingRequest relaunchingProgram(int child_seconds,
                                                QString* transcript,
                                                std::optional<Generation>* child,
                                                QString* error) {
    sak::ProcessStreamingRequest request;
    request.program = sak::systemPowerShellPath();
    request.args = {QStringLiteral("-NoProfile"),
                    QStringLiteral("-NonInteractive"),
                    QStringLiteral("-Command"),
                    sleepingChildScript(QStringLiteral("exit 0"), child_seconds)};
    request.timeout_ms = 60'000;
    request.on_output = [transcript, child, error](const QString& chunk, bool is_stderr) {
        captureChildGeneration(chunk, is_stderr, transcript, child, error);
    };
    return request;
}

void captureChildGeneration(const QString& chunk,
                            bool is_stderr,
                            QString* transcript,
                            std::optional<Generation>* generation,
                            QString* error) {
    if (is_stderr || generation->has_value()) {
        return;
    }
    *transcript += chunk;
    const auto match = QRegularExpression(QStringLiteral("CHILD_PID=(\\d+)")).match(*transcript);
    if (!match.hasMatch()) {
        return;
    }
    auto observed = Generation::observe(match.captured(1).toLongLong());
    if (observed) {
        generation->emplace(std::move(*observed));
    } else {
        *error = observed.error();
    }
}

// Windows PowerShell writes a probe of its own (__PSScriptPolicyTest_*) to its TEMP each time it
// starts and deletes it again, so one stopped in between leaves it behind (2026-12-07: a T2 run's
// census found one in this test's TEMP). In the product that lands in the run folder, which goes
// at exit. A test that stops a Windows PowerShell family does the same while a StoppedFamilyTemp
// lives: establishSessionTempDirectory points this process's TMP and TEMP at a run folder,
// forceRunTemp hands it to every Windows PowerShell child, and the family inherits it. finish()
// removes the folder. The run folder is not under the temp census's root, so finish() checks for
// itself that the folder is gone and that the TEMP the test was given gained nothing.
constexpr auto kStoppedFamilyMarker = "sak-stopped-family.txt";

// stoppedPowerShellFamilyTempIsTheRunFolder: how long the parent waits for its child's marker
// (two Windows PowerShell cold starts on a loaded runner), and the run's own bound above that.
constexpr int kMarkerWaitSeconds = 90;
constexpr int kMarkedFamilyTimeoutMs = 150'000;

QStringList entriesOf(const QString& folder) {
    return QDir(folder).entryList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
}

class StoppedFamilyTemp {
public:
    StoppedFamilyTemp()
        : m_tmp_set(qEnvironmentVariableIsSet("TMP"))
        , m_temp_set(qEnvironmentVariableIsSet("TEMP"))
        , m_saved_tmp(qgetenv("TMP"))
        , m_saved_temp(qgetenv("TEMP"))
        , m_given(QString::fromLocal8Bit(m_saved_temp)) {
        if (m_given.isEmpty()) {
            m_error = QStringLiteral("TEMP is not set, so there is no given TEMP to keep clean");
            return;
        }
        m_given_before = entriesOf(m_given);
        auto run = sak::app_paths::establishSessionTempDirectory();
        if (!run) {
            m_error = QStringLiteral("Could not make a run folder: %1").arg(run.error());
            return;
        }
        m_run = *run;
    }

    // An early return (its failure already recorded) leaves nothing either: the run folder goes,
    // TMP and TEMP are put back, and the test's own marker leaves the given TEMP by its exact name.
    // Never a wildcard and never PowerShell's probe: anything else stays for the census to name.
    ~StoppedFamilyTemp() {
        sak::app_paths::removeSessionTempDirectory();
        restoreTemp();
        if (!m_given.isEmpty()) {
            (void)QFile::remove(QDir(m_given).filePath(QString::fromLatin1(kStoppedFamilyMarker)));
        }
    }

    StoppedFamilyTemp(const StoppedFamilyTemp&) = delete;
    StoppedFamilyTemp& operator=(const StoppedFamilyTemp&) = delete;
    StoppedFamilyTemp(StoppedFamilyTemp&&) = delete;
    StoppedFamilyTemp& operator=(StoppedFamilyTemp&&) = delete;

    [[nodiscard]] const QString& error() const { return m_error; }
    [[nodiscard]] const QString& runFolder() const { return m_run; }
    [[nodiscard]] const QString& givenTemp() const { return m_given; }

    /// Remove the run folder and put TMP and TEMP back. Empty, or what was left and where.
    [[nodiscard]] QString finish() {
        sak::app_paths::removeSessionTempDirectory();
        restoreTemp();
        QStringList wrong;
        if (!m_run.isEmpty() && QFileInfo::exists(m_run)) {
            wrong << QStringLiteral("the run folder %1 is still there, holding: %2")
                         .arg(QDir::toNativeSeparators(m_run), entriesOf(m_run).join(u", "));
        }
        QStringList gained = entriesOf(m_given);
        for (const QString& before : m_given_before) {
            gained.removeAll(before);
        }
        if (!gained.isEmpty()) {
            wrong << QStringLiteral("the TEMP the test was given (%1) gained: %2")
                         .arg(QDir::toNativeSeparators(m_given), gained.join(u", "));
        }
        return wrong.join(QStringLiteral("; "));
    }

private:
    void restoreTemp() const {
        if (m_tmp_set) {
            qputenv("TMP", m_saved_tmp);
        } else {
            qunsetenv("TMP");
        }
        if (m_temp_set) {
            qputenv("TEMP", m_saved_temp);
        } else {
            qunsetenv("TEMP");
        }
    }

    bool m_tmp_set;
    bool m_temp_set;
    QByteArray m_saved_tmp;
    QByteArray m_saved_temp;
    QString m_given;
    QStringList m_given_before;
    QString m_run;
    QString m_error;
};

/// The family stoppedPowerShellFamilyTempIsTheRunFolder stops: the child writes the marker into
/// ITS $env:TEMP and sleeps; the parent waits until the marker shows in its own $env:TEMP, saying
/// so on a line of its own when it does not, and only then prints CHILD_PID and sleeps.
QString markedFamilyScript() {
    return QStringLiteral(
               "$marker = Join-Path $env:TEMP '%1'; "
               "$child = Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') "
               "-WindowStyle Hidden -ArgumentList @('-NoProfile','-NonInteractive',"
               "'-Command','New-Item -ItemType File -Path $env:TEMP\\%1 | Out-Null; "
               "Start-Sleep -Seconds %2') -PassThru; "
               "$deadline = (Get-Date).AddSeconds(%3); "
               "while (-not (Test-Path -LiteralPath $marker)) { "
               "if ((Get-Date) -gt $deadline) { "
               "Write-Output 'MARKER NOT WRITTEN: no %1 in TEMP within %3 s'; exit 3 }; "
               "Start-Sleep -Milliseconds 100 }; "
               "Write-Output ('CHILD_PID=' + $child.Id); Start-Sleep -Seconds %2")
        .arg(QString::fromLatin1(kStoppedFamilyMarker))
        .arg(kStoppedFamilySeconds)
        .arg(kMarkerWaitSeconds);
}
}  // namespace

// ============================================================================
// runProcess Tests
// ============================================================================

void ProcessRunnerTests::runProcess_echoCommand() {
    auto result = sak::runProcess("cmd.exe", {"/C", "echo Hello World"}, kFinishesWithinMs);

    QCOMPARE(result.exit_code, 0);
    QVERIFY(!result.timed_out);
    QVERIFY(!result.cancelled);
    QVERIFY(result.completedSuccessfully());
    QCOMPARE(result.std_out.trimmed(), QStringLiteral("Hello World"));
    // The stream split is real: appendOutput routes each drained chunk to exactly ONE buffer
    // (process_runner.cpp:58), so a child that wrote only to stdout leaves stderr EMPTY. A
    // mutant that mirrored chunks into both buffers passes every other assertion in this file
    // (runProcess_stderrCapture's child writes only to stderr), while ~20 callers that treat
    // any stderr text as a failure -- e.g. reset_network_action.cpp:68 -- would break.
    QVERIFY2(result.std_err.isEmpty(), qPrintable(result.std_err));
    // Nothing was dropped, so the truncation flag must stay clear (process_runner.cpp:59-61).
    QVERIFY(!result.output_truncated);
    QCOMPARE(result.std_out.trimmed(), QStringLiteral("Hello World"));
}

void ProcessRunnerTests::runProcess_exitCode() {
    auto result = sak::runProcess("cmd.exe", {"/C", "exit /b 42"}, kFinishesWithinMs);

    QCOMPARE(result.exit_code, 42);
    QVERIFY(!result.timed_out);
}

void ProcessRunnerTests::runProcess_stderrCapture() {
    auto result = sak::runProcess("cmd.exe", {"/C", "echo error message 1>&2"}, kFinishesWithinMs);

    // cmd writes only the echoed text to stderr; trimmed() strips the trailing space/CRLF.
    QCOMPARE(result.std_err.trimmed(), QStringLiteral("error message"));
}

void ProcessRunnerTests::runProcess_nonExistentProgram() {
    auto result = sak::runProcess("nonexistent_program_xyz_12345.exe", {}, 5000);

    // After BUG-13 fix: waitForStarted() detects launch failure immediately.
    // exit_code should be -1 and std_err should contain an error message.
    QCOMPARE(result.exit_code, -1);
    // Launch failure always begins with this fixed, locale-independent prefix (only the
    // trailing QProcess errorString() varies).
    QVERIFY2(result.std_err.startsWith(QStringLiteral("Failed to start process:")),
             qPrintable(result.std_err));
}

void ProcessRunnerTests::runProcess_timeout() {
    // Start a long-running process with a short timeout
    auto result = sak::runProcess("cmd.exe", {"/C", "ping -n 3 127.0.0.1"}, 1000);

    // The timeout arm (process_runner.cpp:143-148) must be distinguishable from the cancel arm
    // and from a normal finish: it sets timed_out and NOT cancelled, appends the timeout marker
    // to stderr, and returns on the early path that never overwrites the fail-closed -1.
    QVERIFY(result.timed_out);
    QVERIFY(!result.cancelled);
    QCOMPARE(result.exit_code, -1);
    QVERIFY2(result.std_err.contains(QStringLiteral("Process timed out")),
             qPrintable(result.std_err));
    QVERIFY(!result.completedSuccessfully());
}

void ProcessRunnerTests::runProcess_timeoutKillsChildTree() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    const QString powershell = sak::systemPowerShellPath();
    QVERIFY(!powershell.isEmpty());
    QString observed_output;
    QString observation_error;
    std::optional<Generation> child_generation;
    sak::ProcessStreamingRequest request;
    request.program = powershell;
    request.args = {QStringLiteral("-NoProfile"),
                    QStringLiteral("-NonInteractive"),
                    QStringLiteral("-Command"),
                    sleepingChildScript(
                        QStringLiteral("Start-Sleep -Seconds %1").arg(kOutlivesTheTimeoutSeconds),
                        kOutlivesTheTimeoutSeconds)};
    // The timeout must fire after the child exists. Windows PowerShell's cold start plus
    // Start-Process took longer than 5 s on a loaded CI runner (b3c439f3, shard 0), and once
    // longer than 15 s (2026-11-30), so the run timed out before CHILD_PID was printed and there
    // was no tree to prove killed. The run's own timeout is what this test proves, so it cannot
    // wait on the child; it has load room instead, and the parent and child outlive it.
    request.timeout_ms = kTimeoutAfterChildStartsMs;
    request.on_output = [&](const QString& chunk, bool is_stderr) {
        captureChildGeneration(
            chunk, is_stderr, &observed_output, &child_generation, &observation_error);
    };

    const auto result = sak::runProcessStreaming(request);
    QVERIFY(result.timed_out);
    QVERIFY(!result.cancelled);
    QCOMPARE(result.exit_code, -1);
    QVERIFY2(child_generation.has_value(),
             qPrintable(observation_error.isEmpty() ? observed_output : observation_error));
    const auto stopped = child_generation->waitForExit();
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

void ProcessRunnerTests::runProcess_primaryExitWithLiveDescendantFailsAndCleansJob() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    const QString powershell = sak::systemPowerShellPath();
    QVERIFY(!powershell.isEmpty());
    const QString script = sleepingChildScript(QStringLiteral("Start-Sleep -Milliseconds 300"));
    QString observed_output;
    QString observation_error;
    std::optional<Generation> child_generation;
    bool started = false;
    sak::ProcessStreamingRequest request;
    request.program = powershell;
    request.args = {QStringLiteral("-NoProfile"),
                    QStringLiteral("-NonInteractive"),
                    QStringLiteral("-Command"),
                    script};
    request.timeout_ms = 10'000;
    request.on_started = [&started](qint64 pid) {
        started = pid > 0;
    };
    request.on_output = [&](const QString& chunk, bool is_stderr) {
        captureChildGeneration(
            chunk, is_stderr, &observed_output, &child_generation, &observation_error);
    };

    const auto result = sak::runProcessStreaming(request);
    QVERIFY(started);
    QVERIFY2(child_generation.has_value(),
             qPrintable(observation_error.isEmpty() ? observed_output : observation_error));
    QVERIFY(!result.cancelled);
    QVERIFY(!result.timed_out);
    QCOMPARE(result.exit_code, -1);
    QVERIFY2(result.std_err.contains(QStringLiteral("Contained process descendants remained")),
             qPrintable(result.std_err));
    QVERIFY(!result.completedSuccessfully());
    const auto stopped = child_generation->waitForExit();
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

// A console program QProcess starts from the GUI gets a conhost.exe of its own in its Job, and on a
// loaded PC that host can outlive the 1 s grace. It does none of the program's work: a family with
// nothing else left is not one whose descendants remained (review 3: a restore's netsh failed that
// way, though the adapter ended as it was asked to be). Anything else left still is.
void ProcessRunnerTests::onlyConsoleHostsRemain_judgesTheProgramAlone() {
    const QString console_host = sak::system32Path(QStringLiteral("conhost.exe"));
    QVERIFY(!console_host.isEmpty());
    const QString native = QDir::toNativeSeparators(console_host);
    QVERIFY(sak::onlyConsoleHostsRemain({native}));
    QVERIFY(sak::onlyConsoleHostsRemain({native.toUpper(), console_host}));
    QVERIFY(!sak::onlyConsoleHostsRemain({}));
    QVERIFY(!sak::onlyConsoleHostsRemain({native, sak::systemPowerShellPath()}));
    QVERIFY(!sak::onlyConsoleHostsRemain({QStringLiteral("C:/Temp/conhost.exe")}));
    QVERIFY(!sak::onlyConsoleHostsRemain({native, QString()}));
}

// An NSIS uninstaller copies itself to %TEMP%, relaunches and exits at once; the run used to stop
// that relaunched child about 1 s later and report the uninstall failed. Under WaitForJobEmpty
// the child finishes its work and the run reports the program's own exit code.
void ProcessRunnerTests::waitForJobEmpty_letsTheRelaunchedChildFinish() {
    QString transcript;
    QString error;
    std::optional<Generation> child;
    auto request = relaunchingProgram(3, &transcript, &child, &error);
    request.options = {.child_policy = sak::ChildProcessPolicy::WaitForJobEmpty,
                       .job_wait_ms = 60'000};

    const auto result = sak::runProcessStreaming(request);
    QVERIFY2(child.has_value(), qPrintable(error.isEmpty() ? transcript : error));
    QVERIFY2(result.completedSuccessfully(), qPrintable(result.std_err));
    QVERIFY(!result.descendants_stopped);
    QCOMPARE(result.exit_code, 0);
    const auto exited = child->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(exited)));
    QCOMPARE(*exited, 0);  // it finished on its own, it was not stopped by the Job
}

// The wait is bounded, and running out of it is said out loud: the family is stopped (nothing
// outlives the Job) and descendants_stopped plus std_err report it, with the root's exit code.
void ProcessRunnerTests::waitForJobEmpty_reportsAndStopsAFamilyThatOutlivesTheWait() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    QString transcript;
    QString error;
    std::optional<Generation> child;
    auto request = relaunchingProgram(kStoppedFamilySeconds, &transcript, &child, &error);
    request.options = {.child_policy = sak::ChildProcessPolicy::WaitForJobEmpty,
                       .job_wait_ms = 2000};

    const auto result = sak::runProcessStreaming(request);
    QVERIFY2(child.has_value(), qPrintable(error.isEmpty() ? transcript : error));
    QVERIFY(result.descendants_stopped);
    QVERIFY(!result.cancelled);
    QCOMPARE(result.exit_code, 0);
    QVERIFY2(result.std_err.contains(QStringLiteral("still running")), qPrintable(result.std_err));
    const auto stopped = child->waitForExit(kStoppedFamilyExitWaitMs);
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

void ProcessRunnerTests::waitForJobEmpty_cancelStopsTheFamily() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    QString transcript;
    QString error;
    std::optional<Generation> child;
    auto request = relaunchingProgram(kStoppedFamilySeconds, &transcript, &child, &error);
    request.options = {.child_policy = sak::ChildProcessPolicy::WaitForJobEmpty,
                       .job_wait_ms = 120'000};
    QElapsedTimer clock;
    clock.start();
    // Cancel a couple of seconds in: by then the program has exited and the run is waiting on
    // the family.
    request.should_cancel = [&clock, &child]() {
        return child.has_value() && clock.elapsed() > 4000;
    };

    const auto result = sak::runProcessStreaming(request);
    QVERIFY2(child.has_value(), qPrintable(error.isEmpty() ? transcript : error));
    QVERIFY(result.cancelled);
    QVERIFY(!result.descendants_stopped);
    QVERIFY(!result.completedSuccessfully());
    QVERIFY2(clock.elapsed() < 60'000, "cancel must cut the family wait short");
    const auto stopped = child->waitForExit(kStoppedFamilyExitWaitMs);
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

void ProcessRunnerTests::runProcess_startedCallbackExceptionStillCleansJob() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    const QString powershell = sak::systemPowerShellPath();
    QVERIFY(!powershell.isEmpty());
    std::optional<Generation> primary_generation;
    QString observation_error;
    sak::ProcessStreamingRequest request;
    request.program = powershell;
    request.args = {QStringLiteral("-NoProfile"),
                    QStringLiteral("-NonInteractive"),
                    QStringLiteral("-Command"),
                    QStringLiteral("Start-Sleep -Seconds 30")};
    request.timeout_ms = 10'000;
    request.on_started = [&](qint64 pid) {
        auto observed = Generation::observe(pid);
        if (!observed) {
            observation_error = observed.error();
            return;
        }
        primary_generation.emplace(std::move(*observed));
        throw std::runtime_error("owned start callback failure");
    };

    const auto result = sak::runProcessStreaming(request);
    QVERIFY2(primary_generation.has_value(), qPrintable(observation_error));
    QCOMPARE(result.exit_code, -1);
    QVERIFY2(result.std_err.contains(
                 QStringLiteral("Process callback failed: owned start callback failure")),
             qPrintable(result.std_err));
    const auto stopped = primary_generation->waitForExit();
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

void ProcessRunnerTests::runProcess_outputCallbackExceptionStillCleansJob() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    const QString powershell = sak::systemPowerShellPath();
    QVERIFY(!powershell.isEmpty());
    QString observed_output;
    QString observation_error;
    std::optional<Generation> child_generation;
    sak::ProcessStreamingRequest request;
    request.program = powershell;
    request.args = {QStringLiteral("-NoProfile"),
                    QStringLiteral("-NonInteractive"),
                    QStringLiteral("-Command"),
                    sleepingChildScript(QStringLiteral("Start-Sleep -Seconds 30"))};
    request.timeout_ms = 10'000;
    request.on_output = [&](const QString& chunk, bool is_stderr) {
        captureChildGeneration(
            chunk, is_stderr, &observed_output, &child_generation, &observation_error);
        if (child_generation.has_value()) {
            throw std::runtime_error("owned callback failure");
        }
    };

    const auto result = sak::runProcessStreaming(request);
    QVERIFY2(child_generation.has_value(),
             qPrintable(observation_error.isEmpty() ? observed_output : observation_error));
    QVERIFY(!result.cancelled);
    QVERIFY(!result.timed_out);
    QCOMPARE(result.exit_code, -1);
    QVERIFY2(result.std_err.contains(
                 QStringLiteral("Process callback failed: owned callback failure")),
             qPrintable(result.std_err));
    const auto stopped = child_generation->waitForExit();
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

void ProcessRunnerTests::runProcess_cancellation() {
    bool shouldCancel = true;
    auto result = sak::runProcess("cmd.exe",
                                  {"/C", "ping -n 3 127.0.0.1"},
                                  10'000,
                                  [&shouldCancel]() -> bool { return shouldCancel; });

    // A cancel already set BEFORE the launch must make runProcessInternal refuse to START the
    // child at all (process_runner.cpp:171-174), not kill it after the fact -- so it returns
    // the fail-closed -1 with nothing ever captured.
    QVERIFY(result.cancelled);
    QVERIFY(!result.timed_out);
    QCOMPARE(result.exit_code, -1);
    QVERIFY(!result.completedSuccessfully());
    QVERIFY2(result.std_out.isEmpty(), qPrintable(result.std_out));
    QVERIFY2(result.std_err.isEmpty(), qPrintable(result.std_err));

    // ...and prove it through the one channel that fires for every process that REALLY
    // launches (process_runner.cpp:180-182): with the pre-launch guard deleted, the in-loop
    // cancel check sets the very same `cancelled` flag AFTER the child has already started.
    bool started = false;
    bool cancelAtOnce = true;
    sak::ProcessStreamingRequest request;
    request.program = QStringLiteral("cmd.exe");
    request.args = {QStringLiteral("/C"), QStringLiteral("ping -n 3 127.0.0.1")};
    request.timeout_ms = 10'000;
    request.should_cancel = [&cancelAtOnce]() -> bool {
        return cancelAtOnce;
    };
    request.on_started = [&started](qint64) {
        started = true;
    };

    const auto streamed = sak::runProcessStreaming(request);
    QVERIFY(streamed.cancelled);
    QVERIFY2(!started, "a request canceled before launch must never start the child process");
    QCOMPARE(streamed.exit_code, -1);

    QVERIFY(result.cancelled);
}

// Cancellation must return only after the held descendant generation is signaled.
// A PID string or an asynchronous taskkill dispatch is not cleanup proof.
void ProcessRunnerTests::runProcess_cancellationKillsChild() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    QElapsedTimer timer;
    timer.start();

    bool shouldCancel = false;
    bool started = false;
    QString observed_output;
    QString observation_error;
    std::optional<Generation> child_generation;
    sak::ProcessStreamingRequest request;
    request.program = sak::systemPowerShellPath();
    QVERIFY(!request.program.isEmpty());
    request.args = {QStringLiteral("-NoProfile"),
                    QStringLiteral("-NonInteractive"),
                    QStringLiteral("-Command"),
                    sleepingChildScript(QStringLiteral("Start-Sleep -Seconds 30"))};
    request.timeout_ms = 30'000;
    request.should_cancel = [&shouldCancel]() -> bool {
        return shouldCancel;
    };
    request.on_started = [&started](qint64 pid) {
        started = pid > 0;
    };
    request.on_output = [&](const QString& chunk, bool is_stderr) {
        captureChildGeneration(
            chunk, is_stderr, &observed_output, &child_generation, &observation_error);
        shouldCancel = child_generation.has_value();
    };

    const auto result = sak::runProcessStreaming(request);

    QVERIFY(result.cancelled);
    QVERIFY(!result.timed_out);
    QCOMPARE(result.exit_code, -1);
    QVERIFY(started);
    // Cancellation must have returned promptly -- nowhere near the 60s child life.
    QVERIFY2(timer.elapsed() < 20'000,
             qPrintable(QStringLiteral("Cancel took %1 ms").arg(timer.elapsed())));

    QVERIFY2(child_generation.has_value(),
             qPrintable(observation_error.isEmpty() ? observed_output : observation_error));
    const auto stopped = child_generation->waitForExit();
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

// ============================================================================
// runPowerShell Tests
// ============================================================================

void ProcessRunnerTests::runPowerShell_simpleScript() {
    auto result = sak::runPowerShell("Write-Output 'PowerShell Test'", kFinishesWithinMs);

    QCOMPARE(result.exit_code, 0);
    QVERIFY(!result.timed_out);
    QCOMPARE(result.std_out.trimmed(), QStringLiteral("PowerShell Test"));
}

void ProcessRunnerTests::runPowerShell_withNoProfile() {
    auto result = sak::runPowerShell("Write-Output $PSVersionTable.PSVersion.Major",
                                     kFinishesWithinMs,
                                     true,   // no_profile
                                     true);  // bypass_policy

    QCOMPARE(result.exit_code, 0);
    QVERIFY(!result.timed_out);
    // $PSVersionTable.PSVersion.Major is a bare integer on every Windows PowerShell; pinning the
    // shape (not the version) stays machine-invariant while proving the script actually ran.
    QVERIFY2(
        QRegularExpression(QStringLiteral("^\\d+$")).match(result.std_out.trimmed()).hasMatch(),
        qPrintable(result.std_out));

    // The flags this test is NAMED for were never observed. Capture the exact argv the launcher
    // builds and pin it as an ORDERED catalog for BOTH arms of each switch, so a dropped
    // -NoProfile (the user's profile then runs inside an elevated launch), a dropped
    // -ExecutionPolicy Bypass, a reordering that puts -Command first, or a flag emitted when the
    // caller asked for it OFF is all caught.
    QStringList seen;
    sak::ScopedProcessFaultInjector guard(
        [&seen](const QString&, const QStringList& args) -> std::optional<sak::ProcessResult> {
            seen = args;
            sak::ProcessResult injected;
            injected.exit_code = 3;  // distinctive: proves the injector, not a real child, ran
            return injected;
        });

    seen.clear();
    QCOMPARE(sak::runPowerShell(QStringLiteral("Write-Output 1"), 10'000, true, true).exit_code, 3);
    QCOMPARE(seen,
             (QStringList{QStringLiteral("-NoProfile"),
                          QStringLiteral("-ExecutionPolicy"),
                          QStringLiteral("Bypass"),
                          QStringLiteral("-Command"),
                          QStringLiteral("Write-Output 1")}));

    seen.clear();
    QCOMPARE(sak::runPowerShell(QStringLiteral("Write-Output 1"), 10'000, false, false).exit_code,
             3);
    QCOMPARE(seen, (QStringList{QStringLiteral("-Command"), QStringLiteral("Write-Output 1")}));

    seen.clear();
    QCOMPARE(sak::runPowerShell(QStringLiteral("Write-Output 1"), 10'000, true, false).exit_code,
             3);
    QCOMPARE(seen,
             (QStringList{QStringLiteral("-NoProfile"),
                          QStringLiteral("-Command"),
                          QStringLiteral("Write-Output 1")}));

    seen.clear();
    QCOMPARE(sak::runPowerShell(QStringLiteral("Write-Output 1"), 10'000, false, true).exit_code,
             3);
    QCOMPARE(seen,
             (QStringList{QStringLiteral("-ExecutionPolicy"),
                          QStringLiteral("Bypass"),
                          QStringLiteral("-Command"),
                          QStringLiteral("Write-Output 1")}));
}

void ProcessRunnerTests::runPowerShell_scriptError() {
    auto result = sak::runPowerShell("Get-Item 'C:\\NonExistent_xyz_12345' -ErrorAction Stop",
                                     kFinishesWithinMs);

    // Should fail with non-zero exit code
    QVERIFY(result.exit_code != 0);
}

// Windows limits a command line to 32,767 characters, so a longer script could not start at all.
void ProcessRunnerTests::powerShellInvocation_longScriptReadsItselfFromStandardInput() {
    const QString short_script = QStringLiteral("Write-Output 'short'");
    const auto small = sak::powerShellInvocation(short_script, true, true);
    QVERIFY(small.std_in.isEmpty());
    QVERIFY(small.args.contains(short_script));
    const QString long_script =
        QStringLiteral("# ").append(QString(sak::kMaxPowerShellCommandLineScriptChars, u'x'));
    const auto large = sak::powerShellInvocation(long_script, true, true);
    QCOMPARE(QString::fromUtf8(large.std_in), long_script);
    QVERIFY(!large.args.contains(long_script));
    QVERIFY(large.args.join(u' ').size() < sak::kMaxPowerShellCommandLineScriptChars);
    // Dot-sourced: run as a child scriptblock, a long script's $ErrorActionPreference never
    // reached the Storage cmdlets (operation proof, 2026-11-12).
    QVERIFY(large.args.join(u' ').contains(
        QStringLiteral("Remove-Variable -Name sakReader, sakScript; . $sakStdinScriptBlock")));
}

void ProcessRunnerTests::runProcessStreaming_standardInputReachesTheChild() {
    const QString findstr = sak::system32Path(QStringLiteral("findstr.exe"));
    QVERIFY(!findstr.isEmpty());
    sak::ProcessStreamingRequest request;
    request.program = findstr;
    request.args = {QStringLiteral("marker")};
    request.timeout_ms = 60'000;
    // Well past what a pipe buffers: this has to be written while the child reads it.
    request.std_in = QByteArray(256 * 1024, 'x').append("\nmarker line\n");
    const auto result = sak::runProcessStreaming(request);
    QVERIFY2(result.completedSuccessfully(), qPrintable(result.std_err));
    QVERIFY2(result.std_out.contains(QStringLiteral("marker line")), qPrintable(result.std_out));
}

// Ventoy2Disk reads boot\ and ventoy\ relative to its working directory, and an elevated child
// otherwise starts in System32. A working directory asked for is the one the child gets; a relative
// or missing one refuses the run before anything starts.
void ProcessRunnerTests::runProcessStreaming_workingDirectoryIsTheOneAskedFor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString cmd = sak::system32Path(QStringLiteral("cmd.exe"));
    QVERIFY(!cmd.isEmpty());
    sak::ProcessStreamingRequest request;
    request.program = cmd;
    request.args = {QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("cd")};
    request.timeout_ms = 60'000;
    request.working_directory = dir.path();
    const auto ran = sak::runProcessStreaming(request);
    QVERIFY2(ran.completedSuccessfully(), qPrintable(ran.std_err));
    QCOMPARE(QDir::cleanPath(ran.std_out.trimmed()).toLower(),
             QDir::cleanPath(dir.path()).toLower());

    for (const QString& refused : {QStringLiteral("relative\\folder"), dir.filePath("missing")}) {
        request.working_directory = refused;
        const auto result = sak::runProcessStreaming(request);
        QVERIFY2(!result.completedSuccessfully(), qPrintable(refused));
        QVERIFY2(result.std_err.contains(QStringLiteral("Refused working directory")),
                 qPrintable(result.std_err));
    }
}

namespace {

/// W-D9 fixture: this process's working directory moved to a fresh folder for the scope (the
/// way the web host moves it to the run folder's webwd), and set back after.
class ForeignWorkingDirectory {
public:
    ForeignWorkingDirectory() : m_previous(QDir::currentPath()) {
        m_moved = m_folder.isValid() && QDir::setCurrent(m_folder.path());
    }
    ~ForeignWorkingDirectory() { QDir::setCurrent(m_previous); }
    ForeignWorkingDirectory(const ForeignWorkingDirectory&) = delete;
    ForeignWorkingDirectory& operator=(const ForeignWorkingDirectory&) = delete;

    [[nodiscard]] bool moved() const { return m_moved; }
    [[nodiscard]] QString path() const { return m_folder.path(); }

private:
    QTemporaryDir m_folder;
    QString m_previous;
    bool m_moved{false};
};

QString comparablePath(const QString& path) {
    return QDir::cleanPath(QDir::fromNativeSeparators(path.trimmed())).toLower();
}

/// The first line of @p path once a detached child has written it (up to 30 s).
QString waitForLine(const QString& path) {
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 30'000) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            const QString text = QString::fromLocal8Bit(file.readAll());
            if (text.contains(QLatin1Char('\n'))) {
                return text.section(QLatin1Char('\n'), 0, 0).trimmed();
            }
        }
        QTest::qWait(100);
    }
    return {};
}

}  // namespace

// W-D9: a run that names no working directory gives its child app_paths::childWorkingDirectory(),
// never this process's own of the moment (the run folder's webwd while the web host makes a page).
void ProcessRunnerTests::runProcess_childStartsInTheChildWorkingDirectoryNotOurs() {
    const ForeignWorkingDirectory foreign;
    QVERIFY(foreign.moved());
    const QString expected = comparablePath(sak::app_paths::childWorkingDirectory());
    QVERIFY(!expected.isEmpty());
    QVERIFY2(expected != comparablePath(foreign.path()), qPrintable(expected));
    const QString cmd = sak::system32Path(QStringLiteral("cmd.exe"));
    sak::ProcessStreamingRequest request;
    request.program = cmd;
    request.args = {QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("cd")};
    request.timeout_ms = 60'000;
    const auto streamed = sak::runProcessStreaming(request);
    QVERIFY2(streamed.completedSuccessfully(), qPrintable(streamed.std_err));
    QCOMPARE(comparablePath(streamed.std_out), expected);
    const auto ran = sak::runProcess(cmd, request.args, 60'000);
    QVERIFY2(ran.completedSuccessfully(), qPrintable(ran.std_err));
    QCOMPARE(comparablePath(ran.std_out), expected);
}

// The detached launchers: each child writes its own working directory to a file.
void ProcessRunnerTests::detachedLaunches_childStartsInTheChildWorkingDirectoryNotOurs() {
    const ForeignWorkingDirectory foreign;
    QVERIFY(foreign.moved());
    QTemporaryDir out;
    QVERIFY(out.isValid());
    const QString expected = comparablePath(sak::app_paths::childWorkingDirectory());
    QVERIFY2(expected != comparablePath(foreign.path()), qPrintable(expected));
    const auto probe = [&out](const QString& name) {
        return QStringList{QStringLiteral("/d"),
                           QStringLiteral("/c"),
                           QStringLiteral("cd"),
                           QStringLiteral(">"),
                           QDir::toNativeSeparators(out.filePath(name))};
    };
    QVERIFY(sak::startDetachedSystem32Tool(QStringLiteral("cmd.exe"), probe("system32.txt")));
    QVERIFY(
        sak::startDetachedWindowsTool(QStringLiteral("System32/cmd.exe"), probe("windows.txt")));
    QVERIFY(sak::startDetachedProgram(sak::system32Path(QStringLiteral("cmd.exe")),
                                      probe("program.txt")));
    QCOMPARE(comparablePath(waitForLine(out.filePath(QStringLiteral("system32.txt")))), expected);
    QCOMPARE(comparablePath(waitForLine(out.filePath(QStringLiteral("windows.txt")))), expected);
    QCOMPARE(comparablePath(waitForLine(out.filePath(QStringLiteral("program.txt")))), expected);
    // A directory asked for still wins over the default.
    QVERIFY(sak::startDetachedSystem32Tool(
        QStringLiteral("cmd.exe"), probe("asked.txt"), QDir::toNativeSeparators(out.path())));
    QCOMPARE(comparablePath(waitForLine(out.filePath(QStringLiteral("asked.txt")))),
             comparablePath(out.path()));
}

// What QDesktopServices::openUrl(QUrl::fromLocalFile(...)) did, with the working directory named:
// a .cmd opened with its default action runs in cmd.exe, which writes where it started.
void ProcessRunnerTests::openLocalPathInShell_childStartsInTheChildWorkingDirectoryNotOurs() {
    const ForeignWorkingDirectory foreign;
    QVERIFY(foreign.moved());
    QTemporaryDir out;
    QVERIFY(out.isValid());
    const QString result = QDir::toNativeSeparators(out.filePath(QStringLiteral("shell.txt")));
    const QString script = out.filePath(QStringLiteral("probe.cmd"));
    QFile file(script);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QStringLiteral("@cd > \"%1\"\r\n").arg(result).toLocal8Bit());
    file.close();
    const QString expected = comparablePath(sak::app_paths::childWorkingDirectory());
    QVERIFY2(expected != comparablePath(foreign.path()), qPrintable(expected));
    QVERIFY(sak::openLocalPathInShell(script, SW_HIDE));
    QCOMPARE(comparablePath(waitForLine(result)), expected);
}

void ProcessRunnerTests::detachedAndShellLaunches_refuseWhatTheyCannotPlace() {
    QVERIFY(!sak::startDetachedProgram(QStringLiteral("cmd.exe"), {QStringLiteral("/c")}));
    QVERIFY(!sak::startDetachedProgram(QString()));
    QVERIFY(!sak::openLocalPathInShell(QString()));
}

// W-D9 in the panels: each file or folder they open with its default action goes through
// openLocalPathInShell, and each browser they start through startDetachedProgram, whose children
// the cases above prove start in app_paths::childWorkingDirectory().
void ProcessRunnerTests::guiLaunches_goThroughTheChildWorkingDirectoryHelpers_data() {
    QTest::addColumn<QString>("source");
    QTest::addColumn<int>("shell_opens");
    QTest::addColumn<int>("detached_programs");
    QTest::addColumn<QString>("also");
    QTest::newRow("advanced_search_panel")
        << QStringLiteral("src/gui/advanced_search_panel.cpp") << 3 << 0
        << QStringLiteral("sei.lpDirectory = reinterpret_cast<LPCWSTR>(directory.utf16());");
    QTest::newRow("advanced_uninstall_panel")
        << QStringLiteral("src/gui/advanced_uninstall_panel.cpp") << 1 << 0 << QString();
    // The browsers it starts on their extensions pages go through openProgramForTheUser, which
    // is startDetachedProgram's rule at the user's level.
    QTest::newRow("ai_assistant_panel")
        << QStringLiteral("src/gui/ai_assistant_panel.cpp") << 3 << 0
        << QStringLiteral("auto opened = sak::openProgramForTheUser(browser, {page});");
    QTest::newRow("email_file_scanner_dialog")
        << QStringLiteral("src/gui/email_file_scanner_dialog.cpp") << 1 << 0 << QString();
    QTest::newRow("ost_converter_widget")
        << QStringLiteral("src/gui/ost_converter_widget.cpp") << 1 << 0 << QString();
    // The Space Analyzer's two opens share openLocalPathOrSay, which says why one did not open.
    QTest::newRow("partition_manager_panel")
        << QStringLiteral("src/gui/partition_manager_panel.cpp") << 2 << 0
        << QStringLiteral("void openLocalPathOrSay(QWidget* parent, const QString& path) {");
}

void ProcessRunnerTests::guiLaunches_goThroughTheChildWorkingDirectoryHelpers() {
    QFETCH(QString, source);
    QFETCH(int, shell_opens);
    QFETCH(int, detached_programs);
    QFETCH(QString, also);
    const QString text = readRepoSource(source);
    QVERIFY2(!text.isEmpty(), qPrintable(source));
    QCOMPARE(text.count(QStringLiteral("sak::openLocalPathInShell(")), shell_opens);
    QCOMPARE(text.count(QStringLiteral("sak::startDetachedProgram(")), detached_programs);
    QVERIFY(!text.contains(QStringLiteral("QDesktopServices::openUrl(QUrl::fromLocalFile")));
    QVERIFY2(also.isEmpty() || text.contains(also), qPrintable(also));
}

namespace {

/// What openWebUrlInShell would have handed the shell: the address and the directory, instead of a
/// real browser (no test opens one).
struct ShellOpenRecord {
    QStringList addresses;
    QList<QStringList> directories;
};

sak::ProcessFaultInjector recordShellOpens(ShellOpenRecord& record) {
    return [&record](const QString& address,
                     const QStringList& args) -> std::optional<sak::ProcessResult> {
        record.addresses << address;
        record.directories << args;
        sak::ProcessResult accepted;
        accepted.exit_code = 0;  // the shell took it
        return accepted;
    };
}

}  // namespace

// Ruling 2026-11-22: only a web address opens in the browser. A file, a mail address, a protocol
// handler or an address with no scheme or host is refused before anything reaches the shell.
void ProcessRunnerTests::openWebUrlInShell_refusesAnythingButAWebAddress_data() {
    QTest::addColumn<QUrl>("url");
    QTest::newRow("file") << QUrl::fromLocalFile(sak::system32Path(QStringLiteral("cmd.exe")));
    QTest::newRow("file-url") << QUrl(QStringLiteral("file:///C:/Windows/System32/calc.exe"));
    QTest::newRow("mailto") << QUrl(QStringLiteral("mailto:someone@example.org"));
    QTest::newRow("ftp") << QUrl(QStringLiteral("ftp://example.org/file.iso"));
    QTest::newRow("javascript") << QUrl(QStringLiteral("javascript:alert(1)"));
    QTest::newRow("protocol-handler") << QUrl(QStringLiteral("ms-settings:windowsupdate"));
    QTest::newRow("unc") << QUrl(QStringLiteral("\\\\server\\share\\run.exe"));
    QTest::newRow("no-scheme") << QUrl(QStringLiteral("example.org/page"));
    QTest::newRow("no-host") << QUrl(QStringLiteral("https:///page"));
    QTest::newRow("empty") << QUrl();
}

void ProcessRunnerTests::openWebUrlInShell_refusesAnythingButAWebAddress() {
    QFETCH(QUrl, url);
    ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(recordShellOpens(record));
    QVERIFY2(!sak::openWebUrlInShell(url), qPrintable(url.toString()));
    QVERIFY2(record.addresses.isEmpty(), qPrintable(record.addresses.join(u' ')));
}

// The shell gets the whole address and the child working directory, never this process's own of
// the moment. The thread and the ShellExecuteExW call it would make are openLocalPathInShell's,
// whose child the case above proves starts in that directory.
void ProcessRunnerTests::openWebUrlInShell_opensTheAddressInTheChildWorkingDirectory() {
    const ForeignWorkingDirectory foreign;
    QVERIFY(foreign.moved());
    const QString expected = sak::app_paths::childWorkingDirectory();
    QVERIFY2(comparablePath(expected) != comparablePath(foreign.path()), qPrintable(expected));
    ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(recordShellOpens(record));
    const QUrl issue(QStringLiteral(
        "https://github.com/RandyNorthrup/S.A.K.-Utility/issues/new?template=bug_report.yml"
        "&title=%5BBug%5D%3A+"));
    QVERIFY(sak::openWebUrlInShell(issue));
    QVERIFY(sak::openWebUrlInShell(QUrl(QStringLiteral("HTTP://Example.org/a b"))));
    QCOMPARE(record.addresses,
             (QStringList{issue.toString(QUrl::FullyEncoded),
                          QStringLiteral("http://example.org/a%20b")}));
    QCOMPARE(record.directories, (QList<QStringList>{{expected}, {expected}}));
    // The shell's answer is passed on.
    const sak::ScopedProcessFaultInjector refused(
        [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
            sak::ProcessResult failed;
            failed.exit_code = 1;
            return failed;
        });
    QVERIFY(!sak::openWebUrlInShell(QUrl(QStringLiteral("https://example.org/"))));
}

// W-D9 (coordinator 2026-11-24): a mail link from an email opens only as a mailto address of
// bounded length; a web address, a file, a script or an overlong address reaches no shell.
void ProcessRunnerTests::openMailtoInShell_refusesAnythingButAMailAddress_data() {
    QTest::addColumn<QUrl>("url");
    QTest::newRow("https") << QUrl(QStringLiteral("https://example.org/"));
    QTest::newRow("file-url") << QUrl(QStringLiteral("file:///C:/Windows/System32/calc.exe"));
    QTest::newRow("javascript") << QUrl(QStringLiteral("javascript:alert(1)"));
    QTest::newRow("protocol-handler") << QUrl(QStringLiteral("ms-settings:windowsupdate"));
    QTest::newRow("no-scheme") << QUrl(QStringLiteral("someone@example.org"));
    QTest::newRow("empty") << QUrl();
    QTest::newRow("too-long") << QUrl(QStringLiteral("mailto:someone@example.org?body=") +
                                      QString(sak::kMaxMailtoUrlChars, QLatin1Char('x')));
    // Header fields some mail programs honor to attach a local file: the address is refused
    // whole, never opened without them.
    QTest::newRow("attach") << QUrl(
        QStringLiteral("mailto:someone@example.org?attach=C:/Windows/win.ini"));
    QTest::newRow("attachment") << QUrl(
        QStringLiteral("mailto:someone@example.org?subject=Hi&attachment=%5C%5Cserver%5Cshare"));
    QTest::newRow("Attach-mixed-case")
        << QUrl(QStringLiteral("mailto:someone@example.org?body=x&Attach=C:/secret.txt"));
    QTest::newRow("unknown-x-foo") << QUrl(QStringLiteral("mailto:someone@example.org?x-foo=1"));
}

void ProcessRunnerTests::openMailtoInShell_refusesAnythingButAMailAddress() {
    QFETCH(QUrl, url);
    ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(recordShellOpens(record));
    QVERIFY2(!sak::openMailtoInShell(url), qPrintable(url.toString().left(80)));
    QVERIFY2(record.addresses.isEmpty(), qPrintable(record.addresses.join(u' ').left(80)));
}

void ProcessRunnerTests::openMailtoInShell_opensTheAddressInTheChildWorkingDirectory() {
    const ForeignWorkingDirectory foreign;
    QVERIFY(foreign.moved());
    const QString expected = sak::app_paths::childWorkingDirectory();
    QVERIFY2(comparablePath(expected) != comparablePath(foreign.path()), qPrintable(expected));
    ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(recordShellOpens(record));
    // The scheme in any case is mailto; the shell gets the encoded address.
    QVERIFY(sak::openMailtoInShell(QUrl(QStringLiteral("MAILTO:someone@example.org?subject=a b"))));
    // The allowed header fields together, in any case.
    QVERIFY(sak::openMailtoInShell(QUrl(QStringLiteral(
        "mailto:someone@example.org?Subject=Ticket&body=See%20you&CC=desk@example.org"))));
    QCOMPARE(record.addresses,
             (QStringList{QStringLiteral("mailto:someone@example.org?subject=a%20b"),
                          QStringLiteral("mailto:someone@example.org?Subject=Ticket&body=See%20you"
                                         "&CC=desk@example.org")}));
    QCOMPARE(record.directories,
             (QList<QStringList>{QStringList{expected}, QStringList{expected}}));
}

// Ruling 2026-11-22 in the panels: every web link goes through openWebUrlInShell, and no widget
// opens its own links (Qt would use QDesktopServices::openUrl, which names no working directory).
void ProcessRunnerTests::webLinks_goThroughTheChildWorkingDirectoryHelper_data() {
    QTest::addColumn<QString>("source");
    QTest::addColumn<int>("web_opens");
    QTest::addColumn<QString>("also");
    QTest::newRow("main_window GitHub, wiki and Discord buttons, About links")
        << QStringLiteral("src/gui/main_window.cpp") << 5
        << QStringLiteral("QObject::connect(browser, &QTextBrowser::anchorClicked, browser,");
    QTest::newRow("image_flasher_panel Microsoft ISO page")
        << QStringLiteral("src/gui/image_flasher_panel.cpp") << 1
        << QStringLiteral("if (!sak::openWebUrlInShell(microsoft_windows_iso_url)) {");
    QTest::newRow("linux_iso_download_dialog distribution homepage")
        << QStringLiteral("src/gui/linux_iso_download_dialog.cpp") << 1
        << QStringLiteral("connect(m_distro_homepage_label, &QLabel::linkActivated, this,");
    QTest::newRow("email_preview_pane a link from an email, said Yes to")
        << QStringLiteral("src/gui/email_preview_pane.cpp") << 1
        << QStringLiteral("sak::openMailtoInShell(url);");
}

void ProcessRunnerTests::webLinks_goThroughTheChildWorkingDirectoryHelper() {
    QFETCH(QString, source);
    QFETCH(int, web_opens);
    QFETCH(QString, also);
    const QString text = readRepoSource(source);
    QVERIFY2(!text.isEmpty(), qPrintable(source));
    QCOMPARE(text.count(QStringLiteral("sak::openWebUrlInShell(")), web_opens);
    QVERIFY(text.contains(also));
    QVERIFY(!text.contains(QStringLiteral("QDesktopServices::openUrl(")));
    QVERIFY(!text.contains(QStringLiteral("setOpenExternalLinks(true)")));
    QVERIFY(!text.contains(QStringLiteral("#include <QDesktopServices>")));
}

namespace {

/// Seams that record every open instead of making one: S.A.K.'s elevation as the test sets it,
/// the direct open and the desktop shell's, each answering as the test says.
class RecordedOpens {
public:
    void setElevated(bool elevated) { m_elevated = elevated; }
    void setDirectWorks(bool works) { m_direct_works = works; }
    void failShell(const QString& reason) { m_shell_failure = reason; }
    [[nodiscard]] const QString& shellFailure() const { return m_shell_failure; }

    [[nodiscard]] sak::ShellOpenSeams seams() {
        sak::ShellOpenSeams out;
        out.is_elevated = [this] {
            return m_elevated;
        };
        out.open_direct = [this](const QString& target, const QStringList& arguments, int) {
            direct.append({target, arguments});
            return m_direct_works;
        };
        out.open_through_desktop_shell =
            [this](const QString& target,
                   const QString& command_line) -> std::expected<void, QString> {
            shell.append({target, command_line});
            if (!m_shell_failure.isEmpty()) {
                return std::unexpected(m_shell_failure);
            }
            return {};
        };
        return out;
    }

    QList<QPair<QString, QStringList>> direct;
    QList<QPair<QString, QString>> shell;

private:
    bool m_elevated{false};
    bool m_direct_works{true};
    QString m_shell_failure;
};

}  // namespace

// Owner ruling 2026-11-27: whatever S.A.K. opens for the user runs at the user's level. Elevated:
// the desktop shell opens it, or nothing does (refused, naming it); never a direct open, whose
// program would carry S.A.K.'s administrator token. Not elevated: the direct open, as always.
void ProcessRunnerTests::opensForTheUser_elevatedGoThroughTheDesktopShellOrNowhere() {
    RecordedOpens opens;
    const sak::ScopedShellOpenSeams guard(opens.seams());
    const QString report = QStringLiteral("C:/Reports/report 1.html");
    const QString native = QDir::toNativeSeparators(report);

    QVERIFY(sak::openLocalPathInShell(report).has_value());
    QCOMPARE(opens.direct.size(), qsizetype{1});
    QCOMPARE(opens.direct.first().first, native);
    QVERIFY(opens.shell.isEmpty());

    opens.setElevated(true);
    opens.direct.clear();
    QVERIFY(sak::openLocalPathInShell(report).has_value());
    QVERIFY(
        sak::openWebUrlInShell(QUrl(QStringLiteral("https://sakutility.com/wiki"))).has_value());
    QVERIFY(sak::openMailtoInShell(QUrl(QStringLiteral("mailto:desk@example.org"))).has_value());
    QCOMPARE(opens.shell.size(), qsizetype{3});
    QCOMPARE(opens.shell.at(0).first, native);
    QCOMPARE(opens.shell.at(1).first, QStringLiteral("https://sakutility.com/wiki"));
    QCOMPARE(opens.shell.at(2).first, QStringLiteral("mailto:desk@example.org"));
    QVERIFY(opens.direct.isEmpty());

    opens.failShell(QStringLiteral("TEST: no desktop shell"));
    const auto refused = sak::openLocalPathInShell(report);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(), sak::elevatedOpenRefusal(native, opens.shellFailure()));
    QVERIFY2(refused.error().contains(native), qPrintable(refused.error()));
    QVERIFY(
        !sak::openWebUrlInShell(QUrl(QStringLiteral("https://sakutility.com/wiki"))).has_value());
    QVERIFY(opens.direct.isEmpty());  // never a direct open in its place

    opens.setElevated(false);
    opens.setDirectWorks(false);
    const auto failed = sak::openLocalPathInShell(report);
    QVERIFY(!failed.has_value());
    QVERIFY2(failed.error().contains(native), qPrintable(failed.error()));
}

// openInExplorer: explorer.exe by its absolute Windows-directory path, with its arguments, by the
// same rule; the command line the desktop shell gets is quoted as QProcess quotes it.
void ProcessRunnerTests::openInExplorer_followsTheSameRule() {
    RecordedOpens opens;
    const sak::ScopedShellOpenSeams guard(opens.seams());
    const QString explorer = sak::windowsDirPath(QStringLiteral("explorer.exe"));
    QVERIFY(!explorer.isEmpty());

    QVERIFY(sak::openInExplorer({QStringLiteral("ms-settings:bluetooth")}).has_value());
    QCOMPARE(opens.direct.size(), qsizetype{1});
    QCOMPARE(opens.direct.first().first, explorer);
    QCOMPARE(opens.direct.first().second, QStringList{QStringLiteral("ms-settings:bluetooth")});

    opens.setElevated(true);
    QVERIFY(sak::openInExplorer({QStringLiteral("/select,"), QStringLiteral("C:\\a b\\c.txt")})
                .has_value());
    QVERIFY(sak::openInExplorer({QStringLiteral("\\\\server\\share\\folder\\")}).has_value());
    QVERIFY(sak::openInExplorer({QStringLiteral("say \"hi\"")}).has_value());
    QCOMPARE(opens.shell.size(), qsizetype{3});
    QCOMPARE(opens.shell.at(0).first, explorer);
    QCOMPARE(opens.shell.at(0).second, QStringLiteral("/select, \"C:\\a b\\c.txt\""));
    QCOMPARE(opens.shell.at(1).second, QStringLiteral("\\\\server\\share\\folder\\"));
    QCOMPARE(opens.shell.at(2).second, QStringLiteral("\"say \\\"hi\\\"\""));
    QCOMPARE(opens.direct.size(), qsizetype{1});

    opens.failShell(QStringLiteral("TEST: no desktop shell"));
    const auto refused = sak::openInExplorer({QStringLiteral("\\\\server\\share")});
    QVERIFY(!refused.has_value());
    QVERIFY2(refused.error().contains(QStringLiteral("\\\\server\\share")),
             qPrintable(refused.error()));
    QCOMPARE(opens.direct.size(), qsizetype{1});
}

// openProgramForTheUser (Browser Control's Chrome or Edge on its extensions page): a full path
// only, then the same rule.
void ProcessRunnerTests::openProgramForTheUser_followsTheSameRule() {
    RecordedOpens opens;
    const sak::ScopedShellOpenSeams guard(opens.seams());
    const QString chrome =
        QStringLiteral("C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe");
    const QStringList page{QStringLiteral("chrome://extensions")};

    QVERIFY(!sak::openProgramForTheUser(QStringLiteral("chrome.exe"), page).has_value());
    QVERIFY(opens.direct.isEmpty());
    QVERIFY(opens.shell.isEmpty());

    QVERIFY(sak::openProgramForTheUser(chrome, page).has_value());
    QCOMPARE(opens.direct.size(), qsizetype{1});
    QCOMPARE(opens.direct.first().first, chrome);
    QCOMPARE(opens.direct.first().second, page);

    opens.setElevated(true);
    QVERIFY(sak::openProgramForTheUser(chrome, page).has_value());
    QCOMPARE(opens.shell.size(), qsizetype{1});
    QCOMPARE(opens.shell.first().first, chrome);
    QCOMPARE(opens.shell.first().second, QStringLiteral("chrome://extensions"));

    opens.failShell(QStringLiteral("TEST: no desktop shell"));
    const auto refused = sak::openProgramForTheUser(chrome, page);
    QVERIFY(!refused.has_value());
    QVERIFY2(refused.error().contains(chrome), qPrintable(refused.error()));
    QCOMPARE(opens.direct.size(), qsizetype{1});  // never started directly in its place
}

// The chat page's link reaches the browser exactly as the page reported it, by either route: no
// re-encoding of an upper-case host, percent escapes, the query or the fragment. A user name or
// password in it, another scheme, or no host is refused.
void ProcessRunnerTests::openWebUrlInShell_anExactAddressReachesBothRoutesUnchanged() {
    RecordedOpens opens;
    const sak::ScopedShellOpenSeams guard(opens.seams());
    const QString exact =
        QStringLiteral("HTTPS://Docs.EXAMPLE.org/a%20b/%7Euser?q=r%26d&lang=EN#Section%202");

    QVERIFY(sak::openWebUrlInShell(exact).has_value());
    opens.setElevated(true);
    QVERIFY(sak::openWebUrlInShell(exact).has_value());
    QCOMPARE(opens.direct.size(), qsizetype{1});
    QCOMPARE(opens.direct.first().first, exact);
    QCOMPARE(opens.shell.size(), qsizetype{1});
    QCOMPARE(opens.shell.first().first, exact);

    for (const QString& refused : {QStringLiteral("https://user:secret@example.org/"),
                                   QStringLiteral("javascript:alert(1)"),
                                   QStringLiteral("file:///C:/Windows/notepad.exe"),
                                   QStringLiteral("https:///no-host"),
                                   QStringLiteral("https://exa mple.org/")}) {
        QVERIFY2(!sak::openWebUrlInShell(refused).has_value(), qPrintable(refused));
    }
    QCOMPARE(opens.direct.size(), qsizetype{1});
    QCOMPARE(opens.shell.size(), qsizetype{1});
}

void ProcessRunnerTests::runPowerShell_longScriptRunsAndKeepsItsExitCode() {
    // The guard cannot read a script on standard input, so only CI starts one for real.
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    const QString padding = QStringLiteral("# ").append(
        QString(sak::kMaxPowerShellCommandLineScriptChars, u'x').append(u'\n'));
    const auto good =
        sak::runPowerShell(padding + QStringLiteral("Write-Output 'read it all'; exit 7"), 60'000);
    QVERIFY2(good.std_out.contains(QStringLiteral("read it all")), qPrintable(good.std_err));
    QCOMPARE(good.exit_code, 7);
    const auto thrown = sak::runPowerShell(
        padding + QStringLiteral("$ErrorActionPreference = 'Stop'; throw 'refused on purpose'"),
        60'000);
    QVERIFY(thrown.exit_code != 0);
    QVERIFY2(thrown.std_err.contains(QStringLiteral("refused on purpose")),
             qPrintable(thrown.std_err));
    // A Storage cmdlet's error stops a long script as it stops a short one. As a child scriptblock
    // the script went on to its next line and exited 0 (operation proof, 2026-11-12, testpc2).
    const auto storage = sak::runPowerShell(
        padding + QStringLiteral("$ErrorActionPreference = 'Stop'\nGet-Partition -DiskNumber "
                                 "99999\nWrite-Output 'went on'\n"),
        60'000);
    QVERIFY(storage.exit_code != 0);
    QVERIFY2(!storage.std_out.contains(QStringLiteral("went on")), qPrintable(storage.std_out));
    // Dot-sourced, the script shares the reader's scope: the reader's own variables are gone
    // before it runs, so it finds nothing a short script would not.
    const auto scope = sak::runPowerShell(
        padding + QStringLiteral("'LEFT ' + @(Get-Variable -Name sakReader, sakScript "
                                 "-ErrorAction SilentlyContinue).Count"),
        60'000);
    QVERIFY2(scope.std_out.contains(QStringLiteral("LEFT 0")),
             qPrintable(scope.std_out + scope.std_err));
}

// Windows PowerShell 5.1 started with PowerShell 7's module path (S.A.K. started from a PowerShell
// 7 window, or CI's) cannot load Get-FileHash, which the partition scripts' tool hash checks call.
// A Windows PowerShell child gets no PSModulePath and builds its own; any other child keeps it.
void ProcessRunnerTests::runPowerShell_childBuildsItsOwnModulePath() {
    const bool had = qEnvironmentVariableIsSet("PSModulePath");
    const QByteArray saved = qgetenv("PSModulePath");
    const auto restore = qScopeGuard([had, saved] {
        if (had) {
            qputenv("PSModulePath", saved);
        } else {
            qunsetenv("PSModulePath");
        }
    });
    const QString planted = QStringLiteral("C:\\sak-powershell7-like-module-path");
    qputenv("PSModulePath", planted.toLocal8Bit());
    const auto powershell = sak::runPowerShell(
        QStringLiteral("'PATH=' + $env:PSModulePath; 'HASH=' + [bool](Get-Command Get-FileHash "
                       "-ErrorAction SilentlyContinue)"),
        60'000);
    QVERIFY2(powershell.std_out.contains(QStringLiteral("PATH=")), qPrintable(powershell.std_err));
    QVERIFY2(!powershell.std_out.contains(planted), qPrintable(powershell.std_out));
    QVERIFY2(powershell.std_out.contains(QStringLiteral("HASH=True")),
             qPrintable(powershell.std_out));
    const auto other =
        sak::runProcess(sak::system32Path(QStringLiteral("cmd.exe")),
                        {QStringLiteral("/c"), QStringLiteral("echo %PSModulePath%")},
                        30'000);
    QVERIFY2(other.std_out.contains(planted), qPrintable(other.std_out));
}

// Windows PowerShell writes temporary files of its own on every start (__PSScriptPolicyTest_*), so
// a Windows PowerShell child's TMP and TEMP are this run's folder in the program's folder (owner,
// 2026-11-11), even when the environment it is handed names another.
void ProcessRunnerTests::runPowerShell_childTempIsTheRunFolder() {
    const QByteArray saved_tmp = qgetenv("TMP");
    const QByteArray saved_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        sak::app_paths::removeSessionTempDirectory();
        qputenv("TMP", saved_tmp);
        qputenv("TEMP", saved_temp);
    });
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    const QString expected = QDir::cleanPath(QDir::fromNativeSeparators(*run));
    const auto names_run = [&expected](const QStringList& lines, const QString& key) {
        for (const QString& line : lines) {
            if (line.startsWith(key) &&
                QDir::cleanPath(QDir::fromNativeSeparators(line.mid(key.size())))
                        .compare(expected, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
        return false;
    };
    // The environment the child is built from now names another folder.
    const QByteArray foreign = "C:\\sak-foreign-temp";
    qputenv("TMP", foreign);
    qputenv("TEMP", foreign);
    const auto powershell =
        sak::runPowerShell(QStringLiteral("'TEMP=' + $env:TEMP; 'TMP=' + $env:TMP; "
                                          "'PATH=' + [IO.Path]::GetTempPath().TrimEnd('\\')"),
                           60'000);
    const QStringList lines = powershell.std_out.split(QRegularExpression(QStringLiteral("\r?\n")),
                                                       Qt::SkipEmptyParts);
    QVERIFY2(names_run(lines, QStringLiteral("TEMP=")), qPrintable(powershell.std_out));
    QVERIFY2(names_run(lines, QStringLiteral("TMP=")), qPrintable(powershell.std_out));
    QVERIFY2(names_run(lines, QStringLiteral("PATH=")), qPrintable(powershell.std_out));
    // Any other child keeps the environment it was handed.
    const auto other = sak::runProcess(sak::system32Path(QStringLiteral("cmd.exe")),
                                       {QStringLiteral("/c"), QStringLiteral("echo %TEMP%")},
                                       30'000);
    QVERIFY2(other.std_out.contains(QString::fromLatin1(foreign)), qPrintable(other.std_out));
}

// What StoppedFamilyTemp promises, with a file that is there before the stop by construction: the
// child writes kStoppedFamilyMarker into its own TEMP, and the parent says CHILD_PID only once it
// sees it. It stands in for PowerShell's probe, whose timing no test controls: whatever a stopped
// family leaves in its TEMP, at any generation, is in the run folder and goes with it.
void ProcessRunnerTests::stoppedPowerShellFamilyTempIsTheRunFolder() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    QString observed_output;
    QString observation_error;
    std::optional<Generation> child_generation;
    bool cancel = false;
    sak::ProcessStreamingRequest request;
    request.program = sak::systemPowerShellPath();
    QVERIFY(!request.program.isEmpty());
    request.args = {QStringLiteral("-NoProfile"),
                    QStringLiteral("-NonInteractive"),
                    QStringLiteral("-Command"),
                    markedFamilyScript()};
    request.timeout_ms = kMarkedFamilyTimeoutMs;
    request.should_cancel = [&cancel]() -> bool {
        return cancel;
    };
    request.on_output = [&](const QString& chunk, bool is_stderr) {
        captureChildGeneration(
            chunk, is_stderr, &observed_output, &child_generation, &observation_error);
        cancel = child_generation.has_value();
    };

    const auto result = sak::runProcessStreaming(request);
    QVERIFY2(child_generation.has_value(),
             qPrintable(observation_error.isEmpty() ? observed_output + result.std_err
                                                    : observation_error));
    QVERIFY2(result.cancelled, qPrintable(result.std_err));
    const auto stopped = child_generation->waitForExit(kStoppedFamilyExitWaitMs);
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);

    const QString marker = QString::fromLatin1(kStoppedFamilyMarker);
    const bool in_run = !temp.runFolder().isEmpty() &&
                        QFileInfo::exists(QDir(temp.runFolder()).filePath(marker));
    const bool in_given = QFileInfo::exists(QDir(temp.givenTemp()).filePath(marker));
    QVERIFY2(in_run,
             qPrintable(QStringLiteral("The stopped family's TEMP was not the run folder: %1 in "
                                       "the run folder: no; in the TEMP the test was given: %2")
                            .arg(marker, in_given ? QStringLiteral("yes") : QStringLiteral("no"))));
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

// B5-07: output accumulation must be bounded so a runaway child cannot exhaust
// memory. The retained buffer stops growing exactly at the cap, reporting the
// drop, while a chunk that fits is appended in full.
void ProcessRunnerTests::appendCappedOutput_boundsAccumulation() {
    // A chunk that fits under the cap is appended whole; nothing dropped.
    QString buf;
    QVERIFY(!sak::appendCappedOutput(buf, QStringLiteral("hello"), 10));
    QCOMPARE(buf, QStringLiteral("hello"));

    // An empty chunk never drops.
    QVERIFY(!sak::appendCappedOutput(buf, QString(), 10));
    QCOMPARE(buf.size(), 5);

    // A chunk that overflows the cap is clipped to fit exactly and reports a drop.
    QVERIFY(sak::appendCappedOutput(buf, QStringLiteral("world!!!"), 10));
    QCOMPARE(buf.size(), 10);
    QCOMPARE(buf, QStringLiteral("helloworld"));

    // Once full, further non-empty chunks are dropped entirely (buffer frozen).
    QVERIFY(sak::appendCappedOutput(buf, QStringLiteral("more"), 10));
    QCOMPARE(buf.size(), 10);
    QCOMPARE(buf, QStringLiteral("helloworld"));

    // A non-positive cap drops any non-empty chunk.
    QString empty;
    QVERIFY(sak::appendCappedOutput(empty, QStringLiteral("x"), 0));
    QVERIFY(empty.isEmpty());

    // An EMPTY chunk never reports a drop -- not against a FULL buffer, not against a zero cap.
    // The empty-chunk check (process_runner.cpp:210-212) must come first; otherwise a harmless
    // empty read from a saturated buffer sets output_truncated and the result claims output was
    // lost. The case above uses a 5-of-10 buffer, which is not full, so it cannot see this.
    QVERIFY(!sak::appendCappedOutput(buf, QString(), 10));
    QCOMPARE(buf, QStringLiteral("helloworld"));
    QString none;
    QVERIFY(!sak::appendCappedOutput(none, QString(), 0));
    QVERIFY(none.isEmpty());

    // The exact-fit boundary: a chunk that exactly fills the remaining room is appended whole
    // and reports NO drop (process_runner.cpp:217 compares <=, not <); the very next character
    // does. Without this, `<` ships green -- identical content, but a spurious truncation
    // report that propagates to ProcessResult::output_truncated.
    QString exact;
    QVERIFY(!sak::appendCappedOutput(exact, QStringLiteral("12345"), 5));
    QCOMPARE(exact, QStringLiteral("12345"));
    QVERIFY(sak::appendCappedOutput(exact, QStringLiteral("6"), 5));
    QCOMPARE(exact, QStringLiteral("12345"));
    QString split;
    QVERIFY(!sak::appendCappedOutput(split, QStringLiteral("ab"), 5));
    QVERIFY(!sak::appendCappedOutput(split, QStringLiteral("cde"), 5));
    QCOMPARE(split, QStringLiteral("abcde"));
}

// B5-05: reporting an operation's outcome must treat a canceled or timed-out or
// non-zero-exit run as a failure. succeeded() ignores cancellation;
// completedSuccessfully() must not.
void ProcessRunnerTests::completedSuccessfully_strictOutcome() {
    sak::ProcessResult clean;
    clean.exit_code = 0;
    QVERIFY(clean.completedSuccessfully());

    sak::ProcessResult nonzero;
    nonzero.exit_code = 1;
    QVERIFY(!nonzero.completedSuccessfully());

    sak::ProcessResult timed;
    timed.exit_code = 0;
    timed.timed_out = true;
    QVERIFY(!timed.completedSuccessfully());

    // The key case: a canceled process that still reports exit_code 0 is NOT a
    // success under completedSuccessfully(), even though succeeded() says it is.
    sak::ProcessResult cancelled;
    cancelled.exit_code = 0;
    cancelled.cancelled = true;
    QVERIFY(cancelled.succeeded());  // documents the weaker check
    QVERIFY(!cancelled.completedSuccessfully());

    // The crash arm: a child that CRASHED but still reports exit_code 0 must be rejected by
    // BOTH predicates via exit_status (1 == QProcess::CrashExit, process_runner.h:21-22).
    // Nothing above sets exit_status, so dropping that term from either predicate is invisible.
    sak::ProcessResult crashed;
    crashed.exit_code = 0;
    crashed.exit_status = 1;
    QVERIFY(!crashed.succeeded());
    QVERIFY(!crashed.completedSuccessfully());

    // ...and the crash term is not over-broad: a normal exit really is 0.
    QCOMPARE(clean.exit_status, 0);

    // A ProcessResult that was never run is a failure under both, because exit_code defaults
    // to -1 rather than 0 (process_runner.h:17-20).
    sak::ProcessResult never;
    QCOMPARE(never.exit_code, -1);
    QCOMPARE(never.exit_status, 0);
    QVERIFY(!never.timed_out);
    QVERIFY(!never.cancelled);
    QVERIFY(!never.succeeded());
    QVERIFY(!never.completedSuccessfully());
}

// CODEX_REVIEW_4 H14: an elevated process must launch system tools by their
// System32-qualified absolute path, never a bare name a PATH/CWD-planted binary
// could satisfy. system32Path resolves under the real system directory.
void ProcessRunnerTests::system32Path_qualifiesUnderSystem32() {
    const QString netsh = sak::system32Path(QStringLiteral("netsh.exe"));
    QVERIFY(!netsh.isEmpty());
    QVERIFY(QDir::isAbsolutePath(netsh));
    QVERIFY2(netsh.endsWith(QStringLiteral("/System32/netsh.exe"), Qt::CaseInsensitive),
             qPrintable(netsh));
    QVERIFY2(QFileInfo::exists(netsh), qPrintable(netsh));

    const QString ps = sak::system32Path(QStringLiteral("WindowsPowerShell/v1.0/powershell.exe"));
    QVERIFY2(ps.endsWith(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"),
                         Qt::CaseInsensitive),
             qPrintable(ps));
    QVERIFY2(QFileInfo::exists(ps), qPrintable(ps));

    // The REFUSAL arm nothing exercised (process_runner.cpp:280-283, gating 288-290): a name
    // that could escape the resolved system directory is rejected outright -- empty return, no
    // join, no bare-name fallback -- so the caller must fail closed. Without this, dropping the
    // guard leaves every assertion above green while "../../Temp/netsh.exe" cleanPaths to
    // C:/Temp/netsh.exe and is handed to an elevated CreateProcess.
    QVERIFY(sak::system32Path(QString()).isEmpty());
    QVERIFY(sak::system32Path(QStringLiteral("..")).isEmpty());
    QVERIFY(sak::system32Path(QStringLiteral("../../Temp/netsh.exe")).isEmpty());
    QVERIFY(sak::system32Path(QStringLiteral("..\\Temp\\netsh.exe")).isEmpty());
    QVERIFY(sak::system32Path(QStringLiteral("C:/Temp/netsh.exe")).isEmpty());

    // The Windows-directory sibling (process_runner.cpp:303-318) resolves and refuses on
    // exactly the same terms, and had no coverage anywhere in the suite.
    const QString explorer = sak::windowsDirPath(QStringLiteral("explorer.exe"));
    QVERIFY2(QDir::isAbsolutePath(explorer), qPrintable(explorer));
    QVERIFY2(explorer.endsWith(QStringLiteral("/explorer.exe"), Qt::CaseInsensitive),
             qPrintable(explorer));
    QVERIFY2(QFileInfo::exists(explorer), qPrintable(explorer));
    QVERIFY(sak::windowsDirPath(QString()).isEmpty());
    QVERIFY(sak::windowsDirPath(QStringLiteral("../../Temp/explorer.exe")).isEmpty());
    QVERIFY(sak::windowsDirPath(QStringLiteral("C:/Temp/explorer.exe")).isEmpty());
}

// R5-P7-22: restore points, program enumeration, archiving and thermal polling all used
// to launch a BARE "powershell.exe", which CreateProcess resolves through a search order
// that puts the current directory ahead of System32 -- a planted powershell would then run
// with an elevated token. Every one of those call sites now goes through this one resolver,
// so it must hand back an ABSOLUTE path under the real system directory (never the bare
// name, and never a relative form a caller could pass straight to CreateProcess).
void ProcessRunnerTests::systemPowerShellPath_resolvesAbsoluteInterpreter() {
    const QString ps = sak::systemPowerShellPath();
    QVERIFY2(!ps.isEmpty(), "the system PowerShell must resolve on a healthy Windows install");
    QVERIFY2(ps != QStringLiteral("powershell.exe"), qPrintable(ps));
    QVERIFY2(QDir::isAbsolutePath(ps), qPrintable(ps));
    QVERIFY2(ps.endsWith(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"),
                         Qt::CaseInsensitive),
             qPrintable(ps));
    // Fail-closed contract: the resolver only ever returns a path that really exists, so a
    // non-empty result can be handed to CreateProcess without a PATH search.
    QVERIFY2(QFileInfo(ps).isFile(), qPrintable(ps));
    // It agrees with the generic System32 resolver used for netsh/reg/cmd/msiexec.
    QCOMPARE(ps, sak::system32Path(QStringLiteral("WindowsPowerShell/v1.0/powershell.exe")));
}

// ============================================================================
// R5-G14-17 process fault-injection seam
// ============================================================================

// The shared seam substitutes a chosen ProcessResult for the real launch through the ONE
// internal runner every launcher funnels through, so a caller's mid-operation failure path
// (non-zero exit, crash-exit, timeout) runs headless without a real child. Verified on
// runProcess AND runPowerShell (which reaches the same runner via runProcess), proving the
// seam covers every entry point, not just one.
void ProcessRunnerTests::processFaultInjector_substitutesResultForEveryLauncher() {
    int calls = 0;
    QString lastProgram;
    sak::ScopedProcessFaultInjector guard(
        [&](const QString& program, const QStringList&) -> std::optional<sak::ProcessResult> {
            ++calls;
            lastProgram = program;
            sak::ProcessResult injected;
            injected.exit_code = 7;
            injected.exit_status = 1;  // crash-exit
            injected.std_err = QStringLiteral("INJECTED-FAILURE");
            return injected;
        });

    // A command that would REALLY succeed (exit 0) instead returns the injected failure --
    // proving no real process ran.
    const auto direct = sak::runProcess("cmd.exe", {"/C", "exit /b 0"}, kFinishesWithinMs);
    QCOMPARE(direct.exit_code, 7);
    QCOMPARE(direct.exit_status, 1);
    QCOMPARE(direct.std_err, QStringLiteral("INJECTED-FAILURE"));
    QVERIFY(!direct.succeeded());

    // runPowerShell funnels through runProcess -> the same internal runner, so it is injected too.
    const auto shell = sak::runPowerShell("Write-Output 'would-succeed'", kFinishesWithinMs);
    QCOMPARE(shell.exit_code, 7);
    QCOMPARE(shell.std_err, QStringLiteral("INJECTED-FAILURE"));

    QCOMPARE(calls, 2);
    // R5-P7-22: the launcher must hand the runner the ABSOLUTE System32 interpreter
    // (process_runner.cpp:263 + 272). The bare string "powershell.exe" ALSO satisfies
    // endsWith("powershell.exe"), so that check alone is green for exactly the hijackable
    // launch this contract exists to forbid.
    QVERIFY2(QDir::isAbsolutePath(lastProgram), qPrintable(lastProgram));
    QVERIFY2(lastProgram.endsWith(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"),
                                  Qt::CaseInsensitive),
             qPrintable(lastProgram));
    QCOMPARE(lastProgram, sak::systemPowerShellPath());
}

void ProcessRunnerTests::detachedToolLaunchersConsultFaultInjector() {
    QStringList programs;
    QList<QStringList> argument_sets;
    sak::ScopedProcessFaultInjector failure_guard(
        [&](const QString& program, const QStringList& args) -> std::optional<sak::ProcessResult> {
            programs.append(program);
            argument_sets.append(args);
            sak::ProcessResult failure;
            failure.exit_code = 7;
            return failure;
        });

    QVERIFY(!sak::startDetachedSystem32Tool(QStringLiteral("notepad.exe")));
    QVERIFY(!sak::startDetachedWindowsTool(QStringLiteral("explorer.exe")));
    QVERIFY(!sak::startDetachedSystem32Tool(
        QStringLiteral("cmd.exe"), {QStringLiteral("/D")}, QDir::tempPath()));
    QCOMPARE(programs.size(), 3);
    QCOMPARE(argument_sets.at(2), (QStringList{QStringLiteral("/D")}));
    QVERIFY(QDir::isAbsolutePath(programs.at(0)));
    QVERIFY(QDir::isAbsolutePath(programs.at(1)));
    QVERIFY(QDir::isAbsolutePath(programs.at(2)));

    const QString runner = readRepoSource(QStringLiteral("src/core/process_runner.cpp"));
    QVERIFY2(!runner.isEmpty(), "process_runner.cpp could not be read");
    QVERIFY(runner.contains(QStringLiteral("QProcess::startDetached(program, args, directory)")));
}

void ProcessRunnerTests::guiDetachedLaunchFailuresAreGuarded() {
    const QString advanced = readRepoSource(QStringLiteral("src/gui/advanced_search_panel.cpp"));
    const QString files =
        readRepoSource(QStringLiteral("src/gui/file_management_explorer_panel.cpp"));
    const QString partitions =
        readRepoSource(QStringLiteral("src/gui/partition_manager_panel.cpp"));
    QVERIFY2(!advanced.isEmpty(), "advanced_search_panel.cpp could not be read");
    QVERIFY2(!files.isEmpty(), "file_management_explorer_panel.cpp could not be read");
    QVERIFY2(!partitions.isEmpty(), "partition_manager_panel.cpp could not be read");

    // Open Directory: Explorer at the user's level, its failure shown with the reason.
    QCOMPARE(advanced.count(QStringLiteral("startDetachedWindowsTool")), 0);
    QCOMPARE(advanced.count(QStringLiteral("if (auto opened = sak::openInExplorer(")), 1);
    QVERIFY(advanced.contains(QStringLiteral("sak::showOpenFailureLogged(this, failure + ")));
    QVERIFY(advanced.contains(QStringLiteral("QStringLiteral(\"\\n\\n\") + opened.error());")));

    QCOMPARE(files.count(QStringLiteral("if (!sak::startDetachedSystem32Tool")), 2);
    QVERIFY(files.contains(
        QStringLiteral("sak::showWarningLogged(this, tr(\"Edit in Notepad\"), failure);")));

    QCOMPARE(partitions.count(QStringLiteral("if (!sak::startDetachedSystem32Tool")), 1);
    QCOMPARE(partitions.count(QStringLiteral("launchSystem32ToolOrWarn(")), 3);
    QVERIFY(partitions.contains(QStringLiteral("Open Windows BitLocker")));
    QVERIFY(partitions.contains(QStringLiteral("Open Windows Optimize Drives")));
    // Open File Location: Explorer at the user's level, its failure shown with the reason.
    QCOMPARE(partitions.count(QStringLiteral("startDetachedWindowsTool")), 0);
    QCOMPARE(partitions.count(QStringLiteral("if (auto opened = sak::openInExplorer(")), 1);
    QVERIFY(partitions.contains(
        QStringLiteral("QObject::tr(\"The selected file's location could not be opened.\") +")));
    QVERIFY(partitions.contains(QStringLiteral("QStringLiteral(\"\\n\\n\") + opened.error());")));
}

void ProcessRunnerTests::guiTerminalLaunch_hasNoUserWritableFallback() {
    const QString files =
        readRepoSource(QStringLiteral("src/gui/file_management_explorer_panel.cpp"));
    QVERIFY2(!files.isEmpty(), "file_management_explorer_panel.cpp could not be read");
    QVERIFY2(!files.contains(QStringLiteral("Microsoft/WindowsApps/wt.exe")),
             "Terminal launch still trusts a user-writable app-execution alias");
    QVERIFY2(!files.contains(QStringLiteral("QProcess::startDetached")),
             "Terminal launch still carries a panel-local process/fallback path");
    const QRegularExpression trusted_launcher(
        QStringLiteral(R"(startDetachedSystem32Tool\(\s*QStringLiteral\("cmd\.exe"\))"));
    QVERIFY(trusted_launcher.match(files).hasMatch());
}

void ProcessRunnerTests::guiTerminalLaunch_failureIsSurfaced() {
    const QString files =
        readRepoSource(QStringLiteral("src/gui/file_management_explorer_panel.cpp"));
    QVERIFY2(!files.isEmpty(), "file_management_explorer_panel.cpp could not be read");
    const QRegularExpression checked_launcher(QStringLiteral(
        R"(if\s*\(\s*!sak::startDetachedSystem32Tool\(\s*QStringLiteral\("cmd\.exe"\))"));
    QVERIFY(checked_launcher.match(files).hasMatch());
    QVERIFY(files.contains(QStringLiteral("Terminal launch failed: %1")));
    QVERIFY(files.contains(QStringLiteral("Q_EMIT statusMessage(failure")));
    QVERIFY(files.contains(
        QStringLiteral("sak::showWarningLogged(this, tr(\"Open in Terminal\"), failure);")));
}

// The injector must not leak and must be a controllable OVERLAY, not a permanent break of
// process execution. After the scoped guard ends, a REAL launch runs again; and an installed
// injector that returns nullopt lets the real launch through (pass-through). This is the
// non-vacuous half: without the disarm/pass-through paths these real launches would not run.
void ProcessRunnerTests::processFaultInjector_scopeRestoresRealLaunch() {
    {
        sak::ScopedProcessFaultInjector guard(
            [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
                sak::ProcessResult injected;
                injected.exit_code = 99;
                return injected;
            });
        QCOMPARE(sak::runProcess("cmd.exe", {"/C", "exit /b 0"}, kFinishesWithinMs).exit_code, 99);
    }
    // Guard destroyed -> real launch restored.
    const auto real = sak::runProcess("cmd.exe", {"/C", "exit /b 0"}, kFinishesWithinMs);
    QCOMPARE(real.exit_code, 0);
    QVERIFY(real.succeeded());

    // Nesting: the guard restores the PREVIOUS injector (process_runner.cpp:362-369), not
    // merely "none". Every check above runs with an empty outer state, so a destructor that
    // simply cleared the global would pass them all while silently disarming an enclosing
    // guard -- the enclosing test's remaining launches would then spawn REAL processes.
    {
        sak::ScopedProcessFaultInjector outer(
            [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
                sak::ProcessResult injected;
                injected.exit_code = 11;
                return injected;
            });
        QCOMPARE(sak::runProcess("cmd.exe", {"/C", "exit /b 0"}, kFinishesWithinMs).exit_code, 11);
        {
            sak::ScopedProcessFaultInjector inner(
                [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
                    sak::ProcessResult injected;
                    injected.exit_code = 22;
                    return injected;
                });
            QCOMPARE(sak::runProcess("cmd.exe", {"/C", "exit /b 0"}, kFinishesWithinMs).exit_code,
                     22);
        }
        // inner gone -> outer is back, NOT "no injector" (which would give the real 0).
        QCOMPARE(sak::runProcess("cmd.exe", {"/C", "exit /b 0"}, kFinishesWithinMs).exit_code, 11);
    }
    QCOMPARE(sak::runProcess("cmd.exe", {"/C", "exit /b 0"}, kFinishesWithinMs).exit_code, 0);

    // An armed injector that returns nullopt must let the real launch through.
    sak::ScopedProcessFaultInjector passthrough(
        [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
            return std::nullopt;
        });
    const auto passed = sak::runProcess("cmd.exe", {"/C", "exit /b 5"}, kFinishesWithinMs);
    QCOMPARE(passed.exit_code, 5);
}

// A Job whose cleanup cannot be proved -- here its accounting query fails, as it can under real
// faults -- used to qFatal the whole application from inside a tool run. It must instead come back
// as a failed result with the live process and its armed Job in custody, and a later retry that
// can see the Job must still kill the child and prove the cleanup.
void ProcessRunnerTests::unprovedCleanupIsReportedAndRetained() {
    StoppedFamilyTemp temp;
    QVERIFY2(temp.error().isEmpty(), qPrintable(temp.error()));
    auto fail_query = std::make_shared<std::atomic_bool>(false);
    auto api = sak::WindowsProcessJob::nativeApi();
    const auto query = api.query_information;
    api.query_information =
        [fail_query,
         query](HANDLE job, JOBOBJECTINFOCLASS kind, LPVOID info, DWORD size, LPDWORD returned) {
            if (fail_query->load()) {
                ::SetLastError(ERROR_ACCESS_DENIED);
                return FALSE;
            }
            return query(job, kind, info, size, returned);
        };
    auto created = sak::WindowsProcessJob::createWithApi(std::move(api));
    QVERIFY2(created.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(created)));
    sak::ContainedProcessRun run{.process = std::make_unique<QProcess>(),
                                 .job = std::move(*created)};
    QVERIFY(run.job->installOn(*run.process).has_value());
    run.process->start(sak::systemPowerShellPath(),
                       {QStringLiteral("-NoProfile"),
                        QStringLiteral("-NonInteractive"),
                        QStringLiteral("-Command"),
                        QStringLiteral("Start-Sleep -Seconds 30")});
    const bool started = run.process->waitForStarted(10'000);
    QVERIFY(run.job->completeLaunch(*run.process, started).has_value());
    QVERIFY(started);
    auto child = Generation::observe(run.process->processId());
    QVERIFY2(child.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(child)));

    const int custody_before = sak::ContainedProcessQuarantine::retainedCount();
    sak::ProcessResult result;
    result.exit_code = 0;
    fail_query->store(true);
    const std::optional<bool> settled = sak::settleContainedProcessRun(run, true, &result);
    fail_query->store(false);

    QVERIFY(!settled.has_value());
    QVERIFY(!run.process && !run.job);
    QCOMPARE(result.exit_code, -1);
    QVERIFY2(result.std_err.contains(
                 QStringLiteral("Contained process cleanup could not be proved: Query Windows "
                                "process Job accounting failed")),
             qPrintable(result.std_err));
    QCOMPARE(sak::ContainedProcessQuarantine::retainedCount(), custody_before + 1);
    QVERIFY(sak::ContainedProcessQuarantine::retainedReasons().constLast().startsWith(
        QStringLiteral("ProcessRunner could not prove Job cleanup: ")));
    const auto alive = child->isAlive();
    QVERIFY(alive.has_value() && *alive);

    const auto released = sak::testfixtures::mcp::releaseCustodyTo(custody_before);
    QVERIFY2(released.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(released)));
    const auto stopped = child->waitForExit();
    QVERIFY2(stopped.has_value(), qPrintable(sak::testfixtures::mcp::failureDiagnostic(stopped)));
    QCOMPARE(*stopped, sak::kWindowsProcessJobFailureExitCode);
    const QString left = temp.finish();
    QVERIFY2(left.isEmpty(), qPrintable(left));
}

// The callers whose programs hand their work to a relaunched child: the native uninstaller and
// Chocolatey install / uninstall / upgrade (and the offline installer) must ask for the family
// wait, or the 1 s kill-and-fail comes back for exactly the programs it broke.
void ProcessRunnerTests::installersAndUninstallersWaitForTheirFamily() {
    const QString uninstall = readRepoSource(QStringLiteral("src/core/uninstall_worker.cpp"));
    const qsizetype native =
        uninstall.indexOf(QStringLiteral("bool UninstallWorker::runNativeUninstaller"));
    QVERIFY(native >= 0);
    const QString native_body =
        uninstall.mid(native, uninstall.indexOf(QStringLiteral("\n}"), native) - native);
    QVERIFY(native_body.contains(QStringLiteral("ChildProcessPolicy::WaitForJobEmpty")));
    QVERIFY(native_body.contains(QStringLiteral("descendants_stopped")));
    const QString choco = readRepoSource(QStringLiteral("src/core/chocolatey_manager.cpp"));
    QCOMPARE(choco.count(QStringLiteral("packageFamilyOptions())")),
             3);  // install, uninstall, upgrade
    const QString offline =
        readRepoSource(QStringLiteral("src/core/offline_deployment_worker.cpp"));
    QVERIFY(offline.contains(QStringLiteral("request.options = packageFamilyOptions()")));
}

// Security brief 4c: a child of an elevated S.A.K. must not start in (or search for programs in)
// whatever directory S.A.K. was started from, which can be a folder another account writes to.
void ProcessRunnerTests::elevatedChildStartsInSystem32WithoutCurrentDirectorySearch() {
    QProcessEnvironment caller;
    caller.insert(QStringLiteral("SAK_CALLER_VALUE"), QStringLiteral("kept"));
    QProcess process;
    sak::applyElevatedChildDefaults(process, &caller);
    const QString system32 = QFileInfo(sak::system32Path(QStringLiteral("cmd.exe"))).absolutePath();
    QVERIFY(!system32.isEmpty());
    QCOMPARE(QDir::cleanPath(process.workingDirectory()), QDir::cleanPath(system32));
    const QProcessEnvironment child = process.processEnvironment();
    QCOMPARE(child.value(QStringLiteral("NoDefaultCurrentDirectoryInExePath")),
             QStringLiteral("1"));
    QCOMPARE(child.value(QStringLiteral("SAK_CALLER_VALUE")), QStringLiteral("kept"));

    QProcess inherited;
    sak::applyElevatedChildDefaults(inherited, nullptr);
    QCOMPARE(inherited.processEnvironment().value(
                 QStringLiteral("NoDefaultCurrentDirectoryInExePath")),
             QStringLiteral("1"));
    QVERIFY(inherited.processEnvironment().contains(QStringLiteral("PATH")));
}

// What a person reads of a PowerShell error is its message alone (readablePowerShellError), from
// records captured on testpc1 (2026-11-13) as S.A.K. runs PowerShell: a CIM cmdlet's (its name in
// front, the position after), a Write-Error's from a -Command script (the whole script in front),
// a Storage cmdlet's with its Activity ID, and a .NET method's own exception.
void ProcessRunnerTests::readablePowerShellErrorKeepsOnlyTheMessage() {
    QCOMPARE(
        sak::readablePowerShellError(QStringLiteral(
            "Get-DnsClientCache : No matching MSFT_DNSClientCache objects found by CIM query for "
            "instances of the \r\n"
            "ROOT/StandardCimv2/MSFT_DNSClientCache class on the  CIM server: SELECT * FROM "
            "MSFT_DNSClientCache  WHERE ((Entry LIKE \r\n"
            "'sak-not-cached.invalid')) AND ((Type = 1) OR (Type = 28)). Verify query parameters "
            "and "
            "retry.\r\n"
            "At line:1 char:32\r\n"
            "+ ... nce='Stop'; Get-DnsClientCache -Type A,AAAA -Entry 'sak-not-cached.in ...\r\n"
            "+                 ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\r\n"
            "    + CategoryInfo          : ObjectNotFound: (MSFT_DNSClientCache:String) "
            "[Get-DnsClientCache], CimJobException\r\n"
            "    + FullyQualifiedErrorId : CmdletizationQuery_NotFound,Get-DnsClientCache\r\n")),
        QStringLiteral(
            "No matching MSFT_DNSClientCache objects found by CIM query for instances of the "
            "ROOT/StandardCimv2/MSFT_DNSClientCache class on the  CIM server: SELECT * FROM "
            "MSFT_DNSClientCache  WHERE ((Entry LIKE 'sak-not-cached.invalid')) AND ((Type = 1) OR "
            "(Type = 28)). Verify query parameters and retry."));
    QCOMPARE(
        sak::readablePowerShellError(QStringLiteral(
            "Get-Partition : No MSFT_Partition objects found with property 'DiskNumber' equal to "
            "'99'.  Verify the value of the \r\n"
            "property and retry.\r\n"
            "At line:1 char:2\r\n"
            "+ (Get-Partition -DiskNumber 99 | Get-Volume | Where-Object {$_.DriveLe ...\r\n"
            "+  ~~~~~~~~~~~~~~~~~~~~~~~~~~~~\r\n"
            "    + CategoryInfo          : ObjectNotFound: (99:UInt32) [Get-Partition], "
            "CimJobException\r\n"
            "    + FullyQualifiedErrorId : "
            "CmdletizationQuery_NotFound_DiskNumber,Get-Partition\r\n")),
        QStringLiteral(
            "No MSFT_Partition objects found with property 'DiskNumber' equal to '99'.  Verify the "
            "value of the property and retry."));
    QCOMPARE(
        sak::readablePowerShellError(QStringLiteral(
            "try {   Checkpoint-Computer -Description 'SAK capture'     -RestorePointType "
            "'SAK_NOT_A_TYPE'     -ErrorAction Stop    \r\n"
            " -WarningVariable wv     -WarningAction Continue;   if ($wv) { Write-Error $wv; exit "
            "1; "
            "}   Write-Output 'SUCCESS'; } \r\n"
            "catch {   Write-Error $_.Exception.Message;   exit 1; } : Cannot validate argument on "
            "parameter 'RestorePointType'. \r\n"
            "The argument \"SAK_NOT_A_TYPE\" does not belong to the set \r\n"
            "\"APPLICATION_INSTALL,APPLICATION_UNINSTALL,DEVICE_DRIVER_INSTALL,MODIFY_SETTINGS,"
            "CANCELLED_OPERATION\" specified by the \r\n"
            "ValidateSet attribute. Supply an argument that is in the set and then try the command "
            "again.\r\n"
            "    + CategoryInfo          : NotSpecified: (:) [Write-Error], WriteErrorException\r\n"
            "    + FullyQualifiedErrorId : Microsoft.PowerShell.Commands.WriteErrorException\r\n")),
        QStringLiteral(
            "Cannot validate argument on parameter 'RestorePointType'. The argument "
            "\"SAK_NOT_A_TYPE\" does not belong to the set "
            "\"APPLICATION_INSTALL,APPLICATION_UNINSTALL,DEVICE_DRIVER_INSTALL,MODIFY_SETTINGS,"
            "CANCELLED_OPERATION\" specified by the ValidateSet attribute. Supply an argument that "
            "is in the set and then try the command again."));
}

// A Storage cmdlet's record (Repair-Volume -Scan of testpc1's stick) loses its Activity ID with its
// name, and a .NET method's own exception (Check File System's lock, on the stick in use) its
// "Exception calling" account; nothing that is not a message is left.
void ProcessRunnerTests::readablePowerShellErrorDropsTheActivityIdAndTheWrapper() {
    QCOMPARE(
        sak::readablePowerShellError(
            QStringLiteral("Repair-Volume : A snapshot error occurred while scanning this drive. "
                           "Run an offline scan "
                           "and fix.\r\n"
                           "Activity ID: {11fe18b0-71ba-0004-e119-fe11ba71dd01}\r\n"
                           "At line:1 char:1\r\n"
                           "+ Repair-Volume -DriveLetter D -Scan -ErrorAction Stop\r\n"
                           "+ ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~\r\n"
                           "    + CategoryInfo          : NotSpecified: "
                           "(StorageWMI:ROOT/Microsoft/...age/MSFT_Volume) "
                           "[Repair-Volume], CimExcepti \r\n"
                           "   on\r\n"
                           "    + FullyQualifiedErrorId : StorageWMI 43012,Repair-Volume\r\n")),
        QStringLiteral(
            "A snapshot error occurred while scanning this drive. Run an offline scan and fix."));
    QCOMPARE(sak::readablePowerShellError(QStringLiteral(
                 "Exception calling \"LockAndDismount\" with \"1\" argument(s): \"D: is in use, so "
                 "it was not checked. \r\nClose the files and programs using it, then check it "
                 "again. Nothing was changed.\"\r\nAt line:3 char:932\r\n")),
             QStringLiteral("D: is in use, so it was not checked. Close the files and programs "
                            "using it, then check it again. Nothing was changed."));
    QVERIFY(sak::readablePowerShellError(QString()).isEmpty());
    QVERIFY(sak::readablePowerShellError(QStringLiteral("At line:1 char:1\r\n")).isEmpty());
}

QTEST_GUILESS_MAIN(ProcessRunnerTests)
#include "test_process_runner.moc"
