// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The chat view's wire and what it stands on: every message the host builds conforms to the
// vendored host-to-webview schema; the open-question snapshot, built elsewhere, is refused wherever
// the schema refuses it; the host refuses to send a backend other than the model API (D-C26);
// every command the host takes is decoded exactly as the webview-to-host schema allows
// and everything else is refused (fail closed), a backend other than the model API with its own
// reason; the bridge refuses a credential field and an unknown type before the host sees it; the
// theme's every role takes its value from ONE S.A.K. source (D-C23) in a form the bundle accepts;
// and the vendored bundle passes the web host's TRUSTED check while a single changed byte in any
// of its files is refused (D-C30).

#include "sak/ai_chat/ai_chat_bridge.h"
#include "sak/ai_chat/ai_chat_controller.h"
#include "sak/ai_chat/ai_chat_theme.h"
#include "sak/ai_chat/ai_chat_web_view.h"
#include "sak/ai_chat/ai_webview_protocol.h"
#include "sak/web_host_manifest.h"

#include "support/ai_protocol_schema_check.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QtTest/QtTest>

using namespace sak::ai;
using sak::test::aiLoadProtocolSchema;
using sak::test::aiSchemaViolations;
using sak::test::aiUnsupportedSchemaKeywords;

namespace {

QJsonObject parsed(const char* json) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray(json), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        qFatal("test sample is not a JSON object: %s", json);
    }
    return document.object();
}

/// One sample of every command the host takes, its optional fields included.
QList<QJsonObject> handledSamples() {
    return {
        parsed(R"({"type":"ready","attachmentEpoch":3})"),
        parsed(R"({"type":"saveState","state":{"draft":"hi","open":[1,2]}})"),
        parsed(R"({"type":"sendMessage","localId":"l1","text":"Check the disk","attachmentIds":[],
                   "includeEditorContext":false,"secretAccepted":false,
                   "reference":{"intent":"reply","role":"assistant","entryId":"e1","text":"x"}})"),
        parsed(R"({"type":"cancelTurn"})"),
        parsed(R"({"type":"withdrawQueued","localId":"l2","turnId":"t2","userMessageId":"u2"})"),
        parsed(R"({"type":"decideApproval","approvalId":"a1","choiceId":"allow_once",
                   "requirementId":{"approvalId":"a1","sourceIndex":0},"feedback":"ok"})"),
        parsed(R"({"type":"answerQuestion","userInputId":"q1","answers":[
                   {"questionId":"x","selectedLabel":"Yes"},
                   {"questionId":"y","selectedLabels":["A","B"],"freeText":"more"}]})"),
        parsed(R"({"type":"cancelQuestion","userInputId":"q1"})"),
        parsed(R"({"type":"clarifyQuestion","userInputId":"q1","text":"Which disk?"})"),
        parsed(R"({"type":"hostModeSelected","modeId":"assisted"})"),
        parsed(R"({"type":"contextMeterText","text":"12% of context","level":"normal"})"),
        parsed(R"({"type":"inputFocusChanged","focused":true})"),
        parsed(R"({"type":"surfaceFocused"})"),
        parsed(R"({"type":"copyText","text":"Get-Disk"})"),
        parsed(R"({"type":"openExternal","url":"https://learn.microsoft.com/"})"),
        parsed(R"({"type":"clearConversation","attachmentEpoch":4})"),
        parsed(R"({"type":"webviewError","source":"render","message":"boom","stack":"at x"})"),
        parsed(R"({"type":"reportWebviewError","kind":"reactBoundary","source":"render",
                   "code":"E1","frames":[{"path":"main.js","line":1,"column":0}]})"),
        parsed(R"({"type":"answerOpenQuestion","sessionId":"s1","userInputId":"q1","reply":{
                   "answers":[{"questionId":"x","selectedLabel":"Yes"},
                              {"questionId":"y","selectedLabels":["A","B"],"freeText":"more"}]}})"),
        parsed(R"({"type":"dismissOpenQuestion","sessionId":"s1","userInputId":"q1"})"),
        parsed(R"({"type":"jumpToOpenQuestion","sessionId":"s1","direction":"next"})"),
        parsed(R"({"type":"hostAction","action":"openMuseSettings"})"),
        parsed(R"({"type":"openAccounts"})"),
        parsed(R"({"type":"compact"})"),
        parsed(R"({"type":"selectionChanged","selection":{"providerId":"openai","modelId":"gpt-5",
                   "effort":"high","thinking":{"isOn":true,"budget":2048}}})"),
        parsed(R"({"type":"runReport","requestId":"r1","argumentsText":"md"})"),
        parsed(R"({"type":"pickFile"})"),
        parsed(R"({"type":"attachMedia","requestId":"r1","pathToken":"t1","attachmentEpoch":2})"),
        parsed(R"({"type":"attachImageData","name":"paste.png","mediaType":"image/png",
                   "base64":"iVBORw0KGgo=","requestId":"r2","attachmentEpoch":2})"),
        parsed(R"({"type":"removeAttachment","id":"a1"})"),
        parsed(R"({"type":"droppedUris","uris":["file:///C:/notes.txt"]})"),
        parsed(R"({"type":"openFile","path":"C:/notes.txt","startLine":1,"endLine":2})"),
        parsed(R"({"type":"renameSession","name":"Printer spooler"})"),
        parsed(R"({"type":"forkSession","lastTurnId":"t2","attachmentEpoch":3})"),
        parsed(R"({"type":"rewindConversation","sourceSessionId":"s1","itemId":"u2","turnId":"t2",
                   "lastTurnId":"t1","text":"Check the disk","imageCount":1,
                   "attachmentEpoch":4})"),
        parsed(R"({"type":"listSessions"})"),
        parsed(R"({"type":"resumeSession","sessionId":"s2","attachmentEpoch":5})"),
    };
}

/// historyLoaded's sample: a chat's user message and the reply, and one task.
QJsonObject historyLoadedSample() {
    AiTranscriptItem asked;
    asked.item_id = QStringLiteral("u1");
    asked.kind = QString(kAiItemKindUserMessage);
    asked.status = QString(kAiItemStatusCompleted);
    asked.turn_id = QStringLiteral("t1");
    asked.text = QStringLiteral("Check the disk");
    AiTranscriptItem answered = asked;
    answered.item_id = QStringLiteral("a1");
    answered.kind = QString(kAiItemKindAgentMessage);
    answered.text = QStringLiteral("The disk is healthy.");
    return aiHistoryLoadedMessage(QStringLiteral("s2"),
                                  {asked, answered},
                                  {AiTodoItem{.text = QStringLiteral("Check the disk"),
                                              .status = QStringLiteral("completed"),
                                              .active_form = QStringLiteral("Checking the disk")}});
}

/// sessionList's samples: two chats (a named one running with a waiting question, and an
/// unnamed copy), and none.
QList<QJsonObject> sessionListSamples() {
    const QDateTime at = QDateTime::fromString(QStringLiteral("2026-12-01T10:00:00Z"), Qt::ISODate);
    return {
        aiSessionListMessage({AiChatHistoryRow{.session_id = QStringLiteral("s1"),
                                               .title = QStringLiteral("Printer spooler"),
                                               .is_named = true,
                                               .created_at = at,
                                               .updated_at = at.addSecs(60),
                                               .running = true,
                                               .turn_count = 3,
                                               .is_fork = false},
                              AiChatHistoryRow{.session_id = QStringLiteral("s2"),
                                               .title = QStringLiteral("AI Session"),
                                               .is_named = false,
                                               .created_at = at,
                                               .updated_at = at,
                                               .running = false,
                                               .turn_count = 0,
                                               .is_fork = true}},
                             {{QStringLiteral("s1"), 1}, {QStringLiteral("s2"), 0}}),
        aiSessionListMessage({}, {}),
    };
}

/// One open-question card as the host's snapshot carries it, its optional fields included.
QJsonObject openQuestionCard() {
    return parsed(R"({"userInputId":"q1","sessionId":"s1","itemId":"i1","turnId":"t1",
        "questions":[{"id":"disk","header":"Disk","question":"Which disk?",
                      "selection":{"mode":"single","minSelections":1,"maxSelections":1},
                      "options":[{"label":"C:","description":"System"},{"label":"D:"}]}],
        "key":"q1#1","state":"open","askedAt":1764000000000,"deadlineAt":1764000600000,
        "deferredAt":1764000300000,"reminders":2,"backend":"modelApi"})");
}

/// openQuestions: a whole snapshot of session s1 holding @p cards.
QJsonObject openQuestionsMessage(const QJsonArray& cards) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("openQuestions")},
        {QStringLiteral("snapshot"),
         QJsonObject{{QStringLiteral("sessionId"), QStringLiteral("s1")},
                     {QStringLiteral("questions"), cards}}},
    };
}

AiApprovalRequestedEvent approvalEvent() {
    AiApprovalRequestedEvent event;
    event.approval_id = QStringLiteral("a1");
    event.item_id = QStringLiteral("i2");
    event.tool_name = QStringLiteral("run_powershell");
    event.raw_args = QStringLiteral("{\"command\":\"Get-Disk\"}");
    event.requirement_id = {.approval_id = QStringLiteral("a1"), .source_index = 0};
    event.subject.kind = QStringLiteral("command");
    event.subject.command = QStringLiteral("Get-Disk");
    event.available_choices = {{.choice_id = QStringLiteral("allow_once"),
                                .label = QStringLiteral("Allow once"),
                                .decision = QStringLiteral("approved"),
                                .scope = QStringLiteral("once"),
                                .accepts_feedback = {},
                                .rule_preview = {}},
                               {.choice_id = QStringLiteral("abort"),
                                .label = QStringLiteral("Reject"),
                                .decision = QStringLiteral("abort"),
                                .scope = QStringLiteral("once"),
                                .accepts_feedback = true,
                                .rule_preview = {}}};
    event.turn_id = QStringLiteral("t1");
    return event;
}

AiTranscriptItem agentItem(const QString& status) {
    AiTranscriptItem item;
    item.item_id = QStringLiteral("i1");
    item.kind = QString(kAiItemKindAgentMessage);
    item.status = status;
    item.turn_id = QStringLiteral("t1");
    item.text = QStringLiteral("The disk is healthy.");
    return item;
}

/// @p profile with the mark the controller puts in an empty one (aiChatMarkSvg).
AiChatHostProfile withMark(AiChatHostProfile profile, qreal ratio) {
    profile.mark_svg = aiChatMarkSvg(ratio);
    return profile;
}

/// A catalog with every optional part: two providers, a toggle model and a budget model.
AiChatSelectionCatalog fullCatalog() {
    AiChatSelectionCatalog catalog;
    catalog.providers = {
        {.id = QStringLiteral("openai"), .label = QStringLiteral("OpenAI")},
        {.id = QStringLiteral("ollama-local"), .label = QStringLiteral("Ollama"), .is_local = true},
    };
    catalog.models = {
        {
            .provider_id = QStringLiteral("openai"),
            .model_id = QStringLiteral("gpt-5"),
            .label = QStringLiteral("GPT-5"),
            .is_default = true,
            .context_limit = 400'000,
            .efforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")},
            .default_effort = QStringLiteral("medium"),
            .thinking = AiChatThinkingChoice{.kind = AiChatThinkingChoice::Kind::Toggle,
                                             .is_on_by_default = true,
                                             .budgets = {}},
        },
        {
            .provider_id = QStringLiteral("ollama-local"),
            .model_id = QStringLiteral("qwen3:8b"),
            .label = QStringLiteral("Qwen3 8B"),
            .context_limit = {},
            .efforts = {},
            .default_effort = {},
            .thinking = AiChatThinkingChoice{.kind = AiChatThinkingChoice::Kind::Budget,
                                             .budgets = {1024, 4096},
                                             .can_turn_off = true},
        },
    };
    catalog.selection = {.provider_id = QStringLiteral("openai"),
                         .model_id = QStringLiteral("gpt-5"),
                         .effort = QStringLiteral("high"),
                         .thinking_on = true,
                         .thinking_budget = {}};
    return catalog;
}

/// One of each attachment message the host builds: with and without the page's request id.
QList<QJsonObject> attachmentHostSamples() {
    return {
        aiAttachmentAddedMessage(QStringLiteral("a1"),
                                 QStringLiteral("setup.log"),
                                 QStringLiteral("text/plain"),
                                 12,
                                 QStringLiteral("r1")),
        aiAttachmentAddedMessage(QStringLiteral("a2"),
                                 QStringLiteral("screen.png"),
                                 QStringLiteral("image/png"),
                                 0,
                                 QString()),
        aiAttachmentRejectedMessage(
            QStringLiteral("big.iso"), QStringLiteral("It is too large."), QStringLiteral("r2")),
        aiAttachmentRejectedMessage(QString(), QStringLiteral("No chat is open."), QString()),
        aiAttachmentsClearedMessage(),
    };
}

/// One of each message the host builds (the attachment messages from attachmentHostSamples).
QList<QJsonObject> hostSamples() {
    const AiChatControllerOptions options = aiChatDefaultOptions();
    const QJsonObject theme =
        aiChatTheme({.mode = sak::web_host::ThemeMode::Dark,
                     .font_family = QStringLiteral("Segoe UI"),
                     .font_point_size = 9},
                    {.hover = QStringLiteral("#243247"), .selection = QStringLiteral("#1e3a5f")});
    QList<QJsonObject> samples{
        aiRestoreStateMessage(QJsonValue(QJsonValue::Null)),
        aiRestoreStateMessage(QJsonObject{{QStringLiteral("draft"), QStringLiteral("hi")}}),
        aiUiTableMessage(QString(kAiWebviewDefaultLocale), std::nullopt),
        aiUiTableMessage(QStringLiteral("de"),
                         QJsonObject{{QStringLiteral("send"), QStringLiteral("Senden")}}),
        // The mark as the controller sends it: S.A.K.'s app icon, at 100 % and at 150 %.
        aiInitMessage(options.text, withMark(options.profile, 1.0), theme),
        aiInitMessage(options.text, withMark(options.profile, 1.5), theme),
        aiHostThemeMessage(theme),
        aiHostModeChangedMessage(QStringLiteral("assisted")),
        aiAgentEventMessage(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")}),
        aiAgentEventMessage(
            AiItemStartedEvent{.item = agentItem(QString(kAiItemStatusInProgress))}),
        aiAgentEventMessage(AiTextDeltaEvent{.item_id = QStringLiteral("i1"),
                                             .field = QString(kAiDeltaFieldText),
                                             .delta = QStringLiteral("The disk")}),
        aiAgentEventMessage(
            AiItemCompletedEvent{.item = agentItem(QString(kAiItemStatusCompleted))}),
        aiAgentEventMessage(approvalEvent()),
        aiAgentEventMessage(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                                 .terminal = QString(kAiTurnTerminalCompleted),
                                                 .reason = {},
                                                 .error_kind = {},
                                                 .duration_ms = {}}),
        aiTurnAcceptedMessage(QStringLiteral("l1"),
                              QStringLiteral("t1"),
                              QStringLiteral("u1"),
                              QStringLiteral("started")),
        aiTurnAcceptedMessage(QStringLiteral("l1"), QStringLiteral("t1"), std::nullopt, QString()),
        aiSendFailedMessage(QStringLiteral("l1"), QStringLiteral("No AI session is open.")),
        aiQueuedWithdrawnMessage(QStringLiteral("l2")),
        aiWithdrawRefusedMessage(QStringLiteral("l2"), QStringLiteral("It already ran.")),
        aiNoticeMessage(QString(kAiNoticeLevelWarning), QStringLiteral("Careful")),
        aiConversationClearedMessage(),
        aiFocusInputMessage(),
        aiAuthStateMessage(kAiAuthSignedIn, QString()),
        aiAuthStateMessage(kAiAuthSignedOut, QStringLiteral("No provider is set up.")),
        aiReportCommandResultMessage(QStringLiteral("r1"), true),
        // The open chat's id, with a chosen model and with none (modelId is required, "" allowed).
        aiSessionInfoMessage(QStringLiteral("claude-sonnet-4-5"), QStringLiteral("s1")),
        aiSessionInfoMessage(QString(), QStringLiteral("s1")),
        // A rename's taken name: the session's own sessionNamed event, not a host message.
        aiAgentEventMessage(AiSessionNamedEvent{.name = QStringLiteral("Printer spooler")}),
        // A rewind's card text back in the composer, and a chat change's attachment generation.
        aiRestoreDraftMessage(QStringLiteral("Check the disk")),
        aiSurfaceStateMessage(QStringLiteral("s2"), 7),
        aiSurfaceStateMessage(QStringLiteral("s2"), 7, QStringLiteral("t3")),
        // The history palette (H6): an opened chat's conversation and task list, and an empty one.
        historyLoadedSample(),
        aiHistoryLoadedMessage(QStringLiteral("s3"), {}, {}),
        // Built outside this protocol's builders (H5's snapshot); the host checks it field for
        // field: one card, and none.
        openQuestionsMessage(QJsonArray{openQuestionCard()}),
        openQuestionsMessage(QJsonArray{}),
        // The picker's choices: everything offered, and nothing yet (no provider set up).
        aiSelectionCatalogMessage(fullCatalog()),
        aiSelectionCatalogMessage(AiChatSelectionCatalog{}),
    };
    samples.append(attachmentHostSamples());
    samples.append(sessionListSamples());
    return samples;
}

/// The bundle's own check of a role value (its theme module): a color form, a font family with
/// no CSS punctuation, a positive pixel size.
bool bundleAcceptsRole(const QString& role, const QString& value) {
    static const QRegularExpression kColour(
        QStringLiteral(R"(^(?:#[\da-f]+|(?:rgb|rgba|hsl|hsla|hwb|lab|lch|oklab|oklch|color))"
                       R"(\([\da-z\s.,%/+-]+\)|[a-z]+)$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kKeyword(
        QStringLiteral("^(?:inherit|initial|unset|revert|revert-layer|currentcolor)$"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kFontPunctuation(QStringLiteral("[;{}()\\r\\n]"));
    static const QRegularExpression kPixels(QStringLiteral(R"(^\d+(?:\.\d+)?px$)"));
    if (value.isEmpty() || kKeyword.match(value.trimmed()).hasMatch()) {
        return false;
    }
    if (role == QStringLiteral("typography.font-ui")) {
        return !kFontPunctuation.match(value).hasMatch();
    }
    if (role == QStringLiteral("typography.font-size")) {
        return kPixels.match(value).hasMatch() && value.chopped(2).toDouble() > 0;
    }
    return kColour.match(value).hasMatch();
}

QByteArray resourceBytes(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

/// A minimal bridge consumer: what the page would receive.
QStringList postedTypes(const QSignalSpy& spy) {
    QStringList types;
    for (const QList<QVariant>& call : spy) {
        types.append(QJsonDocument::fromJson(call.at(0).toString().toUtf8())
                         .object()
                         .value("type")
                         .toString());
    }
    return types;
}

}  // namespace

class TestAiWebviewProtocol : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void hostTypes_areAllInTheSchema();
    void everyHostMessage_conformsToTheSchema();
    void restoreState_isNullWithoutSavedState();
    void uiTable_englishCarriesNoTable();
    void hostCheck_refusesAnotherBackend();
    void hostCheck_refusesATypeTheHostDoesNotSend();
    void hostCheck_refusesAnOpenQuestionsSnapshotTheSchemaRefuses();
    void hostCheck_refusesASelectionCatalogTheSchemaRefuses();

    void handledTypes_areAllInTheSchema();
    void everyHandledSample_conformsAndDecodes();
    void answerOpenQuestion_bothReplyFormsConformAndDecode();
    void selectionChanged_decodesToItsTypedValues();
    void decode_refusesAnotherBackend();
    void decode_refusesUnhandledAndUnknownTypes();
    void decode_refusesArchiveAndSaveHistory_atTheBridge();
    void decode_refusesWhatTheSchemaRefuses_data();
    void decode_refusesWhatTheSchemaRefuses();
    void decode_refusesAFractionalPastedPictureEpoch();
    void decode_refusesAResumeOfNoChat();

    void bridge_refusesAKeyFieldAndAnUnknownType();
    void bridge_postsOnlyWhatTheProtocolAllows();

    void theme_everyRoleTakesItsOneSource();
    void theme_surfacesAreThePanelSurfaces();
    void theme_everyValueIsOneTheBundleAccepts();
    void theme_everyRoleIsOneTheBundleKnows();

    void bundle_passesTheTrustedCheck();
    void bundle_aChangedByteInAnyFileIsRefused();
    void bundle_carriesNoNoticesFile();

private:
    QJsonObject m_host_schema;
    QJsonObject m_page_schema;
};

void TestAiWebviewProtocol::initTestCase() {
    const auto host = aiLoadProtocolSchema(QStringLiteral("host-to-webview.schema.json"));
    const auto page = aiLoadProtocolSchema(QStringLiteral("webview-to-host.schema.json"));
    QVERIFY2(host.has_value(), qPrintable(host ? QString{} : host.error()));
    QVERIFY2(page.has_value(), qPrintable(page ? QString{} : page.error()));
    m_host_schema = *host;
    m_page_schema = *page;
    QCOMPARE(aiUnsupportedSchemaKeywords(m_host_schema), QStringList());
    QCOMPARE(aiUnsupportedSchemaKeywords(m_page_schema), QStringList());
}

namespace {

/// One refusal row: @p name, the page message @p json, and the words its reason contains.
void addRefusalRow(const char* name, const QString& json, const char* reason) {
    QTest::newRow(name) << json << QString::fromLatin1(reason);
}

/// The refusal rows of the provider and model picker's selectionChanged.
void addSelectionRefusals() {
    addRefusalRow("selection missing",
                  QStringLiteral(R"({"type":"selectionChanged"})"),
                  "selection is required and missing");
    addRefusalRow("selection provider pattern",
                  QStringLiteral(
                      R"({"type":"selectionChanged","selection":{"providerId":"OpenAI"}})"),
                  "selection.providerId does not match its pattern");
    addRefusalRow("selection effort",
                  QStringLiteral(R"({"type":"selectionChanged","selection":{"effort":"extreme"}})"),
                  "selection.effort is not one of its allowed values");
    addRefusalRow("selection extra",
                  QStringLiteral(R"({"type":"selectionChanged",
                                    "selection":{"modelId":"m","temperature":1}})"),
                  "selection.temperature is a field its schema does not define");
    addRefusalRow("selection thinking budget",
                  QStringLiteral(R"({"type":"selectionChanged",
                                    "selection":{"thinking":{"isOn":true,"budget":0}}})"),
                  "selection.thinking.budget is below 1");
    addRefusalRow("selection model too long",
                  QStringLiteral(R"({"type":"selectionChanged","selection":{"modelId":"%1"}})")
                      .arg(QString(201, QLatin1Char('m'))),
                  "selection.modelId is longer than 200 characters");
}

/// The refusal rows of the open-question cards (H5) and of the page's requests of the host.
void addOpenQuestionAndHostRequestRefusals() {
    const auto row = addRefusalRow;
    row("reply with both forms",
        QStringLiteral(R"({"type":"answerOpenQuestion","sessionId":"s","userInputId":"q",
                          "reply":{"answers":[{"questionId":"x"}],"explanation":"y"}})"),
        "reply is not one of its allowed shapes");
    row("reply with neither form",
        QStringLiteral(R"({"type":"answerOpenQuestion","sessionId":"s","userInputId":"q",
                          "reply":{}})"),
        "reply is not one of its allowed shapes");
    row("reply with no answers",
        QStringLiteral(R"({"type":"answerOpenQuestion","sessionId":"s","userInputId":"q",
                          "reply":{"answers":[]}})"),
        "reply is not one of its allowed shapes");
    row("reply with an empty explanation",
        QStringLiteral(R"({"type":"answerOpenQuestion","sessionId":"s","userInputId":"q",
                          "reply":{"explanation":""}})"),
        "reply is not one of its allowed shapes");
    row("open question id too long",
        QStringLiteral(R"({"type":"dismissOpenQuestion","sessionId":"s","userInputId":"%1"})")
            .arg(QString(101, QLatin1Char('q'))),
        "userInputId is longer than 100 characters");
    row("jump direction",
        QStringLiteral(R"({"type":"jumpToOpenQuestion","sessionId":"s","direction":"up"})"),
        "direction is not one of its allowed values");
    row("host action outside its list",
        QStringLiteral(R"({"type":"hostAction","action":"formatDisk"})"),
        "action is not one of its allowed values");
    row("open accounts extra",
        QStringLiteral(R"({"type":"openAccounts","provider":"x"})"),
        "provider is a field its schema does not define");
    row("open external extra",
        QStringLiteral(R"({"type":"openExternal","url":"https://a.b","text":"click"})"),
        "text is a field its schema does not define");
    row("compact extra",
        QStringLiteral(R"({"type":"compact","keepLast":3})"),
        "keepLast is a field its schema does not define");
    row("rename extra",
        QStringLiteral(R"({"type":"renameSession","name":"Printer","sessionId":"s1"})"),
        "sessionId is a field its schema does not define");
    row("rename without a name",
        QStringLiteral(R"({"type":"renameSession"})"),
        "name is required and missing");
    row("fork extra",
        QStringLiteral(R"({"type":"forkSession","sessionId":"s1"})"),
        "sessionId is a field its schema does not define");
    row("rewind without its text",
        QStringLiteral(R"({"type":"rewindConversation","sourceSessionId":"s1","itemId":"u2",
                          "turnId":"t2","imageCount":0})"),
        "text is required and missing");
    row("rewind of no chat",
        QStringLiteral(R"({"type":"rewindConversation","sourceSessionId":"","itemId":"u2",
                          "turnId":"t2","text":"x","imageCount":0})"),
        "sourceSessionId is shorter than 1");
    row("list extra",
        QStringLiteral(R"({"type":"listSessions","includeArchived":true})"),
        "includeArchived is a field its schema does not define");
    // An empty sessionId passes the schema (no minimum length there); the host's decoder refuses
    // it: decode_refusesAResumeOfNoChat.
    row("resume without a chat",
        QStringLiteral(R"({"type":"resumeSession"})"),
        "sessionId is required and missing");
}

QStringList schemaTypes(const QJsonObject& schema) {
    QStringList types;
    for (const QJsonValue& branch : schema.value(QStringLiteral("oneOf")).toArray()) {
        types.append(branch.toObject()
                         .value(QStringLiteral("properties"))
                         .toObject()
                         .value(QStringLiteral("type"))
                         .toObject()
                         .value(QStringLiteral("const"))
                         .toString());
    }
    return types;
}

}  // namespace

void TestAiWebviewProtocol::hostTypes_areAllInTheSchema() {
    const QStringList known = schemaTypes(m_host_schema);
    for (const QString& type : aiHostMessageTypes()) {
        QVERIFY2(known.contains(type), qPrintable(type));
    }
}

void TestAiWebviewProtocol::everyHostMessage_conformsToTheSchema() {
    for (const QJsonObject& message : hostSamples()) {
        const QString type = message.value(QStringLiteral("type")).toString();
        QCOMPARE(aiSchemaViolations(message, m_host_schema), QStringList());
        QVERIFY2(aiCheckHostMessage(message).has_value(), qPrintable(type));
    }
}

void TestAiWebviewProtocol::restoreState_isNullWithoutSavedState() {
    const QJsonObject message = aiRestoreStateMessage(QJsonValue(QJsonValue::Undefined));
    QVERIFY(message.contains(QStringLiteral("state")));
    QVERIFY(message.value(QStringLiteral("state")).isNull());
}

void TestAiWebviewProtocol::uiTable_englishCarriesNoTable() {
    const QJsonObject english = aiUiTableMessage(
        QStringLiteral("en"), QJsonObject{{QStringLiteral("x"), QStringLiteral("y")}});
    QCOMPARE(english,
             (QJsonObject{{QStringLiteral("type"), QStringLiteral("uiTable")},
                          {QStringLiteral("locale"), QStringLiteral("en")}}));
    const QJsonObject german = aiUiTableMessage(
        QStringLiteral("de"), QJsonObject{{QStringLiteral("x"), QStringLiteral("y")}});
    QVERIFY(german.value(QStringLiteral("table")).isObject());
}

void TestAiWebviewProtocol::hostCheck_refusesAnotherBackend() {
    // Top level, nested in an object and nested in an array: each is refused, by its own reason.
    const QList<QJsonObject> foreign = {
        parsed(R"({"type":"notice","level":"info","text":"x","backend":"museCode"})"),
        parsed(R"({"type":"authState","status":"signedIn","backend":"museCode"})"),
        parsed(R"({"type":"init","hostProfile":{"brand":{"sourceBackend":"cli"}}})"),
        parsed(R"({"type":"agentEvent","event":{"rows":[{"backend":"museCode"}]}})"),
    };
    for (const QJsonObject& message : foreign) {
        const auto checked = aiCheckHostMessage(message);
        QVERIFY(!checked.has_value());
        QVERIFY2(checked.error().contains(
                     QStringLiteral("refuses to send the chat page the backend")),
                 qPrintable(checked.error()));
    }
    QVERIFY(aiCheckHostMessage(
                parsed(R"({"type":"notice","level":"info","text":"x","backend":"modelApi"})"))
                .has_value());
}

void TestAiWebviewProtocol::hostCheck_refusesATypeTheHostDoesNotSend() {
    const auto checked =
        aiCheckHostMessage(parsed(R"({"type":"usageReport","backend":"modelApi"})"));
    QVERIFY(!checked.has_value());
    QVERIFY(
        checked.error().contains(QStringLiteral("does not send the message type 'usageReport'")));
}

void TestAiWebviewProtocol::hostCheck_refusesAnOpenQuestionsSnapshotTheSchemaRefuses() {
    struct Case {
        const char* name{nullptr};
        QJsonObject message;
        const char* reason{nullptr};
    };
    const auto with_card = [](const char* field, const QJsonValue& value) {
        QJsonObject card = openQuestionCard();
        if (value.isUndefined()) {
            card.remove(QLatin1String(field));
        } else {
            card.insert(QLatin1String(field), value);
        }
        return openQuestionsMessage(QJsonArray{card});
    };
    QJsonObject no_session = openQuestionsMessage(QJsonArray{});
    no_session.insert(QStringLiteral("snapshot"),
                      QJsonObject{{QStringLiteral("questions"), QJsonArray{}}});
    const QList<Case> cases = {
        {"reminders above 2", with_card("reminders", 3), "reminders is above 2"},
        {"unknown state",
         with_card("state", QStringLiteral("pending")),
         "state is not one of its allowed values"},
        {"missing key", with_card("key", QJsonValue::Undefined), "key is required and missing"},
        {"extra field",
         with_card("note", QStringLiteral("x")),
         "note is a field its schema does not define"},
        {"no questions", with_card("questions", QJsonArray{}), "questions has fewer than 1 items"},
        {"id too long",
         with_card("itemId", QString(101, QLatin1Char('x'))),
         "itemId is longer than 100 characters"},
        {"negative time", with_card("askedAt", -1), "askedAt is below 0"},
        {"time not an integer", with_card("deadlineAt", 1.5), "deadlineAt is not an integer"},
        {"another backend",
         with_card("backend", QStringLiteral("cli")),
         "refuses to send the chat page the backend"},
        {"snapshot without a session", no_session, "snapshot.sessionId is required and missing"},
    };
    for (const Case& refused : cases) {
        QVERIFY2(!aiSchemaViolations(refused.message, m_host_schema).isEmpty(), refused.name);
        const auto checked = aiCheckHostMessage(refused.message);
        QVERIFY2(!checked.has_value(), refused.name);
        QVERIFY2(checked.error().contains(QLatin1String(refused.reason)),
                 qPrintable(checked.error()));
    }
}

void TestAiWebviewProtocol::hostCheck_refusesASelectionCatalogTheSchemaRefuses() {
    struct Case {
        const char* name{nullptr};
        AiChatSelectionCatalog catalog;
        const char* reason{nullptr};
    };
    QList<Case> cases;
    AiChatSelectionCatalog bad = fullCatalog();
    bad.providers[0].id = QStringLiteral("Open AI");
    cases.append({"provider id", bad, "providers[0].id does not match its pattern"});
    bad = fullCatalog();
    bad.models[0].label = QString(81, QLatin1Char('x'));
    cases.append({"long label", bad, "models[0].label is longer than 80 characters"});
    bad = fullCatalog();
    bad.models[0].efforts = {QStringLiteral("extreme")};
    cases.append({"effort word", bad, "models[0].efforts[0] is not one of its allowed values"});
    bad = fullCatalog();
    bad.models[1].thinking->budgets.clear();
    cases.append({"no budgets", bad, "models[1].thinking is not one of its allowed shapes"});
    bad = fullCatalog();
    bad.models[1].thinking->budgets = {0};
    cases.append({"zero budget", bad, "models[1].thinking is not one of its allowed shapes"});
    bad = fullCatalog();
    bad.models[0].model_id.clear();
    cases.append({"empty model id", bad, "models[0].modelId is shorter than 1"});
    bad = fullCatalog();
    bad.selection.effort = QStringLiteral("turbo");
    cases.append({"selection effort", bad, "selection.effort is not one of its allowed values"});
    for (const Case& refused : cases) {
        const QJsonObject message = aiSelectionCatalogMessage(refused.catalog);
        QVERIFY2(!aiSchemaViolations(message, m_host_schema).isEmpty(), refused.name);
        const auto checked = aiCheckHostMessage(message);
        QVERIFY2(!checked.has_value(), refused.name);
        QVERIFY2(checked.error().contains(QLatin1String(refused.reason)),
                 qPrintable(checked.error()));
    }
}

void TestAiWebviewProtocol::handledTypes_areAllInTheSchema() {
    const QStringList known = schemaTypes(m_page_schema);
    for (const QString& type : aiHandledPageMessageTypes()) {
        QVERIFY2(known.contains(type), qPrintable(type));
    }
}

void TestAiWebviewProtocol::everyHandledSample_conformsAndDecodes() {
    QStringList seen;
    for (const QJsonObject& message : handledSamples()) {
        const QString type = message.value(QStringLiteral("type")).toString();
        QCOMPARE(aiSchemaViolations(message, m_page_schema), QStringList());
        const auto decoded = aiDecodePageMessage(message);
        QVERIFY2(decoded.has_value(), qPrintable(decoded ? QString{} : decoded.error()));
        QCOMPARE(decoded->message, message);
        QCOMPARE(aiHandledPageMessageTypes().at(static_cast<qsizetype>(decoded->kind)), type);
        seen.append(type);
    }
    QCOMPARE(seen, aiHandledPageMessageTypes());
}

void TestAiWebviewProtocol::answerOpenQuestion_bothReplyFormsConformAndDecode() {
    // The reply is the answers, or an explanation in their place.
    for (const char* json : {
             R"({"type":"answerOpenQuestion","sessionId":"s1","userInputId":"q1",
                 "reply":{"answers":[{"questionId":"x","freeText":"the second one"}]}})",
             R"({"type":"answerOpenQuestion","sessionId":"s1","userInputId":"q1",
                 "reply":{"explanation":"Neither disk is the one."}})",
         }) {
        const QJsonObject message = parsed(json);
        QCOMPARE(aiSchemaViolations(message, m_page_schema), QStringList());
        const auto decoded = aiDecodePageMessage(message);
        QVERIFY2(decoded.has_value(), qPrintable(decoded ? QString{} : decoded.error()));
        QCOMPARE(decoded->kind, AiPageCommandKind::AnswerOpenQuestion);
        QCOMPARE(decoded->message, message);
    }
}

void TestAiWebviewProtocol::selectionChanged_decodesToItsTypedValues() {
    const auto full = aiDecodePageMessage(parsed(
        R"({"type":"selectionChanged","selection":{"providerId":"openai","modelId":"gpt-5",
            "effort":"high","thinking":{"isOn":true,"budget":2048}}})"));
    QVERIFY2(full.has_value(), qPrintable(full ? QString{} : full.error()));
    QCOMPARE(full->kind, AiPageCommandKind::SelectionChanged);
    const AiChatSelection selection =
        aiSelectionFromJson(full->message.value(QStringLiteral("selection")).toObject());
    QCOMPARE(selection,
             (AiChatSelection{.provider_id = QStringLiteral("openai"),
                              .model_id = QStringLiteral("gpt-5"),
                              .effort = QStringLiteral("high"),
                              .thinking_on = true,
                              .thinking_budget = 2048}));
    // Every part is optional: an empty selection carries nothing.
    QCOMPARE(aiSelectionFromJson(QJsonObject{}), AiChatSelection{});
    // What the host builds reads back the same.
    const AiChatSelectionCatalog catalog = fullCatalog();
    QCOMPARE(aiSelectionFromJson(
                 aiSelectionCatalogMessage(catalog).value(QStringLiteral("selection")).toObject()),
             catalog.selection);
}

void TestAiWebviewProtocol::decode_refusesAnotherBackend() {
    const QList<QJsonObject> foreign = {
        parsed(R"({"type":"activateBoardSession","sessionId":"s1","backend":"museCode"})"),
        parsed(R"({"type":"saveState","state":{"session":{"backend":"cli"}}})"),
        parsed(R"({"type":"saveState","state":[{"sourceBackend":"cli"}]})"),
    };
    for (const QJsonObject& message : foreign) {
        const auto decoded = aiDecodePageMessage(message);
        QVERIFY(!decoded.has_value());
        QVERIFY2(decoded.error().contains(QStringLiteral("S.A.K. offers only the model API")),
                 qPrintable(decoded.error()));
    }
    QVERIFY(aiDecodePageMessage(parsed(R"({"type":"saveState","state":{"backend":"modelApi"}})"))
                .has_value());
}

void TestAiWebviewProtocol::decode_refusesUnhandledAndUnknownTypes() {
    for (const char* json : {R"({"type":"gitAction","action":"push"})",
                             R"({"type":"runUserShell","command":"format c:"})",
                             R"({"type":"signIn","method":"browser"})",
                             R"({"type":"noSuchMessage"})",
                             R"({"kind":"ready"})"}) {
        const auto decoded = aiDecodePageMessage(parsed(json));
        QVERIFY2(!decoded.has_value(), json);
        QVERIFY2(decoded.error().contains(QStringLiteral("which S.A.K.'s chat does not take")),
                 qPrintable(decoded.error()));
    }
}

// Defense in depth behind the hide words archiveSession and saveHistory (0.18.2-sak.4): if
// anything sends an archive or a history Save anyway, the host takes neither, and the chat's
// bridge refuses it before any handler sees it.
void TestAiWebviewProtocol::decode_refusesArchiveAndSaveHistory_atTheBridge() {
    for (
        const char* json :
        {R"({"type":"setSessionArchived","sessionId":"chat-a","isArchived":true})",
         R"({"type":"sharingAction","id":"s1","action":"saveHistory","payload":{"sessionId":"chat-a"}})"}) {
        const auto decoded = aiDecodePageMessage(parsed(json));
        QVERIFY2(!decoded.has_value(), json);
        QVERIFY2(decoded.error().contains(QStringLiteral("which S.A.K.'s chat does not take")),
                 qPrintable(decoded.error()));
        AiChatBridge bridge;
        QSignalSpy refused(&bridge, &sak::WebHostBridge::refused);
        QSignalSpy taken(&bridge, &sak::WebHostBridge::messageFromPage);
        bridge.receive(QString::fromUtf8(json));
        QCOMPARE(refused.count(), 1);
        QCOMPARE(taken.count(), 0);
    }
}

void TestAiWebviewProtocol::decode_refusesWhatTheSchemaRefuses_data() {
    QTest::addColumn<QString>("json");
    QTest::addColumn<QString>("reason");
    const auto row = [](const char* name, const QString& json, const char* reason) {
        QTest::newRow(name) << json << QString::fromLatin1(reason);
    };
    row("extra field",
        QStringLiteral(R"({"type":"cancelTurn","force":true})"),
        "force is a field its schema does not define");
    row("missing field",
        QStringLiteral(R"({"type":"sendMessage","localId":"l","text":"t"})"),
        "attachmentIds is required and missing");
    // An attachment epoch is a counter: a whole number in both attachment messages.
    row("attachMedia fractional epoch",
        QStringLiteral(R"({"type":"attachMedia","requestId":"r1","pathToken":"t1",
                          "attachmentEpoch":1.5})"),
        "attachmentEpoch is not an integer");
    // H6 Report export: the page never names where a report goes.
    row("report path",
        QStringLiteral(R"({"type":"runReport","requestId":"r","argumentsText":"",
                          "path":"C:/Users/Public/r.html"})"),
        "path is a field its schema does not define");
    row("wrong type",
        QStringLiteral(R"({"type":"inputFocusChanged","focused":"yes"})"),
        "focused is not a boolean");
    row("too long",
        QStringLiteral(R"({"type":"contextMeterText","text":"%1","level":"normal"})")
            .arg(QString(241, QLatin1Char('x'))),
        "text is longer than 240 characters");
    row("bad enum",
        QStringLiteral(R"({"type":"contextMeterText","text":"x","level":"huge"})"),
        "level is not one of its allowed values");
    row("empty id",
        QStringLiteral(R"({"type":"withdrawQueued","localId":"","turnId":"t"})"),
        "localId is shorter than 1");
    row("nested extra",
        QStringLiteral(R"({"type":"decideApproval","approvalId":"a","choiceId":"c",
                          "requirementId":{"approvalId":"a","sourceIndex":0,"x":1}})"),
        "requirementId.x is a field its schema does not define");
    row("nested missing",
        QStringLiteral(R"({"type":"answerQuestion","userInputId":"q","answers":[{}]})"),
        "answers[0].questionId is required and missing");
    row("array item type",
        QStringLiteral(R"({"type":"sendMessage","localId":"l","text":"t","attachmentIds":[1]})"),
        "attachmentIds[0] is not a string item");
    row("integer",
        QStringLiteral(R"({"type":"reportWebviewError","kind":"reactBoundary","source":"render",
                          "code":"E","frames":[{"path":"a","line":0,"column":0}]})"),
        "frames[0].line is below 1");
    addOpenQuestionAndHostRequestRefusals();
    addSelectionRefusals();
}

void TestAiWebviewProtocol::decode_refusesWhatTheSchemaRefuses() {
    QFETCH(QString, json);
    QFETCH(QString, reason);
    const QJsonObject message = QJsonDocument::fromJson(json.toUtf8()).object();
    QVERIFY2(!aiSchemaViolations(message, m_page_schema).isEmpty(),
             "the schema accepts the sample");
    const auto decoded = aiDecodePageMessage(message);
    QVERIFY(!decoded.has_value());
    QVERIFY2(decoded.error().contains(reason), qPrintable(decoded.error()));
}

// The schema gives attachImageData's attachmentEpoch only "number"; the host holds it to a whole
// number, as attachMedia's (a counter), so it refuses what the schema would let through.
void TestAiWebviewProtocol::decode_refusesAFractionalPastedPictureEpoch() {
    const QJsonObject whole = parsed(R"({"type":"attachImageData","name":"paste.png",
        "mediaType":"image/png","base64":"iVBORw0KGgo=","attachmentEpoch":2})");
    QVERIFY(aiDecodePageMessage(whole).has_value());
    const QJsonObject fractional = parsed(R"({"type":"attachImageData","name":"paste.png",
        "mediaType":"image/png","base64":"iVBORw0KGgo=","attachmentEpoch":1.5})");
    QVERIFY2(aiSchemaViolations(fractional, m_page_schema).isEmpty(),
             "the schema refuses a fractional epoch itself");
    const auto decoded = aiDecodePageMessage(fractional);
    QVERIFY(!decoded.has_value());
    QVERIFY2(decoded.error().contains(QStringLiteral("attachmentEpoch is not an integer")),
             qPrintable(decoded.error()));
    // The same counter on a chat change (H6): forkSession's and rewindConversation's.
    for (const char* json :
         {R"({"type":"forkSession","attachmentEpoch":1.5})",
          R"({"type":"rewindConversation","sourceSessionId":"s1","itemId":"u2","turnId":"t2",
              "text":"x","imageCount":0,"attachmentEpoch":1.5})",
          R"({"type":"resumeSession","sessionId":"s2","attachmentEpoch":1.5})"}) {
        const QJsonObject change = parsed(json);
        QVERIFY2(aiSchemaViolations(change, m_page_schema).isEmpty(), json);
        const auto refused = aiDecodePageMessage(change);
        QVERIFY2(!refused.has_value(), json);
        QVERIFY2(refused.error().contains(QStringLiteral("attachmentEpoch is not an integer")),
                 qPrintable(refused.error()));
    }
}

// The schema gives resumeSession's sessionId no minimum length (rewindConversation's
// sourceSessionId has one); the host holds it to one as well, so a resume that names no chat is
// refused at decoding and never reaches the host's resume.
void TestAiWebviewProtocol::decode_refusesAResumeOfNoChat() {
    const QJsonObject named = parsed(R"({"type":"resumeSession","sessionId":"s2"})");
    QVERIFY(aiDecodePageMessage(named).has_value());
    const QJsonObject empty = parsed(R"({"type":"resumeSession","sessionId":""})");
    QVERIFY2(aiSchemaViolations(empty, m_page_schema).isEmpty(),
             "the schema refuses an empty sessionId itself");
    const auto decoded = aiDecodePageMessage(empty);
    QVERIFY(!decoded.has_value());
    QVERIFY2(decoded.error().contains(QStringLiteral("sessionId is shorter than 1")),
             qPrintable(decoded.error()));
}

void TestAiWebviewProtocol::bridge_refusesAKeyFieldAndAnUnknownType() {
    AiChatBridge bridge;
    QSignalSpy from_page(&bridge, &sak::WebHostBridge::messageFromPage);
    QSignalSpy refused(&bridge, &sak::WebHostBridge::refused);
    bridge.receive(QStringLiteral(R"({"type":"saveState","state":{"apiKey":"abc"}})"));
    bridge.receive(QStringLiteral(R"({"type":"gitAction","action":"push"})"));
    bridge.receive(QStringLiteral(R"({"type":"ready"})"));
    QCOMPARE(refused.count(), 2);
    QCOMPARE(from_page.count(), 1);
    QCOMPARE(from_page.at(0).at(0).toJsonObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("ready"));
}

void TestAiWebviewProtocol::bridge_postsOnlyWhatTheProtocolAllows() {
    AiChatBridge bridge;
    QSignalSpy to_page(&bridge, &sak::WebHostBridge::hostMessage);
    QSignalSpy refused(&bridge, &sak::WebHostBridge::refused);
    QVERIFY(bridge.post(aiFocusInputMessage()));
    QVERIFY(!bridge.post(parsed(R"({"type":"notice","level":"info","text":"x","backend":"cli"})")));
    QVERIFY(!bridge.post(parsed(R"({"type":"usageReport","backend":"modelApi"})")));
    QCOMPARE(postedTypes(to_page), QStringList{QStringLiteral("focusInput")});
    QCOMPARE(refused.count(), 2);
}

void TestAiWebviewProtocol::theme_everyRoleTakesItsOneSource() {
    for (const auto mode : {sak::web_host::ThemeMode::Light, sak::web_host::ThemeMode::Dark}) {
        const sak::web_host::ThemeInputs inputs{.mode = mode,
                                                .font_family = QStringLiteral("Segoe UI"),
                                                .font_point_size = 9};
        const AiChatStateColours states{.hover = QStringLiteral("#010203"),
                                        .selection = QStringLiteral("#040506")};
        QHash<QString, QString> variables;
        for (const auto& variable : sak::web_host::themeVariables(inputs)) {
            variables.insert(variable.name, variable.value);
        }
        const QJsonObject theme = aiChatTheme(inputs, states);
        QCOMPARE(theme.value(QStringLiteral("mode")).toString(),
                 mode == sak::web_host::ThemeMode::Dark ? QStringLiteral("dark")
                                                        : QStringLiteral("light"));
        const QJsonObject roles = theme.value(QStringLiteral("roles")).toObject();
        QCOMPARE(roles.size(), static_cast<qsizetype>(aiChatThemeRoles().size()));
        for (const AiChatThemeRole& role : aiChatThemeRoles()) {
            const QString value = roles.value(QString(role.role)).toString();
            QString expected;
            switch (role.source) {
            case AiChatThemeSource::Variable:
                QVERIFY2(variables.contains(QString(role.variable)), role.variable.data());
                expected = variables.value(QString(role.variable));
                break;
            case AiChatThemeSource::Hover:
                expected = states.hover;
                break;
            case AiChatThemeSource::Selection:
                expected = states.selection;
                break;
            case AiChatThemeSource::FontPixels:
                expected = QStringLiteral("12.00px");
                break;
            }
            QCOMPARE(value, expected);
        }
    }
}

void TestAiWebviewProtocol::theme_surfacesAreThePanelSurfaces() {
    for (const auto mode : {sak::web_host::ThemeMode::Light, sak::web_host::ThemeMode::Dark}) {
        const QJsonObject roles =
            aiChatTheme(
                {.mode = mode, .font_family = QStringLiteral("Segoe UI"), .font_point_size = 9},
                {.hover = QStringLiteral("#010203"), .selection = QStringLiteral("#040506")})
                .value(QStringLiteral("roles"))
                .toObject();
        // The chat's background is the panel's window color: no seam at the web area's edge.
        QCOMPARE(roles.value(QStringLiteral("colour.surface")).toString(),
                 sak::web_host::windowColor(mode));
        QVERIFY(!roles.value(QStringLiteral("colour.raised")).toString().isEmpty());
        QVERIFY(!roles.value(QStringLiteral("colour.input-surface")).toString().isEmpty());
        QCOMPARE(roles.value(QStringLiteral("colour.hover")).toString(), QStringLiteral("#010203"));
        QCOMPARE(roles.value(QStringLiteral("colour.selection")).toString(),
                 QStringLiteral("#040506"));
    }
}

void TestAiWebviewProtocol::theme_everyValueIsOneTheBundleAccepts() {
    const QJsonObject theme = aiChatCurrentTheme();
    const QJsonObject roles = theme.value(QStringLiteral("roles")).toObject();
    for (auto it = roles.begin(); it != roles.end(); ++it) {
        QVERIFY2(bundleAcceptsRole(it.key(), it.value().toString()),
                 qPrintable(it.key() + QStringLiteral(" = ") + it.value().toString()));
    }
}

void TestAiWebviewProtocol::theme_everyRoleIsOneTheBundleKnows() {
    const QByteArray script = resourceBytes(QStringLiteral(":/web/chat/main.js"));
    QVERIFY(!script.isEmpty());
    for (const AiChatThemeRole& role : aiChatThemeRoles()) {
        const QByteArray quoted = '"' + QByteArray(role.role.data(), role.role.size()) +
                                  "\":{variable:";
        QVERIFY2(script.contains(quoted), role.role.data());
    }
}

void TestAiWebviewProtocol::bundle_passesTheTrustedCheck() {
    const auto checked = sak::web_host::checkTrustedBundle(aiChatBundle());
    QVERIFY2(checked.has_value(), qPrintable(checked ? QString{} : checked.error()));
}

void TestAiWebviewProtocol::bundle_aChangedByteInAnyFileIsRefused() {
    const sak::WebHostBundle bundle = aiChatBundle();
    const QByteArray manifest_bytes = resourceBytes(QStringLiteral(":/web/chat/manifest.json"));
    const auto manifest = sak::web_host::parseBundleManifest(manifest_bytes, bundle);
    QVERIFY2(manifest.has_value(), qPrintable(manifest ? QString{} : manifest.error()));
    QVERIFY(manifest->files.size() > 1);
    for (const sak::web_host::BundleFile& file : manifest->files) {
        const QByteArray bytes = resourceBytes(QStringLiteral(":/web/chat/") + file.path);
        QVERIFY2(!bytes.isEmpty(), qPrintable(file.path));
        QVERIFY2(sak::web_host::checkBundleFile(*manifest, file.path, bytes).has_value(),
                 qPrintable(file.path));
        QByteArray changed = bytes;
        const qsizetype middle = changed.size() / 2;
        changed[middle] = static_cast<char>(changed.at(middle) ^ 0x01);
        QVERIFY2(!sak::web_host::checkBundleFile(*manifest, file.path, changed).has_value(),
                 qPrintable(file.path));
    }
}

void TestAiWebviewProtocol::bundle_carriesNoNoticesFile() {
    // The license texts are in THIRD_PARTY_LICENSES.md, never a file a page could request.
    QVERIFY(!QFile::exists(QStringLiteral(":/web/chat/THIRD_PARTY_NOTICES.txt")));
    const auto manifest = sak::web_host::parseBundleManifest(
        resourceBytes(QStringLiteral(":/web/chat/manifest.json")), aiChatBundle());
    QVERIFY(manifest.has_value());
    for (const sak::web_host::BundleFile& file : manifest->files) {
        QVERIFY2(!file.path.endsWith(QStringLiteral(".txt")), qPrintable(file.path));
    }
    const auto notices = sak::web_host::checkBundleFile(*manifest,
                                                        QStringLiteral("THIRD_PARTY_NOTICES.txt"),
                                                        QByteArray("notices"));
    QVERIFY(!notices.has_value());
}

QTEST_MAIN(TestAiWebviewProtocol)
#include "test_ai_webview_protocol.moc"
