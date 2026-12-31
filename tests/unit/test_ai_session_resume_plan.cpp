// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_session_resume_plan.cpp
/// @brief A chat reopened after S.A.K. closed mid-round (harness phase H6, D12): the resume plan
/// puts every call without an output in exactly one place (the pre-round, judged again when the
/// chat resumes, or settled with what it settled with, or "may have run"); a call the cursor
/// already answers is in neither; the pre-round and the cursor's outputs never share a call id;
/// an earlier plan survives a second restart; and opening the chat restores it, closes the old
/// card and row with their own text, marks the old gate superseded, records the plan, and runs
/// nothing.

#include "sak/ai/agent/ai_approval_gate_recorder.h"
#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/agent/ai_session_resume.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate_store.h"

#include "../support/ai_session_chat_rig.h"

#include <QDir>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;
using sak::test::ChatRig;

namespace {

const QString kTurn = QStringLiteral("t1");
const QString kCommandArgs = QStringLiteral("{\"command\":\"Restart-Service spooler\"}");

TurnItem callItem(const QString& call_id, const QString& name, const QString& args) {
    TurnItem item;
    item.kind = TurnItemKind::FunctionCall;
    item.call_id = call_id;
    item.name = name;
    item.arguments_json = args;
    item.vendor_id = QStringLiteral("loop");
    item.model_id = QStringLiteral("model-1");
    item.turn_id = kTurn;
    return item;
}

TurnItem outputItem(const QString& call_id) {
    TurnItem item;
    item.kind = TurnItemKind::FunctionOutput;
    item.call_id = call_id;
    item.output = QStringLiteral("ok");
    item.turn_id = kTurn;
    return item;
}

AiHumanGate waitingGate(const QString& gate_id, const QString& name, const QString& args) {
    AiHumanGate gate;
    gate.gate_id = gate_id;
    gate.kind = QString(kAiGateKindToolApproval);
    gate.name = name;
    gate.status = humanGateWaitingStatus();
    gate.metadata.insert(QStringLiteral("raw_args"), args);
    gate.metadata.insert(QStringLiteral("turn_id"), kTurn);
    return gate;
}

/// The round S.A.K. closed in: c1 ran (settled "c1 out"), c2 was running (nothing kept), c3
/// waited for approval a1.
QVector<TurnItem> closedRound() {
    return {callItem(QStringLiteral("c1"), QStringLiteral("read_file"), QStringLiteral("{}")),
            callItem(QStringLiteral("c2"), QStringLiteral("run_powershell"), QStringLiteral("{}")),
            callItem(QStringLiteral("c3"), QStringLiteral("run_powershell"), kCommandArgs)};
}

AiRestoredLog restoredWithSettled() {
    AiRestoredLog restored;
    restored.settled_outputs.insert(QStringLiteral("c1"), QStringLiteral("c1 out"));
    return restored;
}

QStringList ids(const QVector<OpenAIFunctionCall>& calls) {
    QStringList out;
    for (const OpenAIFunctionCall& call : calls) {
        out.append(call.call_id);
    }
    return out;
}

QStringList ids(const QVector<OpenAIFunctionOutput>& outputs) {
    QStringList out;
    for (const OpenAIFunctionOutput& output : outputs) {
        out.append(output.call_id);
    }
    return out;
}

/// No call id in two of: the pre-round, the plan's settled outputs, the cursor's outputs.
bool sharesNoCallId(const AiResumePlan& plan, const AiTurnCursor& cursor) {
    const QStringList all = ids(plan.pre_round) + ids(plan.settled) + ids(cursor.unsent_outputs);
    return QSet<QString>(all.cbegin(), all.cend()).size() == all.size();
}

/// The chat as S.A.K. left it: turn t1 running, c1 settled ("c1 out"), c3's row open and its
/// card a1 waiting, c2 running with nothing kept. Returns its id; empty when it could not be
/// written.
QString writeChatClosedWhileACardWaits(const QString& root) {
    ConversationStore store(root);
    QString error;
    if (!store.startSession(QStringLiteral("Spooler"), &error)) {
        return {};
    }
    AiTranscriptItem row;
    row.item_id = QStringLiteral("row-3");
    row.kind = QString(kAiItemKindToolCall);
    row.status = QString(kAiItemStatusInProgress);
    row.turn_id = kTurn;
    row.tool = QStringLiteral("run_powershell");
    row.args = kCommandArgs;
    AiApprovalRequestedEvent card;
    card.approval_id = QStringLiteral("a1");
    card.item_id = QStringLiteral("row-3");
    card.tool_name = QStringLiteral("run_powershell");
    card.raw_args = kCommandArgs;
    card.turn_id = kTurn;
    const QVector<QJsonObject> records{
        aiItemLogEventRecord(AiTurnStartedEvent{.turn_id = kTurn}),
        aiItemLogEventRecord(AiItemStartedEvent{.item = row}),
        aiItemLogEventRecord(card),
        aiItemLogCursorRecord(
            AiTurnCursor{.previous_response_id = QStringLiteral("resp_1"), .unsent_outputs = {}}),
        aiItemLogCallSettledRecord(
            {.call_id = QStringLiteral("c1"), .output = QStringLiteral("c1 out")}),
    };
    QVector<QJsonObject> turns;
    for (const TurnItem& item : closedRound()) {
        turns.append(item.toJson());
    }
    AiHumanGate gate =
        waitingGate(QStringLiteral("a1"), QStringLiteral("run_powershell"), kCommandArgs);
    const AiHumanGateStore gates(QDir(root).filePath(store.currentSessionId()));
    if (!store.appendItemRecords(records, &error) || !store.appendTurnRecords(turns, &error) ||
        !gates.appendGate(gate, error)) {
        return {};
    }
    return store.currentSessionId();
}

/// A session on @p chat's seams with no naming.
std::unique_ptr<AiAgentSession> plainSession(ChatRig& chat) {
    return std::make_unique<AiAgentSession>(AiAgentSessionDeps{
        .model = &chat.model,
        .composer = &chat.composer,
        .tools = &chat.tools,
        .approvals = &chat.approvals,
        .vault = nullptr,
        .take_turn_settings = [&chat]() -> std::expected<AiTurnSettings, QString> {
            return chat.settings;
        },
        .new_id = {},
        .rename = {},
        .first_message_title = {},
        .flow_listed = {},
        .check_attachments = {},
    });
}

}  // namespace

class TestAiSessionResumePlan : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyUnansweredCallIsPlacedExactlyOnce();
    void aCallTheCursorAlreadyAnswersIsInNeither();
    void aSettledGateNeverResumesItsCall();
    void twinCallsMatchTheirGatesInOrder();
    void aWaitingCallWithRedactedArgumentsIsNotRunAgain();
    void aHistoryNamingOneCallTwiceIsRefused();
    void anEarlierPlanIsKeptOnASecondRestart();
    void openingRestoresThePlanSupersedesTheGateAndRunsNothing();
    void lastFinishedTurnIsKeptInMemoryAndSeededOnOpen();
};

void TestAiSessionResumePlan::everyUnansweredCallIsPlacedExactlyOnce() {
    QVector<TurnItem> items = closedRound();
    items.prepend(outputItem(QStringLiteral("c0")));
    items.prepend(
        callItem(QStringLiteral("c0"), QStringLiteral("read_file"), QStringLiteral("{}")));
    const auto plan = aiPlanResume(
        restoredWithSettled(),
        items,
        {waitingGate(QStringLiteral("a1"), QStringLiteral("run_powershell"), kCommandArgs)});
    QVERIFY2(plan.has_value(), qPrintable(plan ? QString() : plan.error()));
    QCOMPARE(ids(plan->pre_round), QStringList{QStringLiteral("c3")});
    QCOMPARE(plan->pre_round.first().arguments_json, kCommandArgs);
    QCOMPARE(ids(plan->settled), (QStringList{QStringLiteral("c1"), QStringLiteral("c2")}));
    QCOMPARE(plan->settled.at(0).output, QStringLiteral("c1 out"));
    QCOMPARE(plan->settled.at(1).output, QString(kAiResumeMayHaveRun));
    QCOMPARE(plan->superseded_gates, QStringList{QStringLiteral("a1")});
    QVERIFY(sharesNoCallId(*plan, AiTurnCursor{}));
}

void TestAiSessionResumePlan::aCallTheCursorAlreadyAnswersIsInNeither() {
    AiRestoredLog restored = restoredWithSettled();
    restored.session.cursor.unsent_outputs.append(
        {.call_id = QStringLiteral("c3"), .output = QStringLiteral("rejected: the user declined")});
    restored.session.cursor.unsent_outputs.append(
        {.call_id = QStringLiteral("c1"), .output = QStringLiteral("c1 out")});
    const auto plan = aiPlanResume(
        restored,
        closedRound(),
        {waitingGate(QStringLiteral("a1"), QStringLiteral("run_powershell"), kCommandArgs)});
    QVERIFY2(plan.has_value(), qPrintable(plan ? QString() : plan.error()));
    QVERIFY(plan->pre_round.isEmpty());
    QCOMPARE(ids(plan->settled), QStringList{QStringLiteral("c2")});
    QVERIFY(plan->superseded_gates.isEmpty());
    // The pre-round and the cursor's outputs share no call id: the engine's dedupe never has to
    // drop a resumed call in favor of a stale output.
    QVERIFY(sharesNoCallId(*plan, restored.session.cursor));
}

void TestAiSessionResumePlan::aSettledGateNeverResumesItsCall() {
    AiHumanGate approved =
        waitingGate(QStringLiteral("a1"), QStringLiteral("run_powershell"), kCommandArgs);
    approved.status = humanGateApprovedStatus();
    AiHumanGate unknown_status =
        waitingGate(QStringLiteral("a2"), QStringLiteral("run_powershell"), kCommandArgs);
    unknown_status.status = QStringLiteral("someday");
    AiHumanGate other_kind =
        waitingGate(QStringLiteral("a3"), QStringLiteral("run_powershell"), kCommandArgs);
    other_kind.kind = QStringLiteral("workflow_input");
    const auto plan = aiPlanResume(
        restoredWithSettled(),
        closedRound(),
        {waitingGate(QStringLiteral("a1"), QStringLiteral("run_powershell"), kCommandArgs),
         approved,
         unknown_status,
         other_kind});
    QVERIFY2(plan.has_value(), qPrintable(plan ? QString() : plan.error()));
    QVERIFY(plan->pre_round.isEmpty());
    QCOMPARE(ids(plan->settled),
             (QStringList{QStringLiteral("c1"), QStringLiteral("c2"), QStringLiteral("c3")}));
    QCOMPARE(plan->settled.at(2).output, QString(kAiResumeMayHaveRun));
}

void TestAiSessionResumePlan::twinCallsMatchTheirGatesInOrder() {
    const QVector<TurnItem> items{
        callItem(QStringLiteral("c5"), QStringLiteral("run_powershell"), kCommandArgs),
        callItem(QStringLiteral("c6"), QStringLiteral("run_powershell"), kCommandArgs)};
    const auto plan = aiPlanResume(
        AiRestoredLog{},
        items,
        {waitingGate(QStringLiteral("g5"), QStringLiteral("run_powershell"), kCommandArgs),
         waitingGate(QStringLiteral("g6"), QStringLiteral("run_powershell"), kCommandArgs)});
    QVERIFY2(plan.has_value(), qPrintable(plan ? QString() : plan.error()));
    QCOMPARE(ids(plan->pre_round), (QStringList{QStringLiteral("c5"), QStringLiteral("c6")}));
    QCOMPARE(plan->superseded_gates, (QStringList{QStringLiteral("g5"), QStringLiteral("g6")}));
    QVERIFY(plan->settled.isEmpty());
}

void TestAiSessionResumePlan::aWaitingCallWithRedactedArgumentsIsNotRunAgain() {
    const QString redacted = QStringLiteral("{\"command\":\"net user tech password=[redacted]\"}");
    const auto plan = aiPlanResume(
        AiRestoredLog{},
        {callItem(QStringLiteral("c7"), QStringLiteral("run_powershell"), redacted)},
        {waitingGate(QStringLiteral("g7"), QStringLiteral("run_powershell"), redacted)});
    QVERIFY2(plan.has_value(), qPrintable(plan ? QString() : plan.error()));
    QVERIFY(plan->pre_round.isEmpty());
    QCOMPARE(ids(plan->settled), QStringList{QStringLiteral("c7")});
    QCOMPARE(plan->settled.first().output, QString(kAiResumeArgumentsNotKept));
    QCOMPARE(plan->superseded_gates, QStringList{QStringLiteral("g7")});
}

void TestAiSessionResumePlan::aHistoryNamingOneCallTwiceIsRefused() {
    QVector<TurnItem> items = closedRound();
    items.append(callItem(QStringLiteral("c1"), QStringLiteral("read_file"), QStringLiteral("{}")));
    const auto plan = aiPlanResume(AiRestoredLog{}, items, {});
    QVERIFY(!plan.has_value());
    QVERIFY2(plan.error().contains(QStringLiteral("c1")),
             qPrintable(plan ? QString() : plan.error()));
}

void TestAiSessionResumePlan::anEarlierPlanIsKeptOnASecondRestart() {
    // The first opening superseded the gate and recorded the plan; a second restart before the
    // chat was resumed finds the same call pending, never "may have run".
    AiRestoredLog restored;
    restored.resume_pending = QVector<OpenAIFunctionCall>{{.call_id = QStringLiteral("c3"),
                                                           .name = QStringLiteral("run_powershell"),
                                                           .arguments_json = kCommandArgs}};
    QVector<TurnItem> items = closedRound();
    items.append(outputItem(QStringLiteral("c1")));
    items.append(outputItem(QStringLiteral("c2")));
    AiHumanGate superseded =
        waitingGate(QStringLiteral("a1"), QStringLiteral("run_powershell"), kCommandArgs);
    superseded.status = humanGateSkippedStatus();
    const auto plan = aiPlanResume(restored, items, {superseded});
    QVERIFY2(plan.has_value(), qPrintable(plan ? QString() : plan.error()));
    QCOMPARE(ids(plan->pre_round), QStringList{QStringLiteral("c3")});
    QVERIFY(plan->settled.isEmpty());
    QVERIFY(plan->superseded_gates.isEmpty());
}

void TestAiSessionResumePlan::openingRestoresThePlanSupersedesTheGateAndRunsNothing() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = writeChatClosedWhileACardWaits(root.path());
    QVERIFY(!id.isEmpty());

    ChatRig chat(root.path());
    QString error;
    QVERIFY2(chat.store->openSession(id, &error), qPrintable(error));
    auto opening = aiPrepareChatOpening(*chat.store, id);
    QVERIFY2(opening.has_value(), qPrintable(opening ? QString() : opening.error()));
    QCOMPARE(ids(opening->session.pending_calls), QStringList{QStringLiteral("c3")});
    QCOMPARE(ids(opening->session.cursor.unsent_outputs),
             (QStringList{QStringLiteral("c1"), QStringLiteral("c2")}));
    QVERIFY(opening->session.conversation.pendingApprovals().isEmpty());
    const auto old_row = opening->session.conversation.item(QStringLiteral("row-3"));
    QVERIFY(old_row.has_value());
    QCOMPARE(old_row->status, QString(kAiItemStatusInterrupted));
    QCOMPARE(old_row->failure_reason, std::optional<QString>(QString(kAiRestoreClosedApproval)));
    QCOMPARE(opening->gate_records.size(), qsizetype{1});

    // Opened into a live session: nothing runs, the plan and the superseded gate are recorded.
    chat.session = plainSession(chat);
    chat.log = std::make_unique<AiSessionItemLog>(chat.store->sessionSnapshot());
    const auto opened =
        aiOpenChat(std::move(*opening), *chat.session, *chat.log, *chat.store->sessionSnapshot());
    QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error()));
    QCOMPARE(ids(chat.session->pendingResumeCalls()), QStringList{QStringLiteral("c3")});
    QTest::qWait(0);
    QVERIFY(chat.model.requests.isEmpty());
    QVERIFY(chat.tools.rounds.isEmpty());

    // A second restart before resuming: the same call waits, nothing is planned twice.
    auto again = aiPrepareChatOpening(*chat.store, id);
    QVERIFY2(again.has_value(), qPrintable(again ? QString() : again.error()));
    QCOMPARE(ids(again->session.pending_calls), QStringList{QStringLiteral("c3")});
    QCOMPARE(ids(again->session.cursor.unsent_outputs),
             (QStringList{QStringLiteral("c1"), QStringLiteral("c2")}));
    QVERIFY(again->log_records.isEmpty());
    QVERIFY(again->gate_records.isEmpty());
    QVERIFY(again->turn_records.isEmpty());
}

// The item log's lastFinishedTurn (what H4's context rows record as after_turn) is kept in memory
// and always equals the last of aiFinishedTurns: "" for a new chat, set by each finished turn, not
// moved by a turn still running, seeded when a chat is opened again (a turn S.A.K. closed is not
// finished), and seeded with the cut when a fork is opened.
void TestAiSessionResumePlan::lastFinishedTurnIsKeptInMemoryAndSeededOnOpen() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString id;
    QStringList finished_before;
    {
        ChatRig chat(root.path());
        QVERIFY2(chat.started, qPrintable(chat.start_error));
        chat.open();
        QCOMPARE(chat.log->lastFinishedTurn(), QString());
        chat.model.script(sak::test::textAnswer(QStringLiteral("resp_1"), QStringLiteral("one")));
        QVERIFY(chat.turn(QStringLiteral("first")));
        chat.model.script(sak::test::textAnswer(QStringLiteral("resp_2"), QStringLiteral("two")));
        QVERIFY(chat.turn(QStringLiteral("second")));
        id = chat.sessionId();
        const auto finished = aiFinishedTurns(*chat.store, id);
        QVERIFY2(finished.has_value(), qPrintable(finished ? QString() : finished.error()));
        QCOMPARE(finished->size(), qsizetype{2});
        finished_before = *finished;
        QCOMPARE(chat.log->lastFinishedTurn(), finished->last());

        auto held = sak::test::textAnswer(QStringLiteral("resp_3"), QStringLiteral("never"));
        held.held = true;
        chat.model.script(held);
        QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l9"),
                                           .text = QStringLiteral("third"),
                                           .pre_round = {},
                                           .display_text = {},
                                           .attachment_ids = {}}));
        QTRY_VERIFY(chat.model.running);
        QCOMPARE(chat.log->lastFinishedTurn(), finished->last());  // running is not finished
        chat.log->detach();                                        // S.A.K. closes here
    }

    ChatRig chat(root.path());
    QString error;
    QVERIFY2(chat.store->openSession(id, &error), qPrintable(error));
    auto opening = aiPrepareChatOpening(*chat.store, id);
    QVERIFY2(opening.has_value(), qPrintable(opening ? QString() : opening.error()));
    // The third turn, running when S.A.K. closed, is finished (canceled) once the opening logs its
    // closing: the seed is that turn.
    const QString seeded = opening->last_finished_turn;
    QVERIFY(!seeded.isEmpty());
    QVERIFY(!finished_before.contains(seeded));
    chat.session = plainSession(chat);
    chat.log = std::make_unique<AiSessionItemLog>(chat.store->sessionSnapshot());
    const auto opened =
        aiOpenChat(std::move(*opening), *chat.session, *chat.log, *chat.store->sessionSnapshot());
    QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error()));
    QCOMPARE(chat.log->lastFinishedTurn(), seeded);
    const auto after = aiFinishedTurns(*chat.store, id);
    QVERIFY2(after.has_value(), qPrintable(after ? QString() : after.error()));
    QCOMPARE(after->size(), qsizetype{3});
    QCOMPARE(after->mid(0, 2), finished_before);
    QCOMPARE(after->last(), seeded);  // the contract: equal to the last of aiFinishedTurns

    const auto forked = aiForkSession(*chat.store, id, finished_before.first());
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    const auto fork_opening = aiPrepareChatOpening(*chat.store, forked->session_id);
    QVERIFY2(fork_opening.has_value(), qPrintable(fork_opening ? QString() : fork_opening.error()));
    QCOMPARE(fork_opening->last_finished_turn, finished_before.first());
}

QTEST_GUILESS_MAIN(TestAiSessionResumePlan)
#include "test_ai_session_resume_plan.moc"
