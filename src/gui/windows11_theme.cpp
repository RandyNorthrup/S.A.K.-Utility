// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/windows11_theme.h"

#include "sak/button_label_layout.h"
#include "sak/config_manager.h"
#include "sak/dialog_button_tones.h"
#include "sak/field_height_policy.h"
#include "sak/field_label_policy.h"
#include "sak/item_view_rows.h"
#include "sak/screen_fit.h"
#include "sak/style_constants.h"
#include "sak/theme_palette_spec.h"

#include <QCoreApplication>
#include <QEvent>
#include <QFont>
#include <QFontMetrics>
#include <QMenu>
#include <QPalette>
#include <QSize>
#include <QSizePolicy>
#include <QStyle>
#include <QStyleHints>
#include <QTabBar>
#include <QToolButton>
#include <QWidget>

#include <algorithm>

namespace sak::ui {

namespace {

constexpr double kChromeDialogAlpha = 0.92;
constexpr double kChromeTooltipAlpha = 0.95;
constexpr double kChromeMenuBarAlpha = 0.85;
constexpr double kChromeToolBarAlpha = 0.88;
constexpr double kChromeMenuAlpha = 0.97;
constexpr double kChromeTabAlpha = 0.90;
constexpr double kChromeHeaderAlpha = 0.95;
constexpr double kChromeViewAlpha = 0.96;
constexpr double kChromeProgressTrackAlpha = 0.85;
constexpr double kChromeBorderAlpha = 0.40;
constexpr double kChromeBorderSubtleAlpha = 0.35;
constexpr double kSelectionSubtleAlpha = 0.15;
constexpr double kSelectionSoftAlpha = 0.18;
constexpr double kSelectionStrongAlpha = 0.22;
constexpr double kGridLineAlpha = 0.30;
constexpr double kInputBackgroundAlpha = 0.98;
constexpr double kPrimaryGradientTopAlpha = 0.92;
constexpr double kPrimaryGradientChunkAlpha = 0.90;
constexpr double kScrollHandleAlpha = 0.60;
constexpr double kScrollHandleHoverAlpha = 0.70;
constexpr double kScrollTrackAlpha = 0.25;
constexpr double kDisabledInputBorderAlpha = 0.60;

/// @p color at @p alpha over @p backdrop, as one opaque color. A table paints its selection
/// color and then the selected item's color on top, so a translucent selection came out darker
/// in tables than in trees and lists; an opaque one paints the same however often it is drawn.
QString blendedOver(const char* color, double alpha, const char* backdrop) {
    const QColor top(QString::fromLatin1(color));
    const QColor under(QString::fromLatin1(backdrop));
    const auto mix = [alpha](int over, int base) {
        return qRound((alpha * over) + ((1.0 - alpha) * base));
    };
    return QColor(mix(top.red(), under.red()),
                  mix(top.green(), under.green()),
                  mix(top.blue(), under.blue()))
        .name(QColor::HexRgb);
}

QString themeBaseAndChromeStyles() {
    return QString::fromLatin1(kWindows11ThemeBaseAndChromeStyles)
        .arg(QString::fromLatin1(kColorTextPrimary))
        .arg(QString::fromLatin1(kColorBgPage))
        .arg(QString::fromLatin1(kColorBgPageHover))
        .arg(colorWithAlpha(kColorBgWhite, kChromeDialogAlpha))
        .arg(colorWithAlpha(kColorBgWhite, kChromeTooltipAlpha))
        .arg(QString::fromLatin1(kColorBorderDefault))
        .arg(colorWithAlpha(kColorBgWhite, kChromeMenuBarAlpha))
        .arg(colorWithAlpha(kColorBorderMuted, kChromeBorderAlpha))
        .arg(colorWithAlpha(kColorBgWhite, kChromeToolBarAlpha))
        .arg(colorWithAlpha(kColorBorderMuted, kChromeBorderSubtleAlpha))
        .arg(colorWithAlpha(kColorPrimary, kSelectionSubtleAlpha))
        .arg(colorWithAlpha(kColorBgWhite, kChromeMenuAlpha))
        .arg(colorWithAlpha(kColorPrimary, kSelectionSoftAlpha))
        .arg(QString::fromLatin1(kColorTextMuted));
}

// The selected tab is filled white (dark: the surface color) and outlined in the accent, as a
// Windows 11 tab or selector is, with its text in the heading color. On the blue gradient it had,
// the tab icons' own colors were lost (0-15% of their pixels at 3:1 in the light theme), so the
// icon was drawn as a white silhouette, which lost every line inside the drawing (the owner,
// 2026-11-10). Every tab has the 2 px border, transparent until selected, so selecting a tab does
// not move it.
QString themeTabAndButtonStyles() {
    return QString::fromLatin1(kWindows11ThemeTabAndButtonStyles)
               .arg(QString::fromLatin1(kColorBorderDefault),
                    colorWithAlpha(kColorBorderDefault, kChromeTabAlpha),
                    QString::fromLatin1(kColorTextHeading),
                    QString::fromLatin1(kColorBgWhite),
                    QString::fromLatin1(kColorPrimary)) +
           actionButtonStyle(
               "QPushButton, QToolButton", kPrimaryButtonTone, false, kButtonPaddingCompactCss) +
           tabBarScrollControlsStyle();
}

QString themeInputStyles() {
    return QString::fromLatin1(kWindows11ThemeInputStyles)
        .arg(colorWithAlpha(kColorBgWhite, kInputBackgroundAlpha),
             QString::fromLatin1(kColorBorderDefault),
             colorWithAlpha(kColorPrimary, kGridLineAlpha),
             QString::fromLatin1(kColorPrimary),
             QString::fromLatin1(kColorBgWhite),
             QString::fromLatin1(kColorTextPrimary),
             QString::fromLatin1(kColorTextMuted),
             QString::fromLatin1(kColorTextDisabled),
             QString::fromLatin1(kColorBgSurface))
        .arg(colorWithAlpha(kColorBorderDefault, kDisabledInputBorderAlpha));
}

/// The padding around a tree's branch chevron that leaves it 12 px (UI standard section 7) in the
/// style's indentation: a fixed 4 px left the Windows 11 style's 26 px branch area an 18 px
/// chevron box (pm5, Advanced Search's tree).
int branchChevronPadding() {
    const QStyle* style = QApplication::style();
    const int indentation = style != nullptr ? style->pixelMetric(QStyle::PM_TreeViewIndentation)
                                             : kUiIconTiny;
    constexpr int kBothSides = 2;  // the padding goes on either side of the chevron
    return std::max(0, (indentation - kUiIconTiny) / kBothSides);
}

/// One theme's chevron drawings: the outlined set, and the tree branch's solid pair.
ChevronIconPaths chevronIconPaths(bool dark) {
    if (dark) {
        return {
            .up = kIconSelectorChevronUpDark,
            .down = kIconSelectorChevronDownDark,
            .up_disabled = kIconSelectorChevronUpDisabledDark,
            .down_disabled = kIconSelectorChevronDownDisabledDark,
            .branch_closed = QString::fromLatin1(kIconBranchChevronRightDark),
            .branch_open = QString::fromLatin1(kIconBranchChevronDownDark),
        };
    }
    return {
        .up = kIconSelectorChevronUp,
        .down = kIconSelectorChevronDown,
        .up_disabled = kIconSelectorChevronUpDisabled,
        .down_disabled = kIconSelectorChevronDownDisabled,
        .branch_closed = QString::fromLatin1(kIconBranchChevronRight),
        .branch_open = QString::fromLatin1(kIconBranchChevronDown),
    };
}

QString themeInputSelectorStyles(bool dark) {
    const char* button_background = dark ? kColorDarkBgSurface : kColorBgSurface;
    const char* button_hover = dark ? kColorDarkBgHover : kColorBgPageHover;
    const char* border = dark ? kColorDarkBorderDefault : kColorBorderDefault;
    const char* text = dark ? kColorDarkTextBody : kColorTextSecondary;
    const QString border_color = QString::fromLatin1(border);
    const QString button_color = QString::fromLatin1(button_background);
    const QString hover_color = QString::fromLatin1(button_hover);
    const QString text_color = QString::fromLatin1(text);
    const ChevronIconPaths chevrons = chevronIconPaths(dark);
    const QString panel_color = QString::fromLatin1(dark ? kColorDarkBgPanel : kColorBgWhite);
    const QString selection_color = QString::fromLatin1(kColorPrimary);
    const CalendarPopupSelectorTone calendar_tone{
        .panel = panel_color,
        .border = border_color,
        .hoverBackground = hover_color,
        .text = text_color,
        .selection = selection_color,
        .selectionText = QString::fromLatin1(kColorButtonTextOnTone),
    };
    return comboBoxSelectorStyle(border_color, button_color, hover_color, chevrons) +
           spinBoxSelectorStyle(border_color, button_color, hover_color, chevrons) +
           datePickerSelectorStyle(border_color, button_color, hover_color, chevrons) +
           calendarPopupSelectorStyle(calendar_tone) +
           chevronArrowStyles(chevrons, branchChevronPadding());
}

QString themeIndicatorStyles() {
    return QString::fromLatin1(kWindows11ThemeIndicatorStyles)
        .arg(kUiIconSmall)
        .arg(QString::fromLatin1(kColorCheckBoxBorder))
        .arg(kCssRadiusSmallPx)
        .arg(QString::fromLatin1(kColorBgSurface))
        .arg(QString::fromLatin1(kColorPrimary))
        .arg(QString::fromLatin1(kColorPrimaryDark))
        .arg(kCssRadiusLargePx)
        .arg(kIconCheckBoxTickOnTone)
        .arg(kIconCheckBoxDashOnTone)
        .arg(QString::fromLatin1(kColorButtonTextOnTone));
}

QString themeProgressStyles() {
    return QString::fromLatin1(kWindows11ThemeProgressStyles)
        .arg(QString::fromLatin1(kColorBorderDefault))
        .arg(kCssRadiusXLargePx - kCssBorderWidthDefaultPx)
        .arg(colorWithAlpha(kColorBorderDefault, kChromeProgressTrackAlpha))
        .arg(kUiProgressBarHeight)
        .arg(QString::fromLatin1(kColorProgressFillStart))
        .arg(QString::fromLatin1(kColorProgressFillEnd))
        .arg(kCssRadiusLargePx);
}

QString themeInputAndIndicatorStyles() {
    return themeInputStyles() + themeInputSelectorStyles(false) + themeIndicatorStyles() +
           themeProgressStyles();
}

/// Half the title's line: the border runs through its middle.
constexpr int kLegendLineDivisor = 2;

/// The space above a group box's border: half the title's line, so the border runs through the
/// middle of the title (a legend). Measured from the font the theme sets on every widget (Segoe UI,
/// kFontSizeBody), as the platform resolves it: Windows draws a 17 px line, and the offscreen
/// platform the tests use has a font of its own, 12 px, so a fixed 9 px put the border 3 px under
/// the title's middle there.
int groupBoxTitleMarginTop() {
    const QFont title(QStringLiteral("Segoe UI"), kFontSizeBody);
    return QFontMetrics(title).height() / kLegendLineDivisor;
}

QString themeContainerAndTableStyles() {
    const QString selection = blendedOver(kColorPrimary, kSelectionStrongAlpha, kColorBgWhite);
    return QString::fromLatin1(kWindows11ThemeContainerAndTableStyles)
        .arg(QString::fromLatin1(kColorBorderDefault))
        .arg(QString::fromLatin1(kColorTextBody))
        .arg(colorWithAlpha(kColorBorderDefault, kChromeHeaderAlpha))
        .arg(colorWithAlpha(kColorBgWhite, kChromeViewAlpha))
        .arg(QString::fromLatin1(kColorBorderDefault))
        .arg(colorWithAlpha(kColorBorderMuted, kGridLineAlpha))
        .arg(selection)
        .arg(QString::fromLatin1(kColorTextPrimary))
        .arg(selection)
        .arg(colorWithAlpha(kColorBorderMuted, kChromeBorderAlpha))
        .arg(kUiGroupBoxBorderRadius)
        .arg(groupBoxTitleMarginTop())
        .arg(kUiGroupBoxContentPaddingTop)
        .arg(kUiGroupBoxContentPaddingHorizontal)
        .arg(kUiGroupBoxContentPaddingBottom)
        .arg(kUiGroupBoxTitlePaddingHorizontal)
        .arg(kUiHeaderEndRadius)
        // A subtle selection's text: the view's own (QWidget's color), not a selected color.
        .arg(QString::fromLatin1(kColorTextPrimary));
}

QString themeSliderStyles() {
    return QString::fromLatin1(kWindows11ThemeSliderStyles)
               .arg(colorWithAlpha(kColorBorderMuted, kChromeBorderAlpha))
               .arg(QString::fromLatin1(kColorPrimary))
               .arg(QString::fromLatin1(kColorPrimaryDark)) +
           QString::fromLatin1(kWindows11ThemeSliderDisabledStyles)
               .arg(QString::fromLatin1(kColorTextDisabled),
                    QString::fromLatin1(kColorTextDisabled));
}

QString themeScrollBarStyles() {
    return QString::fromLatin1(kWindows11ThemeScrollBarStyles)
        .arg(colorWithAlpha(kColorBorderMuted, kScrollHandleAlpha))
        .arg(colorWithAlpha(kColorPrimary, kScrollHandleHoverAlpha))
        .arg(colorWithAlpha(kColorBgWhite, kChromeTabAlpha))
        .arg(colorWithAlpha(kColorBorderMuted, kChromeBorderAlpha))
        .arg(kUiScrollBarThickness)
        .arg(colorWithAlpha(kColorBorderMuted, kScrollTrackAlpha))
        .arg(kUiScrollBarRadius)
        .arg(kUiScrollBarMargin);
}

QString darkBaseChromeStyles() {
    return QString::fromLatin1(kWindows11DarkBaseChromeStyles)
        .arg(QString::fromLatin1(kColorDarkTextPrimary))
        .arg(QString::fromLatin1(kColorDarkBgPage))
        .arg(QString::fromLatin1(kColorDarkBgChrome))
        .arg(QString::fromLatin1(kColorDarkBgPanel))
        .arg(QString::fromLatin1(kColorDarkBorderDefault))
        .arg(QString::fromLatin1(kColorDarkBgHover))
        .arg(QString::fromLatin1(kColorDarkTextSecondary));
}

QString darkTabAndInputStyles() {
    return QString::fromLatin1(kWindows11DarkTabAndInputStyles)
        .arg(QString::fromLatin1(kColorDarkBgPanel))
        .arg(QString::fromLatin1(kColorDarkBorderDefault))
        .arg(QString::fromLatin1(kColorDarkBgSurface))
        .arg(QString::fromLatin1(kColorDarkTextHeading))
        .arg(QString::fromLatin1(kColorDarkBgInput))
        .arg(QString::fromLatin1(kColorDarkTextPrimary))
        .arg(QString::fromLatin1(kColorPrimary))
        .arg(QString::fromLatin1(kColorDarkBgInputFocus))
        .arg(QString::fromLatin1(kColorDarkCheckBoxBorder))
        .arg(QString::fromLatin1(kColorPrimaryDark))
        .arg(QString::fromLatin1(kColorButtonTextOnTone))
        .arg(QString::fromLatin1(kColorDarkTextSecondary))
        .arg(QString::fromLatin1(kColorDarkTextMuted))
        .arg(QString::fromLatin1(kColorDarkBgPage))
        .arg(colorWithAlpha(kColorDarkBorderDefault, kDisabledInputBorderAlpha));
}

QString darkContainerAndViewStyles() {
    // The header takes the border shade: on the alternate rows' #1e293b it read as one more row
    // (review 5, Z4).
    return QString::fromLatin1(kWindows11DarkContainerAndViewStyles)
        .arg(QString::fromLatin1(kColorDarkBorderDefault))
        .arg(QString::fromLatin1(kColorDarkTextHeading))
        .arg(QString::fromLatin1(kColorDarkBorderDefault))
        .arg(QString::fromLatin1(kColorDarkBgInput))
        .arg(QString::fromLatin1(kColorDarkTextPrimary))
        .arg(QString::fromLatin1(kColorDarkSelection))
        .arg(QString::fromLatin1(kColorDarkBorderMuted))
        .arg(QString::fromLatin1(kColorPrimary))
        .arg(colorWithAlpha(kColorDarkBorderDefault, kScrollTrackAlpha));
}

/// The rules the dark QWidget rule shadows, written again after it (see
/// kWindows11DarkProgressStyles): plain buttons and progress bars.
QString darkShadowedRules() {
    return actionButtonStyle(
               "QPushButton, QToolButton", kPrimaryButtonTone, false, kButtonPaddingCompactCss) +
           QString::fromLatin1(kWindows11DarkProgressStyles)
               .arg(QString::fromLatin1(kColorDarkBorderDefault),
                    QString::fromLatin1(kColorDarkBgInput),
                    colorWithAlpha(kColorPrimary, kPrimaryGradientTopAlpha),
                    colorWithAlpha(kColorPrimaryPressed, kPrimaryGradientChunkAlpha));
}

QString darkThemeOverrideStyles() {
    return darkBaseChromeStyles() + darkTabAndInputStyles() + darkContainerAndViewStyles() +
           themeInputSelectorStyles(true) + darkShadowedRules() +
           QString::fromLatin1(kWindows11ThemeSliderDisabledStyles)
               .arg(QString::fromLatin1(kColorDarkTextDisabled),
                    QString::fromLatin1(kColorDarkTextMuted));
}

/// The token behind each palette role: one spec per theme, shared with the web host's page
/// variables (theme_palette_spec.h).
const ThemePaletteSpec& themePaletteSpec(AppThemeMode mode) {
    return mode == AppThemeMode::Dark ? kDarkPaletteSpec : kLightPaletteSpec;
}

/// A selected row's cells where the selection is subtle (kSubtleSelectionProperty), in the band's
/// own color. They were transparent over the band, and Qt's Windows 11 style draws its accent mark
/// in a selected cell the sheet does not fill: a blue tick at the left of every cell of the row
/// (screen check, 2027-01-01).
QString subtleSelectionCellStyle(AppThemeMode mode) {
    const QColor hover = QColor::fromString(
        QString::fromLatin1(mode == AppThemeMode::Dark ? kColorDarkBgHover : kColorBgPageHover));
    const QColor base = QColor::fromString(QString::fromLatin1(themePaletteSpec(mode).base));
    return subtleSelectionItemStyle(subtleSelectionColor(hover, base).name(QColor::HexRgb));
}

/// Applies @p mode unless it is already the applied theme: Windows and the menu can both ask for
/// the theme that is showing, and re-polishing every widget for nothing is visible work.
void showThemeMode(QApplication& app, AppThemeMode mode) {
    if (app.property("sakThemeMode").isValid() && currentThemeMode(app) == mode) {
        return;
    }
    applyWindows11Theme(app, mode);
}

/// Light and Dark are asked of Qt so the window frame matches; System hands it back to Windows.
void requestFrameScheme(ThemePreference preference) {
    QStyleHints* hints = QGuiApplication::styleHints();
    switch (preference) {
    case ThemePreference::Light:
        hints->setColorScheme(Qt::ColorScheme::Light);
        break;
    case ThemePreference::Dark:
        hints->setColorScheme(Qt::ColorScheme::Dark);
        break;
    case ThemePreference::System:
        hints->unsetColorScheme();
        break;
    }
}

QPalette themePalette(AppThemeMode mode) {
    QPalette palette;
    const ThemePaletteSpec& spec = themePaletteSpec(mode);
    const auto color = [](const char* value) {
        return QColor(QString::fromLatin1(value));
    };

    palette.setColor(QPalette::Window, color(spec.window));
    palette.setColor(QPalette::WindowText, color(spec.text));
    palette.setColor(QPalette::Base, color(spec.base));
    palette.setColor(QPalette::AlternateBase, color(spec.alternate));
    palette.setColor(QPalette::ToolTipBase, color(spec.alternate));
    palette.setColor(QPalette::ToolTipText, color(spec.text));
    palette.setColor(QPalette::Text, color(spec.body));
    palette.setColor(QPalette::Button, color(spec.chrome));
    palette.setColor(QPalette::ButtonText, color(spec.text));
    palette.setColor(QPalette::BrightText, QColor(QString::fromLatin1(kColorButtonTextOnTone)));
    palette.setColor(QPalette::Highlight, color(spec.highlight));
    palette.setColor(QPalette::HighlightedText, color(spec.highlighted_text));
    palette.setColor(QPalette::Light, color(spec.light));
    palette.setColor(QPalette::Midlight, color(spec.muted));
    palette.setColor(QPalette::Mid, color(spec.border));
    palette.setColor(QPalette::Dark, color(spec.dark));
    palette.setColor(QPalette::Shadow, color(spec.shadow));
    palette.setColor(QPalette::PlaceholderText, color(spec.muted));

    palette.setColor(QPalette::Disabled, QPalette::WindowText, color(spec.disabled));
    palette.setColor(QPalette::Disabled, QPalette::Text, color(spec.disabled));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, color(spec.disabled));
    // A disabled control's accent, for what is drawn in Highlight (a size bar's drag handles):
    // the theme's disabled color, as its text. It stayed the enabled blue (fix batch 5, G).
    palette.setColor(QPalette::Disabled, QPalette::Highlight, color(spec.disabled));
    return palette;
}

/// Whether a tab bar scroll button points left, kept once its arrow is taken away. Not the main
/// window's "sakTabScrollDirection", which holds "left" or "right".
constexpr auto kTabScrollLeftProperty = "sakTabScrollLeft";
constexpr auto kTabScrollButtonObjectName = "sakTabScrollButton";

void setTabScrollChevronIcon(QToolButton* button, bool left) {
    button->setIcon(left ? selectorChevronLeftToolButtonIcon()
                         : selectorChevronRightToolButtonIcon());
}

/// Gives a tab bar's scroll button the main window's look: a chevron from the set on the
/// primary-tone button, no filled arrow (UI standard sections 8 and 14).
void useTabScrollChevron(QToolButton* button, bool left) {
    button->setProperty(kTabScrollLeftProperty, left);
    button->setObjectName(QString::fromLatin1(kTabScrollButtonObjectName));
    button->setArrowType(Qt::NoArrow);
    button->setText(QString());
    button->setAutoRaise(false);
    button->setFixedSize(kUiTabScrollButtonWidth, kUiTabScrollButtonHeight);
    button->setIconSize(QSize(kUiTabScrollIconSize, kUiTabScrollIconSize));
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    button->setStyleSheet(tabScrollButtonStyle());
    setTabScrollChevronIcon(button, left);
    const QString tip = left ? QCoreApplication::translate("sak::ui", "Scroll tabs left")
                             : QCoreApplication::translate("sak::ui", "Scroll tabs right");
    button->setToolTip(tip);
    button->setAccessibleName(tip);
    button->setToolButtonStyle(Qt::ToolButtonIconOnly);
}

/// Every tab bar's scroll buttons draw the chevron set. Qt gives them filled arrows (arrowType)
/// and sets those again each time it lays the tabs out, so a button is checked just before it
/// paints; the main window's tab bar did this alone, and a sub-tab bar that overflowed (Email
/// Tools' preview, Network Management) showed Qt's arrows. A theme change redraws the chevron.
class TabScrollChevrons final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* button = qobject_cast<QToolButton*>(watched);
        if (button == nullptr || qobject_cast<QTabBar*>(button->parentWidget()) == nullptr) {
            return false;
        }
        switch (event->type()) {
        case QEvent::Polish:
            button->installEventFilter(this);
            break;
        case QEvent::Show:
        case QEvent::Paint:
            restoreChevron(button, false);
            break;
        case QEvent::PaletteChange:
            restoreChevron(button, true);
            break;
        default:
            break;
        }
        return false;
    }

private:
    static void restoreChevron(QToolButton* button, bool theme_changed) {
        const Qt::ArrowType arrow = button->arrowType();
        if (arrow == Qt::LeftArrow || arrow == Qt::RightArrow) {
            useTabScrollChevron(button, arrow == Qt::LeftArrow);
        } else if (theme_changed && button->property(kTabScrollLeftProperty).isValid()) {
            // The icon alone: restyling here would change the palette again.
            setTabScrollChevronIcon(button, button->property(kTabScrollLeftProperty).toBool());
        }
    }
};

}  // namespace

QString itemSelectionColor() {
    return usingDarkUiTheme() ? QString::fromLatin1(kColorDarkSelection)
                              : blendedOver(kColorPrimary, kSelectionStrongAlpha, kColorBgWhite);
}

QString windows11ThemeStyleSheet() {
    return windows11ThemeStyleSheet(AppThemeMode::Light);
}

QString windows11ThemeStyleSheet(AppThemeMode mode) {
    QString style = themeBaseAndChromeStyles() + themeTabAndButtonStyles() +
                    themeInputAndIndicatorStyles() + themeContainerAndTableStyles() +
                    themeSliderStyles() + themeScrollBarStyles();
    if (mode == AppThemeMode::Dark) {
        style += darkThemeOverrideStyles();
    }
    // After both themes' button rules: an icon-only button on a field's row keeps its icon whole
    // in its field-height square (field_height_policy.h).
    return style + fieldRowIconOnlyButtonStyles() + subtleSelectionCellStyle(mode);
}

void applyWindows11Theme(QApplication& app, AppThemeMode mode) {
    app.setProperty("sakThemeMode",
                    mode == AppThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light"));
    app.setPalette(themePalette(mode));
    app.setStyleSheet(windows11ThemeStyleSheet(mode));
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (widget == nullptr) {
            continue;
        }
        widget->setPalette(app.palette());
        widget->style()->unpolish(widget);
        widget->style()->polish(widget);
        widget->update();
    }
}

AppThemeMode currentThemeMode(const QApplication& app) {
    return app.property("sakThemeMode").toString() == QStringLiteral("dark") ? AppThemeMode::Dark
                                                                             : AppThemeMode::Light;
}

ThemePreference themePreferenceFromSetting(const QString& setting) {
    if (setting == QLatin1String("light")) {
        return ThemePreference::Light;
    }
    if (setting == QLatin1String("dark")) {
        return ThemePreference::Dark;
    }
    return ThemePreference::System;
}

QString themePreferenceSetting(ThemePreference preference) {
    switch (preference) {
    case ThemePreference::Light:
        return QStringLiteral("light");
    case ThemePreference::Dark:
        return QStringLiteral("dark");
    case ThemePreference::System:
        break;
    }
    return QStringLiteral("system");
}

AppThemeMode themeModeFor(ThemePreference preference, Qt::ColorScheme windows_scheme) {
    switch (preference) {
    case ThemePreference::Light:
        return AppThemeMode::Light;
    case ThemePreference::Dark:
        return AppThemeMode::Dark;
    case ThemePreference::System:
        break;
    }
    return windows_scheme == Qt::ColorScheme::Dark ? AppThemeMode::Dark : AppThemeMode::Light;
}

ThemePreference savedThemePreference() {
    return themePreferenceFromSetting(ConfigManager::instance().getThemePreference());
}

void initializeAppTheme(QApplication& app) {
    // The theme makes every push button primary; a dialog's Close, Cancel and No take the
    // secondary tone instead.
    installDialogButtonTones(app);
    // Every icon-and-text button: the icon kUiIconTextGap from its text, the pair centered.
    installButtonLabelLayout(app);
    // Every single-line field one height, and the buttons on its row with it.
    installFieldHeightPolicy(app);
    // Every field's label: dimmed while the field is.
    installFieldLabelPolicy(app);
    // Every table, tree and row list: hover, selection and stripes one band across the viewport.
    installItemViewRows(app);
    // Every dialog: no taller than its screen, its buttons above the taskbar.
    installDialogScreenFit(app);
    // Every tab bar's scroll buttons: the chevron set, never Qt's filled arrows.
    app.installEventFilter(new TabScrollChevrons(&app));
    const ThemePreference preference = savedThemePreference();
    requestFrameScheme(preference);
    showThemeMode(app, themeModeFor(preference, QGuiApplication::styleHints()->colorScheme()));
    QObject::connect(QGuiApplication::styleHints(),
                     &QStyleHints::colorSchemeChanged,
                     &app,
                     [&app](Qt::ColorScheme scheme) {
                         const ThemePreference current = savedThemePreference();
                         if (current == ThemePreference::System) {
                             showThemeMode(app, themeModeFor(current, scheme));
                         }
                     });
}

void setThemePreference(QApplication& app, ThemePreference preference) {
    ConfigManager::instance().setThemePreference(themePreferenceSetting(preference));
    requestFrameScheme(preference);
    showThemeMode(app, themeModeFor(preference, QGuiApplication::styleHints()->colorScheme()));
}

}  // namespace sak::ui
