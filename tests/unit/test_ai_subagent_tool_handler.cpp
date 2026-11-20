// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// delegate_subagent as a headless tool family (AiSubagentToolHandler) and its child calls
// (AiSubagentChildCallExecutor): an objective and a spend ledger are required; the sub-agent's
// calls run under its policy clamped to the session's ceiling; each child call goes through the
// tool runner and settles exactly once there, and only its own settlement answers the sub-agent;
// Stop of the spawning call stops the child call, which settles before the spawning call does,
// and the sub-agent itself; a child call that is structurally refused or that the judge would ask
// about never reaches the runner; the model route and the chat's ledger come from the call's
// context (this suite runs with no GUI application); and against a loopback vendor, the
// sub-agent's request reserves against the chat's own cap and a cap refusal ends the sub-agent
// before a byte is sent.

#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_subagent_runner.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/ai/tools/ai_subagent_child_calls.h"
#include "sak/ai/tools/ai_subagent_tool_handler.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include "../support/ai_fake_tool_runner.h"
#include "../support/loopback_model_vendor.h"

#include <QCryptographicHash>
#include <QFuture>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QStringList>
#include <QtConcurrent>
#include <QtTest/QtTest>

#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

using namespace sak::ai;
using sak::test::AiFakeToolRunner;

namespace {

constexpr int kWaitMs = 15'000;
/// How long a held child call is watched while another call settles on the same runner.
constexpr int kQuietMs = 300;
/// The stop grace the suite gives a child call, so a drill that never settles fails quickly.
constexpr int kTestStopGraceMs = 2000;
constexpr PicoUsd kUsd = kPicoUsdPerUsd;

const QString kDelegateTool = QStringLiteral("delegate_subagent");
const QString kSearchTool = QStringLiteral("sak_session_search");
const QString kSearchOutput = QStringLiteral("{\"hits\":[],\"success\":true}");

/// What the scripted model clients of one test saw, shared with the worker that runs them.
struct ModelRecord {
    std::mutex mutex;
    QList<AiSubagentClientRoute> routes;
    QList<IAiModelClient::Request> requests;
    QList<QVector<AiSubagentToolOutput>> continuations;
};

/// A model that asks for @p tool_calls on its first turn (none: it answers at once) and answers
/// once it is continued with their outputs.
class ScriptedModelClient final : public IAiModelClient {
public:
    ScriptedModelClient(std::shared_ptr<ModelRecord> record, QVector<AiSubagentToolCall> calls)
        : m_record(std::move(record)), m_calls(std::move(calls)) {}

    Response invoke(const Request& request, const CancellationToken& /*token*/) override {
        {
            const std::scoped_lock lock(m_record->mutex);
            m_record->requests.append(request);
        }
        if (m_calls.isEmpty()) {
            return answer();
        }
        Response response;
        response.success = true;
        response.tool_calls = m_calls;
        response.response_id = QStringLiteral("resp_tools");
        return response;
    }

    Response continueWithToolOutputs(const Request& /*request*/,
                                     const QString& /*response_id*/,
                                     const QVector<AiSubagentToolOutput>& outputs,
                                     const CancellationToken& /*token*/) override {
        {
            const std::scoped_lock lock(m_record->mutex);
            m_record->continuations.append(outputs);
        }
        return answer();
    }

private:
    static Response answer() {
        Response response;
        response.success = true;
        response.text =
            QStringLiteral("{\"status\":\"complete\",\"summary\":\"delegated task done\"}");
        response.usage.total_tokens = 10;
        return response;
    }

    std::shared_ptr<ModelRecord> m_record;
    QVector<AiSubagentToolCall> m_calls;
};

AiSubagentClientMaker scriptedMaker(const std::shared_ptr<ModelRecord>& record,
                                    const QVector<AiSubagentToolCall>& calls = {}) {
    return [record, calls](const AiSubagentClientRoute& route) -> std::unique_ptr<IAiModelClient> {
        {
            const std::scoped_lock lock(record->mutex);
            record->routes.append(route);
        }
        return std::make_unique<ScriptedModelClient>(record, calls);
    };
}

QString compactJson(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

AiSubagentToolCall toolCall(const QString& call_id,
                            const QString& name,
                            const QJsonObject& arguments) {
    AiSubagentToolCall call;
    call.call_id = call_id;
    call.name = name;
    call.arguments_json = compactJson(arguments);
    return call;
}

AiSubagentToolCall searchCall() {
    return toolCall(QStringLiteral("c1"), kSearchTool, {{QStringLiteral("query"), "disk"}});
}

QJsonObject delegateArgs(const QString& tool_policy = QStringLiteral("read_only_pc")) {
    return {
        {QStringLiteral("objective"), QStringLiteral("check disk space")},
        {QStringLiteral("tool_policy"), tool_policy},
        {QStringLiteral("expected_output"), QStringLiteral("summary")},
    };
}

AiToolCallContext parentContext(AiToolPolicy ceiling = AiToolPolicy::ReadOnlyPc) {
    AiToolCallContext context;
    context.session_id = QStringLiteral("chat_1");
    context.access_mode = AiAccessMode::AssistedFullAccess;
    context.session_policy = ceiling;
    context.cancel_token = CancellationToken::createRoot(QStringLiteral("parent_turn"));
    context.user_message = QStringLiteral("check the disk");
    context.model_vendor_id = sak::test::kLoopVendor;
    context.model = sak::test::kLoopToolModel;
    context.hosted_web_search = true;
    context.chat_spend = std::make_shared<ChatSpendLedger>(std::nullopt);
    return context;
}

AiSubagentToolHandler::Services servicesFor(IAiToolRunner* children, AiSubagentClientMaker maker) {
    AiSubagentToolHandler::Services services;
    services.child_runner = children;
    services.make_client = std::move(maker);
    services.lease_manager_available = true;
    services.child_stop_grace_ms = kTestStopGraceMs;
    return services;
}

QFuture<QJsonObject> executeOnWorker(const AiSubagentToolHandler& handler,
                                     const AiToolCallContext& context,
                                     const QJsonObject& arguments) {
    return QtConcurrent::run([&handler, context, arguments] {
        return handler.execute(kDelegateTool, context, arguments, AiToolPolicyDecision{});
    });
}

/// The loop vendor priced at $1 / $2 per million tokens (its row's own price page).
std::expected<ModelVendorRegistry, QString> pricedLoop(const QString& origin) {
    const QJsonObject prices{
        {sak::test::kLoopToolModel,
         QJsonObject{
             {QStringLiteral("input"), QStringLiteral("1.00")},
             {QStringLiteral("output"), QStringLiteral("2.00")},
         }},
    };
    return sak::test::loopbackVendors(origin,
                                      true,
                                      sak::test::kLoopVendor,
                                      QJsonObject{
                                          {QStringLiteral("prices_per_million_usd"), prices},
                                      });
}

std::string answerWithUsage() {
    return sak::test::sseData(
        R"({"type":"response.completed","response":{"id":"r1","status":"completed","output":[)" +
        sak::test::messageItem("hi") +
        R"(],"usage":{"input_tokens":1000,"output_tokens":500,"total_tokens":1500}}})");
}

QString errorOf(const AiSubagentToolOutput& output) {
    return QJsonDocument::fromJson(output.output_json.toUtf8())
        .object()
        .value(QStringLiteral("error"))
        .toString();
}

QList<QVector<AiSubagentToolOutput>> continuationsOf(const std::shared_ptr<ModelRecord>& record) {
    const std::scoped_lock lock(record->mutex);
    return record->continuations;
}

QList<AiSubagentClientRoute> routesOf(const std::shared_ptr<ModelRecord>& record) {
    const std::scoped_lock lock(record->mutex);
    return record->routes;
}

AiToolRunRequest siblingRequest() {
    AiToolRunRequest request;
    request.call.call_id = QStringLiteral("sibling_1");
    request.call.name = kSearchTool;
    request.call.arguments_json = QStringLiteral("{\"query\":\"other\"}");
    request.item_id = QStringLiteral("item_sibling_1");
    return request;
}

}  // namespace

class AiSubagentToolHandlerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void anObjectiveAndALedgerAreRequired();
    void theChildRunsUnderTheClampedPolicy();
    void aChildCallSettlesOnceThroughTheRunner();
    void stopOfTheSpawningCallStopsTheChildFirst();
    void refusedChildCallsNeverReachTheRunner();
    void aChildCallsProvenanceIsNeverHonored();
    void aChildCallIsNeverAwaitedOnItsRunnersThread();
    void theModelRouteComesFromTheCallsContext();
    void theSubagentsRequestReservesAgainstTheChatsCap();
    void aCapRefusalEndsTheSubagent();
    void eachChildCallIsTwoNotesOnTheSpawningCall();
};

void AiSubagentToolHandlerTests::anObjectiveAndALedgerAreRequired() {
    AiFakeToolRunner children;
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(servicesFor(&children, scriptedMaker(record)));
    const AiToolCallContext context = parentContext();
    AiToolPreparation blank;
    handler.prepare(kDelegateTool, {{QStringLiteral("objective"), "   "}}, context, &blank);
    QCOMPARE(blank.refusal, QStringLiteral("delegate_subagent requires a non-empty 'objective'"));

    QFuture<QJsonObject> future = executeOnWorker(handler, context, QJsonObject{});
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QVERIFY(!future.result().value(QStringLiteral("success")).toBool(true));
    QCOMPARE(future.result().value(QStringLiteral("error_message")).toString(), blank.refusal);

    // A call whose context has no ledger is refused: a sub-agent never runs uncounted.
    AiToolCallContext unledgered = context;
    unledgered.chat_spend.reset();
    AiToolPreparation no_ledger;
    handler.prepare(kDelegateTool, delegateArgs(), unledgered, &no_ledger);
    QVERIFY2(no_ledger.refusal.contains(QStringLiteral("no spend ledger")),
             qPrintable(no_ledger.refusal));
    QVERIFY(routesOf(record).isEmpty());
    QVERIFY(children.startedRequests().isEmpty());
}

void AiSubagentToolHandlerTests::theChildRunsUnderTheClampedPolicy() {
    AiFakeToolRunner children;
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(
        servicesFor(&children, scriptedMaker(record, {searchCall()})));
    // A wider request is clamped down to the ceiling...
    QFuture<QJsonObject> wide = executeOnWorker(
        handler, parentContext(), delegateArgs(QStringLiteral("mutating_requires_lease")));
    QTRY_VERIFY_WITH_TIMEOUT(wide.isFinished(), kWaitMs);
    QCOMPARE(wide.result().value(QStringLiteral("effective_tool_policy")).toString(),
             QStringLiteral("read_only_pc"));
    QCOMPARE(children.startedRequests().size(), 1);
    QCOMPARE(children.startedRequests().at(0).context.session_policy, AiToolPolicy::ReadOnlyPc);
    QCOMPARE(children.startedRequests().at(0).context.user_message,
             QStringLiteral("check the disk"));
    // ...and a narrower one is honored under a wider ceiling: the child runs under it.
    QFuture<QJsonObject> narrow = executeOnWorker(
        handler, parentContext(AiToolPolicy::MutatingRequiresLease), delegateArgs());
    QTRY_VERIFY_WITH_TIMEOUT(narrow.isFinished(), kWaitMs);
    QCOMPARE(children.startedRequests().size(), 2);
    QCOMPARE(children.startedRequests().at(1).context.session_policy, AiToolPolicy::ReadOnlyPc);
}

// The child call is held while another call settles on the same runner: only the child's own
// settlement may answer the sub-agent, and it is delivered exactly once.
void AiSubagentToolHandlerTests::aChildCallSettlesOnceThroughTheRunner() {
    AiFakeToolRunner children;
    AiFakeToolRunner::Script search;
    search.output = kSearchOutput;
    children.scriptTool(kSearchTool, search);
    children.setHoldRuns(true);
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(
        servicesFor(&children, scriptedMaker(record, {searchCall()})));
    QFuture<QJsonObject> future = executeOnWorker(handler, parentContext(), delegateArgs());
    QTRY_COMPARE_WITH_TIMEOUT(children.startedRequests().size(), 1, kWaitMs);
    const QString child_id = children.startedRequests().at(0).call.call_id;
    QVERIFY(child_id.startsWith(QStringLiteral("delegate_")));

    QVERIFY(children.run(siblingRequest()).has_value());
    QVERIFY(children.finish(QStringLiteral("sibling_1")));
    QTRY_COMPARE_WITH_TIMEOUT(children.deliveryCount(QStringLiteral("sibling_1")), 1, kWaitMs);
    QTest::qWait(kQuietMs);
    QVERIFY2(!future.isFinished(), "another call's settlement answered the sub-agent's call");

    QVERIFY(children.finish(child_id));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QCOMPARE(children.deliveryCount(child_id), 1);
    QCOMPARE(children.contractViolations(), qsizetype{0});
    QVERIFY(future.result().value(QStringLiteral("success")).toBool(false));
    QCOMPARE(future.result().value(QStringLiteral("settled_tool_calls")).toInt(), 1);
    const auto continuations = continuationsOf(record);
    QCOMPARE(continuations.size(), 1);
    QCOMPARE(continuations.at(0).size(), 1);
    QCOMPARE(continuations.at(0).at(0).call_id, QStringLiteral("c1"));
    QCOMPARE(continuations.at(0).at(0).output_json, kSearchOutput);
}

// The spawning call runs on a real runner; its Stop reaches the held child call, which settles
// Interrupted BEFORE the spawning call settles, and the sub-agent stops without continuing.
void AiSubagentToolHandlerTests::stopOfTheSpawningCallStopsTheChildFirst() {
    AiFakeToolRunner children;
    children.setHoldRuns(true);
    const auto record = std::make_shared<ModelRecord>();
    AiFamilyToolRunner parent;
    QVERIFY(parent.addHandler(std::make_shared<const AiSubagentToolHandler>(
        servicesFor(&children, scriptedMaker(record, {searchCall()})))));
    QStringList order;
    QList<AiToolSettlement> parent_settlements;
    connect(&children, &IAiToolRunner::settled, &children, [&order](const AiToolSettlement&) {
        order << QStringLiteral("child");
    });
    connect(&parent,
            &IAiToolRunner::settled,
            &parent,
            [&order, &parent_settlements](const AiToolSettlement& settlement) {
                order << QStringLiteral("parent");
                parent_settlements.append(settlement);
            });
    AiToolRunRequest request;
    request.call = {QStringLiteral("parent_1"), kDelegateTool, compactJson(delegateArgs())};
    request.item_id = QStringLiteral("item_parent_1");
    request.context = parentContext();
    QVERIFY(parent.run(request).has_value());
    QTRY_COMPARE_WITH_TIMEOUT(children.startedRequests().size(), 1, kWaitMs);
    const QString child_id = children.startedRequests().at(0).call.call_id;
    QVERIFY(children.isHeld(child_id));

    QVERIFY(parent.cancel(QStringLiteral("parent_1"), QString(kAiToolInterruptedByStop)));
    QTRY_COMPARE_WITH_TIMEOUT(parent_settlements.size(), 1, kWaitMs);
    QCOMPARE(order, QStringList({QStringLiteral("child"), QStringLiteral("parent")}));
    QCOMPARE(children.deliveryCount(child_id), 1);
    QCOMPARE(children.deliveredSettlements().at(0).kind, AiToolSettlementKind::Interrupted);
    QCOMPARE(parent_settlements.at(0).kind, AiToolSettlementKind::Interrupted);
    QCOMPARE(children.contractViolations(), qsizetype{0});
    QCOMPARE(parent.contractViolations(), qsizetype{0});
    QVERIFY(continuationsOf(record).isEmpty());
    const QJsonObject partial =
        QJsonDocument::fromJson(parent_settlements.at(0).output.output.toUtf8())
            .object()
            .value(QStringLiteral("partial_result"))
            .toObject();
    QCOMPARE(partial.value(QStringLiteral("status")).toString(), QStringLiteral("cancelled"));
    // The child's end is the runner's settlement, taken once, never one the sub-agent made up.
    QCOMPARE(partial.value(QStringLiteral("settled_tool_calls")).toInt(), 1);
}

// A command tool, another sub-agent and a tool off the list are refused by kind; a package
// change the judge would ask about in Assisted is refused, never run silently.
void AiSubagentToolHandlerTests::refusedChildCallsNeverReachTheRunner() {
    AiFakeToolRunner children;
    AiToolPreparation edit;
    edit.query.tool_name = QStringLiteral("sak_package_manager");
    edit.query.tool_class = AiToolClass::Edit;
    edit.query.policy_decision.allowed = true;
    edit.mutating = true;
    children.scriptPreparation(QStringLiteral("sak_package_manager"), edit);
    const QVector<AiSubagentToolCall> calls{
        toolCall(QStringLiteral("c1"), QStringLiteral("run_powershell"), {{"command", "dir"}}),
        toolCall(QStringLiteral("c2"), kDelegateTool, {{"objective", "recurse"}}),
        toolCall(QStringLiteral("c3"),
                 QStringLiteral("sak_package_manager"),
                 {{"operation", "install"}, {"package_id", "7zip"}}),
        toolCall(QStringLiteral("c4"), QStringLiteral("web_fetch"), {{"url", "https://a.test"}}),
    };
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(servicesFor(&children, scriptedMaker(record, calls)));
    QFuture<QJsonObject> future =
        executeOnWorker(handler,
                        parentContext(AiToolPolicy::MutatingRequiresLease),
                        delegateArgs(QStringLiteral("mutating_requires_lease")));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QVERIFY(children.startedRequests().isEmpty());
    const auto continuations = continuationsOf(record);
    QCOMPARE(continuations.size(), 1);
    const QVector<AiSubagentToolOutput>& outputs = continuations.at(0);
    QCOMPARE(outputs.size(), 4);
    QVERIFY(errorOf(outputs.at(0)).contains(QStringLiteral("Command tools are not available")));
    QVERIFY(errorOf(outputs.at(1)).contains(QStringLiteral("cannot delegate to another")));
    QVERIFY(errorOf(outputs.at(2)).contains(QStringLiteral("needs the user's approval")));
    QVERIFY(errorOf(outputs.at(3)).contains(QStringLiteral("is not one a sub-agent may call")));
}

// A sub-agent's child call is judged with no built-in manifest pin, so a provenance on its query
// (only the Workflows host ever sets one, for a compiled-in built-in step) is never honored: in
// Unattended a child command that cannot be inspected is refused as such and never runs.
void AiSubagentToolHandlerTests::aChildCallsProvenanceIsNeverHonored() {
    const QString command = QStringLiteral("$probe = { Get-Service }; & $probe");
    AiFakeToolRunner children;
    AiToolPreparation pinned;
    pinned.query.tool_name = QStringLiteral("sak_package_manager");
    pinned.query.tool_class = AiToolClass::Edit;
    pinned.query.policy_decision.allowed = true;
    pinned.query.obfuscated = true;
    pinned.query.command_text = command;
    pinned.query.provenance = AiCommandProvenance{
        .built_in_pinned = true,
        .manifest_sha256 = aiShippedBuiltInFlowManifestPin(),
        .command_sha256 = QString::fromLatin1(
            QCryptographicHash::hash(command.toUtf8(), QCryptographicHash::Sha256).toHex()),
    };
    pinned.mutating = true;
    children.scriptPreparation(QStringLiteral("sak_package_manager"), pinned);
    const QVector<AiSubagentToolCall> calls{
        toolCall(QStringLiteral("c1"),
                 QStringLiteral("sak_package_manager"),
                 {{"operation", "install"}, {"package_id", "7zip"}}),
    };
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(servicesFor(&children, scriptedMaker(record, calls)));
    AiToolCallContext context = parentContext(AiToolPolicy::MutatingRequiresLease);
    context.access_mode = AiAccessMode::UnattendedFullAccess;
    context.unattended_confirmed = true;
    QFuture<QJsonObject> future =
        executeOnWorker(handler, context, delegateArgs(QStringLiteral("mutating_requires_lease")));
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QVERIFY(children.startedRequests().isEmpty());
    const auto continuations = continuationsOf(record);
    QCOMPARE(continuations.size(), 1);
    QCOMPARE(continuations.at(0).size(), 1);
    QVERIFY2(errorOf(continuations.at(0).at(0)).contains(QStringLiteral("cannot be inspected")),
             qPrintable(errorOf(continuations.at(0).at(0))));
}

void AiSubagentToolHandlerTests::aChildCallIsNeverAwaitedOnItsRunnersThread() {
    AiFakeToolRunner children;
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(
        servicesFor(&children, scriptedMaker(record, {searchCall()})));
    const QJsonObject result =
        handler.execute(kDelegateTool, parentContext(), delegateArgs(), AiToolPolicyDecision{});
    QVERIFY(children.startedRequests().isEmpty());
    const auto continuations = continuationsOf(record);
    QCOMPARE(continuations.size(), 1);
    QVERIFY(
        errorOf(continuations.at(0).at(0)).contains(QStringLiteral("cannot wait on the thread")));
    QCOMPARE(result.value(QStringLiteral("settled_tool_calls")).toInt(), 0);
}

// No widget is read: the route and the ledger are the call's own, as its caller captured them.
void AiSubagentToolHandlerTests::theModelRouteComesFromTheCallsContext() {
    AiFakeToolRunner children;
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(servicesFor(&children, scriptedMaker(record)));
    const AiToolCallContext context = parentContext();
    QFuture<QJsonObject> searching = executeOnWorker(handler, context, delegateArgs());
    QTRY_VERIFY_WITH_TIMEOUT(searching.isFinished(), kWaitMs);
    AiToolCallContext plain = parentContext();
    plain.hosted_web_search = false;
    plain.model = QStringLiteral("tool-model-2");
    QFuture<QJsonObject> without = executeOnWorker(handler, plain, delegateArgs());
    QTRY_VERIFY_WITH_TIMEOUT(without.isFinished(), kWaitMs);

    const auto routes = routesOf(record);
    QCOMPARE(routes.size(), 2);
    QCOMPARE(routes.at(0).spend.get(), context.chat_spend.get());
    QVERIFY(routes.at(0).hosted_web_search);
    QCOMPARE(routes.at(1).spend.get(), plain.chat_spend.get());
    QVERIFY(!routes.at(1).hosted_web_search);
    const std::scoped_lock lock(record->mutex);
    QCOMPARE(record->requests.size(), 2);
    QCOMPARE(record->requests.at(0).vendor_id, sak::test::kLoopVendor);
    QCOMPARE(record->requests.at(0).model, sak::test::kLoopToolModel);
    QCOMPARE(record->requests.at(1).model, QStringLiteral("tool-model-2"));
}

void AiSubagentToolHandlerTests::theSubagentsRequestReservesAgainstTheChatsCap() {
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({answerWithUsage()})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    AiFakeToolRunner children;
    const AiSubagentToolHandler handler(servicesFor(
        &children, aiSubagentModelClientMaker(sak::test::loopCredentials(), nullptr, &*vendors)));
    AiToolCallContext context = parentContext();
    context.chat_spend = std::make_shared<ChatSpendLedger>(kUsd);
    QFuture<QJsonObject> future = executeOnWorker(handler, context, delegateArgs());
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QCOMPARE(server.requests().size(), size_t{1});
    // Reserved before it was sent (a capped request names the cap's output bound), then settled
    // on its reported usage: 1,000 in at $1 and 500 out at $2 per million.
    QVERIFY(server.requests().front().find(R"("max_output_tokens":16000)") != std::string::npos);
    QCOMPARE(context.chat_spend->settled(), PicoUsd{2'000'000'000});
    QCOMPARE(context.chat_spend->pending(), PicoUsd{0});
}

void AiSubagentToolHandlerTests::aCapRefusalEndsTheSubagent() {
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({answerWithUsage()})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    AiFakeToolRunner children;
    const AiSubagentToolHandler handler(servicesFor(
        &children, aiSubagentModelClientMaker(sak::test::loopCredentials(), nullptr, &*vendors)));
    AiToolCallContext context = parentContext();
    context.chat_spend = std::make_shared<ChatSpendLedger>(kUsd / 1000);  // $0.001
    QFuture<QJsonObject> future = executeOnWorker(handler, context, delegateArgs());
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    const QJsonObject result = future.result();
    QVERIFY(!result.value(QStringLiteral("success")).toBool(true));
    const QString error = result.value(QStringLiteral("error_message")).toString();
    QVERIFY2(error.contains(QStringLiteral("Raise the cap or start a new chat")),
             qPrintable(error));
    QVERIFY(server.requests().empty());
    QVERIFY(children.startedRequests().isEmpty());
    QCOMPARE(context.chat_spend->settled(), PicoUsd{0});
}

// H5 folds these into the subagent item: one note when a child call starts, one when it
// settles, on the spawning call's own report sink (never the child's).
void AiSubagentToolHandlerTests::eachChildCallIsTwoNotesOnTheSpawningCall() {
    AiFakeToolRunner children;
    AiFakeToolRunner::Script search;
    search.output = kSearchOutput;
    children.scriptTool(kSearchTool, search);
    const auto record = std::make_shared<ModelRecord>();
    const AiSubagentToolHandler handler(
        servicesFor(&children, scriptedMaker(record, {searchCall()})));
    const auto notes = std::make_shared<QStringList>();
    const auto notes_mutex = std::make_shared<std::mutex>();
    AiToolCallContext context = parentContext();
    context.report.note = [notes, notes_mutex](const QString& text) {
        const std::lock_guard lock(*notes_mutex);
        notes->append(text);
    };
    QFuture<QJsonObject> future = executeOnWorker(handler, context, delegateArgs());
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), kWaitMs);
    QCOMPARE(children.startedRequests().size(), 1);
    const std::lock_guard lock(*notes_mutex);
    QCOMPARE(*notes,
             QStringList({QStringLiteral("Sub-agent tool call started: ") + kSearchTool,
                          QStringLiteral("Sub-agent tool call finished: ") + kSearchTool}));
}

QTEST_GUILESS_MAIN(AiSubagentToolHandlerTests)
#include "test_ai_subagent_tool_handler.moc"
