// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file checkable_header_view.cpp
/// @brief A header whose first section is the list's tri-state "Select all" check box.

#include "sak/checkable_header_view.h"

#include "sak/style_constants.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionHeader>
#include <QStyleOptionViewItem>
#include <QTableView>
#include <QTreeView>

namespace sak {

namespace {

/// The style state that draws @p state as the theme's one check box: on, off or partial.
QStyle::State indicatorState(Qt::CheckState state) {
    switch (state) {
    case Qt::Checked:
        return QStyle::State_On;
    case Qt::Unchecked:
        return QStyle::State_Off;
    case Qt::PartiallyChecked:
        break;
    }
    return QStyle::State_NoChange;
}

/// Half a box, to centre it on a line.
constexpr int kCentringDivisor = 2;
/// The theme's item padding (QAbstractItemView::item { padding: 6px }): where a row's box starts.
constexpr int kItemPaddingPx = sak::ui::kCssPaddingMediumPx;
/// The gap between the header's box and its label, as a check box's text sits from its box.
constexpr int kIndicatorLabelGapPx = sak::ui::kSpacingMedium;

}  // namespace

CheckableHeaderView::CheckableHeaderView(QAbstractItemView* view)
    : QHeaderView(Qt::Horizontal, view), m_view(view) {
    setSectionsClickable(true);
    setFocusPolicy(Qt::TabFocus);
    setAccessibleName(tr("Select all"));
    setToolTip(tr("Select all: checks every row the list shows, or unchecks them all"));
}

CheckableHeaderView* CheckableHeaderView::install(QAbstractItemView* view) {
    auto* header = new CheckableHeaderView(view);
    if (auto* tree = qobject_cast<QTreeView*>(view)) {
        tree->setHeader(header);
    } else if (auto* table = qobject_cast<QTableView*>(view)) {
        table->setHorizontalHeader(header);
    }
    return header;
}

void CheckableHeaderView::setModel(QAbstractItemModel* new_model) {
    QHeaderView::setModel(new_model);
    watchModel();
    refresh();
}

void CheckableHeaderView::watchModel() {
    const QAbstractItemModel* source = model();
    if (source == nullptr) {
        return;
    }
    connect(source,
            &QAbstractItemModel::dataChanged,
            this,
            &CheckableHeaderView::refresh,
            Qt::UniqueConnection);
    connect(source,
            &QAbstractItemModel::rowsInserted,
            this,
            &CheckableHeaderView::refresh,
            Qt::UniqueConnection);
    connect(source,
            &QAbstractItemModel::rowsRemoved,
            this,
            &CheckableHeaderView::refresh,
            Qt::UniqueConnection);
    connect(source,
            &QAbstractItemModel::modelReset,
            this,
            &CheckableHeaderView::refresh,
            Qt::UniqueConnection);
    connect(source,
            &QAbstractItemModel::layoutChanged,
            this,
            &CheckableHeaderView::refresh,
            Qt::UniqueConnection);
}

bool CheckableHeaderView::rowShown(int row, const QModelIndex& parent) const {
    if (const auto* tree = qobject_cast<const QTreeView*>(m_view)) {
        return !tree->isRowHidden(row, parent);
    }
    if (const auto* table = qobject_cast<const QTableView*>(m_view)) {
        return !table->isRowHidden(row);
    }
    return true;
}

void CheckableHeaderView::countLeaves(const QModelIndex& parent, int* checked, int* total) const {
    const QAbstractItemModel* source = model();
    for (int row = 0; row < source->rowCount(parent); ++row) {
        if (!rowShown(row, parent)) {
            continue;
        }
        const QModelIndex index = source->index(row, 0, parent);
        if (source->hasChildren(index)) {
            countLeaves(index, checked, total);
        } else if (source->flags(index).testFlag(Qt::ItemIsUserCheckable)) {
            ++*total;
            *checked += index.data(Qt::CheckStateRole).toInt() == Qt::Checked ? 1 : 0;
        }
    }
}

void CheckableHeaderView::refresh() {
    if (m_setting || model() == nullptr) {
        return;
    }
    int checked = 0;
    int total = 0;
    countLeaves(QModelIndex(), &checked, &total);
    Qt::CheckState next = Qt::PartiallyChecked;
    if (total == 0 || checked == 0) {
        next = Qt::Unchecked;
    } else if (checked == total) {
        next = Qt::Checked;
    }
    if (next != m_state) {
        m_state = next;
        viewport()->update();
    }
}

void CheckableHeaderView::setLeaves(const QModelIndex& parent, Qt::CheckState state) {
    QAbstractItemModel* source = model();
    for (int row = 0; row < source->rowCount(parent); ++row) {
        if (!rowShown(row, parent)) {
            continue;
        }
        const QModelIndex index = source->index(row, 0, parent);
        if (source->hasChildren(index)) {
            setLeaves(index, state);
        } else if (source->flags(index).testFlag(Qt::ItemIsUserCheckable)) {
            source->setData(index, state, Qt::CheckStateRole);
        }
    }
}

void CheckableHeaderView::toggleAll() {
    if (model() == nullptr) {
        return;
    }
    const Qt::CheckState target = m_state == Qt::Checked ? Qt::Unchecked : Qt::Checked;
    m_setting = true;
    setLeaves(QModelIndex(), target);
    m_setting = false;
    refresh();
}

QRect CheckableHeaderView::indicatorRect(const QRect& section) const {
    // Over the rows' boxes: a tree's top-level rows start after its branch column.
    int inset = kItemPaddingPx;
    if (const auto* tree = qobject_cast<const QTreeView*>(m_view);
        tree != nullptr && tree->rootIsDecorated()) {
        inset += tree->indentation();
    }
    const int side = sak::ui::kUiIconSmall;
    return {section.left() + inset, section.center().y() - (side / kCentringDivisor), side, side};
}

void CheckableHeaderView::paintSection(QPainter* painter,
                                       const QRect& rect,
                                       int logical_index) const {
    if (logical_index != 0) {
        QHeaderView::paintSection(painter, rect, logical_index);
        return;
    }
    QStyleOptionHeader section;
    initStyleOptionForIndex(&section, logical_index);
    section.rect = rect;
    style()->drawControl(QStyle::CE_HeaderSection, &section, painter, this);

    const QRect box = indicatorRect(rect);
    QStyleOptionHeader label = section;
    label.rect = rect.adjusted(box.right() + 1 + kIndicatorLabelGapPx - rect.left(), 0, 0, 0);
    label.textAlignment = Qt::AlignLeft | Qt::AlignVCenter;
    style()->drawControl(QStyle::CE_HeaderLabel, &label, painter, this);

    // The theme's one check box (QAbstractItemView::indicator), as the rows draw theirs.
    QStyleOptionViewItem indicator;
    indicator.initFrom(this);
    indicator.rect = box;
    indicator.state |= indicatorState(m_state);
    style()->drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &indicator, painter, this);
}

void CheckableHeaderView::mousePressEvent(QMouseEvent* event) {
    // A press on the section's right divider still resizes it (every column is the user's to size).
    const int x = event->position().toPoint().x();
    const int divider = sectionViewportPosition(0) + sectionSize(0);
    const int grip = style()->pixelMetric(QStyle::PM_HeaderGripMargin, nullptr, this);
    const bool on_divider = x >= divider - grip;
    if (logicalIndexAt(event->position().toPoint()) == 0 && !on_divider &&
        event->button() == Qt::LeftButton) {
        toggleAll();
        event->accept();
        return;
    }
    QHeaderView::mousePressEvent(event);
}

void CheckableHeaderView::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space) {
        toggleAll();
        event->accept();
        return;
    }
    QHeaderView::keyPressEvent(event);
}

}  // namespace sak
