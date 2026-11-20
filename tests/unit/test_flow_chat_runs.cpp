// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flow_chat_runs.cpp
/// @brief The Workflows side of a workflow run started in the chat (FlowChatRuns), with fakes
/// only: the tool runner is the contract's scripted fake (support/ai_fake_tool_runner.h), the
/// approval service is a real one standing in for the program's, the chat is a sink that records
/// what reaches it, and the workflows sit in a temporary built-in folder. The catalog is what
/// passes its checks; every accepted call finishes exactly once, later, and a refused one never;
/// one call per run; WaitingForAi carries the open step and flow_step answers only it; inputs are
/// asked of the person on the run's item and answered through answerQuestion; the run withdraws
/// only its own question; the item stays open across calls and completes before the last finish;
/// approvals are the program's approval service's cards; cancelChat finishes at once and then
/// nothing reaches the chat; callAbandoned finishes nothing and withdraws the question; after it,
/// an always-run step the engine allows runs and is recorded, and one that needs an approval is
/// skipped with the exact reason and never run; and a package step's intent is the user's words.

#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai/approval/ai_native_confirm_presenter.h"
#include "sak/flow/flow_change_log.h"
#include "sak/flow/flow_chat_runs_service.h"
#include "sak/flow/flow_run_store.h"

#include "flow_test_support.h"
#include "support/ai_fake_tool_runner.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>
#include <optional>
#include <variant>

using namespace sak::flow;
using namespace sak::flow::test;
using sak::test::AiFakeToolRunner;

namespace {

constexpr auto kChat = "chat-1";
constexpr auto kItem = "workflow-item-1";
constexpr auto kUserWords = "my printer will not print, please fix it";
constexpr auto kReadCommand = "dir C:\\";
constexpr auto kChangeCommand = "Restart-Service Spooler";
/// The fake runner reads this tool's calls (and downloads) as changes; every other tool as a read.
constexpr auto kMutatingTool = "run_powershell";
constexpr auto kReadTool = "run_cmd";
constexpr auto kDownloadTool = "download_file";
constexpr auto kPackageTool = "sak_package_manager";
/// How long a test lets the event loop run to see that nothing more arrives.
constexpr int kQuietMs = 100;

const QString kLookFlow = QStringLiteral("chat-look");
const QString kInputFlow = QStringLiteral("chat-ticket");
const QString kChangeFlow = QStringLiteral("chat-change");
const QString kAlwaysFlow = QStringLiteral("chat-always");
const QString kPackageFlow = QStringLiteral("chat-package");
const QString kBrokenFlow = QStringLiteral("chat-broken");

QString text(const char* value) {
    return QString::fromLatin1(value);
}

QJsonObject plainStep(const char* id, const char* title, int row) {
    return node(text(id), QStringLiteral("step"), text(title), row);
}

/// A cmd.exe command the fake runner reads as a read: the engine allows it outright.
QJsonObject readStep(const char* id, int row) {
    QJsonObject step =
        node(text(id), QStringLiteral("step"), QStringLiteral("Run ") + text(id), row);
    step.insert(QStringLiteral("action"), shellAction(text(kReadCommand), text(kReadTool)));
    step.insert(QStringLiteral("risk"), QStringLiteral("read_only"));
    return step;
}

/// A PowerShell command the fake runner reads as a change: Step by step asks about it.
QJsonObject changeStep(const char* id, int row) {
    return actionStep(text(id), text(kChangeCommand), QStringLiteral("system_change"), row);
}

/// A download the engine allows outright and the fake runner reports as a change of the PC.
QJsonObject downloadStep(const char* id, int row) {
    QJsonObject step = node(text(id), QStringLiteral("step"), QStringLiteral("Download"), row);
    step.insert(QStringLiteral("action"),
                QJsonObject{
                    {QStringLiteral("tool"), text(kDownloadTool)},
                    {QStringLiteral("operation"), QStringLiteral("download")},
                    {QStringLiteral("args"),
                     QJsonObject{
                         {QStringLiteral("url"), QStringLiteral("https://example.com/tool.zip")},
                         {QStringLiteral("filename"), QStringLiteral("tool.zip")},
                     }},
                });
    step.insert(QStringLiteral("risk"), QStringLiteral("download_only"));
    return step;
}

QJsonObject packageStep(const char* id, int row) {
    QJsonObject step =
        node(text(id), QStringLiteral("step"), QStringLiteral("Install the browser"), row);
    step.insert(QStringLiteral("body"), QStringLiteral("Put Firefox on the PC."));
    step.insert(QStringLiteral("action"),
                QJsonObject{
                    {QStringLiteral("tool"), text(kPackageTool)},
                    {QStringLiteral("operation"), QStringLiteral("install")},
                    {QStringLiteral("args"),
                     QJsonObject{{QStringLiteral("package_id"), QStringLiteral("firefox")}}},
                });
    step.insert(QStringLiteral("risk"), QStringLiteral("system_change"));
    return step;
}

QJsonObject always(QJsonObject step) {
    step.insert(QStringLiteral("always"), true);
    return step;
}

QJsonObject textInput(const char* id, const char* label) {
    return QJsonObject{
        {QStringLiteral("id"), text(id)},
        {QStringLiteral("label"), text(label)},
        {QStringLiteral("type"), QStringLiteral("text")},
        {QStringLiteral("required"), true},
    };
}

QJsonObject choiceInput(const char* id, const char* label) {
    return QJsonObject{
        {QStringLiteral("id"), text(id)},
        {QStringLiteral("label"), text(label)},
        {QStringLiteral("type"), QStringLiteral("choice")},
        {QStringLiteral("required"), true},
        {QStringLiteral("choices"), QJsonArray{QStringLiteral("quick"), QStringLiteral("full")}},
    };
}

/// begin -> each of @p steps, in order, named @p name.
QJsonObject chain(const QJsonArray& steps, const QString& name) {
    QJsonArray nodes{
        node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0)};
    QJsonArray edges;
    QString previous = QStringLiteral("begin");
    for (const QJsonValue step : steps) {
        const QString id = step.toObject().value(QStringLiteral("id")).toString();
        nodes.append(step);
        edges.append(edge(previous, id));
        previous = id;
    }
    return flowWith(nodes, edges, name);
}

QJsonObject withInputs(QJsonObject flow, const QJsonArray& inputs) {
    flow.insert(QStringLiteral("inputs"), inputs);
    return flow;
}

QJsonObject lookFlow() {
    return chain({plainStep("look", "Look at the PC", 1), readStep("scan", 2)},
                 QStringLiteral("Look and scan"));
}

QJsonObject inputFlow() {
    return withInputs(chain({plainStep("look", "Look at the PC", 1)}, QStringLiteral("Ticket")),
                      {textInput("ticket", "Ticket number"), choiceInput("scope", "Scope")});
}

QJsonObject changeFlow() {
    return chain({changeStep("restart", 1)}, QStringLiteral("Restart the spooler"));
}

/// An input nobody gave, a plain step, then three always-run steps: a read, a download the
/// engine allows (a change of the PC), and a change Step by step asks about.
QJsonObject alwaysFlow() {
    return withInputs(chain({plainStep("look", "Look at the PC", 1),
                             always(readStep("scan-always", 2)),
                             always(downloadStep("fetch-always", 3)),
                             always(changeStep("restart-always", 4))},
                            QStringLiteral("Always runs")),
                      {textInput("ticket", "Ticket number")});
}

QJsonObject packageFlow() {
    return chain({packageStep("browser", 1)}, QStringLiteral("Install a browser"));
}

/// A step no edge reaches: the check finds an error, so the workflow cannot run.
QJsonObject brokenFlow() {
    QJsonObject flow = lookFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.append(plainStep("island", "Nobody gets here", 3));
    flow.insert(QStringLiteral("nodes"), nodes);
    flow.insert(QStringLiteral("name"), QStringLiteral("Broken"));
    return flow;
}

/// prepare()'s reading of a call the engine allows outright: a parallel read.
sak::ai::AiToolPreparation readPreparation(const QString& tool) {
    sak::ai::AiToolPreparation preparation;
    preparation.parallel_read = true;
    preparation.query.tool_name = tool;
    preparation.query.tool_class = sak::ai::AiToolClass::Read;
    preparation.query.policy_decision.allowed = true;
    preparation.subject.kind = QStringLiteral("tool");
    preparation.subject.tool_name = tool;
    return preparation;
}

class FakePresenter final : public sak::ai::IAiNativeConfirmPresenter {
public:
    void present(const sak::ai::AiNativeConfirmRequest& request) override {
        presented.append(request);
    }
    void withdraw(const QString& approval_id) override { withdrawn.append(approval_id); }

    QList<sak::ai::AiNativeConfirmRequest> presented;
    QStringList withdrawn;
};

/// The chat: records every event and every finished call, in one log, in order.
class RecordingSink final : public IFlowChatSink {
public:
    void postEvent(const sak::ai::AiAgentEvent& event) override {
        events.append(event);
        log.append(QStringLiteral("event:") + sak::ai::aiAgentEventType(event));
    }
    void callFinished(const FlowChatCallResult& result) override {
        results.append(result);
        log.append(QStringLiteral("finished:") + result.call_id);
    }

    template <typename Event>
    [[nodiscard]] QList<Event> all() const {
        QList<Event> found;
        for (const sak::ai::AiAgentEvent& event : events) {
            if (const Event* one = std::get_if<Event>(&event)) {
                found.append(*one);
            }
        }
        return found;
    }

    [[nodiscard]] int finishedFor(const char* call_id) const {
        return static_cast<int>(
            std::ranges::count_if(results, [call_id](const FlowChatCallResult& one) {
                return one.call_id == text(call_id);
            }));
    }

    /// Where @p entry first is in the log; -1 when it is not.
    [[nodiscard]] qsizetype at(const QString& entry) const { return log.indexOf(entry); }

    QList<sak::ai::AiAgentEvent> events;
    QList<FlowChatCallResult> results;
    QStringList log;
};

/// The contract's fake tool runner, a built-in folder and a workflow store, a run store, the
/// program's approval service (a real one, Assisted, with a native dialog that records what it
/// is shown), the chat's sink and the FlowChatRuns under test. Every test checks ready first.
struct Rig {
    AiFakeToolRunner runner;  // first: it outlives every run
    QTemporaryDir built_in;
    QTemporaryDir user;
    QTemporaryDir kept_runs;
    std::unique_ptr<FlowLibrary> library;
    std::optional<FlowRunStore> store;
    FakePresenter presenter;
    /// Every card the approval service opened.
    QList<sak::ai::AiApprovalRequestedEvent> asked;
    sak::ai::AiApprovalService approvals{[] {
        return sak::ai::AiApprovalContext{
            .mode = sak::ai::AiAccessMode::AssistedFullAccess,
            .unattended_confirmed = false,
            .lease_manager_available = true,
        };
    }};
    RecordingSink sink;  // before runs: the runs report to it until they go
    std::unique_ptr<FlowChatRuns> runs;
    bool ready{false};

    Rig() {
        runner.setMutatingTools({text(kMutatingTool), text(kDownloadTool)});
        runner.scriptPreparation(text(kDownloadTool), readPreparation(text(kDownloadTool)));
        approvals.setNativePresenter(&presenter);
        QObject::connect(&approvals,
                         &sak::ai::AiApprovalService::approvalRequested,
                         [this](const sak::ai::AiApprovalRequestedEvent& event) {
                             asked.append(event);
                         });
        auto user_root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(user.path()));
        auto runs_root =
            sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(kept_runs.path()));
        if (!built_in.isValid() || !user_root || !runs_root) {
            return;
        }
        auto flows = FlowStore::open(std::move(*user_root));
        auto opened = FlowRunStore::open(*runs_root);
        if (!flows || !opened) {
            return;
        }
        store.emplace(std::move(*opened));
        FlowLintContext context;
        // The tests' commands are read as their steps label them: the risk rule is not tested
        // here.
        context.classifier = [](const FlowAction& action) {
            return action.tool == text(kMutatingTool) ? QStringLiteral("system_change")
                                                      : QStringLiteral("read_only");
        };
        library = std::make_unique<FlowLibrary>(built_in.path(),
                                                std::make_unique<FlowStore>(std::move(*flows)),
                                                context);
        runs = std::make_unique<FlowChatRuns>(
            *library, &runner, approvals, [this](FlowRunMode /*mode*/) { return seams(); });
        ready = true;
    }

    FlowHarnessSeams seams() {
        FlowHarnessSeams out;
        const FlowRunStore* kept = &store.value();
        out.saver = [kept](const FlowRun& run) {
            return kept->save(run);
        };
        out.change_log = [kept](const QString& id) -> std::expected<FlowChangeLog, QString> {
            auto folder = kept->runFolder(id);
            if (!folder) {
                return std::unexpected(folder.error());
            }
            return FlowChangeLog(std::move(*folder));
        };
        out.read_disks = [](const std::function<void(FlowDiskRead)>& done) {
            done(std::unexpected(QStringLiteral("no disk is read in these tests")));
        };
        out.lease_manager_available = [] {
            return true;
        };
        return out;
    }

    /// Plant @p flow as the built-in workflow @p id, then read everything again.
    bool plant(const QString& id, const QJsonObject& flow) {
        if (!ready || !QDir(built_in.path()).mkpath(QStringLiteral("flows"))) {
            return false;
        }
        QFile file(built_in.filePath(QStringLiteral("flows/%1.json").arg(id)));
        if (!file.open(QIODevice::WriteOnly)) {
            return false;
        }
        const QByteArray bytes = FlowSchema::canonicalBytes(FlowCollection::Flows, flow);
        const bool written = file.write(bytes) == bytes.size();
        file.close();
        library->reload();
        return written;
    }

    [[nodiscard]] static FlowChatRunRequest request(const QString& flow_id,
                                                    const char* call_id = "call-1") {
        return FlowChatRunRequest{
            .chat_id = text(kChat),
            .turn_id = QStringLiteral("turn-1"),
            .call_id = text(call_id),
            .item_id = text(kItem),
            .flow_id = flow_id,
            .inputs = {},
            .mode = FlowRunMode::Assisted,
            .user_message = text(kUserWords),
        };
    }

    [[nodiscard]] static FlowChatStepRequest step(const QString& run_id,
                                                  const char* call_id,
                                                  const char* node_id,
                                                  const char* choice,
                                                  const char* evidence) {
        return FlowChatStepRequest{
            .chat_id = text(kChat),
            .turn_id = QStringLiteral("turn-") + text(call_id),
            .call_id = text(call_id),
            .run_id = run_id,
            .node_id = text(node_id),
            .choice = text(choice),
            .text = text(evidence),
        };
    }

    /// The run id the chat's workflow item names (its first itemStarted).
    [[nodiscard]] QString runId() const {
        const auto started = sink.all<sak::ai::AiItemStartedEvent>();
        return started.isEmpty() ? QString()
                                 : started.first().item.workflow_run_id.value_or(QString());
    }

    /// The run as the run store keeps it: what the Workflows tab's run view reads.
    [[nodiscard]] std::optional<FlowRun> record() const {
        const std::expected<FlowRun, QString> loaded = store.value().load(runId());
        return loaded ? std::optional<FlowRun>(*loaded) : std::nullopt;
    }

    [[nodiscard]] bool recordClosed() const {
        const std::optional<FlowRun> run = record();
        return run.has_value() && run->state != FlowRunState::Open;
    }

    [[nodiscard]] static const FlowRunItem* recordItem(const FlowRun& run, const char* node_id) {
        return run.item(text(node_id));
    }

    [[nodiscard]] std::expected<QVector<FlowChangeItem>, QString> changes() const {
        auto folder = store.value().runFolder(runId());
        if (!folder) {
            return std::unexpected(folder.error());
        }
        return FlowChangeLog(std::move(*folder)).read();
    }

    [[nodiscard]] QStringList startedTools() const {
        QStringList tools;
        for (const sak::ai::AiToolRunRequest& sent : runner.startedRequests()) {
            tools.append(sent.call.name);
        }
        return tools;
    }

    /// Every questionSettled the chat was given is a withdrawal of a question the run raised.
    [[nodiscard]] bool onlyWithdrawals() const {
        QStringList raised;
        for (const auto& requested : sink.all<sak::ai::AiQuestionRequestedEvent>()) {
            raised.append(requested.user_input_id);
        }
        const auto settled = sink.all<sak::ai::AiQuestionSettledEvent>();
        return std::ranges::all_of(settled, [&raised](const sak::ai::AiQuestionSettledEvent& one) {
            return one.outcome == QLatin1String("cancelled") && one.answers.isEmpty() &&
                   raised.contains(one.user_input_id);
        });
    }
};

sak::ai::AiQuestionSettledEvent answered(const QString& user_input_id,
                                         const QList<sak::ai::AiQuestionAnswer>& answers) {
    return sak::ai::AiQuestionSettledEvent{
        .user_input_id = user_input_id,
        .outcome = QStringLiteral("answered"),
        .answers = answers,
        .clarification = std::nullopt,
    };
}

sak::ai::AiQuestionAnswer typed(const QString& question_id, const char* value) {
    return sak::ai::AiQuestionAnswer{
        .question_id = question_id,
        .selected_label = std::nullopt,
        .selected_labels = std::nullopt,
        .free_text = text(value),
    };
}

sak::ai::AiQuestionAnswer chosen(const QString& question_id, const char* label) {
    return sak::ai::AiQuestionAnswer{
        .question_id = question_id,
        .selected_label = text(label),
        .selected_labels = std::nullopt,
        .free_text = std::nullopt,
    };
}

}  // namespace

class FlowChatRunsTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void catalogListsEveryWorkflowThatPassesItsChecks();
    void refusedCallsGetNothingAndAcceptedOnesFinishOnceLater();
    void runWaitsForTheAiOnAStepThatRunsNothing();
    void flowStepAnswersOnlyTheOpenStepOfARunWithNoOpenCall();
    void anAnswerTheStepDoesNotTakeLeavesItOpen();
    void missingInputsAreAskedOfThePersonOnTheRunsItem();
    void anAnswerToAQuestionNoRunAskedIsRefused();
    void openQuestionIsWithdrawnBeforeTheCallFinishes();
    void itemStaysOpenAcrossCallsAndCompletesBeforeTheLastFinish();
    void approvalIsAskedOnTheProgramsApprovalService();
    void cancelChatFinishesAtOnceAndThenNothingReachesTheChat();
    void callAbandonedFinishesNothingAndWithdrawsTheQuestion();
    void afterAnAbandonAnAlwaysRunStepTheEngineAllowsRunsAndIsRecorded();
    void afterAnAbandonAMutatingStepThatNeedsAnApprovalIsSkipped();
    void packageIntentIsTheUsersOwnMessage();
};

// Every workflow that passes its checks, with its declared inputs; one whose check finds an error
// is not offered.
void FlowChatRunsTests::catalogListsEveryWorkflowThatPassesItsChecks() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kLookFlow, lookFlow()));
    QVERIFY(rig.plant(kInputFlow, inputFlow()));
    QVERIFY(rig.plant(kBrokenFlow, brokenFlow()));
    const QList<FlowChatCatalogEntry> offered = rig.runs->catalog();
    QStringList ids;
    for (const FlowChatCatalogEntry& entry : offered) {
        ids.append(entry.flow_id);
    }
    QVERIFY2(ids.contains(kLookFlow) && ids.contains(kInputFlow),
             qPrintable(ids.join(QStringLiteral(", "))));
    QVERIFY2(!ids.contains(kBrokenFlow), qPrintable(ids.join(QStringLiteral(", "))));
    const auto ticket = std::ranges::find_if(offered, [](const FlowChatCatalogEntry& entry) {
        return entry.flow_id == kInputFlow;
    });
    QVERIFY(ticket != offered.cend());
    QCOMPARE(ticket->name, QStringLiteral("Ticket"));
    QVERIFY(ticket->built_in);
    QCOMPARE(ticket->inputs.size(), 2);
    QCOMPARE(ticket->inputs.at(0).toObject().value(QStringLiteral("id")).toString(),
             QStringLiteral("ticket"));
}

// A refused call gets nothing, ever; an accepted one nothing before runFlow returns, then exactly
// one callFinished.
void FlowChatRunsTests::refusedCallsGetNothingAndAcceptedOnesFinishOnceLater() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kLookFlow, lookFlow()));
    QVERIFY(rig.plant(kBrokenFlow, brokenFlow()));
    QVERIFY(rig.plant(kInputFlow, inputFlow()));

    const auto unknown = rig.runs->runFlow(Rig::request(QStringLiteral("no-such"), "c-unknown"),
                                           &rig.sink);
    QVERIFY(!unknown.has_value());
    QCOMPARE(unknown.error().code, FlowChatRefusalCode::UnknownFlow);
    const auto broken = rig.runs->runFlow(Rig::request(kBrokenFlow, "c-broken"), &rig.sink);
    QVERIFY(!broken.has_value());
    QCOMPARE(broken.error().code, FlowChatRefusalCode::FlowNotRunnable);
    FlowChatRunRequest bad_value = Rig::request(kInputFlow, "c-value");
    bad_value.inputs = QJsonObject{{QStringLiteral("scope"), QStringLiteral("everything")}};
    const auto value = rig.runs->runFlow(bad_value, &rig.sink);
    QVERIFY(!value.has_value());
    QCOMPARE(value.error().code, FlowChatRefusalCode::FlowNotRunnable);
    FlowChatRunRequest own_row = Rig::request(kLookFlow, "c-row");
    own_row.item_id = own_row.call_id;  // the tool call's row is never the run's item
    QVERIFY(!rig.runs->runFlow(own_row, &rig.sink).has_value());

    QVERIFY(rig.runs->runFlow(Rig::request(kLookFlow), &rig.sink).has_value());
    QVERIFY(rig.sink.results.isEmpty());  // nothing before it returns
    QVERIFY(rig.sink.events.isEmpty());
    QTRY_COMPARE(rig.sink.results.size(), 1);
    QTest::qWait(kQuietMs);
    QCOMPARE(rig.sink.finishedFor("call-1"), 1);
    for (const char* refused : {"c-unknown", "c-broken", "c-value", "c-row"}) {
        QCOMPARE(rig.sink.finishedFor(refused), 0);
    }
    QCOMPARE(rig.sink.results.size(), 1);
}

// A plain step is the AI's: the call finishes WaitingForAi with the open step, and the output
// the model reads says so.
void FlowChatRunsTests::runWaitsForTheAiOnAStepThatRunsNothing() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kLookFlow, lookFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kLookFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.results.size(), 1);
    const FlowChatCallResult first = rig.sink.results.first();
    QCOMPARE(first.call_id, QStringLiteral("call-1"));
    QCOMPARE(first.chat_id, text(kChat));
    QCOMPARE(first.state, FlowChatRunState::WaitingForAi);
    QVERIFY(!first.run_id.isEmpty());
    QVERIFY(first.open_step.has_value());
    QCOMPARE(first.open_step->node_id, QStringLiteral("look"));
    QCOMPARE(first.open_step->kind, QStringLiteral("evidence"));
    QCOMPARE(first.open_step->title, QStringLiteral("Look at the PC"));
    QCOMPARE(first.open_step->choices,
             QStringList({QStringLiteral("done"), QStringLiteral("skip")}));
    QCOMPARE(first.output.value(QStringLiteral("state")).toString(),
             QStringLiteral("waiting_for_ai"));
    QCOMPARE(first.output.value(QStringLiteral("open_step"))
                 .toObject()
                 .value(QStringLiteral("node_id"))
                 .toString(),
             QStringLiteral("look"));
    QVERIFY(rig.runner.startedRequests().isEmpty());  // nothing ran before the AI answered
}

// flow_step names the run, the open step and a choice it offers; one call per run at a time.
void FlowChatRunsTests::flowStepAnswersOnlyTheOpenStepOfARunWithNoOpenCall() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kLookFlow, lookFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kLookFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.results.size(), 1);
    const QString run_id = rig.sink.results.first().run_id;

    const auto unknown =
        rig.runs->flowStep(Rig::step(QStringLiteral("no-run"), "c-2", "look", "done", "ok"));
    QVERIFY(!unknown.has_value());
    QCOMPARE(unknown.error().code, FlowChatRefusalCode::UnknownRun);
    const auto other = rig.runs->flowStep(Rig::step(run_id, "c-2", "scan", "done", "ok"));
    QVERIFY(!other.has_value());
    QCOMPARE(other.error().code, FlowChatRefusalCode::NotWaitingForAi);
    const auto offered = rig.runs->flowStep(Rig::step(run_id, "c-2", "look", "pass", "ok"));
    QVERIFY(!offered.has_value());
    QCOMPARE(offered.error().code, FlowChatRefusalCode::AnswerNotOffered);

    QVERIFY(rig.runs->flowStep(Rig::step(run_id, "c-2", "look", "done", "the PC looks fine"))
                .has_value());
    const auto second = rig.runs->flowStep(Rig::step(run_id, "c-3", "look", "done", "again"));
    QVERIFY(!second.has_value());
    QCOMPARE(second.error().code, FlowChatRefusalCode::CallAlreadyOpen);
    QTRY_COMPARE(rig.sink.results.size(), 2);
    const FlowChatCallResult finished = rig.sink.results.last();
    QCOMPARE(finished.call_id, QStringLiteral("c-2"));
    QCOMPARE(finished.state, FlowChatRunState::Finished);
    QCOMPARE(finished.output.value(QStringLiteral("steps")).toArray().size(), 2);  // look, scan
    QTest::qWait(kQuietMs);
    QCOMPARE(rig.sink.finishedFor("c-2"), 1);
    QCOMPARE(rig.sink.finishedFor("c-3"), 0);
    QCOMPARE(rig.sink.finishedFor("call-1"), 1);
    const auto closed = rig.runs->flowStep(Rig::step(run_id, "c-4", "look", "done", "late"));
    QVERIFY(!closed.has_value());
    QCOMPARE(closed.error().code, FlowChatRefusalCode::UnknownRun);
}

// Evidence is required for a plain step: an answer without it is accepted as a call, never
// given to the runner, and the call finishes WaitingForAi on the same step, saying why.
void FlowChatRunsTests::anAnswerTheStepDoesNotTakeLeavesItOpen() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kLookFlow, lookFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kLookFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.results.size(), 1);
    const QString run_id = rig.sink.results.first().run_id;
    QVERIFY(rig.runs->flowStep(Rig::step(run_id, "c-2", "look", "done", "")).has_value());
    QTRY_COMPARE(rig.sink.results.size(), 2);
    const FlowChatCallResult again = rig.sink.results.last();
    QCOMPARE(again.state, FlowChatRunState::WaitingForAi);
    QVERIFY(again.open_step.has_value());
    QCOMPARE(again.open_step->node_id, QStringLiteral("look"));
    QCOMPARE(again.output.value(QStringLiteral("answer_error")).toString(),
             QStringLiteral("evidence or a reason is required"));
    QVERIFY(rig.runs->flowStep(Rig::step(run_id, "c-3", "look", "done", "fine now")).has_value());
    QTRY_COMPARE(rig.sink.results.size(), 3);
    QCOMPARE(rig.sink.results.last().state, FlowChatRunState::Finished);
}

// Inputs the request left out are asked of the person on the run's item; a value the workflow
// does not take is asked again, saying why; the answers reach the run, and the run itself never
// posts a questionSettled for an answer.
void FlowChatRunsTests::missingInputsAreAskedOfThePersonOnTheRunsItem() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kInputFlow, inputFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kInputFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 1);
    const sak::ai::AiQuestionRequestedEvent first =
        rig.sink.all<sak::ai::AiQuestionRequestedEvent>().first();
    QCOMPARE(first.item_id, text(kItem));
    QCOMPARE(first.questions.size(), 2);
    QCOMPARE(first.questions.at(0).question, QStringLiteral("Ticket number"));
    QCOMPARE(first.questions.at(1).options.size(), 2);
    QCOMPARE(first.questions.at(1).options.at(1).label, QStringLiteral("full"));
    QTest::qWait(kQuietMs);
    QVERIFY(rig.sink.results.isEmpty());  // the call stays open while the person is asked

    const QString ticket = first.questions.at(0).id;
    const QString scope = first.questions.at(1).id;
    QVERIFY(rig.runs
                ->answerQuestion(text(kChat),
                                 answered(first.user_input_id,
                                          {typed(ticket, "T-1001"), chosen(scope, "everything")}))
                .has_value());
    QTRY_COMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 2);
    const sak::ai::AiQuestionRequestedEvent again =
        rig.sink.all<sak::ai::AiQuestionRequestedEvent>().last();
    QVERIFY(again.user_input_id != first.user_input_id);
    QCOMPARE(again.questions.size(), 1);
    QCOMPARE(again.questions.first().id, scope);
    QVERIFY2(again.questions.first().question.contains(QStringLiteral("must be one of")),
             qPrintable(again.questions.first().question));
    QVERIFY(
        rig.runs
            ->answerQuestion(text(kChat), answered(again.user_input_id, {chosen(scope, "full")}))
            .has_value());
    QTRY_COMPARE(rig.sink.results.size(), 1);
    QCOMPARE(rig.sink.results.first().state, FlowChatRunState::WaitingForAi);
    const std::optional<FlowRun> run = rig.record();
    QVERIFY(run.has_value());
    QCOMPARE(run->inputs.value(QStringLiteral("ticket")).toString(), QStringLiteral("T-1001"));
    QCOMPARE(run->inputs.value(QStringLiteral("scope")).toString(), QStringLiteral("full"));
    QVERIFY(rig.sink.all<sak::ai::AiQuestionSettledEvent>().isEmpty());
}

void FlowChatRunsTests::anAnswerToAQuestionNoRunAskedIsRefused() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kInputFlow, inputFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kInputFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 1);
    const sak::ai::AiQuestionRequestedEvent asked =
        rig.sink.all<sak::ai::AiQuestionRequestedEvent>().first();
    const auto nobody = rig.runs->answerQuestion(text(kChat),
                                                 answered(QStringLiteral("never-asked"), {}));
    QVERIFY(!nobody.has_value());
    QCOMPARE(nobody.error().code, FlowChatRefusalCode::UnknownQuestion);
    const auto other_chat = rig.runs->answerQuestion(
        QStringLiteral("chat-2"),
        answered(asked.user_input_id, {typed(asked.questions.first().id, "x")}));
    QVERIFY(!other_chat.has_value());
    QCOMPARE(other_chat.error().code, FlowChatRefusalCode::UnknownQuestion);
    QTest::qWait(kQuietMs);
    QVERIFY(rig.sink.results.isEmpty());
    QCOMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 1);
}

// A question the run raised under a call is withdrawn, as "cancelled", before that call
// finishes; that is the only questionSettled the run posts.
void FlowChatRunsTests::openQuestionIsWithdrawnBeforeTheCallFinishes() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kInputFlow, inputFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kInputFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 1);
    rig.runs->cancelChat(text(kChat), QStringLiteral("the chat was closed"));
    const auto settled = rig.sink.all<sak::ai::AiQuestionSettledEvent>();
    QCOMPARE(settled.size(), 1);
    QCOMPARE(settled.first().user_input_id,
             rig.sink.all<sak::ai::AiQuestionRequestedEvent>().first().user_input_id);
    QVERIFY(rig.onlyWithdrawals());
    const qsizetype withdrawn = rig.sink.at(QStringLiteral("event:questionSettled"));
    const qsizetype finished = rig.sink.at(QStringLiteral("finished:call-1"));
    QVERIFY(withdrawn >= 0 && finished > withdrawn);
}

// The run is the chat's workflow item (a new id, never the call's row): started once, open across
// a WaitingForAi call, updated under the next call, completed before that call's finish; the
// checklist goes out whole.
void FlowChatRunsTests::itemStaysOpenAcrossCallsAndCompletesBeforeTheLastFinish() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kLookFlow, lookFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kLookFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.results.size(), 1);
    const auto started = rig.sink.all<sak::ai::AiItemStartedEvent>();
    QCOMPARE(started.size(), 1);
    QCOMPARE(started.first().item.item_id, text(kItem));
    QCOMPARE(started.first().item.kind, QString(sak::ai::kAiItemKindWorkflow));
    QCOMPARE(started.first().item.status, QString(sak::ai::kAiItemStatusInProgress));
    QCOMPARE(started.first().item.workflow_run_id.value_or(QString()),
             rig.sink.results.first().run_id);
    QVERIFY(rig.sink.all<sak::ai::AiItemCompletedEvent>().isEmpty());  // open across the call
    const auto todos = rig.sink.all<sak::ai::AiTodoChangedEvent>();
    QVERIFY(!todos.isEmpty());
    QStringList titles;
    for (const sak::ai::AiTodoItem& todo : todos.last().items) {
        titles.append(todo.text);
    }
    QCOMPARE(titles,
             QStringList({QStringLiteral("Begin"),
                          QStringLiteral("Look at the PC"),
                          QStringLiteral("Run scan")}));

    QVERIFY(
        rig.runs
            ->flowStep(Rig::step(rig.sink.results.first().run_id, "c-2", "look", "done", "fine"))
            .has_value());
    QTRY_COMPARE(rig.sink.results.size(), 2);
    const auto updated = rig.sink.all<sak::ai::AiItemUpdatedEvent>();
    QVERIFY(!updated.isEmpty());
    QCOMPARE(updated.first().item.turn_id.value_or(QString()), QStringLiteral("turn-c-2"));
    const auto completed = rig.sink.all<sak::ai::AiItemCompletedEvent>();
    QCOMPARE(completed.size(), 1);
    QCOMPARE(completed.first().item.status, QString(sak::ai::kAiItemStatusCompleted));
    const qsizetype done = rig.sink.at(QStringLiteral("event:itemCompleted"));
    QVERIFY(done >= 0 && rig.sink.at(QStringLiteral("finished:c-2")) > done);
    for (const sak::ai::AiTodoItem& todo :
         rig.sink.all<sak::ai::AiTodoChangedEvent>().last().items) {
        QCOMPARE(todo.status, QStringLiteral("completed"));
    }
}

// A step Step by step asks about is a card of the program's one approval service, on the run's
// item and the call's turn; the call stays open until it is answered there, and the answer runs
// the step, recorded with that approval.
void FlowChatRunsTests::approvalIsAskedOnTheProgramsApprovalService() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kChangeFlow, changeFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kChangeFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.asked.size(), 1);
    const sak::ai::AiApprovalRequestedEvent card = rig.asked.first();
    QCOMPARE(card.item_id, text(kItem));
    QCOMPARE(card.turn_id.value_or(QString()), QStringLiteral("turn-1"));
    QTest::qWait(kQuietMs);
    QVERIFY(rig.sink.results.isEmpty());
    QVERIFY(rig.runner.startedRequests().isEmpty());
    const auto decided =
        rig.approvals.decide(card.approval_id, QString(sak::ai::kAiApprovalChoiceAllowOnce), {});
    QVERIFY(decided.has_value());
    QTRY_COMPARE(rig.sink.results.size(), 1);
    QCOMPARE(rig.sink.results.first().state, FlowChatRunState::Finished);
    QCOMPARE(rig.startedTools(), QStringList({text(kMutatingTool)}));
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QCOMPARE(logged->size(), 1);
    QCOMPARE(logged->first().approval,
             QStringLiteral("approval %1: %2")
                 .arg(card.approval_id, QString(sak::ai::kAiApprovalChoiceAllowOnce)));
}

// cancelChat finishes the open call as Stopped before it returns, its item completed first and
// its approval withdrawn; afterwards nothing reaches the chat, and the chat starts nothing.
void FlowChatRunsTests::cancelChatFinishesAtOnceAndThenNothingReachesTheChat() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kChangeFlow, changeFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kChangeFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.asked.size(), 1);
    QVERIFY(rig.sink.results.isEmpty());
    rig.runs->cancelChat(text(kChat), QStringLiteral("the chat was closed"));
    QCOMPARE(rig.sink.results.size(), 1);
    QCOMPARE(rig.sink.results.first().state, FlowChatRunState::Stopped);
    QCOMPARE(rig.sink.results.first().reason, QStringLiteral("the chat was closed"));
    const auto completed = rig.sink.all<sak::ai::AiItemCompletedEvent>();
    QCOMPARE(completed.size(), 1);
    QCOMPARE(completed.first().item.status, QString(sak::ai::kAiItemStatusCancelled));
    QVERIFY(rig.sink.at(QStringLiteral("finished:call-1")) >
            rig.sink.at(QStringLiteral("event:itemCompleted")));
    QCOMPARE(rig.approvals.pendingCount(), 0);
    const qsizetype events = rig.sink.events.size();
    QTest::qWait(kQuietMs);
    QCOMPARE(rig.sink.events.size(), events);
    QCOMPARE(rig.sink.results.size(), 1);
    QVERIFY(rig.runner.startedRequests().isEmpty());
    const auto again = rig.runs->runFlow(Rig::request(kChangeFlow, "call-2"), &rig.sink);
    QVERIFY(!again.has_value());
    QCOMPARE(again.error().code, FlowChatRefusalCode::ChatClosed);
}

// The harness settled the call itself: no callFinished for it, the open question withdrawn, the
// run cancelled, and nothing more reaches the chat.
void FlowChatRunsTests::callAbandonedFinishesNothingAndWithdrawsTheQuestion() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kInputFlow, inputFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kInputFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 1);
    const QString question =
        rig.sink.all<sak::ai::AiQuestionRequestedEvent>().first().user_input_id;
    rig.runs->callAbandoned(text(kChat),
                            QStringLiteral("call-1"),
                            QStringLiteral("the turn was stopped"));
    const auto settled = rig.sink.all<sak::ai::AiQuestionSettledEvent>();
    QCOMPARE(settled.size(), 1);
    QCOMPARE(settled.first().user_input_id, question);
    QVERIFY(rig.onlyWithdrawals());
    const qsizetype events = rig.sink.events.size();
    QTRY_VERIFY(rig.recordClosed());
    const std::optional<FlowRun> run = rig.record();
    QVERIFY(run.has_value());
    QVERIFY2(run->stop_reason.contains(QStringLiteral("the turn was stopped")),
             qPrintable(run->stop_reason));
    QTest::qWait(kQuietMs);
    QVERIFY(rig.sink.results.isEmpty());
    QCOMPARE(rig.sink.events.size(), events);
    const auto late = rig.runs->answerQuestion(text(kChat), answered(question, {}));
    QVERIFY(!late.has_value());
    QCOMPARE(late.error().code, FlowChatRefusalCode::UnknownQuestion);
}

// After an abandon nobody watches the run: an always-run read and an always-run download the
// engine allows run, unasked, each with its row in the run record, and the download (a change of
// the PC) in the change log; no card is opened anywhere.
void FlowChatRunsTests::afterAnAbandonAnAlwaysRunStepTheEngineAllowsRunsAndIsRecorded() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kAlwaysFlow, alwaysFlow()));
    const auto started = rig.runs->runFlow(Rig::request(kAlwaysFlow), &rig.sink);
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error().message));
    QTRY_COMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 1);
    rig.runs->callAbandoned(text(kChat),
                            QStringLiteral("call-1"),
                            QStringLiteral("the turn failed"));
    QTRY_VERIFY(rig.recordClosed());
    const std::optional<FlowRun> run = rig.record();
    QVERIFY(run.has_value());
    const FlowRunItem* scan = Rig::recordItem(*run, "scan-always");
    const FlowRunItem* fetch = Rig::recordItem(*run, "fetch-always");
    QVERIFY(scan != nullptr && fetch != nullptr);
    QCOMPARE(scan->status, FlowItemStatus::Done);
    QCOMPARE(fetch->status, FlowItemStatus::Done);
    QVERIFY(rig.startedTools().contains(text(kReadTool)));
    QVERIFY(rig.startedTools().contains(text(kDownloadTool)));
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QCOMPARE(logged->size(), 1);
    QCOMPARE(logged->first().node_id, QStringLiteral("fetch-always"));
    QCOMPARE(logged->first().approval, QString(kFlowAllowedUnasked));
    QVERIFY(rig.asked.isEmpty());
    QVERIFY(rig.sink.results.isEmpty());
}

// After an abandon a mutating always-run step whose verdict needs an approval is skipped with the
// exact reason, recorded in the run record, never run, never asked about, never in the change log.
void FlowChatRunsTests::afterAnAbandonAMutatingStepThatNeedsAnApprovalIsSkipped() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kAlwaysFlow, alwaysFlow()));
    const auto started = rig.runs->runFlow(Rig::request(kAlwaysFlow), &rig.sink);
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error().message));
    QTRY_COMPARE(rig.sink.all<sak::ai::AiQuestionRequestedEvent>().size(), 1);
    rig.runs->callAbandoned(text(kChat),
                            QStringLiteral("call-1"),
                            QStringLiteral("the turn failed"));
    QTRY_VERIFY(rig.recordClosed());
    const std::optional<FlowRun> run = rig.record();
    QVERIFY(run.has_value());
    const FlowRunItem* restart = Rig::recordItem(*run, "restart-always");
    QVERIFY(restart != nullptr);
    QCOMPARE(restart->status, FlowItemStatus::Skipped);
    QCOMPARE(restart->reason, QString(kFlowStoppedBeforeAskReason));
    QVERIFY(!rig.startedTools().contains(text(kMutatingTool)));
    QVERIFY(rig.asked.isEmpty());
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QVERIFY(std::ranges::none_of(*logged, [](const FlowChangeItem& change) {
        return change.node_id == QLatin1String("restart-always");
    }));
}

// What the package guard reads as the request in a chat run is the user's own message.
void FlowChatRunsTests::packageIntentIsTheUsersOwnMessage() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plant(kPackageFlow, packageFlow()));
    QVERIFY(rig.runs->runFlow(Rig::request(kPackageFlow), &rig.sink).has_value());
    QTRY_COMPARE(rig.runner.startedRequests().size(), 1);
    const sak::ai::AiToolRunRequest sent = rig.runner.startedRequests().first();
    QCOMPARE(sent.call.name, text(kPackageTool));
    QCOMPARE(sent.context.user_message, text(kUserWords));
    QTRY_COMPARE(rig.sink.results.size(), 1);
    QCOMPARE(rig.sink.results.first().state, FlowChatRunState::Finished);
}

QTEST_GUILESS_MAIN(FlowChatRunsTests)
#include "test_flow_chat_runs.moc"
