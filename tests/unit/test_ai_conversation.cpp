// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// AiConversation, the pure reducer over agent events: its invariants (a completion for an item
// never started fails closed, deltas only reach an open item, one terminal per turn, one running
// turn), the rows it derives, and that a refused event changes nothing.

#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/ai_harness_constants.h"

#include <QSet>
#include <QtTest/QtTest>

using namespace sak::ai;

namespace {

AiTranscriptItem makeItem(const QString& id, QLatin1StringView kind, QLatin1StringView status) {
    AiTranscriptItem item;
    item.item_id = id;
    item.kind = QString(kind);
    item.status = QString(status);
    item.turn_id = QStringLiteral("t1");
    return item;
}

AiTranscriptItem openMessage(const QString& id) {
    return makeItem(id, kAiItemKindAgentMessage, kAiItemStatusInProgress);
}

AiConversation conversationWithRunningTurn() {
    AiConversation conversation;
    if (!conversation.apply(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")}).has_value()) {
        qFatal("the first turn must start");
    }
    return conversation;
}

AiConversationError errorOf(AiConversation& conversation, const AiAgentEvent& event) {
    const auto applied = conversation.apply(event);
    if (applied.has_value()) {
        QTest::qFail("the reducer accepted an event it must refuse", __FILE__, __LINE__);
        return AiConversationError::ConversationFull;
    }
    return applied.error().error;
}

void applyOrFail(AiConversation& conversation, const AiAgentEvent& event) {
    const auto applied = conversation.apply(event);
    if (!applied.has_value()) {
        QTest::qFail(qPrintable(applied.error().message), __FILE__, __LINE__);
    }
}

AiTextDeltaEvent delta(const QString& id, QLatin1StringView field, const QString& text) {
    return AiTextDeltaEvent{.item_id = id, .field = QString(field), .delta = text};
}

}  // namespace

class AiConversationTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void completionOfUnknownItemFailsClosed();
    void deltaOnlyReachesAStartedOpenItem();
    void deltaFieldMustMatchTheItemKind();
    void summaryDeltasGrowOnePartAtATime();
    void exactlyOneTerminalPerTurn();
    void oneRunningTurnAtATime();
    void retryNeedsTheRunningTurn();
    void withdrawnTurnNeverStarts();
    void failedTurnAddsAnErrorRow();
    void noticeAddsANoticeRow();
    void argumentPreviewThenStartReplacesTheRow();
    void previewAfterStartRefused();
    void secondCompletionRefused();
    void completionMustBeTerminal();
    void updateAfterCompletionKeepsStreamedText();
    void approvalsAndQuestionsSettleOnce();
    void userMessageEventsNeedTheMessage();
    void sessionFactsAreKept();
    void refusedEventChangesNothing();
    void transcriptRowLimitRefused();
    void decodedTurnFoldsEndToEnd();
    void errorTextsAreUnique();
};

void AiConversationTests::completionOfUnknownItemFailsClosed() {
    AiConversation conversation = conversationWithRunningTurn();
    const AiTranscriptItem completed =
        makeItem(QStringLiteral("ghost"), kAiItemKindToolCall, kAiItemStatusCompleted);
    QCOMPARE(errorOf(conversation, AiItemCompletedEvent{.item = completed}),
             AiConversationError::UnknownItem);
    QVERIFY(conversation.items().isEmpty());
    QCOMPARE(errorOf(conversation, AiItemUpdatedEvent{.item = completed}),
             AiConversationError::UnknownItem);
}

void AiConversationTests::deltaOnlyReachesAStartedOpenItem() {
    AiConversation conversation = conversationWithRunningTurn();
    QCOMPARE(errorOf(conversation,
                     delta(QStringLiteral("m1"), kAiDeltaFieldText, QStringLiteral("Hi"))),
             AiConversationError::UnknownItem);
    applyOrFail(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))});
    applyOrFail(conversation, delta(QStringLiteral("m1"), kAiDeltaFieldText, QStringLiteral("He")));
    applyOrFail(conversation,
                delta(QStringLiteral("m1"), kAiDeltaFieldText, QStringLiteral("llo")));
    QCOMPARE(conversation.item(QStringLiteral("m1"))->text.value_or(QString()),
             QStringLiteral("Hello"));
    AiTranscriptItem done = openMessage(QStringLiteral("m1"));
    done.status = QString(kAiItemStatusCompleted);
    applyOrFail(conversation, AiItemCompletedEvent{.item = done});
    QCOMPARE(errorOf(conversation,
                     delta(QStringLiteral("m1"), kAiDeltaFieldText, QStringLiteral("!"))),
             AiConversationError::ItemNotOpen);
    QCOMPARE(conversation.item(QStringLiteral("m1"))->text.value_or(QString()),
             QStringLiteral("Hello"));
}

void AiConversationTests::deltaFieldMustMatchTheItemKind() {
    AiConversation conversation = conversationWithRunningTurn();
    const AiTranscriptItem tool =
        makeItem(QStringLiteral("c1"), kAiItemKindToolCall, kAiItemStatusInProgress);
    applyOrFail(conversation, AiItemStartedEvent{.item = tool});
    applyOrFail(conversation,
                delta(QStringLiteral("c1"), kAiDeltaFieldOutput, QStringLiteral("line 1\n")));
    QCOMPARE(conversation.item(QStringLiteral("c1"))->visible_output.value_or(QString()),
             QStringLiteral("line 1\n"));
    QCOMPARE(errorOf(conversation,
                     delta(QStringLiteral("c1"), kAiDeltaFieldText, QStringLiteral("x"))),
             AiConversationError::InvalidDeltaField);
    QCOMPARE(errorOf(conversation,
                     AiTextDeltaEvent{.item_id = QStringLiteral("c1"),
                                      .field = QStringLiteral("stdout"),
                                      .delta = QStringLiteral("x")}),
             AiConversationError::InvalidDeltaField);
}

void AiConversationTests::summaryDeltasGrowOnePartAtATime() {
    AiConversation conversation = conversationWithRunningTurn();
    applyOrFail(conversation,
                AiItemStartedEvent{.item = makeItem(QStringLiteral("r1"),
                                                    kAiItemKindReasoning,
                                                    kAiItemStatusInProgress)});
    const auto summary = [](QStringView index) {
        return QString(kAiDeltaFieldSummaryPrefix) + index;
    };
    applyOrFail(conversation,
                AiTextDeltaEvent{.item_id = QStringLiteral("r1"),
                                 .field = summary(u"0"),
                                 .delta = QStringLiteral("Look")});
    applyOrFail(conversation,
                AiTextDeltaEvent{.item_id = QStringLiteral("r1"),
                                 .field = summary(u"0"),
                                 .delta = QStringLiteral("ing")});
    applyOrFail(conversation,
                AiTextDeltaEvent{.item_id = QStringLiteral("r1"),
                                 .field = summary(u"1"),
                                 .delta = QStringLiteral("Done")});
    QCOMPARE(conversation.item(QStringLiteral("r1"))->summary.value_or(QStringList()),
             (QStringList{QStringLiteral("Looking"), QStringLiteral("Done")}));
    // A part far past the next one, a non-canonical index and a negative one are refused.
    for (const QStringView bad : {QStringView(u"5"), QStringView(u"01"), QStringView(u"-1")}) {
        QCOMPARE(errorOf(conversation,
                         AiTextDeltaEvent{.item_id = QStringLiteral("r1"),
                                          .field = summary(bad),
                                          .delta = QStringLiteral("x")}),
                 AiConversationError::InvalidDeltaField);
    }
}

void AiConversationTests::exactlyOneTerminalPerTurn() {
    AiConversation conversation = conversationWithRunningTurn();
    const AiTurnCompletedEvent completed{.turn_id = QStringLiteral("t1"),
                                         .terminal = QString(kAiTurnTerminalCompleted),
                                         .reason = std::nullopt,
                                         .error_kind = std::nullopt,
                                         .duration_ms = 5};
    applyOrFail(conversation, completed);
    QCOMPARE(conversation.turnTerminal(QStringLiteral("t1")).value_or(QString()),
             QString(kAiTurnTerminalCompleted));
    QVERIFY(!conversation.runningTurnId().has_value());
    QCOMPARE(errorOf(conversation, completed), AiConversationError::TurnAlreadyCompleted);
    AiTurnCompletedEvent cancelled = completed;
    cancelled.terminal = QString(kAiTurnTerminalCancelled);
    QCOMPARE(errorOf(conversation, cancelled), AiConversationError::TurnAlreadyCompleted);
    QCOMPARE(conversation.turnTerminal(QStringLiteral("t1")).value_or(QString()),
             QString(kAiTurnTerminalCompleted));
    AiTurnCompletedEvent stranger = completed;
    stranger.turn_id = QStringLiteral("t-never");
    QCOMPARE(errorOf(conversation, stranger), AiConversationError::UnknownTurn);
}

void AiConversationTests::oneRunningTurnAtATime() {
    AiConversation conversation = conversationWithRunningTurn();
    QCOMPARE(errorOf(conversation, AiTurnStartedEvent{.turn_id = QStringLiteral("t2")}),
             AiConversationError::TurnStillRunning);
    QCOMPARE(errorOf(conversation, AiTurnStartedEvent{.turn_id = QStringLiteral("t1")}),
             AiConversationError::TurnAlreadyKnown);
    applyOrFail(conversation,
                AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                     .terminal = QString(kAiTurnTerminalCompleted),
                                     .reason = {},
                                     .error_kind = {},
                                     .duration_ms = {}});
    applyOrFail(conversation, AiTurnStartedEvent{.turn_id = QStringLiteral("t2")});
    QCOMPARE(conversation.runningTurnId().value_or(QString()), QStringLiteral("t2"));
    QCOMPARE(errorOf(conversation, AiTurnStartedEvent{.turn_id = QStringLiteral("t1")}),
             AiConversationError::TurnAlreadyKnown);
}

void AiConversationTests::retryNeedsTheRunningTurn() {
    AiConversation conversation = conversationWithRunningTurn();
    const AiTurnRetryEvent retry{.turn_id = QStringLiteral("t1"),
                                 .attempt = 1,
                                 .max_attempts = 3,
                                 .retry_delay_ms = 500,
                                 .reason = QStringLiteral("server error")};
    applyOrFail(conversation, retry);
    QVERIFY(conversation.lastRetry() == retry);
    AiTurnRetryEvent other = retry;
    other.turn_id = QStringLiteral("t2");
    QCOMPARE(errorOf(conversation, other), AiConversationError::TurnNotRunning);
}

void AiConversationTests::withdrawnTurnNeverStarts() {
    AiConversation conversation;
    applyOrFail(conversation,
                AiTurnWithdrawnEvent{.turn_id = QStringLiteral("q1"),
                                     .reason = QStringLiteral("stopped")});
    QCOMPARE(errorOf(conversation,
                     AiTurnWithdrawnEvent{.turn_id = QStringLiteral("q1"),
                                          .reason = QStringLiteral("again")}),
             AiConversationError::TurnAlreadyKnown);
    QCOMPARE(errorOf(conversation, AiTurnStartedEvent{.turn_id = QStringLiteral("q1")}),
             AiConversationError::TurnAlreadyKnown);
    applyOrFail(conversation, AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
    QCOMPARE(errorOf(conversation,
                     AiTurnWithdrawnEvent{.turn_id = QStringLiteral("t1"),
                                          .reason = QStringLiteral("late")}),
             AiConversationError::TurnAlreadyStarted);
}

void AiConversationTests::failedTurnAddsAnErrorRow() {
    AiConversation conversation = conversationWithRunningTurn();
    applyOrFail(conversation,
                AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                     .terminal = QString(kAiTurnTerminalFailed),
                                     .reason = QStringLiteral("Rate limited"),
                                     .error_kind = QStringLiteral("rate_limited"),
                                     .duration_ms = {}});
    QCOMPARE(conversation.items().size(), 1);
    const AiTranscriptItem& row = conversation.items().constFirst();
    QCOMPARE(row.kind, QString(kAiItemKindError));
    QCOMPARE(row.text.value_or(QString()), QStringLiteral("Rate limited"));
    QCOMPARE(row.error_kind, QStringLiteral("rate_limited"));
    QCOMPARE(row.turn_id.value_or(QString()), QStringLiteral("t1"));
}

void AiConversationTests::noticeAddsANoticeRow() {
    AiConversation conversation;
    applyOrFail(conversation,
                AiBackendNoticeEvent{.level = QString(kAiNoticeLevelWarning),
                                     .text = QStringLiteral("Retrying")});
    applyOrFail(conversation,
                AiBackendNoticeEvent{.level = QString(kAiNoticeLevelInfo),
                                     .text = QStringLiteral("Again")});
    QCOMPARE(conversation.items().size(), 2);
    QCOMPARE(conversation.items().at(0).kind, QString(kAiItemKindNotice));
    QCOMPARE(conversation.items().at(0).notice_level, QString(kAiNoticeLevelWarning));
    QVERIFY(conversation.items().at(0).item_id != conversation.items().at(1).item_id);
}

void AiConversationTests::argumentPreviewThenStartReplacesTheRow() {
    AiConversation conversation = conversationWithRunningTurn();
    AiTranscriptItem preview =
        makeItem(QStringLiteral("c1"), kAiItemKindToolCall, kAiItemStatusInProgress);
    preview.args = QString();
    preview.argument_preview = AiToolArgumentPreview{
        .text = QStringLiteral("{\"comm"), .truncated = false, .bytes = {}, .frozen = {}};
    applyOrFail(conversation, AiToolArgumentPreviewEvent{.item = preview});
    preview.argument_preview->text = QStringLiteral("{\"command\":");
    applyOrFail(conversation, AiToolArgumentPreviewEvent{.item = preview});
    AiTranscriptItem started =
        makeItem(QStringLiteral("c1"), kAiItemKindToolCall, kAiItemStatusInProgress);
    started.args = QStringLiteral("{\"command\":\"Get-Date\"}");
    applyOrFail(conversation, AiItemStartedEvent{.item = started});
    QCOMPARE(conversation.items().size(), 1);
    QVERIFY(!conversation.items().constFirst().argument_preview.has_value());
    // Started for real now: a second start of the same id is a duplicate.
    QCOMPARE(errorOf(conversation, AiItemStartedEvent{.item = started}),
             AiConversationError::DuplicateItem);
}

void AiConversationTests::previewAfterStartRefused() {
    AiConversation conversation = conversationWithRunningTurn();
    applyOrFail(conversation,
                AiItemStartedEvent{.item = makeItem(QStringLiteral("c1"),
                                                    kAiItemKindToolCall,
                                                    kAiItemStatusInProgress)});
    AiTranscriptItem preview =
        makeItem(QStringLiteral("c1"), kAiItemKindToolCall, kAiItemStatusInProgress);
    preview.args = QString();
    preview.argument_preview =
        AiToolArgumentPreview{.text = QString(), .truncated = false, .bytes = {}, .frozen = {}};
    QCOMPARE(errorOf(conversation, AiToolArgumentPreviewEvent{.item = preview}),
             AiConversationError::PreviewAfterStart);
}

void AiConversationTests::secondCompletionRefused() {
    AiConversation conversation = conversationWithRunningTurn();
    applyOrFail(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))});
    AiTranscriptItem done = openMessage(QStringLiteral("m1"));
    done.status = QString(kAiItemStatusCompleted);
    applyOrFail(conversation, AiItemCompletedEvent{.item = done});
    done.status = QString(kAiItemStatusFailed);
    QCOMPARE(errorOf(conversation, AiItemCompletedEvent{.item = done}),
             AiConversationError::ItemAlreadyCompleted);
    QCOMPARE(conversation.item(QStringLiteral("m1"))->status, QString(kAiItemStatusCompleted));
}

void AiConversationTests::completionMustBeTerminal() {
    AiConversation conversation = conversationWithRunningTurn();
    applyOrFail(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))});
    QCOMPARE(errorOf(conversation, AiItemCompletedEvent{.item = openMessage(QStringLiteral("m1"))}),
             AiConversationError::CompletionNotTerminal);
}

void AiConversationTests::updateAfterCompletionKeepsStreamedText() {
    AiConversation conversation = conversationWithRunningTurn();
    applyOrFail(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))});
    applyOrFail(conversation, delta(QStringLiteral("m1"), kAiDeltaFieldText, QStringLiteral("Hi")));
    AiTranscriptItem done = openMessage(QStringLiteral("m1"));
    done.status = QString(kAiItemStatusCompleted);
    applyOrFail(conversation, AiItemCompletedEvent{.item = done});
    AiTranscriptItem settled = done;
    settled.citations =
        QList<AiCitation>{AiCitation{.url = QStringLiteral("https://a.example"), .title = {}}};
    applyOrFail(conversation, AiItemUpdatedEvent{.item = settled});
    const auto item = conversation.item(QStringLiteral("m1"));
    QCOMPARE(item->text.value_or(QString()), QStringLiteral("Hi"));
    QCOMPARE(item->citations.value_or(QList<AiCitation>()).size(), 1);
}

void AiConversationTests::approvalsAndQuestionsSettleOnce() {
    AiConversation conversation = conversationWithRunningTurn();
    AiApprovalRequestedEvent request;
    request.approval_id = QStringLiteral("ap1");
    request.item_id = QStringLiteral("c1");
    applyOrFail(conversation, request);
    QCOMPARE(errorOf(conversation, request), AiConversationError::DuplicateApproval);
    const AiApprovalResolvedEvent resolved{.approval_id = QStringLiteral("ap1"),
                                           .item_id = QStringLiteral("c1"),
                                           .decision = QStringLiteral("approved"),
                                           .resolved_by = QStringLiteral("user"),
                                           .reason = {}};
    applyOrFail(conversation, resolved);
    QVERIFY(conversation.pendingApprovals().isEmpty());
    QCOMPARE(errorOf(conversation, resolved), AiConversationError::UnknownApproval);

    AiQuestionRequestedEvent question;
    question.user_input_id = QStringLiteral("q1");
    applyOrFail(conversation, question);
    QCOMPARE(errorOf(conversation, question), AiConversationError::DuplicateQuestion);
    const AiQuestionSettledEvent settled{.user_input_id = QStringLiteral("q1"),
                                         .outcome = QStringLiteral("answered"),
                                         .answers = {},
                                         .clarification = {}};
    applyOrFail(conversation, settled);
    QCOMPARE(errorOf(conversation, settled), AiConversationError::UnknownQuestion);
}

void AiConversationTests::userMessageEventsNeedTheMessage() {
    AiConversation conversation;
    QCOMPARE(errorOf(conversation, AiMessageAdmittedEvent{.user_message_id = QStringLiteral("u1")}),
             AiConversationError::UnknownUserMessage);
    AiTranscriptItem user =
        makeItem(QStringLiteral("u1"), kAiItemKindUserMessage, kAiItemStatusCompleted);
    user.turn_id = QStringLiteral("t1");
    applyOrFail(conversation, AiItemStartedEvent{.item = user});
    applyOrFail(conversation,
                AiUserMessageTurnChangedEvent{.user_message_id = QStringLiteral("u1"),
                                              .turn_id = QStringLiteral("t2")});
    QCOMPARE(conversation.item(QStringLiteral("u1"))->turn_id.value_or(QString()),
             QStringLiteral("t2"));
    applyOrFail(conversation, AiMessageAdmittedEvent{.user_message_id = QStringLiteral("u1")});
    QVERIFY(conversation.isMessageAdmitted(QStringLiteral("u1")));
    // An agent message is not a user message.
    applyOrFail(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))});
    QCOMPARE(errorOf(conversation, AiMessageAdmittedEvent{.user_message_id = QStringLiteral("m1")}),
             AiConversationError::UnknownUserMessage);
}

void AiConversationTests::sessionFactsAreKept() {
    AiConversation conversation;
    applyOrFail(conversation, AiModelChangedEvent{.model_id = QStringLiteral("muse-spark-1")});
    applyOrFail(conversation, AiSessionStatusEvent{.status = QStringLiteral("running")});
    applyOrFail(conversation, AiSessionNamedEvent{.name = QStringLiteral("Printer")});
    applyOrFail(conversation, AiSkillsChangedEvent{});
    applyOrFail(conversation,
                AiTokenUsageEvent{.input_tokens = 10,
                                  .output_tokens = 2,
                                  .cached_tokens = {},
                                  .reasoning_tokens = {},
                                  .model_id = {},
                                  .packed_tokens_avoided = {}});
    applyOrFail(conversation,
                AiContextUsageEvent{
                    .used_tokens = 10, .window_tokens = 100, .pressure = QStringLiteral("low")});
    applyOrFail(conversation,
                AiTodoChangedEvent{.items = {AiTodoItem{.text = QStringLiteral("Scan"),
                                                        .status = QStringLiteral("pending"),
                                                        .active_form = {}}}});
    QCOMPARE(conversation.modelId(), QStringLiteral("muse-spark-1"));
    QCOMPARE(conversation.sessionStatus(), QStringLiteral("running"));
    QCOMPARE(conversation.sessionName(), QStringLiteral("Printer"));
    QCOMPARE(conversation.tokenUsage()->input_tokens, 10);
    QCOMPARE(conversation.contextUsage()->window_tokens.value_or(0), 100);
    QCOMPARE(conversation.todos().size(), 1);
}

void AiConversationTests::refusedEventChangesNothing() {
    AiConversation conversation = conversationWithRunningTurn();
    applyOrFail(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))});
    applyOrFail(conversation, delta(QStringLiteral("m1"), kAiDeltaFieldText, QStringLiteral("Hi")));
    const QList<AiTranscriptItem> before = conversation.items();
    QCOMPARE(errorOf(conversation,
                     delta(QStringLiteral("m1"), kAiDeltaFieldOutput, QStringLiteral("x"))),
             AiConversationError::InvalidDeltaField);
    QCOMPARE(errorOf(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))}),
             AiConversationError::DuplicateItem);
    QCOMPARE(errorOf(conversation, AiTurnStartedEvent{.turn_id = QStringLiteral("t2")}),
             AiConversationError::TurnStillRunning);
    QVERIFY(conversation.items() == before);
    QCOMPARE(conversation.runningTurnId().value_or(QString()), QStringLiteral("t1"));
}

void AiConversationTests::transcriptRowLimitRefused() {
    AiConversation conversation;
    for (qsizetype index = 0; index < kAiConversationMaxItems; ++index) {
        const auto applied = conversation.apply(
            AiBackendNoticeEvent{.level = QString(kAiNoticeLevelInfo), .text = QString()});
        QVERIFY(applied.has_value());
    }
    QCOMPARE(errorOf(conversation,
                     AiBackendNoticeEvent{.level = QString(kAiNoticeLevelInfo), .text = QString()}),
             AiConversationError::ConversationFull);
    QCOMPARE(errorOf(conversation, AiItemStartedEvent{.item = openMessage(QStringLiteral("m1"))}),
             AiConversationError::ConversationFull);
    QCOMPARE(conversation.items().size(), kAiConversationMaxItems);
}

void AiConversationTests::decodedTurnFoldsEndToEnd() {
    // A whole turn as the wire carries it, decoded by the codec and folded by the reducer.
    const char* const wire[] = {
        R"({"type":"turnStarted","turnId":"t1"})",
        R"({"type":"itemStarted","item":{"itemId":"m1","kind":"agentMessage",
            "status":"inProgress","turnId":"t1"}})",
        R"({"type":"textDelta","itemId":"m1","field":"text","delta":"Checking "})",
        R"({"type":"textDelta","itemId":"m1","field":"text","delta":"the disk."})",
        R"({"type":"itemCompleted","item":{"itemId":"m1","kind":"agentMessage",
            "status":"completed","turnId":"t1"}})",
        R"({"type":"turnCompleted","turnId":"t1","terminal":"completed","durationMs":40})",
    };
    AiConversation conversation;
    for (const char* json : wire) {
        const auto event = aiDecodeAgentEvent(QByteArray(json));
        QVERIFY2(event.has_value(), json);
        applyOrFail(conversation, *event);
    }
    QCOMPARE(conversation.item(QStringLiteral("m1"))->text.value_or(QString()),
             QStringLiteral("Checking the disk."));
    QCOMPARE(conversation.turnTerminal(QStringLiteral("t1")).value_or(QString()),
             QString(kAiTurnTerminalCompleted));
}

void AiConversationTests::errorTextsAreUnique() {
    QSet<QString> texts;
    const int count = static_cast<int>(AiConversationError::ConversationFull) + 1;
    for (int index = 0; index < count; ++index) {
        texts.insert(aiConversationErrorText(static_cast<AiConversationError>(index)));
    }
    QCOMPARE(texts.size(), count);
}

QTEST_GUILESS_MAIN(AiConversationTests)
#include "test_ai_conversation.moc"
