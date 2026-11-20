// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file combo_add_entry.cpp
/// @brief A drop-down's "Add" action as its top entry, above a separator, never the chosen value.

#include "sak/combo_add_entry.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QEvent>
#include <QFont>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QStandardItem>
#include <QStandardItemModel>

#include <utility>

namespace sak::ui {

ComboAddEntry::ComboAddEntry(QComboBox* combo) : QObject(combo), m_combo(combo) {}

ComboAddEntry* ComboAddEntry::install(QComboBox* combo,
                                      const QString& text,
                                      std::function<void()> add) {
    Q_ASSERT(combo != nullptr);
    // An action row is disabled while the list is closed, a flag only the combo's own model's
    // items carry.
    Q_ASSERT(qobject_cast<QStandardItemModel*>(combo->model()) != nullptr);
    auto* entry = new ComboAddEntry(combo);
    entry->m_actions.append(Action{.text = text, .run = std::move(add)});
    entry->m_last_value = QPersistentModelIndex(combo->model()->index(
        combo->currentIndex(), combo->modelColumn(), combo->rootModelIndex()));
    entry->insertActions();

    const QAbstractItemModel* model = combo->model();
    connect(model,
            &QAbstractItemModel::rowsInserted,
            entry,
            [entry](const QModelIndex& /*parent*/, int first, int last) {
                entry->onRowsInserted(first, last);
            });
    connect(model, &QAbstractItemModel::rowsRemoved, entry, [entry] { entry->onRowsRemoved(); });
    connect(model, &QAbstractItemModel::modelReset, entry, [entry] { entry->onRowsRemoved(); });
    connect(combo, &QComboBox::currentIndexChanged, entry, [entry](int /*index*/) {
        entry->onCurrentIndexChanged();
    });
    // view() makes the popup, which filters the view's events itself; a filter installed later is
    // asked first, so Return on an action reaches this one before the popup's (filterKey).
    QAbstractItemView* view = combo->view();
    entry->m_view = view;
    entry->m_viewport = view->viewport();
    // The list's popup window: its action rows are enabled only while it shows.
    entry->m_window = view->window();
    view->installEventFilter(entry);
    entry->m_viewport->installEventFilter(entry);
    entry->m_window->installEventFilter(entry);
    return entry;
}

ComboAddEntry* ComboAddEntry::of(const QComboBox* combo) {
    if (combo == nullptr) {
        return nullptr;
    }
    return combo->findChild<ComboAddEntry*>(QString(), Qt::FindDirectChildrenOnly);
}

void ComboAddEntry::addAction(const QString& text, std::function<void()> run) {
    m_actions.append(Action{.text = text, .run = std::move(run)});
    if (!hasActions()) {
        return;
    }
    const QScopedValueRollback<bool> inserting(m_inserting, true);
    const QSignalBlocker blocker(m_combo);
    insertActionRow(actionCount() - 1);
}

int ComboAddEntry::actionCount() const {
    return static_cast<int>(m_actions.size());
}

int ComboAddEntry::firstValueIndex() const {
    return hasActions() ? actionCount() + 1 : 0;
}

bool ComboAddEntry::isActionRow(int index) const {
    return index >= 0 && m_combo->itemData(index, kComboActionRole).toBool();
}

bool ComboAddEntry::hasActions() const {
    return isActionRow(0);
}

void ComboAddEntry::insertActions() {
    const QScopedValueRollback<bool> inserting(m_inserting, true);
    // Qt selects the first row put into an empty combo, and an action is never the choice; a value
    // moved down under the actions is still the choice it was, so nothing is signalled.
    const QSignalBlocker blocker(m_combo);
    for (int row = 0; row < actionCount(); ++row) {
        insertActionRow(row);
    }
    m_combo->insertSeparator(actionCount());
    m_combo->setItemData(actionCount(), true, kComboActionRole);
    if (isActionRow(m_combo->currentIndex())) {
        m_combo->setCurrentIndex(-1);
    }
}

void ComboAddEntry::insertActionRow(int row) {
    m_combo->insertItem(row, m_actions.at(row).text);
    m_combo->setItemData(row, true, kComboActionRole);
    // Drawn as an action rather than one more value: in the semibold of the app's buttons.
    QFont font = m_combo->font();
    font.setWeight(QFont::DemiBold);
    m_combo->setItemData(row, font, Qt::FontRole);
    if (const auto* model = qobject_cast<QStandardItemModel*>(m_combo->model()); model != nullptr) {
        model->item(row)->setEnabled(m_list_open);
    }
}

void ComboAddEntry::setActionsEnabled(bool enabled) {
    m_list_open = enabled;
    const auto* model = qobject_cast<QStandardItemModel*>(m_combo->model());
    if (model == nullptr || !hasActions()) {
        return;
    }
    for (int row = 0; row < actionCount(); ++row) {
        model->item(row)->setEnabled(enabled);
    }
}

int ComboAddEntry::fallbackIndex() const {
    if (m_last_value.isValid()) {
        return m_last_value.row();
    }
    return m_combo->count() > firstValueIndex() ? firstValueIndex() : -1;
}

void ComboAddEntry::onRowsInserted(int first, int last) {
    if (m_inserting) {
        return;
    }
    // Refilled after clear(): Qt has selected the first value, which moves down under them.
    const bool refilled = !hasActions();
    if (refilled) {
        insertActions();
        return;
    }
    // The first values put under the actions: Qt selects the first item put into an empty combo,
    // and with the actions already there it does not, so it is selected here, and signalled.
    const bool only_values = m_combo->count() - firstValueIndex() == last - first + 1;
    if (only_values && first >= firstValueIndex() && m_combo->currentIndex() < 0 &&
        m_combo->placeholderText().isEmpty()) {
        m_combo->setCurrentIndex(firstValueIndex());
    }
}

void ComboAddEntry::onRowsRemoved() {
    if (m_inserting || hasActions()) {
        return;
    }
    // Put back on the next turn of the event loop rather than at once: a loop that empties the
    // combo row by row would refill it for ever. A refill that adds an item first puts them back
    // then (onRowsInserted).
    QMetaObject::invokeMethod(
        this,
        [this] {
            if (!hasActions()) {
                insertActions();
            }
        },
        Qt::QueuedConnection);
}

void ComboAddEntry::onCurrentIndexChanged() {
    if (m_inserting) {
        return;
    }
    // The combo's index now, not the one signalled: a handler connected before this one may have
    // put a value back already (sak::LocationPicker puts back a typed location, which is no row).
    const int index = m_combo->currentIndex();
    if (!isActionRow(index)) {
        m_last_value = QPersistentModelIndex(
            m_combo->model()->index(index, m_combo->modelColumn(), m_combo->rootModelIndex()));
        return;
    }
    // Set as the choice in code (the user cannot reach it): the value chosen before comes back.
    m_combo->setCurrentIndex(fallbackIndex());
}

/// Never asks the combo for its view: the popup window's last event, Destroy, comes after Qt has
/// freed the view, while the combo still hands it out.
bool ComboAddEntry::eventFilter(QObject* watched, QEvent* event) {
    if (watched == nullptr) {
        return false;
    }
    if (watched == m_viewport) {
        return filterMouse(event);
    }
    if (watched == m_view) {
        return filterKey(event);
    }
    if (watched == m_window) {
        if (event->type() == QEvent::Show) {
            setActionsEnabled(true);
        } else if (event->type() == QEvent::Hide) {
            setActionsEnabled(false);
        }
    }
    return false;
}

/// A click on an action chooses it. A release on an action row is never a selection: released
/// where it was not pressed (the drag that opened the list) it does nothing.
bool ComboAddEntry::filterMouse(QEvent* event) {
    const bool press = event->type() == QEvent::MouseButtonPress;
    if (!press && event->type() != QEvent::MouseButtonRelease) {
        return false;
    }
    const auto* mouse = dynamic_cast<const QMouseEvent*>(event);
    if (mouse == nullptr || m_view == nullptr) {
        return false;
    }
    const int row = m_view->indexAt(mouse->position().toPoint()).row();
    if (!isActionRow(row)) {
        m_pressed_row = -1;
        return false;
    }
    if (press) {
        m_pressed_row = row;
        return false;
    }
    if (row == m_pressed_row && row < actionCount()) {
        choose(row);
    }
    m_pressed_row = -1;
    return true;
}

/// Return or Enter on an action in the open list chooses it. The list's popup takes Return as a
/// shortcut override, before any key press, and makes the highlighted row the choice there (an
/// action then goes straight back to the value, and never runs). So for an action the override is
/// claimed here, ahead of the popup's own filter, and the key press it brings chooses the action.
bool ComboAddEntry::filterKey(QEvent* event) {
    const bool press = event->type() == QEvent::KeyPress;
    if (!press && event->type() != QEvent::ShortcutOverride) {
        return false;
    }
    auto* key_event = dynamic_cast<QKeyEvent*>(event);
    if (key_event == nullptr || m_view == nullptr) {
        return false;
    }
    const int key = key_event->key();
    const int row = m_view->currentIndex().row();
    if ((key != Qt::Key_Return && key != Qt::Key_Enter) || !isActionRow(row) ||
        row >= actionCount()) {
        return false;
    }
    if (press) {
        choose(row);
    } else {
        key_event->accept();
    }
    return true;
}

void ComboAddEntry::choose(int row) {
    m_combo->hidePopup();
    // Run once the click or key press that chose it is done, outside the list's own event: an add
    // flow opens a dialog of its own. The choice stays as it was unless the action makes another.
    const std::function<void()> action = m_actions.at(row).run;
    QMetaObject::invokeMethod(this, action, Qt::QueuedConnection);
}

}  // namespace sak::ui
