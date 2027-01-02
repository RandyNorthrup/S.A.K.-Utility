// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_panel_chrome.cpp
/// @brief A panel's status section and footer actions (sak::PanelChrome): the status strip's
///        budget, which chrome is active, and which actions a page's Log footer row shows.

#include "sak/detachable_log_window.h"
#include "sak/panel_chrome.h"
#include "sak/windows11_theme.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabWidget>
#include <QtTest/QtTest>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

constexpr int kPageWidth = 640;
constexpr int kPageHeight = 400;

/// Lets the hub's coalesced signal reach every listener.
void settle() {
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
}

/// A page as a tool tab builds it: sub-tabs, then the Log footer row (addLogFooter).
struct FooterPage {
    std::unique_ptr<QWidget> page = std::make_unique<QWidget>();
    QTabWidget* tabs{nullptr};
    sak::PanelFooterHost* host{nullptr};

    explicit FooterPage(int sub_tabs) {
        auto* layout = new QVBoxLayout(page.get());
        tabs = new QTabWidget(page.get());
        for (int index = 0; index < sub_tabs; ++index) {
            tabs->addTab(new QWidget(), QStringLiteral("Sub %1").arg(index));
        }
        layout->addWidget(tabs, 1);
        sak::addLogFooter(layout, new sak::LogToggleSwitch(QStringLiteral("Log"), page.get()));
        host = page->findChild<sak::PanelFooterHost*>();
        page->resize(kPageWidth, kPageHeight);
    }
    FooterPage(const FooterPage&) = delete;
    FooterPage& operator=(const FooterPage&) = delete;
    FooterPage(FooterPage&&) = delete;
    FooterPage& operator=(FooterPage&&) = delete;
    ~FooterPage() = default;

    void show() {
        page->show();
        QVERIFY(QTest::qWaitForWindowExposed(page.get()));
        settle();
    }
};

QPushButton* footerButton(QWidget* owner, const QString& text, sak::FooterRole role) {
    auto* button = new QPushButton(text);
    sak::PanelChrome::of(owner)->addFooterWidget(button, role);
    return button;
}

/// The roles of @p container's widgets in layout order.
QList<int> rolesInOrder(const QWidget* container) {
    QList<int> roles;
    const QLayout* layout = container->layout();
    for (int index = 0; index < layout->count(); ++index) {
        roles << layout->itemAt(index)->widget()->property(sak::kFooterRoleProperty).toInt();
    }
    return roles;
}

/// What the strip shows at @p width: the legend, the secondaries, the whole primary.
struct Shown {
    bool legend;
    bool secondaries;
    bool whole_primary;
};

Shown shownAt(sak::PanelStatusStrip& strip, int width, const QString& primary) {
    strip.resize(width, strip.sizeHint().height());
    return {strip.legendShown(), strip.secondariesShown(), strip.displayedPrimary() == primary};
}

/// WCAG 2 relative luminance of @p colour.
double relativeLuminance(const QColor& colour) {
    constexpr double kLinearThreshold = 0.04045;
    constexpr double kLinearDivisor = 12.92;
    constexpr double kGammaOffset = 0.055;
    constexpr double kGammaDivisor = 1.055;
    constexpr double kGamma = 2.4;
    const auto channel = [&](double value) {
        return value <= kLinearThreshold ? value / kLinearDivisor
                                         : std::pow((value + kGammaOffset) / kGammaDivisor, kGamma);
    };
    return (0.2126 * channel(colour.redF())) + (0.7152 * channel(colour.greenF())) +
           (0.0722 * channel(colour.blueF()));
}

double contrastRatio(const QColor& first, const QColor& second) {
    constexpr double kFlare = 0.05;
    const double a = relativeLuminance(first);
    const double b = relativeLuminance(second);
    return (std::max(a, b) + kFlare) / (std::min(a, b) + kFlare);
}

double colourDistance(const QColor& first, const QColor& second) {
    return std::hypot(static_cast<double>(first.red() - second.red()),
                      static_cast<double>(first.green() - second.green()),
                      static_cast<double>(first.blue() - second.blue()));
}

/// True when some pixel of @p image is drawn in @p ink: a glyph's solid core, not its blended
/// edge, so a pixel this close is the ink itself.
bool drawsIn(const QImage& image, const QColor& ink) {
    constexpr double kSameInk = 40.0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (colourDistance(image.pixelColor(x, y), ink) <= kSameInk) {
                return true;
            }
        }
    }
    return false;
}

/// Narrowing the strip a pixel at a time from @p full: what it shows may only ever lose the next
/// item in the budget's order. The first step out of order, or nothing.
QString firstStepOutOfBudgetOrder(sak::PanelStatusStrip& strip, int full, const QString& primary) {
    for (int width = full; width >= strip.minimumSizeHint().width(); --width) {
        const Shown now = shownAt(strip, width, primary);
        if (now.legend && !now.secondaries) {
            return QStringLiteral("at %1 px the legend stayed after the secondaries dropped")
                .arg(width);
        }
        if (!now.whole_primary && (now.secondaries || now.legend)) {
            return QStringLiteral("at %1 px the primary was shortened while more was shown")
                .arg(width);
        }
    }
    return {};
}

}  // namespace

class PanelChromeTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void budgetDropsTheLegendThenTheSecondariesThenElidesThePrimary();
    void aLegendAloneStartsWhereThePrimaryWould();
    void stripToolTipsKeepEverythingTheBudgetDropped();
    void deepestVisibleChromeWins();
    void switchingSubTabsSwapsTheFooterActionsAndTheActiveChrome();
    void footerWidgetsFollowRoleOrderWhateverTheAddOrder();
    void aChromeCreatedAfterTheFooterRowIsPickedUp();
    void aHiddenOwnerReleasesItsFooterActions();
    void aSubTabWithItsOwnFooterKeepsItsActions();
    void hubSignalsOncePerEventLoopTurn();
    void statusTonesDrawInTheThemesStatusColours();
};

// The owner's budget (2026-11-19): when the bar is narrow the legend goes first, then the
// secondaries, and only then is the primary shortened; never the other way round.
void PanelChromeTests::budgetDropsTheLegendThenTheSecondariesThenElidesThePrimary() {
    QWidget owner;
    const QString primary =
        QStringLiteral("C:\\Users\\Public\\Documents | 1,204 items | 3 selected");
    sak::PanelChrome* chrome = sak::PanelChrome::of(&owner);
    chrome->setPrimary(primary);
    chrome->setSecondary(QStringLiteral("total"), QStringLiteral("Total: 12.4 GB"));
    chrome->setSecondary(QStringLiteral("free"), QStringLiteral("Free: 3.1 GB"));
    chrome->setLegend({{.colour = Qt::red, .label = QStringLiteral("Used"), .tool_tip = {}},
                       {.colour = Qt::green, .label = QStringLiteral("Free"), .tool_tip = {}}});
    // A child of a shown window, as on the status bar, so each resize is laid out at once.
    QWidget bar;
    bar.resize(kPageWidth * 2, kPageHeight);
    auto& strip = *new sak::PanelStatusStrip(&bar);
    strip.showChrome(chrome);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));

    const int full = strip.sizeHint().width();
    const Shown wide = shownAt(strip, full, primary);
    QVERIFY2(wide.legend && wide.secondaries && wide.whole_primary, "everything fits");
    const QString out_of_order = firstStepOutOfBudgetOrder(strip, full, primary);
    QVERIFY2(out_of_order.isEmpty(), qPrintable(out_of_order));
    const Shown one_less = shownAt(strip, full - 1, primary);
    QVERIFY2(!one_less.legend && one_less.secondaries && one_less.whole_primary,
             "one pixel short, only the legend goes");

    QVERIFY(strip.minimumSizeHint().width() > 0);
    const Shown narrowest = shownAt(strip, strip.minimumSizeHint().width(), primary);
    QVERIFY(!narrowest.legend && !narrowest.secondaries && !narrowest.whole_primary);
    QVERIFY2(!strip.displayedPrimary().isEmpty(), "the primary keeps a few characters");
}

// A legend with no primary before it kept the primary's gap, so it stood in from where every other
// panel's status starts (screen check, 2027-01-01).
void PanelChromeTests::aLegendAloneStartsWhereThePrimaryWould() {
    constexpr int kDotEdge = 3;  // the dot's outline and its blended edge
    QWidget owner;
    sak::PanelChrome* chrome = sak::PanelChrome::of(&owner);
    chrome->setLegend({{.colour = Qt::red, .label = QStringLiteral("Used"), .tool_tip = {}}});
    QWidget bar;
    bar.resize(kPageWidth, kPageHeight);
    auto& strip = *new sak::PanelStatusStrip(&bar);
    strip.showChrome(chrome);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    const auto dot_start = [&strip]() {
        strip.resize(strip.sizeHint());
        const QImage image = strip.grab().toImage();
        for (int x = 0; x < image.width(); ++x) {
            if (drawsIn(image.copy(x, 0, 1, image.height()), Qt::red)) {
                return x;
            }
        }
        return -1;
    };
    const int alone = dot_start();
    QVERIFY(strip.legendShown());
    const int text_start = strip.contentsRect().left();
    QVERIFY2(
        alone >= text_start && alone <= text_start + kDotEdge,
        qPrintable(
            QStringLiteral("the dot starts at %1, a primary at %2").arg(alone).arg(text_start)));
    chrome->setPrimary(QStringLiteral("4 disks"));
    QVERIFY2(dot_start() > strip.fontMetrics().horizontalAdvance(QStringLiteral("4 disks")),
             "after a primary it keeps its gap");
}

// Whatever the bar dropped is still in the strip's tooltip, and the primary's own is its text.
void PanelChromeTests::stripToolTipsKeepEverythingTheBudgetDropped() {
    QWidget owner;
    sak::PanelChrome* chrome = sak::PanelChrome::of(&owner);
    chrome->setPrimary(QStringLiteral("251 programs"));
    QCOMPARE(chrome->primaryToolTip(), QStringLiteral("251 programs"));
    chrome->setSecondary(QStringLiteral("sel"), QStringLiteral("3 selected"));
    chrome->setLegend({{.colour = Qt::blue, .label = QStringLiteral("System"), .tool_tip = {}}});
    QWidget bar;
    bar.resize(kPageWidth, kPageHeight);
    auto& strip = *new sak::PanelStatusStrip(&bar);
    strip.showChrome(chrome);
    bar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&bar));
    strip.resize(strip.minimumSizeHint());
    QVERIFY(!strip.legendShown() && !strip.secondariesShown());
    for (const QString& text :
         {QStringLiteral("251 programs"), QStringLiteral("3 selected"), QStringLiteral("System")}) {
        QVERIFY2(strip.toolTip().contains(text), qPrintable(text));
    }
    QCOMPARE(strip.accessibleName(), QStringLiteral("Panel status"));
    chrome->setSecondary(QStringLiteral("sel"), QString());
    QVERIFY(chrome->secondaries().isEmpty());
    QVERIFY(!strip.toolTip().contains(QStringLiteral("3 selected")));
    chrome->clearStatus();
    QVERIFY(!chrome->hasStatus());
}

// A wrapper's chrome and its sub-tab's are both on screen: the sub-tab's, deeper, is the one.
void PanelChromeTests::deepestVisibleChromeWins() {
    QWidget root;
    auto* outer = new QWidget(&root);
    auto* inner = new QWidget(outer);
    auto* other = new QWidget(&root);
    root.resize(kPageWidth, kPageHeight);
    sak::PanelChrome* root_chrome = sak::PanelChrome::of(&root);
    sak::PanelChrome* outer_chrome = sak::PanelChrome::of(outer);
    sak::PanelChrome* inner_chrome = sak::PanelChrome::of(inner);
    QCOMPARE(sak::PanelChrome::of(inner), inner_chrome);
    QCOMPARE(sak::PanelChrome::find(inner), inner_chrome);
    QVERIFY(sak::PanelChrome::find(other) == nullptr);
    QVERIFY2(sak::activePanelChrome(&root) == nullptr, "nothing is shown yet");
    root.show();
    QVERIFY(QTest::qWaitForWindowExposed(&root));
    QCOMPARE(sak::activePanelChrome(&root), inner_chrome);
    QCOMPARE(sak::activePanelChrome(outer), inner_chrome);
    inner->hide();
    QCOMPARE(sak::activePanelChrome(&root), outer_chrome);
    outer->hide();
    QCOMPARE(sak::activePanelChrome(&root), root_chrome);
    QVERIFY(sak::activePanelChrome(nullptr) == nullptr);
}

// A wrapper tab shows its active sub-tab's actions in its one footer row, and its status.
void PanelChromeTests::switchingSubTabsSwapsTheFooterActionsAndTheActiveChrome() {
    FooterPage page(2);
    QVERIFY(page.host != nullptr);
    QWidget* first = page.tabs->widget(0);
    QWidget* second = page.tabs->widget(1);
    QPushButton* first_button =
        footerButton(first, QStringLiteral("Scan"), sak::FooterRole::Primary);
    QPushButton* second_button =
        footerButton(second, QStringLiteral("Export"), sak::FooterRole::Action);
    page.show();
    QCOMPARE(page.host->shownChrome(), sak::PanelChrome::find(first));
    QCOMPARE(sak::activePanelChrome(page.page.get()), sak::PanelChrome::find(first));
    QVERIFY(first_button->isVisible());
    QVERIFY(!second_button->isVisible());
    QTRY_VERIFY2(first_button->mapTo(page.page.get(), QPoint(0, 0)).y() >
                     page.tabs->geometry().bottom(),
                 "the action sits in the footer row, under the sub-tabs");

    page.tabs->setCurrentIndex(1);
    settle();
    QCOMPARE(page.host->shownChrome(), sak::PanelChrome::find(second));
    QCOMPARE(sak::activePanelChrome(page.page.get()), sak::PanelChrome::find(second));
    QVERIFY(second_button->isVisible());
    QVERIFY(!first_button->isVisible());
}

// The row's order is the role's, not the order a panel happened to add its widgets in.
void PanelChromeTests::footerWidgetsFollowRoleOrderWhateverTheAddOrder() {
    QWidget owner;
    using sak::FooterRole;
    QPushButton* cancel = footerButton(&owner, QStringLiteral("Cancel"), FooterRole::Cancel);
    QPushButton* primary = footerButton(&owner, QStringLiteral("Flash"), FooterRole::Primary);
    QPushButton* settings = footerButton(&owner, QStringLiteral("Settings"), FooterRole::Action);
    QPushButton* next = footerButton(&owner, QStringLiteral("Next"), FooterRole::Next);
    QPushButton* option = footerButton(&owner, QStringLiteral("Verify"), FooterRole::Option);
    QPushButton* back = footerButton(&owner, QStringLiteral("Back"), FooterRole::Back);
    QPushButton* report = footerButton(&owner, QStringLiteral("Report"), FooterRole::Action);
    const QWidget* container = sak::PanelChrome::find(&owner)->footerActions();
    QVERIFY(container != nullptr);
    QList<QWidget*> order;
    for (int index = 0; index < container->layout()->count(); ++index) {
        order << container->layout()->itemAt(index)->widget();
    }
    const QList<QWidget*> expected = {option, settings, report, back, next, primary, cancel};
    QVERIFY(order == expected);
    QList<int> roles = rolesInOrder(container);
    QVERIFY(std::ranges::is_sorted(roles));
    QVERIFY2(!container->isVisible(), "no footer row: the actions are not drawn on the owner");
}

// Tool tabs build their sub-tab pages after the page and its footer row (lazily, on first show).
void PanelChromeTests::aChromeCreatedAfterTheFooterRowIsPickedUp() {
    FooterPage page(1);
    page.show();
    QVERIFY(page.host->shownChrome() == nullptr);
    QVERIFY(!page.host->isVisible());
    auto* late = new QWidget();
    page.tabs->addTab(late, QStringLiteral("Late"));
    page.tabs->setCurrentWidget(late);
    settle();
    // The chrome first, its action later, each after the row last looked.
    sak::PanelChrome* chrome = sak::PanelChrome::of(late);
    settle();
    QCOMPARE(page.host->shownChrome(), chrome);
    QVERIFY2(!page.host->isVisible(), "no actions yet, so no gap in the row");
    QPushButton* button = footerButton(late, QStringLiteral("Open"), sak::FooterRole::Action);
    settle();
    QCOMPARE(page.host->shownChrome(), sak::PanelChrome::find(late));
    QVERIFY(button->isVisible());
    QVERIFY(page.host->isVisible());
}

// A panel taken off screen takes its actions with it.
void PanelChromeTests::aHiddenOwnerReleasesItsFooterActions() {
    FooterPage page(1);
    auto* panel = new QWidget(page.tabs->widget(0));
    QPushButton* button = footerButton(panel, QStringLiteral("Refresh"), sak::FooterRole::Action);
    page.show();
    QCOMPARE(page.host->shownChrome(), sak::PanelChrome::find(panel));
    QVERIFY(button->isVisible());
    panel->hide();
    settle();
    QVERIFY2(page.host->shownChrome() != sak::PanelChrome::find(panel), "still shown");
    QVERIFY(!button->isVisible());
    QVERIFY(!page.host->isVisible());
    panel->show();
    settle();
    QVERIFY(button->isVisible());
}

// A sub-tab with a footer row of its own shows its actions there, not in the wrapper's row.
void PanelChromeTests::aSubTabWithItsOwnFooterKeepsItsActions() {
    FooterPage page(0);
    FooterPage inner(0);
    QWidget* inner_page = inner.page.release();
    page.tabs->addTab(inner_page, QStringLiteral("Own footer"));
    QPushButton* button = footerButton(inner_page, QStringLiteral("Save"), sak::FooterRole::Action);
    page.show();
    QVERIFY(button->isVisible());
    QCOMPARE(inner.host->shownChrome(), sak::PanelChrome::find(inner_page));
    QVERIFY(page.host->shownChrome() == nullptr);
    QVERIFY(button->parentWidget()->parentWidget() == inner.host);
}

// A tab switch hides one page and shows another, each with chromes: the listeners look once.
void PanelChromeTests::hubSignalsOncePerEventLoopTurn() {
    sak::PanelChromeHub* hub = sak::PanelChromeHub::instance();
    QCOMPARE(sak::PanelChromeHub::instance(), hub);
    settle();
    QSignalSpy spy(hub, &sak::PanelChromeHub::activeChromeMayHaveChanged);
    hub->notify();
    hub->notify();
    QWidget owner;
    sak::PanelChrome::of(&owner)->setPrimary(QStringLiteral("3 drives"));
    QCOMPARE(spy.count(), 0);
    settle();
    QCOMPARE(spy.count(), 1);
}

// A warning or an error kept its color on the panel's own status line ("Export INCOMPLETE" in the
// error color, a duplicate scan's results in the caution color); in the status bar it keeps it,
// drawn in the theme's status color at 4.5:1 on the bar, in both themes, and a plain item in the
// bar's own text color.
void PanelChromeTests::statusTonesDrawInTheThemesStatusColours() {
    QWidget owner;
    sak::PanelChrome* chrome = sak::PanelChrome::of(&owner);
    const QString primary = QStringLiteral("Export INCOMPLETE: 3 exported, 2 failed");
    chrome->setPrimary(primary, {}, sak::StatusTone::Error);
    QCOMPARE(chrome->primaryTone(), sak::StatusTone::Error);
    chrome->setSecondary(QStringLiteral("results"),
                         QStringLiteral("Found 3 duplicates"),
                         {},
                         sak::StatusTone::Warning);
    QCOMPARE(chrome->secondaries().at(0).tone, sak::StatusTone::Warning);
    // The tone alone is a change, so the bar repaints in the new color.
    QSignalSpy changed(chrome, &sak::PanelChrome::statusChanged);
    chrome->setPrimary(primary, {}, sak::StatusTone::Normal);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(chrome->primaryTone(), sak::StatusTone::Normal);
    chrome->setPrimary(primary, {}, sak::StatusTone::Error);

    const auto restore =
        qScopeGuard([] { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    constexpr double kWcagTextContrast = 4.5;
    for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
        const QString theme = mode == sak::ui::AppThemeMode::Light ? QStringLiteral("light")
                                                                   : QStringLiteral("dark");
        sak::ui::applyWindows11Theme(*qApp, mode);
        QMainWindow window;
        auto* strip = new sak::PanelStatusStrip(window.statusBar());
        window.statusBar()->addWidget(strip, 1);
        strip->showChrome(chrome);
        window.resize(kPageWidth * 2, kPageHeight);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        settle();
        QVERIFY(strip->secondariesShown());
        // Grabbed off the window, so the bar's own background is under the text.
        const QRect area(strip->mapTo(&window, QPoint(0, 0)), strip->size());
        QImage image = window.grab(area).toImage();
        // The strip's left margin is the bar itself.
        const QColor bar = image.pixelColor(0, image.height() / 2);
        const QColor normal = strip->palette().color(QPalette::WindowText);
        for (const auto tone : {sak::StatusTone::Error, sak::StatusTone::Warning}) {
            const QColor ink = sak::statusToneColour(tone, normal);
            const QString what = QStringLiteral("%1 theme, tone %2, ink %3 on %4")
                                     .arg(theme)
                                     .arg(static_cast<int>(tone))
                                     .arg(ink.name(), bar.name());
            QVERIFY2(contrastRatio(ink, bar) >= kWcagTextContrast, qPrintable(what));
            QVERIFY2(colourDistance(ink, normal) > 100.0,
                     qPrintable(what + QStringLiteral(" is the text color")));
            QVERIFY2(drawsIn(image, ink), qPrintable(what + QStringLiteral(" is not drawn")));
        }
        QCOMPARE(sak::statusToneColour(sak::StatusTone::Normal, normal), normal);

        // Back to plain: the primary is drawn in the bar's text color, not the error color.
        const QColor error = sak::statusToneColour(sak::StatusTone::Error, normal);
        chrome->setSecondary(QStringLiteral("results"), QString());
        chrome->setPrimary(primary, {}, sak::StatusTone::Normal);
        settle();
        image = window.grab(area).toImage();
        QVERIFY2(drawsIn(image, normal), qPrintable(theme + QStringLiteral(" draws no text")));
        QVERIFY2(!drawsIn(image, error),
                 qPrintable(theme + QStringLiteral(" still draws the error color")));
        chrome->setPrimary(primary, {}, sak::StatusTone::Error);
        chrome->setSecondary(QStringLiteral("results"),
                             QStringLiteral("Found 3 duplicates"),
                             {},
                             sak::StatusTone::Warning);
    }
}

QTEST_MAIN(PanelChromeTests)
#include "test_panel_chrome.moc"
