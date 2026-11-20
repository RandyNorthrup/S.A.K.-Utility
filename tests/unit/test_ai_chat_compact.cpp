// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_compact.cpp
/// @brief H7's compaction on the mounted chat, end to end: the page's compact command (its context
/// meter, /compact) through AiChatController to the product session (AiChatSessionBundle: L4c's
/// real ModelClient against a scripted loopback vendor, H7's AiCompaction). A compaction the page
/// asks for runs and its row reaches the page; each of H7's refusals reaches the page as a warning
/// notice in the session's own words: nothing said yet, a reply still running, a compaction
/// already running, and a report asked for while the chat compacts.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_approval_gate_recorder.h"
#include "sak/ai/agent/ai_chat_report.h"
#include "sak/ai/agent/ai_chat_session_factory.h"
#include "sak/ai/agent/ai_compaction_history.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_transcript_item.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate.h"
#include "sak/ai/ai_human_gate_store.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_turn_history.h"
#include "sak/ai_chat/ai_chat_bridge.h"
#include "sak/ai_chat/ai_chat_controller.h"
#include "sak/ai_chat/ai_webview_protocol.h"

#include "support/ai_fake_tool_runner.h"
#include "support/ai_protocol_schema_check.h"
#include "support/loopback_model_vendor.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace sak::ai;

namespace {

constexpr int kWaitMs = 15'000;
/// How long the loopback vendor holds a reply, so a turn or a compaction is still running when
/// the page asks again.
constexpr int kHeldReplyMs = 2000;

/// The refusals the session says (ai_agent_session_engine.cpp, ai_compaction.cpp), word for word.
const QString kWaitForTheReply = QStringLiteral("Wait for the reply to finish, then compact.");
const QString kCompactionBusy = QStringLiteral("A compaction is already running.");
const QString kWaitForTheWaitingCalls =
    QStringLiteral("Resume the waiting tool calls first, then compact the chat.");

/// The second turn S.A.K. closed in: it asked to run a command, and the card for it waited.
const QString kClosedTurn = QStringLiteral("t-closed");
const QString kWaitingCallId = QStringLiteral("c-waiting");
const QString kWaitingArgs = QStringLiteral("{\"command\":\"Restart-Service -Name Spooler\"}");

/// Appends to @p store's open chat a turn closed while its command's card waited: the item log's
/// open row and card, the turn history's call, and the waiting gate (as S.A.K. leaves a chat it
/// closed then). False when it could not be written.
bool appendATurnClosedWhileACardWaits(const ConversationStore& store) {
    AiTranscriptItem row;
    row.item_id = QStringLiteral("row-waiting");
    row.kind = QString(kAiItemKindToolCall);
    row.status = QString(kAiItemStatusInProgress);
    row.turn_id = kClosedTurn;
    row.tool = QStringLiteral("run_powershell");
    row.args = kWaitingArgs;
    AiApprovalRequestedEvent card;
    card.approval_id = QStringLiteral("a-waiting");
    card.item_id = row.item_id;
    card.tool_name = QStringLiteral("run_powershell");
    card.raw_args = kWaitingArgs;
    card.turn_id = kClosedTurn;
    const QVector<QJsonObject> records{
        aiItemLogEventRecord(AiTurnStartedEvent{.turn_id = kClosedTurn}),
        aiItemLogEventRecord(AiItemStartedEvent{.item = row}),
        aiItemLogEventRecord(card),
    };
    TurnItem call;
    call.kind = TurnItemKind::FunctionCall;
    call.call_id = kWaitingCallId;
    call.name = QStringLiteral("run_powershell");
    call.arguments_json = kWaitingArgs;
    call.vendor_id = sak::test::kLoopVendor;
    call.model_id = sak::test::kLoopToolModel;
    call.turn_id = kClosedTurn;
    AiHumanGate gate;
    gate.gate_id = card.approval_id;
    gate.kind = QString(kAiGateKindToolApproval);
    gate.name = QStringLiteral("run_powershell");
    gate.status = humanGateWaitingStatus();
    gate.metadata.insert(QStringLiteral("raw_args"), kWaitingArgs);
    gate.metadata.insert(QStringLiteral("turn_id"), kClosedTurn);
    const AiHumanGateStore gates(QDir(store.rootDirectory()).filePath(store.currentSessionId()));
    QString error;
    return store.appendItemRecords(records, &error) &&
           store.appendTurnRecords(QVector<QJsonObject>{call.toJson()}, &error) &&
           gates.appendGate(gate, error);
}

/// The notice the controller posts for a refused compaction.
QString compactRefused(const QString& reason) {
    return QStringLiteral("Compacting the conversation was not taken: ") + reason;
}

}  // namespace

class TestAiChatCompact : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();

    void pageCompact_afterATurn_compactsAndTheRowReachesThePage();
    void pageCompact_onANewChat_saysNothingToCompactYet();
    void pageCompact_whileAReplyRuns_saysToWaitForTheReply();
    void pageCompact_whileACompactionRuns_saysOneIsAlreadyRunning();
    void pageReport_whileTheChatCompacts_saysToWaitForTheCompaction();
    void pageCompact_whileCallsWaitForResume_isRefusedInTheEnginesWords();

private:
    void build(const std::vector<sak::test::LoopbackHttpReply>& replies);
    /// The page's controller on the bridge for the open bundle, its page ready.
    void bindController();
    void pageSends(const QJsonObject& message);
    void pageSendsMessage(const QString& text);
    /// One turn the vendor answers at once, then a compaction whose summary it holds: the chat
    /// is compacting when this returns.
    void compactAfterOneTurn();
    [[nodiscard]] QList<QJsonObject> posted() const;
    [[nodiscard]] QStringList warningNotices() const;
    [[nodiscard]] qsizetype agentEventsOf(QLatin1StringView type) const;
    [[nodiscard]] bool compactionRowCompleted() const;

    QJsonObject m_schema;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<sak::test::ScriptedLoopbackHttpServer> m_server;
    std::unique_ptr<ModelVendorRegistry> m_vendors;
    std::unique_ptr<ModelClient> m_client;
    std::unique_ptr<sak::test::AiFakeToolRunner> m_runner;
    std::unique_ptr<AiApprovalService> m_approvals;
    std::unique_ptr<ModelCredentialStore> m_credentials;
    std::shared_ptr<ConversationStore> m_store;
    /// The services every bundle of the test's chat is made with (a reopened chat's too).
    std::optional<AiChatSessionServices> m_services;
    std::unique_ptr<AiChatSessionBundle> m_bundle;
    std::unique_ptr<AiChatBridge> m_bridge;
    std::unique_ptr<QSignalSpy> m_to_page;
    std::unique_ptr<AiChatController> m_controller;
};

void TestAiChatCompact::initTestCase() {
    const auto schema =
        sak::test::aiLoadProtocolSchema(QStringLiteral("host-to-webview.schema.json"));
    QVERIFY2(schema.has_value(), qPrintable(schema ? QString{} : schema.error()));
    m_schema = *schema;
}

void TestAiChatCompact::init() {
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
}

void TestAiChatCompact::cleanup() {
    // Every message the page received conforms to the protocol.
    for (const QJsonObject& message : posted()) {
        QCOMPARE(sak::test::aiSchemaViolations(message, m_schema), QStringList());
    }
    if (m_bundle) {
        QCOMPARE(m_bundle->session().refusedEvents(), qsizetype{0});
    }
    m_controller.reset();
    m_to_page.reset();
    m_bridge.reset();
    m_bundle.reset();
    m_services.reset();
    m_client.reset();
    m_server.reset();
}

void TestAiChatCompact::build(const std::vector<sak::test::LoopbackHttpReply>& replies) {
    m_server = std::make_unique<sak::test::ScriptedLoopbackHttpServer>(replies);
    auto vendors = sak::test::loopbackVendors(m_server->origin());
    QVERIFY(vendors);
    m_vendors = std::make_unique<ModelVendorRegistry>(std::move(*vendors));
    m_client = std::make_unique<ModelClient>(sak::test::loopCredentials(), m_vendors.get());
    m_runner = std::make_unique<sak::test::AiFakeToolRunner>();
    m_approvals = std::make_unique<AiApprovalService>(
        []() { return AiApprovalContext{.mode = AiAccessMode::AssistedFullAccess}; });
    m_credentials = std::make_unique<ModelCredentialStore>(
        std::make_shared<ModelCredentialSource>(), m_dir->filePath(QStringLiteral("credentials")));
    m_store = std::make_shared<ConversationStore>(m_dir->filePath(QStringLiteral("sessions")));
    QVERIFY(m_store->startSession(QStringLiteral("compact test")));
    m_services = AiChatSessionServices{
        .client = m_client.get(),
        .runner = m_runner.get(),
        .approvals = m_approvals.get(),
        .credentials = m_credentials.get(),
        .vault_presenter = nullptr,
        .store = m_store,
        .take_turn_settings = []() -> std::expected<AiTurnSettings, QString> {
            return AiTurnSettings{.selection =
                                      ModelSelectionValue{.vendor_id = sak::test::kLoopVendor,
                                                          .model_id = sak::test::kLoopToolModel},
                                  .mode = AiAccessMode::AssistedFullAccess};
        },
        .prompt_input =
            [](AiAccessMode mode) {
                return AiSystemPromptInput{.mode = mode, .today = QStringLiteral("2026-12-01")};
            },
        .tool_context = [](const AiToolRoundInput&) { return AiToolCallContext{}; },
        .item_log_failure = {},
        .path_allowed =
            [root = QDir(m_dir->path()).canonicalPath()](const QString& path) {
                return QDir::cleanPath(path).startsWith(root + u'/', Qt::CaseInsensitive);
            },
    };
    m_bundle = std::make_unique<AiChatSessionBundle>(*m_services);
    m_bundle->startNewChat();
    // The page: the chat's controller on its bridge, the open chat's report behind /report.
    m_bridge = std::make_unique<AiChatBridge>();
    m_to_page = std::make_unique<QSignalSpy>(m_bridge.get(), &sak::WebHostBridge::hostMessage);
    bindController();
}

void TestAiChatCompact::bindController() {
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.write_report = [this](AiReportFormat format) {
        return m_bundle->writeReport(format);
    };
    m_controller = std::make_unique<AiChatController>(m_bridge.get(),
                                                      &m_bundle->session(),
                                                      std::move(options));
    m_bridge->helloAnswered();
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("ready")}});
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
    m_to_page->clear();
}

void TestAiChatCompact::pageSends(const QJsonObject& message) {
    m_bridge->receive(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

void TestAiChatCompact::pageSendsMessage(const QString& text) {
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("sendMessage")},
                          {QStringLiteral("localId"), QStringLiteral("l1")},
                          {QStringLiteral("text"), text},
                          {QStringLiteral("attachmentIds"), QJsonArray{}}});
}

void TestAiChatCompact::compactAfterOneTurn() {
    build({sak::test::sseReply(
               {sak::test::completedEventWith("resp_1", sak::test::messageItem("All good"))}),
           sak::test::sseReply({sak::test::completedEventWith(
                                   "resp_2", sak::test::messageItem("## Goal\ncheck the PC"))},
                               kHeldReplyMs)});
    pageSendsMessage(QStringLiteral("Check the PC"));
    QTRY_COMPARE_WITH_TIMEOUT(agentEventsOf(AiTurnCompletedEvent::kType), qsizetype{1}, kWaitMs);
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("compact")}});
    QVERIFY(m_bundle->compaction().isRunning());
    QCOMPARE(warningNotices(), QStringList());
}

QList<QJsonObject> TestAiChatCompact::posted() const {
    QList<QJsonObject> messages;
    if (!m_to_page) {
        return messages;
    }
    for (const QList<QVariant>& call : *m_to_page) {
        messages.append(QJsonDocument::fromJson(call.at(0).toString().toUtf8()).object());
    }
    return messages;
}

QStringList TestAiChatCompact::warningNotices() const {
    QStringList texts;
    for (const QJsonObject& message : posted()) {
        if (message.value(QStringLiteral("type")).toString() == host_message::kNotice &&
            message.value(QStringLiteral("level")).toString() == kAiNoticeLevelWarning) {
            texts.append(message.value(QStringLiteral("text")).toString());
        }
    }
    return texts;
}

qsizetype TestAiChatCompact::agentEventsOf(QLatin1StringView type) const {
    qsizetype count = 0;
    for (const QJsonObject& message : posted()) {
        if (message.value(QStringLiteral("type")).toString() == host_message::kAgentEvent &&
            message.value(QStringLiteral("event"))
                    .toObject()
                    .value(QStringLiteral("type"))
                    .toString() == type) {
            ++count;
        }
    }
    return count;
}

bool TestAiChatCompact::compactionRowCompleted() const {
    return std::ranges::any_of(posted(), [](const QJsonObject& message) {
        const QJsonObject event = message.value(QStringLiteral("event")).toObject();
        const QJsonObject item = event.value(QStringLiteral("item")).toObject();
        return event.value(QStringLiteral("type")).toString() == AiItemCompletedEvent::kType &&
               item.value(QStringLiteral("kind")).toString() == kAiItemKindCompaction;
    });
}

// The page's compact (its context meter, /compact) after a turn: H7 summarizes the chat, and the
// compaction's row reaches the page completed, with no warning.
void TestAiChatCompact::pageCompact_afterATurn_compactsAndTheRowReachesThePage() {
    compactAfterOneTurn();
    QTRY_VERIFY_WITH_TIMEOUT(!m_bundle->compaction().isRunning(), kWaitMs);
    QTRY_VERIFY_WITH_TIMEOUT(compactionRowCompleted(), kWaitMs);
    QCOMPARE(warningNotices(), QStringList());
}

// A chat with nothing said yet: H7 refuses, and the page says so in H7's words.
void TestAiChatCompact::pageCompact_onANewChat_saysNothingToCompactYet() {
    build({});
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("compact")}});
    QVERIFY(!m_bundle->compaction().isRunning());
    QCOMPARE(warningNotices(), QStringList{compactRefused(QString(kAiNothingToCompact))});
}

// A reply still running: the session refuses, and the page says to wait for it.
void TestAiChatCompact::pageCompact_whileAReplyRuns_saysToWaitForTheReply() {
    build({sak::test::sseReply({sak::test::completedEventWith("resp_1",
                                                              sak::test::messageItem("All good"))},
                               kHeldReplyMs)});
    pageSendsMessage(QStringLiteral("Check the PC"));
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("compact")}});
    QVERIFY(!m_bundle->compaction().isRunning());
    QCOMPARE(warningNotices(), QStringList{compactRefused(kWaitForTheReply)});
    QTRY_COMPARE_WITH_TIMEOUT(agentEventsOf(AiTurnCompletedEvent::kType), qsizetype{1}, kWaitMs);
}

// A compaction already running: a second compact is refused, and the page says one is running.
void TestAiChatCompact::pageCompact_whileACompactionRuns_saysOneIsAlreadyRunning() {
    compactAfterOneTurn();
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("compact")}});
    QCOMPARE(warningNotices(), QStringList{compactRefused(kCompactionBusy)});
    QTRY_VERIFY_WITH_TIMEOUT(!m_bundle->compaction().isRunning(), kWaitMs);
}

// The page's /report while the chat compacts: no report is written, and the page says to wait
// for the compaction (the summary rewrites the history the report reads).
void TestAiChatCompact::pageReport_whileTheChatCompacts_saysToWaitForTheCompaction() {
    compactAfterOneTurn();
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("runReport")},
                          {QStringLiteral("requestId"), QStringLiteral("r1")},
                          {QStringLiteral("argumentsText"), QStringLiteral("md")}});
    QCOMPARE(warningNotices(),
             QStringList{QStringLiteral("No report was written: ") +
                         QString(kAiChatReportWaitForCompaction)});
    QVERIFY(
        QDir(m_store->artifactSubdir(QStringLiteral("reports"))).entryList(QDir::Files).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!m_bundle->compaction().isRunning(), kWaitMs);
}

// (h)'s guard, with history to compact: a chat closed while a command's card waited and opened
// again has that call waiting for Resume (H6's resume plan). A page compact is refused in the
// engine's words, and no compaction reaches the vendor; only a missing guard lets it run.
void TestAiChatCompact::pageCompact_whileCallsWaitForResume_isRefusedInTheEnginesWords() {
    build({sak::test::sseReply(
               {sak::test::completedEventWith("resp_1", sak::test::messageItem("All good"))}),
           sak::test::sseReply({sak::test::completedEventWith(
               "resp_2", sak::test::messageItem("## Goal\nnever asked"))})});
    pageSendsMessage(QStringLiteral("Check the PC"));
    QTRY_COMPARE_WITH_TIMEOUT(agentEventsOf(AiTurnCompletedEvent::kType), qsizetype{1}, kWaitMs);
    // S.A.K. closes with a second turn's command card waiting, then opens the chat again.
    const QString chat = m_store->currentSessionId();
    m_controller.reset();
    m_bundle.reset();
    QVERIFY(appendATurnClosedWhileACardWaits(*m_store));
    m_bundle = std::make_unique<AiChatSessionBundle>(*m_services);
    const auto opened = m_bundle->openChat(chat);
    QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error()));
    QCOMPARE(m_bundle->session().pendingResumeCalls().size(), qsizetype{1});
    bindController();
    const std::size_t asked_before = m_server->requests().size();

    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("compact")}});

    // The guard's own words, first: a compaction that ran has none.
    QCOMPARE(warningNotices(), QStringList{compactRefused(kWaitForTheWaitingCalls)});
    QVERIFY(!m_bundle->compaction().isRunning());
    QTest::qWait(kHeldReplyMs / 4);
    QCOMPARE(m_server->requests().size(), asked_before);
    QCOMPARE(m_bundle->session().pendingResumeCalls().size(), qsizetype{1});
}

QTEST_MAIN(TestAiChatCompact)
#include "test_ai_chat_compact.moc"
