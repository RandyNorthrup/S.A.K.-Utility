// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_combo_add_entry.cpp
/// @brief A drop-down's "Add" action as its top entry (owner, 2026-11-19): above a separator,
/// drawn as an action, never the chosen value, run when chosen with the choice kept or the new
/// item chosen, and still there after the combo is cleared and refilled.

#include "sak/combo_add_entry.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QFont>
#include <QListView>
#include <QProcess>
#include <QSignalSpy>
#include <QStringList>
#include <QtTest/QtTest>
#include <QWheelEvent>

#include <cstddef>
#include <cstring>
#include <memory>
#include <new>

#include <windows.h>

using sak::ui::ComboAddEntry;

namespace {

const QString kAddText = QStringLiteral("+ Add Raw/Image...");
const QString kScanText = QStringLiteral("Scan Disks...");
const QStringList kValues{QStringLiteral("C:"), QStringLiteral("D:"), QStringLiteral("E:")};

bool isSeparator(const QComboBox& combo, int index) {
    return combo.itemData(index, Qt::AccessibleDescriptionRole).toString() ==
           QStringLiteral("separator");
}

constexpr auto kChildSwitch = "--combo-add-entry-child";
constexpr auto kDestroyRoute = "destroy-with-a-freed-view-tripwire";
constexpr int kChildArgumentCount = 3;
constexpr int kChildUnknownRoute = 71;
constexpr int kChildTimeoutMs = 60'000;
/// What a freed tripwire view is filled with: read as a pointer, it points nowhere (it is not a
/// canonical x64 address), so any read through the freed view faults.
constexpr unsigned char kFreedViewByte = 0xDD;

/// A list view whose freed memory faults on every read through it. Freed, it is filled with
/// kFreedViewByte and kept, never handed back to the heap: a block back on the heap may be reused
/// and read as valid again, which is why a read through a freed view crashed only now and then.
class FreedViewTripwire final : public QListView {
public:
    using QListView::QListView;

    static void* operator new(std::size_t size) { return ::operator new(size); }

    static void operator delete(void* block, std::size_t size) noexcept {
        // Kept, deliberately: this runs only in the child process, which exits right after.
        std::memset(block, kFreedViewByte, size);
    }
};

/// The child: a combo with an entry on a tripwire view, destroyed. Exit code 0 means nothing read
/// the view once it was freed; a read faults, and the child ends with the fault's code.
int destroyWithAFreedViewTripwire() {
    // A fault is the failure this child reports; keep Windows' fault UI out of the suite.
    ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    auto* combo = new QComboBox;
    combo->setView(new FreedViewTripwire);
    combo->addItems(kValues);
    ComboAddEntry::install(combo, kAddText, [] {});
    delete combo;
    return 0;
}

}  // namespace

class ComboAddEntryTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void entryIsOnTopAboveASeparator();
    void entryIsDrawnAsAnAction();
    void furtherActionsGoAboveTheSeparator();
    void keysAndWheelPassOverTheEntry();
    void entrySetInCodeGivesThePreviousChoiceBack();
    void clickingTheEntryRunsTheAddAndKeepsTheChoice();
    void returnOnTheEntryRunsTheAdd();
    void anAddedItemCanBeChosen();
    void survivesClearAndAddItems();
    void survivesClearAlone();
    void destroyingTheComboReadsNoFreedView();

private:
    /// The list shown, and the point at the middle of @p row in its viewport.
    QPoint openListAt(int row);

    std::unique_ptr<QComboBox> m_combo;
    ComboAddEntry* m_entry = nullptr;
    int m_adds = 0;
    /// Every index currentIndexChanged gave, and whether it was an action's row then.
    struct Choice {
        int index = -1;
        bool action = false;
    };
    QList<Choice> m_chosen;

    void checkNoActionWasChosen() const;
};

void ComboAddEntryTests::init() {
    m_combo = std::make_unique<QComboBox>();
    m_combo->addItems(kValues);
    m_adds = 0;
    m_chosen.clear();
    // Connected first, so the install itself is heard.
    connect(m_combo.get(), &QComboBox::currentIndexChanged, this, [this](int index) {
        m_chosen.append(
            Choice{.index = index, .action = m_entry != nullptr && m_entry->isActionRow(index)});
    });
    m_entry = ComboAddEntry::install(m_combo.get(), kAddText, [this]() { ++m_adds; });
}

void ComboAddEntryTests::checkNoActionWasChosen() const {
    for (const Choice& choice : m_chosen) {
        QVERIFY2(!choice.action, qPrintable(QStringLiteral("index %1").arg(choice.index)));
    }
}

void ComboAddEntryTests::cleanup() {
    m_entry = nullptr;
    m_combo.reset();
}

QPoint ComboAddEntryTests::openListAt(int row) {
    m_combo->show();
    if (!QTest::qWaitForWindowExposed(m_combo.get())) {
        return {};
    }
    m_combo->showPopup();
    QAbstractItemView* view = m_combo->view();
    if (!QTest::qWaitFor([view]() { return view->isVisible(); })) {
        return {};
    }
    return view->visualRect(m_combo->model()->index(row, 0)).center();
}

void ComboAddEntryTests::entryIsOnTopAboveASeparator() {
    QCOMPARE(ComboAddEntry::of(m_combo.get()), m_entry);
    QCOMPARE(m_combo->count(), static_cast<int>(kValues.size()) + 2);
    QCOMPARE(m_combo->itemText(0), kAddText);
    QVERIFY(isSeparator(*m_combo, 1));
    QCOMPARE(m_entry->firstValueIndex(), 2);
    QCOMPARE(m_combo->itemText(2), kValues.front());
    QVERIFY(m_entry->isActionRow(0) && m_entry->isActionRow(1));
    QVERIFY(!m_entry->isActionRow(2));
    // The combo's choice is the value it had, moved under the entry, and nothing was signalled.
    QCOMPARE(m_combo->currentText(), kValues.front());
    QVERIFY(m_chosen.isEmpty());
}

void ComboAddEntryTests::entryIsDrawnAsAnAction() {
    const QFont action = m_combo->itemData(0, Qt::FontRole).value<QFont>();
    QVERIFY2(action.weight() > m_combo->font().weight(), "the entry reads as one more value");
}

void ComboAddEntryTests::furtherActionsGoAboveTheSeparator() {
    int scans = 0;
    m_entry->addAction(kScanText, [&scans]() { ++scans; });
    QCOMPARE(m_combo->itemText(0), kAddText);
    QCOMPARE(m_combo->itemText(1), kScanText);
    QVERIFY(isSeparator(*m_combo, 2));
    QCOMPARE(m_entry->firstValueIndex(), 3);
    QCOMPARE(m_combo->currentText(), kValues.front());

    const QPoint scan = openListAt(1);
    QVERIFY(!scan.isNull());
    QTest::mouseClick(m_combo->view()->viewport(), Qt::LeftButton, {}, scan);
    QTRY_COMPARE(scans, 1);
    QCOMPARE(m_adds, 0);
}

void ComboAddEntryTests::keysAndWheelPassOverTheEntry() {
    m_combo->setCurrentIndex(m_entry->firstValueIndex());
    m_chosen.clear();
    for (const Qt::Key key : {Qt::Key_Up, Qt::Key_Home, Qt::Key_PageUp}) {
        QTest::keyClick(m_combo.get(), key);
        QCOMPARE(m_combo->currentText(), kValues.front());
    }
    QWheelEvent up(QPointF(1, 1),
                   QPointF(1, 1),
                   QPoint(),
                   QPoint(0, QWheelEvent::DefaultDeltasPerStep),
                   Qt::NoButton,
                   Qt::NoModifier,
                   Qt::NoScrollPhase,
                   false);
    QApplication::sendEvent(m_combo.get(), &up);
    QCOMPARE(m_combo->currentText(), kValues.front());
    QTest::keyClick(m_combo.get(), Qt::Key_Down);
    QCOMPARE(m_combo->currentText(), kValues.at(1));
    checkNoActionWasChosen();
    QCOMPARE(m_adds, 0);
}

void ComboAddEntryTests::entrySetInCodeGivesThePreviousChoiceBack() {
    m_combo->setCurrentIndex(m_entry->firstValueIndex() + 1);
    m_combo->setCurrentIndex(0);
    QCOMPARE(m_combo->currentText(), kValues.at(1));
    m_combo->setCurrentIndex(1);
    QCOMPARE(m_combo->currentText(), kValues.at(1));
    QCOMPARE(m_adds, 0);
}

void ComboAddEntryTests::clickingTheEntryRunsTheAddAndKeepsTheChoice() {
    m_combo->setCurrentIndex(m_entry->firstValueIndex() + 1);
    m_chosen.clear();
    const QPoint entry = openListAt(0);
    QVERIFY(!entry.isNull());
    QTest::mouseClick(m_combo->view()->viewport(), Qt::LeftButton, {}, entry);
    QTRY_COMPARE(m_adds, 1);
    QVERIFY(!m_combo->view()->isVisible());
    QCOMPARE(m_combo->currentText(), kValues.at(1));
    QVERIFY2(m_chosen.isEmpty(), "the choice changed, if only for a moment");
    // While the list is closed again, the entry is no row a key can reach.
    QVERIFY(!(m_combo->model()->flags(m_combo->model()->index(0, 0)) & Qt::ItemIsEnabled));
}

void ComboAddEntryTests::returnOnTheEntryRunsTheAdd() {
    QVERIFY(!openListAt(0).isNull());
    QAbstractItemView* view = m_combo->view();
    view->setCurrentIndex(m_combo->model()->index(0, 0));
    QCOMPARE(view->currentIndex().row(), 0);
    QTest::keyClick(view, Qt::Key_Return);
    QTRY_COMPARE(m_adds, 1);
    QCOMPARE(m_combo->currentText(), kValues.front());
    QVERIFY(m_chosen.isEmpty());
}

void ComboAddEntryTests::anAddedItemCanBeChosen() {
    QComboBox combo;
    combo.addItems(kValues);
    const QString added = QStringLiteral("disk.img");
    const ComboAddEntry* entry = ComboAddEntry::install(&combo, kAddText, [&combo, &added]() {
        combo.addItem(added);
        combo.setCurrentIndex(combo.count() - 1);
    });
    combo.show();
    QVERIFY(QTest::qWaitForWindowExposed(&combo));
    combo.showPopup();
    QTRY_VERIFY(combo.view()->isVisible());
    const QPoint point = combo.view()->visualRect(combo.model()->index(0, 0)).center();
    QTest::mouseClick(combo.view()->viewport(), Qt::LeftButton, {}, point);
    QTRY_COMPARE(combo.currentText(), added);
    QCOMPARE(combo.itemText(0), kAddText);
    QCOMPARE(combo.count(), entry->firstValueIndex() + static_cast<int>(kValues.size()) + 1);
}

void ComboAddEntryTests::survivesClearAndAddItems() {
    m_combo->clear();
    m_combo->addItems({QStringLiteral("F:"), QStringLiteral("G:")});
    QCOMPARE(m_combo->itemText(0), kAddText);
    QVERIFY(isSeparator(*m_combo, 1));
    QCOMPARE(m_combo->itemText(2), QStringLiteral("F:"));
    QCOMPARE(m_combo->count(), 4);
    QCOMPARE(m_combo->currentIndex(), m_entry->firstValueIndex());
    QCOMPARE(m_combo->currentText(), QStringLiteral("F:"));
    checkNoActionWasChosen();
    // Once more, the queued check after clear() finding them in place.
    QCoreApplication::processEvents();
    QCOMPARE(m_combo->count(), 4);
}

void ComboAddEntryTests::survivesClearAlone() {
    m_combo->clear();
    QTRY_COMPARE(m_combo->count(), 2);
    QCOMPARE(m_combo->itemText(0), kAddText);
    QVERIFY(isSeparator(*m_combo, 1));
    QCOMPARE(m_combo->currentIndex(), -1);
    // The first value put under the entry is chosen, as Qt chooses the first item of an empty
    // combo.
    m_combo->addItem(QStringLiteral("H:"));
    QCOMPARE(m_combo->currentText(), QStringLiteral("H:"));
    QVERIFY(!m_chosen.isEmpty());
    QCOMPARE(m_chosen.last().index, m_entry->firstValueIndex());
}

/// Qt frees the list's view while the combo is destroyed, and then still sends the list's popup
/// window its Destroy event, which the entry filters (2026-11-29: a run crashed in
/// QAbstractScrollArea::viewport as a test's combo was destroyed; read through a freed view, the
/// entry crashed only when the heap had reused the block). In a child process, on a view that
/// faults on any read once freed, so a read is a crash every time, reported here as its code.
void ComboAddEntryTests::destroyingTheComboReadsNoFreedView() {
    QProcess child;
    child.setProcessChannelMode(QProcess::ForwardedChannels);
    child.start(QCoreApplication::applicationFilePath(),
                {QString::fromLatin1(kChildSwitch), QString::fromLatin1(kDestroyRoute)});
    QVERIFY2(child.waitForFinished(kChildTimeoutMs), "the child never finished");
    // 0xc0000005 is an access violation: the freed view was read.
    const QString exit_code =
        QStringLiteral("0x%1").arg(static_cast<quint32>(child.exitCode()), 8, 16, QLatin1Char('0'));
    QCOMPARE(exit_code, QStringLiteral("0x00000000"));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
}

int main(int argc, char* argv[]) {
    const QApplication application(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    if (arguments.size() == kChildArgumentCount && arguments.at(1) == QLatin1String(kChildSwitch)) {
        return arguments.at(2) == QLatin1String(kDestroyRoute) ? destroyWithAFreedViewTripwire()
                                                               : kChildUnknownRoute;
    }
    ComboAddEntryTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "test_combo_add_entry.moc"
