// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/follow_scroll_controller.h"

#include <QEvent>
#include <QKeyEvent>
#include <QScrollBar>
#include <QSet>
#include <QTimer>

#include <algorithm>

namespace sak {

FollowScrollController::FollowScrollController(QAbstractScrollArea* scroll_area, QObject* parent)
    : QObject(parent), m_scroll_area(scroll_area) {
    if (!m_scroll_area) {
        return;
    }
    if (m_scroll_area->viewport() != nullptr) {
        m_scroll_area->viewport()->installEventFilter(this);
    }
    if (auto* bar = m_scroll_area->verticalScrollBar()) {
        bar->installEventFilter(this);
        connect(bar, &QScrollBar::valueChanged, this, [this](int) { onScrollValueChanged(); });
        connect(bar, &QScrollBar::rangeChanged, this, [this](int, int) { onScrollRangeChanged(); });
    }
}

void FollowScrollController::setJumpToNewestButton(QPushButton* button) {
    m_jumpToNewestButton = button;
    updateJumpToNewestButton();
}

void FollowScrollController::setAutoScroll(bool enabled) {
    m_auto_scroll = enabled;
    updateJumpToNewestButton();
}

bool FollowScrollController::isScrolledToBottom() const {
    if (!m_scroll_area || (m_scroll_area->verticalScrollBar() == nullptr)) {
        return true;
    }
    const auto* bar = m_scroll_area->verticalScrollBar();
    constexpr int kBottomTolerancePx = 4;
    return bar->maximum() - bar->value() <= kBottomTolerancePx;
}

bool FollowScrollController::shouldFollowNewestForAppend() const {
    return m_auto_scroll || isScrolledToBottom();
}

int FollowScrollController::scrollValue() const {
    if (!m_scroll_area || (m_scroll_area->verticalScrollBar() == nullptr)) {
        return 0;
    }
    return m_scroll_area->verticalScrollBar()->value();
}

void FollowScrollController::scrollToBottomLater(bool force) {
    if (!canDeferredScroll(force)) {
        updateJumpToNewestButton();
        return;
    }

    const QPointer<FollowScrollController> self = this;
    QTimer::singleShot(0, this, [self, force] {
        if (self) {
            self->finishFirstDeferredScroll(force);
        }
    });
}

void FollowScrollController::restoreScrollPositionLater(int value) {
    const QPointer<FollowScrollController> self = this;
    QTimer::singleShot(0, this, [self, value] {
        if (!self || !self->m_scroll_area || !self->m_scroll_area->verticalScrollBar()) {
            return;
        }
        const auto* bar = self->m_scroll_area->verticalScrollBar();
        self->setScrollValue(std::clamp(value, bar->minimum(), bar->maximum()));
        self->updateJumpToNewestButton();
    });
}

void FollowScrollController::jumpToNewest() {
    setAutoScroll(true);
    scrollToBottomLater(true);
}

void FollowScrollController::updateJumpToNewestButton() {
    if (!m_jumpToNewestButton) {
        return;
    }
    m_jumpToNewestButton->setVisible(!m_auto_scroll && !isScrolledToBottom());
}

bool FollowScrollController::eventFilter(QObject* watched, QEvent* event) {
    bool scrollbar_event = false;
    if ((event == nullptr) || !ownsScrollEvent(watched, &scrollbar_event)) {
        return QObject::eventFilter(watched, event);
    }

    switch (event->type()) {
    case QEvent::Wheel:
        markUserScroll();
        break;
    case QEvent::MouseButtonPress:
        handleMouseButtonEvent(event->type(), scrollbar_event);
        break;
    case QEvent::MouseButtonRelease:
        handleMouseButtonEvent(event->type(), scrollbar_event);
        break;
    case QEvent::KeyPress:
        handleKeyPress(event);
        break;
    default:
        break;
    }

    return QObject::eventFilter(watched, event);
}

bool FollowScrollController::canDeferredScroll(bool force) const {
    return m_scroll_area && (m_scroll_area->verticalScrollBar() != nullptr) &&
           (force || m_auto_scroll);
}

void FollowScrollController::finishFirstDeferredScroll(bool force) {
    if (!canDeferredScroll(force)) {
        updateJumpToNewestButton();
        return;
    }

    setScrollValue(m_scroll_area->verticalScrollBar()->maximum());
    const QPointer<FollowScrollController> self = this;
    QTimer::singleShot(0, this, [self, force] {
        if (self) {
            self->finishSecondDeferredScroll(force);
        }
    });
}

void FollowScrollController::finishSecondDeferredScroll(bool force) {
    if (!canDeferredScroll(force)) {
        updateJumpToNewestButton();
        return;
    }

    setScrollValue(m_scroll_area->verticalScrollBar()->maximum());
    setAutoScroll(true);
}

bool FollowScrollController::ownsScrollEvent(const QObject* watched, bool* scrollbar_event) const {
    if (!m_scroll_area || (watched == nullptr)) {
        return false;
    }
    const bool viewport = watched == m_scroll_area->viewport();
    const bool scrollbar = watched == m_scroll_area->verticalScrollBar();
    if (scrollbar_event != nullptr) {
        *scrollbar_event = scrollbar;
    }
    return viewport || scrollbar;
}

void FollowScrollController::handleMouseButtonEvent(QEvent::Type type, bool scrollbar_event) {
    if (!scrollbar_event) {
        return;
    }
    if (type == QEvent::MouseButtonPress) {
        m_user_scroll_active = true;
        return;
    }
    m_user_scroll_active = false;
    QTimer::singleShot(0, this, [this] { setAutoScroll(isScrolledToBottom()); });
}

void FollowScrollController::handleKeyPress(QEvent* event) {
    const auto* key_event = static_cast<QKeyEvent*>(event);
    static const QSet<int> kScrollKeys = {
        Qt::Key_Up,
        Qt::Key_Down,
        Qt::Key_PageUp,
        Qt::Key_PageDown,
        Qt::Key_Home,
        Qt::Key_End,
        Qt::Key_Space,
    };
    if (kScrollKeys.contains(key_event->key())) {
        markUserScroll();
    }
}

void FollowScrollController::markUserScroll() {
    m_user_scroll_active = true;
    QTimer::singleShot(0, this, [this] {
        m_user_scroll_active = false;
        setAutoScroll(isScrolledToBottom());
    });
}

void FollowScrollController::onScrollValueChanged() {
    if (m_programmatic_scroll) {
        updateJumpToNewestButton();
        return;
    }
    if (isScrolledToBottom()) {
        setAutoScroll(true);
        return;
    }
    if (m_user_scroll_active) {
        setAutoScroll(false);
        return;
    }
    updateJumpToNewestButton();
}

void FollowScrollController::onScrollRangeChanged() {
    if (m_auto_scroll) {
        scrollToBottomLater();
    } else {
        updateJumpToNewestButton();
    }
}

void FollowScrollController::setScrollValue(int value) {
    if (!m_scroll_area || (m_scroll_area->verticalScrollBar() == nullptr)) {
        return;
    }
    m_programmatic_scroll = true;
    m_scroll_area->verticalScrollBar()->setValue(value);
    m_programmatic_scroll = false;
}

}  // namespace sak
