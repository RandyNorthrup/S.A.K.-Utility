// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_busy_feedback.cpp
/// @brief The app's one busy pattern: BusyStrip's states, a button's busy state, and the
///        window-modal busy wait a synchronous caller uses.

#include "sak/busy_feedback.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QSemaphore>
#include <QSignalSpy>
#include <QThreadPool>
#include <QTimer>
#include <QtTest/QtTest>

#include <functional>
#include <memory>

namespace {

constexpr int kWaitMs = 10'000;
constexpr int kPollMs = 10;
constexpr int kAnswer = 42;
/// Held work lets itself go after this long, so a helper that wrongly waits on the GUI thread
/// fails its test in seconds instead of hanging it.
constexpr int kMaxHoldMs = 3000;

/// Work that holds until @p release is given (or kMaxHoldMs passes), then answers kAnswer.
std::function<int()> heldWork(const std::shared_ptr<QSemaphore>& release) {
    return [release] {
        QElapsedTimer held;
        held.start();
        while (!release->tryAcquire(1, kPollMs) && held.elapsed() < kMaxHoldMs) {}
        return kAnswer;
    };
}

/// The busy dialog runWithBusyDialog shows, once it is up.
QProgressDialog* openBusyDialog() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* dialog = qobject_cast<QProgressDialog*>(widget);
            dialog != nullptr && dialog->isVisible()) {
            return dialog;
        }
    }
    return nullptr;
}

}  // namespace

class BusyFeedbackTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();
    void stripShowsBusyThenHides();
    void stripCountsWithAPercentage();
    void stopSaysStoppingUntilTheOwnerEnds();
    void failureStaysInView();
    void buttonBusyAndBack();
    void busyDialogReturnsTheResult();
    void busyDialogCancelReturnsNothing();
    void quickWorkShowsNoDialog();
    void workThatCannotBeAbandonedHasNoCancel();
};

void BusyFeedbackTests::cleanup() {
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kWaitMs));
}

void BusyFeedbackTests::stripShowsBusyThenHides() {
    QWidget host;
    sak::BusyStrip strip(&host);
    QVERIFY(strip.isHidden());
    strip.start(QStringLiteral("Reading folders in Pat..."), QStringLiteral("Stop"));
    QVERIFY(strip.isBusy());
    QVERIFY(!strip.isHidden());
    QCOMPARE(strip.text(), QStringLiteral("Reading folders in Pat..."));
    auto* bar = strip.findChild<QProgressBar*>();
    QVERIFY(bar != nullptr);
    QCOMPARE(bar->maximum(), 0);  // busy, no count yet
    auto* stop = strip.findChild<QPushButton*>();
    QVERIFY(stop != nullptr && !stop->isHidden());
    strip.finish();
    QVERIFY(!strip.isBusy());
    QVERIFY(strip.isHidden());
    strip.finish(QStringLiteral("Found 3 user accounts"));
    QVERIFY(!strip.isHidden());
    QVERIFY(bar->isHidden());
    QCOMPARE(strip.text(), QStringLiteral("Found 3 user accounts"));
}

void BusyFeedbackTests::stripCountsWithAPercentage() {
    QWidget host;
    sak::BusyStrip strip(&host);
    strip.start(QStringLiteral("Reading"));
    auto* bar = strip.findChild<QProgressBar*>();
    QVERIFY(!bar->isTextVisible());
    strip.setProgress(4, 9);
    QCOMPARE(bar->maximum(), 9);
    QCOMPARE(bar->value(), 4);
    QVERIFY(bar->isTextVisible());
    strip.setProgress(0, 0);
    QCOMPARE(bar->maximum(), 0);
    QVERIFY(!bar->isTextVisible());
    // No Stop asked for, none shown.
    QVERIFY(strip.findChild<QPushButton*>()->isHidden());
}

void BusyFeedbackTests::stopSaysStoppingUntilTheOwnerEnds() {
    QWidget host;
    sak::BusyStrip strip(&host);
    QSignalSpy stop_requested(&strip, &sak::BusyStrip::stopRequested);
    strip.start(QStringLiteral("Reading"), QStringLiteral("Stop"));
    auto* stop = strip.findChild<QPushButton*>();
    stop->click();
    QCOMPARE(stop_requested.count(), 1);
    QVERIFY(!stop->isEnabled());
    QCOMPARE(strip.text(), QStringLiteral("Stopping..."));
    strip.setText(QStringLiteral("Reading: 40 items"));  // progress still arriving
    QCOMPARE(strip.text(), QStringLiteral("Stopping..."));
    strip.finish(QStringLiteral("Stopped."));
    QCOMPARE(strip.text(), QStringLiteral("Stopped."));
    QVERIFY(stop->isHidden());
}

void BusyFeedbackTests::failureStaysInView() {
    QWidget host;
    sak::BusyStrip strip(&host);
    strip.start(QStringLiteral("Reading"), QStringLiteral("Stop"));
    strip.fail(QStringLiteral("Could not open AppData (Access is denied.)"));
    QVERIFY(!strip.isBusy());
    QVERIFY(!strip.isHidden());
    QVERIFY(strip.findChild<QProgressBar*>()->isHidden());
    QVERIFY(strip.findChild<QPushButton*>()->isHidden());
    auto* label = strip.findChild<QLabel*>();
    QVERIFY(!label->styleSheet().isEmpty());  // the error style, not plain text
    strip.start(QStringLiteral("Reading again"));
    QVERIFY(label->styleSheet().isEmpty());
}

void BusyFeedbackTests::buttonBusyAndBack() {
    QPushButton button(QStringLiteral("Scan Users"));
    sak::setButtonBusy(&button, QStringLiteral("Scanning..."));
    QCOMPARE(button.text(), QStringLiteral("Scanning..."));
    QVERIFY(!button.isEnabled());
    sak::setButtonBusy(&button, QStringLiteral("Still scanning..."));
    sak::setButtonIdle(&button);
    QCOMPARE(button.text(), QStringLiteral("Scan Users"));
    QVERIFY(button.isEnabled());
}

void BusyFeedbackTests::busyDialogReturnsTheResult() {
    QWidget parent;
    auto release = std::make_shared<QSemaphore>(0);
    bool seen_busy = false;
    QTimer::singleShot(0, this, [&seen_busy, release] {
        // The busy dialog is up while the work is still held: nothing waits on the GUI thread.
        QTRY_VERIFY_WITH_TIMEOUT(openBusyDialog() != nullptr, kWaitMs);
        seen_busy = openBusyDialog()->labelText() == QStringLiteral("Checking the password...");
        release->release();
    });
    const std::optional<int> answer =
        sak::runWithBusyDialog<int>(&parent,
                                    QStringLiteral("Encrypted Backup"),
                                    QStringLiteral("Checking the password..."),
                                    heldWork(release));
    QVERIFY(seen_busy);
    QVERIFY(answer.has_value());
    QCOMPARE(*answer, kAnswer);
}

void BusyFeedbackTests::busyDialogCancelReturnsNothing() {
    QWidget parent;
    auto release = std::make_shared<QSemaphore>(0);
    QTimer::singleShot(0, this, [] {
        QTRY_VERIFY_WITH_TIMEOUT(openBusyDialog() != nullptr, kWaitMs);
        openBusyDialog()->cancel();
    });
    const std::optional<int> answer =
        sak::runWithBusyDialog<int>(&parent,
                                    QStringLiteral("Encrypted Backup"),
                                    QStringLiteral("Checking the password..."),
                                    heldWork(release));
    QVERIFY(!answer.has_value());
    release->release();  // the abandoned work ends on its own; cleanup() waits for it
}

void BusyFeedbackTests::quickWorkShowsNoDialog() {
    QWidget parent;
    bool dialog_seen = false;
    QTimer probe;
    connect(&probe, &QTimer::timeout, this, [&dialog_seen] {
        dialog_seen = dialog_seen || openBusyDialog() != nullptr;
    });
    probe.start(kPollMs);
    const std::optional<int> answer = sak::runWithBusyDialog<int>(
        &parent, QStringLiteral("Browse"), QStringLiteral("Listing..."), [] { return kAnswer; });
    QCOMPARE(answer.value_or(0), kAnswer);
    QVERIFY(!dialog_seen);
}

void BusyFeedbackTests::workThatCannotBeAbandonedHasNoCancel() {
    QWidget parent;
    auto release = std::make_shared<QSemaphore>(0);
    bool had_cancel = true;
    QTimer::singleShot(0, this, [&had_cancel, release] {
        QTRY_VERIFY_WITH_TIMEOUT(openBusyDialog() != nullptr, kWaitMs);
        had_cancel = openBusyDialog()->findChild<QPushButton*>() != nullptr;
        openBusyDialog()->reject();  // Escape: the export still runs to its end
        release->release();
    });
    const std::optional<int> answer = sak::runWithBusyDialog<int>(&parent,
                                                                  QStringLiteral("Export"),
                                                                  QStringLiteral("Exporting..."),
                                                                  heldWork(release),
                                                                  sak::BusyCancel::NotAllowed);
    QVERIFY(!had_cancel);
    QCOMPARE(answer.value_or(0), kAnswer);
}

QTEST_MAIN(BusyFeedbackTests)
#include "test_busy_feedback.moc"
