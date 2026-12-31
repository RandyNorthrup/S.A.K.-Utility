// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// AiChatController between the chat page and a SCRIPTED FAKE session (tests only; the real
// session is the turn engine's, H4): the fixed handshake (restoreState then uiTable when the
// bridge says hostReady, again on a reload's hostReady, init only after the page's ready, D-C32)
// and its contract errors; events held until the
// page is ready; text deltas batched for 16 ms and joined per item field, in order; the page's
// send, steer, stop, withdraw, decide, answer, clarify and cancel routed to the session and its
// refusals said on the page; an open-question card's answers, explanation and dismissal routed the
// same way, its page-only navigation reaching nothing, and its snapshot checked before it is
// posted; the host's own signals; the chat's attachments (ids to the session, everything else
// through the host's dialog and context store, and a path from the page never read). Every message
// the controller posts is checked against the vendored host-to-webview schema. A message's attached
// workflow (D-C24) is the host's, sent as exactly one pre-round call carrying its id, and the host
// is told only once the message is accepted.

#include "sak/ai/agent/ai_attached_workflow.h"
#include "sak/ai_chat/ai_chat_bridge.h"
#include "sak/ai_chat/ai_chat_controller.h"
#include "sak/ai_chat/ai_chat_forwarding_session.h"
#include "sak/ai_chat/ai_chat_theme.h"
#include "sak/ai_chat/ai_webview_protocol.h"
#include "sak/logger.h"

#include "support/ai_protocol_schema_check.h"

#include <QFileInfo>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <QUuid>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>

using namespace sak::ai;

namespace {

/// Every log entry from now on, appended to the string the case reads afterwards.
class MemoryLogSink final : public sak::LogSink {
public:
    explicit MemoryLogSink(std::shared_ptr<std::string> text) : m_text(std::move(text)) {}
    [[nodiscard]] bool write(std::string_view entry) override {
        m_text->append(entry);
        return true;
    }
    [[nodiscard]] bool rotate() override { return true; }
    [[nodiscard]] std::filesystem::path location() const override { return "memory"; }

private:
    std::shared_ptr<std::string> m_text;
};

/// Qt's own messages (qDebug and the rest) while a case captures them.
QString& capturedQtMessages() {
    static QString text;
    return text;
}

void captureQtMessage(QtMsgType /*type*/,
                      const QMessageLogContext& /*context*/,
                      const QString& msg) {
    capturedQtMessages().append(msg).append(QLatin1Char('\n'));
}

/// The first run of eight or more characters of @p secret found in @p text; empty when none is.
QString pieceOf(const QString& secret, const QString& text) {
    constexpr qsizetype kPiece = 8;
    for (qsizetype at = 0; at + kPiece <= secret.size(); ++at) {
        const QString piece = secret.mid(at, kPiece);
        if (text.contains(piece)) {
            return piece;
        }
    }
    return {};
}

/// A scripted session: records every call and answers as the test set it up.
class ScriptedSession final : public IAiAgentSession {
public:
    void setEventSink(EventSink sink) override { sink_ = std::move(sink); }

    std::expected<AiSendAccepted, QString> sendMessage(const AiSendRequest& request) override {
        sent.append(request);
        if (!send_refusal.isEmpty()) {
            return std::unexpected(send_refusal);
        }
        const bool running = sent.size() > 1;
        return AiSendAccepted{.turn_id = QStringLiteral("t1"),
                              .user_message_id = QStringLiteral("u%1").arg(sent.size()),
                              .disposition = running ? QStringLiteral("steered")
                                                     : QStringLiteral("started")};
    }
    std::expected<void, QString> withdrawQueued(const QString& local_id,
                                                const QString& turn_id) override {
        withdrawn.append(local_id + QLatin1Char('/') + turn_id);
        return refusal.isEmpty() ? std::expected<void, QString>() : std::unexpected(refusal);
    }
    void stop() override { ++stops; }
    /// TEST: the turn running now, as the test sets it (the engine's is proven in
    /// test_ai_agent_session).
    QString activeTurnId() const override { return active_turn; }
    std::expected<void, QString> decideApproval(const QString& approval_id,
                                                const QString& choice_id,
                                                const QString& feedback) override {
        decisions.append(approval_id + QLatin1Char('/') + choice_id + QLatin1Char('/') + feedback);
        return refusal.isEmpty() ? std::expected<void, QString>() : std::unexpected(refusal);
    }
    std::expected<void, QString> answerQuestion(const QString& user_input_id,
                                                const QList<AiQuestionAnswer>& given) override {
        answered = user_input_id;
        answers = given;
        return refusal.isEmpty() ? std::expected<void, QString>() : std::unexpected(refusal);
    }
    std::expected<void, QString> clarifyQuestion(const QString& user_input_id,
                                                 const QString& text) override {
        clarified = user_input_id + QLatin1Char('/') + text;
        return refusal.isEmpty() ? std::expected<void, QString>() : std::unexpected(refusal);
    }
    std::expected<void, QString> cancelQuestion(const QString& user_input_id) override {
        cancelled = user_input_id;
        return {};
    }
    /// TEST: records each name and takes it, or refuses it when the test set a refusal. It emits
    /// nothing: the real session's sessionNamed is proven in test_ai_chat_session_host.
    std::expected<void, QString> renameSession(const QString& name) override {
        renames.append(name);
        return refusal.isEmpty() ? std::expected<void, QString>() : std::unexpected(refusal);
    }
    std::expected<AiSendAccepted, QString> resume() override {
        return std::unexpected(QStringLiteral("TEST: this scripted chat has nothing to resume"));
    }
    void setOpenQuestionsSink(
        std::function<void(const AiOpenQuestionsSnapshot&)> /*sink*/) override {}
    /// TEST: records the dismissal and refuses it when the test set a refusal.
    std::expected<void, QString> dismissQuestion(const QString& user_input_id) override {
        dismissed.append(user_input_id);
        return refusal.isEmpty() ? std::expected<void, QString>() : std::unexpected(refusal);
    }
    /// TEST: records the compaction and takes it, or refuses it when the test set a refusal.
    std::expected<void, QString> compact() override {
        ++compactions;
        return refusal.isEmpty() ? std::expected<void, QString>() : std::unexpected(refusal);
    }

    /// Plays one event as the turn engine would.
    void emitEvent(const AiAgentEvent& event) const {
        if (sink_) {
            sink_(event);
        }
    }
    [[nodiscard]] bool hasSink() const { return static_cast<bool>(sink_); }

    QList<AiSendRequest> sent;
    QString send_refusal;
    QString refusal;
    QStringList withdrawn;
    QStringList decisions;
    QString answered;
    QList<AiQuestionAnswer> answers;
    QString clarified;
    QString cancelled;
    QStringList dismissed;
    QStringList renames;
    int compactions{0};
    int stops{0};
    /// What activeTurnId() answers.
    QString active_turn;

private:
    EventSink sink_;
};

/// The size every scripted attachment reports.
constexpr qint64 kFakeAttachmentBytes = 12;

/// The host's attachments, scripted: what its dialog "picks", and every pick, path, paste and
/// removal the controller handed on. Nothing here opens a dialog or a file.
struct FakeAttachments {
    QStringList picks;
    QList<AiChatContextKind> chosen;
    QStringList added_paths;
    QList<QByteArray> pasted;
    QStringList removed;
    QList<AiChatContextItem> held;
    /// The chat the host has open.
    QString chat{QStringLiteral("c1")};
    /// Runs while the "dialog" is open, as the dialog's own event loop would deliver it.
    std::function<void()> during_choose;
    /// What the host says of each attachment generation it is asked about, and every one asked.
    AiChatEpochVerdict epoch_verdict{AiChatEpochVerdict::Current};
    QList<std::optional<qint64>> epochs_asked;

    [[nodiscard]] AiChatContextItem hold(const QString& path, AiChatContextKind kind) {
        AiChatContextItem item{
            .id = QStringLiteral("a%1").arg(held.size() + 1),
            .kind = kind,
            .label = QFileInfo(path).fileName(),
            .path = path,
            .mime = kind == AiChatContextKind::Image ? QStringLiteral("image/png")
                                                     : QStringLiteral("text/plain"),
            .size = kFakeAttachmentBytes,
            .added = {},
        };
        held.append(item);
        return item;
    }

    [[nodiscard]] AiChatAttachmentHost host() {
        using Added = std::expected<AiChatContextItem, QString>;
        return AiChatAttachmentHost{
            .choose =
                [this](AiChatContextKind kind) {
                    chosen.append(kind);
                    if (during_choose) {
                        during_choose();
                    }
                    return picks;
                },
            .add = [this](const QString& path, AiChatContextKind kind) -> Added {
                added_paths.append(path);
                return hold(path, kind);
            },
            .paste = [this](const QByteArray& bytes) -> Added {
                pasted.append(bytes);
                return hold(QStringLiteral("C:/chat/attachments/pasted.png"),
                            AiChatContextKind::Image);
            },
            .remove = [this](const QString& id) -> std::expected<void, QString> {
                removed.append(id);
                return {};
            },
            .chat_id = [this] { return chat; },
            .admit_epoch =
                [this](std::optional<qint64> page_epoch) {
                    epochs_asked.append(page_epoch);
                    return epoch_verdict;
                },
        };
    }
};

AiTextDeltaEvent delta(const char* item, const char* text) {
    return {.item_id = QLatin1String(item),
            .field = QString(kAiDeltaFieldText),
            .delta = QLatin1String(text)};
}

/// The stopping-notice delay the tests run with: short, so no test sleeps the real 1.5 s.
constexpr int kTestStoppingDelayMs = 30;
/// Long enough past kTestStoppingDelayMs that a notice due would have come.
constexpr int kPastTheStoppingDelayMs = kTestStoppingDelayMs * 8;
constexpr auto kStoppingNotice = "Stopping: waiting for the running command to end.";

/// The picker's catalog: one provider, two models, @p chosen the model that holds.
AiChatSelectionCatalog pickerCatalog(const char* chosen) {
    AiChatSelectionCatalog catalog;
    catalog.providers = {{.id = QStringLiteral("openai"), .label = QStringLiteral("OpenAI")}};
    catalog.models = {
        {.provider_id = QStringLiteral("openai"),
         .model_id = QStringLiteral("gpt-5"),
         .label = QStringLiteral("GPT-5"),
         .is_default = true,
         .context_limit = {},
         .efforts = {QStringLiteral("low"), QStringLiteral("high")},
         .default_effort = {},
         .thinking = {}},
        {.provider_id = QStringLiteral("openai"),
         .model_id = QStringLiteral("gpt-5-mini"),
         .label = QStringLiteral("GPT-5 mini"),
         .context_limit = {},
         .efforts = {},
         .default_effort = {},
         .thinking = {}},
    };
    catalog.selection = {.provider_id = QStringLiteral("openai"),
                         .model_id = QString::fromLatin1(chosen),
                         .effort = {},
                         .thinking_on = {},
                         .thinking_budget = {}};
    return catalog;
}

/// An open-question snapshot as the host builds it, with @p reminders on its one card.
QJsonObject openQuestionsMessage(int reminders) {
    const QJsonObject card{
        {QStringLiteral("userInputId"), QStringLiteral("q1")},
        {QStringLiteral("sessionId"), QStringLiteral("s1")},
        {QStringLiteral("itemId"), QStringLiteral("i1")},
        {QStringLiteral("turnId"), QStringLiteral("t1")},
        {QStringLiteral("questions"),
         QJsonArray{QJsonObject{
             {QStringLiteral("id"), QStringLiteral("disk")},
             {QStringLiteral("header"), QStringLiteral("Disk")},
             {QStringLiteral("question"), QStringLiteral("Which disk?")},
             {QStringLiteral("selection"),
              QJsonObject{{QStringLiteral("mode"), QStringLiteral("single")}}},
             {QStringLiteral("options"),
              QJsonArray{QJsonObject{{QStringLiteral("label"), QStringLiteral("C:")}}}},
         }}},
        {QStringLiteral("key"), QStringLiteral("q1#1")},
        {QStringLiteral("state"), QStringLiteral("open")},
        {QStringLiteral("askedAt"), 1000},
        {QStringLiteral("reminders"), reminders},
        {QStringLiteral("backend"), QStringLiteral("modelApi")},
    };
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("openQuestions")},
        {QStringLiteral("snapshot"),
         QJsonObject{{QStringLiteral("sessionId"), QStringLiteral("s1")},
                     {QStringLiteral("questions"), QJsonArray{card}}}},
    };
}

}  // namespace

class TestAiChatController : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void init();
    void cleanup();

    void hostReady_postsRestoreStateThenUiTable_once();
    void hostReady_restoresTheSavedState();
    void hostReadyAgain_reload_sendsTheStateAgain();
    void ready_postsInitWithTheHostProfile();
    void brand_isSakAppIcon_atTheMarkSize_data();
    void brand_isSakAppIcon_atTheMarkSize();
    void ready_beforeHostReady_isAContractError();
    void ready_twice_isAContractError();
    void message_beforeReady_isAContractError();
    void refusedMessage_neverReachesTheController();
    void events_beforeReady_waitForInit();
    void deltas_areBatchedFor16Ms_andJoinedInOrder();
    void otherEvent_sendsTheBatchFirst();
    void send_routesToTheSession_thenSteers();
    void send_refusedBySession_saysSendFailed();
    void send_attachmentIds_goToTheSession_orNoSession_saysSendFailed();
    void send_attachedWorkflow_isExactlyOnePreRoundCallCarryingItsId();
    void send_noAttachedWorkflow_carriesNoPreRoundCall();
    void send_refusedWithAWorkflow_keepsItAttached();
    void attachments_hiddenUnlessTheHostOffersThem();
    void pickFile_attachesWhatTheHostDialogPicked();
    void pageMessageCarryingAPath_isRefused();
    void attachMediaPathToken_isTheOneExemptKey_atTheChatBridge();
    void attachMediaPathToken_isNeverLoggedPostedOrEchoed();
    void pastedPicture_isHandedToTheHost();
    void instructionsAction_addsAnInstructionFile();
    void secondPick_whileADialogIsOpen_isRefused();
    void dialogReturning_toAChangedOrClosedChat_attachesNothing();
    void stop_withdraw_decide_answer_clarify_cancel_route();
    void sessionRefusal_isANotice();
    void answerOpenQuestion_answers_routeToAnswerQuestion();
    void answerOpenQuestion_explanation_routesToClarifyQuestion();
    void dismissOpenQuestion_routesToDismissQuestion();
    void openQuestionRefusals_areNoticesAsTheAnswersAre();
    void jumpToOpenQuestion_reachesNothing();
    void hostAction_signalsTheActionOnce();
    void openAccounts_signalsAccountsOnce();
    void compact_routesToTheSessionOnce();
    void compactRefusal_isANotice();
    void postOpenQuestions_postsTheSnapshot_onceReady();
    void postOpenQuestions_postedAgainAfterAReload();
    void postOpenQuestions_refusesAnInvalidSnapshot();
    void hostSignals_modeMeterLinkCopyClear();
    void openExternal_carriesThePagesExactHref();
    void accessModes_mapBothWays();
    void modePick_putsThePageBack_untilTheHostSettlesIt();
    void selectionCatalog_postedOnceReady_andAfterAReload();
    void sessionInfo_postedOnceReady_afterAHeldReset_andAfterAReload();
    void rename_goesToTheSession_andARefusalIsSaid();
    void rename_withNoSession_isRefused();
    void forkAndRewind_showOnlyWhereTheHostOffersThem_andRewindCodeStaysHidden();
    void fork_reachesTheHost_withItsTurnAndEpoch_andARefusalIsSaid();
    void rewind_reachesTheHost_andTheCardsTextComesBackToTheComposer();
    void forkAndRewind_withoutTheHost_areRefused();
    void history_showsOnlyWhereTheHostListsAndOpens_andArchiveAndSaveStayHidden();
    void listAndResume_reachTheHost_andARefusalIsSaid();
    void sessionListAndHistory_waitForTheReadyPage();
    void surfaceState_postedOnceReady_afterSessionInfo_andAfterAReload();
    void ready_ofANewControllerMidTurn_asksTheSessionForTheRunningTurn();
    void ready_withTheOpenChatsHistory_postsItAfterTheBatchedText_andBeforeTheTurn();
    void forwardingSession_activeTurnId_isTheBoundSessions();
    void attachment_ofAnOlderGeneration_isNotAttached_andIsSaid();
    void attachMedia_ofAnOlderGeneration_opensNoDialog();
    void selectionCatalog_invalid_isRefused_andTheLastGoodStays();
    void selectionPick_offered_emitsOnce();
    void selectionPick_notOffered_isRefused_andThePageIsPutBack();
    void slowStop_postsTheStoppingNoticeOnce();
    void secondStop_addsNoNotice_andStopsAgain();
    void fastStop_postsNoNotice();
    void newTurnAfterASlowStop_getsItsOwnNotice();
    void conversationCleared_followsThePendingDeltas_once();
    void conversationCleared_cancelsAPendingStoppingNotice();
    void approvalRequested_signalsApprovalWaiting();
    void theme_isPostedOnlyOnceReady();
    void saveState_goesToTheHost();
    void destruction_releasesTheSession();

private:
    void startController(AiChatControllerOptions options = {});
    void pageSends(const char* json);
    void loadAndReady();
    [[nodiscard]] QList<QJsonObject> posted() const;
    [[nodiscard]] QStringList postedTypes() const;

    QJsonObject m_schema;
    std::unique_ptr<AiChatBridge> m_bridge;
    std::unique_ptr<ScriptedSession> m_session;
    std::unique_ptr<AiChatController> m_controller;
    std::unique_ptr<QSignalSpy> m_to_page;
    FakeAttachments m_attachments;
};

void TestAiChatController::initTestCase() {
    const auto schema =
        sak::test::aiLoadProtocolSchema(QStringLiteral("host-to-webview.schema.json"));
    QVERIFY2(schema.has_value(), qPrintable(schema ? QString{} : schema.error()));
    m_schema = *schema;
}

void TestAiChatController::init() {
    m_bridge = std::make_unique<AiChatBridge>();
    m_session = std::make_unique<ScriptedSession>();
    m_to_page = std::make_unique<QSignalSpy>(m_bridge.get(), &sak::WebHostBridge::hostMessage);
    m_attachments = FakeAttachments{};
}

void TestAiChatController::cleanup() {
    // Every message the page received conforms to the protocol.
    for (const QJsonObject& message : posted()) {
        QCOMPARE(sak::test::aiSchemaViolations(message, m_schema), QStringList());
    }
    m_controller.reset();
    m_to_page.reset();
    m_session.reset();
    m_bridge.reset();
}

void TestAiChatController::startController(AiChatControllerOptions options) {
    AiChatControllerOptions defaults = aiChatDefaultOptions();
    if (options.theme) {
        defaults.theme = options.theme;
    }
    defaults.restored_state = options.restored_state;
    defaults.device_pixel_ratio = options.device_pixel_ratio;
    defaults.save_state = options.save_state;
    defaults.stopping_notice_delay_ms = kTestStoppingDelayMs;
    defaults.attachments = options.attachments;
    defaults.fork_session = options.fork_session;
    defaults.rewind_conversation = options.rewind_conversation;
    defaults.list_sessions = options.list_sessions;
    defaults.resume_session = options.resume_session;
    defaults.attached_workflow = options.attached_workflow;
    defaults.open_chat_history = options.open_chat_history;
    m_controller =
        std::make_unique<AiChatController>(m_bridge.get(), m_session.get(), std::move(defaults));
}

void TestAiChatController::pageSends(const char* json) {
    m_bridge->receive(QString::fromUtf8(json));
}

void TestAiChatController::loadAndReady() {
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
    m_to_page->clear();
}

QList<QJsonObject> TestAiChatController::posted() const {
    QList<QJsonObject> messages;
    if (!m_to_page) {
        return messages;
    }
    for (const QList<QVariant>& call : *m_to_page) {
        messages.append(QJsonDocument::fromJson(call.at(0).toString().toUtf8()).object());
    }
    return messages;
}

QStringList TestAiChatController::postedTypes() const {
    QStringList types;
    for (const QJsonObject& message : posted()) {
        types.append(message.value(QStringLiteral("type")).toString());
    }
    return types;
}

void TestAiChatController::hostReady_postsRestoreStateThenUiTable_once() {
    startController();
    QVERIFY(posted().isEmpty());
    m_bridge->helloAnswered();
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"), QStringLiteral("uiTable")}));
    QVERIFY(posted().at(0).value(QStringLiteral("state")).isNull());
    QCOMPARE(posted().at(1),
             (QJsonObject{{QStringLiteral("type"), QStringLiteral("uiTable")},
                          {QStringLiteral("locale"), QStringLiteral("en")}}));
    QCOMPARE(m_controller->state(), AiChatController::State::AwaitingReady);
}

void TestAiChatController::hostReady_restoresTheSavedState() {
    AiChatControllerOptions options;
    options.restored_state = QJsonObject{{QStringLiteral("draft"), QStringLiteral("half")}};
    startController(options);
    m_bridge->helloAnswered();
    QCOMPARE(
        posted().at(0).value(QStringLiteral("state")).toObject().value(QStringLiteral("draft")),
        QJsonValue(QStringLiteral("half")));
}

void TestAiChatController::hostReadyAgain_reload_sendsTheStateAgain() {
    startController();
    QSignalSpy ready(m_controller.get(), &AiChatController::ready);
    loadAndReady();
    pageSends(R"({"type":"saveState","state":{"scroll":12}})");
    // The page's script started again (a reload) and said hello: the host answered it.
    m_bridge->helloAnswered();
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"), QStringLiteral("uiTable")}));
    QCOMPARE(
        posted().at(0).value(QStringLiteral("state")).toObject().value(QStringLiteral("scroll")),
        QJsonValue(12));
    QCOMPARE(m_controller->state(), AiChatController::State::AwaitingReady);
    // Until its new ready, events wait.
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t2")});
    QCOMPARE(postedTypes().size(), 2);
    pageSends(R"({"type":"ready"})");
    QCOMPARE(ready.count(), 2);
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"),
                          QStringLiteral("uiTable"),
                          QStringLiteral("init"),
                          QStringLiteral("authState"),
                          QStringLiteral("agentEvent")}));
}

void TestAiChatController::ready_postsInitWithTheHostProfile() {
    startController();
    QSignalSpy ready(m_controller.get(), &AiChatController::ready);
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(ready.count(), 1);
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"),
                          QStringLiteral("uiTable"),
                          QStringLiteral("init"),
                          QStringLiteral("authState")}));
    // With a session the chat can send; the backend is the model API.
    QCOMPARE(posted().at(3).value(QStringLiteral("status")).toString(), QStringLiteral("signedIn"));
    QCOMPARE(posted().at(3).value(QStringLiteral("backend")).toString(),
             QStringLiteral("modelApi"));
    const QJsonObject profile = posted().at(2).value(QStringLiteral("hostProfile")).toObject();
    QCOMPARE(profile.value(QStringLiteral("id")).toString(), QStringLiteral("sak"));
    QCOMPARE(profile.value(QStringLiteral("protocolVersion")).toInt(), 1);
    QCOMPARE(profile.value(QStringLiteral("modes")).toArray().size(), 3);
    QVERIFY(profile.value(QStringLiteral("theme")).toObject().contains(QStringLiteral("roles")));
}

void TestAiChatController::brand_isSakAppIcon_atTheMarkSize_data() {
    QTest::addColumn<qreal>("ratio");
    QTest::addColumn<int>("side");
    // The mark is 19.2 CSS px square: 19 device pixels at 100 %, 29 at 150 %.
    QTest::newRow("100%") << qreal{1.0} << 19;
    QTest::newRow("150%") << qreal{1.5} << 29;
}

void TestAiChatController::brand_isSakAppIcon_atTheMarkSize() {
    QFETCH(qreal, ratio);
    QFETCH(int, side);
    AiChatControllerOptions options;
    options.device_pixel_ratio = ratio;
    startController(options);
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    const QJsonObject brand = posted()
                                  .at(2)
                                  .value(QStringLiteral("hostProfile"))
                                  .toObject()
                                  .value(QStringLiteral("brand"))
                                  .toObject();
    // The names beside the mark are kept (the page reads the mark as decoration beside them).
    QCOMPARE(brand.value(QStringLiteral("assistantName")).toString(),
             QStringLiteral("AI Assistant"));
    QCOMPARE(brand.value(QStringLiteral("productName")).toString(),
             QStringLiteral("S.A.K. Utility"));
    // One image in the SVG: a PNG of the mark's size in device pixels.
    const QString svg = brand.value(QStringLiteral("markSvg")).toString();
    static const QRegularExpression kImage(QStringLiteral(
        R"re(<image width="(\d+)" height="\1" href="data:image/png;base64,([A-Za-z0-9+/=]+)"/>)re"));
    const QRegularExpressionMatch image = kImage.match(svg);
    QVERIFY2(image.hasMatch(), qPrintable(svg.left(240)));
    QCOMPARE(image.captured(1).toInt(), side);
    QImage drawn;
    QVERIFY(drawn.loadFromData(QByteArray::fromBase64(image.captured(2).toLatin1()), "PNG"));
    QCOMPARE(drawn.size(), QSize(side, side));
    // It is the window icon's own art: Qt's drawing of resources/icon.ico at that size, read from
    // the source tree, not from the resource the controller reads.
    const QIcon window_icon(QStringLiteral(SAK_APP_ICON_FILE));
    const QImage expected =
        window_icon.pixmap(QSize(side, side), 1.0).toImage().convertToFormat(QImage::Format_ARGB32);
    QVERIFY(!expected.isNull());
    QCOMPARE(drawn.convertToFormat(QImage::Format_ARGB32), expected);
}

void TestAiChatController::ready_beforeHostReady_isAContractError() {
    startController();
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    pageSends(R"({"type":"ready"})");
    QCOMPARE(error.count(), 1);
    QCOMPARE(m_controller->state(), AiChatController::State::Failed);
    QVERIFY(m_controller->failure().contains(QStringLiteral("before the host answered")));
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::ready_twice_isAContractError() {
    startController();
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    pageSends(R"({"type":"ready"})");
    QCOMPARE(error.count(), 1);
    QVERIFY(m_controller->failure().contains(QStringLiteral("a second time")));
    QCOMPARE(postedTypes().count(QStringLiteral("init")), 1);
}

void TestAiChatController::message_beforeReady_isAContractError() {
    startController();
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    m_bridge->helloAnswered();
    pageSends(R"({"type":"sendMessage","localId":"l1","text":"hi","attachmentIds":[]})");
    QCOMPARE(error.count(), 1);
    QVERIFY(m_session->sent.isEmpty());
    // One error state: nothing is mounted, nothing more is posted.
    pageSends(R"({"type":"ready"})");
    QCOMPARE(error.count(), 1);
    QVERIFY(!postedTypes().contains(QStringLiteral("init")));
}

void TestAiChatController::refusedMessage_neverReachesTheController() {
    startController();
    QSignalSpy refused(m_bridge.get(), &sak::WebHostBridge::refused);
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    m_bridge->helloAnswered();
    pageSends(R"({"type":"gitAction","action":"push"})");
    pageSends(R"({"type":"saveState","state":{"apiKey":"secret-value"}})");
    QCOMPARE(refused.count(), 2);
    QCOMPARE(error.count(), 0);
    QCOMPARE(m_controller->state(), AiChatController::State::AwaitingReady);
}

void TestAiChatController::events_beforeReady_waitForInit() {
    startController();
    m_bridge->helloAnswered();
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t9")});
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"), QStringLiteral("uiTable")}));
    pageSends(R"({"type":"ready"})");
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"),
                          QStringLiteral("uiTable"),
                          QStringLiteral("init"),
                          QStringLiteral("authState"),
                          QStringLiteral("agentEvent")}));
}

void TestAiChatController::deltas_areBatchedFor16Ms_andJoinedInOrder() {
    startController();
    loadAndReady();
    m_session->emitEvent(delta("i1", "The "));
    m_session->emitEvent(delta("i1", "disk "));
    m_session->emitEvent(delta("i2", "Reading"));
    m_session->emitEvent(delta("i1", "is fine."));
    // Nothing goes until the batch is due.
    QVERIFY(posted().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(posted().size(), 3, kAiTextDeltaBatchMs * 20);
    QStringList joined;
    for (const QJsonObject& message : posted()) {
        const QJsonObject event = message.value(QStringLiteral("event")).toObject();
        QCOMPARE(event.value(QStringLiteral("type")).toString(), QStringLiteral("textDelta"));
        joined.append(event.value(QStringLiteral("itemId")).toString() + QLatin1Char('=') +
                      event.value(QStringLiteral("delta")).toString());
    }
    QCOMPARE(joined,
             (QStringList{QStringLiteral("i1=The disk "),
                          QStringLiteral("i2=Reading"),
                          QStringLiteral("i1=is fine.")}));
}

void TestAiChatController::otherEvent_sendsTheBatchFirst() {
    startController();
    loadAndReady();
    m_session->emitEvent(delta("i1", "Done"));
    m_session->emitEvent(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                              .terminal = QString(kAiTurnTerminalCompleted),
                                              .reason = {},
                                              .error_kind = {},
                                              .duration_ms = {}});
    const QList<QJsonObject> messages = posted();
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(0).value(QStringLiteral("event")).toObject().value(QStringLiteral("type")),
             QJsonValue(QStringLiteral("textDelta")));
    QCOMPARE(messages.at(1).value(QStringLiteral("event")).toObject().value(QStringLiteral("type")),
             QJsonValue(QStringLiteral("turnCompleted")));
}

void TestAiChatController::send_routesToTheSession_thenSteers() {
    startController();
    loadAndReady();
    pageSends(
        R"({"type":"sendMessage","localId":"l1","text":"Check the disk","attachmentIds":[]})");
    pageSends(R"({"type":"sendMessage","localId":"l2","text":"Only drive C","attachmentIds":[]})");
    QCOMPARE(m_session->sent.size(), 2);
    QCOMPARE(m_session->sent.at(0).text, QStringLiteral("Check the disk"));
    QCOMPARE(m_session->sent.at(1).local_id, QStringLiteral("l2"));
    const QList<QJsonObject> messages = posted();
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(0).value(QStringLiteral("type")).toString(),
             QStringLiteral("turnAccepted"));
    QCOMPARE(messages.at(0).value(QStringLiteral("disposition")).toString(),
             QStringLiteral("started"));
    QCOMPARE(messages.at(1).value(QStringLiteral("disposition")).toString(),
             QStringLiteral("steered"));
    QCOMPARE(messages.at(1).value(QStringLiteral("localId")).toString(), QStringLiteral("l2"));
}

void TestAiChatController::send_refusedBySession_saysSendFailed() {
    startController();
    loadAndReady();
    m_session->send_refusal = QStringLiteral("No model is chosen.");
    pageSends(R"({"type":"sendMessage","localId":"l1","text":"hi","attachmentIds":[]})");
    QCOMPARE(posted().size(), 1);
    QCOMPARE(posted().at(0).value(QStringLiteral("type")).toString(), QStringLiteral("sendFailed"));
    QCOMPARE(posted().at(0).value(QStringLiteral("reason")).toString(),
             QStringLiteral("No model is chosen."));
}

void TestAiChatController::send_attachmentIds_goToTheSession_orNoSession_saysSendFailed() {
    startController();
    loadAndReady();
    pageSends(R"({"type":"sendMessage","localId":"l1","text":"hi","attachmentIds":["a1","a2"]})");
    // Ids, as the page sent them: the session refuses one the chat's context does not hold.
    QCOMPARE(m_session->sent.size(), 1);
    QCOMPARE(m_session->sent.at(0).attachment_ids,
             (QStringList{QStringLiteral("a1"), QStringLiteral("a2")}));
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("turnAccepted")});
    m_session->send_refusal = QStringLiteral("This chat holds no attachment 'a9'.");
    m_to_page->clear();
    pageSends(R"({"type":"sendMessage","localId":"l1b","text":"hi","attachmentIds":["a9"]})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("sendFailed")});
    QCOMPARE(posted().at(0).value(QStringLiteral("reason")).toString(), m_session->send_refusal);
    m_session->send_refusal.clear();

    m_controller.reset();
    m_to_page->clear();
    m_controller =
        std::make_unique<AiChatController>(m_bridge.get(), nullptr, aiChatDefaultOptions());
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    // Without a session the chat says it cannot send, and why.
    QCOMPARE(posted().last().value(QStringLiteral("status")).toString(),
             QStringLiteral("signedOut"));
    QVERIFY(!posted().last().value(QStringLiteral("detail")).toString().isEmpty());
    m_to_page->clear();
    pageSends(R"({"type":"sendMessage","localId":"l2","text":"hi","attachmentIds":[]})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("sendFailed")});
    QCOMPARE(posted().at(0).value(QStringLiteral("reason")).toString(),
             QStringLiteral("No AI session is open."));
}

namespace {

/// A host's attached workflow for the controller (AiChatAttachedWorkflowHost): what take() gives,
/// and the ids sent() was told.
struct FakeAttachedWorkflow {
    std::optional<QString> next;
    QStringList sent;
    int takes{0};
};

AiChatControllerOptions attachedWorkflowOptions(FakeAttachedWorkflow& host) {
    AiChatControllerOptions options;
    options.attached_workflow = AiChatAttachedWorkflowHost{
        .take =
            [&host] {
                ++host.takes;
                return host.next;
            },
        .sent = [&host](const QString& flow_id) { host.sent.append(flow_id); },
    };
    return options;
}

}  // namespace

// D-C24: the host's attached workflow goes as exactly one pre-round call, the attached workflow's
// own host note (aiAttachedWorkflowHostCall), carrying its id; the host is told it was sent.
void TestAiChatController::send_attachedWorkflow_isExactlyOnePreRoundCallCarryingItsId() {
    FakeAttachedWorkflow host{.next = QStringLiteral("flow.repair"), .sent = {}};
    startController(attachedWorkflowOptions(host));
    loadAndReady();
    pageSends(R"({"type":"sendMessage","localId":"l1","text":"fix it","attachmentIds":[]})");
    QCOMPARE(m_session->sent.size(), 1);
    const QVector<AiHostCall>& round = m_session->sent.at(0).pre_round;
    QCOMPARE(round.size(), qsizetype{1});
    QVERIFY(round.at(0).lead_in == AiHostCallLeadIn::AttachedWorkflow);
    QVERIFY(round.at(0).delivery == AiHostCallDelivery::HostNote);
    const std::optional<QString> flow_id = aiAttachedWorkflowId(round.at(0).call);
    QVERIFY(flow_id.has_value());
    QCOMPARE(*flow_id, QStringLiteral("flow.repair"));
    QVERIFY(!round.at(0).call.call_id.isEmpty());
    QCOMPARE(host.sent, QStringList{QStringLiteral("flow.repair")});
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("turnAccepted")});
}

// With nothing attached (the chip removed, or never picked) a message carries no host call.
void TestAiChatController::send_noAttachedWorkflow_carriesNoPreRoundCall() {
    FakeAttachedWorkflow host;
    startController(attachedWorkflowOptions(host));
    loadAndReady();
    pageSends(R"({"type":"sendMessage","localId":"l1","text":"hi","attachmentIds":[]})");
    QCOMPARE(host.takes, 1);
    QCOMPARE(m_session->sent.size(), 1);
    QVERIFY(m_session->sent.at(0).pre_round.isEmpty());
    QVERIFY(host.sent.isEmpty());
}

// The session refused the message: it says why on the page, and the workflow stays attached.
void TestAiChatController::send_refusedWithAWorkflow_keepsItAttached() {
    FakeAttachedWorkflow host{.next = QStringLiteral("flow.repair"), .sent = {}};
    startController(attachedWorkflowOptions(host));
    loadAndReady();
    m_session->send_refusal = QStringLiteral("That workflow cannot be started from the chat now.");
    pageSends(R"({"type":"sendMessage","localId":"l1","text":"hi","attachmentIds":[]})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("sendFailed")});
    QCOMPARE(posted().at(0).value(QStringLiteral("reason")).toString(), m_session->send_refusal);
    QVERIFY(host.sent.isEmpty());
}

void TestAiChatController::stop_withdraw_decide_answer_clarify_cancel_route() {
    startController();
    loadAndReady();
    pageSends(R"({"type":"cancelTurn"})");
    pageSends(R"({"type":"withdrawQueued","localId":"l3","turnId":"t2"})");
    pageSends(R"({"type":"decideApproval","approvalId":"a1","choiceId":"allow_once",
                  "requirementId":{"approvalId":"a1","sourceIndex":0},"feedback":"fine"})");
    pageSends(R"({"type":"answerQuestion","userInputId":"q1","answers":[
                  {"questionId":"disk","selectedLabel":"C:"},
                  {"questionId":"why","selectedLabels":["slow","noisy"],
                   "freeText":"since Monday"}]})");
    pageSends(R"({"type":"clarifyQuestion","userInputId":"q2","text":"Which one?"})");
    pageSends(R"({"type":"cancelQuestion","userInputId":"q3"})");
    QCOMPARE(m_session->stops, 1);
    QCOMPARE(m_session->withdrawn, QStringList{QStringLiteral("l3/t2")});
    QCOMPARE(m_session->decisions, QStringList{QStringLiteral("a1/allow_once/fine")});
    QCOMPARE(m_session->answered, QStringLiteral("q1"));
    QCOMPARE(m_session->answers.size(), 2);
    QCOMPARE(m_session->answers.at(0).selected_label, std::optional<QString>(QStringLiteral("C:")));
    QCOMPARE(m_session->answers.at(1).selected_labels,
             std::optional<QStringList>(
                 QStringList{QStringLiteral("slow"), QStringLiteral("noisy")}));
    QCOMPARE(m_session->answers.at(1).free_text,
             std::optional<QString>(QStringLiteral("since Monday")));
    QCOMPARE(m_session->clarified, QStringLiteral("q2/Which one?"));
    QCOMPARE(m_session->cancelled, QStringLiteral("q3"));
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("queuedWithdrawn")});
}

void TestAiChatController::sessionRefusal_isANotice() {
    startController();
    loadAndReady();
    m_session->refusal = QStringLiteral("This step is answered in S.A.K.'s own dialog.");
    pageSends(R"({"type":"decideApproval","approvalId":"a1","choiceId":"allow_once",
                  "requirementId":{"approvalId":"a1","sourceIndex":0}})");
    pageSends(R"({"type":"withdrawQueued","localId":"l3","turnId":"t2"})");
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("notice"), QStringLiteral("withdrawRefused")}));
    QVERIFY(posted().at(0).value(QStringLiteral("text")).toString().contains(m_session->refusal));
    QCOMPARE(posted().at(0).value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
}

void TestAiChatController::answerOpenQuestion_answers_routeToAnswerQuestion() {
    startController();
    loadAndReady();
    pageSends(R"({"type":"answerOpenQuestion","sessionId":"s1","userInputId":"q4","reply":{
                  "answers":[{"questionId":"disk","selectedLabel":"C:"},
                             {"questionId":"why","selectedLabels":["slow","noisy"],
                              "freeText":"since Monday"}]}})");
    // The answers converted exactly as an inline card's are (answerQuestion).
    QCOMPARE(m_session->answered, QStringLiteral("q4"));
    QCOMPARE(m_session->answers.size(), 2);
    QCOMPARE(m_session->answers.at(0).question_id, QStringLiteral("disk"));
    QCOMPARE(m_session->answers.at(0).selected_label, std::optional<QString>(QStringLiteral("C:")));
    QCOMPARE(m_session->answers.at(0).selected_labels, std::optional<QStringList>());
    QCOMPARE(m_session->answers.at(1).selected_labels,
             std::optional<QStringList>(
                 QStringList{QStringLiteral("slow"), QStringLiteral("noisy")}));
    QCOMPARE(m_session->answers.at(1).free_text,
             std::optional<QString>(QStringLiteral("since Monday")));
    QVERIFY(m_session->clarified.isEmpty());
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::answerOpenQuestion_explanation_routesToClarifyQuestion() {
    startController();
    loadAndReady();
    pageSends(R"({"type":"answerOpenQuestion","sessionId":"s1","userInputId":"q5",
                  "reply":{"explanation":"Both disks are new."}})");
    QCOMPARE(m_session->clarified, QStringLiteral("q5/Both disks are new."));
    QVERIFY(m_session->answered.isEmpty());
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::dismissOpenQuestion_routesToDismissQuestion() {
    startController();
    loadAndReady();
    pageSends(R"({"type":"dismissOpenQuestion","sessionId":"s1","userInputId":"q6"})");
    QCOMPARE(m_session->dismissed, QStringList{QStringLiteral("q6")});
    QVERIFY(m_session->cancelled.isEmpty());
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::openQuestionRefusals_areNoticesAsTheAnswersAre() {
    startController();
    loadAndReady();
    m_session->refusal = QStringLiteral("That question is no longer open.");
    pageSends(R"({"type":"answerQuestion","userInputId":"q1","answers":[{"questionId":"d"}]})");
    pageSends(R"({"type":"answerOpenQuestion","sessionId":"s1","userInputId":"q1",
                  "reply":{"answers":[{"questionId":"d"}]}})");
    pageSends(R"({"type":"answerOpenQuestion","sessionId":"s1","userInputId":"q1",
                  "reply":{"explanation":"Not sure."}})");
    pageSends(R"({"type":"dismissOpenQuestion","sessionId":"s1","userInputId":"q1"})");
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("notice"),
                          QStringLiteral("notice"),
                          QStringLiteral("notice"),
                          QStringLiteral("notice")}));
    const QList<QJsonObject> notices = posted();
    // An open card's answers are refused in the very words an inline card's are.
    QCOMPARE(notices.at(1), notices.at(0));
    for (const QJsonObject& notice : notices) {
        QCOMPARE(notice.value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
        QVERIFY(notice.value(QStringLiteral("text")).toString().contains(m_session->refusal));
    }
    QVERIFY(notices.at(2)
                .value(QStringLiteral("text"))
                .toString()
                .startsWith(QStringLiteral("The clarification")));
    QVERIFY(notices.at(3)
                .value(QStringLiteral("text"))
                .toString()
                .startsWith(QStringLiteral("Dismissing the question")));
    QCOMPARE(m_session->dismissed, QStringList{QStringLiteral("q1")});
}

void TestAiChatController::jumpToOpenQuestion_reachesNothing() {
    startController();
    loadAndReady();
    QSignalSpy refused(m_bridge.get(), &sak::WebHostBridge::refused);
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    pageSends(R"({"type":"jumpToOpenQuestion","sessionId":"s1","direction":"next"})");
    pageSends(R"({"type":"jumpToOpenQuestion","sessionId":"s1","direction":"previous"})");
    // The page's own navigation between its cards: taken, never refused, and nothing follows.
    QCOMPARE(refused.count(), 0);
    QCOMPARE(error.count(), 0);
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
    QVERIFY(m_session->sent.isEmpty());
    QVERIFY(m_session->answered.isEmpty());
    QVERIFY(m_session->clarified.isEmpty());
    QVERIFY(m_session->cancelled.isEmpty());
    QVERIFY(m_session->dismissed.isEmpty());
    QCOMPARE(m_session->stops, 0);
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::hostAction_signalsTheActionOnce() {
    startController();
    loadAndReady();
    QSignalSpy action(m_controller.get(), &AiChatController::hostActionRequested);
    QSignalSpy refused(m_bridge.get(), &sak::WebHostBridge::refused);
    pageSends(R"({"type":"hostAction","action":"openMuseSettings"})");
    // A word outside the bundle's own list is refused before the controller sees it.
    pageSends(R"({"type":"hostAction","action":"formatDisk"})");
    QCOMPARE(action.count(), 1);
    QCOMPARE(action.at(0).at(0).toString(), QStringLiteral("openMuseSettings"));
    QCOMPARE(refused.count(), 1);
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::compact_routesToTheSessionOnce() {
    startController();
    loadAndReady();
    pageSends(R"({"type":"compact"})");
    QCOMPARE(m_session->compactions, 1);
    // Taken: nothing is said on the page, and nothing else reaches the session.
    QVERIFY(posted().isEmpty());
    QVERIFY(m_session->sent.isEmpty());
    QCOMPARE(m_session->stops, 0);
}

void TestAiChatController::compactRefusal_isANotice() {
    startController();
    loadAndReady();
    m_session->refusal = QStringLiteral("Nothing was said since the last compaction.");
    pageSends(R"({"type":"compact"})");
    QCOMPARE(m_session->compactions, 1);
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
    const QJsonObject notice = posted().at(0);
    QCOMPARE(notice.value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
    QVERIFY(notice.value(QStringLiteral("text"))
                .toString()
                .startsWith(QStringLiteral("Compacting the conversation")));
    QVERIFY(notice.value(QStringLiteral("text")).toString().contains(m_session->refusal));
}

void TestAiChatController::openAccounts_signalsAccountsOnce() {
    startController();
    loadAndReady();
    QSignalSpy accounts(m_controller.get(), &AiChatController::accountsRequested);
    pageSends(R"({"type":"openAccounts"})");
    QCOMPARE(accounts.count(), 1);
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::postOpenQuestions_postsTheSnapshot_onceReady() {
    startController();
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    m_bridge->helloAnswered();
    // Before the page is ready the snapshot is kept, not posted.
    m_controller->postOpenQuestions(openQuestionsMessage(1));
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"), QStringLiteral("uiTable")}));
    pageSends(R"({"type":"ready"})");
    // Once ready it arrives once, right after init and authState.
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"),
                          QStringLiteral("uiTable"),
                          QStringLiteral("init"),
                          QStringLiteral("authState"),
                          QStringLiteral("openQuestions")}));
    QCOMPARE(posted().last(), openQuestionsMessage(1));
    // While ready a new snapshot goes at once.
    m_to_page->clear();
    m_controller->postOpenQuestions(openQuestionsMessage(2));
    QCOMPARE(posted().size(), 1);
    QCOMPARE(posted().at(0), openQuestionsMessage(2));
    QCOMPARE(error.count(), 0);
}

void TestAiChatController::postOpenQuestions_postedAgainAfterAReload() {
    startController();
    loadAndReady();
    m_controller->postOpenQuestions(openQuestionsMessage(1));
    m_to_page->clear();
    // The page's script started again: only its first state goes before its new ready.
    m_bridge->helloAnswered();
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"), QStringLiteral("uiTable")}));
    pageSends(R"({"type":"ready"})");
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"),
                          QStringLiteral("uiTable"),
                          QStringLiteral("init"),
                          QStringLiteral("authState"),
                          QStringLiteral("openQuestions")}));
    QCOMPARE(posted().last(), openQuestionsMessage(1));
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
}

void TestAiChatController::postOpenQuestions_refusesAnInvalidSnapshot() {
    startController();
    loadAndReady();
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    m_controller->postOpenQuestions(openQuestionsMessage(1));
    m_to_page->clear();
    // Three reminders (the schema allows two at most), and a message of another type: neither is
    // posted, and the chat goes on.
    m_controller->postOpenQuestions(openQuestionsMessage(3));
    m_controller->postOpenQuestions(aiFocusInputMessage());
    QVERIFY(posted().isEmpty());
    QCOMPARE(error.count(), 0);
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
    pageSends(R"({"type":"cancelTurn"})");
    QCOMPARE(m_session->stops, 1);
    // The last good snapshot is the one kept: a reload gets it.
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(posted().last(), openQuestionsMessage(1));
    // A later valid snapshot posts.
    m_to_page->clear();
    m_controller->postOpenQuestions(openQuestionsMessage(2));
    QCOMPARE(posted().size(), 1);
    QCOMPARE(posted().at(0), openQuestionsMessage(2));
    QCOMPARE(error.count(), 0);
}

void TestAiChatController::hostSignals_modeMeterLinkCopyClear() {
    startController();
    loadAndReady();
    QSignalSpy mode(m_controller.get(), &AiChatController::modeSelectionRequested);
    QSignalSpy meter(m_controller.get(), &AiChatController::statusTextChanged);
    QSignalSpy href(m_controller.get(), &AiChatController::externalHrefRequested);
    QSignalSpy copy(m_controller.get(), &AiChatController::copyRequested);
    QSignalSpy clear(m_controller.get(), &AiChatController::newConversationRequested);
    pageSends(R"({"type":"hostModeSelected","modeId":"unattended"})");
    pageSends(R"({"type":"hostModeSelected","modeId":"fleet"})");
    pageSends(R"({"type":"contextMeterText","text":"40% of context","level":"medium"})");
    pageSends(R"({"type":"openExternal","url":"https://learn.microsoft.com/"})");
    pageSends(R"({"type":"copyText","text":"Get-Disk"})");
    pageSends(R"({"type":"clearConversation"})");
    QCOMPARE(mode.count(), 1);
    QCOMPARE(mode.at(0).at(0).toString(), QStringLiteral("unattended"));
    QCOMPARE(meter.at(0).at(0).toString(), QStringLiteral("40% of context"));
    QCOMPARE(meter.at(0).at(1).toString(), QStringLiteral("medium"));
    QCOMPARE(href.at(0).at(0).toString(), QStringLiteral("https://learn.microsoft.com/"));
    QCOMPARE(copy.at(0).at(0).toString(), QStringLiteral("Get-Disk"));
    QCOMPARE(clear.count(), 1);
    // The mode is the host's to settle, after its native confirmation where one is needed: the
    // page, which showed its pick at once, is put back on the mode that holds.
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("hostModeChanged")});
    QCOMPARE(posted().at(0).value(QStringLiteral("modeId")).toString(), QStringLiteral("chat"));
    m_to_page->clear();
    m_controller->setMode(QStringLiteral("assisted"));
    m_controller->focusComposer();
    m_controller->setAuthState(kAiAuthError, QStringLiteral("The key was refused."));
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("hostModeChanged"),
                          QStringLiteral("focusInput"),
                          QStringLiteral("authState")}));
}

void TestAiChatController::openExternal_carriesThePagesExactHref() {
    startController();
    loadAndReady();
    QSignalSpy href(m_controller.get(), &AiChatController::externalHrefRequested);
    // A host in capitals, an escape, a query and a fragment: a parse would lower-case the host.
    // An ordinary literal: moc's preprocessor misreads a '#' inside a raw string literal.
    pageSends("{\"type\":\"openExternal\",\"url\":\"https://EXAMPLE.com/a%20b?q=1#f\"}");
    // Not a URL at all: still carried as it came; the host refuses it, not this controller.
    pageSends(R"({"type":"openExternal","url":" not a url "})");
    QCOMPARE(href.count(), 2);
    QCOMPARE(href.at(0).at(0).toString(), QStringLiteral("https://EXAMPLE.com/a%20b?q=1#f"));
    QCOMPARE(href.at(1).at(0).toString(), QStringLiteral(" not a url "));
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::accessModes_mapBothWays() {
    for (const AiAccessMode mode : {AiAccessMode::ChatAndResearch,
                                    AiAccessMode::AssistedFullAccess,
                                    AiAccessMode::UnattendedFullAccess}) {
        QCOMPARE(aiChatAccessModeFor(aiChatModeIdFor(mode)), std::optional<AiAccessMode>(mode));
    }
    QCOMPARE(aiChatModeIdFor(AiAccessMode::UnattendedFullAccess), QStringLiteral("unattended"));
    QVERIFY(aiChatModeIdFor(AiAccessMode::Invalid).isEmpty());
    QVERIFY(!aiChatAccessModeFor(QStringLiteral("fleet")).has_value());
    // Every mode the chat offers names an access mode.
    for (const AiChatHostMode& mode : aiChatDefaultOptions().profile.modes) {
        QVERIFY2(aiChatAccessModeFor(mode.id).has_value(), qPrintable(mode.id));
    }
}

void TestAiChatController::modePick_putsThePageBack_untilTheHostSettlesIt() {
    startController();
    loadAndReady();
    QSignalSpy access(m_controller.get(), &AiChatController::accessModeRequested);
    QSignalSpy picked(m_controller.get(), &AiChatController::modeSelectionRequested);
    pageSends(R"({"type":"hostModeSelected","modeId":"unattended"})");
    QCOMPARE(access.count(), 1);
    QCOMPARE(access.at(0).at(0).value<AiAccessMode>(), AiAccessMode::UnattendedFullAccess);
    QCOMPARE(picked.count(), 1);
    // Unattended is not shown as set: the page is back on the mode that holds.
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("hostModeChanged")});
    QCOMPARE(posted().at(0).value(QStringLiteral("modeId")).toString(), QStringLiteral("chat"));
    // Confirmed natively: the host settles it, and a reload's init starts on it.
    m_to_page->clear();
    m_controller->setAccessMode(AiAccessMode::UnattendedFullAccess);
    QCOMPARE(posted().at(0).value(QStringLiteral("modeId")).toString(),
             QStringLiteral("unattended"));
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    const QJsonObject init = posted().at(3);
    QCOMPARE(init.value(QStringLiteral("type")).toString(), QStringLiteral("init"));
    QCOMPARE(init.value(QStringLiteral("hostProfile"))
                 .toObject()
                 .value(QStringLiteral("initialModeId"))
                 .toString(),
             QStringLiteral("unattended"));
    // A mode the chat does not offer, or none, is refused and posts nothing.
    m_to_page->clear();
    m_controller->setMode(QStringLiteral("fleet"));
    m_controller->setAccessMode(AiAccessMode::Invalid);
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::selectionCatalog_postedOnceReady_andAfterAReload() {
    startController();
    m_bridge->helloAnswered();
    m_controller->postSelectionCatalog(pickerCatalog("gpt-5"));
    QVERIFY(!postedTypes().contains(QStringLiteral("selectionCatalog")));
    pageSends(R"({"type":"ready"})");
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"),
                          QStringLiteral("uiTable"),
                          QStringLiteral("init"),
                          QStringLiteral("authState"),
                          QStringLiteral("selectionCatalog")}));
    QCOMPARE(posted().last(), aiSelectionCatalogMessage(pickerCatalog("gpt-5")));
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(postedTypes().last(), QStringLiteral("selectionCatalog"));
    // While ready a new catalog goes at once.
    m_to_page->clear();
    m_controller->postSelectionCatalog(pickerCatalog("gpt-5-mini"));
    QCOMPARE(posted().size(), 1);
    QCOMPARE(posted().at(0), aiSelectionCatalogMessage(pickerCatalog("gpt-5-mini")));
}

// The page drops the chat id and cards on a reset (conversationCleared): a reset held before the
// page was ready goes first, then the open chat's sessionInfo, then the catalog and the cards. A
// reload posts the kept sessionInfo again; a new chat's reset drops it.
void TestAiChatController::sessionInfo_postedOnceReady_afterAHeldReset_andAfterAReload() {
    startController();
    m_bridge->helloAnswered();
    m_controller->postConversationCleared();
    m_controller->postSessionInfo(QStringLiteral("gpt-5"), QStringLiteral("chat-1"));
    m_controller->postSelectionCatalog(pickerCatalog("gpt-5"));
    m_controller->postOpenQuestions(openQuestionsMessage(1));
    QVERIFY(!postedTypes().contains(QStringLiteral("sessionInfo")));
    pageSends(R"({"type":"ready"})");
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("restoreState"),
                          QStringLiteral("uiTable"),
                          QStringLiteral("init"),
                          QStringLiteral("authState"),
                          QStringLiteral("conversationCleared"),
                          QStringLiteral("sessionInfo"),
                          QStringLiteral("selectionCatalog"),
                          QStringLiteral("openQuestions")}));
    QCOMPARE(posted().at(5),
             aiSessionInfoMessage(QStringLiteral("gpt-5"), QStringLiteral("chat-1")));
    // A reload: the kept sessionInfo again, first of the kept state.
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(postedTypes().mid(4, 1), QStringList{QStringLiteral("sessionInfo")});
    // A new chat's reset drops it: the next reload tells no chat until the host does.
    m_controller->postConversationCleared();
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QVERIFY(!postedTypes().contains(QStringLiteral("sessionInfo")));
}

void TestAiChatController::selectionCatalog_invalid_isRefused_andTheLastGoodStays() {
    startController();
    loadAndReady();
    QSignalSpy error(m_controller.get(), &AiChatController::contractError);
    m_controller->postSelectionCatalog(pickerCatalog("gpt-5"));
    m_to_page->clear();
    AiChatSelectionCatalog bad = pickerCatalog("gpt-5");
    bad.providers[0].id = QStringLiteral("Open AI");
    m_controller->postSelectionCatalog(bad);
    QVERIFY(posted().isEmpty());
    QCOMPARE(error.count(), 0);
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(posted().last(), aiSelectionCatalogMessage(pickerCatalog("gpt-5")));
}

void TestAiChatController::selectionPick_offered_emitsOnce() {
    startController();
    loadAndReady();
    m_controller->postSelectionCatalog(pickerCatalog("gpt-5"));
    m_to_page->clear();
    QSignalSpy chosen(m_controller.get(), &AiChatController::selectionRequested);
    pageSends(R"({"type":"selectionChanged","selection":{"providerId":"openai",
                  "modelId":"gpt-5-mini","effort":"low"}})");
    QCOMPARE(chosen.count(), 1);
    QCOMPARE(chosen.at(0).at(0).value<AiChatSelection>(),
             (AiChatSelection{.provider_id = QStringLiteral("openai"),
                              .model_id = QStringLiteral("gpt-5-mini"),
                              .effort = QStringLiteral("low"),
                              .thinking_on = {},
                              .thinking_budget = {}}));
    // The host settles it with its next catalog; nothing is posted here.
    QVERIFY(posted().isEmpty());
}

void TestAiChatController::selectionPick_notOffered_isRefused_andThePageIsPutBack() {
    startController();
    loadAndReady();
    QSignalSpy chosen(m_controller.get(), &AiChatController::selectionRequested);
    // No catalog yet: nothing is offered, so nothing can be chosen.
    pageSends(R"({"type":"selectionChanged","selection":{"modelId":"gpt-5"}})");
    QCOMPARE(chosen.count(), 0);
    QVERIFY(posted().isEmpty());
    m_controller->postSelectionCatalog(pickerCatalog("gpt-5"));
    m_to_page->clear();
    pageSends(R"({"type":"selectionChanged","selection":{"providerId":"openai",
                  "modelId":"o9-turbo"}})");
    pageSends(R"({"type":"selectionChanged","selection":{"providerId":"anthropic"}})");
    QCOMPARE(chosen.count(), 0);
    // The page showed its pick: it is put back on the choice that holds, each time.
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("selectionCatalog"), QStringLiteral("selectionCatalog")}));
    QCOMPARE(posted().at(0), aiSelectionCatalogMessage(pickerCatalog("gpt-5")));
}

void TestAiChatController::slowStop_postsTheStoppingNoticeOnce() {
    startController();
    loadAndReady();
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
    m_to_page->clear();
    pageSends(R"({"type":"cancelTurn"})");
    QCOMPARE(m_session->stops, 1);
    QVERIFY(posted().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(postedTypes(),
                              QStringList{QStringLiteral("notice")},
                              kPastTheStoppingDelayMs);
    QCOMPARE(posted().at(0).value(QStringLiteral("level")).toString(), QStringLiteral("info"));
    QCOMPARE(posted().at(0).value(QStringLiteral("text")).toString(),
             QLatin1String(kStoppingNotice));
    QTest::qWait(kPastTheStoppingDelayMs);
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
}

void TestAiChatController::secondStop_addsNoNotice_andStopsAgain() {
    startController();
    loadAndReady();
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
    m_to_page->clear();
    // Twice before the delay: the second press does not restart it.
    pageSends(R"({"type":"cancelTurn"})");
    pageSends(R"({"type":"cancelTurn"})");
    QTRY_COMPARE_WITH_TIMEOUT(postedTypes(),
                              QStringList{QStringLiteral("notice")},
                              kPastTheStoppingDelayMs);
    // Once more after the notice: the session is asked again, the page told nothing more.
    pageSends(R"({"type":"cancelTurn"})");
    QTest::qWait(kPastTheStoppingDelayMs);
    QCOMPARE(m_session->stops, 3);
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
}

void TestAiChatController::fastStop_postsNoNotice() {
    startController();
    loadAndReady();
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
    pageSends(R"({"type":"cancelTurn"})");
    m_session->emitEvent(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                              .terminal = QString(kAiTurnTerminalCancelled),
                                              .reason = {},
                                              .error_kind = {},
                                              .duration_ms = {}});
    QTest::qWait(kPastTheStoppingDelayMs);
    QVERIFY(!postedTypes().contains(QStringLiteral("notice")));
    // The session going idle ends the turn as well.
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t2")});
    pageSends(R"({"type":"cancelTurn"})");
    m_session->emitEvent(AiSessionStatusEvent{.status = QStringLiteral("idle")});
    QTest::qWait(kPastTheStoppingDelayMs);
    QVERIFY(!postedTypes().contains(QStringLiteral("notice")));
    // With no turn running, a Stop has nothing to wait for.
    pageSends(R"({"type":"cancelTurn"})");
    QTest::qWait(kPastTheStoppingDelayMs);
    QVERIFY(!postedTypes().contains(QStringLiteral("notice")));
    QCOMPARE(m_session->stops, 3);
}

void TestAiChatController::newTurnAfterASlowStop_getsItsOwnNotice() {
    startController();
    loadAndReady();
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
    pageSends(R"({"type":"cancelTurn"})");
    QTRY_COMPARE_WITH_TIMEOUT(postedTypes().count(QStringLiteral("notice")),
                              1,
                              kPastTheStoppingDelayMs);
    m_session->emitEvent(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                              .terminal = QString(kAiTurnTerminalCancelled),
                                              .reason = {},
                                              .error_kind = {},
                                              .duration_ms = {}});
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t2")});
    pageSends(R"({"type":"cancelTurn"})");
    QTRY_COMPARE_WITH_TIMEOUT(postedTypes().count(QStringLiteral("notice")),
                              2,
                              kPastTheStoppingDelayMs);
    QTest::qWait(kPastTheStoppingDelayMs);
    QCOMPARE(postedTypes().count(QStringLiteral("notice")), 2);
}

void TestAiChatController::conversationCleared_followsThePendingDeltas_once() {
    startController();
    loadAndReady();
    m_session->emitEvent(delta("i1", "Half a reply"));
    QVERIFY(posted().isEmpty());
    m_controller->postConversationCleared();
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("agentEvent"), QStringLiteral("conversationCleared")}));
    // Nothing of the old conversation is left to arrive after the reset.
    QTest::qWait(kAiTextDeltaBatchMs * 4);
    QCOMPARE(postedTypes().count(QStringLiteral("conversationCleared")), 1);
    QCOMPARE(postedTypes().size(), 2);
}

void TestAiChatController::conversationCleared_cancelsAPendingStoppingNotice() {
    startController();
    loadAndReady();
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
    pageSends(R"({"type":"cancelTurn"})");
    m_controller->postConversationCleared();
    QTest::qWait(kPastTheStoppingDelayMs);
    QVERIFY(!postedTypes().contains(QStringLiteral("notice")));
    QCOMPARE(postedTypes().count(QStringLiteral("conversationCleared")), 1);
}

void TestAiChatController::approvalRequested_signalsApprovalWaiting() {
    startController();
    loadAndReady();
    QSignalSpy waiting(m_controller.get(), &AiChatController::approvalWaiting);
    AiApprovalRequestedEvent event;
    event.approval_id = QStringLiteral("a1");
    event.item_id = QStringLiteral("i1");
    event.tool_name = QStringLiteral("run_powershell");
    event.raw_args = QStringLiteral("{}");
    event.requirement_id = {.approval_id = QStringLiteral("a1"), .source_index = 0};
    event.subject.kind = QStringLiteral("command");
    m_session->emitEvent(event);
    QCOMPARE(waiting.count(), 1);
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("agentEvent")});
}

void TestAiChatController::theme_isPostedOnlyOnceReady() {
    int theme_reads = 0;
    AiChatControllerOptions options;
    options.theme = [&theme_reads] {
        ++theme_reads;
        return aiChatCurrentTheme();
    };
    startController(options);
    m_controller->themeChanged();
    m_bridge->helloAnswered();
    m_controller->themeChanged();
    QCOMPARE(theme_reads, 0);
    loadAndReady();
    m_controller->themeChanged();
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("hostTheme")});
    QCOMPARE(theme_reads, 2);
}

void TestAiChatController::saveState_goesToTheHost() {
    QJsonValue saved;
    AiChatControllerOptions options;
    options.save_state = [&saved](const QJsonValue& state) {
        saved = state;
    };
    startController(options);
    loadAndReady();
    pageSends(R"({"type":"saveState","state":{"scroll":12}})");
    QCOMPARE(saved.toObject().value(QStringLiteral("scroll")).toInt(), 12);
}

void TestAiChatController::destruction_releasesTheSession() {
    startController();
    QVERIFY(m_session->hasSink());
    m_controller.reset();
    QVERIFY(!m_session->hasSink());
}

// ======================================================================================
// The chat's attachments
// ======================================================================================

namespace {

/// The init's hiddenSurfaces, from what was posted when the page said ready.
QStringList hiddenSurfacesIn(const QList<QJsonObject>& messages) {
    for (const QJsonObject& message : messages) {
        if (message.value(QStringLiteral("type")).toString() == QStringLiteral("init")) {
            QStringList hidden;
            const QJsonArray surfaces = message.value(QStringLiteral("hostProfile"))
                                            .toObject()
                                            .value(QStringLiteral("hiddenSurfaces"))
                                            .toArray();
            for (const QJsonValue surface : surfaces) {
                hidden.append(surface.toString());
            }
            return hidden;
        }
    }
    return {};
}

}  // namespace

void TestAiChatController::attachments_hiddenUnlessTheHostOffersThem() {
    startController();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QVERIFY(hiddenSurfacesIn(posted()).contains(QStringLiteral("attachFiles")));
    QVERIFY(hiddenSurfacesIn(posted()).contains(QStringLiteral("mentions")));
    // Without the host's attachments a pick is refused plainly, and nothing is opened.
    m_to_page->clear();
    pageSends(R"({"type":"pickFile"})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("attachmentRejected")});

    m_controller.reset();
    m_to_page->clear();
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    const QStringList hidden = hiddenSurfacesIn(posted());
    QVERIFY(!hidden.isEmpty());
    QVERIFY(!hidden.contains(QStringLiteral("attachFiles")));
    QVERIFY(!hidden.contains(QStringLiteral("attachImages")));
    // The "@" mentions menu stays hidden for 0.10.0, host or not.
    QVERIFY(hidden.contains(QStringLiteral("mentions")));
}

// The header's rename (H6), one path as compact's: shown (off the hide list, while fork and rewind
// stay hidden); the typed name goes to the session as typed; nothing more is posted (the session's
// own sessionNamed event carries the name it took); a refusal is said in the session's words.
void TestAiChatController::rename_goesToTheSession_andARefusalIsSaid() {
    startController();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QVERIFY(!hiddenSurfacesIn(posted()).contains(QStringLiteral("rename")));
    QVERIFY(hiddenSurfacesIn(posted()).contains(QStringLiteral("fork")));
    QVERIFY(hiddenSurfacesIn(posted()).contains(QStringLiteral("rewind")));
    m_to_page->clear();
    pageSends(R"({"type":"renameSession","name":"  Print spooler  "})");
    QCOMPARE(m_session->renames, QStringList{QStringLiteral("  Print spooler  ")});
    QVERIFY2(posted().isEmpty(), qPrintable(postedTypes().join(QLatin1Char(','))));

    m_session->refusal = QStringLiteral("TEST: this chat is read-only.");
    pageSends(R"({"type":"renameSession","name":"Printer"})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
    QCOMPARE(posted().at(0).value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
    QVERIFY(posted()
                .at(0)
                .value(QStringLiteral("text"))
                .toString()
                .contains(QStringLiteral("TEST: this chat is read-only.")));
    m_session->refusal.clear();
}

// With no session, a rename is refused and said, never swallowed.
void TestAiChatController::rename_withNoSession_isRefused() {
    m_controller =
        std::make_unique<AiChatController>(m_bridge.get(), nullptr, aiChatDefaultOptions());
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    m_to_page->clear();
    pageSends(R"({"type":"renameSession","name":"Printer"})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
    QCOMPARE(posted().at(0).value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
    QVERIFY(posted()
                .at(0)
                .value(QStringLiteral("text"))
                .toString()
                .contains(QStringLiteral("No AI session is open.")));
}

namespace {

/// What the page's fork and rewind handed the host, and what the host answers.
struct SwitchLog {
    QList<std::optional<QString>> fork_turns;
    QList<std::optional<qint64>> epochs;
    QList<AiRewindRequest> rewinds;
    QString refusal;
    QString draft{QStringLiteral("Check the disk")};
    /// H6's history palette: how often the chats were asked for, and each chat chosen.
    int lists{0};
    QStringList resumed;
};

/// @p options with the history palette's list and resume bound to @p log.
AiChatControllerOptions withHistory(AiChatControllerOptions options, SwitchLog& log) {
    options.list_sessions = [&log] {
        ++log.lists;
    };
    options.resume_session = [&log](const QString& session_id,
                                    std::optional<qint64> epoch) -> std::expected<void, QString> {
        log.resumed.append(session_id);
        log.epochs.append(epoch);
        if (!log.refusal.isEmpty()) {
            return std::unexpected(log.refusal);
        }
        return {};
    };
    return options;
}

/// Options whose fork and rewind are @p log's (as AiChatSessionHost::chatViewOptions binds its).
AiChatControllerOptions switchingOptions(SwitchLog& log) {
    AiChatControllerOptions options;
    options.fork_session = [&log](const std::optional<QString>& last_turn_id,
                                  std::optional<qint64> epoch) -> std::expected<void, QString> {
        log.fork_turns.append(last_turn_id);
        log.epochs.append(epoch);
        if (!log.refusal.isEmpty()) {
            return std::unexpected(log.refusal);
        }
        return {};
    };
    options.rewind_conversation =
        [&log](const AiRewindRequest& request,
               std::optional<qint64> epoch) -> std::expected<QString, QString> {
        log.rewinds.append(request);
        log.epochs.append(epoch);
        if (!log.refusal.isEmpty()) {
            return std::unexpected(log.refusal);
        }
        return log.draft;
    };
    return options;
}

}  // namespace

// H6: fork and rewind show only where the host forks and rewinds the chat; the code rewind
// (rewindCode) stays hidden either way, as S.A.K. offers none.
void TestAiChatController::forkAndRewind_showOnlyWhereTheHostOffersThem_andRewindCodeStaysHidden() {
    startController();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QStringList hidden = hiddenSurfacesIn(posted());
    QVERIFY(hidden.contains(QStringLiteral("fork")));
    QVERIFY(hidden.contains(QStringLiteral("rewind")));
    QVERIFY(hidden.contains(QStringLiteral("rewindCode")));

    m_controller.reset();
    m_to_page->clear();
    SwitchLog log;
    startController(switchingOptions(log));
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    hidden = hiddenSurfacesIn(posted());
    QVERIFY(!hidden.contains(QStringLiteral("fork")));
    QVERIFY(!hidden.contains(QStringLiteral("rewind")));
    QVERIFY(hidden.contains(QStringLiteral("rewindCode")));
    QVERIFY(hidden.contains(QStringLiteral("history")));
}

// The page's forkSession reaches the host with the turn it named (none: the host forks through
// the last finished turn) and the page's attachment generation; the host opens the fork itself,
// so the controller posts nothing more; a refusal is said in the host's words.
void TestAiChatController::fork_reachesTheHost_withItsTurnAndEpoch_andARefusalIsSaid() {
    SwitchLog log;
    startController(switchingOptions(log));
    loadAndReady();
    m_to_page->clear();
    pageSends(R"({"type":"forkSession"})");
    pageSends(R"({"type":"forkSession","lastTurnId":"t2","attachmentEpoch":5})");
    QCOMPARE(log.fork_turns, (QList<std::optional<QString>>{std::nullopt, QStringLiteral("t2")}));
    QCOMPARE(log.epochs, (QList<std::optional<qint64>>{std::nullopt, qint64{5}}));
    QVERIFY2(posted().isEmpty(), qPrintable(postedTypes().join(QLatin1Char(','))));

    log.refusal = QStringLiteral("TEST: Wait for the reply to finish, then fork the chat.");
    pageSends(R"({"type":"forkSession"})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
    QCOMPARE(posted().at(0).value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
    QVERIFY(posted().at(0).value(QStringLiteral("text")).toString().contains(log.refusal));
}

// "Rewind Conversation to Here": the host gets the card exactly as the page named it, and the
// card's text comes back into the composer (restoreDraft); a refusal is said, and no draft comes.
void TestAiChatController::rewind_reachesTheHost_andTheCardsTextComesBackToTheComposer() {
    SwitchLog log;
    startController(switchingOptions(log));
    loadAndReady();
    m_to_page->clear();
    pageSends(R"({"type":"rewindConversation","sourceSessionId":"s1","itemId":"u2","turnId":"t2",
                  "lastTurnId":"t1","text":"Check the disk","imageCount":0,"attachmentEpoch":6})");
    QCOMPARE(log.rewinds.size(), qsizetype{1});
    const AiRewindRequest& request = log.rewinds.first();
    QCOMPARE(request.source_session_id, QStringLiteral("s1"));
    QCOMPARE(request.item_id, QStringLiteral("u2"));
    QCOMPARE(request.turn_id, QStringLiteral("t2"));
    QCOMPARE(request.last_turn_id, std::optional<QString>(QStringLiteral("t1")));
    QCOMPARE(request.text, QStringLiteral("Check the disk"));
    QCOMPARE(log.epochs, (QList<std::optional<qint64>>{qint64{6}}));
    QCOMPARE(posted(), QList<QJsonObject>{aiRestoreDraftMessage(QStringLiteral("Check the disk"))});

    m_to_page->clear();
    log.refusal = QStringLiteral("TEST: This message can no longer be rewound.");
    pageSends(R"({"type":"rewindConversation","sourceSessionId":"s1","itemId":"u2","turnId":"t2",
                  "text":"Check the disk","imageCount":0})");
    QCOMPARE(log.rewinds.last().last_turn_id, std::optional<QString>());
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
    QVERIFY(posted().at(0).value(QStringLiteral("text")).toString().contains(log.refusal));
}

void TestAiChatController::forkAndRewind_withoutTheHost_areRefused() {
    startController();
    loadAndReady();
    m_to_page->clear();
    pageSends(R"({"type":"forkSession"})");
    pageSends(R"({"type":"rewindConversation","sourceSessionId":"s1","itemId":"u2","turnId":"t2",
                  "text":"x","imageCount":0})");
    QCOMPARE(postedTypes(), (QStringList{QStringLiteral("notice"), QStringLiteral("notice")}));
    for (const QJsonObject& notice : posted()) {
        QCOMPARE(notice.value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
    }
}

// H6: the history palette shows only where the host lists the chats AND opens one (both hooks);
// the host's archive and Save words (archiveSession, saveHistory) stay hidden either way.
void TestAiChatController::
    history_showsOnlyWhereTheHostListsAndOpens_andArchiveAndSaveStayHidden() {
    const auto hiddenWith = [this](AiChatControllerOptions options) {
        m_controller.reset();
        m_to_page->clear();
        startController(std::move(options));
        m_bridge->helloAnswered();
        pageSends(R"({"type":"ready"})");
        return hiddenSurfacesIn(posted());
    };
    SwitchLog log;
    QVERIFY(!aiChatDefaultOptions().profile.hidden_surfaces.contains(QStringLiteral("history")));
    QVERIFY(hiddenWith(aiChatDefaultOptions()).contains(QStringLiteral("history")));
    AiChatControllerOptions list_only = withHistory(aiChatDefaultOptions(), log);
    list_only.resume_session = nullptr;
    QVERIFY(hiddenWith(std::move(list_only)).contains(QStringLiteral("history")));
    const QStringList offered = hiddenWith(withHistory(aiChatDefaultOptions(), log));
    QVERIFY2(!offered.contains(QStringLiteral("history")), qPrintable(offered.join(u',')));
    QVERIFY(offered.contains(QStringLiteral("archiveSession")));
    QVERIFY(offered.contains(QStringLiteral("saveHistory")));
}

// The page's listSessions reaches the host, which posts the list itself; resumeSession reaches it
// with the chat and the page's attachment generation; a refusal is said in the host's words, and
// without the host both are refused.
void TestAiChatController::listAndResume_reachTheHost_andARefusalIsSaid() {
    SwitchLog log;
    startController(withHistory({}, log));
    loadAndReady();
    m_to_page->clear();
    pageSends(R"({"type":"listSessions"})");
    pageSends(R"({"type":"resumeSession","sessionId":"chat-b","attachmentEpoch":4})");
    QCOMPARE(log.lists, 1);
    QCOMPARE(log.resumed, QStringList{QStringLiteral("chat-b")});
    QCOMPARE(log.epochs, (QList<std::optional<qint64>>{qint64{4}}));
    QVERIFY2(posted().isEmpty(), qPrintable(postedTypes().join(QLatin1Char(','))));

    log.refusal = QStringLiteral("TEST: Wait for the reply to finish, then switch the chat.");
    pageSends(R"({"type":"resumeSession","sessionId":"chat-c"})");
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
    QCOMPARE(posted().at(0).value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
    QVERIFY(posted().at(0).value(QStringLiteral("text")).toString().contains(log.refusal));

    m_controller.reset();
    m_to_page->clear();
    startController();
    loadAndReady();
    m_to_page->clear();
    pageSends(R"({"type":"listSessions"})");
    pageSends(R"({"type":"resumeSession","sessionId":"chat-b"})");
    QCOMPARE(postedTypes(), (QStringList{QStringLiteral("notice"), QStringLiteral("notice")}));
}

// The host's sessionList and historyLoaded are posted as built, queued until the page is ready.
void TestAiChatController::sessionListAndHistory_waitForTheReadyPage() {
    startController();
    m_bridge->helloAnswered();
    const QJsonObject list = aiSessionListMessage({}, {});
    const QJsonObject history = aiHistoryLoadedMessage(QStringLiteral("chat-b"), {}, {});
    m_controller->postSessionList(list);
    m_controller->postHistoryLoaded(history);
    QVERIFY(!postedTypes().contains(QStringLiteral("sessionList")));
    pageSends(R"({"type":"ready"})");
    QVERIFY(posted().contains(list));
    QVERIFY(posted().contains(history));
    QVERIFY(postedTypes().indexOf(QStringLiteral("sessionList")) <
            postedTypes().indexOf(QStringLiteral("historyLoaded")));
}

// The host's attachment generation (surfaceState) is state: posted once ready right after the
// chat's id, again after a reload (a reloaded page counts from zero again), and dropped by a new
// chat's reset until the host tells the next one.
void TestAiChatController::surfaceState_postedOnceReady_afterSessionInfo_andAfterAReload() {
    startController();
    m_bridge->helloAnswered();
    m_controller->postSessionInfo(QStringLiteral("gpt-5"), QStringLiteral("chat-1"));
    m_controller->postSurfaceState(QStringLiteral("chat-1"), 3);
    QVERIFY(!postedTypes().contains(QStringLiteral("surfaceState")));
    pageSends(R"({"type":"ready"})");
    const QStringList types = postedTypes();
    const qsizetype info = types.indexOf(QStringLiteral("sessionInfo"));
    QVERIFY2(info >= 0 && types.value(info + 1) == QStringLiteral("surfaceState"),
             qPrintable(types.join(QLatin1Char(','))));
    QCOMPARE(posted().at(info + 1), aiSurfaceStateMessage(QStringLiteral("chat-1"), 3));
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(postedTypes().count(QStringLiteral("surfaceState")), qsizetype{1});
    // A reload while a turn runs: the page is told that turn with the generation (its Stop
    // stays); once the turn ends, a reload tells no turn.
    m_session->emitEvent(AiTurnStartedEvent{.turn_id = QStringLiteral("t7")});
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(posted().at(postedTypes().indexOf(QStringLiteral("surfaceState"))),
             aiSurfaceStateMessage(QStringLiteral("chat-1"), 3, QStringLiteral("t7")));
    m_session->emitEvent(AiTurnCompletedEvent{.turn_id = QStringLiteral("t7"),
                                              .terminal = QString(kAiTurnTerminalCompleted),
                                              .reason = {},
                                              .error_kind = {},
                                              .duration_ms = {}});
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(posted().at(postedTypes().indexOf(QStringLiteral("surfaceState"))),
             aiSurfaceStateMessage(QStringLiteral("chat-1"), 3));
    m_controller->postConversationCleared();
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QVERIFY(!postedTypes().contains(QStringLiteral("surfaceState")));
}

// A controller made while a turn runs (a Retry's) never saw its turnStarted: when its page is
// ready it asks the session, so surfaceState carries the turn (the page keeps Stop) and a Stop
// gets the stopping notice. The turn's own end clears it as for any turn.
void TestAiChatController::ready_ofANewControllerMidTurn_asksTheSessionForTheRunningTurn() {
    m_session->active_turn = QStringLiteral("t7");
    startController();
    m_bridge->helloAnswered();
    m_controller->postSurfaceState(QStringLiteral("chat-1"), 3);
    pageSends(R"({"type":"ready"})");
    const qsizetype surface = postedTypes().indexOf(QStringLiteral("surfaceState"));
    QVERIFY(surface >= 0);
    QCOMPARE(posted().at(surface),
             aiSurfaceStateMessage(QStringLiteral("chat-1"), 3, QStringLiteral("t7")));
    m_to_page->clear();
    pageSends(R"({"type":"cancelTurn"})");
    QCOMPARE(m_session->stops, 1);
    QTRY_COMPARE_WITH_TIMEOUT(postedTypes(),
                              QStringList{QStringLiteral("notice")},
                              kPastTheStoppingDelayMs);
    QCOMPARE(posted().at(0).value(QStringLiteral("text")).toString(),
             QLatin1String(kStoppingNotice));
    m_session->active_turn.clear();
    m_session->emitEvent(AiTurnCompletedEvent{.turn_id = QStringLiteral("t7"),
                                              .terminal = QString(kAiTurnTerminalCancelled),
                                              .reason = {},
                                              .error_kind = {},
                                              .duration_ms = {}});
    m_to_page->clear();
    m_bridge->helloAnswered();
    pageSends(R"({"type":"ready"})");
    QCOMPARE(posted().at(postedTypes().indexOf(QStringLiteral("surfaceState"))),
             aiSurfaceStateMessage(QStringLiteral("chat-1"), 3));
}

// A Retry's controller (given open_chat_history): when its page is ready, the open chat as the
// session holds it goes after what was held and before the kept state, so the running turn the
// surfaceState restores comes after the history (whose historyLoaded clears the page's turn); and
// the text still batched goes before the history, which holds it already, so nothing is shown
// twice.
void TestAiChatController::
    ready_withTheOpenChatsHistory_postsItAfterTheBatchedText_andBeforeTheTurn() {
    const QJsonObject history =
        aiHistoryLoadedMessage(QStringLiteral("chat-1"), {}, {}, QStringLiteral("Disk check"));
    int asked = 0;
    AiChatControllerOptions options;
    options.open_chat_history = [&history, &asked] {
        ++asked;
        return std::optional<QJsonObject>(history);
    };
    m_session->active_turn = QStringLiteral("t7");
    startController(options);
    m_bridge->helloAnswered();
    m_controller->postSessionInfo(QStringLiteral("gpt-5"), QStringLiteral("chat-1"));
    m_controller->postSurfaceState(QStringLiteral("chat-1"), 3);
    // The running reply's text, still batched when the page says ready.
    m_session->emitEvent(delta("a1", "Partial "));
    pageSends(R"({"type":"ready"})");
    QCOMPARE(asked, 1);
    const QList<QJsonObject> messages = posted();
    const QStringList types = postedTypes();
    const auto text = std::ranges::find_if(messages, [](const QJsonObject& message) {
        return message.value(QStringLiteral("event"))
                   .toObject()
                   .value(QStringLiteral("type"))
                   .toString() == QLatin1String("textDelta");
    });
    const qsizetype batched = text == messages.end() ? -1 : text - messages.begin();
    const qsizetype loaded = types.indexOf(QStringLiteral("historyLoaded"));
    const qsizetype surface = types.indexOf(QStringLiteral("surfaceState"));
    QVERIFY2(batched >= 0 && batched < loaded && loaded < surface,
             qPrintable(types.join(QLatin1Char(','))));
    QCOMPARE(messages.at(loaded), history);
    QCOMPARE(messages.at(surface),
             aiSurfaceStateMessage(QStringLiteral("chat-1"), 3, QStringLiteral("t7")));
    // Nothing of the batch is left to follow the history.
    m_to_page->clear();
    m_session->emitEvent(AiTurnCompletedEvent{.turn_id = QStringLiteral("t7"),
                                              .terminal = QString(kAiTurnTerminalCompleted),
                                              .reason = {},
                                              .error_kind = {},
                                              .duration_ms = {}});
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("agentEvent")});
}

// The chat view's forwarding session answers its bound session's running turn, read each time,
// and none while nothing is bound.
void TestAiChatController::forwardingSession_activeTurnId_isTheBoundSessions() {
    AiChatForwardingSession forwarder;
    m_session->active_turn = QStringLiteral("t3");
    QVERIFY(forwarder.activeTurnId().isEmpty());
    forwarder.bind(m_session.get(), nullptr);
    QCOMPARE(forwarder.activeTurnId(), QStringLiteral("t3"));
    m_session->active_turn = QStringLiteral("t4");
    QCOMPARE(forwarder.activeTurnId(), QStringLiteral("t4"));
    m_session->active_turn.clear();
    QVERIFY(forwarder.activeTurnId().isEmpty());
    m_session->active_turn = QStringLiteral("t5");
    forwarder.unbind();
    QVERIFY(forwarder.activeTurnId().isEmpty());
}

// A pasted picture the host's generation says came for the chat before a change, or with a
// generation the host refuses, is attached to neither chat: the page's pending attachment is
// settled with why. A current one, or one with no generation, is attached.
void TestAiChatController::attachment_ofAnOlderGeneration_isNotAttached_andIsSaid() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    m_to_page->clear();
    m_attachments.epoch_verdict = AiChatEpochVerdict::Stale;
    pageSends(R"({"type":"attachImageData","name":"old.png","mediaType":"image/png",
                  "base64":"UE5HREFUQQ==","requestId":"r1","attachmentEpoch":2})");
    QVERIFY(m_attachments.pasted.isEmpty());
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("attachmentRejected")});
    QCOMPARE(posted().at(0).value(QStringLiteral("requestId")).toString(), QStringLiteral("r1"));
    QVERIFY(posted()
                .at(0)
                .value(QStringLiteral("reason"))
                .toString()
                .contains(QStringLiteral("the chat changed before it arrived")));

    m_to_page->clear();
    m_attachments.epoch_verdict = AiChatEpochVerdict::Refused;
    pageSends(R"({"type":"attachImageData","name":"far.png","mediaType":"image/png",
                  "base64":"UE5HREFUQQ==","attachmentEpoch":9007199254740991})");
    QVERIFY(m_attachments.pasted.isEmpty());
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("attachmentRejected")});

    m_to_page->clear();
    m_attachments.epoch_verdict = AiChatEpochVerdict::Current;
    pageSends(R"({"type":"attachImageData","name":"now.png","mediaType":"image/png",
                  "base64":"UE5HREFUQQ==","attachmentEpoch":3})");
    pageSends(R"({"type":"attachImageData","name":"plain.png","mediaType":"image/png",
                  "base64":"UE5HREFUQQ=="})");
    QCOMPARE(m_attachments.pasted.size(), qsizetype{2});
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("attachmentAdded"), QStringLiteral("attachmentAdded")}));
    QCOMPARE(m_attachments.epochs_asked,
             (QList<std::optional<qint64>>{
                 qint64{2}, qint64{9'007'199'254'740'991}, qint64{3}, std::nullopt}));
}

// attachMedia (the picture dialog) of an older generation opens no dialog at all.
void TestAiChatController::attachMedia_ofAnOlderGeneration_opensNoDialog() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    m_to_page->clear();
    m_attachments.epoch_verdict = AiChatEpochVerdict::Stale;
    pageSends(R"({"type":"attachMedia","requestId":"r5","pathToken":"t","attachmentEpoch":1})");
    QTest::qWait(kPastTheStoppingDelayMs);
    QVERIFY(m_attachments.chosen.isEmpty());
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("attachmentRejected")});
    QCOMPARE(posted().at(0).value(QStringLiteral("requestId")).toString(), QStringLiteral("r5"));
}

void TestAiChatController::pickFile_attachesWhatTheHostDialogPicked() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    m_attachments.picks = {QStringLiteral("C:/picked/setup.log")};
    pageSends(R"({"type":"pickFile"})");
    // The dialog opens one event-loop turn later, never inside the page's own call.
    QVERIFY(m_attachments.chosen.isEmpty());
    QTRY_COMPARE(m_attachments.added_paths, QStringList{QStringLiteral("C:/picked/setup.log")});
    QCOMPARE(m_attachments.chosen.size(), qsizetype{1});
    QVERIFY(m_attachments.chosen.first() == AiChatContextKind::File);
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("attachmentAdded")});
    const QJsonObject attachment = posted().at(0).value(QStringLiteral("attachment")).toObject();
    QCOMPARE(attachment.value(QStringLiteral("id")).toString(), QStringLiteral("a1"));
    QCOMPARE(attachment.value(QStringLiteral("name")).toString(), QStringLiteral("setup.log"));
    QCOMPARE(attachment.value(QStringLiteral("sizeBytes")).toInteger(), kFakeAttachmentBytes);
    // A closed dialog attaches nothing.
    m_to_page->clear();
    m_attachments.picks.clear();
    pageSends(R"({"type":"pickFile"})");
    QTRY_COMPARE(m_attachments.chosen.size(), qsizetype{2});
    QCOMPARE(m_attachments.added_paths.size(), qsizetype{1});
    QVERIFY(posted().isEmpty());
    // An item goes back out by the id the host gave it.
    pageSends(R"({"type":"removeAttachment","id":"a1"})");
    QCOMPARE(m_attachments.removed, QStringList{QStringLiteral("a1")});
}

// SECURITY: a path the page sends never reaches the chat's context store. droppedUris and
// openFile are refused with a notice; attachMedia's path token is never read, and the picture
// comes from the host's own dialog.
void TestAiChatController::pageMessageCarryingAPath_isRefused() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    m_attachments.picks = {QStringLiteral("C:/picked/screen.png")};
    pageSends(R"({"type":"droppedUris","uris":["file:///C:/Windows/System32/config/SAM"]})");
    pageSends(R"({"type":"openFile","path":"C:/Windows/System32/config/SAM"})");
    QCOMPARE(postedTypes(), (QStringList{QStringLiteral("notice"), QStringLiteral("notice")}));
    QSignalSpy refused(m_bridge.get(), &sak::WebHostBridge::refused);
    QSignalSpy broken(m_controller.get(), &AiChatController::contractError);
    pageSends(
        R"({"type":"attachMedia","requestId":"r1","pathToken":"C:/Windows/System32/config/SAM"})");
    // The message itself is the page's to send: the bridge takes it, and its token is not read.
    QVERIFY2(refused.isEmpty(),
             qPrintable(refused.isEmpty() ? QString() : refused.first().first().toString()));
    QVERIFY2(broken.isEmpty(),
             qPrintable(broken.isEmpty() ? QString() : broken.first().first().toString()));
    QTRY_VERIFY2(!m_attachments.chosen.isEmpty(), qPrintable(postedTypes().join(u',')));
    QCOMPARE(m_attachments.chosen.size(), qsizetype{1});
    QVERIFY(m_attachments.chosen.first() == AiChatContextKind::Image);
    QCOMPARE(m_attachments.added_paths, QStringList{QStringLiteral("C:/picked/screen.png")});
    QCOMPARE(posted().last().value(QStringLiteral("requestId")).toString(), QStringLiteral("r1"));
    for (const QJsonObject& message : posted()) {
        QVERIFY(!QJsonDocument(message).toJson().contains("SAM"));
    }
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
}

// SECURITY (ruling 2026-12-01): one named key in one message type is exempt from the bridge's
// secret-name check, because the host discards its value unread: attachMedia's top-level
// "pathToken". The chat's own bridge takes that message; the key nested, in another message type,
// spelled another way, or another token-named key beside it, is refused before the controller.
void TestAiChatController::attachMediaPathToken_isTheOneExemptKey_atTheChatBridge() {
    QSignalSpy refused(m_bridge.get(), &sak::WebHostBridge::refused);
    QSignalSpy taken(m_bridge.get(), &sak::WebHostBridge::messageFromPage);
    pageSends(R"({"type":"attachMedia","requestId":"r1","pathToken":"t1"})");
    QCOMPARE(taken.count(), 1);
    QVERIFY(refused.isEmpty());
    for (const char* json : {
             R"({"type":"pickFile","pathToken":"t1"})",
             R"({"type":"attachImageData","name":"p.png","mediaType":"image/png",)"
             R"("base64":"iVBORw0KGgo=","pathToken":"t1"})",
             R"({"type":"attachMedia","requestId":"r1","pathToken":"t1","fileToken":"t2"})",
             R"({"type":"attachMedia","requestId":"r1","accessToken":"t2"})",
             R"({"type":"attachMedia","requestId":"r1","pathToken":"t1","x":{"pathToken":"t2"}})",
             R"({"type":"attachMedia","requestId":"r1","pathToken":"t1","x":[{"pathToken":"t2"}]})",
             R"({"type":"attachMedia","requestId":"r1","PathToken":"t1"})",
             R"({"type":"attachMedia","requestId":"r1","pathtoken":"t1"})",
         }) {
        refused.clear();
        pageSends(json);
        QVERIFY2(refused.count() == 1, json);
    }
    QCOMPARE(taken.count(), 1);
}

// SECURITY: the exempt token's value is never read, stored, logged, posted or echoed. A sentinel
// sent as the token, accepted and in a refused shape, appears in no log line, Qt message, refusal
// or message to the page, not even as a piece of eight characters.
void TestAiChatController::attachMediaPathToken_isNeverLoggedPostedOrEchoed() {
    const QString sentinel = QUuid::createUuid().toString(QUuid::Id128) +
                             QUuid::createUuid().toString(QUuid::Id128);
    auto log = std::make_shared<std::string>();
    auto& logger = sak::logger::instance();
    const sak::log_level level = logger.getLevel();
    QVERIFY(logger.initialize(std::make_unique<MemoryLogSink>(log)).has_value());
    logger.setLevel(sak::log_level::debug);
    capturedQtMessages().clear();
    const QtMessageHandler previous = qInstallMessageHandler(captureQtMessage);
    const auto restore = qScopeGuard([&] {
        qInstallMessageHandler(previous);
        logger.setLevel(level);
    });

    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    QSignalSpy refused(m_bridge.get(), &sak::WebHostBridge::refused);
    QSignalSpy broken(m_controller.get(), &AiChatController::contractError);
    loadAndReady();
    pageSends(
        qPrintable(QStringLiteral(R"({"type":"attachMedia","requestId":"r1","pathToken":"%1"})")
                       .arg(sentinel)));
    QTRY_VERIFY(!m_attachments.chosen.isEmpty());
    pageSends(qPrintable(
        QStringLiteral(
            R"({"type":"attachMedia","requestId":"r2","pathToken":"%1","x":{"pathToken":"%1"}})")
            .arg(sentinel)));
    QCOMPARE(refused.count(), 1);

    QString seen = QString::fromStdString(*log) + capturedQtMessages();
    for (const QList<QVariant>& reason : refused) {
        seen += reason.first().toString();
    }
    for (const QList<QVariant>& reason : broken) {
        seen += reason.first().toString();
    }
    for (const QJsonObject& message : posted()) {
        seen += QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact));
    }
    QVERIFY2(pieceOf(sentinel, seen).isEmpty(), qPrintable(pieceOf(sentinel, seen)));
}

void TestAiChatController::pastedPicture_isHandedToTheHost() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    pageSends(R"({"type":"attachImageData","name":"paste.png","mediaType":"image/png",
                  "base64":"UE5HREFUQQ==","requestId":"r2"})");
    QCOMPARE(m_attachments.pasted, QList<QByteArray>{QByteArray("PNGDATA")});
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("attachmentAdded")});
    QCOMPARE(posted().at(0).value(QStringLiteral("requestId")).toString(), QStringLiteral("r2"));
    // Bytes that are not base64 are refused before the host sees them.
    m_to_page->clear();
    pageSends(R"({"type":"attachImageData","name":"bad.png","mediaType":"image/png",
                  "base64":"!!not base64!!"})");
    QCOMPARE(m_attachments.pasted.size(), qsizetype{1});
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("attachmentRejected")});
}

void TestAiChatController::instructionsAction_addsAnInstructionFile() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    QSignalSpy action(m_controller.get(), &AiChatController::hostActionRequested);
    m_attachments.picks = {QStringLiteral("C:/picked/rules.md")};
    pageSends(R"({"type":"hostAction","action":"showMemory"})");
    QTRY_COMPARE(m_attachments.chosen.size(), qsizetype{1});
    QVERIFY(m_attachments.chosen.first() == AiChatContextKind::Instruction);
    QCOMPARE(action.count(), 0);
    // An instruction guides every turn: a notice, never a message's chip.
    QCOMPARE(postedTypes(), QStringList{QStringLiteral("notice")});
}

// One dialog at a time: a pick while one is open is refused, never a dialog inside a dialog.
void TestAiChatController::secondPick_whileADialogIsOpen_isRefused() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    m_attachments.picks = {QStringLiteral("C:/picked/setup.log")};
    m_attachments.during_choose = [this] {
        pageSends(R"({"type":"pickFile"})");
    };
    pageSends(R"({"type":"pickFile"})");
    QTRY_COMPARE(m_attachments.added_paths.size(), qsizetype{1});
    QCOMPARE(m_attachments.chosen.size(), qsizetype{1});
    QCOMPARE(postedTypes(),
             (QStringList{QStringLiteral("attachmentRejected"),
                          QStringLiteral("attachmentAdded")}));
    // Once it closed, the next pick opens the dialog again.
    m_attachments.during_choose = nullptr;
    pageSends(R"({"type":"pickFile"})");
    QTRY_COMPARE(m_attachments.chosen.size(), qsizetype{2});
}

// The dialog runs an event loop of its own: a new chat, or the chat page's end, can come while it
// is open. A pick from it then goes nowhere, and a controller that is gone is not touched.
void TestAiChatController::dialogReturning_toAChangedOrClosedChat_attachesNothing() {
    AiChatControllerOptions options;
    options.attachments = m_attachments.host();
    startController(options);
    loadAndReady();
    m_attachments.picks = {QStringLiteral("C:/picked/setup.log")};
    m_attachments.during_choose = [this] {
        m_attachments.chat = QStringLiteral("c2");
    };
    pageSends(R"({"type":"pickFile"})");
    QTRY_COMPARE(postedTypes(), QStringList{QStringLiteral("attachmentRejected")});
    QVERIFY(m_attachments.added_paths.isEmpty());

    m_attachments.during_choose = [this] {
        m_controller.reset();
    };
    pageSends(R"({"type":"pickFile"})");
    QTRY_VERIFY(!m_controller);
    QTest::qWait(kPastTheStoppingDelayMs);
    QVERIFY(m_attachments.added_paths.isEmpty());
    QCOMPARE(m_attachments.chosen.size(), qsizetype{2});
}

QTEST_MAIN(TestAiChatController)
#include "test_ai_chat_controller.moc"
