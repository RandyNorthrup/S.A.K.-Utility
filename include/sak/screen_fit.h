// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file screen_fit.h
/// @brief No window opens taller than the screen it opens on.
///
/// Common screens leave little height: 1366x768 has about 720 px free above its taskbar, and a
/// 1920x1080 laptop at 150% scaling about 670. A window taller than that opened with its foot,
/// where its buttons and status bar are, below the edge of the screen.

#pragma once

class QApplication;
class QDialog;
class QScrollArea;
class QWidget;

namespace sak::ui {

/// How tall @p window can be inside its frame on the screen it opens on (its parent's, when it has
/// one): the screen's free height less a title bar (kDialogWindowFrameAllowance). For a window not
/// shown yet, whose own frame is not known.
[[nodiscard]] int roomForWindowHeight(const QWidget& window);

/// Sizes @p dialog, before it is shown, whose groups scroll in @p form above its buttons: as tall
/// as the groups and the buttons need, or @p room when that is less, and the groups scroll.
void fitScrollingDialog(QDialog& dialog, const QScrollArea& form, int room);

/// Every dialog, when it is shown: one taller than its screen's free height takes that height (its
/// own minimum is kept) and moves up until its foot is on the screen. Only the height: no dialog
/// is wider than the narrowest screen Windows supports.
void installDialogScreenFit(QApplication& app);

}  // namespace sak::ui
