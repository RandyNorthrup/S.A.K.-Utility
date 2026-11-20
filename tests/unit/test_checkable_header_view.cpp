// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_checkable_header_view.cpp
/// @brief The header's tri-state Select all box: it follows the rows, sets them all, and acts on
///        the rows a list shows (owner, 2026-11-19: Select All and Select None become the empty
///        check box in the header).

#include "sak/checkable_header_view.h"

#include <QApplication>
#include <QTableWidget>
#include <QTest>
#include <QTreeWidget>
#include <QtTest/QtTest>

namespace {

QTableWidgetItem* checkItem(Qt::CheckState state) {
    auto* item = new QTableWidgetItem(QStringLiteral("row"));
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(state);
    return item;
}

void fillTable(QTableWidget& table, int rows) {
    table.setColumnCount(2);
    table.setRowCount(rows);
    for (int row = 0; row < rows; ++row) {
        table.setItem(row, 0, checkItem(Qt::Unchecked));
        table.setItem(row, 1, new QTableWidgetItem(QStringLiteral("value")));
    }
}

int checkedRows(const QTableWidget& table) {
    int checked = 0;
    for (int row = 0; row < table.rowCount(); ++row) {
        checked += table.item(row, 0)->checkState() == Qt::Checked ? 1 : 0;
    }
    return checked;
}

/// A press in the header's first section, clear of its divider.
void clickTheBox(sak::CheckableHeaderView* header) {
    QTest::mouseClick(header->viewport(),
                      Qt::LeftButton,
                      Qt::NoModifier,
                      QPoint(header->sectionPosition(0) + 10, header->height() / 2));
}

}  // namespace

class CheckableHeaderViewTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theBoxFollowsTheRows();
    void aClickChecksAllThenUnchecksAll();
    void spaceTogglesWhenTheHeaderHasFocus();
    void onlyTheShownRowsAreSet();
    void aTreeSetsItsLeavesAndItsGroupsFollow();
};

void CheckableHeaderViewTests::theBoxFollowsTheRows() {
    QTableWidget table;
    auto* header = sak::CheckableHeaderView::install(&table);
    fillTable(table, 3);
    QCOMPARE(header->boxState(), Qt::Unchecked);
    table.item(1, 0)->setCheckState(Qt::Checked);
    QCOMPARE(header->boxState(), Qt::PartiallyChecked);
    table.item(0, 0)->setCheckState(Qt::Checked);
    table.item(2, 0)->setCheckState(Qt::Checked);
    QCOMPARE(header->boxState(), Qt::Checked);
    table.item(2, 0)->setCheckState(Qt::Unchecked);
    QCOMPARE(header->boxState(), Qt::PartiallyChecked);
    QCOMPARE(header->accessibleName(), QStringLiteral("Select all"));
    QVERIFY(header->toolTip().contains(QStringLiteral("shows")));
}

void CheckableHeaderViewTests::aClickChecksAllThenUnchecksAll() {
    QTableWidget table;
    auto* header = sak::CheckableHeaderView::install(&table);
    fillTable(table, 4);
    table.item(0, 0)->setCheckState(Qt::Checked);  // partial: a click checks them all
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    clickTheBox(header);
    QCOMPARE(checkedRows(table), 4);
    QCOMPARE(header->boxState(), Qt::Checked);
    clickTheBox(header);
    QCOMPARE(checkedRows(table), 0);
    QCOMPARE(header->boxState(), Qt::Unchecked);
}

void CheckableHeaderViewTests::spaceTogglesWhenTheHeaderHasFocus() {
    QTableWidget table;
    auto* header = sak::CheckableHeaderView::install(&table);
    fillTable(table, 2);
    QCOMPARE(header->focusPolicy(), Qt::TabFocus);
    QTest::keyClick(header, Qt::Key_Space);
    QCOMPARE(checkedRows(table), 2);
}

void CheckableHeaderViewTests::onlyTheShownRowsAreSet() {
    QTableWidget table;
    auto* header = sak::CheckableHeaderView::install(&table);
    fillTable(table, 3);
    table.setRowHidden(1, true);  // filtered out
    header->toggleAll();
    QCOMPARE(table.item(0, 0)->checkState(), Qt::Checked);
    QCOMPARE(table.item(1, 0)->checkState(), Qt::Unchecked);
    QCOMPARE(table.item(2, 0)->checkState(), Qt::Checked);
    // Every shown row is checked: the box reads as all.
    QCOMPARE(header->boxState(), Qt::Checked);
}

void CheckableHeaderViewTests::aTreeSetsItsLeavesAndItsGroupsFollow() {
    QTreeWidget tree;
    auto* header = sak::CheckableHeaderView::install(&tree);
    tree.setColumnCount(2);
    auto* group = new QTreeWidgetItem(&tree, {QStringLiteral("Browsers")});
    group->setFlags(group->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
    for (const QString& name : {QStringLiteral("Firefox"), QStringLiteral("Chrome")}) {
        auto* app = new QTreeWidgetItem(group, {name, QStringLiteral("1.0")});
        app->setFlags(app->flags() | Qt::ItemIsUserCheckable);
        app->setCheckState(0, Qt::Unchecked);
    }
    QCOMPARE(header->boxState(), Qt::Unchecked);
    group->child(0)->setCheckState(0, Qt::Checked);
    QCOMPARE(header->boxState(), Qt::PartiallyChecked);
    QCOMPARE(group->checkState(0), Qt::PartiallyChecked);
    header->toggleAll();
    QCOMPARE(group->child(1)->checkState(0), Qt::Checked);
    QCOMPARE(group->checkState(0), Qt::Checked);
    QCOMPARE(header->boxState(), Qt::Checked);
}

QTEST_MAIN(CheckableHeaderViewTests)
#include "test_checkable_header_view.moc"
