// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_question_registry.cpp
/// @brief The chat's question cards (AiQuestionRegistry): a card is asked once and shown with
/// questionRequested; it settles exactly once, by the user's answer, explanation or decline or by
/// its asker's withdrawal, with one questionSettled and then one callback; each id takes one
/// decision, so a second answer, an unknown id and a reused id are refused with their own errors;
/// an answer the rules refuse leaves the card open; withdrawals close one card, an asker's cards,
/// or all of them, in the order they were shown; a fresh registry (a chat restored after a
/// restart) knows no card. Every event is folded by a conversation reducer as it comes.

#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_question_registry.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/ai_harness_constants.h"

#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;

namespace {

AiQuestion driveQuestion(const QString& id = QStringLiteral("q1")) {
    return AiQuestion{
        .id = id,
        .header = QStringLiteral("Drive"),
        .question = QStringLiteral("Which drive should be cleaned?"),
        .selection = AiQuestionSelection{.mode = QString(kAiQuestionSelectionSingle),
                                         .min_selections = {},
                                         .max_selections = {}},
        .options = {AiQuestionOption{.label = QStringLiteral("C:"), .description = {}},
                    AiQuestionOption{.label = QStringLiteral("D:"), .description = {}}},
    };
}

QList<AiQuestionAnswer> chooseD() {
    return {AiQuestionAnswer{.question_id = QStringLiteral("q1"),
                             .selected_label = QStringLiteral("D:"),
                             .selected_labels = {},
                             .free_text = {}}};
}

}  // namespace

class TestAiQuestionRegistry : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void askShowsTheCard();
    void eachCardSettlesExactlyOnce();
    void clarifyAndDecline_settleWithTheirOutcomes();
    void aRefusedAnswer_leavesTheCardOpen();
    void anUnknownIdIsRefused();
    void aSettledIdIsNeverReused();
    void withdrawals_closeCardsInTheOrderShown();
    void aFreshRegistry_knowsNoCardFromBeforeARestart();
    void invalidQuestionsAndTooManyCards_areRefusedBeforeAnythingIsShown();
    void theAskerHearsAfterThePage();

private:
    [[nodiscard]] QString ask(const QString& origin = QStringLiteral("call1"),
                              const QString& id = QString());
    [[nodiscard]] QStringList types() const;

    std::unique_ptr<AiQuestionRegistry> m_registry;
    AiConversation m_folded;
    QList<AiAgentEvent> m_events;
    QList<AiQuestionOutcome> m_outcomes;
    int m_next_id{0};
};

void TestAiQuestionRegistry::init() {
    m_next_id = 0;
    m_events.clear();
    m_outcomes.clear();
    m_folded = AiConversation{};
    m_registry = std::make_unique<AiQuestionRegistry>(
        [this]() { return QStringLiteral("card%1").arg(++m_next_id); });
    m_registry->setEventSink([this](const AiAgentEvent& event) {
        QVERIFY2(m_folded.apply(event).has_value(), qPrintable(aiAgentEventType(event)));
        m_events.append(event);
    });
}

void TestAiQuestionRegistry::cleanup() {
    m_registry.reset();
}

QString TestAiQuestionRegistry::ask(const QString& origin, const QString& id) {
    const auto asked =
        m_registry->ask(AiQuestionAsk{.item_id = QStringLiteral("row-") + origin,
                                      .turn_id = {},
                                      .questions = {driveQuestion()},
                                      .origin = origin,
                                      .user_input_id = id},
                        [this](const AiQuestionOutcome& outcome) { m_outcomes.append(outcome); });
    if (!asked) {
        QTest::qFail(qPrintable(QStringLiteral("ask refused: ") + asked.error()),
                     __FILE__,
                     __LINE__);
        return {};
    }
    return *asked;
}

QStringList TestAiQuestionRegistry::types() const {
    QStringList out;
    for (const AiAgentEvent& event : m_events) {
        out.append(aiAgentEventType(event));
    }
    return out;
}

void TestAiQuestionRegistry::askShowsTheCard() {
    const QString id = ask();
    QCOMPARE(id, QStringLiteral("card1"));
    QCOMPARE(types(), QStringList{QStringLiteral("questionRequested")});
    const auto& requested = std::get<AiQuestionRequestedEvent>(m_events.front());
    QCOMPARE(requested.user_input_id, id);
    QCOMPARE(requested.item_id, QStringLiteral("row-call1"));
    QVERIFY(requested.questions == QList<AiQuestion>{driveQuestion()});
    QVERIFY(m_registry->isOpen(id));
    QVERIFY(m_registry->openCard(id).has_value());
    QVERIFY(m_folded.pendingQuestions().contains(id));
    QVERIFY(m_outcomes.isEmpty());
}

void TestAiQuestionRegistry::eachCardSettlesExactlyOnce() {
    const QString id = ask();
    QVERIFY(m_registry->answer(id, chooseD()));
    const auto again = m_registry->answer(id, chooseD());
    QVERIFY(!again);
    QCOMPARE(again.error().error, AiQuestionError::AlreadySettled);
    QVERIFY(!m_registry->clarify(id, QStringLiteral("other")));
    QVERIFY(!m_registry->decline(id));
    QVERIFY(!m_registry->withdraw(id, QStringLiteral("Stop")));
    QCOMPARE(types(),
             (QStringList{QStringLiteral("questionRequested"), QStringLiteral("questionSettled")}));
    QCOMPARE(m_outcomes.size(), 1);
    QCOMPARE(m_outcomes.front().end, AiQuestionEnd::Answered);
    QVERIFY(m_outcomes.front().answers == chooseD());
    QCOMPARE(m_outcomes.front().origin, QStringLiteral("call1"));
    const auto& settled = std::get<AiQuestionSettledEvent>(m_events.back());
    QCOMPARE(settled.user_input_id, id);
    QCOMPARE(settled.outcome, QString(kAiQuestionOutcomeAnswered));
    QVERIFY(settled.answers == chooseD());
    QVERIFY(!m_registry->isOpen(id));
    QVERIFY(m_folded.pendingQuestions().isEmpty());
}

void TestAiQuestionRegistry::clarifyAndDecline_settleWithTheirOutcomes() {
    const QString first = ask(QStringLiteral("call1"));
    const QString second = ask(QStringLiteral("call2"));
    QVERIFY(m_registry->clarify(first, QStringLiteral("  Neither; use E:  ")));
    QVERIFY(m_registry->decline(second));
    QCOMPARE(m_outcomes.size(), 2);
    QCOMPARE(m_outcomes.at(0).end, AiQuestionEnd::Clarified);
    QCOMPARE(m_outcomes.at(0).clarification, QStringLiteral("Neither; use E:"));
    QCOMPARE(m_outcomes.at(1).end, AiQuestionEnd::Declined);
    const auto& clarified = std::get<AiQuestionSettledEvent>(m_events.at(2));
    QCOMPARE(clarified.outcome, QString(kAiQuestionOutcomeClarified));
    QCOMPARE(clarified.clarification, std::optional<QString>(QStringLiteral("Neither; use E:")));
    QVERIFY(clarified.answers.isEmpty());
    const auto& declined = std::get<AiQuestionSettledEvent>(m_events.at(3));
    QCOMPARE(declined.outcome, QString(kAiQuestionOutcomeCancelled));
}

void TestAiQuestionRegistry::aRefusedAnswer_leavesTheCardOpen() {
    const QString id = ask();
    const auto wrong = m_registry->answer(id,
                                          {AiQuestionAnswer{.question_id = QStringLiteral("q1"),
                                                            .selected_label = QStringLiteral("Z:"),
                                                            .selected_labels = {},
                                                            .free_text = {}}});
    QVERIFY(!wrong);
    QCOMPARE(wrong.error().error, AiQuestionError::AnswerNotAccepted);
    QVERIFY(
        wrong.error().message.startsWith(aiQuestionErrorText(AiQuestionError::AnswerNotAccepted)));
    const auto empty = m_registry->clarify(id, QStringLiteral("   "));
    QVERIFY(!empty);
    QCOMPARE(empty.error().error, AiQuestionError::ClarificationNotAccepted);
    QVERIFY(m_registry->isOpen(id));
    QVERIFY(m_outcomes.isEmpty());
    QCOMPARE(types(), QStringList{QStringLiteral("questionRequested")});
    QVERIFY(m_registry->answer(id, chooseD()));  // the corrected answer is taken
    QCOMPARE(m_outcomes.size(), 1);
}

void TestAiQuestionRegistry::anUnknownIdIsRefused() {
    const auto refused = m_registry->answer(QStringLiteral("never-asked"), chooseD());
    QVERIFY(!refused);
    QCOMPARE(refused.error().error, AiQuestionError::UnknownQuestion);
    QCOMPARE(refused.error().message, aiQuestionErrorText(AiQuestionError::UnknownQuestion));
    QVERIFY(m_events.isEmpty());
}

void TestAiQuestionRegistry::aSettledIdIsNeverReused() {
    const QString id = ask(QStringLiteral("flow-run"), QStringLiteral("flow-q1"));
    QCOMPARE(id, QStringLiteral("flow-q1"));
    QVERIFY(m_registry->decline(id));
    // The same id asked again (a replayed workflow question) is refused, and nothing is shown.
    const auto reused =
        m_registry->ask(AiQuestionAsk{.item_id = QStringLiteral("row"),
                                      .turn_id = {},
                                      .questions = {driveQuestion()},
                                      .origin = QStringLiteral("flow-run"),
                                      .user_input_id = id},
                        [this](const AiQuestionOutcome& outcome) { m_outcomes.append(outcome); });
    QVERIFY(!reused);
    QVERIFY(!m_registry->isOpen(id));
    QCOMPARE(m_registry->answer(id, chooseD()).error().error, AiQuestionError::AlreadySettled);
    // An id still open is refused too.
    const QString open = ask(QStringLiteral("flow-run"), QStringLiteral("flow-q2"));
    QVERIFY(!m_registry->ask(AiQuestionAsk{.item_id = QStringLiteral("row"),
                                           .turn_id = {},
                                           .questions = {driveQuestion()},
                                           .origin = QStringLiteral("flow-run"),
                                           .user_input_id = open},
                             [](const AiQuestionOutcome&) {}));
    QCOMPARE(types().count(QStringLiteral("questionRequested")), 2);
    QCOMPARE(m_outcomes.size(), 1);
}

void TestAiQuestionRegistry::withdrawals_closeCardsInTheOrderShown() {
    const QString a1 = ask(QStringLiteral("a"));
    const QString b1 = ask(QStringLiteral("b"));
    const QString a2 = ask(QStringLiteral("a"));
    const QString c1 = ask(QStringLiteral("c"));
    QCOMPARE(m_registry->withdrawOrigin(QStringLiteral("a"), QStringLiteral("run stopped")),
             qsizetype{2});
    QCOMPARE(m_outcomes.size(), 2);
    QCOMPARE(m_outcomes.at(0).user_input_id, a1);
    QCOMPARE(m_outcomes.at(1).user_input_id, a2);
    QCOMPARE(m_outcomes.at(0).end, AiQuestionEnd::Withdrawn);
    QCOMPARE(m_outcomes.at(0).reason, QStringLiteral("run stopped"));
    QCOMPARE(m_registry->openOrigin(b1), std::optional<QString>(QStringLiteral("b")));
    QVERIFY(!m_registry->openOrigin(a1).has_value());
    QVERIFY(m_registry->withdraw(b1, QStringLiteral("Stop")));
    QVERIFY(!m_registry->withdraw(b1, QStringLiteral("Stop")));
    QCOMPARE(m_registry->withdrawAll(QStringLiteral("chat closed")), qsizetype{1});
    QCOMPARE(m_outcomes.back().user_input_id, c1);
    QCOMPARE(m_registry->openCount(), qsizetype{0});
    QCOMPARE(types().count(QStringLiteral("questionSettled")), 4);
    for (const AiAgentEvent& event : m_events) {
        if (const auto* settled = std::get_if<AiQuestionSettledEvent>(&event)) {
            QCOMPARE(settled->outcome, QString(kAiQuestionOutcomeCancelled));
        }
    }
}

void TestAiQuestionRegistry::aFreshRegistry_knowsNoCardFromBeforeARestart() {
    const QString id = ask();
    QVERIFY(m_registry->isOpen(id));
    // The chat restored after a restart gets a new registry: the old card is not open there.
    AiQuestionRegistry restored;
    QCOMPARE(restored.openCount(), qsizetype{0});
    QCOMPARE(restored.answer(id, chooseD()).error().error, AiQuestionError::UnknownQuestion);
    QCOMPARE(restored.decline(id).error().error, AiQuestionError::UnknownQuestion);
}

void TestAiQuestionRegistry::invalidQuestionsAndTooManyCards_areRefusedBeforeAnythingIsShown() {
    AiQuestion bad = driveQuestion();
    bad.selection.mode = QStringLiteral("ranked");
    QVERIFY(!m_registry->ask(AiQuestionAsk{.item_id = QStringLiteral("row"),
                                           .turn_id = {},
                                           .questions = {bad},
                                           .origin = QStringLiteral("x"),
                                           .user_input_id = {}},
                             [](const AiQuestionOutcome&) {}));
    QVERIFY(m_events.isEmpty());
    for (qsizetype index = 0; index < kAiMaxPendingQuestions; ++index) {
        (void)ask(QStringLiteral("o%1").arg(index));
    }
    QVERIFY(!m_registry->ask(AiQuestionAsk{.item_id = QStringLiteral("row"),
                                           .turn_id = {},
                                           .questions = {driveQuestion()},
                                           .origin = QStringLiteral("one-too-many"),
                                           .user_input_id = {}},
                             [](const AiQuestionOutcome&) {}));
    QCOMPARE(m_registry->openCount(), kAiMaxPendingQuestions);
}

void TestAiQuestionRegistry::theAskerHearsAfterThePage() {
    QStringList order;
    m_registry->setEventSink(
        [&order](const AiAgentEvent& event) { order.append(aiAgentEventType(event)); });
    const auto asked = m_registry->ask(
        AiQuestionAsk{.item_id = QStringLiteral("row"),
                      .turn_id = {},
                      .questions = {driveQuestion()},
                      .origin = QStringLiteral("call1"),
                      .user_input_id = {}},
        [this, &order](const AiQuestionOutcome& outcome) {
            order.append(QStringLiteral("asker"));
            // Settled before the asker hears: a decision from inside the callback is refused.
            QCOMPARE(m_registry->answer(outcome.user_input_id, chooseD()).error().error,
                     AiQuestionError::AlreadySettled);
        });
    QVERIFY(asked);
    QVERIFY(m_registry->answer(*asked, chooseD()));
    QCOMPARE(order,
             (QStringList{QStringLiteral("questionRequested"),
                          QStringLiteral("questionSettled"),
                          QStringLiteral("asker")}));
}

QTEST_GUILESS_MAIN(TestAiQuestionRegistry)
#include "test_ai_question_registry.moc"
