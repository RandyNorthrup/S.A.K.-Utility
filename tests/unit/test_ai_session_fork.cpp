// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_session_fork.cpp
/// @brief Fork and rewind (harness phase H6), the reference harness's model: each makes a new
/// chat holding the source's finished turns up to a cut, with the cursor at that cut and the
/// turn history of those turns only. The source is never changed (byte for byte); a rewind
/// appends one note to it and nothing else, and the source still opens whole. Titles, refusals
/// (an unfinished or unknown turn, a stale card, a history that cannot be cut), a copy that
/// stopped half-way being refused when opened, and a copy that names no turn it left out.

#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_turn_history.h"

#include "../support/ai_session_chat_rig.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <expected>
#include <memory>
#include <optional>
#include <utility>

using namespace sak::ai;
using sak::test::ChatRig;
using sak::test::fileBytes;
using sak::test::textAnswer;

namespace {

/// A chat with three finished turns ("one", "two", "three"), each with one tagged turn history
/// record, answered resp_1..resp_3.
struct ThreeTurns {
    explicit ThreeTurns(const QString& root) : chat(root, QStringLiteral("Printer chat")) {}

    bool build() {
        if (!chat.started) {
            return false;
        }
        chat.open();
        const QStringList messages{QStringLiteral("one"),
                                   QStringLiteral("two"),
                                   QStringLiteral("three")};
        for (qsizetype index = 0; index < messages.size(); ++index) {
            chat.model.script(textAnswer(QStringLiteral("resp_%1").arg(index + 1),
                                         QStringLiteral("answer %1").arg(index + 1)));
            if (!chat.turn(messages.at(index))) {
                return false;
            }
            const QString turn_id = *chat.session->conversation().items().last().turn_id;
            turns.append(turn_id);
            TurnItem item;
            item.kind = TurnItemKind::UserMessage;
            item.text = messages.at(index);
            item.turn_id = turn_id;
            QString error;
            if (!chat.store->appendTurnRecords({item.toJson()}, &error)) {
                return false;
            }
        }
        id = chat.sessionId();
        return true;
    }

    /// The user card of turn @p index.
    [[nodiscard]] AiTranscriptItem card(qsizetype index) const {
        for (const AiTranscriptItem& item : chat.session->conversation().items()) {
            if (item.kind == kAiItemKindUserMessage && item.turn_id == turns.at(index)) {
                return item;
            }
        }
        return {};
    }

    ChatRig chat;
    QStringList turns;
    QString id;
};

QStringList turnTexts(const ConversationStore& store, const QString& id) {
    QStringList texts;
    for (const QJsonObject& record : store.loadTurnRecords(id).value_or(QVector<QJsonObject>())) {
        texts.append(record.value(QStringLiteral("text")).toString());
    }
    return texts;
}

QStringList userTexts(const AiConversation& conversation) {
    QStringList texts;
    for (const AiTranscriptItem& item : conversation.items()) {
        if (item.kind == kAiItemKindUserMessage) {
            texts.append(item.text.value_or(QString()));
        }
    }
    return texts;
}

}  // namespace

class TestAiSessionFork : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void forkCopiesTheTurnsThroughTheCutAndLeavesTheSourceAlone();
    void forkTitlesCountUp();
    void forkRefusesATurnThatIsNotFinished();
    void rewindCutsBeforeTheCardAndKeepsEveryLineOfTheSource();
    void rewindRefusesAStaleCardAndChangesNothing();
    void rewindBeforeTheFirstMessageStartsAnEmptyChat();
    void aCopyThatStoppedHalfWayIsRefused();
    void anUntaggedHistoryIsCopiedOnlyWhole();
    void theCopyHookGetsTheCutInsideTheFrame();
    void aFailingCopyHookLeavesARefusedCopyAndTheSourceAlone();
    void finishedTurnsAreTheTurnsAForkCanCutAt();
    void aCopyRecordsItsSourceAndTheTurnsItKept();
    void aCopyNamesNoTurnItLeftOut();
};

void TestAiSessionFork::forkCopiesTheTurnsThroughTheCutAndLeavesTheSourceAlone() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    const QString folder = source.chat.sessionPath(source.id);
    const QStringList before = sak::test::folderFingerprint(folder);
    const auto source_before = aiLoadSession(*source.chat.store, source.id);
    QVERIFY2(source_before.has_value(),
             qPrintable(source_before ? QString() : source_before.error()));

    const auto forked = aiForkSession(*source.chat.store, source.id, source.turns.at(1));
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    QVERIFY(forked->session_id != source.id);
    QCOMPARE(source.chat.store->currentSessionId(), forked->session_id);
    QCOMPARE(forked->title, QStringLiteral("Printer chat (fork)"));

    // The copy: turns one and two, the cursor at two, their turn history only.
    const auto copy = aiLoadSession(*source.chat.store, forked->session_id);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QCOMPARE(copy->completed_turns, source.turns.mid(0, 2));
    QCOMPARE(userTexts(copy->session.conversation),
             (QStringList{QStringLiteral("one"), QStringLiteral("two")}));
    QCOMPARE(copy->session.cursor.previous_response_id, QStringLiteral("resp_2"));
    QVERIFY(copy->forked_from.has_value());
    QVERIFY(*copy->forked_from == (AiForkOrigin{.session_id = source.id,
                                                .through_turn_id = source.turns.at(1),
                                                .rewind = false}));
    QCOMPARE(turnTexts(*source.chat.store, forked->session_id),
             (QStringList{QStringLiteral("one"), QStringLiteral("two")}));
    QVERIFY(!copy->session.conversation.tokenUsage().has_value());  // a copy starts at zero

    // The source: every byte as it was, and it still opens whole.
    QCOMPARE(sak::test::folderFingerprint(folder), before);
    const auto source_after = aiLoadSession(*source.chat.store, source.id);
    QVERIFY2(source_after.has_value(), qPrintable(source_after ? QString() : source_after.error()));
    QCOMPARE(userTexts(source_after->session.conversation),
             userTexts(source_before->session.conversation));
    QCOMPARE(source_after->completed_turns, source.turns);
}

void TestAiSessionFork::forkTitlesCountUp() {
    QCOMPARE(aiForkTitle(QStringLiteral("Chat"), {}), QStringLiteral("Chat (fork)"));
    QCOMPARE(aiForkTitle(QStringLiteral("Chat"), {QStringLiteral("Chat (fork)")}),
             QStringLiteral("Chat (fork 2)"));
    QCOMPARE(aiForkTitle(QStringLiteral("Chat"),
                         {QStringLiteral("Chat (fork)"), QStringLiteral("Chat (fork 2)")}),
             QStringLiteral("Chat (fork 3)"));

    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    const auto first = aiForkSession(*source.chat.store, source.id, std::nullopt);
    QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error()));
    const auto second = aiForkSession(*source.chat.store, source.id, std::nullopt);
    QVERIFY2(second.has_value(), qPrintable(second ? QString() : second.error()));
    QCOMPARE(first->title, QStringLiteral("Printer chat (fork)"));
    QCOMPARE(second->title, QStringLiteral("Printer chat (fork 2)"));
    // No cut named: every finished turn.
    const auto copy = aiLoadSession(*source.chat.store, second->session_id);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QCOMPARE(copy->completed_turns, source.turns);
}

void TestAiSessionFork::forkRefusesATurnThatIsNotFinished() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    auto held = textAnswer(QStringLiteral("resp_1"), QStringLiteral("never"));
    held.held = true;
    chat.model.script(held);
    QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l1"),
                                       .text = QStringLiteral("long job"),
                                       .pre_round = {},
                                       .display_text = {},
                                       .attachment_ids = {}}));
    QTRY_VERIFY(chat.model.running);
    const QString running = chat.session->conversation().runningTurnId().value_or(QString());
    QVERIFY(!running.isEmpty());
    const QString id = chat.sessionId();
    const qsizetype sessions = chat.store->listSessions().size();
    QVERIFY(!aiForkSession(*chat.store, id, std::nullopt).has_value());
    QVERIFY(!aiForkSession(*chat.store, id, running).has_value());
    QVERIFY(!aiForkSession(*chat.store, id, QStringLiteral("no-such-turn")).has_value());
    QCOMPARE(chat.store->listSessions().size(), sessions);
    QCOMPARE(chat.store->currentSessionId(), id);
}

void TestAiSessionFork::rewindCutsBeforeTheCardAndKeepsEveryLineOfTheSource() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    const QByteArray log_before = fileBytes(source.chat.itemLogPath(source.id));
    const QByteArray turns_before =
        fileBytes(QDir(source.chat.sessionPath(source.id)).filePath(QStringLiteral("turns.jsonl")));
    const AiTranscriptItem card = source.card(2);
    QVERIFY(!card.item_id.isEmpty());

    const auto rewound = aiRewindSession(*source.chat.store,
                                         AiRewindRequest{
                                             .source_session_id = source.id,
                                             .item_id = card.item_id,
                                             .turn_id = source.turns.at(2),
                                             .last_turn_id = source.turns.at(1),
                                             .text = QStringLiteral("three"),
                                         });
    QVERIFY2(rewound.has_value(), qPrintable(rewound ? QString() : rewound.error()));
    QCOMPARE(rewound->draft, QStringLiteral("three"));
    QCOMPARE(rewound->title, QStringLiteral("Printer chat"));
    QCOMPARE(source.chat.store->currentSessionId(), rewound->session_id);

    const auto copy = aiLoadSession(*source.chat.store, rewound->session_id);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QCOMPARE(copy->completed_turns, source.turns.mid(0, 2));
    QVERIFY(copy->forked_from.has_value() && copy->forked_from->rewind);

    // The source kept every line: its log only grew by the one note, and it opens whole.
    const QByteArray log_after = fileBytes(source.chat.itemLogPath(source.id));
    QVERIFY(log_after.startsWith(log_before));
    const QList<QByteArray> added = log_after.mid(log_before.size()).trimmed().split('\n');
    QCOMPARE(added.size(), qsizetype{1});
    QVERIFY(added.first().contains("\"rewoundInto\""));
    QCOMPARE(fileBytes(
                 QDir(source.chat.sessionPath(source.id)).filePath(QStringLiteral("turns.jsonl"))),
             turns_before);
    const auto source_after = aiLoadSession(*source.chat.store, source.id);
    QVERIFY2(source_after.has_value(), qPrintable(source_after ? QString() : source_after.error()));
    QCOMPARE(source_after->completed_turns, source.turns);
    QCOMPARE(userTexts(source_after->session.conversation),
             (QStringList{QStringLiteral("one"), QStringLiteral("two"), QStringLiteral("three")}));
}

void TestAiSessionFork::rewindRefusesAStaleCardAndChangesNothing() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    const AiTranscriptItem card = source.card(2);
    const QStringList before = sak::test::folderFingerprint(source.chat.sessionPath(source.id));
    const qsizetype sessions = source.chat.store->listSessions().size();
    const AiRewindRequest good{
        .source_session_id = source.id,
        .item_id = card.item_id,
        .turn_id = source.turns.at(2),
        .last_turn_id = source.turns.at(1),
        .text = QStringLiteral("three"),
    };
    AiRewindRequest other_text = good;
    other_text.text = QStringLiteral("something else");
    AiRewindRequest wrong_cut = good;
    wrong_cut.last_turn_id = source.turns.at(0);
    AiRewindRequest no_card = good;
    no_card.item_id = QStringLiteral("no-such-card");
    for (const AiRewindRequest& stale : {other_text, wrong_cut, no_card}) {
        QVERIFY(!aiRewindSession(*source.chat.store, stale).has_value());
    }
    QCOMPARE(source.chat.store->listSessions().size(), sessions);
    QCOMPARE(source.chat.store->currentSessionId(), source.id);
    QCOMPARE(sak::test::folderFingerprint(source.chat.sessionPath(source.id)), before);
}

void TestAiSessionFork::rewindBeforeTheFirstMessageStartsAnEmptyChat() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    const AiTranscriptItem card = source.card(0);
    const auto rewound = aiRewindSession(*source.chat.store,
                                         AiRewindRequest{
                                             .source_session_id = source.id,
                                             .item_id = card.item_id,
                                             .turn_id = source.turns.at(0),
                                             .last_turn_id = std::nullopt,
                                             .text = QStringLiteral("one"),
                                         });
    QVERIFY2(rewound.has_value(), qPrintable(rewound ? QString() : rewound.error()));
    QCOMPARE(rewound->draft, QStringLiteral("one"));
    const auto copy = aiLoadSession(*source.chat.store, rewound->session_id);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QVERIFY(copy->completed_turns.isEmpty());
    QVERIFY(userTexts(copy->session.conversation).isEmpty());
}

void TestAiSessionFork::aCopyThatStoppedHalfWayIsRefused() {
    const QVector<QJsonObject> stopped{
        aiItemLogForkedFromRecord(AiForkOrigin{.session_id = QStringLiteral("ai_source"),
                                               .through_turn_id = QStringLiteral("t1"),
                                               .rewind = false}),
        aiItemLogEventRecord(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")}),
    };
    QVERIFY(!aiRestoreItemLog(stopped).has_value());
    QVector<QJsonObject> whole = stopped;
    whole.append(
        aiItemLogEventRecord(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                                  .terminal = QString(kAiTurnTerminalCompleted),
                                                  .reason = {},
                                                  .error_kind = {},
                                                  .duration_ms = {}}));
    whole.append(aiItemLogForkCompleteRecord());
    QVERIFY(aiRestoreItemLog(whole).has_value());
    // A fork line anywhere but first is refused too.
    QVector<QJsonObject> misplaced{whole.at(1), whole.at(0)};
    QVERIFY(!aiRestoreItemLog(misplaced).has_value());
}

void TestAiSessionFork::anUntaggedHistoryIsCopiedOnlyWhole() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    TurnItem untagged;
    untagged.kind = TurnItemKind::AssistantText;
    untagged.text = QStringLiteral("from before turn tags");
    QString error;
    QVERIFY2(source.chat.store->appendTurnRecords({untagged.toJson()}, &error), qPrintable(error));
    const auto cut = aiForkSession(*source.chat.store, source.id, source.turns.at(1));
    QVERIFY(!cut.has_value());
    QVERIFY2(cut.error().contains(QStringLiteral("predates turn tags")),
             qPrintable(cut ? QString() : cut.error()));
    const auto whole = aiForkSession(*source.chat.store, source.id, source.turns.at(2));
    QVERIFY2(whole.has_value(), qPrintable(whole ? QString() : whole.error()));
    QVERIFY(turnTexts(*source.chat.store, whole->session_id)
                .contains(QStringLiteral("from before turn tags")));
}

// The copy_context hook (H4's chat context): it gets the cut exactly and runs inside the frame,
// with the copy open and its forkComplete line not yet written.
void TestAiSessionFork::theCopyHookGetsTheCutInsideTheFrame() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    QList<AiForkCopy> seen;
    bool open_inside = false;
    bool complete_inside = true;
    const AiForkCopyHook hook = [&](const AiForkCopy& copy) -> std::expected<void, QString> {
        seen.append(copy);
        open_inside = source.chat.store->currentSessionId() == copy.new_session_id;
        complete_inside = aiLoadSession(*source.chat.store, copy.new_session_id).has_value();
        return {};
    };

    const auto forked = aiForkSession(*source.chat.store, source.id, source.turns.at(1), hook);
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    QCOMPARE(seen.size(), qsizetype{1});
    QCOMPARE(seen.first().source_session_id, source.id);
    QCOMPARE(seen.first().new_session_id, forked->session_id);
    QCOMPARE(seen.first().kept_turns, source.turns.mid(0, 2));
    QVERIFY(open_inside);
    QVERIFY(!complete_inside);  // no forkComplete yet: a copy that stopped here is refused
    QVERIFY(aiLoadSession(*source.chat.store, forked->session_id).has_value());

    QVERIFY(source.chat.store->openSession(source.id));
    const AiTranscriptItem card = source.card(0);
    const auto rewound = aiRewindSession(*source.chat.store,
                                         AiRewindRequest{
                                             .source_session_id = source.id,
                                             .item_id = card.item_id,
                                             .turn_id = source.turns.at(0),
                                             .last_turn_id = std::nullopt,
                                             .text = QStringLiteral("one"),
                                         },
                                         hook);
    QVERIFY2(rewound.has_value(), qPrintable(rewound ? QString() : rewound.error()));
    QCOMPARE(seen.size(), qsizetype{2});
    QCOMPARE(seen.last().new_session_id, rewound->session_id);
    QVERIFY(seen.last().kept_turns.isEmpty());
}

// A failing hook stops the copy before its forkComplete line: the fork or rewind returns the
// hook's reason, the copy is refused when opened, the store is back on the source, and the source
// is byte for byte what it was (a rewind's marker is not written).
void TestAiSessionFork::aFailingCopyHookLeavesARefusedCopyAndTheSourceAlone() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    const QString folder = source.chat.sessionPath(source.id);
    const QStringList before = sak::test::folderFingerprint(folder);
    QString copy_id;
    const AiForkCopyHook failing =
        [&copy_id](const AiForkCopy& copy) -> std::expected<void, QString> {
        copy_id = copy.new_session_id;
        return std::unexpected(QStringLiteral("TEST: the context could not be copied"));
    };

    const auto forked = aiForkSession(*source.chat.store, source.id, std::nullopt, failing);
    QVERIFY(!forked.has_value());
    QVERIFY2(forked.error().contains(QStringLiteral("TEST: the context could not be copied")),
             qPrintable(forked ? QString() : forked.error()));
    QCOMPARE(source.chat.store->currentSessionId(), source.id);
    QVERIFY(!copy_id.isEmpty());
    const auto opened = aiLoadSession(*source.chat.store, copy_id);
    QVERIFY(!opened.has_value());
    QVERIFY2(opened.error().contains(QStringLiteral("not copied completely")),
             qPrintable(opened ? QString() : opened.error()));

    const AiTranscriptItem card = source.card(1);
    const auto rewound = aiRewindSession(*source.chat.store,
                                         AiRewindRequest{
                                             .source_session_id = source.id,
                                             .item_id = card.item_id,
                                             .turn_id = source.turns.at(1),
                                             .last_turn_id = source.turns.at(0),
                                             .text = QStringLiteral("two"),
                                         },
                                         failing);
    QVERIFY(!rewound.has_value());
    QCOMPARE(source.chat.store->currentSessionId(), source.id);
    QCOMPARE(sak::test::folderFingerprint(folder), before);
}

// aiFinishedTurns: what a fork can cut at, read from the store; a chat with no item log has none.
void TestAiSessionFork::finishedTurnsAreTheTurnsAForkCanCutAt() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    const auto finished = aiFinishedTurns(*source.chat.store, source.id);
    QVERIFY2(finished.has_value(), qPrintable(finished ? QString() : finished.error()));
    QCOMPARE(*finished, source.turns);
    QVERIFY(source.chat.store->startSession(QStringLiteral("Empty chat")));
    const auto none = aiFinishedTurns(*source.chat.store, source.chat.store->currentSessionId());
    QVERIFY2(none.has_value(), qPrintable(none ? QString() : none.error()));
    QVERIFY(none->isEmpty());
}

// H6's history facts: a fork or a rewind's copy records the chat it came from and the finished
// turns it KEPT (a rewind cuts some; before the first message it keeps none), never the source's,
// and what it records is what its own item log says.
void TestAiSessionFork::aCopyRecordsItsSourceAndTheTurnsItKept() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ThreeTurns source(root.path());
    QVERIFY(source.build());
    ConversationStore& store = *source.chat.store;
    const auto facts_of = [&root](const QString& id) -> std::optional<AiSessionInfo> {
        const ConversationStore reader(root.path());
        for (const AiSessionInfo& info : reader.listSessions()) {
            if (info.id == id) {
                return info;
            }
        }
        return std::nullopt;
    };
    const auto rewind_before = [&](qsizetype card_index) {
        QString error;
        if (!store.openSession(source.id, &error)) {
            return std::expected<AiForkedSession, QString>(std::unexpected(error));
        }
        return aiRewindSession(
            store,
            AiRewindRequest{
                .source_session_id = source.id,
                .item_id = source.card(card_index).item_id,
                .turn_id = source.turns.at(card_index),
                .last_turn_id = card_index == 0
                                    ? std::nullopt
                                    : std::optional<QString>(source.turns.at(card_index - 1)),
                .text = userTexts(source.chat.session->conversation()).at(card_index),
            });
    };

    const auto rewound = rewind_before(1);
    QVERIFY2(rewound.has_value(), qPrintable(rewound ? QString() : rewound.error()));
    const auto to_start = rewind_before(0);
    QVERIFY2(to_start.has_value(), qPrintable(to_start ? QString() : to_start.error()));
    const auto forked = aiForkSession(store, source.id, source.turns.at(1));
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));

    const QList<std::pair<QString, int>> kept{{rewound->session_id, 1},
                                              {to_start->session_id, 0},
                                              {forked->session_id, 2}};
    for (const auto& [copy_id, turns] : kept) {
        const auto info = facts_of(copy_id);
        QVERIFY(info.has_value());
        QCOMPARE(info->forked_from, std::optional<QString>(source.id));
        QCOMPARE(info->finished_turns, std::optional<int>(turns));
        const auto from_log = aiFinishedTurns(store, copy_id);
        QVERIFY(from_log.has_value());
        QCOMPARE(from_log->size(), qsizetype{turns});
    }
}

// H6's copy filter: a record that names a turn, item, approval or question the copy left out is
// left out too. A steer the turn never sent moves to a turn of its own, and that move
// (userMessageTurnChanged) is logged before the turn's turnCompleted, so a fork cut at that turn
// reads it. The copy keeps the steer where it was, in the kept turn, and never names the turn it
// moved to. Until the catch-all keepEvent took a const CopyState&, it outranked every filter that
// did, and the copy named a turn it does not have.
void TestAiSessionFork::aCopyNamesNoTurnItLeftOut() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    auto held = sak::test::failureAnswer(ModelRequestFailure{
        .stage = ModelRequestFailureStage::Transport,
        .outcome = ModelTransportOutcome::HttpError,
        .http_status = 503,
        .envelope = {},
        .quota = false,
        .message = QStringLiteral("busy"),
    });
    held.held = true;
    chat.model.script(held);
    chat.model.script(textAnswer(QStringLiteral("resp_2"), QStringLiteral("On it")));
    QSignalSpy finished(chat.session.get(), &AiAgentSession::turnFinished);
    QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l1"),
                                       .text = QStringLiteral("Clean up"),
                                       .pre_round = {},
                                       .display_text = {},
                                       .attachment_ids = {}}));
    QTRY_VERIFY(chat.model.running);
    const QString failed_turn = chat.session->conversation().runningTurnId().value_or(QString());
    QVERIFY(!failed_turn.isEmpty());
    const auto steer = chat.session->sendMessage({.local_id = QStringLiteral("l2"),
                                                  .text = QStringLiteral("Keep the downloads"),
                                                  .pre_round = {},
                                                  .display_text = {},
                                                  .attachment_ids = {}});
    QVERIFY2(steer.has_value(), qPrintable(steer ? QString() : steer.error()));
    QVERIFY(steer->user_message_id.has_value());
    chat.model.answerHeld();                      // the turn fails with the steer still waiting
    QTRY_COMPARE(finished.size(), qsizetype{2});  // the failed turn, then the steer's own turn
    const auto moved = chat.session->conversation().item(*steer->user_message_id);
    QVERIFY(moved.has_value());
    QVERIFY(moved->turn_id.value_or(failed_turn) != failed_turn);  // the source moved it

    const auto forked = aiForkSession(*chat.store, chat.sessionId(), failed_turn);
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    const auto copy = aiLoadSession(*chat.store, forked->session_id);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QCOMPARE(copy->completed_turns, QStringList{failed_turn});
    for (const AiTranscriptItem& item : copy->session.conversation.items()) {
        const QString turn = item.turn_id.value_or(failed_turn);
        QVERIFY2(turn == failed_turn,
                 qPrintable(QStringLiteral("%1 names turn %2, which the copy left out")
                                .arg(item.item_id, turn)));
    }
    const auto kept_steer = copy->session.conversation.item(*steer->user_message_id);
    QVERIFY(kept_steer.has_value());
    QCOMPARE(kept_steer->turn_id, std::optional<QString>(failed_turn));
}

QTEST_GUILESS_MAIN(TestAiSessionFork)
#include "test_ai_session_fork.moc"
