// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_session_resume.cpp
/// @brief Approval resume through the turn engine (harness phase H6, D12), with the product tool
/// scheduler and approval service on a scripted runner: a call waiting for an approval when
/// S.A.K. closed is judged again by AiPermissionEngine when the chat resumes, under the mode of
/// that moment (refused in Chat and Research, a new card with a new id in Assisted, a native-only
/// question when it is high-stakes), never replayed from what was stored; the old approval id is
/// dead; a call that ran before the close gets its real output and never runs again; Stop in a
/// resume-only turn ends it once with each call settled once; nothing runs when the chat opens.
///
/// Built after lane H4's pre-request host round (AiTurnStart.pre_round) lands.

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_approval_gate_recorder.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_resume.h"
#include "sak/ai/agent/ai_tool_scheduler.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_turn_history.h"

#include "../support/ai_turn_engine_fakes.h"

#include <QDir>
#include <QHash>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;
using sak::test::callsAnswer;
using sak::test::FakeModelRequester;
using sak::test::FakeRequestComposer;
using sak::test::textAnswer;

namespace {

constexpr int kWaitMs = 5000;
const QString kShellTool = QStringLiteral("run_powershell");
const QString kReadTool = QStringLiteral("read_file");

/// A runner that runs nothing: each tool is prepared as scripted (shell-class, read-class or
/// catastrophic) and settles with "ran <call id>" at once, unless runs are held.
class ResumeRunner final : public IAiToolRunner {
public:
    QSet<QString> catastrophic_tools;
    bool hold{false};

    [[nodiscard]] AiToolPreparation prepare(const OpenAIFunctionCall& call,
                                            const AiToolCallContext& /*context*/) const override {
        AiToolPreparation preparation;
        const bool shell = call.name != kReadTool;
        preparation.mutating = shell;
        preparation.parallel_read = !shell;
        preparation.query.tool_name = call.name;
        preparation.query.tool_class = shell ? AiToolClass::Shell : AiToolClass::Read;
        preparation.query.policy_decision.allowed = true;
        preparation.query.policy_decision.risky_change = shell;
        preparation.query.policy_decision.catastrophic_change =
            catastrophic_tools.contains(call.name);
        preparation.subject.kind = QStringLiteral("command");
        preparation.subject.command = call.arguments_json;
        return preparation;
    }
    bool cancel(const QString& call_id, const QString& reason) override {
        if (!m_held.contains(call_id)) {
            return false;
        }
        AiToolRunRequest request = m_held.take(call_id);
        settle(aiToolRefusedSettlement(request, reason));
        return true;
    }
    qsizetype cancelAll(const QString& reason) override {
        qsizetype stopped = 0;
        for (const QString& call_id : m_held.keys()) {
            stopped += cancel(call_id, reason) ? 1 : 0;
        }
        return stopped;
    }

    QStringList started;

protected:
    void start(const AiToolRunRequest& request) override {
        started.append(request.call.call_id);
        if (hold) {
            m_held.insert(request.call.call_id, request);
            return;
        }
        AiToolSettlement settlement;
        settlement.call = request.call;
        settlement.item_id = request.item_id;
        settlement.turn_id = request.turn_id;
        settlement.kind = AiToolSettlementKind::Output;
        settlement.output = {.call_id = request.call.call_id,
                             .output = QStringLiteral("ran ") + request.call.call_id};
        settlement.started = true;
        settle(settlement);
    }

private:
    QHash<QString, AiToolRunRequest> m_held;
};

/// The host's native dialog: records what it was asked.
class NativePresenter final : public IAiNativeConfirmPresenter {
public:
    void present(const AiNativeConfirmRequest& request) override { presented.append(request); }
    void withdraw(const QString& approval_id) override { withdrawn.append(approval_id); }
    QList<AiNativeConfirmRequest> presented;
    QStringList withdrawn;
};

/// One S.A.K. process: the chat's store, the services, the scheduler, the session, its logs.
class Process {
public:
    Process(const QString& root, AiAccessMode mode)
        : store(std::make_shared<ConversationStore>(root))
        , approvals(std::make_unique<AiApprovalService>([this]() {
            return AiApprovalContext{.mode = m_mode,
                                     .unattended_confirmed = false,
                                     .lease_manager_available = true};
        }))
        , m_mode(mode) {
        approvals->setNativePresenter(&presenter);
        approvals->setIdGenerator(
            [this]() { return QStringLiteral("p%1-a%2").arg(m_tag).arg(++m_ids); });
    }
    ~Process() { close(); }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    Process(Process&&) = delete;
    Process& operator=(Process&&) = delete;

    void makeSession(const QString& tag) {
        m_tag = tag;
        scheduler = std::make_unique<AiToolScheduler>(AiToolSchedulerDeps{
            .runner = &runner,
            .approvals = approvals.get(),
            .context_for =
                [this](const AiToolRoundInput&) {
                    return AiToolCallContext{.session_id = store->currentSessionId(),
                                             .session_store = store->sessionSnapshot(),
                                             .artifacts = {},
                                             .access_mode = m_mode,
                                             .cancel_token = {},
                                             .user_message = {},
                                             .lease_id = {},
                                             .report = {},
                                             .model_vendor_id = {},
                                             .model = {},
                                             .chat_spend = {}};
                },
            .new_id = [this]() { return QStringLiteral("%1-row%2").arg(m_tag).arg(++m_ids); },
            .emit_event = [this](const AiAgentEvent& event) { session->emitStageEvent(event); },
        });
        session = std::make_unique<AiAgentSession>(AiAgentSessionDeps{
            .model = &model,
            .composer = &composer,
            .tools = scheduler.get(),
            .approvals = approvals.get(),
            .vault = nullptr,
            .take_turn_settings = [this]() -> std::expected<AiTurnSettings, QString> {
                if (!settings_refusal.isEmpty()) {
                    return std::unexpected(settings_refusal);
                }
                return AiTurnSettings{.selection =
                                          ModelSelectionValue{.vendor_id = QStringLiteral("loop"),
                                                              .model_id = QStringLiteral("model-1"),
                                                              .effort = {}},
                                      .mode = m_mode};
            },
            .new_id = [this]() { return QStringLiteral("%1-id%2").arg(m_tag).arg(++m_ids); },
            .rename = {},
            .first_message_title = {},
            .flow_listed = {},
            .check_attachments = {},
        });
        session->setEventSink([this](const AiAgentEvent& event) { events.append(event); });
        log = std::make_unique<AiSessionItemLog>(store->sessionSnapshot());
        runner.addSettlementObserver(log.get());
        recorder = std::make_unique<AiApprovalGateRecorder>(
            *approvals, QDir(store->rootDirectory()).filePath(store->currentSessionId()));
    }

    /// S.A.K. closes: nothing more reaches the logs (the host detaches them before teardown).
    void close() {
        if (recorder) {
            recorder->detach();
        }
        if (log) {
            runner.removeSettlementObserver(log.get());
            log->detach();
        }
        session.reset();
        scheduler.reset();
        recorder.reset();
        log.reset();
    }

    void setMode(AiAccessMode mode) { m_mode = mode; }

    std::shared_ptr<ConversationStore> store;
    FakeModelRequester model;
    FakeRequestComposer composer;
    ResumeRunner runner;
    NativePresenter presenter;
    std::unique_ptr<AiApprovalService> approvals;
    std::unique_ptr<AiToolScheduler> scheduler;
    std::unique_ptr<AiAgentSession> session;
    std::unique_ptr<AiSessionItemLog> log;
    std::unique_ptr<AiApprovalGateRecorder> recorder;
    QList<AiAgentEvent> events;
    QString settings_refusal;

private:
    AiAccessMode m_mode;
    QString m_tag{QStringLiteral("p")};
    int m_ids{0};
};

template <typename Event>
QList<Event> eventsOf(const QList<AiAgentEvent>& events) {
    QList<Event> out;
    for (const AiAgentEvent& event : events) {
        if (const auto* typed = std::get_if<Event>(&event)) {
            out.append(*typed);
        }
    }
    return out;
}

/// The first process: in Assisted, the model asks for c1 (a read, runs) and c3 (a command, asks);
/// S.A.K. closes while c3's card waits. Returns the chat's id and c3's old approval id.
struct ClosedChat {
    QString id;
    QString old_approval;
    QString old_row;
};

ClosedChat closeWhileACardWaits(const QString& root, const QString& c3_tool = kShellTool) {
    Process first(root, AiAccessMode::AssistedFullAccess);
    QString error;
    if (!first.store->startSession(QStringLiteral("Spooler"), &error)) {
        return {};
    }
    first.runner.catastrophic_tools.insert(QStringLiteral("format_volume"));
    first.makeSession(QStringLiteral("p1"));
    first.log->attach(*first.session);
    auto answer = callsAnswer(QStringLiteral("resp_1"),
                              {{kReadTool, QStringLiteral("c1")}, {c3_tool, QStringLiteral("c3")}});
    first.model.script(answer);
    (void)first.session->sendMessage({.local_id = QStringLiteral("l1"),
                                      .text = QStringLiteral("fix the spooler"),
                                      .pre_round = {},
                                      .display_text = {},
                                      .attachment_ids = {}});
    if (!QTest::qWaitFor([&first]() { return first.approvals->pendingCount() == 1; }, kWaitMs)) {
        return {};
    }
    // What the request composer records (H4's records turns.jsonl; the fake does not).
    const QString turn = first.session->conversation().runningTurnId().value_or(QString());
    QVector<QJsonObject> turns;
    for (const auto& call : answer.result->function_calls) {
        TurnItem item;
        item.kind = TurnItemKind::FunctionCall;
        item.call_id = call.call_id;
        item.name = call.name;
        item.arguments_json = call.arguments_json;
        item.vendor_id = QStringLiteral("loop");
        item.model_id = QStringLiteral("model-1");
        item.turn_id = turn;
        turns.append(item.toJson());
    }
    (void)first.store->appendTurnRecords(turns, &error);
    const auto requested = eventsOf<AiApprovalRequestedEvent>(first.events);
    ClosedChat closed{.id = first.store->currentSessionId(),
                      .old_approval = requested.isEmpty() ? QString()
                                                          : requested.last().approval_id,
                      .old_row = requested.isEmpty() ? QString() : requested.last().item_id};
    first.close();
    return closed;
}

/// A second process opens @p closed in @p mode.
std::unique_ptr<Process> reopen(const QString& root, const ClosedChat& closed, AiAccessMode mode) {
    auto second = std::make_unique<Process>(root, mode);
    QString error;
    if (!second->store->openSession(closed.id, &error)) {
        return nullptr;
    }
    second->runner.catastrophic_tools.insert(QStringLiteral("format_volume"));
    second->makeSession(QStringLiteral("p2"));
    auto opening = aiPrepareChatOpening(*second->store, closed.id);
    if (!opening) {
        return nullptr;
    }
    if (!aiOpenChat(std::move(*opening),
                    *second->session,
                    *second->log,
                    *second->store->sessionSnapshot())) {
        return nullptr;
    }
    return second;
}

QString outputFor(const QList<AiRoundInput>& rounds, const QString& call_id) {
    for (const AiRoundInput& round : rounds) {
        for (const OpenAIFunctionOutput& output : round.outputs) {
            if (output.call_id == call_id) {
                return output.output;
            }
        }
    }
    return {};
}

int outputCount(const QList<AiRoundInput>& rounds, const QString& call_id) {
    int count = 0;
    for (const AiRoundInput& round : rounds) {
        for (const OpenAIFunctionOutput& output : round.outputs) {
            count += output.call_id == call_id ? 1 : 0;
        }
    }
    return count;
}

}  // namespace

class TestAiSessionResume : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void nothingRunsWhenTheChatOpens();
    void aResumedApprovalIsJudgedAgainUnderTheModeOfNow();
    void aResumedCallShowsANewRowAndANewCard();
    void aHighStakesResumedCallIsAskedNativelyOnly();
    void aCallThatRanBeforeTheCloseGetsItsRealOutputAndNeverRunsAgain();
    void stopInAResumeOnlyTurnEndsItOnceAndSettlesEachCallOnce();
    void resumeIsRefusedWhileATurnRunsOrNothingWaits();
    void refusedSettingsLeaveTheCallsPending();
    void aHandedBackResumeWaitsAgainAndARestartPlansItAgain();
};

void TestAiSessionResume::nothingRunsWhenTheChatOpens() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    QVERIFY(!closed.old_approval.isEmpty());
    auto second = reopen(root.path(), closed, AiAccessMode::AssistedFullAccess);
    QVERIFY(second != nullptr);
    QTest::qWait(50);
    QVERIFY(second->runner.started.isEmpty());
    QVERIFY(second->model.requests.isEmpty());
    QCOMPARE(second->approvals->pendingCount(), qsizetype{0});
    QCOMPARE(second->session->pendingResumeCalls().size(), qsizetype{1});
}

void TestAiSessionResume::aResumedApprovalIsJudgedAgainUnderTheModeOfNow() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    // Reopened in Chat and Research: a command is refused by the mode, whatever was asked before.
    auto second = reopen(root.path(), closed, AiAccessMode::ChatAndResearch);
    QVERIFY(second != nullptr);
    second->model.script(
        textAnswer(QStringLiteral("resp_2"), QStringLiteral("I could not run it.")));
    QSignalSpy finished(second->session.get(), &AiAgentSession::turnFinished);
    QVERIFY(second->session->sendMessage({.local_id = QStringLiteral("l2"),
                                          .text = QStringLiteral("go on"),
                                          .pre_round = {},
                                          .display_text = {},
                                          .attachment_ids = {}}));
    QVERIFY(finished.wait(kWaitMs));
    QVERIFY(!second->runner.started.contains(QStringLiteral("c3")));
    QVERIFY(second->presenter.presented.isEmpty());
    const QString c3_output = outputFor(second->composer.rounds, QStringLiteral("c3"));
    // The mode's own refusal, judged now: never the old card's answer.
    QVERIFY2(c3_output.contains(QStringLiteral("Local execution disabled")), qPrintable(c3_output));
    // The old card's id is dead in the new process.
    const auto old = second->approvals->decide(closed.old_approval,
                                               QString(kAiApprovalChoiceAllowOnce),
                                               QString());
    QVERIFY(!old.has_value());
    QCOMPARE(old.error(), AiApprovalError::UnknownApproval);
    QCOMPARE(second->session->refusedEvents(), qsizetype{0});
}

void TestAiSessionResume::aResumedCallShowsANewRowAndANewCard() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    auto second = reopen(root.path(), closed, AiAccessMode::AssistedFullAccess);
    QVERIFY(second != nullptr);
    const auto resumed = second->session->resume();
    QVERIFY2(resumed.has_value(), qPrintable(resumed ? QString() : resumed.error()));
    QTRY_COMPARE_WITH_TIMEOUT(second->approvals->pendingCount(), qsizetype{1}, kWaitMs);
    const auto cards = eventsOf<AiApprovalRequestedEvent>(second->events);
    QCOMPARE(cards.size(), qsizetype{1});
    QVERIFY(cards.first().approval_id != closed.old_approval);
    QVERIFY(cards.first().item_id != closed.old_row);
    QVERIFY(second->runner.started.isEmpty());  // it waits for the new card's answer
    // The old card and row stay as they were closed.
    const auto old_row = second->session->conversation().item(closed.old_row);
    QVERIFY(old_row.has_value());
    QCOMPARE(old_row->failure_reason, std::optional<QString>(QString(kAiRestoreClosedApproval)));
    // A resume turn has no message of its own: nothing is admitted, no user row is shown.
    QVERIFY(eventsOf<AiMessageAdmittedEvent>(second->events).isEmpty());
    second->session->stop();
    QCOMPARE(second->session->refusedEvents(), qsizetype{0});
}

void TestAiSessionResume::aHighStakesResumedCallIsAskedNativelyOnly() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path(), QStringLiteral("format_volume"));
    auto second = reopen(root.path(), closed, AiAccessMode::AssistedFullAccess);
    QVERIFY(second != nullptr);
    QVERIFY(second->session->resume().has_value());
    QTRY_COMPARE_WITH_TIMEOUT(second->presenter.presented.size(), qsizetype{1}, kWaitMs);
    const QString id = second->presenter.presented.first().approval_id;
    QVERIFY(id != closed.old_approval);
    const auto web = second->session->decideApproval(id, QString(kAiApprovalChoiceAllowOnce), {});
    QVERIFY(!web.has_value());
    QVERIFY(second->runner.started.isEmpty());
    second->session->stop();
}

void TestAiSessionResume::aCallThatRanBeforeTheCloseGetsItsRealOutputAndNeverRunsAgain() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    auto second = reopen(root.path(), closed, AiAccessMode::ChatAndResearch);
    QVERIFY(second != nullptr);
    second->model.script(textAnswer(QStringLiteral("resp_2"), QStringLiteral("Done.")));
    QSignalSpy finished(second->session.get(), &AiAgentSession::turnFinished);
    QVERIFY(second->session->sendMessage({.local_id = QStringLiteral("l2"),
                                          .text = QStringLiteral("go on"),
                                          .pre_round = {},
                                          .display_text = {},
                                          .attachment_ids = {}}));
    QVERIFY(finished.wait(kWaitMs));
    QCOMPARE(outputFor(second->composer.rounds, QStringLiteral("c1")), QStringLiteral("ran c1"));
    QCOMPARE(outputCount(second->composer.rounds, QStringLiteral("c1")), 1);
    QVERIFY(!second->runner.started.contains(QStringLiteral("c1")));
}

void TestAiSessionResume::stopInAResumeOnlyTurnEndsItOnceAndSettlesEachCallOnce() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    auto second = reopen(root.path(), closed, AiAccessMode::AssistedFullAccess);
    QVERIFY(second != nullptr);
    const auto resumed = second->session->resume();
    QVERIFY(resumed.has_value());
    QTRY_COMPARE_WITH_TIMEOUT(second->approvals->pendingCount(), qsizetype{1}, kWaitMs);
    QSignalSpy finished(second->session.get(), &AiAgentSession::turnFinished);
    second->session->stop();
    QVERIFY(finished.count() == 1 || finished.wait(kWaitMs));
    QTest::qWait(50);
    QCOMPARE(finished.count(), 1);
    const auto completed = eventsOf<AiTurnCompletedEvent>(second->events);
    const auto mine = std::ranges::count_if(completed, [&resumed](const AiTurnCompletedEvent& e) {
        return e.turn_id == resumed->turn_id;
    });
    QCOMPARE(mine, 1);
    const auto carried = std::ranges::count_if(second->session->cursor().unsent_outputs,
                                               [](const OpenAIFunctionOutput& output) {
                                                   return output.call_id == QStringLiteral("c3");
                                               });
    QCOMPARE(carried, 1);
    QVERIFY(second->runner.started.isEmpty());
    QVERIFY(eventsOf<AiMessageAdmittedEvent>(second->events).isEmpty());
    QCOMPARE(second->session->refusedEvents(), qsizetype{0});
}

void TestAiSessionResume::resumeIsRefusedWhileATurnRunsOrNothingWaits() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    auto second = reopen(root.path(), closed, AiAccessMode::AssistedFullAccess);
    QVERIFY(second != nullptr);
    QVERIFY(second->session->resume().has_value());
    const auto again = second->session->resume();
    QVERIFY(!again.has_value());
    QCOMPARE(again.error(), QStringLiteral("Wait for the current turn to finish, then resume."));
    // Stop once the call's card waits: the call then settles (canceled). A Stop before the tool
    // stage starts hands the call back instead, and it would wait again (H4's rule).
    QTRY_COMPARE_WITH_TIMEOUT(second->approvals->pendingCount(), qsizetype{1}, kWaitMs);
    second->session->stop();
    QTRY_VERIFY_WITH_TIMEOUT(!second->session->isRunning(), kWaitMs);
    const auto nothing = second->session->resume();
    QVERIFY(!nothing.has_value());
    QCOMPARE(nothing.error(), QStringLiteral("Nothing in this chat is waiting to resume."));
}

void TestAiSessionResume::refusedSettingsLeaveTheCallsPending() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    auto second = reopen(root.path(), closed, AiAccessMode::AssistedFullAccess);
    QVERIFY(second != nullptr);
    second->settings_refusal = QStringLiteral("No model is chosen.");
    const auto refused = second->session->resume();
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(), QStringLiteral("No model is chosen."));
    QCOMPARE(second->session->pendingResumeCalls().size(), qsizetype{1});
    QVERIFY(second->runner.started.isEmpty());
}

void TestAiSessionResume::aHandedBackResumeWaitsAgainAndARestartPlansItAgain() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ClosedChat closed = closeWhileACardWaits(root.path());
    {
        auto second = reopen(root.path(), closed, AiAccessMode::AssistedFullAccess);
        QVERIFY(second != nullptr);
        QSignalSpy finished(second->session.get(), &AiAgentSession::turnFinished);
        // Stop before the turn's pre-round starts: the loop hands the call back unrun.
        QVERIFY(second->session->resume().has_value());
        second->session->stop();
        QVERIFY(finished.count() == 1 || finished.wait(kWaitMs));
        QCOMPARE(second->session->pendingResumeCalls().size(), qsizetype{1});
        QCOMPARE(second->session->pendingResumeCalls().first().call_id, QStringLiteral("c3"));
        QVERIFY(second->runner.started.isEmpty());
        QCOMPARE(second->approvals->pendingCount(), qsizetype{0});
        QCOMPARE(second->session->refusedEvents(), qsizetype{0});
        second->close();
    }
    // A restart after the hand-back plans the call again, never as taken.
    ConversationStore store(root.path());
    auto opening = aiPrepareChatOpening(store, closed.id);
    QVERIFY2(opening.has_value(), qPrintable(opening ? QString() : opening.error()));
    QCOMPARE(opening->session.pending_calls.size(), qsizetype{1});
    QCOMPARE(opening->session.pending_calls.first().call_id, QStringLiteral("c3"));
}

QTEST_GUILESS_MAIN(TestAiSessionResume)
#include "test_ai_session_resume.moc"
