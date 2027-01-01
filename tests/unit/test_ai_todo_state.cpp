// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_todo_state.cpp
/// @brief A chat's task list (AiTodoState, aiParseTodoWriteArguments): todo_write's arguments as
/// the model sends them (the strict schema's empty present-tense form included), the item rules
/// (statuses pending, inProgress and completed only; text bounds; the list's size), the list
/// replaced wholesale with one todoChanged event, a refused list leaving the old one standing, and
/// the model's summary ("N tasks").

#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_todo_state.h"
#include "sak/ai/ai_harness_constants.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

using namespace sak::ai;

namespace {

QString todoJson(const QJsonArray& items) {
    return QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("items"), items}}).toJson());
}

QJsonObject wireItem(const QString& text, const QString& status, const QString& active = {}) {
    return QJsonObject{{QStringLiteral("text"), text},
                       {QStringLiteral("status"), status},
                       {QStringLiteral("activeForm"), active}};
}

AiTodoItem item(const QString& text, QLatin1StringView status) {
    return AiTodoItem{.text = text, .status = QString(status), .active_form = {}};
}

}  // namespace

class TestAiTodoState : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void arguments_parseAsTheModelSendsThem();
    void argumentsThatAreNotTheShape_areRefused();
    void anUnknownStatusIsRefused();
    void textAndListBounds_areKept();
    void replace_setsTheWholeListAndSaysSo();
    void aRefusedList_leavesTheOldOneStanding();
    void summary_isTheReferences();
};

void TestAiTodoState::arguments_parseAsTheModelSendsThem() {
    const auto parsed = aiParseTodoWriteArguments(todoJson({
        wireItem(QStringLiteral("Check the disk"), QStringLiteral("completed")),
        wireItem(QStringLiteral("Clean temp files"),
                 QStringLiteral("inProgress"),
                 QStringLiteral("Cleaning temp files")),
        wireItem(QStringLiteral("Reboot"), QStringLiteral("pending")),
    }));
    QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error()));
    QCOMPARE(parsed->size(), 3);
    QVERIFY(!parsed->at(0).active_form.has_value());  // the strict schema's "" means none
    QCOMPARE(parsed->at(1).active_form,
             std::optional<QString>(QStringLiteral("Cleaning temp files")));
    QCOMPARE(parsed->at(2).status, QString(kAiTodoStatusPending));
    // An empty list is a valid list: everything is done or dropped.
    QVERIFY(aiParseTodoWriteArguments(todoJson({})));
    // A wire that is not strict may leave the present-tense form out.
    QVERIFY(aiParseTodoWriteArguments(
        QStringLiteral("{\"items\":[{\"text\":\"Reboot\",\"status\":\"pending\"}]}")));
}

void TestAiTodoState::argumentsThatAreNotTheShape_areRefused() {
    QCOMPARE(aiParseTodoWriteArguments(QStringLiteral("{oops")).error(),
             QStringLiteral("invalid task list"));
    QVERIFY(!aiParseTodoWriteArguments(QStringLiteral("{\"items\":{}}")));
    QVERIFY(!aiParseTodoWriteArguments(QStringLiteral("{\"items\":[{\"text\":\"x\"}]}")));
    QVERIFY(!aiParseTodoWriteArguments(QStringLiteral("{\"items\":[3]}")));
    QVERIFY(!aiParseTodoWriteArguments(
        QStringLiteral("{\"items\":[{\"text\":\"x\",\"status\":\"pending\",\"activeForm\":7}]}")));
}

void TestAiTodoState::anUnknownStatusIsRefused() {
    QVERIFY(aiValidateTodoItems({item(QStringLiteral("a"), kAiTodoStatusInProgress)}));
    const auto refused = aiValidateTodoItems({AiTodoItem{
        .text = QStringLiteral("a"), .status = QStringLiteral("done"), .active_form = {}}});
    QVERIFY(!refused);
    QVERIFY(refused.error().contains(QStringLiteral("'done'")));
    QVERIFY(!aiValidateTodoItems({AiTodoItem{
        .text = QStringLiteral("a"), .status = QStringLiteral("in_progress"), .active_form = {}}}));
}

void TestAiTodoState::textAndListBounds_areKept() {
    QVERIFY(!aiValidateTodoItems({item(QStringLiteral("  "), kAiTodoStatusPending)}));
    QVERIFY(aiValidateTodoItems(
        {item(QString(kAiTodoTextMaxChars, QLatin1Char('x')), kAiTodoStatusPending)}));
    QVERIFY(!aiValidateTodoItems(
        {item(QString(kAiTodoTextMaxChars + 1, QLatin1Char('x')), kAiTodoStatusPending)}));
    AiTodoItem long_form = item(QStringLiteral("a"), kAiTodoStatusInProgress);
    long_form.active_form = QString(kAiTodoTextMaxChars + 1, QLatin1Char('x'));
    QVERIFY(!aiValidateTodoItems({long_form}));
    QList<AiTodoItem> many;
    for (qsizetype index = 0; index < kAiMaxTodoItems; ++index) {
        many.append(item(QStringLiteral("t%1").arg(index), kAiTodoStatusPending));
    }
    QVERIFY(aiValidateTodoItems(many));
    many.append(item(QStringLiteral("one more"), kAiTodoStatusPending));
    QVERIFY(!aiValidateTodoItems(many));
}

void TestAiTodoState::replace_setsTheWholeListAndSaysSo() {
    AiTodoState state;
    AiConversation folded;
    const QList<AiTodoItem> first{item(QStringLiteral("a"), kAiTodoStatusPending),
                                  item(QStringLiteral("b"), kAiTodoStatusPending)};
    const auto changed = state.replace(first);
    QVERIFY(changed);
    QVERIFY(changed->items == first);
    QVERIFY(folded.apply(*changed));
    const QList<AiTodoItem> second{item(QStringLiteral("b"), kAiTodoStatusCompleted)};
    const auto replaced = state.replace(second);
    QVERIFY(replaced);
    QVERIFY(folded.apply(*replaced));
    QVERIFY(state.items() == second);  // replaced wholesale, never merged
    QVERIFY(folded.todos() == second);
}

void TestAiTodoState::aRefusedList_leavesTheOldOneStanding() {
    AiTodoState state;
    const QList<AiTodoItem> list{item(QStringLiteral("a"), kAiTodoStatusPending)};
    QVERIFY(state.replace(list));
    QVERIFY(!state.replace({AiTodoItem{
        .text = QStringLiteral("b"), .status = QStringLiteral("x"), .active_form = {}}}));
    QVERIFY(state.items() == list);
}

void TestAiTodoState::summary_isTheReferences() {
    QCOMPARE(aiTodoWriteSummary(3), QStringLiteral("3 tasks"));
    QCOMPARE(aiTodoWriteSummary(0), QStringLiteral("0 tasks"));
}

QTEST_GUILESS_MAIN(TestAiTodoState)
#include "test_ai_todo_state.moc"
