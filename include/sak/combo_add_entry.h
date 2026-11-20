// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file combo_add_entry.h
/// @brief A drop-down's "Add" action as its top entry, above a separator, never the chosen value.

#pragma once

#include <QObject>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QString>
#include <QVector>

#include <functional>

class QAbstractItemView;
class QComboBox;
class QEvent;
class QWidget;

namespace sak::ui {

/// Item data role that marks a combo row as one of ComboAddEntry's: an action or its separator.
/// Far above Qt::UserRole, so it never meets a panel's own item data.
inline constexpr int kComboActionRole = Qt::UserRole + 0x0A11;

/// The owner's rule (2026-11-19, UI standard section 10): a drop-down's "Add" action is the
/// drop-down's top entry, "+ Add <thing>...", drawn as an action with a separator under it, and is
/// never left as the chosen value. No "Add" button beside or under the drop-down. Other one-off
/// actions on the list ("Scan Disks...") follow it, above the separator (addAction).
///
/// - Rows 0 to actionCount() - 1 are the actions, row actionCount() the separator, and the values
///   start at firstValueIndex(). Code that maps the combo's index to a list of its own subtracts
///   firstValueIndex(), or keeps each value in its item's data.
/// - Choosing an action (a click on it, or Return on it in the open list) closes the list and
///   leaves the choice as it was; the action then runs, once the click is done. It may add an item
///   and select it.
/// - An action is never the current item. While the list is closed its rows are disabled, so the
///   arrow keys, the wheel and typing pass over them; set as current in code, the value chosen
///   before comes back (a panel's own signal blocker hides that from this too: select
///   firstValueIndex(), not 0). A handler of currentIndexChanged connected before the install may
///   put a choice back itself: this reads the combo's index after it, not the one signalled.
/// - It survives a refill. After clear() the actions and separator come back at the top as soon
///   as an item is added, or on the next turn of the event loop when none is. Refill with clear()
///   and addItem()/addItems(); insert values at firstValueIndex() or later, never above it.
///
/// The combo keeps the QStandardItemModel and the view it was installed with.
class ComboAddEntry final : public QObject {
    Q_OBJECT

public:
    /// Puts @p text ("+ Add Raw/Image...") at the top of @p combo with a separator under it;
    /// choosing it calls @p add. The entry is owned by the combo.
    static ComboAddEntry* install(QComboBox* combo, const QString& text, std::function<void()> add);

    /// The entry installed on @p combo, or null.
    [[nodiscard]] static ComboAddEntry* of(const QComboBox* combo);

    /// A further one-off action, after the others and above the separator.
    void addAction(const QString& text, std::function<void()> run);

    [[nodiscard]] int actionCount() const;

    /// The first value's row: just under the separator.
    [[nodiscard]] int firstValueIndex() const;

    /// Whether @p index is an action or the separator under them.
    [[nodiscard]] bool isActionRow(int index) const;

    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct Action {
        QString text;
        std::function<void()> run;
    };

    explicit ComboAddEntry(QComboBox* combo);

    [[nodiscard]] bool hasActions() const;
    void insertActions();
    void insertActionRow(int row);
    void setActionsEnabled(bool enabled);
    [[nodiscard]] int fallbackIndex() const;
    void onRowsInserted(int first, int last);
    void onRowsRemoved();
    void onCurrentIndexChanged();
    [[nodiscard]] bool filterMouse(QEvent* event);
    [[nodiscard]] bool filterKey(QEvent* event);
    void choose(int row);

    QComboBox* m_combo;
    /// What the entry filters: the list's view, its viewport and the popup window, as installed.
    /// Kept rather than asked of the combo: while the combo is destroyed, Qt frees the view and
    /// then still sends the popup window its Destroy event, and the combo would hand back the
    /// freed view.
    QPointer<QAbstractItemView> m_view;
    QPointer<QWidget> m_viewport;
    QPointer<QWidget> m_window;
    QVector<Action> m_actions;
    QPersistentModelIndex m_last_value;
    int m_pressed_row = -1;
    bool m_list_open = false;
    bool m_inserting = false;
};

}  // namespace sak::ui
