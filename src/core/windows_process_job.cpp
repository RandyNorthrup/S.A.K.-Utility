// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/windows_process_job.h"

#include "sak/logger.h"

#include <QtGlobal>

#include <algorithm>
#include <cstring>
#include <deque>
#include <system_error>
#include <utility>

#include <private/qobject_p.h>
#include <private/qprocess_p.h>
#include <private/qwindowspipereader_p.h>

namespace sak {

namespace {

constexpr qint64 kMaxConfiguredPipeBytes = 64LL * 1024 * 1024;

bool hasExpectedPipeChannels(const QProcessPrivate& process_private) {
    return process_private.stdoutChannel.type == QProcessPrivate::Channel::Normal &&
           process_private.stderrChannel.type == QProcessPrivate::Channel::Normal &&
           process_private.stdoutChannel.reader != nullptr &&
           process_private.stderrChannel.reader != nullptr;
}

bool arePipeReadersFresh(const QWindowsPipeReader& stdout_reader,
                         const QWindowsPipeReader& stderr_reader) {
    return stdout_reader.bytesAvailable() == 0 && stderr_reader.bytesAvailable() == 0 &&
           stdout_reader.maxReadBufferSize() == 0 && stderr_reader.maxReadBufferSize() == 0;
}

/// Kill-on-close always; MayLeave adds silent breakaway for the processes the members start.
DWORD jobLimitFlags(JobChildren children) {
    DWORD flags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (children == JobChildren::MayLeave) {
        flags |= JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK;
    }
    return flags;
}

QString nativeFailure(const QString& operation, DWORD error) {
    return QStringLiteral("%1 failed (err=%2)").arg(operation).arg(error);
}

// Bounds on what limitProcesses() accepts. The spawn ceiling also bounds SpawnWindow's memory:
// it never holds more than spawn_limit + 1 birth times, because the watch ends at the first breach.
constexpr DWORD kMaxActiveProcessLimit = 1024;
constexpr DWORD kMaxSpawnLimit = 65'536;
constexpr std::chrono::milliseconds kMaxSpawnWindow = std::chrono::hours(1);
// What limitProcesses() adds to the kill-on-close limit. DIE_ON_UNHANDLED_EXCEPTION ends a
// crashing member at once instead of having Windows start WerFault inside the Job, which under a
// cap of 1 would be refused and read as the server exceeding its process limit, hiding the crash.
// Only capped (MCP) Jobs get it: every other Job keeps the crash behavior it always had.
constexpr DWORD kProcessLimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                     JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
// One thread, the watch, ever waits on a Job's port.
constexpr DWORD kPortConcurrentThreads = 1;

// The births of the last spawn window, oldest first.
class SpawnWindow final {
public:
    SpawnWindow(DWORD limit, std::chrono::milliseconds window) : m_limit(limit), m_window(window) {}

    // Records one birth at @p now; true when more than the limit now fall inside the window.
    [[nodiscard]] bool recordBirth(std::chrono::steady_clock::time_point now) {
        while (!m_births.empty() && now - m_births.front() >= m_window) {
            m_births.pop_front();
        }
        m_births.push_back(now);
        return m_births.size() > m_limit;
    }

private:
    std::size_t m_limit;
    std::chrono::milliseconds m_window;
    std::deque<std::chrono::steady_clock::time_point> m_births;
};

std::optional<WindowsJobLimit> limitReachedBy(
    DWORD message,
    SpawnWindow& births,
    const std::function<std::chrono::steady_clock::time_point()>& clock) {
    if (message == DWORD{JOB_OBJECT_MSG_ACTIVE_PROCESS_LIMIT}) {
        return WindowsJobLimit::ActiveProcesses;
    }
    if (message == DWORD{JOB_OBJECT_MSG_NEW_PROCESS} && births.recordBirth(clock())) {
        return WindowsJobLimit::SpawnRate;
    }
    return std::nullopt;
}

bool processLimitsAreValid(const WindowsJobProcessLimits& limits) {
    return limits.active_processes >= 1 && limits.active_processes <= kMaxActiveProcessLimit &&
           limits.spawn_limit >= 1 && limits.spawn_limit <= kMaxSpawnLimit &&
           limits.spawn_window.count() > 0 && limits.spawn_window <= kMaxSpawnWindow &&
           static_cast<bool>(limits.on_limit);
}

}  // namespace

WindowsProcessJob::WindowsProcessJob(Api api, JobChildren children)
    : m_api(std::move(api)), m_children(children) {}

WindowsProcessJob::Api WindowsProcessJob::nativeApi() {
    Api api;
    api.create_job = [](LPSECURITY_ATTRIBUTES attributes, LPCWSTR name) {
        return ::CreateJobObjectW(attributes, name);
    };
    api.set_information = [](HANDLE job, JOBOBJECTINFOCLASS info_class, LPVOID info, DWORD size) {
        return ::SetInformationJobObject(job, info_class, info, size);
    };
    api.initialize_attributes =
        [](LPPROC_THREAD_ATTRIBUTE_LIST attributes, DWORD count, DWORD flags, PSIZE_T size) {
            return ::InitializeProcThreadAttributeList(attributes, count, flags, size);
        };
    api.update_attribute = [](LPPROC_THREAD_ATTRIBUTE_LIST attributes,
                              DWORD flags,
                              DWORD_PTR key,
                              PVOID value,
                              SIZE_T size,
                              PVOID previous,
                              PSIZE_T return_size) {
        return ::UpdateProcThreadAttribute(
            attributes, flags, key, value, size, previous, return_size);
    };
    api.delete_attributes = [](LPPROC_THREAD_ATTRIBUTE_LIST attributes) {
        ::DeleteProcThreadAttributeList(attributes);
    };
    api.query_information =
        [](HANDLE job, JOBOBJECTINFOCLASS info_class, LPVOID info, DWORD size, LPDWORD returned) {
            return ::QueryInformationJobObject(job, info_class, info, size, returned);
        };
    api.terminate_job = [](HANDLE job, UINT exit_code) {
        return ::TerminateJobObject(job, exit_code);
    };
    api.close_handle = [](HANDLE handle) {
        return ::CloseHandle(handle);
    };
    api.last_error = [] {
        return ::GetLastError();
    };
    api.create_port = [](HANDLE file, HANDLE existing, ULONG_PTR key, DWORD threads) {
        return ::CreateIoCompletionPort(file, existing, key, threads);
    };
    api.get_queued =
        [](HANDLE port, LPDWORD bytes, PULONG_PTR key, LPOVERLAPPED* overlapped, DWORD wait_ms) {
            return ::GetQueuedCompletionStatus(port, bytes, key, overlapped, wait_ms);
        };
    api.post_queued = [](HANDLE port, DWORD bytes, ULONG_PTR key, LPOVERLAPPED overlapped) {
        return ::PostQueuedCompletionStatus(port, bytes, key, overlapped);
    };
    return api;
}

std::expected<std::unique_ptr<WindowsProcessJob>, QString> WindowsProcessJob::create() {
    return createFor(JobChildren::Contained);
}

std::expected<std::unique_ptr<WindowsProcessJob>, QString> WindowsProcessJob::createFor(
    JobChildren children) {
    return createWithApi(nativeApi(), children);
}

std::expected<std::unique_ptr<WindowsProcessJob>, QString> WindowsProcessJob::createWithApi(
    Api api, JobChildren children) {
    auto owner =
        std::unique_ptr<WindowsProcessJob>(new WindowsProcessJob(std::move(api), children));
    const auto prepared = owner->prepare();
    if (prepared) {
        return owner;
    }

    const QString preparation_error = prepared.error();
    owner->destroyLaunchAttributes();
    if (owner->m_job != nullptr) {
        // No process was ever launched into this Job, so a refused close leaves only a handle
        // that the OS reclaims at exit; report both failures instead of crashing.
        const auto closed = owner->checkedClose();
        if (!closed) {
            return std::unexpected(preparation_error + QStringLiteral("; ") + closed.error());
        }
    }
    return std::unexpected(preparation_error);
}

bool WindowsProcessJob::apiComplete() const {
    const std::array present{
        static_cast<bool>(m_api.create_job),
        static_cast<bool>(m_api.set_information),
        static_cast<bool>(m_api.initialize_attributes),
        static_cast<bool>(m_api.update_attribute),
        static_cast<bool>(m_api.delete_attributes),
        static_cast<bool>(m_api.query_information),
        static_cast<bool>(m_api.terminate_job),
        static_cast<bool>(m_api.close_handle),
        static_cast<bool>(m_api.last_error),
        static_cast<bool>(m_api.create_port),
        static_cast<bool>(m_api.get_queued),
        static_cast<bool>(m_api.post_queued),
    };
    return std::ranges::all_of(present, [](bool slot_present) { return slot_present; });
}

std::expected<void, QString> WindowsProcessJob::prepare() {
    if (!apiComplete()) {
        return std::unexpected(QStringLiteral("Windows process Job API table is incomplete"));
    }

    m_job = m_api.create_job(nullptr, nullptr);
    if (m_job == nullptr) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Create unnamed Windows process Job"), error));
    }

    m_limits = {};
    m_limits.BasicLimitInformation.LimitFlags = jobLimitFlags(m_children);
    if (m_api.set_information(
            m_job, JobObjectExtendedLimitInformation, &m_limits, sizeof(m_limits)) == FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Set Windows process Job kill-on-close limit"), error));
    }

    SIZE_T attribute_bytes = 0;
    const BOOL sizing_result = m_api.initialize_attributes(nullptr, 1, 0, &attribute_bytes);
    const DWORD sizing_error = sizing_result == FALSE ? m_api.last_error() : ERROR_SUCCESS;
    if (sizing_result != FALSE || sizing_error != ERROR_INSUFFICIENT_BUFFER ||
        attribute_bytes == 0) {
        return std::unexpected(
            nativeFailure(QStringLiteral("Size Windows process Job attribute list"), sizing_error));
    }

    m_attribute_storage.resize(attribute_bytes);
    m_attribute_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(m_attribute_storage.data());
    if (m_api.initialize_attributes(m_attribute_list, 1, 0, &attribute_bytes) == FALSE) {
        const DWORD error = m_api.last_error();
        m_attribute_list = nullptr;
        m_attribute_storage.clear();
        return std::unexpected(
            nativeFailure(QStringLiteral("Initialize Windows process Job attribute list"), error));
    }

    m_job_values[0] = m_job;
    if (m_api.update_attribute(m_attribute_list,
                               0,
                               PROC_THREAD_ATTRIBUTE_JOB_LIST,
                               static_cast<void*>(m_job_values.data()),
                               sizeof(m_job_values[0]) * m_job_values.size(),
                               nullptr,
                               nullptr) == FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Attach Windows process Job launch attribute"), error));
    }
    return {};
}

std::expected<void, QString> WindowsProcessJob::validatePipeLimits(
    const QProcess& process, const std::optional<WindowsJobPipeLimits>& limits) {
    if (!limits) {
        return {};
    }
    if (limits->stdout_bytes <= 0 || limits->stderr_bytes <= 0 ||
        limits->stdout_bytes > kMaxConfiguredPipeBytes ||
        limits->stderr_bytes > kMaxConfiguredPipeBytes) {
        return std::unexpected(QStringLiteral("Windows process Job pipe limits are invalid"));
    }
    if (process.processChannelMode() != QProcess::SeparateChannels) {
        return std::unexpected(
            QStringLiteral("Windows process Job pipe limits require separate channels"));
    }
    if (std::strcmp(qVersion(), QT_VERSION_STR) != 0) {
        return std::unexpected(
            QStringLiteral("Windows process Job private Qt runtime version differs"));
    }
    return {};
}

std::expected<void, QString> WindowsProcessJob::installOn(
    QProcess& process, std::optional<WindowsJobPipeLimits> pipe_limits) {
    if (m_job == nullptr) {
        return std::unexpected(QStringLiteral("Windows process Job is closed"));
    }
    if (m_launch_completed) {
        return std::unexpected(QStringLiteral("Windows process Job launch was already completed"));
    }
    if (m_installed_process != nullptr) {
        return std::unexpected(
            QStringLiteral("Windows process Job launch hook is already installed"));
    }
    if (m_attribute_list == nullptr || m_job_values[0] != m_job) {
        return std::unexpected(
            QStringLiteral("Windows process Job launch attributes are unavailable"));
    }
    if (process.createProcessArgumentsModifier()) {
        return std::unexpected(
            QStringLiteral("QProcess already has a CreateProcess arguments modifier"));
    }
    const auto validated = validatePipeLimits(process, pipe_limits);
    if (!validated) {
        return std::unexpected(validated.error());
    }

    m_modifier_invoked = false;
    m_installed_process = &process;
    m_pipe_limits = pipe_limits;
    process.setCreateProcessArgumentsModifier(
        [this](QProcess::CreateProcessArguments* arguments) { applyLaunchArguments(arguments); });
    return {};
}

std::expected<void, QString> WindowsProcessJob::processLimitsCanBeSet(
    const WindowsJobProcessLimits& limits) const {
    if (m_job == nullptr) {
        return std::unexpected(QStringLiteral("Windows process Job is closed"));
    }
    if (m_port != nullptr || m_installed_process != nullptr || m_launch_completed) {
        return std::unexpected(
            QStringLiteral("Windows process Job process limits must be set once, before launch"));
    }
    if (!processLimitsAreValid(limits)) {
        return std::unexpected(QStringLiteral("Windows process Job process limits are invalid"));
    }
    return {};
}

std::expected<void, QString> WindowsProcessJob::limitProcesses(WindowsJobProcessLimits limits) {
    const auto allowed = processLimitsCanBeSet(limits);
    if (!allowed) {
        return std::unexpected(allowed.error());
    }
    const auto capped = applyActiveProcessLimit(limits.active_processes);
    if (!capped) {
        return std::unexpected(capped.error());
    }
    m_process_limits = std::move(limits);
    // The port is associated before any process joins, so no Job message can be missed, and the
    // kernel queues messages until the watch reads them.
    auto watched = associatePort();
    if (watched) {
        watched = startProcessWatch();
    }
    if (!watched) {
        closePort();
        return std::unexpected(watched.error());
    }
    return {};
}

std::expected<void, QString> WindowsProcessJob::applyActiveProcessLimit(DWORD active_processes) {
    // Add to the limits this Job already holds (kill-on-close): never a fresh structure.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = m_limits;
    limits.BasicLimitInformation.LimitFlags |= kProcessLimitFlags;
    limits.BasicLimitInformation.ActiveProcessLimit = active_processes;
    if (m_api.set_information(m_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ==
        FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Set Windows process Job active-process limit"), error));
    }
    m_limits = limits;
    return {};
}

std::expected<void, QString> WindowsProcessJob::associatePort() {
    m_port = m_api.create_port(INVALID_HANDLE_VALUE, nullptr, 0, kPortConcurrentThreads);
    if (m_port == nullptr) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Create Windows process Job completion port"), error));
    }
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT association{};
    // The Windows SDK types CompletionKey as PVOID for an opaque ULONG_PTR key the port hands back
    // unchanged (compared with kJobMessageKey where the watch thread reads the queue).
    // NOLINTNEXTLINE(performance-no-int-to-ptr) ; an opaque completion key, never dereferenced
    association.CompletionKey = reinterpret_cast<PVOID>(kJobMessageKey);
    association.CompletionPort = m_port;
    if (m_api.set_information(m_job,
                              JobObjectAssociateCompletionPortInformation,
                              &association,
                              sizeof(association)) == FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Associate Windows process Job completion port"), error));
    }
    return {};
}

std::expected<void, QString> WindowsProcessJob::startProcessWatch() {
    m_watch_stopping.store(false, std::memory_order_release);
    try {
        // The thread gets its own copy of the port: it never reads m_port, which teardown clears.
        m_watcher = std::thread([this, port = m_port] { watchProcessEvents(port); });
    } catch (const std::system_error& error) {
        return std::unexpected(QStringLiteral("Start Windows process Job limit watch failed: %1")
                                   .arg(QString::fromLocal8Bit(error.what())));
    }
    return {};
}

// The watch thread's body. Nothing may escape it into std::terminate: the loop allocates (a birth
// time, the owner's message), so a failure there ends the Job as a lost watch.
void WindowsProcessJob::watchProcessEvents(HANDLE port) noexcept {
    bool limit_reported = false;
    try {
        watchUntilWoken(port, limit_reported);
    } catch (...) {
        // Any exception type (bad_alloc from a QString or the birth queue, or one thrown by the
        // owner's handler): the limits can no longer be watched, so the family is ended.
        endAfterWatchFailure(limit_reported);
    }
}

// Blocks in GetQueuedCompletionStatus with no timeout -- no polling -- and returns only on the
// wake packet stopProcessWatch() posts, or when the wait itself fails.
void WindowsProcessJob::watchUntilWoken(HANDLE port, bool& limit_reported) {
    SpawnWindow births(m_process_limits.spawn_limit, m_process_limits.spawn_window);
    for (;;) {
        DWORD message = 0;
        ULONG_PTR key = 0;
        LPOVERLAPPED overlapped = nullptr;
        if (m_api.get_queued(port, &message, &key, &overlapped, INFINITE) == FALSE) {
            const DWORD error = m_api.last_error();
            if (!m_watch_stopping.load(std::memory_order_acquire) && !limit_reported) {
                logError("Windows process Job limit watch failed (err={}); ending the Job", error);
                limit_reported = true;
                endForLimit(WindowsJobLimit::WatchLost);
            }
            return;
        }
        if (key == kWatchWakeKey) {
            return;
        }
        if (key != kJobMessageKey || limit_reported) {
            continue;  // After the first limit the family is already being ended.
        }
        const auto limit = limitReachedBy(message, births, m_clock);
        if (limit) {
            limit_reported = true;
            endForLimit(*limit);
        }
    }
}

void WindowsProcessJob::endForLimit(WindowsJobLimit limit) {
    // The owner records why first: a request that fails because the family died must find it.
    m_process_limits.on_limit(limit);
    const auto terminated = terminate();
    if (!terminated) {
        logError(
            "Windows process Job exceeded a process limit and could not be ended ({}); its "
            "owner's cleanup retries",
            terminated.error().toStdString());
    }
}

void WindowsProcessJob::endAfterWatchFailure(bool limit_reported) noexcept {
    logError("Windows process Job limit watch failed with an exception; ending the Job");
    if (!limit_reported) {
        try {
            m_process_limits.on_limit(WindowsJobLimit::WatchLost);
        } catch (...) {
            // Any exception type from the owner's handler: it could not record why, and the Job
            // is still ended below, without allocating.
            logError("Windows process Job limit watch could not report its failure");
        }
    }
    if (m_api.terminate_job(m_job, kWindowsProcessJobFailureExitCode) == FALSE) {
        logError("Windows process Job could not be ended after its limit watch failed");
    }
}

// Bounded: the watch only ever blocks in the port wait, and the wake packet queues behind at most
// the Job messages already posted, each handled without blocking. A port that refuses the wake
// is closed instead, which Windows documents as ending an outstanding wait at once
// (ERROR_ABANDONED_WAIT_0).
void WindowsProcessJob::stopProcessWatch() noexcept {
    if (m_watcher.joinable()) {
        m_watch_stopping.store(true, std::memory_order_release);
        if (m_api.post_queued(m_port, 0, kWatchWakeKey, nullptr) == FALSE) {
            const DWORD error = m_api.last_error();
            logError(
                "Windows process Job limit watch could not be woken (err={}); closing its port",
                error);
            closePort();
        }
        m_watcher.join();
    }
    closePort();
}

void WindowsProcessJob::closePort() noexcept {
    if (m_port == nullptr) {
        return;
    }
    if (m_api.close_handle(m_port) == FALSE) {
        const DWORD error = m_api.last_error();
        logError("Windows process Job completion port could not be closed (err={})", error);
    }
    m_port = nullptr;
}

void WindowsProcessJob::applyPipeLimits() {
    if (!m_pipe_limits) {
        return;
    }
    if (m_installed_process->processChannelMode() != QProcess::SeparateChannels) {
        failFast(QStringLiteral("QProcess pipe channels changed after Job preparation"));
    }
    auto* const process_private =
        static_cast<QProcessPrivate*>(QObjectPrivate::get(m_installed_process.data()));
    if (!hasExpectedPipeChannels(*process_private)) {
        failFast(QStringLiteral("QProcess pipe readers are unavailable before child launch"));
    }
    auto* const stdout_reader = process_private->stdoutChannel.reader;
    auto* const stderr_reader = process_private->stderrChannel.reader;
    if (!arePipeReadersFresh(*stdout_reader, *stderr_reader)) {
        failFast(QStringLiteral("QProcess pipe readers are not fresh before child launch"));
    }
    stdout_reader->setMaxReadBufferSize(m_pipe_limits->stdout_bytes);
    stderr_reader->setMaxReadBufferSize(m_pipe_limits->stderr_bytes);
    if (stdout_reader->maxReadBufferSize() != m_pipe_limits->stdout_bytes ||
        stderr_reader->maxReadBufferSize() != m_pipe_limits->stderr_bytes) {
        failFast(QStringLiteral("QProcess pipe limits were not installed before child launch"));
    }
    // QProcess's default readyRead receivers copy every private-reader chunk to a
    // second, uncapped QRingBuffer. Disconnect both before CreateProcess; the
    // bounded caller reads these private readers directly instead. Qt 6.12 wires
    // them with QObjectPrivate::connect (receiver: the QProcess) to QProcessPrivate
    // members that Qt6Core does not export, so every readyRead connection from each
    // reader to the process is removed; none left to remove means Qt rewired it.
    const bool stdout_disconnected = QObject::disconnect(
        stdout_reader, &QWindowsPipeReader::readyRead, m_installed_process.data(), nullptr);
    const bool stderr_disconnected = QObject::disconnect(
        stderr_reader, &QWindowsPipeReader::readyRead, m_installed_process.data(), nullptr);
    if (!stdout_disconnected || !stderr_disconnected) {
        failFast(QStringLiteral("Could not disable unbounded QProcess channel buffering"));
    }
}

void WindowsProcessJob::applyLaunchArguments(QProcess::CreateProcessArguments* arguments) {
    if (arguments == nullptr || arguments->startupInfo == nullptr || m_job == nullptr ||
        m_attribute_list == nullptr || m_job_values[0] != m_job || m_installed_process == nullptr) {
        failFast(QStringLiteral("QProcess JOB_LIST modifier received incomplete launch state"));
    }
    if (m_modifier_invoked) {
        failFast(QStringLiteral("QProcess JOB_LIST modifier was invoked more than once"));
    }
    if (arguments->startupInfo->cb != sizeof(STARTUPINFOW)) {
        failFast(
            QStringLiteral("QProcess JOB_LIST modifier received unexpected STARTUPINFO shape"));
    }

    applyPipeLimits();
    m_modifier_invoked = true;
    m_extended_startup = {};
    m_extended_startup.StartupInfo = *arguments->startupInfo;
    m_extended_startup.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    m_extended_startup.lpAttributeList = m_attribute_list;
    arguments->startupInfo = reinterpret_cast<STARTUPINFOW*>(&m_extended_startup);
    arguments->flags |= EXTENDED_STARTUPINFO_PRESENT;
}

std::expected<void, QString> WindowsProcessJob::completeLaunch(const QProcess& process,
                                                               bool started) {
    if (m_installed_process == nullptr) {
        return std::unexpected(QStringLiteral("Windows process Job launch hook is not installed"));
    }
    QProcess* const installed_process = m_installed_process;
    installed_process->setCreateProcessArgumentsModifier({});
    m_installed_process = nullptr;
    destroyLaunchAttributes();
    m_launch_completed = true;

    if (installed_process != &process) {
        return std::unexpected(
            QStringLiteral("QProcess launch completion does not match installed process"));
    }
    if (!started) {
        return {};
    }
    if (!m_modifier_invoked) {
        return std::unexpected(QStringLiteral("QProcess JOB_LIST launch modifier was not invoked"));
    }
    const auto observed = accounting();
    if (!observed) {
        return std::unexpected(observed.error());
    }
    if (observed->total_processes < 1) {
        return std::unexpected(
            QStringLiteral("QProcess JOB_LIST launch recorded no associated process"));
    }
    return {};
}

std::expected<WindowsJobAccounting, QString> WindowsProcessJob::accounting() const {
    if (m_job == nullptr) {
        return std::unexpected(QStringLiteral("Windows process Job is closed"));
    }
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    if (m_api.query_information(
            m_job, JobObjectBasicAccountingInformation, &accounting, sizeof(accounting), nullptr) ==
        FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Query Windows process Job accounting"), error));
    }
    return WindowsJobAccounting{.total_processes = accounting.TotalProcesses,
                                .active_processes = accounting.ActiveProcesses};
}

std::expected<QStringList, QString> WindowsProcessJob::memberImagePaths() const {
    if (m_job == nullptr) {
        return std::unexpected(QStringLiteral("Windows process Job is closed"));
    }
    // Room for every process a ProcessRunner family has been seen to hold, and more; a family too
    // large for it answers ERROR_MORE_DATA and is reported, never read as a short list.
    constexpr DWORD kMaxListedMembers = 256;
    constexpr std::size_t kMaxImagePathChars = 1024;
    std::vector<std::byte> storage(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) +
                                   (kMaxListedMembers * sizeof(ULONG_PTR)));
    auto* list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(storage.data());
    if (m_api.query_information(m_job,
                                JobObjectBasicProcessIdList,
                                list,
                                static_cast<DWORD>(storage.size()),
                                nullptr) == FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("List Windows process Job members"), error));
    }
    QStringList paths;
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) {
        const auto pid = static_cast<DWORD>(list->ProcessIdList[i]);
        const HANDLE process =
            ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
        if (process == nullptr) {
            if (::GetLastError() == ERROR_INVALID_PARAMETER) {
                continue;  // it exited between the list and the open: no longer a member
            }
            paths.append(QString());
            continue;
        }
        // Exited, and still listed while Windows tears it down. Such a process can have its exit
        // code and time set and not yet be signaled, and then refuses its image name (measured
        // here: exit code 0, WAIT_TIMEOUT, ERROR_ACCESS_DENIED); it is no longer a member.
        DWORD exit_code = STILL_ACTIVE;
        if (::WaitForSingleObject(process, 0) == WAIT_OBJECT_0 ||
            (::GetExitCodeProcess(process, &exit_code) != FALSE && exit_code != STILL_ACTIVE)) {
            ::CloseHandle(process);
            continue;
        }
        std::array<wchar_t, kMaxImagePathChars> buffer{};
        auto length = static_cast<DWORD>(buffer.size());
        const bool named = ::QueryFullProcessImageNameW(process, 0, buffer.data(), &length) !=
                           FALSE;
        ::CloseHandle(process);
        paths.append(named ? QString::fromWCharArray(buffer.data(), static_cast<int>(length))
                           : QString());
    }
    return paths;
}

std::expected<void, QString> WindowsProcessJob::terminate() {
    if (m_job == nullptr) {
        return std::unexpected(QStringLiteral("Windows process Job is closed"));
    }
    if (m_api.terminate_job(m_job, kWindowsProcessJobFailureExitCode) == FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Terminate Windows process Job"), error));
    }
    return {};
}

std::expected<void, QString> WindowsProcessJob::closeEmpty() {
    if (m_job == nullptr) {
        return {};
    }
    if (m_installed_process != nullptr) {
        return std::unexpected(
            QStringLiteral("Windows process Job launch hook is still installed"));
    }
    const auto observed = accounting();
    if (!observed) {
        return std::unexpected(observed.error());
    }
    if (observed->active_processes != 0) {
        return std::unexpected(QStringLiteral("Windows process Job still has %1 active processes")
                                   .arg(observed->active_processes));
    }
    destroyLaunchAttributes();
    // The watch reads m_job, so it is joined before the handle can close.
    stopProcessWatch();
    return checkedClose();
}

std::expected<void, QString> WindowsProcessJob::checkedClose() {
    if (m_job == nullptr) {
        return {};
    }
    if (m_api.close_handle(m_job) == FALSE) {
        const DWORD error = m_api.last_error();
        return std::unexpected(
            nativeFailure(QStringLiteral("Close empty Windows process Job"), error));
    }
    m_job = nullptr;
    m_job_values[0] = nullptr;
    return {};
}

void WindowsProcessJob::destroyLaunchAttributes() noexcept {
    if (m_attribute_list != nullptr) {
        m_api.delete_attributes(m_attribute_list);
        m_attribute_list = nullptr;
    }
    m_attribute_storage.clear();
}

WindowsProcessJob::~WindowsProcessJob() {
    // Invariant, not a cleanup outcome: the installed modifier captures this object, so a QProcess
    // still holding it would call into freed memory on its next start(). Every owner pairs
    // installOn() with completeLaunch() before it can let the Job go.
    if (m_installed_process != nullptr) {
        failFast(QStringLiteral("Windows process Job destroyed with launch hook installed"));
    }
    destroyLaunchAttributes();
    stopProcessWatch();
    if (m_job == nullptr) {
        return;
    }
    // Report, then close (owner decision 2026-10-24). Every Job is created with
    // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, so closing this last handle terminates any member that is
    // still alive: closing is the safe outcome even when cleanup was never proved. These used to be
    // qFatal, which turned a member that outlived a deadline -- or one failed query -- into a
    // crash.
    const auto observed = accounting();
    if (!observed) {
        logError(
            "Windows process Job destroyed without a membership proof ({}); closing it so "
            "kill-on-close ends any remaining member",
            observed.error().toStdString());
    } else if (observed->active_processes != 0) {
        logError(
            "Windows process Job destroyed with {} active processes; closing it so "
            "kill-on-close ends them",
            observed->active_processes);
    }
    const auto closed = checkedClose();
    if (!closed) {
        // Nothing further can be done with a handle CloseHandle refused; the OS closes it, and
        // fires kill-on-close, when this process exits.
        logError("Windows process Job handle could not be closed at destruction: {}",
                 closed.error().toStdString());
    }
}

[[noreturn]] void WindowsProcessJob::failFast(const QString& error) noexcept {
    qFatal("%s", qPrintable(error));
}

ContainedProcessJob::ContainedProcessJob(std::unique_ptr<WindowsProcessJob> job, QProcess& process)
    : QObject(&process), m_job(std::move(job)) {
    setObjectName(QString::fromLatin1(kContainedProcessJobName));
}

std::expected<void, QString> ContainedProcessJob::containBeforeStart(QProcess& process) {
    auto created = WindowsProcessJob::create();
    if (!created) {
        return std::unexpected(created.error());
    }
    if (auto installed = (*created)->installOn(process); !installed) {
        return installed;
    }
    new ContainedProcessJob(std::move(*created), process);
    return {};
}

std::expected<void, QString> ContainedProcessJob::completeAfterStart(QProcess& process,
                                                                     bool started) {
    const auto* const holder = dynamic_cast<const ContainedProcessJob*>(process.findChild<QObject*>(
        QString::fromLatin1(kContainedProcessJobName), Qt::FindDirectChildrenOnly));
    if (holder == nullptr) {
        process.kill();
        return std::unexpected(QStringLiteral("the process was started without its Job"));
    }
    auto completed = holder->m_job->completeLaunch(process, started);
    if (!completed) {
        process.kill();
    }
    return completed;
}

}  // namespace sak
