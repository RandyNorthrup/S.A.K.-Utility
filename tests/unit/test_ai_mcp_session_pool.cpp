// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_mcp_idle_reaper.h"
#include "sak/ai/ai_mcp_session_pool.h"
#include "sak/ai/ai_provider_gateway.h"
#include "sak/ai/ai_provider_gateway_tool_runner.h"
#include "sak/config_manager.h"
#include "sak/contained_process_quarantine.h"
#include "sak/layout_constants.h"
#include "sak/windows_process_job.h"

#include "../support/ai_mcp_native_fixture.h"
#include "../support/test_hardware_guard.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QProcessEnvironment>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThreadPool>
#include <QTimer>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <concepts>
#include <expected>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace {

namespace native_mcp = sak::testfixtures::mcp;
using native_mcp::failureDiagnostic;
using native_mcp::fakeProcessId;

constexpr auto kFakeMcpModeEnv = "SAK_TEST_MCP_POOL_SERVER_MODE";
constexpr auto kFakeMcpMarkerEnv = "SAK_TEST_MCP_POOL_SERVER_MARKER";
constexpr int kFakeTransportErrorCode = -32'000;
constexpr int kFakeMissingMarkerExitCode = 2;
constexpr int kFakeMarkerCreateExitCode = 3;
constexpr int kFakeProcessLifetimeMs = 10'000;
constexpr UINT kFakeProcessDeadlineExit = 93;
constexpr int kContendedCleanupDeadlineMs = 30;
constexpr int kContendedLockHoldMs = 500;
constexpr int kLockAcquisitionTimeoutMs = 1000;
constexpr auto kLockHolderReadyTimeout = std::chrono::seconds(2);

// Settings a technician could store, and the window the stop test runs under.
constexpr int kConfiguredActiveProcesses = 24;
constexpr int kConfiguredSpawnLimit = 40;
constexpr std::chrono::milliseconds kConfiguredSpawnWindow{9000};
constexpr int kPoolSpawnLimit = 3;
constexpr std::chrono::milliseconds kPoolSpawnWindow{60'000};
constexpr auto kWin32McpModeEnv = "SAK_WIN32_MCP_MODE";
// The ranges the pool accepts for each setting (ai_mcp_session_pool.cpp).
constexpr int kMaxActiveSetting = 1024;
constexpr int kMaxSpawnSetting = 4096;
constexpr int kMinWindowSetting = 1000;
constexpr int kMaxWindowSetting = 3'600'000;

// The Job port of the most recent pooled session, captured as its Job is created.
struct PoolWatchProbe {
    std::atomic<HANDLE> port{nullptr};
    std::atomic<ULONG_PTR> key{0};
    std::atomic_int jobs{0};
};

bool postNewProcesses(const PoolWatchProbe& probe, int count) {
    const HANDLE port = probe.port.load();
    if (port == nullptr) {
        return false;
    }
    for (int posted = 0; posted < count; ++posted) {
        if (::PostQueuedCompletionStatus(
                port, JOB_OBJECT_MSG_NEW_PROCESS, probe.key.load(), nullptr) == FALSE) {
            return false;
        }
    }
    return true;
}

struct FakeServerBehavior {
    bool reject_tool_calls{false};
    bool reject_list_tools{false};
};

struct PoolCleanupObservation {
    std::atomic_bool fail_termination{false};
    // Hung child: TerminateJobObject reports success but nothing dies, so the primary wait
    // runs out its deadline exactly as a child that outlives cleanup under machine load does.
    std::atomic_bool ignore_termination{false};
    std::atomic_int termination_attempts{0};
    std::atomic_int job_handle_closes{0};
    std::atomic<HANDLE> job{nullptr};  // The most recently created Job, for membership checks.
    std::atomic_int controllers_created{0};
    std::atomic_int controllers_finished{0};
    std::atomic_int controllers_destroyed{0};
};

void writeFakeResponse(QTextStream& output, int id, const QJsonObject& result) {
    const QJsonObject response{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                               {QStringLiteral("id"), id},
                               {QStringLiteral("result"), result}};
    output << QString::fromUtf8(QJsonDocument(response).toJson(QJsonDocument::Compact)) << '\n';
    output.flush();
}

void writeFakeError(QTextStream& output, int id, const QString& message) {
    const QJsonObject response{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                               {QStringLiteral("id"), id},
                               {QStringLiteral("error"),
                                QJsonObject{{QStringLiteral("code"), kFakeTransportErrorCode},
                                            {QStringLiteral("message"), message}}}};
    output << QString::fromUtf8(QJsonDocument(response).toJson(QJsonDocument::Compact)) << '\n';
    output.flush();
}

std::expected<FakeServerBehavior, int> fakeServerBehavior(const QString& mode) {
    if (mode == QLatin1String("error-on-first-process") ||
        mode == QLatin1String("list-error-on-first-process")) {
        const QString marker_path = qEnvironmentVariable(kFakeMcpMarkerEnv);
        if (marker_path.isEmpty()) {
            return std::unexpected(kFakeMissingMarkerExitCode);
        }
        if (!QFileInfo::exists(marker_path)) {
            QFile marker(marker_path);
            if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
                return std::unexpected(kFakeMarkerCreateExitCode);
            }
            return FakeServerBehavior{
                .reject_tool_calls = mode == QLatin1String("error-on-first-process"),
                .reject_list_tools = mode == QLatin1String("list-error-on-first-process")};
        }
    }
    return FakeServerBehavior{};
}

void handleFakeRequest(QTextStream& output,
                       const QJsonObject& request,
                       const FakeServerBehavior& behavior) {
    const int id = request.value(QStringLiteral("id")).toInt();
    const QString method = request.value(QStringLiteral("method")).toString();
    if (method == QLatin1String("initialize")) {
        writeFakeResponse(output,
                          id,
                          QJsonObject{
                              {QStringLiteral("protocolVersion"), QStringLiteral("2024-11-05")}});
        return;
    }
    if (method == QLatin1String("tools/call")) {
        const QString tool = request.value(QStringLiteral("params"))
                                 .toObject()
                                 .value(QStringLiteral("name"))
                                 .toString();
        if (tool == QLatin1String("hang")) {
            return;  // Accepted and never answered: a tool stuck on the desktop or network.
        }
        if (tool == QLatin1String("process-id")) {
            const QJsonObject block{{QStringLiteral("type"), QStringLiteral("text")},
                                    {QStringLiteral("text"),
                                     QString::number(QCoreApplication::applicationPid())}};
            writeFakeResponse(output,
                              id,
                              QJsonObject{{QStringLiteral("content"), QJsonArray{block}},
                                          {QStringLiteral("isError"), false}});
            return;
        }
        if (behavior.reject_tool_calls) {
            writeFakeError(output, id, QStringLiteral("forced transport error"));
            return;
        }
        writeFakeResponse(output, id, QJsonObject{{QStringLiteral("content"), QJsonArray{}}});
        return;
    }
    if (method != QLatin1String("tools/list")) {
        return;
    }
    if (behavior.reject_list_tools) {
        writeFakeError(output, id, QStringLiteral("forced list transport error"));
        return;
    }
    writeFakeResponse(output, id, QJsonObject{{QStringLiteral("tools"), QJsonArray{}}});
}

int runFakeMcpServer(const QString& mode) {
    const auto behavior = fakeServerBehavior(mode);
    if (!behavior) {
        return behavior.error();
    }
    QTextStream input(stdin, QIODevice::ReadOnly);
    QTextStream output(stdout, QIODevice::WriteOnly);
    for (;;) {
        const QString line = input.readLine();
        if (line.isNull()) {
            return 0;
        }
        handleFakeRequest(output, QJsonDocument::fromJson(line.toUtf8()).object(), *behavior);
    }
}

template <typename Pool>
concept UsesTypedResults = requires(Pool& pool, const sak::ai::AiMcpStdioCallRequest& request) {
    { pool.callTool(request) } -> std::same_as<std::expected<QJsonObject, QString>>;
    {
        pool.listTools(request)
    } -> std::same_as<std::expected<QVector<sak::ai::AiMcpToolDescriptor>, QString>>;
};

template <typename Pool>
concept CanCallToolWithLegacyReferenceSink =
    requires(Pool& pool, const sak::ai::AiMcpStdioCallRequest& request, QString& error_message) {
        pool.callTool(request, error_message);
    };

template <typename Pool>
concept CanCallToolWithLegacyPointerSink =
    requires(Pool& pool, const sak::ai::AiMcpStdioCallRequest& request, QString* error_message) {
        pool.callTool(request, error_message);
    };

template <typename Pool>
concept CanListToolsWithLegacyReferenceSink =
    requires(Pool& pool, const sak::ai::AiMcpStdioCallRequest& request, QString& error_message) {
        pool.listTools(request, error_message);
    };

template <typename Pool>
concept CanListToolsWithLegacyPointerSink =
    requires(Pool& pool, const sak::ai::AiMcpStdioCallRequest& request, QString* error_message) {
        pool.listTools(request, error_message);
    };

std::expected<qint64, QString> callHealth(sak::ai::AiMcpSessionPool* pool,
                                          const sak::ai::AiMcpStdioCallRequest& request) {
    const auto message = pool->callTool(request);
    if (!message) {
        return std::unexpected(message.error());
    }
    return native_mcp::healthPid(message->value(QStringLiteral("result")).toObject());
}

sak::ai::AiMcpStdioCallRequest builtInPoolRequest(const QString& command,
                                                  const QString& local_app_data,
                                                  native_mcp::SecurityProfile profile) {
    return {.command = command,
            .tool_name = QStringLiteral("health_check"),
            .arguments = QJsonObject{},
            .environment = native_mcp::environment(local_app_data, profile),
            .timeout_ms = native_mcp::kRequestTimeoutMs,
            .should_cancel = nullptr,
            .trusted_root = QString()};
}

std::expected<void, QString> validatePoolRequestsBeforeLaunch(
    const sak::ai::AiMcpStdioCallRequest& read_only_request,
    const QString& read_only_app_data,
    const sak::ai::AiMcpStdioCallRequest& full_request,
    const QString& full_app_data) {
    const auto read_only = native_mcp::validateBeforeLaunch(read_only_request.command,
                                                            read_only_request.environment,
                                                            read_only_app_data,
                                                            native_mcp::SecurityProfile::ReadOnly,
                                                            read_only_request.tool_name);
    if (!read_only) {
        return std::unexpected(read_only.error());
    }
    return native_mcp::validateBeforeLaunch(full_request.command,
                                            full_request.environment,
                                            full_app_data,
                                            native_mcp::SecurityProfile::Full,
                                            full_request.tool_name);
}

struct HealthProcessObservation {
    qint64 pid;
    native_mcp::ProcessGeneration generation;
};

std::expected<HealthProcessObservation, QString> observeHealthProcess(
    sak::ai::AiMcpSessionPool* pool, const sak::ai::AiMcpStdioCallRequest& request) {
    const auto pid = callHealth(pool, request);
    if (!pid) {
        return std::unexpected(pid.error());
    }
    auto generation = native_mcp::ProcessGeneration::observe(*pid);
    if (!generation) {
        return std::unexpected(generation.error());
    }
    const auto alive = generation->isAlive();
    if (!alive) {
        return std::unexpected(alive.error());
    }
    if (!*alive) {
        return std::unexpected(QStringLiteral("Observed health process already exited"));
    }
    return HealthProcessObservation{*pid, std::move(*generation)};
}

sak::ai::AiMcpStdioCallRequest fakePoolRequest(const QString& mode, const QString& marker_path) {
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QString::fromLatin1(kFakeMcpModeEnv), mode);
    environment.insert(QString::fromLatin1(kFakeMcpMarkerEnv), marker_path);
    return {.command = QCoreApplication::applicationFilePath(),
            .tool_name = QStringLiteral("health_check"),
            .arguments = {},
            .environment = environment,
            .timeout_ms = native_mcp::kRequestTimeoutMs,
            .should_cancel = nullptr,
            .trusted_root = QString()};
}

std::expected<qint64, QString> fakeProcessPid(sak::ai::AiMcpSessionPool& pool,
                                              sak::ai::AiMcpStdioCallRequest request) {
    request.tool_name = QStringLiteral("process-id");
    const auto result = pool.callTool(request);
    if (!result) {
        return std::unexpected(result.error());
    }
    const auto payload = result->value(QStringLiteral("result"));
    if (!payload.isObject()) {
        return std::unexpected(QStringLiteral("Fake MCP process-id payload is not an object"));
    }
    return fakeProcessId(payload.toObject());
}

std::expected<native_mcp::ProcessGeneration, QString> observeFakeProcess(
    sak::ai::AiMcpSessionPool& pool, sak::ai::AiMcpStdioCallRequest request) {
    const auto pid = fakeProcessPid(pool, std::move(request));
    if (!pid) {
        return std::unexpected(pid.error());
    }
    return native_mcp::ProcessGeneration::observe(*pid);
}

}  // namespace

class AiMcpSessionPoolTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void keyIsolatesCommandAndEnvironment();
    void keyIsolatesTimeout();
    void keyNormalizesSubminimumTimeout();
    void resultsUseExpectedWithoutLegacyErrorSink();
    void emptyCommandRejected();
    void emptyToolRejectedBeforePoolUse();
    void inheritedEnvironmentRejectedBeforePoolUse();
    void emptySuccessIsDistinctFromFailure();
    void transportFailureDropsSessionBeforeRetry();
    void cancelledCallKillsServerAndNextCallReopens();
    void listFailureDropsSessionBeforeRetry();
    void missingCommandFailsCleanlyAndCloses();
    void builtInMcpReuseAndPolicyIsolation();
    void assistantHealthCheckRunsThroughTheGateway();
    void unattendedDesktopInputNeverReachesThePool();
    void cleanupFailurePreservesSession_data();
    void cleanupFailurePreservesSession();
    void partialCloseAllRetainsFailedEntry();
    void closeAllHonorsContendedLockDeadline_data();
    void closeAllHonorsContendedLockDeadline();
    void destructionQuarantinesUnprovenCleanup_data();
    void destructionQuarantinesUnprovenCleanup();
    void idleReapClosesOnlyIdleSessions();
    void idleReapSkipsAnInFlightCall();
    void idleReapQuarantinesUnprovenCleanup();
    void idleReaperClosesAnIdleServer_butNotABusyOne();
    void idleReaperArmsFromAnyThread_andNotOnceGone();
    void idleReaperStaysArmedUntilItsReapIsHandled();
    void idleReaperArmedDuringAnEmptyReap_stillReapsTheNewServer();
    void ownWin32ServerGetsOneActiveProcessAndOthersTheSetting_data();
    void ownWin32ServerGetsOneActiveProcessAndOthersTheSetting();
    void processLimitSettingsAreReadAndRangeChecked_data();
    void processLimitSettingsAreReadAndRangeChecked();
    void unreadableProcessLimitSettingsRefuseEveryServer();
    void unhealthySettingsStoreRefusesEveryServer();
    void limitStoppedServerIsReportedOnceThenReopened();

private:
    static std::unique_ptr<sak::ai::AiMcpStdioSession> watchedSession(
        const std::shared_ptr<PoolWatchProbe>& probe);
    static std::unique_ptr<sak::ai::AiMcpStdioSession> observedSession(
        const std::shared_ptr<PoolCleanupObservation>& observed);
    static void verifyUnprovenCloseAll(sak::ai::AiMcpSessionPool& pool,
                                       PoolCleanupObservation& observed,
                                       bool hung_child);
    static void verifyBlockedAdmissions(sak::ai::AiMcpSessionPool& pool,
                                        const sak::ai::AiMcpStdioCallRequest& request);
    static sak::ai::AiMcpStdioCallRequest requestWith(const QString& command,
                                                      const QString& security_profile) {
        QProcessEnvironment env;
        env.insert(QStringLiteral("WIN32_MCP_SECURITY_PROFILE"), security_profile);
        return {.command = command,
                .tool_name = QStringLiteral("health_check"),
                .arguments = QJsonObject{},
                .environment = env,
                .timeout_ms = 4000,
                .should_cancel = nullptr,
                .trusted_root = QString()};
    }
};

std::unique_ptr<sak::ai::AiMcpStdioSession> AiMcpSessionPoolTests::observedSession(
    const std::shared_ptr<PoolCleanupObservation>& observed) {
    auto session = std::make_unique<sak::ai::AiMcpStdioSession>();
    session->m_job_factory = [observed]() {
        auto api = sak::WindowsProcessJob::nativeApi();
        const auto native_terminate = api.terminate_job;
        api.terminate_job = [observed, native_terminate](HANDLE job, UINT exit_code) {
            observed->termination_attempts.fetch_add(1);
            if (observed->fail_termination.load()) {
                SetLastError(ERROR_ACCESS_DENIED);
                return FALSE;
            }
            if (observed->ignore_termination.load()) {
                return TRUE;
            }
            return native_terminate(job, exit_code);
        };
        const auto native_create = api.create_job;
        api.create_job = [observed, native_create](LPSECURITY_ATTRIBUTES attributes, LPCWSTR name) {
            const HANDLE job = native_create(attributes, name);
            observed->job.store(job);
            return job;
        };
        const auto native_close = api.close_handle;
        api.close_handle = [observed, native_close](HANDLE handle) {
            // The Job's completion port closes through the same call; count the Job handle only.
            if (handle == observed->job.load()) {
                observed->job_handle_closes.fetch_add(1);
            }
            return native_close(handle);
        };
        return sak::WindowsProcessJob::createWithApi(std::move(api));
    };
    session->setThreadStarterForTesting([observed](QThread& controller) {
        observed->controllers_created.fetch_add(1);
        QObject::connect(
            &controller,
            &QThread::finished,
            &controller,
            [observed]() { observed->controllers_finished.fetch_add(1); },
            Qt::DirectConnection);
        QObject::connect(
            &controller,
            &QObject::destroyed,
            &controller,
            [observed]() { observed->controllers_destroyed.fetch_add(1); },
            Qt::DirectConnection);
        controller.start();
    });
    return session;
}

void AiMcpSessionPoolTests::verifyBlockedAdmissions(sak::ai::AiMcpSessionPool& pool,
                                                    const sak::ai::AiMcpStdioCallRequest& request) {
    auto different_key = request;
    different_key.environment.insert(QStringLiteral("SAK_TEST_POOL_DISTINCT_KEY"),
                                     QStringLiteral("different"));
    const auto repeated_call = pool.callTool(request);
    const auto repeated_list = pool.listTools(request);
    const auto different_call = pool.callTool(different_key);
    const auto different_list = pool.listTools(different_key);
    QVERIFY(!repeated_call);
    QVERIFY(!repeated_list);
    QVERIFY(!different_call);
    QVERIFY(!different_list);
    const QString refusal = QStringLiteral("MCP pool cleanup is unresolved; refusing reuse");
    QCOMPARE(repeated_call.error(), refusal);
    QCOMPARE(repeated_list.error(), refusal);
    QCOMPARE(different_call.error(), refusal);
    QCOMPARE(different_list.error(), refusal);
}

void AiMcpSessionPoolTests::resultsUseExpectedWithoutLegacyErrorSink() {
    using Pool = sak::ai::AiMcpSessionPool;
    QVERIFY(UsesTypedResults<Pool>);
    QVERIFY(!CanCallToolWithLegacyReferenceSink<Pool>);
    QVERIFY(!CanCallToolWithLegacyPointerSink<Pool>);
    QVERIFY(!CanListToolsWithLegacyReferenceSink<Pool>);
    QVERIFY(!CanListToolsWithLegacyPointerSink<Pool>);
}

void AiMcpSessionPoolTests::keyIsolatesCommandAndEnvironment() {
    using Pool = sak::ai::AiMcpSessionPool;
    const auto read_only = requestWith(QStringLiteral("srv.exe"), QStringLiteral("read_only"));
    const auto read_only2 = requestWith(QStringLiteral("srv.exe"), QStringLiteral("read_only"));
    auto full = read_only;
    full.environment.remove(QString::fromLatin1(native_mcp::kSecurityProfileEnvironment));
    const auto other_cmd = requestWith(QStringLiteral("other.exe"), QStringLiteral("read_only"));

    // Same command + same environment -> same session.
    QCOMPARE(Pool::sessionKeyForTesting(read_only), Pool::sessionKeyForTesting(read_only2));
    // Full policy is the ABSENCE of WIN32_MCP_SECURITY_PROFILE. This pure key check changes only
    // that profile field, so different integration-test LOCALAPPDATA roots cannot mask a profile
    // hashing regression.
    QVERIFY(
        !full.environment.contains(QString::fromLatin1(native_mcp::kSecurityProfileEnvironment)));
    QVERIFY(Pool::sessionKeyForTesting(read_only) != Pool::sessionKeyForTesting(full));
    // A different command -> different session.
    QVERIFY(Pool::sessionKeyForTesting(read_only) != Pool::sessionKeyForTesting(other_cmd));

    // INHERIT-FROM-PARENT IS NOT THE SAME AS EMPTY, and the key could not tell them apart:
    // QProcessEnvironment::toStringList() reports an EMPTY list for an inheriting environment,
    // exactly like one that was deliberately emptied. One hands the server every variable this
    // process holds -- including whatever secrets are in it -- and the other hands it none, so a
    // session opened with the full user environment could have been reused for a call that asked
    // for a bare one. Nothing constructs an inheriting environment today, which is why this never
    // fired; the key is the isolation guarantee, so it must hold before something does.
    auto inheriting = read_only;
    inheriting.environment = QProcessEnvironment(QProcessEnvironment::InheritFromParent);
    auto emptied = read_only;
    emptied.environment = QProcessEnvironment();

    QVERIFY(inheriting.environment.toStringList().isEmpty());
    QVERIFY(emptied.environment.toStringList().isEmpty());
    QVERIFY(inheriting.environment.inheritsFromParent());
    QVERIFY(!emptied.environment.inheritsFromParent());
    // Same command, same timeout, both env lists empty -- and still distinct keys.
    QVERIFY(Pool::sessionKeyForTesting(inheriting) != Pool::sessionKeyForTesting(emptied));
    // Each still keys stably to itself, so this is not just "always different".
    QCOMPARE(Pool::sessionKeyForTesting(inheriting), Pool::sessionKeyForTesting(inheriting));
    QCOMPARE(Pool::sessionKeyForTesting(emptied), Pool::sessionKeyForTesting(emptied));
}

void AiMcpSessionPoolTests::keyIsolatesTimeout() {
    using Pool = sak::ai::AiMcpSessionPool;
    const auto base = requestWith(QStringLiteral("srv.exe"), QStringLiteral("read_only"));
    auto longer = base;
    longer.timeout_ms = base.timeout_ms + 1000;

    // Same command + env but a different per-call timeout MUST key to a distinct
    // session, so a later call never inherits the first call's stale timeout.
    QVERIFY(Pool::sessionKeyForTesting(base) != Pool::sessionKeyForTesting(longer));
    // Identical timeout -> same session (reuse still works).
    const auto same = requestWith(QStringLiteral("srv.exe"), QStringLiteral("read_only"));
    QCOMPARE(Pool::sessionKeyForTesting(base), Pool::sessionKeyForTesting(same));
}

void AiMcpSessionPoolTests::keyNormalizesSubminimumTimeout() {
    using Pool = sak::ai::AiMcpSessionPool;
    auto zero = requestWith(QStringLiteral("srv.exe"), QStringLiteral("read_only"));
    zero.timeout_ms = 0;
    auto below_minimum = zero;
    below_minimum.timeout_ms = sak::kMillisecondsPerSecond - 1;
    auto at_minimum = zero;
    at_minimum.timeout_ms = sak::kMillisecondsPerSecond;
    auto above_minimum = zero;
    above_minimum.timeout_ms = sak::kMillisecondsPerSecond + 1;

    QCOMPARE(sak::ai::AiMcpStdioSession::effectiveRequestTimeoutMs(zero.timeout_ms),
             sak::kMillisecondsPerSecond);
    QCOMPARE(Pool::sessionKeyForTesting(zero), Pool::sessionKeyForTesting(below_minimum));
    QCOMPARE(Pool::sessionKeyForTesting(zero), Pool::sessionKeyForTesting(at_minimum));
    QVERIFY(Pool::sessionKeyForTesting(zero) != Pool::sessionKeyForTesting(above_minimum));
}

void AiMcpSessionPoolTests::emptyCommandRejected() {
    sak::ai::AiMcpSessionPool pool;
    sak::ai::AiMcpStdioCallRequest request;
    request.tool_name = QStringLiteral("list_windows");
    const auto result = pool.callTool(request);
    QVERIFY(!result);
    // Fail closed with the exact empty-command message.
    QCOMPARE(result.error(), QStringLiteral("MCP stdio command is empty"));
    QCOMPARE(pool.pooledSlotCount(), 0);  // nothing was cached
}

void AiMcpSessionPoolTests::emptyToolRejectedBeforePoolUse() {
    sak::ai::AiMcpSessionPool pool;
    auto request = requestWith(QStringLiteral("missing-server.exe"), QStringLiteral("read_only"));
    request.tool_name = QStringLiteral("   ");

    const auto result = pool.callTool(request);
    QVERIFY(!result);
    QCOMPARE(result.error(), QStringLiteral("MCP tool name is empty"));
    QCOMPARE(pool.pooledSlotCount(), 0);
}

void AiMcpSessionPoolTests::inheritedEnvironmentRejectedBeforePoolUse() {
    sak::ai::AiMcpSessionPool pool;
    auto request = requestWith(QStringLiteral("missing-server.exe"), QStringLiteral("read_only"));
    request.environment = QProcessEnvironment(QProcessEnvironment::InheritFromParent);

    const auto result = pool.callTool(request);
    QVERIFY(!result);
    QCOMPARE(result.error(),
             QStringLiteral("MCP session pool requires an explicit process environment"));
    QCOMPARE(pool.pooledSlotCount(), 0);
}

void AiMcpSessionPoolTests::emptySuccessIsDistinctFromFailure() {
    sak::ai::AiMcpSessionPool pool;
    auto request = requestWith(QCoreApplication::applicationFilePath(),
                               QStringLiteral("read_only"));
    request.environment = QProcessEnvironment::systemEnvironment();
    request.environment.insert(QString::fromLatin1(kFakeMcpModeEnv),
                               QStringLiteral("empty-success"));

    const auto call_result = pool.callTool(request);
    const QString call_error = call_result ? QString{} : call_result.error();
    QVERIFY2(call_result.has_value(), qPrintable(call_error));
    QVERIFY(call_result->contains(QStringLiteral("result")));
    QVERIFY(call_result->value(QStringLiteral("result")).isObject());
    const QJsonObject result = call_result->value(QStringLiteral("result")).toObject();
    QVERIFY(result.value(QStringLiteral("content")).isArray());
    const QJsonArray content = result.value(QStringLiteral("content")).toArray();
    QVERIFY(content.isEmpty());

    const auto tools_result = pool.listTools(request);
    const QString tools_error = tools_result ? QString{} : tools_result.error();
    QVERIFY2(tools_result.has_value(), qPrintable(tools_error));
    QVERIFY(tools_result->isEmpty());
    QCOMPARE(pool.pooledSlotCount(), 1);
}

void AiMcpSessionPoolTests::transportFailureDropsSessionBeforeRetry() {
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const QString marker_path = temporary_dir.filePath(QStringLiteral("first-process.marker"));

    sak::ai::AiMcpSessionPool pool;
    auto request = requestWith(QCoreApplication::applicationFilePath(),
                               QStringLiteral("read_only"));
    request.environment = QProcessEnvironment::systemEnvironment();
    request.environment.insert(QString::fromLatin1(kFakeMcpModeEnv),
                               QStringLiteral("error-on-first-process"));
    request.environment.insert(QString::fromLatin1(kFakeMcpMarkerEnv), marker_path);

    const auto first_result = pool.callTool(request);
    QVERIFY(!first_result);
    QCOMPARE(first_result.error(), QStringLiteral("forced transport error"));
    QVERIFY(QFileInfo::exists(marker_path));
    QCOMPARE(pool.pooledSlotCount(), 1);

    // Same live process would return the forced error again. Success proves the failed session was
    // dropped and this retry opened a fresh process, which observes the marker left by the first.
    const auto retry_result = pool.callTool(request);
    const QString retry_error = retry_result ? QString{} : retry_result.error();
    QVERIFY2(retry_result.has_value(), qPrintable(retry_error));
    const QJsonObject result = retry_result->value(QStringLiteral("result")).toObject();
    QVERIFY(result.value(QStringLiteral("content")).isArray());
    QVERIFY(result.value(QStringLiteral("content")).toArray().isEmpty());
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.closeAll().has_value());
}

// The pool is what the assistant's Win32 MCP calls go through, so it must honour the request's
// cancel check: the stuck call returns at once, its server dies, and the slot reopens cleanly.
void AiMcpSessionPoolTests::cancelledCallKillsServerAndNextCallReopens() {
    static constexpr int kCancelAfterMs = 300;
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    sak::ai::AiMcpSessionPool pool;
    auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                   temporary_dir.filePath(QStringLiteral("unused.marker")));
    auto server = observeFakeProcess(pool, request);
    QVERIFY2(server.has_value(), qPrintable(failureDiagnostic(server)));

    std::atomic_bool cancel{false};
    std::jthread canceller([&cancel]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(kCancelAfterMs));
        cancel.store(true);
    });
    auto hanging = request;
    hanging.tool_name = QStringLiteral("hang");
    hanging.should_cancel = [&cancel]() {
        return cancel.load();
    };
    QElapsedTimer timer;
    timer.start();
    const auto called = pool.callTool(hanging);
    const qint64 elapsed = timer.elapsed();

    QVERIFY(!called.has_value());
    QCOMPARE(called.error(), QStringLiteral("MCP tool call cancelled"));
    QVERIFY2(elapsed < native_mcp::kRequestTimeoutMs / 2,
             qPrintable(QStringLiteral("cancelled call took %1 ms").arg(elapsed)));
    const auto exited = server->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
    QCOMPARE(*exited, DWORD{sak::kWindowsProcessJobFailureExitCode});

    // The cancelled session was dropped after checked cleanup, so the same key opens a new server.
    auto replacement = observeFakeProcess(pool, request);
    QVERIFY2(replacement.has_value(), qPrintable(failureDiagnostic(replacement)));
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.closeAll().has_value());
}

void AiMcpSessionPoolTests::listFailureDropsSessionBeforeRetry() {
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const QString marker_path = temporary_dir.filePath(QStringLiteral("first-process.marker"));

    sak::ai::AiMcpSessionPool pool;
    auto request = requestWith(QCoreApplication::applicationFilePath(),
                               QStringLiteral("read_only"));
    request.environment = QProcessEnvironment::systemEnvironment();
    request.environment.insert(QString::fromLatin1(kFakeMcpModeEnv),
                               QStringLiteral("list-error-on-first-process"));
    request.environment.insert(QString::fromLatin1(kFakeMcpMarkerEnv), marker_path);

    const auto first_result = pool.listTools(request);
    QVERIFY(!first_result);
    QCOMPARE(first_result.error(), QStringLiteral("forced list transport error"));
    QVERIFY(QFileInfo::exists(marker_path));
    QCOMPARE(pool.pooledSlotCount(), 1);

    const auto retry_result = pool.listTools(request);
    const QString retry_error = retry_result ? QString{} : retry_result.error();
    QVERIFY2(retry_result.has_value(), qPrintable(retry_error));
    QVERIFY(retry_result->isEmpty());
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.closeAll().has_value());
}

void AiMcpSessionPoolTests::cleanupFailurePreservesSession_data() {
    QTest::addColumn<bool>("list_failure");
    QTest::newRow("call-primary-and-cleanup-error") << false;
    QTest::newRow("list-primary-and-cleanup-error") << true;
}

void AiMcpSessionPoolTests::cleanupFailurePreservesSession() {
    QFETCH(bool, list_failure);
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const auto observed = std::make_shared<PoolCleanupObservation>();
    sak::ai::AiMcpSessionPool pool;
    pool.m_session_factory = [observed]() {
        return observedSession(observed);
    };
    // Declared after pool: every early Qt assertion return disarms before pool destruction.
    const auto disarm = qScopeGuard([observed]() { observed->fail_termination.store(false); });
    const QString mode = list_failure ? QStringLiteral("list-error-on-first-process")
                                      : QStringLiteral("error-on-first-process");
    const auto request =
        fakePoolRequest(mode, temporary_dir.filePath(QStringLiteral("first-process.marker")));
    auto generation = observeFakeProcess(pool, request);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    const QString key = pool.sessionKeyForTesting(request);
    auto* original_session = pool.m_sessions.at(key)->session.get();
    QThread* original_controller = original_session->m_thread;
    QVERIFY(original_controller != nullptr);
    observed->fail_termination.store(true);
    QString diagnostic;
    if (list_failure) {
        const auto failed = pool.listTools(request);
        QVERIFY(!failed);
        diagnostic = failed.error();
    } else {
        const auto failed = pool.callTool(request);
        QVERIFY(!failed);
        diagnostic = failed.error();
    }
    const QString primary = list_failure ? QStringLiteral("forced list transport error")
                                         : QStringLiteral("forced transport error");
    QVERIFY2(diagnostic.startsWith(primary + QStringLiteral("; MCP cleanup failed: ")),
             qPrintable(diagnostic));
    QVERIFY2(diagnostic.contains(QStringLiteral("Terminate Windows process Job")),
             qPrintable(diagnostic));
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.m_sessions.contains(key));
    QCOMPARE(pool.m_sessions.at(key)->session.get(), original_session);
    QCOMPARE(original_session->m_thread, original_controller);
    QVERIFY(!original_session->isOpen());
    verifyBlockedAdmissions(pool, request);
    QCOMPARE(pool.pooledSlotCount(), 1);
    QCOMPARE(observed->controllers_created.load(), 1);
    QCOMPARE(observed->controllers_finished.load(), 0);
    QCOMPARE(observed->controllers_destroyed.load(), 0);
    QCOMPARE(observed->termination_attempts.load(), 1);
    const auto alive = generation->isAlive();
    QVERIFY2(alive.has_value(), qPrintable(failureDiagnostic(alive)));
    QVERIFY(*alive);
    observed->fail_termination.store(false);
    const auto recovered = pool.closeAll();
    QVERIFY2(recovered.has_value(), qPrintable(failureDiagnostic(recovered)));
    QCOMPARE(pool.pooledSlotCount(), 0);
    QCOMPARE(observed->controllers_finished.load(), 1);
    QCOMPARE(observed->controllers_destroyed.load(), 1);
    const auto exited = generation->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
    QVERIFY(pool.callTool(request).has_value());
    QCOMPARE(observed->controllers_created.load(), 2);
    QVERIFY(pool.closeAll().has_value());
}

void AiMcpSessionPoolTests::partialCloseAllRetainsFailedEntry() {
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const auto failed_owner = std::make_shared<PoolCleanupObservation>();
    const auto clean_owner = std::make_shared<PoolCleanupObservation>();
    sak::ai::AiMcpSessionPool pool;
    int created = 0;
    pool.m_session_factory = [&]() {
        return observedSession(created++ == 0 ? failed_owner : clean_owner);
    };
    const auto disarm = qScopeGuard([&]() {
        failed_owner->fail_termination.store(false);
        clean_owner->fail_termination.store(false);
    });
    auto failed_request = fakePoolRequest(QStringLiteral("empty-success"),
                                          temporary_dir.filePath(QStringLiteral("failed.marker")));
    auto clean_request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("clean.marker")));
    // A failed first map entry must not prevent cleanup of the following healthy entry.
    if (pool.sessionKeyForTesting(clean_request) < pool.sessionKeyForTesting(failed_request)) {
        std::swap(failed_request, clean_request);
    }
    auto failed_generation = observeFakeProcess(pool, failed_request);
    QVERIFY2(failed_generation.has_value(), qPrintable(failureDiagnostic(failed_generation)));
    auto clean_generation = observeFakeProcess(pool, clean_request);
    QVERIFY2(clean_generation.has_value(), qPrintable(failureDiagnostic(clean_generation)));
    QCOMPARE(pool.pooledSlotCount(), 2);
    const QString failed_key = pool.sessionKeyForTesting(failed_request);
    const QString clean_key = pool.sessionKeyForTesting(clean_request);
    auto* original_session = pool.m_sessions.at(failed_key)->session.get();
    failed_owner->fail_termination.store(true);
    const auto partial = pool.closeAll();
    QVERIFY(!partial);
    QVERIFY2(partial.error().contains(QStringLiteral("Terminate Windows process Job")),
             qPrintable(partial.error()));
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.m_sessions.contains(failed_key));
    QVERIFY(!pool.m_sessions.contains(clean_key));
    QCOMPARE(pool.m_sessions.at(failed_key)->session.get(), original_session);
    QCOMPARE(failed_owner->controllers_finished.load(), 0);
    QCOMPARE(failed_owner->controllers_destroyed.load(), 0);
    QCOMPARE(clean_owner->controllers_finished.load(), 1);
    QCOMPARE(clean_owner->controllers_destroyed.load(), 1);
    const auto clean_exit = clean_generation->waitForExit();
    QVERIFY2(clean_exit.has_value(), qPrintable(failureDiagnostic(clean_exit)));
    const auto failed_alive = failed_generation->isAlive();
    QVERIFY2(failed_alive.has_value(), qPrintable(failureDiagnostic(failed_alive)));
    QVERIFY(*failed_alive);
    verifyBlockedAdmissions(pool, clean_request);
    QCOMPARE(created, 2);
    failed_owner->fail_termination.store(false);
    const auto recovered = pool.closeAll();
    QVERIFY2(recovered.has_value(), qPrintable(failureDiagnostic(recovered)));
    QCOMPARE(pool.pooledSlotCount(), 0);
    QCOMPARE(failed_owner->controllers_finished.load(), 1);
    QCOMPARE(failed_owner->controllers_destroyed.load(), 1);
    const auto failed_exit = failed_generation->waitForExit();
    QVERIFY2(failed_exit.has_value(), qPrintable(failureDiagnostic(failed_exit)));
    QVERIFY(pool.callTool(clean_request).has_value());
    QCOMPARE(created, 3);
    QVERIFY(pool.closeAll().has_value());
}

void AiMcpSessionPoolTests::closeAllHonorsContendedLockDeadline_data() {
    QTest::addColumn<bool>("map_lock");
    QTest::newRow("map-lock-deadline") << true;
    QTest::newRow("entry-lock-deadline") << false;
}

void AiMcpSessionPoolTests::closeAllHonorsContendedLockDeadline() {
    QFETCH(bool, map_lock);
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const auto observed = std::make_shared<PoolCleanupObservation>();
    sak::ai::AiMcpSessionPool pool;
    pool.m_session_factory = [observed]() {
        return observedSession(observed);
    };
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("lock.marker")));
    auto generation = observeFakeProcess(pool, request);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    const QString key = pool.sessionKeyForTesting(request);
    const auto original_entry = pool.m_sessions.at(key);
    auto* original_session = original_entry->session.get();
    QMutex& contended_mutex = map_lock ? pool.m_mutex : original_entry->mutex;
    std::promise<bool> acquired;
    auto ready = acquired.get_future();
    std::atomic_bool holding{false};
    std::jthread holder([&]() {
        if (!contended_mutex.tryLock(kLockAcquisitionTimeoutMs)) {
            acquired.set_value(false);
            return;
        }
        const std::unique_lock lock(contended_mutex, std::adopt_lock);
        holding.store(true);
        acquired.set_value(true);
        // Independent release lets the old blocking path complete and fail normal assertions.
        std::this_thread::sleep_for(std::chrono::milliseconds(kContendedLockHoldMs));
        holding.store(false);
    });
    QVERIFY(ready.wait_for(kLockHolderReadyTimeout) == std::future_status::ready);
    QVERIFY(ready.get());
    const auto closed = pool.closeAllWithDeadline(QDeadlineTimer(kContendedCleanupDeadlineMs));
    const bool returned_while_contended = holding.load();
    holder.join();
    QVERIFY(returned_while_contended);
    QVERIFY(!closed);
    const QString expected =
        map_lock ? QStringLiteral("MCP pool remained busy through cleanup deadline")
                 : QStringLiteral("MCP pool entry remained busy through cleanup deadline");
    QCOMPARE(closed.error(), expected);
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.m_sessions.contains(key));
    QCOMPARE(pool.m_sessions.at(key), original_entry);
    QCOMPARE(original_entry->session.get(), original_session);
    QCOMPARE(observed->controllers_finished.load(), 0);
    QCOMPARE(observed->controllers_destroyed.load(), 0);
    QCOMPARE(observed->termination_attempts.load(), 0);
    const auto alive = generation->isAlive();
    QVERIFY2(alive.has_value(), qPrintable(failureDiagnostic(alive)));
    QVERIFY(*alive);
    verifyBlockedAdmissions(pool, request);
    QCOMPARE(pool.pooledSlotCount(), 1);
    QCOMPARE(observed->controllers_created.load(), 1);
    const auto recovered = pool.closeAll();
    QVERIFY2(recovered.has_value(), qPrintable(failureDiagnostic(recovered)));
    QCOMPARE(pool.pooledSlotCount(), 0);
    QCOMPARE(observed->controllers_finished.load(), 1);
    QCOMPARE(observed->controllers_destroyed.load(), 1);
    const auto exited = generation->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
}

void AiMcpSessionPoolTests::verifyUnprovenCloseAll(sak::ai::AiMcpSessionPool& pool,
                                                   PoolCleanupObservation& observed,
                                                   bool hung_child) {
    if (hung_child) {
        observed.ignore_termination.store(true);
        const auto timed_out = pool.closeAllWithDeadline(
            QDeadlineTimer(native_mcp::kHungChildCleanupDeadlineMs, Qt::PreciseTimer));
        QVERIFY(!timed_out);
        // Caller and Worker share one deadline, so either bound may be the one observed first.
        const QString primary =
            QStringLiteral("MCP primary cleanup failed: Process operation timed out");
        const QString dispatch = QStringLiteral("MCP worker cleanup dispatch exceeded deadline");
        QVERIFY2(timed_out.error() == primary || timed_out.error() == dispatch,
                 qPrintable(timed_out.error()));
    } else {
        observed.fail_termination.store(true);
        const auto refused = pool.closeAll();
        QVERIFY(!refused);
        QCOMPARE(refused.error(), QStringLiteral("Terminate Windows process Job failed (err=5)"));
    }
    QCOMPARE(pool.pooledSlotCount(), 1);
}

void AiMcpSessionPoolTests::destructionQuarantinesUnprovenCleanup_data() {
    QTest::addColumn<bool>("hung_child");
    QTest::newRow("termination-refused") << false;
    QTest::newRow("hung-child-cleanup-timeout") << true;
}

void AiMcpSessionPoolTests::destructionQuarantinesUnprovenCleanup() {
    QFETCH(bool, hung_child);
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const auto observed = std::make_shared<PoolCleanupObservation>();
    const int custody_before = sak::ContainedProcessQuarantine::retainedCount();
    auto pool = std::make_unique<sak::ai::AiMcpSessionPool>();
    // Every early Qt assertion return disarms, destroys the pool, then releases custody.
    const auto recover = qScopeGuard([&]() {
        observed->fail_termination.store(false);
        observed->ignore_termination.store(false);
        pool.reset();
        if (!native_mcp::releaseCustodyTo(custody_before)) {
            qFatal("Custody fixture could not release its retained MCP session");
        }
    });
    pool->m_session_factory = [observed]() {
        return observedSession(observed);
    };
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("custody.marker")));
    const auto pid = fakeProcessPid(*pool, request);
    QVERIFY2(pid.has_value(), qPrintable(failureDiagnostic(pid)));
    auto generation = native_mcp::ProcessGeneration::observe(*pid);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    verifyUnprovenCloseAll(*pool, *observed, hung_child);
    verifyBlockedAdmissions(*pool, request);
    // Destruction reruns closeAll(); a refusal keeps that attempt immediate for the hung row.
    observed->ignore_termination.store(false);
    observed->fail_termination.store(true);
    pool.reset();  // Used to qFatal: "MCP pool destruction refused: ..."
    QCOMPARE(sak::ContainedProcessQuarantine::retainedCount(), custody_before + 1);
    const QString reason = sak::ContainedProcessQuarantine::retainedReasons().constLast();
    QVERIFY2(reason.startsWith(QStringLiteral("MCP pool destruction could not prove cleanup: ")),
             qPrintable(reason));
    // Contained, not torn down: the child lives inside the still-open Job, its controller runs.
    const auto alive = generation->isAlive();
    QVERIFY2(alive.has_value(), qPrintable(failureDiagnostic(alive)));
    QVERIFY(*alive);
    QCOMPARE(observed->job_handle_closes.load(), 0);
    const auto contained = native_mcp::isProcessInJob(*pid, observed->job.load());
    QVERIFY2(contained.has_value(), qPrintable(failureDiagnostic(contained)));
    QVERIFY(*contained);
    QCOMPARE(observed->controllers_destroyed.load(), 0);
    observed->fail_termination.store(false);
    const auto released = native_mcp::releaseCustodyTo(custody_before);
    QVERIFY2(released.has_value(), qPrintable(failureDiagnostic(released)));
    QCOMPARE(observed->controllers_destroyed.load(), 1);
    QCOMPARE(observed->job_handle_closes.load(), 1);
    // The retained Job, not the child's own deadline, ended the child.
    const auto exited = generation->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
    QCOMPARE(*exited, DWORD{sak::kWindowsProcessJobFailureExitCode});
}

// A pooled server used to live until the app exited. An idle reap closes a session nobody has
// used for the idle period, leaves a recently used one alone, and the next call reopens.
void AiMcpSessionPoolTests::idleReapClosesOnlyIdleSessions() {
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    sak::ai::AiMcpSessionPool pool;
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("idle.marker")));
    auto generation = observeFakeProcess(pool, request);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    QCOMPARE(pool.pooledSlotCount(), 1);

    QCOMPARE(pool.reapIdleSessions(std::chrono::hours(1)), 1);
    QCOMPARE(pool.pooledSlotCount(), 1);
    const auto still_alive = generation->isAlive();
    QVERIFY2(still_alive.has_value(), qPrintable(failureDiagnostic(still_alive)));
    QVERIFY(*still_alive);

    QCOMPARE(pool.reapIdleSessions(std::chrono::milliseconds(0)), 0);
    QCOMPARE(pool.pooledSlotCount(), 0);
    const auto exited = generation->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));

    QVERIFY(pool.callTool(request).has_value());
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.closeAll().has_value());
}

// A reap never waits on, or tears down, a session a call is using right now.
void AiMcpSessionPoolTests::idleReapSkipsAnInFlightCall() {
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    sak::ai::AiMcpSessionPool pool;
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("busy.marker")));
    QVERIFY(pool.callTool(request).has_value());
    const auto entry = pool.m_sessions.at(pool.sessionKeyForTesting(request));
    {
        const QMutexLocker in_flight(&entry->mutex);
        QCOMPARE(pool.reapIdleSessions(std::chrono::milliseconds(0)), 1);
        QCOMPARE(pool.pooledSlotCount(), 1);
    }
    QVERIFY(entry->session && entry->session->isOpen());
    QCOMPARE(pool.reapIdleSessions(std::chrono::milliseconds(0)), 0);
    QCOMPARE(pool.pooledSlotCount(), 0);
}

// The idle reaper (AiMcpIdleReaper, the AI panel's and the chat's): armed, it reaps after the
// idle period. A server a call is using stays open and the reaper re-arms; once the call is done,
// the next reap closes it and the reaper stops. The idle period is the reaper's own seam (the
// pool has no injected clock): a short one here, kAiMcpSessionIdleReap in the product.
void AiMcpSessionPoolTests::idleReaperClosesAnIdleServer_butNotABusyOne() {
    constexpr std::chrono::milliseconds kShortIdle{50};
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const auto pool = std::make_shared<sak::ai::AiMcpSessionPool>();
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("reaper.marker")));
    auto generation = observeFakeProcess(*pool, request);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    QCOMPARE(pool->pooledSlotCount(), 1);
    sak::ai::AiMcpIdleReaper reaper(pool, kShortIdle);
    QSignalSpy reaped(&reaper, &sak::ai::AiMcpIdleReaper::reaped);
    const auto entry = pool->m_sessions.at(pool->sessionKeyForTesting(request));
    {
        const QMutexLocker in_flight(&entry->mutex);
        reaper.arm();
        QVERIFY(reaper.isArmed());
        QTRY_VERIFY(!reaped.isEmpty());
        QCOMPARE(reaped.first().first().toInt(), 1);
        QCOMPARE(pool->pooledSlotCount(), 1);
        const auto alive = generation->isAlive();
        QVERIFY2(alive.has_value(), qPrintable(failureDiagnostic(alive)));
        QVERIFY(*alive);
    }
    // The call is done: a later reap of the re-armed reaper closes the server.
    QTRY_COMPARE(pool->pooledSlotCount(), 0);
    const auto exited = generation->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
    QTRY_VERIFY(!reaper.isArmed());
    QCOMPARE(reaped.last().first().toInt(), 0);
}

// armer(): a gateway call's worker arms the reaper on the reaper's own thread; once the reaper
// is gone the callback does nothing.
void AiMcpSessionPoolTests::idleReaperArmsFromAnyThread_andNotOnceGone() {
    const auto pool = std::make_shared<sak::ai::AiMcpSessionPool>();
    std::function<void()> arm;
    {
        sak::ai::AiMcpIdleReaper reaper(pool, std::chrono::hours(1));
        arm = sak::ai::AiMcpIdleReaper::armer(&reaper);
        QVERIFY(!reaper.isArmed());
        std::thread worker(arm);
        worker.join();
        QTRY_VERIFY(reaper.isArmed());
    }
    std::thread late(arm);
    late.join();
    QCoreApplication::processEvents();
    QCOMPARE(pool->pooledSlotCount(), 0);
}

// A reap whose task has finished but whose result the reaper has not handled yet is still under
// way: isArmed() stays true until the result is handled (re-armed or not) and reaped() is sent.
// The reap's task is held at the pool's lock, then let go and waited for without running the
// event loop, so the finished task's result is still undelivered when isArmed() is asked.
void AiMcpSessionPoolTests::idleReaperStaysArmedUntilItsReapIsHandled() {
    constexpr int kReapTaskWaitMs = 10'000;
    const auto pool = std::make_shared<sak::ai::AiMcpSessionPool>();
    sak::ai::AiMcpIdleReaper reaper(pool, std::chrono::milliseconds(1));
    QSignalSpy reaped(&reaper, &sak::ai::AiMcpIdleReaper::reaped);
    {
        const QMutexLocker held(&pool->m_mutex);
        reaper.arm();
        const auto* timer = reaper.findChild<QTimer*>(QStringLiteral("mcpIdleReapTimer"));
        QVERIFY(timer != nullptr);
        QTRY_VERIFY(!timer->isActive());
        QVERIFY(reaper.isArmed());
    }
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kReapTaskWaitMs));
    QVERIFY(reaped.isEmpty());
    QVERIFY(reaper.isArmed());
    QTRY_COMPARE(reaped.size(), 1);
    QCOMPARE(reaped.first().first().toInt(), 0);
    QVERIFY(!reaper.isArmed());
}

// An arm that comes while a reap is in flight is not lost when that reap found nothing open: a
// call opened its server after the reap's pass and armed the reaper as it finished, so the reaper
// re-arms when the empty reap is handled and the server is still reaped. The reap is held at the
// pool's lock, then let go and waited for without running the event loop; the server is opened
// and the arm made before the empty reap's result is handled.
void AiMcpSessionPoolTests::idleReaperArmedDuringAnEmptyReap_stillReapsTheNewServer() {
    constexpr std::chrono::milliseconds kShortIdle{50};
    constexpr int kReapTaskWaitMs = 10'000;
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const auto pool = std::make_shared<sak::ai::AiMcpSessionPool>();
    sak::ai::AiMcpIdleReaper reaper(pool, kShortIdle);
    QSignalSpy reaped(&reaper, &sak::ai::AiMcpIdleReaper::reaped);
    {
        const QMutexLocker held(&pool->m_mutex);
        reaper.arm();
        const auto* timer = reaper.findChild<QTimer*>(QStringLiteral("mcpIdleReapTimer"));
        QVERIFY(timer != nullptr);
        QTRY_VERIFY(!timer->isActive());
    }
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kReapTaskWaitMs));
    QVERIFY(reaped.isEmpty());
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("late.marker")));
    auto generation = observeFakeProcess(*pool, request);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    QCOMPARE(pool->pooledSlotCount(), 1);
    reaper.arm();
    QVERIFY(reaped.isEmpty());
    QTRY_VERIFY(!reaped.isEmpty());
    QCOMPARE(reaped.first().first().toInt(), 0);
    QTRY_COMPARE(pool->pooledSlotCount(), 0);
    const auto exited = generation->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
    QTRY_VERIFY(!reaper.isArmed());
}

// Fail closed does not mean crash: an idle session whose cleanup cannot be proved goes to
// custody with its Job armed, its slot is freed, and later admissions are not blocked.
void AiMcpSessionPoolTests::idleReapQuarantinesUnprovenCleanup() {
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const auto observed = std::make_shared<PoolCleanupObservation>();
    const int custody_before = sak::ContainedProcessQuarantine::retainedCount();
    sak::ai::AiMcpSessionPool pool;
    const auto recover = qScopeGuard([&]() {
        observed->fail_termination.store(false);
        if (!native_mcp::releaseCustodyTo(custody_before)) {
            qFatal("Custody fixture could not release its reaped MCP session");
        }
    });
    pool.m_session_factory = [observed]() {
        return observedSession(observed);
    };
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("reap.marker")));
    auto generation = observeFakeProcess(pool, request);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    observed->fail_termination.store(true);

    QCOMPARE(pool.reapIdleSessions(std::chrono::milliseconds(0)), 0);

    QCOMPARE(pool.pooledSlotCount(), 0);
    QCOMPARE(sak::ContainedProcessQuarantine::retainedCount(), custody_before + 1);
    const QString reason = sak::ContainedProcessQuarantine::retainedReasons().constLast();
    QVERIFY2(reason.startsWith(QStringLiteral("MCP idle reap could not prove cleanup: ")),
             qPrintable(reason));
    const auto alive = generation->isAlive();
    QVERIFY2(alive.has_value(), qPrintable(failureDiagnostic(alive)));
    QVERIFY(*alive);
    observed->fail_termination.store(false);
    QVERIFY(pool.callTool(request).has_value());
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.closeAll().has_value());
    const auto released = native_mcp::releaseCustodyTo(custody_before);
    QVERIFY2(released.has_value(), qPrintable(failureDiagnostic(released)));
    const auto exited = generation->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
}

void AiMcpSessionPoolTests::missingCommandFailsCleanlyAndCloses() {
    // A missing server binary must fail the call (spinning the session worker
    // thread up and back down without hanging), and closeAll must tear everything
    // down cleanly afterwards.
    sak::ai::AiMcpSessionPool pool;
    const auto request = requestWith(QDir(QCoreApplication::applicationDirPath())
                                         .filePath(QStringLiteral("no_such_mcp_server.exe")),
                                     QStringLiteral("read_only"));

    const QString expected_error =
        QStringLiteral("MCP stdio command missing: %1").arg(request.command);
    const auto call_result = pool.callTool(request);
    QVERIFY(!call_result);
    QCOMPARE(call_result.error(), expected_error);

    const auto tools_result = pool.listTools(request);
    QVERIFY(!tools_result);
    QCOMPARE(tools_result.error(), expected_error);

    QVERIFY(pool.closeAll().has_value());
    QCOMPARE(pool.pooledSlotCount(), 0);
    QVERIFY(pool.closeAll().has_value());  // idempotent
}

void AiMcpSessionPoolTests::builtInMcpReuseAndPolicyIsolation() {
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    QTemporaryDir read_only_app_data;
    QTemporaryDir full_app_data;
    QVERIFY(read_only_app_data.isValid());
    QVERIFY(full_app_data.isValid());
    const QString parent_local_app_data =
        qEnvironmentVariable(native_mcp::kLocalAppDataEnvironment);
    const QString command = native_mcp::builtInCommand();

    const auto read_only_request = builtInPoolRequest(command,
                                                      read_only_app_data.path(),
                                                      native_mcp::SecurityProfile::ReadOnly);
    const auto full_request =
        builtInPoolRequest(command, full_app_data.path(), native_mcp::SecurityProfile::Full);

    const auto preflight = validatePoolRequestsBeforeLaunch(
        read_only_request, read_only_app_data.path(), full_request, full_app_data.path());
    QVERIFY2(preflight.has_value(), qPrintable(failureDiagnostic(preflight)));
    QCOMPARE(qEnvironmentVariable(native_mcp::kLocalAppDataEnvironment), parent_local_app_data);

    sak::ai::AiMcpSessionPool pool;
    auto primary = observeHealthProcess(&pool, read_only_request);
    QVERIFY2(primary.has_value(), qPrintable(failureDiagnostic(primary)));
    const auto repeated_pid = callHealth(&pool, read_only_request);
    QVERIFY2(repeated_pid.has_value(), qPrintable(failureDiagnostic(repeated_pid)));
    QCOMPARE(*repeated_pid, primary->pid);
    const auto primary_alive_after_repeat = primary->generation.isAlive();
    QVERIFY2(primary_alive_after_repeat.has_value(),
             qPrintable(failureDiagnostic(primary_alive_after_repeat)));
    QVERIFY(*primary_alive_after_repeat);
    QCOMPARE(pool.pooledSlotCount(), 1);
    // Neither profile's server is the browser host: no bridge is published, and nothing is
    // written in the LOCALAPPDATA each was given.
    const QString read_only_left = native_mcp::bridgeOrProfileFileOf(primary->pid,
                                                                     read_only_app_data.path());
    QVERIFY2(read_only_left.isEmpty(), qPrintable(read_only_left));

    const auto read_only_tools = pool.listTools(read_only_request);
    QVERIFY2(read_only_tools.has_value(), qPrintable(failureDiagnostic(read_only_tools)));
    QVERIFY(native_mcp::containsTool(*read_only_tools, QStringLiteral("health_check")));
    QVERIFY(native_mcp::containsTool(*read_only_tools, QStringLiteral("list_windows")));
    QVERIFY(!native_mcp::containsTool(*read_only_tools, QStringLiteral("clipboard_write")));

    auto full = observeHealthProcess(&pool, full_request);
    QVERIFY2(full.has_value(), qPrintable(failureDiagnostic(full)));
    QVERIFY(full->pid != primary->pid);
    const auto primary_alive_after_full = primary->generation.isAlive();
    QVERIFY2(primary_alive_after_full.has_value(),
             qPrintable(failureDiagnostic(primary_alive_after_full)));
    QVERIFY(*primary_alive_after_full);
    QCOMPARE(pool.pooledSlotCount(), 2);
    const QString full_left = native_mcp::bridgeOrProfileFileOf(full->pid, full_app_data.path());
    QVERIFY2(full_left.isEmpty(), qPrintable(full_left));
    const auto full_tools = pool.listTools(full_request);
    QVERIFY2(full_tools.has_value(), qPrintable(failureDiagnostic(full_tools)));
    QVERIFY(native_mcp::containsTool(*full_tools, QStringLiteral("clipboard_write")));

    QVERIFY(pool.closeAll().has_value());
    QCOMPARE(pool.pooledSlotCount(), 0);
    const auto primary_exit = primary->generation.waitForExit();
    QVERIFY2(primary_exit.has_value(), qPrintable(failureDiagnostic(primary_exit)));
    const auto full_exit = full->generation.waitForExit();
    QVERIFY2(full_exit.has_value(), qPrintable(failureDiagnostic(full_exit)));
    QCOMPARE(qEnvironmentVariable(native_mcp::kLocalAppDataEnvironment), parent_local_app_data);
}

// MCPS-9's end-to-end row: the assistant's provider_gateway tool call for win32_mcp health_check,
// as the panel makes it (AiProviderGatewayToolRunner, Assisted access), through the gateway's plan
// and authorization over the SHIPPED provider catalog, the session pool, and the real built-in
// server (sak_utility.exe beside this program, as in a package).
void AiMcpSessionPoolTests::assistantHealthCheckRunsThroughTheGateway() {
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    QTemporaryDir local_app_data;
    QVERIFY(local_app_data.isValid());
    // The gateway starts the server from this process's environment (win32McpEnvironment), so
    // LOCALAPPDATA points at a temporary folder for the call, and is put back afterwards.
    const bool parent_had_app_data =
        qEnvironmentVariableIsSet(native_mcp::kLocalAppDataEnvironment);
    const QByteArray parent_app_data = qgetenv(native_mcp::kLocalAppDataEnvironment);
    QVERIFY(qputenv(native_mcp::kLocalAppDataEnvironment, local_app_data.path().toLocal8Bit()));
    const auto restore_app_data = qScopeGuard([parent_had_app_data, &parent_app_data] {
        if (parent_had_app_data) {
            qputenv(native_mcp::kLocalAppDataEnvironment, parent_app_data);
        } else {
            qunsetenv(native_mcp::kLocalAppDataEnvironment);
        }
    });

    sak::ai::AiMcpSessionPool pool;
    // The embedded catalog (resources/ai.qrc); its stdio command resolves beside this program.
    sak::ai::AiProviderGateway gateway;
    gateway.setMcpSessionPool(&pool);
    int human_gate_calls = 0;
    const sak::ai::AiProviderGatewayToolCallbacks callbacks{
        .confirm =
            [&human_gate_calls](const QString&, const QString&, bool) {
                ++human_gate_calls;
                return false;
            },
        .offer_restore_point =
            [&human_gate_calls](const QString&, bool) {
                ++human_gate_calls;
                return false;
            }};
    const QJsonObject args{
        {QStringLiteral("operation"), QStringLiteral("win32_mcp_call")},
        {QStringLiteral("arguments"),
         QJsonObject{{QStringLiteral("tool_name"), QStringLiteral("health_check")}}}};
    const QJsonObject result = sak::ai::AiProviderGatewayToolRunner::run(
        args, &gateway, sak::ai::AiProviderGatewayToolAccess::AssistedFullAccess, callbacks);
    const QByteArray shown = QJsonDocument(result).toJson(QJsonDocument::Compact);
    QVERIFY2(result.value(QStringLiteral("success")).toBool(false), shown.constData());
    // health_check is read-only: no human gate is asked.
    QCOMPARE(human_gate_calls, 0);
    QCOMPARE(result.value(QStringLiteral("operation")).toString(),
             QStringLiteral("win32_mcp_call"));
    QCOMPARE(result.value(QStringLiteral("provider_id")).toString(), QStringLiteral("win32_mcp"));
    QCOMPARE(result.value(QStringLiteral("provider_tool")).toString(),
             QStringLiteral("health_check"));
    QCOMPARE(result.value(QStringLiteral("security_profile")).toString(),
             QStringLiteral("read_only"));
    QVERIFY(result.value(QStringLiteral("read_only_tool")).toBool(false));
    QVERIFY(!result.value(QStringLiteral("mcp_is_error")).toBool(true));
    QVERIFY2(result.value(QStringLiteral("mcp_result")).isObject(), shown.constData());

    const auto pid = native_mcp::healthPid(result.value(QStringLiteral("mcp_result")).toObject());
    QVERIFY2(pid.has_value(), qPrintable(failureDiagnostic(pid)));
    auto generation = native_mcp::ProcessGeneration::observe(*pid);
    QVERIFY2(generation.has_value(), qPrintable(failureDiagnostic(generation)));
    // The gateway's read-only server is not the browser host: it publishes no bridge, and writes
    // nothing in the LOCALAPPDATA this process gave it.
    const QString left = native_mcp::bridgeOrProfileFileOf(*pid, local_app_data.path());
    QVERIFY2(left.isEmpty(), qPrintable(left));
    QCOMPARE(pool.pooledSlotCount(), 1);

    QVERIFY(pool.closeAll().has_value());
    QCOMPARE(pool.pooledSlotCount(), 0);
    const auto exit = generation->waitForExit();
    QVERIFY2(exit.has_value(), qPrintable(failureDiagnostic(exit)));
}

// Owner ruling 2026-11-19 (U1): in Unattended a desktop-input or clipboard tool is refused
// through the gateway as the panel calls it, with no prompt and before the session pool is asked
// for a server; Assisted still asks (and a declined ask reaches no server either).
void AiMcpSessionPoolTests::unattendedDesktopInputNeverReachesThePool() {
    sak::ai::AiMcpSessionPool pool;
    sak::ai::AiProviderGateway gateway;
    gateway.setMcpSessionPool(&pool);
    int human_gate_calls = 0;
    const sak::ai::AiProviderGatewayToolCallbacks callbacks{
        .confirm =
            [&human_gate_calls](const QString&, const QString&, bool) {
                ++human_gate_calls;
                return false;
            },
        .offer_restore_point =
            [&human_gate_calls](const QString&, bool) {
                ++human_gate_calls;
                return true;
            }};
    for (const QString& tool : {QStringLiteral("mouse_click"),
                                QStringLiteral("type_text"),
                                QStringLiteral("clipboard_write")}) {
        const QJsonObject args{{QStringLiteral("operation"), QStringLiteral("win32_mcp_call")},
                               {QStringLiteral("arguments"),
                                QJsonObject{{QStringLiteral("tool_name"), tool}}}};
        const QJsonObject refused = sak::ai::AiProviderGatewayToolRunner::run(
            args, &gateway, sak::ai::AiProviderGatewayToolAccess::UnattendedFullAccess, callbacks);
        const QString error = refused.value(QStringLiteral("error_message")).toString();
        QCOMPARE(error,
                 QStringLiteral("refused in Unattended: it drives another app or the clipboard; "
                                "switch to Assisted to run this"));
        QCOMPARE(human_gate_calls, 0);
        QCOMPARE(pool.pooledSlotCount(), 0);
    }
    const QJsonObject args{
        {QStringLiteral("operation"), QStringLiteral("win32_mcp_call")},
        {QStringLiteral("arguments"),
         QJsonObject{{QStringLiteral("tool_name"), QStringLiteral("mouse_click")}}}};
    const QJsonObject declined = sak::ai::AiProviderGatewayToolRunner::run(
        args, &gateway, sak::ai::AiProviderGatewayToolAccess::AssistedFullAccess, callbacks);
    QCOMPARE(declined.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("User declined Win32 MCP action"));
    QCOMPARE(human_gate_calls, 1);
    QCOMPARE(pool.pooledSlotCount(), 0);
}

std::unique_ptr<sak::ai::AiMcpStdioSession> AiMcpSessionPoolTests::watchedSession(
    const std::shared_ptr<PoolWatchProbe>& probe) {
    auto session = std::make_unique<sak::ai::AiMcpStdioSession>();
    session->m_job_factory = [probe]() {
        probe->jobs.fetch_add(1);
        auto api = sak::WindowsProcessJob::nativeApi();
        const auto create_port = api.create_port;
        api.create_port =
            [probe, create_port](HANDLE file, HANDLE existing, ULONG_PTR key, DWORD threads) {
                const HANDLE port = create_port(file, existing, key, threads);
                probe->port.store(port);
                return port;
            };
        const auto set_information = api.set_information;
        api.set_information = [probe, set_information](
                                  HANDLE job, JOBOBJECTINFOCLASS kind, LPVOID info, DWORD size) {
            if (kind == JobObjectAssociateCompletionPortInformation) {
                const auto* association = static_cast<JOBOBJECT_ASSOCIATE_COMPLETION_PORT*>(info);
                probe->key.store(reinterpret_cast<ULONG_PTR>(association->CompletionKey));
            }
            return set_information(job, kind, info, size);
        };
        return sak::WindowsProcessJob::createWithApi(std::move(api));
    };
    return session;
}

void AiMcpSessionPoolTests::ownWin32ServerGetsOneActiveProcessAndOthersTheSetting_data() {
    QTest::addColumn<QString>("command");
    QTest::addColumn<bool>("mcp_mode");
    QTest::addColumn<int>("cap");
    QTest::addColumn<QString>("server_name");
    const QString own = QCoreApplication::applicationFilePath();
    const QString other = QDir(QCoreApplication::applicationDirPath())
                              .filePath(QStringLiteral("other_mcp_server.exe"));
    QTest::newRow("own-win32-server") << own << true << sak::ai::kAiMcpOwnServerActiveProcessLimit
                                      << QStringLiteral("S.A.K. win32 MCP server");
    QTest::newRow("own-binary-without-mcp-mode")
        << own << false << kConfiguredActiveProcesses << QFileInfo(own).fileName();
    QTest::newRow("other-binary-in-mcp-mode")
        << other << true << kConfiguredActiveProcesses << QStringLiteral("other_mcp_server.exe");
}

void AiMcpSessionPoolTests::ownWin32ServerGetsOneActiveProcessAndOthersTheSetting() {
    QFETCH(QString, command);
    QFETCH(bool, mcp_mode);
    QFETCH(int, cap);
    QFETCH(QString, server_name);
    const sak::ai::AiMcpProcessLimits configured{.active_processes = kConfiguredActiveProcesses,
                                                 .spawn_limit = kConfiguredSpawnLimit,
                                                 .spawn_window = kConfiguredSpawnWindow};
    auto request = requestWith(command, QStringLiteral("read_only"));
    if (mcp_mode) {
        request.environment.insert(QString::fromLatin1(kWin32McpModeEnv), QStringLiteral("1"));
    }
    const auto config = sak::ai::AiMcpSessionPool::sessionConfigFor(request, configured);
    QCOMPARE(config.process_limits.active_processes, cap);
    QCOMPARE(config.server_name, server_name);
    // The spawn-rate window applies to every server, S.A.K.'s own included.
    QCOMPARE(config.process_limits.spawn_limit, kConfiguredSpawnLimit);
    QCOMPARE(config.process_limits.spawn_window, kConfiguredSpawnWindow);
    QCOMPARE(config.command, command);
}

void AiMcpSessionPoolTests::processLimitSettingsAreReadAndRangeChecked_data() {
    QTest::addColumn<QVariantMap>("stored");
    QTest::addColumn<QString>("error");
    QTest::addColumn<int>("active_processes");
    QTest::addColumn<int>("spawn_limit");
    QTest::addColumn<int>("spawn_window_ms");
    const QString active_key = QStringLiteral("ai/mcp_external_active_process_limit");
    const QString spawn_key = QStringLiteral("ai/mcp_spawn_rate_limit");
    const QString window_key = QStringLiteral("ai/mcp_spawn_rate_window_ms");
    const QString range = QStringLiteral(
        "MCP process limit setting %1 is \"%2\"; it must be a whole number from %3 to %4");
    QTest::newRow("unset-uses-the-defaults")
        << QVariantMap{} << QString() << sak::ai::kAiMcpExternalActiveProcessLimit
        << sak::ai::kAiMcpSpawnRateLimit
        << static_cast<int>(sak::ai::kAiMcpSpawnRateWindow.count());
    QTest::newRow("stored-values")
        << QVariantMap{{active_key, QStringLiteral("24")},
                       {spawn_key, QStringLiteral("40")},
                       {window_key, QStringLiteral("9000")}}
        << QString() << kConfiguredActiveProcesses << kConfiguredSpawnLimit
        << static_cast<int>(kConfiguredSpawnWindow.count());
    QTest::newRow("zero-cap-is-refused")
        << QVariantMap{{active_key, QStringLiteral("0")}}
        << range.arg(active_key, QStringLiteral("0")).arg(1).arg(kMaxActiveSetting) << 0 << 0 << 0;
    QTest::newRow("words-are-refused")
        << QVariantMap{{spawn_key, QStringLiteral("lots")}}
        << range.arg(spawn_key, QStringLiteral("lots")).arg(1).arg(kMaxSpawnSetting) << 0 << 0 << 0;
    QTest::newRow("short-window-is-refused")
        << QVariantMap{{window_key, QStringLiteral("10")}}
        << range.arg(window_key, QStringLiteral("10")).arg(kMinWindowSetting).arg(kMaxWindowSetting)
        << 0 << 0 << 0;
}

void AiMcpSessionPoolTests::processLimitSettingsAreReadAndRangeChecked() {
    QFETCH(QVariantMap, stored);
    QFETCH(QString, error);
    QFETCH(int, active_processes);
    QFETCH(int, spawn_limit);
    QFETCH(int, spawn_window_ms);
    const auto limits = sak::ai::AiMcpSessionPool::processLimitSettingsFrom(
        [&stored](const QString& key) { return stored.value(key); });
    if (!error.isEmpty()) {
        QVERIFY(!limits.has_value());
        QCOMPARE(limits.error(), error);
        return;
    }
    QVERIFY2(limits.has_value(), qPrintable(failureDiagnostic(limits)));
    QCOMPARE(limits->active_processes, active_processes);
    QCOMPARE(limits->spawn_limit, spawn_limit);
    QCOMPARE(limits->spawn_window, std::chrono::milliseconds(spawn_window_ms));
}

void AiMcpSessionPoolTests::unreadableProcessLimitSettingsRefuseEveryServer() {
    const QString unreadable = QStringLiteral(
        "MCP process limit setting ai/mcp_spawn_rate_limit is \"lots\"; it must be a whole "
        "number from 1 to 4096");
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const QString marker_path = temporary_dir.filePath(QStringLiteral("first-process.marker"));
    sak::ai::AiMcpSessionPool pool;
    pool.m_process_limits = std::unexpected(unreadable);
    const auto request = fakePoolRequest(QStringLiteral("error-on-first-process"), marker_path);
    const auto called = pool.callTool(request);
    QVERIFY(!called.has_value());
    QCOMPARE(called.error(), unreadable);
    const auto listed = pool.listTools(request);
    QVERIFY(!listed.has_value());
    QCOMPARE(listed.error(), unreadable);
    // No uncapped fallback: no server process ever started.
    QVERIFY(!QFileInfo::exists(marker_path));
    QVERIFY(pool.closeAll().has_value());
}

// A store a newer build stamped is unhealthy (ConfigManager::isHealthy), and its limits are not
// read as if it held the defaults. The newer stamp is set in memory only and put back before any
// event loop runs, so the store on disk is never rewritten with it.
void AiMcpSessionPoolTests::unhealthySettingsStoreRefusesEveryServer() {
    const QString unhealthy =
        QStringLiteral("The settings store is unhealthy, so the MCP process limits cannot be read");
    auto& config = sak::ConfigManager::instance();
    QVERIFY(config.isHealthy());
    const QString schema_key = QString::fromLatin1(sak::ConfigManager::kSchemaVersionKey);
    const QVariant stored_schema = config.getValue(schema_key);
    QVERIFY(stored_schema.isValid());
    const auto restore = qScopeGuard([&] { config.setValue(schema_key, stored_schema); });
    config.setValue(schema_key, sak::ConfigManager::kCurrentSchemaVersion + 1);
    QVERIFY(!config.isHealthy());
    const auto limits = sak::ai::AiMcpSessionPool::processLimitSettingsFromConfig();
    sak::ai::AiMcpSessionPool pool;
    config.setValue(schema_key, stored_schema);
    QVERIFY(config.isHealthy());
    QVERIFY(!limits.has_value());
    QCOMPARE(limits.error(), unhealthy);

    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    const QString marker_path = temporary_dir.filePath(QStringLiteral("first-process.marker"));
    const auto called =
        pool.callTool(fakePoolRequest(QStringLiteral("error-on-first-process"), marker_path));
    QVERIFY(!called.has_value());
    QCOMPARE(called.error(), unhealthy);
    QVERIFY(!QFileInfo::exists(marker_path));
    QVERIFY(pool.closeAll().has_value());
}

void AiMcpSessionPoolTests::limitStoppedServerIsReportedOnceThenReopened() {
    QTemporaryDir temporary_dir;
    QVERIFY(temporary_dir.isValid());
    sak::ai::AiMcpSessionPool pool;
    pool.m_process_limits =
        sak::ai::AiMcpProcessLimits{.active_processes = sak::ai::kAiMcpExternalActiveProcessLimit,
                                    .spawn_limit = kPoolSpawnLimit,
                                    .spawn_window = kPoolSpawnWindow};
    auto probe = std::make_shared<PoolWatchProbe>();
    pool.m_session_factory = [probe]() {
        return watchedSession(probe);
    };
    const auto request = fakePoolRequest(QStringLiteral("empty-success"),
                                         temporary_dir.filePath(QStringLiteral("unused.marker")));
    auto server = observeFakeProcess(pool, request);
    QVERIFY2(server.has_value(), qPrintable(failureDiagnostic(server)));

    // An idle server whose family starts too many processes is ended by its Job's watch.
    QVERIFY(postNewProcesses(*probe, kPoolSpawnLimit + 1));
    const auto exited = server->waitForExit();
    QVERIFY2(exited.has_value(), qPrintable(failureDiagnostic(exited)));
    QCOMPARE(*exited, DWORD{sak::kWindowsProcessJobFailureExitCode});

    // The next call is told why, by name, instead of silently getting a new server.
    const auto stopped = pool.callTool(request);
    QVERIFY(!stopped.has_value());
    QCOMPARE(stopped.error(),
             QStringLiteral("MCP tool server %1 was stopped for exceeding its process limit: "
                            "spawn rate (more than %2 process starts within %3 ms)")
                 .arg(QFileInfo(QCoreApplication::applicationFilePath()).fileName())
                 .arg(kPoolSpawnLimit)
                 .arg(kPoolSpawnWindow.count()));
    // Reported once: the call after that runs on a fresh server in a fresh Job.
    auto replacement = observeFakeProcess(pool, request);
    QVERIFY2(replacement.has_value(), qPrintable(failureDiagnostic(replacement)));
    QCOMPARE(probe->jobs.load(), 2);
    QCOMPARE(pool.pooledSlotCount(), 1);
    QVERIFY(pool.closeAll().has_value());
}

int main(int argc, char* argv[]) {
    const QString fake_mode = qEnvironmentVariable(kFakeMcpModeEnv).trimmed();
    if (fake_mode == QLatin1String("empty-success") ||
        fake_mode == QLatin1String("error-on-first-process") ||
        fake_mode == QLatin1String("list-error-on-first-process")) {
        const native_mcp::OwnedChildDeadline deadline(kFakeProcessLifetimeMs,
                                                      kFakeProcessDeadlineExit);
        return runFakeMcpServer(fake_mode);
    }
    QCoreApplication application(argc, argv);
    AiMcpSessionPoolTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "test_ai_mcp_session_pool.moc"
