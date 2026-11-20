// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_hosted_job_thread.cpp
/// @brief runHostedJob: a job in its own thread's event loop, waited for within a bound. A job
///        that reports is read; one that overruns is asked to stop, then abandoned within its
///        grace, and a thread still busy then is retained in ThreadCustody -- never joined without
///        bound. The caller's own callbacks are never entered again once it stopped waiting.

#include "sak/hosted_job_thread.h"
#include "sak/thread_custody.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <limits>
#include <memory>

using namespace sak;

namespace {

constexpr int kSmallBudgetMs = 300;
constexpr int kSmallGraceMs = 200;
// How long a stuck job holds its thread when nothing lets it go: well past every bound under
// test, so an implementation that waited for it shows up as a slow return instead of a hang.
constexpr int kStuckSafetyMs = 30'000;
// Slack over a bound on a loaded test PC.
constexpr qint64 kSlackMs = 6000;
constexpr int kReapTimeoutMs = 10'000;
constexpr unsigned long kPollMs = 5;

struct JobState {
    int value{0};
    std::atomic<bool> may_return{false};
    std::atomic<bool> entered{false};
    std::atomic<bool> returned{false};
    std::atomic<int> caller_code_calls{0};
};

// Blocks the job's thread inside an event handler until the test lets it go (or the safety
// timeout passes): a job no event-loop quit can stop.
void blockUntilReleased(JobState* state) {
    state->entered.store(true);
    QElapsedTimer safety;
    safety.start();
    while (!state->may_return.load() && safety.elapsed() < kStuckSafetyMs) {
        QThread::msleep(kPollMs);
    }
    state->returned.store(true);
}

}  // namespace

class TestHostedJobThread : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aJobThatReportsHandsBackWhatItWrote();
    void aCancelledJobThatStopsReportsWithinItsGrace();
    void aJobPastItsBudgetIsStoppedByQuittingItsLoop();
    void aJobThatIgnoresStopIsAbandonedWithinItsBoundAndRetained();
    void callerCodeIsNeverEnteredAfterAnAbandonedWait();
    void aWaitWithNoBoundIsRefused();
    void budgetSaturatesInsteadOfOverflowing();
};

void TestHostedJobThread::aJobThatReportsHandsBackWhatItWrote() {
    auto state = std::make_shared<JobState>();
    QThread* job_thread = nullptr;
    const HostedJobEnd end = runHostedJob(
        [state, &job_thread](QObject* context, const HostedJobDone& done) {
            job_thread = QThread::currentThread();
            QTimer::singleShot(10, context, [state, done]() {
                state->value = 42;
                done();
            });
        },
        state,
        {.budget_ms = kReapTimeoutMs,
         .should_cancel = nullptr,
         .request_stop = nullptr,
         .what = QStringLiteral("reporting job"),
         .gate = nullptr});
    QCOMPARE(end, HostedJobEnd::Finished);
    QCOMPARE(state->value, 42);
    QVERIFY(job_thread != nullptr && job_thread != QThread::currentThread());
}

void TestHostedJobThread::aCancelledJobThatStopsReportsWithinItsGrace() {
    auto state = std::make_shared<JobState>();
    auto stop = std::make_shared<std::atomic<bool>>(false);
    QElapsedTimer clock;
    clock.start();
    const HostedJobEnd end = runHostedJob(
        [state, stop](QObject* context, const HostedJobDone& done) {
            auto* poll = new QTimer(context);
            QObject::connect(poll, &QTimer::timeout, context, [state, stop, done]() {
                if (stop->load()) {
                    state->value = -1;  // "cancelled"
                    done();
                }
            });
            poll->start(10);
        },
        state,
        {.should_cancel = [&clock]() { return clock.elapsed() > kSmallBudgetMs; },
         .request_stop = [stop]() { stop->store(true); },
         .stop_grace_ms = kReapTimeoutMs,
         .what = QStringLiteral("cancellable job"),
         .gate = nullptr});
    QCOMPARE(end, HostedJobEnd::Finished);
    QCOMPARE(state->value, -1);
    QVERIFY2(clock.elapsed() < kSmallBudgetMs + kSlackMs, "cancel was not honoured promptly");
}

// An event-driven job that ignores its stop request ends when its loop is quit: the wait returns
// within budget + grace, and nothing is left for custody.
void TestHostedJobThread::aJobPastItsBudgetIsStoppedByQuittingItsLoop() {
    auto state = std::make_shared<JobState>();
    auto destroyed = std::make_shared<std::atomic<bool>>(false);
    const int custody_before = ThreadCustody::retainedCount();
    QElapsedTimer clock;
    clock.start();
    const HostedJobEnd end = runHostedJob(
        [destroyed](QObject* context, const HostedJobDone&) {
            auto* object = new QObject(context);
            QObject::connect(object, &QObject::destroyed, [destroyed]() {
                destroyed->store(true);
            });
        },
        state,
        {.budget_ms = kSmallBudgetMs,
         .should_cancel = nullptr,
         .request_stop = nullptr,
         .stop_grace_ms = kSmallGraceMs,
         .what = QStringLiteral("silent job"),
         .gate = nullptr});
    QCOMPARE(end, HostedJobEnd::Abandoned);
    QVERIFY2(clock.elapsed() < kSmallBudgetMs + kSmallGraceMs + kSlackMs,
             "the caller waited past budget and grace");
    QVERIFY2(destroyed->load(), "quitting the job's loop did not delete its objects");
    QCOMPARE(ThreadCustody::retainedCount(), custody_before);
}

// The old stack-QThread shape: a job stuck inside an event handler held its caller in an
// unbounded join. Now the caller gets Abandoned within its bound, the thread and the job's state
// go to custody, and both live until the job really returns.
void TestHostedJobThread::aJobThatIgnoresStopIsAbandonedWithinItsBoundAndRetained() {
    auto state = std::make_shared<JobState>();
    const std::weak_ptr<JobState> watch = state;
    const int custody_before = ThreadCustody::retainedCount();
    QElapsedTimer clock;
    clock.start();
    const HostedJobEnd end = runHostedJob(
        [raw = state.get()](QObject* context, const HostedJobDone&) {
            QTimer::singleShot(0, context, [raw]() { blockUntilReleased(raw); });
        },
        state,
        {.budget_ms = kSmallBudgetMs,
         .should_cancel = nullptr,
         .request_stop = nullptr,
         .stop_grace_ms = kSmallGraceMs,
         .what = QStringLiteral("stuck job"),
         .gate = nullptr});
    const qint64 waited = clock.elapsed();
    QCOMPARE(end, HostedJobEnd::Abandoned);
    QVERIFY2(waited < kSmallBudgetMs + kSmallGraceMs + kHostedJobJoinMs + kSlackMs,
             qPrintable(QStringLiteral("the caller waited %1 ms for a stuck job").arg(waited)));
    QVERIFY(state->entered.load());
    QVERIFY2(!state->returned.load(), "the job returned before the caller gave up on it");
    QCOMPARE(ThreadCustody::retainedCount(), custody_before + 1);
    QVERIFY(ThreadCustody::retainedReasons().constLast().startsWith(
        QStringLiteral("stuck job did not finish")));

    JobState* const raw = state.get();
    state.reset();
    QVERIFY2(!watch.expired(), "custody let the job's state go while the job still ran");
    raw->may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(ThreadCustody::retainedCount(), custody_before, kReapTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(watch.expired(), kReapTimeoutMs);
}

// A caller's callbacks may point at its stack. Once an abandoned wait returned, the job must
// never call them again.
void TestHostedJobThread::callerCodeIsNeverEnteredAfterAnAbandonedWait() {
    auto state = std::make_shared<JobState>();
    auto gate = std::make_shared<HostedJobGate>();
    const HostedJobEnd end = runHostedJob(
        [raw = state.get(), gate](QObject* context, const HostedJobDone&) {
            // Calls caller code every few ms, then gets stuck in a handler; once let go, it calls
            // caller code again before its loop can see the quit.
            auto* tick = new QTimer(context);
            QObject::connect(tick, &QTimer::timeout, context, [raw, gate]() {
                gate->run([raw]() { raw->caller_code_calls.fetch_add(1); });
            });
            tick->start(5);
            QTimer::singleShot(50, context, [raw, gate]() {
                blockUntilReleased(raw);
                gate->run([raw]() { raw->caller_code_calls.fetch_add(1); });
            });
        },
        state,
        {.budget_ms = kSmallBudgetMs,
         .should_cancel = nullptr,
         .request_stop = nullptr,
         .stop_grace_ms = kSmallGraceMs,
         .what = QStringLiteral("gated job"),
         .gate = gate});
    QCOMPARE(end, HostedJobEnd::Abandoned);
    const int calls_at_return = state->caller_code_calls.load();
    QVERIFY(calls_at_return > 0);
    state->may_return.store(true);
    QTRY_VERIFY_WITH_TIMEOUT(state->returned.load(), kReapTimeoutMs);
    QTest::qWait(100);
    QCOMPARE(state->caller_code_calls.load(), calls_at_return);
}

void TestHostedJobThread::aWaitWithNoBoundIsRefused() {
    auto state = std::make_shared<JobState>();
    bool started = false;
    const HostedJobEnd end = runHostedJob(
        [&started](QObject*, const HostedJobDone& done) {
            started = true;
            done();
        },
        state,
        {.should_cancel = nullptr,
         .request_stop = nullptr,
         .what = QStringLiteral("unbounded job"),
         .gate = nullptr});
    QCOMPARE(end, HostedJobEnd::Abandoned);
    QVERIFY2(!started, "a job with no bound was started");
}

void TestHostedJobThread::budgetSaturatesInsteadOfOverflowing() {
    QCOMPARE(hostedJobBudget(1000, 500), 1500);
    QCOMPARE(hostedJobBudget(std::numeric_limits<int>::max() - 10, 500),
             std::numeric_limits<int>::max());
}

QTEST_GUILESS_MAIN(TestHostedJobThread)
#include "test_hosted_job_thread.moc"
