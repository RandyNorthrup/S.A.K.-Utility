// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_app_theme.cpp
/// @brief The main window's appearance: the theme follows Windows (Light / Dark / System), every
/// tab renders in both, and surfaces are flat with 1px borders instead of drop shadows.

#include "sak/button_label_layout.h"
#include "sak/config_manager.h"
#include "sak/detachable_log_window.h"
#include "sak/field_height_policy.h"
#include "sak/file_explorer_details_view.h"
#include "sak/file_explorer_item_model.h"
#include "sak/file_explorer_style_constants.h"
#include "sak/info_button.h"
#include "sak/layout_constants.h"
#include "sak/main_window.h"
#include "sak/panel_chrome.h"
#include "sak/path_view_policy.h"
#include "sak/portable_settings.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"
#include "sak/windows11_theme.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QCalendarWidget>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QGraphicsEffect>
#include <QGroupBox>
#include <QHash>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QProgressBar>
#include <QProxyStyle>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QStatusBar>
#include <QStyleFactory>
#include <QStyleHints>
#include <QTabBar>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextBrowser>
#include <QToolButton>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWizard>

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

constexpr int kBorderProbeInsetPx = 4;
// How long a test waits for something the GUI is expected to do on its own, such as a status
// message's own timeout. A passing run returns as soon as it happens, so the bound has room for a
// loaded runner (tests/README.md, "Fixed waits under 10 s").
constexpr int kSettleWaitMs = 30'000;
constexpr int kReviewWindowWidth = 1280;
constexpr int kReviewWindowHeight = 860;

// The File Explorer details view's saved columns (FileExplorerDetailsView::saveColumnState) live in
// the portable data tree this suite shares with the explorer panel suites under ctest's
// portable_data_root lock: whatever layout the last of them left was restored into this suite's
// 560 px view, and its Path column came out under its minimum (run 46836191596, shard 11).
void forgetExplorerColumnState() {
    sak::PortableSettings settings;
    settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
    settings.remove(QString());
    settings.endGroup();
    settings.sync();
}

/// Shows every tab and inner tab of the real main window once (each tool panel is built when
/// its tab is first shown), so the widget tree a user can reach exists and is polished.
void showEveryTab(QWidget& window) {
    bool more = true;
    while (more) {
        more = false;
        const auto tab_widgets = window.findChildren<QTabWidget*>();
        for (QTabWidget* tabs : tab_widgets) {
            if (tabs->property("sakThemeTestVisited").toBool()) {
                continue;
            }
            tabs->setProperty("sakThemeTestVisited", true);
            more = true;
            for (int index = 0; index < tabs->count(); ++index) {
                tabs->setCurrentIndex(index);
                QCoreApplication::processEvents();
            }
            tabs->setCurrentIndex(0);
        }
    }
}

/// The surfaces the retired shadow pass used to decorate: group boxes and card frames.
QList<QWidget*> borderedSurfaces(const QWidget& window) {
    QList<QWidget*> surfaces;
    const auto widgets = window.findChildren<QWidget*>();
    for (QWidget* widget : widgets) {
        if ((qobject_cast<QGroupBox*>(widget) != nullptr) || widget->property("sakCard").toBool()) {
            surfaces.append(widget);
        }
    }
    return surfaces;
}

using sak::ui::AppThemeMode;
using sak::ui::ThemePreference;

constexpr int kDarkLightnessCeiling = 128;
// Muted text (palette Dark, the File Explorer's secondary text) against the base surface.
constexpr int kMutedTextMinimumLightnessGap = 60;
constexpr int kButtonFillProbeInsetPx = 6;

/// Colors that belong to one theme only. A widget's own style sheet that names one of them
/// paints that theme's surface or text whatever the app theme is, so it must not appear while
/// the other theme is applied. (Theme-neutral colors -- the accent, status colors, white text
/// on a colored button -- are not listed.)
const QStringList& lightOnlySurfaces() {
    static const QStringList kColours = {QStringLiteral("#ffffff"),
                                         QStringLiteral("#f3f5f9"),
                                         QStringLiteral("#eef2f7"),
                                         QStringLiteral("#f8fafc"),
                                         QStringLiteral("#e0f2fe"),
                                         QStringLiteral("#fef3c7"),
                                         QStringLiteral("#fee2e2"),
                                         QStringLiteral("#dbeafe"),
                                         QStringLiteral("#d1fae5"),
                                         QStringLiteral("#fce7f3"),
                                         QStringLiteral("#fef9c3"),
                                         QStringLiteral("#f3f4f6")};
    return kColours;
}
const QStringList& lightOnlyText() {
    static const QStringList kColours = {QStringLiteral("#0f172a"),
                                         QStringLiteral("#1e293b"),
                                         QStringLiteral("#334155"),
                                         QStringLiteral("#475569")};
    return kColours;
}
const QStringList& darkOnlySurfaces() {
    static const QStringList kColours = {QStringLiteral("#0f172a"),
                                         QStringLiteral("#111827"),
                                         QStringLiteral("#1e293b"),
                                         QStringLiteral("#172033"),
                                         QStringLiteral("#0b1220"),
                                         QStringLiteral("#243247"),
                                         QStringLiteral("#29384f")};
    return kColours;
}
const QStringList& darkOnlyText() {
    static const QStringList kColours = {QStringLiteral("#f8fafc"), QStringLiteral("#e2e8f0")};
    return kColours;
}

/// "background: #fff" and friends in a widget's own style sheet that the other theme owns.
QStringList foreignColours(const QString& sheet, AppThemeMode mode) {
    static const QRegularExpression kDeclaration(QStringLiteral(
        R"((?<![-\w])(background(?:-color)?|color)\s*:\s*(#[0-9a-fA-F]{6}|#[0-9a-fA-F]{3})\b)"));
    const bool dark = mode == AppThemeMode::Dark;
    QStringList found;
    auto matches = kDeclaration.globalMatch(sheet);
    while (matches.hasNext()) {
        const auto match = matches.next();
        QString colour = match.captured(2).toLower();
        if (colour.size() == 4) {
            colour = QStringLiteral("#%1%1%2%2%3%3").arg(colour[1]).arg(colour[2]).arg(colour[3]);
        }
        const bool text = match.captured(1) == QStringLiteral("color");
        const QStringList& foreign = dark ? (text ? lightOnlyText() : lightOnlySurfaces())
                                          : (text ? darkOnlyText() : darkOnlySurfaces());
        if (foreign.contains(colour)) {
            found << match.captured(0);
        }
    }
    return found;
}

/// Makes @p tabs reachable on screen: every tab widget around it shows the page it sits on.
void revealTabWidget(QTabWidget* tabs) {
    for (QWidget* child = tabs; child != nullptr; child = child->parentWidget()) {
        auto* outer = qobject_cast<QTabWidget*>(child->parentWidget());
        for (QWidget* up = child->parentWidget(); outer == nullptr && up != nullptr;
             up = up->parentWidget()) {
            outer = qobject_cast<QTabWidget*>(up);
        }
        if (outer == nullptr) {
            return;
        }
        for (int index = 0; index < outer->count(); ++index) {
            if (outer->widget(index)->isAncestorOf(tabs)) {
                outer->setCurrentIndex(index);
            }
        }
        child = outer;
    }
}

QPushButton* themeButton(const QWidget& window) {
    const auto buttons = window.findChildren<QPushButton*>();
    for (QPushButton* button : buttons) {
        if (button->accessibleDescription() == QStringLiteral("App theme")) {
            return button;
        }
    }
    return nullptr;
}

QAction* themeAction(const QPushButton& button, const QString& text) {
    const auto actions = button.menu()->actions();
    for (QAction* action : actions) {
        if (action->text().remove(QLatin1Char('&')) == text) {
            return action;
        }
    }
    return nullptr;
}

void tellAppWindowsSchemeIs(Qt::ColorScheme scheme) {
    Q_EMIT QGuiApplication::styleHints()->colorSchemeChanged(scheme);
    QCoreApplication::processEvents();
}

QString describe(const QWidget* widget) {
    QString text = QString::fromLatin1(widget->metaObject()->className());
    if (const auto* group = qobject_cast<const QGroupBox*>(widget)) {
        text += QStringLiteral(" \"%1\"").arg(group->title());
    }
    return text;
}

}  // namespace

class AppThemeTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void themeSettingIsSavedAndDefaultsToSystem();
    void systemPreferenceFollowsWindowsLive();
    void explicitPreferenceIgnoresWindows();
    void statusBarThemeMenuSetsThePreference();
    void noPerPanelDarkSwitchRemains();
    void everyTabRendersInTheTheme_data();
    void everyTabRendersInTheTheme();
    void fileExplorerPathColumnRendersInTheTheme_data();
    void fileExplorerPathColumnRendersInTheTheme();
    void mutedTextAndDisabledButtonsSuitTheTheme_data();
    void mutedTextAndDisabledButtonsSuitTheTheme();
    void plainButtonsShowWhetherTheyAreEnabled_data();
    void plainButtonsShowWhetherTheyAreEnabled();
    void noSurfaceCarriesADropShadow();
    void innerTabPanesShowTheirRoundCorners();
    void clearAndCloseCrossesReadInBothThemes();
    void infoPopupIsOutlinedNotShadowed();
    void cardsAndGroupsDrawAOnePixelBorder_data();
    void cardsAndGroupsDrawAOnePixelBorder();
    void subTabPagesKeepAMarginInsideTheirPane();
    void everyToolTabHasOneLogSwitchInOnePlace_data();
    void everyToolTabHasOneLogSwitchInOnePlace();
    void everyLogRowSitsOnThePageColour();
    void everyPageHasAtMostOnePrimaryButton();
    void windowTextUsesOneDashStyle();
    void selectedTabIconsKeepTheirDrawing();
    void dialogButtonsTakeTheToneOfTheirRole();
    void everyActionCardHasOneLayout();
    void tabIconsReadOnTheirTabsInBothThemes();
    void everyProgressLabelReadsOverItsFill();
    void headerIconsReadOnThePageInBothThemes();
    void darkTablesTellTheHeaderAndTheSelectionApart();
    void theLinuxCardsPenguinReadsInDark();
    void aTabsStatusMessageLeavesWithIt();
    void aRunningJobsMessageStaysUntilItEnds();
    void aiWorkspaceLabelsTakeTheirPanesFill();
    void partitionManagerKeepsItsDiskMapHeight();
    void matchNavigationButtonsShowTheirArrows();
    void promptsAreWideEnoughAndWrapTheirQuestion();
    void aSubTabsStatusMessageLeavesWithIt();
    void cellWidgetsFillTheirCells();
    void cellWidgetRowsAreAsTallAsTheirCombos();
    void wizardsDrawNoAeroBackArrowOverTheTitle();
    void framesSitOneInsetInsideTheirPanes();
    void everyMenuButtonDrawsTheOutlinedChevron();
    void everySingleLineFieldIsOneHeight();
    void fieldRowButtonsShareTheFieldsCentre();
    void fieldRowIconOnlyButtonsAreSquare();
    void wizardButtonsSayTheirWordsPlainly();
    void explorerNewTabSitsRightAfterTheLastTab();
    void aPanelsStatusTakesThePlaceOfReady();
    void panelStatusFitsTheStatusBarAtTheMinimumWidth();
    void noPanelShowsAnIdleStatusLabel();
    void noPanelShowsACountLabel();
    void everyFooterRowFollowsRoleOrder();

private:
    std::unique_ptr<sak::MainWindow> m_window;
};

void AppThemeTests::initTestCase() {
    // What main() does at startup, then the real window with every tab built.
    sak::ConfigManager::instance().setThemePreference(QStringLiteral("light"));
    sak::ui::initializeAppTheme(*qApp);
    m_window = std::make_unique<sak::MainWindow>();
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    m_window->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    showEveryTab(*m_window);
}

void AppThemeTests::cleanupTestCase() {
    m_window.reset();
    sak::ui::setThemePreference(*qApp, ThemePreference::System);
}

// One saved setting in the portable config (ConfigManager, ui/theme), System when unset or
// unreadable; the per-panel Dark switches it replaces were never saved at all.
void AppThemeTests::themeSettingIsSavedAndDefaultsToSystem() {
    auto& config = sak::ConfigManager::instance();
    config.remove(QStringLiteral("ui/theme"));
    QCOMPARE(sak::ui::savedThemePreference(), ThemePreference::System);
    config.setValue(QStringLiteral("ui/theme"), QStringLiteral("purple"));
    QCOMPARE(sak::ui::savedThemePreference(), ThemePreference::System);

    sak::ui::setThemePreference(*qApp, ThemePreference::Dark);
    QCOMPARE(config.getThemePreference(), QStringLiteral("dark"));
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Dark);
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    QCOMPARE(config.getThemePreference(), QStringLiteral("light"));
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Light);
}

// System follows the Windows app theme while the app runs (QStyleHints::colorSchemeChanged).
void AppThemeTests::systemPreferenceFollowsWindowsLive() {
    sak::ui::setThemePreference(*qApp, ThemePreference::System);
    tellAppWindowsSchemeIs(Qt::ColorScheme::Dark);
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Dark);
    QVERIFY(QApplication::palette().color(QPalette::Window).lightness() < kDarkLightnessCeiling);
    tellAppWindowsSchemeIs(Qt::ColorScheme::Light);
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Light);
    QVERIFY(QApplication::palette().color(QPalette::Window).lightness() >= kDarkLightnessCeiling);
}

void AppThemeTests::explicitPreferenceIgnoresWindows() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    tellAppWindowsSchemeIs(Qt::ColorScheme::Dark);
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Light);
    sak::ui::setThemePreference(*qApp, ThemePreference::Dark);
    tellAppWindowsSchemeIs(Qt::ColorScheme::Light);
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Dark);
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
}

// The one place to choose: the status bar's Theme button, a menu of System, Light and Dark.
void AppThemeTests::statusBarThemeMenuSetsThePreference() {
    QPushButton* button = themeButton(*m_window);
    QVERIFY(button != nullptr);
    QVERIFY(button->menu() != nullptr);
    QAction* dark = themeAction(*button, QStringLiteral("Dark"));
    QAction* light = themeAction(*button, QStringLiteral("Light"));
    QAction* system = themeAction(*button, QStringLiteral("System"));
    QVERIFY(dark != nullptr && light != nullptr && system != nullptr);

    dark->trigger();
    QCOMPARE(sak::ConfigManager::instance().getThemePreference(), QStringLiteral("dark"));
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Dark);
    QVERIFY(button->text().contains(QStringLiteral("Dark")));
    QVERIFY(dark->isChecked());

    system->trigger();
    QCOMPARE(sak::ConfigManager::instance().getThemePreference(), QStringLiteral("system"));
    tellAppWindowsSchemeIs(Qt::ColorScheme::Dark);
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Dark);

    light->trigger();
    QCOMPARE(sak::ui::currentThemeMode(*qApp), AppThemeMode::Light);
    QVERIFY(light->isChecked() && !dark->isChecked() && !system->isChecked());
}

void AppThemeTests::noPerPanelDarkSwitchRemains() {
    QStringList switches;
    const auto widgets = m_window->findChildren<QWidget*>();
    for (const QWidget* widget : widgets) {
        if (widget->accessibleName() == QStringLiteral("Toggle dark mode")) {
            switches << describe(widget);
        }
    }
    QVERIFY2(switches.isEmpty(), qPrintable(switches.join(QStringLiteral(", "))));
}

void AppThemeTests::everyTabRendersInTheTheme_data() {
    QTest::addColumn<ThemePreference>("preference");
    QTest::addColumn<AppThemeMode>("mode");
    QTest::newRow("light") << ThemePreference::Light << AppThemeMode::Light;
    QTest::newRow("dark") << ThemePreference::Dark << AppThemeMode::Dark;
}

// Switched live, with every tab already built: no widget keeps a color of the other theme in
// its own style sheet. With SAK_THEME_SCREENSHOT_DIR set each tab is also saved as a PNG for
// review (light-<tabs>-<tab>.png, dark-...).
void AppThemeTests::everyTabRendersInTheTheme() {
    QFETCH(ThemePreference, preference);
    QFETCH(AppThemeMode, mode);
    sak::ui::setThemePreference(*qApp, preference);
    QCOMPARE(sak::ui::currentThemeMode(*qApp), mode);
    const QString shots = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
    const QString prefix = QString::fromLatin1(QTest::currentDataTag());

    QStringList foreign;
    QSet<const QWidget*> seen;
    const auto tab_widgets = m_window->findChildren<QTabWidget*>();
    for (QTabWidget* tabs : tab_widgets) {
        revealTabWidget(tabs);
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            QCoreApplication::processEvents();
            if (!shots.isEmpty() && tabs->isVisible()) {
                QString name = QStringLiteral("%1-%2-%3")
                                   .arg(prefix, tabs->accessibleName(), tabs->tabText(index));
                name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9-]+")),
                             QStringLiteral("_"));
                m_window->grab().save(QDir(shots).filePath(name + QStringLiteral(".png")));
            }
            const auto widgets = tabs->widget(index)->findChildren<QWidget*>();
            for (const QWidget* widget : widgets) {
                if (seen.contains(widget)) {
                    continue;
                }
                seen.insert(widget);
                const auto colours = foreignColours(widget->styleSheet(), mode);
                for (const QString& colour : colours) {
                    foreign << QStringLiteral("%1 [%2]: %3")
                                   .arg(describe(widget), widget->objectName(), colour);
                }
            }
        }
    }
    foreign.removeDuplicates();
    QVERIFY2(foreign.isEmpty(), qPrintable(foreign.join(QStringLiteral("\n"))));
}

// Owner decision 2026-10-24: 1px borders replace the app-wide drop-shadow effect. An
// application event filter used to put a QGraphicsDropShadowEffect on every group box, card and
// rounded, filled widget as it was polished or shown.
void AppThemeTests::noSurfaceCarriesADropShadow() {
    QStringList shadowed;
    auto widgets = m_window->findChildren<QWidget*>();
    widgets.prepend(m_window.get());
    for (const QWidget* widget : widgets) {
        if (widget->graphicsEffect() != nullptr) {
            shadowed << describe(widget);
        }
    }
    QVERIFY2(shadowed.isEmpty(), qPrintable(shadowed.join(QStringLiteral(", "))));
}

// The (i) buttons' popup drew its own graphics-effect shadow inside a popup window, which Windows
// already shadows. Its 1px border (infoPopupFrameStyle) is the outline now.
void AppThemeTests::infoPopupIsOutlinedNotShadowed() {
    // The (i) buttons live in dialogs and wizards; one stands alone here.
    QWidget host;
    auto* button = new sak::InfoButton(QStringLiteral("Explains the setting next to it."), &host);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    button->click();
    QWidget* popup = nullptr;
    QTRY_VERIFY([&popup]() {
        const auto windows = QApplication::topLevelWidgets();
        for (QWidget* window : windows) {
            if (window->objectName() == QStringLiteral("sakInfoPopup") && window->isVisible()) {
                popup = window;
                return true;
            }
        }
        return false;
    }());
    QVERIFY(popup->graphicsEffect() == nullptr);
    QVERIFY(popup->styleSheet().contains(QStringLiteral("border: 1px solid")));
    popup->close();
}

void AppThemeTests::fileExplorerPathColumnRendersInTheTheme_data() {
    everyTabRendersInTheTheme_data();
}

// File Explorer's Path column, shown and narrower than its paths, in the theme: one line each,
// shortened in the middle by its PathItemDelegate (path_view_policy.h) under the app's style sheet.
// With SAK_THEME_SCREENSHOT_DIR set it is saved as <theme>-explorer-path-column.png for review.
void AppThemeTests::fileExplorerPathColumnRendersInTheTheme() {
    QFETCH(ThemePreference, preference);
    QFETCH(AppThemeMode, mode);
    sak::ui::setThemePreference(*qApp, preference);
    QCOMPARE(sak::ui::currentThemeMode(*qApp), mode);

    using Model = sak::FileExplorerItemModel;
    QList<sak::FileManagementEntry> entries;
    for (const QString& name : {QStringLiteral("Northwind invoice.pdf"),
                                QStringLiteral("Contoso statement March.xlsx")}) {
        sak::FileManagementEntry entry;
        entry.name = name;
        entry.path = QStringLiteral("D:\\Archive 2019\\Customer mail\\Quarterly reports\\") + name;
        entry.type = QStringLiteral("file");
        entry.regular_file = true;
        entries.append(entry);
    }
    Model model;
    model.setEntries(entries);
    // This view's first-run layout, not one another suite saved, and none left for the next.
    forgetExplorerColumnState();
    const auto forget_columns = qScopeGuard(&forgetExplorerColumnState);
    sak::FileExplorerDetailsView view;
    view.setModel(&model);
    view.resize(560, 140);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    for (const int column :
         {Model::TypeColumn, Model::SizeColumn, Model::ModifiedColumn, Model::TagsColumn}) {
        view.setColumnHidden(column, true);
    }
    view.setColumnHidden(Model::PathColumn, false);

    QVERIFY(!view.isColumnHidden(Model::PathColumn));
    QTRY_VERIFY(view.columnWidth(Model::PathColumn) >= sak::ui::kExplorerPathColumnMinWidthPx);
    QVERIFY(sak::isPathItemDelegate(view.itemDelegateForColumn(Model::PathColumn)));
    QVERIFY2(view.columnWidth(Model::PathColumn) <
                 view.fontMetrics().horizontalAdvance(entries.constFirst().path),
             "the Path column shows its paths whole without shortening them");
    const QString shots = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
    if (!shots.isEmpty()) {
        view.grab().save(
            QDir(shots).filePath(QStringLiteral("%1-explorer-path-column.png")
                                     .arg(QString::fromLatin1(QTest::currentDataTag()))));
    }
}

void AppThemeTests::cardsAndGroupsDrawAOnePixelBorder_data() {
    everyTabRendersInTheTheme_data();
}

void AppThemeTests::mutedTextAndDisabledButtonsSuitTheTheme_data() {
    everyTabRendersInTheTheme_data();
}

// Two colors that only suited the light theme: the dark palette's Dark role was a pressed-surface
// shade, so the File Explorer's secondary text (palette(dark)) all but vanished on the dark base;
// and a disabled button was filled with an opaque light slate that glared on the dark page.
void AppThemeTests::mutedTextAndDisabledButtonsSuitTheTheme() {
    QFETCH(ThemePreference, preference);
    QFETCH(AppThemeMode, mode);
    sak::ui::setThemePreference(*qApp, preference);
    const QPalette palette = QApplication::palette();
    const int gap =
        qAbs(palette.color(QPalette::Dark).lightness() - palette.color(QPalette::Base).lightness());
    QVERIFY2(gap >= kMutedTextMinimumLightnessGap,
             qPrintable(QStringLiteral("muted text is %1 lightness from the base").arg(gap)));

    QWidget page;
    auto* button = new QPushButton(QStringLiteral("Send"), &page);
    button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    button->setEnabled(false);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    // The page under the button, so the translucent fill is seen over the theme's own surface.
    const QImage image = page.grab(button->geometry()).toImage();
    const int fill = QColor(image.pixel(kButtonFillProbeInsetPx, image.height() / 2)).lightness();
    if (mode == AppThemeMode::Dark) {
        QVERIFY2(fill < kDarkLightnessCeiling,
                 qPrintable(
                     QStringLiteral("disabled fill lightness %1 on the dark page").arg(fill)));
    } else {
        QVERIFY2(fill >= kDarkLightnessCeiling,
                 qPrintable(
                     QStringLiteral("disabled fill lightness %1 on the light page").arg(fill)));
    }
}

void AppThemeTests::plainButtonsShowWhetherTheyAreEnabled_data() {
    everyTabRendersInTheTheme_data();
}

// The theme's button rule names two widget types. A state written after the whole list belongs to
// the last type only, so every plain QPushButton matched the disabled rule: Next, Cancel and OK
// looked switched off, and a Finish that really was off looked the same as a Cancel that was on.
void AppThemeTests::plainButtonsShowWhetherTheyAreEnabled() {
    QFETCH(ThemePreference, preference);
    sak::ui::setThemePreference(*qApp, preference);
    const QString sheet = qApp->styleSheet();
    for (const QString& state :
         {QStringLiteral(":hover"), QStringLiteral(":pressed"), QStringLiteral(":disabled")}) {
        QVERIFY2(sheet.contains(QStringLiteral("QPushButton") + state),
                 qPrintable(QStringLiteral("no QPushButton%1 rule").arg(state)));
        QVERIFY2(sheet.contains(QStringLiteral("QToolButton") + state),
                 qPrintable(QStringLiteral("no QToolButton%1 rule").arg(state)));
    }

    QWidget page;
    auto* layout = new QVBoxLayout(&page);
    auto* enabled = new QPushButton(QStringLiteral("Next"), &page);
    auto* disabled = new QPushButton(QStringLiteral("Next"), &page);
    disabled->setEnabled(false);
    layout->addWidget(enabled);
    layout->addWidget(disabled);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    const auto fillOf = [&page](const QPushButton* button) {
        const QImage image = page.grab(button->geometry()).toImage();
        return QColor(image.pixel(kButtonFillProbeInsetPx, image.height() / 2)).rgb();
    };
    QVERIFY2(fillOf(enabled) != fillOf(disabled),
             "an enabled plain button draws the same as a disabled one");
}

// Each visible group box and card outlines itself, in both themes: halfway down its left edge
// the 1px border differs from the surface just inside it.
void AppThemeTests::cardsAndGroupsDrawAOnePixelBorder() {
    QFETCH(ThemePreference, preference);
    sak::ui::setThemePreference(*qApp, preference);
    const auto tabs = m_window->findChildren<QTabWidget*>();
    int checked = 0;
    QStringList borderless;
    for (QTabWidget* tab_widget : tabs) {
        for (int index = 0; index < tab_widget->count(); ++index) {
            tab_widget->setCurrentIndex(index);
            QCoreApplication::processEvents();
            const auto surfaces = borderedSurfaces(*tab_widget->widget(index));
            for (QWidget* surface : surfaces) {
                if (!surface->isVisible() || surface->width() <= kBorderProbeInsetPx) {
                    continue;
                }
                const QImage image = surface->grab().toImage();
                const int y = image.height() / 2;
                if (image.pixel(0, y) == image.pixel(kBorderProbeInsetPx, y)) {
                    borderless << describe(surface);
                }
                ++checked;
            }
        }
    }
    QVERIFY2(checked > 0, "no visible group box or card was found to check");
    QVERIFY2(borderless.isEmpty(), qPrintable(borderless.join(QStringLiteral(", "))));
}

namespace {

QTabWidget* mainTabs(const QMainWindow& window) {
    return qobject_cast<QTabWidget*>(window.centralWidget());
}

/// Every (sub-tab widget, index) a tab page shows, with {nullptr, -1} for the page itself.
QList<QPair<QTabWidget*, int>> pageViews(const QWidget& page) {
    QList<QPair<QTabWidget*, int>> views{{nullptr, -1}};
    for (QTabWidget* sub : page.findChildren<QTabWidget*>()) {
        for (int sub_index = 0; sub_index < sub->count(); ++sub_index) {
            views.append({sub, sub_index});
        }
    }
    return views;
}

bool isUtilityTab(const QString& tab) {
    return tab == QStringLiteral("Help and Support") || tab == QStringLiteral("About");
}

QList<sak::LogToggleSwitch*> visibleLogSwitches(const QWidget& page);

/// What is wrong with the Log switch on @p page, or nothing.
QString logSwitchProblem(const QWidget& page, const QString& where, bool utility) {
    const auto toggles = visibleLogSwitches(page);
    if (toggles.isEmpty()) {
        return utility ? QString() : where + QStringLiteral(": no Log switch");
    }
    if (toggles.size() > 1) {
        return where + QStringLiteral(": %1 Log switches").arg(toggles.size());
    }
    const QRect rect(toggles.first()->mapTo(&page, QPoint(0, 0)), toggles.first()->size());
    const int below = page.height() - rect.bottom() - 1;
    if (rect.left() == sak::ui::kMarginMedium && below >= 0 &&
        below <= sak::ui::kMarginMedium + 2) {
        return {};
    }
    return QStringLiteral("%1: at x=%2, %3 px above the page bottom")
        .arg(where)
        .arg(rect.left())
        .arg(below);
}

/// Group boxes and item views on @p page that touch or pass its left or right edge.
QStringList framesTouchingThePane(QWidget* page, const QString& where) {
    QStringList touching;
    for (QWidget* framed : page->findChildren<QWidget*>()) {
        const bool bordered = qobject_cast<QGroupBox*>(framed) != nullptr ||
                              qobject_cast<QAbstractItemView*>(framed) != nullptr;
        if (!bordered || !framed->isVisible()) {
            continue;
        }
        const QRect rect(framed->mapTo(page, QPoint(0, 0)), framed->size());
        if (rect.left() < 2 || rect.right() > page->width() - 3) {
            touching << QStringLiteral("%1: %2 at x %3-%4 of %5")
                            .arg(where, QString::fromLatin1(framed->metaObject()->className()))
                            .arg(rect.left())
                            .arg(rect.right())
                            .arg(page->width());
        }
    }
    return touching;
}

/// The user-visible strings one widget carries: its tooltip, title and its own text.
QList<QPair<QString, QString>> widgetTexts(const QWidget* widget) {
    const QString kind = QString::fromLatin1(widget->metaObject()->className());
    QList<QPair<QString, QString>> texts{{kind + QStringLiteral(" tooltip"), widget->toolTip()},
                                         {kind + QStringLiteral(" title"), widget->windowTitle()}};
    if (const auto* label = qobject_cast<const QLabel*>(widget)) {
        texts.append({kind, label->text()});
    } else if (const auto* button = qobject_cast<const QAbstractButton*>(widget)) {
        texts.append({kind, button->text()});
    } else if (const auto* group = qobject_cast<const QGroupBox*>(widget)) {
        texts.append({kind, group->title()});
    } else if (const auto* edit = qobject_cast<const QLineEdit*>(widget)) {
        texts.append({kind + QStringLiteral(" placeholder"), edit->placeholderText()});
    } else if (const auto* browser = qobject_cast<const QTextBrowser*>(widget)) {
        // The About and Help pages: their feature lists carried em dashes (UI re-check S24).
        texts.append({kind, browser->toPlainText()});
    } else if (const auto* tabs = qobject_cast<const QTabWidget*>(widget)) {
        for (int index = 0; index < tabs->count(); ++index) {
            texts.append({kind, tabs->tabText(index)});
            texts.append({kind + QStringLiteral(" tab tooltip"), tabs->tabToolTip(index)});
        }
    }
    return texts;
}

/// Whether @p label, inside @p workspace's picture, paints a fill different from what is beside it.
bool labelPaintsItsOwnFill(const QLabel* label, const QWidget* workspace, const QImage& image) {
    if (!label->isVisible() || label->width() < 8 || label->height() < 8 ||
        !label->styleSheet().isEmpty() || label->parentWidget() == workspace) {
        return false;
    }
    const QPoint corner = label->mapTo(workspace, QPoint(1, 1));
    const QPoint outside = label->mapTo(workspace, QPoint(-2, 1));
    return image.rect().contains(outside) && image.pixel(corner) != image.pixel(outside);
}

QList<sak::LogToggleSwitch*> visibleLogSwitches(const QWidget& page) {
    QList<sak::LogToggleSwitch*> found;
    for (sak::LogToggleSwitch* toggle : page.findChildren<sak::LogToggleSwitch*>()) {
        if (toggle->isVisible() && toggle->toolTip() == QStringLiteral("Toggle log window")) {
            found.append(toggle);
        }
    }
    return found;
}

/// True for an action card's logo (createActionCard): a brand or product mark in its own colors,
/// not a page header's drawing.
bool onActionCard(const QObject& refresher) {
    const auto* label = qobject_cast<const QLabel*>(refresher.parent());
    return label != nullptr && label->parentWidget() != nullptr &&
           label->parentWidget()->property("sakCard").toBool();
}

/// The group box @p widget sits in below @p surface, or @p surface itself.
const QWidget* enclosingGroup(const QWidget* widget, const QWidget& surface) {
    for (const QWidget* up = widget->parentWidget(); up != nullptr && up != &surface;
         up = up->parentWidget()) {
        if (qobject_cast<const QGroupBox*>(up) != nullptr) {
            return up;
        }
    }
    return &surface;
}

/// The buttons on @p surface drawn filled (enabled primary blue or success green; disabled ones
/// are drawn gray), by the group box each sits in: each group is a surface of its own.
QHash<const QWidget*, QStringList> filledButtonsByGroup(const QWidget& surface) {
    QHash<const QWidget*, QStringList> groups;
    for (const QPushButton* button : surface.findChildren<QPushButton*>()) {
        const QString sheet = button->styleSheet();
        const bool strong = sheet == sak::ui::kPrimaryButtonStyle ||
                            sheet == sak::ui::kSuccessButtonStyle;
        if (button->isVisible() && button->isEnabled() && strong) {
            groups[enclosingGroup(button, surface)] << button->text().remove(QLatin1Char('&'));
        }
    }
    return groups;
}

/// Shows @p sub's page @p sub_index and returns it, or nullptr when the sub-tab stays hidden.
QWidget* shownSubPage(QTabWidget* sub, int sub_index) {
    revealTabWidget(sub);
    sub->setCurrentIndex(sub_index);
    QCoreApplication::processEvents();
    return sub->isVisible() ? sub->widget(sub_index) : nullptr;
}

}  // namespace

void AppThemeTests::everyToolTabHasOneLogSwitchInOnePlace_data() {
    QTest::addColumn<QSize>("size");
    QTest::newRow("capture size") << QSize(kReviewWindowWidth, kReviewWindowHeight);
    QTest::newRow("1680x900") << QSize(1680, 900);
    QTest::newRow("minimum") << QSize(sak::kMainWindowMinW, sak::kMainWindowMinH);
}

// UI review S13 and S14. Each tab placed its own Log switch: under the page, inside a sub-tab,
// beside Settings, at the far right, in the disk map's legend, half off the page or off it
// altogether. One footer puts it at the page's left margin, under the page, on every tool tab and
// every sub-tab, and the page fits the window around it, so nothing is pushed out of reach.
void AppThemeTests::everyToolTabHasOneLogSwitchInOnePlace() {
    QFETCH(QSize, size);
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    m_window->resize(size);
    QCoreApplication::processEvents();
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr);
    QStringList wrong;
    for (int index = 0; index < tabs->count(); ++index) {
        tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        QWidget* page = tabs->widget(index);
        const QString tab = tabs->tabText(index);
        for (const auto& [sub, sub_index] : pageViews(*page)) {
            if (sub != nullptr) {
                revealTabWidget(sub);
                sub->setCurrentIndex(sub_index);
                QCoreApplication::processEvents();
                if (!sub->isVisible()) {
                    continue;
                }
            }
            const QString where =
                sub == nullptr ? tab : tab + QStringLiteral(" > ") + sub->tabText(sub_index);
            const QString problem = logSwitchProblem(*page, where, isUtilityTab(tab));
            if (!problem.isEmpty()) {
                wrong << problem;
            }
        }
    }
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("\n"))));
}

// Review 5 (Z15): the Image Flasher's step and Log rows sat on the window's #eef2f7 (dark #111827)
// while every other Log row sat on the page color: a panel class of its own painted no background.
// So did Partition Manager's and File Management's. Beside every tab's Log switch, both themes, is
// the page color.
void AppThemeTests::everyLogRowSitsOnThePageColour() {
    const auto back_to_light = qScopeGuard([this] {
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
        m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
        QCoreApplication::processEvents();
    });
    constexpr int kBesideTheSwitch = 4;
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr);
    QStringList wrong;
    int checked = 0;
    for (const ThemePreference theme : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, theme);
        QCoreApplication::processEvents();
        // The page color, the palette's Window; the main window itself is drawn in #eef2f7.
        const QColor page = QApplication::palette().color(QPalette::Window);
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            QCoreApplication::processEvents();
            for (const auto* toggle : visibleLogSwitches(*tabs->widget(index))) {
                ++checked;
                const QPoint beside =
                    toggle->mapTo(m_window.get(), QPoint(-kBesideTheSwitch, toggle->height() / 2));
                const QColor drawn =
                    m_window->grab(QRect(beside, QSize(1, 1))).toImage().pixelColor(0, 0);
                if (drawn.rgb() != page.rgb()) {
                    wrong << QStringLiteral("%1, %2: %3 beside the Log switch, the page is %4")
                                 .arg(theme == ThemePreference::Dark ? QStringLiteral("dark")
                                                                     : QStringLiteral("light"),
                                      tabs->tabText(index),
                                      drawn.name(),
                                      page.name());
                }
            }
        }
    }
    QVERIFY(checked > 0);
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}

// Review 5 (Z6): Y12's rule, one primary button per surface, held where review 4 had named it and
// not elsewhere: Advanced Uninstall had Refresh, Batch and Settings filled blue, Network Adapters
// three, Advanced Search five, and Offline Deploy a green "Install from Bundle" (white on it at
// 4.2:1). Every page and sub-tab of the window, as shown: at most one filled primary or green
// button in each group box, and in what sits outside them.
void AppThemeTests::everyPageHasAtMostOnePrimaryButton() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    QCoreApplication::processEvents();
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr);
    QStringList wrong;
    for (int index = 0; index < tabs->count(); ++index) {
        tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        QWidget* page = tabs->widget(index);
        for (const auto& [sub, sub_index] : pageViews(*page)) {
            QWidget* surface = sub == nullptr ? page : shownSubPage(sub, sub_index);
            if (surface == nullptr) {
                continue;
            }
            const QString where = sub == nullptr ? tabs->tabText(index)
                                                 : tabs->tabText(index) + QStringLiteral(" > ") +
                                                       sub->tabText(sub_index);
            for (const QStringList& strong : filledButtonsByGroup(*surface)) {
                if (strong.size() > 1) {
                    wrong << QStringLiteral("%1: %2").arg(where, strong.join(QStringLiteral(", ")));
                }
            }
        }
    }
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("\n"))));
}

// UI re-check R1: the shared Log footer took the disk map's height at the window's default size,
// and the last disk's tile was cut through its name. The legend is now in the status bar, and the
// map keeps room for three whole disks.
void AppThemeTests::partitionManagerKeepsItsDiskMapHeight() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr);
    int partition_tab = -1;
    for (int index = 0; index < tabs->count(); ++index) {
        if (tabs->tabText(index) == QStringLiteral("Partition Manager")) {
            partition_tab = index;
        }
    }
    QVERIFY(partition_tab >= 0);
    tabs->setCurrentIndex(partition_tab);
    QCoreApplication::processEvents();
    QWidget* page = tabs->widget(partition_tab);

    auto* map = page->findChild<QWidget*>(QStringLiteral("partitionDiskMapPane"));
    QVERIFY(map != nullptr && map->isVisible());
    // Three disk tiles of 86 px, the 2 px between them and the map's 1 px margins.
    constexpr int kThreeWholeDisks = (3 * 86) + (2 * 2) + (2 * 1);
    QVERIFY2(map->height() >= kThreeWholeDisks,
             qPrintable(QStringLiteral("disk map %1 px tall").arg(map->height())));

    QCOMPARE(visibleLogSwitches(*page).size(), 1);
    // The color key is the panel's status legend, in the main window's status bar
    // (sak::PanelChrome), so it costs the map no height at all.
    const sak::PanelChrome* chrome = sak::activePanelChrome(page);
    QVERIFY(chrome != nullptr);
    QStringList legend;
    for (const sak::StatusLegendEntry& entry : chrome->legend()) {
        legend << entry.label;
    }
    QVERIFY2(legend.contains(QStringLiteral("GPT/Primary")) &&
                 legend.contains(QStringLiteral("Unallocated")),
             qPrintable(legend.join(QStringLiteral(", "))));
}

// UI review F22 and F44: an input prompt was 202 px wide for an API key or a GUID, and the boot
// repair prompt 853 px wide for one sentence.
void AppThemeTests::promptsAreWideEnoughAndWrapTheirQuestion() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    QInputDialog prompt;
    prompt.setLabelText(QStringLiteral(
        "This looks for the Windows on Disk 2 and rebuilds its boot files on that disk, using "
        "temporary drive letters. This PC's own boot list is left alone.\n\nBoot mode (GPT disks "
        "start by UEFI, MBR disks by BIOS):"));
    prompt.show();
    QVERIFY(QTest::qWaitForWindowExposed(&prompt));
    QVERIFY2(prompt.width() >= 420, qPrintable(QString::number(prompt.width())));
    QVERIFY2(prompt.width() < 700, qPrintable(QString::number(prompt.width())));
    auto* question = prompt.findChild<QLabel*>();
    QVERIFY(question != nullptr && question->wordWrap());

    // A short question, such as the API key prompt's: the window was 202 px wide.
    QInputDialog key_prompt;
    key_prompt.setLabelText(QStringLiteral("API key:"));
    key_prompt.show();
    QVERIFY(QTest::qWaitForWindowExposed(&key_prompt));
    QVERIFY2(key_prompt.width() >= 420, qPrintable(QString::number(key_prompt.width())));
}

// UI re-check N1: Advanced Search's previous and next match buttons were blank squares. The
// secondary style's 8px 20px padding left a 28 px button no room for its arrow.
void AppThemeTests::matchNavigationButtonsShowTheirArrows() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    QStringList blank;
    for (const QString& name : {QStringLiteral("Previous match"), QStringLiteral("Next match")}) {
        QPushButton* found = nullptr;
        for (QPushButton* button : m_window->findChildren<QPushButton*>()) {
            if (button->accessibleName() == name) {
                found = button;
            }
        }
        QVERIFY2(found != nullptr, qPrintable(name));
        // Enabled, as after a search with matches: a white arrow on the slate secondary fill, which
        // is never that light. With the default padding no arrow was drawn at all.
        const bool was_enabled = found->isEnabled();
        found->setEnabled(true);
        const QImage image = found->grab().toImage();
        found->setEnabled(was_enabled);
        int ink = 0;
        for (int y = image.height() / 4; y < image.height() * 3 / 4; ++y) {
            for (int x = image.width() / 4; x < image.width() * 3 / 4; ++x) {
                ink += image.pixelColor(x, y).lightness() > 200 ? 1 : 0;
            }
        }
        if (ink < 4) {
            blank << QStringLiteral("%1 (%2 px)").arg(name).arg(ink);
        }
    }
    QVERIFY2(blank.isEmpty(), qPrintable(blank.join(QStringLiteral(", "))));
}

// UI review S16: App Installation's Online Install and Offline Deploy and the Vulnerability
// Scanner set zero side margins, so their group boxes drew against the tab pane's own border.
void AppThemeTests::subTabPagesKeepAMarginInsideTheirPane() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    // Wide enough for every page's content in the offscreen platform's wider fallback font, so
    // the check sees the pages' margins rather than content too wide for its window.
    m_window->resize(1680, 900);
    QCoreApplication::processEvents();
    QStringList touching;
    const QStringList reviewed = {QStringLiteral("Application management tabs"),
                                  QStringLiteral("Application installation mode tabs")};
    for (QTabWidget* tabs : m_window->findChildren<QTabWidget*>()) {
        if (!reviewed.contains(tabs->accessibleName())) {
            continue;
        }
        revealTabWidget(tabs);
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            QCoreApplication::processEvents();
            QWidget* page = tabs->widget(index);
            if (!page->isVisible()) {
                continue;
            }
            touching << framesTouchingThePane(
                page, tabs->accessibleName() + QStringLiteral(" > ") + tabs->tabText(index));
        }
    }
    touching.removeDuplicates();
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    QVERIFY2(touching.isEmpty(), qPrintable(touching.join(QStringLiteral("\n"))));
}

namespace {

/// The tab page @p widget is on: the nearest ancestor that is a page of a QTabWidget.
QWidget* tabPageOf(QWidget* widget) {
    for (QWidget* child = widget; child != nullptr; child = child->parentWidget()) {
        QWidget* stack = child->parentWidget();
        if (stack != nullptr && qobject_cast<QTabWidget*>(stack->parentWidget()) != nullptr) {
            return child;
        }
    }
    return nullptr;
}

/// How far inside @p page its leftmost visible group box or item view starts, or -1 if none.
/// A frame on a tab page nested in @p page belongs to that page's own pane.
int firstFrameLeft(QWidget* page) {
    int left = -1;
    for (QWidget* framed : page->findChildren<QWidget*>()) {
        const bool bordered = qobject_cast<QGroupBox*>(framed) != nullptr ||
                              qobject_cast<QAbstractItemView*>(framed) != nullptr;
        if (bordered && framed->isVisible() && tabPageOf(framed) == page) {
            const int x = framed->mapTo(page, QPoint(0, 0)).x();
            left = left < 0 ? x : std::min(left, x);
        }
    }
    return left;
}

}  // namespace

// Review 4 (Y21): group boxes and tables sat 8 px inside the sub-tab pane on Benchmark and
// Diagnostics, Network adapters, File Organizer and the Vulnerability Scanner, and 12 px on the
// other pages. Every page's first frame sits one inset, kMarginMedium, inside its pane, the
// network tools' and App Installation's inner tabs included. The File Explorer is left out: it is
// a file manager's shell (sidebar, panes, details pane) laid out to its own 8 px gaps, with no
// group boxes in it.
void AppThemeTests::framesSitOneInsetInsideTheirPanes() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    m_window->resize(1680, 900);
    QCoreApplication::processEvents();
    const QStringList reviewed = {QStringLiteral("Diagnostics and benchmarks tabs"),
                                  QStringLiteral("Diagnostic tools"),
                                  QStringLiteral("Network management tabs"),
                                  QStringLiteral("File management tools"),
                                  QStringLiteral("Application management tabs"),
                                  QStringLiteral("Application installation mode tabs"),
                                  QStringLiteral("Email tools tabs")};
    QStringList insets;
    QStringList wrong;
    for (QTabWidget* tabs : m_window->findChildren<QTabWidget*>()) {
        if (!reviewed.contains(tabs->accessibleName())) {
            continue;
        }
        revealTabWidget(tabs);
        for (int index = 0; index < tabs->count(); ++index) {
            if (tabs->tabText(index) == QStringLiteral("File Explorer")) {
                continue;
            }
            tabs->setCurrentIndex(index);
            QCoreApplication::processEvents();
            const int left = firstFrameLeft(tabs->widget(index));
            if (left < 0) {
                continue;
            }
            const QString where = tabs->accessibleName() + QStringLiteral(" > ") +
                                  tabs->tabText(index);
            insets << QStringLiteral("%1: %2").arg(where).arg(left);
            if (left != sak::ui::kMarginMedium) {
                wrong << QStringLiteral("%1: %2 px").arg(where).arg(left);
            }
        }
    }
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    qInfo().noquote() << insets.join(QStringLiteral("; "));
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}

// UI review S24: two dash styles ("--" and an em dash) and other non-ASCII punctuation in the
// window's text. Every tab is built; every label, button, group title, tab, tooltip and
// placeholder uses " - ".
void AppThemeTests::windowTextUsesOneDashStyle() {
    QStringList found;
    const auto check = [&found](const QString& where, const QString& text) {
        if (text.contains(QChar(0x2014)) || text.contains(QChar(0x2013)) ||
            text.contains(QStringLiteral(" -- "))) {
            found << QStringLiteral("%1: %2").arg(where, text.left(90));
        }
    };
    auto widgets = m_window->findChildren<QWidget*>();
    widgets.prepend(m_window.get());
    for (const QWidget* widget : widgets) {
        for (const auto& [where, text] : widgetTexts(widget)) {
            check(where, text);
        }
    }
    found.removeDuplicates();
    QVERIFY2(found.isEmpty(), qPrintable(found.join(QStringLiteral("\n"))));
}

// UI review F9: a selector-less white background on the chat workspace cascaded to every label
// in it, which drew white blocks on the gray panes. The rule holds for the Chat page that is
// shown: the old workspace, or, in a build with the web host, the chat mount that replaced it
// (the old workspace is still built there, hidden and never mounted).
void AppThemeTests::aiWorkspaceLabelsTakeTheirPanesFill() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    auto* workspace = m_window->findChild<QWidget*>(QStringLiteral("aiChatWorkspace"));
    QVERIFY(workspace != nullptr);
    if (auto* mount = m_window->findChild<QWidget*>(QStringLiteral("aiChatMount"))) {
        workspace = mount;
    }
    // Open the main tab and the AI panel's Chat sub-tab that hold it, wherever an earlier walk of
    // every view left them (the workspace is the Chat page itself).
    for (QTabWidget* tabs : m_window->findChildren<QTabWidget*>()) {
        for (int index = 0; index < tabs->count(); ++index) {
            if (tabs->widget(index) == workspace || tabs->widget(index)->isAncestorOf(workspace)) {
                tabs->setCurrentIndex(index);
            }
        }
    }
    QCoreApplication::processEvents();
    QVERIFY(workspace->isVisible());
    const QImage image = workspace->grab().toImage();
    QStringList painted;
    for (const QLabel* label : workspace->findChildren<QLabel*>()) {
        if (labelPaintsItsOwnFill(label, workspace, image)) {
            const QPoint corner = label->mapTo(workspace, QPoint(1, 1));
            const QPoint outside = label->mapTo(workspace, QPoint(-2, 1));
            // Where the label sits and what is beside it, so a failure says which fill differs.
            painted << QStringLiteral("\"%1\" %2 beside %3 at (%4,%5) in %6")
                           .arg(label->text().left(30),
                                QColor(image.pixel(corner)).name(),
                                QColor(image.pixel(outside)).name())
                           .arg(corner.x())
                           .arg(corner.y())
                           .arg(label->parentWidget()->metaObject()->className());
        }
    }
    QVERIFY2(painted.isEmpty(), qPrintable(painted.join(QStringLiteral("\n"))));
}

// UI review F27: Close was secondary in Contacts, Calendar and Metadata and primary in Run
// Details, Installation Summary and Space Analyzer; Cancel was primary in the backup wizard and
// secondary in the file scan. The theme made every push button primary, so a button box's Close
// and Cancel took the color of the action beside them. A button that only leaves is secondary.
void AppThemeTests::dialogButtonsTakeTheToneOfTheirRole() {
    const auto polished = [](QWidget* window) {
        window->show();
        QVERIFY(QTest::qWaitForWindowExposed(window));
    };
    QDialog dialog;
    auto* layout = new QVBoxLayout(&dialog);
    auto* ok_cancel = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                           &dialog);
    auto* close_only = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto* stop = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    stop->button(QDialogButtonBox::Cancel)->setStyleSheet(sak::ui::kDangerButtonStyle);
    layout->addWidget(ok_cancel);
    layout->addWidget(close_only);
    layout->addWidget(stop);
    polished(&dialog);
    QCOMPARE(ok_cancel->button(QDialogButtonBox::Cancel)->styleSheet(),
             sak::ui::kSecondaryButtonStyle);
    QCOMPARE(close_only->button(QDialogButtonBox::Close)->styleSheet(),
             sak::ui::kSecondaryButtonStyle);
    QVERIFY(ok_cancel->button(QDialogButtonBox::Ok)->styleSheet().isEmpty());
    // A Cancel that stops running work keeps the danger tone it was given.
    QCOMPARE(stop->button(QDialogButtonBox::Cancel)->styleSheet(), sak::ui::kDangerButtonStyle);

    QMessageBox question(QMessageBox::Question,
                         QStringLiteral("Overwrite"),
                         QStringLiteral("Replace the file?"),
                         QMessageBox::Yes | QMessageBox::No);
    polished(&question);
    QCOMPARE(question.button(QMessageBox::No)->styleSheet(), sak::ui::kSecondaryButtonStyle);
    QVERIFY(question.button(QMessageBox::Yes)->styleSheet().isEmpty());
    question.close();

    QWizard wizard;
    sak::useAppWizardStyle(&wizard);
    QCOMPARE(wizard.button(QWizard::BackButton)->styleSheet(), sak::ui::kSecondaryButtonStyle);
    QCOMPARE(wizard.button(QWizard::CancelButton)->styleSheet(), sak::ui::kSecondaryButtonStyle);
    QVERIFY(wizard.button(QWizard::NextButton)->styleSheet().isEmpty());
    QVERIFY(wizard.button(QWizard::FinishButton)->styleSheet().isEmpty());
}

// The owner (2026-11-19): wizard buttons say Back, Next and Finish, with no "<" or ">" for
// arrows. Every wizard takes useAppWizardStyle, so Partition Manager's three wizards and both
// profile wizards get the words from it; a page that renames Next (Skip, Start Restore) is its own.
void AppThemeTests::wizardButtonsSayTheirWordsPlainly() {
    for (const auto preference : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, preference);
        QWizard wizard;
        sak::useAppWizardStyle(&wizard);
        const QList<std::pair<QWizard::WizardButton, QString>> expected{
            {QWizard::BackButton, QStringLiteral("Back")},
            {QWizard::NextButton, QStringLiteral("Next")},
            {QWizard::FinishButton, QStringLiteral("Finish")},
            {QWizard::CancelButton, QStringLiteral("Cancel")}};
        for (const auto& [which, word] : expected) {
            const QString text = wizard.button(which)->text();
            QVERIFY2(QString(text).remove(QLatin1Char('&')) == word,
                     qPrintable(QStringLiteral("\"%1\", not \"%2\"").arg(text, word)));
        }
    }
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
}

namespace {

double relativeLuminance(const QColor& color) {
    const auto linear = [](double c) {
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return (0.2126 * linear(color.redF())) + (0.7152 * linear(color.greenF())) +
           (0.0722 * linear(color.blueF()));
}

double contrastRatio(const QColor& a, const QColor& b) {
    const double la = relativeLuminance(a);
    const double lb = relativeLuminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

/// @p pixel, with its own alpha, drawn over the opaque @p background.
QColor drawnOn(const QColor& pixel, const QColor& background) {
    const double alpha = pixel.alphaF();
    return QColor::fromRgbF(
        static_cast<float>((pixel.redF() * alpha) + (background.redF() * (1 - alpha))),
        static_cast<float>((pixel.greenF() * alpha) + (background.greenF() * (1 - alpha))),
        static_cast<float>((pixel.blueF() * alpha) + (background.blueF() * (1 - alpha))));
}

/// The share of @p icon's ink that, drawn on @p background, stands @p ratio or more from it. A
/// line a quarter of a pixel wide is drawn at a quarter of its color and counts for little.
double inkAtLeast(const QImage& icon, const QColor& background, double ratio) {
    double ink = 0.0;
    double legible = 0.0;
    for (int y = 0; y < icon.height(); ++y) {
        for (int x = 0; x < icon.width(); ++x) {
            const QColor pixel = icon.pixelColor(x, y);
            const double alpha = pixel.alphaF();
            if (alpha <= 0.0) {
                continue;
            }
            ink += alpha;
            legible += contrastRatio(drawnOn(pixel, background), background) >= ratio ? alpha : 0.0;
        }
    }
    return ink > 0.0 ? legible / ink : 0.0;
}

/// The share of @p icon's ink at 3:1 or more, the bar for a graphic beside text.
double inkAtThreeToOne(const QImage& icon, const QColor& background) {
    constexpr double kNonTextContrast = 3.0;
    return inkAtLeast(icon, background, kNonTextContrast);
}

/// The reviewer's reading (review 3, S25, and review 4 on testpc1): every pixel the icon touches
/// is ink, however little of it the drawing covers, and the share of those pixels that stand 3:1
/// or more from @p background. More than half means the median pixel does. An anti-aliased edge
/// counts in full here, so a thin stroke or a pale color shows.
double pixelsAtThreeToOne(const QImage& icon, const QColor& background) {
    constexpr double kNonTextContrast = 3.0;
    int ink = 0;
    int legible = 0;
    for (int y = 0; y < icon.height(); ++y) {
        for (int x = 0; x < icon.width(); ++x) {
            const QColor pixel = icon.pixelColor(x, y);
            if (pixel.alpha() == 0) {
                continue;
            }
            ++ink;
            const bool stands_out = contrastRatio(drawnOn(pixel, background), background) >=
                                    kNonTextContrast;
            legible += stands_out ? 1 : 0;
        }
    }
    return ink > 0 ? static_cast<double>(legible) / ink : 0.0;
}

/// The least share of pixels at 3:1 among the quarters of @p icon that each hold a tenth or more
/// of its ink. A part of a drawing all but gone hides in a whole-icon share the rest carries: the
/// dark stethoscope's tube, #36404d on the dark tab at 1.3:1 (review 4, Y3).
double weakestQuarterAtThreeToOne(const QImage& icon, const QColor& background) {
    constexpr int kQuarters = 2;
    constexpr double kMeaningfulInk = 0.1;
    const auto ink_in = [](const QImage& image) {
        int ink = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                ink += image.pixelColor(x, y).alpha() > 0 ? 1 : 0;
            }
        }
        return ink;
    };
    const int all_ink = ink_in(icon);
    const int half_width = icon.width() / kQuarters;
    const int half_height = icon.height() / kQuarters;
    double weakest = 1.0;
    for (int row = 0; row < kQuarters; ++row) {
        for (int column = 0; column < kQuarters; ++column) {
            const QImage quarter =
                icon.copy(column * half_width, row * half_height, half_width, half_height);
            if (all_ink > 0 && ink_in(quarter) >= kMeaningfulInk * all_ink) {
                weakest = std::min(weakest, pixelsAtThreeToOne(quarter, background));
            }
        }
    }
    return weakest;
}

}  // namespace

namespace {

/// Every tab icon, in both themes, read as the reviewer reads it, every pixel it touches in full:
/// most must stand 3:1 from its tab. Round 8 held only the four S25 redrew, on the light tab;
/// review 4 found light Help and About at 0%, Partition Manager 36%, Email Tools 46% and Network
/// Management 42%, and dark Partition Manager 47% (Y3).
/// And no part of it mostly lost: each quarter with a tenth of the ink has a third or more of its
/// pixels at 3:1. The old dark stethoscope tube left its quarter at 0.15 while the whole icon read
/// 0.56; every drawing now reads 0.41 or more in its weakest quarter.
QStringList mostPixelsUnderThreeToOne(double pixel_share,
                                      double weakest_quarter,
                                      const QString& line) {
    constexpr double kMost = 0.5;
    constexpr double kLeastQuarter = 1.0 / 3.0;
    QStringList wrong;
    if (pixel_share <= kMost) {
        wrong << QStringLiteral("%1, most of its pixels under 3:1").arg(line);
    }
    if (weakest_quarter < kLeastQuarter) {
        wrong << QStringLiteral("%1, a quarter of it mostly under 3:1").arg(line);
    }
    return wrong;
}

/// What is wrong with @p tabs' icons in the theme showing now; each one's reading goes to @p
/// report.
QStringList tabIconProblems(QTabWidget* tabs, bool dark, QStringList* report) {
    constexpr double kLegibleShare = 0.5;
    constexpr double kBarelyThere = 1.5;  // contrast under which a line is all but gone
    constexpr double kMostlyFaint = 0.2;
    tabs->setCurrentIndex(0);
    QCoreApplication::processEvents();
    QTabBar* bar = tabs->tabBar();
    const QRect second = bar->tabRect(1);
    // An unselected tab's color, at its right end, clear of its icon and text.
    const QColor tab_colour = bar->grab().toImage().pixelColor(second.right() - 3,
                                                               second.center().y());
    const QString theme = dark ? QStringLiteral("dark") : QStringLiteral("light");
    QStringList wrong;
    for (int index = 0; index < tabs->count(); ++index) {
        const QIcon icon = tabs->tabIcon(index);
        const QString name = tabs->tabText(index);
        if (icon.isNull()) {
            continue;
        }
        const QImage drawn = icon.pixmap(tabs->iconSize(), QIcon::Normal, QIcon::Off).toImage();
        const double share = inkAtThreeToOne(drawn, tab_colour);
        const double pixel_share = pixelsAtThreeToOne(drawn, tab_colour);
        const double weakest_quarter = weakestQuarterAtThreeToOne(drawn, tab_colour);
        const QString line = QStringLiteral("%1 %2: %3 (pixels %4, weakest quarter %5) on %6")
                                 .arg(theme, name)
                                 .arg(share, 0, 'f', 2)
                                 .arg(pixel_share, 0, 'f', 2)
                                 .arg(weakest_quarter, 0, 'f', 2)
                                 .arg(tab_colour.name());
        *report << line;
        // Every icon on the dark tab. On the light tab, the ones the reviews found faint: File
        // Management and Email Tools (review 2), and Benchmark and Diagnostics at 1.20:1,
        // Application Management 1.24:1, Image Flasher 1.44:1 and Backup and Restore 1.57:1
        // (review 3, S25), each redrawn in darker tones for the light theme.
        const bool faint_before = QSet<QString>{QStringLiteral("File Management"),
                                                QStringLiteral("Email Tools"),
                                                QStringLiteral("Benchmark and Diagnostics"),
                                                QStringLiteral("Application Management"),
                                                QStringLiteral("Image Flasher"),
                                                QStringLiteral("Backup and Restore")}
                                      .contains(name);
        // And no part of it all but gone: the old File Management icon's bright boxes carried its
        // share while its lines stood 1.41:1 from the dark tab.
        const double faint = 1.0 - inkAtLeast(drawn, tab_colour, kBarelyThere);
        if ((dark || faint_before) && (share < kLegibleShare || faint > kMostlyFaint)) {
            wrong << QStringLiteral("%1, %2 faint").arg(line).arg(faint, 0, 'f', 2);
        }
        wrong << mostPixelsUnderThreeToOne(pixel_share, weakest_quarter, line);
    }
    return wrong;
}

/// The colors @p image draws in where it is opaque.
int opaqueColours(const QImage& image) {
    constexpr int kOpaque = 200;
    QSet<QRgb> colours;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (pixel.alpha() > kOpaque) {
                colours.insert(pixel.rgb());
            }
        }
    }
    return static_cast<int>(colours.size());
}

/// The pixels where @p one and @p other differ in alpha: a line or a hole one has and the other
/// has not.
int alphaDifferences(const QImage& one, const QImage& other) {
    if (one.size() != other.size()) {
        return one.width() * one.height();
    }
    int differ = 0;
    for (int y = 0; y < one.height(); ++y) {
        for (int x = 0; x < one.width(); ++x) {
            differ += one.pixelColor(x, y).alpha() != other.pixelColor(x, y).alpha() ? 1 : 0;
        }
    }
    return differ;
}

/// What is wrong with the selected tab's icon, every tab selected in turn, in the theme showing
/// now; each reading goes to @p report.
QStringList selectedTabIconProblems(QTabWidget* tabs, bool dark, QStringList* report) {
    const QString theme = dark ? QStringLiteral("dark") : QStringLiteral("light");
    QStringList wrong;
    for (int index = 0; index < tabs->count(); ++index) {
        const QIcon icon = tabs->tabIcon(index);
        if (icon.isNull()) {
            continue;
        }
        tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        QTabBar* bar = tabs->tabBar();
        const QRect selected = bar->tabRect(index);
        // The selected tab's fill at its right end, clear of its icon, its text and its edge.
        constexpr int kInsideTheEdge = 4;
        const QColor fill = bar->grab().toImage().pixelColor(selected.right() - kInsideTheEdge,
                                                             selected.center().y());
        const QImage normal = icon.pixmap(tabs->iconSize(), QIcon::Normal, QIcon::Off).toImage();
        const QImage on = icon.pixmap(tabs->iconSize(), QIcon::Normal, QIcon::On).toImage();
        const int normal_colours = opaqueColours(normal);
        const int on_colours = opaqueColours(on);
        const int reshaped = alphaDifferences(on, normal);
        const double pixel_share = pixelsAtThreeToOne(on, fill);
        const double weakest_quarter = weakestQuarterAtThreeToOne(on, fill);
        const QString line =
            QStringLiteral(
                "%1 %2 selected: %3 colors (normal %4), %5 pixels reshaped, pixels "
                "%6 and weakest quarter %7 at 3:1 on %8")
                .arg(theme, tabs->tabText(index))
                .arg(on_colours)
                .arg(normal_colours)
                .arg(reshaped)
                .arg(pixel_share, 0, 'f', 2)
                .arg(weakest_quarter, 0, 'f', 2)
                .arg(fill.name());
        *report << line;
        if (on_colours < normal_colours || reshaped != 0) {
            wrong << QStringLiteral("%1, not the icon's own drawing").arg(line);
        }
        wrong << mostPixelsUnderThreeToOne(pixel_share, weakest_quarter, line);
    }
    tabs->setCurrentIndex(0);
    QCoreApplication::processEvents();
    return wrong;
}

}  // namespace

// UI review S25 and DN4: the File Management tab's icon drew its lines a quarter of a pixel wide,
// #344152 on the dark tab (1.41:1), so only its bullets showed, and it and Email Tools' were faint
// on the light tab; selected, Help's and About's became blank white discs. Every tab icon is read
// on its own tab's color in both themes.
void AppThemeTests::tabIconsReadOnTheirTabsInBothThemes() {
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr && tabs->count() > 2);
    const auto back_to_light = qScopeGuard([] {
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
        QCoreApplication::processEvents();
    });
    QStringList report;
    QStringList wrong;
    for (const ThemePreference theme : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, theme);
        QCoreApplication::processEvents();
        wrong << tabIconProblems(tabs, theme == ThemePreference::Dark, &report);
    }
    qInfo().noquote() << report.join(QStringLiteral("\n"));
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}

// The owner, 2026-11-10: "the selected tab makes the icon all white and removes all of the detail
// and ruins what the icon is". UI review S25 had drawn the selected tab's icon (QIcon::On, which
// the tab bar draws for the current tab) as a white silhouette, because its colors were lost on
// the blue gradient. Every tab is selected in turn, in both themes: its icon is its own drawing,
// the same shape with as many colors, and it reads on the selected tab as every tab icon must
// on its own tab: most pixels, and a third of each quarter's, at 3:1.
void AppThemeTests::selectedTabIconsKeepTheirDrawing() {
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr && tabs->count() > 2);
    const auto back_to_light = qScopeGuard([] {
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
        QCoreApplication::processEvents();
    });
    QStringList report;
    QStringList wrong;
    for (const ThemePreference theme : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, theme);
        QCoreApplication::processEvents();
        const bool dark = theme == ThemePreference::Dark;
        wrong << selectedTabIconProblems(tabs, dark, &report);
        // With SAK_THEME_SCREENSHOT_DIR set, the tab bar with its first tab selected is saved for
        // review (light-main-tab-bar-selected.png, dark-main-tab-bar-selected.png).
        const QString shots = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
        if (!shots.isEmpty()) {
            const QString name = QStringLiteral("%1-main-tab-bar-selected.png")
                                     .arg(dark ? QStringLiteral("dark") : QStringLiteral("light"));
            tabs->tabBar()->grab().save(QDir(shots).filePath(name));
        }
    }
    qInfo().noquote() << report.join(QStringLiteral("\n"));
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}
namespace {

/// A bar drawn with @p own_sheet over the theme showing now, at @p value of 100: the contrast
/// between its label and what the label is drawn over, read off the drawing. The fill is the
/// pixel above the label; the label is the pixel in the middle third that differs most from it.
double progressLabelContrast(const QString& own_sheet, int value, QString* reading) {
    constexpr int kBarWidth = 240;
    constexpr int kAboveTheLabel = 2;
    QProgressBar bar;
    bar.setStyleSheet(own_sheet);
    bar.setRange(0, sak::kPercentMax);
    bar.setValue(value);
    bar.setTextVisible(true);
    bar.setFormat(QStringLiteral("%p%"));
    bar.resize(kBarWidth, sak::ui::kUiProgressBarHeight);
    bar.ensurePolished();
    const QImage image = bar.grab().toImage();
    const QColor fill = image.pixelColor(image.width() / 2, kAboveTheLabel);
    double best = 1.0;
    QColor ink = fill;
    for (int y = kAboveTheLabel; y < image.height() - kAboveTheLabel; ++y) {
        for (int x = image.width() / 3; x < (2 * image.width()) / 3; ++x) {
            const double ratio = contrastRatio(image.pixelColor(x, y), fill);
            if (ratio > best) {
                best = ratio;
                ink = image.pixelColor(x, y);
            }
        }
    }
    *reading = QStringLiteral("%1 on %2 at %3%").arg(ink.name(), fill.name()).arg(value);
    return best;
}

}  // namespace

// Review 5 (Z4): in the dark theme a table's header had the alternate rows' fill (#1e293b) and read
// as a row, and a selected row (#243247) stood 1.13:1 from an alternate row and 1.37:1 from a
// plain one. Read off a drawn table: the header stands apart from both kinds of row, and the
// selection more so.
void AppThemeTests::darkTablesTellTheHeaderAndTheSelectionApart() {
    constexpr double kHeaderApart = 1.3;
    constexpr double kSelectionApart = 1.5;
    const auto back_to_light = qScopeGuard([] {
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
        QCoreApplication::processEvents();
    });
    sak::ui::setThemePreference(*qApp, ThemePreference::Dark);
    QCoreApplication::processEvents();
    QTableWidget table(4, 2);
    table.setAlternatingRowColors(true);
    table.setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Value")});
    table.resize(400, 220);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    table.selectRow(2);
    QCoreApplication::processEvents();
    const QImage drawn = table.grab().toImage();
    const auto at_row = [&](int row) {
        const QRect cell = table.visualRect(table.model()->index(row, 1));
        const QPoint point = table.viewport()->mapTo(&table, cell.center());
        return drawn.pixelColor(point.x(), point.y());
    };
    const QPoint header_point =
        table.horizontalHeader()->mapTo(&table,
                                        QPoint(table.horizontalHeader()->sectionPosition(1) + 4,
                                               table.horizontalHeader()->height() / 2));
    const QColor header = drawn.pixelColor(header_point);
    const QColor plain = at_row(0);
    const QColor alternate = at_row(1);
    const QColor selected = at_row(2);
    const QString colours =
        QStringLiteral("header %1, rows %2 and %3, selected %4")
            .arg(header.name(), plain.name(), alternate.name(), selected.name());
    QVERIFY2(contrastRatio(header, plain) >= kHeaderApart, qPrintable(colours));
    QVERIFY2(contrastRatio(header, alternate) >= kHeaderApart, qPrintable(colours));
    QVERIFY2(contrastRatio(selected, plain) >= kSelectionApart, qPrintable(colours));
    QVERIFY2(contrastRatio(selected, alternate) >= kSelectionApart, qPrintable(colours));
}

// Review 5 (Z2): in the light theme a bar's label, #0f172a, sat over a blue-500 to blue-700 fill at
// 3.2-4.2:1 (backup and restore progress, the thermal and SMART bars, the status bar's). A bar's
// label is one color over its fill and its track, so each must carry it at 4.5:1: every bar of the
// window, the AI workflow bar's own sheet with them, both themes, all fill and all track.
void AppThemeTests::everyProgressLabelReadsOverItsFill() {
    constexpr double kTextContrast = 4.5;
    const auto back_to_light = qScopeGuard([] {
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
        QCoreApplication::processEvents();
    });
    QStringList wrong;
    QStringList report;
    for (const ThemePreference theme : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, theme);
        QCoreApplication::processEvents();
        QSet<QString> sheets{QString(), sak::ui::aiWorkflowProgressStyle()};
        for (const QProgressBar* bar : m_window->findChildren<QProgressBar*>()) {
            sheets.insert(bar->styleSheet());
        }
        for (const QString& sheet : sheets) {
            for (const int value : {0, sak::kPercentMax}) {
                QString reading;
                const double ratio = progressLabelContrast(sheet, value, &reading);
                const QString line =
                    QStringLiteral("%1 %2: %3:1 (%4)")
                        .arg(theme == ThemePreference::Dark ? QStringLiteral("dark")
                                                            : QStringLiteral("light"),
                             sheet.isEmpty() ? QStringLiteral("theme") : sheet.left(40),
                             QString::number(ratio, 'f', 2),
                             reading);
                report << line;
                if (ratio < kTextContrast) {
                    wrong << line;
                }
            }
        }
    }
    qInfo().noquote() << report.join(QStringLiteral("\n"));
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}

// Review 5 (Z18): the light pages' header icons were drawn at many weights: File Explorer's at 0%
// of its pixels at 3:1 on the page, Advanced Uninstall's and Network Adapters' 8%, Benchmarks'
// 23% and the Vulnerability Scanner's shield faint, beside Diagnostics' 85%, Email's 87% and the
// Flasher's 96%. Every page header's drawing, on the page color, in both themes, as the tab
// icons are read: most of its pixels at 3:1, and no quarter of it mostly lost.
void AppThemeTests::headerIconsReadOnThePageInBothThemes() {
    const auto back_to_light = qScopeGuard([] {
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
        QCoreApplication::processEvents();
    });
    constexpr int kHeaderIcon = 48;
    // Every header drawing the window shows: a sub-tabbed page's header changes with its sub-tab.
    QSet<QString> paths;
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr);
    for (int index = 0; index < tabs->count(); ++index) {
        tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        for (const auto& [sub, sub_index] : pageViews(*tabs->widget(index))) {
            if (sub != nullptr) {
                revealTabWidget(sub);
                sub->setCurrentIndex(sub_index);
                QCoreApplication::processEvents();
            }
            // The refresher has no Q_OBJECT of its own, so it is found as a QObject.
            for (const QObject* object : m_window->findChildren<QObject*>()) {
                const auto* refresher = dynamic_cast<const sak::ThemedIconLabelRefresher*>(object);
                if (refresher != nullptr && !onActionCard(*refresher)) {
                    paths.insert(refresher->path());
                }
            }
        }
    }
    tabs->setCurrentIndex(0);
    QVERIFY2(paths.size() > 10, qPrintable(QString::number(paths.size())));
    QStringList wrong;
    QStringList report;
    for (const ThemePreference theme : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, theme);
        QCoreApplication::processEvents();
        const QColor page = QApplication::palette().color(QPalette::Window);
        for (const QString& path : paths) {
            const QImage drawn = QIcon(sak::themedIconPath(path))
                                     .pixmap(kHeaderIcon, kHeaderIcon)
                                     .toImage()
                                     .convertToFormat(QImage::Format_ARGB32);
            const double share = pixelsAtThreeToOne(drawn, page);
            const double quarter = weakestQuarterAtThreeToOne(drawn, page);
            const QString line = QStringLiteral("%1 %2: %3 (weakest quarter %4)")
                                     .arg(theme == ThemePreference::Dark ? QStringLiteral("dark")
                                                                         : QStringLiteral("light"),
                                          path.section(QLatin1Char('/'), -1),
                                          QString::number(share, 'f', 2),
                                          QString::number(quarter, 'f', 2));
            report << line;
            wrong << mostPixelsUnderThreeToOne(share, quarter, line);
        }
    }
    qInfo().noquote() << report.join(QStringLiteral("\n"));
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}

// UI review DN5: the Linux & Boot Tools card's penguin is black, and its body and outline all but
// vanished on the dark card. In dark it is drawn in a light gray, switched with the theme.
void AppThemeTests::theLinuxCardsPenguinReadsInDark() {
    constexpr double kLegibleShare = 0.5;
    const auto penguin = [this]() -> QLabel* {
        for (auto* card : m_window->findChildren<QFrame*>()) {
            if (!card->property("sakCard").toBool()) {
                continue;
            }
            QLabel* logo = nullptr;
            bool linux_card = false;
            for (auto* label : card->findChildren<QLabel*>(Qt::FindDirectChildrenOnly)) {
                linux_card = linux_card || label->text() == QStringLiteral("Linux & Boot Tools");
                logo = label->pixmap().isNull() ? logo : label;
            }
            if (linux_card) {
                return logo;
            }
        }
        return nullptr;
    };
    QLabel* logo = penguin();
    QVERIFY(logo != nullptr);
    const auto back_to_light = qScopeGuard([] {
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
        QCoreApplication::processEvents();
    });
    QStringList shares;
    for (const ThemePreference theme : {ThemePreference::Dark, ThemePreference::Light}) {
        sak::ui::setThemePreference(*qApp, theme);
        QCoreApplication::processEvents();
        const QColor card_colour = sak::ui::themedColor(sak::ui::kColorBgSurface);
        const double share = inkAtThreeToOne(logo->pixmap().toImage(), card_colour);
        shares << QString::number(share, 'f', 2);
        QVERIFY2(share >= kLegibleShare,
                 qPrintable(QStringLiteral("%1: %2 of the penguin reads on %3")
                                .arg(theme == ThemePreference::Dark ? "dark" : "light")
                                .arg(share, 0, 'f', 2)
                                .arg(card_colour.name())));
    }
    qInfo().noquote() << "penguin dark, light:" << shares.join(QStringLiteral(", "));
}

// UI review F41: Help's and the Image Flasher's cards centered their titles under a 48 px logo;
// Backup and Restore's left-aligned them under a 96 px one. Every card is built one way.
void AppThemeTests::everyActionCardHasOneLayout() {
    constexpr int kCardLogo = 48;
    QStringList cards;
    QStringList wrong;
    for (auto* card : m_window->findChildren<QFrame*>()) {
        if (!card->property("sakCard").toBool()) {
            continue;
        }
        const auto labels = card->findChildren<QLabel*>(Qt::FindDirectChildrenOnly);
        const auto logo = std::ranges::find_if(labels, [](const QLabel* label) {
            return !label->pixmap().isNull();
        });
        const auto title = std::ranges::find_if(labels, [](const QLabel* label) {
            return label->styleSheet() == sak::ui::cardTitleTextStyle();
        });
        if (logo == labels.end() || title == labels.end()) {
            wrong << QStringLiteral("a card with no logo or title");
            continue;
        }
        cards << (*title)->text();
        if ((*logo)->pixmap().deviceIndependentSize().toSize() != QSize(kCardLogo, kCardLogo)) {
            wrong << QStringLiteral("%1: logo %2 px")
                         .arg((*title)->text())
                         .arg((*logo)->pixmap().deviceIndependentSize().width());
        }
        if (((*title)->alignment() & Qt::AlignHCenter) == 0) {
            wrong << QStringLiteral("%1: title not centered").arg((*title)->text());
        }
    }
    // Two on Backup and Restore, three on the Image Flasher, four on Help.
    for (const char* expected :
         {"Backup User Profiles", "Restore User Profiles", "Linux & Boot Tools", "Report a Bug"}) {
        QVERIFY2(cards.contains(QString::fromLatin1(expected)),
                 qPrintable(expected + QStringLiteral(" not among ") + cards.join(", ")));
    }
    QVERIFY2(wrong.isEmpty(), qPrintable(wrong.join(QStringLiteral("; "))));
}

namespace {

/// How many pixels of the round corner of @p tabs' frame at the bottom (@p right or left) show,
/// in @p image of the window. The frame is one pixel around the pages; its corner is cut out of
/// the square the pages fill, so a page that paints covers it.
int cornerPixels(const QImage& image, const QTabWidget& tabs, bool right) {
    constexpr int kCorner = 12;       // the frame's radius (QTabWidget::pane)
    constexpr int kVisibleStep = 12;  // a sum of channel differences the eye can see
    const QWidget* pages = tabs.currentWidget()->parentWidget();
    const QPoint origin = pages->mapTo(tabs.window(), QPoint(0, 0));
    const QColor page = image.pixelColor(
        origin + QPoint(right ? pages->width() - kCorner : kCorner, pages->height() - kCorner));
    int shown = 0;
    for (int across = 1; across < kCorner; ++across) {
        for (int up = 1; up < kCorner; ++up) {
            const QColor pixel =
                image.pixelColor(origin + QPoint(right ? pages->width() - 1 - across : across,
                                                 pages->height() - 1 - up));
            const int step = std::abs(pixel.red() - page.red()) +
                             std::abs(pixel.green() - page.green()) +
                             std::abs(pixel.blue() - page.blue());
            shown += step > kVisibleStep ? 1 : 0;
        }
    }
    return shown;
}

}  // namespace

// The frame of a tab row inside a tool page lost its round corners: each page painted a square of
// the page color over them, and a chat or an About text a square of its own (screen check,
// 2027-01-01). On every page of every inner tab row the bottom corners' arcs show.
void AppThemeTests::innerTabPanesShowTheirRoundCorners() {
    constexpr int kLeastArc = 8;  // the arc crosses the square in about 12 pixels
    // The offscreen platform's font is about twice as wide as the real one, and App Installation
    // ran past the right edge of the window the other tests use.
    constexpr int kWideWindow = 1700;
    const QSize usual = m_window->size();
    m_window->resize(kWideWindow, kReviewWindowHeight);
    const auto restore = qScopeGuard([this, usual] {
        m_window->resize(usual);
        sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    });
    const QTabWidget* main_row = mainTabs(*m_window);
    QVERIFY(main_row != nullptr);
    QStringList covered;
    int checked = 0;
    for (const auto preference : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, preference);
        for (QTabWidget* tabs : m_window->findChildren<QTabWidget*>()) {
            if (tabs == main_row) {
                continue;
            }
            revealTabWidget(tabs);
            for (int index = 0; index < tabs->count(); ++index) {
                tabs->setCurrentIndex(index);
                QCoreApplication::processEvents();
                if (!tabs->isVisible()) {
                    continue;
                }
                const QImage image = m_window->grab().toImage();
                const int left = cornerPixels(image, *tabs, false);
                const int right = cornerPixels(image, *tabs, true);
                ++checked;
                if (left < kLeastArc || right < kLeastArc) {
                    covered << QStringLiteral("%1 > %2 (%3): %4 and %5 px")
                                   .arg(tabs->accessibleName(),
                                        tabs->tabText(index),
                                        preference == ThemePreference::Light
                                            ? QStringLiteral("light")
                                            : QStringLiteral("dark"))
                                   .arg(left)
                                   .arg(right);
                }
            }
        }
    }
    QVERIFY2(checked >= 2 * 20, qPrintable(QString::number(checked)));
    QVERIFY2(covered.isEmpty(), qPrintable(covered.join(QLatin1Char('\n'))));
}

// The button label layout draws a one-color icon in its button's text color, which the theme makes
// white for tool buttons: a field's clear X was white on white, and so was an Explorer tab's
// (screen check, 2027-01-01).
void AppThemeTests::clearAndCloseCrossesReadInBothThemes() {
    constexpr double kGlyphContrast = 3.0;
    constexpr int kFadeMs = 400;  // the clear button fades in
    const auto restore =
        qScopeGuard([] { sak::ui::setThemePreference(*qApp, ThemePreference::Light); });
    for (const auto preference : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, preference);
        QWidget window;
        auto* row = new QHBoxLayout(&window);
        auto* field = new QLineEdit(&window);
        field->setClearButtonEnabled(true);
        field->setText(QStringLiteral("x"));
        row->addWidget(field);
        window.resize(300, 60);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(kFadeMs);
        const auto* clear = field->findChild<QToolButton*>();
        QVERIFY(clear != nullptr && clear->isVisible());
        const QRect cross(clear->mapTo(&window, QPoint(0, 0)), clear->size());
        const QImage image = window.grab().toImage();
        const QColor fill = image.pixelColor(cross.topLeft() + QPoint(1, cross.height() / 2));
        double best = 1.0;
        for (int y = cross.top(); y <= cross.bottom(); ++y) {
            for (int x = cross.left(); x <= cross.right(); ++x) {
                best = std::max(best, contrastRatio(image.pixelColor(x, y), fill));
            }
        }
        QVERIFY2(best >= kGlyphContrast,
                 qPrintable(QStringLiteral("%1: the clear X is %2:1 on %3")
                                .arg(preference == ThemePreference::Light ? QStringLiteral("light")
                                                                          : QStringLiteral("dark"))
                                .arg(best, 0, 'f', 2)
                                .arg(fill.name())));
    }
}

// UI review S22: "Explorer loaded 6 item(s)" stayed in the status bar on File Organizer and Help.
void AppThemeTests::aTabsStatusMessageLeavesWithIt() {
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr && tabs->count() > 1);
    tabs->setCurrentIndex(0);
    QCoreApplication::processEvents();
    m_window->updateStatus(QStringLiteral("Explorer loaded 6 items"), 0);
    m_window->updateStatus(QStringLiteral("Querying DNS for example.com..."), 60'000);
    tabs->setCurrentIndex(1);
    QCoreApplication::processEvents();
    QVERIFY(m_window->statusBar()->currentMessage().isEmpty());
    QStringList shown;
    for (const QLabel* label : m_window->statusBar()->findChildren<QLabel*>()) {
        if (label->isVisible()) {
            shown << label->text();
        }
    }
    QVERIFY2(!shown.contains(QStringLiteral("Explorer loaded 6 items")),
             qPrintable(shown.join(QStringLiteral(" | "))));
    // The new tab's own status, when it has some, stands in for "Ready" (sak::PanelChrome).
    const sak::PanelChrome* chrome = sak::activePanelChrome(tabs->currentWidget());
    if (chrome != nullptr && chrome->hasStatus()) {
        QVERIFY(m_window->statusBar()->findChild<sak::PanelStatusStrip*>()->chrome() == chrome);
    } else {
        QVERIFY(shown.contains(QStringLiteral("Ready")));
    }
}

// Review 2: a recovery scan's "Running Partition Recovery Scan" ran out after 5 s, and the bar
// read "Ready" beside its progress at 5% for the rest of the scan.
void AppThemeTests::aRunningJobsMessageStaysUntilItEnds() {
    m_window->updateProgress(5, 100);
    m_window->updateStatus(QStringLiteral("Running Partition Recovery Scan"), 40);
    QTest::qWait(200);
    QCOMPARE(m_window->statusBar()->currentMessage(),
             QStringLiteral("Running Partition Recovery Scan"));
    m_window->updateProgress(100, 100);
    QVERIFY(m_window->statusBar()->currentMessage().isEmpty());
    m_window->updateStatus(QStringLiteral("Partition operation complete"), 40);
    QCOMPARE(m_window->statusBar()->currentMessage(),
             QStringLiteral("Partition operation complete"));
    QTRY_VERIFY_WITH_TIMEOUT(m_window->statusBar()->currentMessage().isEmpty(), kSettleWaitMs);
}

// UI re-check S22: a sub-tab's message stayed when another sub-tab of the same tab was opened,
// "Explorer loaded 6 item(s)" on File Organizer among them.
void AppThemeTests::aSubTabsStatusMessageLeavesWithIt() {
    QTabWidget* tabs = mainTabs(*m_window);
    QVERIFY(tabs != nullptr);
    QStringList stayed;
    QStringList checked;
    for (int index = 0; index < tabs->count(); ++index) {
        tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        for (QTabWidget* sub : tabs->widget(index)->findChildren<QTabWidget*>()) {
            const QStringList wrappers = {QStringLiteral("Email tools tabs"),
                                          QStringLiteral("Application management tabs"),
                                          QStringLiteral("Network management tabs"),
                                          QStringLiteral("Diagnostic tools")};
            bool file_management = false;  // the tab widget that holds Advanced Search
            for (int sub_index = 0; sub_index < sub->count(); ++sub_index) {
                file_management |= sub->tabText(sub_index) == QStringLiteral("Advanced Search");
            }
            if (sub->count() < 2 ||
                (!wrappers.contains(sub->accessibleName()) && !file_management)) {
                continue;
            }
            checked << (file_management ? QStringLiteral("File Management")
                                        : sub->accessibleName());
            sub->setCurrentIndex(0);
            QCoreApplication::processEvents();
            // A message without a timeout goes to the status label, one with a timeout to the bar.
            const QString lasting = QStringLiteral("Explorer loaded 6 items");
            m_window->updateStatus(lasting, 0);
            m_window->updateStatus(QStringLiteral("2 adapters found"), 60'000);
            const auto shows = [this](const QString& text) {
                const auto labels = m_window->statusBar()->findChildren<QLabel*>();
                return std::ranges::any_of(labels, [&text](const QLabel* label) {
                    return label->text() == text;
                });
            };
            QVERIFY2(shows(lasting), "control: the message is on the status bar before the switch");
            QVERIFY(!m_window->statusBar()->currentMessage().isEmpty());
            sub->setCurrentIndex(1);
            QCoreApplication::processEvents();
            if (!m_window->statusBar()->currentMessage().isEmpty() || shows(lasting)) {
                stayed << tabs->tabText(index);
            }
        }
    }
    // Email Tools, Application Management, Network Management with its diagnostic tools (whose
    // messages stayed, screen check 2027-01-01) and File Management.
    checked.removeDuplicates();
    QVERIFY2(checked.size() == 5, qPrintable(checked.join(QStringLiteral(", "))));
    QVERIFY2(stayed.isEmpty(), qPrintable(stayed.join(QStringLiteral(", "))));
}

// UI review F4, re-check N2 and N3: Qt puts a cell widget in the item's text area, which the
// theme's 6 px item padding shrinks, so an editor lost 12 px of a row sized for it and its text was
// cut through the middle. A view's cell widgets get their whole cells.
void AppThemeTests::cellWidgetsFillTheirCells() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    QTableWidget table(1, 1);
    sak::placeCellWidgetsInWholeCells(&table);
    auto* editor = new QLineEdit(QStringLiteral("Data1"));
    table.setCellWidget(0, 0, editor);
    table.setRowHeight(0, 36);
    table.resize(320, 140);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    QCoreApplication::processEvents();
    const QRect cell = table.visualRect(table.model()->index(0, 0));
    QCOMPARE(editor->geometry(), cell);
}

// Review 3 (N2): on testpc1 the Map Users combos cut their descenders ("Morgan" and "Merge" read
// "Morqan", "Merqe"): rows of the header's default height were shorter than a themed combo box in
// Segoe UI, the font the app runs in. This platform's own stand-in font hides it, so the test
// draws in Segoe UI, read from Windows' fonts folder.
void AppThemeTests::cellWidgetRowsAreAsTallAsTheirCombos() {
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
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);

    QTableWidget table(3, 2);
    sak::placeCellWidgetsInWholeCells(&table);
    QList<QComboBox*> combos;
    for (int row = 0; row < table.rowCount(); ++row) {
        table.setItem(row, 0, new QTableWidgetItem(QStringLiteral("Alex Morgan")));
        auto* combo = new QComboBox();
        combo->addItem(QStringLiteral("Merge Into Destination"));
        table.setCellWidget(row, 1, combo);
        combos.append(combo);
    }
    table.resize(520, 220);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    QCoreApplication::processEvents();
    for (const QComboBox* combo : combos) {
        QVERIFY2(combo->height() >= combo->sizeHint().height(),
                 qPrintable(QStringLiteral("combo %1 px tall, needs %2")
                                .arg(combo->height())
                                .arg(combo->sizeHint().height())));
    }
}


#if QT_VERSION < QT_VERSION_CHECK(6, 12, 0)
namespace {

/// Qt 6.12's Windows style in light Windows: a wizard starts in AeroStyle (SH_WizardStyle).
class LightWindowsWizardStyle : public QProxyStyle {
public:
    using QProxyStyle::QProxyStyle;
    int styleHint(StyleHint hint,
                  const QStyleOption* option,
                  const QWidget* widget,
                  QStyleHintReturn* returned) const override {
        if (hint == QStyle::SH_WizardStyle) {
            return QWizard::AeroStyle;
        }
        return QProxyStyle::styleHint(hint, option, widget, returned);
    }
};

}  // namespace
#endif

void AppThemeTests::wizardsDrawNoAeroBackArrowOverTheTitle() {
    // In light Windows, Qt starts a wizard in AeroStyle (QWindowsStyle's SH_WizardStyle) and marks
    // its private QVistaBackButton to be shown before the app picks ModernStyle, so the arrow came
    // up over every page title (review 3, testpc1). The Windows style gives AeroStyle here too.
    QStyle* const previous_style = QApplication::style();
    const QString previous_name = previous_style->name();
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Windows")));
#else
    // Before 6.12 Qt's Windows style started every wizard in ModernStyle; 6.12 gives AeroStyle in
    // light Windows. Give the wizard 6.12's start state so the arrow is proved hidden here too.
    QApplication::setStyle(
        new LightWindowsWizardStyle(QStyleFactory::create(QStringLiteral("Windows"))));
#endif
    const auto restore_style = qScopeGuard(
        [&previous_name]() { QApplication::setStyle(QStyleFactory::create(previous_name)); });
    QVERIFY2(
        QWizard::WizardStyle(QApplication::style()->styleHint(QStyle::SH_WizardStyle)) ==
            QWizard::AeroStyle,
        "Precondition: Qt's Windows style starts a wizard in AeroStyle, as light Windows does");

    QWizard wizard;
    QAbstractButton* const arrow = sak::aeroBackArrowOf(&wizard);
    QVERIFY2(arrow != nullptr, "Qt's Aero back arrow was not found among the wizard's children");
    QVERIFY2(!arrow->isHidden(),
             "Precondition: Qt has marked the Aero back arrow to be shown with the wizard");

    sak::useAppWizardStyle(&wizard);
    // Under ModernStyle the wizard's Back is its own push button, not the arrow.
    QVERIFY(arrow != wizard.button(QWizard::BackButton));
    auto* page = new QWizardPage(&wizard);
    page->setTitle(QStringLiteral("Review"));
    page->setSubTitle(QStringLiteral("Check the plan before it is queued."));
    wizard.addPage(page);
    wizard.show();
    QVERIFY(QTest::qWaitForWindowExposed(&wizard));
    QCoreApplication::processEvents();
    QCOMPARE(wizard.wizardStyle(), QWizard::ModernStyle);
    QVERIFY2(!arrow->isVisible(), "The Aero back arrow is drawn over the page title");
    wizard.close();
}

namespace {

/// A button that opens a menu and shows a chevron for it.
bool showsAMenuChevron(const QAbstractButton* button) {
    if (button->property(sak::ui::kNoMenuChevronProperty).toBool()) {
        return false;
    }
    if (const auto* push = qobject_cast<const QPushButton*>(button); push != nullptr) {
        return push->menu() != nullptr || push->property(sak::ui::kOpensMenuProperty).toBool();
    }
    const auto* tool = qobject_cast<const QToolButton*>(button);
    return tool != nullptr && tool->menu() != nullptr &&
           tool->popupMode() != QToolButton::MenuButtonPopup;
}

}  // namespace

// The owner (2026-11-19): "these chevrons on the buttons need to match the other outlined ones" --
// a filled triangle beside a menu button's text. Every menu button a tab shows is drawn by the
// button label layout, which draws the one outlined chevron (test_button_label_layout checks it).
void AppThemeTests::everyMenuButtonDrawsTheOutlinedChevron() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    QTabWidget* tabs = mainTabs(*m_window);
    QStringList qt_drawn;
    int menus = 0;
    for (int index = 0; index < tabs->count(); ++index) {
        tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        for (const QAbstractButton* button :
             tabs->widget(index)->findChildren<QAbstractButton*>()) {
            if (!showsAMenuChevron(button)) {
                continue;
            }
            ++menus;
            if (sak::ui::buttonLabelKind(button) == sak::ui::ButtonLabelKind::Untouched) {
                qt_drawn << QStringLiteral("%1: %2 '%3'")
                                .arg(tabs->tabText(index),
                                     QString::fromLatin1(button->metaObject()->className()),
                                     button->objectName().isEmpty() ? button->text()
                                                                    : button->objectName());
            }
        }
    }
    QVERIFY2(menus > 0, "no menu button found on any tab");
    QVERIFY2(qt_drawn.isEmpty(),
             qPrintable(QStringLiteral("menu buttons left to the style's own arrow:\n  %1")
                            .arg(qt_drawn.join(QStringLiteral("\n  ")))));
}

namespace {

/// Fields the policy leaves alone on purpose, by object name, each with its reason. A field not
/// listed here and not inside something that sizes it must be kUiFieldHeight tall. The AI
/// Assistant tab is left out whole: its combos set their own readable height
/// (kReadableComboMinHeight, 28 px), the file is lane L4c's, and the v0.9.5 chat lane replaces it.
const QHash<QString, QString>& fieldHeightExceptions() {
    static const QHash<QString, QString> kExceptions{};
    return kExceptions;
}

/// A single-line field, or File Explorer's address bar (a stack of the breadcrumb and the path
/// box), which the owner compared with the search box beside it.
bool isFieldWidget(const QWidget* widget) {
    return widget->objectName() == QLatin1String("fileExplorerAddressStack") ||
           qobject_cast<const QLineEdit*>(widget) != nullptr ||
           qobject_cast<const QComboBox*>(widget) != nullptr ||
           qobject_cast<const QAbstractSpinBox*>(widget) != nullptr;
}

/// A combo's or spin box's own line edit, a cell editor or cell widget, the calendar popup's
/// controls: what sizes these is their container, not the field rule.
bool sizedByContainer(const QWidget* widget) {
    const QWidget* parent = widget->parentWidget();
    if (qobject_cast<const QLineEdit*>(widget) != nullptr &&
        (qobject_cast<const QComboBox*>(parent) != nullptr ||
         qobject_cast<const QAbstractSpinBox*>(parent) != nullptr)) {
        return true;
    }
    for (const QWidget* up = parent; up != nullptr; up = up->parentWidget()) {
        if (qobject_cast<const QAbstractItemView*>(up) != nullptr ||
            qobject_cast<const QCalendarWidget*>(up) != nullptr) {
            return true;
        }
    }
    return false;
}

QString describe(const QWidget* widget, const QString& where) {
    return QStringLiteral("%1 %2 '%3' (%4 px)")
        .arg(where,
             QString::fromLatin1(widget->metaObject()->className()),
             widget->objectName().isEmpty() ? widget->accessibleName() : widget->objectName())
        .arg(widget->height());
}

/// A row's first visible single-line field and the push and tool buttons beside it.
struct FieldRow {
    const QWidget* field = nullptr;
    QList<const QAbstractButton*> buttons;
};

FieldRow fieldRowOf(const QHBoxLayout* row) {
    FieldRow found;
    for (int i = 0; i < row->count(); ++i) {
        const QWidget* item = row->itemAt(i)->widget();
        if (item == nullptr || !item->isVisible()) {
            continue;
        }
        if (found.field == nullptr && isFieldWidget(item) && !sizedByContainer(item)) {
            found.field = item;
        } else if (qobject_cast<const QPushButton*>(item) != nullptr ||
                   qobject_cast<const QToolButton*>(item) != nullptr) {
            found.buttons.append(qobject_cast<const QAbstractButton*>(item));
        }
    }
    return found;
}

/// Each button off its field's center line, or of another height without a fixed size of its own
/// (a square icon button keeps its square).
QStringList misalignedButtons(const FieldRow& row, const QWidget* window, const QString& where) {
    QStringList wrong;
    const int field_center = row.field->mapTo(window, row.field->rect().center()).y();
    for (const QAbstractButton* button : row.buttons) {
        const int center = button->mapTo(window, button->rect().center()).y();
        if (std::abs(center - field_center) > 1) {
            wrong.append(describe(button, where) +
                         QStringLiteral(": center %1, field's %2").arg(center).arg(field_center));
        }
        const bool own_fixed_size = button->minimumHeight() == button->maximumHeight() &&
                                    button->height() != sak::ui::kUiFieldHeight;
        if (!own_fixed_size && button->height() != row.field->height()) {
            wrong.append(describe(button, where) +
                         QStringLiteral(": %1 px tall beside a %2 px field")
                             .arg(button->height())
                             .arg(row.field->height()));
        }
    }
    return wrong;
}

/// Every page and sub-page view of every main tab, shown in turn; @p visit sees each one.
template <typename Visit>
void visitEveryView(QMainWindow& window, Visit visit) {
    QTabWidget* tabs = mainTabs(window);
    for (int index = 0; index < tabs->count(); ++index) {
        tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        QWidget* page = tabs->widget(index);
        for (const auto& [sub, sub_index] : pageViews(*page)) {
            if (sub != nullptr) {
                revealTabWidget(sub);
                sub->setCurrentIndex(sub_index);
                QCoreApplication::processEvents();
            }
            const QString where = sub == nullptr ? tabs->tabText(index)
                                                 : tabs->tabText(index) + QStringLiteral(" > ") +
                                                       sub->tabText(sub_index);
            visit(page, where);
        }
    }
}

}  // namespace

// The owner (2026-11-19): File Explorer's address bar stood twice the height of the search box
// beside it, "and all of the fields like this across the entire app need to be unified". Every
// single-line field a tab shows is kUiFieldHeight tall, at scale 1.0 and (the _scaled
// registration) 1.5, in logical pixels.
void AppThemeTests::everySingleLineFieldIsOneHeight() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    QStringList wrong;
    QSet<const QWidget*> seen;
    visitEveryView(*m_window, [&](QWidget* page, const QString& where) {
        for (const QWidget* widget : page->findChildren<QWidget*>()) {
            if (!widget->isVisible() || seen.contains(widget) || !isFieldWidget(widget) ||
                sizedByContainer(widget) ||
                fieldHeightExceptions().contains(widget->objectName()) ||
                where.startsWith(QLatin1String("AI Assistant"))) {
                continue;
            }
            seen.insert(widget);
            if (widget->height() != sak::ui::kUiFieldHeight) {
                wrong.append(describe(widget, where));
            }
        }
    });
    QVERIFY2(!seen.isEmpty(), "no field found on any tab");
    QVERIFY2(wrong.isEmpty(),
             qPrintable(QStringLiteral("%1 field(s) not %2 px tall:\n  %3")
                            .arg(wrong.size())
                            .arg(sak::ui::kUiFieldHeight)
                            .arg(wrong.join(QStringLiteral("\n  ")))));
}

// The same owner item: a button on a field's row (Refresh, Browse) shares the field's center line.
void AppThemeTests::fieldRowButtonsShareTheFieldsCentre() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    QStringList wrong;
    int rows = 0;
    visitEveryView(*m_window, [&](QWidget* page, const QString& where) {
        for (const QHBoxLayout* row : page->findChildren<QHBoxLayout*>()) {
            const FieldRow found = fieldRowOf(row);
            if (found.field == nullptr || found.buttons.isEmpty()) {
                continue;
            }
            ++rows;
            wrong += misalignedButtons(found, m_window.get(), where);
        }
    });
    QVERIFY2(rows > 0, "no row with a field and a button found");
    QVERIFY2(wrong.isEmpty(),
             qPrintable(QStringLiteral("%1 button(s) off their field's center line:\n  %2")
                            .arg(wrong.size())
                            .arg(wrong.join(QStringLiteral("\n  ")))));
}

// Owner (2026-11-21, lane L14b's icon-button report): an icon-only button on a single-line
// field's row is the kUiFieldHeight square; the policy gave such a button only the field's height,
// and Wi-Fi Manager's previous, next and show-password buttons were 49 x 32. Under the theme in
// both themes: an icon-only push button and an icon-only tool button (its text not shown) beside a
// field are the field height square with a kUiIconSmall icon and the theme's padding rule; a text
// button there keeps the field height and its own width; an icon-only menu button (a flyout, its
// icon and chevron side by side) and an icon-only button on a row with no field are not squared.
void AppThemeTests::fieldRowIconOnlyButtonsAreSquare() {
    const auto restore =
        qScopeGuard([] { sak::ui::setThemePreference(*qApp, ThemePreference::Light); });
    QPixmap drawing(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall);
    drawing.fill(Qt::black);
    const QIcon icon(drawing);
    const QSize square(sak::ui::kUiFieldHeight, sak::ui::kUiFieldHeight);
    const QSize small_icon(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall);
    for (const auto preference : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, preference);
        const QString which = preference == ThemePreference::Light ? QStringLiteral("light: ")
                                                                   : QStringLiteral("dark: ");
        QVERIFY2(qApp->styleSheet().contains(sak::ui::fieldRowIconOnlyButtonStyles()),
                 qPrintable(which + QStringLiteral("the theme has no field-row icon button rule")));
        QWidget owner;
        auto* column = new QVBoxLayout(&owner);
        auto* field_row = new QHBoxLayout;
        auto* bare_row = new QHBoxLayout;
        column->addLayout(field_row);
        column->addLayout(bare_row);
        auto* field = new QLineEdit(&owner);
        auto* icon_push = new QPushButton(&owner);
        icon_push->setIcon(icon);
        icon_push->setIconSize(small_icon * 2);
        auto* icon_tool = new QToolButton(&owner);
        icon_tool->setIcon(icon);
        icon_tool->setText(QStringLiteral("Next match"));
        icon_tool->setToolButtonStyle(Qt::ToolButtonIconOnly);
        // With an icon as well: its text, not the icon, decides its width.
        auto* text_button = new QPushButton(QStringLiteral("Browse for another folder"), &owner);
        text_button->setIcon(icon);
        auto* flyout = new QToolButton(&owner);
        flyout->setIcon(icon);
        flyout->setMenu(new QMenu(flyout));
        flyout->setPopupMode(QToolButton::InstantPopup);
        auto* lone = new QPushButton(&owner);
        lone->setIcon(icon);
        field_row->addWidget(field, 1);
        field_row->addWidget(icon_push);
        field_row->addWidget(icon_tool);
        field_row->addWidget(text_button);
        field_row->addWidget(flyout);
        bare_row->addWidget(lone);
        owner.show();
        QVERIFY(QTest::qWaitForWindowExposed(&owner));

        for (QAbstractButton* button :
             {static_cast<QAbstractButton*>(icon_push), static_cast<QAbstractButton*>(icon_tool)}) {
            const QString name = which + button->metaObject()->className();
            QVERIFY2(sak::ui::isFieldRowIconOnlyButton(button), qPrintable(name));
            QCOMPARE(button->size(), square);
            QCOMPARE(button->iconSize(), small_icon);
            QVERIFY2(button->property(sak::ui::kFieldRowIconOnlyButtonProperty).toBool(),
                     qPrintable(name));
        }
        QCOMPARE(text_button->height(), sak::ui::kUiFieldHeight);
        QVERIFY2(!sak::ui::isFieldRowIconOnlyButton(text_button) &&
                     text_button->width() > sak::ui::kUiFieldHeight,
                 qPrintable(
                     which +
                     QStringLiteral("the text button is %1 px wide").arg(text_button->width())));
        QVERIFY2(!sak::ui::isFieldRowIconOnlyButton(flyout) &&
                     !flyout->property(sak::ui::kFieldRowIconOnlyButtonProperty).toBool(),
                 qPrintable(which + QStringLiteral("the flyout was squared")));
        QVERIFY2(!sak::ui::isFieldRowIconOnlyButton(lone) &&
                     !lone->property(sak::ui::kFieldRowIconOnlyButtonProperty).toBool(),
                 qPrintable(which + QStringLiteral("a button with no field was squared")));
    }
}

// The owner (2026-11-19): in the main window, File Explorer's "+" sat about 70 px after the only
// tab, while in the panel on its own it sat right after it. A tab bar with scroll buttons asked
// for a minimum of two scroll buttons plus 75 px, wider than one short tab, and the row gave it
// that. In the real window, both themes, at 1.0 and (the _scaled registration) 1.5: the "+"
// starts where the last tab's box ends. The tab is titled "C:", a drive's short title: shorter
// than that minimum with any font, as "technician" was with Windows' fonts (the offscreen
// platform without them draws wider boxes, and a longer title hid the fault).
void AppThemeTests::explorerNewTabSitsRightAfterTheLastTab() {
    const auto restore =
        qScopeGuard([] { sak::ui::setThemePreference(*qApp, ThemePreference::Light); });
    auto* tabs = m_window->findChild<QTabBar*>(QStringLiteral("fileExplorerTabBar"));
    auto* plus = m_window->findChild<QPushButton*>(QStringLiteral("fileExplorerNewTabButton"));
    QVERIFY(tabs != nullptr && plus != nullptr);
    // Show the File Explorer sub-tab and every page above it.
    for (QWidget* up = tabs->parentWidget(); up != nullptr; up = up->parentWidget()) {
        if (auto* page_tabs = qobject_cast<QTabWidget*>(up)) {
            revealTabWidget(page_tabs);
            for (int index = 0; index < page_tabs->count(); ++index) {
                if (page_tabs->widget(index)->isAncestorOf(tabs)) {
                    page_tabs->setCurrentIndex(index);
                }
            }
            break;
        }
    }
    const int last_index = tabs->count() - 1;
    const QString title = tabs->tabText(last_index);
    const auto restore_title =
        qScopeGuard([tabs, last_index, title] { tabs->setTabText(last_index, title); });
    tabs->setTabText(last_index, QStringLiteral("C:"));
    for (const auto preference : {ThemePreference::Light, ThemePreference::Dark}) {
        sak::ui::setThemePreference(*qApp, preference);
        QCoreApplication::processEvents();
        QTRY_VERIFY(tabs->isVisible() && plus->isVisible());
        QCOMPARE(tabs->parentWidget(), plus->parentWidget());
        const QRect bar = tabs->geometry();
        const QRect last = tabs->tabRect(tabs->count() - 1);
        const int expected_left = bar.left() + last.right() + 1;
        QVERIFY2(plus->geometry().left() == expected_left,
                 qPrintable(QStringLiteral("%1 theme: \"+\" at x %2, the last tab's box ends at "
                                           "x %3 (bar x %4 width %5, size hint %6, minimum "
                                           "%7; %8 tab(s), last tab %9 px)")
                                .arg(preference == ThemePreference::Light ? QStringLiteral("light")
                                                                          : QStringLiteral("dark"))
                                .arg(plus->geometry().left())
                                .arg(expected_left - 1)
                                .arg(bar.left())
                                .arg(bar.width())
                                .arg(tabs->sizeHint().width())
                                .arg(tabs->minimumSizeHint().width())
                                .arg(tabs->count())
                                .arg(last.width())));
    }
}

namespace {

sak::PanelStatusStrip* panelStatusStrip(const QMainWindow& window) {
    return window.statusBar()->findChild<sak::PanelStatusStrip*>();
}

/// The texts of the status bar's visible labels.
QStringList shownStatusLabels(const QMainWindow& window) {
    QStringList shown;
    for (const QLabel* label : window.statusBar()->findChildren<QLabel*>()) {
        if (label->isVisible()) {
            shown << label->text();
        }
    }
    return shown;
}

/// Shows the sub-tab of @p sub_tabs_name titled @p title; false when there is none.
bool showSubTab(const QMainWindow& window, const QString& sub_tabs_name, const QString& title) {
    for (QTabWidget* sub : window.findChildren<QTabWidget*>()) {
        for (int index = 0; sub->accessibleName() == sub_tabs_name && index < sub->count();
             ++index) {
            if (sub->tabText(index) == title) {
                revealTabWidget(sub);
                sub->setCurrentIndex(index);
                QCoreApplication::processEvents();
                return true;
            }
        }
    }
    return false;
}

/// The class names of the status bar's other visible items that @p strip overlaps.
QStringList itemsUnder(const QStatusBar& bar, const sak::PanelStatusStrip& strip) {
    QStringList under;
    for (const QObject* child : bar.children()) {
        const auto* widget = qobject_cast<const QWidget*>(child);
        if (widget != nullptr && widget != &strip && widget->isVisible() && !widget->isWindow() &&
            widget->geometry().intersects(strip.geometry())) {
            under << QString::fromLatin1(widget->metaObject()->className());
        }
    }
    return under;
}

/// What is wrong with how the status bar shows @p chrome's status.
QStringList stripProblems(const QStatusBar& bar,
                          const sak::PanelStatusStrip& strip,
                          const sak::PanelChrome& chrome,
                          const QString& where) {
    if (!strip.isVisible() || strip.chrome() != &chrome) {
        return {where + QStringLiteral(": the status bar does not show the panel's status")};
    }
    QStringList wrong;
    const QRect area = strip.geometry();
    if (!bar.rect().contains(area)) {
        wrong << where + QStringLiteral(": the status runs out of the bar, x %1-%2 of %3")
                             .arg(area.left())
                             .arg(area.right())
                             .arg(bar.width());
    }
    for (const QString& item : itemsUnder(bar, strip)) {
        wrong << where + QStringLiteral(": the status overlaps a ") + item;
    }
    if (!chrome.primary().isEmpty() && strip.displayedPrimary().isEmpty()) {
        wrong << where + QStringLiteral(": the status's primary is not shown");
    }
    return wrong;
}

/// The text a label shows, without markup.
QString shownText(const QLabel* label) {
    static const QRegularExpression kTag(QStringLiteral("<[^>]*>"));
    QString text = label->text();
    text.remove(kTag);
    return text.simplified();
}

/// True when @p widget, or a widget it sits in below @p page, is marked part of a control
/// (sak::kCountInControlProperty).
bool partOfAControl(const QWidget* widget, const QWidget* page) {
    for (const QWidget* up = widget; up != nullptr && up != page; up = up->parentWidget()) {
        if (up->property(sak::kCountInControlProperty).toBool()) {
            return true;
        }
    }
    return false;
}

/// Each visible label on @p page in its own window (not a dialog's) whose text @p pattern
/// matches and that is not part of a control.
QStringList pageLabelsMatching(const QWidget* page,
                               const QWidget* window,
                               const QRegularExpression& pattern,
                               const QString& where) {
    QStringList found;
    for (const QLabel* label : page->findChildren<QLabel*>()) {
        const QString text = shownText(label);
        if (label->isVisible() && label->window() == window && pattern.match(text).hasMatch() &&
            !partOfAControl(label, page)) {
            found << where + QStringLiteral(": \"") + text + QLatin1Char('"');
        }
    }
    return found;
}

/// The Log footer row @p host sits in.
const QHBoxLayout* footerRowOf(const sak::PanelFooterHost* host) {
    for (const QHBoxLayout* row : host->parentWidget()->findChildren<QHBoxLayout*>()) {
        if (row->indexOf(host) >= 0) {
            return row;
        }
    }
    return nullptr;
}

/// The footer widgets @p host shows, in the row's order, by their FooterRole.
QStringList footerRoleProblems(const sak::PanelFooterHost* host, const QString& where) {
    QStringList wrong;
    const QWidget* container =
        host->shownChrome() == nullptr ? nullptr : host->shownChrome()->footerActions();
    if (container == nullptr || !host->isVisible()) {
        return wrong;
    }
    int last_role = -1;
    for (int index = 0; index < container->layout()->count(); ++index) {
        const QWidget* widget = container->layout()->itemAt(index)->widget();
        const QVariant role = widget->property(sak::kFooterRoleProperty);
        if (!widget->isVisible()) {
            continue;
        }
        if (!role.isValid() || role.toInt() < last_role) {
            wrong << where + QStringLiteral(": %1 out of role order")
                                 .arg(QString::fromLatin1(widget->metaObject()->className()));
        }
        last_role = std::max(last_role, role.toInt());
    }
    return wrong;
}

/// What is wrong with one Log footer row: a widget put in by hand, not through PanelChrome, or
/// the actions out of FooterRole order.
QStringList footerRowProblems(const sak::PanelFooterHost* host, const QString& where) {
    QStringList wrong = footerRoleProblems(host, where);
    const QHBoxLayout* row = footerRowOf(host);
    for (int index = 0; row != nullptr && index < row->count(); ++index) {
        const QWidget* widget = row->itemAt(index)->widget();
        if (widget != nullptr && widget != host && widget->isVisible() &&
            qobject_cast<const sak::LogToggleSwitch*>(widget) == nullptr) {
            wrong << where + QStringLiteral(": %1 put in the footer row by hand")
                                 .arg(QString::fromLatin1(widget->metaObject()->className()));
        }
    }
    return wrong;
}

QString listed(QStringList found) {
    found.removeDuplicates();
    return QStringLiteral("%1:\n  %2").arg(found.size()).arg(found.join(QStringLiteral("\n  ")));
}

}  // namespace

// The owner (2026-11-19): a panel's status goes in the main window's status bar while it is
// shown, in place of "Ready". The Vulnerability Scanner's scan summary had a status-bar label of
// its own; it is now the panel's status section, and another tab brings "Ready" back.
void AppThemeTests::aPanelsStatusTakesThePlaceOfReady() {
    QVERIFY(showSubTab(*m_window,
                       QStringLiteral("Application management tabs"),
                       QStringLiteral("Vulnerability Scanner")));
    m_window->statusBar()->clearMessage();
    QCoreApplication::processEvents();
    const sak::PanelStatusStrip* strip = panelStatusStrip(*m_window);
    QVERIFY(strip != nullptr && strip->isVisible() && strip->chrome() != nullptr);
    QVERIFY2(strip->chrome()->primary().contains(QStringLiteral("critical")),
             qPrintable(strip->chrome()->primary()));
    QVERIFY2(!shownStatusLabels(*m_window).contains(QStringLiteral("Ready")),
             "\"Ready\" beside the panel's status");
    QTabWidget* tabs = mainTabs(*m_window);
    for (int index = 0; index < tabs->count(); ++index) {
        if (tabs->tabText(index) == QStringLiteral("Help and Support")) {
            tabs->setCurrentIndex(index);
        }
    }
    QCoreApplication::processEvents();
    QVERIFY(!strip->isVisible());
    QVERIFY(shownStatusLabels(*m_window).contains(QStringLiteral("Ready")));
}

// The owner's budget, at the narrowest the window goes: each view's status sits inside the
// status bar, clear of the permanent items (theme, elevation), with its primary still showing.
void AppThemeTests::panelStatusFitsTheStatusBarAtTheMinimumWidth() {
    const auto restore = qScopeGuard([this] {
        m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
        QCoreApplication::processEvents();
    });
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    m_window->resize(m_window->minimumSize());
    QCoreApplication::processEvents();
    const sak::PanelStatusStrip* strip = panelStatusStrip(*m_window);
    QVERIFY(strip != nullptr);
    QStringList wrong;
    int checked = 0;
    visitEveryView(*m_window, [&](QWidget* page, const QString& where) {
        m_window->statusBar()->clearMessage();
        QCoreApplication::processEvents();
        const sak::PanelChrome* chrome = sak::activePanelChrome(page);
        if (chrome != nullptr && chrome->hasStatus()) {
            ++checked;
            wrong += stripProblems(*m_window->statusBar(), *strip, *chrome, where);
        }
    });
    QVERIFY2(checked > 0, "no view has a status section");
    QVERIFY2(wrong.isEmpty(), qPrintable(listed(wrong)));
}

// The owner (2026-11-19): no panel draws a status row or a "Ready" label of its own.
void AppThemeTests::noPanelShowsAnIdleStatusLabel() {
    static const QRegularExpression kIdle(QStringLiteral(R"(^(Ready|Idle)\.?$)"),
                                          QRegularExpression::CaseInsensitiveOption);
    QStringList wrong;
    visitEveryView(*m_window, [&](QWidget* page, const QString& where) {
        wrong += pageLabelsMatching(page, m_window.get(), kIdle, where);
    });
    QVERIFY2(wrong.isEmpty(), qPrintable(listed(wrong)));
}

// The owner (2026-11-19): counts and summaries ("N items", "N selected", "Found N files") go in
// the status bar, never in a label inside a panel. A count that is part of a control, such as a
// paging row's "1 of 5", carries sak::kCountInControlProperty.
void AppThemeTests::noPanelShowsACountLabel() {
    static const QRegularExpression kCount(
        QStringLiteral(R"(^(found\s+)?\d[\d,]*\s+(items?|selected|found|programs?|files?|)"
                       R"(matches|results?|drives?|apps?|findings?)\b|)"
                       R"(^\d[\d,]* files? \(.*\) \| \d[\d,]* subdirector)"),
        QRegularExpression::CaseInsensitiveOption);
    QStringList wrong;
    visitEveryView(*m_window, [&](QWidget* page, const QString& where) {
        wrong += pageLabelsMatching(page, m_window.get(), kCount, where);
    });
    QVERIFY2(wrong.isEmpty(), qPrintable(listed(wrong)));
}

// The owner (2026-11-19): one Log footer row per page, the panel's actions right-aligned as
// [options and actions] [Back] [Next] [primary] [Cancel], all put there through sak::PanelChrome.
void AppThemeTests::everyFooterRowFollowsRoleOrder() {
    sak::ui::setThemePreference(*qApp, ThemePreference::Light);
    m_window->resize(kReviewWindowWidth, kReviewWindowHeight);
    QStringList wrong;
    int rows = 0;
    visitEveryView(*m_window, [&](QWidget* page, const QString& where) {
        for (const sak::PanelFooterHost* host : page->findChildren<sak::PanelFooterHost*>()) {
            if (host->parentWidget()->isVisible()) {
                ++rows;
                wrong += footerRowProblems(host, where);
            }
        }
    });
    QVERIFY2(rows > 0, "no Log footer row found");
    QVERIFY2(wrong.isEmpty(), qPrintable(listed(wrong)));
}

QTEST_MAIN(AppThemeTests)
#include "test_app_theme.moc"
