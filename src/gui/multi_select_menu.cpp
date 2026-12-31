// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file multi_select_menu.cpp
/// @brief A menu of check-box toggles that stays open while they are toggled.

#include "sak/multi_select_menu.h"

#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QCoreApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QStyle>

namespace sak {

MultiSelectMenu::MultiSelectMenu(QMenu* menu) : QObject(menu), m_menu(menu) {
    menu->setProperty(kMultiSelectMenuProperty, true);
    // The theme's check-box rule selects on the property, which a style sheet reads when it
    // polishes; a menu already polished is polished again so it picks it up.
    menu->style()->unpolish(menu);
    menu->style()->polish(menu);
    menu->installEventFilter(this);
    // A press on the bound button that closed the menu must not reach the button as well, or
    // its click would open the menu again at once. Cleared on each opening.
    connect(menu, &QMenu::aboutToShow, this, [this] {
        m_menu->setAttribute(Qt::WA_NoMouseReplay, false);
    });
}

MultiSelectMenu* MultiSelectMenu::attach(QMenu* menu) {
    if (menu == nullptr) {
        return nullptr;
    }
    if (MultiSelectMenu* existing = find(menu)) {
        return existing;
    }
    return new MultiSelectMenu(menu);
}

MultiSelectMenu* MultiSelectMenu::find(const QMenu* menu) {
    if (menu == nullptr) {
        return nullptr;
    }
    return menu->findChild<MultiSelectMenu*>(QString(), Qt::FindDirectChildrenOnly);
}

QMenu* MultiSelectMenu::menu() const {
    return m_menu.data();
}

void MultiSelectMenu::bindButton(QAbstractButton* button, const QString& label) {
    if (button == nullptr) {
        return;
    }
    m_button = button;
    m_label = label;
    connect(button, &QAbstractButton::clicked, this, &MultiSelectMenu::toggleMenu);
    refreshButton();
}

bool MultiSelectMenu::isToggle(const QAction* action) {
    if (action == nullptr || !action->isCheckable() || !action->isEnabled() ||
        action->isSeparator() || action->menu() != nullptr) {
        return false;
    }
    const QActionGroup* group = action->actionGroup();
    return group == nullptr || group->exclusionPolicy() == QActionGroup::ExclusionPolicy::None;
}

int MultiSelectMenu::checkedCount() const {
    if (m_menu.isNull()) {
        return 0;
    }
    int checked = 0;
    for (const QAction* action : m_menu->actions()) {
        if (action->isCheckable() && action->isChecked()) {
            ++checked;
        }
    }
    return checked;
}

QString MultiSelectMenu::countedLabel(const QString& label, int checked) {
    if (checked <= 0) {
        return label;
    }
    return QCoreApplication::translate("MultiSelectMenu", "%1 (%2)").arg(label).arg(checked);
}

void MultiSelectMenu::refreshButton() {
    if (m_button.isNull()) {
        return;
    }
    m_button->setText(countedLabel(m_label, checkedCount()));
}

void MultiSelectMenu::toggleMenu() {
    if (m_menu.isNull()) {
        return;
    }
    if (m_menu->isVisible()) {
        m_menu->hide();
        return;
    }
    if (m_button.isNull()) {
        return;
    }
    m_menu->popup(m_button->mapToGlobal(QPoint(0, m_button->height())));
}

bool MultiSelectMenu::pressIsOnButton(const QEvent* event) const {
    if (m_button.isNull() || m_menu.isNull()) {
        return false;
    }
    const auto* mouse = dynamic_cast<const QMouseEvent*>(event);
    if (mouse == nullptr) {
        return false;
    }
    const QPoint global = mouse->globalPosition().toPoint();
    const QRect button_area(m_button->mapToGlobal(QPoint(0, 0)), m_button->size());
    return button_area.contains(global) && !m_menu->geometry().contains(global);
}

QAction* MultiSelectMenu::toggleFor(const QEvent* event) const {
    QAction* action = nullptr;
    if (event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = dynamic_cast<const QMouseEvent*>(event);
        if (mouse != nullptr && mouse->button() == Qt::LeftButton) {
            action = m_menu->actionAt(mouse->position().toPoint());
        }
    } else if (event->type() == QEvent::KeyPress) {
        const auto* key_event = dynamic_cast<const QKeyEvent*>(event);
        const int key = key_event != nullptr ? key_event->key() : Qt::Key_unknown;
        if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space) {
            action = m_menu->activeAction();
        }
    }
    return isToggle(action) ? action : nullptr;
}

bool MultiSelectMenu::eventFilter(QObject* watched, QEvent* event) {
    if (watched != m_menu.data()) {
        return QObject::eventFilter(watched, event);
    }
    switch (event->type()) {
    case QEvent::MouseButtonPress:
        if (pressIsOnButton(event)) {
            m_menu->setAttribute(Qt::WA_NoMouseReplay);
        }
        break;
    case QEvent::MouseButtonRelease:
    case QEvent::KeyPress:
        if (QAction* toggle = toggleFor(event)) {
            // Toggled here, the event never reaches the menu, which would close itself.
            toggle->trigger();
            return true;
        }
        break;
    case QEvent::ActionAdded:
    case QEvent::ActionChanged:
    case QEvent::ActionRemoved:
        refreshButton();
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

}  // namespace sak
