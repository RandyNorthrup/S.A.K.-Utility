// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file checkable_header_view.h
/// @brief A header whose first section is the list's tri-state "Select all" check box.

#pragma once

#include <QHeaderView>

class QAbstractItemModel;
class QAbstractItemView;
class QKeyEvent;
class QModelIndex;
class QMouseEvent;
class QPainter;

namespace sak {

/// @brief The one Select All / Select None control for a pick-a-set list (UI_STANDARD.md, "Tables
///        and lists"; owner, 2026-11-19): a tri-state check box in the check-box column's header,
///        aligned with the rows' boxes, empty when no row is checked, checked when all are, partial
///        between. A click (or Space while the header has focus) checks every row the list shows,
///        or unchecks them all when all were checked. It reads and sets Qt::CheckStateRole of
///        column 0 through the model, so it serves a QTreeWidget, a QTreeView and a QTableView
///        alike, follows the rows live, and acts only on rows the view shows (a filter narrows it).
///        In a tree it counts and sets the rows without children; a group row with
///        Qt::ItemIsAutoTristate follows its children.
class CheckableHeaderView final : public QHeaderView {
    Q_OBJECT

public:
    explicit CheckableHeaderView(QAbstractItemView* view);

    /// Installs a new header on @p view (a QTreeView or a QTableView) and returns it.
    static CheckableHeaderView* install(QAbstractItemView* view);

    [[nodiscard]] Qt::CheckState boxState() const noexcept { return m_state; }

    /// Checks every shown row, or unchecks them all when all were checked.
    void toggleAll();

    void setModel(QAbstractItemModel* new_model) override;

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logical_index) const override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void watchModel();
    void refresh();
    void setLeaves(const QModelIndex& parent, Qt::CheckState state);
    void countLeaves(const QModelIndex& parent, int* checked, int* total) const;
    [[nodiscard]] bool rowShown(int row, const QModelIndex& parent) const;
    [[nodiscard]] QRect indicatorRect(const QRect& section) const;

    QAbstractItemView* m_view;
    Qt::CheckState m_state{Qt::Unchecked};
    bool m_setting{false};
};

}  // namespace sak
