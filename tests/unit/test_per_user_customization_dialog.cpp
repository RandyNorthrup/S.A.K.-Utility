// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_per_user_customization_dialog.cpp
/// @brief The backup wizard's Customize dialog opens at once and reads its folders in the
///        background: the busy strip shows before the read ends, rows fill in as folders arrive,
///        Stop and teardown never wait, an unopenable folder is said in place, and the listing
///        keeps the dialog's rules (two levels, 500 entries a folder, folders first).

#include "sak/busy_feedback.h"
#include "sak/format_utils.h"
#include "sak/per_user_customization_dialog.h"
#include "sak/profile_folder_listing.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QPushButton>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <atomic>
#include <memory>

namespace {

constexpr int kReadTimeoutMs = 10'000;
constexpr int kReleasePollMs = 10;
/// A held folder lets itself go after this long, so a dialog that wrongly waits for its read
/// fails its test in seconds instead of hanging it.
constexpr int kMaxHoldMs = 4000;
constexpr int kFolderColumnSize = 1;
constexpr int kFolderColumnFiles = 2;
/// Far below any real folder read, far above a constructor that only lays out its widgets.
constexpr int kOpenBudgetMs = 1500;

sak::UserProfile profileWith(const QString& path, const QStringList& relative_paths) {
    sak::UserProfile profile;
    profile.username = QStringLiteral("Tester");
    profile.profile_path = path;
    profile.is_selected = true;
    for (const QString& relative : relative_paths) {
        sak::FolderSelection selection;
        selection.display_name = relative;
        selection.relative_path = relative;
        selection.selected = true;
        selection.include_patterns = QStringList{QStringLiteral("*")};
        profile.folder_selections.append(selection);
    }
    return profile;
}

bool writeFile(const QString& path, qint64 bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    return file.write(QByteArray(static_cast<int>(bytes), 'x')) == bytes;
}

/// A reader that holds each folder until the test releases it (or kMaxHoldMs passes), and gives
/// up when cancelled.
struct HeldReader {
    std::shared_ptr<QSemaphore> release = std::make_shared<QSemaphore>(0);
    std::shared_ptr<std::atomic_int> started = std::make_shared<std::atomic_int>(0);

    [[nodiscard]] sak::ProfileFolderReader reader() const {
        auto gate = release;
        auto count = started;
        return [gate, count](const QString&,
                             const QString& relative_path,
                             const sak::ProfileFolderReadControl& control) {
            ++*count;
            sak::ProfileFolderListing listing;
            listing.relative_path = relative_path;
            QElapsedTimer held;
            held.start();
            while (!gate->tryAcquire(1, kReleasePollMs) && held.elapsed() < kMaxHoldMs) {
                if (control.is_cancelled && control.is_cancelled()) {
                    listing.cancelled = true;
                    return listing;
                }
            }
            listing.exists = true;
            sak::ProfileFolderEntry file;
            file.kind = sak::ProfileFolderEntry::Kind::File;
            file.name = QStringLiteral("held.txt");
            file.size_bytes = 3;
            listing.children.append(file);
            listing.size_bytes = 3;
            listing.file_count = 1;
            return listing;
        };
    }
};

}  // namespace

class PerUserCustomizationDialogTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();
    void opensBeforeTheReadEnds();
    void rowsFillInAsFoldersArrive();
    void stopLeavesUnreadFoldersMarked();
    void unopenableFolderIsSaidInPlace();
    void closingWhileReadingDoesNotWait();
    void aLargeFolderArrivesWhole();
    void aFolderPastTheCapKeepsItsCheckBox();
    void listingKeepsTheDialogsRules();
    void treeShowsTheListing();
    void missingFolderIsNotFound();
    void customFolderTotalsStopAtTheCap();
};

void PerUserCustomizationDialogTests::cleanup() {
    // A read let go by a test (stopped or abandoned) must end before the next test starts.
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kReadTimeoutMs));
}

void PerUserCustomizationDialogTests::opensBeforeTheReadEnds() {
    HeldReader held;
    sak::UserProfile profile =
        profileWith(QStringLiteral("X:/Users/Tester"),
                    {QStringLiteral("Documents"), QStringLiteral("Downloads")});
    QElapsedTimer clock;
    clock.start();
    sak::PerUserCustomizationDialog dialog(profile, nullptr, held.reader());
    // The constructor returned while the reader still holds the first folder.
    QVERIFY(clock.elapsed() < kOpenBudgetMs);
    QVERIFY(dialog.isReadingFolders());

    auto* strip = dialog.findChild<sak::BusyStrip*>();
    QVERIFY(strip != nullptr);
    QVERIFY(strip->isBusy());
    QVERIFY(!strip->isHidden());
    QVERIFY2(strip->text().contains(QStringLiteral("Tester")), qPrintable(strip->text()));

    auto* tree = dialog.findChild<QTreeWidget*>();
    QVERIFY(tree != nullptr);
    QCOMPARE(tree->topLevelItemCount(), 2);
    QTRY_COMPARE_WITH_TIMEOUT(held.started->load(), 1, kReadTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(tree->topLevelItem(0)->text(kFolderColumnSize),
                              QStringLiteral("Reading..."),
                              kReadTimeoutMs);
    QCOMPARE(tree->topLevelItem(1)->text(kFolderColumnSize), QStringLiteral("Waiting"));

    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    held.release->release(2);
    QVERIFY(finished.wait(kReadTimeoutMs));
    QVERIFY(!dialog.isReadingFolders());
    QVERIFY(strip->isHidden());
}

void PerUserCustomizationDialogTests::rowsFillInAsFoldersArrive() {
    HeldReader held;
    sak::UserProfile profile =
        profileWith(QStringLiteral("X:/Users/Tester"),
                    {QStringLiteral("Documents"), QStringLiteral("Downloads")});
    sak::PerUserCustomizationDialog dialog(profile, nullptr, held.reader());
    auto* tree = dialog.findChild<QTreeWidget*>();
    QVERIFY(tree != nullptr);

    held.release->release(1);
    QTRY_COMPARE_WITH_TIMEOUT(tree->topLevelItem(0)->childCount(), 1, kReadTimeoutMs);
    // The first folder is whole while the second is still being read.
    QCOMPARE(tree->topLevelItem(0)->text(kFolderColumnSize), sak::formatBytes(qint64{3}));
    QCOMPARE(tree->topLevelItem(0)->text(kFolderColumnFiles), QStringLiteral("1"));
    QCOMPARE(tree->topLevelItem(0)->child(0)->text(0), QStringLiteral("held.txt"));
    QVERIFY(dialog.isReadingFolders());
    QCOMPARE(tree->topLevelItem(1)->childCount(), 0);

    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    held.release->release(1);
    QVERIFY(finished.wait(kReadTimeoutMs));
    QCOMPARE(tree->topLevelItem(1)->childCount(), 1);
}

void PerUserCustomizationDialogTests::stopLeavesUnreadFoldersMarked() {
    HeldReader held;
    sak::UserProfile profile =
        profileWith(QStringLiteral("X:/Users/Tester"),
                    {QStringLiteral("Documents"), QStringLiteral("Downloads")});
    sak::PerUserCustomizationDialog dialog(profile, nullptr, held.reader());
    auto* strip = dialog.findChild<sak::BusyStrip*>();
    QVERIFY(strip != nullptr);
    auto* stop = strip->findChild<QPushButton*>();
    QVERIFY(stop != nullptr);
    QVERIFY(!stop->isHidden());
    QTRY_COMPARE_WITH_TIMEOUT(held.started->load(), 1, kReadTimeoutMs);

    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    stop->click();
    QVERIFY(finished.wait(kReadTimeoutMs));
    auto* tree = dialog.findChild<QTreeWidget*>();
    QCOMPARE(tree->topLevelItem(0)->text(kFolderColumnSize), QStringLiteral("Not read"));
    QCOMPARE(tree->topLevelItem(1)->text(kFolderColumnSize), QStringLiteral("Not read"));
    QVERIFY(!strip->isHidden());
    QVERIFY2(strip->text().startsWith(QStringLiteral("Stopped.")), qPrintable(strip->text()));
    // The folders stay chosen: stopping the read does not change the backup.
    QCOMPARE(tree->topLevelItem(0)->checkState(0), Qt::Checked);
}

void PerUserCustomizationDialogTests::unopenableFolderIsSaidInPlace() {
    const sak::ProfileFolderReader reader =
        [](const QString&, const QString& relative_path, const sak::ProfileFolderReadControl&) {
            sak::ProfileFolderListing listing;
            listing.relative_path = relative_path;
            listing.exists = true;
            if (relative_path == QStringLiteral("AppData\\Local")) {
                listing.error = QStringLiteral("Access is denied.");
            }
            return listing;
        };
    sak::UserProfile profile =
        profileWith(QStringLiteral("X:/Users/Tester"),
                    {QStringLiteral("Documents"), QStringLiteral("AppData\\Local")});
    sak::PerUserCustomizationDialog dialog(profile, nullptr, reader);
    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    QVERIFY(finished.wait(kReadTimeoutMs));

    auto* tree = dialog.findChild<QTreeWidget*>();
    QCOMPARE(tree->topLevelItem(0)->text(kFolderColumnSize), sak::formatBytes(qint64{0}));
    QCOMPARE(tree->topLevelItem(1)->text(kFolderColumnSize), QStringLiteral("Can't open"));
    QCOMPARE(tree->topLevelItem(1)->toolTip(kFolderColumnSize),
             QStringLiteral("Access is denied."));
    auto* strip = dialog.findChild<sak::BusyStrip*>();
    QVERIFY(!strip->isHidden());
    QVERIFY2(strip->text().contains(QStringLiteral("AppData\\Local (Access is denied.)")),
             qPrintable(strip->text()));
}

void PerUserCustomizationDialogTests::closingWhileReadingDoesNotWait() {
    sak::UserProfile profile = profileWith(QStringLiteral("X:/Users/Tester"),
                                           {QStringLiteral("Documents")});
    profile.folder_selections[0].selected = false;
    HeldReader held;
    auto dialog =
        std::make_unique<sak::PerUserCustomizationDialog>(profile, nullptr, held.reader());
    QTRY_COMPARE_WITH_TIMEOUT(held.started->load(), 1, kReadTimeoutMs);
    QElapsedTimer clock;
    clock.start();
    dialog->reject();
    dialog.reset();
    // The reader still holds the folder: a teardown that waited for it would take kMaxHoldMs.
    QVERIFY(clock.elapsed() < kOpenBudgetMs);
    // Cancel left the caller's profile as it was.
    QVERIFY(!profile.folder_selections[0].selected);
    // The abandoned read sees its cancel and ends on its own (cleanup() waits for it).
}

// A folder with thousands of rows goes into the tree a slice per event-loop turn, so the GUI thread
// is never held for the whole folder; every row arrives, in the listing's order.
void PerUserCustomizationDialogTests::aLargeFolderArrivesWhole() {
    constexpr int kRows = 4500;
    const sak::ProfileFolderReader reader =
        [](const QString&, const QString& relative_path, const sak::ProfileFolderReadControl&) {
            sak::ProfileFolderListing listing;
            listing.relative_path = relative_path;
            listing.exists = true;
            for (int i = 0; i < kRows; ++i) {
                sak::ProfileFolderEntry file;
                file.kind = sak::ProfileFolderEntry::Kind::File;
                file.name = QStringLiteral("f%1.txt").arg(i, 4, 10, QLatin1Char('0'));
                listing.children.append(file);
            }
            listing.file_count = kRows;
            return listing;
        };
    sak::UserProfile profile = profileWith(QStringLiteral("X:/Users/Tester"),
                                           {QStringLiteral("Downloads")});
    sak::PerUserCustomizationDialog dialog(profile, nullptr, reader);
    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    QVERIFY(finished.wait(kReadTimeoutMs));
    QVERIFY(!dialog.isReadingFolders());
    QTreeWidgetItem* downloads = dialog.findChild<QTreeWidget*>()->topLevelItem(0);
    QCOMPARE(downloads->childCount(), kRows);
    QCOMPARE(downloads->child(0)->text(0), QStringLiteral("f0000.txt"));
    QCOMPARE(downloads->child(kRows - 1)->text(0), QStringLiteral("f4499.txt"));
    QCOMPARE(downloads->child(kRows - 1)->checkState(0), Qt::Checked);
}

// A folder with more than 500 entries ends in a "... (N more items)" row. That row had no check
// state, and Qt's tri-state folder then showed no check box at all (seen on testpc2's AppData
// (Local)): a Downloads that size could be neither ticked nor unticked.
void PerUserCustomizationDialogTests::aFolderPastTheCapKeepsItsCheckBox() {
    const sak::ProfileFolderReader reader =
        [](const QString&, const QString& relative_path, const sak::ProfileFolderReadControl&) {
            sak::ProfileFolderListing listing;
            listing.relative_path = relative_path;
            listing.exists = true;
            sak::ProfileFolderEntry file;
            file.kind = sak::ProfileFolderEntry::Kind::File;
            file.name = QStringLiteral("setup.exe");
            listing.children.append(file);
            sak::ProfileFolderEntry more;
            more.kind = sak::ProfileFolderEntry::Kind::More;
            more.more_count = 12;
            listing.children.append(more);
            listing.file_count = 1;
            return listing;
        };
    sak::UserProfile profile = profileWith(QStringLiteral("X:/Users/Tester"),
                                           {QStringLiteral("Downloads")});
    sak::PerUserCustomizationDialog dialog(profile, nullptr, reader);
    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    QVERIFY(finished.wait(kReadTimeoutMs));
    QTreeWidgetItem* downloads = dialog.findChild<QTreeWidget*>()->topLevelItem(0);
    QCOMPARE(downloads->child(1)->text(0), QStringLiteral("... (12 more items)"));
    QVERIFY(downloads->data(0, Qt::CheckStateRole).isValid());
    QCOMPARE(downloads->checkState(0), Qt::Checked);
    downloads->setCheckState(0, Qt::Unchecked);
    QCOMPARE(downloads->child(1)->checkState(0), Qt::Unchecked);
    QCOMPARE(downloads->checkState(0), Qt::Unchecked);
}

void PerUserCustomizationDialogTests::listingKeepsTheDialogsRules() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QDir profile(root.path());
    QVERIFY(profile.mkpath(QStringLiteral("Docs/Sub/Deep")));
    QVERIFY(profile.mkpath(QStringLiteral("Docs/Many")));
    QVERIFY(writeFile(profile.filePath(QStringLiteral("Docs/b.txt")), 10));
    QVERIFY(writeFile(profile.filePath(QStringLiteral("Docs/a.txt")), 20));
    QVERIFY(writeFile(profile.filePath(QStringLiteral("Docs/Sub/inner.txt")), 7));
    QVERIFY(writeFile(profile.filePath(QStringLiteral("Docs/Sub/Deep/too-deep.txt")), 1000));
    const int many = sak::kProfileFolderEntriesPerFolder + 3;
    for (int i = 0; i < many; ++i) {
        QVERIFY(writeFile(profile.filePath(
                              QStringLiteral("Docs/Many/f%1.txt").arg(i, 4, 10, QLatin1Char('0'))),
                          1));
    }

    int last_count = 0;
    sak::ProfileFolderReadControl control;
    control.on_entry = [&last_count](int entries) {
        last_count = entries;
    };
    const sak::ProfileFolderListing listing =
        sak::readProfileFolder(root.path(), QStringLiteral("Docs"), control);
    QVERIFY(listing.exists);
    QVERIFY(listing.error.isEmpty());
    QVERIFY(!listing.cancelled);

    // Folders first, then files, each by name.
    QCOMPARE(listing.children.size(), qsizetype{4});
    QCOMPARE(listing.children[0].name, QStringLiteral("Many"));
    QCOMPARE(listing.children[1].name, QStringLiteral("Sub"));
    QCOMPARE(listing.children[2].name, QStringLiteral("a.txt"));
    QCOMPARE(listing.children[3].name, QStringLiteral("b.txt"));

    // Two levels: Sub's own entries are listed, Deep's are not, and Deep has no size.
    const sak::ProfileFolderEntry& sub = listing.children[1];
    QCOMPARE(sub.kind, sak::ProfileFolderEntry::Kind::Directory);
    QCOMPARE(sub.children.size(), qsizetype{2});
    QCOMPARE(sub.children[0].name, QStringLiteral("Deep"));
    QVERIFY(sub.children[0].children.isEmpty());
    QCOMPARE(sub.children[0].size_bytes, qint64{0});
    QCOMPARE(sub.size_bytes, qint64{7});
    QCOMPARE(sub.file_count, 1);

    // 500 entries a folder, the rest in one row that counts them.
    const sak::ProfileFolderEntry& many_dir = listing.children[0];
    QCOMPARE(many_dir.children.size(), qsizetype{sak::kProfileFolderEntriesPerFolder + 1});
    QCOMPARE(many_dir.children.last().kind, sak::ProfileFolderEntry::Kind::More);
    QCOMPARE(many_dir.children.last().more_count, 3);
    QCOMPARE(many_dir.file_count, sak::kProfileFolderEntriesPerFolder);

    QCOMPARE(listing.size_bytes, qint64{7 + 20 + 10 + sak::kProfileFolderEntriesPerFolder});
    QCOMPARE(listing.file_count, 1 + 2 + sak::kProfileFolderEntriesPerFolder);
    QVERIFY(last_count > sak::kProfileFolderEntriesPerFolder);

    std::atomic_bool stop{true};
    control.is_cancelled = [&stop] {
        return stop.load();
    };
    QVERIFY(sak::readProfileFolder(root.path(), QStringLiteral("Docs"), control).cancelled);
}

void PerUserCustomizationDialogTests::treeShowsTheListing() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QDir profile(root.path());
    QVERIFY(profile.mkpath(QStringLiteral("Documents/Work")));
    QVERIFY(writeFile(profile.filePath(QStringLiteral("Documents/Work/plan.txt")), 40));
    QVERIFY(writeFile(profile.filePath(QStringLiteral("Documents/note.txt")), 2));

    sak::UserProfile user = profileWith(root.path(), {QStringLiteral("Documents")});
    user.folder_selections[0].selected = false;
    sak::PerUserCustomizationDialog dialog(user);
    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    QVERIFY(finished.wait(kReadTimeoutMs));

    auto* tree = dialog.findChild<QTreeWidget*>();
    QTreeWidgetItem* documents = tree->topLevelItem(0);
    QCOMPARE(documents->text(0), QStringLiteral("Documents"));
    QCOMPARE(documents->text(kFolderColumnSize), sak::formatBytes(qint64{42}));
    QCOMPARE(documents->text(kFolderColumnFiles), QStringLiteral("2"));
    QCOMPARE(documents->checkState(0), Qt::Unchecked);
    QCOMPARE(documents->childCount(), 2);
    QTreeWidgetItem* work = documents->child(0);
    QCOMPARE(work->text(0), QStringLiteral("[DIR] Work"));
    QCOMPARE(work->text(kFolderColumnSize), sak::formatBytes(qint64{40}));
    QCOMPARE(work->text(kFolderColumnFiles), QStringLiteral("1"));
    QCOMPARE(work->checkState(0), Qt::Unchecked);
    QCOMPARE(work->child(0)->text(0), QStringLiteral("plan.txt"));
    QTreeWidgetItem* note = documents->child(1);
    QCOMPARE(note->text(0), QStringLiteral("note.txt"));
    QCOMPARE(note->text(kFolderColumnSize), sak::formatBytes(qint64{2}));
    QCOMPARE(note->text(kFolderColumnFiles), QStringLiteral("-"));
    QVERIFY(note->flags().testFlag(Qt::ItemIsUserCheckable));
}

void PerUserCustomizationDialogTests::missingFolderIsNotFound() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const sak::ProfileFolderListing listing =
        sak::readProfileFolder(root.path(), QStringLiteral("Nowhere"), {});
    QVERIFY(!listing.exists);
    QVERIFY(listing.error.isEmpty());

    sak::UserProfile user = profileWith(root.path(), {QStringLiteral("Nowhere")});
    sak::PerUserCustomizationDialog dialog(user);
    QSignalSpy finished(&dialog, &sak::PerUserCustomizationDialog::folderReadingFinished);
    QVERIFY(finished.wait(kReadTimeoutMs));
    auto* tree = dialog.findChild<QTreeWidget*>();
    QCOMPARE(tree->topLevelItem(0)->text(kFolderColumnSize), QStringLiteral("Not Found"));
    QCOMPARE(tree->topLevelItem(0)->text(kFolderColumnFiles), QStringLiteral("-"));
}

void PerUserCustomizationDialogTests::customFolderTotalsStopAtTheCap() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QDir dir(root.path());
    QVERIFY(dir.mkpath(QStringLiteral("a/b")));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("top.bin")), 5));
    QVERIFY(writeFile(dir.filePath(QStringLiteral("a/b/low.bin")), 6));
    const sak::CustomFolderTotals totals = sak::sumCustomFolder(root.path(), {});
    QCOMPARE(totals.size_bytes, qint64{11});
    QCOMPARE(totals.file_count, 2);
    QVERIFY(!totals.cancelled);
    QVERIFY(sak::sumCustomFolder(root.path(), [] { return true; }).cancelled);
}

QTEST_MAIN(PerUserCustomizationDialogTests)
#include "test_per_user_customization_dialog.moc"
