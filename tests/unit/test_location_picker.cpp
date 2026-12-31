// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_location_picker.cpp
/// @brief The location row of File Organizer, Duplicate Finder and Advanced Search
///        (sak::LocationPicker): its actions at the top of its list (sak::ui::ComboAddEntry, chosen
///        with a click in the open list as the technician does), the quick targets read again
///        as the list opens without holding the window, typed paths, and every case of the
///        target list it replaced (OrganizerPanel::currentTargetForCombo).

#include "sak/combo_add_entry.h"
#include "sak/location_picker.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QLineEdit>
#include <QMutex>
#include <QMutexLocker>
#include <QPushButton>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <atomic>
#include <memory>
#include <optional>
#include <tuple>

namespace {

/// How long a held fake source waits to be released before it gives up, so a failed test ends
/// instead of leaving a thread waiting.
constexpr int kHeldSourceWaitMs = 10'000;

sak::FileManagementTarget localTarget(const QString& root,
                                      const QString& id,
                                      const QString& label) {
    sak::FileManagementTarget target = sak::FileManagementFileSystemBridge::localTarget(root);
    target.id = id;
    target.label = label;
    return target;
}

/// A disk partition that is not a Windows file system, as a scan lists one.
sak::FileManagementTarget rawTarget(const QString& id, const QString& label) {
    sak::FileManagementTarget target;
    target.id = id;
    target.label = label;
    target.root_path = QStringLiteral("disk:9:partition:%1").arg(id);
    target.file_system = QStringLiteral("ext4");
    target.kind = sak::FileManagementTargetKind::Partition;
    target.local_file_system = false;
    target.can_organize = false;
    target.blockers = {QStringLiteral("ext4 is read-only here")};
    return target;
}

/// What the fake sources return and how often they were asked. The quick source can be held
/// until the test releases it, to show that opening the list does not wait for it.
struct FakeSourceState {
    QMutex mutex;
    QVector<sak::FileManagementTarget> fast;
    sak::LocationScanResult scan;
    std::optional<sak::FileManagementTarget> manual;
    std::atomic<int> fast_calls{0};
    std::atomic<int> scan_calls{0};
    std::atomic<int> manual_calls{0};
    std::atomic<bool> hold_fast{false};
    QSemaphore release_fast;

    void setFast(const QVector<sak::FileManagementTarget>& targets) {
        const QMutexLocker lock(&mutex);
        fast = targets;
    }
};

sak::LocationPickerSources fakeSources(const std::shared_ptr<FakeSourceState>& state) {
    sak::LocationPickerSources sources;
    sources.fast_targets = [state] {
        ++state->fast_calls;
        if (state->hold_fast) {
            std::ignore = state->release_fast.tryAcquire(1, kHeldSourceWaitMs);
        }
        const QMutexLocker lock(&state->mutex);
        return state->fast;
    };
    sources.scan_targets = [state] {
        ++state->scan_calls;
        const QMutexLocker lock(&state->mutex);
        return state->scan;
    };
    sources.add_manual_target = [state](QWidget* /*parent*/) {
        ++state->manual_calls;
        return state->manual;
    };
    return sources;
}

/// Chooses row @p row of the picker's list with a click in the open list, as the technician does.
/// The picker must be shown.
void clickRowInTheOpenList(sak::LocationPicker& picker, int row) {
    QComboBox* box = picker.box();
    box->showPopup();
    QAbstractItemView* view = box->view();
    QVERIFY(QTest::qWaitFor([view] { return view->isVisible(); }));
    const QPoint at = view->visualRect(box->model()->index(row, 0)).center();
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, at);
}

QString native(const QString& path) {
    return QDir::toNativeSeparators(path);
}

}  // namespace

class LocationPickerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void theActionsComeFirstWithASeparatorUnderThem();
    void choosingAnActionRunsItAndLeavesTheLocation();
    void anActionSetInCodeLeavesATypedLocation();
    void steppingWithTheKeysRunsNoAction();
    void openingTheListReadsTheQuickTargetsWithoutWaiting();
    void aScanAddsWhatItFoundAndSaysWhenItMissedSome();
    void anAddedRawTargetIsChosenAndStaysListed();
    void aTypedPathNamesTheTargetItIsOn();
    void everyCaseOfTheTargetListIsKept();
    void browseIsForFoldersOnThisPc();

private:
    QTemporaryDir m_root;
    QTemporaryDir m_elsewhere;
};

void LocationPickerTests::initTestCase() {
    QVERIFY(m_root.isValid());
    QVERIFY(m_elsewhere.isValid());
    QVERIFY(QDir(m_root.path()).mkpath(QStringLiteral("home/docs")));
}

// Owner (2026-11-20) and the UI standard's drop-down actions (section 10): the actions are the
// list's top entries, "+ Add raw disk or image..." and under it "Scan disks...", a separator under
// them, then the targets. They are sak::ui::ComboAddEntry's, the one mechanism, and stay on top
// when the targets are listed again.
void LocationPickerTests::theActionsComeFirstWithASeparatorUnderThem() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const auto first = localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A"));
    picker.setFastTargets({first});
    QComboBox* box = picker.box();
    const sak::ui::ComboAddEntry* actions = sak::ui::ComboAddEntry::of(box);
    QVERIFY2(actions != nullptr, "the picker's actions are not the shared drop-down actions");
    QCOMPARE(actions->actionCount(), 2);
    QCOMPARE(actions->firstValueIndex(), 3);
    QCOMPARE(box->itemText(0), QStringLiteral("+ Add raw disk or image..."));
    QCOMPARE(picker.entryAt(0), sak::LocationPicker::Entry::AddRawOrImage);
    QCOMPARE(box->itemText(1), QStringLiteral("Scan disks..."));
    QCOMPARE(picker.entryAt(1), sak::LocationPicker::Entry::ScanDisks);
    QCOMPARE(box->itemData(2, Qt::AccessibleDescriptionRole).toString(),
             QStringLiteral("separator"));
    QCOMPARE(picker.entryAt(2), sak::LocationPicker::Entry::None);
    QCOMPARE(picker.rowOf(sak::LocationPicker::Entry::Target), 3);
    QCOMPARE(box->itemText(3), QStringLiteral("A"));
    QCOMPARE(box->count(), 4);
    // Listed again with one more target: the actions and the separator stay where they were.
    picker.setFastTargets(
        {first, localTarget(m_elsewhere.path(), QStringLiteral("b"), QStringLiteral("B"))});
    QCOMPARE(box->itemText(0), QStringLiteral("+ Add raw disk or image..."));
    QCOMPARE(box->itemText(1), QStringLiteral("Scan disks..."));
    QCOMPARE(picker.entryAt(2), sak::LocationPicker::Entry::None);
    QCOMPARE(picker.rowOf(sak::LocationPicker::Entry::Target), actions->firstValueIndex());
    QCOMPARE(box->count(), 5);
    // One row, the field and Browse, and no Refresh button: opening the list refreshes it.
    QCOMPARE(picker.findChildren<QPushButton*>().size(), 1);
    QCOMPARE(picker.browseButton()->parentWidget(), &picker);
}

void LocationPickerTests::choosingAnActionRunsItAndLeavesTheLocation() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const auto first = localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A"));
    state->setFast({first});
    picker.setFastTargets({first});
    picker.show();
    QVERIFY(QTest::qWaitForWindowExposed(&picker));
    const QString location = picker.location();
    QCOMPARE(location, native(m_root.path()));
    QSignalSpy changed(&picker, &sak::LocationPicker::locationChanged);

    clickRowInTheOpenList(picker, picker.rowOf(sak::LocationPicker::Entry::AddRawOrImage));
    QTRY_COMPARE(state->manual_calls.load(), 1);
    QTRY_VERIFY2(!picker.box()->view()->isVisible(), "the list stayed open after an action");
    clickRowInTheOpenList(picker, picker.rowOf(sak::LocationPicker::Entry::ScanDisks));
    QTRY_COMPARE(state->scan_calls.load(), 1);
    QTRY_VERIFY(!picker.isScanning());
    QTRY_VERIFY(!picker.isRefreshing());

    // Neither action is left as the chosen value: the box shows the location it had.
    QCOMPARE(picker.location(), location);
    QCOMPARE(picker.box()->currentText(), location);
    QCOMPARE(picker.entryAt(picker.box()->currentIndex()), sak::LocationPicker::Entry::Target);
    QCOMPARE(picker.currentTarget().id, first.id);
    QVERIFY2(changed.isEmpty(), "an action changed the location");
}

// An action set as the box's row in code (Return on its text typed in the box selects it): the
// location typed before stays, though it is no row of the list, and the action does not run.
void LocationPickerTests::anActionSetInCodeLeavesATypedLocation() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const auto first = localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A"));
    picker.setFastTargets({first});
    const QString typed = native(m_elsewhere.path());
    picker.setLocation(typed);
    QCOMPARE(picker.location(), typed);
    for (const auto action :
         {sak::LocationPicker::Entry::ScanDisks, sak::LocationPicker::Entry::AddRawOrImage}) {
        picker.box()->setCurrentIndex(picker.rowOf(action));
        QCOMPARE(picker.location(), typed);
        QCOMPARE(picker.box()->currentText(), typed);
        QVERIFY(picker.currentTarget().id != first.id);
        QVERIFY(picker.box()->currentIndex() < 0);
    }
    QCoreApplication::processEvents();
    QCOMPARE(state->scan_calls.load(), 0);
    QCOMPARE(state->manual_calls.load(), 0);
}

// Up and Down on the closed box stepped through the list, actions included, and ran the one they
// reached. The keys step through the closed box's values only: its action rows are disabled while
// the list is closed (ComboAddEntry), so a step passes over them without reaching one, even for a
// moment, and none runs.
void LocationPickerTests::steppingWithTheKeysRunsNoAction() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const auto first = localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A"));
    state->setFast({first});
    picker.setFastTargets({first});
    picker.show();
    QVERIFY(QTest::qWaitForWindowExposed(&picker));
    QComboBox* box = picker.box();
    const sak::ui::ComboAddEntry* actions = sak::ui::ComboAddEntry::of(box);
    QVERIFY(actions != nullptr);
    const int target_row = picker.rowOf(sak::LocationPicker::Entry::Target);
    QCOMPARE(box->currentIndex(), target_row);
    const QString location = picker.location();
    QSignalSpy reached(box, &QComboBox::currentIndexChanged);
    QSignalSpy shown(box, &QComboBox::editTextChanged);
    // Up and Page Up from the one target lead over the separator to the actions above it.
    for (const Qt::Key key : {Qt::Key_Up,
                              Qt::Key_Up,
                              Qt::Key_PageUp,
                              Qt::Key_Up,
                              Qt::Key_Down,
                              Qt::Key_PageDown,
                              Qt::Key_Up}) {
        QTest::keyClick(box, key);
        QVERIFY2(!box->view()->isVisible(), "a step opened the list");
    }
    QCoreApplication::processEvents();
    for (qsizetype i = 0; i < reached.size(); ++i) {
        const int row = reached.at(i).at(0).toInt();
        QVERIFY2(
            !actions->isActionRow(row),
            qPrintable(
                QStringLiteral("a step reached row %1, \"%2\"").arg(row).arg(box->itemText(row))));
    }
    for (qsizetype i = 0; i < shown.size(); ++i) {
        const QString text = shown.at(i).at(0).toString();
        for (int row = 0; row < actions->actionCount(); ++row) {
            QVERIFY2(text != box->itemText(row), qPrintable(text));
        }
    }
    QCOMPARE(state->manual_calls.load(), 0);
    QCOMPARE(state->scan_calls.load(), 0);
    QCOMPARE(box->currentIndex(), target_row);
    QCOMPARE(picker.entryAt(box->currentIndex()), sak::LocationPicker::Entry::Target);
    QCOMPARE(picker.location(), location);
    QCOMPARE(box->currentText(), location);
    QCOMPARE(picker.currentTarget().id, first.id);
}

// Owner (2026-11-20): no Refresh button; the quick targets are read again when the list opens,
// and the window does not wait for them.
void LocationPickerTests::openingTheListReadsTheQuickTargetsWithoutWaiting() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const auto first = localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A"));
    const auto added =
        localTarget(m_elsewhere.path(), QStringLiteral("usb"), QStringLiteral("USB (E:)"));
    picker.setFastTargets({first});
    picker.show();
    QVERIFY(QTest::qWaitForWindowExposed(&picker));

    state->setFast({first, added});
    state->hold_fast = true;
    picker.box()->showPopup();
    // showPopup has returned while the source is still held: the list opened at once.
    QTRY_COMPARE(state->fast_calls.load(), 1);
    QVERIFY(picker.isRefreshing());
    QCOMPARE(picker.targets().size(), 1);
    // Opening again while it reads asks no second time.
    picker.box()->hidePopup();
    picker.box()->showPopup();
    QCOMPARE(state->fast_calls.load(), 1);

    state->release_fast.release();
    QTRY_VERIFY(!picker.isRefreshing());
    QCOMPARE(picker.targets().size(), 2);
    QCOMPARE(picker.box()->itemText(picker.rowOf(sak::LocationPicker::Entry::Target) + 1),
             QStringLiteral("USB (E:)"));
    // The location chosen before stays chosen.
    QCOMPARE(picker.currentTarget().id, first.id);
    QCOMPARE(picker.location(), native(m_root.path()));
    picker.box()->hidePopup();
}

void LocationPickerTests::aScanAddsWhatItFoundAndSaysWhenItMissedSome() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const auto first = localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A"));
    picker.setFastTargets({first});
    // A scan lists the mounted targets too; they are not listed twice.
    state->scan = {.targets = {first, rawTarget(QStringLiteral("p2"), QStringLiteral("Disk 9 P2"))},
                   .complete = false};
    QSignalSpy status(&picker, &sak::LocationPicker::statusMessage);
    picker.scanDisks();
    QVERIFY(picker.isScanning());
    const int scan_row = picker.rowOf(sak::LocationPicker::Entry::ScanDisks);
    QCOMPARE(picker.box()->itemText(scan_row), QStringLiteral("Scanning disks..."));
    QTRY_VERIFY(!picker.isScanning());
    QCOMPARE(picker.box()->itemText(scan_row), QStringLiteral("Scan disks..."));
    QCOMPARE(picker.targets().size(), 2);
    QCOMPARE(picker.targets().at(1).id, QStringLiteral("p2"));
    QVERIFY(status.size() >= 2);
    QVERIFY2(status.last().at(0).toString().contains(QStringLiteral("some disks may be missing")),
             qPrintable(status.last().at(0).toString()));
    // What a scan found stays when the quick targets are read again.
    state->setFast({first});
    picker.refreshFastTargets();
    QTRY_VERIFY(!picker.isRefreshing());
    QCOMPARE(picker.targets().size(), 2);
}

void LocationPickerTests::anAddedRawTargetIsChosenAndStaysListed() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const auto first = localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A"));
    state->setFast({first});
    picker.setFastTargets({first});
    picker.show();
    QVERIFY(QTest::qWaitForWindowExposed(&picker));
    state->manual = rawTarget(QStringLiteral("manual"), QStringLiteral("ext4 target - disk.img"));
    clickRowInTheOpenList(picker, picker.rowOf(sak::LocationPicker::Entry::AddRawOrImage));
    QTRY_COMPARE(picker.currentTarget().id, QStringLiteral("manual"));
    QTRY_VERIFY(!picker.isRefreshing());
    QCOMPARE(picker.location(), QStringLiteral("ext4 target - disk.img"));
    QCOMPARE(picker.workingPath(), QStringLiteral("/"));
    state->setFast({first});
    picker.refreshFastTargets();
    QTRY_VERIFY(!picker.isRefreshing());
    QCOMPARE(picker.currentTarget().id, QStringLiteral("manual"));
}

// A typed path names the target it is on, the deepest one (a folder in Home is in Home), or is a
// plain local folder; a label names its target; anything else names nothing.
void LocationPickerTests::aTypedPathNamesTheTargetItIsOn() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    const QString home_root = QDir(m_root.path()).filePath(QStringLiteral("home"));
    const auto volume = localTarget(m_root.path(), QStringLiteral("volume"), QStringLiteral("V"));
    const auto home = localTarget(home_root, QStringLiteral("home"), QStringLiteral("Home (me)"));
    const auto raw = rawTarget(QStringLiteral("p3"), QStringLiteral("Disk 9 Partition 3 - ext4"));
    picker.setFastTargets({volume, home, raw});
    picker.show();
    QVERIFY(QTest::qWaitForWindowExposed(&picker));
    QLineEdit* edit = picker.box()->lineEdit();
    QSignalSpy target_changes(&picker, &sak::LocationPicker::targetChanged);

    const auto type = [edit](const QString& text) {
        edit->clear();
        QTest::keyClicks(edit, text);
    };
    const QString docs = native(QDir(home_root).filePath(QStringLiteral("docs")));
    type(docs);
    QCOMPARE(picker.currentTarget().id, QStringLiteral("home"));
    QCOMPARE(picker.location(), docs);
    QCOMPARE(picker.workingPath(), docs);
    target_changes.clear();
    QTest::keyClicks(edit, QStringLiteral("\\sub"));
    QCOMPARE(picker.currentTarget().id, QStringLiteral("home"));
    QVERIFY2(target_changes.isEmpty(), "another folder on the same target changed the target");

    type(native(QDir(m_root.path()).filePath(QStringLiteral("other"))));
    QCOMPARE(picker.currentTarget().id, QStringLiteral("volume"));
    type(native(m_root.path()).toUpper());  // Windows paths ignore case
    QCOMPARE(picker.currentTarget().id, QStringLiteral("volume"));

    type(raw.label);
    QCOMPARE(picker.currentTarget().id, raw.id);
    QCOMPARE(picker.workingPath(), QStringLiteral("/"));

    type(native(m_elsewhere.path()));
    const sak::FileManagementTarget plain = picker.currentTarget();
    QVERIFY(plain.local_file_system);
    QCOMPARE(QDir::cleanPath(plain.root_path).toLower(),
             QDir::cleanPath(m_elsewhere.path()).toLower());
    QCOMPARE(picker.workingPath(), native(m_elsewhere.path()));

    type(QStringLiteral("not a folder"));
    QVERIFY(picker.currentTarget().root_path.isEmpty());

    // resolve() is the same rule, for a caller with a list of its own.
    QCOMPARE(sak::LocationPicker::resolve(docs, {volume, home}).id, QStringLiteral("home"));
    QVERIFY(sak::LocationPicker::resolve(QStringLiteral("  "), {volume}).root_path.isEmpty());
}

// OrganizerPanel::currentTargetForCombo and the functions around it, case by case: no target
// chosen is an empty target; an index past the list (its target gone) is an empty target; a
// chosen target comes back whole; the page opens on the first target, written as Windows
// writes it; and of two targets on one root, the one chosen is the one kept.
void LocationPickerTests::everyCaseOfTheTargetListIsKept() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    QVERIFY(picker.currentTarget().root_path.isEmpty());  // nothing listed yet

    const auto home = localTarget(QDir(m_root.path()).filePath(QStringLiteral("home")),
                                  QStringLiteral("home"),
                                  QStringLiteral("Home (me)"));
    const auto raw = rawTarget(QStringLiteral("p4"), QStringLiteral("Disk 9 Partition 4 - ext4"));
    picker.setFastTargets({home, raw});
    QCOMPARE(picker.currentTarget().id, QStringLiteral("home"));
    QVERIFY2(!picker.location().contains(QLatin1Char('/')), qPrintable(picker.location()));

    picker.setLocation(QString());
    QVERIFY(picker.currentTarget().root_path.isEmpty());  // index -1

    picker.chooseTarget(1);
    const sak::FileManagementTarget chosen = picker.currentTarget();
    QCOMPARE(chosen.id, raw.id);
    QCOMPARE(chosen.blockers, raw.blockers);
    QVERIFY(!chosen.can_organize);
    QCOMPARE(picker.box()->currentIndex(), picker.rowOf(sak::LocationPicker::Entry::Target) + 1);

    picker.chooseTarget(2);  // past the list: nothing changes
    QCOMPARE(picker.currentTarget().id, raw.id);

    // The chosen target leaves the list when it is read again: its index is past the list.
    state->setFast({home});
    picker.refreshFastTargets();
    QTRY_VERIFY(!picker.isRefreshing());
    QVERIFY(picker.currentTarget().root_path.isEmpty());

    // A mounted volume and a scanned partition on the same root: the one chosen is kept.
    auto partition = localTarget(home.root_path,
                                 QStringLiteral("disk:0:partition:3"),
                                 QStringLiteral("Disk 0 P3"));
    partition.read_only = true;
    picker.setFastTargets({home, partition});
    picker.chooseTarget(1);
    QCOMPARE(picker.currentTarget().id, partition.id);
    QVERIFY(picker.currentTarget().read_only);
}

void LocationPickerTests::browseIsForFoldersOnThisPc() {
    auto state = std::make_shared<FakeSourceState>();
    sak::LocationPicker picker(fakeSources(state));
    picker.setFastTargets({localTarget(m_root.path(), QStringLiteral("a"), QStringLiteral("A")),
                           rawTarget(QStringLiteral("p5"), QStringLiteral("Disk 9 P5"))});
    QVERIFY(picker.browseButton()->isEnabled());
    picker.chooseTarget(1);
    QVERIFY(!picker.browseButton()->isEnabled());
    picker.chooseTarget(0);
    QVERIFY(picker.browseButton()->isEnabled());
    picker.setLocation(QStringLiteral("names nothing"));
    QVERIFY(picker.browseButton()->isEnabled());
}

QTEST_MAIN(LocationPickerTests)
#include "test_location_picker.moc"
