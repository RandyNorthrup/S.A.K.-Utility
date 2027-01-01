// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_session_item_log.cpp
/// @brief A chat's item log and its restore (harness phase H6): a restarted S.A.K. shows the
/// same conversation and continues from the same cursor; the log only grows; a chat that was
/// running when S.A.K. closed is closed (its turn cancelled, its open rows interrupted, its open
/// card resolved) and the closing is logged; a log the reducer would refuse is refused whole;
/// the log never writes through a link out of the app folder; naming (first message, rename);
/// an old chat opens read-only, refuses a send with its notice, and its file is never written.

#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/ai_chat_title.h"
#include "sak/ai/ai_conversation_store.h"

#include "../support/ai_session_chat_rig.h"
#include "../support/junction_fixture.h"

#include <QDir>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;
using sak::test::callsAnswer;
using sak::test::ChatRig;
using sak::test::fileBytes;
using sak::test::folderFingerprint;
using sak::test::textAnswer;

namespace {

QStringList kinds(const QList<AiTranscriptItem>& items) {
    QStringList out;
    for (const AiTranscriptItem& item : items) {
        out.append(item.kind + QLatin1Char(':') + item.status);
    }
    return out;
}

/// Empty when @p left and @p right hold the same rows; else the first that differs, as JSON.
QString itemDifference(const QList<AiTranscriptItem>& left, const QList<AiTranscriptItem>& right) {
    if (left.size() != right.size()) {
        return QStringLiteral("%1 rows against %2").arg(left.size()).arg(right.size());
    }
    for (qsizetype index = 0; index < left.size(); ++index) {
        if (!(left.at(index) == right.at(index))) {
            const auto json = [](const AiTranscriptItem& item) {
                return QString::fromUtf8(
                    QJsonDocument(aiTranscriptItemToJson(item)).toJson(QJsonDocument::Compact));
            };
            return QStringLiteral("row %1: %2 against %3")
                .arg(index)
                .arg(json(left.at(index)), json(right.at(index)));
        }
    }
    return {};
}

/// Opens @p id from a fresh store on @p root, as a restarted S.A.K. does.
std::expected<AiRestoredLog, QString> reopen(const QString& root, const QString& id) {
    const ConversationStore store(root);
    return aiLoadSession(store, id);
}

AiApprovalRequest commandRequest(const QString& item_id, const QString& turn_id) {
    AiApprovalRequest request;
    request.item_id = item_id;
    request.raw_args = QStringLiteral("{\"command\":\"Restart-Service spooler\"}");
    request.turn_id = turn_id;
    request.subject.kind = QStringLiteral("command");
    request.subject.command = QStringLiteral("Restart-Service spooler");
    request.query.tool_name = QStringLiteral("run_powershell");
    request.query.tool_class = AiToolClass::Shell;
    request.query.policy_decision.allowed = true;
    request.query.policy_decision.risky_change = true;
    request.query.policy_decision.requires_lease = true;
    return request;
}

}  // namespace

class TestAiSessionItemLog : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void restartRestoresTheConversationAndTheCursor();
    void theLogOnlyGrows();
    void aChatStoppedMidTurnIsClosedAndTheClosingIsLogged();
    void anOpenApprovalCardIsClosedOnRestore();
    void aRecordTheReducerRefusesRefusesTheRestore();
    void aRestoreIntoAStartedChatIsRefused();
    void theLogNeverWritesThroughAJunctionOutOfTheAppFolder();
    void anotherRunnerClientsSettlementIsIgnored();
    void theFirstMessageNamesADefaultChatOnce();
    void renameNamesTheChatAndItsStore();
    void aRenameMidTurnIsKeptAndTheTurnRunsOn();
    void anOldChatOpensReadOnlyAndItsFileIsNeverWritten();
    void eachFinishedTurnIsToldOnce_notARefusedSendNorAClosing();
};

void TestAiSessionItemLog::restartRestoresTheConversationAndTheCursor() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("Hello.")));
    chat.model.script(callsAnswer(QStringLiteral("resp_2"),
                                  {{QStringLiteral("read_file"), QStringLiteral("call_1")}}));
    chat.model.script(textAnswer(QStringLiteral("resp_3"), QStringLiteral("Done.")));
    QVERIFY(chat.turn(QStringLiteral("hi")));
    QVERIFY(chat.turn(QStringLiteral("read the log")));
    QCOMPARE(chat.log_failures, 0);
    const QString id = chat.sessionId();

    auto restored = reopen(root.path(), id);
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QVERIFY(restored->closing.isEmpty());
    QCOMPARE(restored->completed_turns.size(), qsizetype{2});
    const QString difference = itemDifference(restored->session.conversation.items(),
                                              chat.session->conversation().items());
    QVERIFY2(difference.isEmpty(), qPrintable(difference));
    QVERIFY(restored->session.conversation.tokenUsage() ==
            chat.session->conversation().tokenUsage());
    QVERIFY(restored->session.conversation.tokenUsage().has_value());
    QCOMPARE(restored->session.cursor.previous_response_id, QStringLiteral("resp_3"));
    QCOMPARE(restored->session.cursor.previous_response_id,
             chat.session->cursor().previous_response_id);

    // The restarted chat continues from that cursor: its first request chains on resp_3.
    ChatRig again(root.path());
    QString error;
    QVERIFY2(again.store->openSession(id, &error), qPrintable(error));
    again.prefix = QStringLiteral("b");
    again.open(std::move(restored->session));
    QVERIFY2(again.restore_result.has_value(),
             qPrintable(again.restore_result ? QString() : again.restore_result.error()));
    again.model.script(textAnswer(QStringLiteral("resp_4"), QStringLiteral("Still here.")));
    QVERIFY(again.turn(QStringLiteral("and now?")));
    QCOMPARE(again.composer.rounds.first().previous_response_id, QStringLiteral("resp_3"));
    QCOMPARE(again.session->refusedEvents(), qsizetype{0});
}

void TestAiSessionItemLog::theLogOnlyGrows() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("One.")));
    chat.model.script(textAnswer(QStringLiteral("resp_2"), QStringLiteral("Two.")));
    QVERIFY(chat.turn(QStringLiteral("first")));
    const QByteArray after_first = fileBytes(chat.itemLogPath(chat.sessionId()));
    QVERIFY(!after_first.isEmpty());
    QVERIFY(chat.turn(QStringLiteral("second")));
    const QByteArray after_second = fileBytes(chat.itemLogPath(chat.sessionId()));
    QVERIFY(after_second.size() > after_first.size());
    QVERIFY(after_second.startsWith(after_first));
}

void TestAiSessionItemLog::aChatStoppedMidTurnIsClosedAndTheClosingIsLogged() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString id;
    {
        ChatRig chat(root.path());
        QVERIFY2(chat.started, qPrintable(chat.start_error));
        chat.open();
        auto held = textAnswer(QStringLiteral("resp_1"), QStringLiteral("never"));
        held.held = true;
        chat.model.script(held);
        QSignalSpy finished(chat.session.get(), &AiAgentSession::turnFinished);
        QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l1"),
                                           .text = QStringLiteral("long job"),
                                           .pre_round = {},
                                           .display_text = {},
                                           .attachment_ids = {}}));
        QTRY_VERIFY(chat.model.running);
        chat.model.deltaHeld(QStringLiteral("Working on"));
        id = chat.sessionId();
        chat.log->detach();  // S.A.K. closes here: nothing more reaches the log
    }
    auto restored = reopen(root.path(), id);
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QVERIFY(!restored->closing.isEmpty());
    const AiConversation& conversation = restored->session.conversation;
    QVERIFY(!conversation.runningTurnId().has_value());
    QCOMPARE(restored->completed_turns.size(), qsizetype{1});
    QCOMPARE(conversation.turnTerminal(restored->completed_turns.first()),
             std::optional<QString>(QString(kAiTurnTerminalCancelled)));
    for (const AiTranscriptItem& item : conversation.items()) {
        QVERIFY2(!aiItemIsOpen(item), qPrintable(item.item_id));
    }
    const auto reply = std::ranges::find_if(conversation.items(), [](const AiTranscriptItem& item) {
        return item.kind == kAiItemKindAgentMessage;
    });
    QVERIFY(reply != conversation.items().end());
    QCOMPARE(reply->status, QString(kAiItemStatusInterrupted));

    // The caller logs the closing; the next restore finds nothing open and the same chat.
    ConversationStore store(root.path());
    QString error;
    QVERIFY2(store.openSession(id, &error), qPrintable(error));
    QVector<QJsonObject> closing;
    for (const AiAgentEvent& event : restored->closing) {
        closing.append(aiItemLogEventRecord(event));
    }
    QVERIFY2(store.appendItemRecords(closing, &error), qPrintable(error));
    auto second = reopen(root.path(), id);
    QVERIFY2(second.has_value(), qPrintable(second ? QString() : second.error()));
    QVERIFY(second->closing.isEmpty());
    const QString difference = itemDifference(second->session.conversation.items(),
                                              conversation.items());
    QVERIFY2(difference.isEmpty(), qPrintable(difference));
}

void TestAiSessionItemLog::anOpenApprovalCardIsClosedOnRestore() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString id;
    QString approval_id;
    {
        ChatRig chat(root.path());
        QVERIFY2(chat.started, qPrintable(chat.start_error));
        chat.open();
        auto held = textAnswer(QStringLiteral("resp_1"), QStringLiteral("never"));
        held.held = true;
        chat.model.script(held);
        QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l1"),
                                           .text = QStringLiteral("restart the spooler"),
                                           .pre_round = {},
                                           .display_text = {},
                                           .attachment_ids = {}}));
        QTRY_VERIFY(chat.model.running);
        const AiApprovalTicket ticket = chat.approvals.request(
            commandRequest(QStringLiteral("row-1"),
                           chat.session->conversation().runningTurnId().value_or(QString())));
        approval_id = ticket.approval_id;
        QVERIFY(!approval_id.isEmpty());
        QCOMPARE(chat.session->conversation().pendingApprovals().size(), qsizetype{1});
        id = chat.sessionId();
        chat.log->detach();
    }
    auto restored = reopen(root.path(), id);
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QVERIFY(restored->session.conversation.pendingApprovals().isEmpty());
    const auto resolved = std::ranges::find_if(restored->closing, [](const AiAgentEvent& event) {
        return std::holds_alternative<AiApprovalResolvedEvent>(event);
    });
    QVERIFY(resolved != restored->closing.end());
    const auto& event = std::get<AiApprovalResolvedEvent>(*resolved);
    QCOMPARE(event.approval_id, approval_id);
    QCOMPARE(event.reason, std::optional<QString>(QString(kAiRestoreClosedApproval)));
}

void TestAiSessionItemLog::aRecordTheReducerRefusesRefusesTheRestore() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ConversationStore store(root.path());
    QString error;
    QVERIFY2(store.startSession(QStringLiteral("Broken"), &error), qPrintable(error));
    const QJsonObject started =
        aiItemLogEventRecord(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
    // A turnCompleted for a turn that never started: the reducer refuses it.
    const QJsonObject orphan =
        aiItemLogEventRecord(AiTurnCompletedEvent{.turn_id = QStringLiteral("t9"),
                                                  .terminal = QString(kAiTurnTerminalCompleted),
                                                  .reason = {},
                                                  .error_kind = {},
                                                  .duration_ms = {}});
    QVERIFY2(store.appendItemRecords({started, orphan}, &error), qPrintable(error));
    auto restored = aiLoadSession(store, store.currentSessionId());
    QVERIFY(!restored.has_value());
    QVERIFY2(restored.error().startsWith(QStringLiteral("Item log line 2:")),
             qPrintable(restored ? QString() : restored.error()));

    QJsonObject unknown = started;
    unknown.insert(QStringLiteral("record"), QStringLiteral("memo"));
    QVERIFY(!aiRestoreItemLog({unknown}).has_value());
    QJsonObject other_version = started;
    other_version.insert(QStringLiteral("item_log_version"), 2);
    QVERIFY(!aiRestoreItemLog({other_version}).has_value());
    QJsonObject extra_field = started;
    QJsonObject event = extra_field.value(QStringLiteral("event")).toObject();
    event.insert(QStringLiteral("surprise"), true);
    extra_field.insert(QStringLiteral("event"), event);
    QVERIFY(!aiRestoreItemLog({extra_field}).has_value());
}

void TestAiSessionItemLog::aRestoreIntoAStartedChatIsRefused() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("Hello.")));
    QVERIFY(chat.turn(QStringLiteral("hi")));
    const auto refused = chat.session->restore(AiRestoredSession{});
    QVERIFY(!refused.has_value());
    QCOMPARE(chat.session->conversation().items().size(), qsizetype{2});
}

void TestAiSessionItemLog::anotherRunnerClientsSettlementIsIgnored() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    // This chat's own tool row, as its scheduler starts it.
    chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("Hello.")));
    QVERIFY(chat.turn(QStringLiteral("hi")));
    const QString turn = *chat.session->conversation().items().first().turn_id;
    AiTranscriptItem row;
    row.item_id = QStringLiteral("own-row");
    row.kind = QString(kAiItemKindToolCall);
    row.status = QString(kAiItemStatusCompleted);
    row.turn_id = turn;
    row.tool = QStringLiteral("read_file");
    chat.session->emitStageEvent(AiItemStartedEvent{.item = row});

    const auto settlement = [](const QString& item_id,
                               const QString& call_id,
                               const std::optional<QString>& turn_id) {
        AiToolSettlement out;
        out.call = {.call_id = call_id, .name = QStringLiteral("read_file"), .arguments_json = {}};
        out.item_id = item_id;
        out.turn_id = turn_id;
        out.kind = AiToolSettlementKind::Output;
        out.output = {.call_id = call_id, .output = QStringLiteral("out ") + call_id};
        return out;
    };
    // The shared runner also settles the Workflows tab's calls and other chats' calls.
    chat.log->toolCallSettled(settlement(QStringLiteral("workflow-row"), QStringLiteral("w1"), {}));
    chat.log->toolCallSettled(
        settlement(QStringLiteral("other-chat-row"), QStringLiteral("o1"), QStringLiteral("t-x")));
    chat.log->toolCallSettled(
        settlement(QStringLiteral("own-row"), QStringLiteral("c1"), QStringLiteral("t-x")));
    chat.log->toolCallSettled(settlement(QStringLiteral("own-row"), QStringLiteral("c1"), turn));

    auto restored = reopen(root.path(), chat.sessionId());
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QCOMPARE(restored->settled_outputs.size(), qsizetype{1});
    QCOMPARE(restored->settled_outputs.value(QStringLiteral("c1")), QStringLiteral("out c1"));
}

void TestAiSessionItemLog::theLogNeverWritesThroughAJunctionOutOfTheAppFolder() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    const QString canary_name = QStringLiteral("keep.txt");
    const QByteArray canary_bytes("the canary must survive");
    QVERIFY(sak::test::createCanary(outside.path(), canary_name, canary_bytes));
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    const QString id = chat.sessionId();
    QVERIFY(QDir(root.path()).rename(id, id + QStringLiteral("_original")));
    QVERIFY(sak::test::createJunction(QDir(root.path()).filePath(id), outside.path()));

    chat.open();
    chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("Hello.")));
    QVERIFY(chat.turn(QStringLiteral("hi")));
    QVERIFY(chat.log->hasFailed());
    QCOMPARE(chat.log_failures, 1);
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QVERIFY(sak::test::canaryIntact(outside.path(), canary_name, canary_bytes));
}

void TestAiSessionItemLog::theFirstMessageNamesADefaultChatOnce() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path(), QString());  // the store's default title
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    QVERIFY(isDefaultChatTitle(chat.store->currentSessionInfo().title));
    chat.open();
    chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("On it.")));
    chat.model.script(textAnswer(QStringLiteral("resp_2"), QStringLiteral("Done.")));
    const QString first = QStringLiteral("Fix the print spooler on this PC");
    QVERIFY(chat.turn(first));
    const QString expected = chatTitleFromFirstPrompt(first);
    QTRY_COMPARE(chat.session->conversation().sessionName(), expected);
    QCOMPARE(chat.store->currentSessionInfo().title, expected);
    // The page heard the message before the chat's new name.
    qsizetype named_at = -1;
    qsizetype user_at = -1;
    for (qsizetype index = 0; index < chat.events.size(); ++index) {
        if (std::holds_alternative<AiSessionNamedEvent>(chat.events.at(index)) && named_at < 0) {
            named_at = index;
        }
        if (const auto* row = std::get_if<AiItemStartedEvent>(&chat.events.at(index));
            row != nullptr && row->item.kind == kAiItemKindUserMessage && user_at < 0) {
            user_at = index;
        }
    }
    QVERIFY(user_at >= 0 && named_at > user_at);
    QVERIFY(chat.turn(QStringLiteral("Now clear the queue")));
    QTest::qWait(0);
    QCOMPARE(chat.store->currentSessionInfo().title, expected);
    const auto named = std::ranges::count_if(chat.events, [](const AiAgentEvent& event) {
        return std::holds_alternative<AiSessionNamedEvent>(event);
    });
    QCOMPARE(named, 1);

    // A chat with a title of its own keeps it.
    QTemporaryDir other_root;
    QVERIFY(other_root.isValid());
    ChatRig titled(other_root.path(), QStringLiteral("Spooler call 4471"));
    QVERIFY2(titled.started, qPrintable(titled.start_error));
    titled.open();
    titled.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("On it.")));
    QVERIFY(titled.turn(first));
    QTest::qWait(0);
    QCOMPARE(titled.store->currentSessionInfo().title, QStringLiteral("Spooler call 4471"));
}

void TestAiSessionItemLog::renameNamesTheChatAndItsStore() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    QVERIFY(!chat.session->renameSession(QStringLiteral("   ")).has_value());
    const auto renamed = chat.session->renameSession(QStringLiteral("Spooler call 4471"));
    QVERIFY2(renamed.has_value(), qPrintable(renamed ? QString() : renamed.error()));
    QCOMPARE(chat.store->currentSessionInfo().title, QStringLiteral("Spooler call 4471"));
    QCOMPARE(chat.session->conversation().sessionName(), QStringLiteral("Spooler call 4471"));
    QVERIFY(std::holds_alternative<AiSessionNamedEvent>(chat.events.last()));
    // The name is in the log, so a restarted chat has it.
    auto restored = reopen(root.path(), chat.sessionId());
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QCOMPARE(restored->session.conversation.sessionName(), QStringLiteral("Spooler call 4471"));
}

void TestAiSessionItemLog::aRenameMidTurnIsKeptAndTheTurnRunsOn() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ChatRig chat(root.path());
    QVERIFY2(chat.started, qPrintable(chat.start_error));
    chat.open();
    auto held = textAnswer(QStringLiteral("resp_1"), QStringLiteral("Done."));
    held.held = true;
    chat.model.script(held);
    QSignalSpy finished(chat.session.get(), &AiAgentSession::turnFinished);
    QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l1"),
                                       .text = QStringLiteral("long job"),
                                       .pre_round = {},
                                       .display_text = {},
                                       .attachment_ids = {}}));
    QTRY_VERIFY(chat.model.running);
    const auto renamed = chat.session->renameSession(QStringLiteral("Spooler call 4471"));
    QVERIFY2(renamed.has_value(), qPrintable(renamed ? QString() : renamed.error()));
    QVERIFY(chat.session->isRunning());
    chat.model.answerHeld();
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(chat.session->refusedEvents(), qsizetype{0});
    auto restored = reopen(root.path(), chat.sessionId());
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QVERIFY(restored->closing.isEmpty());
    QCOMPARE(restored->session.conversation.sessionName(), QStringLiteral("Spooler call 4471"));
    QCOMPARE(restored->completed_turns.size(), qsizetype{1});
}

void TestAiSessionItemLog::anOldChatOpensReadOnlyAndItsFileIsNeverWritten() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString id;
    {
        ConversationStore old_version(root.path());
        QString error;
        QVERIFY2(old_version.startSession(QStringLiteral("Old chat"), &error), qPrintable(error));
        QVERIFY(old_version.appendTranscript(QStringLiteral("You"), QStringLiteral("hello")));
        QVERIFY(old_version.appendTranscript(QStringLiteral("Assistant"), QStringLiteral("hi")));
        QVERIFY(old_version.appendTranscript(QStringLiteral("Tool Result"),
                                             QStringLiteral("exit code 0")));
        id = old_version.currentSessionId();
    }
    const QString folder = QDir(root.path()).filePath(id);
    const QStringList before = folderFingerprint(folder);

    ChatRig chat(root.path());
    QString error;
    QVERIFY2(chat.store->openSession(id, &error), qPrintable(error));
    const QStringList after_open = folderFingerprint(folder);
    auto restored = aiLoadSession(*chat.store, id);
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QCOMPARE(restored->session.read_only_reason, QString(kAiLegacyChatNotice));
    const QList<AiTranscriptItem>& items = restored->session.conversation.items();
    QCOMPARE(kinds(items),
             (QStringList{QStringLiteral("userMessage:completed"),
                          QStringLiteral("agentMessage:completed"),
                          QStringLiteral("notice:completed"),
                          QStringLiteral("notice:completed")}));
    QCOMPARE(items.at(0).text, std::optional<QString>(QStringLiteral("hello")));
    QCOMPARE(items.at(2).text, std::optional<QString>(QStringLiteral("Tool Result: exit code 0")));
    QCOMPARE(items.at(3).text, std::optional<QString>(QString(kAiLegacyChatNotice)));

    // Read-only: nothing is attached that could write, and a send is refused with the notice.
    chat.session = std::make_unique<AiAgentSession>(AiAgentSessionDeps{
        .model = &chat.model,
        .composer = &chat.composer,
        .tools = &chat.tools,
        .approvals = &chat.approvals,
        .vault = nullptr,
        .take_turn_settings = [&chat]() -> std::expected<AiTurnSettings, QString> {
            return chat.settings;
        },
        .new_id = {},
        .rename = aiStoreRenamer(chat.store),
        .first_message_title = aiFirstMessageTitler(chat.store),
        .flow_listed = {},
        .check_attachments = {},
    });
    QVERIFY(chat.session->restore(std::move(restored->session)).has_value());
    const auto sent = chat.session->sendMessage({.local_id = QStringLiteral("l1"),
                                                 .text = QStringLiteral("continue"),
                                                 .pre_round = {},
                                                 .display_text = {},
                                                 .attachment_ids = {}});
    QVERIFY(!sent.has_value());
    QCOMPARE(sent.error(), QString(kAiLegacyChatNotice));
    QVERIFY(!chat.session->renameSession(QStringLiteral("New name")).has_value());
    QVERIFY(chat.model.requests.isEmpty());
    QCOMPARE(folderFingerprint(folder), after_open);
    // Opening it changed nothing the old version wrote except its manifest's backfill.
    QCOMPARE(fileBytes(QDir(folder).filePath(QStringLiteral("transcript.jsonl"))).isEmpty(), false);
    QVERIFY(!QFile::exists(QDir(folder).filePath(QStringLiteral("items.jsonl"))));
    QCOMPARE(before.filter(QStringLiteral("transcript.jsonl")),
             after_open.filter(QStringLiteral("transcript.jsonl")));
}

// H6's history facts: the recorder (the bundle's ConversationStore::recordFinishedTurn) is told
// the chat's id once for each turn that ran and finished: never for a send refused before it
// started, and never for a restore's closing of a turn S.A.K. stopped in. Once that closing is
// logged, the closed turn is a finished (canceled) turn of the log, as aiFinishedTurns counts it:
// the opening writes that count (recordOpenChatFacts, exactly), never the recorder.
void TestAiSessionItemLog::eachFinishedTurnIsToldOnce_notARefusedSendNorAClosing() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QStringList told;
    const auto recorder = [&told](const QString& session_id) {
        told.append(session_id);
    };
    QString id;
    {
        ChatRig chat(root.path());
        QVERIFY2(chat.started, qPrintable(chat.start_error));
        chat.open();
        chat.log->setTurnFinishedRecorder(recorder);
        id = chat.sessionId();
        chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("One.")));
        chat.model.script(textAnswer(QStringLiteral("resp_2"), QStringLiteral("Two.")));
        QVERIFY(chat.turn(QStringLiteral("first")));
        QVERIFY(chat.turn(QStringLiteral("second")));
        QCOMPARE(told, (QStringList{id, id}));

        chat.settings_refusal = QStringLiteral("Choose a model first.");
        QVERIFY(!chat.turn(QStringLiteral("refused")));
        QCOMPARE(chat.last_send_error, QStringLiteral("Choose a model first."));
        QCOMPARE(told.size(), qsizetype{2});

        // A third turn is running when S.A.K. closes.
        chat.settings_refusal.clear();
        auto held = textAnswer(QStringLiteral("resp_3"), QStringLiteral("never"));
        held.held = true;
        chat.model.script(held);
        QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l9"),
                                           .text = QStringLiteral("long job"),
                                           .pre_round = {},
                                           .display_text = {},
                                           .attachment_ids = {}}));
        QTRY_VERIFY(chat.model.running);
        chat.log->detach();
    }
    QCOMPARE(told.size(), qsizetype{2});

    auto restored = reopen(root.path(), id);
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error()));
    QVERIFY(!restored->closing.isEmpty());
    QVector<QJsonObject> closing;
    for (const AiAgentEvent& event : restored->closing) {
        closing.append(aiItemLogEventRecord(event));
    }
    told.clear();
    ChatRig again(root.path());
    QString error;
    QVERIFY2(again.store->openSession(id, &error), qPrintable(error));
    again.prefix = QStringLiteral("b");
    again.open(std::move(restored->session));
    QVERIFY(again.restore_result.has_value());
    again.log->setTurnFinishedRecorder(recorder);
    QVERIFY2(again.log->append(closing, &error), qPrintable(error));
    QVERIFY(told.isEmpty());
    // Logged, the closed turn counts as finished; the recorder was not told of it. The next turn
    // that runs is told.
    const auto finished = aiFinishedTurns(*again.store, id);
    QVERIFY(finished.has_value());
    QCOMPARE(finished->size(), qsizetype{3});
    again.model.script(textAnswer(QStringLiteral("resp_4"), QStringLiteral("Back.")));
    QVERIFY(again.turn(QStringLiteral("again")));
    QCOMPARE(told, QStringList{id});
    QCOMPARE(aiFinishedTurns(*again.store, id)->size(), qsizetype{4});
}

QTEST_GUILESS_MAIN(TestAiSessionItemLog)
#include "test_ai_session_item_log.moc"
