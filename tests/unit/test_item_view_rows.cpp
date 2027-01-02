// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_item_view_rows.cpp
/// @brief The item view row band, read back from rendered pixels under the real theme in both
/// themes: the hover, selection and alternate-row fills of a table, a tree and a list cover the
/// whole row, from the viewport's left edge (a tree's indentation too) to its right edge (the
/// empty area past a table's last column too), and no other row; a selected row is one shade
/// across its cells; a check-box view lights on hover and never shows a selection; a check-box
/// table that keeps a selection selects in a subtle shade, not the accent, in its normal text
/// color; a header row
/// does not light; a tree keeps its stripes on their rows when it scrolls; a sectioned list's
/// header takes no band and keeps its separator line. Registered twice: at scale 1.0, and at 1.5
/// through QT_SCALE_FACTOR.

#include "sak/item_view_rows.h"
#include "sak/section_separator.h"
#include "sak/style_constants.h"
#include "sak/windows11_theme.h"

#include <QApplication>
#include <QCalendarWidget>
#include <QHeaderView>
#include <QHoverEvent>
#include <QImage>
#include <QListView>
#include <QListWidget>
#include <QPaintEvent>
#include <QRegion>
#include <QScopeGuard>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStyle>
#include <QStyleFactory>
#include <QTableView>
#include <QTreeView>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

using sak::ui::AppThemeMode;

namespace {

constexpr int kViewWidthPx = 420;
constexpr int kViewHeightPx = 260;
// Three columns this wide leave the right half of the viewport empty past the last one.
constexpr int kColumnWidthPx = 60;
constexpr int kTableColumns = 3;
constexpr int kTreeColumns = 2;
constexpr int kRows = 6;
// Probed a pixel in from the viewport's edges.
constexpr int kEdgeInsetPx = 1;
// Row 1 is an alternate row: a cell's own opaque stripe would hide the hover band there.
constexpr int kHoveredRow = 1;
constexpr int kSelectedRow = 3;
// Row 5 is an alternate row left alone; rows 0, 2 and 4 are plain.
constexpr int kStripeEvery = 2;
constexpr int kHalf = 2;
constexpr int kScrolledTreeRows = 40;
// A section header, a group header and an ordinary row.
constexpr int kHeaderTestRows = 3;
constexpr int kScrolledRows = 3;
// A sectioned list as File Explorer's sidebar draws it: header, two places, header, a place. The
// second header is an alternate row (3); place 1 is striped, place 2 selected, place 4 hovered.
constexpr int kSectionedItemRowPx = 24;
constexpr int kSectionedHeaderIndentPx = 4;
constexpr int kSectionedSecondHeaderRow = 3;
constexpr int kSectionedSelectedRow = 2;
constexpr int kSectionedHoveredRow = 4;
// A line one logical pixel tall is read at its middle, a device row it covers at any scale.
constexpr double kLineMiddle = 0.5;
// A check-box table's rows: the check boxes in column 0, text in column 1, column 2 empty. Row 4
// is neither hovered nor selected, and no row is striped.
constexpr int kTextColumn = 1;
constexpr int kPlainRow = 4;
constexpr auto kInkText = "MMMM";
// A subtle selection stands at least this far, in some channel, from the accent, from hover and
// from an unselected row: about 5% of a channel's range, a step a row band shows.
constexpr int kVisibleChannelGap = 12;
// Text is read this far inside its cell, clear of the grid lines.
constexpr int kInkInsetPx = 2;
// A row's text, read as its pixel farthest from the band under it, is drawn: it stands this far
// from the band.
constexpr int kInkMinimumGap = 96;
// The same text color over two bands reads within this of itself: an anti-aliased pixel is the
// ink blended with the band under it, and the two bands differ.
constexpr int kInkChannelTolerance = 48;

constexpr std::array<AppThemeMode, 2> kModes{AppThemeMode::Light, AppThemeMode::Dark};

QString themeName(AppThemeMode mode) {
    return mode == AppThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light");
}

// The theme's own tokens, read independently of the band's code.
QColor hoverToken() {
    return QColor::fromString(QString::fromLatin1(
        sak::ui::usingDarkUiTheme() ? sak::ui::kColorDarkBgHover : sak::ui::kColorBgPageHover));
}

QColor selectionToken() {
    return QColor::fromString(sak::ui::itemSelectionColor());
}

QColor stripeToken() {
    return QApplication::palette().color(QPalette::AlternateBase);
}

/// The viewport as drawn, in device pixels.
QImage drawn(QAbstractItemView& view) {
    QCoreApplication::processEvents();
    return view.viewport()->grab().toImage().convertToFormat(QImage::Format_ARGB32);
}

/// The color at logical viewport point (@p x, @p y).
QColor colourAt(const QImage& image, int x, int y) {
    const double ratio = image.devicePixelRatio();
    return image.pixelColor(static_cast<int>(x * ratio), static_cast<int>(y * ratio));
}

/// Where a row is read: its vertical middle, at each x.
struct RowProbe {
    int middle_y = 0;
    QList<int> xs;
};

/// The row of @p index, read at the viewport's left edge, at @p inner_xs, and at its right edge.
RowProbe probeRow(QAbstractItemView& view, const QModelIndex& index, const QList<int>& inner_xs) {
    RowProbe probe{.middle_y = view.visualRect(index).center().y(), .xs = {kEdgeInsetPx}};
    probe.xs += inner_xs;
    probe.xs << view.viewport()->width() - 1 - kEdgeInsetPx;
    return probe;
}

/// The probed points that are not @p expected, for a message; empty when every one is.
QString notColoured(const QImage& image, const RowProbe& probe, const QColor& expected) {
    QStringList off;
    for (const int x : probe.xs) {
        const QColor colour = colourAt(image, x, probe.middle_y);
        if (colour.rgba() != expected.rgba()) {
            off << QStringLiteral("x %1 is %2").arg(x).arg(colour.name(QColor::HexArgb));
        }
    }
    return off.join(QStringLiteral(", "));
}

/// The probed points that carry one of the band colors, for a message; empty when none does.
QString bandColoured(const QImage& image, const RowProbe& probe) {
    QStringList on;
    for (const int x : probe.xs) {
        const QColor colour = colourAt(image, x, probe.middle_y);
        for (const QColor& band :
             {hoverToken(), selectionToken(), stripeToken(), sak::ui::rowSubtleSelectionColor()}) {
            if (colour.rgba() == band.rgba()) {
                on << QStringLiteral("x %1 is %2").arg(x).arg(colour.name());
            }
        }
    }
    return on.join(QStringLiteral(", "));
}

/// Each row in the color it should be across its whole band; an invalid color is a row with no
/// band at all.
void verifyRows(const QImage& image,
                const QList<RowProbe>& rows,
                const QList<QColor>& expected,
                const QString& what) {
    for (qsizetype row = 0; row < rows.size(); ++row) {
        const QColor& colour = expected.at(row);
        const QString off = colour.isValid() ? notColoured(image, rows.at(row), colour)
                                             : bandColoured(image, rows.at(row));
        QVERIFY2(off.isEmpty(),
                 qPrintable(QStringLiteral("%1, row %2 (want %3): %4")
                                .arg(what)
                                .arg(row)
                                .arg(colour.isValid() ? colour.name() : QStringLiteral("no band"))
                                .arg(off)));
    }
}

/// The band each of kRows rows should take: hovered, selected, striped or none.
QList<QColor> expectedRows(bool striped) {
    QList<QColor> rows;
    for (int row = 0; row < kRows; ++row) {
        if (row == kSelectedRow) {
            rows << selectionToken();
        } else if (row == kHoveredRow) {
            rows << hoverToken();
        } else if (striped && row % kStripeEvery != 0) {
            rows << stripeToken();
        } else {
            rows << QColor();
        }
    }
    return rows;
}

/// Hover events as the pointer sends them; a synthetic mouse move makes none offscreen.
void hoverViewport(QAbstractItemView& view, QPoint at) {
    QWidget* viewport = view.viewport();
    const QPointF point(at);
    QHoverEvent enter(QEvent::HoverEnter, point, viewport->mapToGlobal(point), QPointF(-1, -1));
    QApplication::sendEvent(viewport, &enter);
    QHoverEvent move(QEvent::HoverMove, point, viewport->mapToGlobal(point), point);
    QApplication::sendEvent(viewport, &move);
}

/// An x past a table's or tree's last column, in the empty part of the viewport.
int pastLastColumn(QAbstractItemView& view, int columns) {
    return (columns * kColumnWidthPx + view.viewport()->width()) / kHalf;
}

/// Column centers.
QList<int> columnCentres(int columns) {
    QList<int> xs;
    for (int column = 0; column < columns; ++column) {
        xs << (column * kColumnWidthPx) + (kColumnWidthPx / kHalf);
    }
    return xs;
}

/// Records what a viewport repaints.
class PaintRecorder final : public QObject {
public:
    using QObject::QObject;
    QRegion painted;

    bool eventFilter(QObject* /*watched*/, QEvent* event) override {
        if (event->type() == QEvent::Paint) {
            painted += static_cast<QPaintEvent*>(event)->region();
        }
        return false;
    }
};

/// The largest difference between two colors in any one channel.
int channelGap(const QColor& first, const QColor& second) {
    return std::max({std::abs(first.red() - second.red()),
                     std::abs(first.green() - second.green()),
                     std::abs(first.blue() - second.blue())});
}

/// The text in logical @p cell: its pixel farthest from @p band, the color under it.
QColor inkIn(const QImage& image, const QRect& cell, const QColor& band) {
    const double ratio = image.devicePixelRatio();
    const QRect inner = cell.adjusted(kInkInsetPx, kInkInsetPx, -kInkInsetPx, -kInkInsetPx);
    const QRect device =
        QRect(QPoint(static_cast<int>(inner.left() * ratio), static_cast<int>(inner.top() * ratio)),
              QPoint(static_cast<int>(inner.right() * ratio),
                     static_cast<int>(inner.bottom() * ratio)))
            .intersected(image.rect());
    QColor ink = band;
    int farthest = 0;
    for (int y = device.top(); y <= device.bottom(); ++y) {
        for (int x = device.left(); x <= device.right(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            const int gap = channelGap(pixel, band);
            if (gap > farthest) {
                farthest = gap;
                ink = pixel;
            }
        }
    }
    return ink;
}

/// A check-box table's column 0: a ticked-or-not check box on every row.
void addCheckBoxes(QStandardItemModel& model) {
    for (int row = 0; row < model.rowCount(); ++row) {
        auto* check = new QStandardItem;
        check->setCheckable(true);
        check->setCheckState(Qt::Unchecked);
        model.setItem(row, 0, check);
    }
}

void sizeColumns(QTableView& table) {
    for (int column = 0; column < kTableColumns; ++column) {
        table.setColumnWidth(column, kColumnWidthPx);
    }
    table.resize(kViewWidthPx, kViewHeightPx);
}

/// The subtle selection @p band on @p table's selected row stands apart from the accent, from
/// hover and from an unselected row, and its text is in the unselected row's color.
void verifySubtleSelection(QTableView& table,
                           const QImage& image,
                           const QColor& band,
                           const QString& what) {
    const QAbstractItemModel* model = table.model();
    const int past = pastLastColumn(table, kTableColumns);
    const QRect plain_row = table.visualRect(model->index(kPlainRow, kTextColumn));
    const QColor plain = colourAt(image, past, plain_row.center().y());
    for (const QColor& other : {selectionToken(), hoverToken(), plain}) {
        QVERIFY2(channelGap(band, other) >= kVisibleChannelGap,
                 qPrintable(QStringLiteral("%1: the selection %2 is too near %3")
                                .arg(what, band.name(), other.name())));
    }
    const QColor plain_ink = inkIn(image, plain_row, plain);
    const QColor selected_ink =
        inkIn(image, table.visualRect(model->index(kSelectedRow, kTextColumn)), band);
    QVERIFY2(channelGap(plain_ink, plain) >= kInkMinimumGap,
             qPrintable(QStringLiteral("%1: no text drawn").arg(what)));
    QVERIFY2(channelGap(selected_ink, plain_ink) <= kInkChannelTolerance,
             qPrintable(QStringLiteral("%1: selected text %2, normal text %3")
                            .arg(what, selected_ink.name(), plain_ink.name())));
}

QListWidget* emptyRows(QListWidget& list, int rows) {
    for (int row = 0; row < rows; ++row) {
        new QListWidgetItem(QString(), &list);
    }
    list.resize(kViewWidthPx, kViewHeightPx);
    return &list;
}

}  // namespace

class ItemViewRowsTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanup();
    void whichViewsHaveBands();
    void tableBandsCrossTheWholeRow();
    void treeBandsStartAtTheViewportEdge();
    void listBandsCrossTheWholeRow();
    void checkBoxViewsLightOnHoverOnly();
    void whichViewsSelectSubtly();
    void checkBoxViewsWithASelectionSelectSubtly();
    void aSelectedRowHasNoMarkInItsCells_data();
    void aSelectedRowHasNoMarkInItsCells();
    void headerRowsDoNotLight();
    void leavingTheViewClearsTheHoverBand();
    void aChangeRepaintsTheWholeBand();
    void treeStripesStayOnTheirRowsWhenScrolled();
    void sectionedListHeadersKeepTheirSeparatorLine();
};

void ItemViewRowsTests::initTestCase() {
    sak::ui::installItemViewRows(*qApp);
    const QByteArray requested = qgetenv("QT_SCALE_FACTOR");
    if (!requested.isEmpty()) {
        // The 1.5 registration proves nothing if the scale did not take.
        QWidget probe;
        QCOMPARE(probe.devicePixelRatio(), requested.toDouble());
    }
}

void ItemViewRowsTests::cleanup() {
    sak::ui::applyWindows11Theme(*qApp, AppThemeMode::Light);
}

void ItemViewRowsTests::whichViewsHaveBands() {
    QTableView table;
    QTreeView tree;
    QListView list;
    QVERIFY(sak::ui::hasRowBands(&table));
    QVERIFY(sak::ui::hasRowBands(&tree));
    QVERIFY(sak::ui::hasRowBands(&list));
    QVERIFY(!sak::ui::hasRowBands(table.horizontalHeader()));
    list.setWrapping(true);
    QVERIFY2(!sak::ui::hasRowBands(&list), "a wrapping list's items are tiles");
    list.setWrapping(false);
    list.setFlow(QListView::LeftToRight);
    QVERIFY2(!sak::ui::hasRowBands(&list), "a left-to-right list has no rows");
    QListView icons;
    icons.setViewMode(QListView::IconMode);
    QVERIFY2(!sak::ui::hasRowBands(&icons), "an icon list's items are tiles");
    table.setProperty(sak::ui::kNoRowBandProperty, true);
    QVERIFY(!sak::ui::hasRowBands(&table));
    QCalendarWidget calendar;
    auto* days = calendar.findChild<QTableView*>();
    QVERIFY(days != nullptr);
    QVERIFY2(!sak::ui::hasRowBands(days), "a calendar's rows are weeks");

    QVERIFY(!sak::ui::isCheckBoxView(&tree));
    tree.setSelectionMode(QAbstractItemView::NoSelection);
    QVERIFY(sak::ui::isCheckBoxView(&tree));
    list.setProperty(sak::ui::kCheckBoxSelectionProperty, true);
    QVERIFY(sak::ui::isCheckBoxView(&list));

    QStandardItemModel model(1, 1);
    auto* item = new QStandardItem;
    model.setItem(0, 0, item);
    QVERIFY(sak::ui::isHoverableRow(model.index(0, 0)));
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
    QVERIFY(sak::ui::isHoverableRow(model.index(0, 0)));
    item->setFlags(Qt::ItemIsEnabled);
    QVERIFY2(!sak::ui::isHoverableRow(model.index(0, 0)), "a group header is not hovered");
    item->setFlags(Qt::NoItemFlags);
    QVERIFY2(!sak::ui::isHoverableRow(model.index(0, 0)), "a section header is not hovered");
}

// A table hovered past its last column, with a row selected and alternate rows: each band runs
// from the viewport's left edge across every cell and the empty area to its right edge.
void ItemViewRowsTests::tableBandsCrossTheWholeRow() {
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        QStandardItemModel model(kRows, kTableColumns);
        QTableView table;
        table.setModel(&model);
        table.setSelectionBehavior(QAbstractItemView::SelectRows);
        table.setAlternatingRowColors(true);
        for (int column = 0; column < kTableColumns; ++column) {
            table.setColumnWidth(column, kColumnWidthPx);
        }
        table.resize(kViewWidthPx, kViewHeightPx);
        table.show();
        QVERIFY(QTest::qWaitForWindowExposed(&table));
        const int past = pastLastColumn(table, kTableColumns);
        QList<int> inner = columnCentres(kTableColumns);
        inner << past;
        hoverViewport(table,
                      QPoint(past, table.visualRect(model.index(kHoveredRow, 0)).center().y()));
        table.selectRow(kSelectedRow);
        QList<RowProbe> rows;
        for (int row = 0; row < kRows; ++row) {
            rows << probeRow(table, model.index(row, 0), inner);
        }
        verifyRows(
            drawn(table), rows, expectedRows(true), themeName(mode) + QStringLiteral(" table"));
    }
}

// A tree with nested rows: the bands of a child row start at the viewport's left edge, under the
// parent's and the child's own indentation, and run past the last column.
void ItemViewRowsTests::treeBandsStartAtTheViewportEdge() {
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        QTreeWidget tree;
        tree.setColumnCount(kTreeColumns);
        tree.header()->setStretchLastSection(false);
        tree.setAlternatingRowColors(true);
        // Rows 1 to 3 are children of row 0; the hovered and selected rows are indented.
        auto* parent = new QTreeWidgetItem(&tree);
        QList<QTreeWidgetItem*> items{parent};
        for (int row = 1; row < kRows; ++row) {
            items << (row <= kSelectedRow ? new QTreeWidgetItem(parent)
                                          : new QTreeWidgetItem(&tree));
        }
        tree.expandAll();
        for (int column = 0; column < kTreeColumns; ++column) {
            tree.setColumnWidth(column, kColumnWidthPx);
        }
        tree.resize(kViewWidthPx, kViewHeightPx);
        tree.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tree));
        const int past = pastLastColumn(tree, kTreeColumns);
        // Inside a child's own branch area, and the second column's center: clear of the lines
        // a base style may draw down the middle of each branch area.
        const QList<int> inner{tree.indentation() + kEdgeInsetPx,
                               columnCentres(kTreeColumns).last(),
                               past};
        hoverViewport(tree, QPoint(past, tree.visualItemRect(items.at(kHoveredRow)).center().y()));
        items.at(kSelectedRow)->setSelected(true);
        QList<RowProbe> rows;
        for (QTreeWidgetItem* item : items) {
            rows << probeRow(tree, tree.indexFromItem(item), inner);
        }
        verifyRows(
            drawn(tree), rows, expectedRows(true), themeName(mode) + QStringLiteral(" tree"));
    }
}

void ItemViewRowsTests::listBandsCrossTheWholeRow() {
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        QListWidget list;
        emptyRows(list, kRows)->setAlternatingRowColors(true);
        list.show();
        QVERIFY(QTest::qWaitForWindowExposed(&list));
        const QList<int> inner{list.viewport()->width() / kHalf};
        hoverViewport(list, list.visualItemRect(list.item(kHoveredRow)).center());
        list.item(kSelectedRow)->setSelected(true);
        QList<RowProbe> rows;
        for (int row = 0; row < kRows; ++row) {
            rows << probeRow(list, list.model()->index(row, 0), inner);
        }
        verifyRows(
            drawn(list), rows, expectedRows(true), themeName(mode) + QStringLiteral(" list"));
    }
}

// A pick-a-set list: its check boxes are its selection. Clicked, a row selects in a view that
// keeps a selection mode, and is drawn as any other row; hovered, it lights. In NoSelection mode
// a click selects nothing at all.
void ItemViewRowsTests::checkBoxViewsLightOnHoverOnly() {
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        for (const bool keeps_selection : {true, false}) {
            QListWidget list;
            emptyRows(list, kRows);
            for (int row = 0; row < kRows; ++row) {
                list.item(row)->setFlags(list.item(row)->flags() | Qt::ItemIsUserCheckable);
                list.item(row)->setCheckState(Qt::Unchecked);
            }
            if (keeps_selection) {
                list.setProperty(sak::ui::kCheckBoxSelectionProperty, true);
            } else {
                list.setSelectionMode(QAbstractItemView::NoSelection);
            }
            list.show();
            QVERIFY(QTest::qWaitForWindowExposed(&list));
            const QList<int> inner{list.viewport()->width() / kHalf};
            const QPoint clicked(inner.first(),
                                 list.visualItemRect(list.item(kSelectedRow)).center().y());
            QTest::mouseClick(list.viewport(), Qt::LeftButton, {}, clicked);
            QCOMPARE(list.selectedItems().isEmpty(), !keeps_selection);
            hoverViewport(list, list.visualItemRect(list.item(kHoveredRow)).center());
            QList<RowProbe> rows;
            QList<QColor> expected;
            for (int row = 0; row < kRows; ++row) {
                rows << probeRow(list, list.model()->index(row, 0), inner);
                expected << (row == kHoveredRow ? hoverToken() : QColor());
            }
            verifyRows(drawn(list),
                       rows,
                       expected,
                       themeName(mode) + (keeps_selection ? QStringLiteral(" check-box list")
                                                          : QStringLiteral(" no-selection list")));
        }
    }
}

// The subtle selection is for a view with check boxes drawn on its rows (a widget item is
// user-checkable by default and draws none), read past a header row, and not for a pick-a-set
// view or one whose check boxes mirror its selection.
void ItemViewRowsTests::whichViewsSelectSubtly() {
    QStandardItemModel model(kRows, 1);
    QTableView table;
    table.setModel(&model);
    QVERIFY2(!sak::ui::hasCheckableRows(&table), "no check boxes yet");
    QVERIFY(!sak::ui::hasSubtleSelection(&table));
    addCheckBoxes(model);
    QVERIFY(sak::ui::hasCheckableRows(&table));
    QVERIFY(sak::ui::hasSubtleSelection(&table));
    model.item(0)->setFlags(Qt::NoItemFlags);
    model.item(0)->setData(QVariant(), Qt::CheckStateRole);
    QVERIFY2(sak::ui::hasCheckableRows(&table), "a header row heads the rows: the next one tells");
    table.setProperty(sak::ui::kCheckBoxesFollowSelectionProperty, true);
    QVERIFY2(!sak::ui::hasSubtleSelection(&table), "a ticked row is a selected one here");
    table.setProperty(sak::ui::kCheckBoxesFollowSelectionProperty, QVariant());
    table.setProperty(sak::ui::kCheckBoxSelectionProperty, true);
    QVERIFY2(!sak::ui::hasSubtleSelection(&table), "a pick-a-set view shows no selection");
    table.setProperty(sak::ui::kCheckBoxSelectionProperty, QVariant());
    table.setSelectionMode(QAbstractItemView::NoSelection);
    QVERIFY(!sak::ui::hasSubtleSelection(&table));

    QListWidget list;
    emptyRows(list, kRows);
    QVERIFY2(!sak::ui::hasCheckableRows(&list), "a widget item draws no check box by default");
    list.item(0)->setCheckState(Qt::Unchecked);
    QVERIFY(sak::ui::hasCheckableRows(&list));
}

// A check-box table whose code also reads the selection (a details pane follows it): its
// selected row is a subtle shade, not the accent a ticked box is drawn in, apart from hover and
// from an unselected row, edge to edge, with its text in the normal color. Its check boxes come
// after it is shown, as a panel fills its table. The same table without check boxes keeps the
// accent band; in NoSelection mode a click selects nothing and no row takes a band.
void ItemViewRowsTests::checkBoxViewsWithASelectionSelectSubtly() {
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        for (const bool checkable : {true, false}) {
            const QString what = themeName(mode) + (checkable ? QStringLiteral(" check-box table")
                                                              : QStringLiteral(" plain table"));
            QStandardItemModel model(kRows, kTableColumns);
            for (int row = 0; row < kRows; ++row) {
                model.setItem(row, kTextColumn, new QStandardItem(QString::fromLatin1(kInkText)));
            }
            QTableView table;
            table.setModel(&model);
            table.setSelectionBehavior(QAbstractItemView::SelectRows);
            table.setSelectionMode(QAbstractItemView::SingleSelection);
            sizeColumns(table);
            table.show();
            QVERIFY(QTest::qWaitForWindowExposed(&table));
            if (checkable) {
                addCheckBoxes(model);
            }
            const int past = pastLastColumn(table, kTableColumns);
            const auto middle = [&](int row) {
                return table.visualRect(model.index(row, 0)).center().y();
            };
            hoverViewport(table, QPoint(past, middle(kHoveredRow)));
            table.selectRow(kSelectedRow);
            const QImage image = drawn(table);
            QVERIFY2(table.property(sak::ui::kSubtleSelectionProperty).toBool() == checkable,
                     qPrintable(what));
            // The left edge, the empty cell of column 2, past the last column, the right edge.
            const RowProbe selected = probeRow(table,
                                               model.index(kSelectedRow, 0),
                                               {columnCentres(kTableColumns).last(), past});
            const QColor band = checkable ? sak::ui::rowSubtleSelectionColor() : selectionToken();
            const QString off = notColoured(image, selected, band);
            QVERIFY2(off.isEmpty(), qPrintable(QStringLiteral("%1: %2").arg(what, off)));
            if (!checkable) {
                continue;
            }
            verifySubtleSelection(table, image, band, what);
        }

        QStandardItemModel picks(kRows, kTableColumns);
        addCheckBoxes(picks);
        QTableView pick;
        pick.setModel(&picks);
        pick.setSelectionMode(QAbstractItemView::NoSelection);
        sizeColumns(pick);
        pick.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pick));
        const int past = pastLastColumn(pick, kTableColumns);
        const QModelIndex clicked = picks.index(kSelectedRow, kTextColumn);
        QTest::mouseClick(pick.viewport(), Qt::LeftButton, {}, pick.visualRect(clicked).center());
        QVERIFY(pick.selectionModel()->selectedIndexes().isEmpty());
        // The pointer moves on, so the clicked row is read with no hover band.
        hoverViewport(pick,
                      QPoint(past, pick.visualRect(picks.index(kHoveredRow, 0)).center().y()));
        const RowProbe row = probeRow(pick, picks.index(kSelectedRow, 0), {past});
        const QString on = bandColoured(drawn(pick), row);
        QVERIFY(!pick.property(sak::ui::kSubtleSelectionProperty).toBool());
        QVERIFY2(on.isEmpty(),
                 qPrintable(QStringLiteral("%1 no-selection table: %2").arg(themeName(mode), on)));
    }
}

void ItemViewRowsTests::aSelectedRowHasNoMarkInItsCells_data() {
    QTest::addColumn<QString>("style_name");
    QTest::newRow("Windows 11") << QStringLiteral("windows11");
    QTest::newRow("Windows 10") << QStringLiteral("windowsvista");
}

// Installed Programs' selected row had a blue tick at the left of every cell: Qt's Windows 11 style
// draws its accent mark where the theme left the cell transparent (screen check, 2027-01-01). Every
// pixel of the row's empty cells is the band's color, on the style each Windows takes.
void ItemViewRowsTests::aSelectedRowHasNoMarkInItsCells() {
    QFETCH(QString, style_name);
    const QString style_before = QApplication::style()->name();
    QStyle* style = QStyleFactory::create(style_name);
    QVERIFY2(style != nullptr, qPrintable(style_name));
    QApplication::setStyle(style);
    const auto restore = qScopeGuard([&style_before] { QApplication::setStyle(style_before); });
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        for (const bool checkable : {true, false}) {
            QStandardItemModel model(kRows, kTableColumns);
            QTableView table;
            table.setModel(&model);
            table.setShowGrid(false);
            table.setSelectionBehavior(QAbstractItemView::SelectRows);
            sizeColumns(table);
            table.show();
            QVERIFY(QTest::qWaitForWindowExposed(&table));
            if (checkable) {
                addCheckBoxes(model);
            }
            // The current cell is another row's, so no focus mark is in the picture.
            table.selectRow(kSelectedRow);
            table.selectionModel()->setCurrentIndex(QModelIndex(), QItemSelectionModel::NoUpdate);
            const QImage image = drawn(table);
            const QColor band = checkable ? sak::ui::rowSubtleSelectionColor() : selectionToken();
            const QRect row = table.visualRect(model.index(kSelectedRow, 1))
                                  .united(table.visualRect(model.index(kSelectedRow, 2)));
            const double ratio = image.devicePixelRatio();
            QStringList marks;
            for (int y = static_cast<int>(std::ceil(row.top() * ratio));
                 y < static_cast<int>(row.bottom() * ratio);
                 ++y) {
                for (int x = static_cast<int>(std::ceil(row.left() * ratio));
                     x < static_cast<int>(row.right() * ratio);
                     ++x) {
                    if (image.pixelColor(x, y).rgba() != band.rgba()) {
                        marks << QStringLiteral("%1,%2 %3")
                                     .arg(x)
                                     .arg(y)
                                     .arg(image.pixelColor(x, y).name());
                    }
                }
            }
            QVERIFY2(marks.isEmpty(),
                     qPrintable(QStringLiteral("%1, %2: %3 pixels off the band %4, first %5")
                                    .arg(themeName(mode),
                                         checkable ? QStringLiteral("check boxes")
                                                   : QStringLiteral("no check boxes"))
                                    .arg(marks.size())
                                    .arg(band.name(), marks.value(0))));
        }
    }
}

// File Explorer's sidebar headers have no flags, its group headers are enabled only: neither
// lights under the pointer; an ordinary row does.
void ItemViewRowsTests::headerRowsDoNotLight() {
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        QListWidget list;
        emptyRows(list, kHeaderTestRows);
        list.item(0)->setFlags(Qt::NoItemFlags);
        list.item(1)->setFlags(Qt::ItemIsEnabled);
        list.show();
        QVERIFY(QTest::qWaitForWindowExposed(&list));
        for (int row = 0; row < list.count(); ++row) {
            hoverViewport(list, list.visualItemRect(list.item(row)).center());
            const RowProbe probe = probeRow(list, list.model()->index(row, 0), {});
            const QImage image = drawn(list);
            const bool ordinary = row == list.count() - 1;
            const QString off = ordinary ? notColoured(image, probe, hoverToken())
                                         : bandColoured(image, probe);
            QVERIFY2(off.isEmpty(),
                     qPrintable(
                         QStringLiteral("%1, row %2: %3").arg(themeName(mode)).arg(row).arg(off)));
        }
    }
}

void ItemViewRowsTests::leavingTheViewClearsTheHoverBand() {
    QStandardItemModel model(kRows, kTableColumns);
    QTableView table;
    table.setModel(&model);
    table.resize(kViewWidthPx, kViewHeightPx);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    const QModelIndex hovered = model.index(kHoveredRow, 0);
    hoverViewport(table, table.visualRect(hovered).center());
    const RowProbe probe = probeRow(table, hovered, {});
    QCOMPARE(notColoured(drawn(table), probe, hoverToken()), QString());
    QHoverEvent leave(QEvent::HoverLeave, QPointF(-1, -1), QPointF(-1, -1), QPointF(-1, -1));
    QApplication::sendEvent(table.viewport(), &leave);
    QCOMPARE(bandColoured(drawn(table), probe), QString());
}

// Qt repaints only the hovered cell and the cells whose selection changed; the band past the last
// column is repainted with them.
void ItemViewRowsTests::aChangeRepaintsTheWholeBand() {
    QStandardItemModel model(kRows, kTableColumns);
    QTableView table;
    table.setModel(&model);
    for (int column = 0; column < kTableColumns; ++column) {
        table.setColumnWidth(column, kColumnWidthPx);
    }
    table.resize(kViewWidthPx, kViewHeightPx);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    QCoreApplication::processEvents();
    const int past = pastLastColumn(table, kTableColumns);
    // The pointer enters on row 0 (a viewport repaints whole as the pointer enters), then moves
    // down a row: selecting items, Qt repaints a hovered cell alone (by rows, the whole row).
    const QPoint entered(past, table.visualRect(model.index(0, 0)).center().y());
    hoverViewport(table, entered);
    QCoreApplication::processEvents();
    PaintRecorder recorder;
    table.viewport()->installEventFilter(&recorder);
    const int hovered_y = table.visualRect(model.index(kHoveredRow, 0)).center().y();
    const QPointF moved(past, hovered_y);
    QHoverEvent move(QEvent::HoverMove, moved, table.viewport()->mapToGlobal(moved), entered);
    QApplication::sendEvent(table.viewport(), &move);
    QTRY_VERIFY2(recorder.painted.contains(QPoint(past, hovered_y)),
                 "the hover band past the last column was not repainted");
    recorder.painted = QRegion();
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.selectRow(kSelectedRow);
    const int selected_y = table.visualRect(model.index(kSelectedRow, 0)).center().y();
    QTRY_VERIFY2(recorder.painted.contains(QPoint(past, selected_y)),
                 "the selection band past the last column was not repainted");
}

// A tree's stripes count its expanded rows from the top: scrolled per item or per pixel, the
// stripe stays on its row.
void ItemViewRowsTests::treeStripesStayOnTheirRowsWhenScrolled() {
    for (const auto scroll_mode :
         {QAbstractItemView::ScrollPerItem, QAbstractItemView::ScrollPerPixel}) {
        QTreeWidget tree;
        tree.setAlternatingRowColors(true);
        tree.setVerticalScrollMode(scroll_mode);
        QList<QTreeWidgetItem*> items;
        for (int row = 0; row < kScrolledTreeRows; ++row) {
            items << new QTreeWidgetItem(&tree);
        }
        tree.resize(kViewWidthPx, kViewHeightPx);
        tree.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tree));
        const int step = scroll_mode == QAbstractItemView::ScrollPerItem
                             ? 1
                             : tree.visualItemRect(items.first()).height();
        tree.verticalScrollBar()->setValue(kScrolledRows * step);
        const QImage image = drawn(tree);
        for (int row = kScrolledRows; row < kScrolledRows + kStripeEvery + 1; ++row) {
            const RowProbe probe = probeRow(tree, tree.indexFromItem(items.at(row)), {});
            const QString off = row % kStripeEvery != 0 ? notColoured(image, probe, stripeToken())
                                                        : bandColoured(image, probe);
            QVERIFY2(off.isEmpty(), qPrintable(QStringLiteral("row %1: %2").arg(row).arg(off)));
        }
    }
}

// File Explorer's sidebar is a sectioned list (sak/section_separator.h), here with stripes on. A
// header is a title, not a row: it takes no band, not even an alternate row's stripe, and the
// separator line its delegate draws over it stays the border color edge to edge. A place row's
// stripe, selection and hover still fill the whole row around the delegate's drawing.
void ItemViewRowsTests::sectionedListHeadersKeepTheirSeparatorLine() {
    for (const AppThemeMode mode : kModes) {
        sak::ui::applyWindows11Theme(*qApp, mode);
        QListWidget list;
        sak::ui::useSectionedRows(&list, kSectionedItemRowPx, kSectionedHeaderIndentPx);
        list.setAlternatingRowColors(true);
        sak::ui::addSectionHeader(&list, QString());
        new QListWidgetItem(QString(), &list);
        new QListWidgetItem(QString(), &list);
        sak::ui::addSectionHeader(&list, QString());
        new QListWidgetItem(QString(), &list);
        list.resize(kViewWidthPx, kViewHeightPx);
        list.show();
        QVERIFY(QTest::qWaitForWindowExposed(&list));
        QVERIFY(sak::ui::isSectionHeader(list.item(kSectionedSecondHeaderRow)));
        const QList<int> inner{list.viewport()->width() / kHalf};
        hoverViewport(list, list.visualItemRect(list.item(kSectionedHoveredRow)).center());
        list.item(kSectionedSelectedRow)->setSelected(true);
        QList<RowProbe> rows;
        for (int row = 0; row < list.count(); ++row) {
            rows << probeRow(list, list.model()->index(row, 0), inner);
        }
        const QImage image = drawn(list);
        verifyRows(image,
                   rows,
                   {QColor(), stripeToken(), selectionToken(), QColor(), hoverToken()},
                   themeName(mode) + QStringLiteral(" sectioned list"));
        const QColor border = sak::ui::themedColor(sak::ui::kColorBorderDefault);
        const int line_y = list.visualItemRect(list.item(kSectionedSecondHeaderRow)).top() +
                           sak::ui::kSectionSeparatorSpaceAbove;
        const double ratio = image.devicePixelRatio();
        for (const int x : rows.first().xs) {
            const QColor colour = image.pixelColor(
                static_cast<int>(x * ratio), static_cast<int>((line_y + kLineMiddle) * ratio));
            QVERIFY2(colour.rgb() == border.rgb(),
                     qPrintable(QStringLiteral("%1 separator line, x %2 is %3")
                                    .arg(themeName(mode))
                                    .arg(x)
                                    .arg(colour.name())));
        }
    }
}

QTEST_MAIN(ItemViewRowsTests)
#include "test_item_view_rows.moc"
