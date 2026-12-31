// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_compaction_history.cpp
/// @brief What a compaction does to the turn history (ai_compaction_history.h): the compaction
/// record round-trips through turns.jsonl's codec and a plain replay never sends it; the history a
/// request is sent replaces everything before the latest record with its summary and the kept
/// turns, applies records in order (a later one never brings back what an earlier one
/// summarized), keeps whole trailing turns within the tail budget and never the oldest turn alone,
/// stops at an untagged record, refuses a fork cut before the latest compaction, plans the summary
/// request (prompt, update prompt, tail note, open todos only) and has nothing to compact right
/// after a compaction. The prompts present S.A.K.'s AI Assistant and never the reference harness
/// (D-C18).

#include "sak/ai/agent/ai_compaction_history.h"
#include "sak/ai/ai_harness_constants.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QtTest/QtTest>

using namespace sak::ai;

namespace {

/// Characters of a user message that make one turn about 1,000 tokens.
constexpr qsizetype kTurnChars = 4000;

TurnItem item(TurnItemKind kind, const QString& turn, const QString& text = {}) {
    TurnItem made;
    made.kind = kind;
    made.turn_id = turn;
    made.text = text;
    return made;
}

TurnItem user(const QString& turn, const QString& text) {
    return item(TurnItemKind::UserMessage, turn, text);
}

TurnItem reply(const QString& turn, const QString& text) {
    return item(TurnItemKind::AssistantText, turn, text);
}

TurnItem record(const QString& text, const QString& kept_from) {
    TurnItem made = item(TurnItemKind::Compaction, QString(kAiCompactionTurnId), text);
    made.kept_from_turn_id = kept_from;
    return made;
}

/// Turns T1..T<count>, each a user message of kTurnChars and a short reply.
QVector<TurnItem> turns(int count) {
    QVector<TurnItem> items;
    for (int index = 1; index <= count; ++index) {
        const QString turn = QStringLiteral("T%1").arg(index);
        items.append(user(turn, QString(kTurnChars, QLatin1Char('x'))));
        items.append(reply(turn, QStringLiteral("ok")));
    }
    return items;
}

QStringList turnIdsOf(const QVector<TurnItem>& items) {
    QStringList ids;
    for (const TurnItem& entry : items) {
        ids.append(entry.turn_id);
    }
    return ids;
}

/// The harness product's name in its hyphenated, spaced, underscored and run-together forms,
/// assembled from parts as scripts/check_branding.ps1 matches it, so this file does not name it.
QRegularExpression harnessProductName() {
    const QString product = QStringLiteral("mu") + QStringLiteral("se") + QStringLiteral("[-_ ]?") +
                            QStringLiteral("spa") + QStringLiteral("rk") +
                            QStringLiteral("[-_ ]?") + QStringLiteral("co") + QStringLiteral("de");
    return QRegularExpression(product, QRegularExpression::CaseInsensitiveOption);
}

}  // namespace

class TestAiCompactionHistory : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theRecordRoundTripsAndAPlainReplayNeverSendsIt();
    void aKeptFromTurnThatIsNotTextOrNotOnACompactionIsRefused();
    void aHistoryNeverCompactedIsUnchanged();
    void theLatestRecordReplacesWhatCameBeforeIt();
    void aLaterRecordNeverBringsBackWhatAnEarlierOneSummarized();
    void theTailKeepsWholeTrailingTurnsWithinItsBudget();
    void theTailNeverKeepsTheOldestTurnAloneBeforeTheFirstCompaction();
    void theTailStopsAtAnUntaggedRecord();
    void nothingToCompactRightAfterACompaction();
    void theSummaryBudgetScalesWithTheWindow();
    void aForkCutBeforeTheLatestCompactionIsRefused();
    void thePlanCarriesThePromptTheTailNoteAndTheOpenTodos();
    void anUpdatePlanSaysSoAndTheFollowupCarriesEveryTodo();
    void thePromptsPresentSaksAssistantAndNotTheHarness();
};

void TestAiCompactionHistory::theRecordRoundTripsAndAPlainReplayNeverSendsIt() {
    const TurnItem made = record(QStringLiteral("summary text"), QStringLiteral("T3"));
    const auto decoded = TurnItem::fromJson(made.toJson());
    QVERIFY(decoded.has_value());
    QCOMPARE(decoded->kind, TurnItemKind::Compaction);
    QCOMPARE(decoded->text, made.text);
    QCOMPARE(decoded->kept_from_turn_id, QStringLiteral("T3"));
    QCOMPARE(decoded->turn_id, QString(kAiCompactionTurnId));
    // A record without its summary is refused, never guessed.
    const auto empty = TurnItem::fromJson(record(QString(), QString()).toJson());
    QVERIFY(!empty.has_value());
    QVERIFY(empty.error().contains(QStringLiteral("compaction turn item has no text")));
    const QVector<OpenAIHistoryItem> plain = TurnHistoryStore::replay(
        {user(QStringLiteral("T1"), QStringLiteral("hi")), made}, QString(), QString());
    QCOMPARE(plain.size(), qsizetype{1});
    QCOMPARE(plain.first().text, QStringLiteral("hi"));
}

void TestAiCompactionHistory::aKeptFromTurnThatIsNotTextOrNotOnACompactionIsRefused() {
    // A corrupt record must never read as "nothing kept": that would change what a replay sends.
    QJsonObject corrupt = record(QStringLiteral("summary"), QStringLiteral("T3")).toJson();
    corrupt.insert(QStringLiteral("kept_from_turn"), 5);
    const auto not_text = TurnItem::fromJson(corrupt);
    QVERIFY(!not_text.has_value());
    QCOMPARE(not_text.error(),
             QStringLiteral("compaction turn item has a kept_from_turn that is not text"));
    QJsonObject message = user(QStringLiteral("T1"), QStringLiteral("hi")).toJson();
    message.insert(QStringLiteral("kept_from_turn"), QStringLiteral("T1"));
    const auto carried = TurnItem::fromJson(message);
    QVERIFY(!carried.has_value());
    QCOMPARE(carried.error(),
             QStringLiteral("user_message turn item has a kept_from_turn, which "
                            "only a compaction carries"));
    // A compaction that keeps nothing simply has none.
    const auto none = TurnItem::fromJson(record(QStringLiteral("summary"), QString()).toJson());
    QVERIFY(none.has_value());
    QVERIFY(none->kept_from_turn_id.isEmpty());
}

void TestAiCompactionHistory::aHistoryNeverCompactedIsUnchanged() {
    const QVector<TurnItem> items = turns(3);
    const AiCompactedHistory history = aiCompactedTurnItems(items);
    QVERIFY(!history.compacted);
    QCOMPARE(history.fresh_from, qsizetype{0});
    QCOMPARE(turnIdsOf(history.items), turnIdsOf(items));
}

void TestAiCompactionHistory::theLatestRecordReplacesWhatCameBeforeIt() {
    QVector<TurnItem> items = turns(4);
    items.append(record(QStringLiteral("SUMMARY"), QStringLiteral("T3")));
    items.append(user(QStringLiteral("T5"), QStringLiteral("after")));
    const AiCompactedHistory history = aiCompactedTurnItems(items);
    QVERIFY(history.compacted);
    const QStringList expected{QString(kAiCompactionTurnId),
                               QStringLiteral("T3"),
                               QStringLiteral("T3"),
                               QStringLiteral("T4"),
                               QStringLiteral("T4"),
                               QStringLiteral("T5")};
    QCOMPARE(turnIdsOf(history.items), expected);
    QCOMPARE(history.items.first().kind, TurnItemKind::UserMessage);
    QCOMPARE(history.items.first().text, QStringLiteral("SUMMARY"));
    QCOMPARE(history.fresh_from, qsizetype{5});
    const QVector<OpenAIHistoryItem> sent =
        TurnHistoryStore::replay(history.items, QString(), QString());
    QCOMPARE(sent.first().type, OpenAIHistoryItem::Type::UserMessage);
    QCOMPARE(sent.first().text, QStringLiteral("SUMMARY"));
    QCOMPARE(sent.last().text, QStringLiteral("after"));
}

void TestAiCompactionHistory::aLaterRecordNeverBringsBackWhatAnEarlierOneSummarized() {
    const QString t2 = QStringLiteral("T2");
    QVector<TurnItem> items{user(QStringLiteral("T1"), QStringLiteral("one")),
                            user(t2, QStringLiteral("two, before the first summary")),
                            record(QStringLiteral("S1"), QString()),
                            reply(t2, QStringLiteral("two, after it")),
                            user(QStringLiteral("T3"), QStringLiteral("three")),
                            record(QStringLiteral("S2"), t2)};
    const AiCompactedHistory history = aiCompactedTurnItems(items);
    QCOMPARE(history.items.size(), qsizetype{3});
    QCOMPARE(history.items.at(0).text, QStringLiteral("S2"));
    QCOMPARE(history.items.at(1).text, QStringLiteral("two, after it"));
    QCOMPARE(history.items.at(2).text, QStringLiteral("three"));
    QCOMPARE(history.fresh_from, qsizetype{3});
}

void TestAiCompactionHistory::theTailKeepsWholeTrailingTurnsWithinItsBudget() {
    const AiCompactedHistory history = aiCompactedTurnItems(turns(4));
    // 30,000 tokens: a tail of 2,400 holds two turns of about 1,000.
    QCOMPARE(aiCompactionTailStart(history, 30'000), QStringLiteral("T3"));
    // 10,000 tokens: 800 holds no turn; everything is summarized.
    QCOMPARE(aiCompactionTailStart(history, 10'000), QString());
    QCOMPARE(aiCompactionTailStart(history, 0), QString());
}

void TestAiCompactionHistory::theTailNeverKeepsTheOldestTurnAloneBeforeTheFirstCompaction() {
    const AiCompactedHistory history = aiCompactedTurnItems(turns(4));
    QCOMPARE(aiCompactionTailStart(history, 1'000'000), QStringLiteral("T2"));
    QVector<TurnItem> items = turns(2);
    items.append(record(QStringLiteral("S"), QStringLiteral("T1")));
    // After a compaction every turn is a candidate: the summary is what is replaced.
    QCOMPARE(aiCompactionTailStart(aiCompactedTurnItems(items), 1'000'000), QStringLiteral("T1"));
}

void TestAiCompactionHistory::theTailStopsAtAnUntaggedRecord() {
    QVector<TurnItem> items = turns(2);
    items.append(user(QString(), QStringLiteral("written before turns were tagged")));
    items.append(user(QStringLiteral("T3"), QStringLiteral("three")));
    QCOMPARE(aiCompactionTailStart(aiCompactedTurnItems(items), 1'000'000), QStringLiteral("T3"));
}

void TestAiCompactionHistory::nothingToCompactRightAfterACompaction() {
    QVERIFY(!aiHasCompactableHistory({}));
    QVector<TurnItem> items = turns(2);
    QVERIFY(aiHasCompactableHistory(items));
    items.append(record(QStringLiteral("S"), QStringLiteral("T2")));
    QVERIFY(!aiHasCompactableHistory(items));
    const auto plan = aiPlanCompaction(items, 100'000, {});
    QVERIFY(!plan.has_value());
    QCOMPARE(plan.error(), QString(kAiNothingToCompact));
    items.append(user(QStringLiteral("T3"), QStringLiteral("more")));
    QVERIFY(aiHasCompactableHistory(items));
}

void TestAiCompactionHistory::theSummaryBudgetScalesWithTheWindow() {
    QCOMPARE(aiCompactionSummaryBudget(0), kAiCompactionSummaryMaxTokens);
    QCOMPARE(aiCompactionSummaryBudget(32'000), qint64{1600});
    QCOMPARE(aiCompactionSummaryBudget(1'000'000), kAiCompactionSummaryMaxTokens);
    QCOMPARE(aiCompactionSummaryBudget(100), kAiCompactionSummaryMinTokens);
}

void TestAiCompactionHistory::aForkCutBeforeTheLatestCompactionIsRefused() {
    const QString t2 = QStringLiteral("T2");
    // An automatic compaction ran inside T2: its summary stands for T2's start and for T1.
    const QVector<TurnItem> items{user(QStringLiteral("T1"), QStringLiteral("one")),
                                  user(t2, QStringLiteral("two")),
                                  record(QStringLiteral("S"), t2),
                                  reply(t2, QStringLiteral("two, after")),
                                  user(QStringLiteral("T3"), QStringLiteral("three"))};
    const auto refused = aiCompactionForkCut(items, QStringLiteral("T1"));
    QVERIFY(!refused.has_value());
    QVERIFY(refused.error().contains(QStringLiteral("before its latest compaction")));
    QVERIFY(aiCompactionForkCut(items, t2).has_value());
    QVERIFY(aiCompactionForkCut(items, QStringLiteral("T3")).has_value());
    QVERIFY(aiCompactionForkCut(items, QStringLiteral("unknown")).has_value());
    QVERIFY(aiCompactionForkCut(turns(3), QStringLiteral("T1")).has_value());
}

void TestAiCompactionHistory::thePlanCarriesThePromptTheTailNoteAndTheOpenTodos() {
    const QList<AiCompactTodo> todos{{QStringLiteral("done one"), QStringLiteral("completed")},
                                     {QStringLiteral("open one"), QStringLiteral("pending")}};
    const QVector<TurnItem> items = turns(3);
    const auto plan = aiPlanCompaction(items, 1'000'000, todos);
    QVERIFY(plan.has_value());
    QVERIFY(!plan->is_update);
    QCOMPARE(plan->kept_from_turn_id, QStringLiteral("T2"));
    QCOMPARE(plan->tail_turns, qsizetype{2});
    QVERIFY(plan->prompt.startsWith(QString(kAiCompactionPrompt)));
    QVERIFY(!plan->prompt.contains(QString(kAiCompactionUpdatePrompt)));
    QVERIFY(plan->prompt.contains(QStringLiteral("The last 2 whole turns will remain verbatim")));
    QVERIFY(plan->snapshot.startsWith(QString(kAiCompactionTodosLabel)));
    QVERIFY(plan->snapshot.contains(QStringLiteral("open one")));
    QVERIFY(!plan->snapshot.contains(QStringLiteral("done one")));
    QVERIFY(plan->prompt.endsWith(plan->snapshot));
    QCOMPARE(plan->history.size(), items.size());
    QCOMPARE(plan->summary_budget_tokens, kAiCompactionSummaryMaxTokens);
    // Only T1's two items are removed.
    QCOMPARE(plan->removable_tokens, aiTurnItemTokens(items.at(0)) + aiTurnItemTokens(items.at(1)));
    const TurnItem made = aiCompactionRecord(*plan, QStringLiteral("THE SUMMARY"));
    QCOMPARE(made.kind, TurnItemKind::Compaction);
    QCOMPARE(made.turn_id, QString(kAiCompactionTurnId));
    QCOMPARE(made.kept_from_turn_id, QStringLiteral("T2"));
    QVERIFY(made.text.startsWith(QString(kAiCompactionPrefix)));
    QVERIFY(made.text.contains(QStringLiteral("THE SUMMARY")));
    QVERIFY(made.text.endsWith(plan->snapshot));
}

void TestAiCompactionHistory::anUpdatePlanSaysSoAndTheFollowupCarriesEveryTodo() {
    QVector<TurnItem> items = turns(2);
    items.append(record(QStringLiteral("S"), QStringLiteral("T2")));
    items.append(user(QStringLiteral("T3"), QStringLiteral("more")));
    const auto plan = aiPlanCompaction(items, 1'000'000, {});
    QVERIFY(plan.has_value());
    QVERIFY(plan->is_update);
    QVERIFY(plan->prompt.contains(QString(kAiCompactionUpdatePrompt)));
    const TurnItem followup = aiAutoCompactionFollowupItem(
        QStringLiteral("T3"), {{QStringLiteral("done"), QStringLiteral("completed")}});
    QCOMPARE(followup.kind, TurnItemKind::UserMessage);
    QCOMPARE(followup.turn_id, QStringLiteral("T3"));
    QVERIFY(followup.text.startsWith(QString(kAiAutoCompactionFollowup)));
    QVERIFY(followup.text.contains(QStringLiteral("\"text\":\"done\"")));
}

void TestAiCompactionHistory::thePromptsPresentSaksAssistantAndNotTheHarness() {
    QVERIFY(QString(kAiCompactionPrompt).contains(QStringLiteral("S.A.K.'s AI Assistant")));
    const QStringList prompts{QString(kAiCompactionPrompt),
                              QString(kAiCompactionUpdatePrompt),
                              QString(kAiCompactionPrefix),
                              QString(kAiCompactionTodosLabel),
                              QString(kAiAutoCompactionFollowup)};
    const QStringList foreign{QStringLiteral("coding agent"),
                              QStringLiteral("Visual Studio Code"),
                              QStringLiteral("VS Code"),
                              QStringLiteral("workspace")};
    for (const QString& prompt : prompts) {
        QVERIFY2(!harnessProductName().match(prompt).hasMatch(), qPrintable(prompt));
        for (const QString& word : foreign) {
            QVERIFY2(!prompt.contains(word, Qt::CaseInsensitive), qPrintable(word));
        }
    }
}

QTEST_GUILESS_MAIN(TestAiCompactionHistory)
#include "test_ai_compaction_history.moc"
