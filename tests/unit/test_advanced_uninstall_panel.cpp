// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_advanced_uninstall_panel.cpp
/// @brief A program's install-folder size is measured on demand, off the GUI thread, and cached.

#include "sak/advanced_uninstall_controller.h"
#include "sak/advanced_uninstall_panel.h"
#include "sak/advanced_uninstall_types.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

#include <memory>

namespace {
constexpr qint64 kPayloadBytes = 64 * 1024;
constexpr int kMeasureTimeoutMs = 30'000;

QPushButton* measureButton(QDialog* dialog) {
    for (auto* button : dialog->findChildren<QPushButton*>()) {
        if (button->accessibleName() == QStringLiteral("Measure install folder size")) {
            return button;
        }
    }
    return nullptr;
}

/// The value label sits beside the Measure button in the same row widget.
QLabel* measuredValue(QPushButton* button) {
    return button->parentWidget()->findChild<QLabel*>();
}
}  // namespace

class AdvancedUninstallPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void installFolderIsMeasuredOnDemandAndCached();
    void versionSizeAndDateColumnsFitWhatTheyHold();
    void eachLeftoverSaysWhatItIs();
    void theDeleteQuestionKnowsTheRecycleBin();
    void remoteInstallFolderOffersNoMeasurement();
    void addToBatchTicksTheProgramsRow();
    void ticksSurviveTheSearchText();
    void aProvisionedPackageSaysWhatItIs();
    void aFinishedRefreshLeavesNoProgressBar();
    void aFailedOrCancelledOperationLeavesNoFullBar();
    void aRegistryKeyIsShownWholeOnOneLine();
    void theUninstallConfirmationMatchesTheOtherUninstalls();
    void theNameColoursHaveAKey();
    void theBatchDialogHasOneStrongButtonAndCountsItsPrograms();
    void aRefreshSaysLoadingOnlyOverAnEmptyList();
    void theToolbarAndListToolsAreSecondary();
    void theCountsAreStatusAndTheActionsAreInTheFooter();
};

// Review 3 (X10): Remove Selected and Clear Queue were primary blue beside the danger-toned Start
// Batch Uninstall. They edit the queue, so they are secondary. The header said "1 programs".
void AdvancedUninstallPanelTests::theBatchDialogHasOneStrongButtonAndCountsItsPrograms() {
    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo program;
    program.displayName = QStringLiteral("7-Zip 26.05 (x64)");
    program.registryKeyPath = QStringLiteral("HKLM/Uninstall/7-Zip");
    QVERIFY(panel.m_controller->addToQueue(
        program, panel.m_controller->defaultScanLevel(), panel.m_controller->autoCleanSafe()));
    QHash<QString, QString> styles;
    QStringList labels;
    bool seen = false;
    QTimer::singleShot(0, &panel, [&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        seen = true;
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            styles.insert(button->text(), button->styleSheet());
        }
        for (auto* label : dialog->findChildren<QLabel*>()) {
            labels.append(label->text());
        }
        dialog->reject();
    });
    panel.showBatchUninstallDialog();
    QVERIFY(seen);
    QCOMPARE(styles.value(QStringLiteral("Remove Selected")), sak::ui::kSecondaryButtonStyle);
    QCOMPARE(styles.value(QStringLiteral("Clear Queue")), sak::ui::kSecondaryButtonStyle);
    QCOMPARE(styles.value(QStringLiteral("Start Batch Uninstall")), sak::ui::kDangerButtonStyle);
    QVERIFY2(labels.contains(QStringLiteral("<b>Batch Uninstall Queue</b> - 1 program")),
             qPrintable(labels.join(QLatin1Char('|'))));
}

// The batch is built from the ticked rows. Add to Batch Queue once wrote to a separate queue, which
// pressing Batch emptied, so it did nothing at all.
// Tick 7-Zip under the search "7-Zip", search "VLC" and tick VLC: Batch listed only VLC, and with
// the search cleared it listed nothing. A new search text rebuilt the table and its ticks.
void AdvancedUninstallPanelTests::ticksSurviveTheSearchText() {
    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo zip;
    zip.displayName = QStringLiteral("7-Zip 26.05 (x64)");
    zip.registryKeyPath = QStringLiteral("HKLM/Uninstall/7-Zip");
    sak::ProgramInfo vlc;
    vlc.displayName = QStringLiteral("VLC media player");
    vlc.registryKeyPath = QStringLiteral("HKLM/Uninstall/VLC");
    panel.onEnumerationFinished({zip, vlc});
    const auto tick_only_row = [&panel]() {
        QCOMPARE(panel.m_program_table->rowCount(), 1);
        panel.m_program_table->item(0, 0)->setCheckState(Qt::Checked);
    };
    panel.onSearchTextChanged(QStringLiteral("7-Zip"));
    tick_only_row();
    panel.onSearchTextChanged(QStringLiteral("VLC"));
    tick_only_row();
    QCOMPARE(panel.selectedPrograms().size(), 2);
    panel.onSearchTextChanged(QString());
    QCOMPARE(panel.m_program_table->rowCount(), 2);
    bool all_resolved = false;
    QCOMPARE(panel.selectedPrograms(&all_resolved).size(), 2);
    QVERIFY(all_resolved);
    for (int row = 0; row < 2; ++row) {
        QCOMPARE(panel.m_program_table->item(row, 0)->checkState(), Qt::Checked);
    }
    // Untick one and it leaves the batch, whatever the search shows.
    panel.m_program_table->item(0, 0)->setCheckState(Qt::Unchecked);
    QCOMPARE(panel.selectedPrograms().size(), 1);
}

// Clipchamp.Clipchamp appeared twice, once with a publisher and once without: the installed
// package and the copy Windows provisions for new accounts.
void AdvancedUninstallPanelTests::aProvisionedPackageSaysWhatItIs() {
    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo installed;
    installed.displayName = QStringLiteral("Clipchamp.Clipchamp");
    installed.source = sak::ProgramInfo::Source::UWP;
    sak::ProgramInfo provisioned = installed;
    provisioned.source = sak::ProgramInfo::Source::Provisioned;
    panel.onEnumerationFinished({installed, provisioned});
    QStringList names;
    for (int row = 0; row < panel.m_program_table->rowCount(); ++row) {
        names.append(panel.m_program_table->item(row, 2)->text());
    }
    QVERIFY2(names.contains(QStringLiteral("Clipchamp.Clipchamp")),
             qPrintable(names.join(QLatin1Char('|'))));
    QVERIFY2(names.contains(QStringLiteral("Clipchamp.Clipchamp (provisioned for new accounts)")),
             qPrintable(names.join(QLatin1Char('|'))));
}

void AdvancedUninstallPanelTests::addToBatchTicksTheProgramsRow() {
    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo first;
    first.displayName = QStringLiteral("First App");
    sak::ProgramInfo second;
    second.displayName = QStringLiteral("Second App");
    panel.m_all_programs = {first, second};
    panel.m_filtered_programs = {first, second};
    panel.populateProgramTable({first, second});
    QCOMPARE(panel.selectedPrograms().size(), 0);

    panel.m_program_table->setCurrentCell(1, 0);
    panel.contextAddToQueue();

    const auto selected = panel.selectedPrograms();
    QCOMPARE(selected.size(), 1);
    QCOMPARE(selected.first().displayName, panel.selectedProgram().displayName);
}

// The program list used to walk every program's install folder during enumeration. It now
// shows the registry's EstimatedSize, and a folder is measured only when the user asks, for one
// program; the answer is kept for the next time that program's properties are opened.
void AdvancedUninstallPanelTests::installFolderIsMeasuredOnDemandAndCached() {
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    QFile file(QDir(temp_dir.path()).filePath(QStringLiteral("payload.bin")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArray(kPayloadBytes, 'P'));
    file.close();

    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo program;
    program.displayName = QStringLiteral("Fixture");
    program.installLocation = temp_dir.path();
    const QString expected = panel.formatSize(kPayloadBytes);

    {
        QDialog dialog;
        auto* form = new QFormLayout(&dialog);
        panel.addInstallFolderSizeRow(program, &dialog, form);
        auto* button = measureButton(&dialog);
        QVERIFY2(button != nullptr, "a local install folder offers a Measure button");
        auto* value = measuredValue(button);
        QVERIFY(value != nullptr);
        QCOMPARE(value->text(), QStringLiteral("Not measured"));

        button->click();
        QTRY_COMPARE_WITH_TIMEOUT(value->text(), expected, kMeasureTimeoutMs);
        QVERIFY(button->isEnabled());
        QCOMPARE(button->text(), QStringLiteral("Measure Again"));
    }

    // Reopening the properties shows the measured size at once, without walking again.
    QDialog reopened;
    auto* form = new QFormLayout(&reopened);
    panel.addInstallFolderSizeRow(program, &reopened, form);
    auto* button = measureButton(&reopened);
    QVERIFY(button != nullptr);
    QCOMPARE(measuredValue(button)->text(), expected);
    QCOMPARE(button->text(), QStringLiteral("Measure Again"));
}

void AdvancedUninstallPanelTests::remoteInstallFolderOffersNoMeasurement() {
    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo program;
    program.installLocation = QStringLiteral("\\\\server\\share\\App");
    QDialog dialog;
    auto* form = new QFormLayout(&dialog);
    panel.addInstallFolderSizeRow(program, &dialog, form);
    QVERIFY(measureButton(&dialog) == nullptr);
    QCOMPARE(form->rowCount(), 0);
}

// Review 5 (Z19): after an uninstall the refresh drew "Loading installed programs..." across the
// removed program's selected row, and "Leftover Items" was a bold label of its own under the
// Installed Programs group box. The loading line only over an empty list; the leftovers in a group
// box of that name.
// Review 5 (Z6, Z6a): Refresh, Batch and Settings were three filled buttons on one page, and Select
// All and Deselect All were filled on one page and slate on another. They are the page's tools: all
// five secondary, enabled or not, so the page's one strong action is Uninstall (red).
void AdvancedUninstallPanelTests::theToolbarAndListToolsAreSecondary() {
    sak::AdvancedUninstallPanel panel;
    for (const QPushButton* button : {panel.m_refresh_button,
                                      panel.m_batch_button,
                                      panel.m_settings_button,
                                      panel.m_select_all_button,
                                      panel.m_deselect_all_button}) {
        QVERIFY(button != nullptr);
        QVERIFY2(button->styleSheet() == sak::ui::kSecondaryButtonStyle,
                 qPrintable(button->text()));
    }
}

void AdvancedUninstallPanelTests::aRefreshSaysLoadingOnlyOverAnEmptyList() {
    sak::AdvancedUninstallPanel panel;
    // Before the first list it says how to get one, and after one that it has none to show
    // (screen check, 2027-01-01: "No programs found" before anything had been looked for).
    QCOMPARE(panel.m_program_empty_state->overlayText(),
             QStringLiteral("Click Refresh to list the installed programs"));
    panel.onEnumerationStarted();
    QVERIFY(panel.m_program_empty_state->isOverlayVisible());
    panel.onEnumerationFinished({});
    QCOMPARE(panel.m_program_empty_state->overlayText(), QStringLiteral("No programs match"));
    sak::ProgramInfo program;
    program.displayName = QStringLiteral("Notepad++ (64-bit x64)");
    panel.onEnumerationFinished({program});
    QCOMPARE(panel.m_program_table->rowCount(), 1);
    panel.onEnumerationStarted();
    QVERIFY2(!panel.m_program_empty_state->isOverlayVisible(),
             qPrintable(panel.m_program_empty_state->overlayText()));

    auto* section = qobject_cast<QGroupBox*>(panel.m_leftover_section);
    QVERIFY(section != nullptr);
    QCOMPARE(section->title(), QStringLiteral("Leftover Items"));
    for (const QLabel* label : panel.findChildren<QLabel*>()) {
        QVERIFY2(label->text() != QStringLiteral("Leftover Items"), "a label of its own");
    }
}

// UI re-check N5: after Refresh the status bar kept a 0% bar beside "Ready": each end sent 0 of 1.
// An end is its maximum, which the status bar shows briefly and hides.
void AdvancedUninstallPanelTests::aFinishedRefreshLeavesNoProgressBar() {
    sak::AdvancedUninstallPanel panel;
    QSignalSpy progress(&panel, &sak::AdvancedUninstallPanel::progressUpdate);
    panel.onEnumerationFinished({});
    QVERIFY(!progress.isEmpty());
    const QList<QVariant> last = progress.last();
    QVERIFY(last.at(1).toInt() > 0);
    QCOMPARE(last.at(0).toInt(), last.at(1).toInt());
}

// Fix batch 5 (F): a failed or canceled operation ended the status bar's bar at 1 of 1, which read
// 100% though it had not finished. Each resets the bar, as when idle, and sends no value; a
// finished one still ends it full (aFinishedRefreshLeavesNoProgressBar).
void AdvancedUninstallPanelTests::aFailedOrCancelledOperationLeavesNoFullBar() {
    sak::AdvancedUninstallPanel panel;
    QSignalSpy progress(&panel, &sak::AdvancedUninstallPanel::progressUpdate);
    QSignalSpy reset(&panel, &sak::AdvancedUninstallPanel::progressReset);
    QTimer closer;
    closer.setInterval(1);
    connect(&closer, &QTimer::timeout, &panel, []() {
        if (auto* box = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
            box->accept();
        }
    });
    closer.start();
    panel.onEnumerationCancelled();
    panel.onUninstallCancelled();
    panel.onCleanupCancelled();
    panel.onEnumerationFailed(QStringLiteral("The registry could not be read"));
    panel.onUninstallFailed(1603, QStringLiteral("Fatal error during installation"));
    panel.onCleanupFailed(5, QStringLiteral("Access denied"));
    panel.onBatchFailed(QStringLiteral("The batch could not continue"));
    QCOMPARE(reset.count(), 7);
    QVERIFY2(progress.isEmpty(), "an end that did not run to its end sends no value");
}

// Review 2 (N7): the Registry Key label wrapped "...\Notepad++" into "Notepad+" and a lone "+".
// Commands and keys are read-only one-line fields, whole and copyable.
void AdvancedUninstallPanelTests::aRegistryKeyIsShownWholeOnOneLine() {
    const sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo program;
    program.displayName = QStringLiteral("Notepad++ (64-bit x64)");
    program.registryKeyPath =
        QStringLiteral("HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Notepad++");
    program.uninstallString = QStringLiteral("\"C:\\Program Files\\Notepad++\\uninstall.exe\"");
    QWidget form_owner;
    auto* form = new QFormLayout(&form_owner);
    panel.populateProgramPropertiesForm(program, &form_owner, form);
    QHash<QString, QLineEdit*> fields;
    for (auto* field : form_owner.findChildren<QLineEdit*>()) {
        fields.insert(field->accessibleName(), field);
    }
    for (const auto& [name, value] :
         {std::pair{QStringLiteral("Registry Key"), program.registryKeyPath},
          std::pair{QStringLiteral("Uninstall Command"), program.uninstallString}}) {
        QLineEdit* field = fields.value(name);
        QVERIFY2(field != nullptr, qPrintable(name));
        QVERIFY(field->isReadOnly());
        QCOMPARE(field->text(), value);
    }
}

// Review 2 (N8): the bold name broke at "++", and Uninstall was primary blue where Force Uninstall
// and Batch Uninstall are the danger tone.
void AdvancedUninstallPanelTests::theUninstallConfirmationMatchesTheOtherUninstalls() {
    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo program;
    program.displayName = QStringLiteral("Notepad++ (64-bit x64)");
    QString header;
    QString button_style;
    QTimer::singleShot(0, &panel, [&]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        for (auto* label : dialog->findChildren<QLabel*>()) {
            if (label->text().startsWith(QStringLiteral("Uninstall <b>"))) {
                header = label->text();
            }
        }
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->text() == QStringLiteral("Uninstall")) {
                button_style = button->styleSheet();
            }
        }
        dialog->reject();
    });
    panel.showUninstallConfirmation(program);
    QCOMPARE(header, QStringLiteral("Uninstall <b>Notepad+\u2060+ (64-bit x64)</b>?"));
    QCOMPARE(button_style, sak::ui::kDangerButtonStyle);
}

// Review 2 (DF10): a red program name, and orange ones in the bloatware view, with nothing saying
// why. The list keeps a key in those colors, in the words each name's tooltip uses.
void AdvancedUninstallPanelTests::theNameColoursHaveAKey() {
    sak::AdvancedUninstallPanel panel;
    sak::ProgramInfo bloat;
    bloat.displayName = QStringLiteral("Candy Game");
    bloat.isBloatware = true;
    sak::ProgramInfo orphan;
    orphan.displayName = QStringLiteral("Gone Tool");
    orphan.isOrphaned = true;
    const std::unique_ptr<QTableWidgetItem> bloat_name(panel.programNameItem(bloat, 0));
    const std::unique_ptr<QTableWidgetItem> orphan_name(panel.programNameItem(orphan, 1));
    // L13: the key is the panel's status legend, dots in the names' colors, from the start.
    const auto* chrome = sak::PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr);
    const QList<sak::StatusLegendEntry> legend = chrome->legend();
    QCOMPARE(legend.size(), 2);
    QCOMPARE(legend.at(0).label, bloat_name->toolTip());
    QCOMPARE(legend.at(0).colour, bloat_name->foreground().color());
    QCOMPARE(legend.at(1).label, orphan_name->toolTip());
    QCOMPARE(legend.at(1).colour, orphan_name->foreground().color());
    QVERIFY(panel.findChild<QLabel*>(QStringLiteral("programColorKeyBloatware")) == nullptr);
    QVERIFY(panel.findChild<QLabel*>(QStringLiteral("programColorKeyOrphaned")) == nullptr);
}

// L13: "N programs" and "Total: X" sat in a row under the list, "N items (M safe)" over the
// leftovers, and Settings and Cancel in a row of their own under the page. The counts are the
// panel's status in the main window's status bar; Settings and Cancel are in the Log footer row.
void AdvancedUninstallPanelTests::theCountsAreStatusAndTheActionsAreInTheFooter() {
    sak::AdvancedUninstallPanel panel;
    const auto* chrome = sak::PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr);
    // Before the first scan there is no count to give.
    QVERIFY(chrome->primary().isEmpty());

    sak::ProgramInfo program;
    program.displayName = QStringLiteral("7-Zip 26.05 (x64)");
    program.estimatedSizeKB = 2048;
    panel.onEnumerationFinished({program});
    QCOMPARE(chrome->primary(), QStringLiteral("1 program"));
    QList<sak::StatusSecondaryItem> secondaries = chrome->secondaries();
    QCOMPARE(secondaries.size(), 1);
    QCOMPARE(secondaries.at(0).key, QStringLiteral("total"));
    QVERIFY2(secondaries.at(0).text.startsWith(QStringLiteral("Total: ")),
             qPrintable(secondaries.at(0).text));

    sak::LeftoverItem safe;
    safe.path = QStringLiteral("C:/ProgramData/7-Zip");
    safe.risk = sak::LeftoverItem::RiskLevel::Safe;
    sak::LeftoverItem review;
    review.path = QStringLiteral("HKCU/Software/7-Zip");
    review.risk = sak::LeftoverItem::RiskLevel::Review;
    panel.displayLeftovers({safe, review});
    secondaries = chrome->secondaries();
    QCOMPARE(secondaries.size(), 2);
    QCOMPARE(secondaries.at(1).key, QStringLiteral("leftovers"));
    QCOMPARE(secondaries.at(1).text, QStringLiteral("2 leftover items (1 safe)"));
    panel.clearLeftoverTable();
    QCOMPARE(chrome->secondaries().size(), 1);

    const QRegularExpression count(QStringLiteral("^\\d+ (programs?|items)|^Total|safe\\)$"));
    for (const QLabel* label : panel.findChildren<QLabel*>()) {
        QVERIFY2(!count.match(label->text()).hasMatch(), qPrintable(label->text()));
    }

    QVERIFY(chrome->footerActions() != nullptr);
    QVERIFY(chrome->footerActions()->isAncestorOf(panel.m_settings_button));
    QVERIFY(chrome->footerActions()->isAncestorOf(panel.m_cancel_button));
    QCOMPARE(panel.m_settings_button->property(sak::kFooterRoleProperty).toInt(),
             static_cast<int>(sak::FooterRole::Action));
    QCOMPARE(panel.m_cancel_button->property(sak::kFooterRoleProperty).toInt(),
             static_cast<int>(sak::FooterRole::Cancel));
}

// The leftovers table never said what an item is, whose account it is in (owner's ruling,
// 2026-11-17) or why it cannot be ticked: all of that was worked out and dropped.
void AdvancedUninstallPanelTests::eachLeftoverSaysWhatItIs() {
    sak::AdvancedUninstallPanel panel;
    sak::LeftoverItem item;
    item.path = QStringLiteral("D:/Profiles/alex/7-Zip");
    item.description = QStringLiteral("Settings folder -- belongs to the account alex");
    item.risk = sak::LeftoverItem::RiskLevel::Review;
    panel.displayLeftovers({item});
    QTableWidget* table = panel.m_leftover_table;
    QCOMPARE(table->horizontalHeaderItem(sak::AdvancedUninstallPanel::kLeftoverColDetails)->text(),
             QStringLiteral("Details"));
    QCOMPARE(table->item(0, sak::AdvancedUninstallPanel::kLeftoverColDetails)->text(),
             QStringLiteral("Settings folder - belongs to the account alex"));
    QVERIFY(sak::hasReadableColumns(table->horizontalHeader()));
}

// "This action cannot be undone." was asked with Use Recycle Bin on as well, where the files and
// folders can be put back.
void AdvancedUninstallPanelTests::theDeleteQuestionKnowsTheRecycleBin() {
    sak::AdvancedUninstallPanel panel;
    sak::LeftoverItem item;
    item.path = QStringLiteral("C:/ProgramData/7-Zip");
    item.risk = sak::LeftoverItem::RiskLevel::Safe;
    panel.displayLeftovers({item});
    const auto question = [&panel](bool recycle_bin) {
        panel.m_controller->setUseRecycleBin(recycle_bin);
        QString said;
        QTimer::singleShot(0, &panel, [&said] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                said = box->text();
                box->button(QMessageBox::No)->click();
            }
        });
        panel.onDeleteSelectedLeftovers();
        return said;
    };
    const QString undone = QStringLiteral("This action cannot be undone.");
    const QString recycled = QStringLiteral("Files and folders go to the Recycle Bin.");
    const QString for_good = question(false);
    QVERIFY2(for_good.contains(undone) && !for_good.contains(recycled), qPrintable(for_good));
    const QString to_the_bin = question(true);
    QVERIFY2(to_the_bin.contains(recycled) && !to_the_bin.contains(undone), qPrintable(to_the_bin));
}

// Review 3 (S15): a fixed Version column cut "10.0.19640...." beside half-empty Size and Install
// Date columns; review 4 (Y8): a fixed Publisher column cut its names. Every column now fits what
// it holds and stays the user's to resize (fitColumnsToContents; UI standard, column sizing).
void AdvancedUninstallPanelTests::versionSizeAndDateColumnsFitWhatTheyHold() {
    sak::AdvancedUninstallPanel panel;
    QTableWidget* programs = panel.m_program_table;
    QVERIFY(programs != nullptr);
    QVERIFY(sak::hasReadableColumns(programs->horizontalHeader()));
    for (int column = 0; column < programs->columnCount(); ++column) {
        QCOMPARE(programs->horizontalHeader()->sectionResizeMode(column), QHeaderView::Interactive);
    }
}

QTEST_MAIN(AdvancedUninstallPanelTests)
#include "test_advanced_uninstall_panel.moc"
