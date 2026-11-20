// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_panel_web_mount.cpp
/// @brief The REAL AiAssistantPanel in a build with the web host (label web-runtime): the first
/// automated test of the shipped build's chat wiring.
///  - Workflows first: opening the Workflows tab without ever showing Chat joins the chat's
///    session host and its one runner (no web view is made), so a run reaches that runner (a
///    guard-blocked step comes back with the runner's own refusal, never "not connected"); the
///    Chat page's later first show keeps the same host and runner, and the chat folders stay at
///    most one, then exactly one.
///  - The Chat page is the chat view, so the old chat never takes the shared model client's
///    turns: after the panel is built, and again after the client is connected once more, its
///    four turn slots do not listen to the client, while its model-list slot and its model
///    refusal record (a catalog write it keeps on purpose) do. A reply with a tool call that
///    reaches the old chat anyway is refused: nothing is dispatched, run or asked for. The
///    panel connects with pointers-to-member, so the checks disconnect the same way (as the
///    panel's friend): QObject::disconnect then says whether that exact connection existed.
///  - Smoke: the Chat sub-tab's first paint mounts the chat view, the page reaches ready, one
///    message typed into the page gets a reply from a loopback server behind the product's own
///    keyless LM Studio row (its endpoint and model list written with the product's own writers),
///    and the turn ends. The row is one the product offers: it has a recorded capture (the
///    "custom" row has none, so it is never offered), and its model is one the catalog says calls
///    tools.
/// Nothing leaves the machine. The files written into the portable data folder (the endpoint
/// settings, the LM Studio row's model list, the saved model choice, one workflow in the workflow
/// library's store) are saved first and restored, their absence too, in cleanup() and again in
/// cleanupTestCase(); the store's folders a test made (the workflow's, and those the library adds
/// when it opens the store) go too, and a folder that was there before is never removed. Chats go
/// to a temporary folder (ConversationStore's test root). Like every page suite, it has its own
/// main(): the web host is prepared before the application is made, so the Chat page really
/// starts.

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_selection.h"
#include "sak/ai/openai_response_types.h"
#include "sak/ai_assistant_panel.h"
#include "sak/ai_chat/ai_chat_controller.h"
#include "sak/ai_chat/ai_chat_session_host.h"
#include "sak/ai_chat/ai_chat_web_view.h"
#include "sak/ai_chat/ai_flow_chat_runs_forwarder.h"
#include "sak/app_action_service.h"
#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/flow/flow_chat_runs.h"
#include "sak/flow/flow_harness_host.h"
#include "sak/flows_panel.h"
#include "sak/panel_sub_tabs.h"
#include "sak/web_host_runtime.h"
#include "sak/windows11_theme.h"

#include "flow_test_support.h"
#include "support/loopback_model_vendor.h"
#include "support/web_host_page_suite.h"

#include <QAccessible>
#include <QApplication>
#include <QByteArrayView>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineView>

#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace sak {

namespace {

constexpr int kPaintTimeoutMs = 30'000;
constexpr int kScriptTimeoutMs = 5000;
/// The keyless local row the smoke turn runs through (a captured row, so the product offers it),
/// and the model its kept list holds (the row's catalog facts say it calls tools, so it is
/// offered too).
constexpr auto kLocalVendor = "lmstudio";
constexpr auto kLocalModel = "qwen3-0.6b";
/// What the loopback server answers, and what the page must show.
constexpr auto kReply = "The disk is healthy (loopback reply).";
/// The guard-blocked workflow FLOWS2 named: its one step's command the command family's guard
/// refuses inside prepare(), so nothing runs.
constexpr auto kGuardFlowFile = "guard-blocked-step.json";
constexpr auto kGuardFlowName = "Guard blocked dump";
constexpr auto kGuardRefusal = "Blocked binary file dump";

/// A file in the portable data folder as it was before the test: its bytes, or its absence.
struct SavedFile {
    QString path;
    bool existed{false};
    QByteArray bytes;
};

SavedFile saveFile(const QString& path) {
    SavedFile saved{.path = path, .existed = QFile::exists(path), .bytes = {}};
    if (saved.existed) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            saved.bytes = file.readAll();
        }
    }
    return saved;
}

/// Puts @p saved back; true when the file is as it was.
bool restoreFile(const SavedFile& saved) {
    if (!saved.existed) {
        QFile::remove(saved.path);
        return !QFile::exists(saved.path);
    }
    QFile file(saved.path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(saved.bytes) == saved.bytes.size();
}

/// A folder in the portable data folder, and whether it was there before the test.
struct SavedFolder {
    QString path;
    bool existed{false};
};

SavedFolder saveFolder(const QString& path) {
    return SavedFolder{.path = path, .existed = QFileInfo::exists(path)};
}

/// Removes @p saved's folder when the test made it (everything in it is the test's); a folder
/// that was there before is left as it is. True when it is as it was.
bool restoreFolder(const SavedFolder& saved) {
    if (saved.existed || !QFileInfo::exists(saved.path)) {
        return true;
    }
    return QDir(saved.path).removeRecursively();
}

/// The workflow library's folder in the data folder (FlowLibrary::openInDataFolder), and a
/// path under it.
QString workflowFolder(const QString& below = {}) {
    const QString folder = QDir(app_paths::dataRoot()).filePath(QStringLiteral("flows"));
    return below.isEmpty() ? folder : QDir(folder).filePath(below);
}

/// The chat-completions requests among @p requests (head and body, as the server read them):
/// POSTs to the LM Studio row's own path, /v1/chat/completions, whose body names @p model.
qsizetype chatCompletionsFor(const std::vector<std::string>& requests, const QString& model) {
    constexpr QByteArrayView kHeadEnd("\r\n\r\n");
    qsizetype count = 0;
    for (const std::string& request : requests) {
        const QByteArray bytes = QByteArray::fromStdString(request);
        const qsizetype head_end = bytes.indexOf(kHeadEnd);
        const QByteArray first_line = bytes.left(bytes.indexOf("\r\n"));
        if (head_end < 0 || !first_line.startsWith("POST /v1/chat/completions ")) {
            continue;
        }
        const QJsonObject body =
            QJsonDocument::fromJson(bytes.mid(head_end + kHeadEnd.size())).object();
        if (body.value(QStringLiteral("model")).toString() == model) {
            ++count;
        }
    }
    return count;
}

/// What @p selection's provider list says of the local row ("Local server at <origin>", the
/// origin the panel's own credential source resolves it to), or nothing when it is not listed.
QString localRowState(const ai::ModelSelection& selection) {
    for (const ai::ModelProviderEntry& entry : selection.providers()) {
        if (!entry.opens_accounts && entry.vendor_id == QLatin1String(kLocalVendor)) {
            return entry.state;
        }
    }
    return {};
}

/// One chunk of a chat-completions stream: the model's @p delta, and why it finished (null
/// while it streams). Built as JSON, not as a raw string: moc reads no raw strings.
std::string completionChunk(const QJsonObject& delta, const QJsonValue& finish_reason) {
    const QJsonObject choice{{QStringLiteral("index"), 0},
                             {QStringLiteral("delta"), delta},
                             {QStringLiteral("finish_reason"), finish_reason}};
    const QJsonObject chunk{{QStringLiteral("id"), QStringLiteral("c1")},
                            {QStringLiteral("object"), QStringLiteral("chat.completion.chunk")},
                            {QStringLiteral("created"), 1'764'000'000},
                            {QStringLiteral("model"), QLatin1String(kLocalModel)},
                            {QStringLiteral("choices"), QJsonArray{choice}}};
    return QJsonDocument(chunk).toJson(QJsonDocument::Compact).toStdString();
}

/// The chat-completions stream a local server sends for one plain reply.
sak::test::LoopbackHttpReply chatCompletionsReply(const std::string& text) {
    const QJsonObject reply{{QStringLiteral("role"), QStringLiteral("assistant")},
                            {QStringLiteral("content"), QString::fromStdString(text)}};
    return sak::test::sseReply(
        {sak::test::sseData(completionChunk(reply, QJsonValue(QJsonValue::Null))),
         sak::test::sseData(completionChunk(QJsonObject{}, QStringLiteral("stop"))),
         sak::test::sseData("[DONE]")});
}

/// What a chat run of the Workflows tab finished with (IFlowChatSink).
class RecordingSink final : public flow::IFlowChatSink {
public:
    void postEvent(const ai::AiAgentEvent& /*event*/) override {}
    void callFinished(const flow::FlowChatCallResult& result) override { finished = result; }

    std::optional<flow::FlowChatCallResult> finished;
};

QVariant runInPage(QWebEnginePage* page, const QString& script) {
    QVariant result;
    QEventLoop loop;
    page->runJavaScript(script, QWebEngineScript::MainWorld, [&](const QVariant& value) {
        result = value;
        loop.quit();
    });
    QTimer::singleShot(kScriptTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    return result;
}

}  // namespace

class AiPanelWebMountTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();
    void cleanupTestCase();

    void workflowsFirst_joinsTheChatHost_andARunReachesItsRunner();
    void panelMount_detachesTheOldChatFromTheModelClient();
    void panelMount_reconnectingTheClient_neverAttachesTheOldChat();
    void panelMount_oldToolLoop_refusesAReplysCalls();
    void smoke_chatMounts_andAPageMessageGetsTheLocalServersReply();

private:
    [[nodiscard]] qsizetype chatFolders() const;
    [[nodiscard]] static ai::AiChatWebView* chatView(const AiAssistantPanel& panel);
    [[nodiscard]] static QWebEngineView* engineView(const AiAssistantPanel& panel);
    [[nodiscard]] static bool pageHas(const AiAssistantPanel& panel, const char* selector);
    void writeGuardBlockedWorkflow();
    void writeLocalServerRow(const QString& origin);
    void typeAndSend(const AiAssistantPanel& panel, const QString& text);
    [[nodiscard]] bool restoreAll() const;

    QTemporaryDir m_chats;
    std::vector<SavedFile> m_saved;
    /// Innermost first, so a folder the test made is emptied of the test's folders before it.
    std::vector<SavedFolder> m_saved_folders;
};

void AiPanelWebMountTest::initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(app_paths::initializeDataRoot().has_value());
    QVERIFY(m_chats.isValid());
    ai::ConversationStore::setDefaultRootDirectoryForTesting(m_chats.path());
}

void AiPanelWebMountTest::init() {
    m_saved = {
        saveFile(ai::modelEndpointSettingsPath()),
        saveFile(ai::modelListCachePath(QLatin1String(kLocalVendor))),
        // The panel's model choice saves each pick (setProvider, setModel) here.
        saveFile(ai::modelSelectionSettingsPath()),
        saveFile(workflowFolder(QStringLiteral("store/flows/") + QLatin1String(kGuardFlowFile))),
    };
    // The store's folders (FlowStore::open): the workflow's, those the library adds when it opens
    // the store, the store, its history and the library's folder.
    m_saved_folders = {
        saveFolder(workflowFolder(QStringLiteral("store/flows"))),
        saveFolder(workflowFolder(QStringLiteral("store/parts"))),
        saveFolder(workflowFolder(QStringLiteral("store/.trash"))),
        saveFolder(workflowFolder(QStringLiteral("store"))),
        saveFolder(workflowFolder(QStringLiteral("history"))),
        saveFolder(workflowFolder()),
    };
}

bool AiPanelWebMountTest::restoreAll() const {
    bool restored = true;
    for (const SavedFile& saved : m_saved) {
        restored = restoreFile(saved) && restored;
    }
    for (const SavedFolder& saved : m_saved_folders) {
        restored = restoreFolder(saved) && restored;
    }
    return restored;
}

void AiPanelWebMountTest::cleanup() {
    // The portable data folder is shared with every other suite: put back what the test wrote.
    QVERIFY(restoreAll());
}

void AiPanelWebMountTest::cleanupTestCase() {
    // A backstop: the last test's files are restored even if its own cleanup() did not run.
    QVERIFY(restoreAll());
}

qsizetype AiPanelWebMountTest::chatFolders() const {
    return QDir(m_chats.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size();
}

ai::AiChatWebView* AiPanelWebMountTest::chatView(const AiAssistantPanel& panel) {
    return panel.findChild<ai::AiChatWebView*>();
}

QWebEngineView* AiPanelWebMountTest::engineView(const AiAssistantPanel& panel) {
    const ai::AiChatWebView* view = chatView(panel);
    return view == nullptr ? nullptr : view->findChild<QWebEngineView*>();
}

bool AiPanelWebMountTest::pageHas(const AiAssistantPanel& panel, const char* selector) {
    QWebEngineView* view = engineView(panel);
    return view != nullptr &&
           runInPage(
               view->page(),
               QStringLiteral("document.querySelector('%1') !== null").arg(QLatin1String(selector)))
               .toBool();
}

void AiPanelWebMountTest::writeGuardBlockedWorkflow() {
    const QJsonObject workflow = flow::test::flowWith(
        QJsonArray{
            flow::test::node(
                QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            flow::test::actionStep(QStringLiteral("dump"),
                                   QStringLiteral("Get-Content 'C:\\Program Files\\App\\tool.exe'"),
                                   QStringLiteral("read_only"),
                                   1),
            flow::test::node(
                QStringLiteral("report"), QStringLiteral("output"), QStringLiteral("Done"), 2)},
        QJsonArray{flow::test::edge(QStringLiteral("begin"), QStringLiteral("dump")),
                   flow::test::edge(QStringLiteral("dump"), QStringLiteral("report"))},
        QLatin1String(kGuardFlowName));
    // Straight into the library's store, where it keeps a technician's workflows
    // (store/flows/<id>.json): saving through the store would journal it into history/ too.
    QVERIFY(QDir().mkpath(workflowFolder(QStringLiteral("store/flows"))));
    QFile file(workflowFolder(QStringLiteral("store/flows/") + QLatin1String(kGuardFlowFile)));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QVERIFY(file.write(QJsonDocument(workflow).toJson()) > 0);
}

void AiPanelWebMountTest::writeLocalServerRow(const QString& origin) {
    // The product's own writers, into the files the panel reads at its start.
    auto settings = ai::loadModelEndpointSettings(ai::modelEndpointSettingsPath());
    QVERIFY2(settings.has_value(), qPrintable(settings ? QString() : settings.error()));
    const auto url = settings->setUrl(QLatin1String(kLocalVendor), origin);
    QVERIFY2(url.has_value(), qPrintable(url ? QString() : url.error()));
    if (settings->needsPlainHttpOptIn(QLatin1String(kLocalVendor))) {
        const auto plain = settings->allowPlainHttp(QLatin1String(kLocalVendor));
        QVERIFY2(plain.has_value(), qPrintable(plain ? QString() : plain.error()));
    }
    const auto saved = ai::saveModelEndpointSettings(ai::modelEndpointSettingsPath(), *settings);
    QVERIFY2(saved.has_value(), qPrintable(saved ? QString() : saved.error()));
    const ai::CachedModelList list{.vendor_id = QLatin1String(kLocalVendor),
                                   .fetched_at = QDateTime::currentDateTimeUtc(),
                                   .models = {QLatin1String(kLocalModel)},
                                   .entries = {},
                                   .refused = {}};
    const auto kept = ai::saveModelListCache(ai::modelListCachePath(QLatin1String(kLocalVendor)),
                                             list);
    QVERIFY2(kept.has_value(), qPrintable(kept ? QString() : kept.error()));
}

void AiPanelWebMountTest::typeAndSend(const AiAssistantPanel& panel, const QString& text) {
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(panel, "textarea"), kPaintTimeoutMs);
    chatView(panel)->controller()->focusComposer();
    QWidget* target = engineView(panel)->focusProxy();
    QVERIFY(target != nullptr);
    target->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(
        runInPage(engineView(panel)->page(),
                  QStringLiteral("document.activeElement && document.activeElement.tagName"))
                .toString() == QStringLiteral("TEXTAREA"),
        kPaintTimeoutMs);
    QTest::keyClicks(target, text);
    QTest::keyClick(target, Qt::Key_Return);
}

// Workflows opened before Chat was ever shown: the chat's host and its one runner join the tab
// (no web view, no chat folder yet), a run reaches that runner (its guard's own refusal comes
// back, not "not connected"), and Chat's later first show keeps that host and runner with one
// chat folder, also after switching away and back.
void AiPanelWebMountTest::workflowsFirst_joinsTheChatHost_andARunReachesItsRunner() {
    writeGuardBlockedWorkflow();
    auto panel = std::make_unique<AiAssistantPanel>(nullptr, createAppQuickActionController());
    QVERIFY(panel->m_workflows_tab_index > 0);
    panel->m_sub_tabs->setCurrentIndex(panel->m_workflows_tab_index);
    QVERIFY(panel->m_flows_panel != nullptr);
    QVERIFY(panel->m_chat_host != nullptr);
    QVERIFY(chatView(*panel) == nullptr);
    QVERIFY(chatFolders() <= 1);
    ai::AiChatSessionHost* host = panel->m_chat_host.get();
    ai::IAiToolRunner* runner = host->toolRunner();
    QVERIFY(runner != nullptr);
    // The tab's runs are on that runner: the same runner is taken, another would be refused.
    QVERIFY(panel->m_flows_panel->chatRuns(runner, host->approvals()).has_value());
    QVERIFY(panel->m_flow_chat_runs->isBound());
    // A run reaches the runner: its guard refuses the step inside prepare(), nothing runs.
    QString flow_id;
    for (const ai::AiChatWorkflowEntry& entry : panel->chatWorkflowCatalog()) {
        if (entry.name == QLatin1String(kGuardFlowName)) {
            flow_id = entry.flow_id;
        }
    }
    QVERIFY2(!flow_id.isEmpty(), "the guard-blocked workflow is not in the catalog");
    RecordingSink sink;
    const auto accepted = panel->m_flow_chat_runs->runFlow(
        flow::FlowChatRunRequest{.chat_id = QStringLiteral("chat-test"),
                                 .turn_id = QStringLiteral("t1"),
                                 .call_id = QStringLiteral("call-1"),
                                 .item_id = QStringLiteral("item-1"),
                                 .flow_id = flow_id,
                                 .inputs = {},
                                 .mode = flow::FlowRunMode::Assisted,
                                 .user_message = QStringLiteral("dump the tool")},
        &sink);
    QVERIFY2(accepted.has_value(), qPrintable(accepted ? QString() : accepted.error().message));
    QTRY_VERIFY_WITH_TIMEOUT(sink.finished.has_value(), kPaintTimeoutMs);
    const QString said =
        sink.finished->reason + QLatin1Char('\n') +
        QString::fromUtf8(QJsonDocument(sink.finished->output).toJson(QJsonDocument::Compact));
    QVERIFY2(said.contains(QLatin1String(kGuardRefusal)), qPrintable(said));
    QVERIFY2(!said.contains(QString(flow::kFlowToolRunnerNotConnected)), qPrintable(said));
    // Chat's first show: the same host and runner, and one chat folder.
    panel->show();
    panel->m_sub_tabs->setCurrentIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(chatView(*panel) != nullptr, kPaintTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(chatFolders(), qsizetype{1}, kPaintTimeoutMs);
    QCOMPARE(panel->m_chat_host.get(), host);
    QCOMPARE(panel->m_chat_host->toolRunner(), runner);
    panel->m_sub_tabs->setCurrentIndex(panel->m_workflows_tab_index);
    panel->m_sub_tabs->setCurrentIndex(0);
    QTest::qWait(200);
    QCOMPARE(chatFolders(), qsizetype{1});
    AiAssistantPanel::release(std::move(panel));
}

// The Chat page mounts as the panel is built: the old chat's four turn slots no longer listen to
// the shared model client, and its model-list slot still does. Each check disconnects that one
// connection, so it is made once per signal.
void AiPanelWebMountTest::panelMount_detachesTheOldChatFromTheModelClient() {
    auto panel = std::make_unique<AiAssistantPanel>();
    ai::ModelClient* client = panel->m_client.get();
    QVERIFY(client != nullptr);
    AiAssistantPanel* receiver = panel.get();
    // Control: the mount keeps the model list's connection, and the check finds it.
    QVERIFY2(QObject::disconnect(
                 client, &ai::ModelClient::modelsReady, receiver, &AiAssistantPanel::onModelsReady),
             "the model list no longer reaches onModelsReady");
    // Kept on purpose: a vendor's refusal of a model (HTTP 404 on any turn) is written into that
    // vendor's model-list cache, a catalog write the chat's picker reads too.
    QVERIFY2(QObject::disconnect(client,
                                 &ai::ModelClient::modelRefused,
                                 receiver,
                                 &AiAssistantPanel::onModelRefused),
             "a model refusal no longer reaches onModelRefused");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::responseReady,
                                  receiver,
                                  &AiAssistantPanel::onResponseReady),
             "responseReady still reaches the old chat's onResponseReady");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestStarted,
                                  receiver,
                                  &AiAssistantPanel::onRequestStarted),
             "requestStarted still reaches the old chat's onRequestStarted");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFinished,
                                  receiver,
                                  &AiAssistantPanel::onRequestFinished),
             "requestFinished still reaches the old chat's onRequestFinished");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFailed,
                                  receiver,
                                  &AiAssistantPanel::onRequestFailed),
             "requestFailed still reaches the old chat's onRequestFailed");
    AiAssistantPanel::release(std::move(panel));
}

// Whatever connects the client again after the mount (a later connectAiClient()), the old chat's
// four turn slots stay off it: they are never connected while the Chat page is the chat view,
// which a detach run once after the panel is built could not promise.
void AiPanelWebMountTest::panelMount_reconnectingTheClient_neverAttachesTheOldChat() {
    auto panel = std::make_unique<AiAssistantPanel>();
    panel->connectAiClient();
    ai::ModelClient* client = panel->m_client.get();
    QVERIFY(client != nullptr);
    AiAssistantPanel* receiver = panel.get();
    // Control: the reconnect did connect the model list again, and the check finds it.
    QVERIFY2(QObject::disconnect(
                 client, &ai::ModelClient::modelsReady, receiver, &AiAssistantPanel::onModelsReady),
             "after a reconnect, the model list does not reach onModelsReady");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::responseReady,
                                  receiver,
                                  &AiAssistantPanel::onResponseReady),
             "after a reconnect, responseReady reaches the old chat's onResponseReady");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestStarted,
                                  receiver,
                                  &AiAssistantPanel::onRequestStarted),
             "after a reconnect, requestStarted reaches the old chat's onRequestStarted");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFinished,
                                  receiver,
                                  &AiAssistantPanel::onRequestFinished),
             "after a reconnect, requestFinished reaches the old chat's onRequestFinished");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFailed,
                                  receiver,
                                  &AiAssistantPanel::onRequestFailed),
             "after a reconnect, requestFailed reaches the old chat's onRequestFailed");
    AiAssistantPanel::release(std::move(panel));
}

// A reply with a tool call that reaches the old chat anyway (its turn slot called directly) is
// refused before anything runs: the tool loop does not start, no call is counted, no tool turn
// begins, no request goes to the client, and the refusal is logged. The call is a read-only
// skill list, so a panel without the refusal runs nothing that asks or leaves the machine.
void AiPanelWebMountTest::panelMount_oldToolLoop_refusesAReplysCalls() {
    auto panel = std::make_unique<AiAssistantPanel>();
    const auto release = qScopeGuard([&panel] { AiAssistantPanel::release(std::move(panel)); });
    QSignalSpy log(panel.get(), &AiAssistantPanel::logOutput);
    const int iterations = panel->m_toolTurnIterations;
    const int calls = panel->m_toolCallsThisSession;
    const int active_tools = panel->m_runState.active_tools;
    ai::OpenAIFunctionCall call;
    call.call_id = QStringLiteral("call_skill_1");
    call.name = QStringLiteral("sak_skill");
    call.arguments_json = QStringLiteral("{\"operation\":\"list\",\"skill_id\":\"\"}");
    ai::OpenAIResponseResult reply;
    reply.id = QStringLiteral("resp_skill_1");
    reply.function_calls.append(call);
    panel->onResponseReady(reply);
    QVERIFY2(panel->m_toolTurnIterations == iterations,
             "the old chat's tool loop took a reply's calls");
    QVERIFY2(panel->m_toolCallsThisSession == calls, "the old chat counted a reply's tool calls");
    QVERIFY2(panel->m_runState.active_tools == active_tools,
             "the old chat's run state took a reply's tool calls");
    QVERIFY2(!panel->m_toolTurn.active(), "the old chat began a tool turn for a reply's calls");
    QVERIFY2(!panel->m_client->isBusy(), "the old chat sent a request for a reply's calls");
    bool refusal_logged = false;
    for (const QList<QVariant>& line : std::as_const(log)) {
        refusal_logged = refusal_logged ||
                         line.at(0).toString().contains(QLatin1String("refused 1 tool call"));
    }
    QVERIFY2(refusal_logged, "the old chat's refusal of a reply's calls was not logged");
}

// The shipped build's chat, end to end: the Chat page's first paint mounts the view, the page is
// ready, a message typed into it reaches the product's keyless LM Studio row on a loopback server,
// its reply shows on the page, and the turn ends (no Stop left).
void AiPanelWebMountTest::smoke_chatMounts_andAPageMessageGetsTheLocalServersReply() {
    sak::test::ScriptedLoopbackHttpServer server({chatCompletionsReply(kReply)});
    QVERIFY2(server.listening(), "the loopback server did not start");
    writeLocalServerRow(server.origin());
    if (QTest::currentTestFailed()) {
        return;  // the helper's own check said why
    }
    auto panel = std::make_unique<AiAssistantPanel>(nullptr, createAppQuickActionController());
    panel->resize(1000, 800);
    panel->show();
    panel->m_sub_tabs->setCurrentIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(chatView(*panel) != nullptr, kPaintTimeoutMs);
    const ai::AiChatWebView* view = chatView(*panel);
    QTRY_VERIFY_WITH_TIMEOUT(view->stage() == ai::AiChatWebView::Stage::Ready, kPaintTimeoutMs);
    QVERIFY(view->controller() != nullptr);
    QCOMPARE(view->controller()->state(), ai::AiChatController::State::Ready);
    // The local row and its model, picked through the panel's own model choice. Before the pick,
    // the panel's credential source already resolves the row to the loopback server (never LM
    // Studio's default port), and nothing has reached the server yet.
    ai::ModelSelection* selection = panel->m_chat_selection.get();
    QVERIFY(selection != nullptr);
    QVERIFY2(server.requests().empty(), "a request reached the loopback server before the turn");
    const QString row_state = localRowState(*selection);
    QVERIFY2(row_state == QStringLiteral("Local server at ") + server.origin(),
             qPrintable(row_state));
    const auto provider = selection->setProvider(QLatin1String(kLocalVendor));
    QVERIFY2(provider.has_value(), qPrintable(provider ? QString() : provider.error()));
    const auto model = selection->setModel(QLatin1String(kLocalModel));
    QVERIFY2(model.has_value(), qPrintable(model ? QString() : model.error()));
    typeAndSend(*panel, QStringLiteral("Check the disk"));
    QTRY_VERIFY_WITH_TIMEOUT(runInPage(engineView(*panel)->page(),
                                       QStringLiteral("document.body.innerText"))
                                 .toString()
                                 .contains(QLatin1String(kReply)),
                             kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(!pageHas(*panel, "button.send-button-stop"), kPaintTimeoutMs);
    // The turn went through the LM Studio row: one POST to /v1/chat/completions on the loopback
    // server, for its model.
    QVERIFY2(chatCompletionsFor(server.requests(), QLatin1String(kLocalModel)) == 1,
             "the loopback server did not get one chat-completions request for the LM Studio "
             "row's model");
    AiAssistantPanel::release(std::move(panel));
}

}  // namespace sak

// As in test_ai_chat_pages: the web host is prepared before the application is made (without it
// the Chat page never starts), software rendering is settled, and the fixture font and the light
// theme are set.
int main(int argc, char** argv) {
    const auto prepared =
        sak::WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    sak::app_paths::captureChildWorkingDirectory();
    QApplication app(argc, argv);
    if (const auto software = sak::test::settleSoftwareRendering(); !software) {
        std::fprintf(stderr, "not software rendering: %s\n", qPrintable(software.error()));
        return 1;
    }
    if (!sak::app_paths::initializeDataRoot() || !sak::app_paths::establishSessionTempDirectory()) {
        std::fprintf(stderr, "no data folder or run folder\n");
        return 1;
    }
    const int font = QFontDatabase::addApplicationFont(QStringLiteral(SAK_WEB_HOST_FIXTURE_FONT));
    if (font < 0 || QFontDatabase::applicationFontFamilies(font).isEmpty()) {
        std::fprintf(stderr, "the fixture font did not load\n");
        return 1;
    }
    QApplication::setFont(QFont(QFontDatabase::applicationFontFamilies(font).first()));
    // The accessibility tree is built only while something reads it (a screen reader, UIA).
    QAccessible::setActive(true);
    sak::ui::applyWindows11Theme(app, sak::ui::AppThemeMode::Light);
    std::fprintf(stdout, "device pixel ratio %.2f\n", app.devicePixelRatio());
    sak::AiPanelWebMountTest test;
    const int result = QTest::qExec(&test, argc, argv);
    sak::app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_ai_panel_web_mount.moc"
