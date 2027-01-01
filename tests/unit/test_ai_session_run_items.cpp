// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_session_run_items.cpp
/// @brief Workflow runs and sub-agents as chat items (AiSessionRunItems through the chat's
/// AiSessionToolRunner and the app's AiChatRunRoutes), under the turn engine's real scheduler and
/// approval service, in front of H3's contract fake: a delegate_subagent call is a subagent item
/// that starts with the call, follows its progress notes and completes once with its result when
/// the call settles, Stop included; a workflow run's events reach the chat only for a call it has
/// open, its workflow item, checklist, notices and question cards are folded, a card's answer
/// goes back to the run once, a run may close its own card but never answer one, foreign kinds and
/// unknown chats are refused and counted, and a workflow item the run left open closes when its
/// call is stopped. Every event is folded as it comes.

#include "sak/ai/agent/ai_chat_run_routes.h"
#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/agent/ai_session_tool_runner.h"
#include "sak/ai/agent/ai_tool_scheduler.h"
#include "sak/ai/ai_subagent_runner.h"

#include "../support/ai_fake_tool_runner.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

#include <memory>
#include <optional>

using namespace sak::ai;
using sak::test::AiFakeToolRunner;

namespace {

constexpr int kWaitMs = 5000;
const QString kChat = QStringLiteral("chat-1");

QString subagentResultJson(AiSubagentStatus status, const QString& summary) {
    AiSubagentResult result;
    result.status = status;
    result.summary = summary;
    result.usage.input_tokens = 120;
    result.usage.output_tokens = 30;
    QJsonObject out = result.toJson();
    out.insert(QStringLiteral("success"), status == AiSubagentStatus::Complete);
    return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

AiTranscriptItem workflowItem(const QString& id, const QString& status) {
    AiTranscriptItem item;
    item.item_id = id;
    item.kind = QString(kAiItemKindWorkflow);
    item.status = status;
    item.workflow_run_id = QStringLiteral("run-1");
    return item;
}

AiQuestionRequestedEvent runQuestion(const QString& id, const QString& item_id) {
    return AiQuestionRequestedEvent{
        .user_input_id = id,
        .item_id = item_id,
        .questions = {AiQuestion{
            .id = QStringLiteral("target"),
            .header = QStringLiteral("Account"),
            .question = QStringLiteral("Which account should be cleaned?"),
            .selection = AiQuestionSelection{.mode = QString(kAiQuestionSelectionSingle),
                                             .min_selections = {},
                                             .max_selections = {}},
            .options = {AiQuestionOption{.label = QStringLiteral("Alice"), .description = {}},
                        AiQuestionOption{.label = QStringLiteral("Bob"), .description = {}}}}},
        .is_replayed = {},
    };
}

QList<AiQuestionAnswer> chooseBob() {
    return {AiQuestionAnswer{.question_id = QStringLiteral("target"),
                             .selected_label = QStringLiteral("Bob"),
                             .selected_labels = {},
                             .free_text = {}}};
}

}  // namespace

class TestAiSessionRunItems : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void aSubagentCall_isOneItemThatCompletesWithItsResult();
    void aStoppedSubagent_stillCompletesItsItem();
    void aRunsEvents_areFoldedForItsOpenCall();
    void aRunsCard_isAnsweredBackOnce();
    void aRunMayCloseItsCardButNeverAnswerIt();
    void foreignKindsUnknownCallsAndUnknownChats_areRefused();
    void aWorkflowItemLeftOpen_closesWhenItsCallIsStopped();
    void aRunWaitingForTheModel_keepsItsItemOpen();

private:
    void runCall(const QString& call_id, const QString& tool, const QString& arguments = {});
    [[nodiscard]] qsizetype count(const QString& type) const;
    [[nodiscard]] std::optional<AiTranscriptItem> lastOfKind(const QString& kind,
                                                             const QString& type) const;

    std::unique_ptr<AiFakeToolRunner> m_inner;
    std::unique_ptr<AiSessionToolRunner> m_runner;
    std::unique_ptr<AiApprovalService> m_approvals;
    std::unique_ptr<AiToolScheduler> m_scheduler;
    std::unique_ptr<AiChatRunRoutes> m_routes;
    AiConversation m_folded;
    QList<AiAgentEvent> m_events;
    QList<std::pair<QString, AiQuestionSettledEvent>> m_answers;
    std::optional<AiToolRoundResult> m_result;
    int m_next_id{0};
};

void TestAiSessionRunItems::init() {
    m_folded = AiConversation{};
    m_events.clear();
    m_answers.clear();
    m_result.reset();
    m_next_id = 0;
    m_inner = std::make_unique<AiFakeToolRunner>();
    m_inner->setHoldRuns(true);
    m_runner = std::make_unique<AiSessionToolRunner>(AiSessionToolRunnerDeps{
        .inner = m_inner.get(),
        .new_id = [this]() { return QStringLiteral("id%1").arg(++m_next_id); },
        .question_clock = {},
        .recall = {}});
    const auto fold = [this](const AiAgentEvent& event) {
        QVERIFY2(m_folded.apply(event).has_value(), qPrintable(aiAgentEventType(event)));
        m_events.append(event);
    };
    m_runner->setEventSink(fold);
    m_approvals = std::make_unique<AiApprovalService>([]() {
        return AiApprovalContext{.mode = AiAccessMode::UnattendedFullAccess,
                                 .unattended_confirmed = true,
                                 .lease_manager_available = true};
    });
    m_scheduler = std::make_unique<AiToolScheduler>(AiToolSchedulerDeps{
        .runner = m_runner.get(),
        .approvals = m_approvals.get(),
        .context_for = [](const AiToolRoundInput&) { return AiToolCallContext{}; },
        .new_id = [this]() { return QStringLiteral("row%1").arg(++m_next_id); },
        .emit_event = fold});
    m_routes = std::make_unique<AiChatRunRoutes>(
        [this](const QString& chat_id,
               const AiQuestionSettledEvent& settled) -> std::expected<void, QString> {
            m_answers.append({chat_id, settled});
            return {};
        });
    QVERIFY(m_routes->attach(kChat, m_runner.get()));
}

void TestAiSessionRunItems::cleanup() {
    QCOMPARE(m_runner->contractViolations(), qsizetype{0});
    m_routes.reset();
    m_scheduler.reset();
    m_approvals.reset();
    m_runner.reset();
    m_inner.reset();
}

void TestAiSessionRunItems::runCall(const QString& call_id,
                                    const QString& tool,
                                    const QString& arguments) {
    AiToolRoundInput round;
    round.turn_id = QStringLiteral("t1");
    round.mode = AiAccessMode::UnattendedFullAccess;
    round.calls = {{call_id, tool, arguments.isEmpty() ? QStringLiteral("{}") : arguments}};
    m_result.reset();
    m_scheduler->run(
        round, [](AiToolPhase) {}, [this](const AiToolRoundResult& result) { m_result = result; });
}

qsizetype TestAiSessionRunItems::count(const QString& type) const {
    qsizetype found = 0;
    for (const AiAgentEvent& event : m_events) {
        found += aiAgentEventType(event) == type ? 1 : 0;
    }
    return found;
}

std::optional<AiTranscriptItem> TestAiSessionRunItems::lastOfKind(const QString& kind,
                                                                  const QString& type) const {
    std::optional<AiTranscriptItem> found;
    for (const AiAgentEvent& event : m_events) {
        if (aiAgentEventType(event) != type) {
            continue;
        }
        const AiTranscriptItem* item = nullptr;
        if (const auto* started = std::get_if<AiItemStartedEvent>(&event)) {
            item = &started->item;
        } else if (const auto* updated = std::get_if<AiItemUpdatedEvent>(&event)) {
            item = &updated->item;
        } else if (const auto* completed = std::get_if<AiItemCompletedEvent>(&event)) {
            item = &completed->item;
        }
        if (item != nullptr && item->kind == kind) {
            found = *item;
        }
    }
    return found;
}

// ======================================================================
// Sub-agents
// ======================================================================

void TestAiSessionRunItems::aSubagentCall_isOneItemThatCompletesWithItsResult() {
    m_inner->scriptTool(
        QString(kAiDelegateSubagentToolName),
        AiFakeToolRunner::Script{.output = subagentResultJson(AiSubagentStatus::Complete,
                                                              QStringLiteral("Disk C: is healthy")),
                                 .visible_output = {},
                                 .failure_reason = {}});
    runCall(QStringLiteral("c1"),
            QString(kAiDelegateSubagentToolName),
            QStringLiteral("{\"objective\":\"Check disk health\"}"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    const auto started = lastOfKind(QString(kAiItemKindSubagent), QStringLiteral("itemStarted"));
    QVERIFY(started.has_value());
    QCOMPARE(started->objective, std::optional<QString>(QStringLiteral("Check disk health")));
    QCOMPARE(started->subagent_id, std::optional<QString>(QStringLiteral("c1")));
    QCOMPARE(started->depth, std::optional<qint64>(1));
    QVERIFY(m_inner->emitNote(QStringLiteral("c1"), QStringLiteral("sak_session_search done")));
    QTRY_VERIFY_WITH_TIMEOUT(
        lastOfKind(QString(kAiItemKindSubagent), QStringLiteral("itemUpdated")).has_value(),
        kWaitMs);
    QVERIFY(m_inner->finish(QStringLiteral("c1")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    const auto completed = lastOfKind(QString(kAiItemKindSubagent),
                                      QStringLiteral("itemCompleted"));
    QVERIFY(completed.has_value());
    QCOMPARE(completed->item_id, started->item_id);
    QCOMPARE(completed->status, QString(kAiItemStatusCompleted));
    QVERIFY(completed->result.has_value());
    QCOMPARE(completed->result->summary, QStringLiteral("Disk C: is healthy"));
    QVERIFY(!completed->result->error_kind.has_value());
    QCOMPARE(completed->usage->input_tokens, qint64{120});
    QCOMPARE(m_runner->runItems().openItems(), qsizetype{0});
}

void TestAiSessionRunItems::aStoppedSubagent_stillCompletesItsItem() {
    runCall(QStringLiteral("c1"),
            QString(kAiDelegateSubagentToolName),
            QStringLiteral("{\"objective\":\"Scan the event log\"}"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    m_scheduler->stop(QString(kAiToolCancelledByStop));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    const auto completed = lastOfKind(QString(kAiItemKindSubagent),
                                      QStringLiteral("itemCompleted"));
    QVERIFY(completed.has_value());
    QCOMPARE(completed->status, QString(kAiItemStatusInterrupted));
    QCOMPARE(completed->result->error_kind,
             std::optional<QString>(QString(kAiItemStatusInterrupted)));
    QCOMPARE(count(QStringLiteral("itemCompleted")), qsizetype{2});  // the row and the item
    QCOMPARE(m_runner->runItems().openItems(), qsizetype{0});
}

// ======================================================================
// Workflow runs
// ======================================================================

void TestAiSessionRunItems::aRunsEvents_areFoldedForItsOpenCall() {
    runCall(QStringLiteral("w1"), QStringLiteral("run_workflow"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf1"),
                                                    QString(kAiItemStatusInProgress))});
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiTodoChangedEvent{
                               .items = {AiTodoItem{.text = QStringLiteral("Back up the profile"),
                                                    .status = QStringLiteral("inProgress"),
                                                    .active_form = {}}}});
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiBackendNoticeEvent{.level = QString(kAiNoticeLevelInfo),
                                                .text = QStringLiteral("Step 1 of 3")});
    AiTranscriptItem done = workflowItem(QStringLiteral("wf1"), QString(kAiItemStatusCompleted));
    done.message = QStringLiteral("Profile backed up");
    m_routes->postRunEvent(kChat, QStringLiteral("w1"), AiItemCompletedEvent{.item = done});
    QCOMPARE(m_routes->refusedEvents(), qsizetype{0});
    QCOMPARE(m_folded.item(QStringLiteral("wf1"))->status, QString(kAiItemStatusCompleted));
    QCOMPARE(m_folded.todos().size(), 1);
    QCOMPARE(m_runner->todos().items().size(), 1);
    QCOMPARE(count(QStringLiteral("backendNotice")), qsizetype{1});
    QVERIFY(m_inner->finish(QStringLiteral("w1")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
}

void TestAiSessionRunItems::aRunsCard_isAnsweredBackOnce() {
    runCall(QStringLiteral("w1"), QStringLiteral("run_workflow"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf1"),
                                                    QString(kAiItemStatusInProgress))});
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           runQuestion(QStringLiteral("fq1"), QStringLiteral("wf1")));
    QVERIFY(m_runner->questions().isOpen(QStringLiteral("fq1")));
    QVERIFY(m_runner->questions().answer(QStringLiteral("fq1"), chooseBob()));
    QVERIFY(!m_runner->questions().answer(QStringLiteral("fq1"), chooseBob()));
    QCOMPARE(m_answers.size(), 1);
    QCOMPARE(m_answers.front().first, kChat);
    QCOMPARE(m_answers.front().second.user_input_id, QStringLiteral("fq1"));
    QCOMPARE(m_answers.front().second.outcome, QString(kAiQuestionOutcomeAnswered));
    QCOMPARE(count(QStringLiteral("questionSettled")), qsizetype{1});
    QVERIFY(m_inner->finish(QStringLiteral("w1")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
}

void TestAiSessionRunItems::aRunMayCloseItsCardButNeverAnswerIt() {
    runCall(QStringLiteral("w1"), QStringLiteral("run_workflow"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf1"),
                                                    QString(kAiItemStatusInProgress))});
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           runQuestion(QStringLiteral("fq1"), QStringLiteral("wf1")));
    // The run answering its own card is refused; the card stays open for the user.
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiQuestionSettledEvent{.user_input_id = QStringLiteral("fq1"),
                                                  .outcome = QString(kAiQuestionOutcomeAnswered),
                                                  .answers = chooseBob(),
                                                  .clarification = {}});
    QCOMPARE(m_routes->refusedEvents(), qsizetype{1});
    QVERIFY(m_runner->questions().isOpen(QStringLiteral("fq1")));
    // Withdrawing it is taken, once, and is not answered back to the run.
    const AiQuestionSettledEvent withdrawn{.user_input_id = QStringLiteral("fq1"),
                                           .outcome = QString(kAiQuestionOutcomeCancelled),
                                           .answers = {},
                                           .clarification = {}};
    m_routes->postRunEvent(kChat, QStringLiteral("w1"), withdrawn);
    QVERIFY(!m_runner->questions().isOpen(QStringLiteral("fq1")));
    m_routes->postRunEvent(kChat, QStringLiteral("w1"), withdrawn);
    QCOMPARE(m_routes->refusedEvents(), qsizetype{2});
    QVERIFY(m_answers.isEmpty());
    QCOMPARE(count(QStringLiteral("questionSettled")), qsizetype{1});
    QVERIFY(m_inner->finish(QStringLiteral("w1")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
}

void TestAiSessionRunItems::foreignKindsUnknownCallsAndUnknownChats_areRefused() {
    runCall(QStringLiteral("w1"), QStringLiteral("run_workflow"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    const qsizetype before = m_events.size();
    AiTranscriptItem tool_row = workflowItem(QStringLiteral("x1"),
                                             QString(kAiItemStatusInProgress));
    tool_row.kind = QString(kAiItemKindToolCall);
    m_routes->postRunEvent(kChat, QStringLiteral("w1"), AiItemStartedEvent{.item = tool_row});
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiTurnStartedEvent{.turn_id = QStringLiteral("t9")});
    m_routes->postRunEvent(kChat,
                           QStringLiteral("not-open"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf2"),
                                                    QString(kAiItemStatusInProgress))});
    m_routes->postRunEvent(QStringLiteral("other-chat"),
                           QStringLiteral("w1"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf3"),
                                                    QString(kAiItemStatusInProgress))});
    // A question for no open workflow item, and a second completion of one item.
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           runQuestion(QStringLiteral("fq1"), QStringLiteral("wf-none")));
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf1"),
                                                    QString(kAiItemStatusInProgress))});
    const AiItemCompletedEvent done{
        .item = workflowItem(QStringLiteral("wf1"), QString(kAiItemStatusCompleted))};
    m_routes->postRunEvent(kChat, QStringLiteral("w1"), done);
    m_routes->postRunEvent(kChat, QStringLiteral("w1"), done);
    QCOMPARE(m_routes->refusedEvents(), qsizetype{6});
    QCOMPARE(m_events.size(), before + 2);  // only wf1's start and its one completion
    QVERIFY(m_inner->finish(QStringLiteral("w1")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    m_routes->detach(kChat);
    QVERIFY(!m_routes->isAttached(kChat));
}

void TestAiSessionRunItems::aWorkflowItemLeftOpen_closesWhenItsCallIsStopped() {
    runCall(QStringLiteral("w1"), QStringLiteral("run_workflow"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf1"),
                                                    QString(kAiItemStatusInProgress))});
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           runQuestion(QStringLiteral("fq1"), QStringLiteral("wf1")));
    m_scheduler->stop(QString(kAiToolCancelledByStop));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(m_folded.item(QStringLiteral("wf1"))->status, QString(kAiItemStatusInterrupted));
    QVERIFY(!m_runner->questions().isOpen(QStringLiteral("fq1")));
    QVERIFY(m_folded.pendingQuestions().isEmpty());
    QVERIFY(m_answers.isEmpty());
    QCOMPARE(m_runner->runItems().openItems(), qsizetype{0});
}

void TestAiSessionRunItems::aRunWaitingForTheModel_keepsItsItemOpen() {
    runCall(QStringLiteral("w1"), QStringLiteral("run_workflow"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{1}, kWaitMs);
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w1"),
                           AiItemStartedEvent{
                               .item = workflowItem(QStringLiteral("wf1"),
                                                    QString(kAiItemStatusInProgress))});
    QVERIFY(m_inner->finish(QStringLiteral("w1")));  // an output: the run waits for flow_step
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(m_folded.item(QStringLiteral("wf1"))->status, QString(kAiItemStatusInProgress));
    // The next call continues the same run and may complete its item.
    runCall(QStringLiteral("w2"), QStringLiteral("flow_step"));
    QTRY_COMPARE_WITH_TIMEOUT(m_inner->startedRequests().size(), qsizetype{2}, kWaitMs);
    m_routes->postRunEvent(kChat,
                           QStringLiteral("w2"),
                           AiItemCompletedEvent{
                               .item = workflowItem(QStringLiteral("wf1"),
                                                    QString(kAiItemStatusCompleted))});
    QCOMPARE(m_routes->refusedEvents(), qsizetype{0});
    QCOMPARE(m_folded.item(QStringLiteral("wf1"))->status, QString(kAiItemStatusCompleted));
    QVERIFY(m_inner->finish(QStringLiteral("w2")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
}

QTEST_GUILESS_MAIN(TestAiSessionRunItems)
#include "test_ai_session_run_items.moc"
