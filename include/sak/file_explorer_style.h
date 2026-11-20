// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file file_explorer_style.h
/// @brief Files-community-inspired style sheet for the File Explorer shell.

#pragma once

#include <QString>

class QToolButton;
class QWidget;

namespace sak::ui {

/// Returns the explorer-scoped style sheet (subtle toolbar buttons, breadcrumb
/// address row, top tab strip, sectioned sidebar, borderless item views, and
/// bottom status row). Colors resolve through palette() references, so one
/// sheet serves both the light and dark application themes.
[[nodiscard]] QString fileExplorerShellStyleSheet();

/// Sizes every direct child button of @p container that has no text as the UI standard's compact
/// button, kUiButtonSizeInline tall: one with only an icon is the compact square and takes the
/// chrome style's icon-only padding (kExplorerIconOnlyButtonProperty), so its icon is drawn whole
/// in the middle; a flyout (an icon and a menu chevron) is explorerCompactButtonWidthPx wide. The
/// command bar and the sidebar footer share it. Call it after the buttons have their icons, text
/// and menus.
void sizeExplorerIconOnlyButtons(const QWidget* container);

/// A text command button's width: at least its size hint, and room for its label as the button
/// label layout draws it inside the chrome inset at each end. Qt's size hint counts no chevron for
/// an instant-popup menu. With P = kExplorerChromeButtonInsetXPx:
///   max(sizeHint, 2P + [icon + kUiIconTextGap] + text + kUiIconChevronGap + kUiMenuChevronSize)
/// where the icon and its gap count only when the button shows an icon beside its text, and the
/// chevron and its gap only when it has a menu. explorerCompactButtonWidthPx is the same rule for
/// a button with no text.
[[nodiscard]] int explorerTextMenuButtonWidthPx(const QToolButton& button);

}  // namespace sak::ui
