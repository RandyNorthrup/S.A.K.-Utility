// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/email_attachments_browser_dialog.h"
#include "sak/email_inspector_controller.h"
#include "sak/thread_custody.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QLabel>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <atomic>
#include <memory>

namespace {

constexpr qint64 kStuckSafetyMs = 60'000;
constexpr int kStuckTimeoutMs = 60'000;

/// A background task that does not return until the test lets it: one stuck past its cancel.
struct StuckTask {
    std::atomic<bool> entered{false};
    std::atomic<bool> may_return{false};
    std::atomic<bool> returned{false};

    static std::function<void()> body(const std::shared_ptr<StuckTask>& facts) {
        return [facts]() {
            facts->entered.store(true);
            QElapsedTimer safety;
            safety.start();
            while (!facts->may_return.load() && safety.elapsed() < kStuckSafetyMs) {
                QThread::msleep(5);
            }
            facts->returned.store(true);
        };
    }
};

}  // namespace

class EmailAttachmentsBrowserDialogTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyHeaderFitsItsColumn();
    void controllerNoFileFailuresCarryRequestIdentity();
    void parserFolderErrorRestoresRequestIdentity();
    void parserItemErrorRestoresRequestIdentity();
    void wrongFolderFailureDoesNotAdvance();
    void matchingFolderFailureAdvancesOnce();
    void wrongItemFailureDoesNotAdvance();
    void matchingItemFailureAdvancesOnce();
    void genericErrorIsVisibleWithoutMutatingState();
    void specificAndGenericSaveErrorsCountOnce();
    void controllerCancelAndTeardownDoNotWaitForATask();
    void controllerSettlesAndClosesWhenACancelledTaskReturns();

private:
    static void finishInitialEmptyScan(sak::EmailAttachmentsBrowserDialog* dialog);
};

void EmailAttachmentsBrowserDialogTests::finishInitialEmptyScan(
    sak::EmailAttachmentsBrowserDialog* dialog) {
    QApplication::processEvents();
    QVERIFY(dialog->m_scan_complete);
    QVERIFY(dialog->m_status_label != nullptr);
}

void EmailAttachmentsBrowserDialogTests::controllerNoFileFailuresCarryRequestIdentity() {
    EmailInspectorController controller;
    QSignalSpy folder_failed(&controller, &EmailInspectorController::folderItemsFailed);
    QSignalSpy detail_failed(&controller, &EmailInspectorController::itemDetailFailed);
    QSignalSpy attachment_failed(&controller, &EmailInspectorController::attachmentContentFailed);

    controller.loadFolderItems(42, 7, 10);
    controller.loadItemDetail(99);
    controller.loadAttachmentContent(123, 4);

    QCOMPARE(folder_failed.count(), 1);
    QCOMPARE(folder_failed.first().at(0).toULongLong(), 42ULL);
    QCOMPARE(folder_failed.first().at(1).toInt(), 7);
    QCOMPARE(detail_failed.count(), 1);
    QCOMPARE(detail_failed.first().at(0).toULongLong(), 99ULL);
    QCOMPARE(attachment_failed.count(), 1);
    QCOMPARE(attachment_failed.first().at(0).toULongLong(), 123ULL);
    QCOMPARE(attachment_failed.first().at(1).toInt(), 4);
}

void EmailAttachmentsBrowserDialogTests::parserFolderErrorRestoresRequestIdentity() {
    EmailInspectorController controller;
    controller.m_state = EmailInspectorController::State::LoadingFolderItems;
    controller.m_folder_request_pending = true;
    controller.m_pending_folder_id = 42;
    controller.m_pending_folder_offset = 7;
    QSignalSpy folder_failed(&controller, &EmailInspectorController::folderItemsFailed);
    QSignalSpy generic_error(&controller, &EmailInspectorController::errorOccurred);

    controller.handleParserError(QStringLiteral("parser folder failure"));

    QCOMPARE(folder_failed.count(), 1);
    QCOMPARE(folder_failed.first().at(0).toULongLong(), 42ULL);
    QCOMPARE(folder_failed.first().at(1).toInt(), 7);
    QCOMPARE(folder_failed.first().at(2).toString(), QStringLiteral("parser folder failure"));
    QCOMPARE(generic_error.count(), 1);
    QVERIFY(!controller.m_folder_request_pending);
    QCOMPARE(controller.currentState(), EmailInspectorController::State::Idle);
}

void EmailAttachmentsBrowserDialogTests::parserItemErrorRestoresRequestIdentity() {
    EmailInspectorController controller;
    controller.m_state = EmailInspectorController::State::LoadingItemDetail;
    controller.m_detail_request_pending = true;
    controller.m_pending_detail_id = 99;
    QSignalSpy detail_failed(&controller, &EmailInspectorController::itemDetailFailed);
    QSignalSpy generic_error(&controller, &EmailInspectorController::errorOccurred);

    controller.handleParserError(QStringLiteral("parser item failure"));

    QCOMPARE(detail_failed.count(), 1);
    QCOMPARE(detail_failed.first().at(0).toULongLong(), 99ULL);
    QCOMPARE(detail_failed.first().at(1).toString(), QStringLiteral("parser item failure"));
    QCOMPARE(generic_error.count(), 1);
    QVERIFY(!controller.m_detail_request_pending);
    QCOMPARE(controller.currentState(), EmailInspectorController::State::Idle);
}

void EmailAttachmentsBrowserDialogTests::wrongFolderFailureDoesNotAdvance() {
    EmailInspectorController controller;
    sak::EmailAttachmentsBrowserDialog dialog(&controller, {});
    finishInitialEmptyScan(&dialog);
    dialog.m_all_folder_ids = {10};
    dialog.m_folders_scanned = 0;
    dialog.m_current_folder_offset = 3;
    dialog.m_scan_complete = false;

    Q_EMIT controller.folderItemsFailed(11, 3, QStringLiteral("wrong folder"));

    QCOMPARE(dialog.m_folders_scanned, 0);
    QCOMPARE(dialog.m_current_folder_offset, 3);
    QVERIFY(!dialog.m_status_label->text().contains(QStringLiteral("wrong folder")));
}

void EmailAttachmentsBrowserDialogTests::matchingFolderFailureAdvancesOnce() {
    EmailInspectorController controller;
    sak::EmailAttachmentsBrowserDialog dialog(&controller, {});
    finishInitialEmptyScan(&dialog);
    dialog.m_all_folder_ids = {10, 20};
    dialog.m_folders_scanned = 0;
    dialog.m_current_folder_offset = 3;
    dialog.m_scan_complete = false;

    Q_EMIT controller.folderItemsFailed(10, 3, QStringLiteral("folder read failed"));

    QCOMPARE(dialog.m_folders_scanned, 1);
    QCOMPARE(dialog.m_current_folder_offset, 0);
    QCOMPARE(dialog.m_status_label->text(),
             QStringLiteral("Skipped folder 10: folder read failed"));
}

void EmailAttachmentsBrowserDialogTests::wrongItemFailureDoesNotAdvance() {
    EmailInspectorController controller;
    sak::EmailAttachmentsBrowserDialog dialog(&controller, {});
    finishInitialEmptyScan(&dialog);
    dialog.m_pending_detail_ids = {100};
    dialog.m_details_loaded = 0;
    dialog.m_details_total = 1;
    dialog.m_scan_complete = false;

    Q_EMIT controller.itemDetailFailed(101, QStringLiteral("wrong item"));

    QCOMPARE(dialog.m_details_loaded, 0);
    QVERIFY(!dialog.m_status_label->text().contains(QStringLiteral("wrong item")));
}

void EmailAttachmentsBrowserDialogTests::matchingItemFailureAdvancesOnce() {
    EmailInspectorController controller;
    sak::EmailAttachmentsBrowserDialog dialog(&controller, {});
    finishInitialEmptyScan(&dialog);
    dialog.m_pending_detail_ids = {100, 200};
    dialog.m_details_loaded = 0;
    dialog.m_details_total = 2;
    dialog.m_scan_complete = false;

    Q_EMIT controller.itemDetailFailed(100, QStringLiteral("detail read failed"));

    QCOMPARE(dialog.m_details_loaded, 1);
    QCOMPARE(dialog.m_status_label->text(), QStringLiteral("Skipped item 100: detail read failed"));
}

void EmailAttachmentsBrowserDialogTests::genericErrorIsVisibleWithoutMutatingState() {
    EmailInspectorController controller;
    sak::EmailAttachmentsBrowserDialog dialog(&controller, {});
    finishInitialEmptyScan(&dialog);
    dialog.m_all_folder_ids = {10};
    dialog.m_pending_detail_ids = {100};
    dialog.m_folders_scanned = 0;
    dialog.m_current_folder_offset = 3;
    dialog.m_details_loaded = 0;
    dialog.m_details_total = 1;
    dialog.m_scan_complete = false;

    Q_EMIT controller.errorOccurred(QStringLiteral("generic failure"));

    QCOMPARE(dialog.m_folders_scanned, 0);
    QCOMPARE(dialog.m_current_folder_offset, 3);
    QCOMPARE(dialog.m_details_loaded, 0);
    QCOMPARE(dialog.m_status_label->text(),
             QStringLiteral("Attachment browser error: generic failure"));
    QCOMPARE(dialog.m_status_label->textFormat(), Qt::PlainText);
    QCOMPARE(dialog.m_status_label->accessibleDescription(),
             QStringLiteral("Attachment browser status"));
}

void EmailAttachmentsBrowserDialogTests::specificAndGenericSaveErrorsCountOnce() {
    EmailInspectorController controller;
    sak::EmailAttachmentsBrowserDialog dialog(&controller, {});
    finishInitialEmptyScan(&dialog);
    dialog.m_scan_complete = true;
    QTemporaryDir output;
    QVERIFY(output.isValid());
    const sak::AttachmentRef first{.message_id = 1, .index = 0};
    const sak::AttachmentRef second{.message_id = 2, .index = 0};
    QVERIFY(dialog.m_batch_save.begin(output.path(), {first, second}));

    Q_EMIT controller.attachmentContentFailed(1, 0, QStringLiteral("specific failure"));
    QCOMPARE(dialog.m_batch_save.failed(), 1);
    QCOMPARE(dialog.m_batch_save.expectedCount(), 2);
    QVERIFY(dialog.m_batch_save.isActive());

    Q_EMIT controller.errorOccurred(QStringLiteral("specific failure"));
    QCOMPARE(dialog.m_batch_save.failed(), 1);
    QCOMPARE(dialog.m_batch_save.expectedCount(), 2);
    QVERIFY(dialog.m_batch_save.isActive());

    Q_EMIT controller.attachmentContentReady(
        2, 0, QByteArrayLiteral("saved"), QStringLiteral("saved.txt"));
    QVERIFY(!dialog.m_batch_save.isActive());
    QCOMPARE(dialog.m_status_label->text(), QStringLiteral("Saved 1 of 2 attachments (1 failed)"));
}

// UI re-check N4: the Select column's fixed width cut its header to "Selec".
void EmailAttachmentsBrowserDialogTests::everyHeaderFitsItsColumn() {
    EmailInspectorController controller;
    sak::EmailAttachmentsBrowserDialog dialog(&controller, {});
    QHeaderView* header = dialog.m_table->horizontalHeader();
    QVERIFY(sak::hasReadableColumns(header));
    QApplication::processEvents();
    for (int section = 0; section + 1 < header->count(); ++section) {
        QVERIFY2(header->sectionSize(section) >= header->sectionSizeHint(section),
                 qPrintable(QStringLiteral("column %1: %2 px, header needs %3")
                                .arg(section)
                                .arg(header->sectionSize(section))
                                .arg(header->sectionSizeHint(section))));
    }
}

// Cancel, Close and the controller's destructor waited on the GUI thread for every background task
// (search, export, profile work, an MBOX attachment read) to return. A task stuck past its cancel
// now leaves both at once: Cancel keeps the state, so new work stays refused, and teardown hands
// the task, with the parsers and workers it reads, to custody until it returns.
void EmailAttachmentsBrowserDialogTests::controllerCancelAndTeardownDoNotWaitForATask() {
    const auto facts = std::make_shared<StuckTask>();
    auto controller = std::make_unique<EmailInspectorController>();
    controller->setState(EmailInspectorController::State::Searching);
    controller->runTracked(StuckTask::body(facts));
    QTRY_VERIFY_WITH_TIMEOUT(facts->entered.load(), kStuckTimeoutMs);

    controller->cancelOperation();
    QVERIFY2(!facts->returned.load(), "Cancel waited for the task");
    QCOMPARE(controller->currentState(), EmailInspectorController::State::Searching);

    const int custody_before = sak::ThreadCustody::retainedCount();
    controller.reset();
    QVERIFY2(!facts->returned.load(), "teardown waited for the task");
    QCOMPARE(sak::ThreadCustody::retainedCount(), custody_before + 1);

    facts->may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(sak::ThreadCustody::retainedCount(), custody_before, kStuckTimeoutMs);
}

// The other half: once the canceled task returns, the controller settles at Idle, and a Close
// asked for meanwhile happens then, not while the task could still be reading the parser.
void EmailAttachmentsBrowserDialogTests::controllerSettlesAndClosesWhenACancelledTaskReturns() {
    const auto facts = std::make_shared<StuckTask>();
    EmailInspectorController controller;
    QSignalSpy closed(&controller, &EmailInspectorController::fileClosed);
    controller.setState(EmailInspectorController::State::Exporting);
    controller.runTracked(StuckTask::body(facts));
    QTRY_VERIFY_WITH_TIMEOUT(facts->entered.load(), kStuckTimeoutMs);

    controller.closeFile();
    QVERIFY2(!facts->returned.load(), "Close waited for the task");
    QCOMPARE(closed.count(), 0);
    QCOMPARE(controller.currentState(), EmailInspectorController::State::Exporting);

    facts->may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(closed.count(), 1, kStuckTimeoutMs);
    QCOMPARE(controller.currentState(), EmailInspectorController::State::Idle);
}

QTEST_MAIN(EmailAttachmentsBrowserDialogTests)
#include "test_email_attachments_browser_dialog.moc"
