// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_session_questions.cpp
/// @brief Question cards and the task list through the whole product session: AiAgentSession
/// with the turn engine's real scheduler and approval service, the chat's AiSessionToolRunner in
/// front of H3's contract fake, and scripted model and composer seams. The model's ask_user
/// raises a card; the page's answer, explanation or decline (the session's answerQuestion,
/// clarifyQuestion, cancelQuestion) settles it once and is what the next request carries; a
/// second decision is refused; Stop closes an open card and the next turn still carries the
/// call's output (D1); todo_write's list is folded into the session's conversation. Every event
/// is folded by the session's own reducer first, and each case ends with none refused.

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_attached_workflow.h"
#include "sak/ai/agent/ai_host_call.h"
#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/agent/ai_session_tool_runner.h"
#include "sak/ai/agent/ai_tool_scheduler.h"

#include "../support/ai_fake_tool_runner.h"
#include "../support/ai_scripted_question_clock.h"
#include "../support/ai_turn_engine_fakes.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;
using sak::test::AiFakeToolRunner;
using sak::test::FakeModelRequester;
using sak::test::FakeRequestComposer;
using sak::test::ScriptedQuestionClock;

namespace {

constexpr int kWaitMs = 5000;

QString askArguments() {
    const QJsonObject question{
        {QStringLiteral("id"), QStringLiteral("q1")},
        {QStringLiteral("header"), QStringLiteral("Drive")},
        {QStringLiteral("question"), QStringLiteral("Which drive should be cleaned?")},
        {QStringLiteral("selection"),
         QJsonObject{{QStringLiteral("mode"), QStringLiteral("single")}}},
        {QStringLiteral("options"),
         QJsonArray{QJsonObject{{QStringLiteral("label"), QStringLiteral("C:")}},
                    QJsonObject{{QStringLiteral("label"), QStringLiteral("D:")}}}},
    };
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{QStringLiteral("questions"), QJsonArray{question}}})
            .toJson(QJsonDocument::Compact));
}

QList<AiQuestionAnswer> chooseD() {
    return {AiQuestionAnswer{.question_id = QStringLiteral("q1"),
                             .selected_label = QStringLiteral("D:"),
                             .selected_labels = {},
                             .free_text = {}}};
}

}  // namespace

class TestAiSessionQuestions : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void anAnswerFromThePage_isWhatTheNextRequestCarries();
    void explainAndDecline_throughTheSession();
    void aSecondDecision_isRefusedWithItsOwnSentence();
    void stopWithACardOpen_closesItAndTheNextTurnCarriesTheOutput();
    void todoWrite_isFoldedIntoTheConversation();
    void aDeferredCard_letsTheTurnGoOn_andALateAnswerIsAMessage();
    void dismissedCards_travelAsHostNotes_neverAsTheUsersWords();
    void aWithdrawnMessage_leavesItsNotesForTheNextOne();
    void aLateAnswer_isPosted_andRunsAfterAnOlderMessage();
    void openCards_reachThePage_andTurnEndsRemindThem();
    void aNewChatsSession_sendsItsOwnEmptySnapshotWhenBound();
    void anAttachedWorkflow_isRefusedWhileATurnRuns_orWhenNotListed();
    void aDisguisedCall_isNeverAnAttachedWorkflow();
    void onlyAnAttachedWorkflow_comesWithAMessage();
    void theAttachedWorkflowsCall_isTheToolsOwnShape();
    void anAttachedWorkflow_runsBeforeTheFirstRequest_asAHostNote();

private:
    [[nodiscard]] QString waitForCard() const;
    [[nodiscard]] bool waitForCompletions(int expected) const;
    [[nodiscard]] int count(const QString& type) const;
    void send(const QString& text);

    std::unique_ptr<FakeModelRequester> m_model;
    std::unique_ptr<FakeRequestComposer> m_composer;
    std::unique_ptr<ScriptedQuestionClock> m_clock;
    std::unique_ptr<AiFakeToolRunner> m_inner;
    std::unique_ptr<AiSessionToolRunner> m_runner;
    std::unique_ptr<AiApprovalService> m_approvals;
    std::unique_ptr<AiToolScheduler> m_scheduler;
    std::unique_ptr<AiAgentSession> m_session;
    QList<AiAgentEvent> m_events;
    int m_next_id{0};
    /// What the session asks about an attached workflow (deps.flow_listed).
    std::function<bool(const QString&)> m_session_flow_listed;
    /// The workflow ids the session asked m_session_flow_listed about, in order.
    QStringList m_flows_asked;
};

void TestAiSessionQuestions::init() {
    m_events.clear();
    m_next_id = 0;
    m_session_flow_listed = {};
    m_flows_asked.clear();
    m_model = std::make_unique<FakeModelRequester>();
    m_composer = std::make_unique<FakeRequestComposer>();
    m_clock = std::make_unique<ScriptedQuestionClock>();
    m_inner = std::make_unique<AiFakeToolRunner>();
    m_runner = std::make_unique<AiSessionToolRunner>(AiSessionToolRunnerDeps{
        .inner = m_inner.get(),
        .new_id = [this]() { return QStringLiteral("card%1").arg(++m_next_id); },
        .question_clock = m_clock->clock(),
        .recall = {}});
    m_runner->questions().setSessionId(QStringLiteral("chat-1"));
    m_approvals = std::make_unique<AiApprovalService>(
        []() { return AiApprovalContext{.mode = AiAccessMode::ChatAndResearch}; });
    // The scheduler's rows reach the session as its own events, as the session factory wires it.
    m_scheduler = std::make_unique<AiToolScheduler>(AiToolSchedulerDeps{
        .runner = m_runner.get(),
        .approvals = m_approvals.get(),
        .context_for = [](const AiToolRoundInput&) { return AiToolCallContext{}; },
        .new_id = [this]() { return QStringLiteral("row%1").arg(++m_next_id); },
        .emit_event = [this](const AiAgentEvent& event) { m_session->emitStageEvent(event); }});
    m_session = std::make_unique<AiAgentSession>(AiAgentSessionDeps{
        .model = m_model.get(),
        .composer = m_composer.get(),
        .tools = m_scheduler.get(),
        .approvals = m_approvals.get(),
        .vault = nullptr,
        .session_tools = m_runner.get(),
        .take_turn_settings = []() -> std::expected<AiTurnSettings, QString> {
            return AiTurnSettings{.selection =
                                      ModelSelectionValue{.vendor_id = QStringLiteral("loop"),
                                                          .model_id = QStringLiteral("model-1"),
                                                          .effort = {}},
                                  .mode = AiAccessMode::ChatAndResearch};
        },
        .new_id = [this]() { return QStringLiteral("id%1").arg(++m_next_id); },
        .rename = {},
        .first_message_title = {},
        .flow_listed =
            [this](const QString& flow_id) {
                return m_session_flow_listed && m_session_flow_listed(flow_id);
            },
        .check_attachments = {}});
    m_session->setEventSink([this](const AiAgentEvent& event) { m_events.append(event); });
}

void TestAiSessionQuestions::cleanup() {
    QCOMPARE(m_session->refusedEvents(), qsizetype{0});
    QCOMPARE(m_runner->contractViolations(), qsizetype{0});
    m_session.reset();
    m_scheduler.reset();
    m_approvals.reset();
    m_runner.reset();
    m_inner.reset();
    m_clock.reset();
}

QString TestAiSessionQuestions::waitForCard() const {
    if (!QTest::qWaitFor(
            [this]() { return !m_session->conversation().pendingQuestions().isEmpty(); },
            kWaitMs)) {
        return {};
    }
    return m_session->conversation().pendingQuestions().constBegin().key();
}

bool TestAiSessionQuestions::waitForCompletions(int expected) const {
    return QTest::qWaitFor(
        [this, expected]() { return count(QStringLiteral("turnCompleted")) >= expected; }, kWaitMs);
}

int TestAiSessionQuestions::count(const QString& type) const {
    int found = 0;
    for (const AiAgentEvent& event : m_events) {
        found += aiAgentEventType(event) == type ? 1 : 0;
    }
    return found;
}

void TestAiSessionQuestions::send(const QString& text) {
    const auto accepted = m_session->sendMessage({.local_id = QStringLiteral("l1"),
                                                  .text = text,
                                                  .pre_round = {},
                                                  .display_text = {},
                                                  .attachment_ids = {}});
    QVERIFY2(accepted.has_value(), accepted ? "" : qPrintable(accepted.error()));
}

void TestAiSessionQuestions::anAnswerFromThePage_isWhatTheNextRequestCarries() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Cleaning D:")));
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    QVERIFY(!card.isEmpty());
    QCOMPARE(count(QStringLiteral("questionRequested")), 1);  // the page got the card
    QVERIFY(m_session->isRunning());                          // the turn waits; no thread does
    QVERIFY(m_session->answerQuestion(card, chooseD()));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_composer->rounds.size(), 2);
    QCOMPARE(m_composer->rounds.at(1).outputs.size(), 1);
    QCOMPARE(m_composer->rounds.at(1).outputs.front().output, aiQuestionAnsweredText(chooseD()));
    QCOMPARE(count(QStringLiteral("questionSettled")), 1);
    QVERIFY(m_session->conversation().pendingQuestions().isEmpty());
}

void TestAiSessionQuestions::explainAndDecline_throughTheSession() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::callsAnswer(QStringLiteral("r2"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c2")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r3"), QStringLiteral("Understood")));
    send(QStringLiteral("Free some space"));
    const QString first = waitForCard();
    QVERIFY(m_session->clarifyQuestion(first, QStringLiteral("Clean E: instead")));
    QVERIFY(QTest::qWaitFor([this]() { return m_composer->rounds.size() == 2; }, kWaitMs));
    const QString second = waitForCard();
    QVERIFY(second != first);
    QVERIFY(m_session->cancelQuestion(second));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_composer->rounds.at(1).outputs.front().output,
             aiQuestionClarifiedText(QStringLiteral("Clean E: instead")));
    QCOMPARE(m_composer->rounds.at(2).outputs.front().output, aiQuestionDeclinedText());
}

void TestAiSessionQuestions::aSecondDecision_isRefusedWithItsOwnSentence() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    const auto wrong =
        m_session->answerQuestion(card,
                                  {AiQuestionAnswer{.question_id = QStringLiteral("q1"),
                                                    .selected_label = QStringLiteral("Z:"),
                                                    .selected_labels = {},
                                                    .free_text = {}}});
    QVERIFY(!wrong);
    QVERIFY(wrong.error().startsWith(aiQuestionErrorText(AiQuestionError::AnswerNotAccepted)));
    QVERIFY(m_session->answerQuestion(card, chooseD()));
    const auto again = m_session->cancelQuestion(card);
    QVERIFY(!again);
    QCOMPARE(again.error(), aiQuestionErrorText(AiQuestionError::AlreadySettled));
    const auto unknown = m_session->clarifyQuestion(QStringLiteral("card-from-before"),
                                                    QStringLiteral("x"));
    QCOMPARE(unknown.error(), aiQuestionErrorText(AiQuestionError::UnknownQuestion));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(count(QStringLiteral("questionSettled")), 1);
}

void TestAiSessionQuestions::stopWithACardOpen_closesItAndTheNextTurnCarriesTheOutput() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Hello again")));
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    m_session->stop();
    QVERIFY(waitForCompletions(1));
    QVERIFY(m_session->conversation().pendingQuestions().isEmpty());
    QCOMPARE(count(QStringLiteral("questionSettled")), 1);
    QVERIFY(!m_session->answerQuestion(card, chooseD()));
    send(QStringLiteral("Hi"));
    QVERIFY(waitForCompletions(2));
    // The stopped call's output is not lost: the next turn's first request carries it (D1).
    QCOMPARE(m_composer->rounds.size(), 2);
    QCOMPARE(m_composer->rounds.at(1).outputs.size(), 1);
    QCOMPARE(m_composer->rounds.at(1).outputs.front().call_id, QStringLiteral("c1"));
}

void TestAiSessionQuestions::todoWrite_isFoldedIntoTheConversation() {
    const QString todo = QStringLiteral(
        "{\"items\":[{\"text\":\"Check the disk\",\"status\":\"inProgress\","
        "\"activeForm\":\"Checking the disk\"}]}");
    m_model->script(sak::test::callsAnswer(
        QStringLiteral("r1"), {{QString(kAiTodoWriteToolName), QStringLiteral("c1")}}, todo));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Working")));
    send(QStringLiteral("Check my PC"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(count(QStringLiteral("todoChanged")), 1);
    QCOMPARE(m_session->conversation().todos().size(), 1);
    QCOMPARE(m_session->conversation().todos().front().active_form,
             std::optional<QString>(QStringLiteral("Checking the disk")));
    QCOMPARE(m_composer->rounds.at(1).outputs.front().output, QStringLiteral("1 tasks"));
    QVERIFY(m_inner->startedRequests().isEmpty());
}

// ======================================================================
// Cards that never block (B3)
// ======================================================================

namespace {

std::optional<AiTranscriptItem> lastUserRow(const AiConversation& conversation) {
    std::optional<AiTranscriptItem> row;
    for (const AiTranscriptItem& item : conversation.items()) {
        if (item.kind == kAiItemKindUserMessage) {
            row = item;
        }
    }
    return row;
}

}  // namespace

void TestAiSessionQuestions::aDeferredCard_letsTheTurnGoOn_andALateAnswerIsAMessage() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Meanwhile...")));
    m_model->script(sak::test::textAnswer(QStringLiteral("r3"), QStringLiteral("Cleaning D:")));
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(waitForCompletions(1));  // the turn went on without the answer
    QCOMPARE(m_composer->rounds.at(1).outputs.front().output, aiQuestionDeferralText(card));
    QVERIFY(m_session->conversation().pendingQuestions().isEmpty());
    // The answer comes later, from the open card, as the user's next message.
    QVERIFY(m_session->answerQuestion(card, chooseD()));
    QVERIFY(waitForCompletions(2));
    QCOMPARE(m_composer->rounds.size(), 3);
    QVERIFY(m_composer->rounds.at(2).user_text.startsWith(
        QStringLiteral("Answer to your earlier question ") + card));
    const auto row = lastUserRow(m_session->conversation());
    QVERIFY(row.has_value());
    QCOMPARE(row->display_text,
             std::optional<QString>(QStringLiteral("Answer to your earlier question: Drive")));
    QCOMPARE(m_session->answerQuestion(card, chooseD()).error(),
             aiQuestionErrorText(AiQuestionError::AlreadySettled));
}

void TestAiSessionQuestions::dismissedCards_travelAsHostNotes_neverAsTheUsersWords() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Meanwhile...")));
    m_model->script(sak::test::textAnswer(QStringLiteral("r3"), QStringLiteral("Hello")));
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(waitForCompletions(1));
    QVERIFY(m_session->dismissQuestion(card));
    QVERIFY(!m_session->dismissQuestion(card));
    send(QStringLiteral("Hi"));
    QVERIFY(waitForCompletions(2));
    // The user's words reach the model as they were typed; the note goes as a host note.
    QCOMPARE(m_composer->rounds.at(2).user_text, QStringLiteral("Hi"));
    QCOMPARE(m_composer->rounds.at(2).dismissed_notes, QStringList{aiQuestionDismissedText(card)});
    QVERIFY(m_composer->rounds.at(1).dismissed_notes.isEmpty());
    QVERIFY(!lastUserRow(m_session->conversation())->display_text.has_value());
    // The message reached a request: the note is taken for good, once.
    QVERIFY(m_runner->questions().dismissalNotes().isEmpty());
    QVERIFY(m_runner->questions().claimDismissals().isEmpty());
}

void TestAiSessionQuestions::aWithdrawnMessage_leavesItsNotesForTheNextOne() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    sak::test::FakeModelAnswer held = sak::test::textAnswer(QStringLiteral("r2"),
                                                            QStringLiteral("Meanwhile..."));
    held.held = true;
    m_model->script(held);
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    QVERIFY(m_session->dismissQuestion(card));
    const auto steer = m_session->sendMessage({.local_id = QStringLiteral("l9"),
                                               .text = QStringLiteral("x"),
                                               .pre_round = {},
                                               .display_text = {},
                                               .attachment_ids = {}});
    QVERIFY(steer.has_value());
    QVERIFY(m_runner->questions().dismissalNotes().isEmpty());  // claimed by the steer
    QVERIFY(m_session->withdrawQueued(QStringLiteral("l9"), steer->turn_id));
    QCOMPARE(m_runner->questions().dismissalNotes(), aiQuestionDismissedText(card));
    m_model->answerHeld();
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_runner->questions().dismissalNotes(), aiQuestionDismissedText(card));
}

void TestAiSessionQuestions::aLateAnswer_isPosted_andRunsAfterAnOlderMessage() {
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Meanwhile...")));
    sak::test::FakeModelAnswer held = sak::test::textAnswer(QStringLiteral("r3"),
                                                            QStringLiteral("Working on it"));
    held.held = true;
    m_model->script(held);
    m_model->script(sak::test::textAnswer(QStringLiteral("r4"), QStringLiteral("Both read")));
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(waitForCompletions(1));
    send(QStringLiteral("Next task"));
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    send(QStringLiteral("older"));  // a steer that waits for the next request
    QVERIFY(m_session->answerQuestion(card, chooseD()));
    // Posted: nothing was sent from inside the answer itself.
    QCOMPARE(m_session->steering().steeringCount(), qsizetype{1});
    QVERIFY(QTest::qWaitFor(
        [this]() { return m_session->steering().steeringCount() == qsizetype{2}; }, kWaitMs));
    m_model->answerHeld();
    QVERIFY(waitForCompletions(2));
    const QStringList steered = m_composer->rounds.back().steered;
    QCOMPARE(steered.size(), 2);
    QCOMPARE(steered.at(0), QStringLiteral("older"));
    QVERIFY(steered.at(1).startsWith(QStringLiteral("Answer to your earlier question ") + card));
}

void TestAiSessionQuestions::openCards_reachThePage_andTurnEndsRemindThem() {
    QList<AiOpenQuestionsSnapshot> snapshots;
    m_session->setOpenQuestionsSink(
        [&snapshots](const AiOpenQuestionsSnapshot& snapshot) { snapshots.append(snapshot); });
    QCOMPARE(snapshots.size(), 1);  // once when set
    QCOMPARE(snapshots.front().session_id, QStringLiteral("chat-1"));
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Meanwhile...")));
    send(QStringLiteral("Free some space"));
    const QString card = waitForCard();
    QCOMPARE(snapshots.back().questions.front().state, AiOpenQuestionState::Waiting);
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(waitForCompletions(1));
    QCOMPARE(snapshots.back().questions.front().user_input_id, card);
    QCOMPARE(snapshots.back().questions.front().state, AiOpenQuestionState::Open);
    // The turn that went on ended after the card deferred: the card was reminded once.
    QCOMPARE(snapshots.back().questions.front().reminders, qint64{1});
    m_session->setOpenQuestionsSink({});
}

void TestAiSessionQuestions::anAttachedWorkflow_isRefusedWhileATurnRuns_orWhenNotListed() {
    m_session_flow_listed = [this](const QString& flow_id) {
        m_flows_asked.append(flow_id);
        return flow_id == QStringLiteral("disk-cleanup");
    };
    const auto unlisted = m_session->sendMessage({
        .local_id = QStringLiteral("l1"),
        .text = QStringLiteral("Clean up"),
        .pre_round = {aiAttachedWorkflowHostCall(QStringLiteral("host-1"), QStringLiteral("nope"))},
        .display_text = {},
        .attachment_ids = {},
    });
    QVERIFY(!unlisted);
    QCOMPARE(unlisted.error(),
             QStringLiteral("That workflow cannot be started from the chat now."));
    QVERIFY(m_events.isEmpty());  // refused before anything is shown
    sak::test::FakeModelAnswer held = sak::test::textAnswer(QStringLiteral("r1"),
                                                            QStringLiteral("Working"));
    held.held = true;
    m_model->script(held);
    send(QStringLiteral("Check my PC"));
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    // While a turn runs a pre-round is refused before the workflow is even looked at: never a
    // steer.
    const auto running = m_session->sendMessage({
        .local_id = QStringLiteral("l2"),
        .text = QStringLiteral("Clean up"),
        .pre_round = {aiAttachedWorkflowHostCall(QStringLiteral("host-2"),
                                                 QStringLiteral("disk-cleanup"))},
        .display_text = {},
        .attachment_ids = {},
    });
    QVERIFY(!running);
    QCOMPARE(m_session->steering().steeringCount(), qsizetype{0});
    m_model->answerHeld();
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_flows_asked, QStringList{QStringLiteral("nope")});
}

void TestAiSessionQuestions::aDisguisedCall_isNeverAnAttachedWorkflow() {
    m_session_flow_listed = [](const QString& flow_id) {
        return flow_id == QStringLiteral("disk-cleanup");
    };
    const QString listed = QStringLiteral("disk-cleanup");
    const AiHostCall genuine = aiAttachedWorkflowHostCall(QStringLiteral("host-1"), listed);
    QCOMPARE(aiAttachedWorkflowId(genuine.call), std::optional<QString>(listed));
    // Another tool under the lead-in, input values passed, an extra argument or no call id: each is
    // refused, the workflow listed or not.
    AiHostCall other_tool = genuine;
    other_tool.call.name = QStringLiteral("run_powershell");
    AiHostCall with_inputs = genuine;
    with_inputs.call.arguments_json =
        QStringLiteral(R"({"workflow_id":"disk-cleanup","input_values":"{\"drive\":\"C:\"}"})");
    AiHostCall extra_argument = genuine;
    extra_argument.call.arguments_json =
        QStringLiteral(R"({"workflow_id":"disk-cleanup","input_values":"{}","command":"x"})");
    AiHostCall no_call_id = genuine;
    no_call_id.call.call_id.clear();
    for (const AiHostCall& host : {other_tool, with_inputs, extra_argument, no_call_id}) {
        QVERIFY2(!aiAttachedWorkflowId(host.call).has_value(),
                 qPrintable(host.call.arguments_json));
    }
    int sent = 0;
    for (const AiHostCall& host : {other_tool, with_inputs, extra_argument, no_call_id}) {
        const auto refused = m_session->sendMessage({
            .local_id = QStringLiteral("l%1").arg(++sent),
            .text = QStringLiteral("Clean up"),
            .pre_round = {host},
            .display_text = {},
            .attachment_ids = {},
        });
        QVERIFY(!refused);
        QCOMPARE(refused.error(),
                 QStringLiteral("That workflow cannot be started from the chat now."));
    }
    QVERIFY(m_events.isEmpty());
    QVERIFY(m_inner->startedRequests().isEmpty());
}

void TestAiSessionQuestions::onlyAnAttachedWorkflow_comesWithAMessage() {
    m_session_flow_listed = [](const QString& flow_id) {
        return flow_id == QStringLiteral("disk-cleanup");
    };
    const AiHostCall genuine = aiAttachedWorkflowHostCall(QStringLiteral("host-1"),
                                                          QStringLiteral("disk-cleanup"));
    // A resumed call's output, a bare host note, a dismissed card as a call, or the workflow's own
    // call delivered as an output: none may come with a message, alone or beside a genuine one.
    AiHostCall as_output = genuine;
    as_output.delivery = AiHostCallDelivery::FunctionOutput;
    AiHostCall resumed = genuine;
    resumed.delivery = AiHostCallDelivery::FunctionOutput;
    resumed.lead_in = AiHostCallLeadIn::None;
    AiHostCall bare_note = genuine;
    bare_note.lead_in = AiHostCallLeadIn::None;
    AiHostCall dismissed = genuine;
    dismissed.lead_in = AiHostCallLeadIn::DismissedQuestion;
    int sent = 0;
    for (const AiHostCall& host : {as_output, resumed, bare_note, dismissed}) {
        for (const QVector<AiHostCall>& pre_round :
             {QVector<AiHostCall>{host}, QVector<AiHostCall>{genuine, host}}) {
            const auto refused = m_session->sendMessage({
                .local_id = QStringLiteral("l%1").arg(++sent),
                .text = QStringLiteral("Clean up"),
                .pre_round = pre_round,
                .display_text = {},
                .attachment_ids = {},
            });
            QVERIFY(!refused);
            QCOMPARE(refused.error(), QStringLiteral("That cannot be sent with a message."));
        }
    }
    QVERIFY(m_events.isEmpty());
    QVERIFY(m_inner->startedRequests().isEmpty());
}

void TestAiSessionQuestions::theAttachedWorkflowsCall_isTheToolsOwnShape() {
    const AiHostCall host = aiAttachedWorkflowHostCall(QStringLiteral("host-1"),
                                                       QStringLiteral("disk-cleanup"));
    QCOMPARE(host.delivery, AiHostCallDelivery::HostNote);
    QCOMPARE(host.lead_in, AiHostCallLeadIn::AttachedWorkflow);
    const OpenAIFunctionCall& call = host.call;
    QCOMPARE(call.call_id, QStringLiteral("host-1"));
    QCOMPARE(call.name, QString(kAiRunWorkflowToolName));
    const QJsonObject arguments = QJsonDocument::fromJson(call.arguments_json.toUtf8()).object();
    QCOMPARE(arguments.size(), 2);
    QCOMPARE(arguments.value(QStringLiteral("workflow_id")).toString(),
             QStringLiteral("disk-cleanup"));
    QCOMPARE(arguments.value(QStringLiteral("input_values")).toString(), QStringLiteral("{}"));
}

void TestAiSessionQuestions::anAttachedWorkflow_runsBeforeTheFirstRequest_asAHostNote() {
    m_session_flow_listed = [](const QString& flow_id) {
        return flow_id == QStringLiteral("disk-cleanup");
    };
    const QString run_output = QStringLiteral("{\"run_id\":\"run-1\"}");
    m_inner->scriptTool(
        QString(kAiRunWorkflowToolName),
        AiFakeToolRunner::Script{.output = run_output, .visible_output = {}, .failure_reason = {}});
    m_model->script(sak::test::textAnswer(QStringLiteral("r1"), QStringLiteral("Started")));
    const auto sent = m_session->sendMessage({
        .local_id = QStringLiteral("l1"),
        .text = QStringLiteral("Clean up my disk"),
        .pre_round = {aiAttachedWorkflowHostCall(QStringLiteral("host-1"),
                                                 QStringLiteral("disk-cleanup"))},
        .display_text = {},
        .attachment_ids = {},
    });
    QVERIFY(sent);
    QVERIFY(waitForCompletions(1));
    // The workflow ran first, through the chat's own runner, as the tool's own call.
    QCOMPARE(m_inner->startedRequests().size(), qsizetype{1});
    const OpenAIFunctionCall call = m_inner->startedRequests().front().call;
    QCOMPARE(call.name, QString(kAiRunWorkflowToolName));
    QCOMPARE(call.call_id, QStringLiteral("host-1"));
    // Its output reached the first request as a framed host note, never as a function output,
    // and the technician's words stayed the turn's own message.
    QCOMPARE(m_composer->rounds.size(), 1);
    const AiRoundInput first = m_composer->rounds.front();
    QCOMPARE(first.user_text, QStringLiteral("Clean up my disk"));
    QVERIFY(first.outputs.isEmpty());
    QCOMPARE(first.host_notes.size(), qsizetype{1});
    QCOMPARE(first.host_notes.front().lead_in, AiHostCallLeadIn::AttachedWorkflow);
    QCOMPARE(first.host_notes.front().call_id, call.call_id);
    QCOMPARE(first.host_notes.front().output, run_output);
}

void TestAiSessionQuestions::aNewChatsSession_sendsItsOwnEmptySnapshotWhenBound() {
    QList<AiOpenQuestionsSnapshot> snapshots;
    const auto sink = [&snapshots](const AiOpenQuestionsSnapshot& snapshot) {
        snapshots.append(snapshot);
    };
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QString(kAiAskUserToolName), QStringLiteral("c1")}},
                                           askArguments()));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Meanwhile...")));
    m_session->setOpenQuestionsSink(sink);
    send(QStringLiteral("Free some space"));
    (void)waitForCard();
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(waitForCompletions(1));
    QCOMPARE(snapshots.back().questions.size(), qsizetype{1});  // the old chat's open card
    // A new chat: the host binds a fresh session (its own runner and registry) and sets the same
    // sink again; it hears that session's snapshot at once, empty, so the page's dock clears.
    AiSessionToolRunner fresh_runner(AiSessionToolRunnerDeps{
        .inner = m_inner.get(), .new_id = {}, .question_clock = {}, .recall = {}});
    fresh_runner.questions().setSessionId(QStringLiteral("chat-2"));
    AiAgentSession fresh(
        AiAgentSessionDeps{.model = m_model.get(),
                           .composer = m_composer.get(),
                           .tools = nullptr,
                           .approvals = m_approvals.get(),
                           .vault = nullptr,
                           .session_tools = &fresh_runner,
                           .take_turn_settings = []() -> std::expected<AiTurnSettings, QString> {
                               return std::unexpected(QStringLiteral("unused"));
                           },
                           .new_id = {},
                           .rename = {},
                           .first_message_title = {},
                           .flow_listed = {},
                           .check_attachments = {}});
    m_session->setOpenQuestionsSink({});
    const qsizetype before = snapshots.size();
    fresh.setOpenQuestionsSink(sink);
    QCOMPARE(snapshots.size(), before + 1);
    QCOMPARE(snapshots.back().session_id, QStringLiteral("chat-2"));
    QVERIFY(snapshots.back().questions.isEmpty());
    fresh.setOpenQuestionsSink({});
}

QTEST_GUILESS_MAIN(TestAiSessionQuestions)
#include "test_ai_session_questions.moc"
