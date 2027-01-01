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
///  - Workflows first, the Unattended side: the tab's tool runner source carries the chat's one
///    restore-point service and the holds on the chat's one helper. While the chat's own restore
///    point is being made, the tab's is refused as already running (the same service); then each
///    is made. No hold is ever taken: that would start the real helper.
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
/// Nothing leaves the machine, and no case reaches a real restore point or UAC: every case's
/// panel (newPanel) gives its chat host no broker and a fake restore-point creator. The files
/// written into the portable data folder (the endpoint settings, the LM Studio row's model list,
/// the saved model choice, one workflow in the workflow library's store) are saved first and
/// restored, their absence too, in cleanup() and again in cleanupTestCase(); the store's folders a
/// test made (the workflow's, and those the library adds when it opens the store) go too, and a
/// folder that was there before is never removed. Chats go to a temporary folder
/// (ConversationStore's test root). Like every page suite, it has its own main(): the web host is
/// prepared before the application is made, so the Chat page really starts.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_selection.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_paths.h"
#include "sak/ai/ai_unattended_session.h"
#include "sak/ai/approval/ai_restore_point_service.h"
#include "sak/ai/openai_response_types.h"
#include "sak/ai/tools/ai_elevation_holds.h"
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
#include <QMetaEnum>
#include <QPointer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QtTest/QtTest>
#include <QWebChannel>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineView>
#include <QWidget>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <expected>
#include <functional>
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
/// The key move's cases (D21): the fake key's length, the model the kept OpenAI list holds (so the
/// moved key fetches no list), and how long a case lets queued work run before it counts again.
constexpr qsizetype kLegacyTestKeyChars = 32;
constexpr auto kKeptOpenAiModel = "gpt-test-kept";
constexpr int kSettleMs = 200;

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

/// The key move's plain notice (D21), as the panel says it.
QString legacyKeyMovedPlain() {
    return QString::fromLatin1(ai::kModelVaultLegacyKeyMovedPlain);
}

/// How many of @p log's lines (AiAssistantPanel::logOutput) are the key move's plain notice.
qsizetype keyMoveLines(const QSignalSpy& log) {
    qsizetype count = 0;
    for (const QList<QVariant>& line : log) {
        if (line.value(0).toString() == legacyKeyMovedPlain()) {
            ++count;
        }
    }
    return count;
}

/// The key move's notices (type "notice", its plain text) among the messages @p to_page (the page's
/// bridge proxy's hostMessage) saw the page receive, in order.
QList<QJsonObject> keyMoveNoticesToPage(const QSignalSpy& to_page) {
    QList<QJsonObject> notices;
    for (const QList<QVariant>& call : to_page) {
        const QJsonObject message =
            QJsonDocument::fromJson(call.at(0).toString().toUtf8()).object();
        if (message.value(QStringLiteral("type")).toString() == QLatin1String("notice") &&
            message.value(QStringLiteral("text")).toString() == legacyKeyMovedPlain()) {
            notices.append(message);
        }
    }
    return notices;
}

/// One key-move notice the chat's host was asked for: its level, and the view and its controller
/// as they were then.
struct PostedNotice {
    QString level;
    ai::AiChatWebView::Stage stage{ai::AiChatWebView::Stage::Idle};
    bool controller_ready{false};
};

/// Records each key-move notice @p panel's chat host is asked for (noticeRequested), with @p view's
/// stage and its controller's state at that moment. The host must exist; the case disconnects the
/// returned connection before it lets the panel go.
QMetaObject::Connection recordKeyMoveNotices(const AiAssistantPanel& panel,
                                             const ai::AiChatSessionHost& host,
                                             const std::function<const ai::AiChatWebView*()>& view,
                                             std::vector<PostedNotice>* posted) {
    return QObject::connect(
        &host,
        &ai::AiChatSessionHost::noticeRequested,
        &panel,
        [view, posted](const QString& level, const QString& text) {
            if (text != legacyKeyMovedPlain()) {
                return;
            }
            const ai::AiChatWebView* now = view();
            const ai::AiChatController* controller = now == nullptr ? nullptr : now->controller();
            posted->push_back(PostedNotice{
                .level = level,
                .stage = now == nullptr ? ai::AiChatWebView::Stage::Idle : now->stage(),
                .controller_ready = controller != nullptr &&
                                    controller->state() == ai::AiChatController::State::Ready});
        });
}

/// Where @p view stands, for a wait for its Ready that timed out: its stage, and its error's plain
/// words and detail (set when it Failed or is Unavailable), so the failure names where it stopped.
QByteArray viewStageReport(const ai::AiChatWebView* view) {
    if (view == nullptr) {
        return QByteArrayLiteral("the view is gone");
    }
    const char* stage =
        QMetaEnum::fromType<ai::AiChatWebView::Stage>().valueToKey(static_cast<int>(view->stage()));
    return QStringLiteral("the view is at stage %1; error \"%2\"; detail \"%3\"")
        .arg(QLatin1String(stage), view->errorText(), view->errorDetail())
        .toUtf8();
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

/// How long the fake restore point's worker waits between looks at its hold.
constexpr unsigned long kFakeCreationPollMs = 5;

/// The restore points every case's chat host makes, faked on the service's worker (its Creator):
/// never a real one. applied counts the hosts given this fake; while hold is set the worker waits.
struct FakeRestorePoints {
    std::atomic<int> applied{0};
    std::atomic<int> creations{0};
    std::atomic<bool> hold{false};
    std::atomic<QThread*> thread{nullptr};

    ai::AiRestorePointResult create() {
        thread = QThread::currentThread();
        // Never waits on the GUI thread: a creation that wrongly ran there could not be let go.
        while (hold.load() && QThread::currentThread() != QCoreApplication::instance()->thread()) {
            QThread::msleep(kFakeCreationPollMs);
        }
        ++creations;
        ai::AiRestorePointResult result;
        result.created = true;
        result.description = QStringLiteral("SAK AI panel test");
        return result;
    }
};

/// What a restore point's done was told, kept where the done can still reach it after a case
/// returned.
using RestorePointAnswer = std::shared_ptr<std::optional<std::expected<void, QString>>>;

RestorePointAnswer newRestorePointAnswer() {
    return std::make_shared<std::optional<std::expected<void, QString>>>();
}

/// A done that keeps what it is told in @p answer.
ai::UnattendedRestorePointDone keepAnswer(const RestorePointAnswer& answer) {
    return [answer](const std::expected<void, QString>& done) {
        *answer = done;
    };
}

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
    void workflowsFirst_getsTheChatsRestorePoint_andItsOneHelper();
    void unattendedPick_whileWorkflowsHoldsIt_isRefusedByThePanelsGate();
    void panelMount_detachesTheOldChatFromTheModelClient();
    void panelMount_reconnectingTheClient_neverAttachesTheOldChat();
    void panelMount_oldToolLoop_refusesAReplysCalls();
    void smoke_chatMounts_andAPageMessageGetsTheLocalServersReply();
    void legacyKeyMove_postsOneWarningNoticeAtReady();
    void legacyKeyMove_aViewGoneBeforeReady_leavesTheNoticeForTheNext();
    void legacyKeyMove_unavailablePage_postsNothing();
    void legacyKeyMove_logConnectedAfterTheConstructor_getsTheLineOnce();

private:
    [[nodiscard]] std::unique_ptr<AiAssistantPanel> newPanel(
        std::shared_ptr<QuickActionController> quick_actions = {}) const;
    [[nodiscard]] qsizetype chatFolders() const;
    [[nodiscard]] static ai::AiChatWebView* chatView(const AiAssistantPanel& panel);
    [[nodiscard]] static QWebEngineView* engineView(const AiAssistantPanel& panel);
    [[nodiscard]] static QObject* pageBridge(const AiAssistantPanel& panel);
    [[nodiscard]] static bool pageHas(const AiAssistantPanel& panel, const char* selector);
    void writeGuardBlockedWorkflow();
    void writeLocalServerRow(const QString& origin);
    void plantLegacyOpenAiKey();
    void typeAndSend(const AiAssistantPanel& panel, const QString& text);
    [[nodiscard]] bool restoreAll() const;

    QTemporaryDir m_chats;
    /// This case's fake restore points (init()), which every panel's chat host is given.
    std::shared_ptr<FakeRestorePoints> m_restore_points;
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
    // Every case's own: no case sees another's restore points.
    m_restore_points = std::make_shared<FakeRestorePoints>();
    m_saved = {
        saveFile(ai::modelEndpointSettingsPath()),
        saveFile(ai::modelListCachePath(QLatin1String(kLocalVendor))),
        // The panel's model choice saves each pick (setProvider, setModel) here.
        saveFile(ai::modelSelectionSettingsPath()),
        saveFile(workflowFolder(QStringLiteral("store/flows/") + QLatin1String(kGuardFlowFile))),
        // The key move's cases (plantLegacyOpenAiKey): the 0.9.3 key file, the vault it moves
        // into and the OpenAI model list kept beside it.
        saveFile(ai::CredentialStore::credentialFilePath()),
        saveFile(ai::ModelCredentialVault::defaultPath()),
        saveFile(ai::modelListCachePath(QLatin1String(ai::kDefaultModelVendorId))),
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
        saveFolder(ai::credentialDirectory()),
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

std::unique_ptr<AiAssistantPanel> AiPanelWebMountTest::newPanel(
    std::shared_ptr<QuickActionController> quick_actions) const {
    auto panel = std::make_unique<AiAssistantPanel>(nullptr, std::move(quick_actions));
    // Set before the host is made (the Chat page's first paint or the Workflows tab's first
    // open): no broker and this case's fake creator, so no case reaches a real restore point or
    // UAC.
    panel->m_adjust_chat_host_deps = [fake = m_restore_points](ai::AiChatSessionHostDeps& deps) {
        deps.elevation = [] {
            return nullptr;
        };
        deps.restore_point_creator = [fake](const QString& /*reason*/,
                                            const QString& /*description*/) {
            return fake->create();
        };
        ++fake->applied;
    };
    return panel;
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

QObject* AiPanelWebMountTest::pageBridge(const AiAssistantPanel& panel) {
    // The one object on the page's channel (WebHostView registers its bridge proxy alone): its
    // hostMessage is every message the page receives. None before the page is made.
    QWebEngineView* view = engineView(panel);
    QWebChannel* channel = view == nullptr ? nullptr : view->page()->webChannel();
    if (channel == nullptr) {
        return nullptr;
    }
    const QHash<QString, QObject*> objects = channel->registeredObjects();
    return objects.size() == 1 ? objects.cbegin().value() : nullptr;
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

void AiPanelWebMountTest::plantLegacyOpenAiKey() {
    // A drive S.A.K. 0.9.3 used: its OpenAI key file, and no vault yet, so the next panel's start
    // moves the key into a new vault with no passphrase (the default). init() saved what was there.
    const QString vault = ai::ModelCredentialVault::defaultPath();
    QVERIFY(!QFileInfo::exists(vault) || QFile::remove(vault));
    QVERIFY(QDir().mkpath(ai::credentialDirectory()));
    QString error;
    QVERIFY2(ai::CredentialStore::saveApiKeyAt(ai::CredentialStore::credentialFilePath(),
                                               QStringLiteral("test-key-") +
                                                   QString(kLegacyTestKeyChars, u'k'),
                                               &error),
             qPrintable(error));
    // A kept OpenAI model list: a key loaded at start with none kept fetches one from the vendor,
    // and nothing here may leave the machine.
    const ai::CachedModelList list{.vendor_id = QLatin1String(ai::kDefaultModelVendorId),
                                   .fetched_at = QDateTime::currentDateTimeUtc(),
                                   .models = {QLatin1String(kKeptOpenAiModel)},
                                   .entries = {},
                                   .refused = {}};
    const auto kept = ai::saveModelListCache(
        ai::modelListCachePath(QLatin1String(ai::kDefaultModelVendorId)), list);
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
    auto panel = newPanel(createAppQuickActionController());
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

// Workflows first, the Unattended side: the tab's tool runner source, read once the tab's first
// open connected it, carries the chat's one restore-point service and the holds on the chat's one
// helper. No hold is taken (that would start the real helper). While the chat's own restore point
// is being made, the tab's is refused as already running, so it is the same service; then each is
// made, by the fake.
void AiPanelWebMountTest::workflowsFirst_getsTheChatsRestorePoint_andItsOneHelper() {
    auto panel = newPanel(createAppQuickActionController());
    const std::shared_ptr<FakeRestorePoints> fake = m_restore_points;
    // Declared after the panel, so it runs first: a held creation is let go before the panel goes.
    const auto let_go = qScopeGuard([fake] { fake->hold = false; });
    QVERIFY(panel->m_workflows_tab_index > 0);
    panel->m_sub_tabs->setCurrentIndex(panel->m_workflows_tab_index);
    QVERIFY(panel->m_flows_panel != nullptr);
    QVERIFY(panel->m_chat_host != nullptr);
    // Fail closed: nothing below is invoked unless the host was made with the fake.
    QVERIFY2(fake->applied.load() == 1,
             "the chat host was made without the test's fake restore point");
    const FlowToolRunnerSource& source = panel->m_flows_panel->m_run_env->tool_runner;
    QVERIFY2(source.elevation_holds != nullptr, "the Workflows tab has no helper holds");
    QVERIFY2(source.elevation_holds == panel->chatToolElevationHolds(),
             "the Workflows tab holds another helper than the chat's");
    QVERIFY2(source.restore_point != nullptr, "the Workflows tab has no restore point");
    fake->hold = true;
    const RestorePointAnswer chats = newRestorePointAnswer();
    ai::AiChatSessionHost::restorePointMaker(panel->m_chat_host.get())(keepAnswer(chats));
    QTRY_VERIFY(fake->thread.load() != nullptr);
    QVERIFY(fake->thread.load() != QThread::currentThread());
    const RestorePointAnswer busy = newRestorePointAnswer();
    source.restore_point(keepAnswer(busy));
    QVERIFY2(busy->has_value() && !busy->value().has_value(),
             "the Workflows tab's restore point was not refused while the chat's is being made");
    QCOMPARE(busy->value().error(),
             ai::aiRestorePointStartRefusalText(ai::AiRestorePointStartRefusal::AlreadyRunning));
    QVERIFY(!chats->has_value());
    fake->hold = false;
    QTRY_VERIFY(chats->has_value());
    QVERIFY2(chats->value().has_value(),
             qPrintable(chats->value() ? QString() : chats->value().error()));
    const RestorePointAnswer workflows = newRestorePointAnswer();
    source.restore_point(keepAnswer(workflows));
    QTRY_VERIFY(workflows->has_value());
    QVERIFY2(workflows->value().has_value(),
             qPrintable(workflows->value() ? QString() : workflows->value().error()));
    QCOMPARE(fake->creations.load(), 2);
    AiAssistantPanel::release(std::move(panel));
}

// One Unattended execution at a time, through the panel's own wiring: the chat host's gate is the
// Workflows tab's unattendedHeldBy (the panel's unattended_held_by). A stand-in holder is set on
// the tab AFTER connectWorkflowsToChat, which sets the chat's own; while it holds, the chat's pick
// of Unattended is refused before its danger question, with the gate's words. Nothing is held: no
// helper, no restore point (the refusal comes before the session starts).
void AiPanelWebMountTest::unattendedPick_whileWorkflowsHoldsIt_isRefusedByThePanelsGate() {
    auto panel = newPanel(createAppQuickActionController());
    // A question a broken gate let through is closed unanswered (nothing is ever held), and the
    // panel is released on every way out.
    const auto release = qScopeGuard([&panel] {
        panel->closeChatUnattendedQuestion();
        AiAssistantPanel::release(std::move(panel));
    });
    QVERIFY(panel->m_workflows_tab_index > 0);
    panel->m_sub_tabs->setCurrentIndex(panel->m_workflows_tab_index);
    QVERIFY(panel->m_flows_panel != nullptr);
    QVERIFY(panel->m_chat_host != nullptr);
    const flow::FlowUnattendedHolder elsewhere{
        .chat_id = QStringLiteral("chat-elsewhere"),
        .name = QStringLiteral("the chat \"Somewhere else\""),
    };
    panel->m_flows_panel->setUnattendedHolder(
        [elsewhere]() -> std::optional<flow::FlowUnattendedHolder> { return elsewhere; });
    ai::AiChatSessionHost* host = panel->m_chat_host.get();
    const ai::AiAccessMode before = host->accessMode();
    QSignalSpy notices(host, &ai::AiChatSessionHost::noticeRequested);

    host->handleAccessModeRequested(ai::AiAccessMode::UnattendedFullAccess);

    QVERIFY2(panel->m_chat_unattended_question.isNull(),
             "the danger question was asked while another chat held Unattended");
    QVERIFY(!host->unattendedStarting());
    QVERIFY(!host->unattendedActive());
    QCOMPARE(host->accessMode(), before);
    QCOMPARE(notices.count(), 1);
    const QString said = notices.at(0).at(1).toString();
    QVERIFY2(said.contains(QStringLiteral("Unattended is in use by the chat \"Somewhere else\"")),
             qPrintable(said));
    const std::shared_ptr<ai::AiElevationHolds> holds = panel->chatToolElevationHolds();
    QVERIFY(holds == nullptr || holds->holderCount() == 0);
    QCOMPARE(m_restore_points->creations.load(), 0);
}

// The Chat page mounts as the panel is built: the old chat's four turn slots no longer listen to
// the shared model client, and its model-list slot still does. Each check disconnects that one
// connection, so it is made once per signal.
void AiPanelWebMountTest::panelMount_detachesTheOldChatFromTheModelClient() {
    auto panel = newPanel();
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
    auto panel = newPanel();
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
    auto panel = newPanel();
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
    auto panel = newPanel(createAppQuickActionController());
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

// D21: S.A.K. 0.9.3's OpenAI key moves into a vault with no passphrase as the panel starts, and
// the Chat page says so plainly: one warning notice, asked of the chat's host only once the view
// is Ready (a view makes its controller when it is shown, and a notice for a view with none is
// dropped), received by the page itself, and not again for a second Ready (what a Retry's page
// sends).
void AiPanelWebMountTest::legacyKeyMove_postsOneWarningNoticeAtReady() {
    plantLegacyOpenAiKey();
    if (QTest::currentTestFailed()) {
        return;  // the helper's own check said why
    }
    auto panel = newPanel();
    QCOMPARE(panel->m_legacy_key_notice, legacyKeyMovedPlain());
    // The host first (as the Workflows tab makes it), so every notice it is asked for is seen.
    const auto& vendors = ai::ModelVendorRegistry::builtin();
    QVERIFY(vendors.has_value());
    panel->ensureChatSessionHost(*vendors);
    std::vector<PostedNotice> posted;
    const AiAssistantPanel& shown = *panel;
    const QMetaObject::Connection recording = recordKeyMoveNotices(
        shown, *panel->m_chat_host, [&shown] { return chatView(shown); }, &posted);
    // What the page receives, watched from the first notice the host is asked for: connected
    // before the view is bound, this runs before the host hands that notice to the view.
    std::unique_ptr<QSignalSpy> to_page;
    const QMetaObject::Connection watching = QObject::connect(
        panel->m_chat_host.get(),
        &ai::AiChatSessionHost::noticeRequested,
        &shown,
        [&shown, &to_page] {
            if (to_page != nullptr) {
                return;
            }
            if (QObject* bridge = pageBridge(shown)) {
                to_page = std::make_unique<QSignalSpy>(bridge, SIGNAL(hostMessage(QString)));
            }
        });
    panel->resize(1000, 800);
    panel->show();
    panel->m_sub_tabs->setCurrentIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(chatView(*panel) != nullptr, kPaintTimeoutMs);
    ai::AiChatWebView* view = chatView(*panel);
    QTRY_VERIFY2_WITH_TIMEOUT(view->stage() == ai::AiChatWebView::Stage::Ready,
                              viewStageReport(view).constData(),
                              kPaintTimeoutMs);
    QTRY_COMPARE(posted.size(), std::size_t{1});
    QCOMPARE(posted.front().level, QString(ai::kAiNoticeLevelWarning));
    // Asked for at Ready, when the page's controller posts it at once: never before.
    QCOMPARE(posted.front().stage, ai::AiChatWebView::Stage::Ready);
    QVERIFY(posted.front().controller_ready);
    QVERIFY(panel->m_legacy_key_notice.isEmpty());
    // The page itself received it: one notice message, a warning, in the plain text.
    QVERIFY(to_page != nullptr);
    QVERIFY(to_page->isValid());
    QTRY_COMPARE(keyMoveNoticesToPage(*to_page).size(), qsizetype{1});
    QCOMPARE(keyMoveNoticesToPage(*to_page).front().value(QStringLiteral("level")).toString(),
             QString(ai::kAiNoticeLevelWarning));
    Q_EMIT view->stageChanged(ai::AiChatWebView::Stage::Ready);
    QTest::qWait(kSettleMs);
    QCOMPARE(posted.size(), std::size_t{1});
    QCOMPARE(keyMoveNoticesToPage(*to_page).size(), qsizetype{1});
    QObject::disconnect(watching);
    QObject::disconnect(recording);
    AiAssistantPanel::release(std::move(panel));
}

// D21: a view that goes before it was ever Ready takes its hand-over with it (the connection is on
// the view), and the notice waits for the next view: one notice, at that view's Ready.
void AiPanelWebMountTest::legacyKeyMove_aViewGoneBeforeReady_leavesTheNoticeForTheNext() {
    plantLegacyOpenAiKey();
    if (QTest::currentTestFailed()) {
        return;  // the helper's own check said why
    }
    auto panel = newPanel();
    QCOMPARE(panel->m_legacy_key_notice, legacyKeyMovedPlain());
    auto first_page = std::make_unique<QWidget>();
    QPointer<ai::AiChatWebView> current(
        qobject_cast<ai::AiChatWebView*>(panel->mountChatView(first_page.get())));
    QVERIFY(!current.isNull());
    std::vector<PostedNotice> posted;
    const QMetaObject::Connection recording = recordKeyMoveNotices(
        *panel, *panel->m_chat_host, [&current] { return current.data(); }, &posted);
    QCOMPARE(current->stage(), ai::AiChatWebView::Stage::Idle);  // never shown
    first_page.reset();
    QVERIFY(current.isNull());
    QVERIFY(posted.empty());
    QCOMPARE(panel->m_legacy_key_notice, legacyKeyMovedPlain());  // kept for the next view
    // The next view is mounted as the AI tab mounts its own: an AiChatDeferredPage builds it once
    // the page has painted, and holds it in its layout. It is the current view from that moment.
    AiAssistantPanel* const mounting = panel.get();
    auto second_page =
        std::make_unique<ai::AiChatDeferredPage>([mounting, &current](QWidget* page) {
            QWidget* built = mounting->mountChatView(page);
            current = qobject_cast<ai::AiChatWebView*>(built);
            return built;
        });
    second_page->resize(1000, 800);
    second_page->show();
    QTRY_VERIFY_WITH_TIMEOUT(!current.isNull(), kPaintTimeoutMs);
    QVERIFY(second_page->content() == current.data());
    QTRY_VERIFY2_WITH_TIMEOUT(!current.isNull() &&
                                  current->stage() == ai::AiChatWebView::Stage::Ready,
                              viewStageReport(current.data()).constData(),
                              kPaintTimeoutMs);
    QTRY_COMPARE(posted.size(), std::size_t{1});
    QCOMPARE(posted.front().level, QString(ai::kAiNoticeLevelWarning));
    QCOMPARE(posted.front().stage, ai::AiChatWebView::Stage::Ready);
    QVERIFY(posted.front().controller_ready);
    QTest::qWait(kSettleMs);
    QCOMPARE(posted.size(), std::size_t{1});
    QVERIFY(panel->m_legacy_key_notice.isEmpty());
    second_page.reset();
    QObject::disconnect(recording);
    AiAssistantPanel::release(std::move(panel));
}

// D21: a view that never gets Ready (Unavailable: the web host cannot load in this run) is asked
// for no notice, and the notice stays kept; the AI tab's log has the line all the same. This suite
// cannot make the web host unavailable in its own process, so the view, never shown, is told its
// stage the way it tells its listeners.
void AiPanelWebMountTest::legacyKeyMove_unavailablePage_postsNothing() {
    plantLegacyOpenAiKey();
    if (QTest::currentTestFailed()) {
        return;  // the helper's own check said why
    }
    auto panel = newPanel();
    QSignalSpy log(panel.get(), &AiAssistantPanel::logOutput);
    auto page = std::make_unique<QWidget>();
    QPointer<ai::AiChatWebView> view(
        qobject_cast<ai::AiChatWebView*>(panel->mountChatView(page.get())));
    QVERIFY(!view.isNull());
    std::vector<PostedNotice> posted;
    const QMetaObject::Connection recording =
        recordKeyMoveNotices(*panel, *panel->m_chat_host, [&view] { return view.data(); }, &posted);
    Q_EMIT view->stageChanged(ai::AiChatWebView::Stage::Unavailable);
    QTest::qWait(kSettleMs);
    QVERIFY(posted.empty());
    QCOMPARE(panel->m_legacy_key_notice, legacyKeyMovedPlain());
    QTRY_COMPARE(keyMoveLines(log), qsizetype{1});
    page.reset();
    QObject::disconnect(recording);
    AiAssistantPanel::release(std::move(panel));
}

// D21: the key move's line is said in the panel's constructor, before MainWindow wires the AI
// tab's log (wireAiPanel runs after the lazy tab is built). A receiver connected after the
// constructor, as that one is, gets it, once.
void AiPanelWebMountTest::legacyKeyMove_logConnectedAfterTheConstructor_getsTheLineOnce() {
    plantLegacyOpenAiKey();
    if (QTest::currentTestFailed()) {
        return;  // the helper's own check said why
    }
    auto panel = newPanel();
    QSignalSpy log(panel.get(), &AiAssistantPanel::logOutput);
    QTRY_COMPARE(keyMoveLines(log), qsizetype{1});
    QTest::qWait(kSettleMs);
    QCOMPARE(keyMoveLines(log), qsizetype{1});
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
