// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file whole_tabs_tab_bar.h
/// @brief A scrolling tab bar that shows whole tabs only, never a piece of one beside its arrows.
///
/// With eleven tabs in a 1280 px window the main tab strip scrolls, and QTabBar draws the tab it
/// would scroll to cut at the arrow: "ager" of Partition Manager, a pale end of a tab's pill. Such
/// a tab is left out here, the strip's background in its place, and the arrows say there is more.

#include <QPainter>
#include <QPaintEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>

#include <algorithm>
#include <utility>

namespace sak {

class WholeTabsTabBar final : public QTabBar {
public:
    explicit WholeTabsTabBar(QWidget* parent = nullptr) : QTabBar(parent) {}

    /// The part of the bar between its scroll arrows (all of it while they are hidden).
    [[nodiscard]] std::pair<int, int> roomBetweenArrows() const {
        int left = 0;
        int right = width();
        for (const auto* button : findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
            if (!button->isVisible()) {
                continue;
            }
            const QRect area = button->geometry();
            if (area.center().x() < rect().center().x()) {
                left = std::max(left, area.right() + 1);
            } else {
                right = std::min(right, area.left());
            }
        }
        return {left, right};
    }

    /// Whether tab @p index shows only in part between the arrows: such a tab is not drawn.
    [[nodiscard]] bool isCut(int index) const {
        const auto [left, right] = roomBetweenArrows();
        const QRect tab = tabRect(index);
        const bool shows = tab.right() >= left && tab.left() < right;
        return shows && (tab.left() < left || tab.right() >= right);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QTabBar::paintEvent(event);
        const auto [left, right] = roomBetweenArrows();
        QPainter painter(this);
        for (int index = 0; index < count(); ++index) {
            if (!isCut(index)) {
                continue;
            }
            // The tab's piece between the arrows goes back to the strip's own background; the
            // arrows draw over the rest of it.
            const QRect piece = tabRect(index).intersected(QRect(left, 0, right - left, height()));
            painter.fillRect(piece, palette().color(backgroundRole()));
        }
    }
};

/// A QTabWidget whose bar is a WholeTabsTabBar.
class WholeTabsTabWidget final : public QTabWidget {
public:
    explicit WholeTabsTabWidget(QWidget* parent = nullptr) : QTabWidget(parent) {
        setTabBar(new WholeTabsTabBar(this));
    }
};

}  // namespace sak
