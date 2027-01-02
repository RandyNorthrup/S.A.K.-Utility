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
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTimer>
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
    void aSearchCountsInWords();
    void aResultsPathKeepsItsFileName();
    void searchingIsNotSaidOverTheResults();
    void theMatchCountLeavesNoGapWhenThereIsNone();
    // The results said "No matches found." before any search (screen check, 2027-01-01).
    void theResultsSayNothingWasFoundOnlyAfterASearch() {
        sak::AdvancedSearchPanel panel;
        QVERIFY2(panel.m_results_empty->overlayText().startsWith(
                     QStringLiteral("Enter what to look for")),
                 qPrintable(panel.m_results_empty->overlayText()));
        panel.onSearchFinished(0, 0, true);
        QVERIFY(panel.m_results_empty->isOverlayVisible());
        QCOMPARE(panel.m_results_empty->overlayText(), QStringLiteral("No matches found"));
    }
    // The panes' headings and buttons touched the dividers (screen check, 2027-01-01).
    void thePanesStandOffTheirDividers() {
        const sak::AdvancedSearchPanel panel;
        const QSplitter* splitter = panel.m_splitter;
        QCOMPARE(splitter->count(), 3);
        for (int divider = 1; divider < splitter->count(); ++divider) {
            QCOMPARE(splitter->widget(divider - 1)->layout()->contentsMargins().right(),
                     sak::ui::kSpacingMedium);
            QCOMPARE(splitter->widget(divider)->layout()->contentsMargins().left(),
                     sak::ui::kSpacingMedium);
        }
    }
    // The dialog the gear opens was "Search Preferences"; every other one is "... Settings"
    // (screen check, 2027-01-01).
    void theGearsDialogIsNamedSettings() {
        sak::AdvancedSearchPanel panel;
        QString title;
        QTimer::singleShot(0, &panel, [&title]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (dialog != nullptr) {
                title = dialog->windowTitle();
                dialog->reject();
            }
        });
        panel.onPreferencesClicked();
        QCOMPARE(title, QStringLiteral("Advanced Search Settings"));
    }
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

    // With nothing picked in the tree the location is the folder to search: a folder typed there
    // had to be clicked again in the tree, or Search said no directory was selected.
    panel.m_file_explorer->setCurrentItem(nullptr);
    QCOMPARE(panel.buildSearchConfig().root_path, QDir::cleanPath(folder.path()));
    location->setLocation(QString());
    panel.m_file_explorer->setCurrentItem(nullptr);
    QVERIFY(panel.buildSearchConfig().root_path.isEmpty());
}

// "Found 1 matches in 1 files".
void AdvancedSearchPanelTests::aSearchCountsInWords() {
    sak::AdvancedSearchPanel panel;
    QSignalSpy status(&panel, &sak::AdvancedSearchPanel::statusMessage);
    panel.onSearchFinished(1, 1, true);
    QCOMPARE(status.last().at(0).toString(), QStringLiteral("Found 1 match in 1 file"));
    panel.onSearchFinished(3, 2, true);
    QCOMPARE(status.last().at(0).toString(), QStringLiteral("Found 3 matches in 2 files"));
}

// The paths were cut at the end, so every file of a folder read the same, and sorting turned their
// backslashes into slashes (screen check, 2027-01-01).
void AdvancedSearchPanelTests::aResultsPathKeepsItsFileName() {
    sak::AdvancedSearchPanel panel;
    QCOMPARE(panel.m_results_tree->textElideMode(), Qt::ElideMiddle);
    sak::SearchMatch match;
    match.file_path = QStringLiteral("C:/SAK-Samples/Docs/report.txt");
    match.line_number = 1;
    panel.onResultsReceived({match, match});
    const auto check = [&panel]() {
        QCOMPARE(panel.m_results_tree->topLevelItemCount(), 1);
        const QTreeWidgetItem* row = panel.m_results_tree->topLevelItem(0);
        QCOMPARE(row->text(0), QStringLiteral("C:\\SAK-Samples\\Docs\\report.txt  (2)"));
        QCOMPARE(row->toolTip(0), QStringLiteral("C:\\SAK-Samples\\Docs\\report.txt"));
    };
    check();
    for (int order = 1; order < panel.m_sort_combo->count(); ++order) {
        panel.m_sort_combo->setCurrentIndex(order);
        check();
    }
}

// "Searching..." was printed across the rows as they came in (screen check, 2027-01-01).
void AdvancedSearchPanelTests::searchingIsNotSaidOverTheResults() {
    sak::AdvancedSearchPanel panel;
    panel.onSearchStarted(QStringLiteral("report"));
    QVERIFY(panel.m_results_empty->isOverlayVisible());
    QCOMPARE(panel.m_results_empty->overlayText(), QStringLiteral("Searching..."));
    sak::SearchMatch match;
    match.file_path = QStringLiteral("C:/SAK-Samples/Docs/report.txt");
    panel.onResultsReceived({match});
    QVERIFY(!panel.m_results_empty->isOverlayVisible());
}

// The preview's two arrows stood apart around an empty label (screen check, 2027-01-01).
void AdvancedSearchPanelTests::theMatchCountLeavesNoGapWhenThereIsNone() {
    sak::AdvancedSearchPanel panel;
    QVERIFY(panel.m_match_counter_label->isHidden());
    sak::SearchMatch match;
    match.file_path = QStringLiteral("C:/SAK-Samples/Docs/report.txt");
    panel.m_current_matches = {match, match};
    panel.m_current_match_index = 0;
    panel.updateMatchCounter();
    QVERIFY(!panel.m_match_counter_label->isHidden());
    QVERIFY(!panel.m_match_counter_label->text().isEmpty());
    panel.m_current_matches.clear();
    panel.updateMatchCounter();
    QVERIFY(panel.m_match_counter_label->isHidden());
}

QTEST_MAIN(AdvancedSearchPanelTests)
#include "test_advanced_search_panel.moc"
