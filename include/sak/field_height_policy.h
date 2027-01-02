// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file field_height_policy.h
/// @brief One height for every single-line field in the application.

#pragma once

#include <QString>

class QAbstractButton;
class QAbstractSpinBox;
class QApplication;
class QWidget;

namespace sak::ui {

/// An action link (docs/UI_STANDARD.md, "Action links"): a flat, frameless, left-aligned text
/// command in a list, such as Partition Manager's sidebar actions. It is not a button: it keeps its
/// compact kUiActionLinkHeight, and the 32 px text-button height does not apply to it.
inline constexpr const char* kActionLinkProperty = "sakActionLink";
inline constexpr int kUiActionLinkHeight = 22;

/// Marks @p button as an action link (kActionLinkProperty), before it is first shown.
void markActionLink(QAbstractButton* button);

/// True for a widget marked as an action link.
[[nodiscard]] bool isActionLink(const QWidget* widget);

/// True for a widget the policy sizes: a line edit, a combo box (editable or not), or a spin, date
/// or time box that is a field of its own. Not a line edit inside a combo or spin box (its parent
/// sizes it), not an item view's cell editor (the row sizes it), not the calendar popup's year box,
/// and not a field whose code gave it a height of its own before it was first shown.
[[nodiscard]] bool isStandardField(const QWidget* widget);

/// True for a push or tool button in the same row (a horizontal box layout) as a standard field,
/// such as a Browse or Refresh button beside a path: it takes the field's height, so the two share
/// one top, bottom and center line. Not a button whose code gave it a height of its own.
[[nodiscard]] bool isFieldRowButton(const QWidget* widget);

/// True for a push or tool button that draws text (owner, 2026-11-19: every text button is 32 px,
/// the field height, whether or not a field shares its row): a push button with text, or a tool
/// button with text beside its icon, text alone, or text because it has no icon. Not an icon-only
/// button, not a tile with its text under the icon, not a command link, not a button inside an item
/// view, the calendar popup, a tool bar or a tab bar (those size their own), not an action link
/// (isActionLink), and not a button whose code gave it a height of its own (an action card's 48
/// px).
[[nodiscard]] bool isStandardTextButton(const QWidget* widget);

/// Dynamic property the policy sets to true on a field-row icon-only button
/// (isFieldRowIconOnlyButton); fieldRowIconOnlyButtonStyles() matches it.
inline constexpr const char* kFieldRowIconOnlyButtonProperty = "sakFieldRowIconOnly";

/// True for a field-row button that shows only an icon: a push button with an icon and no text, or
/// a tool button with an icon whose text is empty or not shown (Qt::ToolButtonIconOnly). The UI
/// standard makes such a button the field height square, not only the field height: Wi-Fi
/// Manager's previous, next and show-password buttons were 49 x 32. The policy gives it a
/// kUiIconSmall icon and kFieldRowIconOnlyButtonProperty too. A menu button with an icon and no
/// text is not one: it is a flyout, its icon and chevron side by side.
[[nodiscard]] bool isFieldRowIconOnlyButton(const QWidget* widget);

/// The theme's rule for a field-row icon-only button: padding that leaves exactly its kUiIconSmall
/// icon's box in the middle of the kUiFieldHeight square, inside the theme's button border. The
/// theme's own button padding left a 32 px square 2 px across, and Qt shrinks a tool button's icon
/// to its contents box.
[[nodiscard]] QString fieldRowIconOnlyButtonStyles();

/// Starts a number, date or time box's text where a line edit's starts (kUiFieldTextInsetPx). Qt
/// lays the text of a spin box whose style sheet places the arrows from the box's very edge and
/// leaves the padding out (QStyleSheetStyle, SC_SpinBoxEditField), so the value touched the border
/// on Windows 10 and sat half as far in as a line edit's on Windows 11. A date box with a calendar
/// is laid out as a combo box, padding and all, and is left alone.
void alignSpinBoxText(QAbstractSpinBox* box);

/// Installs the policy: each standard field, field-row button and standard text button is
/// kUiFieldHeight tall (a field-row icon-only button the kUiFieldHeight square), set when it is
/// first polished. A style sheet's min-height sizes only the content box, so padding a panel
/// overrides (the File Explorer path box had 4 px, the theme 6) changed the field's height; a fixed
/// widget height does not depend on padding, border or font.
void installFieldHeightPolicy(QApplication& app);

}  // namespace sak::ui
