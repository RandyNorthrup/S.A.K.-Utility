// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/process_runner.h"

#include "sak/app_paths.h"
#include "sak/contained_process_quarantine.h"
#include "sak/desktop_shell.h"
#include "sak/elevation_manager.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/process_runner_containment.h"
#include "sak/windows_process_job.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

namespace sak {

namespace {

// Test-only process fault injector (R5-G14-17). Null in production -- never installed -- so
// the launchers pay only a single predicate check and behave identically. Armed by a test via
// ScopedProcessFaultInjector to substitute a chosen ProcessResult for a real launch.
ProcessFaultInjector g_process_fault_injector;

std::optional<bool> injectedDetachedLaunchResult(const QString& program, const QStringList& args) {
    if (!g_process_fault_injector) {
        return std::nullopt;
    }
    const auto injected = g_process_fault_injector(program, args);
    if (!injected.has_value()) {
        return std::nullopt;
    }
    return injected->completedSuccessfully();
}

// The shell's default action on @p file, with the program it starts given @p directory as its
// working directory. As QDesktopServices::openUrl does it: the default verb, on a thread of its own
// in a single-threaded apartment, so a shell extension that pumps messages cannot run this thread's
// posted events (QTBUG-85676). SEE_MASK_NOASYNC: that thread ends straight after.
bool shellOpenOnItsOwnThread(const std::wstring& file, const QString& directory, int show_command) {
    const std::wstring native_directory = QDir::toNativeSeparators(directory).toStdWString();
    bool opened = false;
    std::thread shell([&file, &native_directory, show_command, &opened] {
        // COINIT is a plain enum (int): each flag as the DWORD CoInitializeEx takes, then joined.
        const HRESULT com = CoInitializeEx(nullptr,
                                           static_cast<DWORD>(COINIT_APARTMENTTHREADED) |
                                               static_cast<DWORD>(COINIT_DISABLE_OLE1DDE));
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOASYNC;
        info.lpFile = file.c_str();
        info.lpDirectory = native_directory.c_str();
        info.nShow = show_command;
        opened = ShellExecuteExW(&info) != FALSE;
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
    });
    shell.join();
    return opened;
}

// The header fields (RFC 6068 hfields) a mailto address from an email may carry. Some mail
// programs honor others, attach= and its kin among them, which can attach a local file the
// reader never chose; an address with any other field is refused whole.
bool isAllowedMailtoField(const QString& name) {
    static const QStringList kAllowed{
        QStringLiteral("to"),
        QStringLiteral("cc"),
        QStringLiteral("bcc"),
        QStringLiteral("subject"),
        QStringLiteral("body"),
    };
    return kAllowed.contains(name, Qt::CaseInsensitive);
}

// How many of @p url's header fields are not allowed (isAllowedMailtoField), names decoded.
int disallowedMailtoFields(const QUrl& url) {
    const QList<std::pair<QString, QString>> fields = QUrlQuery(url).queryItems(QUrl::FullyDecoded);
    return static_cast<int>(std::ranges::count_if(fields, [](const auto& field) {
        return !isAllowedMailtoField(field.first);
    }));
}

// Hard per-stream ceiling on retained output. A runaway child (e.g. a script
// that prints gigabytes) previously grew std_out/std_err without bound until the
// process exhausted memory; caller-side caps were applied only AFTER the full
// output had already been accumulated. This bounds accumulation itself. It sits
// well above the largest caller cap (~64 MiB) so it never clips legitimate
// captured output, only pathological floods.
constexpr qsizetype kMaxAccumulatedOutputChars = static_cast<qsizetype>(128) * 1024 * 1024;

// Win32 splits file index, file size and FILETIME into a high and a low 32-bit half; this is
// the shift that recombines them.
constexpr int kFileIndexHighShift = 32;

struct ProcessRunRequest {
    QString program;
    QStringList args;
    int timeout_ms{0};
    const QProcessEnvironment* environment{nullptr};
    CancelCheck should_cancel;
    ProcessOutputCallback on_output;
    ProcessStartedCallback on_started;
    ProcessRunOptions options{};
    QByteArray std_in{};
    QString working_directory{};
};

void appendOutput(ProcessResult* result,
                  const ProcessOutputCallback& on_output,
                  const QByteArray& bytes,
                  bool stderr_stream) {
    if (bytes.isEmpty()) {
        return;
    }
    const QString chunk = QString::fromLocal8Bit(bytes);
    // Bound the RETAINED buffer only; the live stream below still gets every
    // chunk in full so streaming consumers are never cut off.
    QString& target = stderr_stream ? result->std_err : result->std_out;
    if (appendCappedOutput(target, chunk, kMaxAccumulatedOutputChars)) {
        result->output_truncated = true;
    }
    if (on_output) {
        on_output(chunk, stderr_stream);
    }
}

void drainProcessOutput(QProcess* proc,
                        ProcessResult* result,
                        const ProcessOutputCallback& on_output) {
    appendOutput(result, on_output, proc->readAllStandardOutput(), false);
    appendOutput(result, on_output, proc->readAllStandardError(), true);
}

constexpr qint64 kProcessJobPollMs = 25;
constexpr int kNormalDescendantGraceMs = 1000;
constexpr int kMillisecondsPerSecond = 1000;

void appendProcessFailure(ProcessResult* result, const QString& detail) {
    if (!result->std_err.isEmpty()) {
        result->std_err += QLatin1Char('\n');
    }
    result->std_err += detail;
    result->exit_code = -1;
}

/// How long a run's family may outlive its program, and what can cut that wait short.
struct DescendantWait {
    int wait_ms{kNormalDescendantGraceMs};
    CancelCheck should_cancel;
};

DescendantWait descendantWaitFor(const ProcessRunOptions& options, const CancelCheck& cancel) {
    if (options.child_policy == ChildProcessPolicy::WaitForJobEmpty) {
        return {.wait_ms = std::max(options.job_wait_ms, kNormalDescendantGraceMs),
                .should_cancel = cancel};
    }
    return {};
}

enum class DescendantOutcome {
    Finished,
    Stopped,
    Cancelled
};

/// True once the Job is empty; false at @p deadline or as soon as @p should_cancel fires (then
/// *@p cancelled is set).
std::expected<bool, QString> waitForEmptyJob(const WindowsProcessJob& job,
                                             const QDeadlineTimer& deadline,
                                             const CancelCheck& should_cancel = {},
                                             bool* cancelled = nullptr) {
    for (;;) {
        const auto observed = job.accounting();
        if (!observed) {
            return std::unexpected(observed.error());
        }
        if (observed->active_processes == 0) {
            return true;
        }
        if (should_cancel && should_cancel()) {
            if (cancelled != nullptr) {
                *cancelled = true;
            }
            return false;
        }
        const qint64 remaining = deadline.remainingTime();
        if (remaining <= 0) {
            return false;
        }
        QThread::msleep(static_cast<unsigned long>(std::min(remaining, kProcessJobPollMs)));
    }
}

std::expected<void, QString> terminateActiveMembers(WindowsProcessJob& job) {
    const auto active = job.accounting();
    if (!active) {
        return std::unexpected(active.error());
    }
    if (active->active_processes != 0) {
        const auto terminated = job.terminate();
        if (!terminated) {
            return std::unexpected(terminated.error());
        }
    }
    return {};
}

std::expected<DescendantOutcome, QString> settleContainedDescendants(WindowsProcessJob& job,
                                                                     bool terminate_now,
                                                                     const DescendantWait& wait) {
    if (terminate_now) {
        const auto terminated = terminateActiveMembers(job);
        if (!terminated) {
            return std::unexpected(terminated.error());
        }
        return DescendantOutcome::Finished;
    }
    bool cancelled = false;
    const QDeadlineTimer grace(wait.wait_ms, Qt::PreciseTimer);
    const auto settled = waitForEmptyJob(job, grace, wait.should_cancel, &cancelled);
    if (!settled) {
        return std::unexpected(settled.error());
    }
    if (*settled) {
        return DescendantOutcome::Finished;
    }
    // Read before the stop: what is left decides whether anything of the program's was cut short.
    // A list that cannot be read proves nothing, so the run is judged as before: descendants
    // remained.
    const auto remaining = job.memberImagePaths();
    if (!remaining) {
        logWarning("Could not list the processes left in a run's Job: {}",
                   remaining.error().toStdString());
    }
    const auto terminated = terminateActiveMembers(job);
    if (!terminated) {
        return std::unexpected(terminated.error());
    }
    if (cancelled) {
        return DescendantOutcome::Cancelled;
    }
    return remaining && onlyConsoleHostsRemain(*remaining) ? DescendantOutcome::Finished
                                                           : DescendantOutcome::Stopped;
}

std::expected<void, QString> waitForPrimaryExit(QProcess* proc, const QDeadlineTimer& deadline) {
    if (proc->state() != QProcess::NotRunning) {
        const qint64 remaining = deadline.remainingTime();
        if (remaining <= 0 || !proc->waitForFinished(static_cast<int>(
                                  std::min<qint64>(remaining, std::numeric_limits<int>::max())))) {
            return std::unexpected(
                QStringLiteral("Contained process primary did not finish before cleanup deadline"));
        }
    }
    return {};
}

std::expected<void, QString> closeEmptiedJob(WindowsProcessJob& job,
                                             const QDeadlineTimer& deadline) {
    const auto empty = waitForEmptyJob(job, deadline);
    if (!empty) {
        return std::unexpected(empty.error());
    }
    if (!*empty) {
        return std::unexpected(
            QStringLiteral("Process Job still has active members at cleanup deadline"));
    }
    return job.closeEmpty();
}

std::expected<DescendantOutcome, QString> finishContainedProcess(QProcess* proc,
                                                                 WindowsProcessJob& job,
                                                                 bool terminate_now,
                                                                 const DescendantWait& wait) {
    const auto forced_descendants = settleContainedDescendants(job, terminate_now, wait);
    if (!forced_descendants) {
        return std::unexpected(forced_descendants.error());
    }
    // The cleanup deadline starts once the family is settled: a WaitForJobEmpty run may have
    // waited minutes for it, legitimately.
    const QDeadlineTimer deadline(sak::kTimeoutProcessTerminateMs, Qt::PreciseTimer);
    const auto primary = waitForPrimaryExit(proc, deadline);
    if (!primary) {
        return std::unexpected(primary.error());
    }
    const auto closed = closeEmptiedJob(job, deadline);
    if (!closed) {
        return std::unexpected(closed.error());
    }
    return *forced_descendants;
}

// Custody adapter for a run whose cleanup could not be proved. A retry needs only the Job: an
// empty Job means the primary has exited too, so the QProcess is never driven from a retrying
// thread. The QProcess was moved to the application thread when custody took it, and is destroyed
// there, so it is never deleted underneath that thread's event delivery.
class RetainedProcessRun final : public ContainedProcessQuarantine::Owner {
public:
    explicit RetainedProcessRun(ContainedProcessRun run) : m_run(std::move(run)) {}

    RetainedProcessRun(const RetainedProcessRun&) = delete;
    RetainedProcessRun& operator=(const RetainedProcessRun&) = delete;
    RetainedProcessRun(RetainedProcessRun&&) = delete;
    RetainedProcessRun& operator=(RetainedProcessRun&&) = delete;

    ~RetainedProcessRun() override {
        if (!m_run.process) {
            return;
        }
        if (m_run.process->thread() != QThread::currentThread()) {
            m_run.process.release()->deleteLater();
            return;
        }
        // Destroyed only after the Job proved empty, so the primary has exited and this bounded
        // wait returns at once; it lets QProcess record that exit instead of destroying itself as
        // a "still running" process.
        if (m_run.process->state() != QProcess::NotRunning &&
            !m_run.process->waitForFinished(sak::kTimeoutProcessTerminateMs)) {
            logError("ProcessRunner custody released a QProcess that did not report its exit");
        }
    }

    [[nodiscard]] std::expected<void, QString> retryCleanup() override {
        const auto terminated = settleContainedDescendants(*m_run.job, true, {});
        if (!terminated) {
            return std::unexpected(terminated.error());
        }
        return closeEmptiedJob(*m_run.job,
                               QDeadlineTimer(sak::kTimeoutProcessTerminateMs, Qt::PreciseTimer));
    }

private:
    ContainedProcessRun m_run;
};

/// Whether this process runs with an elevated token (TokenElevation), asked once.
bool elevatedProcess() {
    static const bool kElevated = [] {
        HANDLE token = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
            return false;
        }
        TOKEN_ELEVATION elevation{};
        DWORD size = 0;
        const bool is_elevated =
            GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != 0 &&
            elevation.TokenIsElevated != 0;
        CloseHandle(token);
        return is_elevated;
    }();
    return kElevated;
}

void retainUnprovenRun(ContainedProcessRun& run, const QString& error) {
    // QProcess::moveToThread must run on the QProcess's own thread, which is this one.
    const QCoreApplication* const application = QCoreApplication::instance();
    if (run.process && application != nullptr && run.process->thread() != application->thread()) {
        run.process->moveToThread(application->thread());
    }
    ContainedProcessQuarantine::retain(
        std::make_unique<RetainedProcessRun>(std::move(run)),
        QStringLiteral("ProcessRunner could not prove Job cleanup: %1").arg(error));
    run = {};
}

// Windows PowerShell 5.1 started with PowerShell 7's module path (S.A.K. started from a
// PowerShell 7 window, or CI's) finds 7's Microsoft.PowerShell.Utility first and cannot load
// Get-FileHash from it (measured), which the partition scripts' tool hash checks call. A Windows
// PowerShell child gets no PSModulePath and builds its own.
// Windows PowerShell writes temporary files of its own on every start (its AppLocker probe,
// __PSScriptPolicyTest_*.ps1 and .psm1), and scripts use $env:TEMP. TMP and TEMP name this
// run's folder in the program's folder (owner, 2026-11-11: nothing of ours on the PC, not even
// briefly), even when a caller hands in an environment that names another. A process that made
// no run folder (a tool, a test) keeps its own.
void forceRunTemp(QProcessEnvironment& environment) {
    const QString run_temp = app_paths::sessionTempDirectory();
    if (run_temp.isEmpty()) {
        return;
    }
    const QString native = QDir::toNativeSeparators(run_temp);
    environment.insert(QStringLiteral("TMP"), native);
    environment.insert(QStringLiteral("TEMP"), native);
}

bool isWindowsPowerShell(const QString& program) {
    const QString system = systemPowerShellPath();
    return !system.isEmpty() &&
           QFileInfo(program).absoluteFilePath().compare(QFileInfo(system).absoluteFilePath(),
                                                         Qt::CaseInsensitive) == 0;
}

/// The working directory the child is given (W-D9): the one a run asked for, which must be an
/// absolute path to a directory or the run is refused before anything starts; otherwise
/// app_paths::childWorkingDirectory(), never this process's own of the moment (the run folder's
/// webwd while the web host makes a page's QtWebEngine objects, W-D7).
std::expected<QString, QString> childDirectoryFor(const QString& requested) {
    if (requested.isEmpty()) {
        return app_paths::childWorkingDirectory();
    }
    const QFileInfo directory(requested);
    if (!directory.isAbsolute() || !directory.isDir()) {
        return std::unexpected(
            QStringLiteral("Refused working directory %1: not an absolute path to a directory")
                .arg(requested));
    }
    return directory.absoluteFilePath();
}

std::expected<void, QString> startProcess(const ProcessRunRequest& request,
                                          QProcess* proc,
                                          WindowsProcessJob& job) {
    const QProcessEnvironment* environment = request.environment;
    std::optional<QProcessEnvironment> powerShellEnvironment;
    if (isWindowsPowerShell(request.program)) {
        powerShellEnvironment = environment != nullptr ? *environment
                                                       : QProcessEnvironment::systemEnvironment();
        powerShellEnvironment->remove(QStringLiteral("PSModulePath"));
        forceRunTemp(*powerShellEnvironment);
        environment = &*powerShellEnvironment;
    }
    if (elevatedProcess()) {
        applyElevatedChildDefaults(*proc, environment);
    } else if (environment != nullptr) {
        proc->setProcessEnvironment(*environment);
    }
    const auto directory = childDirectoryFor(request.working_directory);
    if (!directory) {
        return std::unexpected(directory.error());
    }
    proc->setWorkingDirectory(*directory);
    const auto installed = job.installOn(*proc);
    if (!installed) {
        return std::unexpected(
            QStringLiteral("Failed to prepare contained process: %1").arg(installed.error()));
    }
    proc->start(request.program, request.args);
    const bool started = proc->waitForStarted(sak::kTimeoutProcessStartMs);
    const auto completed = job.completeLaunch(*proc, started);
    if (!completed) {
        return std::unexpected(
            QStringLiteral("Failed to verify contained process launch: %1").arg(completed.error()));
    }
    if (!started) {
        return std::unexpected(
            QStringLiteral("Failed to start process: %1").arg(proc->errorString()));
    }
    if (!request.std_in.isEmpty()) {
        proc->write(request.std_in);
    }
    // Immediate EOF once that is written also prevents an unattended Chocolatey prompt from
    // waiting on an inherited open pipe.
    proc->closeWriteChannel();
    return {};
}

bool stopForCancelOrTimeout(const ProcessRunRequest& request,
                            ProcessResult* result,
                            const QElapsedTimer& timer) {
    if (request.should_cancel && request.should_cancel()) {
        result->cancelled = true;
        return true;
    }
    if (request.timeout_ms > 0 && timer.elapsed() >= request.timeout_ms) {
        result->timed_out = true;
        result->std_err += QStringLiteral("Process timed out");
        return true;
    }
    return false;
}

bool pollContainedProcess(const ProcessRunRequest& request, QProcess* proc, ProcessResult* result) {
    QElapsedTimer timer;
    timer.start();
    constexpr int kPollMs = 100;
    for (;;) {
        if (proc->waitForFinished(kPollMs) || proc->state() == QProcess::NotRunning) {
            drainProcessOutput(proc, result, request.on_output);
            return false;
        }
        drainProcessOutput(proc, result, request.on_output);
        if (stopForCancelOrTimeout(request, result, timer)) {
            return true;
        }
    }
}

/// The program exited and members of its family were still running when the wait for them ended.
void reportStoppedDescendants(const ProcessRunOptions& options, ProcessResult* result) {
    if (options.child_policy != ChildProcessPolicy::WaitForJobEmpty) {
        appendProcessFailure(
            result, QStringLiteral("Contained process descendants remained after primary exit"));
        return;
    }
    if (result->cancelled) {
        return;  // the caller asked; cancelled already says why the family was stopped
    }
    // Keep the root's exit code: the caller knows whether an unfinished family means failure (an
    // NSIS uninstaller's real work runs in it) or not (an installer's leftover updater).
    result->descendants_stopped = true;
    if (!result->std_err.isEmpty()) {
        result->std_err += QLatin1Char('\n');
    }
    result->std_err +=
        QStringLiteral(
            "Processes the program started were still running %1 s after it "
            "exited; they were stopped.")
            .arg(std::max(options.job_wait_ms, kNormalDescendantGraceMs) / kMillisecondsPerSecond);
}

ProcessResult completeStartedRun(const ProcessRunRequest& request,
                                 ContainedProcessRun& run,
                                 ProcessResult result) {
    // Valid only until a settle step hands the run to custody; every use below is gated on that.
    QProcess* const proc = run.process.get();
    bool containment_closed = false;
    try {
        if (request.on_started) {
            request.on_started(proc->processId());
        }
        if (pollContainedProcess(request, proc, &result)) {
            containment_closed = true;
            if (settleContainedProcessRun(run, true, &result).has_value()) {
                drainProcessOutput(proc, &result, request.on_output);
            }
            return result;
        }
        result.exit_code = proc->exitCode();
        result.exit_status = static_cast<int>(proc->exitStatus());
        containment_closed = true;
        const std::optional<bool> forced_descendants =
            settleContainedProcessRun(run, false, &result, request.options, request.should_cancel);
        if (forced_descendants.value_or(false)) {
            reportStoppedDescendants(request.options, &result);
        }
    } catch (const std::exception& error) {
        appendProcessFailure(
            &result,
            QStringLiteral("Process callback failed: %1").arg(QString::fromUtf8(error.what())));
        if (!containment_closed) {
            (void)settleContainedProcessRun(run, true, &result);
        }
    } catch (...) {
        appendProcessFailure(&result,
                             QStringLiteral("Process callback failed with an unknown exception"));
        if (!containment_closed) {
            (void)settleContainedProcessRun(run, true, &result);
        }
    }
    return result;
}

ProcessResult runProcessInternal(const ProcessRunRequest& request) {
    // An installed test injector substitutes one launch; nullopt requests the real path.
    if (g_process_fault_injector) {
        if (std::optional<ProcessResult> injected = g_process_fault_injector(request.program,
                                                                             request.args)) {
            return *injected;
        }
    }

    ProcessResult result;
    // Pre-cancellation must never launch a possibly destructive child.
    if (request.should_cancel && request.should_cancel()) {
        result.cancelled = true;
        return result;
    }

    auto created_job = WindowsProcessJob::createFor(
        request.options.children_leave_job ? JobChildren::MayLeave : JobChildren::Contained);
    if (!created_job) {
        appendProcessFailure(
            &result,
            QStringLiteral("Failed to prepare contained process: %1").arg(created_job.error()));
        return result;
    }
    // Heap-owned so an unproven cleanup can transfer the live QProcess and its Job to custody
    // instead of destroying them here.
    ContainedProcessRun run{.process = std::make_unique<QProcess>(),
                            .job = std::move(*created_job)};
    const auto started = startProcess(request, run.process.get(), *run.job);
    if (!started) {
        appendProcessFailure(&result, started.error());
        (void)settleContainedProcessRun(run, true, &result);
        return result;
    }
    return completeStartedRun(request, run, std::move(result));
}

}  // namespace

std::optional<bool> settleContainedProcessRun(ContainedProcessRun& run,
                                              bool terminate_now,
                                              ProcessResult* result,
                                              const ProcessRunOptions& options,
                                              const CancelCheck& should_cancel) {
    Q_ASSERT(run.process && run.job && result != nullptr);
    const auto finished = finishContainedProcess(
        run.process.get(), *run.job, terminate_now, descendantWaitFor(options, should_cancel));
    if (finished) {
        if (*finished == DescendantOutcome::Cancelled) {
            result->cancelled = true;
        }
        return *finished != DescendantOutcome::Finished;
    }
    // Report + contain (owner decision 2026-10-24). This was a qFatal, so a child that merely
    // outlived the cleanup deadline under machine load took the whole application down mid-run.
    appendProcessFailure(
        result,
        QStringLiteral("Contained process cleanup could not be proved: %1").arg(finished.error()));
    retainUnprovenRun(run, finished.error());
    return std::nullopt;
}

bool onlyConsoleHostsRemain(const QStringList& member_images) {
    const QString console_host =
        QDir::fromNativeSeparators(system32Path(QStringLiteral("conhost.exe")));
    if (member_images.isEmpty() || console_host.isEmpty()) {
        return false;
    }
    return std::all_of(
        member_images.cbegin(), member_images.cend(), [&console_host](const QString& image) {
            return !image.isEmpty() && QDir::fromNativeSeparators(QDir::cleanPath(image))
                                               .compare(console_host, Qt::CaseInsensitive) == 0;
        });
}

bool appendCappedOutput(QString& target, const QString& chunk, qsizetype cap) {
    if (chunk.isEmpty()) {
        return false;
    }
    if (cap <= 0 || target.size() >= cap) {
        return true;  // no room: the whole chunk is dropped
    }
    const qsizetype room = cap - target.size();
    if (chunk.size() <= room) {
        target += chunk;
        return false;
    }
    target += chunk.left(room);  // clip to fit exactly at the cap
    return true;
}

ProcessResult runProcess(const QString& program,
                         const QStringList& args,
                         int timeout_ms,
                         const CancelCheck& should_cancel,
                         const ProcessRunOptions& options) {
    return runProcessInternal({
        .program = program,
        .args = args,
        .timeout_ms = timeout_ms,
        .should_cancel = should_cancel,
        .on_output = {},
        .on_started = {},
        .options = options,
    });
}

ProcessResult runProcessWithEnvironment(const QString& program,
                                        const QStringList& args,
                                        int timeout_ms,
                                        const QProcessEnvironment& environment,
                                        const CancelCheck& should_cancel) {
    return runProcessInternal({
        .program = program,
        .args = args,
        .timeout_ms = timeout_ms,
        .environment = &environment,
        .should_cancel = should_cancel,
        .on_output = {},
        .on_started = {},
    });
}

QString readablePowerShellError(const QString& std_err) {
    QStringList message;
    for (const auto& line : std_err.split(QLatin1Char('\n'))) {
        const QString text = line.trimmed();
        if (text.startsWith(QStringLiteral("At line:")) ||
            text.startsWith(QStringLiteral("At C:")) || text.startsWith(QStringLiteral("+ "))) {
            break;
        }
        if (!text.isEmpty()) {
            message.append(text);
        }
    }
    QString text = message.join(QLatin1Char(' '));
    // A Write-Error from a script leads with where it was written, the script's own text (from
    // -Command) or its path, then " : "; a cmdlet's error leads with the cmdlet's name.
    static const QRegularExpression kCmdletName(QStringLiteral("^[A-Z][A-Za-z]*-[A-Za-z]+ : "));
    static const QRegularExpression kActivityId(
        QStringLiteral("\\s*Activity ID: \\{[0-9A-Fa-f-]+\\}\\.?"));
    const QString position_separator = QStringLiteral(" : ");
    const qsizetype separator = text.indexOf(position_separator);
    if (std_err.contains(QStringLiteral("[Write-Error], WriteErrorException")) && separator >= 0) {
        text.remove(0, separator + position_separator.size());
    } else {
        text.remove(kCmdletName);
    }
    text.remove(kActivityId);
    text = text.trimmed();
    static const QRegularExpression kWrappedCall(
        QStringLiteral("^Exception calling \"[^\"]*\" with \"\\d+\" argument\\(s\\): \"(.*)\"$"));
    const auto wrapped = kWrappedCall.match(text);
    return wrapped.hasMatch() ? wrapped.captured(1) : text;
}

PowerShellInvocation powerShellInvocation(const QString& script,
                                          bool no_profile,
                                          bool bypass_policy) {
    PowerShellInvocation invocation;
    if (no_profile) {
        invocation.args << "-NoProfile";
    }
    if (bypass_policy) {
        invocation.args << "-ExecutionPolicy" << "Bypass";
    }
    if (script.size() <= kMaxPowerShellCommandLineScriptChars) {
        invocation.args << "-Command" << script;
        return invocation;
    }
    // Dot-sourced, so the script runs in the global scope as a short one does. Called with &, its
    // $ErrorActionPreference stayed in a child scope the Storage module's cmdlets do not see: a
    // failed Resize-Partition or Repair-Volume went on to the next line and exited 0 (operation
    // proof, 2026-11-12, testpc2). The reader's own variables are removed first, so the script
    // finds only what a short one would, and one variable it would not use.
    invocation.args << "-Command"
                    << QStringLiteral(
                           "$sakReader = New-Object System.IO.StreamReader("
                           "[Console]::OpenStandardInput(), [System.Text.Encoding]::UTF8); "
                           "$sakScript = $sakReader.ReadToEnd(); $sakReader.Dispose(); "
                           "$sakStdinScriptBlock = [scriptblock]::Create($sakScript); "
                           "Remove-Variable -Name sakReader, sakScript; "
                           ". $sakStdinScriptBlock");
    invocation.std_in = script.toUtf8();
    return invocation;
}

ProcessResult runPowerShell(const QString& script,
                            int timeout_ms,
                            bool no_profile,
                            bool bypass_policy,
                            const CancelCheck& should_cancel) {
    PowerShellInvocation invocation = powerShellInvocation(script, no_profile, bypass_policy);

    // Launch the System32-qualified interpreter, never a bare "powershell.exe": an
    // elevated caller must not be redirected to a PATH/CWD-planted powershell.
    const QString powershell = systemPowerShellPath();
    if (powershell.isEmpty()) {
        ProcessResult result;
        result.exit_code = -1;
        result.std_err = QStringLiteral(
            "Cannot resolve the System32 PowerShell path; refusing to launch a bare "
            "powershell.exe");
        return result;
    }
    return runProcessInternal({.program = powershell,
                               .args = std::move(invocation.args),
                               .timeout_ms = timeout_ms,
                               .should_cancel = should_cancel,
                               .on_output = {},
                               .on_started = {},
                               .std_in = std::move(invocation.std_in)});
}

// Reject anything that is not a bare, System32/Windows-relative name (subdirectories with
// forward slashes -- "WindowsPowerShell/v1.0/powershell.exe" -- are fine). An empty name, a
// ".." traversal, or an already-absolute/rooted path could escape the resolved system
// directory once joined, so refuse it and let the caller fail closed on the empty return.
static bool isContainedRelativeExe(const QString& relativeExe) {
    return !relativeExe.isEmpty() && !relativeExe.contains(QStringLiteral("..")) &&
           !QDir::isAbsolutePath(relativeExe);
}

QString system32Path(const QString& relativeExe) {
    if (!isContainedRelativeExe(relativeExe)) {
        return {};  // fail closed: an un-contained name must not be joined under System32
    }
    wchar_t buffer[MAX_PATH];
    const UINT len = GetSystemDirectoryW(buffer, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};  // fail closed: cannot trust an unresolved system directory
    }
    return QDir::cleanPath(QString::fromWCharArray(buffer, static_cast<int>(len)) +
                           QLatin1Char('/') + relativeExe);
}

void applyElevatedChildDefaults(QProcess& process, const QProcessEnvironment* environment) {
    QProcessEnvironment child = environment != nullptr ? *environment
                                                       : QProcessEnvironment::systemEnvironment();
    child.insert(QStringLiteral("NoDefaultCurrentDirectoryInExePath"), QStringLiteral("1"));
    process.setProcessEnvironment(child);
    const QString cmd = system32Path(QStringLiteral("cmd.exe"));
    if (!cmd.isEmpty()) {
        process.setWorkingDirectory(QFileInfo(cmd).absolutePath());
    }
}

QString resolveBareExecutable(const QString& name) {
    const QString system32 = system32Path(name);
    if (!system32.isEmpty() && QFileInfo(system32).isFile()) {
        return system32;
    }
    // The exact-name check above is not enough: System32/whoami does not exist as a file, so an
    // extensionless name fell through to the PATH search below -- which DOES apply PATHEXT and
    // returns the first match in PATH ORDER, letting any earlier PATH directory beat System32.
    // Search System32 with the same suffix rules before considering PATH at all.
    if (!system32.isEmpty()) {
        const QString system32_dir = QFileInfo(system32).absolutePath();
        const QString suffixed = QStandardPaths::findExecutable(name, {system32_dir});
        if (!suffixed.isEmpty()) {
            return suffixed;
        }
    }
    QStringList search;
    const QStringList entries = qEnvironmentVariable("PATH").split(QDir::listSeparator(),
                                                                   Qt::SkipEmptyParts);
    for (const QString& entry : entries) {
        const QString trimmed = entry.trimmed();
        // "." and any relative entry resolve against the working directory -- exactly the hijack
        // this function exists to prevent -- so they are skipped rather than searched.
        if (trimmed.isEmpty() || !QDir::isAbsolutePath(trimmed)) {
            continue;
        }
        search.append(trimmed);
    }
    if (search.isEmpty()) {
        return {};
    }
    return QStandardPaths::findExecutable(name, search);
}

ExecutableIdentity executableIdentity(const QString& absolute_path) {
    ExecutableIdentity identity;
    if (absolute_path.isEmpty()) {
        return identity;
    }
    const std::wstring wide = absolute_path.toStdWString();
    // Metadata only, and share everything: this is a WITNESS, not a lock. FILE_FLAG_
    // BACKUP_SEMANTICS is absent deliberately -- a directory is not a launch target, and
    // refusing to open one here is a check the caller gets for free.
    const HANDLE handle = ::CreateFileW(wide.c_str(),
                                        FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr,
                                        OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL,
                                        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return identity;  // unreadable -> stays invalid, and every caller fails closed on that
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = ::GetFileInformationByHandle(handle, &info);
    ::CloseHandle(handle);
    if (ok == 0) {
        return identity;
    }
    identity.volume_serial = info.dwVolumeSerialNumber;
    identity.file_index = (static_cast<quint64>(info.nFileIndexHigh) << kFileIndexHighShift) |
                          static_cast<quint64>(info.nFileIndexLow);
    identity.size_bytes = (static_cast<qint64>(info.nFileSizeHigh) << kFileIndexHighShift) |
                          static_cast<qint64>(info.nFileSizeLow);
    identity.last_write_ms = (static_cast<qint64>(info.ftLastWriteTime.dwHighDateTime)
                              << kFileIndexHighShift) |
                             static_cast<qint64>(info.ftLastWriteTime.dwLowDateTime);
    identity.valid = true;
    return identity;
}

bool sameExecutable(const ExecutableIdentity& lhs, const ExecutableIdentity& rhs) {
    // Two INVALID identities are not equal. Comparing "could not read" to "could not read" as a
    // match is how a revalidation check turns into a rubber stamp on exactly the runs where the
    // file became unreadable.
    if (!lhs.valid || !rhs.valid) {
        return false;
    }
    return lhs.volume_serial == rhs.volume_serial && lhs.file_index == rhs.file_index &&
           lhs.size_bytes == rhs.size_bytes && lhs.last_write_ms == rhs.last_write_ms;
}

QString windowsDirPath(const QString& relativeExe) {
    if (!isContainedRelativeExe(relativeExe)) {
        return {};  // fail closed: an un-contained name must not be joined under %WINDIR%
    }
    wchar_t buffer[MAX_PATH];
    const UINT len = GetWindowsDirectoryW(buffer, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};  // fail closed: cannot trust an unresolved Windows directory
    }
    return QDir::cleanPath(QString::fromWCharArray(buffer, static_cast<int>(len)) +
                           QLatin1Char('/') + relativeExe);
}

bool startDetachedSystem32Tool(const QString& relativeExe,
                               const QStringList& args,
                               const QString& working_directory) {
    const QString program = system32Path(relativeExe);
    if (program.isEmpty()) {
        return false;  // fail closed: never retry with the bare, search-order-resolved name
    }
    if (const auto injected = injectedDetachedLaunchResult(program, args)) {
        return *injected;
    }
    const QString directory = working_directory.isEmpty() ? app_paths::childWorkingDirectory()
                                                          : working_directory;
    return QProcess::startDetached(program, args, directory);
}

bool startDetachedWindowsTool(const QString& relativeExe, const QStringList& args) {
    const QString program = windowsDirPath(relativeExe);
    if (program.isEmpty()) {
        return false;  // fail closed: never retry with the bare, search-order-resolved name
    }
    if (const auto injected = injectedDetachedLaunchResult(program, args)) {
        return *injected;
    }
    return QProcess::startDetached(program, args, app_paths::childWorkingDirectory());
}

bool startDetachedProgram(const QString& program, const QStringList& args) {
    if (!QFileInfo(program).isAbsolute()) {
        return false;  // fail closed: a bare or relative name would go through the search order
    }
    if (const auto injected = injectedDetachedLaunchResult(program, args)) {
        return *injected;
    }
    return QProcess::startDetached(program, args, app_paths::childWorkingDirectory());
}

namespace {

/// The test seams in force, if any (ScopedShellOpenSeams).
std::optional<ShellOpenSeams>& testShellOpenSeams() {
    static std::optional<ShellOpenSeams> seams;
    return seams;
}

ShellOpenSeams shellOpenSeams() {
    return testShellOpenSeams().value_or(systemShellOpenSeams());
}

/// @p arg in quotes as the C runtime reads a command line back: each quote escaped, and the
/// backslashes before a quote (or before the closing one) doubled.
QString quotedArgument(const QString& arg) {
    const QChar backslash(u'\\');
    const QChar quote(u'"');
    QString out(quote);
    qsizetype backslashes = 0;
    for (const QChar character : arg) {
        if (character == backslash) {
            ++backslashes;
            continue;
        }
        const qsizetype doubled = character == quote ? backslashes + backslashes + 1 : backslashes;
        out += QString(doubled, backslash);
        out += character;
        backslashes = 0;
    }
    out += QString(backslashes + backslashes, backslash);
    out += quote;
    return out;
}

/// @p args as one Windows command line, quoted where QProcess quotes them: an argument that is
/// empty or holds a space, a tab or a quote.
QString commandLineOf(const QStringList& args) {
    QStringList quoted;
    for (const QString& arg : args) {
        const bool plain = !arg.isEmpty() && !arg.contains(QLatin1Char(' ')) &&
                           !arg.contains(QLatin1Char('\t')) && !arg.contains(QLatin1Char('"'));
        quoted.append(plain ? arg : quotedArgument(arg));
    }
    return quoted.join(QLatin1Char(' '));
}

/// Opens @p target (with @p arguments) by the route S.A.K.'s elevation calls for. @p shown names
/// it in the reason; @p direct_failure is the reason when the direct open fails.
std::expected<void, QString> openForTheUser(const QString& target,
                                            const QStringList& arguments,
                                            int show_command,
                                            const QString& shown,
                                            const QString& direct_failure) {
    const ShellOpenSeams seams = shellOpenSeams();
    if (!seams.is_elevated || !seams.open_direct || !seams.open_through_desktop_shell) {
        return std::unexpected(QStringLiteral("No way to open %1 was given.").arg(shown));
    }
    if (seams.is_elevated()) {
        // Never a program with S.A.K.'s administrator token: the desktop shell or nothing.
        if (auto opened = seams.open_through_desktop_shell(target, commandLineOf(arguments));
            !opened) {
            logWarning("The desktop shell could not open a target at the user's level: {}",
                       opened.error().toStdString());
            return std::unexpected(elevatedOpenRefusal(shown, opened.error()));
        }
        return {};
    }
    if (!seams.open_direct(target, arguments, show_command)) {
        return std::unexpected(direct_failure);
    }
    return {};
}

}  // namespace

ShellOpenSeams systemShellOpenSeams() {
    ShellOpenSeams seams;
    seams.is_elevated = [] {
        return ElevationManager::isElevated();
    };
    seams.open_direct = [](const QString& target, const QStringList& arguments, int show_command) {
        if (!arguments.isEmpty()) {
            return QProcess::startDetached(target, arguments, app_paths::childWorkingDirectory());
        }
        return shellOpenOnItsOwnThread(target.toStdWString(),
                                       app_paths::childWorkingDirectory(),
                                       show_command);
    };
    seams.open_through_desktop_shell = [](const QString& target, const QString& command_line) {
        return desktopShellExecute(target,
                                   command_line,
                                   QStringLiteral("Out of memory for what was to open"));
    };
    return seams;
}

ScopedShellOpenSeams::ScopedShellOpenSeams(ShellOpenSeams seams)
    : m_previous(std::exchange(testShellOpenSeams(), std::move(seams))) {}

ScopedShellOpenSeams::~ScopedShellOpenSeams() {
    testShellOpenSeams() = std::move(m_previous);
}

QString elevatedOpenRefusal(const QString& shown, const QString& why) {
    return QStringLiteral(
               "S.A.K. is running as administrator, and Windows could not open %1 at your own "
               "level (%2), so it was not opened. Open it yourself from File Explorer or your "
               "browser.")
        .arg(shown, why);
}

std::expected<void, QString> openLocalPathInShell(const QString& path) {
    return openLocalPathInShell(path, SW_SHOWNORMAL);
}

std::expected<void, QString> openLocalPathInShell(const QString& path, int show_command) {
    if (path.isEmpty()) {
        return std::unexpected(QStringLiteral("No file or folder was named to open."));
    }
    // Absolute against this process's working directory, as QUrl::fromLocalFile was: the shell
    // would otherwise resolve a relative path against lpDirectory.
    const QString file = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    return openForTheUser(
        file, {}, show_command, file, QStringLiteral("Windows could not open %1.").arg(file));
}

std::expected<void, QString> openWebUrlInShell(const QUrl& url) {
    const QString scheme = url.scheme();  // QUrl keeps a scheme in lower case
    const bool web = scheme == QLatin1String("http") || scheme == QLatin1String("https");
    if (!url.isValid() || !web || url.host().isEmpty()) {
        // Only the scheme is logged: the rest of a refused address can carry anything.
        logWarning("Refused to open a '{}' address in the browser: only http and https open there.",
                   scheme.isEmpty() ? std::string("(no scheme)") : scheme.toStdString());
        return std::unexpected(
            QStringLiteral("Only an http or https address with a host opens in the browser."));
    }
    const QString address = url.toString(QUrl::FullyEncoded);
    const QString directory = app_paths::childWorkingDirectory();
    // A test sees what would be opened, and in which directory, instead of a real browser.
    if (const auto injected = injectedDetachedLaunchResult(address, {directory})) {
        if (!*injected) {
            return std::unexpected(QStringLiteral("TEST: the browser launch was refused"));
        }
        return {};
    }
    const QString shown = url.toString(QUrl::RemoveUserInfo);
    auto opened = openForTheUser(
        address,
        {},
        SW_SHOWNORMAL,
        shown,
        QStringLiteral("Windows could not open %1 in the default browser.").arg(shown));
    if (!opened) {
        logWarning("The shell could not open {} in the default browser.",
                   url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment)
                       .toStdString());
    }
    return opened;
}

std::expected<void, QString> openWebUrlInShell(const QString& exact_url) {
    const QUrl url(exact_url, QUrl::StrictMode);
    const QString scheme = url.scheme();  // QUrl keeps a scheme in lower case
    const bool web = scheme == QLatin1String("http") || scheme == QLatin1String("https");
    if (!url.isValid() || !web || url.host().isEmpty() || !url.userInfo().isEmpty()) {
        // Only the scheme is logged: the rest of a refused address can carry anything.
        logWarning(
            "Refused to open a '{}' address in the browser: only http and https, with a "
            "host and no user name or password, open there.",
            scheme.isEmpty() ? std::string("(no scheme)") : scheme.toStdString());
        return std::unexpected(QStringLiteral(
            "Only an http or https address with a host, and no user name or password in it, "
            "opens in the browser."));
    }
    const QString directory = app_paths::childWorkingDirectory();
    // A test sees exactly what would be opened, instead of a real browser.
    if (const auto injected = injectedDetachedLaunchResult(exact_url, {directory})) {
        if (!*injected) {
            return std::unexpected(
                QStringLiteral("TEST: the exact-address browser launch was refused"));
        }
        return {};
    }
    // The address exactly as given: the browser gets the bytes the page reported.
    auto opened = openForTheUser(
        exact_url,
        {},
        SW_SHOWNORMAL,
        exact_url,
        QStringLiteral("Windows could not open %1 in the default browser.").arg(exact_url));
    if (!opened) {
        logWarning("The shell could not open {} in the default browser.",
                   url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment)
                       .toStdString());
    }
    return opened;
}

namespace {

/// Why the mail link @p url is refused, or empty when it may open (see openMailtoInShell).
QString mailtoRefusal(const QUrl& url, const QString& address) {
    const QString scheme = url.scheme();  // QUrl keeps a scheme in lower case: MAILTO is mailto
    if (!url.isValid() || scheme != QLatin1String("mailto")) {
        // Only the scheme is logged: the rest of a refused address can carry anything.
        logWarning("Refused to open a '{}' address in the mail program: only mailto opens there.",
                   scheme.isEmpty() ? std::string("(no scheme)") : scheme.toStdString());
        return QStringLiteral("Only a mailto address opens in the mail program.");
    }
    if (address.size() > kMaxMailtoUrlChars) {
        logWarning("Refused to open a mailto address of {} characters: the limit is {}.",
                   address.size(),
                   kMaxMailtoUrlChars);
        return QStringLiteral("This mail link is too long to open.");
    }
    // Only how many fields were refused is logged: their names and values are the email's text.
    if (const int refused = disallowedMailtoFields(url); refused > 0) {
        logWarning(
            "Refused to open a mailto address: {} of its header fields are not to, cc, bcc, "
            "subject or body.",
            refused);
        return QStringLiteral(
            "This mail link asks for more than an address, a subject and a message, so it was "
            "not opened.");
    }
    return {};
}

}  // namespace

std::expected<void, QString> openMailtoInShell(const QUrl& url) {
    const QString address = url.toString(QUrl::FullyEncoded);
    if (const QString refusal = mailtoRefusal(url, address); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    const QString directory = app_paths::childWorkingDirectory();
    // A test sees what would be opened, and in which directory, instead of a real mail program.
    if (const auto injected = injectedDetachedLaunchResult(address, {directory})) {
        if (!*injected) {
            return std::unexpected(QStringLiteral("TEST: the mail program launch was refused"));
        }
        return {};
    }
    const QString shown = url.toString(QUrl::RemoveQuery);
    auto opened = openForTheUser(
        address,
        {},
        SW_SHOWNORMAL,
        shown,
        QStringLiteral("Windows could not open %1 in the default mail program.").arg(shown));
    if (!opened) {
        logWarning("The shell could not open a mailto address in the default mail program.");
    }
    return opened;
}

std::expected<void, QString> openInExplorer(const QStringList& arguments) {
    const QString program = windowsDirPath(QStringLiteral("explorer.exe"));
    const QString shown = arguments.join(QLatin1Char(' '));
    if (program.isEmpty()) {
        // Fail closed: never retry with the bare, search-order-resolved name.
        return std::unexpected(
            QStringLiteral("File Explorer could not be found in the Windows folder, so %1 was not "
                           "opened.")
                .arg(shown));
    }
    if (const auto injected = injectedDetachedLaunchResult(program, arguments)) {
        if (!*injected) {
            return std::unexpected(QStringLiteral("TEST: the Explorer launch was refused"));
        }
        return {};
    }
    return openForTheUser(program,
                          arguments,
                          SW_SHOWNORMAL,
                          shown,
                          QStringLiteral("File Explorer could not open %1.").arg(shown));
}

std::expected<void, QString> openProgramForTheUser(const QString& program,
                                                   const QStringList& arguments) {
    if (!QFileInfo(program).isAbsolute()) {
        // Fail closed: a bare or relative name would go through the search order.
        return std::unexpected(
            QStringLiteral("%1 is not a full path to a program, so it was not started.")
                .arg(program));
    }
    if (const auto injected = injectedDetachedLaunchResult(program, arguments)) {
        if (!*injected) {
            return std::unexpected(QStringLiteral("TEST: the program launch was refused"));
        }
        return {};
    }
    const QString shown = QDir::toNativeSeparators(program);
    return openForTheUser(shown,
                          arguments,
                          SW_SHOWNORMAL,
                          shown,
                          QStringLiteral("Windows could not start %1.").arg(shown));
}

QString systemPowerShellPath() {
    const QString path = system32Path(QStringLiteral("WindowsPowerShell/v1.0/powershell.exe"));
    // Fail closed on a missing interpreter rather than hand a non-existent path to
    // CreateProcess: the caller must surface "cannot resolve PowerShell", never retry
    // with the bare name.
    return QFile::exists(path) ? path : QString();
}

ProcessResult runProcessStreaming(const ProcessStreamingRequest& request) {
    return runProcessInternal({
        .program = request.program,
        .args = request.args,
        .timeout_ms = request.timeout_ms,
        .environment = request.environment ? &*request.environment : nullptr,
        .should_cancel = request.should_cancel,
        .on_output = request.on_output,
        .on_started = request.on_started,
        .options = request.options,
        .std_in = request.std_in,
        .working_directory = request.working_directory,
    });
}

void setProcessFaultInjectorForTesting(ProcessFaultInjector injector) {
    g_process_fault_injector = std::move(injector);
}

ScopedProcessFaultInjector::ScopedProcessFaultInjector(ProcessFaultInjector injector)
    : m_previous(std::move(g_process_fault_injector)) {
    g_process_fault_injector = std::move(injector);
}

ScopedProcessFaultInjector::~ScopedProcessFaultInjector() {
    g_process_fault_injector = std::move(m_previous);
}

}  // namespace sak
