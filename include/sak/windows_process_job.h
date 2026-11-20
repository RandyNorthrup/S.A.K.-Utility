// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include <windows.h>

class WindowsProcessJobTests;
class AiMcpStdioSessionTests;
class AiMcpSessionPoolTests;
class ProcessRunnerTests;

namespace sak {

inline constexpr UINT kWindowsProcessJobFailureExitCode = 197;

struct WindowsJobAccounting {
    DWORD total_processes{0};
    DWORD active_processes{0};
};

/// Bounded direct-reader mode for separate stdout/stderr channels. Qt's default
/// readyRead slots copy private pipe bytes into a second, uncapped QProcess buffer;
/// this mode disconnects those slots before child creation. Callers with limits
/// must read the private readers directly, never QProcess::readAllStandardOutput.
struct WindowsJobPipeLimits {
    qint64 stdout_bytes{0};
    qint64 stderr_bytes{0};
};

/// Whether processes a Job's members start are in the Job too.
enum class JobChildren : std::uint8_t {
    Contained,  ///< The default: the whole family is in the Job, and dies with it.
    /// The member itself stays in the kill-on-close Job; the processes it starts are not
    /// (JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK). Only for DISM /Mount-Image, whose wimserv.exe must
    /// outlive dism.exe until the unmount (AGENTS.md).
    MayLeave,
};

/// Which process limit ended a Job's family (WindowsProcessJob::limitProcesses).
enum class WindowsJobLimit : std::uint8_t {
    ActiveProcesses,  ///< JOB_OBJECT_MSG_ACTIVE_PROCESS_LIMIT: a start over the cap was refused.
    SpawnRate,        ///< More than spawn_limit processes started within spawn_window.
    WatchLost,        ///< The completion-port wait failed, so the limits could not be watched.
};

/// Process-count containment for one Job. active_processes is enforced by Windows itself
/// (JOB_OBJECT_LIMIT_ACTIVE_PROCESS); the spawn rate is counted from the Job's completion port.
struct WindowsJobProcessLimits {
    DWORD active_processes{0};
    DWORD spawn_limit{0};
    std::chrono::milliseconds spawn_window{0};
    /// Runs once, on the Job's watch thread, BEFORE the Job is terminated for that limit, so an
    /// owner whose request fails because its family died can already read why. Must not block.
    std::function<void(WindowsJobLimit)> on_limit;
};

/// Owns one unnamed kill-on-close Windows Job and its one-shot QProcess JOB_LIST launch state.
/// Native operations are nonblocking; callers choose worker-thread or event-driven wait policy.
class WindowsProcessJob final {
public:
    /// A Job that holds the whole family (JobChildren::Contained). Kept without parameters: callers
    /// hold it as a factory function.
    [[nodiscard]] static std::expected<std::unique_ptr<WindowsProcessJob>, QString> create();
    /// A Job whose members' children are, or are not, in it too (see JobChildren).
    [[nodiscard]] static std::expected<std::unique_ptr<WindowsProcessJob>, QString> createFor(
        JobChildren children);

    WindowsProcessJob(const WindowsProcessJob&) = delete;
    WindowsProcessJob& operator=(const WindowsProcessJob&) = delete;
    WindowsProcessJob(WindowsProcessJob&&) = delete;
    WindowsProcessJob& operator=(WindowsProcessJob&&) = delete;
    ~WindowsProcessJob();

    /// Installs one atomic JOB_LIST launch modifier. Optional reader caps are applied inside
    /// that same modifier before child creation. Refuses an existing modifier or reuse.
    [[nodiscard]] std::expected<void, QString> installOn(
        QProcess& process, std::optional<WindowsJobPipeLimits> pipe_limits = std::nullopt);

    /// Caps the Job at limits.active_processes live members, merged into its kill-on-close limit,
    /// then associates a private completion port and starts one thread blocked on it. That thread
    /// ends the Job on JOB_OBJECT_MSG_ACTIVE_PROCESS_LIMIT, or when more than limits.spawn_limit
    /// JOB_OBJECT_MSG_NEW_PROCESS messages arrive within limits.spawn_window. Call once, before
    /// installOn(). Any failure is returned and leaves no port or thread behind; there is no
    /// uncapped fallback. closeEmpty() and destruction wake and join the thread before the Job's
    /// handle is closed. The cap also sets JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION, so a
    /// crashing member ends instead of starting WerFault inside the Job.
    ///
    /// The guarantee is the kernel's: Windows refuses any start over the cap. Windows documents Job
    /// messages (other than notification limits) as not guaranteed to reach the port, so the
    /// spawn-rate window and the stop on JOB_OBJECT_MSG_ACTIVE_PROCESS_LIMIT are best effort.
    [[nodiscard]] std::expected<void, QString> limitProcesses(WindowsJobProcessLimits limits);

    /// Clears the modifier and launch attributes after QProcess::start. When @p started is true,
    /// also proves the modifier ran and the Job recorded at least one associated process.
    [[nodiscard]] std::expected<void, QString> completeLaunch(const QProcess& process,
                                                              bool started);

    [[nodiscard]] std::expected<WindowsJobAccounting, QString> accounting() const;

    /// The full image path of each process still in the Job. A member that exits while it is
    /// being read is left out; one whose image cannot be read for another reason is listed with
    /// an empty path, so a caller can never mistake it for a process it recognises.
    [[nodiscard]] std::expected<QStringList, QString> memberImagePaths() const;

    /// Requests termination for every Job member. Completion must be observed separately.
    [[nodiscard]] std::expected<void, QString> terminate();

    /// Closes the owned Job only after checked accounting reports zero active members.
    [[nodiscard]] std::expected<void, QString> closeEmpty();

private:
    struct Api {
        std::function<HANDLE(LPSECURITY_ATTRIBUTES, LPCWSTR)> create_job;
        std::function<BOOL(HANDLE, JOBOBJECTINFOCLASS, LPVOID, DWORD)> set_information;
        std::function<BOOL(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD, PSIZE_T)>
            initialize_attributes;
        std::function<BOOL(
            LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD_PTR, PVOID, SIZE_T, PVOID, PSIZE_T)>
            update_attribute;
        std::function<void(LPPROC_THREAD_ATTRIBUTE_LIST)> delete_attributes;
        std::function<BOOL(HANDLE, JOBOBJECTINFOCLASS, LPVOID, DWORD, LPDWORD)> query_information;
        std::function<BOOL(HANDLE, UINT)> terminate_job;
        std::function<BOOL(HANDLE)> close_handle;
        std::function<DWORD()> last_error;
        std::function<HANDLE(HANDLE, HANDLE, ULONG_PTR, DWORD)> create_port;
        std::function<BOOL(HANDLE, LPDWORD, PULONG_PTR, LPOVERLAPPED*, DWORD)> get_queued;
        std::function<BOOL(HANDLE, DWORD, ULONG_PTR, LPOVERLAPPED)> post_queued;
    };

    // Completion keys on the Job's private port: Windows posts Job messages under the first, and
    // teardown posts the second to wake the watch thread.
    static constexpr ULONG_PTR kJobMessageKey = 1;
    static constexpr ULONG_PTR kWatchWakeKey = 2;

    friend class ::WindowsProcessJobTests;
    friend class ::AiMcpStdioSessionTests;
    friend class ::AiMcpSessionPoolTests;
    friend class ::ProcessRunnerTests;

    WindowsProcessJob(Api api, JobChildren children);
    [[nodiscard]] static Api nativeApi();
    [[nodiscard]] static std::expected<std::unique_ptr<WindowsProcessJob>, QString> createWithApi(
        Api api, JobChildren children = JobChildren::Contained);

    [[nodiscard]] std::expected<void, QString> prepare();
    [[nodiscard]] static std::expected<void, QString> validatePipeLimits(
        const QProcess& process, const std::optional<WindowsJobPipeLimits>& limits);
    [[nodiscard]] std::expected<void, QString> checkedClose();
    void destroyLaunchAttributes() noexcept;
    void applyPipeLimits();
    void applyLaunchArguments(QProcess::CreateProcessArguments* arguments);
    [[nodiscard]] bool apiComplete() const;
    [[noreturn]] static void failFast(const QString& error) noexcept;
    [[nodiscard]] std::expected<void, QString> processLimitsCanBeSet(
        const WindowsJobProcessLimits& limits) const;
    [[nodiscard]] std::expected<void, QString> applyActiveProcessLimit(DWORD active_processes);
    [[nodiscard]] std::expected<void, QString> associatePort();
    [[nodiscard]] std::expected<void, QString> startProcessWatch();
    void watchProcessEvents(HANDLE port) noexcept;
    void watchUntilWoken(HANDLE port, bool& limit_reported);
    void endForLimit(WindowsJobLimit limit);
    void endAfterWatchFailure(bool limit_reported) noexcept;
    void stopProcessWatch() noexcept;
    void closePort() noexcept;

    Api m_api;
    JobChildren m_children{JobChildren::Contained};
    HANDLE m_job{nullptr};
    // The limits this Job holds; limitProcesses() adds to them, never replaces them.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION m_limits{};
    WindowsJobProcessLimits m_process_limits;
    HANDLE m_port{nullptr};
    std::atomic_bool m_watch_stopping{false};
    // Stamps each birth the watch counts. Read only by the watch thread, which starts after it is
    // set; the window tests set it through friend access, as they do the Api table.
    std::function<std::chrono::steady_clock::time_point()> m_clock{
        [] { return std::chrono::steady_clock::now(); }};
    // Blocked in GetQueuedCompletionStatus; it never outlives m_job (stopProcessWatch runs first).
    std::thread m_watcher;
    std::array<HANDLE, 1> m_job_values{nullptr};
    std::vector<std::byte> m_attribute_storage;
    LPPROC_THREAD_ATTRIBUTE_LIST m_attribute_list{nullptr};
    STARTUPINFOEXW m_extended_startup{};
    QPointer<QProcess> m_installed_process;
    std::optional<WindowsJobPipeLimits> m_pipe_limits;
    bool m_modifier_invoked{false};
    bool m_launch_completed{false};
};

/// The object name of the ContainedProcessJob a contained QProcess carries as its child.
inline constexpr const char* kContainedProcessJobName = "sakContainedProcessJob";

/// Keeps a QProcess's child inside its own kill-on-close Job for exactly as long as the QProcess
/// lives (the holder is the QProcess's child: ~QProcess stops and reaps the program first, then
/// the emptied Job closes). If this app crashes or is killed, Windows ends the program too, rather
/// than leaving a downloader writing into the run folder with nobody watching it.
/// Call containBeforeStart before QProcess::start and completeAfterStart straight after it.
class ContainedProcessJob final : public QObject {
public:
    [[nodiscard]] static std::expected<void, QString> containBeforeStart(QProcess& process);
    /// Proves the Job captured the started program. Fails closed: a program the Job did not
    /// capture is killed.
    [[nodiscard]] static std::expected<void, QString> completeAfterStart(QProcess& process,
                                                                         bool started);

private:
    ContainedProcessJob(std::unique_ptr<WindowsProcessJob> job, QProcess& process);
    std::unique_ptr<WindowsProcessJob> m_job;
};

}  // namespace sak
