// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_tool_scheduler.cpp
/// @brief AiToolScheduler against H3's tool runner contract (its fake, AiFakeToolRunner) and the
/// real approval service: read-class calls overlap up to the parallel cap while a call that
/// changes the PC runs alone; rows complete in call order; Assisted asks before a shell call and
/// runs it only once allowed; a call rejected on its card never runs and the model reads why;
/// the repeat guard refuses through the normal settlement path; Stop settles every call exactly
/// once (interrupted while running, cancelled otherwise); a preparation refusal and a run()
/// refusal are settled here. Every row event is folded by a conversation reducer as it comes.

#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_tool_scheduler.h"

#include "../support/ai_fake_tool_runner.h"

#include <QSignalSpy>
#include <QtTest/QtTest>

#include <memory>
#include <optional>

using namespace sak::ai;
using sak::test::AiFakeToolRunner;

namespace {

constexpr int kWaitMs = 5000;

}  // namespace

class TestAiToolScheduler : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void readsOverlapUpToTheParallelCap();
    void aCallThatChangesThePcRunsAlone();
    void rowsCompleteInCallOrder();
    void assistedAsksBeforeAShellCall_andRunsItOnceAllowed();
    void rejectedOnItsCard_neverRuns_andTheModelReadsWhy();
    void repeatedIdenticalCall_isRefusedThroughTheNormalPath();
    void stopSettlesEveryCallExactlyOnce();
    void stopWhileACardWaits_cancelsTheCard();
    void preparationRefusal_isSettledAsAnError();
    void runRefusal_isSettledHere();
    void unattendedRunsAShellCallWithNoPrompt();
    void unattendedRefusesACatastrophicCallWithNoPrompt();
    void anAnswerIsJudgedAgainInTheModeOfThatMoment();

private:
    void runRound(const QList<std::pair<QString, QString>>& calls,
                  const QString& turn_id = QStringLiteral("t1"),
                  bool user_input = false,
                  bool same_arguments = false);
    [[nodiscard]] QStringList completedRowStatuses() const;
    [[nodiscard]] QStringList completedRowTools() const;

    AiApprovalContext m_context;
    std::unique_ptr<AiFakeToolRunner> m_runner;
    std::unique_ptr<AiApprovalService> m_approvals;
    std::unique_ptr<AiToolScheduler> m_scheduler;
    AiConversation m_rows;
    QList<AiAgentEvent> m_events;
    std::optional<AiToolRoundResult> m_result;
    int m_rounds_done{0};
    int m_next_id{0};
};

void TestAiToolScheduler::init() {
    m_context = AiApprovalContext{.mode = AiAccessMode::UnattendedFullAccess,
                                  .unattended_confirmed = true,
                                  .lease_manager_available = true};
    m_runner = std::make_unique<AiFakeToolRunner>();
    m_runner->setMutatingTools({QStringLiteral("run_powershell")});
    m_approvals = std::make_unique<AiApprovalService>([this]() { return m_context; });
    m_rows = AiConversation{};
    m_events.clear();
    m_result.reset();
    m_rounds_done = 0;
    m_next_id = 0;
    m_scheduler = std::make_unique<AiToolScheduler>(AiToolSchedulerDeps{
        .runner = m_runner.get(),
        .approvals = m_approvals.get(),
        .context_for = [](const AiToolRoundInput&) { return AiToolCallContext{}; },
        .new_id = [this]() { return QStringLiteral("row%1").arg(++m_next_id); },
        .emit_event =
            [this](const AiAgentEvent& event) {
                QVERIFY2(m_rows.apply(event).has_value(), qPrintable(aiAgentEventType(event)));
                m_events.append(event);
            }});
}

void TestAiToolScheduler::cleanup() {
    QCOMPARE(m_runner->contractViolations(), qsizetype{0});
    m_scheduler.reset();
    m_approvals.reset();
    m_runner.reset();
}

void TestAiToolScheduler::runRound(const QList<std::pair<QString, QString>>& calls,
                                   const QString& turn_id,
                                   bool user_input,
                                   bool same_arguments) {
    AiToolRoundInput round;
    round.turn_id = turn_id;
    round.mode = m_context.mode;
    round.user_input_admitted = user_input;
    for (const auto& [name, call_id] : calls) {
        // Distinct arguments unless asked: identical calls never overlap (the repeat-key rule).
        const QString arguments = same_arguments ? QStringLiteral("{}")
                                                 : QStringLiteral("{\"call\":\"%1\"}").arg(call_id);
        round.calls.append({call_id, name, arguments});
    }
    m_result.reset();
    m_scheduler->run(
        round,
        [](AiToolPhase) {},
        [this](const AiToolRoundResult& result) {
            m_result = result;
            ++m_rounds_done;
        });
}

QStringList TestAiToolScheduler::completedRowStatuses() const {
    QStringList out;
    for (const AiAgentEvent& event : m_events) {
        if (const auto* completed = std::get_if<AiItemCompletedEvent>(&event)) {
            out.append(completed->item.status);
        }
    }
    return out;
}

QStringList TestAiToolScheduler::completedRowTools() const {
    QStringList out;
    for (const AiAgentEvent& event : m_events) {
        if (const auto* completed = std::get_if<AiItemCompletedEvent>(&event)) {
            out.append(completed->item.item_id);
        }
    }
    return out;
}

// ======================================================================
// Scheduling
// ======================================================================

void TestAiToolScheduler::readsOverlapUpToTheParallelCap() {
    m_runner->setHoldRuns(true);
    QList<std::pair<QString, QString>> calls;
    for (int index = 1; index <= 6; ++index) {
        calls.append({QStringLiteral("inventory"), QStringLiteral("c%1").arg(index)});
    }
    runRound(calls);
    QCOMPARE(m_runner->startedRequests().size(), kAiMaxParallelReadCalls);
    for (int index = 1; index <= 4; ++index) {
        QVERIFY(m_runner->finish(QStringLiteral("c%1").arg(index)));
    }
    QTRY_COMPARE_WITH_TIMEOUT(m_runner->startedRequests().size(), qsizetype{6}, kWaitMs);
    QVERIFY(m_runner->finish(QStringLiteral("c5")));
    QVERIFY(m_runner->finish(QStringLiteral("c6")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QVERIFY(m_result->complete);
    QCOMPARE(m_result->outputs.size(), 6);
    for (int index = 0; index < 6; ++index) {
        QCOMPARE(m_result->outputs.at(index).call_id, QStringLiteral("c%1").arg(index + 1));
    }
}

void TestAiToolScheduler::aCallThatChangesThePcRunsAlone() {
    m_runner->setHoldRuns(true);
    runRound({{QStringLiteral("inventory"), QStringLiteral("r1")},
              {QStringLiteral("run_powershell"), QStringLiteral("w1")},
              {QStringLiteral("inventory"), QStringLiteral("r2")}});
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{1});
    QVERIFY(m_runner->finish(QStringLiteral("r1")));
    QTRY_COMPARE_WITH_TIMEOUT(m_runner->startedRequests().size(), qsizetype{2}, kWaitMs);
    QCOMPARE(m_runner->startedRequests().at(1).call.call_id, QStringLiteral("w1"));
    QTest::qWait(20);
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{2});  // r2 waits for w1
    QVERIFY(m_runner->finish(QStringLiteral("w1")));
    QTRY_COMPARE_WITH_TIMEOUT(m_runner->startedRequests().size(), qsizetype{3}, kWaitMs);
    QVERIFY(m_runner->finish(QStringLiteral("r2")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QVERIFY(m_result->complete);
}

void TestAiToolScheduler::rowsCompleteInCallOrder() {
    m_runner->setHoldRuns(true);
    runRound({{QStringLiteral("inventory"), QStringLiteral("c1")},
              {QStringLiteral("inventory"), QStringLiteral("c2")}});
    QVERIFY(m_runner->finish(QStringLiteral("c2")));
    QTest::qWait(20);
    QVERIFY(completedRowTools().isEmpty());  // c2 settled first, but its row waits for c1
    QVERIFY(m_runner->finish(QStringLiteral("c1")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(completedRowTools(), (QStringList{QStringLiteral("row1"), QStringLiteral("row2")}));
}

// ======================================================================
// Judging and approval
// ======================================================================

void TestAiToolScheduler::assistedAsksBeforeAShellCall_andRunsItOnceAllowed() {
    m_context.mode = AiAccessMode::AssistedFullAccess;
    QSignalSpy asked(m_approvals.get(), &AiApprovalService::approvalRequested);
    runRound({{QStringLiteral("run_powershell"), QStringLiteral("w1")}});
    QCOMPARE(asked.count(), 1);
    QVERIFY(m_runner->startedRequests().isEmpty());  // nothing runs before the answer
    const auto requested = asked.front().at(0).value<AiApprovalRequestedEvent>();
    QCOMPARE(requested.item_id, QStringLiteral("row1"));
    QVERIFY(
        m_approvals->decide(requested.approval_id, QString(kAiApprovalChoiceAllowOnce), QString()));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{1});
    QCOMPARE(completedRowStatuses(), QStringList{QString(kAiItemStatusCompleted)});
}

void TestAiToolScheduler::rejectedOnItsCard_neverRuns_andTheModelReadsWhy() {
    m_context.mode = AiAccessMode::AssistedFullAccess;
    QSignalSpy asked(m_approvals.get(), &AiApprovalService::approvalRequested);
    runRound({{QStringLiteral("run_powershell"), QStringLiteral("w1")}});
    const auto requested = asked.front().at(0).value<AiApprovalRequestedEvent>();
    QVERIFY(m_approvals->decide(requested.approval_id,
                                QString(kAiApprovalChoiceAbort),
                                QStringLiteral("use Disk Cleanup instead")));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QVERIFY(m_runner->startedRequests().isEmpty());
    QCOMPARE(completedRowStatuses(), QStringList{QString(kAiItemStatusRejected)});
    QVERIFY(m_result->outputs.front().output.contains(QStringLiteral("use Disk Cleanup instead")));
}

void TestAiToolScheduler::repeatedIdenticalCall_isRefusedThroughTheNormalPath() {
    for (int round = 1; round <= kAiRepeatGuardThreshold; ++round) {
        runRound({{QStringLiteral("inventory"), QStringLiteral("c%1").arg(round)}},
                 QStringLiteral("t1"),
                 false,
                 true);
        QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    }
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{kAiRepeatGuardThreshold});
    runRound(
        {{QStringLiteral("inventory"), QStringLiteral("c9")}}, QStringLiteral("t1"), false, true);
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{kAiRepeatGuardThreshold});
    QCOMPARE(m_result->outputs.size(), 1);
    QVERIFY(m_result->outputs.front().output.contains(QStringLiteral("refused")));
    QCOMPARE(completedRowStatuses().last(), QString(kAiItemStatusFailed));
    // The user's own words reached the model: the guard starts over.
    runRound(
        {{QStringLiteral("inventory"), QStringLiteral("c10")}}, QStringLiteral("t1"), true, true);
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{kAiRepeatGuardThreshold + 1});
}

// ======================================================================
// Stop and refusals: every call settles exactly once
// ======================================================================

void TestAiToolScheduler::stopSettlesEveryCallExactlyOnce() {
    m_runner->setHoldRuns(true);
    runRound({{QStringLiteral("run_powershell"), QStringLiteral("w1")},
              {QStringLiteral("run_powershell"), QStringLiteral("w2")},
              {QStringLiteral("inventory"), QStringLiteral("r3")}});
    QVERIFY(m_runner->isHeld(QStringLiteral("w1")));
    m_scheduler->stop(QString(kAiToolCancelledByStop));
    QVERIFY(!m_result.has_value());  // w1 settles only once its work has stopped
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QVERIFY(!m_result->complete);
    QCOMPARE(m_result->outputs.size(), 3);
    QCOMPARE(m_runner->deliveryCount(QStringLiteral("w1")), 1);
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{1});
    QCOMPARE(completedRowStatuses(),
             (QStringList{QString(kAiItemStatusInterrupted),
                          QString(kAiItemStatusCancelled),
                          QString(kAiItemStatusCancelled)}));
    QCOMPARE(m_rounds_done, 1);
}

void TestAiToolScheduler::stopWhileACardWaits_cancelsTheCard() {
    m_context.mode = AiAccessMode::AssistedFullAccess;
    QSignalSpy settled(m_approvals.get(), &AiApprovalService::approvalSettled);
    runRound({{QStringLiteral("run_powershell"), QStringLiteral("w1")}});
    QCOMPARE(m_approvals->pendingCount(), qsizetype{1});
    m_scheduler->stop(QString(kAiToolCancelledByStop));
    QVERIFY(m_result.has_value());
    QVERIFY(!m_result->complete);
    QCOMPARE(m_approvals->pendingCount(), qsizetype{0});
    QCOMPARE(settled.count(), 1);
    QVERIFY(settled.front().at(0).value<AiApprovalOutcome>().cancelled);
    QCOMPARE(completedRowStatuses(), QStringList{QString(kAiItemStatusCancelled)});
    QVERIFY(m_runner->startedRequests().isEmpty());
    QTest::qWait(20);
    QCOMPARE(m_rounds_done, 1);
}

void TestAiToolScheduler::preparationRefusal_isSettledAsAnError() {
    m_runner->setRefusedTool(QStringLiteral("broken"), QStringLiteral("invalid arguments"));
    runRound({{QStringLiteral("broken"), QStringLiteral("b1")}});
    QVERIFY(m_result.has_value());
    QVERIFY(m_result->outputs.front().output.contains(QStringLiteral("invalid arguments")));
    QVERIFY(m_runner->startedRequests().isEmpty());
    QCOMPARE(completedRowStatuses(), QStringList{QString(kAiItemStatusFailed)});
}

void TestAiToolScheduler::runRefusal_isSettledHere() {
    // One call id twice in one response: the second run() is refused and settled here.
    runRound({{QStringLiteral("inventory"), QStringLiteral("dup")},
              {QStringLiteral("inventory"), QStringLiteral("dup")}});
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(m_result->outputs.size(), 2);
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{1});
    QVERIFY(m_result->outputs.at(1).output.contains(QStringLiteral("already finished")));
    QCOMPARE(m_runner->deliveryCount(QStringLiteral("dup")), 1);
}

// ======================================================================
// The H2 rulings on the wired path (the session's scheduler and the real approval service)
// ======================================================================

namespace {

/// A shell-class preparation as the runner would make it, catastrophic when asked.
AiToolPreparation shellPreparation(bool catastrophic) {
    AiToolPreparation preparation;
    preparation.mutating = true;
    preparation.query.tool_name = QStringLiteral("run_powershell");
    preparation.query.tool_class = AiToolClass::Shell;
    preparation.query.policy_decision.allowed = true;
    preparation.query.policy_decision.risky_change = true;
    preparation.query.policy_decision.catastrophic_change = catastrophic;
    preparation.subject.kind = QStringLiteral("command");
    preparation.subject.command = QStringLiteral("Get-Disk | Clear-Disk");
    return preparation;
}

}  // namespace

// D-C6: Unattended asks nothing per step.
void TestAiToolScheduler::unattendedRunsAShellCallWithNoPrompt() {
    m_runner->scriptPreparation(QStringLiteral("run_powershell"), shellPreparation(false));
    QSignalSpy asked(m_approvals.get(), &AiApprovalService::approvalRequested);
    runRound({{QStringLiteral("run_powershell"), QStringLiteral("w1")}});
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QCOMPARE(asked.count(), 0);
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{1});
}

// D-C6: a catastrophic step is refused in Unattended, never asked and never run.
void TestAiToolScheduler::unattendedRefusesACatastrophicCallWithNoPrompt() {
    m_runner->scriptPreparation(QStringLiteral("run_powershell"), shellPreparation(true));
    QSignalSpy asked(m_approvals.get(), &AiApprovalService::approvalRequested);
    runRound({{QStringLiteral("run_powershell"), QStringLiteral("w1")}});
    QVERIFY(m_result.has_value());
    QCOMPARE(asked.count(), 0);
    QVERIFY(m_runner->startedRequests().isEmpty());
    QVERIFY(m_result->outputs.front().output.contains(QString(kAiUnattendedCatastrophicRefusal)));
    QCOMPARE(completedRowStatuses(), QStringList{QString(kAiItemStatusFailed)});
}

// H2: an answer is judged again with the mode of the moment it is given.
void TestAiToolScheduler::anAnswerIsJudgedAgainInTheModeOfThatMoment() {
    m_context.mode = AiAccessMode::AssistedFullAccess;
    m_runner->scriptPreparation(QStringLiteral("run_powershell"), shellPreparation(false));
    QSignalSpy asked(m_approvals.get(), &AiApprovalService::approvalRequested);
    runRound({{QStringLiteral("run_powershell"), QStringLiteral("w1")}});
    QCOMPARE(asked.count(), 1);
    m_context.mode = AiAccessMode::ChatAndResearch;  // switched while the card waited
    const auto requested = asked.front().at(0).value<AiApprovalRequestedEvent>();
    QVERIFY(
        m_approvals->decide(requested.approval_id, QString(kAiApprovalChoiceAllowOnce), QString()));
    QTRY_VERIFY_WITH_TIMEOUT(m_result.has_value(), kWaitMs);
    QVERIFY(m_runner->startedRequests().isEmpty());
}

QTEST_GUILESS_MAIN(TestAiToolScheduler)
#include "test_ai_tool_scheduler.moc"
