// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_compaction.cpp
/// @brief The context stage wired into the turn engine (ai_compaction.h): the user's compaction
/// summarizes the history with one tool-less request, commits one record, drops the vendor's chain
/// so the next request starts from the summary, shows a compaction row and reads the meter; it is
/// refused while a turn runs and with nothing new; Stop ends it and leaves the chat as it was; a
/// message sent meanwhile waits and runs after it; a summary with a tool call or no text changes
/// nothing. Automatic compaction runs by default, the latch being on (F1); it runs near the
/// window at the settled boundary and leaves its follow-up note; an overflow is compacted once and
/// the round re-sent from the history without saying the user's words twice. The meter reads the
/// vendor's count; recall_output reads through the stage. H6: a Resume waits for a running
/// compaction, and a compaction waits for calls still waiting for Resume.

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_compaction.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/agent/ai_turn_request_composer.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_harness_constants.h"

#include "../support/ai_turn_engine_fakes.h"
#include "../support/loopback_model_vendor.h"

#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;
using sak::test::callsAnswer;
using sak::test::FakeModelAnswer;
using sak::test::FakeModelRequester;
using sak::test::FakeToolStage;
using sak::test::textAnswer;

namespace {

constexpr qint64 kWindowTokens = 100'000;
constexpr qint64 kSmallWindowTokens = 2000;

FakeModelAnswer summaryAnswer(const QString& text = QStringLiteral("## Goal\nfix the printer")) {
    return textAnswer(QStringLiteral("summary"), text);
}

FakeModelAnswer overflowAnswer() {
    ModelRequestFailure failure;
    failure.stage = ModelRequestFailureStage::Transport;
    failure.outcome = ModelTransportOutcome::HttpError;
    failure.http_status = 413;
    failure.message = QStringLiteral("request too large");
    return sak::test::failureAnswer(failure);
}

}  // namespace

class TestAiCompaction : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void theUsersCompactionSummarizesAndTheNextRequestStartsFromIt();
    void theCompactionRowCompletesAfterTheChainIsDropped();
    void theSummaryRequestCarriesNoToolsAndTheSummaryCap();
    void refusedWhileATurnRunsAndWithNothingNew();
    void stopEndsItAndLeavesTheChatAsItWas();
    void aMessageSentMeanwhileWaitsAndRunsAfter();
    void aSummaryWithAToolCallOrNoTextChangesNothing();
    void automaticCompactionRunsByDefaultWithTheLatchOn();
    void automaticCompactionRunsNearTheWindowWhenOn();
    void anOverflowIsCompactedOnceAndTheRoundResentFromHistory();
    void stopDuringAnOverflowCompactionEndsTheTurnOnce();
    void theMeterReadsTheVendorsCount();
    void recallReadsThroughTheStage();
    void aResumeWaitsForTheCompactionRunning();
    void aCompactionWaitsForCallsWaitingForResume();

private:
    void build(bool keeps_conversation, bool automatic, qint64 window_tokens);
    /// The parts over the chat build() opened: requester, tools, composer, stage, session.
    void makeParts();
    /// S.A.K. reopens the chat: new parts over the same store, and the session restored with
    /// one call (c9) that was waiting for Resume when it closed.
    void reopenWithACallWaitingForResume();
    void runTurn(const QString& text, const QString& answer);
    /// A long first turn, then a turn with one tool round whose output is long too; with
    /// @p compacts a summary answer is scripted before the final one.
    void runToolTurn(bool compacts);
    [[nodiscard]] QVector<TurnItem> history() const;
    template <typename Event>
    [[nodiscard]] QList<Event> events() const;

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<ModelVendorRegistry> m_vendors;
    std::shared_ptr<ConversationStore> m_store;
    std::unique_ptr<FakeModelRequester> m_model;
    std::unique_ptr<FakeToolStage> m_tools;
    std::unique_ptr<AiTurnRequestComposer> m_composer;
    std::unique_ptr<AiCompaction> m_compaction;
    std::unique_ptr<AiAgentSession> m_session;
    QList<AiAgentEvent> m_events;
    bool m_automatic{false};
    qint64 m_window_tokens{0};
};

void TestAiCompaction::init() {
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_events.clear();
}

void TestAiCompaction::cleanup() {
    if (m_session) {
        QCOMPARE(m_session->refusedEvents(), qsizetype{0});
    }
    m_session.reset();
    m_compaction.reset();
    m_composer.reset();
    m_tools.reset();
    m_model.reset();
}

void TestAiCompaction::build(bool keeps_conversation, bool automatic, qint64 window_tokens) {
    auto vendors = sak::test::loopbackVendors(QStringLiteral("http://127.0.0.1:9"),
                                              keeps_conversation);
    QVERIFY(vendors);
    m_vendors = std::make_unique<ModelVendorRegistry>(std::move(*vendors));
    m_store = std::make_shared<ConversationStore>(m_dir->filePath(QStringLiteral("sessions")));
    QVERIFY(m_store->startSession(QStringLiteral("compaction test")));
    m_automatic = automatic;
    m_window_tokens = window_tokens;
    makeParts();
}

void TestAiCompaction::makeParts() {
    const bool automatic = m_automatic;
    const qint64 window_tokens = m_window_tokens;
    m_model = std::make_unique<FakeModelRequester>();
    m_tools = std::make_unique<FakeToolStage>();
    const ModelVendorRegistry* registry = m_vendors.get();
    m_composer = std::make_unique<AiTurnRequestComposer>(AiTurnRequestComposerDeps{
        .store = m_store,
        .vendor_for = [registry](const QString& id) { return registry->vendor(id); },
        .prompt_input =
            [](AiAccessMode mode) {
                return AiSystemPromptInput{.mode = mode,
                                           .today = QStringLiteral("2026-11-25"),
                                           .workflow_catalog = {},
                                           .skill_catalog = {},
                                           .context_notes = {},
                                           .session_memory = {}};
            },
        .context = {},
        .session_tools = {},
    });
    AiTurnRequestComposer* composer = m_composer.get();
    m_compaction = std::make_unique<AiCompaction>(AiCompactionDeps{
        .model = m_model.get(),
        .store = m_store,
        .base_request = [composer](const AiTurnSettings& s) { return composer->baseRequest(s); },
        .window_tokens = [window_tokens](const AiTurnSettings&) -> std::optional<qint64> {
            return window_tokens;
        },
        .price_card = {},
        // Switched on when automatic; otherwise no switch of its own: the latch decides, as in
        // the product.
        .auto_enabled = automatic ? std::function<bool()>([] { return true; })
                                  : std::function<bool()>(),
        .new_id = {},
        .take_packed_tokens = [composer] { return composer->takePackedTokensAvoided(); },
    });
    m_session = std::make_unique<AiAgentSession>(AiAgentSessionDeps{
        .model = m_model.get(),
        .composer = m_composer.get(),
        .tools = m_tools.get(),
        .approvals = nullptr,
        .vault = nullptr,
        .compaction = m_compaction.get(),
        .take_turn_settings = []() -> std::expected<AiTurnSettings, QString> {
            return AiTurnSettings{.selection =
                                      ModelSelectionValue{.vendor_id = sak::test::kLoopVendor,
                                                          .model_id = sak::test::kLoopToolModel,
                                                          .effort = {}},
                                  .mode = AiAccessMode::AssistedFullAccess};
        },
        .new_id = {},
        .rename = {},
        .first_message_title = {},
        .flow_listed = {},
        .check_attachments = {},
    });
    m_session->setEventSink([this](const AiAgentEvent& event) { m_events.append(event); });
}

void TestAiCompaction::reopenWithACallWaitingForResume() {
    m_session.reset();
    m_compaction.reset();
    m_composer.reset();
    m_tools.reset();
    m_model.reset();
    makeParts();
    AiRestoredSession restored;
    restored.pending_calls = QVector<OpenAIFunctionCall>{{.call_id = QStringLiteral("c9"),
                                                          .name = QStringLiteral("t"),
                                                          .arguments_json = QStringLiteral("{}")}};
    QVERIFY(m_session->restore(std::move(restored)).has_value());
    QCOMPARE(m_session->pendingResumeCalls().size(), qsizetype{1});
}

void TestAiCompaction::runTurn(const QString& text, const QString& answer) {
    m_model->script(textAnswer(QStringLiteral("r-") + text, answer));
    QVERIFY(m_session
                ->sendMessage({.local_id = text,
                               .text = text,
                               .pre_round = {},
                               .display_text = {},
                               .attachment_ids = {}})
                .has_value());
    QTRY_VERIFY(!m_session->isRunning());
}

void TestAiCompaction::runToolTurn(bool compacts) {
    runTurn(QStringLiteral("one"), QString(4000, QLatin1Char('x')));
    m_model->script(
        callsAnswer(QStringLiteral("r2"), {{QStringLiteral("t"), QStringLiteral("c1")}}));
    if (compacts) {
        m_model->script(summaryAnswer());
    }
    m_model->script(textAnswer(QStringLiteral("r3"), QStringLiteral("done")));
    QVERIFY(m_session
                ->sendMessage({.local_id = QStringLiteral("2"),
                               .text = QStringLiteral("two"),
                               .pre_round = {},
                               .display_text = {},
                               .attachment_ids = {}})
                .has_value());
    QTRY_VERIFY(m_tools->isRunning());
    m_tools->settleAll(QString(4000, QLatin1Char('y')));
    QTRY_VERIFY(!m_session->isRunning());
}

QVector<TurnItem> TestAiCompaction::history() const {
    QString error;
    const auto items = TurnHistoryStore(m_store).load(m_store->currentSessionId(), &error);
    return items.value_or(QVector<TurnItem>{});
}

template <typename Event>
QList<Event> TestAiCompaction::events() const {
    QList<Event> found;
    for (const AiAgentEvent& event : m_events) {
        if (const auto* typed = std::get_if<Event>(&event)) {
            found.append(*typed);
        }
    }
    return found;
}

void TestAiCompaction::theUsersCompactionSummarizesAndTheNextRequestStartsFromIt() {
    build(true, false, kWindowTokens);
    runTurn(QStringLiteral("one"), QStringLiteral("first answer"));
    runTurn(QStringLiteral("two"), QStringLiteral("second answer"));
    runTurn(QStringLiteral("three"), QStringLiteral("third answer"));
    m_events.clear();
    m_model->script(summaryAnswer());
    QVERIFY(m_session->compact().has_value());
    QTRY_VERIFY(!m_compaction->isRunning());
    const QVector<TurnItem> items = history();
    QCOMPARE(items.last().kind, TurnItemKind::Compaction);
    QVERIFY(items.last().text.contains(QStringLiteral("fix the printer")));
    QVERIFY(m_session->cursor().previous_response_id.isEmpty());
    const auto statuses = events<AiSessionStatusEvent>();
    QCOMPARE(statuses.size(), 2);
    QCOMPARE(statuses.first().status, QStringLiteral("running"));
    QCOMPARE(statuses.last().status, QStringLiteral("idle"));
    const auto completed = events<AiItemCompletedEvent>();
    QCOMPARE(completed.last().item.kind, QString(kAiItemKindCompaction));
    QCOMPARE(completed.last().item.status, QString(kAiItemStatusCompleted));
    QCOMPARE(completed.last().item.fallback_text,
             std::optional<QString>(QStringLiteral("Context compacted")));
    QVERIFY(!events<AiContextUsageEvent>().isEmpty());
    // The chain is gone: the next request is the summary and the kept turns, with no chain.
    runTurn(QStringLiteral("four"), QStringLiteral("fourth answer"));
    const OpenAIResponseRequest& next = m_model->requests.last();
    QVERIFY(next.previous_response_id.isEmpty());
    QVERIFY(!next.history.isEmpty());
    QVERIFY(next.history.first().text.startsWith(QString(kAiCompactionPrefix)));
}

// H6's item log snapshots the cursor when the compaction row completes: the chain must already be
// gone then, or a reopened chat would chain on the conversation before the summary.
void TestAiCompaction::theCompactionRowCompletesAfterTheChainIsDropped() {
    build(true, false, kWindowTokens);
    runTurn(QStringLiteral("one"), QStringLiteral("first answer"));
    runTurn(QStringLiteral("two"), QStringLiteral("second answer"));
    QVERIFY(!m_session->cursor().previous_response_id.isEmpty());
    QStringList chains_seen;
    m_session->setEventSink([this, &chains_seen](const AiAgentEvent& event) {
        const auto* done = std::get_if<AiItemCompletedEvent>(&event);
        if (done != nullptr && done->item.kind == kAiItemKindCompaction &&
            done->item.status == kAiItemStatusCompleted) {
            chains_seen.append(m_session->cursor().previous_response_id);
        }
    });
    m_model->script(summaryAnswer());
    QVERIFY(m_session->compact().has_value());
    QTRY_VERIFY(!m_compaction->isRunning());
    QCOMPARE(chains_seen, QStringList{QString()});
}

void TestAiCompaction::theSummaryRequestCarriesNoToolsAndTheSummaryCap() {
    build(false, false, 32'000);
    runTurn(QStringLiteral("one"), QStringLiteral("first"));
    runTurn(QStringLiteral("two"), QStringLiteral("second"));
    m_model->script(summaryAnswer());
    QVERIFY(m_session->compact().has_value());
    const OpenAIResponseRequest& summary = m_model->requests.last();
    QVERIFY(!summary.enable_local_tools);
    QVERIFY(!summary.enable_web_search);
    QCOMPARE(summary.max_output_tokens, 1600);
    QVERIFY(summary.input.startsWith(QString(kAiCompactionPrompt)));
    QVERIFY(summary.previous_response_id.isEmpty());
    QVERIFY(!summary.history.isEmpty());
}

void TestAiCompaction::refusedWhileATurnRunsAndWithNothingNew() {
    build(false, false, kWindowTokens);
    const auto empty = m_session->compact();
    QVERIFY(!empty.has_value());
    QCOMPARE(empty.error(), QString(kAiNothingToCompact));
    FakeModelAnswer held = textAnswer(QStringLiteral("r1"), QStringLiteral("slow"));
    held.held = true;
    m_model->script(held);
    QVERIFY(m_session
                ->sendMessage({.local_id = QStringLiteral("a"),
                               .text = QStringLiteral("a"),
                               .pre_round = {},
                               .display_text = {},
                               .attachment_ids = {}})
                .has_value());
    QTRY_VERIFY(m_model->running);
    const auto busy = m_session->compact();
    QVERIFY(!busy.has_value());
    QCOMPARE(busy.error(), QStringLiteral("Wait for the reply to finish, then compact."));
    m_model->answerHeld();
    QTRY_VERIFY(!m_session->isRunning());
    m_model->script(summaryAnswer());
    QVERIFY(m_session->compact().has_value());
    QTRY_VERIFY(!m_compaction->isRunning());
    const auto again = m_session->compact();
    QVERIFY(!again.has_value());
    QCOMPARE(again.error(), QString(kAiNothingToCompact));
}

void TestAiCompaction::stopEndsItAndLeavesTheChatAsItWas() {
    build(false, false, kWindowTokens);
    runTurn(QStringLiteral("one"), QStringLiteral("first"));
    const qsizetype before = history().size();
    FakeModelAnswer held = summaryAnswer();
    held.held = true;
    m_model->script(held);
    m_events.clear();
    QVERIFY(m_session->compact().has_value());
    QVERIFY(m_compaction->isRunning());
    m_session->stop();
    QVERIFY(!m_compaction->isRunning());
    QCOMPARE(m_model->cancels, 1);
    QCOMPARE(history().size(), before);
    const auto completed = events<AiItemCompletedEvent>();
    QCOMPARE(completed.size(), 1);
    QCOMPARE(completed.first().item.status, QString(kAiItemStatusCancelled));
    QCOMPARE(events<AiSessionStatusEvent>().last().status, QStringLiteral("idle"));
    m_model->answerHeld();  // a late answer changes nothing
    QCOMPARE(history().size(), before);
}

void TestAiCompaction::aMessageSentMeanwhileWaitsAndRunsAfter() {
    build(false, false, kWindowTokens);
    runTurn(QStringLiteral("one"), QStringLiteral("first"));
    FakeModelAnswer held = summaryAnswer();
    held.held = true;
    m_model->script(held);
    QVERIFY(m_session->compact().has_value());
    const auto accepted = m_session->sendMessage({.local_id = QStringLiteral("w"),
                                                  .text = QStringLiteral("waits"),
                                                  .pre_round = {},
                                                  .display_text = {},
                                                  .attachment_ids = {}});
    QVERIFY(accepted.has_value());
    QCOMPARE(accepted->disposition, QStringLiteral("queued"));
    QVERIFY(!m_session->isRunning());
    m_model->script(textAnswer(QStringLiteral("r2"), QStringLiteral("after")));
    m_model->answerHeld();
    QTRY_VERIFY(!m_compaction->isRunning());
    QTRY_COMPARE(events<AiTurnCompletedEvent>().size(), 2);
    QCOMPARE(m_model->requests.last().input, QStringLiteral("waits"));
}

void TestAiCompaction::aSummaryWithAToolCallOrNoTextChangesNothing() {
    build(false, false, kWindowTokens);
    runTurn(QStringLiteral("one"), QStringLiteral("first"));
    const qsizetype before = history().size();
    m_model->script(callsAnswer(QStringLiteral("s"),
                                {{QStringLiteral("run_powershell"), QStringLiteral("c1")}}));
    QVERIFY(m_session->compact().has_value());
    QCOMPARE(events<AiItemCompletedEvent>().last().item.failure_reason,
             std::optional<QString>(
                 QStringLiteral("The summary requested a tool; the conversation is unchanged.")));
    m_model->script(textAnswer(QStringLiteral("s2"), QStringLiteral("   ")));
    QVERIFY(m_session->compact().has_value());
    QCOMPARE(events<AiItemCompletedEvent>().last().item.failure_reason,
             std::optional<QString>(
                 QStringLiteral("The summary was empty; the conversation is unchanged.")));
    QCOMPARE(history().size(), before);
}

// F1 passed (B4), so the latch is on: a chat with no switch of its own, as the product builds
// it, compacts near the window like one switched on.
void TestAiCompaction::automaticCompactionRunsByDefaultWithTheLatchOn() {
    build(false, false, kSmallWindowTokens);
    runToolTurn(true);
    QCOMPARE(m_model->requests.size(), qsizetype{4});
    QVERIFY(m_model->requests.at(2).input.startsWith(QString(kAiCompactionPrompt)));
    QCOMPARE(events<AiTurnCompletedEvent>().last().terminal, QString(kAiTurnTerminalCompleted));
}

void TestAiCompaction::automaticCompactionRunsNearTheWindowWhenOn() {
    build(false, true, kSmallWindowTokens);
    runToolTurn(true);
    QCOMPARE(m_model->requests.size(), 4);
    QVERIFY(m_model->requests.at(2).input.startsWith(QString(kAiCompactionPrompt)));
    bool followup = false;
    for (const TurnItem& item : history()) {
        followup = followup || item.text.startsWith(QString(kAiAutoCompactionFollowup));
    }
    QVERIFY(followup);
    QVERIFY(m_model->requests.at(3).history.first().text.startsWith(QString(kAiCompactionPrefix)));
    QCOMPARE(events<AiTurnCompletedEvent>().last().terminal, QString(kAiTurnTerminalCompleted));
}

void TestAiCompaction::anOverflowIsCompactedOnceAndTheRoundResentFromHistory() {
    build(false, true, kSmallWindowTokens);
    runTurn(QStringLiteral("one"), QString(4000, QLatin1Char('x')));
    m_model->script(overflowAnswer());
    m_model->script(summaryAnswer());
    m_model->script(textAnswer(QStringLiteral("r3"), QStringLiteral("fits now")));
    QVERIFY(m_session
                ->sendMessage({.local_id = QStringLiteral("2"),
                               .text = QStringLiteral("two"),
                               .pre_round = {},
                               .display_text = {},
                               .attachment_ids = {}})
                .has_value());
    QTRY_VERIFY(!m_session->isRunning());
    QCOMPARE(events<AiTurnCompletedEvent>().last().terminal, QString(kAiTurnTerminalCompleted));
    const OpenAIResponseRequest& resent = m_model->requests.last();
    QVERIFY(resent.input.isEmpty());
    qsizetype twos = 0;
    for (const TurnItem& item : history()) {
        twos += item.kind == TurnItemKind::UserMessage && item.text == QStringLiteral("two") ? 1
                                                                                             : 0;
    }
    QCOMPARE(twos, qsizetype{1});
    // A second overflow in the same turn fails it as an overflow, offering compaction.
    m_model->script(overflowAnswer());
    m_model->script(summaryAnswer());
    m_model->script(overflowAnswer());
    QVERIFY(m_session
                ->sendMessage({.local_id = QStringLiteral("3"),
                               .text = QStringLiteral("three"),
                               .pre_round = {},
                               .display_text = {},
                               .attachment_ids = {}})
                .has_value());
    QTRY_VERIFY(!m_session->isRunning());
    const AiTurnCompletedEvent failed = events<AiTurnCompletedEvent>().last();
    QCOMPARE(failed.terminal, QString(kAiTurnTerminalFailed));
    QCOMPARE(failed.error_kind, std::optional<QString>(QStringLiteral("context_overflow")));
}

void TestAiCompaction::stopDuringAnOverflowCompactionEndsTheTurnOnce() {
    build(false, true, kSmallWindowTokens);
    runTurn(QStringLiteral("one"), QString(4000, QLatin1Char('x')));
    const qsizetype before = history().size();
    m_model->script(overflowAnswer());
    FakeModelAnswer held = summaryAnswer();
    held.held = true;
    m_model->script(held);
    m_events.clear();
    const auto accepted = m_session->sendMessage({.local_id = QStringLiteral("2"),
                                                  .text = QStringLiteral("two"),
                                                  .pre_round = {},
                                                  .display_text = {},
                                                  .attachment_ids = {}});
    QVERIFY(accepted.has_value());
    QTRY_VERIFY(m_compaction->isRunning());
    m_session->stop();
    QTRY_VERIFY(!m_session->isRunning());
    QVERIFY(!m_compaction->isRunning());
    m_model->answerHeld();  // a late summary changes nothing
    QTest::qWait(50);
    const auto completed = events<AiTurnCompletedEvent>();
    QCOMPARE(completed.size(), 1);
    QCOMPARE(completed.first().turn_id, accepted->turn_id);
    QCOMPARE(completed.first().terminal, QString(kAiTurnTerminalCancelled));
    // The round's words were recorded when it was composed; no summary was committed.
    QCOMPARE(history().size(), before + 1);
    QCOMPARE(history().last().kind, TurnItemKind::UserMessage);
}

void TestAiCompaction::theMeterReadsTheVendorsCount() {
    build(false, false, kWindowTokens);
    FakeModelAnswer answer = textAnswer(QStringLiteral("r1"), QStringLiteral("hi"));
    answer.result->usage.input_tokens = 70'000;
    answer.result->usage.output_tokens = 500;
    m_model->script(answer);
    QVERIFY(m_session
                ->sendMessage({.local_id = QStringLiteral("1"),
                               .text = QStringLiteral("one"),
                               .pre_round = {},
                               .display_text = {},
                               .attachment_ids = {}})
                .has_value());
    QTRY_VERIFY(!m_session->isRunning());
    const auto usage = events<AiContextUsageEvent>();
    QCOMPARE(usage.size(), 1);
    QCOMPARE(usage.first().used_tokens, qint64{70'500});
    QCOMPARE(usage.first().pressure, QStringLiteral("medium"));
}

void TestAiCompaction::recallReadsThroughTheStage() {
    build(false, false, kWindowTokens);
    TurnItem call;
    call.kind = TurnItemKind::FunctionCall;
    call.call_id = QStringLiteral("big");
    call.name = QStringLiteral("run_powershell");
    TurnItem output;
    output.kind = TurnItemKind::FunctionOutput;
    output.call_id = QStringLiteral("big");
    output.output = QString(kAiObsPackThresholdChars + 100, QLatin1Char('r'));
    QString error;
    QVERIFY(TurnHistoryStore(m_store).append({call, output}, &error));
    const AiRecallOutcome page = m_compaction->recall(QStringLiteral("{\"id\":\"big\"}"));
    QVERIFY(page.ok());
    QVERIFY(page.output.contains(QStringLiteral("returned by the run_powershell tool")));
}

// H6: H7's compaction and a resumed turn share the requester. A Resume while a compaction runs is
// refused and the call keeps waiting; once it ends, the same Resume starts its turn. (The stage is
// started directly, as the automatic path does: the session's own compact() refuses while calls
// wait, the next test.)
void TestAiCompaction::aResumeWaitsForTheCompactionRunning() {
    build(false, false, kWindowTokens);
    runTurn(QStringLiteral("one"), QStringLiteral("first"));
    reopenWithACallWaitingForResume();
    FakeModelAnswer held = summaryAnswer();
    held.held = true;
    m_model->script(held);
    const AiTurnSettings settings{.selection =
                                      ModelSelectionValue{.vendor_id = sak::test::kLoopVendor,
                                                          .model_id = sak::test::kLoopToolModel,
                                                          .effort = {}},
                                  .mode = AiAccessMode::AssistedFullAccess};
    QVERIFY(m_compaction->compact(settings, [](AiContextVerdict /*verdict*/) {}).has_value());
    QVERIFY(m_compaction->isRunning());
    const auto refused = m_session->resume();
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(),
             QStringLiteral("Wait for the chat to finish compacting, then resume."));
    QVERIFY(!m_session->isRunning());
    QCOMPARE(m_session->pendingResumeCalls().size(), qsizetype{1});
    QCOMPARE(m_model->requests.size(), qsizetype{1});  // the summary's, nothing beside it
    QVERIFY(m_tools->rounds.isEmpty());
    m_model->answerHeld();
    QTRY_VERIFY(!m_compaction->isRunning());
    const auto resumed = m_session->resume();
    QVERIFY2(resumed.has_value(), qPrintable(resumed ? QString() : resumed.error()));
    QVERIFY(m_session->pendingResumeCalls().isEmpty());
    m_session->stop();
    QTRY_VERIFY(!m_session->isRunning());
}

// H6: calls still waiting for Resume are the end of the history; a compaction now would summarize
// over the question they wait on. It is refused, nothing starts, and the calls keep waiting.
void TestAiCompaction::aCompactionWaitsForCallsWaitingForResume() {
    build(false, false, kWindowTokens);
    runTurn(QStringLiteral("one"), QStringLiteral("first"));
    reopenWithACallWaitingForResume();
    const qsizetype before = history().size();
    m_events.clear();
    const auto refused = m_session->compact();
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(),
             QStringLiteral("Resume the waiting tool calls first, then compact the chat."));
    QVERIFY(!m_compaction->isRunning());
    QVERIFY(m_model->requests.isEmpty());
    QVERIFY(m_events.isEmpty());
    QCOMPARE(history().size(), before);
    QCOMPARE(m_session->pendingResumeCalls().size(), qsizetype{1});
}

QTEST_GUILESS_MAIN(TestAiCompaction)
#include "test_ai_compaction.moc"
