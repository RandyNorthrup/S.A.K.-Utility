// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The chat view's life around a FAKE web view (the real one is a page suite's,
// test_ai_chat_pages): nothing of the web host until the view is first shown (D-C31); the busy
// placeholder paints first and the web view is made after it; a web host that cannot load shows
// its plain reason with Details and no Retry; the page's first state goes on the bridge's
// hostReady (again on a reload's), never on loadFinished alone; a page ready in time is uncovered;
// a page the host never hears say hello, a page not ready in time, a page that does not load, a
// refused bundle and a broken handshake each end in one plain error with Retry, which makes a new
// web view; the load deadline covers Chromium starting and the bundle loading, and the ready
// deadline counts only from the end of the load (or the page's hello), so a slow load is never
// read as a page not ready, and neither deadline outlives the attempt it bounds; the latest
// open-question snapshot that passes its check is kept for a Retry's new controller, and so are
// the access mode the host settled and the model picker's catalog, while a new chat leaves a
// later controller nothing of the old conversation; the page's mode and model picks reach the
// view's own signals. Also the
// native confirm presenter (D-C27): one window-modal dialog per question, a
// button per choice and none the default, the press answers once, closing answers abort, a
// withdrawn question answers nothing, and wired to AiApprovalService it is the only channel that
// settles a high-stakes question. And the GPU setting (D-C29): the app folder's setting, with the
// driver-cache note. And the chat settings dialog: it shows both stored settings, OK writes each
// once with what it shows, Cancel writes nothing, the question wait is never or 10..3600 seconds,
// and every control has an accessible name.

#include "sak/accessibility_audit.h"
#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/agent/ai_question_registry.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/ai_harness_constants.h"
#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai_chat/ai_chat_bridge.h"
#include "sak/ai_chat/ai_chat_gpu_setting.h"
#include "sak/ai_chat/ai_chat_settings_dialog.h"
#include "sak/ai_chat/ai_chat_web_view.h"
#include "sak/ai_chat/ai_native_confirm_dialog.h"
#include "sak/busy_feedback.h"
#include "sak/config_manager.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"
#include "sak/web_host_policy.h"
#include "sak/windows11_theme.h"

#include "support/ai_fake_chat_web_view.h"
#include "support/ai_scripted_question_clock.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QLabel>
#include <QLayout>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTabWidget>
#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;
using sak::test::bringChatPageReady;
using sak::test::fakeChatViewDeps;
using sak::test::FakeChatViewLog;
using sak::test::postedChatMessages;

namespace {

/// Short deadlines for the deadline tests: the ready one, and a load one long enough that a loaded
/// test machine does not reach it while a test waits past the ready one.
constexpr int kShortReadyMs = 100;
constexpr int kShortLoadMs = 2000;
/// A wait longer than kShortReadyMs and well inside kShortLoadMs.
constexpr int kPastTheReadyDeadlineMs = 300;
/// What a test waits past both short deadlines to see that neither fires.
constexpr int kPastBothDeadlinesMs = kShortLoadMs + kShortReadyMs + 300;
/// Qt's coarse timers may fire up to 5 % early; the least time a deadline can take, in percent.
constexpr int kCoarseTimerFloorPercent = 90;

QPushButton* buttonNamed(const QWidget& parent, const QString& text) {
    for (QPushButton* button : parent.findChildren<QPushButton*>()) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

AiNativeConfirmRequest highStakesRequest(const QString& approval_id) {
    AiNativeConfirmRequest request;
    request.approval_id = approval_id;
    request.kind = AiNativeConfirmKind::ToolCall;
    request.tool_name = QStringLiteral("run_powershell");
    request.subject.kind = QStringLiteral("command");
    request.subject.command = QStringLiteral("Clear-Disk -Number 1");
    request.text = QStringLiteral("This erases every partition on disk 1.");
    request.catastrophic = true;
    request.choices = {{.choice_id = QString(kAiApprovalChoiceAllowOnce),
                        .label = QStringLiteral("Run it"),
                        .decision = QString(kAiApprovalDecisionApproved),
                        .scope = QString(kAiApprovalScopeOnce),
                        .accepts_feedback = {},
                        .rule_preview = {}},
                       {.choice_id = QString(kAiApprovalChoiceAbort),
                        .label = QStringLiteral("Do not run it"),
                        .decision = QString(kAiApprovalDecisionAbort),
                        .scope = QString(kAiApprovalScopeOnce),
                        .accepts_feedback = {},
                        .rule_preview = {}}};
    return request;
}

/// An open-question snapshot with @p reminders on its one card (the schema allows two at most).
QJsonObject openQuestionsMessage(int reminders) {
    const QString json =
        QStringLiteral(R"({"type":"openQuestions","snapshot":{"sessionId":"s1","questions":[
            {"userInputId":"q1","sessionId":"s1","itemId":"i1","turnId":"t1",
             "questions":[{"id":"disk","header":"Disk","question":"Which disk?",
                           "selection":{"mode":"single"},"options":[{"label":"C:"}]}],
             "key":"q1#1","state":"open","askedAt":1000,"reminders":%1,
             "backend":"modelApi"}]}})")
            .arg(reminders);
    return QJsonDocument::fromJson(json.toUtf8()).object();
}

/// The model picker's catalog: one provider, two models, @p chosen the model that holds.
AiChatSelectionCatalog pickerCatalog(const char* chosen) {
    AiChatSelectionCatalog catalog;
    catalog.providers = {{.id = QStringLiteral("openai"), .label = QStringLiteral("OpenAI")}};
    catalog.models = {
        {.provider_id = QStringLiteral("openai"),
         .model_id = QStringLiteral("gpt-5"),
         .label = QStringLiteral("GPT-5"),
         .context_limit = {},
         .efforts = {},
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

/// The posted messages of @p type.
QList<QJsonObject> ofType(const QList<QJsonObject>& messages, const char* type) {
    QList<QJsonObject> found;
    for (const QJsonObject& message : messages) {
        if (message.value(QStringLiteral("type")).toString() == QLatin1String(type)) {
            found.append(message);
        }
    }
    return found;
}

/// Ends the current attempt the way a broken handshake does (the page says ready twice): the view
/// fails and has no controller until Retry.
void failTheAttempt(const AiChatWebView& view, FakeChatViewLog& log) {
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    QCOMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QVERIFY(view.controller() == nullptr);
}

}  // namespace

class TestAiChatWebView : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void view_staysIdleUntilShown();
    void view_placeholderPaintsFirst_thenTheWebViewIsMade();
    void view_placeholderHidesThePageUnderIt_onAnInnerTabPage();
    void view_unavailable_showsTheReasonAndDetails_noRetry();
    void view_readyPage_isUncovered();
    void view_reload_sendsTheStateAgain();
    void view_notReadyInTime_failsWithRetry_andRetryMakesANewView();
    void view_readyDeadline_countsFromTheLoad();
    void view_readyDeadline_startsAtTheHello_whenItComesFirst();
    void view_notLoadedInTime_failsWithTheLoadMessage();
    void view_slowLoad_withinTheLoadDeadline_isNotAFailure();
    void view_deadlines_stopAtReady_andAfterARetry();
    void view_pageThatDoesNotLoad_fails();
    void view_refusedBundle_fails();
    void view_brokenHandshake_fails();
    void view_laterLoadEnding_isIgnoredOnceTheHandshakeBegan();
    void view_themeChange_reachesThePage();
    void view_contextMeter_goesToTheStatusBar();
    void view_openQuestions_keepsTheLatestGood_forARetrysController();
    void view_forwardsTheModeAndModelPicks();
    void view_forwardsTheExactHref_andNotAsALinkClick();
    void view_retry_startsOnTheSettledMode_withTheKeptCatalog();
    void view_conversationCleared_reachesTheControllerOnce_andLeavesALaterOneClean();
    void view_retry_restoresThePagesLatestSave();
    void view_retry_postsTheOpenChatsHistory_onlyToARetrysPage();
    void view_pageGone_saysTheChatStopped_andRetryMakesANewPage();

    void presenter_opensOneWindowModalDialog_withNoDefaultButton();
    void presenter_pressAnswersOnce_andCloses();
    void presenter_closingAnswersAbort_withdrawAnswersNothing();
    void presenter_isTheOnlyChannelThatSettlesAHighStakesQuestion();

    void gpuSetting_readsAndWritesTheAppFolderSetting();

    void settingsDialog_showsTheStoredValues();
    void settingsDialog_okWritesBothOnce_withTheShownValues();
    void settingsDialog_cancelWritesNothing();
    void settingsDialog_questionWaitStaysNeverOrInRange();
    void settingsDialog_everyControlHasAnAccessibleName();
    void settingsDialog_configDeferStore_readsTheClampedSetting();
    void settingsDialog_configDeferStore_saveReachesTheQuestionRegistry();
    void settingsDialog_configDeferStore_neverSurvivesARoundTrip();
};

void TestAiChatWebView::view_staysIdleUntilShown() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    QTest::qWait(50);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Idle);
    QCOMPARE(log.availability_calls, 0);
    QCOMPARE(log.made, 0);
}

void TestAiChatWebView::view_placeholderPaintsFirst_thenTheWebViewIsMade() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.resize(640, 480);
    view.show();
    // Nothing of the web host inside show(): the placeholder paints first.
    QCOMPARE(view.stage(), AiChatWebView::Stage::Placeholder);
    QCOMPARE(log.availability_calls, 0);
    auto* strip = view.findChild<sak::BusyStrip*>();
    QVERIFY(strip != nullptr);
    QVERIFY(strip->isBusy());
    // The placeholder covers the view from its first paint, not its size hint: all of it but the
    // edge that leaves the tab row's frame its round corners.
    QCOMPARE(strip->parentWidget()->geometry(), view.layout()->contentsRect());
    QTRY_COMPARE(log.made, 1);
    QCOMPARE(log.availability_calls, 1);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Loading);
    QCOMPARE(log.bundle_prefix, QStringLiteral("/web/chat/"));
    // The page loads under the placeholder, which still covers it.
    QVERIFY(strip->isVisible());
    QVERIFY(view.webView()->widget()->isVisible());
}

// The chat's page starts dark and takes S.A.K.'s theme a moment later. In the light theme that
// showed as a near black chat at every start, once the theme had made plain widgets on inner tab
// pages transparent, the placeholder among them (2027-01-01). The page is red here, and none of it
// shows while it loads.
void TestAiChatWebView::view_placeholderHidesThePageUnderIt_onAnInnerTabPage() {
    const QString before = qApp->styleSheet();
    const QPalette palette_before = QApplication::palette();
    const auto restore = qScopeGuard([&before, &palette_before] {
        qApp->setStyleSheet(before);
        QApplication::setPalette(palette_before);
    });
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    FakeChatViewLog log;
    QTabWidget window;
    auto* tools = new QTabWidget;
    auto* view = new AiChatWebView(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    tools->addTab(view, QStringLiteral("Chat"));
    window.addTab(tools, QStringLiteral("AI Assistant"));
    window.resize(640, 480);
    window.show();
    QTRY_COMPARE(view->stage(), AiChatWebView::Stage::Loading);
    QWidget* page = view->webView()->widget();
    page->setAttribute(Qt::WA_StyledBackground);
    page->setStyleSheet(QStringLiteral("background: #ff0000;"));
    QCoreApplication::processEvents();
    const QPoint middle(page->width() / 2, page->height() / 2);
    QCOMPARE(page->grab().toImage().pixelColor(middle), QColor(Qt::red));
    const QImage shown = window.grab().toImage();
    QCOMPARE(shown.pixelColor(page->mapTo(&window, middle)),
             QApplication::palette().color(QPalette::Window));
}

void TestAiChatWebView::view_unavailable_showsTheReasonAndDetails_noRetry() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log, false), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(view.stage(), AiChatWebView::Stage::Unavailable);
    QCOMPARE(log.made, 0);
    QCOMPARE(view.errorText(), QString::fromLatin1(sak::kWebHostUnavailableReason));
    QVERIFY(view.errorDetail().contains(QStringLiteral("sak_web_host.dll")));
    QPushButton* details = buttonNamed(view, QStringLiteral("Details"));
    QVERIFY(details != nullptr && details->isVisible());
    QCOMPARE(details->styleSheet(), sak::ui::kSecondaryButtonStyle);
    QPushButton* retry = buttonNamed(view, QStringLiteral("Retry"));
    QVERIFY(retry != nullptr && !retry->isVisible());
}

void TestAiChatWebView::view_readyPage_isUncovered() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    log.sinks.last().load_finished(true);
    // Loaded is not listening: nothing goes until the host answers the page's hello.
    QCOMPARE(to_page.count(), 0);
    log.bridge->helloAnswered();
    QCOMPARE(to_page.count(), 2);
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    QCOMPARE(to_page.count(), 4);
    QVERIFY(!view.findChild<sak::BusyStrip*>()->isBusy());
    QVERIFY(view.webView()->widget()->isVisible());
}

void TestAiChatWebView::view_reload_sendsTheStateAgain() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    log.sinks.last().load_finished(true);
    log.bridge->helloAnswered();
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    // The page reloads: its load ends again (ignored) and its new script says hello again.
    log.sinks.last().load_finished(true);
    QCOMPARE(to_page.count(), 0);
    log.bridge->helloAnswered();
    QCOMPARE(to_page.count(), 2);
    const QJsonObject first =
        QJsonDocument::fromJson(to_page.at(0).at(0).toString().toUtf8()).object();
    QCOMPARE(first.value(QStringLiteral("type")).toString(), QStringLiteral("restoreState"));
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    QCOMPARE(to_page.count(), 4);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    QCOMPARE(log.made, 1);
}

void TestAiChatWebView::view_notReadyInTime_failsWithRetry_andRetryMakesANewView() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log, true, 100), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    // The page loads, but the host never hears it say hello: nothing is sent, and the deadline
    // ends it.
    log.sinks.last().load_finished(true);
    QCOMPARE(to_page.count(), 0);
    QTRY_COMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QCOMPARE(to_page.count(), 0);
    QCOMPARE(view.errorText(), QStringLiteral("The AI chat could not start."));
    QVERIFY(view.errorDetail().contains(QStringLiteral("was not ready within")));
    QVERIFY(view.controller() == nullptr);
    QTRY_COMPARE(log.destroyed, 1);
    QPushButton* retry = buttonNamed(view, QStringLiteral("Retry"));
    QVERIFY(retry != nullptr && retry->isVisible());
    QTest::mouseClick(retry, Qt::LeftButton);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Placeholder);
    QTRY_COMPARE(log.made, 2);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Loading);
}

void TestAiChatWebView::view_readyDeadline_countsFromTheLoad() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log, true, kShortReadyMs, kShortLoadMs),
                       nullptr,
                       aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    // The page loads at once but never says ready: the ready deadline, counted from the load,
    // ends it.
    QElapsedTimer since_load;
    log.sinks.last().load_finished(true);
    since_load.start();
    QTRY_COMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QVERIFY(since_load.elapsed() >= kShortReadyMs * kCoarseTimerFloorPercent / 100);
    QVERIFY2(view.errorDetail().contains(QStringLiteral("was not ready within")),
             qPrintable(view.errorDetail()));
}

void TestAiChatWebView::view_readyDeadline_startsAtTheHello_whenItComesFirst() {
    FakeChatViewLog log;
    // The load deadline is the product's own: only the ready deadline can end this in time.
    AiChatWebView view(fakeChatViewDeps(log, true, kShortReadyMs), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    // The host hears the page's hello before its load ends: the load is over all the same.
    log.bridge->helloAnswered();
    QTRY_COMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QVERIFY2(view.errorDetail().contains(QStringLiteral("was not ready within")),
             qPrintable(view.errorDetail()));
}

void TestAiChatWebView::view_notLoadedInTime_failsWithTheLoadMessage() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log, true, kAiChatReadyTimeoutMs, kShortReadyMs),
                       nullptr,
                       aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    // Its load never ends: the load deadline ends it, with its own words.
    QTRY_COMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QVERIFY2(view.errorDetail().contains(QStringLiteral("did not load within")),
             qPrintable(view.errorDetail()));
    QPushButton* retry = buttonNamed(view, QStringLiteral("Retry"));
    QVERIFY(retry != nullptr && retry->isVisible());
}

void TestAiChatWebView::view_slowLoad_withinTheLoadDeadline_isNotAFailure() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log, true, kShortReadyMs, kShortLoadMs),
                       nullptr,
                       aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    // Chromium takes longer than the ready deadline to load the page (a loaded or slow PC), but
    // less than the load deadline: that is not a page that failed to become ready.
    QTest::qWait(kPastTheReadyDeadlineMs);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Loading);
    bringChatPageReady(log);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
}

void TestAiChatWebView::view_deadlines_stopAtReady_andAfterARetry() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log, true, kShortReadyMs, kShortLoadMs),
                       nullptr,
                       aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    // Past both deadlines: neither outlived the ready.
    QTest::qWait(kPastBothDeadlinesMs);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);

    // A failure and a Retry: the new attempt's deadlines are its own, and stop at its ready.
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    QCOMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QPushButton* retry = buttonNamed(view, QStringLiteral("Retry"));
    QVERIFY(retry != nullptr);
    QTest::mouseClick(retry, Qt::LeftButton);
    QTRY_COMPARE(log.made, 2);
    bringChatPageReady(log);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    QTest::qWait(kPastBothDeadlinesMs);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
}

void TestAiChatWebView::view_pageThatDoesNotLoad_fails() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    log.sinks.last().load_finished(false);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QVERIFY(view.errorDetail().contains(QStringLiteral("did not load")));
}

void TestAiChatWebView::view_refusedBundle_fails() {
    FakeChatViewLog log;
    log.load_refusal = QStringLiteral("main.js does not match its manifest entry");
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QCOMPARE(view.errorDetail(), log.load_refusal);
}

void TestAiChatWebView::view_brokenHandshake_fails() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    log.sinks.last().load_finished(true);
    log.bridge->helloAnswered();
    log.bridge->receive(QStringLiteral(R"({"type":"cancelTurn"})"));
    QCOMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QVERIFY(view.errorDetail().contains(QStringLiteral("before it was ready")));
}

void TestAiChatWebView::view_laterLoadEnding_isIgnoredOnceTheHandshakeBegan() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    log.sinks.last().load_finished(true);
    log.sinks.last().load_finished(false);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Loading);
    log.bridge->helloAnswered();
    log.sinks.last().load_finished(false);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Loading);
}

void TestAiChatWebView::view_themeChange_reachesThePage() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    log.sinks.last().load_finished(true);
    log.bridge->helloAnswered();
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    QEvent change(QEvent::PaletteChange);
    QApplication::sendEvent(&view, &change);
    QCOMPARE(to_page.count(), 1);
    const QJsonObject message =
        QJsonDocument::fromJson(to_page.at(0).at(0).toString().toUtf8()).object();
    QCOMPARE(message.value(QStringLiteral("type")).toString(), QStringLiteral("hostTheme"));
}

void TestAiChatWebView::view_openQuestions_keepsTheLatestGood_forARetrysController() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    view.postOpenQuestions(openQuestionsMessage(1));
    // Three reminders: refused by the controller, and not kept by the view either.
    view.postOpenQuestions(openQuestionsMessage(3));
    QCOMPARE(postedChatMessages(to_page).size(), 1);
    QCOMPARE(postedChatMessages(to_page).at(0), openQuestionsMessage(1));
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    // The page breaks its handshake: the attempt ends. With no controller, a refused snapshot is
    // not kept either.
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    QCOMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QVERIFY(view.controller() == nullptr);
    view.postOpenQuestions(openQuestionsMessage(3));
    QTRY_COMPARE(log.destroyed, 1);
    // Retry: the new controller starts from the latest good snapshot, posted once its page is
    // ready.
    QPushButton* retry = buttonNamed(view, QStringLiteral("Retry"));
    QVERIFY(retry != nullptr);
    QTest::mouseClick(retry, Qt::LeftButton);
    QTRY_COMPARE(log.made, 2);
    QSignalSpy to_new_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    bringChatPageReady(log);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    const QList<QJsonObject> posted = postedChatMessages(to_new_page);
    QVERIFY(!posted.isEmpty());
    QCOMPARE(posted.last(), openQuestionsMessage(1));
    QCOMPARE(posted.count(openQuestionsMessage(1)), 1);
}

void TestAiChatWebView::view_forwardsTheModeAndModelPicks() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    view.postSelectionCatalog(pickerCatalog("gpt-5"));
    QSignalSpy access(&view, &AiChatWebView::accessModeRequested);
    QSignalSpy chosen(&view, &AiChatWebView::selectionRequested);
    log.bridge->receive(QStringLiteral(R"({"type":"hostModeSelected","modeId":"unattended"})"));
    log.bridge->receive(QStringLiteral(
        R"({"type":"selectionChanged","selection":{"providerId":"openai","modelId":"gpt-5-mini"}})"));
    QCOMPARE(access.count(), 1);
    QCOMPARE(access.at(0).at(0).value<AiAccessMode>(), AiAccessMode::UnattendedFullAccess);
    QCOMPARE(chosen.count(), 1);
    QCOMPARE(chosen.at(0).at(0).value<AiChatSelection>().model_id,
             std::optional<QString>(QStringLiteral("gpt-5-mini")));
}

void TestAiChatWebView::view_forwardsTheExactHref_andNotAsALinkClick() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    QSignalSpy href(&view, &AiChatWebView::externalHrefRequested);
    QSignalSpy link(&view, &AiChatWebView::externalLinkRequested);
    // An ordinary literal: moc's preprocessor misreads a '#' inside a raw string literal.
    log.bridge->receive(
        QStringLiteral("{\"type\":\"openExternal\",\"url\":\"https://EXAMPLE.com/a%20b?q=1#f\"}"));
    QCOMPARE(href.count(), 1);
    QCOMPARE(href.at(0).at(0).toString(), QStringLiteral("https://EXAMPLE.com/a%20b?q=1#f"));
    // One path per source: the page's text is not also a link click.
    QCOMPARE(link.count(), 0);
}

void TestAiChatWebView::view_retry_startsOnTheSettledMode_withTheKeptCatalog() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    view.setAccessMode(AiAccessMode::AssistedFullAccess);
    view.postSelectionCatalog(pickerCatalog("gpt-5"));
    // A catalog the schema refuses is not kept.
    AiChatSelectionCatalog bad = pickerCatalog("gpt-5-mini");
    bad.providers[0].id = QStringLiteral("Open AI");
    view.postSelectionCatalog(bad);
    failTheAttempt(view, log);
    // With no controller the latest settled mode is still kept.
    view.setAccessMode(AiAccessMode::UnattendedFullAccess);
    QTRY_COMPARE(log.destroyed, 1);
    QTest::mouseClick(buttonNamed(view, QStringLiteral("Retry")), Qt::LeftButton);
    QTRY_COMPARE(log.made, 2);
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    bringChatPageReady(log);
    const QList<QJsonObject> posted = postedChatMessages(to_page);
    // The new page starts on the settled mode, never on "chat"...
    const QList<QJsonObject> inits = ofType(posted, "init");
    QCOMPARE(inits.size(), 1);
    QCOMPARE(inits.at(0)
                 .value(QStringLiteral("hostProfile"))
                 .toObject()
                 .value(QStringLiteral("initialModeId"))
                 .toString(),
             QStringLiteral("unattended"));
    // ...and with the last good catalog, never on "no provider".
    const QList<QJsonObject> catalogs = ofType(posted, "selectionCatalog");
    QCOMPARE(catalogs.size(), 1);
    QCOMPARE(catalogs.at(0), aiSelectionCatalogMessage(pickerCatalog("gpt-5")));
}

void TestAiChatWebView::
    view_conversationCleared_reachesTheControllerOnce_andLeavesALaterOneClean() {
    FakeChatViewLog log;
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.restored_state = QJsonObject{{QStringLiteral("draft"), QStringLiteral("old chat")}};
    AiChatWebView view(fakeChatViewDeps(log), nullptr, options);
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    view.postOpenQuestions(openQuestionsMessage(1));
    view.postSelectionCatalog(pickerCatalog("gpt-5"));
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    view.postConversationCleared();
    QCOMPARE(ofType(postedChatMessages(to_page), "conversationCleared").size(), 1);
    QCOMPARE(postedChatMessages(to_page).size(), 1);
    // A later controller (a Retry's) gets no reset queued for it, nothing of the old
    // conversation, and the catalog all the same.
    failTheAttempt(view, log);
    view.postConversationCleared();
    QTRY_COMPARE(log.destroyed, 1);
    QTest::mouseClick(buttonNamed(view, QStringLiteral("Retry")), Qt::LeftButton);
    QTRY_COMPARE(log.made, 2);
    QSignalSpy to_new_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    bringChatPageReady(log);
    const QList<QJsonObject> posted = postedChatMessages(to_new_page);
    QVERIFY(ofType(posted, "conversationCleared").isEmpty());
    QVERIFY(ofType(posted, "openQuestions").isEmpty());
    QCOMPARE(ofType(posted, "selectionCatalog").size(), 1);
    const QList<QJsonObject> restored = ofType(posted, "restoreState");
    QCOMPARE(restored.size(), 1);
    QVERIFY(restored.at(0).value(QStringLiteral("state")).isNull());
}

void TestAiChatWebView::view_retry_restoresThePagesLatestSave() {
    FakeChatViewLog log;
    QList<QJsonValue> host_saves;
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.restored_state = QJsonObject{{QStringLiteral("draft"), QStringLiteral("at start")}};
    options.save_state = [&host_saves](const QJsonValue& state) {
        host_saves.append(state);
    };
    AiChatWebView view(fakeChatViewDeps(log), nullptr, options);
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    log.bridge->receive(QStringLiteral(R"({"type":"saveState","state":{"draft":"saved"}})"));
    // The host's own save still happens.
    QCOMPARE(host_saves.size(), 1);
    QCOMPARE(host_saves.at(0).toObject().value(QStringLiteral("draft")).toString(),
             QStringLiteral("saved"));
    failTheAttempt(view, log);
    QTRY_COMPARE(log.destroyed, 1);
    QTest::mouseClick(buttonNamed(view, QStringLiteral("Retry")), Qt::LeftButton);
    QTRY_COMPARE(log.made, 2);
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    log.sinks.last().load_finished(true);
    log.bridge->helloAnswered();
    // The new page restores what the page saved last, not the state the view was made with.
    const QList<QJsonObject> restored = ofType(postedChatMessages(to_page), "restoreState");
    QCOMPARE(restored.size(), 1);
    QCOMPARE(restored.at(0)
                 .value(QStringLiteral("state"))
                 .toObject()
                 .value(QStringLiteral("draft"))
                 .toString(),
             QStringLiteral("saved"));
}

// The open chat's history (the options' open_chat_history) goes to a Retry's page only, once it is
// ready and before the kept surfaceState: that page restores a save taken while idle. The first
// page shows the chat from what the host posts to it, and is never given it.
void TestAiChatWebView::view_retry_postsTheOpenChatsHistory_onlyToARetrysPage() {
    FakeChatViewLog log;
    int asked = 0;
    const QJsonObject history = aiHistoryLoadedMessage(QStringLiteral("chat-1"), {}, {});
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.open_chat_history = [&asked, &history] {
        ++asked;
        return std::optional<QJsonObject>(history);
    };
    AiChatWebView view(fakeChatViewDeps(log), nullptr, options);
    view.postSurfaceState(QStringLiteral("chat-1"), 2);
    view.show();
    QTRY_COMPARE(log.made, 1);
    QSignalSpy to_first_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    bringChatPageReady(log);
    QVERIFY2(ofType(postedChatMessages(to_first_page), "historyLoaded").isEmpty(),
             "The first page was given the open chat's history");
    QCOMPARE(asked, 0);
    failTheAttempt(view, log);
    QTRY_COMPARE(log.destroyed, 1);
    QTest::mouseClick(buttonNamed(view, QStringLiteral("Retry")), Qt::LeftButton);
    QTRY_COMPARE(log.made, 2);
    QSignalSpy to_page(log.bridge.data(), &sak::WebHostBridge::hostMessage);
    bringChatPageReady(log);
    QCOMPARE(asked, 1);
    const QList<QJsonObject> posted = postedChatMessages(to_page);
    QCOMPARE(ofType(posted, "historyLoaded"), QList<QJsonObject>{history});
    const auto at = [&posted](const char* type) {
        for (qsizetype index = 0; index < posted.size(); ++index) {
            if (posted.at(index).value(QStringLiteral("type")).toString() == QLatin1String(type)) {
                return index;
            }
        }
        return qsizetype{-1};
    };
    QVERIFY2(at("historyLoaded") < at("surfaceState"),
             qPrintable(QStringLiteral("historyLoaded at %1, surfaceState at %2")
                            .arg(at("historyLoaded"))
                            .arg(at("surfaceState"))));
}

// A page that is gone (its renderer stopped: the view's page_gone) ends the attempt: the chat
// says it stopped, with the web host's words and Retry, and Retry makes a new page. A refusal
// (page_failed) is not heard at all: it leaves the page as it is.
void TestAiChatWebView::view_pageGone_saysTheChatStopped_andRetryMakesANewPage() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    bringChatPageReady(log);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
    QVERIFY2(!log.sinks.last().page_failed, "The chat hears a refusal as a failure");
    QVERIFY2(log.sinks.last().page_gone, "The chat does not hear its page go");
    const QString stopped =
        QStringLiteral("The chat page's renderer stopped (status 2, exit code 7).");
    log.sinks.last().page_gone(stopped);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Failed);
    QCOMPARE(view.errorText(), QStringLiteral("The AI chat stopped."));
    QCOMPARE(view.errorDetail(), stopped);
    QVERIFY(view.controller() == nullptr);
    QTRY_COMPARE(log.destroyed, 1);
    QPushButton* retry = buttonNamed(view, QStringLiteral("Retry"));
    QVERIFY(retry != nullptr && retry->isVisible());
    QTest::mouseClick(retry, Qt::LeftButton);
    QTRY_COMPARE(log.made, 2);
    bringChatPageReady(log);
    QCOMPARE(view.stage(), AiChatWebView::Stage::Ready);
}

void TestAiChatWebView::view_contextMeter_goesToTheStatusBar() {
    FakeChatViewLog log;
    AiChatWebView view(fakeChatViewDeps(log), nullptr, aiChatDefaultOptions());
    view.show();
    QTRY_COMPARE(log.made, 1);
    log.sinks.last().load_finished(true);
    log.bridge->helloAnswered();
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
    log.bridge->receive(
        QStringLiteral(R"({"type":"contextMeterText","text":"91% of context","level":"high"})"));
    const QList<sak::StatusSecondaryItem> items = sak::PanelChrome::of(&view)->secondaries();
    QCOMPARE(items.size(), 1);
    QCOMPARE(items.at(0).text, QStringLiteral("91% of context"));
    QCOMPARE(items.at(0).tone, sak::StatusTone::Warning);
    log.bridge->receive(QStringLiteral(R"({"type":"contextMeterText","text":"","level":"none"})"));
    QVERIFY(sak::PanelChrome::of(&view)->secondaries().isEmpty());
}

void TestAiChatWebView::presenter_opensOneWindowModalDialog_withNoDefaultButton() {
    QWidget window;
    window.show();
    AiNativeConfirmDialogPresenter presenter(&window, {});
    presenter.present(highStakesRequest(QStringLiteral("a1")));
    QDialog* dialog = presenter.dialogFor(QStringLiteral("a1"));
    QVERIFY(dialog != nullptr);
    QVERIFY(dialog->isVisible());
    QCOMPARE(dialog->windowModality(), Qt::WindowModal);
    QCOMPARE(dialog->windowTitle(), aiNativeConfirmTitle(AiNativeConfirmKind::ToolCall));
    const QList<QPushButton*> buttons = dialog->findChildren<QPushButton*>();
    QCOMPARE(buttons.size(), 2);
    for (const QPushButton* button : buttons) {
        QVERIFY(!button->isDefault());
        QVERIFY(!button->autoDefault());
        // The way out never looks like the choice that runs the step.
        QCOMPARE(button->styleSheet(),
                 button->objectName() == QString(kAiApprovalChoiceAbort)
                     ? sak::ui::kSecondaryButtonStyle
                     : sak::ui::kPrimaryButtonStyle);
    }
    presenter.present(highStakesRequest(QStringLiteral("a1")));
    QCOMPARE(window.findChildren<QDialog*>().size(), 1);
}

void TestAiChatWebView::presenter_pressAnswersOnce_andCloses() {
    QWidget window;
    window.show();
    QStringList answers;
    AiNativeConfirmDialogPresenter presenter(&window,
                                             [&answers](const QString& id, const QString& choice) {
                                                 answers.append(id + QLatin1Char('/') + choice);
                                             });
    presenter.present(highStakesRequest(QStringLiteral("a1")));
    QPointer<QDialog> dialog = presenter.dialogFor(QStringLiteral("a1"));
    auto* run = dialog->findChild<QPushButton*>(QString(kAiApprovalChoiceAllowOnce));
    QVERIFY(run != nullptr);
    QTest::mouseClick(run, Qt::LeftButton);
    QCOMPARE(answers, QStringList{QStringLiteral("a1/allow_once")});
    QVERIFY(presenter.dialogFor(QStringLiteral("a1")) == nullptr);
    QTRY_VERIFY(dialog.isNull());
}

void TestAiChatWebView::presenter_closingAnswersAbort_withdrawAnswersNothing() {
    QWidget window;
    window.show();
    QStringList answers;
    AiNativeConfirmDialogPresenter presenter(&window,
                                             [&answers](const QString& id, const QString& choice) {
                                                 answers.append(id + QLatin1Char('/') + choice);
                                             });
    presenter.present(highStakesRequest(QStringLiteral("a1")));
    presenter.dialogFor(QStringLiteral("a1"))->reject();
    QCOMPARE(answers, QStringList{QStringLiteral("a1/abort")});
    presenter.present(highStakesRequest(QStringLiteral("a2")));
    presenter.withdraw(QStringLiteral("a2"));
    QVERIFY(presenter.dialogFor(QStringLiteral("a2")) == nullptr);
    QCOMPARE(answers, QStringList{QStringLiteral("a1/abort")});
}

void TestAiChatWebView::presenter_isTheOnlyChannelThatSettlesAHighStakesQuestion() {
    QWidget window;
    window.show();
    AiApprovalService service([] {
        return AiApprovalContext{.mode = AiAccessMode::AssistedFullAccess,
                                 .unattended_confirmed = false,
                                 .lease_manager_available = true};
    });
    AiNativeConfirmDialogPresenter presenter(
        &window, [&service](const QString& id, const QString& choice) {
            static_cast<void>(service.decide(id, choice, QString(), AiApprovalChannel::Native));
        });
    service.setNativePresenter(&presenter);
    QList<AiApprovalOutcome> settled;
    connect(&service,
            &AiApprovalService::approvalSettled,
            this,
            [&settled](const AiApprovalOutcome& outcome) { settled.append(outcome); });
    const AiApprovalTicket ticket = service.requestSessionConfirmation(
        AiNativeConfirmKind::UnattendedStart, QStringLiteral("Run without asking at each step?"));
    QVERIFY(!ticket.approval_id.isEmpty());
    QDialog* dialog = presenter.dialogFor(ticket.approval_id);
    QVERIFY(dialog != nullptr);
    QCOMPARE(dialog->windowTitle(), aiNativeConfirmTitle(AiNativeConfirmKind::UnattendedStart));
    // The chat page's answer is refused; the question stays open.
    const auto from_web =
        service.decide(ticket.approval_id, QString(kAiApprovalChoiceAllowOnce), QString());
    QVERIFY(!from_web.has_value());
    QCOMPARE(from_web.error(), AiApprovalError::NativeAnswerRequired);
    QVERIFY(settled.isEmpty());
    QVERIFY(presenter.dialogFor(ticket.approval_id) != nullptr);
    QTest::mouseClick(dialog->findChild<QPushButton*>(QString(kAiApprovalChoiceAllowOnce)),
                      Qt::LeftButton);
    QCOMPARE(settled.size(), 1);
    QVERIFY(settled.at(0).approved);
    QCOMPARE(settled.at(0).kind, AiNativeConfirmKind::UnattendedStart);
}

void TestAiChatWebView::gpuSetting_readsAndWritesTheAppFolderSetting() {
    bool stored = true;
    QList<bool> writes;
    AiChatGpuSetting setting(AiChatGpuSetting::Store{
        .read = [&stored] { return stored; },
        .write = [&writes](bool on) { writes.append(on); },
    });
    QVERIFY(setting.checkBox()->isChecked());
    QCOMPARE(setting.note()->text(), QString::fromLatin1(sak::web_host::kGpuSettingNote));
    setting.checkBox()->setChecked(false);
    QCOMPARE(writes, QList<bool>{false});
}

namespace {

/// The chat settings dialog's fake stores: what they hold and every write they saw.
struct FakeSettingsStores {
    bool gpu{false};
    int defer{kAiQuestionDeferDefaultSeconds};
    QList<bool> gpu_writes;
    QList<int> defer_writes;
};

FakeSettingsStores storesHolding(bool gpu, int defer) {
    FakeSettingsStores stores;
    stores.gpu = gpu;
    stores.defer = defer;
    return stores;
}

std::unique_ptr<AiChatSettingsDialog> settingsDialogOn(FakeSettingsStores& stores) {
    return std::make_unique<AiChatSettingsDialog>(
        AiChatGpuSetting::Store{
            .read = [&stores] { return stores.gpu; },
            .write = [&stores](bool on) { stores.gpu_writes.append(on); },
        },
        AiChatSettingsDialog::DeferStore{
            .read = [&stores] { return stores.defer; },
            .write = [&stores](int seconds) { stores.defer_writes.append(seconds); },
        });
}

/// Presses one of the dialog's buttons as the user would.
void press(const AiChatSettingsDialog& dialog, QDialogButtonBox::StandardButton which) {
    QPushButton* button = dialog.buttonBox()->button(which);
    QVERIFY(button != nullptr);
    button->click();
}

/// Puts the question wait the app folder's settings held back when the test ends.
auto restoreQuestionWaitSetting() {
    const QString key(kAiQuestionDeferSettingKey);
    const QVariant held = sak::ConfigManager::instance().getValue(key);
    return qScopeGuard([key, held] {
        if (held.isValid()) {
            sak::ConfigManager::instance().setValue(key, held);
        } else {
            sak::ConfigManager::instance().remove(key);
        }
    });
}

/// The dialog as the panel opens it: the question wait on configDeferStore(), the GPU setting on
/// the test's own store.
std::unique_ptr<AiChatSettingsDialog> configDialogOn(FakeSettingsStores& gpu) {
    return std::make_unique<AiChatSettingsDialog>(
        AiChatGpuSetting::Store{
            .read = [&gpu] { return gpu.gpu; },
            .write = [&gpu](bool on) { gpu.gpu_writes.append(on); },
        },
        AiChatSettingsDialog::configDeferStore());
}

constexpr qint64 kMsPerSecond = 1000;
/// What registryWaitSeconds() gives when the registry refused the ask: no wait a setting allows.
constexpr qint64 kAskRefused = -1;

/// The seconds a deferrable card waits, as the chat's question registry sets them: the
/// registry reads the setting the way the session factory wires it
/// (setDeferSeconds([] { return aiQuestionDeferSecondsSetting(); })). 0: the card never defers.
qint64 registryWaitSeconds() {
    sak::test::ScriptedQuestionClock clock;
    AiQuestionRegistry registry([] { return QStringLiteral("card1"); }, clock.clock());
    registry.setSessionId(QStringLiteral("chat-1"));
    registry.setDeferSeconds([] { return aiQuestionDeferSecondsSetting(); });
    const auto asked = registry.ask(
        AiQuestionAsk{
            .item_id = QStringLiteral("row-1"),
            .turn_id = QStringLiteral("t1"),
            .questions = {AiQuestion{
                .id = QStringLiteral("q1"),
                .header = QStringLiteral("Drive"),
                .question = QStringLiteral("Which drive should be cleaned?"),
                .selection = AiQuestionSelection{.mode = QString(kAiQuestionSelectionSingle),
                                                 .min_selections = {},
                                                 .max_selections = {}},
                .options = {AiQuestionOption{.label = QStringLiteral("C:"), .description = {}},
                            AiQuestionOption{.label = QStringLiteral("D:"), .description = {}}},
            }},
            .origin = QStringLiteral("c1"),
            .user_input_id = {},
            .deferrable = true},
        [](const AiQuestionOutcome&) {});
    if (!asked) {
        return kAskRefused;
    }
    for (const AiOpenQuestion& card : registry.snapshot().questions) {
        if (card.user_input_id == *asked && card.deadline_at_ms.has_value()) {
            return (*card.deadline_at_ms - card.asked_at_ms) / kMsPerSecond;
        }
    }
    return kAiQuestionDeferNeverSeconds;
}

}  // namespace

void TestAiChatWebView::settingsDialog_showsTheStoredValues() {
    FakeSettingsStores never = storesHolding(true, kAiQuestionDeferNeverSeconds);
    const auto never_dialog = settingsDialogOn(never);
    QCOMPARE(never_dialog->windowTitle(), QStringLiteral("Chat settings"));
    QVERIFY(never_dialog->gpuSetting()->checkBox()->isChecked());
    QVERIFY(!never_dialog->deferCheckBox()->isChecked());
    QVERIFY(!never_dialog->deferSpinBox()->isEnabled());
    QCOMPARE(never_dialog->deferSeconds(), kAiQuestionDeferNeverSeconds);
    QVERIFY(!never_dialog->deferNote()->text().isEmpty());

    constexpr int kStoredSeconds = 120;
    FakeSettingsStores after = storesHolding(false, kStoredSeconds);
    const auto after_dialog = settingsDialogOn(after);
    QVERIFY(!after_dialog->gpuSetting()->checkBox()->isChecked());
    QVERIFY(after_dialog->deferCheckBox()->isChecked());
    QVERIFY(after_dialog->deferSpinBox()->isEnabled());
    QCOMPARE(after_dialog->deferSpinBox()->value(), kStoredSeconds);
    QCOMPARE(after_dialog->deferSeconds(), kStoredSeconds);

    // Showing the dialog writes nothing.
    QVERIFY(never.gpu_writes.isEmpty() && never.defer_writes.isEmpty());
    QVERIFY(after.gpu_writes.isEmpty() && after.defer_writes.isEmpty());
}

void TestAiChatWebView::settingsDialog_okWritesBothOnce_withTheShownValues() {
    constexpr int kStoredSeconds = 120;
    constexpr int kChosenSeconds = 300;
    FakeSettingsStores stores = storesHolding(false, kStoredSeconds);
    const auto dialog = settingsDialogOn(stores);
    dialog->gpuSetting()->checkBox()->setChecked(true);
    dialog->deferSpinBox()->setValue(kChosenSeconds);
    // Nothing is written while the dialog is open, the GPU switch included.
    QVERIFY(stores.gpu_writes.isEmpty());
    QVERIFY(stores.defer_writes.isEmpty());
    press(*dialog, QDialogButtonBox::Ok);
    QCOMPARE(dialog->result(), static_cast<int>(QDialog::Accepted));
    QCOMPARE(stores.gpu_writes, QList<bool>{true});
    QCOMPARE(stores.defer_writes, QList<int>{kChosenSeconds});

    // Unchanged values are written as shown; turning moving off writes never.
    FakeSettingsStores off = storesHolding(true, kStoredSeconds);
    const auto off_dialog = settingsDialogOn(off);
    off_dialog->deferCheckBox()->setChecked(false);
    QVERIFY(!off_dialog->deferSpinBox()->isEnabled());
    press(*off_dialog, QDialogButtonBox::Ok);
    QCOMPARE(off.gpu_writes, QList<bool>{true});
    QCOMPARE(off.defer_writes, QList<int>{kAiQuestionDeferNeverSeconds});
}

void TestAiChatWebView::settingsDialog_cancelWritesNothing() {
    FakeSettingsStores stores = storesHolding(false, kAiQuestionDeferNeverSeconds);
    const auto dialog = settingsDialogOn(stores);
    dialog->gpuSetting()->checkBox()->setChecked(true);
    dialog->deferCheckBox()->setChecked(true);
    dialog->deferSpinBox()->setValue(kAiQuestionDeferMaxSeconds);
    press(*dialog, QDialogButtonBox::Cancel);
    QCOMPARE(dialog->result(), static_cast<int>(QDialog::Rejected));
    QVERIFY(stores.gpu_writes.isEmpty());
    QVERIFY(stores.defer_writes.isEmpty());
}

void TestAiChatWebView::settingsDialog_questionWaitStaysNeverOrInRange() {
    // What OK writes for a value put into the box, or stored, outside the range: 0 comes only
    // from the check box (or a stored 0), and 1..9 or anything past an hour never.
    const QList<QPair<int, int>> cases = {
        {0, kAiQuestionDeferMinSeconds},
        {1, kAiQuestionDeferMinSeconds},
        {kAiQuestionDeferMinSeconds - 1, kAiQuestionDeferMinSeconds},
        {kAiQuestionDeferMinSeconds, kAiQuestionDeferMinSeconds},
        {kAiQuestionDeferMaxSeconds, kAiQuestionDeferMaxSeconds},
        {kAiQuestionDeferMaxSeconds + 1, kAiQuestionDeferMaxSeconds},
        {-kAiQuestionDeferMaxSeconds, kAiQuestionDeferMinSeconds},
    };
    for (const auto& [put, written] : cases) {
        FakeSettingsStores typed = storesHolding(false, kAiQuestionDeferDefaultSeconds);
        const auto typed_dialog = settingsDialogOn(typed);
        typed_dialog->deferSpinBox()->setValue(put);
        press(*typed_dialog, QDialogButtonBox::Ok);
        QCOMPARE(typed.defer_writes, QList<int>{written});

        FakeSettingsStores stored = storesHolding(false, put);
        const auto stored_dialog = settingsDialogOn(stored);
        press(*stored_dialog, QDialogButtonBox::Ok);
        const int expected = put == kAiQuestionDeferNeverSeconds ? kAiQuestionDeferNeverSeconds
                                                                 : written;
        QCOMPARE(stored.defer_writes, QList<int>{expected});
    }

    // Even a box whose range was widened cannot hand OK a value outside the setting's range.
    FakeSettingsStores widened = storesHolding(false, kAiQuestionDeferDefaultSeconds);
    const auto widened_dialog = settingsDialogOn(widened);
    widened_dialog->deferSpinBox()->setRange(1, kAiQuestionDeferMaxSeconds * 2);
    widened_dialog->deferSpinBox()->setValue(kAiQuestionDeferMinSeconds - 1);
    QCOMPARE(widened_dialog->deferSeconds(), kAiQuestionDeferMinSeconds);
    widened_dialog->deferSpinBox()->setValue(kAiQuestionDeferMaxSeconds + 1);
    QCOMPARE(widened_dialog->deferSeconds(), kAiQuestionDeferMaxSeconds);
}

void TestAiChatWebView::settingsDialog_everyControlHasAnAccessibleName() {
    FakeSettingsStores stores;
    const auto dialog = settingsDialogOn(stores);
    QCOMPARE(dialog->accessibleName(), dialog->windowTitle());
    QVERIFY(!dialog->deferCheckBox()->accessibleName().isEmpty());
    QVERIFY(!dialog->deferSpinBox()->accessibleName().isEmpty());
    const sak::AccessibilityFindings findings = sak::auditWidgetTree(*dialog);
    QVERIFY(findings.checked > 0);
    QVERIFY2(findings.passed(),
             qPrintable((findings.missing + findings.mislabeled + findings.hides_text +
                         findings.undescribed_image)
                            .join(QLatin1Char('\n'))));
    // The audit saw every control it holds to a name: both check boxes, the box, OK and Cancel.
    QCOMPARE(dialog->findChildren<QCheckBox*>().size(), 2);
    QCOMPARE(dialog->findChildren<QSpinBox*>().size(), 1);
    QCOMPARE(dialog->buttonBox()->buttons().size(), 2);
}

// Mount step (g): the dialog keeps the question wait where the chat's question registry reads it,
// through H5's getter and setter, so both see one clamped value. The store's own read is checked
// as well as what the dialog shows: the spin box keeps its own range and would hide an
// unclamped read.
void TestAiChatWebView::settingsDialog_configDeferStore_readsTheClampedSetting() {
    const auto restore = restoreQuestionWaitSetting();
    auto& config = sak::ConfigManager::instance();
    const QString key(kAiQuestionDeferSettingKey);
    const AiChatSettingsDialog::DeferStore store = AiChatSettingsDialog::configDeferStore();
    FakeSettingsStores gpu;

    config.setValue(key, kAiQuestionDeferMaxSeconds * 10);  // a hand edit above the ceiling
    QCOMPARE(store.read(), kAiQuestionDeferMaxSeconds);
    const auto above = configDialogOn(gpu);
    QVERIFY(above->deferCheckBox()->isChecked());
    QCOMPARE(above->deferSeconds(), kAiQuestionDeferMaxSeconds);

    config.setValue(key, 3);  // below the floor
    QCOMPARE(store.read(), kAiQuestionDeferMinSeconds);
    QCOMPARE(configDialogOn(gpu)->deferSeconds(), kAiQuestionDeferMinSeconds);

    config.setValue(key, QStringLiteral("soon"));  // not a number: the documented default
    QCOMPARE(store.read(), kAiQuestionDeferDefaultSeconds);
    QCOMPARE(configDialogOn(gpu)->deferSeconds(), kAiQuestionDeferDefaultSeconds);

    config.setValue(key, kAiQuestionDeferNeverSeconds);
    QCOMPARE(store.read(), kAiQuestionDeferNeverSeconds);
    const auto never = configDialogOn(gpu);
    QVERIFY(!never->deferCheckBox()->isChecked());
    QCOMPARE(never->deferSeconds(), kAiQuestionDeferNeverSeconds);

    QVERIFY(gpu.gpu_writes.isEmpty());  // showing the dialog writes nothing
}

void TestAiChatWebView::settingsDialog_configDeferStore_saveReachesTheQuestionRegistry() {
    const auto restore = restoreQuestionWaitSetting();
    auto& config = sak::ConfigManager::instance();
    const QString key(kAiQuestionDeferSettingKey);
    config.remove(key);
    QCOMPARE(registryWaitSeconds(), qint64{kAiQuestionDeferDefaultSeconds});

    constexpr int kChosenSeconds = 300;
    FakeSettingsStores gpu;
    const auto dialog = configDialogOn(gpu);
    dialog->deferCheckBox()->setChecked(true);
    dialog->deferSpinBox()->setValue(kChosenSeconds);
    press(*dialog, QDialogButtonBox::Ok);
    QCOMPARE(dialog->result(), static_cast<int>(QDialog::Accepted));
    // The registry, reading the setting as the session factory wires it, waits what was saved.
    QCOMPARE(registryWaitSeconds(), qint64{kChosenSeconds});

    // The store writes through the clamping setter: a value no dialog offers is kept clamped.
    AiChatSettingsDialog::configDeferStore().write(kAiQuestionDeferMaxSeconds * 10);
    QCOMPARE(config.getValue(key).toInt(), kAiQuestionDeferMaxSeconds);
    QCOMPARE(registryWaitSeconds(), qint64{kAiQuestionDeferMaxSeconds});
}

void TestAiChatWebView::settingsDialog_configDeferStore_neverSurvivesARoundTrip() {
    const auto restore = restoreQuestionWaitSetting();
    constexpr int kStoredSeconds = 120;
    aiStoreQuestionDeferSeconds(kStoredSeconds);
    FakeSettingsStores gpu;
    const auto dialog = configDialogOn(gpu);
    QVERIFY(dialog->deferCheckBox()->isChecked());
    dialog->deferCheckBox()->setChecked(false);
    press(*dialog, QDialogButtonBox::Ok);

    QCOMPARE(AiChatSettingsDialog::configDeferStore().read(), kAiQuestionDeferNeverSeconds);
    QCOMPARE(registryWaitSeconds(), qint64{kAiQuestionDeferNeverSeconds});  // never defers
    const auto reopened = configDialogOn(gpu);
    QVERIFY(!reopened->deferCheckBox()->isChecked());
    QCOMPARE(reopened->deferSeconds(), kAiQuestionDeferNeverSeconds);
}

QTEST_MAIN(TestAiChatWebView)
#include "test_ai_chat_web_view.moc"
