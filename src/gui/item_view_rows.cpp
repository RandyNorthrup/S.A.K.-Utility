// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file item_view_rows.cpp
/// @brief One full-width row band for hover, selection and alternate rows in every item view.

#include "sak/item_view_rows.h"

#include "sak/style_constants.h"
#include "sak/windows11_theme.h"

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QApplication>
#include <QCalendarWidget>
#include <QColor>
#include <QEvent>
#include <QHeaderView>
#include <QHoverEvent>
#include <QItemSelectionModel>
#include <QList>
#include <QListView>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>
#include <QPointer>
#include <QScrollBar>
#include <QStyle>
#include <QTableView>
#include <QTreeView>

#include <algorithm>
#include <optional>

namespace sak::ui {

namespace {

/// Set on a view once its viewport has the band painter.
constexpr const char* kRowBandsInstalledProperty = "sakRowBandsInstalled";

/// Every second row is an alternate row.
constexpr int kStripeEvery = 2;

/// A spacing gap between list items is at most this many spacings tall (one above, one below).
constexpr int kSpacingGapsPerRow = 2;

/// The subtle selection is this many hover steps from the palette's Base: one step past hover.
constexpr int kSubtleSelectionHoverSteps = 2;

/// The largest value of a color channel.
constexpr int kChannelMax = 255;

/// One visible row: an index in it, its top and height in viewport coordinates, and whether it is
/// an alternate row.
struct RowSpan {
    QModelIndex index;
    int top = 0;
    int height = 0;
    bool alternate = false;
};

bool isAlternate(int row_number) {
    return (row_number % kStripeEvery) != 0;
}

/// An x on the first item of a row. A tree's or list's indexAt needs a point on an item, and the
/// rows start at the viewport's leading edge (after a list's spacing).
int leadingX(const QAbstractItemView* view) {
    const auto* list = qobject_cast<const QListView*>(view);
    const int inset = list != nullptr ? list->spacing() : 0;
    return view->isRightToLeft() ? view->viewport()->width() - 1 - inset : inset;
}

/// The first column a table shows, or -1 when it shows none.
int firstShownColumn(const QTableView* table) {
    const QHeaderView* columns = table->horizontalHeader();
    for (int visual = 0; visual < columns->count(); ++visual) {
        const int logical = columns->logicalIndex(visual);
        if (!columns->isSectionHidden(logical)) {
            return logical;
        }
    }
    return -1;
}

std::optional<RowSpan> tableRowAt(const QTableView* table, int y) {
    const int row = table->rowAt(y);
    const int column = firstShownColumn(table);
    if (row < 0 || column < 0) {
        return std::nullopt;
    }
    return RowSpan{
        .index = table->model()->index(row, column, table->rootIndex()),
        .top = table->rowViewportPosition(row),
        .height = table->rowHeight(row),
    };
}

std::optional<RowSpan> itemRowAt(const QAbstractItemView* view, int y) {
    const QModelIndex index = view->indexAt(QPoint(leadingX(view), y));
    if (!index.isValid()) {
        return std::nullopt;
    }
    const QRect rect = view->visualRect(index);
    return RowSpan{.index = index, .top = rect.top(), .height = rect.height()};
}

/// The row at viewport @p y, whatever x the pointer is at: past the last column too.
std::optional<RowSpan> rowAt(const QAbstractItemView* view, int y) {
    if (view->model() == nullptr) {
        return std::nullopt;
    }
    if (const auto* table = qobject_cast<const QTableView*>(view)) {
        return tableRowAt(table, y);
    }
    return itemRowAt(view, y);
}

/// A table's rows by visual index, as QTableView stripes them.
template <typename Visit>
void visitTableRows(const QTableView* table, const QRect& area, const Visit& visit) {
    const QHeaderView* rows = table->verticalHeader();
    const int column = firstShownColumn(table);
    const int first = rows->visualIndexAt(area.top());
    if (column < 0 || first < 0) {
        return;
    }
    int last = rows->visualIndexAt(area.bottom());
    if (last < 0) {
        last = rows->count() - 1;
    }
    for (int visual = first; visual <= last; ++visual) {
        const int row = rows->logicalIndex(visual);
        if (rows->isSectionHidden(row)) {
            continue;
        }
        visit(RowSpan{
            .index = table->model()->index(row, column, table->rootIndex()),
            .top = rows->sectionViewportPosition(row),
            .height = rows->sectionSize(row),
            .alternate = isAlternate(visual),
        });
    }
}

/// The place in the tree's expanded list of the row at the viewport's top, which QTreeView's
/// stripes count from. Scrolling per item, the scroll bar's value is that place; scrolling per
/// pixel, it is the rows above, all of one height (a tree's rows share the font and icon size).
int treeRowNumber(const QTreeView* tree, const QModelIndex& top_row) {
    const int scrolled = tree->verticalScrollBar()->value();
    if (tree->verticalScrollMode() == QAbstractItemView::ScrollPerItem) {
        return scrolled;
    }
    const QRect rect = tree->visualRect(top_row);
    return rect.height() > 0 ? (scrolled + rect.top()) / rect.height() : 0;
}

/// A tree's rows from the viewport's top, down the expanded rows (indexBelow skips the collapsed).
template <typename Visit>
void visitTreeRows(const QTreeView* tree, const QRect& area, const Visit& visit) {
    QModelIndex index = tree->indexAt(QPoint(leadingX(tree), 0));
    int number = index.isValid() ? treeRowNumber(tree, index) : 0;
    for (; index.isValid(); index = tree->indexBelow(index), ++number) {
        const QRect rect = tree->visualRect(index);
        if (rect.top() > area.bottom()) {
            break;
        }
        if (rect.bottom() >= area.top()) {
            visit(RowSpan{
                .index = index,
                .top = rect.top(),
                .height = rect.height(),
                .alternate = isAlternate(number),
            });
        }
    }
}

/// The first list row in @p area: the row at its top, or below a spacing gap there.
QModelIndex firstListRow(const QListView* list, const QRect& area) {
    const int x = leadingX(list);
    const int gap_end = std::min(area.bottom(),
                                 area.top() + (kSpacingGapsPerRow * list->spacing()));
    for (int y = area.top(); y <= gap_end; ++y) {
        const QModelIndex index = list->indexAt(QPoint(x, y));
        if (index.isValid()) {
            return index;
        }
    }
    return {};
}

/// A list's rows in model order, striped by row number as QListView does.
template <typename Visit>
void visitListRows(const QListView* list, const QRect& area, const Visit& visit) {
    const QModelIndex first = firstListRow(list, area);
    if (!first.isValid()) {
        return;
    }
    const QAbstractItemModel* model = list->model();
    const QModelIndex root = list->rootIndex();
    const int rows = model->rowCount(root);
    for (int row = first.row(); row < rows; ++row) {
        if (list->isRowHidden(row)) {
            continue;
        }
        const QModelIndex index = model->index(row, list->modelColumn(), root);
        const QRect rect = list->visualRect(index);
        if (rect.top() > area.bottom()) {
            break;
        }
        visit(RowSpan{
            .index = index,
            .top = rect.top(),
            .height = rect.height(),
            .alternate = isAlternate(row),
        });
    }
}

template <typename Visit>
void visitRows(const QAbstractItemView* view, const QRect& area, const Visit& visit) {
    if (const auto* table = qobject_cast<const QTableView*>(view)) {
        visitTableRows(table, area, visit);
    } else if (const auto* tree = qobject_cast<const QTreeView*>(view)) {
        visitTreeRows(tree, area, visit);
    } else if (const auto* list = qobject_cast<const QListView*>(view)) {
        visitListRows(list, area, visit);
    }
}

/// A section header row: no flags at all, neither enabled, selectable nor checkable (File
/// Explorer's sidebar titles, sak/section_separator.h). It is a title over rows, not a row, so it
/// takes no band, not even a stripe; its delegate draws it and the separator line above it.
bool isSectionHeaderRow(const QModelIndex& index) {
    const Qt::ItemFlags flags = index.flags();
    return !flags.testFlag(Qt::ItemIsEnabled) && !flags.testFlag(Qt::ItemIsSelectable) &&
           !flags.testFlag(Qt::ItemIsUserCheckable);
}

/// A row with any selected index, in any column.
bool rowIsSelected(const QAbstractItemView* view, const QModelIndex& index) {
    const QItemSelectionModel* selection = view->selectionModel();
    return selection != nullptr && selection->rowIntersectsSelection(index.row(), index.parent());
}

/// Paints one view's bands under its rows and follows the pointer for the hover band.
class RowBandPainter final : public QObject {
public:
    explicit RowBandPainter(QAbstractItemView* view) : QObject(view), m_view(view) {
        // A wheel or a scroll bar moves the rows under a still pointer, and the viewport scrolls
        // by copying pixels, so the band it copied is on the row that left the pointer.
        connect(view->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
            if (m_hover_y.has_value()) {
                m_view->viewport()->update();
            }
        });
        // Made at the view's Polish, after its setModel as a rule: its rows may be in already.
        followModel();
        followSubtleSelection();
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched != m_view->viewport()) {
            return false;
        }
        switch (event->type()) {
        case QEvent::Paint:
            followSelectionModel();
            followModel();
            // The catch-all: a selection mode or property set after the model filled.
            followSubtleSelection();
            if (const auto* paint = dynamic_cast<const QPaintEvent*>(event)) {
                paintBands(paint->rect());
            }
            break;
        case QEvent::HoverEnter:
        case QEvent::HoverMove:
            if (const auto* hover = dynamic_cast<const QHoverEvent*>(event)) {
                hoverAt(hover->position().toPoint().y());
            }
            break;
        case QEvent::HoverLeave:
        case QEvent::Leave:
            hoverAt(std::nullopt);
            break;
        default:
            break;
        }
        return false;
    }

private:
    /// Qt repaints only the cells whose selection changed, so the band past the last column
    /// (and a tree's branch area) would keep the old state; the view's selection model can be
    /// replaced (setModel, setSelectionModel), so it is followed when the view paints.
    void followSelectionModel() {
        QItemSelectionModel* selection = m_view->selectionModel();
        if (selection == m_selection_model) {
            return;
        }
        disconnect(m_selection_connection);
        m_selection_model = selection;
        if (selection != nullptr) {
            m_selection_connection =
                connect(selection, &QItemSelectionModel::selectionChanged, this, [this] {
                    m_view->viewport()->update();
                });
        }
    }

    /// Whether the rows are checkable is read from the model, which the view can swap (setModel)
    /// and which can be reset, filled or have its check states set after the view is shown.
    void followModel() {
        QAbstractItemModel* model = m_view->model();
        if (model == m_model) {
            return;
        }
        for (const QMetaObject::Connection& connection : m_model_connections) {
            disconnect(connection);
        }
        m_model_connections.clear();
        m_model = model;
        if (model == nullptr) {
            return;
        }
        const auto follow = [this] {
            followSubtleSelection();
        };
        m_model_connections << connect(model, &QAbstractItemModel::modelReset, this, follow)
                            << connect(model, &QAbstractItemModel::rowsInserted, this, follow)
                            << connect(model, &QAbstractItemModel::rowsRemoved, this, follow)
                            << connect(model, &QAbstractItemModel::layoutChanged, this, follow)
                            << connect(model, &QAbstractItemModel::dataChanged, this, follow);
    }

    /// Keeps kSubtleSelectionProperty on the view as hasSubtleSelection() says. The theme's rules
    /// for it are attribute selectors, which a style sheet reads when the widget is polished, so
    /// the view is re-polished when it changes.
    void followSubtleSelection() {
        const bool subtle = hasSubtleSelection(m_view);
        if (m_view->property(kSubtleSelectionProperty).toBool() == subtle) {
            return;
        }
        m_view->setProperty(kSubtleSelectionProperty, subtle);
        m_view->style()->unpolish(m_view);
        m_view->style()->polish(m_view);
        m_view->viewport()->update();
    }

    /// A row's band: the viewport's whole width, the row's height.
    [[nodiscard]] QRect bandOf(const RowSpan& row) const {
        return {0, row.top, m_view->viewport()->width(), row.height};
    }

    /// The band of the hoverable row under viewport @p y, or an empty rect.
    [[nodiscard]] QRect hoverBandAt(std::optional<int> y) const {
        if (!y.has_value() || !hasRowBands(m_view)) {
            return {};
        }
        const std::optional<RowSpan> row = rowAt(m_view, *y);
        return row.has_value() && isHoverableRow(row->index) ? bandOf(*row) : QRect();
    }

    void hoverAt(std::optional<int> y) {
        m_hover_y = y;
        const QRect band = hoverBandAt(y);
        if (band != m_hover_band) {
            m_view->viewport()->update(m_hover_band);
            m_view->viewport()->update(band);
            m_hover_band = band;
        }
    }

    void paintBands(const QRect& area) const {
        if (!hasRowBands(m_view) || m_view->model() == nullptr) {
            return;
        }
        const bool stripes = m_view->alternatingRowColors();
        const bool selections = !isCheckBoxView(m_view);
        const QRect hovered = hoverBandAt(m_hover_y);
        const QColor stripe = rowStripeColor();
        const QColor hover = rowHoverColor();
        // Read from the property, so the band and the theme's cell rules are always one state.
        const bool subtle = m_view->property(kSubtleSelectionProperty).toBool();
        const QColor selection = subtle ? rowSubtleSelectionColor() : rowSelectionColor();
        QPainter painter(m_view->viewport());
        visitRows(m_view, area, [&](const RowSpan& row) {
            if (isSectionHeaderRow(row.index)) {
                return;
            }
            const QRect band = bandOf(row);
            // Selection over hover over stripe: one fill per row.
            if (selections && rowIsSelected(m_view, row.index)) {
                painter.fillRect(band, selection);
            } else if (band == hovered) {
                painter.fillRect(band, hover);
            } else if (stripes && row.alternate) {
                painter.fillRect(band, stripe);
            }
        });
    }

    QAbstractItemView* m_view;
    QPointer<QItemSelectionModel> m_selection_model;
    QMetaObject::Connection m_selection_connection;
    QPointer<QAbstractItemModel> m_model;
    QList<QMetaObject::Connection> m_model_connections;
    std::optional<int> m_hover_y;
    QRect m_hover_band;
};

/// Puts a band painter on every table, tree and list view when it is first polished.
class ItemViewRowsInstaller final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Polish) {
            return false;
        }
        auto* view = qobject_cast<QAbstractItemView*>(watched);
        const bool row_view = qobject_cast<QTableView*>(watched) != nullptr ||
                              qobject_cast<QTreeView*>(watched) != nullptr ||
                              qobject_cast<QListView*>(watched) != nullptr;
        if (view == nullptr || !row_view || view->property(kRowBandsInstalledProperty).toBool()) {
            return false;
        }
        view->setProperty(kRowBandsInstalledProperty, true);
        // Hover events reach a viewport only with WA_Hover; the base styles set it on some views
        // (Windows 11 on tables, Vista on trees and lists), not on all.
        view->viewport()->setAttribute(Qt::WA_Hover);
        view->viewport()->installEventFilter(new RowBandPainter(view));
        return false;
    }
};

}  // namespace

bool hasRowBands(const QAbstractItemView* view) {
    if (view == nullptr || view->property(kNoRowBandProperty).toBool()) {
        return false;
    }
    for (const QWidget* ancestor = view->parentWidget(); ancestor != nullptr;
         ancestor = ancestor->parentWidget()) {
        if (qobject_cast<const QCalendarWidget*>(ancestor) != nullptr) {
            return false;
        }
    }
    if (qobject_cast<const QTableView*>(view) != nullptr ||
        qobject_cast<const QTreeView*>(view) != nullptr) {
        return true;
    }
    const auto* list = qobject_cast<const QListView*>(view);
    return list != nullptr && list->viewMode() == QListView::ListMode &&
           list->flow() == QListView::TopToBottom && !list->isWrapping();
}

bool isCheckBoxView(const QAbstractItemView* view) {
    return view != nullptr && (view->selectionMode() == QAbstractItemView::NoSelection ||
                               view->property(kCheckBoxSelectionProperty).toBool());
}

bool hasCheckableRows(const QAbstractItemView* view) {
    const QAbstractItemModel* model = view != nullptr ? view->model() : nullptr;
    if (model == nullptr) {
        return false;
    }
    const auto* list = qobject_cast<const QListView*>(view);
    const int column = list != nullptr ? list->modelColumn() : 0;
    const QModelIndex root = view->rootIndex();
    const int rows = model->rowCount(root);
    for (int row = 0; row < rows; ++row) {
        const QModelIndex index = model->index(row, column, root);
        // A section or group header heads the rows; the first row under it tells.
        if (!isHoverableRow(index)) {
            continue;
        }
        return index.flags().testFlag(Qt::ItemIsUserCheckable) &&
               index.data(Qt::CheckStateRole).isValid();
    }
    return false;
}

bool hasSubtleSelection(const QAbstractItemView* view) {
    return hasRowBands(view) && !isCheckBoxView(view) &&
           !view->property(kCheckBoxesFollowSelectionProperty).toBool() && hasCheckableRows(view);
}

bool isHoverableRow(const QModelIndex& row) {
    const Qt::ItemFlags flags = row.flags();
    return flags.testFlag(Qt::ItemIsEnabled) &&
           (flags.testFlag(Qt::ItemIsSelectable) || flags.testFlag(Qt::ItemIsUserCheckable));
}

QColor rowHoverColor() {
    return QColor::fromString(
        QString::fromLatin1(usingDarkUiTheme() ? kColorDarkBgHover : kColorBgPageHover));
}

QColor rowStripeColor() {
    return QApplication::palette().color(QPalette::AlternateBase);
}

QColor rowSelectionColor() {
    return QColor::fromString(itemSelectionColor());
}

QColor rowSubtleSelectionColor() {
    return subtleSelectionColor(rowHoverColor(), QApplication::palette().color(QPalette::Base));
}

QColor subtleSelectionColor(const QColor& hover, const QColor& base) {
    const auto stepped = [](int over, int under) {
        return std::clamp(under + (kSubtleSelectionHoverSteps * (over - under)), 0, kChannelMax);
    };
    return {stepped(hover.red(), base.red()),
            stepped(hover.green(), base.green()),
            stepped(hover.blue(), base.blue())};
}

void installItemViewRows(QApplication& app) {
    app.installEventFilter(new ItemViewRowsInstaller(&app));
}

}  // namespace sak::ui
