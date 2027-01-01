// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_question_deferral.cpp
/// @brief Question cards that never block (AiQuestionRegistry with a scripted clock, and the pure
/// helpers in ai_question_cards.h): a model's card defers at its deadline (questionSettled
/// "deferred", every ask hears Deferred, the card stays on the page open); the defer setting is
/// clamped; an open card answered later is delivered once as a user message, and stays open when
/// the chat cannot take it; asking the same thing joins the card (waiting: shown once; open: shown
/// again and answered on reask, answers mapped onto each ask's own ids); more than 20 open cards
/// expire the oldest; a turn's end reminds the oldest open card twice at most, never while an
/// approval waits; a dismissed card tells the model once; a workflow run's question never defers;
/// and the page's snapshot message has the reference's shape. Every event is folded as it comes.

#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/agent/ai_question_registry.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/ai_harness_constants.h"
#include "sak/config_manager.h"

#include "../support/ai_scripted_question_clock.h"

#include <QJsonArray>
#include <QtTest/QtTest>

#include <memory>
#include <tuple>

using namespace sak::ai;
using sak::test::ScriptedQuestionClock;

namespace {

AiQuestion driveQuestion(const QString& id = QStringLiteral("q1"),
                         const QString& text = QStringLiteral("Which drive should be cleaned?")) {
    return AiQuestion{
        .id = id,
        .header = QStringLiteral("Drive"),
        .question = text,
        .selection = AiQuestionSelection{.mode = QString(kAiQuestionSelectionSingle),
                                         .min_selections = {},
                                         .max_selections = {}},
        .options = {AiQuestionOption{.label = QStringLiteral("C:"), .description = {}},
                    AiQuestionOption{.label = QStringLiteral("D:"), .description = {}}},
    };
}

QList<AiQuestionAnswer> chooseD(const QString& id = QStringLiteral("q1")) {
    return {AiQuestionAnswer{.question_id = id,
                             .selected_label = QStringLiteral("D:"),
                             .selected_labels = {},
                             .free_text = {}}};
}

}  // namespace

class TestAiQuestionDeferral : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void deferSetting_isClamped();
    void deferSetting_isKeptInTheAppFoldersSettings();
    void aCardDefersAtItsDeadline();
    void zeroSeconds_neverDefers_andARunsQuestionNeverDefers();
    void aLateAnswer_isDeliveredOnce();
    void aLateAnswerTheChatCannotTake_leavesTheCardOpen();
    void askingTheSameThing_joinsTheWaitingCard();
    void reaskingAnOpenCard_showsItAgain_andAnswersOnReask();
    void aTwentyFirstOpenCard_expiresTheOldest();
    void turnEnds_remindTheOldestOpenCardTwice();
    void aDismissedCard_tellsTheModelOnce();
    void aCardShownAgain_isFoldedOutsideARunningTurn();
    void theSnapshotMessage_hasTheReferencesShape();
    void keysAndMappedAnswers_ignoreIdsAndSpelling();

private:
    [[nodiscard]] QString ask(const QString& origin,
                              const QList<AiQuestion>& questions = {driveQuestion()},
                              bool deferrable = true);
    [[nodiscard]] qsizetype count(const QString& type) const;
    [[nodiscard]] std::optional<AiOpenQuestion> shown(const QString& id) const;

    std::unique_ptr<ScriptedQuestionClock> m_clock;
    std::unique_ptr<AiQuestionRegistry> m_registry;
    AiConversation m_folded;
    QList<AiAgentEvent> m_events;
    QList<AiQuestionOutcome> m_outcomes;
    QList<AiOpenQuestionsSnapshot> m_snapshots;
    /// Late answers handed to the chat: card id, model text, display line.
    QList<std::tuple<QString, QString, QString>> m_delivered;
    int m_defer_seconds{kAiQuestionDeferDefaultSeconds};
    int m_next_id{0};
};

void TestAiQuestionDeferral::init() {
    m_folded = AiConversation{};
    m_events.clear();
    m_outcomes.clear();
    m_snapshots.clear();
    m_delivered.clear();
    m_defer_seconds = kAiQuestionDeferDefaultSeconds;
    m_next_id = 0;
    m_clock = std::make_unique<ScriptedQuestionClock>();
    m_registry = std::make_unique<AiQuestionRegistry>(
        [this]() { return QStringLiteral("card%1").arg(++m_next_id); }, m_clock->clock());
    m_registry->setSessionId(QStringLiteral("chat-1"));
    m_registry->setDeferSeconds([this]() { return m_defer_seconds; });
    m_registry->setEventSink([this](const AiAgentEvent& event) {
        QVERIFY2(m_folded.apply(event).has_value(), qPrintable(aiAgentEventType(event)));
        m_events.append(event);
    });
    m_registry->setSnapshotSink(
        [this](const AiOpenQuestionsSnapshot& snapshot) { m_snapshots.append(snapshot); });
    m_registry->setLateAnswerRoute(
        [this](const QString& user_input_id, const QString& text, const QString& display) {
            m_delivered.append({user_input_id, text, display});
        });
}

void TestAiQuestionDeferral::cleanup() {
    m_registry.reset();
    m_clock.reset();
}

QString TestAiQuestionDeferral::ask(const QString& origin,
                                    const QList<AiQuestion>& questions,
                                    bool deferrable) {
    const auto asked =
        m_registry->ask(AiQuestionAsk{.item_id = QStringLiteral("row-") + origin,
                                      .turn_id = QStringLiteral("t1"),
                                      .questions = questions,
                                      .origin = origin,
                                      .user_input_id = {},
                                      .deferrable = deferrable},
                        [this](const AiQuestionOutcome& outcome) { m_outcomes.append(outcome); });
    if (!asked) {
        QTest::qFail(qPrintable(asked.error()), __FILE__, __LINE__);
        return {};
    }
    return *asked;
}

qsizetype TestAiQuestionDeferral::count(const QString& type) const {
    qsizetype found = 0;
    for (const AiAgentEvent& event : m_events) {
        found += aiAgentEventType(event) == type ? 1 : 0;
    }
    return found;
}

std::optional<AiOpenQuestion> TestAiQuestionDeferral::shown(const QString& id) const {
    for (const AiOpenQuestion& card : m_registry->snapshot().questions) {
        if (card.user_input_id == id) {
            return card;
        }
    }
    return std::nullopt;
}

// ======================================================================
// Deferral
// ======================================================================

void TestAiQuestionDeferral::deferSetting_isKeptInTheAppFoldersSettings() {
    auto& config = sak::ConfigManager::instance();
    const QString key(kAiQuestionDeferSettingKey);
    config.remove(key);
    QCOMPARE(aiQuestionDeferSecondsSetting(), kAiQuestionDeferDefaultSeconds);
    aiStoreQuestionDeferSeconds(kAiQuestionDeferMaxSeconds * 2);
    QCOMPARE(config.getValue(key).toInt(), kAiQuestionDeferMaxSeconds);
    QCOMPARE(aiQuestionDeferSecondsSetting(), kAiQuestionDeferMaxSeconds);
    config.setValue(key, 3);  // a hand edit below the floor
    QCOMPARE(aiQuestionDeferSecondsSetting(), kAiQuestionDeferMinSeconds);
    config.setValue(key, QStringLiteral("soon"));
    QCOMPARE(aiQuestionDeferSecondsSetting(), kAiQuestionDeferDefaultSeconds);
    aiStoreQuestionDeferSeconds(0);
    QCOMPARE(aiQuestionDeferSecondsSetting(), 0);
    config.remove(key);
}

void TestAiQuestionDeferral::deferSetting_isClamped() {
    QCOMPARE(aiQuestionDeferSeconds(0), 0);
    QCOMPARE(aiQuestionDeferSeconds(1), kAiQuestionDeferMinSeconds);
    QCOMPARE(aiQuestionDeferSeconds(9), kAiQuestionDeferMinSeconds);
    QCOMPARE(aiQuestionDeferSeconds(90), 90);
    QCOMPARE(aiQuestionDeferSeconds(kAiQuestionDeferMaxSeconds + 1), kAiQuestionDeferMaxSeconds);
    QCOMPARE(aiQuestionDeferSeconds(-5), kAiQuestionDeferDefaultSeconds);
    QCOMPARE(kAiQuestionDeferSettingKey, QLatin1StringView("ai/questions.deferAfterSeconds"));
    // The registry applies the clamp to whatever the setting says.
    m_defer_seconds = 1;
    const QString id = ask(QStringLiteral("c1"));
    QCOMPARE(shown(id)->deadline_at_ms.value() - shown(id)->asked_at_ms,
             qint64{kAiQuestionDeferMinSeconds} * 1000);
}

void TestAiQuestionDeferral::aCardDefersAtItsDeadline() {
    const QString id = ask(QStringLiteral("c1"));
    QCOMPARE(shown(id)->state, AiOpenQuestionState::Waiting);
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000 - 1);
    QVERIFY(m_outcomes.isEmpty());
    m_clock->advance(1);
    QCOMPARE(m_outcomes.size(), 1);
    QCOMPARE(m_outcomes.front().end, AiQuestionEnd::Deferred);
    QCOMPARE(m_outcomes.front().user_input_id, id);
    const auto& settled = std::get<AiQuestionSettledEvent>(m_events.back());
    QCOMPARE(settled.outcome, QString(kAiQuestionOutcomeDeferred));
    QVERIFY(m_folded.pendingQuestions().isEmpty());
    // Still on the page, open, with when it deferred.
    QCOMPARE(shown(id)->state, AiOpenQuestionState::Open);
    QVERIFY(shown(id)->deferred_at_ms.has_value());
    QVERIFY(!m_registry->isOpen(id));
    QCOMPARE(m_registry->deferredCount(), qsizetype{1});
    QVERIFY(aiQuestionDeferralText(id).contains(QStringLiteral("Answer to your earlier question ") +
                                                id));
    m_clock->advance(qint64{kAiQuestionDeferMaxSeconds} * 1000);
    QCOMPARE(m_outcomes.size(), 1);  // deferred once
}

void TestAiQuestionDeferral::zeroSeconds_neverDefers_andARunsQuestionNeverDefers() {
    m_defer_seconds = 0;
    const QString model = ask(QStringLiteral("c1"));
    QVERIFY(!shown(model)->deadline_at_ms.has_value());
    m_defer_seconds = kAiQuestionDeferMinSeconds;
    const QString run = ask(QStringLiteral("run"),
                            {driveQuestion(QStringLiteral("r1"), QStringLiteral("Which account?"))},
                            false);
    QVERIFY(!shown(run)->deadline_at_ms.has_value());
    m_clock->advance(qint64{kAiQuestionDeferMaxSeconds} * 1000);
    QVERIFY(m_outcomes.isEmpty());
    QCOMPARE(m_clock->pending(), std::size_t{0});
    QVERIFY(m_registry->isOpen(model));
    QVERIFY(m_registry->isOpen(run));
}

void TestAiQuestionDeferral::aLateAnswer_isDeliveredOnce() {
    const QString id = ask(QStringLiteral("c1"));
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(m_registry->answer(id, chooseD()));
    // Handed over once; until the chat reports back, a second answer is refused.
    const auto second = m_registry->answer(id, chooseD());
    QCOMPARE(m_delivered.size(), 1);
    QVERIFY(!second);
    QCOMPARE(second.error().error, AiQuestionError::NotOpen);
    const auto& [card, text, display] = m_delivered.front();
    QCOMPARE(card, id);
    QVERIFY(text.startsWith(QStringLiteral("Answer to your earlier question ") + id));
    QVERIFY(text.contains(QStringLiteral("Which drive should be cleaned?")));
    QVERIFY(text.contains(aiQuestionAnsweredText(chooseD())));
    QCOMPARE(display, QStringLiteral("Answer to your earlier question: Drive"));
    QCOMPARE(shown(id)->state, AiOpenQuestionState::AnsweredLater);
    m_registry->lateAnswerDelivered(id, true);
    QCOMPARE(m_snapshots.back().questions.front().state, AiOpenQuestionState::AnsweredLater);
    QVERIFY(!shown(id).has_value());
    QCOMPARE(m_registry->answer(id, chooseD()).error().error, AiQuestionError::AlreadySettled);
    m_registry->lateAnswerDelivered(id, true);  // a stray second report changes nothing
    QCOMPARE(m_delivered.size(), 1);
    QCOMPARE(count(QStringLiteral("questionSettled")), qsizetype{1});  // the deferral only
}

void TestAiQuestionDeferral::aLateAnswerTheChatCannotTake_leavesTheCardOpen() {
    const QString id = ask(QStringLiteral("c1"));
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(m_registry->clarify(id, QStringLiteral("Use E:")));
    m_registry->lateAnswerDelivered(id, false);
    QCOMPARE(shown(id)->state, AiOpenQuestionState::Open);
    QVERIFY(m_registry->clarify(id, QStringLiteral("Use E:")));
    QVERIFY(std::get<1>(m_delivered.back())
                .contains(aiQuestionClarifiedText(QStringLiteral("Use E:"))));
    m_registry->lateAnswerDelivered(id, true);
    QVERIFY(!shown(id).has_value());
    // Without a chat to take it, a late answer is refused and the card stays open.
    const QString other =
        ask(QStringLiteral("c2"),
            {driveQuestion(QStringLiteral("q9"), QStringLiteral("Keep the files?"))});
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QCOMPARE(m_registry->decline(other).error().error, AiQuestionError::NotOpen);
    m_registry->setLateAnswerRoute({});
    QCOMPARE(m_registry->answer(other, chooseD(QStringLiteral("q9"))).error().error,
             AiQuestionError::NotDelivered);
    QCOMPARE(shown(other)->state, AiOpenQuestionState::Open);
}

// ======================================================================
// The same question asked again
// ======================================================================

void TestAiQuestionDeferral::askingTheSameThing_joinsTheWaitingCard() {
    const QString first = ask(QStringLiteral("c1"));
    AiQuestion respelled = driveQuestion(QStringLiteral("other-id"),
                                         QStringLiteral("  which DRIVE should be   cleaned?"));
    respelled.options = {AiQuestionOption{.label = QStringLiteral("d:"), .description = {}},
                         AiQuestionOption{.label = QStringLiteral("c:"), .description = {}}};
    const QString second = ask(QStringLiteral("c2"), {respelled});
    QCOMPARE(second, first);
    QCOMPARE(count(QStringLiteral("questionRequested")), qsizetype{1});  // shown once
    QCOMPARE(m_registry->openCount(), qsizetype{1});
    QVERIFY(m_registry->answer(first, chooseD()));
    QCOMPARE(m_outcomes.size(), 2);
    QCOMPARE(count(QStringLiteral("questionSettled")), qsizetype{1});
    QCOMPARE(m_outcomes.at(0).answers.front().question_id, QStringLiteral("q1"));
    // The second ask hears the answer on its own id and spelling.
    QCOMPARE(m_outcomes.at(1).answers.front().question_id, QStringLiteral("other-id"));
    QCOMPARE(m_outcomes.at(1).answers.front().selected_label,
             std::optional<QString>(QStringLiteral("d:")));
    // Withdrawing one ask of a shared card leaves the card to the other.
    const QString shared =
        ask(QStringLiteral("c3"),
            {driveQuestion(QStringLiteral("k1"), QStringLiteral("Keep the files?"))});
    QCOMPARE(ask(QStringLiteral("c4"),
                 {driveQuestion(QStringLiteral("k2"), QStringLiteral("Keep the files?"))}),
             shared);
    QCOMPARE(m_registry->withdrawOrigin(QStringLiteral("c3"), QStringLiteral("Stop")),
             qsizetype{1});
    QVERIFY(m_registry->isOpen(shared));
    QCOMPARE(m_outcomes.back().end, AiQuestionEnd::Withdrawn);
    QCOMPARE(m_outcomes.back().origin, QStringLiteral("c3"));
    QCOMPARE(m_registry->withdrawOrigin(QStringLiteral("c4"), QStringLiteral("Stop")),
             qsizetype{1});
    QVERIFY(!m_registry->isOpen(shared));
}

void TestAiQuestionDeferral::reaskingAnOpenCard_showsItAgain_andAnswersOnReask() {
    const QString id = ask(QStringLiteral("c1"));
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QCOMPARE(ask(QStringLiteral("c2"), {driveQuestion(QStringLiteral("q2"))}), id);
    const auto& again = std::get<AiQuestionRequestedEvent>(m_events.back());
    QCOMPARE(again.user_input_id, id);
    QCOMPARE(again.is_replayed, std::optional<bool>(true));
    QCOMPARE(shown(id)->state, AiOpenQuestionState::Waiting);
    QVERIFY(shown(id)->deadline_at_ms.has_value());
    QVERIFY(m_registry->answer(id, chooseD()));
    QCOMPARE(m_snapshots.back().questions.front().state, AiOpenQuestionState::AnsweredOnReask);
    QCOMPARE(m_outcomes.back().end, AiQuestionEnd::Answered);
    QCOMPARE(m_outcomes.back().answers.front().question_id, QStringLiteral("q2"));
    QVERIFY(m_delivered.isEmpty());  // the waiting call reads it; nothing is delivered late
}

// ======================================================================
// The open cards: cap, reminders, dismissal
// ======================================================================

void TestAiQuestionDeferral::aTwentyFirstOpenCard_expiresTheOldest() {
    QStringList ids;
    for (qsizetype index = 0; index <= kAiMaxOpenQuestionCards; ++index) {
        ids.append(
            ask(QStringLiteral("c%1").arg(index),
                {driveQuestion(QStringLiteral("q"), QStringLiteral("Question %1?").arg(index))}));
        m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    }
    QCOMPARE(m_registry->deferredCount(), kAiMaxOpenQuestionCards);
    QVERIFY(!shown(ids.front()).has_value());
    QCOMPARE(m_registry->answer(ids.front(), chooseD(QStringLiteral("q"))).error().error,
             AiQuestionError::AlreadySettled);
    QVERIFY(shown(ids.back()).has_value());
}

void TestAiQuestionDeferral::turnEnds_remindTheOldestOpenCardTwice() {
    const QString older = ask(QStringLiteral("c1"));
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(!m_registry->endTurn(true));  // an approval waits: no reminder
    QCOMPARE(shown(older)->reminders, qint64{0});
    QVERIFY(m_registry->endTurn(false));
    QVERIFY(m_registry->endTurn(false));
    QCOMPARE(shown(older)->reminders, kAiQuestionRemindersMax);
    QVERIFY(!m_registry->endTurn(false));
    QCOMPARE(shown(older)->reminders, kAiQuestionRemindersMax);
}

void TestAiQuestionDeferral::aDismissedCard_tellsTheModelOnce() {
    const QString id = ask(QStringLiteral("c1"));
    QCOMPARE(m_registry->dismiss(id).error().error, AiQuestionError::NotOpen);  // still waiting
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    QVERIFY(m_registry->dismiss(id));
    QCOMPARE(shown(id)->state, AiOpenQuestionState::Dismissed);
    QCOMPARE(m_registry->answer(id, chooseD()).error().error, AiQuestionError::NotOpen);
    QCOMPARE(m_registry->dismissalNotes(), aiQuestionDismissedText(id));
    // A message claims it; no other message carries it while the first has not reached a request.
    const AiDismissalClaim claim = m_registry->claimDismissals();
    QCOMPARE(claim.user_input_ids, QStringList{id});
    QCOMPARE(claim.notes, QStringList{aiQuestionDismissedText(id)});
    QVERIFY(m_registry->claimDismissals().isEmpty());
    QVERIFY(m_registry->dismissalNotes().isEmpty());
    // That message was taken back: the next one carries it.
    m_registry->releaseDismissals(claim);
    const AiDismissalClaim again = m_registry->claimDismissals();
    QCOMPARE(again.user_input_ids, QStringList{id});
    // It reached a request: the card is gone for good.
    m_registry->commitDismissals(again);
    QVERIFY(!shown(id).has_value());
    QVERIFY(m_registry->claimDismissals().isEmpty());
    QCOMPARE(m_registry->dismiss(id).error().error, AiQuestionError::AlreadySettled);
}

void TestAiQuestionDeferral::aCardShownAgain_isFoldedOutsideARunningTurn() {
    // A deferred card asked again is shown again, and the chat folds questionRequested whether a
    // turn runs or not; a turn's end reminds through the snapshot only, never the transcript.
    AiConversation idle;
    QVERIFY(!idle.runningTurnId().has_value());
    QVERIFY(idle.apply(AiQuestionRequestedEvent{.user_input_id = QStringLiteral("c"),
                                                .item_id = QStringLiteral("row"),
                                                .questions = {driveQuestion()},
                                                .is_replayed = {}}));
    QVERIFY(idle.apply(AiQuestionSettledEvent{.user_input_id = QStringLiteral("c"),
                                              .outcome = QString(kAiQuestionOutcomeDeferred),
                                              .answers = {},
                                              .clarification = {}}));
    QVERIFY(idle.apply(AiQuestionRequestedEvent{.user_input_id = QStringLiteral("c"),
                                                .item_id = QStringLiteral("row"),
                                                .questions = {driveQuestion()},
                                                .is_replayed = true}));
    const QString id = ask(QStringLiteral("c1"));
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    const qsizetype events = m_events.size();
    QVERIFY(m_registry->endTurn(false));
    QCOMPARE(m_events.size(), events);
    QCOMPARE(shown(id)->reminders, qint64{1});
}

void TestAiQuestionDeferral::theSnapshotMessage_hasTheReferencesShape() {
    const QString id = ask(QStringLiteral("c1"));
    m_clock->advance(qint64{kAiQuestionDeferDefaultSeconds} * 1000);
    const QJsonObject message = aiOpenQuestionsMessageJson(m_registry->snapshot());
    QCOMPARE(message.value(QStringLiteral("type")).toString(), QStringLiteral("openQuestions"));
    const QJsonObject snapshot = message.value(QStringLiteral("snapshot")).toObject();
    QCOMPARE(snapshot.value(QStringLiteral("sessionId")).toString(), QStringLiteral("chat-1"));
    const QJsonObject card =
        snapshot.value(QStringLiteral("questions")).toArray().first().toObject();
    QCOMPARE(card.value(QStringLiteral("userInputId")).toString(), id);
    QCOMPARE(card.value(QStringLiteral("state")).toString(), QStringLiteral("open"));
    QCOMPARE(card.value(QStringLiteral("backend")).toString(), QStringLiteral("modelApi"));
    QCOMPARE(card.value(QStringLiteral("turnId")).toString(), QStringLiteral("t1"));
    QVERIFY(card.value(QStringLiteral("deferredAt")).isDouble());
    QVERIFY(card.value(QStringLiteral("deadlineAt")).isDouble());
    QCOMPARE(card.value(QStringLiteral("reminders")).toInt(), 0);
    QCOMPARE(card.value(QStringLiteral("questions"))
                 .toArray()
                 .first()
                 .toObject()
                 .value(QStringLiteral("id"))
                 .toString(),
             QStringLiteral("q1"));
    for (const QString& key : {QStringLiteral("sessionId"),
                               QStringLiteral("itemId"),
                               QStringLiteral("key"),
                               QStringLiteral("askedAt")}) {
        QVERIFY2(card.contains(key), qPrintable(key));
    }
    QVERIFY(!m_snapshots.isEmpty());  // the sink heard every change
}

void TestAiQuestionDeferral::keysAndMappedAnswers_ignoreIdsAndSpelling() {
    AiQuestion a = driveQuestion(QStringLiteral("a"));
    AiQuestion b = driveQuestion(QStringLiteral("b"),
                                 QStringLiteral("WHICH drive should be cleaned?  "));
    b.header = QStringLiteral("Other header");
    b.options = {AiQuestionOption{.label = QStringLiteral(" D: "), .description = {}},
                 AiQuestionOption{.label = QStringLiteral("c:"),
                                  .description = QStringLiteral("system")}};
    QCOMPARE(aiQuestionKey({a}), aiQuestionKey({b}));
    QVERIFY(aiQuestionKey({a}) !=
            aiQuestionKey({driveQuestion(QStringLiteral("a"), QStringLiteral("Which disk?"))}));
    const auto mapped = aiAnswersForAsk({a}, chooseD(QStringLiteral("a")), {b});
    QVERIFY(mapped);
    QCOMPARE(mapped->front().question_id, QStringLiteral("b"));
    QCOMPARE(mapped->front().selected_label, std::optional<QString>(QStringLiteral(" D: ")));
    QVERIFY(!aiAnswersForAsk({a}, chooseD(QStringLiteral("a")), {a, b}));
}

QTEST_GUILESS_MAIN(TestAiQuestionDeferral)
#include "test_ai_question_deferral.moc"
