// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file file_explorer_style_constants.h
/// @brief Files-community-inspired QSS builders for the File Explorer shell.
///
/// The explorer style sheet is assembled from QSS template strings. Those
/// templates are raw style literals, so -- like color_constants.h,
/// style_constants.h and report_style_constants.h -- they live in a dedicated
/// style-constants header rather than scattered through GUI .cpp files, and this
/// header is on the check_gui_stylesheet_literals allowlist. Every color resolves
/// through palette() references or the shared color tokens, so one sheet serves
/// both the light and dark application themes.

#pragma once

#include "sak/color_constants.h"
#include "sak/style_constants.h"
#include "sak/windows11_theme.h"

#include <QString>

namespace sak::ui {

// The explorer tab row (Files TabBar.xaml): one strip of the tab-actions button, the tabs and the
// new-tab button, all a tab's height, the same gap apart as two tabs.
constexpr int kExplorerTabBorderPx = 1;
constexpr int kExplorerTabPaddingStartPx = 12;
constexpr int kExplorerTabPaddingVerticalPx = 5;
/// The space after each tab (its margin-right), and so between any two items of the row.
constexpr int kExplorerTabGapPx = 2;
/// The close box, the explorer's fluent close glyph at its 16 px design size.
constexpr int kExplorerTabCloseBoxPx = kUiIconSmall;
/// close.svg's strokes end this far inside its 16 px box (4.5 - 0.65 of the stroke's half width).
constexpr int kExplorerTabCloseGlyphInsetPx = 4;
/// The close button's margin after its box: puts the X's ink as far from the tab's right edge as
/// the tab's text or icon is from its left edge (border and start padding).
constexpr int kExplorerTabCloseMarginEndPx = kExplorerTabBorderPx + kExplorerTabPaddingStartPx -
                                             kExplorerTabCloseGlyphInsetPx + kExplorerTabGapPx;
/// The tab-actions button holds its icon and its menu chevron side by side (button_label_layout.h),
/// with a small space at each end.
constexpr int kExplorerTabActionsWidthPx = kSpacingSmall + kUiIconSmall + kUiIconChevronGap +
                                           kUiMenuChevronSize + kSpacingSmall;

// The chrome buttons (omnibar, command bar, tab row, sidebar footer; chromeButtonStyles): a
// transparent border inside which the label keeps this padding. 5 + 1 above and below a 16 px icon
// is the compact button's 28 px.
constexpr int kExplorerChromeButtonBorderPx = 1;
constexpr int kExplorerChromeButtonPaddingYPx = 5;
constexpr int kExplorerChromeButtonPaddingXPx = 9;
/// From a chrome button's left or right edge to its label: the border and the side padding.
constexpr int kExplorerChromeButtonInsetXPx = kExplorerChromeButtonBorderPx +
                                              kExplorerChromeButtonPaddingXPx;

/// Dynamic property: a command-bar or sidebar-footer button with only an icon (no text, no menu
/// chevron) is set to true (sizeExplorerIconOnlyButtons), and chromeButtonStyles() gives it
/// kExplorerIconOnlyButtonPaddingPx in place of the side inset, which would leave a 28 px button
/// 8 px of room for its 16 px icon.
inline constexpr const char* kExplorerIconOnlyButtonProperty = "sakExplorerIconOnly";
/// Both sides of a box (left and right, or top and bottom): a border or padding counted twice.
constexpr int kExplorerBothSides = 2;
/// An icon-only command-bar button's padding on every side: its kUiIconSmall icon centered in the
/// compact kUiButtonSizeInline square, inside the border.
constexpr int kExplorerIconOnlyButtonPaddingPx =
    (kUiButtonSizeInline - (kExplorerBothSides * kExplorerChromeButtonBorderPx) - kUiIconSmall) /
    kExplorerBothSides;
static_assert((kUiButtonSizeInline - (kExplorerBothSides * kExplorerChromeButtonBorderPx) -
               kUiIconSmall) %
                      kExplorerBothSides ==
                  0,
              "an icon-only command button's icon sits the same distance from every edge");
/// The address row's icon-only buttons (the omnibar's, beside the path and search fields) are the
/// kUiFieldHeight square, as an icon-only button on a field's row is (UI standard), and carry
/// kExplorerIconOnlyButtonProperty too: this padding on every side centers their kUiIconSmall icon
/// in that square, inside the border.
constexpr int kExplorerFieldRowIconOnlyButtonPaddingPx =
    (kUiFieldHeight - (kExplorerBothSides * kExplorerChromeButtonBorderPx) - kUiIconSmall) /
    kExplorerBothSides;
static_assert((kUiFieldHeight - (kExplorerBothSides * kExplorerChromeButtonBorderPx) -
               kUiIconSmall) %
                      kExplorerBothSides ==
                  0,
              "an address-row icon button's icon sits the same distance from every edge");

/// The width of a command-bar button with no text. One with only an icon is the compact
/// kUiButtonSizeInline square. A flyout is its icon, the gap and the menu chevron
/// button_label_layout.h draws after it, with the side inset at each end: Qt's size hint counts no
/// chevron for an instant-popup menu. A button with text is sized by the same rule with its text
/// in the label: explorerTextMenuButtonWidthPx (file_explorer_style.h).
constexpr int explorerCompactButtonWidthPx(int icon_width, bool menu_chevron) {
    if (!menu_chevron) {
        return kUiButtonSizeInline;
    }
    const int label = icon_width + kUiIconChevronGap + kUiMenuChevronSize;
    return kExplorerChromeButtonInsetXPx + label + kExplorerChromeButtonInsetXPx;
}

// The sidebar's rows (section_separator.h draws them): every place one height, whatever its icon
// or label -- one 10 pt line inside the sidebar ::item rule's 4 px padding and 1 px margin above
// and below (sidebarStyles()).
constexpr int kExplorerSidebarItemLinePx = 18;
constexpr int kExplorerSidebarItemPaddingYPx = 4;
constexpr int kExplorerSidebarItemMarginYPx = 1;
constexpr int kExplorerSidebarItemHeightPx =
    kExplorerSidebarItemLinePx +
    (kExplorerBothSides * (kExplorerSidebarItemPaddingYPx + kExplorerSidebarItemMarginYPx));
/// A section title starts at the items' rounded hover edge (the ::item rule's 4 px side margin),
/// left of their icons, so it reads as the heading over them.
constexpr int kExplorerSidebarHeaderIndentPx = 4;

/// The narrowest the details view's Path column is when shown. Name takes the room the other
/// columns leave (FileExplorerDetailsView::fitNameColumn) and Path stretches into what is left:
/// counted at its own width it was left the header's minimum section, every path a lone "...".
constexpr int kExplorerPathColumnMinWidthPx = 240;

namespace style_detail {

// The explorer's tints are the app's accent (kColorPrimary) at these strengths. A selected file,
// a selected place in the sidebar and a selected row anywhere else in the app are one shade: the
// accent at 0.22, as the theme's item views paint it.
constexpr double kExplorerHoverAlpha = 0.10;
constexpr double kExplorerPressedAlpha = 0.16;
constexpr double kExplorerCheckedAlpha = 0.14;
constexpr double kExplorerSelectionAlpha = 0.22;
constexpr double kExplorerSelectionHoverAlpha = 0.07;
constexpr int kExplorerControlRadiusPx = 6;
constexpr int kExplorerTabRadiusPx = 7;
constexpr double kExplorerTabRowButtonRestAlpha = 0.05;

inline QString chromeButtonStyles() {
    const QString scope = QStringLiteral(
        "#fileExplorerOmnibar QPushButton, #fileExplorerCommandBar QPushButton, "
        "#fileExplorerCommandBar QToolButton, #fileExplorerTabRow QPushButton, "
        "#fileExplorerSidebarFooter QPushButton");
    // Each state goes on every selector of the list. Written once after the whole list, a state
    // bound to the last selector only and the other four took all four rules at once: every
    // button looked checked, and New and View drew in the disabled color. An icon-only command or
    // footer button (kExplorerIconOnlyButtonProperty) has its own padding, and an address-row one
    // the padding of its larger square: the property selector outranks the scope's rule, and the
    // state rules set only colors, so hover and press still tint it.
    return QStringLiteral(
               "%1 { background: transparent; border: %11px solid transparent; "
               "border-radius: %2px; padding: %12px %13px; color: palette(window-text); "
               "font-weight: 400; }"
               "%3 { background: %4; }"
               "%5 { background: %6; }"
               "%7 { background: %8; }"
               "%9 { background: transparent; color: %10; }"
               "#fileExplorerCommandBar QPushButton[%14=\"true\"], "
               "#fileExplorerCommandBar QToolButton[%14=\"true\"], "
               "#fileExplorerSidebarFooter QPushButton[%14=\"true\"] { padding: %15px; }"
               "#fileExplorerOmnibar QPushButton[%14=\"true\"] { padding: %16px; }"
               "#fileExplorerCommandBar QToolButton::menu-indicator { "
               "subcontrol-position: right center; subcontrol-origin: padding; "
               "left: -2px; }")
        .arg(scope)
        .arg(kExplorerControlRadiusPx)
        .arg(selectorsInState(scope, ":hover"),
             colorWithAlpha(kColorPrimary, kExplorerHoverAlpha),
             selectorsInState(scope, ":pressed"),
             colorWithAlpha(kColorPrimary, kExplorerPressedAlpha),
             selectorsInState(scope, ":checked"),
             colorWithAlpha(kColorPrimary, kExplorerCheckedAlpha),
             selectorsInState(scope, ":disabled"))
        .arg(cssColor(kColorTextDisabled))
        .arg(kExplorerChromeButtonBorderPx)
        .arg(kExplorerChromeButtonPaddingYPx)
        .arg(kExplorerChromeButtonPaddingXPx)
        .arg(QLatin1String(kExplorerIconOnlyButtonProperty))
        .arg(kExplorerIconOnlyButtonPaddingPx)
        .arg(kExplorerFieldRowIconOnlyButtonPaddingPx);
}

inline QString addressInputStyles() {
    return QStringLiteral(
               "#fileExplorerOmnibar QLineEdit { background: palette(base); "
               "border: 1px solid palette(mid); border-radius: %1px; "
               "padding: 4px 10px; color: palette(text); "
               "selection-background-color: %2; }"
               "#fileExplorerOmnibar QLineEdit:focus { border-color: %3; }"
               "#fileExplorerBreadcrumb { background: palette(base); "
               "border: 1px solid palette(mid); border-radius: %1px; }"
               "#fileExplorerBreadcrumb QPushButton { background: transparent; "
               "border: none; border-radius: 4px; padding: 2px 7px; "
               "color: palette(text); }"
               "#fileExplorerBreadcrumb QPushButton:hover { background: %4; }"
               "#fileExplorerBreadcrumb QPushButton[breadcrumbCurrent=\"true\"] { "
               "font-weight: 600; color: palette(window-text); }"
               "#fileExplorerBreadcrumbOverflow::menu-indicator { image: none; }"
               "#fileExplorerBreadcrumbChevron { padding: 0 1px; }")
        .arg(kExplorerControlRadiusPx)
        .arg(colorWithAlpha(kColorPrimary, kExplorerSelectionAlpha),
             QString::fromLatin1(kColorPrimary),
             colorWithAlpha(kColorPrimary, kExplorerHoverAlpha));
}

/// The tabs and their close buttons. A tab has no end padding: Qt puts the close button against
/// the tab's end and the text 4 px before it, so the button's own end margin
/// (kExplorerTabCloseMarginEndPx) is what sets the X's distance from the tab's edge. The X is the
/// palette-tinted close icon (FileExplorerIconRegistry), not a fixed-color image: the mid-gray
/// close.svg the style sheet drew was 2.2:1 on a dark tab. The button label layout draws such an
/// icon in the button's text color, so the button has the tab's: with none of its own it was the
/// theme's white, lost on a light tab.
inline QString tabStyles() {
    return QStringLiteral(
               "QTabBar#fileExplorerTabBar { background: transparent; }"
               "QTabBar#fileExplorerTabBar::tab { background: transparent; "
               "border: %3px solid transparent; border-top-left-radius: %1px; "
               "border-top-right-radius: %1px; padding: %4px 0px %4px %5px; margin-right: %6px; "
               "color: palette(text); }"
               "QTabBar#fileExplorerTabBar::tab:selected { background: palette(base); "
               "border-color: palette(mid); border-bottom-color: palette(base); "
               "color: palette(window-text); }"
               "QTabBar#fileExplorerTabBar::tab:hover:!selected { background: %2; }"
               "QToolButton#fileExplorerTabCloseButton { background: transparent; border: none; "
               "color: palette(window-text); "
               "border-radius: 4px; padding: 0px; margin: 0px %7px 0px 0px; }"
               "QToolButton#fileExplorerTabCloseButton:hover { background: %2; }"
               "QToolButton#fileExplorerTabCloseButton:pressed { background: %8; }")
        .arg(kExplorerTabRadiusPx)
        .arg(colorWithAlpha(kColorPrimary, kExplorerHoverAlpha))
        .arg(kExplorerTabBorderPx)
        .arg(kExplorerTabPaddingVerticalPx)
        .arg(kExplorerTabPaddingStartPx)
        .arg(kExplorerTabGapPx)
        .arg(kExplorerTabCloseMarginEndPx)
        .arg(colorWithAlpha(kColorPrimary, kExplorerPressedAlpha));
}

/// The tab-actions and new-tab buttons: a tab's corner radius and a faint fill and outline at
/// rest, so they read as buttons of the strip, and the tabs' own hover and pressed fills.
inline QString tabRowButtonStyles() {
    const QString buttons = QStringLiteral(
        "#fileExplorerTabRow QPushButton#fileExplorerNewTabButton, "
        "#fileExplorerTabRow QToolButton#fileExplorerTabActionsButton");
    return QStringLiteral(
               "%1 { background: %2; border: %3px solid palette(mid); border-radius: %4px; "
               "padding: 0px; color: palette(window-text); }"
               "%5 { background: %6; }"
               "%7 { background: %8; }")
        .arg(buttons,
             colorWithAlpha(kColorPrimary, kExplorerTabRowButtonRestAlpha),
             QString::number(kExplorerTabBorderPx),
             QString::number(kExplorerTabRadiusPx),
             selectorsInState(buttons, ":hover"),
             colorWithAlpha(kColorPrimary, kExplorerHoverAlpha),
             selectorsInState(buttons, ":pressed"),
             colorWithAlpha(kColorPrimary, kExplorerPressedAlpha));
}

inline QString tabStripStyles() {
    return tabStyles() + tabRowButtonStyles() +
           QStringLiteral(
               // Files InfoPane.xaml segmented pill: 4px-radius bordered
               // container, transparent radio buttons with 16px side padding;
               // the checked state gets a filled card and an accent selection
               // pill (approximated as a bottom border in QSS).
               "#fileExplorerInfoPanePill { background: transparent; "
               "border: 1px solid palette(mid); border-radius: 4px; }"
               "#fileExplorerInfoPanePill QPushButton { background: transparent; "
               "border: 1px solid transparent; border-radius: 4px; "
               "padding: 0 16px; color: palette(text); }"
               "#fileExplorerInfoPanePill QPushButton:checked { "
               "background: palette(base); border-color: palette(mid); "
               "border-bottom: 2px solid %3; color: palette(window-text); }"
               "#fileExplorerInfoPanePill QPushButton:hover:!checked { "
               "background: %2; }"
               "#fileExplorerInfoPaneDetailsScroll { border: none; "
               "border-top: 1px solid palette(mid); }"
               "#fileExplorerInfoPane QLabel[infoPaneSectionHeader=\"true\"] { "
               "font-weight: 600; color: palette(dark); padding: 4px 0 0 0; }"
               "#fileExplorerInfoPane QPlainTextEdit { border: none; padding: 0; "
               "background: palette(base); }"
               // The Details sections: text on the scroller's background, no box, focused or not.
               "#fileExplorerInfoPane QTextEdit[infoPaneDetailsText=\"true\"] { border: none; "
               "background: transparent; padding: 0; }")
               .arg(colorWithAlpha(kColorPrimary, kExplorerHoverAlpha),
                    QString::fromLatin1(kColorPrimary));
}

inline QString sidebarStyles() {
    return QStringLiteral(
               "QListWidget#fileExplorerTargetList { background: transparent; "
               "border: none; padding: 4px 2px; }"
               "QListWidget#fileExplorerTargetList::item { border-radius: %1px; "
               "padding: 4px 8px; margin: 1px 4px; color: palette(text); }"
               // Hover is the row band (sak/item_view_rows.h), the list's whole width.
               "QListWidget#fileExplorerTargetList::item:selected { background: %2; "
               "color: palette(window-text); }"
               "QListWidget#fileExplorerTargetList::item:disabled { "
               "color: palette(dark); }")
        .arg(kExplorerControlRadiusPx)
        // The sidebar selects in the theme's color too (review 3, DN8: #1a3054 against #243247).
        .arg(itemSelectionColor());
}

inline QString itemViewStyles() {
    return QStringLiteral(
               // The selected item is the theme's selection color and the only selection paint:
               // a translucent accent over the theme's own made the file list's selection darker
               // than every other view's (review 3, S7/DN8: #b2cffb and #214278 against #d4e4fd
               // and #243247).
               "#fileExplorerRoot QTableView, #fileExplorerRoot QListView { "
               "background: palette(base); "
               "border: none; selection-background-color: transparent; }"
               "#fileExplorerRoot QTableView { gridline-color: transparent; }"
               "#fileExplorerRoot QTableView::item, #fileExplorerRoot QListView::item { "
               "padding: 3px 6px; border: none; }"
               // A row view's hover is the row band (sak/item_view_rows.h), across the viewport;
               // the Grid view's items are tiles, with no rows, and light by themselves.
               "#fileExplorerRoot QListView#fileExplorerGridView::item:hover { background: %1; }"
               "#fileExplorerRoot QTableView::item:selected, "
               "#fileExplorerRoot QListView::item:selected { background: %2; "
               "color: palette(window-text); }")
        // The header row is the theme's one QHeaderView rule set (UI standard 13): no
        // explorer variant, so its corners, padding and colors match every other table.
        .arg(colorWithAlpha(kColorPrimary, kExplorerSelectionHoverAlpha), itemSelectionColor());
}

inline QString statusAndSplitterStyles() {
    return QStringLiteral(
               "#fileExplorerStateLabel { "
               "color: palette(dark); font-size: %1pt; padding: 2px 8px; "
               "background: transparent; }"
               "#fileExplorerRoot QSplitter::handle { background: transparent; }"
               // The separators only: a QLabel is a QFrame too, and the View menu's "Item size",
               // the button's child, was drawn in the border color (review 5, Z11).
               "#fileExplorerCommandBar QFrame#fileExplorerCommandSeparator { "
               "color: palette(mid); max-height: 16px; margin: 0 4px; }")
        .arg(kFontSizeNote);
}

}  // namespace style_detail

/// The explorer-scoped style sheet, assembled from the section builders above.
inline QString fileExplorerShellStyleSheetText() {
    return style_detail::chromeButtonStyles() + style_detail::addressInputStyles() +
           style_detail::tabStripStyles() + style_detail::sidebarStyles() +
           style_detail::itemViewStyles() + style_detail::statusAndSplitterStyles();
}

/// The omnibar's command-palette popup: opaque in both themes (the theme draws a plain frame
/// transparent, and in light the listing showed through the results, 1.09:1; review 5, Z12), with
/// a list that draws no frame or padding of its own, so the popup is as tall as its rows.
inline QString omnibarSuggestionPopupStyleSheet() {
    return QStringLiteral(
        "QFrame#fileExplorerOmnibarSuggestionFrame { background: palette(base); "
        "border: 1px solid palette(mid); } "
        "QListWidget#fileExplorerOmnibarSuggestions { border: none; padding: 0px; "
        "background: palette(base); }");
}

/// The status center's flyout: an opaque surface with one line around it; its card list shows it.
/// Each card, and the speed graph in it, has the same line: Qt's own is near-black on Windows 10.
inline QString statusCenterFlyoutStyleSheet() {
    return QStringLiteral(
        "QFrame#fileExplorerStatusCenterFlyout { background: palette(base); "
        "border: 1px solid palette(mid); } "
        "QFrame#fileExplorerStatusCard, QFrame#fileExplorerStatusCardGraphFrame { "
        "border: 1px solid palette(mid); } "
        "QScrollArea#fileExplorerStatusCardScroll, "
        "QScrollArea#fileExplorerStatusCardScroll > QWidget > QWidget { "
        "background: transparent; }");
}

/// The accent-bordered frame drawn around the active pane in dual-pane mode.
inline QString activePaneBorderStyleSheet() {
    return QStringLiteral("FileExplorerPane { border: 1px solid %1; }")
        .arg(QString::fromLatin1(kColorPrimary));
}

}  // namespace sak::ui
