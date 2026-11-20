// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_advanced_search_panel.cpp
/// @brief Advanced Search's Regex Patterns menu is a multi-select menu whose choices reach the
///        search, and its location is one sak::LocationPicker row.

#include "sak/advanced_search_controller.h"
#include "sak/advanced_search_panel.h"
#include "sak/location_picker.h"
#include "sak/multi_select_menu.h"
#include "sak/regex_pattern_library.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QMenu>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest/QtTest>

namespace {

constexpr int kPanelWidth = 1280;
constexpr int kPanelHeight = 760;

/// The menu's pattern entries, in order.
QList<QAction*> patternEntries(const QMenu* menu) {
    QList<QAction*> entries;
    for (QAction* action : menu->actions()) {
        if (action->isCheckable()) {
            entries.append(action);
        }
    }
    return entries;
}

void clickEntry(QMenu* menu, QAction* action) {
    QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(action).center());
}

}  // namespace

class AdvancedSearchPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theRegexPatternsMenuStaysOpenAndCounts();
    void theLocationRowIsOnePicker();
};

// Owner (2026-11-20): the Regex Patterns menu's entries are check boxes that stay open while
// toggled; Esc closes it; its button reads "Regex Patterns (2)"; the choices are kept when it
// opens again and are what the search looks for.
void AdvancedSearchPanelTests::theRegexPatternsMenuStaysOpenAndCounts() {
    sak::AdvancedSearchPanel panel;
    panel.resize(kPanelWidth, kPanelHeight);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QPushButton* button = panel.m_regex_patterns_button;
    QMenu* menu = panel.m_regex_menu;
    QVERIFY(button != nullptr && menu != nullptr);
    QVERIFY(sak::MultiSelectMenu::find(menu) != nullptr);
    QVERIFY(menu->property(sak::kMultiSelectMenuProperty).toBool());
    sak::RegexPatternLibrary* library = panel.m_controller->patternLibrary();
    library->clearAll();
    for (QAction* entry : patternEntries(menu)) {
        entry->setChecked(false);
    }
    QCOMPARE(button->text(), QStringLiteral("Regex Patterns"));

    button->click();
    QTRY_VERIFY(menu->isVisible());
    const QList<QAction*> entries = patternEntries(menu);
    QVERIFY(entries.size() >= 2);
    clickEntry(menu, entries.at(0));
    QVERIFY2(menu->isVisible(), "a tick closed the menu");
    clickEntry(menu, entries.at(1));
    QVERIFY(menu->isVisible());
    QCOMPARE(button->text(), QStringLiteral("Regex Patterns (2)"));
    QTest::keyClick(menu, Qt::Key_Escape);
    QTRY_VERIFY(!menu->isVisible());

    button->click();
    QTRY_VERIFY(menu->isVisible());
    QVERIFY(entries.at(0)->isChecked() && entries.at(1)->isChecked());
    QCOMPARE(button->text(), QStringLiteral("Regex Patterns (2)"));
    QTest::keyClick(menu, Qt::Key_Escape);
    QTRY_VERIFY(!menu->isVisible());

    // What is ticked is what the search looks for.
    QCOMPARE(library->activeCount(), 2);
    const sak::SearchConfig config = panel.buildSearchConfig();
    QVERIFY(config.use_regex);
    QCOMPARE(config.pattern, library->combinedPattern());
    for (const sak::RegexPatternInfo& pattern : library->builtinPatterns()) {
        const bool ticked = pattern.key == entries.at(0)->data().toString() ||
                            pattern.key == entries.at(1)->data().toString();
        QCOMPARE(config.pattern.contains(QStringLiteral("(?:%1)").arg(pattern.pattern)), ticked);
    }
    library->clearAll();
}

// Owner (2026-11-20): the target list with Refresh, Scan Disks and Add Raw/Image beside it is one
// location row; a folder typed there is the root of the folder tree.
void AdvancedSearchPanelTests::theLocationRowIsOnePicker() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    sak::AdvancedSearchPanel panel;
    panel.resize(kPanelWidth, kPanelHeight);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QCOMPARE(panel.findChildren<sak::LocationPicker*>().size(), 1);
    for (const QPushButton* button : panel.findChildren<QPushButton*>()) {
        const QString text = button->text();
        QVERIFY2(text != QStringLiteral("Refresh") && text != QStringLiteral("Scan Disks") &&
                     text != QStringLiteral("Add Raw/Image"),
                 qPrintable(text));
    }
    sak::LocationPicker* location = panel.m_location;
    QCOMPARE(location->box()->accessibleName(),
             QStringLiteral("Advanced search filesystem target"));
    // It opens on its first target, as the list did.
    QVERIFY(!location->currentTarget().root_path.isEmpty());

    location->setLocation(QDir::toNativeSeparators(folder.path()));
    QVERIFY(panel.currentSearchTarget().local_file_system);
    QCOMPARE(panel.m_file_explorer->topLevelItemCount(), 1);
    const QTreeWidgetItem* root = panel.m_file_explorer->topLevelItem(0);
    QCOMPARE(root->data(0, Qt::UserRole).toString(), QDir::cleanPath(folder.path()));
    QCOMPARE(root->text(0), QDir::toNativeSeparators(folder.path()));
    panel.m_file_explorer->setCurrentItem(panel.m_file_explorer->topLevelItem(0));
    QCOMPARE(panel.buildSearchConfig().root_path, QDir::cleanPath(folder.path()));
}

QTEST_MAIN(AdvancedSearchPanelTests)
#include "test_advanced_search_panel.moc"
