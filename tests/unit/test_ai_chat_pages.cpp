// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_pages.cpp
/// @brief The chat view on the real vendored bundle in the real web host (label web-runtime:
///        runs only where QtWebEngine loads; never a silent skip).
///
/// The product's own factory makes the view (createAiChatWebView) around a SCRIPTED session (tests
/// only): the handshake mounts the page within the view's own deadline; a message typed into the
/// composer reaches the session, and the scripted turn's reply, tool row and approval card render;
/// the page's edge is the panel's window color in the light and the dark theme; at 150 % the
/// composer's controls overlap nothing; every visible control has an accessible name (the
/// platform's tree is walked and reported: the offscreen platform has no platform accessibility);
/// the brand mark is S.A.K.'s app icon, decoded and drawn at the size its PNG was made for; a
/// click on the context meter and /compact picked in the composer's slash menu each reach the
/// session's compact(); an idle send the session admits before the page hears it was accepted
/// leaves one user row, nothing left sending or pending; a Stop the turn takes long to honor says
/// so once (pressing Stop again adds nothing), and a quick one says nothing. With fork and rewind
/// shown, the host's rewindCode hide word (0.18.2-sak.3) keeps the user message's menu from
/// offering "Fork and Rewind" and "Rewind Code to Here". A Retry while a turn runs shows the chat
/// as the session holds it, the turn's message and its reply once each (a part of the reply
/// streamed while no page was there), then the turn's Stop; a Retry after the turn ended shows
/// Send, with the reply.
/// With SAK_UI1_SHOTS_DIR set, the scenes are saved there as PNG at the run's device pixels, with
/// the brand row cropped 1:1 and zoomed four times.

#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_open_questions.h"
#include "sak/ai_chat/ai_chat_web_view.h"
#include "sak/ai_chat/ai_chat_web_view_factory.h"
#include "sak/ai_chat/ai_native_confirm_dialog.h"
#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/logger.h"
#include "sak/style_constants.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_runtime.h"
#include "sak/windows11_theme.h"

#include "../support/web_host_page_suite.h"

#include <QAccessible>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFont>
#include <QFontDatabase>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineView>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

using namespace sak;
using namespace sak::ai;

namespace {

/// How long the test waits for the chat to settle (ready, failed or unavailable): past both of
/// the product's own deadlines, so the test never gives up before the product says why.
constexpr int kSettleMarginMs = 10'000;
constexpr int kLoadTimeoutMs = kAiChatLoadTimeoutMs + kAiChatReadyTimeoutMs + kSettleMarginMs;
constexpr int kPaintTimeoutMs = 10'000;
constexpr int kScriptTimeoutMs = 10'000;
constexpr int kTurnStepMs = 120;
constexpr int kWindowWidth = 900;
constexpr int kWindowHeight = 700;
constexpr int kEdgeInset = 2;
constexpr int kColorTolerance = 2;
constexpr int kMinNamedControls = 5;
constexpr int kMaxAccessibleDepth = 64;
constexpr double kZoom150 = 1.5;
constexpr double kDprTolerance = 0.01;
/// A pixel whose channel is this far from the page beside the mark is the icon's art.
constexpr int kMarkContrast = 48;
/// At least this share (1 / n) of the mark's square shows the icon's art.
constexpr int kMarkInkShare = 8;
/// Page pixels left of the mark sampled as its background.
constexpr int kMarkBackgroundOffset = 3;
constexpr int kShotMarginCss = 8;
constexpr int kShotZoom = 4;
constexpr auto kReply = "The disk is healthy. No errors were logged in the last 30 days.";
constexpr auto kToolOutput = "Disk 0: Healthy, 512 GB";
/// The context the meter shows: a quarter of the window, so the meter is drawn.
constexpr qint64 kContextUsedTokens = 50'000;
constexpr qint64 kContextWindowTokens = 200'000;
/// How long the scripted turn takes to end after a slow Stop: well past the stopping notice's
/// delay, with room for a second press while it still runs on a loaded machine.
constexpr int kSlowStopMs = 5000;
constexpr auto kStoppingNotice = "Stopping: waiting for the running command to end.";

/// A scripted session (tests only): a sent message plays one turn on a timer, the way the turn
/// engine will: the reply streams, a tool runs, an approval card is asked for, the turn ends.
class TurnSession final : public IAiAgentSession {
public:
    void setEventSink(EventSink sink) override { m_sink = std::move(sink); }

    std::expected<AiSendAccepted, QString> sendMessage(const AiSendRequest& request) override {
        sent.append(request.text);
        if (open_until_stopped) {
            emitNow(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
        } else if (admit_and_hold) {
            admitAndHold(request.text);
        } else if (admit_on_send) {
            // Each admitted send is a turn of its own (t1, t2 ...), as the engine's are.
            const int turn = ++m_admitted_turns;
            playAdmittedTurn(request.text, turn);
            return AiSendAccepted{.turn_id = QStringLiteral("t%1").arg(turn),
                                  .user_message_id = QStringLiteral("u%1").arg(turn),
                                  .disposition = QStringLiteral("started")};
        } else {
            playTurn(request.text);
        }
        return AiSendAccepted{.turn_id = QStringLiteral("t1"),
                              .user_message_id = QStringLiteral("u1"),
                              .disposition = QStringLiteral("started")};
    }
    std::expected<void, QString> withdrawQueued(const QString&, const QString&) override {
        return {};
    }
    /// TEST: the turn running now, from the record its own events keep, as the engine's
    /// conversation does: from a turnStarted until its turnCompleted.
    QString activeTurnId() const override { return m_record.runningTurnId().value_or(QString()); }
    /// TEST: counts every Stop; an open turn ends completion_after_stop_ms after the first.
    void stop() override {
        ++stops;
        if (!open_until_stopped || m_stop_scheduled) {
            return;
        }
        m_stop_scheduled = true;
        QTimer::singleShot(completion_after_stop_ms, &m_timers, [this] {
            emitNow(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                         .terminal = QString(kAiTurnTerminalCancelled),
                                         .reason = {},
                                         .error_kind = {},
                                         .duration_ms = {}});
        });
    }
    std::expected<void, QString> decideApproval(const QString& approval_id,
                                                const QString& choice_id,
                                                const QString&) override {
        decisions.append(approval_id + QLatin1Char('/') + choice_id);
        return {};
    }
    std::expected<void, QString> answerQuestion(const QString&,
                                                const QList<AiQuestionAnswer>&) override {
        return {};
    }
    std::expected<void, QString> clarifyQuestion(const QString&, const QString&) override {
        return {};
    }
    std::expected<void, QString> cancelQuestion(const QString&) override { return {}; }
    /// TEST: records each name it is given; unless keeps_no_name, takes it trimmed and emits
    /// sessionNamed with the name it took, as AiAgentSession::renameSession does.
    std::expected<void, QString> renameSession(const QString& name) override {
        renames.append(name);
        if (keeps_no_name) {
            return std::unexpected(QStringLiteral("TEST: this page chat keeps no name"));
        }
        emitNow(AiSessionNamedEvent{.name = name.trimmed()});
        return {};
    }
    std::expected<AiSendAccepted, QString> resume() override {
        return std::unexpected(QStringLiteral("TEST: this page chat has nothing to resume"));
    }
    void setOpenQuestionsSink(std::function<void(const AiOpenQuestionsSnapshot&)>) override {}
    /// TEST: the pages play no open-question card, so a dismissal is simply taken.
    std::expected<void, QString> dismissQuestion(const QString&) override { return {}; }
    /// TEST: records the compaction and takes it.
    std::expected<void, QString> compact() override {
        ++compactions;
        return {};
    }

    /// Plays @p event now, as the turn engine would between turns.
    void emitNow(const AiAgentEvent& event) { play(event); }
    /// The historyLoaded the host would post for chat @p chat_id now, from the record of what
    /// this session emitted (AiChatSessionHost builds it from the engine's conversation the
    /// same way).
    [[nodiscard]] QJsonObject history(const QString& chat_id) const {
        return aiHistoryLoadedMessage(chat_id, m_record.items(), {});
    }

    QStringList sent;
    QStringList decisions;
    int compactions{0};
    /// The names renameSession was given, in order.
    QStringList renames;
    bool keeps_no_name{false};
    /// A send is admitted at once, the way a send that reaches a request at once is: the
    /// session's turnStarted, messageAdmitted and user row reach the page before the controller
    /// posts its turnAccepted.
    bool admit_on_send{false};
    /// A send starts a turn that runs until it is stopped, then ends completion_after_stop_ms
    /// after the first Stop (a command it waits for).
    bool open_until_stopped{false};
    int completion_after_stop_ms{0};
    int stops{0};
    /// A send starts turn t1 as the engine does (turnStarted, the user row u1, messageAdmitted)
    /// and holds it: the test plays the rest with emitNow, no timer.
    bool admit_and_hold{false};
    /// Events the record refused (the scripted turns that play only some of a turn's events).
    int refused_records{0};

private:
    /// Keeps @p event in the record, then sends it on, as the engine folds its events before the
    /// page sees them.
    void play(const AiAgentEvent& event) {
        if (!m_record.apply(event)) {
            ++refused_records;
        }
        if (m_sink) {
            m_sink(event);
        }
    }
    void later(int step, const AiAgentEvent& event) {
        QTimer::singleShot(step * kTurnStepMs, &m_timers, [this, event] { play(event); });
    }
    static AiTranscriptItem item(const char* id, QLatin1StringView kind, QLatin1StringView status) {
        AiTranscriptItem item;
        item.item_id = QLatin1String(id);
        item.kind = QString(kind);
        item.status = QString(status);
        item.turn_id = QStringLiteral("t1");
        return item;
    }
    void admitAndHold(const QString& text) {
        emitNow(AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
        AiTranscriptItem user = item("u1", kAiItemKindUserMessage, kAiItemStatusCompleted);
        user.text = text;
        emitNow(AiItemStartedEvent{.item = user});
        emitNow(AiMessageAdmittedEvent{.user_message_id = QStringLiteral("u1")});
    }
    void playAdmittedTurn(const QString& text, int turn) {
        const QString turn_id = QStringLiteral("t%1").arg(turn);
        const QByteArray user_id = QStringLiteral("u%1").arg(turn).toLatin1();
        const QByteArray reply_id = QStringLiteral("a%1").arg(turn).toLatin1();
        emitNow(AiTurnStartedEvent{.turn_id = turn_id});
        emitNow(AiMessageAdmittedEvent{.user_message_id = QString::fromLatin1(user_id)});
        AiTranscriptItem user =
            item(user_id.constData(), kAiItemKindUserMessage, kAiItemStatusCompleted);
        user.text = text;
        user.turn_id = turn_id;
        emitNow(AiItemStartedEvent{.item = user});
        int step = 0;
        AiTranscriptItem reply =
            item(reply_id.constData(), kAiItemKindAgentMessage, kAiItemStatusCompleted);
        reply.text = QLatin1String(kReply);
        reply.turn_id = turn_id;
        later(++step, AiItemCompletedEvent{.item = reply});
        later(++step,
              AiTurnCompletedEvent{.turn_id = turn_id,
                                   .terminal = QString(kAiTurnTerminalCompleted),
                                   .reason = {},
                                   .error_kind = {},
                                   .duration_ms = {}});
    }
    void playTurn(const QString& text) {
        int step = 0;
        later(++step, AiTurnStartedEvent{.turn_id = QStringLiteral("t1")});
        AiTranscriptItem user = item("u1", kAiItemKindUserMessage, kAiItemStatusCompleted);
        user.text = text;
        later(++step, AiItemCompletedEvent{.item = user});
        AiTranscriptItem tool = item("c1", kAiItemKindToolCall, kAiItemStatusInProgress);
        tool.tool = QStringLiteral("get_disk_health");
        tool.args = QStringLiteral("{\"disk\":0}");
        later(++step, AiItemStartedEvent{.item = tool});
        tool.status = QString(kAiItemStatusCompleted);
        tool.visible_output = QLatin1String(kToolOutput);
        later(++step, AiItemCompletedEvent{.item = tool});
        AiTranscriptItem reply = item("a1", kAiItemKindAgentMessage, kAiItemStatusInProgress);
        reply.text = QString();
        later(++step, AiItemStartedEvent{.item = reply});
        const QString full = QLatin1String(kReply);
        const qsizetype half = full.size() / 2;
        later(++step,
              AiTextDeltaEvent{.item_id = QStringLiteral("a1"),
                               .field = QString(kAiDeltaFieldText),
                               .delta = full.left(half)});
        later(++step,
              AiTextDeltaEvent{.item_id = QStringLiteral("a1"),
                               .field = QString(kAiDeltaFieldText),
                               .delta = full.mid(half)});
        reply.status = QString(kAiItemStatusCompleted);
        reply.text = full;
        later(++step, AiItemCompletedEvent{.item = reply});
        AiTranscriptItem command = item("c2", kAiItemKindToolCall, kAiItemStatusInProgress);
        command.tool = QStringLiteral("run_powershell");
        command.args = QStringLiteral("{\"command\":\"Repair-Volume -DriveLetter C -Scan\"}");
        later(++step, AiItemStartedEvent{.item = command});
        later(++step, approval());
    }
    static AiApprovalRequestedEvent approval() {
        AiApprovalRequestedEvent event;
        event.approval_id = QStringLiteral("ap1");
        event.item_id = QStringLiteral("c2");
        event.tool_name = QStringLiteral("run_powershell");
        event.raw_args = QStringLiteral("{\"command\":\"Repair-Volume -DriveLetter C -Scan\"}");
        event.requirement_id = {.approval_id = QStringLiteral("ap1"), .source_index = 0};
        event.subject.kind = QStringLiteral("command");
        event.subject.command = QStringLiteral("Repair-Volume -DriveLetter C -Scan");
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

    EventSink m_sink;
    /// What this session emitted, folded as the engine folds its own (activeTurnId, history).
    AiConversation m_record;
    bool m_stop_scheduled{false};
    /// The admitted sends so far (admit_on_send): the next is turn t<n+1>.
    int m_admitted_turns{0};
    /// The context of every scripted step: a step still pending when the session goes dies with
    /// it (destroyed first, as the last member), never firing on a session that is gone.
    QObject m_timers;
};

/// A shown window holding the chat, as the AI panel will.
/// Members go in reverse: the chat first (its controller lets go of the session), then the
/// window, then the session, which must outlive the chat.
struct ChatHost {
    std::unique_ptr<TurnSession> session;
    std::unique_ptr<QWidget> window;
    std::unique_ptr<AiChatWebView> chat;
};

ChatHost makeChat(AiChatControllerOptions options = aiChatDefaultOptions()) {
    ChatHost host;
    host.session = std::make_unique<TurnSession>();
    host.window = std::make_unique<QWidget>();
    host.window->resize(kWindowWidth, kWindowHeight);
    auto* layout = new QVBoxLayout(host.window.get());
    layout->setContentsMargins(QMargins());
    host.chat = createAiChatWebView(host.session.get(), std::move(options), host.window.get());
    layout->addWidget(host.chat.get());
    host.window->show();
    return host;
}

QWebEngineView* engineView(const ChatHost& host) {
    return host.chat->findChild<QWebEngineView*>();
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

QString pageText(const ChatHost& host) {
    return runInPage(engineView(host)->page(), QStringLiteral("document.body.innerText"))
        .toString();
}

bool pageHas(const ChatHost& host, const char* selector) {
    return runInPage(
               engineView(host)->page(),
               QStringLiteral("document.querySelector('%1') !== null").arg(QLatin1String(selector)))
        .toBool();
}

QColor pixelAt(QWebEngineView* view, int x, int y) {
    const QImage image = view->grab().toImage();
    const qreal ratio = image.devicePixelRatio();
    return image.pixelColor(static_cast<int>(x * ratio), static_cast<int>(y * ratio));
}

bool closeTo(const QColor& seen, const QColor& wanted) {
    return qAbs(seen.red() - wanted.red()) <= kColorTolerance &&
           qAbs(seen.green() - wanted.green()) <= kColorTolerance &&
           qAbs(seen.blue() - wanted.blue()) <= kColorTolerance;
}

/// The page's left and right edges, half way down: where it meets the panel.
bool edgesAre(QWebEngineView* view, const QColor& wanted) {
    const QSize size = view->size();
    const int middle = size.height() / 2;
    return closeTo(pixelAt(view, kEdgeInset, middle), wanted) &&
           closeTo(pixelAt(view, size.width() - kEdgeInset - 1, middle), wanted);
}

/// Every visible control of the composer that overlaps another (each pair once), as text.
constexpr auto kOverlapScript = R"JS((function () {
  const area = document.querySelector('textarea');
  if (!area) { return JSON.stringify({error: 'no composer'}); }
  let box = area;
  for (let up = 0; up < 6 && box.parentElement; ++up) { box = box.parentElement; }
  const shown = (e) => { const r = e.getBoundingClientRect(); const s = getComputedStyle(e);
    return r.width > 0 && r.height > 0 && s.visibility !== 'hidden' && s.display !== 'none'; };
  const leaves = [...box.querySelectorAll('button, textarea, input, select, [role=button]')]
    .concat([...box.querySelectorAll('*')].filter((e) => e.children.length === 0 &&
      e.textContent.trim().length > 0 && !e.closest('button, [role=button]')))
    .filter(shown);
  const label = (e) => (e.getAttribute('aria-label') || e.textContent.trim()).slice(0, 30);
  const name = (e) => e.tagName + ' "' + label(e) + '"';
  const overlaps = [];
  for (let i = 0; i < leaves.length; ++i) {
    for (let j = i + 1; j < leaves.length; ++j) {
      const a = leaves[i], b = leaves[j];
      if (a.contains(b) || b.contains(a)) { continue; }
      const p = a.getBoundingClientRect(), q = b.getBoundingClientRect();
      const w = Math.min(p.right, q.right) - Math.max(p.left, q.left);
      const h = Math.min(p.bottom, q.bottom) - Math.max(p.top, q.top);
      if (w > 1 && h > 1) { overlaps.push(name(a) + ' x ' + name(b)); }
    }
  }
  const buttons = leaves.filter((e) => e.matches('button, [role=button]')).length;
  return JSON.stringify({buttons: buttons, controls: leaves.length, overlaps: overlaps});
})())JS";

/// Every visible control of the page and whether it has an accessible name, as text.
constexpr auto kNamesScript = R"JS((function () {
  const selector = 'button, [role=button], a[href], input, textarea, select, [role=checkbox], ' +
    '[role=menuitem], [role=tab], [role=switch], [role=combobox], [role=option], ' +
    '[tabindex]:not([tabindex="-1"])';
  const shown = (e) => { const r = e.getBoundingClientRect(); const s = getComputedStyle(e);
    return r.width > 0 && r.height > 0 && s.visibility !== 'hidden' && s.display !== 'none'; };
  const byIds = (e) => (e.getAttribute('aria-labelledby') || '').split(/\s+/).filter((id) => id)
    .map((id) => { const l = document.getElementById(id); return l ? l.textContent : ''; })
    .join(' ');
  const labelOf = (e) => e.labels && e.labels.length ? e.labels[0].textContent : '';
  const altOf = (e) => [...e.querySelectorAll('img[alt], svg[aria-label]')]
    .map((i) => i.getAttribute('alt') || i.getAttribute('aria-label')).join(' ');
  const nameOf = (e) => [byIds(e), e.getAttribute('aria-label') || '', labelOf(e),
    e.tagName === 'TEXTAREA' || e.tagName === 'INPUT' ? '' : e.textContent, altOf(e),
    e.getAttribute('title') || '', e.getAttribute('placeholder') || '']
    .map((s) => (s || '').trim()).find((s) => s.length > 0) || '';
  const controls = [...document.querySelectorAll(selector)].filter(shown);
  const unnamed = controls.filter((e) => nameOf(e) === '')
    .map((e) => e.tagName + ' ' + (e.className || '') + ' ' + e.outerHTML.slice(0, 80));
  return JSON.stringify({controls: controls.length, unnamed: unnamed});
})())JS";

/// The empty state's brand mark and its row (CSS pixels), as text.
constexpr auto kMarkScript = R"JS((function () {
  const mark = document.querySelector('.empty-state img.host-mark');
  if (!mark) { return JSON.stringify({error: 'no mark'}); }
  const box = mark.getBoundingClientRect();
  const row = mark.closest('.brand') || mark;
  const rowBox = row.getBoundingClientRect();
  return JSON.stringify({complete: mark.complete, natural: mark.naturalWidth,
    alt: mark.getAttribute('alt'), name: row.innerText.trim(),
    x: box.left, y: box.top, w: box.width, h: box.height,
    rx: rowBox.left, ry: rowBox.top, rw: rowBox.width, rh: rowBox.height});
})())JS";

QJsonObject markInPage(const ChatHost& host) {
    return QJsonDocument::fromJson(
               runInPage(engineView(host)->page(), QLatin1String(kMarkScript)).toString().toUtf8())
        .object();
}

double field(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toDouble();
}

/// How many elements match @p selector (no single quote in it, as in pageHas).
int countInPage(const ChatHost& host, const QString& selector) {
    return runInPage(engineView(host)->page(),
                     QStringLiteral("document.querySelectorAll('%1').length").arg(selector))
        .toInt();
}

/// The text of the first element matching @p selector; empty when there is none.
QString textInPage(const ChatHost& host, const QString& selector) {
    return runInPage(engineView(host)->page(),
                     QStringLiteral("(function () { const e = document.querySelector('%1'); "
                                    "return e ? e.textContent : ''; })()")
                         .arg(selector))
        .toString();
}

/// The chat the sessionInfo cases tell the page is open, and the model their catalog holds.
constexpr auto kCardChatId = "chat-1";
constexpr auto kCatalogModelId = "claude-test-model";
constexpr auto kCatalogModelLabel = "Claude Test Model";

/// The real registry's openQuestions message (H5's aiOpenQuestionsMessageJson) for chat
/// @p chat_id, holding one waiting card.
QJsonObject openQuestionsOf(const char* chat_id) {
    AiOpenQuestion card;
    card.user_input_id = QStringLiteral("q1");
    card.session_id = QLatin1String(chat_id);
    card.item_id = QStringLiteral("i1");
    card.turn_id = QStringLiteral("t1");
    card.questions = {AiQuestion{
        .id = QStringLiteral("disk"),
        .header = QStringLiteral("Disk"),
        .question = QStringLiteral("Which disk?"),
        .selection = AiQuestionSelection{.mode = QStringLiteral("single"),
                                         .min_selections = 1,
                                         .max_selections = 1},
        .options = {AiQuestionOption{.label = QStringLiteral("C:"), .description = std::nullopt},
                    AiQuestionOption{.label = QStringLiteral("D:"), .description = std::nullopt}},
    }};
    card.key = QStringLiteral("q1#1");
    card.state = AiOpenQuestionState::Waiting;
    card.asked_at_ms = 1'764'000'000'000;
    return aiOpenQuestionsMessageJson(
        AiOpenQuestionsSnapshot{.session_id = QLatin1String(chat_id), .questions = {card}});
}

/// A catalog of one provider and one model, chosen.
AiChatSelectionCatalog oneModelCatalog() {
    AiChatSelectionCatalog catalog;
    catalog.providers = {AiChatProviderChoice{.id = QStringLiteral("anthropic"),
                                              .label = QStringLiteral("Anthropic"),
                                              .is_local = false}};
    AiChatModelChoice model;
    model.provider_id = QStringLiteral("anthropic");
    model.model_id = QLatin1String(kCatalogModelId);
    model.label = QLatin1String(kCatalogModelLabel);
    model.is_default = true;
    catalog.models = {model};
    catalog.selection.provider_id = QStringLiteral("anthropic");
    catalog.selection.model_id = QLatin1String(kCatalogModelId);
    return catalog;
}

/// What the context meter says: its text and its accessible name.
QString meterSays(const ChatHost& host) {
    return runInPage(engineView(host)->page(),
                     QStringLiteral("(function () { const e = document.querySelector("
                                    "'button.context-meter'); return e ? e.textContent + ' | ' + "
                                    "(e.getAttribute('aria-label') || '') : ''; })()"))
        .toString();
}

/// Clicks the middle of the first element matching @p selector with the real mouse, as a user
/// does (the page's own hit testing decides what is clicked); false when it is not on screen.
/// How many of the transcript's notices say @p text (a repeat merges into one with a badge).
int noticesSaying(const ChatHost& host, const char* text) {
    return runInPage(engineView(host)->page(),
                     QStringLiteral("[...document.querySelectorAll('li.notice')]"
                                    ".filter((e) => e.textContent.includes('%1')).length")
                         .arg(QLatin1String(text)))
        .toInt();
}

/// The ids of the elements whose id starts with @p prefix, with the prefix cut off, in page order.
QStringList idsInPage(const ChatHost& host, const QString& prefix) {
    const QString script = QStringLiteral(
                               "JSON.stringify([...document.querySelectorAll('[id^=\"%1\"]')]"
                               ".map((e) => e.id.slice(%2)))")
                               .arg(prefix)
                               .arg(prefix.size());
    QStringList ids;
    const QJsonArray found =
        QJsonDocument::fromJson(runInPage(engineView(host)->page(), script).toString().toUtf8())
            .array();
    for (const QJsonValue& id : found) {
        ids.append(id.toString());
    }
    return ids;
}

/// The page's own rows of the "/" palette, and what each posts to the host (a page-to-host
/// message type; empty: the row acts in the page only). The row ids are the bundle's.
struct MenuRow {
    const char* id;
    const char* posts;
};
constexpr std::array kMenuRows{
    MenuRow{"clear", "clearConversation"},
    MenuRow{"permissionMode", "hostModeSelected"},
    MenuRow{"compact", "compact"},
    MenuRow{"showReport", "runReport"},
    MenuRow{"clearCommand", "clearConversation"},
    MenuRow{"instructions", "hostAction"},
    MenuRow{"selection:provider", "selectionChanged"},
    MenuRow{"selection:model", "selectionChanged"},
    MenuRow{"selection:effort", "selectionChanged"},
    MenuRow{"selection:thinking", "selectionChanged"},
    MenuRow{"selection:addProvider", "openAccounts"},
};

/// A palette row id with a catalog entry's own id folded to its row kind
/// ("selection:model:<id>" is "selection:model").
QString foldedRowId(const QString& id) {
    const QStringList parts = id.split(QLatin1Char(':'));
    if (parts.size() > 2 && parts.first() == QLatin1String("selection")) {
        return parts.at(0) + QLatin1Char(':') + parts.at(1);
    }
    return id;
}

bool clickInPage(const ChatHost& host, const QString& selector) {
    QWebEngineView* view = engineView(host);
    const QString script =
        QStringLiteral(
            "(function () { const e = document.querySelector('%1'); "
            "if (!e) { return '{}'; } const r = e.getBoundingClientRect(); "
            "return JSON.stringify({x: r.left + r.width / 2, y: r.top + r.height / 2, "
            "w: r.width, h: r.height}); })()")
            .arg(selector);
    const QJsonObject box =
        QJsonDocument::fromJson(runInPage(view->page(), script).toString().toUtf8()).object();
    if (field(box, "w") <= 0 || field(box, "h") <= 0) {
        return false;
    }
    // CSS pixels times the page zoom are the view's own coordinates.
    const qreal zoom = view->page()->zoomFactor();
    const QPoint point(qRound(field(box, "x") * zoom), qRound(field(box, "y") * zoom));
    QTest::mouseClick(view->focusProxy(), Qt::LeftButton, Qt::NoModifier, point);
    return true;
}

bool isControl(QAccessible::Role role) {
    static constexpr auto kControls = std::to_array<QAccessible::Role>({
        QAccessible::Button,
        QAccessible::CheckBox,
        QAccessible::RadioButton,
        QAccessible::ComboBox,
        QAccessible::EditableText,
        QAccessible::Link,
        QAccessible::MenuItem,
        QAccessible::PageTab,
        QAccessible::SpinBox,
        QAccessible::Slider,
    });
    return std::ranges::find(kControls, role) != kControls.end();
}

/// Walks the accessibility tree under @p node: counts every node and lists unnamed controls.
void walk(QAccessibleInterface* node, int depth, int& count, QStringList& unnamed) {
    if (node == nullptr || depth > kMaxAccessibleDepth) {
        return;
    }
    ++count;
    const QAccessible::Role role = node->role();
    if (isControl(role) && node->text(QAccessible::Name).trimmed().isEmpty() &&
        !node->state().invisible) {
        unnamed.append(QStringLiteral("role %1 value '%2' description '%3'")
                           .arg(static_cast<int>(role))
                           .arg(node->text(QAccessible::Value).left(40),
                                node->text(QAccessible::Description).left(40)));
    }
    for (int index = 0; index < node->childCount(); ++index) {
        walk(node->child(index), depth + 1, count, unnamed);
    }
}

/// The shots folder (SAK_UI1_SHOTS_DIR), or empty when no shots are asked for.
QString shotsFolder() {
    return qEnvironmentVariable("SAK_UI1_SHOTS_DIR");
}

void saveShot(const QPixmap& pixmap, const QString& name) {
    const QString folder = shotsFolder();
    if (folder.isEmpty()) {
        return;
    }
    QDir().mkpath(folder);
    const bool dark = sak::ui::usingDarkUiTheme();
    const QString file = QDir(folder).filePath(
        QStringLiteral("%1-%2.png")
            .arg(name, dark ? QStringLiteral("dark") : QStringLiteral("light")));
    QVERIFY2(pixmap.save(file), qPrintable(file));
}

/// The brand row at the run's device pixels, 1:1 and zoomed (no smoothing), for the shots.
void saveBrandShots(const ChatHost& host) {
    if (shotsFolder().isEmpty()) {
        return;
    }
    QWebEngineView* view = engineView(host);
    const QJsonObject mark = markInPage(host);
    QVERIFY2(!mark.contains(QStringLiteral("error")), "no brand mark to shoot");
    const qreal ratio = view->devicePixelRatioF();
    const QRectF row(field(mark, "rx") - kShotMarginCss,
                     field(mark, "ry") - kShotMarginCss,
                     field(mark, "rw") + 2 * kShotMarginCss,
                     field(mark, "rh") + 2 * kShotMarginCss);
    const QRect device(qRound(row.x() * ratio),
                       qRound(row.y() * ratio),
                       qRound(row.width() * ratio),
                       qRound(row.height() * ratio));
    const QImage crop = view->grab().toImage().copy(device);
    saveShot(QPixmap::fromImage(crop), QStringLiteral("brand-mark-1to1"));
    saveShot(QPixmap::fromImage(crop.scaled(
                 crop.size() * kShotZoom, Qt::IgnoreAspectRatio, Qt::FastTransformation)),
             QStringLiteral("brand-mark-zoom4"));
}

void setTheme(ui::AppThemeMode mode) {
    ui::applyWindows11Theme(*qApp, mode);
    QCoreApplication::processEvents();
}

}  // namespace

class AiChatPagesTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void handshake_mountsTheChatWithinItsDeadline();
    void scriptedTurn_reachesTheSessionAndRenders();
    void edge_isThePanelBackground_inBothThemes();
    void focusedComposer_hasOneRingInTheAccentColor();
    void scrollBars_areTheAppsOwnPill();
    void composer_overlapsNothing_at150();
    void accessibility_everyControlHasAName();
    void brand_markIsTheAppIcon_atItsDrawnSize();
    void contextMeter_click_compactsTheConversation();
    void slashCompact_compactsTheConversation();
    void slashList_isCompactReportClear();
    void paletteRows_postOnlyWhatTheHostHandles();
    void slashReport_writesTheOpenChatsReport();
    void instructionsRow_opensTheHostsInstructionDialog();
    void idleSend_admittedBeforeAccepted_leavesOneSettledRow();
    void slowStop_saysSoOnce_evenWhenPressedAgain();
    void fastStop_saysNothing();
    void sessionInfo_showsTheOpenChatsCards_andAnotherIdClearsThem();
    void sessionInfo_leavesTheContextMeterAsItWas();
    void sessionInfo_andTheCatalog_showTheCatalogsModel();
    void rename_headerTitle_reachesTheSession_andShowsTheName();
    void sessionSurfaces_onlyRenameShows();
    void rewindCode_hidesTheCodeRewindItems_whileForkAndRewindShow();
    void forkAndRewind_offeredByTheHost_reachIt_andTheCodeItemsStayHidden();
    void surfaceStateMidTurn_keepsTheTurnsStop_andTheGenerationAfterward();
    void retryMidTurn_keepsTheRunningTurnsStop_andAfterItEndsSend();
    void rendererStopped_noTurn_saysTheChatStopped_andRetryWorks();
    void rendererStopped_midTurn_retryShowsTheChatOnce_andStopStillStops();
    void refusals_leaveTheChatAsItIs();
    void historyPalette_offersNoArchiveAndNoSave_whileHistoryShows();
    void historyPalette_isHiddenWhereTheHostDoesNotOfferIt();
    void screens();

private:
    void waitReady(ChatHost& host);
    void focusComposer(ChatHost& host);
    void typeAndSend(ChatHost& host, const QString& text);
};

void AiChatPagesTest::waitReady(ChatHost& host) {
    QTRY_VERIFY_WITH_TIMEOUT(host.chat->stage() == AiChatWebView::Stage::Ready ||
                                 host.chat->stage() == AiChatWebView::Stage::Failed ||
                                 host.chat->stage() == AiChatWebView::Stage::Unavailable,
                             kLoadTimeoutMs);
    QVERIFY2(host.chat->stage() == AiChatWebView::Stage::Ready,
             qPrintable(host.chat->errorText() + QStringLiteral(" / ") + host.chat->errorDetail()));
    QVERIFY(engineView(host) != nullptr);
}

void AiChatPagesTest::focusComposer(ChatHost& host) {
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "textarea"), kPaintTimeoutMs);
    host.chat->controller()->focusComposer();
    QWidget* target = engineView(host)->focusProxy();
    QVERIFY(target != nullptr);
    target->setFocus();
    QTRY_VERIFY_WITH_TIMEOUT(
        runInPage(engineView(host)->page(),
                  QStringLiteral("document.activeElement && document.activeElement.tagName"))
                .toString() == QStringLiteral("TEXTAREA"),
        kPaintTimeoutMs);
}

void AiChatPagesTest::typeAndSend(ChatHost& host, const QString& text) {
    focusComposer(host);
    QWidget* target = engineView(host)->focusProxy();
    QTest::keyClicks(target, text);
    QTest::keyClick(target, Qt::Key_Return);
}

void AiChatPagesTest::handshake_mountsTheChatWithinItsDeadline() {
    ChatHost host = makeChat();
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Placeholder);
    waitReady(host);
    QCOMPARE(host.chat->controller()->state(), AiChatController::State::Ready);
    const AiChatControllerOptions options = aiChatDefaultOptions();
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(options.text.empty_state_hint),
                             kPaintTimeoutMs);
}

void AiChatPagesTest::scriptedTurn_reachesTheSessionAndRenders() {
    ChatHost host = makeChat();
    waitReady(host);
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->sent,
                              QStringList{QStringLiteral("Check the disk")},
                              kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(QLatin1String(kReply)), kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(QStringLiteral("get_disk_health")) ||
                                 pageText(host).contains(QLatin1String(kToolOutput)),
                             kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, ".approval"), kPaintTimeoutMs);
}

void AiChatPagesTest::edge_isThePanelBackground_inBothThemes() {
    setTheme(ui::AppThemeMode::Light);
    ChatHost host = makeChat();
    waitReady(host);
    QWebEngineView* view = engineView(host);
    QTRY_VERIFY_WITH_TIMEOUT(
        edgesAre(view, QColor(web_host::windowColor(web_host::ThemeMode::Light))), kPaintTimeoutMs);
    setTheme(ui::AppThemeMode::Dark);
    QTRY_VERIFY_WITH_TIMEOUT(
        edgesAre(view, QColor(web_host::windowColor(web_host::ThemeMode::Dark))), kPaintTimeoutMs);
    setTheme(ui::AppThemeMode::Light);
    QTRY_VERIFY_WITH_TIMEOUT(
        edgesAre(view, QColor(web_host::windowColor(web_host::ThemeMode::Light))), kPaintTimeoutMs);
}

// The page's own focus ring was black and stood 2 px outside the composer's border, a second frame
// around it (screen check, 2027-01-01). S.A.K.'s rules for the page put one ring on the border, in
// the accent color, in both themes.
void AiChatPagesTest::focusedComposer_hasOneRingInTheAccentColor() {
    const QString ring = QStringLiteral(R"JS((function () {
      const box = document.querySelector('.composer');
      if (!box || !box.matches(':focus-within')) { return ''; }
      const probe = document.createElement('span');
      probe.style.color = 'var(--ms-focus)';
      box.appendChild(probe);
      const accent = getComputedStyle(probe).color;
      probe.remove();
      const style = getComputedStyle(box);
      return [style.outlineOffset, style.outlineStyle, style.outlineColor === accent,
              accent].join(' | ');
    })())JS");
    for (const ui::AppThemeMode mode : {ui::AppThemeMode::Light, ui::AppThemeMode::Dark}) {
        setTheme(mode);
        ChatHost host = makeChat();
        waitReady(host);
        focusComposer(host);
        QString seen;
        QTRY_VERIFY_WITH_TIMEOUT(
            !(seen = runInPage(engineView(host)->page(), ring).toString()).isEmpty(),
            kPaintTimeoutMs);
        qInfo().noquote() << "composer ring:" << seen;
        QVERIFY2(seen.startsWith(QStringLiteral("-1px | solid | true | ")), qPrintable(seen));
    }
    setTheme(ui::AppThemeMode::Light);
}

// The command list's bar was Chromium's thick gray one with a filled triangle at either end (screen
// check, 2027-01-01). A box that always scrolls gives the bar's thickness away.
void AiChatPagesTest::scrollBars_areTheAppsOwnPill() {
    ChatHost host = makeChat();
    waitReady(host);
    const QString probe = QStringLiteral(R"JS((function () {
      const box = document.createElement('div');
      box.style.cssText = 'width: 100px; height: 100px; overflow: scroll';
      document.body.appendChild(box);
      const thumb = getComputedStyle(box, '::-webkit-scrollbar-thumb').backgroundColor;
      const seen = [box.offsetWidth - box.clientWidth, box.offsetHeight - box.clientHeight,
                    thumb !== 'rgba(0, 0, 0, 0)'].join(' | ');
      box.remove();
      return seen;
    })())JS");
    const QString expected = QStringLiteral("%1 | %1 | true").arg(ui::kUiScrollBarThickness);
    QTRY_COMPARE_WITH_TIMEOUT(runInPage(engineView(host)->page(), probe).toString(),
                              expected,
                              kPaintTimeoutMs);
}

void AiChatPagesTest::composer_overlapsNothing_at150() {
    ChatHost host = makeChat();
    waitReady(host);
    QWebEngineView* view = engineView(host);
    // At a 150 % display the page is laid out 1.5 times larger; on a run at 100 % the page zoom
    // makes the same layout.
    if (qAbs(view->devicePixelRatioF() - kZoom150) > kDprTolerance) {
        view->page()->setZoomFactor(kZoom150);
    }
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "textarea"), kPaintTimeoutMs);
    // Some text in the composer, as when the user types, then let the layout settle.
    focusComposer(host);
    QTest::keyClicks(view->focusProxy(), QStringLiteral("Draft that is not sent"));
    QTest::qWait(kTurnStepMs * 4);
    const QJsonObject found =
        QJsonDocument::fromJson(
            runInPage(view->page(), QLatin1String(kOverlapScript)).toString().toUtf8())
            .object();
    qInfo("composer at 150%%: %s", QJsonDocument(found).toJson(QJsonDocument::Compact).constData());
    QVERIFY2(!found.contains(QStringLiteral("error")),
             qPrintable(found.value(QStringLiteral("error")).toString()));
    QVERIFY(found.value(QStringLiteral("buttons")).toInt() >= 1);
    QCOMPARE(found.value(QStringLiteral("overlaps")).toArray(), QJsonArray());
}

void AiChatPagesTest::accessibility_everyControlHasAName() {
    ChatHost host = makeChat();
    waitReady(host);
    QWebEngineView* view = engineView(host);
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "textarea"), kPaintTimeoutMs);
    // What a screen reader is given: each control's accessible name, by the rules browsers
    // compute it from (aria-labelledby, aria-label, a label, the text, title, placeholder).
    const QJsonObject found =
        QJsonDocument::fromJson(
            runInPage(view->page(), QLatin1String(kNamesScript)).toString().toUtf8())
            .object();
    qInfo("controls: %s", QJsonDocument(found).toJson(QJsonDocument::Compact).constData());
    QVERIFY(found.value(QStringLiteral("controls")).toInt() >= kMinNamedControls);
    QCOMPARE(found.value(QStringLiteral("unnamed")).toArray(), QJsonArray());
    // The platform's own tree (UIA on a desktop): the offscreen platform the suites run on has
    // no platform accessibility, so this is reported, not asserted; a desktop run walks it.
    int count = 0;
    QStringList unnamed;
    walk(QAccessible::queryAccessibleInterface(view), 0, count, unnamed);
    qInfo("platform accessibility active: %d; nodes under the view: %d; unnamed: %s",
          QAccessible::isActive() ? 1 : 0,
          count,
          qPrintable(unnamed.join(QStringLiteral("; "))));
}

void AiChatPagesTest::brand_markIsTheAppIcon_atItsDrawnSize() {
    ChatHost host = makeChat();
    waitReady(host);
    QWebEngineView* view = engineView(host);
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, ".empty-state img.host-mark"), kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(markInPage(host).value(QStringLiteral("complete")).toBool(),
                             kPaintTimeoutMs);
    QTest::qWait(kTurnStepMs * 4);
    const QJsonObject mark = markInPage(host);
    qInfo("mark: %s", QJsonDocument(mark).toJson(QJsonDocument::Compact).constData());
    // The SVG with the icon in it decoded (an SVG the page cannot read has no natural width).
    QVERIFY(mark.value(QStringLiteral("natural")).toInt() > 0);
    // Decoration beside its name: the row's text names it.
    QCOMPARE(mark.value(QStringLiteral("alt")).toString(), QString());
    const AiChatControllerOptions options = aiChatDefaultOptions();
    const QString name = mark.value(QStringLiteral("name")).toString();
    QVERIFY2(name == options.profile.assistant_name || name == options.profile.product_name,
             qPrintable(name));
    // Drawn at the size its PNG was made for: the box's height in device pixels.
    const qreal ratio = view->devicePixelRatioF();
    const int side = qRound(kAiChatMarkCssPx * ratio);
    // The PNG was made for this display: the SVG's own size is the PNG's, in device pixels.
    QCOMPARE(mark.value(QStringLiteral("natural")).toInt(), side);
    QVERIFY2(qAbs(field(mark, "h") * ratio - side) <= 1.0,
             qPrintable(QStringLiteral("box %1 css px at %2, png %3")
                            .arg(field(mark, "h"))
                            .arg(ratio)
                            .arg(side)));
    // The icon's art is on screen: the square in the middle of the box is not the page.
    const QImage image = view->grab().toImage();
    const double left = field(mark, "x") + (field(mark, "w") - field(mark, "h")) / 2;
    const QRect square(qRound(left * ratio), qRound(field(mark, "y") * ratio), side, side);
    const QColor page = image.pixelColor(qRound((field(mark, "x") - kMarkBackgroundOffset) * ratio),
                                         qRound((field(mark, "y") + field(mark, "h") / 2) * ratio));
    int ink = 0;
    for (int y = square.top(); y <= square.bottom(); ++y) {
        for (int x = square.left(); x <= square.right(); ++x) {
            const QColor seen = image.pixelColor(x, y);
            if (qAbs(seen.red() - page.red()) > kMarkContrast ||
                qAbs(seen.green() - page.green()) > kMarkContrast ||
                qAbs(seen.blue() - page.blue()) > kMarkContrast) {
                ++ink;
            }
        }
    }
    qInfo("mark square %d x %d device px, %d drawn", side, side, ink);
    QVERIFY(ink * kMarkInkShare >= side * side);
}

void AiChatPagesTest::contextMeter_click_compactsTheConversation() {
    ChatHost host = makeChat();
    waitReady(host);
    // The meter is drawn once the session says how full the context is.
    host.session->emitNow(AiContextUsageEvent{.used_tokens = kContextUsedTokens,
                                              .window_tokens = kContextWindowTokens,
                                              .pressure = QStringLiteral("low")});
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.context-meter"), kPaintTimeoutMs);
    QVERIFY(clickInPage(host, QStringLiteral("button.context-meter")));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->compactions, 1, kPaintTimeoutMs);
    // A compaction, not a message.
    QVERIFY(host.session->sent.isEmpty());
}

void AiChatPagesTest::slashCompact_compactsTheConversation() {
    ChatHost host = makeChat();
    waitReady(host);
    focusComposer(host);
    QWidget* target = engineView(host)->focusProxy();
    QTest::keyClicks(target, QStringLiteral("/compact"));
    // The slash menu lists /compact first, highlighted; Enter picks it.
    QTRY_VERIFY_WITH_TIMEOUT(
        textInPage(host, QStringLiteral("#slash-option-0")).contains(QStringLiteral("compact")),
        kPaintTimeoutMs);
    QTest::keyClick(target, Qt::Key_Return);
    QTRY_COMPARE_WITH_TIMEOUT(host.session->compactions, 1, kPaintTimeoutMs);
    // Picked from the menu, not sent as the text "/compact".
    QVERIFY(host.session->sent.isEmpty());
}

// The chat UI bundle 0.18.2-sak.1: the "/" menu's slash entries are exactly /compact, /report and
// /clear, each one a row the host handles; /export is not offered (the host's report is /report).
void AiChatPagesTest::slashList_isCompactReportClear() {
    ChatHost host = makeChat();
    waitReady(host);
    focusComposer(host);
    QWidget* target = engineView(host)->focusProxy();
    // The slash menu lists the entries a typed "/<letter>" starts; every letter, unioned, is the
    // whole list. An entry's text starts with its name, in lower case, before its detail.
    static const QRegularExpression kName(QStringLiteral("^/?([a-z][a-z-]*)"));
    QStringList names;
    for (char letter = 'a'; letter <= 'z'; ++letter) {
        const QString draft = QStringLiteral("/") + QLatin1Char(letter);
        QTest::keyClick(target, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(target, Qt::Key_Backspace);
        QTest::keyClicks(target, draft);
        QTRY_COMPARE_WITH_TIMEOUT(runInPage(engineView(host)->page(),
                                            QStringLiteral("document.activeElement.value"))
                                      .toString(),
                                  draft,
                                  kPaintTimeoutMs);
        for (const QString& option : idsInPage(host, QStringLiteral("slash-option-"))) {
            const QString text =
                textInPage(host, QStringLiteral("#slash-option-%1").arg(option)).trimmed();
            const QRegularExpressionMatch name = kName.match(text);
            if (name.hasMatch() && !names.contains(name.captured(1))) {
                names.append(name.captured(1));
            }
        }
    }
    names.sort();
    QCOMPARE(names,
             (QStringList{
                 QStringLiteral("clear"), QStringLiteral("compact"), QStringLiteral("report")}));
}

// Every row of the "/" palette either acts in the page or posts a message the host's decoder
// handles (aiHandledPageMessageTypes); the report row is there and no export row is.
void AiChatPagesTest::paletteRows_postOnlyWhatTheHostHandles() {
    ChatHost host = makeChat();
    waitReady(host);
    focusComposer(host);
    QTest::keyClicks(engineView(host)->focusProxy(), QStringLiteral("/"));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "[id^=\"palette-row-\"]"), kPaintTimeoutMs);
    const QStringList rows = idsInPage(host, QStringLiteral("palette-row-"));
    const QStringList handled = aiHandledPageMessageTypes();
    for (const QString& row : rows) {
        const QString kind = foldedRowId(row);
        const auto known = std::ranges::find_if(kMenuRows, [&](const MenuRow& menu) {
            return kind == QLatin1String(menu.id);
        });
        QVERIFY2(known != kMenuRows.end(), qPrintable(QStringLiteral("unknown row ") + row));
        QVERIFY2(handled.contains(QLatin1String(known->posts)),
                 qPrintable(QStringLiteral("row %1 posts %2, which the host does not handle")
                                .arg(row, QLatin1String(known->posts))));
    }
    QVERIFY(rows.contains(QStringLiteral("showReport")));
    QVERIFY(!rows.contains(QStringLiteral("export")));
    QVERIFY(!rows.contains(QStringLiteral("exportJson")));
}

// "/report" picked from the slash menu reaches the host's report writer once, in its default
// format, and is not sent as a message.
void AiChatPagesTest::slashReport_writesTheOpenChatsReport() {
    auto reports = std::make_shared<int>(0);
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.write_report = [reports](AiReportFormat /*format*/) -> std::expected<QString, QString> {
        ++*reports;
        return std::unexpected(QStringLiteral("TEST: no chat folder"));
    };
    ChatHost host = makeChat(std::move(options));
    waitReady(host);
    focusComposer(host);
    QWidget* target = engineView(host)->focusProxy();
    QTest::keyClicks(target, QStringLiteral("/report"));
    QTRY_VERIFY_WITH_TIMEOUT(
        textInPage(host, QStringLiteral("#slash-option-0")).contains(QStringLiteral("report")),
        kPaintTimeoutMs);
    QTest::keyClick(target, Qt::Key_Return);
    QTRY_COMPARE_WITH_TIMEOUT(*reports, 1, kPaintTimeoutMs);
    QVERIFY(host.session->sent.isEmpty());
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Ready);
}

// The Instructions row (hostAction showMemory) is offered with the host's attachments and opens
// the host's own dialog for an instruction file; the page names no path.
void AiChatPagesTest::instructionsRow_opensTheHostsInstructionDialog() {
    auto asked = std::make_shared<QList<AiChatContextKind>>();
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.attachments = AiChatAttachmentHost{
        .choose =
            [asked](AiChatContextKind kind) {
                asked->append(kind);
                return QStringList{};
            },
        .add = [](const QString& /*path*/,
                  AiChatContextKind /*kind*/) -> std::expected<AiChatContextItem, QString> {
            return std::unexpected(QStringLiteral("TEST: nothing attached"));
        },
        .paste = [](const QByteArray& /*bytes*/) -> std::expected<AiChatContextItem, QString> {
            return std::unexpected(QStringLiteral("TEST: nothing pasted"));
        },
        .remove = [](const QString& /*id*/) -> std::expected<void, QString> { return {}; },
        .chat_id = [] { return QStringLiteral("chat-1"); },
        .admit_epoch =
            [](std::optional<qint64> /*page_epoch*/) { return AiChatEpochVerdict::Current; },
    };
    ChatHost host = makeChat(std::move(options));
    waitReady(host);
    focusComposer(host);
    QTest::keyClicks(engineView(host)->focusProxy(), QStringLiteral("/"));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "#palette-row-instructions"), kPaintTimeoutMs);
    QVERIFY(clickInPage(host, QStringLiteral("#palette-row-instructions")));
    QTRY_COMPARE_WITH_TIMEOUT(asked->size(), 1, kPaintTimeoutMs);
    QCOMPARE(asked->first(), AiChatContextKind::Instruction);
    QVERIFY(host.session->sent.isEmpty());
}

void AiChatPagesTest::idleSend_admittedBeforeAccepted_leavesOneSettledRow() {
    ChatHost host = makeChat();
    host.session->admit_on_send = true;
    waitReady(host);
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->sent,
                              QStringList{QStringLiteral("Check the disk")},
                              kPaintTimeoutMs);
    // The turn ends with its reply on the page.
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(QLatin1String(kReply)), kPaintTimeoutMs);
    // One user row, and it settled: none left sending or pending, not now and not a moment later.
    for (int pass = 0; pass < 2; ++pass) {
        QTRY_COMPARE_WITH_TIMEOUT(countInPage(host, QStringLiteral(".message-user")),
                                  1,
                                  kPaintTimeoutMs);
        QCOMPARE(countInPage(host,
                             QStringLiteral(".message-user.message-pending, "
                                            ".message-user.message-sending")),
                 0);
        QVERIFY(textInPage(host, QStringLiteral(".message-user"))
                    .contains(QStringLiteral("Check the disk")));
        QTest::qWait(kTurnStepMs * 4);
    }
}

void AiChatPagesTest::slowStop_saysSoOnce_evenWhenPressedAgain() {
    ChatHost host = makeChat();
    host.session->open_until_stopped = true;
    host.session->completion_after_stop_ms = kSlowStopMs;
    waitReady(host);
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    QVERIFY(clickInPage(host, QStringLiteral("button.send-button-stop")));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->stops, 1, kPaintTimeoutMs);
    // The turn is still ending past the delay: the page says so, once.
    QTRY_COMPARE_WITH_TIMEOUT(noticesSaying(host, kStoppingNotice), 1, kPaintTimeoutMs);
    QCOMPARE(countInPage(host, QStringLiteral("li.notice .notice-repeat")), 0);
    // Stop again while it still runs: the session hears it, the page says nothing more.
    QVERIFY(clickInPage(host, QStringLiteral("button.send-button-stop")));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->stops, 2, kPaintTimeoutMs);
    QTest::qWait(kAiChatStoppingNoticeDelayMs + kTurnStepMs * 4);
    QCOMPARE(noticesSaying(host, kStoppingNotice), 1);
    QCOMPARE(countInPage(host, QStringLiteral("li.notice .notice-repeat")), 0);
    // Then the turn ends, and the chat goes on.
    QTRY_VERIFY_WITH_TIMEOUT(!pageHas(host, "button.send-button-stop"), kSlowStopMs * 2);
    QCOMPARE(noticesSaying(host, kStoppingNotice), 1);
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Ready);
    QCOMPARE(host.chat->controller()->state(), AiChatController::State::Ready);
}

void AiChatPagesTest::fastStop_saysNothing() {
    ChatHost host = makeChat();
    host.session->open_until_stopped = true;
    host.session->completion_after_stop_ms = 0;
    waitReady(host);
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    QVERIFY(clickInPage(host, QStringLiteral("button.send-button-stop")));
    QTRY_VERIFY_WITH_TIMEOUT(!pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    // Past the delay, to be sure: no notice ever.
    QTest::qWait(kAiChatStoppingNoticeDelayMs * 2);
    QCOMPARE(noticesSaying(host, kStoppingNotice), 0);
    QCOMPARE(host.session->stops, 1);
}

// The page keys its open-question cards on the chat it was told is open (sessionInfo): the real
// registry's snapshot (aiOpenQuestionsMessageJson, the chat's id in it) shows no card on a page
// that was told no chat, shows its card once the page is told that chat, and a sessionInfo of
// another chat clears it.
void AiChatPagesTest::sessionInfo_showsTheOpenChatsCards_andAnotherIdClearsThem() {
    ChatHost host = makeChat();
    waitReady(host);
    const QJsonObject cards = openQuestionsOf(kCardChatId);
    host.chat->postOpenQuestions(cards);
    QTest::qWait(kTurnStepMs * 4);
    QCOMPARE(countInPage(host, QStringLiteral("[data-question-id]")), 0);

    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    host.chat->postOpenQuestions(cards);
    QTRY_VERIFY_WITH_TIMEOUT(countInPage(host, QStringLiteral("[data-question-id]")) > 0,
                             kPaintTimeoutMs);

    host.chat->postSessionInfo(QString(), QStringLiteral("another-chat"));
    QTRY_COMPARE_WITH_TIMEOUT(countInPage(host, QStringLiteral("[data-question-id]")),
                              0,
                              kPaintTimeoutMs);
}

// sessionInfo carries no contextLimit: the page's meter (it reads contextUsage) says the same
// before and after it.
void AiChatPagesTest::sessionInfo_leavesTheContextMeterAsItWas() {
    ChatHost host = makeChat();
    waitReady(host);
    host.session->emitNow(AiContextUsageEvent{.used_tokens = kContextUsedTokens,
                                              .window_tokens = kContextWindowTokens,
                                              .pressure = QStringLiteral("low")});
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.context-meter"), kPaintTimeoutMs);
    const QString before = meterSays(host);
    QVERIFY(!before.isEmpty());
    host.chat->postSessionInfo(QString(kCatalogModelId), QLatin1String(kCardChatId));
    QTest::qWait(kTurnStepMs * 4);
    QVERIFY(pageHas(host, "button.context-meter"));
    QCOMPARE(meterSays(host), before);
}

// The composer's model label is the catalog's choice (the page's hostProfile path), with the
// chat's sessionInfo carrying that same model.
void AiChatPagesTest::sessionInfo_andTheCatalog_showTheCatalogsModel() {
    ChatHost host = makeChat();
    waitReady(host);
    host.chat->postSessionInfo(QString(kCatalogModelId), QLatin1String(kCardChatId));
    host.chat->postSelectionCatalog(oneModelCatalog());
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(QLatin1String(kCatalogModelLabel)),
                             kPaintTimeoutMs);
}

// The header's rename in the real bundle: once the page knows the open chat (sessionInfo), its
// title is the rename button; a name typed there reaches the session, and the name it took (the
// session's own sessionNamed event) is the title.
void AiChatPagesTest::rename_headerTitle_reachesTheSession_andShowsTheName() {
    ChatHost host = makeChat();
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.header-title-button"), kPaintTimeoutMs);
    QVERIFY(clickInPage(host, QStringLiteral("button.header-title-button")));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "input.header-title-input"), kPaintTimeoutMs);
    QWidget* target = engineView(host)->focusProxy();
    QTest::keyClicks(target, QStringLiteral("Print spooler  "));
    QTest::keyClick(target, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(host.session->renames.size() == 1, kPaintTimeoutMs);
    QVERIFY2(host.session->renames.at(0).trimmed() == QStringLiteral("Print spooler"),
             qPrintable(host.session->renames.at(0)));
    QTRY_COMPARE_WITH_TIMEOUT(textInPage(host, QStringLiteral("h1.header-title")),
                              QStringLiteral("Print spooler"),
                              kPaintTimeoutMs);
}

// With the chat's id and canEditSessions known, the page shows the header's rename and nothing
// else of sessions: no history button, and a sent message's row offers no fork or rewind item
// (fork and rewind stay hidden until their own steps mount them).
void AiChatPagesTest::sessionSurfaces_onlyRenameShows() {
    ChatHost host = makeChat();
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.header-title-button"), kPaintTimeoutMs);
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(QLatin1String(kReply)), kPaintTimeoutMs * 3);
    // The scripted turn's last step (its approval card): nothing of it is left pending.
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, ".approval"), kPaintTimeoutMs);
    QCOMPARE(countInPage(host,
                         QStringLiteral("[title=\"Session History\"], "
                                        "[aria-label=\"Session History\"]")),
             0);
    // A user row's menu, when it has one at all (it may carry other actions), lists no session
    // item: open it and read it.
    if (countInPage(host, QStringLiteral("li.message-user .row-actions-button")) > 0) {
        QVERIFY(clickInPage(host, QStringLiteral("li.message-user .row-actions-button")));
        QTest::qWait(kTurnStepMs * 4);
    }
    const QString text = pageText(host);
    for (const char* item : {"Fork or Rewind",
                             "Fork Conversation",
                             "Rewind Conversation to Here",
                             "Rewind Code to Here",
                             "Fork and Rewind"}) {
        QVERIFY2(!text.contains(QLatin1String(item)), item);
    }
}

namespace {

/// The accessible names of the open menu's items, in order (empty when no menu is open).
QStringList menuItems(const ChatHost& host) {
    const QString labels =
        runInPage(engineView(host)->page(),
                  QStringLiteral(
                      "JSON.stringify([...document.querySelectorAll('[role=\"menuitem\"]')]"
                      ".map(e => e.getAttribute('aria-label') || ''))"))
            .toString();
    QStringList names;
    for (const QJsonValue name : QJsonDocument::fromJson(labels.toUtf8()).array()) {
        names.append(name.toString());
    }
    return names;
}

/// Clicks the open menu's item named @p label; false when there is none.
bool clickMenuItem(const ChatHost& host, const QString& label) {
    return runInPage(engineView(host)->page(),
                     QStringLiteral("(function () { const e = [...document.querySelectorAll("
                                    "'[role=\"menuitem\"]')].find(i => i.getAttribute('aria-label')"
                                    " === '%1'); if (!e) { return false; } e.click(); return true; "
                                    "})()")
                         .arg(label))
        .toBool();
}

}  // namespace

// 0.18.2-sak.3's host hide word rewindCode (kept in the host's hidden list): with fork and rewind
// shown and a chat open (sessionInfo), the user message's menu opens and offers "Fork
// Conversation" and, under Rewind, "Rewind Conversation to Here", but never "Fork and Rewind" nor
// "Rewind Code to Here", the two items that send rewindCode. The page took the profile with the
// word (no hostProfile refusal: it mounted and its menu follows the word).
void AiChatPagesTest::rewindCode_hidesTheCodeRewindItems_whileForkAndRewindShow() {
    // The host's own list with only fork and rewind taken out: rewindCode stays as the host has it.
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.profile.hidden_surfaces.removeAll(QStringLiteral("fork"));
    options.profile.hidden_surfaces.removeAll(QStringLiteral("rewind"));
    ChatHost host = makeChat(std::move(options));
    host.session->admit_on_send = true;
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(QLatin1String(kReply)), kPaintTimeoutMs);
    // The positive control: the sent message has its menu, it opens, and fork is offered.
    QTRY_COMPARE_WITH_TIMEOUT(
        countInPage(host, QStringLiteral(".message-user.message-sent .row-actions-button")),
        1,
        kPaintTimeoutMs);
    QVERIFY(
        runInPage(engineView(host)->page(),
                  QStringLiteral("(function () { const b = document.querySelector("
                                 "'.message-user .row-actions-button'); if (!b) { return false; "
                                 "} b.click(); return true; })()"))
            .toBool());
    QTRY_VERIFY_WITH_TIMEOUT(menuItems(host).contains(QStringLiteral("Fork Conversation")),
                             kPaintTimeoutMs);
    QVERIFY2(!menuItems(host).contains(QStringLiteral("Fork and Rewind")),
             qPrintable(menuItems(host).join(QStringLiteral(" | "))));
    QVERIFY(clickMenuItem(host, QStringLiteral("Rewind")));
    QTRY_VERIFY_WITH_TIMEOUT(
        menuItems(host).contains(QStringLiteral("Rewind Conversation to Here")), kPaintTimeoutMs);
    QVERIFY2(!menuItems(host).contains(QStringLiteral("Rewind Code to Here")),
             qPrintable(menuItems(host).join(QStringLiteral(" | "))));
    // Checked last, so a host list without the word fails on the menu above, not here.
    QVERIFY(aiChatDefaultOptions().profile.hidden_surfaces.contains(QStringLiteral("rewindCode")));
}

namespace {

/// Opens the last sent user message's menu; false when it has none.
bool openLastUserRowMenu(const ChatHost& host) {
    return runInPage(engineView(host)->page(),
                     QStringLiteral("(function () { const all = document.querySelectorAll("
                                    "'.message-user .row-actions-button'); if (all.length === 0) "
                                    "{ return false; } all[all.length - 1].click(); return true; "
                                    "})()"))
        .toBool();
}

}  // namespace

// H6 (ij): fork and rewind as the host offers them (its fork_session and rewind_conversation, no
// hide list edited by hand): the second sent message's menu offers "Fork Conversation" and, under
// Rewind, "Rewind Conversation to Here", never the two rewindCode items. Each reaches the host
// with the turn before it (the bundle starts a fresh chat for the first message instead), and a
// rewind's card text comes back into the composer (restoreDraft).
void AiChatPagesTest::forkAndRewind_offeredByTheHost_reachIt_andTheCodeItemsStayHidden() {
    auto forks = std::make_shared<QList<std::optional<QString>>>();
    auto rewinds = std::make_shared<QList<AiRewindRequest>>();
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.fork_session =
        [forks](const std::optional<QString>& last_turn_id,
                std::optional<qint64> /*epoch*/) -> std::expected<void, QString> {
        forks->append(last_turn_id);
        return {};
    };
    options.rewind_conversation =
        [rewinds](const AiRewindRequest& request,
                  std::optional<qint64> /*epoch*/) -> std::expected<QString, QString> {
        rewinds->append(request);
        return request.text;
    };
    ChatHost host = makeChat(std::move(options));
    host.session->admit_on_send = true;
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_COMPARE_WITH_TIMEOUT(
        countInPage(host, QStringLiteral(".message-user.message-sent .row-actions-button")),
        1,
        kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(!pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    typeAndSend(host, QStringLiteral("Check the printer"));
    QTRY_COMPARE_WITH_TIMEOUT(
        countInPage(host, QStringLiteral(".message-user.message-sent .row-actions-button")),
        2,
        kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(!pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);

    QVERIFY(openLastUserRowMenu(host));
    QTRY_VERIFY_WITH_TIMEOUT(menuItems(host).contains(QStringLiteral("Fork Conversation")),
                             kPaintTimeoutMs);
    QVERIFY2(!menuItems(host).contains(QStringLiteral("Fork and Rewind")),
             qPrintable(menuItems(host).join(QStringLiteral(" | "))));
    QVERIFY(clickMenuItem(host, QStringLiteral("Fork Conversation")));
    QTRY_COMPARE_WITH_TIMEOUT(forks->size(), qsizetype{1}, kPaintTimeoutMs);
    QCOMPARE(forks->at(0), std::optional<QString>(QStringLiteral("t1")));

    QTRY_VERIFY_WITH_TIMEOUT(menuItems(host).isEmpty(), kPaintTimeoutMs);
    QVERIFY(openLastUserRowMenu(host));
    QTRY_VERIFY_WITH_TIMEOUT(menuItems(host).contains(QStringLiteral("Rewind")), kPaintTimeoutMs);
    QVERIFY(clickMenuItem(host, QStringLiteral("Rewind")));
    QTRY_VERIFY_WITH_TIMEOUT(
        menuItems(host).contains(QStringLiteral("Rewind Conversation to Here")), kPaintTimeoutMs);
    QVERIFY2(!menuItems(host).contains(QStringLiteral("Rewind Code to Here")),
             qPrintable(menuItems(host).join(QStringLiteral(" | "))));
    QVERIFY(clickMenuItem(host, QStringLiteral("Rewind Conversation to Here")));
    QTRY_COMPARE_WITH_TIMEOUT(rewinds->size(), qsizetype{1}, kPaintTimeoutMs);
    const AiRewindRequest& rewind = rewinds->at(0);
    QCOMPARE(rewind.source_session_id, QString::fromLatin1(kCardChatId));
    QCOMPARE(rewind.item_id, QStringLiteral("u2"));
    QCOMPARE(rewind.turn_id, QStringLiteral("t2"));
    QCOMPARE(rewind.last_turn_id, std::optional<QString>(QStringLiteral("t1")));
    QCOMPARE(rewind.text, QStringLiteral("Check the printer"));
    QTRY_COMPARE_WITH_TIMEOUT(runInPage(engineView(host)->page(),
                                        QStringLiteral("document.querySelector('textarea').value"))
                                  .toString(),
                              QStringLiteral("Check the printer"),
                              kPaintTimeoutMs);
}

// The page takes its running turn (activeTurnId) from surfaceState, and the host posts it again
// while a turn runs (on a page's ready, a view bound later): it carries the running turn, so the
// page's Stop stays; the turn then ends normally, and the page keeps the host's attachment
// generation afterward (the state it saves once idle carries it). The web host refuses every
// navigation after the initial load, so a page never reloads in place: a Retry makes a new
// controller and a page that starts from its saved, idle state.
void AiChatPagesTest::surfaceStateMidTurn_keepsTheTurnsStop_andTheGenerationAfterward() {
    constexpr qint64 kGeneration = 5;
    auto saved = std::make_shared<QJsonValue>();
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.save_state = [saved](const QJsonValue& state) {
        *saved = state;
    };
    ChatHost host = makeChat(std::move(options));
    host.session->open_until_stopped = true;
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    typeAndSend(host, QStringLiteral("Check the disk"));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);

    host.chat->postSurfaceState(QLatin1String(kCardChatId), kGeneration);
    QTest::qWait(kTurnStepMs * 4);
    QVERIFY(pageHas(host, "button.send-button-stop"));

    host.session->emitNow(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                               .terminal = QString(kAiTurnTerminalCompleted),
                                               .reason = {},
                                               .error_kind = {},
                                               .duration_ms = {}});
    QTRY_VERIFY_WITH_TIMEOUT(!pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(
        static_cast<qint64>(
            saved->toObject().value(QStringLiteral("attachmentEpoch")).toDouble(-1)),
        kGeneration,
        kPaintTimeoutMs * 3);
}

namespace {

/// The message the Retry case's turn sends.
constexpr auto kRetryAsk = "Check the disk";

/// Fails the page the way a broken handshake does, said by the page's own world on its own event:
/// a second ready, which the controller refuses, so the view shows its error and Retry.
void failThePage(const ChatHost& host) {
    runInPage(engineView(host)->page(),
              QStringLiteral("document.dispatchEvent(new CustomEvent('%1', "
                             "{ detail: '{\"type\":\"ready\"}' }));")
                  .arg(QLatin1String(web_host::kPageToHostEvent)));
    QTRY_COMPARE_WITH_TIMEOUT(host.chat->stage(), AiChatWebView::Stage::Failed, kPaintTimeoutMs);
}

/// Presses the view's own Retry button.
void pressRetry(const ChatHost& host) {
    QPushButton* retry = nullptr;
    for (QPushButton* button : host.chat->findChildren<QPushButton*>()) {
        if (button->text() == QStringLiteral("Retry") && button->isVisible()) {
            retry = button;
        }
    }
    QVERIFY2(retry != nullptr, "The failed chat shows no Retry");
    QTest::mouseClick(retry, Qt::LeftButton);
}

/// Whether the page shows the turn's message once (one user row, holding it) and @p reply exactly
/// once: neither missing nor shown twice.
bool showsEachOnce(const ChatHost& host, const QString& reply) {
    return countInPage(host, QStringLiteral(".message-user")) == 1 &&
           textInPage(host, QStringLiteral(".message-user")).contains(QLatin1String(kRetryAsk)) &&
           pageText(host).count(reply) == 1;
}

/// The Retry case's reply: agent message a1 of turn t1, with @p status and @p text.
AiTranscriptItem retryReply(QLatin1StringView status, const QString& text) {
    AiTranscriptItem item;
    item.item_id = QStringLiteral("a1");
    item.kind = QString(kAiItemKindAgentMessage);
    item.status = QString(status);
    item.turn_id = QStringLiteral("t1");
    item.text = text;
    return item;
}

}  // namespace

// A Retry while a turn runs (the page failed under it): the new page shows the chat as the session
// holds it, the turn's own message and its reply each once (a part of the reply streamed while no
// page was there), and then the turn's Stop, which stays until the turn ends on it. A Retry after
// the turn ended (once the page's save holds the reply) shows Send, with the reply. The turn is
// held by the test, never by a timer.
void AiChatPagesTest::retryMidTurn_keepsTheRunningTurnsStop_andAfterItEndsSend() {
    constexpr qint64 kGeneration = 2;
    const QString reply = QLatin1String(kReply);
    const qsizetype half = reply.size() / 2;
    auto session_of = std::make_shared<TurnSession*>(nullptr);
    auto saved = std::make_shared<QJsonValue>();
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.save_state = [saved](const QJsonValue& state) {
        *saved = state;
    };
    // As AiChatSessionHost binds it: the open chat as its session holds it now.
    options.open_chat_history = [session_of]() -> std::optional<QJsonObject> {
        if (*session_of == nullptr) {
            return std::nullopt;
        }
        return (*session_of)->history(QLatin1String(kCardChatId));
    };
    ChatHost host = makeChat(std::move(options));
    *session_of = host.session.get();
    host.session->admit_and_hold = true;
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    host.chat->postSurfaceState(QLatin1String(kCardChatId), kGeneration);
    typeAndSend(host, QLatin1String(kRetryAsk));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    host.session->emitNow(AiItemStartedEvent{.item = retryReply(kAiItemStatusInProgress, {})});
    host.session->emitNow(AiTextDeltaEvent{.item_id = QStringLiteral("a1"),
                                           .field = QString(kAiDeltaFieldText),
                                           .delta = reply.left(half)});
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(reply.left(half).trimmed()), kPaintTimeoutMs);

    // The page fails mid-turn, and the rest of the reply streams while no page is there.
    failThePage(host);
    host.session->emitNow(AiTextDeltaEvent{.item_id = QStringLiteral("a1"),
                                           .field = QString(kAiDeltaFieldText),
                                           .delta = reply.mid(half)});
    pressRetry(host);
    waitReady(host);
    // Waited for without failing, so a page that never gets there fails on the line below.
    const bool shown_once = QTest::qWaitFor([&host, &reply] { return showsEachOnce(host, reply); },
                                            kPaintTimeoutMs);
    QVERIFY2(shown_once,
             "After a Retry mid-turn the page does not show the turn's message and its reply each "
             "exactly once");
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);

    // The turn ends on the new page: Send again.
    host.session->emitNow(AiItemCompletedEvent{.item = retryReply(kAiItemStatusCompleted, reply)});
    host.session->emitNow(AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                                               .terminal = QString(kAiTurnTerminalCompleted),
                                               .reason = {},
                                               .error_kind = {},
                                               .duration_ms = {}});
    QTRY_VERIFY_WITH_TIMEOUT(!pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    QVERIFY(showsEachOnce(host, reply));

    // A Retry after the turn ended, once the page's save holds the reply: Send, with the reply.
    QTRY_VERIFY_WITH_TIMEOUT(
        QJsonDocument(saved->toObject()).toJson(QJsonDocument::Compact).contains(reply.toUtf8()),
        kPaintTimeoutMs * 3);
    failThePage(host);
    pressRetry(host);
    waitReady(host);
    QTRY_VERIFY_WITH_TIMEOUT(showsEachOnce(host, reply), kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button"), kPaintTimeoutMs);
    QVERIFY(!pageHas(host, "button.send-button-stop"));
    QCOMPARE(host.session->refused_records, 0);
}

namespace {

/// The exit code the renderer cases' stopped renderer reports.
constexpr int kRendererExitCode = 7;

/// Says the page's renderer stopped, as QtWebEngine does when it crashes or is killed: the
/// real page's own signal, so the view hears it as it hears a crash (the product has no seam).
void stopTheRenderer(const ChatHost& host) {
    Q_EMIT engineView(host)->page()->renderProcessTerminated(
        QWebEnginePage::CrashedTerminationStatus, kRendererExitCode);
}

/// The web host's words for the renderer stopTheRenderer stopped: its status and exit code.
QString stoppedRendererWords() {
    return QStringLiteral("renderer stopped (status %1, exit code %2)")
        .arg(static_cast<int>(QWebEnginePage::CrashedTerminationStatus))
        .arg(kRendererExitCode);
}

/// Sends @p detail (a JavaScript expression) as a message of the page's own, from its world.
void postFromPage(const ChatHost& host, const QString& detail) {
    runInPage(engineView(host)->page(),
              QStringLiteral("document.dispatchEvent(new CustomEvent('%1', { detail: %2 })); 1")
                  .arg(QLatin1String(web_host::kPageToHostEvent), detail));
}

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

}  // namespace

// The page's renderer stops with no turn running: the chat says it stopped, with the web
// host's words and Retry, and Retry gives a page that works: a message sent from it reaches
// the session.
void AiChatPagesTest::rendererStopped_noTurn_saysTheChatStopped_andRetryWorks() {
    ChatHost host = makeChat();
    waitReady(host);
    stopTheRenderer(host);
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Failed);
    QCOMPARE(host.chat->errorText(), QStringLiteral("The AI chat stopped."));
    QVERIFY2(host.chat->errorDetail().contains(stoppedRendererWords()),
             qPrintable(host.chat->errorDetail()));
    pressRetry(host);
    waitReady(host);
    typeAndSend(host, QLatin1String(kRetryAsk));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->sent,
                              QStringList{QLatin1String(kRetryAsk)},
                              kPaintTimeoutMs);
}

// The page's renderer stops while a turn runs: after Retry the page shows the chat as the
// session holds it, the turn's message and its reply once each (the rest of the reply
// streamed while no page was there), and the turn's Stop, which still reaches the session.
void AiChatPagesTest::rendererStopped_midTurn_retryShowsTheChatOnce_andStopStillStops() {
    constexpr qint64 kGeneration = 2;
    const QString reply = QLatin1String(kReply);
    const qsizetype half = reply.size() / 2;
    auto session_of = std::make_shared<TurnSession*>(nullptr);
    AiChatControllerOptions options = aiChatDefaultOptions();
    // As AiChatSessionHost binds it: the open chat as its session holds it now.
    options.open_chat_history = [session_of]() -> std::optional<QJsonObject> {
        if (*session_of == nullptr) {
            return std::nullopt;
        }
        return (*session_of)->history(QLatin1String(kCardChatId));
    };
    ChatHost host = makeChat(std::move(options));
    *session_of = host.session.get();
    host.session->admit_and_hold = true;
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    host.chat->postSurfaceState(QLatin1String(kCardChatId), kGeneration);
    typeAndSend(host, QLatin1String(kRetryAsk));
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    host.session->emitNow(AiItemStartedEvent{.item = retryReply(kAiItemStatusInProgress, {})});
    host.session->emitNow(AiTextDeltaEvent{.item_id = QStringLiteral("a1"),
                                           .field = QString(kAiDeltaFieldText),
                                           .delta = reply.left(half)});
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(reply.left(half).trimmed()), kPaintTimeoutMs);

    // The renderer stops mid-turn, and the rest of the reply streams while no page is there.
    stopTheRenderer(host);
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Failed);
    host.session->emitNow(AiTextDeltaEvent{.item_id = QStringLiteral("a1"),
                                           .field = QString(kAiDeltaFieldText),
                                           .delta = reply.mid(half)});
    pressRetry(host);
    waitReady(host);
    QTRY_VERIFY_WITH_TIMEOUT(showsEachOnce(host, reply), kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "button.send-button-stop"), kPaintTimeoutMs);
    QVERIFY(clickInPage(host, QStringLiteral("button.send-button-stop")));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->stops, 1, kPaintTimeoutMs);
}

// A refusal leaves the chat as it is: a message the host's parse refuses (a type that is not a
// word) and a message the chat's bridge refuses (an unknown type) are each logged, and the page
// stays, with no error page, and still sends. Each is checked before the page is used again.
// Only a stopped renderer ends the page.
void AiChatPagesTest::refusals_leaveTheChatAsItIs() {
    auto log = std::make_shared<std::string>();
    QVERIFY(sak::logger::instance().initialize(std::make_unique<MemoryLogSink>(log)).has_value());
    ChatHost host = makeChat();
    waitReady(host);
    const auto logged = [&log](const char* words) {
        return QString::fromStdString(*log).contains(QLatin1String(words));
    };
    postFromPage(host, QStringLiteral(R"('{"type":"no-such"}')"));
    QTRY_VERIFY_WITH_TIMEOUT(logged("without a type made of a letter"), kPaintTimeoutMs);
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Ready);
    postFromPage(host, QStringLiteral(R"('{"type":"noSuchMessage"}')"));
    QTRY_VERIFY_WITH_TIMEOUT(logged("noSuchMessage"), kPaintTimeoutMs);
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Ready);
    typeAndSend(host, QLatin1String(kRetryAsk));
    QTRY_COMPARE_WITH_TIMEOUT(host.session->sent,
                              QStringList{QLatin1String(kRetryAsk)},
                              kPaintTimeoutMs);
    QCOMPARE(host.chat->stage(), AiChatWebView::Stage::Ready);
}

namespace {

/// The chats the history palette case lists (the page's sessionList shape).
constexpr auto kHistoryChatA = "chat-a";
constexpr auto kHistoryChatB = "chat-b";

/// Starts recording, page-side, every message the page posts to the host (its own "sak-to-host"
/// event, read before the host decodes it, so a message the host does not take is seen too).
void recordPagePosts(const ChatHost& host) {
    runInPage(engineView(host)->page(),
              QStringLiteral("window.sakTestPosts = []; document.addEventListener('%1', "
                             "e => window.sakTestPosts.push(String(e.detail)));")
                  .arg(QLatin1String(web_host::kPageToHostEvent)));
}

/// The types of the messages the page posted since recordPagePosts, in order.
QStringList pagePostTypes(const ChatHost& host) {
    const QString posts =
        runInPage(engineView(host)->page(),
                  QStringLiteral("JSON.stringify((window.sakTestPosts || []).map(t => { try { "
                                 "return JSON.parse(t).type || ''; } catch (e) { return ''; } }))"))
            .toString();
    QStringList types;
    for (const QJsonValue type : QJsonDocument::fromJson(posts.toUtf8()).array()) {
        types.append(type.toString());
    }
    return types;
}

/// Hands the page a sessionList of two chats as the host's own post reaches it (the host-to-page
/// event the bridge dispatches): test data only, the product's posts are untouched.
void postSessionList(const ChatHost& host) {
    QJsonArray sessions;
    for (const char* id : {kHistoryChatA, kHistoryChatB}) {
        sessions.append(QJsonObject{
            {QStringLiteral("sessionId"), QLatin1String(id)},
            {QStringLiteral("title"), QStringLiteral("Disk check ") + QLatin1String(id)},
            {QStringLiteral("isNamed"), true},
            {QStringLiteral("createdAt"), QStringLiteral("2026-12-01T10:00:00Z")},
            {QStringLiteral("updatedAt"), QStringLiteral("2026-12-01T10:05:00Z")},
            {QStringLiteral("status"), QStringLiteral("idle")},
            {QStringLiteral("turnCount"), 2},
            {QStringLiteral("isFork"), false},
        });
    }
    const QJsonObject list{{QStringLiteral("type"), QStringLiteral("sessionList")},
                           {QStringLiteral("sessions"), sessions},
                           {QStringLiteral("archivedIds"), QJsonArray{}}};
    runInPage(engineView(host)->page(),
              QStringLiteral("document.dispatchEvent(new CustomEvent('%1', { detail: %2 }));")
                  .arg(QLatin1String(web_host::kHostToPageEvent),
                       QString::fromUtf8(
                           QJsonDocument(QJsonArray{QString::fromUtf8(
                                             QJsonDocument(list).toJson(QJsonDocument::Compact))})
                               .toJson(QJsonDocument::Compact))
                           .mid(1)
                           .chopped(1)));
}

/// Whether the history palette's header offers a Save button. The page labels it "Save Prompt"
/// (its promptSave string) and renders it whenever saveHistory is not hidden, disabled until a row
/// is active, so any header button whose label starts with the word Save counts.
bool historyHeaderOffersSave(const ChatHost& host) {
    return runInPage(engineView(host)->page(),
                     QStringLiteral("[...document.querySelectorAll('.palette.history "
                                    ".palette-header button')].some(b => "
                                    "/^Save\\b/.test(b.textContent.trim()))"))
        .toBool();
}

/// @p options with the history palette's hooks as AiChatSessionHost binds them: each listing
/// counted in @p lists, each chat chosen appended to @p resumed.
AiChatControllerOptions withHistoryHooks(AiChatControllerOptions options,
                                         int& lists,
                                         QStringList& resumed) {
    options.list_sessions = [&lists] {
        ++lists;
    };
    options.resume_session =
        [&resumed](const QString& session_id,
                   std::optional<qint64> /*epoch*/) -> std::expected<void, QString> {
        resumed.append(session_id);
        return {};
    };
    return options;
}

}  // namespace

// 0.18.2-sak.4's host hide words archiveSession and saveHistory (kept in the host's hidden list):
// with history shown (H6: the host lists the chats and opens one) and a chat open, the history
// palette asks the host for its chats when it opens, lists its rows and a row click resumes that
// chat through the host, but no row has an Archive button or names the archive key, Delete
// archives nothing, the header has no Save, and a row's right-click opens no menu.
void AiChatPagesTest::historyPalette_offersNoArchiveAndNoSave_whileHistoryShows() {
    // The host's own options with its history hooks: both words stay hidden as the host has them.
    int lists = 0;
    QStringList resumed;
    ChatHost host = makeChat(withHistoryHooks(aiChatDefaultOptions(), lists, resumed));
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    recordPagePosts(host);
    QTRY_VERIFY_WITH_TIMEOUT(clickInPage(host,
                                         QStringLiteral("button[aria-label=\"Session History\"]")),
                             kPaintTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, ".palette.history"), kPaintTimeoutMs);
    // Opening the palette asked the host for its chats.
    QTRY_VERIFY_WITH_TIMEOUT(lists > 0, kPaintTimeoutMs);
    postSessionList(host);
    // The positive control: the rows are shown.
    QTRY_VERIFY2_WITH_TIMEOUT(countInPage(host, QStringLiteral("[id^=\"history-row-\"]")) == 2,
                              "the history palette shows no rows",
                              kPaintTimeoutMs);
    QVERIFY2(countInPage(host, QStringLiteral(".history-archive")) == 0,
             "a history row offers an archive button");
    const QString keys =
        runInPage(engineView(host)->page(),
                  QStringLiteral(
                      "(document.getElementById('history-row-%1') || "
                      "{getAttribute: () => ''}).getAttribute('aria-keyshortcuts') || ''")
                      .arg(QLatin1String(kHistoryChatA)))
            .toString();
    QVERIFY2(!keys.contains(QStringLiteral("Delete")), qPrintable(keys));
    QVERIFY2(!historyHeaderOffersSave(host), "the history header offers Save");
    // "Show Archived" filters by something S.A.K. never does (screen check, 2027-01-01).
    QVERIFY2(!runInPage(engineView(host)->page(),
                        QStringLiteral("[...document.querySelectorAll('.palette.history "
                                       ".palette-header input[type=checkbox]')].some(b => "
                                       "b.getClientRects().length > 0)"))
                  .toBool(),
             "the history header shows a Show Archived check box");
    // Delete in the palette's search, on the active row: no archive is asked for.
    QWidget* target = engineView(host)->focusProxy();
    QVERIFY(target != nullptr);
    target->setFocus();
    QTest::keyClick(target, Qt::Key_Delete);
    QTest::qWait(kTurnStepMs * 4);
    QVERIFY2(!pagePostTypes(host).contains(QStringLiteral("setSessionArchived")),
             qPrintable(pagePostTypes(host).join(u' ')));
    // A right-click on a row opens no menu and posts nothing.
    const QStringList before = pagePostTypes(host);
    runInPage(engineView(host)->page(),
              QStringLiteral("(function () { const r = document.getElementById('history-row-%1'); "
                             "if (r) { const b = r.getBoundingClientRect(); r.dispatchEvent(new "
                             "MouseEvent('contextmenu', {bubbles: true, cancelable: true, "
                             "clientX: b.left + 4, clientY: b.top + 4})); } })()")
                  .arg(QLatin1String(kHistoryChatA)));
    QTest::qWait(kTurnStepMs * 4);
    QVERIFY2(menuItems(host).isEmpty(), qPrintable(menuItems(host).join(u' ')));
    // What the page posted since the right-click: its own background traffic (listSessions,
    // listSkills) may come and go, but never a Save, an archive or a resume.
    const QStringList since_click = pagePostTypes(host).mid(before.size());
    for (const char* type : {"sharingAction", "setSessionArchived", "resumeSession"}) {
        QVERIFY2(!since_click.contains(QLatin1String(type)), qPrintable(since_click.join(u' ')));
    }
    // A row click asks the host to resume that chat.
    QVERIFY(clickInPage(host, QStringLiteral("#history-row-%1").arg(QLatin1String(kHistoryChatB))));
    QTRY_VERIFY2_WITH_TIMEOUT(pagePostTypes(host).contains(QStringLiteral("resumeSession")),
                              "a row click posted no resumeSession",
                              kPaintTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(resumed, QStringList{QLatin1String(kHistoryChatB)}, kPaintTimeoutMs);
}

// The host's own list hides history where the host does not list and open chats: no Session
// History button, and the page never asks for the chats.
void AiChatPagesTest::historyPalette_isHiddenWhereTheHostDoesNotOfferIt() {
    ChatHost host = makeChat(aiChatDefaultOptions());
    waitReady(host);
    host.chat->postSessionInfo(QString(), QLatin1String(kCardChatId));
    recordPagePosts(host);
    QTest::qWait(kTurnStepMs * 4);
    QVERIFY(!pageHas(host, "button[aria-label=\"Session History\"]"));
    QVERIFY(!pagePostTypes(host).contains(QStringLiteral("listSessions")));
}

void AiChatPagesTest::screens() {
    for (const auto mode : {ui::AppThemeMode::Light, ui::AppThemeMode::Dark}) {
        setTheme(mode);
        ChatHost host = makeChat();
        // The busy placeholder, as its first paint shows it.
        saveShot(host.window->grab(), QStringLiteral("busy-placeholder"));
        waitReady(host);
        QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, "textarea"), kPaintTimeoutMs);
        QTest::qWait(kTurnStepMs * 4);
        saveShot(host.window->grab(), QStringLiteral("empty-state"));
        saveBrandShots(host);
        typeAndSend(host, QStringLiteral("Check the disk"));
        QTRY_VERIFY_WITH_TIMEOUT(pageText(host).contains(QLatin1String(kToolOutput)) ||
                                     pageText(host).contains(QStringLiteral("get_disk_health")),
                                 kPaintTimeoutMs);
        saveShot(host.window->grab(), QStringLiteral("running-turn-tool-row"));
        QTRY_VERIFY_WITH_TIMEOUT(pageHas(host, ".approval"), kPaintTimeoutMs);
        QTest::qWait(kTurnStepMs * 4);
        saveShot(host.window->grab(), QStringLiteral("approval-card"));

        // The native presenter over the chat window.
        AiNativeConfirmDialogPresenter presenter(host.window.get(), {});
        AiNativeConfirmRequest request;
        request.approval_id = QStringLiteral("n1");
        request.kind = AiNativeConfirmKind::ToolCall;
        request.tool_name = QStringLiteral("run_powershell");
        request.subject.kind = QStringLiteral("command");
        request.subject.command = QStringLiteral("Clear-Disk -Number 1 -RemoveData");
        request.text = QStringLiteral("This erases every partition on disk 1.");
        request.catastrophic = true;
        request.choices = {{.choice_id = QStringLiteral("allow_once"),
                            .label = QStringLiteral("Run it"),
                            .decision = QStringLiteral("approved"),
                            .scope = QStringLiteral("once"),
                            .accepts_feedback = {},
                            .rule_preview = {}},
                           {.choice_id = QStringLiteral("abort"),
                            .label = QStringLiteral("Do not run it"),
                            .decision = QStringLiteral("abort"),
                            .scope = QStringLiteral("once"),
                            .accepts_feedback = {},
                            .rule_preview = {}}};
        presenter.present(request);
        QDialog* dialog = presenter.dialogFor(QStringLiteral("n1"));
        QVERIFY(dialog != nullptr);
        QTest::qWait(kTurnStepMs);
        saveShot(dialog->grab(), QStringLiteral("native-presenter"));
        presenter.withdraw(QStringLiteral("n1"));

        // The plain error with Retry: a page that never becomes ready.
        AiChatWebViewDeps failing;
        failing.availability = [] {
            return WebHostAvailability{.available = true, .user_reason = {}, .detail = {}};
        };
        failing.create_view = [](WebHostViewSinks, QWidget*) {
            return std::unique_ptr<IWebHostView>();
        };
        QWidget error_window;
        error_window.resize(kWindowWidth, kWindowHeight);
        auto* layout = new QVBoxLayout(&error_window);
        layout->setContentsMargins(QMargins());
        AiChatWebView error_view(std::move(failing), nullptr, aiChatDefaultOptions());
        layout->addWidget(&error_view);
        error_window.show();
        QTRY_COMPARE(error_view.stage(), AiChatWebView::Stage::Failed);
        saveShot(error_window.grab(), QStringLiteral("error-retry"));
    }
    setTheme(ui::AppThemeMode::Light);
}

int main(int argc, char** argv) {
    const auto prepared =
        WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    app_paths::captureChildWorkingDirectory();
    QApplication app(argc, argv);
    if (const auto software = sak::test::settleSoftwareRendering(); !software) {
        std::fprintf(stderr, "not software rendering: %s\n", qPrintable(software.error()));
        return 1;
    }
    if (!app_paths::initializeDataRoot() || !app_paths::establishSessionTempDirectory()) {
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
    ui::applyWindows11Theme(app, ui::AppThemeMode::Light);
    std::fprintf(stdout, "device pixel ratio %.2f\n", app.devicePixelRatio());
    AiChatPagesTest test;
    const int result = QTest::qExec(&test, argc, argv);
    app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_ai_chat_pages.moc"
