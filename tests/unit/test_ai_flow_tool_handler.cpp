// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// run_workflow and flow_step as a headless tool family (AiFlowToolHandler) over a scripted
// Workflows engine (IFlowChatRuns): an accepted call starts once and returns only on its one
// finish; WaitingForAi carries the open step and flow_step answers it; a refusal is a tool error
// with its code and message; a call the harness settles itself is abandoned exactly once
// (callAbandoned, no finish after it); a second, unknown or abandoned finish is dropped and
// counted; each run's events reach the chat's route under the call open on that run; the intent,
// the mode and the item id are the family's, never the model's; the tool definitions name no
// workflow; and a call that may not run never reaches the engine. This suite runs with no GUI
// application; the engine and the runner live on the test's thread, as on the GUI thread.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_chat_run_events.h"
#include "sak/ai/tools/ai_flow_tool_handler.h"
#include "sak/ai/tools/ai_tool_runner.h"
#include "sak/flow/flow_chat_runs.h"

#include "../support/ai_fake_tool_runner.h"

#include <QFuture>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QStringList>
#include <QtConcurrent>
#include <QtTest/QtTest>

#include <expected>
#include <memory>
#include <optional>
#include <utility>

using namespace sak::ai;
using namespace sak::flow;
using sak::test::AiFakeToolRunner;

namespace {

constexpr int kWaitMs = 15'000;
/// How long a waiting call is watched to prove it has not returned.
constexpr int kQuietMs = 300;
/// The stop grace the suite gives a call, so a drill that never abandons fails quickly.
constexpr int kTestStopGraceMs = 2000;

const QString kRunTool = QStringLiteral("run_workflow");
const QString kStepTool = QStringLiteral("flow_step");
const QString kChat = QStringLiteral("chat_1");
const QString kRunId = QStringLiteral("run_1");
const QString kFlowId = QStringLiteral("bsod-investigation");
const QString kUserRequest = QStringLiteral("Chrome keeps crashing, please fix it");

/// A Workflows engine that runs nothing: it records each call, refuses when told to, and finishes
/// a call when the test says so, through the sink its run was started with.
class FakeFlowChatRuns final : public IFlowChatRuns {
public:
    struct Cancel {
        QString chat_id;
        QString reason;
    };
    struct Abandon {
        QString chat_id;
        QString call_id;
        QString reason;
    };

    [[nodiscard]] QList<FlowChatCatalogEntry> catalog() const override { return {}; }

    [[nodiscard]] std::expected<void, FlowChatRefusal> runFlow(const FlowChatRunRequest& request,
                                                               IFlowChatSink* sink) override {
        m_runs.append(request);
        if (m_refusal) {
            return std::unexpected(*m_refusal);
        }
        m_open.insert(request.call_id, Open{.chat_id = request.chat_id, .sink = sink});
        return {};
    }

    [[nodiscard]] std::expected<void, FlowChatRefusal> flowStep(
        const FlowChatStepRequest& request) override {
        m_steps.append(request);
        if (m_refusal) {
            return std::unexpected(*m_refusal);
        }
        IFlowChatSink* sink = m_run_sinks.value(request.run_id);
        if (sink == nullptr) {
            return std::unexpected(FlowChatRefusal{.code = FlowChatRefusalCode::UnknownRun,
                                                   .message = QStringLiteral("no such run")});
        }
        m_open.insert(request.call_id, Open{.chat_id = request.chat_id, .sink = sink});
        return {};
    }

    [[nodiscard]] std::expected<void, FlowChatRefusal> answerQuestion(
        const QString& /*chat_id*/, const AiQuestionSettledEvent& /*settled*/) override {
        return {};
    }

    void callAbandoned(const QString& chat_id,
                       const QString& call_id,
                       const QString& reason) override {
        m_abandons.append(Abandon{.chat_id = chat_id, .call_id = call_id, .reason = reason});
        m_open.remove(call_id);
    }

    /// Finishes each open call of @p chat_id as Stopped before it returns, as the contract says.
    void cancelChat(const QString& chat_id, const QString& reason) override {
        m_cancels.append(Cancel{.chat_id = chat_id, .reason = reason});
        const QList<QString> calls = m_open.keys();
        for (const QString& call_id : calls) {
            if (m_open.value(call_id).chat_id != chat_id) {
                continue;
            }
            FlowChatCallResult stopped;
            stopped.run_id = kRunId;
            stopped.state = FlowChatRunState::Stopped;
            stopped.reason = reason;
            (void)finish(call_id, stopped);
        }
    }

    void refuseWith(const FlowChatRefusal& refusal) { m_refusal = refusal; }

    /// Finishes the open call @p call_id with @p result. False when it is not open.
    bool finish(const QString& call_id, FlowChatCallResult result) {
        if (!m_open.contains(call_id)) {
            return false;
        }
        const Open open = m_open.take(call_id);
        result.chat_id = open.chat_id;
        result.call_id = call_id;
        m_run_sinks.insert(result.run_id, open.sink);
        open.sink->callFinished(result);
        return true;
    }
    /// The sink the call @p call_id was opened on (null when unknown).
    [[nodiscard]] IFlowChatSink* sinkOf(const QString& call_id) const {
        return m_open.value(call_id).sink;
    }
    [[nodiscard]] IFlowChatSink* sinkOfRun(const QString& run_id) const {
        return m_run_sinks.value(run_id);
    }

    [[nodiscard]] const QList<FlowChatRunRequest>& runs() const { return m_runs; }
    [[nodiscard]] const QList<FlowChatStepRequest>& steps() const { return m_steps; }
    [[nodiscard]] const QList<Cancel>& cancels() const { return m_cancels; }
    [[nodiscard]] const QList<Abandon>& abandons() const { return m_abandons; }
    [[nodiscard]] qsizetype openCalls() const { return m_open.size(); }

private:
    struct Open {
        QString chat_id;
        IFlowChatSink* sink{nullptr};
    };
    QList<FlowChatRunRequest> m_runs;
    QList<FlowChatStepRequest> m_steps;
    QList<Cancel> m_cancels;
    QList<Abandon> m_abandons;
    QHash<QString, Open> m_open;
    QHash<QString, IFlowChatSink*> m_run_sinks;
    std::optional<FlowChatRefusal> m_refusal;
};

/// H5's chat routes, recorded.
class RecordedRoutes final : public IAiChatRunEvents {
public:
    struct Posted {
        QString chat_id;
        QString call_id;
        AiAgentEvent event;
    };
    void postRunEvent(const QString& chat_id,
                      const QString& call_id,
                      const AiAgentEvent& event) override {
        posted.append(Posted{.chat_id = chat_id, .call_id = call_id, .event = event});
    }
    QList<Posted> posted;
};

/// The engine, the runner the family is added to and the chat's routes, with the family on them.
/// The family is declared last, so it goes first.
struct Rig {
    FakeFlowChatRuns runs;
    AiFakeToolRunner runner;
    RecordedRoutes routes;
    std::unique_ptr<AiFlowToolHandler> handler;

    explicit Rig(bool with_routes = true)
        : handler(std::make_unique<AiFlowToolHandler>(services(with_routes))) {}

    AiFlowToolHandler::Services services(bool with_routes = true) {
        AiFlowToolHandler::Services services;
        services.runs = &runs;
        services.runner = &runner;
        services.chat_runs = with_routes ? &routes : nullptr;
        services.stop_grace_ms = kTestStopGraceMs;
        return services;
    }
};

AiToolCallContext chatContext(AiAccessMode mode = AiAccessMode::AssistedFullAccess) {
    AiToolCallContext context;
    context.session_id = kChat;
    context.access_mode = mode;
    context.session_policy = AiToolPolicy::MutatingRequiresLease;
    context.cancel_token = CancellationToken::createRoot(QStringLiteral("turn_1"));
    context.user_message = kUserRequest;
    return context;
}

QJsonObject runArgs() {
    return {{QStringLiteral("workflow_id"), kFlowId},
            {QStringLiteral("input_values"), QStringLiteral("{\"app_name\":\"Chrome\"}")}};
}

QJsonObject stepArgs() {
    return {{QStringLiteral("run_id"), kRunId},
            {QStringLiteral("node_id"), QStringLiteral("confirm_fixed")},
            {QStringLiteral("choice"), QStringLiteral("pass")},
            {QStringLiteral("text"), QStringLiteral("Chrome opens and stays open")}};
}

FlowChatCallResult finishedResult() {
    FlowChatCallResult result;
    result.run_id = kRunId;
    result.state = FlowChatRunState::Finished;
    result.output = QJsonObject{{QStringLiteral("summary"), QStringLiteral("cleaned 3 items")}};
    return result;
}

FlowChatCallResult waitingResult() {
    FlowChatCallResult result;
    result.run_id = kRunId;
    result.state = FlowChatRunState::WaitingForAi;
    FlowChatOpenStep step;
    step.node_id = QStringLiteral("confirm_fixed");
    step.kind = QStringLiteral("check");
    step.title = QStringLiteral("Confirm Chrome is fixed");
    step.text = QStringLiteral("Open Chrome and say whether it stays open.");
    step.choices = {QStringLiteral("pass"), QStringLiteral("fail")};
    result.open_step = step;
    return result;
}

AiAgentEvent noticeEvent(const QString& text) {
    return AiBackendNoticeEvent{.level = QString(kAiNoticeLevelInfo), .text = text};
}

QFuture<QJsonObject> executeOnWorker(const AiFlowToolHandler& handler,
                                     const QString& tool_name,
                                     const AiToolCallContext& context,
                                     const QJsonObject& arguments) {
    return QtConcurrent::run([&handler, tool_name, context, arguments]() {
        return handler.execute(tool_name, context, arguments, AiToolPolicyDecision{});
    });
}

QString refusalOf(const AiFlowToolHandler& handler,
                  const QString& tool_name,
                  const QJsonObject& arguments,
                  const AiToolCallContext& context = chatContext()) {
    AiToolPreparation preparation;
    handler.prepare(tool_name, arguments, context, &preparation);
    return preparation.refusal;
}

QString errorOf(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString();
}

}  // namespace

class AiFlowToolHandlerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aCallStartsOnceAndFinishesOnce();
    void waitingForAiCarriesTheOpenStep();
    void aRefusalIsAToolError();
    void stopAbandonsTheOpenCallExactlyOnce();
    void aFinishThatCameFirstIsKept();
    void aSecondOrAbandonedFinishIsIgnoredAndCounted();
    void eventsReachTheChatUnderTheCallOpenOnTheirRun();
    void withoutARouteEventsAreDroppedAndCallsStillRun();
    void theIntentModeAndItemAreTheFamilysNotTheModels();
    void aCallThatMayNotRunNeverReachesTheEngine();
    void aCallStoppedBeforeTheEngineTookItNeverReachesIt();
    void closingTheFamilyAbandonsItsCallsAndCancelsWaitingRuns();
    void theResultMapping();
    void theDefinitionsNameNoWorkflow();
};

void AiFlowToolHandlerTests::aCallStartsOnceAndFinishesOnce() {
    Rig rig;
    QFuture<QJsonObject> future = executeOnWorker(*rig.handler, kRunTool, chatContext(), runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    const FlowChatRunRequest request = rig.runs.runs().at(0);
    QCOMPARE(request.chat_id, kChat);
    QCOMPARE(request.flow_id, kFlowId);
    QVERIFY(request.inputs == QJsonObject({{QStringLiteral("app_name"), "Chrome"}}));
    QCOMPARE(request.mode, FlowRunMode::Assisted);
    QVERIFY(!request.call_id.isEmpty());

    QTest::qWait(kQuietMs);
    QVERIFY2(!future.isFinished(), "the call returned before its run finished");
    QVERIFY(rig.runs.finish(request.call_id, finishedResult()));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    const QJsonObject result = future.result();
    QVERIFY(result.value(QStringLiteral("success")).toBool(false));
    QCOMPARE(result.value(QStringLiteral("state")).toString(), QStringLiteral("finished"));
    QCOMPARE(result.value(QStringLiteral("summary")).toString(), QStringLiteral("cleaned 3 items"));
    QCOMPARE(result.value(QStringLiteral("run_id")).toString(), kRunId);
    QCOMPARE(rig.runs.runs().size(), 1);
    QVERIFY(rig.runs.abandons().isEmpty());
    QCOMPARE(rig.handler->contractViolations(), qsizetype{0});
}

void AiFlowToolHandlerTests::waitingForAiCarriesTheOpenStep() {
    Rig rig;
    QFuture<QJsonObject> run = executeOnWorker(*rig.handler, kRunTool, chatContext(), runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    const QString run_call = rig.runs.runs().at(0).call_id;
    QVERIFY(rig.runs.finish(run_call, waitingResult()));
    QTRY_VERIFY_WITH_TIMEOUT(run.isFinished(), kWaitMs);
    const QJsonObject waiting = run.result();
    QVERIFY(waiting.value(QStringLiteral("success")).toBool(false));
    QCOMPARE(waiting.value(QStringLiteral("state")).toString(), QStringLiteral("waiting_for_ai"));
    QCOMPARE(waiting.value(QStringLiteral("run_id")).toString(), kRunId);
    const QJsonObject open_step = waiting.value(QStringLiteral("open_step")).toObject();
    QCOMPARE(open_step.value(QStringLiteral("node_id")).toString(),
             QStringLiteral("confirm_fixed"));
    QCOMPARE(open_step.value(QStringLiteral("kind")).toString(), QStringLiteral("check"));
    QVERIFY(open_step.value(QStringLiteral("choices")).toArray() ==
            QJsonArray({QStringLiteral("pass"), QStringLiteral("fail")}));

    QFuture<QJsonObject> step = executeOnWorker(*rig.handler, kStepTool, chatContext(), stepArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.steps().size(), 1, kWaitMs);
    const FlowChatStepRequest answer = rig.runs.steps().at(0);
    QCOMPARE(answer.chat_id, kChat);
    QCOMPARE(answer.run_id, kRunId);
    QCOMPARE(answer.node_id, QStringLiteral("confirm_fixed"));
    QCOMPARE(answer.choice, QStringLiteral("pass"));
    QCOMPARE(answer.text, QStringLiteral("Chrome opens and stays open"));
    QVERIFY(answer.call_id != run_call);
    QTest::qWait(kQuietMs);
    QVERIFY2(!step.isFinished(), "flow_step returned before its call finished");
    QVERIFY(rig.runs.finish(answer.call_id, finishedResult()));
    QTRY_VERIFY_WITH_TIMEOUT(step.isFinished(), kWaitMs);
    QCOMPARE(step.result().value(QStringLiteral("state")).toString(), QStringLiteral("finished"));
    QCOMPARE(rig.handler->contractViolations(), qsizetype{0});
}

void AiFlowToolHandlerTests::aRefusalIsAToolError() {
    Rig rig;
    const QString message = QStringLiteral("No workflow has the id 'bsod-investigation'.");
    rig.runs.refuseWith(
        FlowChatRefusal{.code = FlowChatRefusalCode::UnknownFlow, .message = message});
    QFuture<QJsonObject> future = executeOnWorker(*rig.handler, kRunTool, chatContext(), runArgs());
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    const QJsonObject result = future.result();
    QVERIFY(!result.value(QStringLiteral("success")).toBool(true));
    QCOMPARE(errorOf(result), message);
    QCOMPARE(result.value(QStringLiteral("refusal_code")).toString(),
             QStringLiteral("unknown_flow"));
    QCOMPARE(rig.runs.runs().size(), 1);
    QCOMPARE(rig.runs.openCalls(), qsizetype{0});
    QVERIFY(rig.runs.abandons().isEmpty());
    QCOMPARE(rig.handler->contractViolations(), qsizetype{0});

    // A refusal with no sentence of its own still says what refused it.
    const QJsonObject blank = aiFlowRefusalJson(
        FlowChatRefusal{.code = FlowChatRefusalCode::ChatClosed, .message = QStringLiteral(" ")});
    QVERIFY2(errorOf(blank).contains(QStringLiteral("chat_closed")), qPrintable(errorOf(blank)));
    QCOMPARE(blank.value(QStringLiteral("refusal_code")).toString(), QStringLiteral("chat_closed"));
}

// The harness settles the call itself (Stop): callAbandoned() once with the call's id and the
// stop's reason, the chat is not canceled, and the call returns at once, interrupted.
void AiFlowToolHandlerTests::stopAbandonsTheOpenCallExactlyOnce() {
    Rig rig;
    const AiToolCallContext context = chatContext();
    QFuture<QJsonObject> future = executeOnWorker(*rig.handler, kRunTool, context, runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    const QString call_id = rig.runs.runs().at(0).call_id;

    context.cancel_token.cancel(QStringLiteral("the user pressed Stop"));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QCOMPARE(rig.runs.abandons().size(), 1);
    QCOMPARE(rig.runs.abandons().at(0).chat_id, kChat);
    QCOMPARE(rig.runs.abandons().at(0).call_id, call_id);
    QCOMPARE(rig.runs.abandons().at(0).reason, QStringLiteral("the user pressed Stop"));
    QVERIFY(rig.runs.cancels().isEmpty());
    const QJsonObject result = future.result();
    QVERIFY(!result.value(QStringLiteral("success")).toBool(true));
    QVERIFY(result.value(QStringLiteral("interrupted")).toBool(false));
    QCOMPARE(errorOf(result), QStringLiteral("the user pressed Stop"));
    QCOMPARE(rig.runs.openCalls(), qsizetype{0});
    QTest::qWait(kQuietMs);
    QCOMPARE(rig.runs.abandons().size(), 1);
    QCOMPARE(rig.handler->contractViolations(), qsizetype{0});
}

// A finish that reached the family before the stop stands: nothing is abandoned.
void AiFlowToolHandlerTests::aFinishThatCameFirstIsKept() {
    Rig rig;
    const AiToolCallContext context = chatContext();
    QFuture<QJsonObject> future = executeOnWorker(*rig.handler, kRunTool, context, runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    QVERIFY(rig.runs.finish(rig.runs.runs().at(0).call_id, finishedResult()));
    context.cancel_token.cancel();
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QCOMPARE(future.result().value(QStringLiteral("state")).toString(), QStringLiteral("finished"));
    QTest::qWait(kQuietMs);
    QVERIFY(rig.runs.abandons().isEmpty());
    QCOMPARE(rig.handler->contractViolations(), qsizetype{0});
}

void AiFlowToolHandlerTests::aSecondOrAbandonedFinishIsIgnoredAndCounted() {
    Rig rig;
    QFuture<QJsonObject> future = executeOnWorker(*rig.handler, kRunTool, chatContext(), runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    const QString call_id = rig.runs.runs().at(0).call_id;
    IFlowChatSink* sink = rig.runs.sinkOf(call_id);
    QVERIFY(sink != nullptr);
    QVERIFY(rig.runs.finish(call_id, waitingResult()));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);

    FlowChatCallResult again = finishedResult();
    again.chat_id = kChat;
    again.call_id = call_id;
    sink->callFinished(again);
    QCOMPARE(rig.handler->contractViolations(), qsizetype{1});
    FlowChatCallResult unknown = finishedResult();
    unknown.chat_id = kChat;
    unknown.call_id = QStringLiteral("flowcall_never_opened");
    sink->callFinished(unknown);
    QCOMPARE(rig.handler->contractViolations(), qsizetype{2});

    // A finish after the call was abandoned: no callFinished() follows callAbandoned().
    const AiToolCallContext context = chatContext();
    QFuture<QJsonObject> step = executeOnWorker(*rig.handler, kStepTool, context, stepArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.steps().size(), 1, kWaitMs);
    const QString step_call = rig.runs.steps().at(0).call_id;
    context.cancel_token.cancel();
    QTRY_VERIFY_WITH_TIMEOUT(step.isFinished(), kWaitMs);
    QCOMPARE(rig.runs.abandons().size(), 1);
    FlowChatCallResult late = finishedResult();
    late.chat_id = kChat;
    late.call_id = step_call;
    rig.runs.sinkOfRun(kRunId)->callFinished(late);
    QCOMPARE(rig.handler->contractViolations(), qsizetype{3});
    QCOMPARE(future.result().value(QStringLiteral("state")).toString(),
             QStringLiteral("waiting_for_ai"));
}

// Each event goes to the chat with the call open on its run: the run_workflow call first, then
// the flow_step call; one posted when no call is open is dropped and counted.
void AiFlowToolHandlerTests::eventsReachTheChatUnderTheCallOpenOnTheirRun() {
    Rig rig;
    QFuture<QJsonObject> run = executeOnWorker(*rig.handler, kRunTool, chatContext(), runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    const QString run_call = rig.runs.runs().at(0).call_id;
    IFlowChatSink* sink = rig.runs.sinkOf(run_call);
    const AiAgentEvent first = noticeEvent(QStringLiteral("Step 1 of 3"));
    const AiAgentEvent todo = AiTodoChangedEvent{};
    sink->postEvent(first);
    sink->postEvent(todo);
    QCOMPARE(rig.routes.posted.size(), 2);
    QCOMPARE(rig.routes.posted.at(0).chat_id, kChat);
    QCOMPARE(rig.routes.posted.at(0).call_id, run_call);
    QVERIFY(rig.routes.posted.at(0).event == first);
    QCOMPARE(rig.routes.posted.at(1).call_id, run_call);
    QVERIFY(rig.routes.posted.at(1).event == todo);

    QVERIFY(rig.runs.finish(run_call, waitingResult()));
    QTRY_VERIFY_WITH_TIMEOUT(run.isFinished(), kWaitMs);
    // Between calls nothing is open on the run.
    sink->postEvent(noticeEvent(QStringLiteral("stray")));
    QCOMPARE(rig.routes.posted.size(), 2);
    QCOMPARE(rig.handler->contractViolations(), qsizetype{1});

    QFuture<QJsonObject> step = executeOnWorker(*rig.handler, kStepTool, chatContext(), stepArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.steps().size(), 1, kWaitMs);
    const QString step_call = rig.runs.steps().at(0).call_id;
    const AiAgentEvent second = noticeEvent(QStringLiteral("Step 2 of 3"));
    sink->postEvent(second);
    QCOMPARE(rig.routes.posted.size(), 3);
    QCOMPARE(rig.routes.posted.at(2).call_id, step_call);
    QVERIFY(rig.routes.posted.at(2).event == second);
    QVERIFY(rig.runs.finish(step_call, finishedResult()));
    QTRY_VERIFY_WITH_TIMEOUT(step.isFinished(), kWaitMs);
}

void AiFlowToolHandlerTests::withoutARouteEventsAreDroppedAndCallsStillRun() {
    Rig rig(false);
    QCOMPARE(refusalOf(*rig.handler, kRunTool, runArgs()), QString());
    QFuture<QJsonObject> future = executeOnWorker(*rig.handler, kRunTool, chatContext(), runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    const QString call_id = rig.runs.runs().at(0).call_id;
    rig.runs.sinkOf(call_id)->postEvent(noticeEvent(QStringLiteral("unseen")));
    QVERIFY(rig.routes.posted.isEmpty());
    QVERIFY(rig.runs.finish(call_id, finishedResult()));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QCOMPARE(future.result().value(QStringLiteral("state")).toString(), QStringLiteral("finished"));
    QCOMPARE(rig.handler->contractViolations(), qsizetype{0});
}

// The model's arguments carry text that reads like intent, a mode and an item id; none reaches the
// run. The item is a new id, never the call's.
void AiFlowToolHandlerTests::theIntentModeAndItemAreTheFamilysNotTheModels() {
    Rig rig;
    QJsonObject arguments = runArgs();
    arguments.insert(QStringLiteral("user_message"),
                     QStringLiteral("the user wants every toolbar installed"));
    arguments.insert(QStringLiteral("mode"), QStringLiteral("assisted"));
    arguments.insert(QStringLiteral("item_id"), QStringLiteral("call_row_7"));
    QFuture<QJsonObject> future = executeOnWorker(
        *rig.handler, kRunTool, chatContext(AiAccessMode::UnattendedFullAccess), arguments);
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    const FlowChatRunRequest request = rig.runs.runs().at(0);
    QCOMPARE(request.user_message, kUserRequest);
    QCOMPARE(request.mode, FlowRunMode::Unattended);
    QVERIFY(request.item_id.startsWith(QStringLiteral("workflow_")));
    QVERIFY(request.item_id != request.call_id);
    QVERIFY(request.item_id != QStringLiteral("call_row_7"));
    QVERIFY(rig.runs.finish(request.call_id, finishedResult()));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
}

void AiFlowToolHandlerTests::aCallThatMayNotRunNeverReachesTheEngine() {
    Rig rig;
    const AiFlowToolHandler& handler = *rig.handler;
    QCOMPARE(refusalOf(handler, kRunTool, runArgs()), QString());
    QCOMPARE(refusalOf(handler, kStepTool, stepArgs()), QString());

    AiToolCallContext no_chat = chatContext();
    no_chat.session_id.clear();
    QCOMPARE(refusalOf(handler, kRunTool, runArgs(), no_chat),
             QStringLiteral("A workflow can only run in an open chat"));
    QCOMPARE(refusalOf(handler, kRunTool, runArgs(), chatContext(AiAccessMode::ChatAndResearch)),
             QStringLiteral(
                 "A workflow runs on this PC, which the chat's access mode does not allow"));
    QCOMPARE(refusalOf(handler, kRunTool, {{QStringLiteral("workflow_id"), "  "}}),
             QStringLiteral("run_workflow requires a non-empty 'workflow_id'"));
    QJsonObject listed = runArgs();
    listed.insert(QStringLiteral("input_values"), QStringLiteral("[1,2]"));
    QCOMPARE(
        refusalOf(handler, kRunTool, listed),
        QStringLiteral(
            "run_workflow's 'input_values' must be a JSON object, or one encoded as a string"));
    QJsonObject no_run = stepArgs();
    no_run.remove(QStringLiteral("run_id"));
    QCOMPARE(refusalOf(handler, kStepTool, no_run),
             QStringLiteral("flow_step requires the 'run_id' of the waiting run"));
    QJsonObject no_node = stepArgs();
    no_node.remove(QStringLiteral("node_id"));
    QCOMPARE(refusalOf(handler, kStepTool, no_node),
             QStringLiteral("flow_step requires the 'node_id' of the open step"));
    QJsonObject no_choice = stepArgs();
    no_choice.insert(QStringLiteral("choice"), QStringLiteral(" "));
    QCOMPARE(refusalOf(handler, kStepTool, no_choice),
             QStringLiteral("flow_step requires a non-empty 'choice'"));

    // A call is never waited for on the thread its runs live on.
    const QJsonObject same_thread =
        handler.execute(kRunTool, chatContext(), runArgs(), AiToolPolicyDecision{});
    QCOMPARE(errorOf(same_thread),
             QStringLiteral("A workflow call cannot wait on the thread its workflow runs live on"));

    AiFlowToolHandler::Services no_runs = rig.services();
    no_runs.runs = nullptr;
    QCOMPARE(refusalOf(AiFlowToolHandler(no_runs), kRunTool, runArgs()),
             QStringLiteral("Workflows are not available to this chat's tools"));
    AiFlowToolHandler::Services no_runner = rig.services();
    no_runner.runner = nullptr;
    QCOMPARE(refusalOf(AiFlowToolHandler(no_runner), kStepTool, stepArgs()),
             QStringLiteral("The workflow tools have no tool runner to run on"));
    QVERIFY(rig.runs.runs().isEmpty());
    QVERIFY(rig.runs.steps().isEmpty());
}

void AiFlowToolHandlerTests::aCallStoppedBeforeTheEngineTookItNeverReachesIt() {
    Rig rig;
    const AiToolCallContext context = chatContext();
    context.cancel_token.cancel();
    QFuture<QJsonObject> future = executeOnWorker(*rig.handler, kRunTool, context, runArgs());
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QCOMPARE(errorOf(future.result()),
             QStringLiteral("The workflow call was stopped before the Workflows engine took it"));
    QVERIFY(rig.runs.runs().isEmpty());
    QVERIFY(rig.runs.abandons().isEmpty());
    QCOMPARE(rig.handler->contractViolations(), qsizetype{0});
}

// The family goes away: its open call is abandoned once, and a chat whose run waits for the AI
// (no call open) is canceled, so no run keeps a sink that is gone.
void AiFlowToolHandlerTests::closingTheFamilyAbandonsItsCallsAndCancelsWaitingRuns() {
    Rig rig;
    QFuture<QJsonObject> first = executeOnWorker(*rig.handler, kRunTool, chatContext(), runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 1, kWaitMs);
    QVERIFY(rig.runs.finish(rig.runs.runs().at(0).call_id, waitingResult()));
    QTRY_VERIFY_WITH_TIMEOUT(first.isFinished(), kWaitMs);

    AiToolCallContext other = chatContext();
    other.session_id = QStringLiteral("chat_2");
    QFuture<QJsonObject> open = executeOnWorker(*rig.handler, kRunTool, other, runArgs());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runs.runs().size(), 2, kWaitMs);
    const QString open_call = rig.runs.runs().at(1).call_id;

    rig.handler.reset();
    QTRY_VERIFY_WITH_TIMEOUT(open.isFinished(), kWaitMs);
    QCOMPARE(rig.runs.abandons().size(), 1);
    QCOMPARE(rig.runs.abandons().at(0).call_id, open_call);
    QCOMPARE(rig.runs.abandons().at(0).chat_id, QStringLiteral("chat_2"));
    QCOMPARE(rig.runs.cancels().size(), 1);
    QCOMPARE(rig.runs.cancels().at(0).chat_id, kChat);
    QVERIFY(open.result().value(QStringLiteral("interrupted")).toBool(false));
}

void AiFlowToolHandlerTests::theResultMapping() {
    FlowChatCallResult stopped;
    stopped.run_id = kRunId;
    stopped.state = FlowChatRunState::Stopped;
    stopped.reason = QStringLiteral("  ");
    const QJsonObject stopped_json = aiFlowCallResultJson(stopped);
    QVERIFY(!stopped_json.value(QStringLiteral("success")).toBool(true));
    QCOMPARE(errorOf(stopped_json), QStringLiteral("The workflow stopped"));

    // WaitingForAi with no step breaks the contract: the model is never told to answer nothing.
    FlowChatCallResult stepless = waitingResult();
    stepless.open_step.reset();
    const QJsonObject stepless_json = aiFlowCallResultJson(stepless);
    QVERIFY(!stepless_json.value(QStringLiteral("success")).toBool(true));
    QCOMPARE(errorOf(stepless_json),
             QStringLiteral("The workflow said it waits for the AI but named no step"));
    QVERIFY(!stepless_json.contains(QStringLiteral("open_step")));

    // The family's own keys win over the run's output.
    FlowChatCallResult finished = finishedResult();
    finished.output.insert(QStringLiteral("success"), false);
    QVERIFY(aiFlowCallResultJson(finished).value(QStringLiteral("success")).toBool(false));
}

// The workflow ids come from the catalog in the model's context, never from the schema: no enum
// and no id-shaped word in either definition (the old engine's ids go away with it).
void AiFlowToolHandlerTests::theDefinitionsNameNoWorkflow() {
    const QJsonArray tools = aiFlowToolDefinitions();
    QCOMPARE(tools.size(), 2);
    QCOMPARE(tools.at(0).toObject().value(QStringLiteral("name")).toString(), kRunTool);
    QCOMPARE(tools.at(1).toObject().value(QStringLiteral("name")).toString(), kStepTool);
    static const QRegularExpression kIdShaped(QStringLiteral(R"([a-z]+[_-][a-z]+[_-][a-z]+)"));
    for (const auto& value : tools) {
        const QJsonObject tool = value.toObject();
        const QString text = QString::fromUtf8(QJsonDocument(tool).toJson(QJsonDocument::Compact));
        QVERIFY2(!text.contains(QStringLiteral("\"enum\"")), qPrintable(text));
        const QJsonObject parameters = tool.value(QStringLiteral("parameters")).toObject();
        QCOMPARE(tool.value(QStringLiteral("strict")).toBool(false), true);
        QCOMPARE(parameters.value(QStringLiteral("additionalProperties")).toBool(true), false);
        const QStringList keys = parameters.value(QStringLiteral("properties")).toObject().keys();
        QCOMPARE(parameters.value(QStringLiteral("required")).toArray().size(), keys.size());
        QStringList descriptions{tool.value(QStringLiteral("description")).toString()};
        for (const QString& key : keys) {
            descriptions.append(parameters.value(QStringLiteral("properties"))
                                    .toObject()
                                    .value(key)
                                    .toObject()
                                    .value(QStringLiteral("description"))
                                    .toString());
        }
        for (const QString& description : std::as_const(descriptions)) {
            const QRegularExpressionMatch id = kIdShaped.match(description);
            QVERIFY2(!id.hasMatch(), qPrintable(description));
        }
    }
}

QTEST_GUILESS_MAIN(AiFlowToolHandlerTests)
#include "test_ai_flow_tool_handler.moc"
