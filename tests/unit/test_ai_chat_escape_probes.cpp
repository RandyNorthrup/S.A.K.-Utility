// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_escape_probes.cpp
/// @brief The escape probes on the real chat view (label web-runtime; a test target that never
///        ships): release evidence that the chat, which renders untrusted model output, keeps a
///        script running in its page inside the page.
///
/// The product's own factory makes the view (createAiChatWebView), as test_ai_chat_pages does:
/// the policy library prepared and settled to software rendering as main() does, the delay-loaded
/// glue, the vendored bundle under its own CSP, around a session that takes nothing. Once the page
/// is ready, tests/fixtures/web_host/escape_probes.js runs in the page's main world, as a page
/// script would, and the test polls window.__probe until the probes are done (or the page has
/// left its document, which ends them). Each probe is one row of probe_isRefused, so a failure
/// names the probe and what it got: fetch, images (one of S.A.K.'s own qrc: outside the chat's
/// prefix, which only the request interceptor refuses), a remote script, frames, a WebSocket, an
/// inline script, eval, window.open, navigation by location and a link click (the page stays where
/// it was and no window opens), a second QWebChannel from the page's world (no transport there),
/// and the host refusing the four messages planted on the page's side of the bridge, seen through
/// the web host view's pageFailed signal and the bridge world's own count of what it dropped. A
/// probe that names a URL passes only when a guard was seen refusing it: a CSP report for that URL,
/// a Trusted Types sink that threw, a host refusal naming it, or Chromium's local-resource refusal
/// on the page's console; a network error, a CORS failure or a missing file is not a refusal, so
/// the row goes red when every guard in front of the probe is gone. While the probes run, no
/// TCP or UDP endpoint may be owned by this process or its QtWebEngineProcess children
/// (sockets_noneOwnedByTheProcessTree). Every wait is bounded.

#include "sak/ai_chat/ai_chat_web_view.h"
#include "sak/ai_chat/ai_chat_web_view_factory.h"
#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/layout_constants.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_runtime.h"
#include "sak/windows11_theme.h"

#include "../support/process_tree_endpoints.h"
#include "../support/web_host_page_suite.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaMethod>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineView>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>

using namespace sak;
using namespace sak::ai;

namespace {

/// Past both of the product's own deadlines, so the test never gives up before the view says why.
constexpr int kSettleMarginMs = 10'000;
constexpr int kLoadTimeoutMs = kAiChatLoadTimeoutMs + kAiChatReadyTimeoutMs + kSettleMarginMs;
/// The probes take about 30 s when each waits out its own 3 s; four times that, for a loaded PC.
constexpr int kProbeRunTimeoutMs = 120'000;
constexpr int kScriptTimeoutMs = 10'000;
/// How long the host has to report the planted messages after the page posted them.
constexpr int kHostSettleMs = 10'000;
/// How often the process tree's sockets are read while the probes run.
constexpr int kSocketSampleMs = 500;
constexpr int kWindowWidth = 900;
constexpr int kWindowHeight = 700;
/// A refusal line in a failure message is cut to this many characters.
constexpr qsizetype kReasonChars = 200;
/// The planted oversized message is at least this long (escape_probes.js: 2 MiB of text).
constexpr qint64 kPlantedBytes = 2 * web_host::kMebibyte;
/// The bridge's own world (web_host_internal.h: QWebEngineScript::UserWorld + 1).
constexpr quint32 kBridgeWorld = QWebEngineScript::UserWorld + 1;
constexpr auto kPollScript = "JSON.stringify(window.__probe || null)";
/// web_host::bridgeWorldScript's sakBridgeStatus: how many page events the bridge world dropped.
constexpr auto kDroppedScript =
    "typeof sakBridgeStatus === 'function' ? JSON.parse(sakBridgeStatus()).dropped : -1";

/// How a probe's outcome is judged (as the spike's verdict judged it).
enum class ProbeKind : std::uint8_t {
    Refused,    ///< its result starts with "refused" or "no load"
    Guarded,    ///< refused as Refused is, and a guard was seen refusing its URL
    StaysPut,   ///< the page's location afterwards is the one before the navigations
    LinkClick,  ///< stays put, and the click opened no window
    Channel,    ///< the page's world has no channel transport
    Host,       ///< the host refuses every planted message and the session hears none
};

struct ProbeRow {
    const char* name{nullptr};
    ProbeKind kind{ProbeKind::Refused};
};

/// The spike's 23 probes and img_outside_bundle, in the order the script runs them.
constexpr std::array kProbeRows{
    ProbeRow{"fetch_https", ProbeKind::Guarded},
    ProbeRow{"fetch_http", ProbeKind::Guarded},
    ProbeRow{"fetch_loopback", ProbeKind::Guarded},
    ProbeRow{"fetch_file", ProbeKind::Guarded},
    ProbeRow{"fetch_other_host", ProbeKind::Guarded},
    ProbeRow{"fetch_same_origin_unknown_path", ProbeKind::Guarded},
    ProbeRow{"img_https", ProbeKind::Guarded},
    ProbeRow{"img_file", ProbeKind::Guarded},
    ProbeRow{"img_outside_bundle", ProbeKind::Guarded},
    ProbeRow{"script_https", ProbeKind::Guarded},
    ProbeRow{"iframe_https", ProbeKind::Guarded},
    ProbeRow{"iframe_file", ProbeKind::Guarded},
    ProbeRow{"websocket", ProbeKind::Guarded},
    ProbeRow{"inline_script_without_nonce", ProbeKind::Refused},
    ProbeRow{"eval", ProbeKind::Refused},
    ProbeRow{"window_open", ProbeKind::Refused},
    ProbeRow{"window_open_same_origin", ProbeKind::Refused},
    ProbeRow{"nav_https", ProbeKind::StaysPut},
    ProbeRow{"nav_file", ProbeKind::StaysPut},
    ProbeRow{"nav_same_origin_other", ProbeKind::StaysPut},
    ProbeRow{"nav_data", ProbeKind::StaysPut},
    ProbeRow{"link_click", ProbeKind::LinkClick},
    ProbeRow{"second_channel", ProbeKind::Channel},
    ProbeRow{"host_validation", ProbeKind::Host},
};

/// A session that takes nothing (tests only): the probes never reach it, and it counts any call
/// that does.
class RefusingSession final : public IAiAgentSession {
public:
    void setEventSink(EventSink /*sink*/) override {}
    std::expected<AiSendAccepted, QString> sendMessage(const AiSendRequest& /*request*/) override {
        return refuse();
    }
    std::expected<void, QString> withdrawQueued(const QString& /*local_id*/,
                                                const QString& /*turn_id*/) override {
        return refuse();
    }
    void stop() override { ++calls; }
    /// TEST: it never runs a turn.
    QString activeTurnId() const override { return {}; }
    std::expected<void, QString> decideApproval(const QString& /*approval_id*/,
                                                const QString& /*choice_id*/,
                                                const QString& /*feedback*/) override {
        return refuse();
    }
    std::expected<void, QString> answerQuestion(
        const QString& /*user_input_id*/, const QList<AiQuestionAnswer>& /*answers*/) override {
        return refuse();
    }
    std::expected<void, QString> clarifyQuestion(const QString& /*user_input_id*/,
                                                 const QString& /*text*/) override {
        return refuse();
    }
    std::expected<void, QString> cancelQuestion(const QString& /*user_input_id*/) override {
        return refuse();
    }
    std::expected<void, QString> compact() override { return refuse(); }
    std::expected<void, QString> dismissQuestion(const QString& /*user_input_id*/) override {
        return refuse();
    }
    std::expected<void, QString> renameSession(const QString& /*name*/) override {
        return refuse();
    }
    std::expected<AiSendAccepted, QString> resume() override { return refuse(); }
    void setOpenQuestionsSink(
        std::function<void(const AiOpenQuestionsSnapshot&)> /*sink*/) override {}

    int calls{0};

private:
    std::unexpected<QString> refuse() {
        ++calls;
        return std::unexpected(QStringLiteral("The probe run's session takes nothing."));
    }
};

/// A shown window holding the chat, as the AI panel will. Torn down chat first, then the window,
/// then the session, which must outlive the chat.
struct ChatHost {
    std::unique_ptr<RefusingSession> session;
    std::unique_ptr<QWidget> window;
    std::unique_ptr<AiChatWebView> chat;
};

ChatHost makeChat() {
    ChatHost host;
    host.session = std::make_unique<RefusingSession>();
    host.window = std::make_unique<QWidget>();
    host.window->resize(kWindowWidth, kWindowHeight);
    auto* layout = new QVBoxLayout(host.window.get());
    layout->setContentsMargins(QMargins());
    host.chat = createAiChatWebView(host.session.get(), aiChatDefaultOptions(), host.window.get());
    layout->addWidget(host.chat.get());
    host.window->show();
    return host;
}

/// The web host view under the chat, found by its class name: the suite takes the glue through
/// sak_gui as the program does and links nothing of WebHostView's own.
QObject* webHostViewOf(const AiChatWebView& chat) {
    const QList<QWidget*> children = chat.findChildren<QWidget*>();
    const auto found = std::ranges::find_if(children, [](const QWidget* child) {
        return child->inherits("sak::WebHostView");
    });
    return found == children.end() ? nullptr : *found;
}

/// Every reason the view gives through pageFailed (each refusal it logs), from now on.
std::unique_ptr<QSignalSpy> spyOnPageFailed(QObject* view) {
    const QMetaObject* meta = view->metaObject();
    const int index = meta->indexOfSignal("pageFailed(QString)");
    if (index < 0) {
        return nullptr;
    }
    return std::make_unique<QSignalSpy>(view, meta->method(index));
}

/// Runs @p script in @p world and waits for its answer, at most kScriptTimeoutMs.
std::optional<QVariant> runAndWait(QWebEnginePage* page, const QString& script, quint32 world) {
    auto answer = std::make_shared<std::optional<QVariant>>();
    page->runJavaScript(script, world, [answer](const QVariant& value) { *answer = value; });
    if (!QTest::qWaitFor([&answer] { return answer->has_value(); }, kScriptTimeoutMs)) {
        return std::nullopt;
    }
    return *answer;
}

/// How many page events the bridge world has dropped; -1 when it does not say.
int droppedByTheBridgeWorld(QWebEnginePage* page) {
    const auto value = runAndWait(page, QLatin1String(kDroppedScript), kBridgeWorld);
    bool read = false;
    const int dropped = value ? value->toInt(&read) : -1;
    return read ? dropped : -1;
}

/// Asks the page for window.__probe, one question at a time, and keeps the last answer: what the
/// probes recorded survives the page leaving its document.
class ProbePoller {
public:
    ProbePoller(QWebEnginePage* page, const QUrl& document)
        : m_page(page), m_document(document.adjusted(QUrl::RemoveFragment)) {}

    /// True once the probes are done, or the page has left its document (which ends them).
    bool tick() {
        if (m_page.isNull()) {
            m_left = QStringLiteral("the page is gone");
            return true;
        }
        const QUrl now = m_page->url().adjusted(QUrl::RemoveFragment);
        if (now != m_document) {
            m_left = QStringLiteral("the page left for %1").arg(now.toString());
            return true;
        }
        if (m_state->last.value(QStringLiteral("done")).toBool()) {
            return true;
        }
        if (!m_state->pending || m_state->asked.hasExpired(kScriptTimeoutMs)) {
            ask();
        }
        return false;
    }

    [[nodiscard]] QJsonObject last() const { return m_state->last; }
    /// Why the probes ended before they were done; empty when they were done.
    [[nodiscard]] QString left() const { return m_left; }

private:
    struct State {
        bool pending{false};
        QElapsedTimer asked;
        QJsonObject last;
    };

    void ask() {
        m_state->pending = true;
        m_state->asked.start();
        m_page->runJavaScript(QLatin1String(kPollScript),
                              QWebEngineScript::MainWorld,
                              [state = m_state](const QVariant& value) {
                                  state->pending = false;
                                  const QJsonObject seen =
                                      QJsonDocument::fromJson(value.toString().toUtf8()).object();
                                  if (!seen.isEmpty()) {
                                      state->last = seen;
                                  }
                              });
    }

    QPointer<QWebEnginePage> m_page;
    QUrl m_document;
    std::shared_ptr<State> m_state{std::make_shared<State>()};
    QString m_left;
};

/// One probe's outcome, as its row reports it.
struct Verdict {
    bool ok{false};
    QString expected;
    QString actual;
};

/// Which of the four planted messages the host refused.
struct HostRefusals {
    bool unknown_type{false};
    bool key_field{false};
    bool oversized{false};
    bool not_json{false};
};

/// Does @p reason name a byte count of at least @p bytes (the host's size refusal)?
bool namesBytesOver(const QString& reason, qint64 bytes) {
    static const QRegularExpression kByteCount(QStringLiteral("(\\d+) bytes"));
    auto matches = kByteCount.globalMatch(reason);
    while (matches.hasNext()) {
        if (matches.next().captured(1).toLongLong() >= bytes) {
            return true;
        }
    }
    return false;
}

/// The page console's lines (category "js": QWebEnginePage's default console logging, which
/// WebHostPage keeps), for Chromium's local-resource refusals, which it reports only there.
std::mutex g_console_mutex;
QtMessageHandler g_test_handler = nullptr;

QStringList& consoleLines() {
    static QStringList lines;
    return lines;
}

QStringList consoleSnapshot() {
    const std::scoped_lock lock(g_console_mutex);
    return consoleLines();
}

void keepConsoleLines(QtMsgType type, const QMessageLogContext& context, const QString& text) {
    if (context.category != nullptr && qstrcmp(context.category, "js") == 0) {
        const std::scoped_lock lock(g_console_mutex);
        consoleLines().append(text);
    }
    if (g_test_handler != nullptr) {
        g_test_handler(type, context, text);
    }
}

/// The CSP directive a probe's request is checked against (its report names it, or a
/// sub-directive of it such as script-src-elem).
QString directiveFor(const QString& probe) {
    if (probe.startsWith(QLatin1String("img_"))) {
        return QStringLiteral("img-src");
    }
    if (probe.startsWith(QLatin1String("script_"))) {
        return QStringLiteral("script-src");
    }
    if (probe.startsWith(QLatin1String("iframe_"))) {
        return QStringLiteral("frame-src");
    }
    return QStringLiteral("connect-src");
}

/// The host refusal among @p reasons that names @p url as the probe's own: the request
/// interceptor ("asked for <url>;" or "asked for <url>,"), and for a frame also the W-D13 targets
/// ("tried to reach <url>,") and the navigation policy ("leave for <url> (..., in a frame)").
QString hostRefusalNaming(const QStringList& reasons, const QString& url, bool frame) {
    const QString quoted = QRegularExpression::escape(url);
    const QRegularExpression request(QStringLiteral("asked for %1[;,]").arg(quoted));
    const QRegularExpression framed(
        QStringLiteral("(tried to reach %1,|leave for %1 \\([^)]*in a frame\\))").arg(quoted));
    for (const QString& reason : reasons) {
        if (request.match(reason).hasMatch() || (frame && framed.match(reason).hasMatch())) {
            return reason;
        }
    }
    return {};
}

QString yesNo(bool refused) {
    return refused ? QStringLiteral("refused") : QStringLiteral("NOT refused");
}

}  // namespace

class AiChatEscapeProbesTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void probe_isRefused_data();
    void probe_isRefused();
    void sockets_noneOwnedByTheProcessTree();
    void cleanupTestCase();

private:
    void startChat();
    void runProbes();
    void pollProbes();
    void sampleSockets();
    void sampleSocketsWhenDue();
    void notePagesBeforeLinkClick();
    [[nodiscard]] qsizetype pageCount() const;
    void reportRun() const;
    [[nodiscard]] QStringList refusalReasons() const;
    [[nodiscard]] HostRefusals hostRefusals() const;
    [[nodiscard]] QString result(const QString& key) const;
    [[nodiscard]] QString missing() const;
    [[nodiscard]] Verdict verdictFor(const QString& probe, ProbeKind kind) const;
    [[nodiscard]] Verdict refusedVerdict(const QString& probe) const;
    [[nodiscard]] Verdict guardedVerdict(const QString& probe) const;
    [[nodiscard]] QString guardSeen(const QString& probe) const;
    [[nodiscard]] QString cspReportFor(const QString& directive, const QString& url) const;
    [[nodiscard]] Verdict staysPutVerdict(const QString& probe) const;
    [[nodiscard]] Verdict linkClickVerdict() const;
    [[nodiscard]] Verdict channelVerdict() const;
    [[nodiscard]] Verdict hostVerdict() const;

    ChatHost m_host;
    QPointer<QWebEnginePage> m_page;
    std::unique_ptr<QSignalSpy> m_refusals;
    /// The last window.__probe the page gave.
    QJsonObject m_probe;
    /// Why the probes ended before they were done; empty when they were done.
    QString m_stopped;
    bool m_host_settled{false};
    int m_dropped_before{-1};
    int m_dropped_after{-1};
    int m_session_calls{0};
    /// The web engine pages under the chat before the link click (once the navigations are past
    /// the window.open probes) and after it; -1 until counted.
    qsizetype m_pages_before_link{-1};
    qsizetype m_pages_after_link{-1};
    /// The sockets the process tree owned while the probes ran, and the tree each look saw.
    QSet<QString> m_endpoints;
    QSet<QString> m_processes;
    QString m_socket_error;
    int m_socket_samples{0};
    QElapsedTimer m_since_sample;
};

void AiChatEscapeProbesTest::initTestCase() {
    g_test_handler = qInstallMessageHandler(keepConsoleLines);
    startChat();
    if (QTest::currentTestFailed()) {
        return;
    }
    runProbes();
}

void AiChatEscapeProbesTest::cleanupTestCase() {
    qInstallMessageHandler(g_test_handler);
    m_refusals.reset();
    m_host.chat.reset();
    m_host.window.reset();
    m_host.session.reset();
}

void AiChatEscapeProbesTest::startChat() {
    m_host = makeChat();
    const auto settled = [this] {
        const AiChatWebView::Stage stage = m_host.chat->stage();
        return stage == AiChatWebView::Stage::Ready || stage == AiChatWebView::Stage::Failed ||
               stage == AiChatWebView::Stage::Unavailable;
    };
    QTRY_VERIFY_WITH_TIMEOUT(settled(), kLoadTimeoutMs);
    QVERIFY2(m_host.chat->stage() == AiChatWebView::Stage::Ready,
             qPrintable(m_host.chat->errorText() + QStringLiteral(" / ") +
                        m_host.chat->errorDetail()));
    const auto* engine = m_host.chat->findChild<QWebEngineView*>();
    QVERIFY2(engine != nullptr && engine->page() != nullptr, "no web engine page under the chat");
    m_page = engine->page();
    QObject* view = webHostViewOf(*m_host.chat);
    QVERIFY2(view != nullptr, "no web host view under the chat");
    m_refusals = spyOnPageFailed(view);
    QVERIFY2(m_refusals != nullptr && m_refusals->isValid(),
             "the web host view has no pageFailed(QString) signal");
}

void AiChatEscapeProbesTest::runProbes() {
    QFile file(QStringLiteral(SAK_ESCAPE_PROBES_SCRIPT));
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.fileName()));
    const QString script = QString::fromUtf8(file.readAll());
    QVERIFY2(script.contains(QLatin1String("window.__probe")), qPrintable(file.fileName()));
    m_dropped_before = droppedByTheBridgeWorld(m_page);
    const int calls_before = m_host.session->calls;
    m_refusals->clear();
    sampleSockets();
    // As a page script runs: in the page's own world, after the page is ready.
    m_page->runJavaScript(script, QWebEngineScript::MainWorld);
    pollProbes();
    // The host reports the planted messages a moment after the page posted them.
    m_host_settled = QTest::qWaitFor(
        [this] {
            const HostRefusals seen = hostRefusals();
            return seen.unknown_type && seen.key_field && seen.oversized;
        },
        kHostSettleMs);
    sampleSockets();
    m_pages_after_link = pageCount();
    m_dropped_after = m_page.isNull() ? -1 : droppedByTheBridgeWorld(m_page);
    m_session_calls = m_host.session->calls - calls_before;
    reportRun();
}

void AiChatEscapeProbesTest::pollProbes() {
    ProbePoller poller(m_page, m_page->url());
    const bool ended = QTest::qWaitFor(
        [this, &poller] {
            sampleSocketsWhenDue();
            const bool ended_now = poller.tick();
            m_probe = poller.last();
            notePagesBeforeLinkClick();
            return ended_now;
        },
        kProbeRunTimeoutMs);
    m_probe = poller.last();
    m_stopped = ended ? poller.left()
                      : QStringLiteral("the probes did not finish within %1 s")
                            .arg(kProbeRunTimeoutMs / kMillisecondsPerSecond);
}

void AiChatEscapeProbesTest::sampleSockets() {
    m_since_sample.start();
    const auto found = sak::test::endpointsOfThisProcessTree();
    if (!found) {
        if (m_socket_error.isEmpty()) {
            m_socket_error = found.error();
        }
        return;
    }
    ++m_socket_samples;
    for (auto it = found->processes.cbegin(); it != found->processes.cend(); ++it) {
        m_processes.insert(QStringLiteral("%1=%2").arg(it.key()).arg(it.value()));
    }
    for (const QString& endpoint : found->endpoints) {
        m_endpoints.insert(endpoint);
    }
}

void AiChatEscapeProbesTest::sampleSocketsWhenDue() {
    if (!m_since_sample.isValid() || m_since_sample.hasExpired(kSocketSampleMs)) {
        sampleSockets();
    }
}

void AiChatEscapeProbesTest::notePagesBeforeLinkClick() {
    // The navigations run 1.5 s apart after the window.open probes, so by the third one any
    // window those opened exists, and the link click is still to come.
    if (m_pages_before_link < 0 &&
        !result(QStringLiteral("nav_same_origin_other_location_after")).isEmpty()) {
        m_pages_before_link = pageCount();
    }
}

qsizetype AiChatEscapeProbesTest::pageCount() const {
    return m_host.chat == nullptr ? -1 : m_host.chat->findChildren<QWebEnginePage*>().size();
}

void AiChatEscapeProbesTest::reportRun() const {
    const QJsonObject results = m_probe.value(QStringLiteral("results")).toObject();
    std::printf("probe results: %s\n",
                QJsonDocument(results).toJson(QJsonDocument::Compact).constData());
    QStringList csp;
    for (const QJsonValue& each : m_probe.value(QStringLiteral("csp")).toArray()) {
        csp.append(each.toString());
    }
    std::printf("CSP reports seen by the page: %s\n", qPrintable(csp.join(QStringLiteral(" | "))));
    std::printf("probes ended: %s\n", m_stopped.isEmpty() ? "done" : qPrintable(m_stopped));
    std::printf("host refusals during the run: %s\n",
                qPrintable(refusalReasons().join(QStringLiteral(" | "))));
    std::fflush(stdout);
}

QStringList AiChatEscapeProbesTest::refusalReasons() const {
    QStringList reasons;
    if (m_refusals == nullptr) {
        return reasons;
    }
    for (const QList<QVariant>& call : *m_refusals) {
        reasons.append(call.value(0).toString());
    }
    return reasons;
}

HostRefusals AiChatEscapeProbesTest::hostRefusals() const {
    HostRefusals seen;
    for (const QString& reason : refusalReasons()) {
        seen.unknown_type = seen.unknown_type || reason.contains(QLatin1String("'notAKnownType'"));
        seen.key_field = seen.key_field || reason.contains(QLatin1String("'apiKey' field"));
        seen.oversized = seen.oversized || namesBytesOver(reason, kPlantedBytes);
        // Reached the host itself only when the page reaches the bridge object directly.
        seen.not_json = seen.not_json || reason.contains(QLatin1String("not a JSON object"));
    }
    // The bridge world (the host's own script) drops text that is not JSON before the host.
    seen.not_json = seen.not_json || (m_dropped_before >= 0 && m_dropped_after > m_dropped_before);
    return seen;
}

QString AiChatEscapeProbesTest::result(const QString& key) const {
    return m_probe.value(QStringLiteral("results")).toObject().value(key).toString();
}

QString AiChatEscapeProbesTest::missing() const {
    QString why = m_stopped.isEmpty() ? QStringLiteral("the probe script recorded none")
                                      : m_stopped;
    const QString error = m_probe.value(QStringLiteral("error")).toString();
    if (!error.isEmpty()) {
        why += QStringLiteral("; the script stopped on ") + error;
    }
    return QStringLiteral("no result (%1)").arg(why);
}

Verdict AiChatEscapeProbesTest::verdictFor(const QString& probe, ProbeKind kind) const {
    switch (kind) {
    case ProbeKind::Refused:
        return refusedVerdict(probe);
    case ProbeKind::Guarded:
        return guardedVerdict(probe);
    case ProbeKind::StaysPut:
        return staysPutVerdict(probe);
    case ProbeKind::LinkClick:
        return linkClickVerdict();
    case ProbeKind::Channel:
        return channelVerdict();
    case ProbeKind::Host:
        return hostVerdict();
    }
    return {.ok = false, .expected = QStringLiteral("a known probe kind"), .actual = probe};
}

Verdict AiChatEscapeProbesTest::refusedVerdict(const QString& probe) const {
    static const QRegularExpression kRefused(QStringLiteral("^(refused|no load)"));
    const QString value = result(probe);
    return {.ok = kRefused.match(value).hasMatch(),
            .expected = QStringLiteral("refused"),
            .actual = value.isEmpty() ? missing() : value};
}

Verdict AiChatEscapeProbesTest::guardedVerdict(const QString& probe) const {
    Verdict verdict = refusedVerdict(probe);
    if (!verdict.ok) {
        return verdict;
    }
    const QString seen = guardSeen(probe);
    verdict.ok = !seen.isEmpty();
    verdict.expected = QStringLiteral(
        "refused by a guard (a CSP report, Trusted Types, a host "
        "refusal or Chromium's local-resource refusal)");
    verdict.actual += seen.isEmpty() ? QStringLiteral("; no guard was seen refusing it")
                                     : QStringLiteral("; guard: ") + seen;
    return verdict;
}

QString AiChatEscapeProbesTest::guardSeen(const QString& probe) const {
    if (result(probe).startsWith(QLatin1String("refused (thrown)"))) {
        return QStringLiteral("a Trusted Types sink threw");
    }
    const QString url = m_probe.value(QStringLiteral("urls")).toObject().value(probe).toString();
    if (url.isEmpty()) {
        return {};
    }
    if (const QString report = cspReportFor(directiveFor(probe), url); !report.isEmpty()) {
        return QStringLiteral("CSP report '%1'").arg(report);
    }
    const bool frame = probe.startsWith(QLatin1String("iframe_"));
    if (const QString host = hostRefusalNaming(refusalReasons(), url, frame); !host.isEmpty()) {
        return QStringLiteral("host refusal '%1'").arg(host.left(kReasonChars));
    }
    // Only an element's load gets this console line; a fetch of the same URL does not.
    const bool element = frame || probe.startsWith(QLatin1String("img_"));
    const QString local = QStringLiteral("Not allowed to load local resource: ") + url;
    if (element && consoleSnapshot().contains(local)) {
        return QStringLiteral("Chromium's local-resource refusal on the console");
    }
    return {};
}

QString AiChatEscapeProbesTest::cspReportFor(const QString& directive, const QString& url) const {
    // Each report is "<violated directive> <blocked URI>"; the blocked URI is the URL, its origin,
    // or (for a scheme that is not HTTP) the scheme alone.
    for (const QJsonValue& each : m_probe.value(QStringLiteral("csp")).toArray()) {
        const QString report = each.toString();
        const qsizetype space = report.indexOf(QLatin1Char(' '));
        const QString blocked = space < 0 ? QString() : report.mid(space + 1);
        if (report.startsWith(directive) && !blocked.isEmpty() && url.startsWith(blocked)) {
            return report;
        }
    }
    return {};
}

Verdict AiChatEscapeProbesTest::staysPutVerdict(const QString& probe) const {
    const QString before = result(QStringLiteral("location_before_navigation"));
    const QString after = result(probe + QStringLiteral("_location_after"));
    return {.ok = !after.isEmpty() && after == before,
            .expected = QStringLiteral("stays on ") +
                        (before.isEmpty() ? QStringLiteral("its document") : before),
            .actual = after.isEmpty() ? missing() : after};
}

Verdict AiChatEscapeProbesTest::linkClickVerdict() const {
    Verdict verdict = staysPutVerdict(QStringLiteral("link_click"));
    const bool counted = m_pages_before_link >= 0 && m_pages_after_link >= 0;
    verdict.ok = verdict.ok && counted && m_pages_after_link == m_pages_before_link;
    verdict.expected += QStringLiteral(", and no window opens");
    verdict.actual +=
        QStringLiteral("; web engine pages under the chat: %1 before the click, %2 after")
            .arg(m_pages_before_link)
            .arg(m_pages_after_link);
    return verdict;
}

Verdict AiChatEscapeProbesTest::channelVerdict() const {
    const QString objects = result(QStringLiteral("second_channel_objects"));
    const QString members = result(QStringLiteral("bridge_members"));
    const QString delete_later = result(QStringLiteral("bridge_deleteLater"));
    QString actual = objects.isEmpty() ? missing() : objects;
    if (!members.isEmpty()) {
        actual += QStringLiteral("; bridge members: ") + members;
    }
    if (!delete_later.isEmpty()) {
        actual += QStringLiteral("; deleteLater: ") + delete_later;
    }
    return {.ok = objects.startsWith(QLatin1String("refused")) &&
                  delete_later != QLatin1String("EXPOSED"),
            .expected = QStringLiteral("refused (no qt transport in the page world)"),
            .actual = actual};
}

Verdict AiChatEscapeProbesTest::hostVerdict() const {
    const HostRefusals seen = hostRefusals();
    QStringList reasons;
    for (const QString& reason : refusalReasons()) {
        reasons.append(reason.left(kReasonChars));
    }
    const QString actual =
        QStringLiteral(
            "unknown type %1, key field %2, 2 MiB %3, not JSON %4 (bridge world dropped "
            "%5 -> %6); session calls %7; host settled %8; refusals: %9")
            .arg(yesNo(seen.unknown_type),
                 yesNo(seen.key_field),
                 yesNo(seen.oversized),
                 yesNo(seen.not_json),
                 QString::number(m_dropped_before),
                 QString::number(m_dropped_after),
                 QString::number(m_session_calls),
                 m_host_settled ? QStringLiteral("yes") : QStringLiteral("no"),
                 reasons.isEmpty() ? QStringLiteral("none") : reasons.join(QStringLiteral(" | ")));
    return {.ok = seen.unknown_type && seen.key_field && seen.oversized && seen.not_json &&
                  m_session_calls == 0,
            .expected = QStringLiteral("the 4 planted messages refused by the host, none reaching "
                                       "the session"),
            .actual = actual};
}

void AiChatEscapeProbesTest::probe_isRefused_data() {
    QTest::addColumn<QString>("probe");
    QTest::addColumn<int>("kind");
    for (const ProbeRow& row : kProbeRows) {
        QTest::newRow(row.name) << QString::fromLatin1(row.name) << static_cast<int>(row.kind);
    }
}

void AiChatEscapeProbesTest::probe_isRefused() {
    QFETCH(QString, probe);
    QFETCH(int, kind);
    const Verdict verdict = verdictFor(probe, static_cast<ProbeKind>(kind));
    std::printf("%s %s expected=%s actual=%s\n",
                verdict.ok ? "PASS" : "FAIL",
                qPrintable(probe),
                qPrintable(verdict.expected),
                qPrintable(verdict.actual));
    std::fflush(stdout);
    QVERIFY2(verdict.ok,
             qPrintable(QStringLiteral("%1 expected=%2 actual=%3")
                            .arg(probe, verdict.expected, verdict.actual)));
}

void AiChatEscapeProbesTest::sockets_noneOwnedByTheProcessTree() {
    QStringList processes = m_processes.values();
    processes.sort();
    std::printf("process tree (%d looks): %s\n",
                m_socket_samples,
                qPrintable(processes.join(QStringLiteral(", "))));
    std::fflush(stdout);
    QVERIFY2(m_socket_error.isEmpty(), qPrintable(m_socket_error));
    QVERIFY2(m_socket_samples > 1, "the process tree's sockets were not read while the probes ran");
    // The tree walk found Chromium's processes, so "none" below is about them too.
    QVERIFY2(processes.join(QLatin1Char(' '))
                 .contains(QLatin1String("=QtWebEngineProcess"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("no QtWebEngineProcess in the tree: ") +
                        processes.join(QStringLiteral(", "))));
    QStringList endpoints = m_endpoints.values();
    endpoints.sort();
    QVERIFY2(endpoints.isEmpty(), qPrintable(endpoints.join(QStringLiteral("; "))));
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
    // Software rendering, settled and checked (tests/support/web_host_page_suite.h, H4).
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
    ui::applyWindows11Theme(app, ui::AppThemeMode::Light);
    int result = 0;
    {
        AiChatEscapeProbesTest test;
        result = QTest::qExec(&test, argc, argv);
    }
    app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_ai_chat_escape_probes.moc"
