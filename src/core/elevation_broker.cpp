// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file elevation_broker.cpp
/// @brief Implements the ElevationBroker -- client-side IPC with elevated helper

#include "sak/elevation_broker.h"

#include "sak/elevation_manager.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QThread>

#include <array>
#include <chrono>
#include <utility>

#include <windows.h>

#include <shellapi.h>
#pragma comment(lib, "shell32.lib")

namespace sak {

namespace {
constexpr int kHelperExitWaitMs = kTimerStatusBriefMs;
// A reused helper must have at least this long left before its idle timeout, so the request
// sent next is read long before the helper could decide the client went away.
constexpr qint64 kHelperReuseMarginMs = 30'000;

qint64 monotonicMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The session broker lives behind a heap pointer that is never freed, so neither it nor its
// lock is torn down by static destruction while a worker could still reach it. The broker
// itself is shut down by a Qt post routine, while the logger and Qt are still alive.
std::mutex& sessionBrokerMutex() {
    static auto* mutex = new std::mutex();
    return *mutex;
}

std::shared_ptr<ElevationBroker>& sessionBrokerSlot() {
    static auto* slot = new std::shared_ptr<ElevationBroker>();
    return *slot;
}

void shutdownSessionBroker() {
    std::shared_ptr<ElevationBroker> broker;
    {
        const std::scoped_lock lock(sessionBrokerMutex());
        broker = std::move(sessionBrokerSlot());
    }
    if (broker) {
        broker->shutdown();
    }
}

// Resolve the full image path of a process by PID via PROCESS_QUERY_LIMITED_INFORMATION.
// Returns an empty string on any failure so callers fail closed.
QString processImagePath(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (proc == nullptr) {
        sak::logWarning("ElevationBroker: OpenProcess({}) failed: {}", pid, GetLastError());
        return {};
    }
    std::array<wchar_t, MAX_PATH> buffer{};
    DWORD size = MAX_PATH;
    const BOOL ok = QueryFullProcessImageNameW(proc, 0, buffer.data(), &size);
    CloseHandle(proc);
    if (ok == 0) {
        sak::logWarning("ElevationBroker: QueryFullProcessImageNameW failed: {}", GetLastError());
        return {};
    }
    return QString::fromWCharArray(buffer.data(), static_cast<int>(size));
}

// Every kPipeConnectProgressMs of the wait for the helper's pipe, say so: a slow USB drive or a
// first virus scan of the helper can take most of the 30 s, and the log should show the wait.
void logHelperStartWait(int elapsed_ms) {
    if (elapsed_ms % kPipeConnectProgressMs == 0 && elapsed_ms < kPipeConnectTimeoutMs) {
        sak::logInfo(
            "ElevationBroker: still waiting for the administrator helper to start ({} s of {} s)",
            elapsed_ms / kMillisecondsPerSecond,
            kPipeConnectTimeoutMs / kMillisecondsPerSecond);
    }
}
}  // namespace

// ======================================================================
// Construction / Destruction
// ======================================================================

ElevationBroker::ElevationBroker(QObject* parent) : QObject(parent) {}

ElevationBroker::~ElevationBroker() {
    shutdown();
}

// ======================================================================
// Public API
// ======================================================================

bool ElevationBroker::isConnected() const {
    return m_pipe_handle.load(std::memory_order_acquire) != INVALID_HANDLE_VALUE;
}

std::shared_ptr<ElevationBroker> ElevationBroker::sessionBroker() {
    const std::scoped_lock lock(sessionBrokerMutex());
    auto& slot = sessionBrokerSlot();
    if (!slot) {
        slot = std::make_shared<ElevationBroker>();
        if (const auto* app = QCoreApplication::instance()) {
            // First use is usually on a worker thread; give the broker the application
            // thread's affinity so the post-routine teardown runs on the thread that owns it.
            slot->moveToThread(app->thread());
            qAddPostRoutine(&shutdownSessionBroker);
        }
    }
    return slot;
}

bool ElevationBroker::helperReusable(bool helper_alive, qint64 idle_ms) {
    return helper_alive && idle_ms >= 0 && idle_ms < kHelperTimeoutMs - kHelperReuseMarginMs;
}

void ElevationBroker::noteHelperActivity() {
    m_last_activity_ms.store(monotonicMs(), std::memory_order_release);
}

qint64 ElevationBroker::helperIdleMs() const {
    return monotonicMs() - m_last_activity_ms.load(std::memory_order_acquire);
}

void ElevationBroker::retireStaleHelper() {
    if (!isConnected() || helperReusable(isHelperAlive(), helperIdleMs())) {
        return;
    }
    // Sending a task to a helper that has exited, or is about to exit on its idle timeout,
    // fails at best and at worst is read by nobody after a destructive step was requested.
    // Retire it and let ensureConnected() start a fresh one (one new UAC prompt).
    sak::logInfo("ElevationBroker: retiring helper idle for {} ms; starting a new one",
                 helperIdleMs());
    shutdown();
}

bool ElevationBroker::refreshConnectedHelper() {
    bool not_in_flight = false;
    if (!m_task_in_flight.compare_exchange_strong(not_in_flight, true, std::memory_order_acq_rel)) {
        return false;  // a task is running: its own messages keep the helper awake
    }
    const auto release_flight =
        qScopeGuard([this] { m_task_in_flight.store(false, std::memory_order_release); });
    // Checked under the single-flight flag, so nothing can retire or start a helper in between.
    // Never ensureConnected(): a refresh that started a helper would be a UAC prompt nobody asked
    // for.
    if (!isConnected() || !helperReusable(isHelperAlive(), helperIdleMs())) {
        return false;
    }
    const QString task_id = QString::fromLatin1(kHelperKeepAliveTaskId);
    if (!sendRaw(buildTaskRequest(task_id, QJsonObject{}))) {
        sak::logError("ElevationBroker: failed to send the keepalive task");
        cleanup();
        return false;
    }
    setCurrentTaskId(task_id);
    const auto result = awaitTaskResult(task_id);
    return result.has_value() && result->success;
}

auto ElevationBroker::executeTask(const QString& task_id,
                                  const QString& /*unused*/,
                                  const QJsonObject& payload)
    -> std::expected<ElevatedTaskResult, sak::error_code> {
    // Fail closed on a nameless task: no helper handler can ever match it, so
    // launching the helper (and its UAC prompt) would only end in a rejection.
    if (task_id.isEmpty()) {
        sak::logError("ElevationBroker: refusing to execute a task with an empty id");
        return std::unexpected(sak::error_code::invalid_argument);
    }

    sak::logInfo("ElevationBroker: executing task '{}'", task_id.toStdString());

    // Single-flight: the byte-mode pipe carries exactly one transaction at a time. A
    // second concurrent executeTask would interleave frames and consume the other's
    // replies, so refuse re-entry fail-closed rather than corrupt the wire protocol.
    bool not_in_flight = false;
    if (!m_task_in_flight.compare_exchange_strong(not_in_flight, true, std::memory_order_acq_rel)) {
        sak::logError("ElevationBroker: refusing task '{}'; another elevated task is in flight",
                      task_id.toStdString());
        return std::unexpected(sak::error_code::invalid_operation);
    }
    struct FlightGuard {
        std::atomic<bool>* flag;
        ~FlightGuard() { flag->store(false, std::memory_order_release); }
    } flight_guard{&m_task_in_flight};

    retireStaleHelper();
    if (!isConnected()) {
        auto conn = ensureConnected();
        if (!conn) {
            return std::unexpected(conn.error());
        }
    }

    // Serialize the request and bound its size BEFORE sending -- the payload can carry
    // AI-planned arguments -- then send. Publish the current task id only AFTER the
    // request is on the wire, so a cancel cannot race ahead of the task it names.
    const QByteArray request = buildTaskRequest(task_id, payload);
    if (std::cmp_greater(request.size(), kPipeMaxPayload)) {
        sak::logError("ElevationBroker: task '{}' request too large: {} bytes",
                      task_id.toStdString(),
                      request.size());
        return std::unexpected(sak::error_code::invalid_argument);
    }
    if (!sendRaw(request)) {
        sak::logError("ElevationBroker: failed to send task request");
        cleanup();
        return std::unexpected(sak::error_code::helper_connection_failed);
    }
    setCurrentTaskId(task_id);

    // Read messages until we get a result or error. This method is deliberately
    // synchronous and does not spin a nested Qt event loop; callers that need UI
    // responsiveness must dispatch it from a worker thread.
    return awaitTaskResult(task_id);
}

auto ElevationBroker::awaitTaskResult(const QString& task_id)
    -> std::expected<ElevatedTaskResult, sak::error_code> {
    while (true) {
        auto msg = readMessage();
        if (!msg) {
            sak::logError("ElevationBroker: lost connection during task");
            cleanup();
            return std::unexpected(sak::error_code::helper_crashed);
        }

        if (pipeMessageKeepsTaskAlive(msg->type)) {
            if (msg->type == PipeMessageType::ProgressUpdate) {
                const int percent = msg->json["percent"].toInt(0);
                const QString status = msg->json["status"].toString();
                Q_EMIT progressUpdated(percent, status);
            }
            continue;
        }

        return handleTaskMessage(*msg, task_id);
    }
}

auto ElevationBroker::ensureConnected() -> std::expected<void, sak::error_code> {
    auto launch = launchHelper();
    if (!launch) {
        return std::unexpected(launch.error());
    }

    auto conn = connectPipe();
    if (!conn) {
        cleanup();
        return std::unexpected(conn.error());
    }

    auto ready = readMessage();
    if (!ready || ready->type != PipeMessageType::Ready) {
        sak::logError("ElevationBroker: helper did not send Ready message");
        cleanup();
        return std::unexpected(sak::error_code::helper_connection_failed);
    }
    sak::logInfo("ElevationBroker: helper is ready");
    Q_EMIT helperReady();
    return {};
}

auto ElevationBroker::handleTaskMessage(const PipeMessage& msg, const QString& task_id)
    -> std::expected<ElevatedTaskResult, sak::error_code> {
    if (msg.type == PipeMessageType::TaskResult) {
        ElevatedTaskResult result;
        result.success = msg.json["success"].toBool(false);
        result.data = msg.json["data"].toObject();
        result.error_message = result.data.value(QStringLiteral("error_message")).toString();
        setCurrentTaskId(QString());
        sak::logInfo("ElevationBroker: task '{}' completed (success={})",
                     task_id.toStdString(),
                     result.success);
        return result;
    }

    if (msg.type == PipeMessageType::TaskError) {
        ElevatedTaskResult result;
        result.success = false;
        result.error_message = msg.json["message"].toString();
        setCurrentTaskId(QString());
        const int code = msg.json["code"].toInt(0);
        sak::logError("ElevationBroker: task '{}' failed: {} (code {})",
                      task_id.toStdString(),
                      result.error_message.toStdString(),
                      code);
        return result;
    }

    sak::logWarning("ElevationBroker: unexpected message type {}", static_cast<int>(msg.type));
    // A protocol violation desynchronizes the pipe; tear the connection down so the next
    // task starts from a clean, re-authenticated helper rather than reusing a stream
    // whose framing we can no longer trust.
    cleanup();
    return std::unexpected(sak::error_code::helper_connection_failed);
}

void ElevationBroker::setCurrentTaskId(const QString& id) {
    const std::scoped_lock lock(m_task_state_mutex);
    m_current_task_id = id;
}

void ElevationBroker::cancelCurrentTask() {
    // Snapshot the id under the lock: this runs on the GUI thread while the
    // worker thread may be clearing it in handleTaskMessage/cleanup.
    QString task_id;
    {
        const std::scoped_lock lock(m_task_state_mutex);
        task_id = m_current_task_id;
    }
    if (!isConnected() || task_id.isEmpty()) {
        return;
    }

    const QByteArray cancel = buildCancelRequest(task_id);
    if (!sendRaw(cancel)) {
        sak::logWarning("ElevationBroker: cancel send failed for '{}'", task_id.toStdString());
    } else {
        sak::logInfo("ElevationBroker: cancel requested for '{}'", task_id.toStdString());
    }
}

void ElevationBroker::shutdown() {
    if (isConnected()) {
        const QByteArray msg = buildShutdown();
        if (!sendRaw(msg)) {
            sak::logWarning("ElevationBroker: shutdown send failed; tearing down anyway");
        } else {
            sak::logInfo("ElevationBroker: shutdown sent to helper");
        }
    }
    cleanup();
}

// ======================================================================
// Private -- Helper Launch
// ======================================================================

auto ElevationBroker::launchHelper() -> std::expected<void, sak::error_code> {
    auto helper_path = findHelperPath();
    if (!helper_path) {
        return std::unexpected(helper_path.error());
    }

    // Security brief 4c/4d: before anything runs as administrator, every program file in the
    // folder (the helper among them) passes program_integrity's policy and is held until the
    // helper is gone, so a file planted or swapped on the stick never runs elevated.
    auto hold = program_integrity::ProgramHold::verify(QCoreApplication::applicationDirPath());
    if (!hold) {
        program_integrity::reportRefusal(hold.error());
        return std::unexpected(hold.error().file.isEmpty()
                                   ? sak::error_code::program_check_failed
                                   : sak::error_code::untrusted_program_file);
    }
    m_program_hold = std::move(*hold);

    // Generate unique pipe name for this session
    m_pipe_name = generatePipeName();

    sak::logInfo("ElevationBroker: launching helper at '{}' with pipe '{}'",
                 helper_path->toStdString(),
                 m_pipe_name.toStdString());

    // Pass pipe name and parent PID as arguments
    const QString args = QString("--pipe \"%1\" --parent-pid %2")
                             .arg(m_pipe_name)
                             .arg(QCoreApplication::applicationPid());

    // The app's one UAC request (ElevationManager::launchElevated); a declined prompt comes back
    // as elevation_denied.
    const auto launched =
        ElevationManager::launchElevated(helper_path->toStdWString(), args.toStdWString(), SW_HIDE);
    if (!launched) {
        m_program_hold = program_integrity::ProgramHold();  // nothing started: let go now
        return std::unexpected(launched.error());
    }

    {
        // Publish the launched-helper handle under m_send_mutex -- the same lock cleanup()
        // nulls+closes it under, and isHelperAlive() reads it under -- so a concurrent GUI/AI
        // shutdown() can never race this write of the raw HANDLE.
        const std::scoped_lock lock(m_send_mutex);
        m_helper_process = static_cast<HANDLE>(*launched);
    }
    sak::logInfo("ElevationBroker: helper launched successfully");
    return {};
}

// ======================================================================
// Private -- Named Pipe Connection
// ======================================================================

auto ElevationBroker::connectPipe() -> std::expected<void, sak::error_code> {
    const std::wstring wide_name = m_pipe_name.toStdWString();

    // Wait for the helper to create the pipe (with timeout)
    constexpr int kRetryIntervalMs = 100;
    int elapsed = 0;

    while (elapsed < kPipeConnectTimeoutMs) {
        auto* const handle = CreateFileW(wide_name.c_str(),
                                         GENERIC_READ | GENERIC_WRITE,
                                         0,
                                         nullptr,
                                         OPEN_EXISTING,
                                         SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                                         nullptr);

        if (handle != INVALID_HANDLE_VALUE) {
            // Before trusting the pipe, prove its server IS the helper we launched.
            // An attacker could have raced us to create a pipe of this name; the
            // per-session nonce makes that hard, but we still fail closed on mismatch.
            // Verify on the LOCAL handle and publish it to m_pipe_handle only AFTER
            // identity is bound, so a concurrent shutdown/cancel cannot write into an
            // unverified (possibly squatted) pipe. Opening with SECURITY_IDENTIFICATION
            // also denies the server the right to impersonate this client.
            auto verified = verifyPipeServer(handle);
            if (!verified) {
                CloseHandle(handle);
                return std::unexpected(verified.error());
            }
            // Set pipe to byte mode
            DWORD mode = PIPE_READMODE_BYTE;
            SetNamedPipeHandleState(handle, &mode, nullptr, nullptr);
            m_pipe_handle.store(handle, std::memory_order_release);
            sak::logInfo("ElevationBroker: connected to pipe");
            return {};
        }

        DWORD const error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PIPE_BUSY) {
            sak::logError("ElevationBroker: pipe connect error: {}", error);
            return std::unexpected(sak::error_code::helper_connection_failed);
        }

        // Check if helper process is still alive. Read the raw handle under m_send_mutex (the
        // same lock cleanup() nulls+closes it under) so a concurrent shutdown() cannot race
        // this read; a nulled handle short-circuits to "not crashed" and the loop retries.
        {
            const std::scoped_lock lock(m_send_mutex);
            DWORD exit_code = 0;
            if (m_helper_process != nullptr &&
                (GetExitCodeProcess(m_helper_process, &exit_code) != 0) &&
                exit_code != STILL_ACTIVE) {
                sak::logError("ElevationBroker: helper exited with code {}", exit_code);
                return std::unexpected(sak::error_code::helper_crashed);
            }
        }

        QThread::msleep(kRetryIntervalMs);
        elapsed += kRetryIntervalMs;
        logHelperStartWait(elapsed);
    }

    sak::logError("ElevationBroker: pipe connection timed out");
    return std::unexpected(sak::error_code::elevation_timeout);
}

auto ElevationBroker::verifyPipeServer(HANDLE handle) -> std::expected<void, sak::error_code> {
    ULONG server_pid = 0;
    if (GetNamedPipeServerProcessId(handle, &server_pid) == 0) {
        sak::logError("ElevationBroker: GetNamedPipeServerProcessId failed: {}", GetLastError());
        return std::unexpected(sak::error_code::helper_connection_failed);
    }
    qint64 expected_pid = 0;
    {
        // Read the raw helper handle under m_send_mutex (the lock cleanup() nulls it under) so a
        // concurrent shutdown() cannot race this read; a nulled handle yields PID 0, which
        // serverPidMatchesHelper() rejects fail-closed.
        const std::scoped_lock lock(m_send_mutex);
        expected_pid = static_cast<qint64>(GetProcessId(m_helper_process));
    }
    if (!serverPidMatchesHelper(expected_pid, static_cast<qint64>(server_pid))) {
        sak::logError("ElevationBroker: pipe server PID {} does not match launched helper PID {}",
                      server_pid,
                      expected_pid);
        return std::unexpected(sak::error_code::helper_connection_failed);
    }
    return verifyServerImage(server_pid);
}

auto ElevationBroker::verifyServerImage(ULONG server_pid) -> std::expected<void, sak::error_code> {
    // Bind identity to the image too: the server MUST run from the helper executable
    // we resolved, not merely hold the expected PID. Fail closed if either path is
    // unresolvable.
    auto expected_image = findHelperPath();
    if (!expected_image) {
        return std::unexpected(expected_image.error());
    }
    const QString server_image = processImagePath(static_cast<DWORD>(server_pid));
    if (!imagePathsMatch(*expected_image, server_image)) {
        sak::logError("ElevationBroker: pipe server image '{}' does not match helper '{}'",
                      server_image.toStdString(),
                      expected_image->toStdString());
        return std::unexpected(sak::error_code::helper_connection_failed);
    }
    return {};
}

// ======================================================================
// Private -- Pipe I/O
// ======================================================================

bool ElevationBroker::sendRaw(const QByteArray& data) {
    // Serialize every pipe write: the worker thread sends the task request while
    // the GUI thread may send a cancel frame; interleaved WriteFile calls on a
    // byte-mode pipe would corrupt the framing.
    const std::scoped_lock lock(m_send_mutex);
    auto* const handle = m_pipe_handle.load(std::memory_order_acquire);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }

    DWORD bytes_written = 0;
    BOOL const ok = WriteFile(
        handle, data.constData(), static_cast<DWORD>(data.size()), &bytes_written, nullptr);

    const bool sent = (ok != 0) && static_cast<int>(bytes_written) == data.size();
    if (sent) {
        noteHelperActivity();
    }
    return sent;
}

auto ElevationBroker::readMessage() -> std::expected<PipeMessage, sak::error_code> {
    // Read header: 4 bytes length + 1 byte type
    // The first byte may take the read limit; once a frame has started, all of it must arrive
    // within one kPipeIoTimeoutMs (security brief item 5).
    std::array<char, kPipeHeaderSize> header{};
    if (!readExact(header.data(), 1, QDeadlineTimer(kPipeIoTimeoutMs))) {
        return std::unexpected(sak::error_code::helper_connection_failed);
    }
    const QDeadlineTimer frame_deadline(kPipeIoTimeoutMs);
    if (!readExact(header.data() + 1, kPipeHeaderSize - 1, frame_deadline)) {
        return std::unexpected(sak::error_code::helper_connection_failed);
    }

    // Cast each byte to uint32_t BEFORE shifting: a bare uint8_t promotes to signed int,
    // and shifting the high byte left by 24 would be signed and (pre-C++20) UB. Unsigned
    // 32-bit shifts are always well-defined here.
    const uint32_t payload_len =
        static_cast<uint32_t>(static_cast<uint8_t>(header.at(kPipeFrameLengthByte0))) |
        (static_cast<uint32_t>(static_cast<uint8_t>(header.at(kPipeFrameLengthByte1)))
         << kPipeFrameByteShift1) |
        (static_cast<uint32_t>(static_cast<uint8_t>(header.at(kPipeFrameLengthByte2)))
         << kPipeFrameByteShift2) |
        (static_cast<uint32_t>(static_cast<uint8_t>(header.at(kPipeFrameLengthByte3)))
         << kPipeFrameByteShift3);

    const auto type =
        static_cast<PipeMessageType>(static_cast<uint8_t>(header.at(kPipeFrameTypeByte)));

    if (payload_len > kPipeMaxPayload) {
        sak::logError("ElevationBroker: message too large: {} bytes", payload_len);
        return std::unexpected(sak::error_code::helper_connection_failed);
    }

    QByteArray payload;
    if (payload_len > 0) {
        payload.resize(static_cast<int>(payload_len));
        if (!readExact(payload.data(), static_cast<int>(payload_len), frame_deadline)) {
            return std::unexpected(sak::error_code::helper_connection_failed);
        }
    }

    noteHelperActivity();
    return parsePayload(type, payload);
}

bool ElevationBroker::readExact(char* buffer, int size, const QDeadlineTimer& deadline) {
    if (m_pipe_handle.load(std::memory_order_acquire) == INVALID_HANDLE_VALUE) {
        return false;
    }
    return readPipeBytesBefore(
        buffer, size, deadline, [this](char* into, int wanted, int /*remaining_ms*/) {
            const DWORD available = peekAvailable();
            if (available == 0) {
                return isHelperAlive() ? 0 : -1;
            }
            const DWORD to_read = std::min(static_cast<DWORD>(wanted), available);
            DWORD bytes_read = 0;
            // Pin the handle across the ReadFile under m_send_mutex: cleanup() stores INVALID
            // and CloseHandle under the same lock, so the close cannot land between this load
            // and the ReadFile. peekAvailable() already reported data, so this read does not
            // block long enough to starve a concurrent cancel (which sends between polls).
            const std::scoped_lock lock(m_send_mutex);
            auto* const handle = m_pipe_handle.load(std::memory_order_acquire);
            if (handle == INVALID_HANDLE_VALUE ||
                ReadFile(handle, into, to_read, &bytes_read, nullptr) == 0) {
                return -1;
            }
            return static_cast<int>(bytes_read);
        });
}

DWORD ElevationBroker::peekAvailable() const {
    DWORD available = 0;
    // Pin the handle across PeekNamedPipe under m_send_mutex so a concurrent
    // cleanup() close (which holds the same lock) cannot tear it mid-peek.
    const std::scoped_lock lock(m_send_mutex);
    auto* const handle = m_pipe_handle.load(std::memory_order_acquire);
    if (handle == INVALID_HANDLE_VALUE ||
        (PeekNamedPipe(handle, nullptr, 0, nullptr, &available, nullptr) == 0)) {
        return 0;
    }
    return available;
}

bool ElevationBroker::isHelperAlive() const {
    // Read m_helper_process under m_send_mutex so cleanup()'s CloseHandle+null (which
    // holds the same lock) cannot land between this null-check and GetExitCodeProcess.
    // This method is only ever called outside the lock (from readExact's poll), so the
    // acquisition never recurses.
    const std::scoped_lock lock(m_send_mutex);
    DWORD exit_code = 0;
    return m_helper_process == nullptr || GetExitCodeProcess(m_helper_process, &exit_code) == 0 ||
           exit_code == STILL_ACTIVE;
}

// ======================================================================
// Private -- Cleanup
// ======================================================================

void ElevationBroker::cleanup() {
    HANDLE proc_to_close = nullptr;
    {
        // Close the pipe handle under the SAME lock sendRaw() holds. cancelCurrentTask()
        // can drive sendRaw() from a different thread (the GUI/AI thread) than the one
        // running the task loop that calls cleanup() on a lost connection; without this
        // lock CloseHandle could land between sendRaw's INVALID_HANDLE_VALUE check and its
        // WriteFile, writing to a closed (possibly reused) handle -- a data race on a
        // non-atomic HANDLE. Holding m_send_mutex serializes the close against any write.
        const std::scoped_lock lock(m_send_mutex);
        auto* const handle = m_pipe_handle.load(std::memory_order_acquire);
        if (handle != INVALID_HANDLE_VALUE) {
            // Invalidate BEFORE closing so a concurrent lock-free reader
            // (readExact/peek) loads INVALID and bails rather than racing the
            // close on the same handle value.
            m_pipe_handle.store(INVALID_HANDLE_VALUE, std::memory_order_release);
            CloseHandle(handle);
        }
        // Publish the helper handle as gone under the SAME lock isHelperAlive() reads it,
        // then close it outside the lock. A worker thread polling isHelperAlive() during
        // its read loop can otherwise race this teardown and call GetExitCodeProcess on a
        // closed (possibly reused) handle -- a use-after-free.
        proc_to_close = m_helper_process;
        m_helper_process = nullptr;
    }
    if (proc_to_close != nullptr) {
        // Give the helper a moment to exit cleanly
        WaitForSingleObject(proc_to_close, kHelperExitWaitMs);
        CloseHandle(proc_to_close);
    }
    // The helper is gone (or was never started): its program files may be let go.
    m_program_hold = program_integrity::ProgramHold();
    m_pipe_name.clear();
    setCurrentTaskId(QString());
    Q_EMIT helperDisconnected();
}

// ======================================================================
// Private -- Utility
// ======================================================================

auto ElevationBroker::findHelperPath() -> std::expected<QString, sak::error_code> {
    const QString app_dir = QCoreApplication::applicationDirPath();
    QString helper = QDir(app_dir).filePath("sak_elevated_helper.exe");

    // Fail closed: the helper must be a real regular file, not a directory and not a
    // reparse point (symlink/junction) that could redirect the elevated launch to an
    // attacker-controlled image. This does not replace image-identity verification of
    // the running server (verifyServerImage), it hardens the launch target itself.
    const QFileInfo helper_info(helper);
    if (!helper_info.exists() || !helper_info.isFile() || helper_info.isSymLink()) {
        sak::logError("ElevationBroker: helper is missing or not a regular file at '{}'",
                      helper.toStdString());
        return std::unexpected(sak::error_code::file_not_found);
    }
    return helper;
}

}  // namespace sak
