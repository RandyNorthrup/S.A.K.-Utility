// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QJsonObject>
#include <QMutex>
#include <QPointer>
#include <QProcessEnvironment>
#include <QString>
#include <QThread>
#include <QVector>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

class AiMcpStdioSessionTests;
class AiMcpSessionPoolTests;
class QDeadlineTimer;
class QIODevice;

namespace sak {
class WindowsProcessJob;
}

/// @file ai_mcp_stdio_session.h
/// @brief A persistent Model Context Protocol stdio session. The server process stays alive across
/// calls: it pays the spawn + initialize cost once, exposes tools/list discovery, and then serves
/// many tools/call requests over the same stdin/stdout pipe.
namespace sak::ai {

/// Polled from the calling thread while a tools/call is in flight. Returning true cancels the
/// call: the server's whole process family is terminated through its kill-on-close Job, so the
/// call returns promptly instead of running out its timeout, and a tool still executing on the
/// server cannot finish after its caller gave up on it.
using AiMcpCancelCheck = std::function<bool()>;

/// One pooled MCP stdio tool-call request.
struct AiMcpStdioCallRequest {
    QString command;
    QString tool_name;
    QJsonObject arguments;
    QProcessEnvironment environment;
    int timeout_ms{0};
    /// Optional; applies to tools/call. Must be safe to call from the calling thread.
    AiMcpCancelCheck should_cancel;
    /// The folder @p command must really lie in (the application folder, for a bundled server).
    /// See AiMcpSessionConfig::trusted_root.
    QString trusted_root;
};

/// One tool advertised by an MCP server's tools/list response.
struct AiMcpToolDescriptor {
    QString name;
    QString description;
    QJsonObject input_schema;
};

/// One validated page from an MCP tools/list result.
struct AiMcpToolsListPage {
    QVector<AiMcpToolDescriptor> tools;
    QString next_cursor;
};

/// S.A.K.'s own win32 MCP server (sak_utility.exe in MCP mode) starts no process of its own.
inline constexpr int kAiMcpOwnServerActiveProcessLimit = 1;
/// Default cap for any other stdio server (node, npx, uvx, ...): room for a launcher, its runtime
/// and a few helpers. Configurable (AiMcpSessionPool::processLimitSettingsFrom).
inline constexpr int kAiMcpExternalActiveProcessLimit = 16;
/// Spawn-rate window, after prior research's resource-tree spawn cap and window (MIT, same owner):
/// a server whose family starts more than this many processes within the window is stopped.
inline constexpr int kAiMcpSpawnRateLimit = 64;
inline constexpr std::chrono::milliseconds kAiMcpSpawnRateWindow{15'000};

/// Process containment for one MCP server's kill-on-close Job. A session never runs uncapped:
/// values the Job does not accept (zero, negative, too large) refuse open().
struct AiMcpProcessLimits {
    int active_processes{kAiMcpExternalActiveProcessLimit};
    int spawn_limit{kAiMcpSpawnRateLimit};
    std::chrono::milliseconds spawn_window{kAiMcpSpawnRateWindow};
};

/// Configuration for opening a session against one MCP server executable.
struct AiMcpSessionConfig {
    QString command;
    QProcessEnvironment environment;
    /// Per-request response deadline. Values below a small floor are raised to it
    /// so a caller cannot pass 0 and get an instant timeout.
    int request_timeout_ms{0};
    /// When set, the command file is held from a check that its real path lies in this folder
    /// until the server has started (no_follow::holdFileWithinRoot), and started by that path.
    /// When empty it is still held and started by its real path, with no folder to stay in.
    QString trusted_root;
    /// Names the server in the log and in the error a process-limit stop returns; empty names it
    /// by the command's file name.
    QString server_name;
    AiMcpProcessLimits process_limits{};
};

/// Owns a long-lived MCP server process and issues JSON-RPC requests to it. The
/// process and all QProcess I/O live on a dedicated worker thread; each public
/// method may be called from any thread OTHER than that worker thread. Requests
/// use blocking queued calls through their response deadline; close waits on an
/// owned queued completion through its cleanup deadline.
///
/// Threading contract: open(), listTools(), callTool(), and close() must NOT overlap on one
/// session because worker/thread pointers are not internally locked. Sequential calls from
/// different threads are fine. isOpen() is the one concurrent-safe observation: its process
/// liveness flag is atomic and updated by the worker's exit/error paths.
class AiMcpStdioSession {
public:
    AiMcpStdioSession();
    ~AiMcpStdioSession();

    AiMcpStdioSession(const AiMcpStdioSession&) = delete;
    AiMcpStdioSession& operator=(const AiMcpStdioSession&) = delete;

    /// Starts the server process and runs the initialize / notifications initialized
    /// handshake. Returns a diagnostic if the command is missing, the process cannot
    /// start, or the handshake fails/times out. Calling
    /// open() on an already-open session closes the previous one first.
    [[nodiscard]] std::expected<void, QString> open(const AiMcpSessionConfig& config);

#ifdef SAK_AI_TEST_HOOKS
    /// Test-only (compiled only into tests that define SAK_AI_TEST_HOOKS): replaces
    /// QThread::start for real-allocation observation and launch-failure tests. Set before
    /// open(); an empty function restores normal thread startup.
    void setThreadStarterForTesting(std::function<void(QThread&)> starter);
#endif  // SAK_AI_TEST_HOOKS

    /// True only while the initialized server process remains live.
    [[nodiscard]] bool isOpen() const;

    /// Returns the deadline the session applies to a caller-supplied timeout. The pool uses the
    /// same value in its cache key so two requests with identical effective deadlines cannot
    /// consume separate process/thread slots merely because both supplied sub-minimum values.
    [[nodiscard]] static int effectiveRequestTimeoutMs(int requested_ms);

    /// Follows bounded tools/list pagination and returns the complete advertised tool set. On
    /// malformed pages, cursor cycles, page/tool ceilings, transport failure, or timeout, returns
    /// a diagnostic. An empty vector is a successful empty catalog, not an error sentinel.
    [[nodiscard]] std::expected<QVector<AiMcpToolDescriptor>, QString> listTools();

    /// Sends tools/call and returns the raw JSON-RPC result object (the caller reads
    /// result.content), or a diagnostic on failure. When @p should_cancel turns true while the
    /// call is in flight, the server's process family is terminated through its Job and the call
    /// returns "MCP tool call cancelled"; the session is then no longer open.
    [[nodiscard]] std::expected<QJsonObject, QString> callTool(
        const QString& tool_name,
        const QJsonObject& arguments,
        const AiMcpCancelCheck& should_cancel = {});

    /// Stops the contained process family and joins the worker only after observed cleanup.
    /// Failure retains ownership and refuses further requests; a later close may retry cleanup.
    /// Idempotent. Destruction that cannot prove cleanup logs the diagnostic and transfers the
    /// live worker, process and kill-on-close Job to sak::ContainedProcessQuarantine instead of
    /// destroying them or terminating the application; the child still cannot outlive the app.
    [[nodiscard]] std::expected<void, QString> close();

    /// Strict parser shared by live discovery and parser tests. A page without a tools array, a
    /// malformed descriptor, or a non-string nextCursor is an error, never valid empty discovery.
    [[nodiscard]] static std::expected<AiMcpToolsListPage, QString> parseToolsListPage(
        const QJsonObject& result);

private:
    friend class ::AiMcpStdioSessionTests;
    friend class ::AiMcpSessionPoolTests;
    friend class AiMcpSessionPool;

    class Worker;
    struct PendingCleanup;
    /// Why the server's Job was ended for a process limit. Written once by the Job's watch thread
    /// before it terminates the family; read by whichever thread reports the resulting failure.
    struct ProcessLimitStop {
        mutable QMutex mutex;
        QString reason;
    };
    enum class CancellableDispatch : std::uint8_t {
        NotDispatched,  ///< The worker's event loop refused the call.
        Completed,      ///< The work ran to its own result.
        Cancelled,      ///< Canceled; the work returned after its Job was terminated.
        Abandoned,      ///< Canceled, and the work had not returned within the cleanup bound.
    };
    /// Runs @p work on the worker thread and waits for it on this thread, polling
    /// @p should_cancel; on cancellation the server's Job is terminated from here, which ends the
    /// worker's blocking wait. @p work must keep its own result in shared storage, because an
    /// Abandoned call returns while it is still running.
    [[nodiscard]] CancellableDispatch dispatchCancellable(const std::function<void(Worker&)>& work,
                                                          const AiMcpCancelCheck& should_cancel);
    using JobFactory =
        std::function<std::expected<std::unique_ptr<sak::WindowsProcessJob>, QString>()>;
    [[nodiscard]] std::expected<void, QString> startWorker();
    [[nodiscard]] std::expected<void, QString> closeWithDeadline(const QDeadlineTimer& deadline);
    [[nodiscard]] std::expected<void, QString> cleanupWorkerBeforeJoin(
        const QDeadlineTimer& deadline);
    [[nodiscard]] static std::expected<std::optional<QJsonObject>, QString> drainMatchingLines(
        QIODevice& input,
        int id,
        const QDeadlineTimer& deadline,
        const std::function<QString()>& timeout_message);
    [[nodiscard]] QString closeAfterFailure(const QString& primary_error);
    /// The process-limit stop of the current server, or empty when it was not stopped for one.
    [[nodiscard]] QString processLimitStopReason() const;
    /// @p error, unless the server was stopped for a process limit: then that reason, which is
    /// what the caller needs to hear (the transport error is only its consequence).
    [[nodiscard]] QString stoppedForLimitOr(const QString& error) const;
    /// Moves every retained cleanup obligation (controller, Worker, pending close, liveness flag)
    /// into a new session object and leaves this one closed. Used only after cleanup failed.
    [[nodiscard]] std::unique_ptr<AiMcpStdioSession> takeRetainedOwnership();
    /// Hands a session whose close failed to process-lifetime custody with its diagnostic.
    static void quarantine(std::unique_ptr<AiMcpStdioSession> session, const QString& reason);
    [[nodiscard]] bool isClosed() const;
#ifdef SAK_AI_TEST_HOOKS
    /// Test-only: exposes the actual QObject to friend tests for controlled worker-lifetime faults.
    [[nodiscard]] QObject* workerObjectForTesting() const;
#endif                                    // SAK_AI_TEST_HOOKS
    Worker* m_worker{nullptr};            // deleteLater() on worker-thread finish
    QPointer<QObject> m_worker_liveness;  // Observe proved Worker destruction after join.
    QThread* m_thread{nullptr};
    bool m_join_requested{false};         // Process cleanup proved; only join remains on a retry.
    std::shared_ptr<PendingCleanup> m_pending_cleanup;  // One queued close, retained on timeout.
    std::function<void(QThread&)> m_thread_starter;
    JobFactory m_job_factory;
    // Shared with the Worker, which writes process liveness from its own thread; shared ownership
    // keeps that write target valid when a failed teardown moves the Worker into custody.
    std::shared_ptr<std::atomic_bool> m_open{std::make_shared<std::atomic_bool>(false)};
    // Shared with the Job's watch thread through the Worker, for the same custody reason.
    std::shared_ptr<ProcessLimitStop> m_limit_stop{std::make_shared<ProcessLimitStop>()};
    // Private boundary-test seed, copied into the real Worker before it starts serving requests.
    // Normal sessions always start with zero IDs issued; no public counter override exists.
    int m_initial_request_id_for_testing{0};
};

}  // namespace sak::ai
