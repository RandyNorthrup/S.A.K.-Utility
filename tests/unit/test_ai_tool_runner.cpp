// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The tool runner contract (IAiToolRunner) and the product runner behind it
// (AiFamilyToolRunner): every accepted call settles exactly once, always from the event loop; a
// second or unknown settlement is refused; observers see a settlement before the signal; run()
// refuses empty, in-flight and replayed call ids and a fifth call in flight; a call stopped
// before its worker began settles Cancelled, one stopped while it ran settles Interrupted only
// after its work returned; cancelAll settles each call once; read calls overlap; prepare() fills
// what the permission judge reads. The families here are scripted; the real families have their
// own suites.

#include "sak/ai/ai_harness_constants.h"
#include "sak/ai/ai_lease_manager.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include "../support/ai_fake_tool_runner.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>

using namespace sak::ai;

namespace {

constexpr int kSettleWaitMs = 5000;
constexpr auto kWorkerPollSlice = std::chrono::milliseconds(5);
/// The longest a scripted worker waits for the test before it gives up on its own.
constexpr int kWorkerGiveUpSlices = 2000;

OpenAIFunctionCall makeCall(const QString& call_id,
                            const QString& name,
                            const QJsonObject& arguments = {}) {
    OpenAIFunctionCall call;
    call.call_id = call_id;
    call.name = name;
    call.arguments_json =
        QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
    return call;
}

AiToolRunRequest makeRequest(const QString& call_id,
                             const QString& name,
                             const QJsonObject& arguments = {},
                             AiToolPolicy policy = AiToolPolicy::ReadOnlyPc) {
    AiToolRunRequest request;
    request.call = makeCall(call_id, name, arguments);
    request.item_id = QStringLiteral("item_%1").arg(call_id);
    request.turn_id = QStringLiteral("turn_1");
    request.context.access_mode = AiAccessMode::AssistedFullAccess;
    request.context.session_policy = policy;
    return request;
}

/// Blocks a scripted worker until the test opens it, its call is stopped, or it gives up.
struct Latch {
    std::atomic_bool open{false};
    std::atomic_int inside{0};

    /// True when the latch opened; false when the call was stopped or the wait gave up.
    bool waitIn(const AiToolCallContext& context) {
        inside.fetch_add(1);
        for (int slice = 0; slice < kWorkerGiveUpSlices; ++slice) {
            if (open.load()) {
                return true;
            }
            if (context.cancellationRequested()) {
                return false;
            }
            std::this_thread::sleep_for(kWorkerPollSlice);
        }
        return false;
    }
};

/// A family whose calls run the test's body.
class ScriptedFamily final : public IAiToolFamilyHandler {
public:
    using Body = std::function<QJsonObject(const AiToolCallContext&, const QJsonObject&)>;

    ScriptedFamily(QStringList names, Body body)
        : m_names(std::move(names)), m_body(std::move(body)) {}

    [[nodiscard]] QStringList toolNames() const override { return m_names; }

    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override {
        AiToolCallRequest request;
        request.tool_name = tool_name;
        request.operation = arguments.value(QStringLiteral("operation")).toString();
        request.command_preview = arguments.value(QStringLiteral("query")).toString();
        request.requires_admin = arguments.value(QStringLiteral("requires_admin")).toBool(false);
        return request;
    }

    void prepare(const QString& /*tool_name*/,
                 const QJsonObject& arguments,
                 const AiToolCallContext& /*context*/,
                 AiToolPreparation* preparation) const override {
        if (arguments.contains(QStringLiteral("refuse"))) {
            preparation->refusal = arguments.value(QStringLiteral("refuse")).toString();
        }
        preparation->subject.target = arguments.value(QStringLiteral("target")).toString();
    }

    [[nodiscard]] QJsonObject execute(const QString& /*tool_name*/,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& /*decision*/) const override {
        return m_body(context, arguments);
    }

private:
    QStringList m_names;
    Body m_body;
};

QJsonObject succeeded(const QString& what) {
    return QJsonObject{{QStringLiteral("success"), true}, {QStringLiteral("what"), what}};
}

/// Every settlement and output delta a runner delivered, in order, plus what observers saw.
class Recorder final : public IAiToolSettlementObserver {
public:
    explicit Recorder(IAiToolRunner* runner) : m_runner(runner) {
        runner->addSettlementObserver(this);
        QObject::connect(
            runner, &IAiToolRunner::settled, runner, [this](const AiToolSettlement& settlement) {
                settlements.append(settlement);
                events.append(QStringLiteral("signal:") + settlement.call.call_id);
            });
        QObject::connect(runner,
                         &IAiToolRunner::outputDelta,
                         runner,
                         [this](const QString& call_id, const QString& text) {
                             events.append(QStringLiteral("delta:%1:%2").arg(call_id, text));
                         });
        QObject::connect(runner, &IAiToolRunner::idle, runner, [this] { ++idle_count; });
    }
    ~Recorder() override { m_runner->removeSettlementObserver(this); }
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;
    Recorder(Recorder&&) = delete;
    Recorder& operator=(Recorder&&) = delete;

    void toolCallSettled(const AiToolSettlement& settlement) override {
        events.append(QStringLiteral("observer:") + settlement.call.call_id);
    }

    [[nodiscard]] int countFor(const QString& call_id) const {
        int count = 0;
        for (const AiToolSettlement& settlement : settlements) {
            count += settlement.call.call_id == call_id ? 1 : 0;
        }
        return count;
    }
    [[nodiscard]] const AiToolSettlement* find(const QString& call_id) const {
        for (const AiToolSettlement& settlement : settlements) {
            if (settlement.call.call_id == call_id) {
                return &settlement;
            }
        }
        return nullptr;
    }

    QList<AiToolSettlement> settlements;
    QStringList events;
    int idle_count{0};

private:
    IAiToolRunner* m_runner;
};

}  // namespace

class TestAiToolRunner : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // ------------------------------------------------------------------ the contract (fake)

    void acceptedCallSettlesOnceFromTheEventLoop() {
        sak::test::AiFakeToolRunner runner;
        Recorder recorder(&runner);
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        // Never inside run(): nothing is delivered until the event loop runs.
        QCOMPARE(recorder.settlements.size(), 0);
        QVERIFY(runner.isInFlight(QStringLiteral("c1")));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        QCOMPARE(recorder.settlements.first().output.call_id, QStringLiteral("c1"));
        QVERIFY(!recorder.settlements.first().output.output.isEmpty());
        QCOMPARE(aiToolSettlementItemStatus(recorder.settlements.first()),
                 QString(kAiItemStatusCompleted));
        QVERIFY(!runner.isInFlight(QStringLiteral("c1")));
        QCOMPARE(recorder.idle_count, 1);
    }

    void secondSettlementOfOneCallIsRefused() {
        sak::test::AiFakeToolRunner runner;
        Recorder recorder(&runner);
        runner.setHoldRuns(true);
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        QVERIFY(runner.finish(QStringLiteral("c1")));
        AiToolSettlement again;
        again.call = makeCall(QStringLiteral("c1"), QStringLiteral("sak_skill"));
        again.kind = AiToolSettlementKind::Error;
        again.output = aiToolErrorOutput(again.call, QStringLiteral("second"));
        runner.settleForTest(again);
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        // A later replay after the delivery is refused as well.
        runner.settleForTest(again);
        QTest::qWait(1);
        QCOMPARE(recorder.countFor(QStringLiteral("c1")), 1);
        QCOMPARE(runner.deliveryCount(QStringLiteral("c1")), 1);
        QCOMPARE(runner.contractViolations(), 2);
        QCOMPARE(recorder.settlements.first().kind, AiToolSettlementKind::Output);
    }

    // A note belongs to a call that is running: none for an unknown call, none once it settled.
    void aNoteIsReportedOnlyWhileTheCallRuns() {
        sak::test::AiFakeToolRunner runner;
        QStringList notes;
        connect(&runner,
                &IAiToolRunner::noteReported,
                &runner,
                [&notes](const QString& call_id, const QString& text) {
                    notes.append(call_id + QLatin1Char(':') + text);
                });
        Recorder recorder(&runner);
        runner.setHoldRuns(true);
        QVERIFY(!runner.emitNote(QStringLiteral("c1"), QStringLiteral("early")));
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        QVERIFY(runner.emitNote(QStringLiteral("c1"), QStringLiteral("working")));
        QVERIFY(runner.finish(QStringLiteral("c1")));
        QVERIFY(!runner.emitNote(QStringLiteral("c1"), QStringLiteral("late")));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        QVERIFY(!runner.emitNote(QStringLiteral("c1"), QStringLiteral("after")));
        QCOMPARE(notes, QStringList({QStringLiteral("c1:working")}));
    }

    void settlementOfACallNeverAcceptedIsRefused() {
        sak::test::AiFakeToolRunner runner;
        Recorder recorder(&runner);
        AiToolSettlement stray;
        stray.call = makeCall(QStringLiteral("ghost"), QStringLiteral("sak_skill"));
        stray.output = aiToolErrorOutput(stray.call, QStringLiteral("stray"));
        runner.settleForTest(stray);
        QTest::qWait(1);
        QCOMPARE(recorder.settlements.size(), 0);
        QCOMPARE(runner.contractViolations(), 1);
    }

    void runRefusesEmptyInFlightAndReplayedCallIds() {
        sak::test::AiFakeToolRunner runner;
        Recorder recorder(&runner);
        runner.setHoldRuns(true);
        QCOMPARE(runner.run(makeRequest(QString(), QStringLiteral("sak_skill"))).error(),
                 AiToolRunRefusal::EmptyCallId);
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        QCOMPARE(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))).error(),
                 AiToolRunRefusal::CallAlreadyInFlight);
        QVERIFY(runner.finish(QStringLiteral("c1")));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        QCOMPARE(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))).error(),
                 AiToolRunRefusal::CallAlreadySettled);
        QCOMPARE(runner.startedRequests().size(), 1);
        QVERIFY(!aiToolRunRefusalText(AiToolRunRefusal::TooManyInFlight).isEmpty());
    }

    void runRefusesACallBeyondTheParallelLimit() {
        sak::test::AiFakeToolRunner runner;
        runner.setHoldRuns(true);
        for (qsizetype index = 0; index < kAiMaxParallelReadCalls; ++index) {
            QVERIFY(runner.run(
                makeRequest(QStringLiteral("c%1").arg(index), QStringLiteral("sak_skill"))));
        }
        QCOMPARE(
            runner.run(makeRequest(QStringLiteral("over"), QStringLiteral("sak_skill"))).error(),
            AiToolRunRefusal::TooManyInFlight);
        QCOMPARE(runner.cancelAll(QStringLiteral("done")), kAiMaxParallelReadCalls);
    }

    void observersSeeEachSettlementBeforeTheSignal() {
        sak::test::AiFakeToolRunner runner;
        Recorder recorder(&runner);
        QVERIFY(runner.run(makeRequest(QStringLiteral("a"), QStringLiteral("sak_skill"))));
        QVERIFY(runner.run(makeRequest(QStringLiteral("b"), QStringLiteral("sak_skill"))));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 2, kSettleWaitMs);
        QCOMPARE(recorder.events,
                 (QStringList{
                     QStringLiteral("observer:a"),
                     QStringLiteral("signal:a"),
                     QStringLiteral("observer:b"),
                     QStringLiteral("signal:b"),
                 }));
    }

    void fakeStopsAHeldCallAsInterrupted() {
        sak::test::AiFakeToolRunner runner;
        Recorder recorder(&runner);
        runner.setHoldRuns(true);
        runner.setMutatingTools({QStringLiteral("run_powershell")});
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("run_powershell"))));
        QVERIFY(runner.cancel(QStringLiteral("c1"), QString(kAiToolInterruptedByStop)));
        QVERIFY(!runner.cancel(QStringLiteral("c1"), QString(kAiToolInterruptedByStop)));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        const AiToolSettlement& settled = recorder.settlements.first();
        QCOMPARE(settled.kind, AiToolSettlementKind::Interrupted);
        QVERIFY(settled.mutating);
        QCOMPARE(aiToolSettlementItemStatus(settled), QString(kAiItemStatusInterrupted));
    }

    void fakePrepareReturnsTheScriptedPreparation() {
        sak::test::AiFakeToolRunner runner;
        AiToolPreparation scripted;
        scripted.query.tool_name = QStringLiteral("run_powershell");
        scripted.query.tool_class = AiToolClass::Shell;
        scripted.query.policy_decision.catastrophic_change = true;
        scripted.query.needs_elevation = true;
        scripted.mutating = true;
        runner.scriptPreparation(QStringLiteral("run_powershell"), scripted);
        runner.setRefusedTool(QStringLiteral("run_powershell"), QStringLiteral("ignored"));
        const AiToolPreparation got =
            runner.prepare(makeCall(QStringLiteral("c1"), QStringLiteral("run_powershell")), {});
        QVERIFY(got.refusal.isEmpty());
        QVERIFY(got.query.policy_decision.catastrophic_change);
        QVERIFY(got.query.needs_elevation);
        QVERIFY(got.mutating);
        QVERIFY(!got.parallel_read);
        QVERIFY(runner.prepare(makeCall(QStringLiteral("c2"), QStringLiteral("sak_skill")), {})
                    .parallel_read);
    }

    void callerSettlementsCarryTheirReasons() {
        const AiToolRunRequest request = makeRequest(QStringLiteral("c1"),
                                                     QStringLiteral("run_powershell"));
        const AiToolSettlement cancelled =
            aiToolCancelledSettlement(request, QString(kAiToolCancelledByStop));
        QCOMPARE(cancelled.kind, AiToolSettlementKind::Cancelled);
        QCOMPARE(cancelled.output.call_id, QStringLiteral("c1"));
        QVERIFY(cancelled.output.output.contains(QString(kAiToolCancelledByStop)));
        QVERIFY(!cancelled.started);
        QCOMPARE(aiToolSettlementItemStatus(cancelled), QString(kAiItemStatusCancelled));
        const AiToolSettlement refused =
            aiToolRefusedSettlement(request, QStringLiteral("denied by policy"));
        QCOMPARE(refused.kind, AiToolSettlementKind::Error);
        QVERIFY(refused.output.output.contains(QStringLiteral("denied by policy")));
        QCOMPARE(aiToolSettlementItemStatus(refused), QString(kAiItemStatusFailed));
    }

    // ------------------------------------------------------------------ the product runner

    void unknownToolAndBadArgumentsSettleAsErrors() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_skill")},
            [](const AiToolCallContext&, const QJsonObject&) { return succeeded("skill"); })));
        const OpenAIFunctionCall unknown = makeCall(QStringLiteral("u"), QStringLiteral("nope"));
        QVERIFY(!runner.prepare(unknown, {}).refusal.isEmpty());
        AiToolRunRequest bad = makeRequest(QStringLiteral("b"), QStringLiteral("sak_skill"));
        bad.call.arguments_json = QStringLiteral("{not json");
        QVERIFY(!runner.prepare(bad.call, bad.context).refusal.isEmpty());
        QVERIFY(runner.run(makeRequest(QStringLiteral("u"), QStringLiteral("nope"))));
        QVERIFY(runner.run(bad));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 2, kSettleWaitMs);
        for (const AiToolSettlement& settled : std::as_const(recorder.settlements)) {
            QCOMPARE(settled.kind, AiToolSettlementKind::Error);
            QVERIFY(!settled.started);
            QVERIFY(!settled.output.output.isEmpty());
        }
    }

    void readCallSettlesWithItsOutputAfterItsDeltas() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_skill")},
            [](const AiToolCallContext& context, const QJsonObject&) {
                context.reportOutput(QStringLiteral("one"));
                context.reportOutput(QStringLiteral("two"));
                return succeeded("skill");
            })));
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        QCOMPARE(recorder.events,
                 (QStringList{
                     QStringLiteral("delta:c1:one"),
                     QStringLiteral("delta:c1:two"),
                     QStringLiteral("observer:c1"),
                     QStringLiteral("signal:c1"),
                 }));
        const AiToolSettlement& settled = recorder.settlements.first();
        QCOMPARE(settled.kind, AiToolSettlementKind::Output);
        QVERIFY(settled.started);
        QVERIFY(!settled.mutating);
        QVERIFY(settled.output.output.contains(QStringLiteral("\"what\":\"skill\"")));
        QCOMPARE(settled.item_id, QStringLiteral("item_c1"));
        QCOMPARE(runner.contractViolations(), 0);
    }

    void toolReportedFailureIsAFailedOutput() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_skill")},
            [](const AiToolCallContext&, const QJsonObject&) {
                return QJsonObject{
                    {QStringLiteral("success"), false},
                    {QStringLiteral("error_message"), QStringLiteral("no skill")},
                };
            })));
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        const AiToolSettlement& settled = recorder.settlements.first();
        QCOMPARE(settled.kind, AiToolSettlementKind::Output);
        QVERIFY(settled.tool_reported_failure);
        QCOMPARE(settled.failure_reason, QStringLiteral("no skill"));
        QCOMPARE(aiToolSettlementItemStatus(settled), QString(kAiItemStatusFailed));
    }

    void policyRefusalAtRunTimeSettlesAsError() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        std::atomic_bool executed{false};
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_package_manager")},
            [&executed](const AiToolCallContext&, const QJsonObject&) {
                executed.store(true);
                return succeeded("install");
            })));
        const QJsonObject install{
            {QStringLiteral("operation"), QStringLiteral("install")},
            {QStringLiteral("package_id"), QStringLiteral("git")},
        };
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"),
                                       QStringLiteral("sak_package_manager"),
                                       install,
                                       AiToolPolicy::NoLocalExecution)));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        const AiToolSettlement& settled = recorder.settlements.first();
        QCOMPARE(settled.kind, AiToolSettlementKind::Error);
        QVERIFY(settled.mutating);
        QVERIFY(!executed.load());
        // The policy gate refused it before the family: it never began executing.
        QVERIFY(!settled.started);
        QVERIFY(!settled.metadata.value(QStringLiteral("policy_allowed")).toBool(true));
    }

    // A call the lease gate refuses (no lease manager) settles as an error that never started,
    // and the runner says it has no lease manager; with one set it does, and the call runs.
    void aCallTheLeaseGateRefusedNeverStarted() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        std::atomic_bool executed{false};
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_package_manager")},
            [&executed](const AiToolCallContext&, const QJsonObject&) {
                executed.store(true);
                return succeeded("install");
            })));
        QVERIFY(!runner.hasLeaseManager());
        const QJsonObject install{
            {QStringLiteral("operation"), QStringLiteral("install")},
            {QStringLiteral("package_id"), QStringLiteral("git")},
        };
        AiToolRunRequest request = makeRequest(QStringLiteral("c1"),
                                               QStringLiteral("sak_package_manager"),
                                               install,
                                               AiToolPolicy::MutatingRequiresLease);
        request.context.user_message = QStringLiteral("please install git");
        QVERIFY(runner.run(request));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        const AiToolSettlement& refused = recorder.settlements.first();
        QCOMPARE(refused.kind, AiToolSettlementKind::Error);
        QVERIFY(refused.mutating);
        QVERIFY(!refused.started);
        QVERIFY(!executed.load());
        QVERIFY(refused.metadata.value(QStringLiteral("lease_denied")).toBool(false));

        AiLeaseManager leases;
        AiFamilyToolRunner leased;
        leased.setLeaseManager(&leases);
        QVERIFY(leased.hasLeaseManager());
    }

    void mutatingCallRunsUnderALease() {
        AiLeaseManager leases;
        AiFamilyToolRunner runner;
        runner.setLeaseManager(&leases);
        Recorder recorder(&runner);
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_package_manager")},
            [](const AiToolCallContext& context, const QJsonObject&) {
                return QJsonObject{{QStringLiteral("success"), !context.lease_id.isEmpty()}};
            })));
        const QJsonObject install{
            {QStringLiteral("operation"), QStringLiteral("install")},
            {QStringLiteral("package_id"), QStringLiteral("git")},
        };
        AiToolRunRequest request = makeRequest(QStringLiteral("c1"),
                                               QStringLiteral("sak_package_manager"),
                                               install,
                                               AiToolPolicy::MutatingRequiresLease);
        request.context.user_message = QStringLiteral("please install git");
        QVERIFY(runner.run(request));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        const AiToolSettlement& settled = recorder.settlements.first();
        QCOMPARE(settled.kind, AiToolSettlementKind::Output);
        QVERIFY2(!settled.tool_reported_failure, qPrintable(settled.output.output));
        QVERIFY(settled.mutating);
        QVERIFY(settled.started);
    }

    void stopWhileRunningSettlesInterruptedAfterTheWorkReturned() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        const auto latch = std::make_shared<Latch>();
        const auto returned = std::make_shared<std::atomic_bool>(false);
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_skill")},
            [latch, returned](const AiToolCallContext& context, const QJsonObject&) {
                const bool opened = latch->waitIn(context);
                returned->store(true);
                return QJsonObject{{QStringLiteral("success"), opened}};
            })));
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        QTRY_COMPARE_WITH_TIMEOUT(latch->inside.load(), 1, kSettleWaitMs);
        QVERIFY(runner.cancel(QStringLiteral("c1"), QString(kAiToolInterruptedByStop)));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        // Settled only once the work had stopped.
        QVERIFY(returned->load());
        const AiToolSettlement& settled = recorder.settlements.first();
        QCOMPARE(settled.kind, AiToolSettlementKind::Interrupted);
        QVERIFY(settled.started);
        QCOMPARE(settled.failure_reason, QString(kAiToolInterruptedByStop));
        QVERIFY(settled.output.output.contains(QStringLiteral("\"interrupted\":true")));
        QCOMPARE(recorder.countFor(QStringLiteral("c1")), 1);
    }

    void stopBeforeTheWorkBeganSettlesCancelled() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        std::atomic_bool executed{false};
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_skill")},
            [&executed](const AiToolCallContext&, const QJsonObject&) {
                executed.store(true);
                return succeeded("skill");
            })));
        // The turn was stopped (its token canceled) before the worker picked the call up.
        AiToolRunRequest request = makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"));
        request.context.cancel_token = CancellationToken::createRoot(QStringLiteral("turn"));
        request.context.cancel_token.cancel(QString(kAiToolCancelledByStop));
        QVERIFY(runner.run(request));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        const AiToolSettlement& settled = recorder.settlements.first();
        QCOMPARE(settled.kind, AiToolSettlementKind::Cancelled);
        QVERIFY(!settled.started);
        QVERIFY(!executed.load());
        QCOMPARE(settled.failure_reason, QString(kAiToolCancelledByStop));
        QCOMPARE(aiToolSettlementItemStatus(settled), QString(kAiItemStatusCancelled));
    }

    void cancelAllSettlesEveryRunningCallOnce() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        const auto latch = std::make_shared<Latch>();
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_skill")},
            [latch](const AiToolCallContext& context, const QJsonObject&) {
                return QJsonObject{{QStringLiteral("success"), latch->waitIn(context)}};
            })));
        const QStringList ids{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")};
        for (const QString& call_id : ids) {
            QVERIFY(runner.run(makeRequest(call_id, QStringLiteral("sak_skill"))));
        }
        QCOMPARE(runner.cancelAll(QString(kAiToolInterruptedByStop)), ids.size());
        QCOMPARE(runner.cancelAll(QString(kAiToolInterruptedByStop)), 0);
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), ids.size(), kSettleWaitMs);
        QTest::qWait(1);
        for (const QString& call_id : ids) {
            QCOMPARE(recorder.countFor(call_id), 1);
            const AiToolSettlement* settled = recorder.find(call_id);
            QVERIFY(settled != nullptr);
            QVERIFY(settled->kind == AiToolSettlementKind::Interrupted ||
                    settled->kind == AiToolSettlementKind::Cancelled);
        }
        QCOMPARE(runner.inFlightCount(), 0);
        QCOMPARE(recorder.idle_count, 1);
        QCOMPARE(runner.contractViolations(), 0);
    }

    void readCallsRunAlongsideEachOther() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        const auto both_inside = std::make_shared<std::atomic_int>(0);
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_skill")},
            [both_inside](const AiToolCallContext& context, const QJsonObject&) {
                both_inside->fetch_add(1);
                for (int slice = 0; slice < kWorkerGiveUpSlices; ++slice) {
                    if (both_inside->load() >= 2 || context.cancellationRequested()) {
                        break;
                    }
                    std::this_thread::sleep_for(kWorkerPollSlice);
                }
                return QJsonObject{{QStringLiteral("success"), both_inside->load() >= 2}};
            })));
        QVERIFY(runner.run(makeRequest(QStringLiteral("a"), QStringLiteral("sak_skill"))));
        QVERIFY(runner.run(makeRequest(QStringLiteral("b"), QStringLiteral("sak_skill"))));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 2, kSettleWaitMs);
        for (const AiToolSettlement& settled : std::as_const(recorder.settlements)) {
            QVERIFY2(!settled.tool_reported_failure, "the two read calls never overlapped");
        }
    }

    void prepareFillsWhatTheJudgeReads() {
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_package_manager"), QStringLiteral("sak_skill")},
            [](const AiToolCallContext&, const QJsonObject&) { return succeeded("x"); })));
        AiToolCallContext context;
        context.session_policy = AiToolPolicy::MutatingRequiresLease;
        const QJsonObject install{
            {QStringLiteral("operation"), QStringLiteral("install")},
            {QStringLiteral("package_id"), QStringLiteral("git")},
            {QStringLiteral("requires_admin"), true},
            {QStringLiteral("target"), QStringLiteral("git")},
        };
        const AiToolPreparation change = runner.prepare(
            makeCall(QStringLiteral("c1"), QStringLiteral("sak_package_manager"), install),
            context);
        QVERIFY(change.refusal.isEmpty());
        QCOMPARE(change.query.tool_class, AiToolClass::Edit);
        QVERIFY(change.mutating);
        QVERIFY(!change.parallel_read);
        QVERIFY(change.query.needs_elevation);
        QCOMPARE(change.subject.target.value_or(QString()), QStringLiteral("git"));
        runner.setHostElevated(true);
        QVERIFY(!runner
                     .prepare(makeCall(QStringLiteral("c2"),
                                       QStringLiteral("sak_package_manager"),
                                       install),
                              context)
                     .query.needs_elevation);
        const AiToolPreparation read =
            runner.prepare(makeCall(QStringLiteral("c3"), QStringLiteral("sak_skill")), context);
        QCOMPARE(read.query.tool_class, AiToolClass::Read);
        QVERIFY(read.parallel_read);
        QVERIFY(!read.mutating);
        const AiToolPreparation refused = runner.prepare(
            makeCall(QStringLiteral("c4"),
                     QStringLiteral("sak_skill"),
                     QJsonObject{{QStringLiteral("refuse"), QStringLiteral("no such skill")}}),
            context);
        QCOMPARE(refused.refusal, QStringLiteral("no such skill"));
    }

    void addHandlerRefusesTakenNamesAndLateAdditions() {
        AiFamilyToolRunner runner;
        Recorder recorder(&runner);
        const auto body = [](const AiToolCallContext&, const QJsonObject&) {
            return succeeded("x");
        };
        QVERIFY(runner.addHandler(
            std::make_shared<ScriptedFamily>(QStringList{QStringLiteral("sak_skill")}, body)));
        QVERIFY(!runner.addHandler(
            std::make_shared<ScriptedFamily>(QStringList{QStringLiteral("SAK_SKILL")}, body)));
        QVERIFY(!runner.addHandler(nullptr));
        QVERIFY(runner.hasTool(QStringLiteral("sak_skill")));
        QVERIFY(runner.run(makeRequest(QStringLiteral("c1"), QStringLiteral("sak_skill"))));
        QTRY_COMPARE_WITH_TIMEOUT(recorder.settlements.size(), 1, kSettleWaitMs);
        QVERIFY(!runner.addHandler(std::make_shared<ScriptedFamily>(
            QStringList{QStringLiteral("sak_session_search")}, body)));
        QVERIFY(!runner.hasTool(QStringLiteral("sak_session_search")));
    }
};

QTEST_GUILESS_MAIN(TestAiToolRunner)
#include "test_ai_tool_runner.moc"
