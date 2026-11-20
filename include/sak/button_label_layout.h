// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file button_label_layout.h
/// @brief One layout for every button label that pairs an icon with text or with a menu chevron.

#pragma once

#include <QRect>
#include <QSize>

#include <cstdint>

class QApplication;
class QAbstractButton;
class QImage;

namespace sak::ui {

/// Dynamic property: a button whose label is meant to start at its left edge (a link row, a
/// menu-style entry) sets it to true, and Qt lays its label out as before.
inline constexpr const char* kLeftAlignedLabelProperty = "sakLeftAlignedLabel";

/// Dynamic property: a menu button that shows no chevron at all (the breadcrumb's overflow "...")
/// sets it to true.
inline constexpr const char* kNoMenuChevronProperty = "sakNoMenuChevron";

/// Dynamic property: a push button that opens a menu from its own click handler (no setMenu, so Qt
/// cannot tell) sets it to true, and takes the menu chevron as a menu button does.
inline constexpr const char* kOpensMenuProperty = "sakOpensMenu";

/// What the layout does with a button.
enum class ButtonLabelKind : std::uint8_t {
    Untouched,       ///< Icon only, text only, left-aligned, or a class with its own painting
    IconAndText,     ///< Icon and text beside it, centred together, kUiIconTextGap apart; with a
                     ///< menu, the chevron at the end, vertically centred
    TextAndChevron,  ///< A text menu button: the text centred, the chevron at the end
    IconAndChevron,  ///< A menu button with no text: its icon and chevron centred together
    ChevronOnly,     ///< A menu button with neither icon nor text: the chevron centred
};

/// Which kind of label @p button gets drawn now (it follows the icon, text and menu as they
/// change).
[[nodiscard]] ButtonLabelKind buttonLabelKind(const QAbstractButton* button);

/// Where a label is laid out: the group is centred on @p area's centre, and may reach past it into
/// the padding, up to fit_width in all (Qt's size hints reserve only a 4 px gap, so a button at its
/// size hint gives the wider gap from its padding).
struct LabelArea {
    QRect area;
    int fit_width = 0;
    bool right_to_left = false;
};

/// Where the label's parts go: the icon's box and the ink of the text (or the chevron's box),
/// centred together as one group. @p text_ink is the text's tight bounding box relative to its
/// origin, as QFontMetrics::tightBoundingRect gives it. The gap shrinks, never below Qt's own 4 px,
/// only when even fit_width is too narrow for the whole group.
struct LabelPlacement {
    QRect icon;
    QRect second;  ///< The text's ink, or the chevron's box
    int text_origin_x = 0;
};
[[nodiscard]] LabelPlacement placeLabel(const LabelArea& where,
                                        const QSize& icon_size,
                                        const QRect& text_ink,
                                        int gap);

/// Whether @p drawing is a neutral one-colour glyph, which a button draws in its text colour: every
/// pixel at least half opaque is the same colour (fainter pixels are its anti-aliased edge), and
/// that colour is neutral -- a grey, black or white, the slate text tones included (its channels at
/// most 48 apart). The app's glyphs are: the explorer's outlines, the black button-*.svg strokes,
/// the white on-tone chevrons, buttonIcon's white silhouettes. A single saturated colour is not
/// (Partition Manager's cyan undo and redo, a red or green status mark): the colour means
/// something, and the icon keeps it. Nor is a drawing of two colours or more (an app or brand icon,
/// an icons8 colour illustration, a photo), which keeps its own colours.
[[nodiscard]] bool isMonochromeGlyph(const QImage& drawing);

/// Installs the layout for every QPushButton and QToolButton in the application.
///
/// Qt's own label leaves the icon about 2 px from the text and the pair 2 px left of centre: it
/// reserves a 4 px gap when it centres the pair and then draws the text at half of it
/// (QCommonStyle CE_PushButtonLabel, Qt 6.12). A tool button's icon and text are not centred at
/// all, and an icon-only menu button draws its chevron in the bottom-right corner. Under the
/// application style sheet those labels are drawn by QStyleSheetStyle's statically bound parent
/// style, so no QProxyStyle under the application style is ever asked; the layout therefore
/// paints such a button itself: the style draws the frame, background, focus and states with an
/// empty label, then the layout draws the icon, and the style draws the text where the layout puts
/// it, so colours, fonts and mnemonics still come from the style sheet.
///
/// Every menu chevron is the layout's too (owner, 2026-11-19: one chevron style, outlined): the
/// combo box's outlined kIconSelectorChevronDown, tinted the button's text colour, where Qt drew
/// the base style's arrow (a filled triangle or a font glyph, depending on the style).
///
/// And every neutral one-colour glyph icon (isMonochromeGlyph) on a push or tool button is drawn in
/// the button's text colour for its state, as the chevron is: white on a toned button, the theme's
/// text on a plain one, the disabled text colour while disabled, so it reads as its text does
/// (owner, 2026-11-20: a dim icon). An icon-only or left-aligned button keeps Qt's placement; the
/// style draws it with the glyph in place of its icon. A multi-colour icon, or one in a single
/// saturated colour, keeps its colours.
void installButtonLabelLayout(QApplication& app);

}  // namespace sak::ui
