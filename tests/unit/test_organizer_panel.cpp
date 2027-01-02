// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_organizer_panel.cpp
/// @brief The File Organizer's two buttons do what they say, whatever was pressed before; its
///        settings are footer options and its location is one sak::LocationPicker row.

#include "sak/accessible_name_rule.h"
#include "sak/file_management_explorer_panel.h"
#include "sak/format_utils.h"
#include "sak/info_button.h"
#include "sak/location_picker.h"
#include "sak/organizer_panel.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QtTest/QtTest>

#include <optional>

#include <windows.h>

namespace {

constexpr int kDialogPollMs = 20;
constexpr int kRunTimeoutMs = 10'000;

bool writeFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write("content") > 0;
}

/// Finds a control by the name a screen reader reads, which is how the panel labels them.
template <typename Control>
Control* findByAccessibleName(const QWidget& parent, const QString& name) {
    for (Control* control : parent.findChildren<Control*>()) {
        if (control->accessibleName() == name) {
            return control;
        }
    }
    return nullptr;
}

/// Answers whichever dialog appears, the way a person clicking the obvious button would, and keeps
/// what it said.
class DialogAnswerer : public QObject {
public:
    explicit DialogAnswerer(QObject* parent) : QObject(parent), m_timer(this) {
        m_timer.setInterval(kDialogPollMs);
        connect(&m_timer, &QTimer::timeout, this, [this]() { answer(); });
        m_timer.start();
    }

    QStringList seen;

private:
    void answer() {
        QWidget* modal = QApplication::activeModalWidget();
        if (modal == nullptr) {
            return;
        }
        if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            seen.append(box->windowTitle() + QStringLiteral(": ") + box->text());
            QAbstractButton* yes = box->button(QMessageBox::Yes);
            (yes != nullptr ? yes : box->button(QMessageBox::Ok))->click();
            return;
        }
        if (auto* dialog = qobject_cast<QDialog*>(modal)) {
            const auto* text = dialog->findChild<QTextEdit*>();
            seen.append(dialog->windowTitle() + QStringLiteral(": ") +
                        (text != nullptr ? text->toPlainText() : QString()));
            dialog->accept();
        }
    }

    QTimer m_timer;
};

}  // namespace

class OrganizerPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // L15: the duplicate finder's file count walks up to 20,000 entries; it runs off the GUI
    // thread, and the summary says it is counting until the count arrives.
    void dedupSummaryCountsOffTheGuiThread() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (int i = 0; i < 3; ++i) {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("f%1.bin").arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArray(100, 'd'));
        }
        sak::OrganizerPanel panel;
        panel.m_dedup_directory_list->addItem(dir.path());
        panel.updateDedupDirectorySummary();
        const sak::PanelChrome* chrome = sak::PanelChrome::find(panel.m_dedup_page);
        QVERIFY(chrome != nullptr);
        QCOMPARE(chrome->primary(), QStringLiteral("1 folder | counting the files to scan..."));
        QTRY_COMPARE_WITH_TIMEOUT(
            chrome->primary(),
            QStringLiteral("1 folder | 3 files (%1) to scan").arg(sak::formatBytes(qint64{300})),
            10'000);
    }
    // UI review F42: the category table was the only one in the app with row numbers.
    void theCategoryTableHasNoRowNumbers() {
        sak::OrganizerPanel panel;
        for (const QTableWidget* candidate : panel.findChildren<QTableWidget*>()) {
            if (candidate->accessibleName() == QStringLiteral("Category Mappings Table")) {
                QVERIFY(!candidate->verticalHeader()->isVisibleTo(&panel));
                return;
            }
        }
        QFAIL("no category table");
    }
    // Review 2 (N19): the target the page starts on read "C:/Users/Username". It is the location
    // row's first target, as Windows writes it.
    void theStartingTargetReadsAsAWindowsPath() {
        sak::OrganizerPanel panel;
        const QString location = panel.m_organizer_location->location();
        QVERIFY2(!location.isEmpty(), "the page starts with no target");
        QVERIFY2(!location.contains(QLatin1Char('/')), qPrintable(location));
        QCOMPARE(panel.m_organizer_location->currentTarget().id,
                 panel.m_organizer_location->targets().constFirst().id);
    }
    void previewMovesNothingAndOrganizeMovesEverything();
    void aFileThatWillNotMoveIsListedWithWhatDidMove();
    void thereIsNoPreviewModeLeftToForget();
    void theHiddenExplorerKeepsItsStatusToItself();
    void eachPageHasOnePrimaryButton();
    void aFailedOrCancelledRunLeavesNoProgressBar();
    void eachSubTabsSummaryIsItsOwnStatus();
    void aScansResultsKeepTheirColour();
    void theSettingsAreFooterOptions();
    void theCategoryEditsShareTheActionRow();
    void eachPageHasOneLocationRow();
    void onlyARawDiskOrImageEmptiesTheDuplicateFinderList();
    void browseAddsTheFolderToTheDuplicateFinderList();
    // Remove Selected, Clear All and Find Duplicates were live with an empty list and only said so
    // when pressed (screen check, 2027-01-01).
    void theDuplicateFinderButtonsFollowItsList() {
        sak::OrganizerPanel panel;
        const auto live = [&panel] {
            return QList<bool>{panel.m_dedup_remove_button->isEnabled(),
                               panel.m_dedup_clear_button->isEnabled(),
                               panel.m_dedup_scan_button->isEnabled()};
        };
        panel.m_dedup_directory_list->clear();
        panel.updateDedupDirectorySummary();
        QCOMPARE(live(), (QList<bool>{false, false, false}));
        const auto* empty = panel.m_dedup_directory_list->findChild<sak::ui::ViewEmptyState*>();
        QVERIFY(empty != nullptr && empty->isOverlayVisible());
        QCOMPARE(empty->overlayText(),
                 QStringLiteral("Add a folder to scan with Browse or Add Directory"));
        panel.m_dedup_directory_list->addItem(QDir::tempPath());
        panel.updateDedupDirectorySummary();
        QCOMPARE(live(), (QList<bool>{false, true, true}));
        panel.m_dedup_directory_list->item(0)->setSelected(true);
        QCOMPARE(live(), (QList<bool>{true, true, true}));
        panel.setDedupRunning(true);
        QCOMPARE(live(), (QList<bool>{false, false, false}));
        panel.setDedupRunning(false);
        QCOMPARE(live(), (QList<bool>{true, true, true}));
    }
    // Category was the wide column, half the table empty beside extension lists cut short (screen
    // check, 2027-01-01).
    void theExtensionListsTakeTheCategoryTablesRoom() {
        sak::OrganizerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* tabs = panel.findChild<QTabWidget*>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(tabs != nullptr);
        tabs->setCurrentIndex(0);
        QCoreApplication::processEvents();
        const QHeaderView* header = panel.m_category_table->horizontalHeader();
        QVERIFY2(header->sectionSize(1) > 2 * header->sectionSize(0),
                 qPrintable(QStringLiteral("Category %1 px, Extensions %2 px")
                                .arg(header->sectionSize(0))
                                .arg(header->sectionSize(1))));
    }
};

namespace {

/// The tone of the Duplicate Finder page's "results" secondary, if it has one.
std::optional<sak::StatusTone> dedupResultsTone(const QWidget* dedup_page) {
    const sak::PanelChrome* chrome = sak::PanelChrome::find(dedup_page);
    if (chrome == nullptr) {
        return std::nullopt;
    }
    for (const sak::StatusSecondaryItem& item : chrome->secondaries()) {
        if (item.key == QStringLiteral("results")) {
            return item.tone;
        }
    }
    return std::nullopt;
}

}  // namespace

// The last scan's results were a badge in the caution color when it found duplicates and in the
// success color when it found none; in the status bar they keep those colors (sak::StatusTone).
void OrganizerPanelTests::aScansResultsKeepTheirColour() {
    sak::OrganizerPanel panel;
    auto* tabs = panel.findChild<QTabWidget*>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(tabs != nullptr);
    const auto report = [&panel](int duplicates) {
        DialogAnswerer answers(&panel);
        return QMetaObject::invokeMethod(&panel,
                                         "onDedupResultsReady",
                                         Qt::DirectConnection,
                                         Q_ARG(QString, QStringLiteral("scan summary")),
                                         Q_ARG(int, duplicates),
                                         Q_ARG(qint64, duplicates * qint64{4096}));
    };
    QVERIFY(report(3));
    QVERIFY2(dedupResultsTone(tabs->widget(1)) == sak::StatusTone::Warning,
             "duplicates found are not in the caution color");
    QVERIFY(report(0));
    QVERIFY2(dedupResultsTone(tabs->widget(1)) == sak::StatusTone::Success,
             "no duplicates found is not in the success color");
}

// L13: "2 files (14 bytes) | 1 subdirectory" sat in a label under the File Organizer's path, and
// the Duplicate Finder kept two labels, its folders' totals and the last scan's results. Each is
// its sub-tab page's status in the main window's status bar, shown only while that page is.
void OrganizerPanelTests::eachSubTabsSummaryIsItsOwnStatus() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(writeFile(dir.filePath(QStringLiteral("a.jpg"))));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("b.txt"))));
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("inner")));

    sak::OrganizerPanel panel;
    auto* tabs = panel.findChild<QTabWidget*>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(tabs != nullptr);
    sak::LocationPicker* target = panel.m_organizer_location;
    QVERIFY(target != nullptr);
    target->setLocation(dir.path());
    const auto* organizer = sak::PanelChrome::find(tabs->widget(0));
    QVERIFY(organizer != nullptr);
    QVERIFY2(organizer->primary().startsWith(QStringLiteral("2 files (")) &&
                 organizer->primary().endsWith(QStringLiteral("| 1 subdirectory")),
             qPrintable(organizer->primary()));
    // No target is nothing to report, not "No directory selected".
    target->setLocation(QString());
    QVERIFY(organizer->primary().isEmpty());

    {
        DialogAnswerer answers(this);
        QVERIFY(QMetaObject::invokeMethod(&panel,
                                          "onDedupResultsReady",
                                          Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("3 duplicates")),
                                          Q_ARG(int, 3),
                                          Q_ARG(qint64, 4096)));
    }
    const auto* dedup = sak::PanelChrome::find(tabs->widget(1));
    QVERIFY(dedup != nullptr && dedup != organizer);
    QVERIFY(dedup->primary().isEmpty());  // no folders listed yet
    const QList<sak::StatusSecondaryItem> secondaries = dedup->secondaries();
    QCOMPARE(secondaries.size(), 1);
    QCOMPARE(secondaries.at(0).key, QStringLiteral("results"));
    QVERIFY2(secondaries.at(0).text.startsWith(QStringLiteral("Found 3 duplicate files, ")),
             qPrintable(secondaries.at(0).text));

    for (const QLabel* label : panel.findChildren<QLabel*>()) {
        const QString description = label->accessibleDescription();
        QVERIFY2(description != QStringLiteral("Directory Summary") &&
                     description != QStringLiteral("Scan Directories Summary") &&
                     description != QStringLiteral("Last Scan Results Summary"),
                 qPrintable(description));
    }
}

// Fix batch 5 (F): a run that failed or was canceled sent 0 of 100, and the status bar's bar
// stayed at 0% beside "Ready" until the next run. Each such end, of an organize or a duplicate
// scan, resets the bar, as when idle, and sends no value.
void OrganizerPanelTests::aFailedOrCancelledRunLeavesNoProgressBar() {
    sak::OrganizerPanel panel;
    QSignalSpy progress(&panel, &sak::OrganizerPanel::progressUpdate);
    QSignalSpy reset(&panel, &sak::OrganizerPanel::progressReset);
    QTimer closer;
    closer.setInterval(1);
    connect(&closer, &QTimer::timeout, &panel, []() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            box->accept();
        }
    });
    closer.start();
    QVERIFY(QMetaObject::invokeMethod(&panel, "onWorkerCancelled", Qt::DirectConnection));
    QVERIFY(QMetaObject::invokeMethod(&panel, "onDedupWorkerCancelled", Qt::DirectConnection));
    QVERIFY(QMetaObject::invokeMethod(&panel,
                                      "onWorkerFailed",
                                      Qt::DirectConnection,
                                      Q_ARG(int, 1),
                                      Q_ARG(QString, QStringLiteral("The target is read-only"))));
    QVERIFY(QMetaObject::invokeMethod(&panel,
                                      "onDedupWorkerFailed",
                                      Qt::DirectConnection,
                                      Q_ARG(int, 1),
                                      Q_ARG(QString, QStringLiteral("Access denied"))));
    QCOMPARE(reset.count(), 4);
    QVERIFY2(progress.isEmpty(), "an end that did not run to its end sends no value");
}

// Review 4 (Y12): File Organizer had eight primary buttons (Scan, Manual, Browse, the category
// edits, Settings and Organize Files). Each page's one primary button does the page's work.
void OrganizerPanelTests::eachPageHasOnePrimaryButton() {
    sak::OrganizerPanel panel;
    auto* tabs = panel.findChild<QTabWidget*>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(tabs != nullptr);
    for (int index = 0; index < 2; ++index) {  // File Organizer, Duplicate Finder
        QStringList primary;
        for (const auto* button : tabs->widget(index)->findChildren<QPushButton*>()) {
            if (button->styleSheet() == sak::ui::kPrimaryButtonStyle) {
                primary.append(button->text());
            }
        }
        QVERIFY2(primary.size() == 1,
                 qPrintable(tabs->tabText(index) + QStringLiteral(": ") +
                            primary.join(QStringLiteral(", "))));
    }
}

// Review 4 (S22): the File Explorer, listing behind the File Organizer sub-tab, put "Explorer
// loaded 32 items" in the status bar there after the tab change had cleared it.
void OrganizerPanelTests::theHiddenExplorerKeepsItsStatusToItself() {
    sak::OrganizerPanel panel;
    panel.resize(1100, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* tabs = panel.findChild<QTabWidget*>(QString(), Qt::FindDirectChildrenOnly);
    auto* explorer = panel.findChild<sak::FileManagementExplorerPanel*>();
    QVERIFY(tabs != nullptr && explorer != nullptr);
    QSignalSpy spy(&panel, &sak::OrganizerPanel::statusMessage);
    tabs->setCurrentIndex(0);  // File Organizer
    QCoreApplication::processEvents();
    Q_EMIT explorer->statusMessage(QStringLiteral("Explorer loaded 32 items"), 3000);
    for (const auto& call : spy) {
        QVERIFY2(call.at(0).toString() != QStringLiteral("Explorer loaded 32 items"),
                 "the hidden explorer's message reached the status bar");
    }
    tabs->setCurrentWidget(explorer);
    QCoreApplication::processEvents();
    spy.clear();
    Q_EMIT explorer->statusMessage(QStringLiteral("Explorer loaded 32 items"), 3000);
    QCOMPARE(spy.size(), 1);
}

// Organize Files used to preview too, until a tick box in Settings was turned off, and pressing
// Preview turned it back on. Pressing the two in this order is exactly what the old page did wrong.
void OrganizerPanelTests::previewMovesNothingAndOrganizeMovesEverything() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = dir.filePath(QStringLiteral("photo.jpg"));
    QVERIFY(writeFile(photo));

    sak::OrganizerPanel panel;
    auto* preview = findByAccessibleName<QPushButton>(panel,
                                                      QStringLiteral("Preview Organization"));
    auto* organize = findByAccessibleName<QPushButton>(panel, QStringLiteral("Organize Files"));
    QVERIFY(preview != nullptr && organize != nullptr);
    panel.m_organizer_location->setLocation(dir.path());

    DialogAnswerer answers(this);

    preview->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->isEnabled() && !answers.seen.isEmpty(), kRunTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(QApplication::activeModalWidget() == nullptr, kRunTimeoutMs);
    QVERIFY(QFile::exists(photo));

    answers.seen.clear();
    organize->click();
    const QString landed = dir.filePath(QStringLiteral("Images/photo.jpg"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(landed), kRunTimeoutMs);
    QVERIFY(!QFile::exists(photo));
    QVERIFY2(answers.seen.join('\n').contains(QStringLiteral("Confirm Organization")),
             qPrintable(answers.seen.join('\n')));
    QTRY_VERIFY_WITH_TIMEOUT(organize->isEnabled(), kRunTimeoutMs);
}

void OrganizerPanelTests::aFileThatWillNotMoveIsListedWithWhatDidMove() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString locked = dir.filePath(QStringLiteral("locked.jpg"));
    QVERIFY(writeFile(locked));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("free.jpg"))));
    HANDLE lock = CreateFileW(QDir::toNativeSeparators(locked).toStdWString().c_str(),
                              GENERIC_READ,
                              0,
                              nullptr,
                              OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    QVERIFY(lock != INVALID_HANDLE_VALUE);

    sak::OrganizerPanel panel;
    auto* organize = findByAccessibleName<QPushButton>(panel, QStringLiteral("Organize Files"));
    QVERIFY(organize != nullptr);
    panel.m_organizer_location->setLocation(dir.path());

    DialogAnswerer answers(this);
    organize->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        answers.seen.join('\n').contains(QStringLiteral("Finished With Errors")), kRunTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(organize->isEnabled(), kRunTimeoutMs);
    CloseHandle(lock);

    const QString report = answers.seen.join('\n');
    QVERIFY2(report.contains(QStringLiteral("Moved 1 file.")), qPrintable(report));
    QVERIFY2(report.contains(QStringLiteral("1 file could not be moved and stayed where it was")),
             qPrintable(report));
    QVERIFY2(report.contains(QStringLiteral("locked.jpg")), qPrintable(report));
    QVERIFY(QFile::exists(locked));
    QVERIFY(QFile::exists(dir.filePath(QStringLiteral("Images/free.jpg"))));
}

void OrganizerPanelTests::thereIsNoPreviewModeLeftToForget() {
    const sak::OrganizerPanel panel;
    for (const QCheckBox* box : panel.findChildren<QCheckBox*>()) {
        QVERIFY2(!box->text().contains(QStringLiteral("Preview")), qPrintable(box->text()));
    }
}

namespace {

/// The direct child of the footer container that holds @p widget: the widget the footer row
/// placed, which carries the role.
const QWidget* footerItemHolding(const QWidget* container, const QWidget* widget) {
    const QWidget* item = widget;
    while (item != nullptr && item->parentWidget() != container) {
        item = item->parentWidget();
    }
    return item;
}

}  // namespace

// Owner (2026-11-20): the Settings button opened a dialog holding two settings. They are options
// in the File Organizer page's Log footer row, each with its info button; the button and the
// dialog are gone, and a run reads the options as they stand.
void OrganizerPanelTests::theSettingsAreFooterOptions() {
    sak::OrganizerPanel panel;
    const sak::PanelChrome* chrome = sak::PanelChrome::find(panel.m_organizer_page);
    QVERIFY(chrome != nullptr && chrome->footerActions() != nullptr);
    const QWidget* footer = chrome->footerActions();
    for (const QWidget* option : {static_cast<const QWidget*>(panel.m_collision_strategy),
                                  static_cast<const QWidget*>(panel.m_create_subdirs_checkbox)}) {
        const QWidget* item = footerItemHolding(footer, option);
        QVERIFY2(item != nullptr, "an option is not in the footer row");
        QCOMPARE(item->property(sak::kFooterRoleProperty).toInt(),
                 static_cast<int>(sak::FooterRole::Option));
        QVERIFY2(item->findChild<sak::InfoButton*>() != nullptr, "an option has no info button");
        QVERIFY(!option->isHidden());
    }
    const auto* label = footerItemHolding(footer, panel.m_collision_strategy)->findChild<QLabel*>();
    QVERIFY(label != nullptr);
    QCOMPARE(label->text(), QStringLiteral("If a name exists:"));
    QCOMPARE(label->buddy(), panel.m_collision_strategy);
    QCOMPARE(panel.m_create_subdirs_checkbox->text(), QStringLiteral("Create category subfolders"));
    // Each is named by the words it shows (the accessibility audit's rule).
    QVERIFY(sak::accessibleNameHoldsLabel(panel.m_create_subdirs_checkbox->accessibleName(),
                                          panel.m_create_subdirs_checkbox->text()));
    QVERIFY(
        sak::accessibleNameHoldsLabel(panel.m_collision_strategy->accessibleName(), label->text()));

    for (const QWidget* page : {static_cast<const QWidget*>(panel.m_organizer_page), footer}) {
        for (const QPushButton* button : page->findChildren<QPushButton*>()) {
            QVERIFY2(button->text() != QStringLiteral("Settings"), "a Settings button is left");
        }
    }
    QCOMPARE(panel.metaObject()->indexOfMethod("onSettingsClicked()"), -1);

    panel.m_collision_strategy->setCurrentIndex(
        panel.m_collision_strategy->findText(QStringLiteral("Skip")));
    panel.m_create_subdirs_checkbox->setChecked(false);
    const OrganizerWorker::Config config = panel.buildOrganizerConfig();
    QCOMPARE(config.collision_strategy, QStringLiteral("skip"));
    QVERIFY(!config.create_subdirectories);
}

// Owner (2026-11-20): Add Category, Remove Selected and Reset to Defaults had a row of their own
// under the table. They are at the left of the action row, Preview, Organize Files and Cancel at
// its right, so the table has the height.
void OrganizerPanelTests::theCategoryEditsShareTheActionRow() {
    sak::OrganizerPanel panel;
    QHBoxLayout* row = nullptr;
    for (auto* candidate : panel.m_organizer_page->findChildren<QHBoxLayout*>()) {
        if (candidate->indexOf(panel.m_preview_button) >= 0) {
            row = candidate;
        }
    }
    QVERIFY(row != nullptr);
    const int add = row->indexOf(panel.m_add_category_button);
    const int remove = row->indexOf(panel.m_remove_category_button);
    const int reset = row->indexOf(panel.m_reset_categories_button);
    const int preview = row->indexOf(panel.m_preview_button);
    const int organize = row->indexOf(panel.m_execute_button);
    const int cancel = row->indexOf(panel.m_cancel_button);
    QVERIFY2(add >= 0 && add < remove && remove < reset && reset < preview && preview < organize &&
                 organize < cancel,
             qPrintable(QStringLiteral("%1 %2 %3 | %4 %5 %6")
                            .arg(add)
                            .arg(remove)
                            .arg(reset)
                            .arg(preview)
                            .arg(organize)
                            .arg(cancel)));
    bool stretch_between = false;
    for (int index = reset + 1; index < preview; ++index) {
        stretch_between = stretch_between || row->itemAt(index)->spacerItem() != nullptr;
    }
    QVERIFY2(stretch_between, "the category edits are not at the row's left");

    panel.resize(1100, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QRect reset_box(panel.m_reset_categories_button->mapTo(&panel, QPoint(0, 0)),
                          panel.m_reset_categories_button->size());
    const QRect preview_box(panel.m_preview_button->mapTo(&panel, QPoint(0, 0)),
                            panel.m_preview_button->size());
    QCOMPARE(reset_box.center().y(), preview_box.center().y());
    QVERIFY(reset_box.right() < preview_box.left());
}

// Owner (2026-11-20): each page had a target list with Refresh, Scan Disks and Add Raw/Image
// beside it, and the File Organizer a second row of a path and Browse. One location row
// (sak::LocationPicker) replaces both.
void OrganizerPanelTests::eachPageHasOneLocationRow() {
    sak::OrganizerPanel panel;
    for (const QWidget* page : {panel.m_organizer_page, panel.m_dedup_page}) {
        QCOMPARE(page->findChildren<sak::LocationPicker*>().size(), 1);
        for (const QPushButton* button : page->findChildren<QPushButton*>()) {
            const QString text = button->text();
            QVERIFY2(text != QStringLiteral("Refresh") && text != QStringLiteral("Scan Disks") &&
                         text != QStringLiteral("Add Raw/Image"),
                     qPrintable(text));
        }
    }
    QCOMPARE(panel.m_organizer_location->box()->accessibleName(),
             QStringLiteral("Target Directory Path"));
    // The two rows list the same targets, read once at startup.
    QCOMPARE(panel.m_dedup_location->targets().size(),
             panel.m_organizer_location->targets().size());
}

// Folders on this PC name their drive, so a list of them holds whichever drive the row shows. A
// folder inside a raw disk or an image means nothing outside it: going into one, out of one, or
// from one to another empties the list. Before, going from C: to D: emptied it, so folders on two
// drives could not be compared (code read for the website, 2027-01-01).
void OrganizerPanelTests::onlyARawDiskOrImageEmptiesTheDuplicateFinderList() {
    const auto raw_target = [](const QString& id) {
        sak::FileManagementTarget target;
        target.id = id;
        target.label = QStringLiteral("Disk 9 - ") + id;
        target.root_path = QStringLiteral("disk:9:partition:") + id;
        target.file_system = QStringLiteral("ext4");
        target.kind = sak::FileManagementTargetKind::Partition;
        target.local_file_system = false;
        return target;
    };
    QTemporaryDir one;
    QTemporaryDir two;
    QVERIFY(one.isValid() && two.isValid());
    sak::OrganizerPanel panel;
    panel.m_dedup_location->setFastTargets(
        {sak::FileManagementFileSystemBridge::localTarget(one.path()),
         sak::FileManagementFileSystemBridge::localTarget(two.path()),
         raw_target(QStringLiteral("a")),
         raw_target(QStringLiteral("b"))});
    const auto listed = [&panel] {
        return panel.m_dedup_directory_list->count();
    };
    panel.m_dedup_location->chooseTarget(0);
    panel.m_dedup_directory_list->addItem(QStringLiteral("C:\\Somewhere"));
    panel.m_dedup_location->chooseTarget(1);
    QVERIFY(panel.currentDedupTarget().local_file_system);
    QCOMPARE(listed(), 1);
    panel.m_dedup_location->setLocation(QString());
    QCOMPARE(listed(), 1);

    panel.m_dedup_location->chooseTarget(2);
    QVERIFY(!panel.currentDedupTarget().local_file_system);
    QCOMPARE(listed(), 0);
    panel.m_dedup_directory_list->addItem(QStringLiteral("/inside-a"));
    panel.m_dedup_location->chooseTarget(3);
    QCOMPARE(listed(), 0);
    panel.m_dedup_directory_list->addItem(QStringLiteral("/inside-b"));
    panel.m_dedup_location->chooseTarget(0);
    QCOMPARE(listed(), 0);
}

// Browse beside the location chose a folder and put it nowhere: the list stayed empty and Find
// Duplicates stayed gray. It adds the folder, once.
void OrganizerPanelTests::browseAddsTheFolderToTheDuplicateFinderList() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    sak::OrganizerPanel panel;
    panel.m_dedup_directory_list->clear();
    Q_EMIT panel.m_dedup_location->locationBrowsed(folder.path());
    QCOMPARE(panel.m_dedup_directory_list->count(), 1);
    QCOMPARE(panel.m_dedup_directory_list->item(0)->text(),
             QDir::toNativeSeparators(folder.path()));
    QVERIFY(panel.m_dedup_scan_button->isEnabled());

    QString said;
    QTimer::singleShot(0, &panel, [&said] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            said = box->text();
            box->accept();
        }
    });
    Q_EMIT panel.m_dedup_location->locationBrowsed(folder.path());
    QCOMPARE(panel.m_dedup_directory_list->count(), 1);
    QCOMPARE(said, QStringLiteral("This directory is already in the scan list."));
}

QTEST_MAIN(OrganizerPanelTests)
#include "test_organizer_panel.moc"
