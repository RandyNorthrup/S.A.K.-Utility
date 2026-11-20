// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file path_view_policy.h
/// @brief Views that show paths, URLs, registry keys or command lines show them whole.

#pragma once

#include <QAbstractItemView>
#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QHeaderView>
#include <QHelpEvent>
#include <QKeySequence>
#include <QList>
#include <QListView>
#include <QObject>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTableView>
#include <QToolTip>
#include <QTreeView>

#include <algorithm>

namespace sak {

/// @brief Shows a path cell's whole text as its tooltip.
class PathCellToolTips final : public QObject {
public:
    PathCellToolTips(QAbstractItemView* view, QList<int> columns)
        : QObject(view), m_view(view), m_columns(std::move(columns)) {}

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::ToolTip || watched != m_view->viewport()) {
            return false;
        }
        const auto* help = dynamic_cast<const QHelpEvent*>(event);
        if (help == nullptr) {
            return false;
        }
        const QModelIndex index = m_view->indexAt(help->pos());
        if (!index.isValid() || !m_columns.contains(index.column())) {
            return false;
        }
        QToolTip::showText(help->globalPos(), index.data().toString(), m_view->viewport());
        return true;
    }

private:
    QAbstractItemView* m_view;
    QList<int> m_columns;
};

/// @brief The whole text of @p columns in the selected rows of @p view, one row per line.
inline QString selectedPathText(const QAbstractItemView& view, const QList<int>& columns) {
    QStringList lines;
    QModelIndexList rows = view.selectionModel() != nullptr
                               ? view.selectionModel()->selectedRows(columns.value(0))
                               : QModelIndexList{};
    if (rows.isEmpty() && view.currentIndex().isValid()) {
        rows.append(view.currentIndex().siblingAtColumn(columns.value(0)));
    }
    std::ranges::sort(rows,
                      [](const QModelIndex& a, const QModelIndex& b) { return a.row() < b.row(); });
    for (const QModelIndex& row : rows) {
        QStringList cells;
        for (const int column : columns) {
            cells << row.siblingAtColumn(column).data().toString();
        }
        lines << cells.join(QLatin1Char('\t'));
    }
    return lines.join(QLatin1Char('\n'));
}

/// @brief One policy for a view whose @p columns hold paths, URLs, registry keys or command lines
///        (UI_STANDARD.md, "Tables and lists"): one line per row (word wrap off, which broke a
///        path after "C:" and elided the rest, so every path read "C:..."; owner, 2026-11-19),
///        shortened in the middle so the drive and the file name both stay, the whole text in the
///        tooltip, Ctrl+C copying the whole text of the selected rows, and header labels aligned
///        as the cells under them.
inline void showWholePaths(QAbstractItemView* view, const QList<int>& columns) {
    if (view == nullptr || columns.isEmpty()) {
        return;
    }
    view->setTextElideMode(Qt::ElideMiddle);
    if (auto* table = qobject_cast<QTableView*>(view)) {
        table->setWordWrap(false);
        table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    } else if (auto* tree = qobject_cast<QTreeView*>(view)) {
        tree->setWordWrap(false);
        tree->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    } else if (auto* list = qobject_cast<QListView*>(view)) {
        list->setWordWrap(false);
    }
    view->viewport()->installEventFilter(new PathCellToolTips(view, columns));
    auto* copy = new QShortcut(QKeySequence::Copy, view);
    copy->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(copy, &QShortcut::activated, view, [view, columns] {
        const QString text = selectedPathText(*view, columns);
        if (!text.isEmpty()) {
            QApplication::clipboard()->setText(text);
        }
    });
}

/// The object name PathItemDelegate carries: it has no Q_OBJECT (a header-only class AUTOMOC does
/// not see), so qobject_cast cannot find it; isPathItemDelegate can.
inline constexpr auto kPathItemDelegateObjectName = "sakPathItemDelegate";

/// @brief Draws a column's paths on one line, shortened in the middle so the drive and the file
///        name both stay, whatever the view's own word wrap and elide mode: for a view whose other
///        columns keep their own eliding and whose Ctrl+C is its own command, where showWholePaths
///        would take both (File Explorer: Ctrl+C copies the files, and names elide at their end).
class PathItemDelegate final : public QStyledItemDelegate {
public:
    explicit PathItemDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {
        setObjectName(QString::fromLatin1(kPathItemDelegateObjectName));
    }

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override {
        QStyledItemDelegate::initStyleOption(option, index);
        option->textElideMode = Qt::ElideMiddle;
        option->features.setFlag(QStyleOptionViewItem::WrapText, false);
    }
};

/// @brief Whether @p delegate draws its column's paths whole (PathItemDelegate).
inline bool isPathItemDelegate(const QAbstractItemDelegate* delegate) {
    return delegate != nullptr &&
           delegate->objectName() == QLatin1String(kPathItemDelegateObjectName);
}

/// @brief showWholePaths for only @p columns of @p view, through PathItemDelegate: one line each,
///        shortened in the middle. It leaves the view's Ctrl+C, its other columns and its tooltips
///        as they are, so the model gives the whole path as the cells' tooltip (Qt::ToolTipRole)
///        and the view keeps any path copy on a command of its own.
inline void showWholePathsInColumns(QAbstractItemView* view, const QList<int>& columns) {
    if (view == nullptr) {
        return;
    }
    auto* delegate = new PathItemDelegate(view);
    for (const int column : columns) {
        view->setItemDelegateForColumn(column, delegate);
    }
}

}  // namespace sak
