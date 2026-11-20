// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flows_canvas_page.cpp
/// @brief The Workflows canvas page live in the web host (label web-runtime: runs only where
/// QtWebEngine loads; W0). The process is prepared as main() prepares it, and the adapter takes
/// the web host as the program does (R5): webHostAvailability(), then a view through
/// createWebHostView, the glue a delay import of this test (sak_link_web_host). The page loads
/// under the TRUSTED CSP and Trusted Types, says hello, asks for the schema, the selection and
/// the list, opens the workflow the panel selects and draws one box per step, and nothing it
/// sends is refused.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/flow/flow_library.h"
#include "sak/flow_web_canvas.h"
#include "sak/flows_bridge.h"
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
constexpr int kSettleMs = 1500;
constexpr int kWindowWidth = 1000;
constexpr int kWindowHeight = 700;
constexpr auto kDiskCheck = "disk-check";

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
        QVERIFY(built_in.isValid() && QDir(built_in.path()).mkpath(QStringLiteral("flows")));
        QFile file(built_in.filePath(QStringLiteral("flows/disk-check.json")));
        const QByteArray bytes = FlowSchema::canonicalBytes(FlowCollection::Flows,
                                                            flow::test::minimalFlow());
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
        file.close();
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
        auto made = FlowWebCanvas::create(host, bridge.get(), &window);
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

}  // namespace

class FlowsCanvasPageTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void canvasLoadsOpensTheSelectionAndIsNeverRefused();
    void runNoteIsShownAsTextNeverAsMarkup();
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
