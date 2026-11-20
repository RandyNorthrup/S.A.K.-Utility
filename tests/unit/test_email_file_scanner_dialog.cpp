// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_file_scanner_dialog.cpp
/// @brief The email file scanner looks in the backup folders of every writable drive, the
///        system drive included, and says what a scan found in the main window's status bar.

#include "sak/busy_feedback.h"
#include "sak/email_file_scanner_dialog.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QSignalSpy>
#include <QStorageInfo>
#include <QTableWidget>
#include <QtTest/QtTest>

class EmailFileScannerDialogTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void commonScanPathsIncludeTheSystemDrivesBackups();
    void aScanListsEveryKindOfMailFileTheAppOpens();
    void sizesMatchTheRestOfEmailTools();
    void openSelectedIsTheOnePrimaryButton();
    void aLongPathShowsItsDriveAndItsFileName();
    void everyColumnIsTheUsersToResize();
    void aScansCountGoesToTheStatusBar();
};

// Review 3 (F38): the scan read "60 KB" where Email Inspector and the OST converter say "60.0 KB".
// Review 4 (Y12): Rescan and Open Selected were both primary.
void EmailFileScannerDialogTests::openSelectedIsTheOnePrimaryButton() {
    const sak::EmailFileScannerDialog dialog;  // not shown, so it does not scan
    QCOMPARE(dialog.m_scan_button->styleSheet(), sak::ui::kSecondaryButtonStyle);
    QCOMPARE(dialog.m_open_button->styleSheet(), sak::ui::kPrimaryButtonStyle);
}

void EmailFileScannerDialogTests::sizesMatchTheRestOfEmailTools() {
    QCOMPARE(sak::EmailFileScannerDialog::sizeText(61'440), QStringLiteral("60.0 KB"));
    QCOMPARE(sak::EmailFileScannerDialog::sizeText(61'440), sak::formatBytes(qint64{61'440}));
}

void EmailFileScannerDialogTests::aScanListsEveryKindOfMailFileTheAppOpens() {
    const QStringList patterns = sak::EmailFileScannerDialog::mailFilePatterns();
    for (const char* pattern : {"*.pst", "*.ost", "*.nst", "*.mbox"}) {
        QVERIFY2(patterns.contains(QLatin1String(pattern)), pattern);
    }
}

// C: was skipped on the claim that the profile paths already covered it, but those are folders
// under the user's profile, so C:\Backups and C:\Email Backups were never looked at.
void EmailFileScannerDialogTests::commonScanPathsIncludeTheSystemDrivesBackups() {
    const QStorageInfo system_volume(QDir::homePath());
    QVERIFY(system_volume.isValid() && system_volume.isReady());
    const QString root = system_volume.rootPath();
    const QStringList paths = sak::EmailFileScannerDialog::commonScanPaths();
    QVERIFY2(paths.contains(root + QStringLiteral("Backups")),
             qPrintable(paths.join(QStringLiteral(", "))));
    QVERIFY(paths.contains(root + QStringLiteral("Email Backups")));
}

// The owner (2026-11-19): every path in a 400 px column read "C:..." -- word wrap broke the path
// after the drive and the row showed one elided line. One line now, shortened in the middle, so
// the drive and the file name both show; the whole path is the tooltip and what Ctrl+C copies.
void EmailFileScannerDialogTests::aLongPathShowsItsDriveAndItsFileName() {
    sak::EmailFileScannerDialog dialog;
    dialog.m_has_scanned = true;  // shown without scanning this PC
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QTableWidget* table = dialog.m_results_table;
    const QString path = QStringLiteral(
        "E:\\Customer data\\Outlook Files\\Archive 2019\\Customer mail\\Exchange\\"
        "old-exchange-account-backup-final.pst");
    table->setRowCount(1);
    table->setItem(0, 0, new QTableWidgetItem(path));
    QCoreApplication::processEvents();

    QVERIFY(!table->wordWrap());
    QCOMPARE(table->textElideMode(), Qt::ElideMiddle);
    QCOMPARE(table->horizontalHeader()->defaultAlignment() & Qt::AlignHorizontal_Mask,
             Qt::AlignLeft);
    // What the cell draws at its width: the start and the file name of the path.
    const QRect cell = table->visualRect(table->model()->index(0, 0));
    constexpr int kCellPadding = 12;  // the theme's 6 px item padding on each side
    const QString shown =
        table->fontMetrics().elidedText(path, table->textElideMode(), cell.width() - kCellPadding);
    QVERIFY2(shown.startsWith(QStringLiteral("E:\\Customer")), qPrintable(shown));
    QVERIFY2(shown.endsWith(QStringLiteral(".pst")), qPrintable(shown));

    // Ctrl+C on the table: its Copy shortcut, fired as a key press would.
    table->selectRow(0);
    auto* copy = table->findChild<QShortcut*>();
    QVERIFY(copy != nullptr);
    QCOMPARE(copy->key(), QKeySequence(QKeySequence::Copy));
    Q_EMIT copy->activated();
    QCOMPARE(QApplication::clipboard()->text(), path);
}

// L14b column-sizing: the path column was fixed to Stretch and the last column did not fill the
// row. Every column is the user's to resize, the path takes the room left, the last fills.
void EmailFileScannerDialogTests::everyColumnIsTheUsersToResize() {
    sak::EmailFileScannerDialog dialog;
    dialog.m_has_scanned = true;  // shown without scanning this PC
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    const QHeaderView* header = dialog.m_results_table->horizontalHeader();
    QVERIFY(sak::hasReadableColumns(header));
    QVERIFY(header->stretchLastSection());
    for (int section = 0; section < header->count(); ++section) {
        QVERIFY2(header->sectionResizeMode(section) == QHeaderView::Interactive,
                 qPrintable(QString::number(section)));
    }
}

// The uniformity gate's last pending row: "Found N email files" sat in a label of the dialog's own
// (UI standard section 17). A scan runs in the busy strip, which goes when it ends; its count goes
// out as the status the opening panel passes to the main window's status bar, and titles the
// results group.
void EmailFileScannerDialogTests::aScansCountGoesToTheStatusBar() {
    constexpr int kScanBoundMs = 30'000;
    sak::EmailFileScannerDialog dialog;
    dialog.m_has_scanned = true;  // the scan below is the only one
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QSignalSpy status(&dialog, &sak::EmailFileScannerDialog::statusMessage);
    dialog.onScanClicked();
    QVERIFY(dialog.m_scan_strip->isBusy());
    QVERIFY2(QTest::qWaitFor([&status] { return !status.isEmpty(); }, kScanBoundMs),
             "the scan sent no status within 30 s");
    QCOMPARE(status.count(), 1);
    static const QRegularExpression kFound(QStringLiteral(R"(^Found \d[\d,]* email files?$)"));
    const QString message = status.first().at(0).toString();
    QVERIFY2(kFound.match(message).hasMatch(), qPrintable(message));
    QCOMPARE(status.first().at(1).toInt(), sak::kTimerStatusMessageMs);
    QVERIFY(!dialog.m_scan_strip->isBusy());
    QVERIFY(!dialog.m_scan_strip->isVisible());
    // The count stays in the dialog too, in the results group's title (coordinator, 2026-11-24).
    const int found = dialog.m_files_found;
    QCOMPARE(dialog.m_results_group->title(), QStringLiteral("Email files (%1)").arg(found));
    QVERIFY2(message.startsWith(QStringLiteral("Found %1 ").arg(found)), qPrintable(message));
    for (const QLabel* label : dialog.findChildren<QLabel*>()) {
        QVERIFY2(!label->isVisible() || !label->text().contains(QLatin1String("Found")),
                 qPrintable(QStringLiteral("a count in the dialog: %1").arg(label->text())));
    }
}

QTEST_MAIN(EmailFileScannerDialogTests)
#include "test_email_file_scanner_dialog.moc"
