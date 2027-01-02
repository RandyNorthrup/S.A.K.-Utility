// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file screen_fit.cpp
/// @brief No window opens taller than the screen it opens on.

#include "sak/screen_fit.h"

#include "sak/layout_constants.h"

#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QMargins>
#include <QObject>
#include <QRect>
#include <QScreen>
#include <QScrollArea>
#include <QSize>
#include <QWidget>
#include <QWindow>

#include <algorithm>

namespace sak::ui {

namespace {

/// Runs as the dialog's first show event arrives: its window exists, so its frame is known, and is
/// not on the screen yet.
void keepInsideTheScreen(QDialog& dialog) {
    const QWindow* window = dialog.windowHandle();
    if (window == nullptr || window->screen() == nullptr) {
        return;
    }
    const QRect free_area = window->screen()->availableGeometry();
    const QMargins frame = window->frameMargins();
    const int tallest = free_area.height() - frame.top() - frame.bottom();
    if (dialog.height() <= tallest) {
        return;
    }
    dialog.resize(dialog.width(), tallest);
    const QRect outer = dialog.frameGeometry();
    const int top = std::max(free_area.top(),
                             std::min(outer.top(), free_area.bottom() + 1 - outer.height()));
    dialog.move(outer.left(), top);
}

class DialogScreenFit final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show && !event->spontaneous()) {
            auto* dialog = qobject_cast<QDialog*>(watched);
            if (dialog != nullptr && dialog->isWindow()) {
                keepInsideTheScreen(*dialog);
            }
        }
        return false;
    }
};

}  // namespace

int roomForWindowHeight(const QWidget& window) {
    const QWidget* parent = window.parentWidget();
    const QScreen* shown_on = parent != nullptr ? parent->screen() : window.screen();
    return shown_on == nullptr
               ? QWIDGETSIZE_MAX
               : shown_on->availableGeometry().height() - kDialogWindowFrameAllowance;
}

void fitScrollingDialog(QDialog& dialog, const QScrollArea& form, int room) {
    // In the theme's padding: hints read before the style sheet polishes the groups are short.
    dialog.ensurePolished();
    const int wanted = dialog.sizeHint().height() - form.sizeHint().height() +
                       form.widget()->sizeHint().height();
    dialog.resize(dialog.width(), std::min(wanted, room));
}

void installDialogScreenFit(QApplication& app) {
    app.installEventFilter(new DialogScreenFit(&app));
}

}  // namespace sak::ui
