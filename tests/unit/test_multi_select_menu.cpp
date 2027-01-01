// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_multi_select_menu.cpp
/// @brief A multi-select menu (sak::MultiSelectMenu) stays open while its check boxes are
///        toggled, closes on Esc, a click outside or its button, and its button counts what is
///        checked.

#include "sak/multi_select_menu.h"
#include "sak/style_constants.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QMenu>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWidget>

namespace {

constexpr int kWindowWidth = 400;
constexpr int kWindowHeight = 300;

/// Clicks @p action in the open @p menu as the mouse does.
void clickEntry(QMenu& menu, QAction* action) {
    QTest::mouseClick(&menu, Qt::LeftButton, {}, menu.actionGeometry(action).center());
}

}  // namespace

class MultiSelectMenuTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void togglingAnEntryKeepsTheMenuOpen();
    void escapeAndACommandCloseIt();
    void anExclusiveChoiceStillCloses();
    void theButtonCountsWhatIsChecked();
    void theButtonOpensAndClosesIt();
    void theThemeDrawsItsCheckBoxes();

private:
    QWidget* m_window{nullptr};
    QPushButton* m_button{nullptr};
    QMenu* m_menu{nullptr};
    QAction* m_first{nullptr};
    QAction* m_second{nullptr};
    QAction* m_command{nullptr};
};

void MultiSelectMenuTests::init() {
    m_window = new QWidget();
    m_window->resize(kWindowWidth, kWindowHeight);
    auto* layout = new QVBoxLayout(m_window);
    m_button = new QPushButton(QStringLiteral("Patterns"), m_window);
    layout->addWidget(m_button);
    layout->addStretch();
    m_menu = new QMenu(m_window);
    m_first = m_menu->addAction(QStringLiteral("Email addresses"));
    m_first->setCheckable(true);
    m_second = m_menu->addAction(QStringLiteral("Phone numbers"));
    m_second->setCheckable(true);
    m_menu->addSeparator();
    m_command = m_menu->addAction(QStringLiteral("Clear All"));
    sak::MultiSelectMenu::attach(m_menu)->bindButton(m_button, QStringLiteral("Patterns"));
    m_window->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_window));
}

void MultiSelectMenuTests::cleanup() {
    delete m_window;
    m_window = nullptr;
}

// Owner (2026-11-20): the Regex Patterns menu closed on every tick, so choosing three patterns
// meant opening it three times.
void MultiSelectMenuTests::togglingAnEntryKeepsTheMenuOpen() {
    m_menu->popup(m_button->mapToGlobal(QPoint(0, m_button->height())));
    QTRY_VERIFY(m_menu->isVisible());
    QSignalSpy toggled(m_first, &QAction::toggled);

    clickEntry(*m_menu, m_first);
    QVERIFY2(m_menu->isVisible(), "a click on a check box closed the menu");
    QVERIFY(m_first->isChecked());
    QCOMPARE(toggled.size(), 1);
    clickEntry(*m_menu, m_second);
    QVERIFY(m_menu->isVisible());
    QVERIFY(m_second->isChecked());
    clickEntry(*m_menu, m_first);
    QVERIFY(m_menu->isVisible());
    QVERIFY(!m_first->isChecked());

    // The keyboard too: Return or Space on the highlighted entry toggles it in place.
    m_menu->setActiveAction(m_first);
    QTest::keyClick(m_menu, Qt::Key_Return);
    QVERIFY(m_menu->isVisible());
    QVERIFY(m_first->isChecked());
    QTest::keyClick(m_menu, Qt::Key_Space);
    QVERIFY(m_menu->isVisible());
    QVERIFY(!m_first->isChecked());
    m_menu->hide();
}

void MultiSelectMenuTests::escapeAndACommandCloseIt() {
    m_menu->popup(m_button->mapToGlobal(QPoint(0, m_button->height())));
    QTRY_VERIFY(m_menu->isVisible());
    QTest::keyClick(m_menu, Qt::Key_Escape);
    QTRY_VERIFY(!m_menu->isVisible());

    m_menu->popup(m_button->mapToGlobal(QPoint(0, m_button->height())));
    QTRY_VERIFY(m_menu->isVisible());
    QSignalSpy triggered(m_command, &QAction::triggered);
    clickEntry(*m_menu, m_command);
    QTRY_VERIFY(!m_menu->isVisible());
    QCOMPARE(triggered.size(), 1);
}

// A radio group in a menu is one choice, not several: choosing closes the menu as before.
void MultiSelectMenuTests::anExclusiveChoiceStillCloses() {
    auto* group = new QActionGroup(m_menu);
    group->setExclusive(true);
    QAction* choice = m_menu->addAction(QStringLiteral("Newest first"));
    choice->setCheckable(true);
    group->addAction(choice);
    m_menu->popup(m_button->mapToGlobal(QPoint(0, m_button->height())));
    QTRY_VERIFY(m_menu->isVisible());
    clickEntry(*m_menu, choice);
    QTRY_VERIFY(!m_menu->isVisible());
    QVERIFY(choice->isChecked());
}

// "Regex Patterns (2)" while two are checked, "Regex Patterns" while none are.
void MultiSelectMenuTests::theButtonCountsWhatIsChecked() {
    QCOMPARE(m_button->text(), QStringLiteral("Patterns"));
    m_first->setChecked(true);
    QCOMPARE(m_button->text(), QStringLiteral("Patterns (1)"));
    m_second->setChecked(true);
    QCOMPARE(m_button->text(), QStringLiteral("Patterns (2)"));
    QAction* later = m_menu->addAction(QStringLiteral("Dates"));
    later->setCheckable(true);
    later->setChecked(true);
    QCOMPARE(m_button->text(), QStringLiteral("Patterns (3)"));
    m_first->setChecked(false);
    m_second->setChecked(false);
    later->setChecked(false);
    QCOMPARE(m_button->text(), QStringLiteral("Patterns"));
    QCOMPARE(sak::MultiSelectMenu::countedLabel(QStringLiteral("Columns"), 0),
             QStringLiteral("Columns"));
}

// The button opens the menu under it and, while it is open, closes it; the press that closes it
// does not reach the button as well, which would open it again at once.
void MultiSelectMenuTests::theButtonOpensAndClosesIt() {
    m_button->click();
    QTRY_VERIFY(m_menu->isVisible());
    m_button->click();
    QTRY_VERIFY(!m_menu->isVisible());

    m_button->click();
    QTRY_VERIFY(m_menu->isVisible());
    const QPoint on_button =
        m_menu->mapFromGlobal(m_button->mapToGlobal(m_button->rect().center()));
    QTest::mousePress(m_menu, Qt::LeftButton, {}, on_button);
    QTRY_VERIFY(!m_menu->isVisible());
    QVERIFY2(m_menu->testAttribute(Qt::WA_NoMouseReplay),
             "the press on the button that closed the menu would reach the button too");
    m_button->click();
    QTRY_VERIFY(m_menu->isVisible());
    QVERIFY(!m_menu->testAttribute(Qt::WA_NoMouseReplay));
    m_menu->hide();
}

// Every entry shows a check box, empty when off: the theme's rule for a menu that carries the
// property, the same box as a QCheckBox's.
void MultiSelectMenuTests::theThemeDrawsItsCheckBoxes() {
    QVERIFY(m_menu->property(sak::kMultiSelectMenuProperty).toBool());
    const QString rule =
        QStringLiteral("QMenu[%1=\"true\"]::indicator").arg(sak::kMultiSelectMenuProperty);
    const QString sheet = QString::fromLatin1(sak::ui::kWindows11ThemeIndicatorStyles);
    QVERIFY2(sheet.contains(rule + QStringLiteral(" {")), qPrintable(rule));
    QVERIFY2(sheet.contains(rule + QStringLiteral(":checked {")), qPrintable(rule));
    QCOMPARE(sak::MultiSelectMenu::find(m_menu), sak::MultiSelectMenu::attach(m_menu));
}

QTEST_MAIN(MultiSelectMenuTests)
#include "test_multi_select_menu.moc"
