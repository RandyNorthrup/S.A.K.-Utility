// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_steering_queue.cpp
/// @brief AiSteeringQueue: steering admitted in the order sent, steering no request admitted
/// promoted to turns of its own ahead of the queue (never dropped), withdrawal of a queued turn or
/// a waiting steer, Stop dropping only queued turns, and both bounds.

#include "sak/ai/agent/ai_steering_queue.h"
#include "sak/ai/ai_harness_constants.h"

#include <QtTest/QtTest>

using sak::ai::AiQueuedMessage;
using sak::ai::AiSteeringQueue;
using sak::ai::AiWithdrawnKind;

namespace {

AiQueuedMessage message(const char* local, const char* turn, const char* text) {
    return {.local_id = QLatin1String(local),
            .user_message_id = QStringLiteral("u-") + QLatin1String(local),
            .turn_id = QLatin1String(turn),
            .text = QLatin1String(text),
            .host_notes = {},
            .display_text = {},
            .attachment_ids = {}};
}

}  // namespace

class TestAiSteeringQueue : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void steeringIsAdmittedInTheOrderSent();
    void steeringARequestNeverTookGoesBackInFront();
    void promotedSteeringRunsFirst_inOrder_withNewTurns();
    void withdraw_takesAQueuedTurnOrAWaitingSteer();
    void stopDropsQueuedTurnsOnly();
    void bothListsAreBounded();
};

void TestAiSteeringQueue::steeringIsAdmittedInTheOrderSent() {
    AiSteeringQueue queue;
    QVERIFY(queue.steer(message("a", "t1", "first")));
    QVERIFY(queue.steer(message("b", "t1", "second")));
    QVERIFY(queue.hasSteering());
    const QList<AiQueuedMessage> admitted = queue.admitSteering();
    QCOMPARE(admitted.size(), 2);
    QCOMPARE(admitted.at(0).text, QStringLiteral("first"));
    QCOMPARE(admitted.at(1).text, QStringLiteral("second"));
    QVERIFY(!queue.hasSteering());
    QVERIFY(queue.admitSteering().isEmpty());
}

void TestAiSteeringQueue::steeringARequestNeverTookGoesBackInFront() {
    AiSteeringQueue queue;
    QVERIFY(queue.steer(message("a", "t1", "first")));
    QList<AiQueuedMessage> taken = queue.admitSteering();
    QVERIFY(queue.steer(message("b", "t1", "sent meanwhile")));
    queue.returnSteering(std::move(taken));
    const QList<AiQueuedMessage> again = queue.admitSteering();
    QCOMPARE(again.size(), 2);
    QCOMPARE(again.at(0).text, QStringLiteral("first"));
    QCOMPARE(again.at(1).text, QStringLiteral("sent meanwhile"));
}

void TestAiSteeringQueue::promotedSteeringRunsFirst_inOrder_withNewTurns() {
    AiSteeringQueue queue;
    QVERIFY(queue.enqueue(message("q", "t9", "queued separately")));
    QVERIFY(queue.steer(message("a", "t1", "first")));
    QVERIFY(queue.steer(message("b", "t1", "second")));
    int next = 0;
    const QList<AiQueuedMessage> promoted =
        queue.promoteSteering([&next]() { return QStringLiteral("new%1").arg(++next); });
    QCOMPARE(promoted.size(), 2);
    QCOMPARE(promoted.at(0).turn_id, QStringLiteral("new1"));
    QCOMPARE(promoted.at(1).turn_id, QStringLiteral("new2"));
    QVERIFY(!queue.hasSteering());
    // Nothing dropped: the steers run before the turn queued separately, in the order sent.
    QCOMPARE(queue.queuedTurnCount(), qsizetype{3});
    QCOMPARE(queue.takeNextTurn()->text, QStringLiteral("first"));
    QCOMPARE(queue.takeNextTurn()->text, QStringLiteral("second"));
    QCOMPARE(queue.takeNextTurn()->text, QStringLiteral("queued separately"));
    QVERIFY(!queue.takeNextTurn().has_value());
}

void TestAiSteeringQueue::withdraw_takesAQueuedTurnOrAWaitingSteer() {
    AiSteeringQueue queue;
    QVERIFY(queue.enqueue(message("q", "t2", "queued")));
    QVERIFY(queue.steer(message("s", "t1", "steer")));
    QVERIFY(!queue.withdraw(QStringLiteral("q"), QStringLiteral("t1")).has_value());  // wrong turn
    const auto queued = queue.withdraw(QStringLiteral("q"), QStringLiteral("t2"));
    QVERIFY(queued.has_value());
    QCOMPARE(queued->kind, AiWithdrawnKind::QueuedTurn);
    const auto steer = queue.withdraw(QStringLiteral("s"), QStringLiteral("t1"));
    QVERIFY(steer.has_value());
    QCOMPARE(steer->kind, AiWithdrawnKind::Steer);
    QVERIFY(!queue.withdraw(QStringLiteral("s"), QStringLiteral("t1")).has_value());  // too late
    QCOMPARE(queue.queuedTurnCount(), qsizetype{0});
    QCOMPARE(queue.steeringCount(), qsizetype{0});
}

void TestAiSteeringQueue::stopDropsQueuedTurnsOnly() {
    AiSteeringQueue queue;
    QVERIFY(queue.enqueue(message("q1", "t2", "one")));
    QVERIFY(queue.enqueue(message("q2", "t3", "two")));
    QVERIFY(queue.steer(message("s", "t1", "steer")));
    const QList<AiQueuedMessage> dropped = queue.dropQueuedTurns();
    QCOMPARE(dropped.size(), 2);
    QCOMPARE(queue.queuedTurnCount(), qsizetype{0});
    QCOMPARE(queue.steeringCount(), qsizetype{1});  // the running turn's own, kept for promotion
}

void TestAiSteeringQueue::bothListsAreBounded() {
    AiSteeringQueue queue;
    for (qsizetype index = 0; index < sak::ai::kAiMaxSteeringMessages; ++index) {
        QVERIFY(queue.steer(message("s", "t1", "x")));
    }
    QVERIFY(!queue.steer(message("s", "t1", "one too many")));
    for (qsizetype index = 0; index < sak::ai::kAiMaxQueuedTurns; ++index) {
        QVERIFY(queue.enqueue(message("q", "t2", "x")));
    }
    QVERIFY(!queue.enqueue(message("q", "t2", "one too many")));
}

QTEST_GUILESS_MAIN(TestAiSteeringQueue)
#include "test_ai_steering_queue.moc"
