// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file whole_tabs_tab_bar.h
/// @brief A scrolling tab bar that shows whole tabs only, the first of them against its left arrow.
///
/// With eleven tabs in a 1200 px window the main tab strip scrolls. QTabBar scrolls so that the
/// tab it brings in touches one side, which cuts a tab at the other ("ager" of Partition Manager),
/// and it reckons with arrows narrower than the ones S.A.K. draws, so a tab it calls visible can
/// lie under one. This bar keeps its own place instead: the index of the first tab shown. That tab
/// stands right of the left arrow, as many whole tabs follow as fit, and the open tab is brought
/// in whole whenever it changes. The arrows stand one at each end whatever the style: Windows 11's
/// puts them there, Windows 10's puts both at the right.

#include <QTabBar>
#include <QTabWidget>

#include <utility>

class QTabBarPrivate;
class QToolButton;

namespace sak {

class WholeTabsTabBar final : public QTabBar {
public:
    explicit WholeTabsTabBar(QWidget* parent = nullptr);

    /// The part of the bar between its scroll arrows (all of it while they are hidden).
    [[nodiscard]] std::pair<int, int> roomBetweenArrows() const;

    /// Whether tab @p index shows whole between the arrows. Any other tab is not drawn.
    [[nodiscard]] bool isWhole(int index) const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void tabLayoutChange() override;

private:
    [[nodiscard]] QTabBarPrivate* tabs() const;
    [[nodiscard]] bool scrolls() const;
    /// One arrow at each end of the bar.
    void placeArrows();
    /// The last tab that fits whole when tab @p first is the first one shown.
    [[nodiscard]] int lastWholeFrom(int first) const;
    void scrollForward();
    void scrollBack();
    /// Moves as little as it takes to show tab @p index whole.
    void reveal(int index);
    /// Puts the first tab shown against the left arrow, and sets what the arrows can do.
    void align();
    /// align() once the current event is done: Qt moves the strip after tabLayoutChange returns.
    void alignSoon();

    int m_first{0};
    bool m_align_queued{false};
};

/// A QTabWidget whose bar is a WholeTabsTabBar.
class WholeTabsTabWidget final : public QTabWidget {
public:
    explicit WholeTabsTabWidget(QWidget* parent = nullptr) : QTabWidget(parent) {
        setTabBar(new WholeTabsTabBar(this));
    }
};

}  // namespace sak
