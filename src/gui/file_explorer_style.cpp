// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/file_explorer_style.h"

#include "sak/button_label_layout.h"
#include "sak/file_explorer_style_constants.h"
#include "sak/style_constants.h"

#include <QAbstractButton>
#include <QSize>
#include <QStyle>
#include <QToolButton>
#include <QWidget>

#include <algorithm>

namespace sak::ui {

QString fileExplorerShellStyleSheet() {
    return fileExplorerShellStyleSheetText();
}

// Fixed here, not left to the explorer's style sheet: Qt's style-sheet style adds 3 px to a tool
// button's contents (QStyleSheetStyle, CT_ToolButton) before the 5 px padding and 1 px border, so
// the command bar's flyouts came to 31 px beside the 28 px push buttons, and a QSS min-height
// would size only the content box. A flyout's width is its label with the style's side inset at
// each end (explorerCompactButtonWidthPx): left to Qt's size hint, which counts no chevron for an
// instant-popup menu, a flyout's icon and chevron (button_label_layout.h centres them) ran into
// its edges, and the selection flyout's chevron met the sort icon. A button with only an icon is
// the compact square, and takes the style's icon-only padding so Qt draws its icon whole in the
// middle. Both sizes are worked out for a kUiIconSmall icon, so each button is given that icon
// size: the sidebar footer's push buttons came with a larger one, which the 28 px square clipped.
void sizeExplorerIconOnlyButtons(const QWidget* container) {
    const auto buttons = container->findChildren<QAbstractButton*>(QString(),
                                                                   Qt::FindDirectChildrenOnly);
    for (QAbstractButton* button : buttons) {
        if (button->text().isEmpty()) {
            const bool chevron = buttonLabelKind(button) == ButtonLabelKind::IconAndChevron;
            button->setIconSize(QSize(kUiIconSmall, kUiIconSmall));
            button->setFixedSize(explorerCompactButtonWidthPx(button->iconSize().width(), chevron),
                                 kUiButtonSizeInline);
            if (!chevron) {
                button->setProperty(kExplorerIconOnlyButtonProperty, true);
                // The style sheet matches properties when it polishes, and asking for iconSize()
                // above can already have cached this button's rules: polish again so the
                // selector applies.
                button->style()->unpolish(button);
                button->style()->polish(button);
            }
        }
    }
}

// max(sizeHint, 2P + [icon + kUiIconTextGap] + text + kUiIconChevronGap + kUiMenuChevronSize),
// P = kExplorerChromeButtonInsetXPx; the bracketed icon term only for an icon beside the text, the
// chevron terms only with a menu.
int explorerTextMenuButtonWidthPx(const QToolButton& button) {
    int label = button.fontMetrics().horizontalAdvance(button.text());
    if (!button.icon().isNull() && button.toolButtonStyle() != Qt::ToolButtonTextOnly) {
        label += button.iconSize().width() + kUiIconTextGap;
    }
    if (button.menu() != nullptr) {
        label += kUiIconChevronGap + kUiMenuChevronSize;
    }
    return std::max(button.sizeHint().width(),
                    kExplorerChromeButtonInsetXPx + label + kExplorerChromeButtonInsetXPx);
}

}  // namespace sak::ui
