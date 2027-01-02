// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flows_canvas_page.cpp
/// @brief The Workflows canvas page live in the web host (label web-runtime: runs only where
/// QtWebEngine loads; W0). The process is prepared as main() prepares it, and the adapter takes
/// the web host as the program does (R5): webHostAvailability(), then a view through
/// createWebHostView, the glue a delay import of this test (sak_link_web_host). The page loads
/// under the TRUSTED CSP and Trusted Types, says hello, asks for the schema, the selection and
/// the list, opens the workflow the panel selects and draws one box per step, and nothing it
/// sends is refused. On the Workflows tab itself, a renderer that stops gives the tab its outline
/// back, and a refusal leaves the canvas where it is.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/flow/flow_library.h"
#include "sak/flow_outline_view.h"
#include "sak/flow_web_canvas.h"
#include "sak/flows_bridge.h"
#include "sak/flows_panel.h"
#include "sak/style_constants.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_runtime.h"
#include "sak/windows11_theme.h"

#include "flow_test_support.h"

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QJsonArray>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineView>

#include <cstdio>
#include <memory>

using namespace sak;
using namespace sak::flow;

namespace {

constexpr int kLoadTimeoutMs = 30'000;
constexpr int kScriptTimeoutMs = 10'000;
constexpr int kSettleMs = 1500;  // and three of the page's hello intervals (bridge.js)
constexpr int kWindowWidth = 1000;
constexpr int kWindowHeight = 700;
constexpr auto kDiskCheck = "disk-check";
constexpr auto kCanvasStopped =
    "The workflow canvas stopped, so the workflow is shown as an outline.";

QStringList typesOf(const QSignalSpy& spy) {
    QStringList types;
    for (const QList<QVariant>& call : spy) {
        types.append(call.at(0).toJsonObject().value(QStringLiteral("type")).toString());
    }
    return types;
}

QVariant runInApplicationWorld(QWebEnginePage* page, const QString& script) {
    QVariant result;
    QEventLoop loop;
    page->runJavaScript(script, QWebEngineScript::ApplicationWorld, [&](const QVariant& value) {
        result = value;
        loop.quit();
    });
    QTimer::singleShot(kScriptTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    return result;
}

/// Posts @p detail (a JavaScript expression) to the host as a message of the page's own, from the
/// page's world, as the page's scripts do.
void postFromPage(QWebEnginePage* page, const QString& detail) {
    QEventLoop loop;
    page->runJavaScript(QStringLiteral(
                            "document.dispatchEvent(new CustomEvent('%1', { detail: %2 })); 1")
                            .arg(QLatin1String(web_host::kPageToHostEvent), detail),
                        QWebEngineScript::MainWorld,
                        [&loop](const QVariant&) { loop.quit(); });
    QTimer::singleShot(kScriptTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
}

/// Puts the one workflow the tests open in @p built_in's flows folder.
bool plantDiskCheck(const QTemporaryDir& built_in) {
    if (!built_in.isValid() || !QDir(built_in.path()).mkpath(QStringLiteral("flows"))) {
        return false;
    }
    QFile file(built_in.filePath(QStringLiteral("flows/disk-check.json")));
    const QByteArray bytes = FlowSchema::canonicalBytes(FlowCollection::Flows,
                                                        flow::test::minimalFlow());
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

/// The label under @p root that reads exactly @p text; null when none does.
QLabel* labelReading(const QWidget* root, const QString& text) {
    for (QLabel* label : root->findChildren<QLabel*>()) {
        if (label->text() == text) {
            return label;
        }
    }
    return nullptr;
}

/// The button under @p root that reads exactly @p text; null when none does.
QPushButton* buttonReading(const QWidget* root, const QString& text) {
    for (QPushButton* button : root->findChildren<QPushButton*>()) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

/// The canvas page loaded in a window over a library holding one workflow, with the bridge's
/// messages and refusals recorded.
struct CanvasRig {
    QTemporaryDir built_in;
    std::unique_ptr<FlowLibrary> library;
    std::unique_ptr<FlowsBridge> bridge;
    std::unique_ptr<QSignalSpy> messages;
    std::unique_ptr<QSignalSpy> refused;
    QWidget window;
    std::unique_ptr<FlowWebCanvas> canvas;

    /// Loads the page; QVERIFY fails the calling test when it cannot.
    void load() {
        QVERIFY(plantDiskCheck(built_in));
        library = std::make_unique<FlowLibrary>(
            built_in.path(), nullptr, FlowLintContext{}, QStringLiteral("no store in this test"));
        bridge = std::make_unique<FlowsBridge>(*library, FlowsBridgeHooks{});
        messages = std::make_unique<QSignalSpy>(bridge.get(), &WebHostBridge::messageFromPage);
        refused = std::make_unique<QSignalSpy>(bridge.get(), &WebHostBridge::refused);
        window.resize(kWindowWidth, kWindowHeight);
        auto* layout = new QVBoxLayout(&window);
        const FlowWebCanvasHost host = FlowWebCanvas::defaultHost();
        const FlowCanvasAvailability reachable = FlowWebCanvas::availability(host);
        QVERIFY2(reachable.available, reachable.available ? "" : qPrintable(reachable.detail));
        auto made = FlowWebCanvas::create(host, bridge.get(), &window, {});
        QVERIFY2(made.has_value(), made.has_value() ? "" : qPrintable(made.error().detail));
        canvas = std::move(*made);
        QCOMPARE(canvas->widget()->parentWidget(), &window);
        layout->addWidget(canvas->widget());
        window.show();
        // The page ran under the CSP and Trusted Types: it reached the host and asked to start.
        QTRY_VERIFY_WITH_TIMEOUT(typesOf(*messages).contains(QStringLiteral("list")),
                                 kLoadTimeoutMs);
    }

    [[nodiscard]] QWebEnginePage* page() const {
        auto* engine = canvas->widget()->findChild<QWebEngineView*>();
        return engine != nullptr ? engine->page() : nullptr;
    }
};

/// The Workflows tab as the program makes it, over a library holding one workflow: its own web
/// host, its canvas made after its first show. It is read through its widgets only.
struct PanelRig {
    QTemporaryDir built_in;
    std::unique_ptr<FlowsPanel> panel;

    /// Shows the tab and waits for its canvas's page; QVERIFY fails the calling test when it
    /// cannot.
    void load() {
        QVERIFY(plantDiskCheck(built_in));
        panel = std::make_unique<FlowsPanel>(std::make_unique<FlowLibrary>(
            built_in.path(), nullptr, FlowLintContext{}, QStringLiteral("no store in this test")));
        panel->resize(kWindowWidth, kWindowHeight);
        panel->show();
        QTRY_VERIFY_WITH_TIMEOUT(engineView() != nullptr, kLoadTimeoutMs);
        QTRY_VERIFY_WITH_TIMEOUT(runInApplicationWorld(engineView()->page(),
                                                       QStringLiteral("document.readyState"))
                                         .toString() == QLatin1String("complete"),
                                 kLoadTimeoutMs);
    }

    [[nodiscard]] QWebEngineView* engineView() const { return panel->findChild<QWebEngineView*>(); }

    [[nodiscard]] FlowOutlineView* outline() const { return panel->findChild<FlowOutlineView*>(); }
};

}  // namespace

class FlowsCanvasPageTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void canvasLoadsOpensTheSelectionAndIsNeverRefused();
    void aConnectedPageSaysHelloNoMore();
    void aBuiltInWorkflowsTextCanBeReadAndCopied();
    void aRiskIsSaidInWords();
    void runNoteIsShownAsTextNeverAsMarkup();
    void aRendererThatStopsGivesTheTabItsOutline();
    void aRefusedPageMessageKeepsTheTabsCanvas();
    void scrollBarsAreTheAppsOwnPill();
};

void FlowsCanvasPageTests::canvasLoadsOpensTheSelectionAndIsNeverRefused() {
    CanvasRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(typesOf(*rig.messages).contains(QStringLiteral("schema")));
    QVERIFY(typesOf(*rig.messages).contains(QStringLiteral("ready")));

    rig.bridge->pushSelect(QString::fromLatin1(kDiskCheck));
    QTRY_VERIFY_WITH_TIMEOUT(typesOf(*rig.messages).contains(QStringLiteral("open")),
                             kLoadTimeoutMs);
    QTest::qWait(kSettleMs);
    QWebEnginePage* page = rig.page();
    QVERIFY(page != nullptr);
    const int boxes =
        runInApplicationWorld(page, QStringLiteral("document.querySelectorAll('.node').length"))
            .toInt();
    QCOMPARE(boxes, flow::test::minimalFlow().value(QStringLiteral("nodes")).toArray().size());
    QCOMPARE(rig.refused->count(), 0);
}

// The page went on saying hello after S.A.K. had answered, and at the fiftieth it said it could not
// reach S.A.K. while it was working (screen check, 2027-01-01).
// Chromium's own bar has a filled triangle at either end (screen check, 2027-01-01). A box that
// always scrolls gives the bar's thickness away: the app's, and painted.
void FlowsCanvasPageTests::scrollBarsAreTheAppsOwnPill() {
    CanvasRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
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
    QTRY_COMPARE_WITH_TIMEOUT(runInApplicationWorld(rig.page(), probe).toString(),
                              expected,
                              kLoadTimeoutMs);
}

void FlowsCanvasPageTests::aConnectedPageSaysHelloNoMore() {
    CanvasRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
    QWebEnginePage* page = rig.page();
    QVERIFY(page != nullptr);
    // The DOM's events reach every world, so this one counts what the page's own script sends.
    QCOMPARE(runInApplicationWorld(
                 page,
                 QStringLiteral("window.sakHellos = 0; document.addEventListener('%1', (event) => "
                                "{ if (String(event.detail).includes('\"hello\"')) "
                                "{ window.sakHellos += 1; } }); window.sakHellos")
                     .arg(QLatin1String(web_host::kPageToHostEvent)))
                 .toInt(),
             0);
    postFromPage(page, QStringLiteral(R"('{"sak":"hello"}')"));
    QCOMPARE(runInApplicationWorld(page, QStringLiteral("window.sakHellos")).toInt(), 1);
    QTest::qWait(kSettleMs);
    QCOMPARE(runInApplicationWorld(page, QStringLiteral("window.sakHellos")).toInt(), 1);
}

// A built-in workflow's fields were disabled: too faint to read, and a long command could not be
// scrolled, selected or copied (screen check, 2027-01-01). Its texts are read-only instead.
void FlowsCanvasPageTests::aBuiltInWorkflowsTextCanBeReadAndCopied() {
    CanvasRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
    rig.bridge->pushSelect(QString::fromLatin1(kDiskCheck));
    QWebEnginePage* page = rig.page();
    QVERIFY(page != nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(
        runInApplicationWorld(
            page, QStringLiteral("document.querySelectorAll('.inspector textarea').length > 0"))
            .toBool(),
        true,
        kLoadTimeoutMs);
    const auto count = [page](const QString& fields) {
        return runInApplicationWorld(
                   page, QStringLiteral("document.querySelectorAll('%1').length").arg(fields))
            .toInt();
    };
    QCOMPARE(count(QStringLiteral(".inspector textarea:disabled, "
                                  ".inspector input:not([type=\"checkbox\"]):disabled")),
             0);
    QCOMPARE(count(QStringLiteral(".inspector textarea:not([readonly])")), 0);
    QCOMPARE(rig.refused->count(), 0);
}

// The run said "Risk: system_change", the schema's own name for it (screen check, 2027-01-01).
void FlowsCanvasPageTests::aRiskIsSaidInWords() {
    CanvasRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
    const QJsonObject card{
        {QStringLiteral("id"), QStringLiteral("card-1")},
        {QStringLiteral("kind"), QStringLiteral("approval")},
        {QStringLiteral("node_id"), QStringLiteral("scan")},
        {QStringLiteral("title"), QStringLiteral("Scan the disk")},
        {QStringLiteral("policy_class"), QStringLiteral("system_change")},
        {QStringLiteral("choices"),
         QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("allow")},
                                {QStringLiteral("label"), QStringLiteral("Allow")}}}}};
    rig.bridge->pushRunEvent(
        QJsonObject{{QStringLiteral("run_id"), QStringLiteral("run-1")},
                    {QStringLiteral("flow_id"), QString::fromLatin1(kDiskCheck)},
                    {QStringLiteral("flow_name"), QStringLiteral("Disk check")},
                    {QStringLiteral("mode"), QStringLiteral("assisted")},
                    {QStringLiteral("state"), QStringLiteral("open")},
                    {QStringLiteral("cards"), QJsonArray{card}}});
    QWebEnginePage* page = rig.page();
    QVERIFY(page != nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(
        runInApplicationWorld(
            page,
            QStringLiteral("(function () { const risk = document.querySelector('.run-card .muted');"
                           " return risk ? risk.textContent : ''; })()"))
            .toString(),
        QStringLiteral("Risk: system change"),
        kLoadTimeoutMs);
    QCOMPARE(rig.refused->count(), 0);
}

// A running step's progress note is a tool's text: the run view shows it as literal text, so
// markup in it is never parsed (no element made, no handler run).
void FlowsCanvasPageTests::runNoteIsShownAsTextNeverAsMarkup() {
    CanvasRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
    const QString note = QStringLiteral("<img src=x onerror=\"document.title='pwned'\"> 50% done");
    const QJsonObject item{{QStringLiteral("node_id"), QStringLiteral("scan")},
                           {QStringLiteral("title"), QStringLiteral("Scan the disk")},
                           {QStringLiteral("status"), QStringLiteral("running")},
                           {QStringLiteral("note"), note}};
    rig.bridge->pushRunEvent(
        QJsonObject{{QStringLiteral("run_id"), QStringLiteral("run-1")},
                    {QStringLiteral("flow_id"), QString::fromLatin1(kDiskCheck)},
                    {QStringLiteral("flow_name"), QStringLiteral("Disk check")},
                    {QStringLiteral("mode"), QStringLiteral("assisted")},
                    {QStringLiteral("state"), QStringLiteral("open")},
                    {QStringLiteral("items"), QJsonArray{item}}});
    QTest::qWait(kSettleMs);
    QWebEnginePage* page = rig.page();
    QVERIFY(page != nullptr);
    const QString shown =
        runInApplicationWorld(page,
                              QStringLiteral("(function () { const n = "
                                             "document.querySelector('.run-item .run-note'); "
                                             "return n ? n.textContent : ''; })()"))
            .toString();
    QCOMPARE(shown, note);
    QCOMPARE(runInApplicationWorld(
                 page, QStringLiteral("document.querySelectorAll('.run-item img').length"))
                 .toInt(),
             0);
    QVERIFY(runInApplicationWorld(page, QStringLiteral("document.title")).toString() !=
            QStringLiteral("pwned"));
    QCOMPARE(rig.refused->count(), 0);
}

// A renderer that stops takes the canvas with it: the Workflows tab drops that canvas and shows
// its outline, with the notice and Show canvas. The stop is the page's own signal, as Qt WebEngine
// sends it; nothing of S.A.K.'s is stood in for.
void FlowsCanvasPageTests::aRendererThatStopsGivesTheTabItsOutline() {
    PanelRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
    const QPointer<QWebEngineView> engine = rig.engineView();
    QVERIFY(rig.outline() != nullptr);
    QVERIFY(rig.outline()->isHidden());
    Q_EMIT engine->page()->renderProcessTerminated(QWebEnginePage::CrashedTerminationStatus, 1);
    QTRY_VERIFY(engine.isNull());
    QVERIFY(rig.engineView() == nullptr);
    QVERIFY(!rig.outline()->isHidden());
    QLabel* notice = labelReading(rig.panel.get(), QString::fromLatin1(kCanvasStopped));
    QVERIFY2(notice != nullptr, "the tab does not say the canvas stopped");
    QTRY_VERIFY(notice->isVisible());
    QVERIFY(buttonReading(rig.panel.get(), QStringLiteral("Show canvas")) != nullptr);
}

// A refusal is not a stop: a message the host's parse refuses (a type that is not a word), posted
// from the page's world, is refused by the web host (WebHostView::refuse), the page stays where
// it is, and the Workflows tab keeps its canvas, with no notice.
void FlowsCanvasPageTests::aRefusedPageMessageKeepsTheTabsCanvas() {
    PanelRig rig;
    rig.load();
    if (QTest::currentTestFailed()) {
        return;
    }
    const QPointer<QWebEngineView> engine = rig.engineView();
    // The view the panel holds: what it refuses, it reports as pageFailed.
    QSignalSpy refused(engine->parentWidget(), SIGNAL(pageFailed(QString)));
    QVERIFY(refused.isValid());
    QCOMPARE(runInApplicationWorld(engine->page(),
                                   QStringLiteral("window.sakStays = 'here'; window.sakStays"))
                 .toString(),
             QStringLiteral("here"));
    postFromPage(engine->page(), QStringLiteral(R"('{"type":"no-such"}')"));
    QTRY_VERIFY_WITH_TIMEOUT(!refused.isEmpty(), kLoadTimeoutMs);
    const QString reason = refused.first().at(0).toString();
    QVERIFY2(reason.contains(QStringLiteral("without a type made of a letter")),
             qPrintable(reason));
    QTest::qWait(kSettleMs);
    QVERIFY2(!engine.isNull(), "a refusal dropped the canvas");
    QCOMPARE(rig.engineView(), engine.data());
    QVERIFY(rig.outline()->isHidden());
    QVERIFY(labelReading(rig.panel.get(), QString::fromLatin1(kCanvasStopped)) == nullptr);
    QCOMPARE(runInApplicationWorld(engine->page(), QStringLiteral("window.sakStays")).toString(),
             QStringLiteral("here"));
}

int main(int argc, char** argv) {
    // As main() does: the working directory children are given, then the web host's process
    // set-up from the policy DLL (whether the run is elevated is main()'s answer), both before
    // the application object; nothing of the glue or QtWebEngine is loaded yet.
    app_paths::captureChildWorkingDirectory();
    const auto prepared =
        WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    QApplication app(argc, argv);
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
    FlowsCanvasPageTests test;
    const int result = QTest::qExec(&test, argc, argv);
    app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_flows_canvas_page.moc"
