// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_main_window_help.cpp
/// @brief What the Help and About tabs send people to and tell them, and where Workflows opens
/// (a sub-tab of the AI panel, not a main tab).

#include "sak/advanced_search_panel.h"
#include "sak/advanced_uninstall_panel.h"
#include "sak/app_installation_panel.h"
#include "sak/app_paths.h"
#include "sak/bandwidth_tester.h"
#include "sak/diagnostic_benchmark_panel.h"
#include "sak/eliding_status_bar.h"
#include "sak/flows_panel.h"
#include "sak/image_flasher_panel.h"
#include "sak/main_window.h"
#include "sak/offline_deployment_worker.h"
#include "sak/organizer_panel.h"
#include "sak/ost_converter_widget.h"
#include "sak/package_internalization_engine.h"
#include "sak/panel_chrome.h"
#include "sak/partition_manager_panel.h"
#include "sak/process_runner.h"
#include "sak/whole_tabs_tab_bar.h"
#include "sak/widget_helpers.h"
#include "sak/windows11_theme.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSizeGrip>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QtTest/QtTest>
#include <QUrl>

#include <algorithm>
#include <string>

#include <windows.h>

namespace {

/// Catches what a click would have opened in the browser, and the working directory the browser
/// would have had: sak::openWebUrlInShell consults the process fault injector before the shell, so
/// no test opens a real browser. Make one only around the click: it stands in for every launch.
class BrowserCatcher {
public:
    BrowserCatcher()
        : m_guard([this](const QString& address,
                         const QStringList& args) -> std::optional<sak::ProcessResult> {
            addresses << address;
            directories << args;
            sak::ProcessResult accepted;
            accepted.exit_code = 0;
            return accepted;
        }) {}

    QStringList addresses;
    QList<QStringList> directories;

private:
    sak::ScopedProcessFaultInjector m_guard;
};

QPushButton* buttonReading(const QWidget& root, const QString& text) {
    const auto buttons = root.findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

}  // namespace

class MainWindowHelpTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void wikiButtonOpensTheSiteWiki();
    void helpLinksOpenInTheChildWorkingDirectory();
    void aboutTextDescribesTheAppAsItIs_data();
    void aboutTextDescribesTheAppAsItIs();
    void ostConverterHeaderNamesItsOneFormat();
    void aboutVersionLineReadsAsADate();
    void aboutTestingTextQuotesTheCertification();
    void iperfAdministratorMessageFitsTheStatusBar();
    void aiStatusLabelStandsAsideOnlyWhileAMessageShows();
    void timedStatusMessageWaitsForTheBoxToClose();
    void progressBarGoesAsIdleWhenNothingRan();
    void everyPanelsResetReachesTheStatusBar();
    void offlineRefusalStatusFitsAt1024();
    void longStatusKeepsItsEndAndSaysAllInItsTooltip();
    void scrollingTabStripShowsNoPieceOfATab();
    void mainWindowHasNoWorkflowsTab();
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    void workflowsIsASubTabOfTheAiPanel();
#endif
};

namespace {

// The smallest screen the app is laid out for.
constexpr int kSmallScreenWidth = 1024;
constexpr int kSmallScreenHeight = 768;
// A timed message's time in the box test: long beside the event loop's own delays, which an ASan
// build multiplies.
constexpr int kHeldMessageMs = 2000;
// Free space on the drive in the refusal the fit test makes: 3 MB, where 512 MB is needed.
constexpr qint64 kRefusalFreeBytes = qint64{3} * 1024 * 1024;
constexpr qint64 kRefusalNeededBytes = qint64{512} * 1024 * 1024;

/// The width @p text takes in Segoe UI at @p pixel_size, as Windows itself draws it at 96 DPI. The
/// offscreen test platform draws every glyph as a box as wide as the font is tall, so its own
/// measure of a sentence is about twice a real font's.
int segoeUiTextWidth(const QString& text, int pixel_size) {
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = CreateFontW(-pixel_size,
                             0,
                             0,
                             0,
                             FW_NORMAL,
                             FALSE,
                             FALSE,
                             FALSE,
                             DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY,
                             DEFAULT_PITCH,
                             L"Segoe UI");
    HGDIOBJ previous = SelectObject(dc, font);
    const std::wstring wide = text.toStdWString();
    SIZE size{};
    const bool measured =
        GetTextExtentPoint32W(dc, wide.c_str(), static_cast<int>(wide.size()), &size) != FALSE;
    SelectObject(dc, previous);
    DeleteObject(font);
    DeleteDC(dc);
    return measured ? static_cast<int>(size.cx) : -1;
}

/// The width QStatusBar gives a timed message: from 6 px in to 2 px short of the first permanent
/// widget it shows (QStatusBarPrivate::messageRect). Its other widgets are hidden meanwhile.
int timedMessageRoom(const QStatusBar* bar) {
    int right = bar->width() - 12;
    for (const auto* child : bar->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
        if (child->isVisible() && qobject_cast<const QSizeGrip*>(child) == nullptr) {
            right = (std::min)(right, child->x() - 2);
        }
    }
    return right - 6;
}

/// The main tab strip: the window's WholeTabsTabBar with the most tabs.
sak::WholeTabsTabBar* mainTabBar(const QWidget& window) {
    sak::WholeTabsTabBar* main = nullptr;
    // WholeTabsTabBar has no Q_OBJECT of its own, so it is found as the QTabBar it is.
    for (auto* bar : window.findChildren<QTabBar*>()) {
        auto* candidate = dynamic_cast<sak::WholeTabsTabBar*>(bar);
        if (candidate != nullptr && (main == nullptr || candidate->count() > main->count())) {
            main = candidate;
        }
    }
    return main;
}

/// The arrow that scrolls @p bar toward its last tab, when it shows.
QToolButton* forwardArrow(const QTabBar& bar) {
    for (auto* button : bar.findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
        if (button->isVisible() && button->geometry().center().x() > bar.width() / 2) {
            return button;
        }
    }
    return nullptr;
}

/// Where, in @p image of the window, a piece of a cut tab of @p bar shows: a pixel of it that is
/// not the strip's own background, read at the same x on the strip's margin above the tabs. Empty
/// when none does. @p cut_seen counts the cut tabs met.
QString pieceOfACutTab(const QImage& image,
                       const sak::WholeTabsTabBar& bar,
                       QPoint origin,
                       int& cut_seen) {
    const auto [left, right] = bar.roomBetweenArrows();
    for (int index = 0; index < bar.count(); ++index) {
        if (!bar.isCut(index)) {
            continue;
        }
        ++cut_seen;
        const QRect tab = bar.tabRect(index).translated(origin);
        const int from = std::max(tab.left(), origin.x() + left);
        const int to = std::min(tab.right(), origin.x() + right - 1);
        for (int x = from; x <= to; ++x) {
            const QRgb strip = image.pixel(x, origin.y());
            for (int y = tab.top(); y <= tab.bottom(); ++y) {
                if (image.pixel(x, y) != strip) {
                    return QStringLiteral("tab %1 (%2) at %3,%4")
                        .arg(index)
                        .arg(bar.tabText(index))
                        .arg(x)
                        .arg(y);
                }
            }
        }
    }
    return {};
}

/// Makes the tab named @p name current, in whichever of @p window's tab widgets has it.
void showTabNamed(const QWidget& window, const QString& name) {
    for (auto* tabs : window.findChildren<QTabWidget*>()) {
        for (int index = 0; index < tabs->count(); ++index) {
            if (tabs->tabText(index) == name) {
                tabs->setCurrentIndex(index);
            }
        }
    }
}

/// The ElidingLabel in @p bar that holds @p text whole.
sak::ElidingLabel* elidingLabelHolding(const QStatusBar* bar, const QString& text) {
    // ElidingLabel has no Q_OBJECT of its own, so it is found as the QLabel it is.
    for (auto* label : bar->findChildren<QLabel*>()) {
        auto* candidate = dynamic_cast<sak::ElidingLabel*>(label);
        if (candidate != nullptr && candidate->fullText() == text) {
            return candidate;
        }
    }
    return nullptr;
}

/// With SAK_THEME_SCREENSHOT_DIR set, saves @p picture there as @p name.
void saveShot(const QPixmap& picture, const QString& name) {
    const QString shots = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
    if (!shots.isEmpty()) {
        picture.save(QDir(shots).filePath(name));
    }
}

/// The AI status label in @p bar: the permanent label the AI Assistant tab fills.
/// The AI Assistant's status label: the old chat's details start "AI:"; with the web host the
/// Chat page's own state starts "Chat:" (AiAssistantPanel::chatStatusDetails, D-C11).
QLabel* aiStatusLabel(const QStatusBar* bar) {
    for (auto* label : bar->findChildren<QLabel*>(Qt::FindDirectChildrenOnly)) {
        if (label->text().startsWith(QStringLiteral("AI:")) ||
            label->text().startsWith(QStringLiteral("Chat:"))) {
            return label;
        }
    }
    return nullptr;
}

}  // namespace

// A timed status message is drawn only up to the status bar's first permanent widget. On the AI
// Assistant tab the AI status label, which takes all the free space, left it about 77 px at 1280
// px: every timed message there was cut after a dozen letters. The label now stands aside while a
// timed message shows. Measured with Segoe UI as Windows draws it at the theme's size, against
// the room the bar gives the message with the AI label present before it: the iPerf3 server's
// refusal (cut off at "S.A" in the capture of 1db87df4) and the longest other timed message fit
// whole at 1280 px, and at 1024 px their leading clause does. The room is measured with the
// offscreen platform's box glyphs, which make the permanent widgets wider than they are, so the
// real room is larger still.
void MainWindowHelpTests::iperfAdministratorMessageFitsTheStatusBar() {
    struct Message {
        QString text;
        QString leading;  ///< What must not be cut at 1024 px.
    };
    const QList<Message> messages{
        {sak::BandwidthTester::needsElevationMessage(),
         QStringLiteral("Run as Admin to start the iPerf3 server")},
        {QStringLiteral("Disk inventory changed while the operation was being reviewed. Refresh "
                        "and confirm it again."),
         QStringLiteral("Disk inventory changed while the operation was being reviewed.")}};
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    for (const int width : {1280, 1024}) {
        sak::MainWindow window;
        window.resize(width, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QApplication::processEvents();
        QStatusBar* bar = window.statusBar();
        QLabel* ai = aiStatusLabel(bar);
        QVERIFY2(ai != nullptr && ai->isVisible(), "the AI Assistant tab opens with its label");
        const QFont font = bar->font();
        const int pixels = font.pixelSize() > 0 ? font.pixelSize()
                                                : qRound(font.pointSizeF() * 96.0 / 72.0);
        for (const Message& message : messages) {
            QVERIFY(message.text.startsWith(message.leading));
            QVERIFY(QMetaObject::invokeMethod(
                &window, "updateStatus", Q_ARG(QString, message.text), Q_ARG(int, 5000)));
            const int room = timedMessageRoom(bar);
            const int whole = segoeUiTextWidth(message.text, pixels);
            const int leading = segoeUiTextWidth(message.leading, pixels);
            qInfo().noquote() << width << "px window:" << room << "px of room;" << whole << "px for"
                              << message.text << ";" << leading << "px for its lead";
            QVERIFY2(leading > 0 && (width == 1280 ? whole : leading) <= room,
                     qPrintable(QStringLiteral("%1 px: %2 px (lead %3 px) in %4 px: %5")
                                    .arg(width)
                                    .arg(whole)
                                    .arg(leading)
                                    .arg(room)
                                    .arg(message.text)));
        }
        bar->clearMessage();
    }
}

// The AI status label's place is worked out afresh, never toggled: a message replacing a message
// keeps it aside, the bar clearing brings it back, and on another tab, where it is not shown, a
// message clearing does not show it.
void MainWindowHelpTests::aiStatusLabelStandsAsideOnlyWhileAMessageShows() {
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    sak::MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();
    QStatusBar* bar = window.statusBar();
    QLabel* ai = aiStatusLabel(bar);
    QVERIFY2(ai != nullptr && ai->isVisible(), "the AI Assistant tab opens with its label");
    bar->showMessage(QStringLiteral("first"), 5000);
    bar->showMessage(QStringLiteral("second"), 5000);
    QVERIFY(!ai->isVisible());
    bar->clearMessage();
    QVERIFY(ai->isVisible());
    QTabWidget* tabs = nullptr;
    for (auto* candidate : window.findChildren<QTabWidget*>()) {
        if (candidate->count() > 1 &&
            candidate->tabText(candidate->currentIndex()) == QStringLiteral("AI Assistant")) {
            tabs = candidate;
        }
    }
    QVERIFY2(tabs != nullptr, "the main tabs, on the AI Assistant tab");
    const int ai_tab = tabs->currentIndex();
    tabs->setCurrentIndex(ai_tab == 0 ? 1 : 0);
    QApplication::processEvents();
    QVERIFY(!ai->isVisible());
    bar->showMessage(QStringLiteral("elsewhere"), 5000);
    bar->clearMessage();
    QVERIFY(!ai->isVisible());
    tabs->setCurrentIndex(ai_tab);
    QApplication::processEvents();
    QVERIFY(ai->isVisible());
}

// Fix batch 5 (E): Offline Deploy's refusal put its message on the status bar as its box opened,
// with 5 s to run, and the box did not stop that time: anyone who read the box for longer came
// back to "Ready". A timed message's time now begins when the last modal window closes, so the
// message is there, whole, for its time after the box. At 1024x768, the smallest screen the app
// is laid out for.
void MainWindowHelpTests::timedStatusMessageWaitsForTheBoxToClose() {
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    sak::MainWindow window;
    window.resize(kSmallScreenWidth, kSmallScreenHeight);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QStatusBar* bar = window.statusBar();
    const QString message = QStringLiteral("Build Offline Bundle: not enough free space on V:");
    QVERIFY(QMetaObject::invokeMethod(
        &window, "updateStatus", Q_ARG(QString, message), Q_ARG(int, kHeldMessageMs)));

    // As a panel does it: the message, then the box, read for twice the message's time.
    QMessageBox box(QMessageBox::Warning,
                    QStringLiteral("Build Offline Bundle"),
                    QStringLiteral("Not enough free space for the work files."),
                    QMessageBox::Ok,
                    &window);
    QString while_open;
    QTimer::singleShot(2 * kHeldMessageMs, &box, [&box, &while_open, bar]() {
        while_open = bar->currentMessage();
        box.accept();
    });
    box.exec();
    QCOMPARE(while_open, message);

    // Its whole time again from the box closing, and then it goes.
    QTest::qWait(kHeldMessageMs / 4);
    QCOMPARE(bar->currentMessage(), message);
    QTRY_VERIFY_WITH_TIMEOUT(bar->currentMessage().isEmpty(), 2 * kHeldMessageMs);
}

// Fix batch 5 (F): Offline Deploy's refusal ended the status bar's progress bar at its maximum, the
// only end it had, so the bar read 100% though nothing had started, and in the dark theme it took
// room the refusal's message needed. A run that did not reach its end now hides the bar at once,
// as when idle, and the message after it has its time, not the running work's. At 1024x768.
void MainWindowHelpTests::progressBarGoesAsIdleWhenNothingRan() {
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Dark);
    const auto light =
        qScopeGuard([]() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    sak::MainWindow window;
    window.resize(kSmallScreenWidth, kSmallScreenHeight);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QStatusBar* bar = window.statusBar();
    auto* progress = bar->findChild<QProgressBar*>();
    QVERIFY(progress != nullptr);

    // As Offline Deploy's worker does it: a run of three said to start, then refused.
    QVERIFY(QMetaObject::invokeMethod(&window, "updateProgress", Q_ARG(int, 0), Q_ARG(int, 3)));
    QVERIFY(progress->isVisible());
    QVERIFY(QMetaObject::invokeMethod(&window, "resetProgress"));
    QVERIFY2(!progress->isVisible(), "the bar goes at once, as when idle");
    QVERIFY2(progress->value() < progress->maximum(), "and does not read 100%");

    const QString message = QStringLiteral("Build Offline Bundle: not enough free space on V:");
    QVERIFY(QMetaObject::invokeMethod(
        &window, "updateStatus", Q_ARG(QString, message), Q_ARG(int, kHeldMessageMs)));
    QCOMPARE(bar->currentMessage(), message);
    QTRY_VERIFY_WITH_TIMEOUT(bar->currentMessage().isEmpty(), 2 * kHeldMessageMs);
    QVERIFY(!progress->isVisible());
}

// Fix batch 5 (F): each panel whose work shows in the status bar's progress bar can end it as
// when idle. The audit mode builds every tool tab, as the accessibility scan does.
void MainWindowHelpTests::everyPanelsResetReachesTheStatusBar() {
    qApp->setProperty("sakAccessibilityAudit", true);
    const auto restore =
        qScopeGuard([]() { qApp->setProperty("sakAccessibilityAudit", QVariant()); });
    sak::MainWindow window;
    auto* progress = window.statusBar()->findChild<QProgressBar*>();
    QVERIFY(progress != nullptr);
    const auto endsAsIdle = [&window, progress](QObject* panel, auto reset) {
        if (panel == nullptr) {
            return false;
        }
        (void)QMetaObject::invokeMethod(&window, "updateProgress", Q_ARG(int, 0), Q_ARG(int, 3));
        const bool shown = !progress->isHidden();
        reset();
        return shown && progress->isHidden();
    };
    auto* organizer = window.findChild<sak::OrganizerPanel*>();
    QVERIFY2(endsAsIdle(organizer, [organizer]() { Q_EMIT organizer->progressReset(); }),
             "Organizer");
    auto* search = window.findChild<sak::AdvancedSearchPanel*>();
    QVERIFY2(endsAsIdle(search, [search]() { Q_EMIT search->progressReset(); }), "Search");
    auto* partitions = window.findChild<sak::PartitionManagerPanel*>();
    QVERIFY2(endsAsIdle(partitions, [partitions]() { Q_EMIT partitions->progressReset(); }),
             "Partition Manager");
    auto* flasher = window.findChild<sak::ImageFlasherPanel*>();
    QVERIFY2(endsAsIdle(flasher, [flasher]() { Q_EMIT flasher->progressReset(); }),
             "Image Flasher");
    auto* diagnostics = window.findChild<sak::DiagnosticBenchmarkPanel*>();
    QVERIFY2(endsAsIdle(diagnostics, [diagnostics]() { Q_EMIT diagnostics->progressReset(); }),
             "Diagnostics");
    auto* install = window.findChild<sak::AppInstallationPanel*>();
    QVERIFY2(endsAsIdle(install, [install]() { Q_EMIT install->progressReset(); }),
             "App Installation");
    auto* uninstall = window.findChild<sak::AdvancedUninstallPanel*>();
    QVERIFY2(endsAsIdle(uninstall, [uninstall]() { Q_EMIT uninstall->progressReset(); }),
             "Advanced Uninstall");
    auto* converter = window.findChild<sak::OstConverterWidget*>();
    QVERIFY2(endsAsIdle(converter, [converter]() { Q_EMIT converter->progressReset(); }),
             "OST Converter");
}

// Fix batch 5 (E): the status bar's message was the refusal's whole sentence, cut after "Free some
// space" at 1280 px. It is now the short form, "Build Offline Bundle: not enough free space on V:",
// and the box says the sentence. Every refusal and failure the offline worker reports is measured
// here, for each action, with the drive named as Windows names it and as the longer "the drive
// S.A.K. runs from" said when Windows cannot: each fits whole at 1024 px, the progress bar hidden
// as a refusal leaves it (fix batch 5, F).
void MainWindowHelpTests::offlineRefusalStatusFitsAt1024() {
    const QString fallback = QStringLiteral("the drive S.A.K. runs from");
    const QString work_root = QStringLiteral("V:/SAK/data/temp/run-1");
    QStringList errors;
    for (const qint64 free_bytes : {kRefusalFreeBytes, qint64{-1}}) {
        const auto previous = sak::PackageInternalizationEngine::setFreeSpaceProbeForTesting(
            [free_bytes](const QString& /*folder*/) { return free_bytes; });
        const QString refusal =
            sak::PackageInternalizationEngine::workSpaceRefusal(work_root, kRefusalNeededBytes);
        (void)sak::PackageInternalizationEngine::setFreeSpaceProbeForTesting(previous);
        QVERIFY2(refusal.contains(QStringLiteral(" on V:")), qPrintable(refusal));
        errors << refusal << QString(refusal).replace(QStringLiteral("V:"), fallback);
    }
    using Refusal = sak::OfflineDeploymentWorker::WorkDirRefusal;
    for (const Refusal reason :
         {Refusal::Foreign, Refusal::Link, Refusal::CannotCreate, Refusal::CannotWrite}) {
        for (const QString& drive : {QStringLiteral("V:"), fallback}) {
            errors << sak::OfflineDeploymentWorker::workDirRefusal(reason, drive);
        }
    }
    errors << QStringLiteral("Failed to write manifest to V:/Bundles/Kiosk POS 2026-11-14/output")
           << QStringLiteral("No packages could be internalized; nothing to bundle")
           << QStringLiteral("Bundle build cancelled before completion")
           << QStringLiteral("Failed to write the List payload manifest")
           << QStringLiteral("Too many packages: 501 (max 500)")
           << QStringLiteral("Manifest is empty or unreadable")
           << QStringLiteral("An operation is already running");

    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    sak::MainWindow window;
    window.resize(kSmallScreenWidth, kSmallScreenHeight);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();
    QStatusBar* bar = window.statusBar();
    const auto clear = qScopeGuard([bar]() { bar->clearMessage(); });
    const QFont font = bar->font();
    const int pixels = font.pixelSize() > 0 ? font.pixelSize()
                                            : qRound(font.pointSizeF() * 96.0 / 72.0);
    for (const QString& action : {QStringLiteral("Build Offline Bundle"),
                                  QStringLiteral("Direct Download"),
                                  QStringLiteral("Install from Bundle")}) {
        for (const QString& error : errors) {
            const QString status = sak::AppInstallationPanel::offlineErrorStatus(action, error);
            QVERIFY(status.startsWith(action + QStringLiteral(": ")));
            QVERIFY(QMetaObject::invokeMethod(
                &window, "updateStatus", Q_ARG(QString, status), Q_ARG(int, 5000)));
            const int room = timedMessageRoom(bar);
            const int width = segoeUiTextWidth(status, pixels);
            QVERIFY2(width > 0 && width <= room,
                     qPrintable(QStringLiteral("%1 px in %2 px: %3 (from: %4)")
                                    .arg(width)
                                    .arg(room)
                                    .arg(status, error)));
        }
    }
}

// The button opened a GitHub wiki that does not exist, and its name and tooltip said GitHub.
void MainWindowHelpTests::wikiButtonOpensTheSiteWiki() {
    sak::MainWindow window;
    QPushButton* wiki = nullptr;
    const auto buttons = window.findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button->text() == QStringLiteral("Open Help Wiki")) {
            wiki = button;
        }
    }
    QVERIFY(wiki != nullptr);
    QVERIFY2(!wiki->accessibleName().contains(QStringLiteral("GitHub")),
             qPrintable(wiki->accessibleName()));
    QVERIFY2(!wiki->toolTip().contains(QStringLiteral("GitHub")), qPrintable(wiki->toolTip()));

    BrowserCatcher catcher;
    wiki->click();

    QCOMPARE(catcher.addresses, QStringList{QStringLiteral("https://sakutility.com/wiki")});
    QCOMPARE(catcher.directories,
             QList<QStringList>{QStringList{sak::app_paths::childWorkingDirectory()}});
}

// Ruling 2026-11-22: the browser a help button or an About link starts gets the child working
// directory, as every program S.A.K. starts does. Qt's own link handling
// (QDesktopServices::openUrl) names none, so the browser would inherit ours: the program's folder
// on a flash drive.
void MainWindowHelpTests::helpLinksOpenInTheChildWorkingDirectory() {
    sak::MainWindow window;
    const QString feature =
        QUrl(QStringLiteral("https://github.com/RandyNorthrup/S.A.K.-Utility/issues/new"
                            "?template=feature_request.yml&title=%5BFeature+Request%5D%3A+"))
            .toString(QUrl::FullyEncoded);
    const QString bug =
        QUrl(QStringLiteral("https://github.com/RandyNorthrup/S.A.K.-Utility/issues/new"
                            "?template=bug_report.yml&title=%5BBug%5D%3A+"))
            .toString(QUrl::FullyEncoded);
    QStringList expected{feature, bug, QStringLiteral("https://discord.gg/pMh2n9kSK3")};
    QList<QPushButton*> buttons;
    for (const QString& text : {QStringLiteral("Request a Feature"),
                                QStringLiteral("Report a Bug"),
                                QStringLiteral("Join Discord")}) {
        buttons << buttonReading(window, text);
        QVERIFY2(buttons.last() != nullptr, qPrintable(text));
    }

    // The About tabs open no link themselves; each link they show goes to the helper.
    QList<QTextBrowser*> about_tabs;
    const auto browsers = window.findChildren<QTextBrowser*>();
    for (QTextBrowser* browser : browsers) {
        if (browser->property("sakThemedHtmlBrowser").toBool()) {
            about_tabs << browser;
        }
    }
    QCOMPARE(about_tabs.size(), 3);

    BrowserCatcher catcher;
    for (QPushButton* button : buttons) {
        button->click();
    }
    for (QTextBrowser* browser : about_tabs) {
        QVERIFY(!browser->openExternalLinks());
        QVERIFY(!browser->openLinks());
        Q_EMIT browser->anchorClicked(QUrl(QStringLiteral("https://www.qt.io/")));
        expected << QStringLiteral("https://www.qt.io/");
    }

    QCOMPARE(catcher.addresses, expected);
    const QStringList directory{sak::app_paths::childWorkingDirectory()};
    QCOMPARE(catcher.directories, QList<QStringList>(expected.size(), directory));
}

void MainWindowHelpTests::aboutTextDescribesTheAppAsItIs_data() {
    QTest::addColumn<QString>("phrase");
    QTest::addColumn<bool>("present");

    // Each of these described a feature the app does not have.
    QTest::newRow("reboot-scheduled cleanup") << "reboot scheduling" << false;
    QTest::newRow("converter formats") << "conversion to EML" << false;
    QTest::newRow("scan on the install tab") << "Scan installed apps, match" << false;

    QTest::newRow("converter output") << "bulk conversion to MBOX" << true;
    QTest::newRow("backup records the match") << "known Chocolatey package" << true;
    QTest::newRow("network report") << "HTML or JSON reports" << true;
}

void MainWindowHelpTests::aboutTextDescribesTheAppAsItIs() {
    QFETCH(QString, phrase);
    QFETCH(bool, present);

    sak::MainWindow window;
    QTextBrowser* about = nullptr;
    const auto browsers = window.findChildren<QTextBrowser*>();
    for (QTextBrowser* browser : browsers) {
        if (browser->accessibleName() == QStringLiteral("About S.A.K. Utility")) {
            about = browser;
        }
    }
    QVERIFY(about != nullptr);
    QCOMPARE(about->toPlainText().contains(phrase), present);
}

// UI review F37: the compiler's raw date ("Nov  4 2026") after an em dash.
void MainWindowHelpTests::aboutVersionLineReadsAsADate() {
    sak::MainWindow window;
    QStringList lines;
    for (const QLabel* label : window.findChildren<QLabel*>()) {
        if (label->text().startsWith(QStringLiteral("Version "))) {
            lines << label->text();
        }
    }
    QCOMPARE(lines.size(), 1);
    static const QRegularExpression kLine(
        QStringLiteral(R"(^Version \S+ - [A-Z][a-z]+ \d{1,2}, \d{4}$)"));
    QVERIFY2(kLine.match(lines.first()).hasMatch(), qPrintable(lines.first()));
}

void MainWindowHelpTests::ostConverterHeaderNamesItsOneFormat() {
    sak::MainWindow window;

    // The tool tabs are built the first time they are opened.
    const auto main_tabs = window.findChildren<QTabWidget*>();
    for (QTabWidget* tabs : main_tabs) {
        for (int index = 0; index < tabs->count(); ++index) {
            if (tabs->tabText(index) == QStringLiteral("Email Tools")) {
                tabs->setCurrentIndex(index);
            }
        }
    }
    const auto findEmailTabs = [&window]() -> QTabWidget* {
        const auto tab_widgets = window.findChildren<QTabWidget*>();
        for (QTabWidget* tabs : tab_widgets) {
            if (tabs->accessibleName() == QStringLiteral("Email tools tabs")) {
                return tabs;
            }
        }
        return nullptr;
    };
    QTRY_VERIFY(findEmailTabs() != nullptr);
    findEmailTabs()->setCurrentIndex(1);

    QStringList subtitles;
    const auto labels = window.findChildren<QLabel*>();
    for (const QLabel* label : labels) {
        if (label->text().startsWith(QStringLiteral("Bulk OST/PST"))) {
            subtitles << label->text();
        }
    }
    QCOMPARE(subtitles, QStringList{QStringLiteral("Bulk OST/PST file conversion to MBOX")});
}

namespace {

/// @p text split into its sentences: each ends at a full stop followed by a space and a capital,
/// so "v0.9.3" and "512 GB" stay inside theirs.
QStringList sentencesOf(const QString& text) {
    static const QRegularExpression kSentenceEnd(QStringLiteral(R"((?<=\.)\s+(?=[A-Z]))"));
    QStringList sentences = text.simplified().split(kSentenceEnd, Qt::SkipEmptyParts);
    for (QString& sentence : sentences) {
        sentence = sentence.trimmed();
    }
    return sentences;
}

/// The sentences docs/PARTITION_MANAGER_CERTIFICATION.md says the site may say for the evidence
/// it records: the quoted line after "What the site may say for this evidence:", which
/// scripts/check_partition_manager_release_claims.ps1 generates from that evidence.
QStringList certificationSiteSentences(QString* error) {
    QFile doc(QStringLiteral(SAK_CERTIFICATION_DOC));
    if (!doc.open(QIODevice::ReadOnly | QIODevice::Text)) {
        *error = QStringLiteral("cannot read %1").arg(doc.fileName());
        return {};
    }
    const QStringList lines = QString::fromUtf8(doc.readAll()).split(QLatin1Char('\n'));
    const auto heading = std::ranges::find_if(lines, [](const QString& line) {
        return line.trimmed() == QStringLiteral("What the site may say for this evidence:");
    });
    const auto quote = std::find_if(heading, lines.end(), [](const QString& line) {
        return line.startsWith(QStringLiteral("> "));
    });
    if (heading == lines.end() || quote == lines.end()) {
        *error = QStringLiteral("no \"What the site may say\" quote in %1").arg(doc.fileName());
        return {};
    }
    return sentencesOf(quote->mid(2));
}

}  // namespace

// The owner, 2026-11-11: the About tab said "Partition Manager has not yet been tested through the
// app on real hardware" after the certification had tested it on real disks. Its Testing line
// now quotes what the certification's generated block says the site may say, read from the
// document at test time: every sentence is one of the block's, in its order (a sentence may be
// left out, never reworded), and every limit the block states (a sentence with "not") and its
// "Back up" sentence are kept. Nothing says "Apple-certified".
void MainWindowHelpTests::aboutTestingTextQuotesTheCertification() {
    QString error;
    const QStringList site = certificationSiteSentences(&error);
    QVERIFY2(!site.isEmpty(), qPrintable(error));

    sak::MainWindow window;
    QTextBrowser* about = nullptr;
    const auto browsers = window.findChildren<QTextBrowser*>();
    for (QTextBrowser* browser : browsers) {
        if (browser->accessibleName() == QStringLiteral("About S.A.K. Utility")) {
            about = browser;
        }
    }
    QVERIFY(about != nullptr);
    const QString plain = about->toPlainText();
    QVERIFY2(!plain.contains(QStringLiteral("Apple-certified"), Qt::CaseInsensitive),
             qPrintable(plain));
    const QString prefix = QStringLiteral("Testing - ");
    const QStringList lines = plain.split(QLatin1Char('\n'));
    const auto testing = std::ranges::find_if(lines, [&prefix](const QString& line) {
        return line.trimmed().startsWith(prefix);
    });
    QVERIFY2(testing != lines.end(), "the About tab has no \"Testing - \" line");
    const QStringList said = sentencesOf(testing->trimmed().mid(prefix.size()));
    QVERIFY(!said.isEmpty());

    qsizetype next = 0;
    for (const QString& sentence : said) {
        const qsizetype at = site.indexOf(sentence, next);
        QVERIFY2(at >= 0,
                 qPrintable(QStringLiteral("About says \"%1\", which is not one of the "
                                           "certification's sentences in their order:\n%2")
                                .arg(sentence, site.join(QLatin1Char('\n')))));
        next = at + 1;
    }
    static const QRegularExpression kLimit(QStringLiteral(R"(\bnot\b)"));
    for (const QString& sentence : site) {
        if (sentence.contains(kLimit) || sentence.startsWith(QStringLiteral("Back up"))) {
            QVERIFY2(said.contains(sentence),
                     qPrintable(QStringLiteral("About leaves out the limit \"%1\"").arg(sentence)));
        }
    }
}

// net_reset_result (the 9aa97f95 capture): Reset Network's result ran past the status bar's room
// and was cut at the folder it named, "saved to C:\SA". A message too long for the bar now keeps
// its beginning and its end, the ellipsis between, and says the whole of it in the tooltip; the
// message itself is unchanged. Drawn in Segoe UI, read from Windows' fonts folder, at 1280 and
// 1024 px; with SAK_THEME_SCREENSHOT_DIR set the bar is saved as a picture at each width.
void MainWindowHelpTests::longStatusKeepsItsEndAndSaysAllInItsTooltip() {
    const QString segoe =
        QDir(qEnvironmentVariable("WINDIR")).filePath(QStringLiteral("Fonts/segoeui.ttf"));
    const int font_id = QFontDatabase::addApplicationFont(segoe);
    QVERIFY2(font_id >= 0, qPrintable(segoe));
    const QFont previous_font = QApplication::font();
    const auto restore_font = qScopeGuard([&]() {
        QApplication::setFont(previous_font);
        QFontDatabase::removeApplicationFont(font_id);
    });
    constexpr int kWindowsUiPointSize = 9;
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), kWindowsUiPointSize));
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);

    const QString end = QStringLiteral("network-settings-before-reset-20261116-091502.json");
    const QString message =
        QStringLiteral(
            "Network settings reset successfully; settings typed in by hand were put "
            "back - REBOOT REQUIRED for Winsock/TCP-IP changes - settings from before "
            "the reset saved to C:\\SAK\\data\\backups\\") +
        end;
    for (const int width : {1280, kSmallScreenWidth}) {
        sak::MainWindow window;
        window.resize(width, kSmallScreenHeight);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QApplication::processEvents();
        auto* bar = dynamic_cast<sak::ElidingStatusBar*>(window.statusBar());
        QVERIFY2(bar != nullptr, "the main window's status bar shortens what does not fit");

        QVERIFY(QMetaObject::invokeMethod(
            &window, "updateStatus", Q_ARG(QString, message), Q_ARG(int, kHeldMessageMs)));
        QApplication::processEvents();
        QCOMPARE(bar->currentMessage(), message);
        const QString shown = bar->displayedMessage();
        qInfo().noquote() << width << "px:" << shown;
        QVERIFY2(shown != message, "the message is longer than the bar at this width");
        QVERIFY2(shown.startsWith(QStringLiteral("Network settings reset")), qPrintable(shown));
        QVERIFY2(shown.endsWith(QStringLiteral(".json")), qPrintable(shown));
        QVERIFY2(shown.contains(QChar(0x2026)), qPrintable(shown));
        QVERIFY2(bar->fontMetrics().horizontalAdvance(shown) <= bar->messageRect().width(),
                 qPrintable(shown));
        QVERIFY2(bar->toolTip().contains(end), qPrintable(bar->toolTip()));
        saveShot(bar->grab(), QStringLiteral("status_bar_long_message_%1.png").arg(width));

        // A message that stays, as panels set the persistent label, is shortened the same way. On
        // Network Management, where Reset Network says it: on the AI Assistant tab the AI status
        // takes the bar's right part.
        showTabNamed(window, QStringLiteral("Network Management"));
        QApplication::processEvents();
        QVERIFY(QMetaObject::invokeMethod(
            &window, "updateStatus", Q_ARG(QString, message), Q_ARG(int, 0)));
        bar->clearMessage();
        QApplication::processEvents();
        const sak::ElidingLabel* persistent = elidingLabelHolding(bar, message);
        QVERIFY2(persistent != nullptr, "the persistent label holds it whole");
        // It shares the bar with the permanent widgets beside it, so it may have less room than a
        // timed message: its start and its end are what it keeps.
        QVERIFY2(persistent->text() != message && persistent->text().contains(QChar(0x2026)) &&
                     persistent->text().endsWith(QStringLiteral(".json")) &&
                     persistent->text().startsWith(QStringLiteral("Network sett")),
                 qPrintable(persistent->text()));
        QVERIFY2(persistent->toolTip().contains(end), qPrintable(persistent->toolTip()));
        saveShot(bar->grab(), QStringLiteral("status_bar_long_persistent_%1.png").arg(width));
    }
}

// The 9aa97f95 capture's "ager": with the main tabs scrolling, QTabBar drew the tab it would scroll
// to cut at the arrow, a piece of Partition Manager's pill and the end of its name. Such a tab is
// left out now: at 1024 px, scrolled step by step to the end, wherever a tab would show only in
// part between the arrows the strip shows its own background (read off the real window, against
// the strip's margin above the tabs at the same place). With SAK_THEME_SCREENSHOT_DIR set each
// step's strip is saved as a picture.
void MainWindowHelpTests::scrollingTabStripShowsNoPieceOfATab() {
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    sak::MainWindow window;
    window.resize(kSmallScreenWidth, kSmallScreenHeight);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QApplication::processEvents();
    sak::WholeTabsTabBar* bar = mainTabBar(window);
    QVERIFY2(bar != nullptr, "the main tabs scroll in a WholeTabsTabBar");
    QToolButton* forward = forwardArrow(*bar);
    QVERIFY2(forward != nullptr, "at 1024 px the main tabs scroll");

    int cut_seen = 0;
    for (int step = 0; step < bar->count(); ++step) {
        QApplication::processEvents();
        const QPoint origin = bar->mapTo(&window, QPoint(0, 0));
        const QString piece = pieceOfACutTab(window.grab().toImage(), *bar, origin, cut_seen);
        QVERIFY2(piece.isEmpty(),
                 qPrintable(QStringLiteral("step %1: a piece of %2 shows").arg(step).arg(piece)));
        saveShot(window.grab(QRect(origin, bar->size())),
                 QStringLiteral("tab_strip_scrolled_%1.png").arg(step));
        forward->click();
    }
    QVERIFY2(cut_seen > 0, "scrolling the strip met a tab that would show only in part");
}

// The owner (2026-11-20): Workflows is not a main-window tab; it is a sub-tab of the AI panel.
void MainWindowHelpTests::mainWindowHasNoWorkflowsTab() {
    sak::MainWindow window;
    auto* tabs = qobject_cast<QTabWidget*>(window.centralWidget());
    QVERIFY(tabs != nullptr);
    QVERIFY(tabs->count() > 1);
    for (int index = 0; index < tabs->count(); ++index) {
        QVERIFY2(tabs->tabText(index) != QStringLiteral("Workflows"),
                 "the main window has a Workflows tab");
    }
}

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
// The owner (2026-11-20): the AI panel has one sub-tab row, Chat (the assistant) and Workflows.
// The Workflows panel is made the first time its sub-tab opens, not with the AI panel; while it
// shows, its actions are in the AI page's Log footer row and its status is the status bar's, and
// the panel header names the sub-tab, as every wrapper's does.
void MainWindowHelpTests::workflowsIsASubTabOfTheAiPanel() {
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
    sak::MainWindow window;
    window.resize(kSmallScreenWidth, kSmallScreenHeight);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto ai_sub_tabs = [&window]() -> QTabWidget* {
        for (auto* candidate : window.findChildren<QTabWidget*>()) {
            if (candidate->accessibleName() == QStringLiteral("AI Assistant tabs")) {
                return candidate;
            }
        }
        return nullptr;
    };
    // The header's title, and its icon, which is named for the title.
    const auto header_says = [&window](const QString& title) {
        const QList<QLabel*> labels = window.findChildren<QLabel*>();
        const auto shown = [&labels](const auto& match) {
            return std::ranges::any_of(labels, [&match](const QLabel* label) {
                return label->isVisible() && match(label);
            });
        };
        return shown([&title](const QLabel* label) { return label->text() == title; }) &&
               shown([&title](const QLabel* label) {
                   return label->accessibleName() == title + QStringLiteral(" icon");
               });
    };
    QTRY_VERIFY2(ai_sub_tabs() != nullptr, "the AI Assistant tab has no sub-tab row");
    QTabWidget* sub = ai_sub_tabs();
    QCOMPARE(sub->count(), 2);
    QCOMPARE(sub->tabText(0), QStringLiteral("Chat"));
    QCOMPARE(sub->tabText(1), QStringLiteral("Workflows"));
    QCOMPARE(sub->currentIndex(), 0);
    // The AI tab is built in place after the window shows, and its widgets show a turn later.
    QTRY_VERIFY2(header_says(QStringLiteral("AI Assistant")),
                 "the Chat header is not AI Assistant");
    QVERIFY2(window.findChild<sak::FlowsPanel*>() == nullptr,
             "the Workflows panel was made before its sub-tab opened");

    sub->setCurrentIndex(1);
    QApplication::processEvents();
    QTRY_VERIFY2(header_says(QStringLiteral("Workflows")),
                 "the header does not follow the sub-tab");
    QVERIFY(!header_says(QStringLiteral("AI Assistant")));
    auto* flows = window.findChild<sak::FlowsPanel*>();
    QVERIFY2(flows != nullptr, "opening the Workflows sub-tab did not make the Workflows panel");
    QVERIFY(sub->currentWidget()->isAncestorOf(flows));
    QTRY_VERIFY(flows->isVisible());
    const sak::PanelChrome* chrome = sak::PanelChrome::find(flows);
    QVERIFY(chrome != nullptr && chrome->footerActions() != nullptr);
    QTRY_VERIFY2(chrome->footerActions()->isVisible(),
                 "the Workflows actions are not in the AI page's Log footer row");
    const auto* strip = window.statusBar()->findChild<sak::PanelStatusStrip*>();
    QVERIFY(strip != nullptr);
    QTRY_VERIFY2(strip->chrome() == chrome, "the status bar does not show the Workflows status");

    // Back on Chat the panel stays made, out of sight, and is not made again.
    sub->setCurrentIndex(0);
    QApplication::processEvents();
    QVERIFY(!flows->isVisible());
    QVERIFY(header_says(QStringLiteral("AI Assistant")));
    sub->setCurrentIndex(1);
    QApplication::processEvents();
    QCOMPARE(window.findChildren<sak::FlowsPanel*>().size(), qsizetype{1});
}
#endif

QTEST_MAIN(MainWindowHelpTests)
#include "test_main_window_help.moc"
