// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// AiRestorePointService: the AI session's restore point, created through the elevated helper off
// the GUI thread (D2). The reply rules (a timed-out or canceled run never counts, the success
// marker and exit code 0 are both required); start() returns before the result and finished()
// arrives exactly once, never inside start(); a second start while one runs and a start with no
// broker are refused; the elevation holds' task stays marked while the task runs; the script
// keeps its stop-on-error lines. The broker is a stand-in: no helper process starts and no UAC
// prompt shows.

#include "sak/ai/approval/ai_restore_point_service.h"
#include "sak/ai/tools/ai_elevation_holds.h"
#include "sak/elevation_broker.h"
#include "sak/error_codes.h"
#include "sak/program_integrity.h"

#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

using namespace sak::ai;

namespace {

constexpr int kWaitMs = 5000;
/// How long a test keeps the event loop running to see that nothing more arrives.
constexpr int kQuietMs = 100;
constexpr auto kWorkerPollSlice = std::chrono::milliseconds(5);
/// The longest the stand-in helper holds a task before it answers on its own.
constexpr int kWorkerGiveUpSlices = 2000;
constexpr int kScriptFailureExitCode = 1;
constexpr auto kReason = "Create AI session restore point";

QJsonObject createdReply() {
    return QJsonObject{
        {QStringLiteral("stdout"), QStringLiteral("restore-point-created\r\n")},
        {QStringLiteral("stderr"), QString()},
        {QStringLiteral("exit_code"), kAiRestorePointSuccessExitCode},
        {QStringLiteral("timed_out"), false},
        {QStringLiteral("cancelled"), false},
    };
}

QJsonObject cancelledReply() {
    QJsonObject reply = createdReply();
    reply.insert(QStringLiteral("stdout"), QString());
    reply.insert(QStringLiteral("exit_code"), kScriptFailureExitCode);
    reply.insert(QStringLiteral("cancelled"), true);
    return reply;
}

/// The elevated helper, faked at the broker: records each task, holds it while the test says
/// so, and answers a cancel with a canceled reply.
class FakeBroker final : public sak::ElevationBroker {
public:
    auto executeTask(const QString& task_id, const QString& reason, const QJsonObject& payload)
        -> std::expected<sak::ElevatedTaskResult, sak::error_code> override {
        {
            const std::scoped_lock lock(m_mutex);
            m_task_ids << task_id;
            m_reasons << reason;
            m_payloads << payload;
        }
        inside.fetch_add(1);
        for (int slice = 0; slice < kWorkerGiveUpSlices && hold.load() && !cancel_requested.load();
             ++slice) {
            std::this_thread::sleep_for(kWorkerPollSlice);
        }
        if (refusal.has_value()) {
            return std::unexpected(*refusal);
        }
        sak::ElevatedTaskResult result;
        result.success = true;
        result.data = cancel_requested.load() ? cancelledReply() : reply;
        return result;
    }

    void cancelCurrentTask() override {
        cancels.fetch_add(1);
        cancel_requested.store(true);
    }

    [[nodiscard]] QStringList taskIds() const {
        const std::scoped_lock lock(m_mutex);
        return m_task_ids;
    }
    [[nodiscard]] QStringList reasons() const {
        const std::scoped_lock lock(m_mutex);
        return m_reasons;
    }
    [[nodiscard]] QList<QJsonObject> payloads() const {
        const std::scoped_lock lock(m_mutex);
        return m_payloads;
    }

    std::atomic_bool hold{false};
    std::atomic_bool cancel_requested{false};
    std::atomic_int inside{0};
    std::atomic_int cancels{0};
    /// Set before a task starts: the helper's refusal instead of a reply.
    std::optional<sak::error_code> refusal;
    /// Set before a task starts: the reply the helper gives.
    QJsonObject reply = createdReply();

private:
    mutable std::mutex m_mutex;
    QStringList m_task_ids;
    QStringList m_reasons;
    QList<QJsonObject> m_payloads;
};

class FakeHelper final : public IAiElevationHelper {
public:
    bool start() override { return true; }
    bool refresh() override { return true; }
    void shutdown() override { shutdowns.fetch_add(1); }

    std::atomic_int shutdowns{0};
};

/// Every finished() a service emitted, in order.
struct Results {
    explicit Results(const AiRestorePointService& service) {
        QObject::connect(&service,
                         &AiRestorePointService::finished,
                         &service,
                         [this](const AiRestorePointResult& result) { list.append(result); });
    }
    QList<AiRestorePointResult> list;
};

}  // namespace

class TestAiRestorePointService : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Every program that can reach an elevation records its own file first, as the app does
    // (test_program_integrity: everyProgramThatCanElevateRecordsItself).
    void initTestCase() { sak::program_integrity::captureRunningImageIdentity(); }

    void parseResponseTable_data() {
        QTest::addColumn<QJsonObject>("response");
        QTest::addColumn<bool>("created");
        QTest::addColumn<int>("exit_code");
        QTest::addColumn<QString>("error_part");

        const QJsonObject created = createdReply();
        QTest::newRow("created") << created << true << 0 << QString();

        QJsonObject no_marker = created;
        no_marker.insert(QStringLiteral("stdout"), QStringLiteral("done"));
        QTest::newRow("exit 0 without the marker")
            << no_marker << false << 0 << QStringLiteral("without confirming a restore point");

        QJsonObject failed_exit = created;
        failed_exit.insert(QStringLiteral("exit_code"), kScriptFailureExitCode);
        failed_exit.insert(QStringLiteral("stderr"), QStringLiteral("Access is denied"));
        QTest::newRow("marker with a nonzero exit")
            << failed_exit << false << kScriptFailureExitCode
            << QStringLiteral("exited with code 1: Access is denied");

        QJsonObject timed_out = created;
        timed_out.insert(QStringLiteral("timed_out"), true);
        QTest::newRow("timed out with the marker and exit 0")
            << timed_out << false << 0 << QStringLiteral("timed out");

        QJsonObject cancelled = created;
        cancelled.insert(QStringLiteral("cancelled"), true);
        QTest::newRow("canceled with the marker and exit 0")
            << cancelled << false << 0 << QStringLiteral("was canceled");

        QTest::newRow("missing fields") << QJsonObject{} << false << kAiRestorePointNoExitCode
                                        << QStringLiteral("exited with code -1");

        const QJsonObject helper_error{
            {QStringLiteral("exit_code"), kAiRestorePointNoExitCode},
            {QStringLiteral("error_message"),
             QStringLiteral("Failed to start elevated PowerShell")},
        };
        QTest::newRow("the helper's own error")
            << helper_error << false << kAiRestorePointNoExitCode
            << QStringLiteral("Failed to start elevated PowerShell");
    }

    void parseResponseTable() {
        QFETCH(QJsonObject, response);
        QFETCH(bool, created);
        QFETCH(int, exit_code);
        QFETCH(QString, error_part);
        const AiRestorePointResult result = AiRestorePointService::parseResponse(response);
        QCOMPARE(result.created, created);
        QCOMPARE(result.exit_code, exit_code);
        QVERIFY(!result.request_failed);
        QCOMPARE(result.error_message.isEmpty(), created);
        QVERIFY2(result.error_message.contains(error_part), qPrintable(result.error_message));
    }

    void outputDetailPrefersStderr() {
        QJsonObject reply = createdReply();
        reply.insert(QStringLiteral("exit_code"), kScriptFailureExitCode);
        reply.insert(QStringLiteral("stdout"), QStringLiteral("  partial  "));
        QCOMPARE(AiRestorePointService::parseResponse(reply).output_detail,
                 QStringLiteral("partial"));
        reply.insert(QStringLiteral("stderr"), QStringLiteral(" denied "));
        QCOMPARE(AiRestorePointService::parseResponse(reply).output_detail,
                 QStringLiteral("denied"));
    }

    void startReturnsBeforeTheResultAndFinishesOnce() {
        FakeBroker broker;
        AiRestorePointService service(&broker);
        Results results(service);
        QVERIFY(service.start(QString::fromLatin1(kReason)).has_value());
        QVERIFY(results.list.isEmpty());
        QVERIFY(service.isRunning());
        QTRY_COMPARE_WITH_TIMEOUT(results.list.size(), 1, kWaitMs);
        QTest::qWait(kQuietMs);
        QCOMPARE(results.list.size(), 1);
        QVERIFY(!service.isRunning());
        const AiRestorePointResult& result = results.list.first();
        QVERIFY(result.created);
        QVERIFY(result.description.startsWith(QStringLiteral("SAK AI session ")));
        QCOMPARE(broker.taskIds(), QStringList{QString(kAiRestorePointTask)});
        QCOMPARE(broker.reasons(), QStringList{QString::fromLatin1(kReason)});
        QVERIFY(broker.payloads().first() ==
                AiRestorePointService::payload(AiRestorePointService::script(result.description)));
    }

    void aSecondStartWhileRunningIsRefused() {
        FakeBroker broker;
        broker.hold = true;
        AiRestorePointService service(&broker);
        Results results(service);
        QVERIFY(service.start(QString::fromLatin1(kReason)).has_value());
        const auto second = service.start(QString::fromLatin1(kReason));
        QVERIFY(!second.has_value());
        QVERIFY(second.error() == AiRestorePointStartRefusal::AlreadyRunning);
        broker.hold = false;
        QTRY_COMPARE_WITH_TIMEOUT(results.list.size(), 1, kWaitMs);
        QTest::qWait(kQuietMs);
        QCOMPARE(results.list.size(), 1);
        QCOMPARE(broker.taskIds().size(), 1);
        // The refusal ends with the run: the next start is accepted.
        QVERIFY(service.start(QString::fromLatin1(kReason)).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(results.list.size(), 2, kWaitMs);
    }

    void noBrokerIsRefused() {
        AiRestorePointService service(nullptr);
        Results results(service);
        const auto started = service.start(QString::fromLatin1(kReason));
        QVERIFY(!started.has_value());
        QVERIFY(started.error() == AiRestorePointStartRefusal::NoBroker);
        QTest::qWait(kQuietMs);
        QVERIFY(results.list.isEmpty());
        const AiRestorePointResult created = service.create(QString::fromLatin1(kReason));
        QVERIFY(!created.created);
        QVERIFY(created.request_failed);
        QCOMPARE(created.error_message,
                 aiRestorePointStartRefusalText(AiRestorePointStartRefusal::NoBroker));
        const auto seam_result = service.unattendedSeam(QString::fromLatin1(kReason))();
        QVERIFY(!seam_result.has_value());
        QCOMPARE(seam_result.error(), created.error_message);
    }

    void aHelperRefusalIsARequestFailure() {
        FakeBroker broker;
        broker.refusal = sak::error_code::elevation_denied;
        AiRestorePointService service(&broker);
        const AiRestorePointResult result = service.create(QString::fromLatin1(kReason));
        QVERIFY(!result.created);
        QVERIFY(result.request_failed);
        QCOMPARE(result.error_message, QStringLiteral("User cancelled elevation request"));
    }

    void theUnattendedSeamCarriesTheReason() {
        FakeBroker broker;
        AiRestorePointService service(&broker);
        const auto seam = service.unattendedSeam(QString::fromLatin1(kReason));
        QVERIFY(seam().has_value());
        broker.reply = cancelledReply();
        const auto failed = seam();
        QVERIFY(!failed.has_value());
        QVERIFY2(failed.error().contains(QStringLiteral("was canceled")),
                 qPrintable(failed.error()));
    }

    void theHoldsKeepTheHelperWhileTheTaskRuns() {
        const auto helper = std::make_shared<FakeHelper>();
        const std::shared_ptr<AiElevationHolds> holds = AiElevationHolds::create(helper);
        const auto session = holds->newHold();
        QVERIFY(session->acquire());
        FakeBroker broker;
        broker.hold = true;
        AiRestorePointService service(&broker, holds);
        Results results(service);
        QVERIFY(service.start(QString::fromLatin1(kReason)).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(broker.inside.load(), 1, kWaitMs);
        session->release();
        QCOMPARE(helper->shutdowns.load(), 0);
        QVERIFY(holds->helperShutdownPending());
        broker.hold = false;
        QTRY_COMPARE_WITH_TIMEOUT(results.list.size(), 1, kWaitMs);
        QCOMPARE(helper->shutdowns.load(), 1);
        QVERIFY(!holds->helperShutdownPending());
    }

    void destroyedWhileRunningCancelsAndDeliversNothing() {
        FakeBroker broker;
        broker.hold = true;
        auto service = std::make_unique<AiRestorePointService>(&broker);
        const auto results = std::make_shared<QList<AiRestorePointResult>>();
        QObject::connect(service.get(),
                         &AiRestorePointService::finished,
                         this,
                         [results](const AiRestorePointResult& result) {
                             results->append(result);
                         });
        QVERIFY(service->start(QString::fromLatin1(kReason)).has_value());
        QTRY_COMPARE_WITH_TIMEOUT(broker.inside.load(), 1, kWaitMs);
        service.reset();
        QCOMPARE(broker.cancels.load(), 1);
        QTest::qWait(kQuietMs);
        QVERIFY(results->isEmpty());
    }

    void theScriptKeepsItsStopOnErrorLines() {
        const QString script = AiRestorePointService::script(QStringLiteral("SAK AI session X"));
        // Load-bearing: without both, a non-terminating Checkpoint-Computer error never reaches
        // catch and the marker is printed with exit 0 for a restore point never created.
        QVERIFY(script.startsWith(QStringLiteral("$ErrorActionPreference = 'Stop'; ")));
        QVERIFY(script.contains(QStringLiteral(
            "Checkpoint-Computer -Description 'SAK AI session X' -RestorePointType MODIFY_SETTINGS "
            "-ErrorAction Stop -WarningVariable wv -WarningAction Continue; ")));
        // A restore point Windows skipped with only a warning (its once-a-day limit) is refused.
        QVERIFY(script.contains(
            QStringLiteral("if ($wv) { Write-Error ($wv | Out-String); exit 1 }; ")));
        QVERIFY(script.contains(QStringLiteral("Write-Output 'restore-point-created' }")));
        QVERIFY(script.endsWith(QStringLiteral("catch { Write-Error $_; exit 1 }")));
        QVERIFY(AiRestorePointService::script(QStringLiteral("it's"))
                    .contains(QStringLiteral("-Description 'it''s' ")));
    }

    void thePayloadCarriesTheLimits() {
        const QJsonObject payload = AiRestorePointService::payload(QStringLiteral("script"));
        QCOMPARE(payload.value(QStringLiteral("command")).toString(), QStringLiteral("script"));
        QCOMPARE(payload.value(QStringLiteral("timeout_seconds")).toInt(),
                 kAiRestorePointTimeoutSec);
        QCOMPARE(payload.value(QStringLiteral("max_output_bytes")).toInt(),
                 kAiRestorePointMaxOutputBytes);
    }
};

QTEST_GUILESS_MAIN(TestAiRestorePointService)
#include "test_ai_restore_point_service.moc"
