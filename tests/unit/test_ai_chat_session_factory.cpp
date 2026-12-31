// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_session_factory.cpp
/// @brief The product chat session end to end (AiChatSessionBundle): L4c's real ModelClient
/// against a scripted loopback vendor, H3's tool runner contract (its fake), the real approval
/// service, composer and scheduler. A turn with a tool call answers the call and sends its output
/// on the chained continuation; a 500 fails the turn as server and leaves the key alone; a 401
/// fails it as auth and says so to the host; S.A.K.'s identity leads the instructions sent. A
/// report (H6) waits for the turn and for a compaction, then goes into the chat's reports folder.
/// A fork carries the chat's attached files across (H6's copy_context hook, H4's context).

#include "sak/ai/agent/ai_chat_history_facts.h"
#include "sak/ai/agent/ai_chat_report.h"
#include "sak/ai/agent/ai_chat_session_factory.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_store.h"

#include "../support/ai_fake_tool_runner.h"
#include "../support/loopback_model_vendor.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

using namespace sak::ai;

namespace {

constexpr int kWaitMs = 15'000;

// What 0.9.4 does to a chat's manifest: writes it back with only its own keys, so the history
// facts (forked_from, finished_turns) are gone. False if it could not be read or written.
bool rewriteAs094(const QString& manifest) {
    QJsonObject object;
    {
        QFile in(manifest);
        if (!in.open(QIODevice::ReadOnly)) {
            return false;
        }
        object = QJsonDocument::fromJson(in.readAll()).object();
    }
    object.remove(QStringLiteral("forked_from"));
    object.remove(QStringLiteral("finished_turns"));
    QFile out(manifest);
    return out.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           out.write(QJsonDocument(object).toJson()) > 0;
}

}  // namespace

class TestAiChatSessionFactory : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void aToolTurnRunsTheCallAndSendsItsOutput();
    void aServerErrorFailsAsServerAndLeavesTheKeyAlone();
    void anAuthFailureFailsAsAuthAndTellsTheHost();
    void aForkOpensANewSessionWithTheConversation();
    void theChatsOwnTools_neverReachTheSharedRunner();
    void aReportWaitsForTheTurnThenGoesIntoTheReportsFolder();
    void aReportWaitsForACompaction();
    void aForkCarriesTheChatsAttachedFiles();
    void historyFacts_countEachTurnAndFillAnOldChatAsItOpens();

private:
    void build(const std::vector<sak::test::LoopbackHttpReply>& replies);
    [[nodiscard]] QList<AiTurnCompletedEvent> completions() const;

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<sak::test::ScriptedLoopbackHttpServer> m_server;
    std::unique_ptr<ModelVendorRegistry> m_vendors;
    std::unique_ptr<ModelClient> m_client;
    std::unique_ptr<sak::test::AiFakeToolRunner> m_runner;
    std::unique_ptr<AiApprovalService> m_approvals;
    std::unique_ptr<ModelCredentialStore> m_credentials;
    std::shared_ptr<ConversationStore> m_store;
    /// The services every bundle of the case's chat is made with (a reopened chat's too).
    std::optional<AiChatSessionServices> m_services;
    std::unique_ptr<AiChatSessionBundle> m_bundle;
    QList<AiAgentEvent> m_events;
};

void TestAiChatSessionFactory::init() {
    m_dir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_dir->isValid());
    m_events.clear();
}

void TestAiChatSessionFactory::cleanup() {
    if (m_bundle) {
        QCOMPARE(m_bundle->session().refusedEvents(), qsizetype{0});
    }
    m_bundle.reset();
    m_services.reset();
    // The chat's store goes before the case's folder: a report's artifact folder stays pinned
    // (undeletable) while the store lives. Then what the bundle was made with.
    m_store.reset();
    m_credentials.reset();
    m_approvals.reset();
    m_runner.reset();
    m_client.reset();
    m_server.reset();
    m_vendors.reset();
    const QString dir = m_dir ? m_dir->path() : QString();
    m_dir.reset();
    QVERIFY2(dir.isEmpty() || !QFileInfo::exists(dir),
             qPrintable(QStringLiteral(
                            "test_ai_chat_session_factory: the test's folder was left behind: %1")
                            .arg(dir)));
}

void TestAiChatSessionFactory::build(const std::vector<sak::test::LoopbackHttpReply>& replies) {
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
    QVERIFY(m_store->startSession(QStringLiteral("factory test")));
    m_services.emplace(AiChatSessionServices{
        .client = m_client.get(),
        .runner = m_runner.get(),
        .approvals = m_approvals.get(),
        .credentials = m_credentials.get(),
        .vault_presenter = nullptr,
        .store = m_store,
        .take_turn_settings = []() -> std::expected<AiTurnSettings, QString> {
            return AiTurnSettings{.selection =
                                      ModelSelectionValue{.vendor_id = sak::test::kLoopVendor,
                                                          .model_id = sak::test::kLoopToolModel,
                                                          .effort = {}},
                                  .mode = AiAccessMode::AssistedFullAccess};
        },
        .prompt_input =
            [](AiAccessMode mode) {
                return AiSystemPromptInput{.mode = mode,
                                           .today = QStringLiteral("2026-11-24"),
                                           .workflow_catalog = {},
                                           .skill_catalog = {},
                                           .context_notes = {},
                                           .session_memory = {}};
            },
        .session_tools = {},
        .tool_context = [](const AiToolRoundInput&) { return AiToolCallContext{}; },
        .item_log_failure = {},
        .flow_listed = {},
        // The test's own folder only, as the host allows only this PC's own drives.
        .path_allowed =
            [root = QDir(m_dir->path()).canonicalPath()](const QString& path) {
                return QDir::cleanPath(path).startsWith(root + u'/', Qt::CaseInsensitive);
            },
    });
    m_bundle = std::make_unique<AiChatSessionBundle>(*m_services);
    m_bundle->session().setEventSink([this](const AiAgentEvent& event) { m_events.append(event); });
}

QList<AiTurnCompletedEvent> TestAiChatSessionFactory::completions() const {
    QList<AiTurnCompletedEvent> out;
    for (const AiAgentEvent& event : m_events) {
        if (const auto* completed = std::get_if<AiTurnCompletedEvent>(&event)) {
            out.append(*completed);
        }
    }
    return out;
}

void TestAiChatSessionFactory::aToolTurnRunsTheCallAndSendsItsOutput() {
    build({sak::test::sseReply({sak::test::completedEventWith(
               "resp_1", sak::test::functionCallItem("call_1", "inventory"))}),
           sak::test::sseReply(
               {sak::test::completedEventWith("resp_2", sak::test::messageItem("All good"))})});
    const auto accepted = m_bundle->session().sendMessage({.local_id = QStringLiteral("l1"),
                                                           .text = QStringLiteral("Check the PC"),
                                                           .pre_round = {},
                                                           .display_text = {},
                                                           .attachment_ids = {}});
    QVERIFY(accepted);
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCompleted));
    QCOMPARE(m_runner->startedRequests().size(), qsizetype{1});
    QCOMPARE(m_runner->startedRequests().front().call.call_id, QStringLiteral("call_1"));
    // A copy: requests() returns its vector by value, so a reference into it would dangle.
    const std::vector<std::string> requests = m_server->requests();
    QCOMPARE(requests.size(), size_t{2});
    const std::string& first = requests.at(0);
    QVERIFY(first.find("S.A.K. Utility AI Assistant") != std::string::npos);
    const std::string& second = requests.at(1);
    QVERIFY(second.find(R"("previous_response_id":"resp_1")") != std::string::npos);
    QVERIFY(second.find(R"("call_id":"call_1")") != std::string::npos);
    QVERIFY(second.find("function_call_output") != std::string::npos);
}

void TestAiChatSessionFactory::aServerErrorFailsAsServerAndLeavesTheKeyAlone() {
    build({sak::test::jsonReply(500, R"({"error":{"type":"server_error","message":"boom"}})")});
    QSignalSpy rejected(&m_bundle->session(), &AiAgentSession::credentialRejected);
    QVERIFY(m_bundle->session().sendMessage({.local_id = QStringLiteral("l1"),
                                             .text = QStringLiteral("hi"),
                                             .pre_round = {},
                                             .display_text = {},
                                             .attachment_ids = {}}));
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    QCOMPARE(completions().front().error_kind, std::optional<QString>(QStringLiteral("server")));
    QCOMPARE(rejected.count(), 0);
}

void TestAiChatSessionFactory::anAuthFailureFailsAsAuthAndTellsTheHost() {
    build({sak::test::jsonReply(401,
                                R"({"error":{"type":"invalid_request_error","message":"no"}})")});
    QSignalSpy rejected(&m_bundle->session(), &AiAgentSession::credentialRejected);
    QSignalSpy offered(&m_bundle->session(), &AiAgentSession::actionOffered);
    QVERIFY(m_bundle->session().sendMessage({.local_id = QStringLiteral("l1"),
                                             .text = QStringLiteral("hi"),
                                             .pre_round = {},
                                             .display_text = {},
                                             .attachment_ids = {}}));
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    QCOMPARE(completions().front().error_kind, std::optional<QString>(QStringLiteral("auth")));
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(offered.count(), 1);
}

// H6: a fork of the chat is a new bundle opened on the fork, its conversation restored from the
// item log the first bundle wrote (startNewChat), and the store's open chat is the fork.
void TestAiChatSessionFactory::aForkOpensANewSessionWithTheConversation() {
    build({sak::test::sseReply(
        {sak::test::completedEventWith("resp_1", sak::test::messageItem("All good"))})});
    m_bundle->startNewChat();
    const QString source = m_store->currentSessionId();
    QVERIFY(m_bundle->session()
                .sendMessage({.local_id = QStringLiteral("l1"),
                              .text = QStringLiteral("Check the PC"),
                              .pre_round = {},
                              .display_text = {},
                              .attachment_ids = {}})
                .has_value());
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    auto forked = m_bundle->fork(std::nullopt);
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    QVERIFY(m_store->currentSessionId() != source);
    bool found = false;
    for (const AiTranscriptItem& item : (*forked)->session().conversation().items()) {
        found = found || (item.kind == QString(kAiItemKindUserMessage) &&
                          item.text == QStringLiteral("Check the PC"));
    }
    QVERIFY(found);
    QCOMPARE((*forked)->session().refusedEvents(), qsizetype{0});
}

// H5: the chat's own tools are answered in front of the shared runner, which never sees them; the
// cards name the chat they belong to.
void TestAiChatSessionFactory::theChatsOwnTools_neverReachTheSharedRunner() {
    build({sak::test::sseReply({sak::test::completedEventWith(
               "resp_1", sak::test::functionCallItem("call_1", "todo_write"))}),
           sak::test::sseReply(
               {sak::test::completedEventWith("resp_2", sak::test::messageItem("Noted"))})});
    m_bundle->startNewChat();
    QCOMPARE(m_bundle->sessionTools().questions().snapshot().session_id,
             m_store->currentSessionId());
    QVERIFY(m_bundle->session()
                .sendMessage({.local_id = QStringLiteral("l1"),
                              .text = QStringLiteral("Plan it"),
                              .pre_round = {},
                              .display_text = {},
                              .attachment_ids = {}})
                .has_value());
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCompleted));
    QVERIFY(m_runner->startedRequests().isEmpty());
    // Its arguments named no list, so the chat's runner refused it; the call still got its one
    // output, in the next request.
    const std::vector<std::string> requests = m_server->requests();
    QCOMPARE(requests.size(), size_t{2});
    QVERIFY(requests.at(1).find(R"("call_id":"call_1")") != std::string::npos);
    QVERIFY(requests.at(1).find("function_call_output") != std::string::npos);
}

// H6 Report export: refused while a turn runs (its rows are still open), then written into the
// chat's own reports folder with what the turn said.
void TestAiChatSessionFactory::aReportWaitsForTheTurnThenGoesIntoTheReportsFolder() {
    build({sak::test::sseReply(
        {sak::test::completedEventWith("resp_1", sak::test::messageItem("All good"))})});
    m_bundle->startNewChat();
    QVERIFY(m_bundle->session()
                .sendMessage({.local_id = QStringLiteral("l1"),
                              .text = QStringLiteral("Check the PC"),
                              .pre_round = {},
                              .display_text = {},
                              .attachment_ids = {}})
                .has_value());
    QVERIFY(m_bundle->session().isRunning());
    const auto refused = m_bundle->writeReport(AiReportFormat::Markdown);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(), QString(kAiChatReportWaitForTurn));
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);

    const auto written = m_bundle->writeReport(AiReportFormat::Markdown);
    QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));
    QCOMPARE(QDir::cleanPath(QFileInfo(*written).absolutePath()),
             QDir::cleanPath(m_store->artifactSubdir(QStringLiteral("reports"))));
    QFile report(*written);
    QVERIFY(report.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(report.readAll());
    QVERIFY(text.contains(QStringLiteral("You: Check the PC")));
    QVERIFY(text.contains(QStringLiteral("All good")));
}

// A compaction rewrites the chain the report reads (H7): an export waits for it, then works.
void TestAiChatSessionFactory::aReportWaitsForACompaction() {
    build({sak::test::sseReply(
               {sak::test::completedEventWith("resp_1", sak::test::messageItem("All good"))}),
           sak::test::sseReply({sak::test::completedEventWith(
               "resp_2", sak::test::messageItem("## Goal\ncheck the PC"))})});
    m_bundle->startNewChat();
    QVERIFY(m_bundle->session()
                .sendMessage({.local_id = QStringLiteral("l1"),
                              .text = QStringLiteral("Check the PC"),
                              .pre_round = {},
                              .display_text = {},
                              .attachment_ids = {}})
                .has_value());
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    QVERIFY(m_bundle->session().compact().has_value());
    QVERIFY(m_bundle->compaction().isRunning());
    const auto refused = m_bundle->writeReport(AiReportFormat::Markdown);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(), QString(kAiChatReportWaitForCompaction));
    QVERIFY(
        QDir(m_store->artifactSubdir(QStringLiteral("reports"))).entryList(QDir::Files).isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!m_bundle->compaction().isRunning(), kWaitMs);
    const auto written = m_bundle->writeReport(AiReportFormat::Markdown);
    QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));
}

// A fork copies the chat's context at its cut inside the copy (H6's copy_context hook): a file
// attached before the fork's last turn is in the fork's context when it opens.
void TestAiChatSessionFactory::aForkCarriesTheChatsAttachedFiles() {
    build({sak::test::sseReply(
        {sak::test::completedEventWith("resp_1", sak::test::messageItem("All good"))})});
    m_bundle->startNewChat();
    QVERIFY(m_bundle->context() != nullptr);
    const QString file =
        QDir(QDir(m_dir->path()).canonicalPath()).filePath(QStringLiteral("setup.log"));
    {
        QFile out(file);
        QVERIFY(out.open(QIODevice::WriteOnly));
        QVERIFY(out.write("setup ran") > 0);
    }
    const auto added = m_bundle->context()->add(file, AiChatContextKind::File);
    QVERIFY2(added.has_value(), qPrintable(added ? QString() : added.error()));
    QVERIFY(m_bundle->session()
                .sendMessage({.local_id = QStringLiteral("l1"),
                              .text = QStringLiteral("Read it"),
                              .pre_round = {},
                              .display_text = {},
                              .attachment_ids = {}})
                .has_value());
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    auto forked = m_bundle->fork(std::nullopt);
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    const AiChatContextStore* copy = (*forked)->context();
    QVERIFY(copy != nullptr);
    QCOMPARE(copy->chatId(), m_store->currentSessionId());
    QCOMPARE(copy->list().size(), qsizetype{1});
    QCOMPARE(copy->list().front().id, added->id);
    QCOMPARE((*forked)->session().refusedEvents(), qsizetype{0});
}

// H6's history facts through the product bundle: each finished turn is counted in the open
// chat's manifest; a chat whose manifest lost its facts (rewritten by 0.9.4) gets them from its
// item log as it opens, and counts on from there; the count is always what the log says.
void TestAiChatSessionFactory::historyFacts_countEachTurnAndFillAnOldChatAsItOpens() {
    build({sak::test::sseReply(
               {sak::test::completedEventWith("resp_1", sak::test::messageItem("One"))}),
           sak::test::sseReply(
               {sak::test::completedEventWith("resp_2", sak::test::messageItem("Two"))})});
    const QString root = m_dir->filePath(QStringLiteral("sessions"));
    const auto listed = [&root](const QString& id) -> std::optional<AiSessionInfo> {
        for (const AiSessionInfo& info : ConversationStore(root).listSessions()) {
            if (info.id == id) {
                return info;
            }
        }
        return std::nullopt;
    };
    m_bundle->startNewChat();
    const QString id = m_store->currentSessionId();
    QCOMPARE(listed(id)->finished_turns, std::optional<int>(0));
    QVERIFY(m_bundle->session()
                .sendMessage({.local_id = QStringLiteral("l1"),
                              .text = QStringLiteral("First"),
                              .pre_round = {},
                              .display_text = {},
                              .attachment_ids = {}})
                .has_value());
    QTRY_COMPARE_WITH_TIMEOUT(completions().size(), qsizetype{1}, kWaitMs);
    QTRY_COMPARE_WITH_TIMEOUT(listed(id)->finished_turns, std::optional<int>(1), kWaitMs);
    QCOMPARE(listed(id)->forked_from, std::optional<QString>(QString()));

    // 0.9.4 rewrites the manifest with only its own keys.
    QVERIFY(rewriteAs094(QDir(QDir(root).filePath(id)).filePath(QStringLiteral("manifest.json"))));
    QVERIFY(m_store->openSession(id));
    QVERIFY(!m_store->currentSessionInfo().hasHistoryFacts());

    // Reopened as the host opens a past chat: a new bundle on the same services, opened on it.
    const auto reopened = std::make_unique<AiChatSessionBundle>(*m_services);
    const auto opened = reopened->openChat(id);
    QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error()));
    QCOMPARE(listed(id)->finished_turns, std::optional<int>(1));
    QCOMPARE(listed(id)->forked_from, std::optional<QString>(QString()));
    QList<AiAgentEvent> events;
    reopened->session().setEventSink(
        [&events](const AiAgentEvent& event) { events.append(event); });
    QVERIFY(reopened->session()
                .sendMessage({.local_id = QStringLiteral("l2"),
                              .text = QStringLiteral("Second"),
                              .pre_round = {},
                              .display_text = {},
                              .attachment_ids = {}})
                .has_value());
    QTRY_VERIFY_WITH_TIMEOUT(
        std::ranges::any_of(events,
                            [](const AiAgentEvent& event) {
                                return std::holds_alternative<AiTurnCompletedEvent>(event);
                            }),
        kWaitMs);
    QTRY_COMPARE_WITH_TIMEOUT(listed(id)->finished_turns, std::optional<int>(2), kWaitMs);
    const auto from_log = aiChatHistoryFacts(*m_store, id);
    QVERIFY2(from_log.has_value(), qPrintable(from_log ? QString() : from_log.error()));
    QCOMPARE(from_log->finished_turns, 2);
    QCOMPARE(reopened->session().refusedEvents(), qsizetype{0});
}

QTEST_GUILESS_MAIN(TestAiChatSessionFactory)
#include "test_ai_chat_session_factory.moc"
