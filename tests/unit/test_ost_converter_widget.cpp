// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ost_converter_widget.cpp
/// @brief The converter tab: what a queue row says, and the options it hands the worker.

#include "sak/field_label_policy.h"
#include "sak/ost_converter_constants.h"
#include "sak/ost_converter_widget.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"

#include <QApplication>
#include <QCheckBox>
#include <QDateEdit>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QtTest/QtTest>

class OstConverterWidgetTests : public QObject {
    Q_OBJECT

private:
    static void addQueueRow(sak::OstConverterWidget& widget) {
        sak::OstConversionJob job;
        job.display_name = QStringLiteral("mail.pst");
        widget.onFileAdded(0, job);
    }

    static QString rowStatus(const sak::OstConverterWidget& widget) {
        return widget.m_queue_table->item(0, sak::ost::ColStatus)->text();
    }

private Q_SLOTS:
    // Fix batch 5 (F): the end of every run sent (0, 0) to hide the status bar's bar, and (0, 0)
    // is its busy state: the bar ran on, after a run whose files all failed before their first
    // item too. A run that converted nothing resets the bar, as when idle; one that converted a
    // file ends it full.
    void aRunThatConvertedNothingLeavesNoBusyBar() {
        sak::OstConverterWidget widget;
        QSignalSpy progress(&widget, &sak::OstConverterWidget::progressUpdate);
        QSignalSpy reset(&widget, &sak::OstConverterWidget::progressReset);
        sak::OstConversionBatchResult result;
        result.files_total = 2;
        result.files_failed = 2;
        widget.onAllConversionsComplete(result);
        QCOMPARE(reset.count(), 1);
        QVERIFY(progress.isEmpty());
        result.files_succeeded = 1;
        result.files_failed = 1;
        widget.onAllConversionsComplete(result);
        QCOMPARE(reset.count(), 1);
        QCOMPARE(progress.size(), 1);
        QCOMPARE(progress.last().at(0).toInt(), 2);
        QCOMPARE(progress.last().at(1).toInt(), 2);
    }

    // Review 2 (S17): the filters' fields started at 120, 96 and 108 px.
    void theFilterFieldsShareALeftEdge() {
        sak::OstConverterWidget widget;
        widget.resize(1280, 860);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        const auto left = [&widget](const QWidget* field) {
            return field->mapTo(&widget, QPoint(0, 0)).x();
        };
        QVERIFY(widget.m_date_from_edit->isVisible());
        QCOMPARE(left(widget.m_sender_filter_edit), left(widget.m_date_from_edit));
        QCOMPARE(left(widget.m_recipient_filter_edit), left(widget.m_date_from_edit));
    }

    // "Sender:", "Recipient:" and the dates' "to" stayed black beside their gray fields (screen
    // check, 2027-01-01).
    void aFilterLabelDimsWithItsField() {
        sak::ui::installFieldLabelPolicy(*qApp);
        sak::OstConverterWidget widget;
        widget.show();  // the policy takes a label on when it is first polished
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        int labels = 0;
        const auto agree = [&widget, &labels]() {
            labels = 0;
            for (const QLabel* label : widget.m_filter_group->findChildren<QLabel*>()) {
                if (label->buddy() == nullptr ||
                    label->isEnabled() != label->buddy()->isEnabled()) {
                    qWarning() << label->text() << label->isEnabled();
                    return false;
                }
                ++labels;
            }
            return true;
        };
        widget.m_filters_enabled_check->setChecked(false);  // an earlier test's choice was kept
        QVERIFY(!widget.m_sender_filter_edit->isEnabled());
        QVERIFY(agree());
        QCOMPARE(labels, 3);
        widget.m_filters_enabled_check->setChecked(true);
        QVERIFY(widget.m_sender_filter_edit->isEnabled());
        QVERIFY(!widget.m_date_to_edit->isEnabled());
        QVERIFY(agree());
        widget.m_date_filter_check->setChecked(true);
        QVERIFY(widget.m_date_to_edit->isEnabled());
        QVERIFY(agree());
    }

    // A partial conversion once read Complete, because the row had its own rule: "failed" only
    // when nothing at all was written.
    void aRowWithAnyFailedItemReadsFailed() {
        sak::OstConverterWidget widget;
        addQueueRow(widget);
        sak::OstConversionResult result;
        result.items_converted = 780;
        result.items_failed = 3;
        widget.onFileConversionComplete(0, result);
        QCOMPARE(rowStatus(widget), QStringLiteral("Failed"));
        QCOMPARE(widget.m_queue_table->item(0, sak::ost::ColProgress)->text(),
                 QStringLiteral("780 messages converted, 3 failed"));
    }

    void aRowWithARecordedErrorReadsFailed() {
        sak::OstConverterWidget widget;
        addQueueRow(widget);
        sak::OstConversionResult result;
        result.items_converted = 10;
        result.errors.append(QStringLiteral("MBOX export did not finalize"));
        widget.onFileConversionComplete(0, result);
        QCOMPARE(rowStatus(widget), QStringLiteral("Failed"));
    }

    void aCleanRunReadsCompleteAndSaysWhatItLeftOut() {
        sak::OstConverterWidget widget;
        addQueueRow(widget);
        sak::OstConversionResult result;
        result.items_converted = 12;
        result.skipped_contacts = 4;
        result.skipped_calendar = 1;
        widget.onFileConversionComplete(0, result);
        QCOMPARE(rowStatus(widget), QStringLiteral("Complete"));
        QCOMPARE(widget.m_queue_table->item(0, sak::ost::ColProgress)->text(),
                 QStringLiteral("12 messages converted, 5 items left out (not mail)"));
    }

    void aCancelledRunReadsCancelled() {
        sak::OstConverterWidget widget;
        addQueueRow(widget);
        sak::OstConversionResult result;
        result.items_converted = 2;
        result.cancelled = true;
        widget.onFileConversionComplete(0, result);
        QCOMPARE(rowStatus(widget), QStringLiteral("Canceled"));
    }

    // Midnight on the end date left out everything sent that day.
    void theDateFilterCoversAllOfTheEndDate() {
        sak::OstConverterWidget widget;
        widget.m_filters_enabled_check->setChecked(true);
        widget.m_date_filter_check->setChecked(true);
        widget.m_date_from_edit->setDate(QDate(2026, 3, 1));
        widget.m_date_to_edit->setDate(QDate(2026, 3, 9));
        const sak::OstConversionConfig config = widget.buildConfig();
        QCOMPARE(config.date_from, QDate(2026, 3, 1).startOfDay());
        QCOMPARE(config.date_to, QDate(2026, 3, 9).endOfDay());
        QVERIFY(QDateTime(QDate(2026, 3, 9), QTime(17, 30)) <= config.date_to);
    }

    // The empty queue was a blank box (screen check, 2027-01-01), and Browse was filled beside the
    // page's one filled button, Convert.
    void anEmptyQueueSaysHowToFillIt() {
        sak::OstConverterWidget widget;
        const auto* empty = widget.m_queue_table->findChild<sak::ui::ViewEmptyState*>();
        QVERIFY(empty != nullptr);
        QVERIFY(empty->isOverlayVisible());
        QCOMPARE(empty->overlayText(),
                 QStringLiteral("Click Add Files to choose OST or PST files"));
        addQueueRow(widget);
        QVERIFY(!empty->isOverlayVisible());
        QCOMPARE(widget.m_browse_button->styleSheet(), sak::ui::kCompactSecondaryButtonStyle);
        QCOMPARE(widget.m_browse_button->text(), QStringLiteral("Browse..."));
    }

    void theQueueHasNoItemsColumn() {
        sak::OstConverterWidget widget;
        QCOMPARE(widget.m_queue_table->columnCount(), static_cast<int>(sak::ost::ColCount));
        QStringList headers;
        for (int col = 0; col < widget.m_queue_table->columnCount(); ++col) {
            headers.append(widget.m_queue_table->horizontalHeaderItem(col)->text());
        }
        QCOMPARE(headers,
                 QStringList({QStringLiteral("File"),
                              QStringLiteral("Size"),
                              QStringLiteral("Status"),
                              QStringLiteral("Progress")}));
    }

    // L13: View Report, Convert All and Cancel were a bar at the end of the scrolling form, out
    // of sight under a long queue. They are the Email page's footer actions, in footer order,
    // and still enable as a run starts and ends.
    void theRunButtonsAreFooterActions() {
        sak::OstConverterWidget widget;
        const auto* chrome = sak::PanelChrome::find(&widget);
        QVERIFY(chrome != nullptr && chrome->footerActions() != nullptr);
        const auto role = [](const QWidget* button) {
            return static_cast<sak::FooterRole>(button->property(sak::kFooterRoleProperty).toInt());
        };
        QCOMPARE(role(widget.m_view_report_button), sak::FooterRole::Action);
        QCOMPARE(role(widget.m_convert_button), sak::FooterRole::Primary);
        QCOMPARE(role(widget.m_cancel_button), sak::FooterRole::Cancel);
        for (const QPushButton* button :
             {widget.m_view_report_button, widget.m_convert_button, widget.m_cancel_button}) {
            QVERIFY2(chrome->footerActions()->isAncestorOf(button), qPrintable(button->text()));
        }
        // Nothing queued: nothing to convert, remove or clear (screen check, 2027-01-01).
        QVERIFY(!widget.m_convert_button->isEnabled());
        QVERIFY(!widget.m_remove_button->isEnabled());
        QVERIFY(!widget.m_clear_button->isEnabled());
        QVERIFY(!widget.m_cancel_button->isEnabled());
        QVERIFY(!widget.m_view_report_button->isEnabled());
        sak::OstConversionJob job;
        job.source_path = QStringLiteral("C:/mail/one.ost");
        widget.onFileAdded(0, job);
        QVERIFY(widget.m_convert_button->isEnabled());
        QVERIFY(widget.m_clear_button->isEnabled());
        QVERIFY(!widget.m_remove_button->isEnabled());
        widget.m_queue_table->setCurrentCell(0, 0);
        QVERIFY(widget.m_remove_button->isEnabled());
        widget.setConvertingState(true);
        QVERIFY(!widget.m_convert_button->isEnabled());
        QVERIFY(widget.m_cancel_button->isEnabled());
        QVERIFY(!widget.m_remove_button->isEnabled());
        widget.setConvertingState(false);
        QVERIFY(widget.m_convert_button->isEnabled());
        QVERIFY(!widget.m_cancel_button->isEnabled());
        widget.onQueueCleared();
        QVERIFY(!widget.m_convert_button->isEnabled());
        QVERIFY(!widget.m_clear_button->isEnabled());
    }

    // A whole store holding nothing is an answer, not a blank line in the queue.
    void aStoreWithNoMessagesSaysSo() {
        sak::OstConversionResult empty;
        QCOMPARE(sak::OstConverterWidget::progressSummary(empty),
                 QStringLiteral("No messages in this file"));
        sak::OstConversionResult only_other;
        only_other.skipped_calendar = 2;
        QCOMPARE(sak::OstConverterWidget::progressSummary(only_other),
                 QStringLiteral("0 messages converted, 2 items left out (not mail)"));
    }
};

QTEST_MAIN(OstConverterWidgetTests)
#include "test_ost_converter_widget.moc"
