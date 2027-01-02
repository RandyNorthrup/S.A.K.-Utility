// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file whole_tabs_tab_bar.cpp
/// @brief A scrolling tab bar that shows whole tabs only, the first of them against its left arrow.

#include "sak/whole_tabs_tab_bar.h"

#include <QEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QStyle>
#include <QStyleOption>
#include <QToolButton>

#include <algorithm>

// The strip's scroll offset has no public setter. The build and the package carry the same Qt
// (CMakeLists.txt, QT_NO_PRIVATE_MODULE_WARNING), so the private layout is the one compiled here.
#include <private/qtabbar_p.h>

namespace sak {

WholeTabsTabBar::WholeTabsTabBar(QWidget* parent) : QTabBar(parent) {
    const auto take_over = [this](QToolButton* arrow, void (WholeTabsTabBar::*scroll)()) {
        // Qt's own slot scrolls by its own reckoning; it must not run beside this one.
        disconnect(arrow, &QToolButton::clicked, this, nullptr);
        connect(arrow, &QToolButton::clicked, this, scroll);
        // The main window gives the arrows their size after the first layout.
        arrow->installEventFilter(this);
    };
    take_over(tabs()->leftB, &WholeTabsTabBar::scrollBack);
    take_over(tabs()->rightB, &WholeTabsTabBar::scrollForward);
    connect(this, &QTabBar::currentChanged, this, &WholeTabsTabBar::reveal);
}

QTabBarPrivate* WholeTabsTabBar::tabs() const {
    return static_cast<QTabBarPrivate*>(d_ptr.get());
}

bool WholeTabsTabBar::scrolls() const {
    return !tabs()->leftB->isHidden();
}

std::pair<int, int> WholeTabsTabBar::roomBetweenArrows() const {
    if (!scrolls()) {
        return {0, width()};
    }
    int left = tabs()->leftB->geometry().right() + 1;
    int right = tabs()->rightB->geometry().left();
    // QTabBar paints no tab where its style would have put the arrows.
    QStyleOption option;
    option.initFrom(this);
    for (const auto arrow :
         {QStyle::SE_TabBarScrollLeftButton, QStyle::SE_TabBarScrollRightButton}) {
        const QRect spot = style()->subElementRect(arrow, &option, this);
        if (spot.center().x() < rect().center().x()) {
            left = std::max(left, spot.right() + 1);
        } else {
            right = std::min(right, spot.left());
        }
    }
    return {left, right};
}

void WholeTabsTabBar::placeArrows() {
    QToolButton* back = tabs()->leftB;
    QToolButton* forward = tabs()->rightB;
    // Qt puts a button of another height than its own at the bar's top, above the tabs' middle.
    constexpr int kHalves = 2;
    back->move(0, (height() - back->height()) / kHalves);
    forward->move(width() - forward->width(), (height() - forward->height()) / kHalves);
}

bool WholeTabsTabBar::isWhole(int index) const {
    const auto [left, right] = roomBetweenArrows();
    const QRect tab = tabRect(index);
    return tab.isValid() && tab.left() >= left && tab.right() < right;
}

int WholeTabsTabBar::lastWholeFrom(int first) const {
    const auto [left, right] = roomBetweenArrows();
    const int start = tabRect(first).left();
    int last = first;
    while (last + 1 < count() && tabRect(last + 1).right() - start < right - left) {
        ++last;
    }
    return last;
}

void WholeTabsTabBar::scrollForward() {
    // The next tab that does not show yet, so every press brings one in.
    reveal(std::min(lastWholeFrom(m_first) + 1, count() - 1));
}

void WholeTabsTabBar::scrollBack() {
    reveal(std::max(m_first - 1, 0));
}

void WholeTabsTabBar::reveal(int index) {
    if (index < 0 || index >= count()) {
        return;
    }
    if (scrolls()) {
        placeArrows();
    }
    m_first = std::min(m_first, index);
    while (m_first < index && lastWholeFrom(m_first) < index) {
        ++m_first;
    }
    align();
}

void WholeTabsTabBar::align() {
    if (!scrolls() || count() == 0) {
        m_first = 0;  // Every tab fits; Qt has put the strip back to its start.
        return;
    }
    placeArrows();
    m_first = std::clamp(m_first, 0, count() - 1);
    // A wider window has room for tabs before the first one: no empty end while tabs are hidden.
    while (m_first > 0 && lastWholeFrom(m_first - 1) == count() - 1) {
        --m_first;
    }
    const int move = tabRect(m_first).left() - roomBetweenArrows().first;
    if (move != 0) {
        tabs()->scrollOffset += move;
        tabs()->layoutWidgets();
        update();
    }
    tabs()->leftB->setEnabled(m_first > 0);
    tabs()->rightB->setEnabled(lastWholeFrom(m_first) < count() - 1);
}

void WholeTabsTabBar::alignSoon() {
    if (m_align_queued) {
        return;
    }
    m_align_queued = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_align_queued = false;
            align();
        },
        Qt::QueuedConnection);
}

bool WholeTabsTabBar::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Resize || event->type() == QEvent::Move ||
        event->type() == QEvent::Show) {
        alignSoon();
    }
    return QTabBar::eventFilter(watched, event);
}

void WholeTabsTabBar::paintEvent(QPaintEvent* event) {
    QTabBar::paintEvent(event);
    if (!scrolls() || count() == 0) {
        return;
    }
    // The strip's own background everywhere but under the whole tabs: the tab after them, and what
    // lies under the arrows, whose round corners let it through.
    const int start = tabRect(m_first).left();
    const int end = tabRect(lastWholeFrom(m_first)).right() + 1;
    const QColor strip = palette().color(backgroundRole());
    QPainter painter(this);
    painter.fillRect(QRect(0, 0, start, height()), strip);
    painter.fillRect(QRect(end, 0, width() - end, height()), strip);
}

void WholeTabsTabBar::resizeEvent(QResizeEvent* event) {
    QTabBar::resizeEvent(event);
    reveal(currentIndex());
}

void WholeTabsTabBar::showEvent(QShowEvent* event) {
    QTabBar::showEvent(event);
    reveal(currentIndex());
}

void WholeTabsTabBar::tabLayoutChange() {
    QTabBar::tabLayoutChange();
    alignSoon();
}

}  // namespace sak
