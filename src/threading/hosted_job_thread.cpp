// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file hosted_job_thread.cpp
/// @brief Runs a job in its own thread's event loop and waits for it within a bound.

#include "sak/hosted_job_thread.h"

#include "sak/logger.h"
#include "sak/thread_custody.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QObject>
#include <QSemaphore>
#include <QThread>

#include <atomic>
#include <utility>

namespace sak {

namespace detail {

struct HostedJobSignal {
    QSemaphore semaphore;
    std::atomic<bool> done{false};
};

}  // namespace detail

namespace {

/// What custody keeps alive for an abandoned job: its thread, the caller's state and the signal
/// the job will still call.
struct AbandonedHostedJob {
    std::unique_ptr<QThread> thread;
    std::shared_ptr<void> state;
    std::shared_ptr<detail::HostedJobSignal> signal;
};

// Joins a job's thread within @p join_ms, or hands it to custody with everything it uses.
// Returns true when the thread was joined (and destroyed).
bool joinOrRetain(std::unique_ptr<QThread> thread,
                  std::shared_ptr<void> state,
                  std::shared_ptr<detail::HostedJobSignal> signal,
                  int join_ms,
                  const QString& reason) {
    thread->quit();
    if (!thread->isRunning() || thread->wait(QDeadlineTimer(join_ms))) {
        return true;
    }
    // Custody destroys it on the application thread once it finishes; this caller's thread may
    // be a pool thread that is long gone by then.
    const QCoreApplication* const application = QCoreApplication::instance();
    if (application != nullptr && thread->thread() != application->thread()) {
        thread->moveToThread(application->thread());
    }
    QThread* const raw = thread.get();
    auto abandoned = std::make_shared<AbandonedHostedJob>(AbandonedHostedJob{
        .thread = std::move(thread),
        .state = std::move(state),
        .signal = std::move(signal),
    });
    ThreadCustody::retain(raw, std::move(abandoned), reason);
    return false;
}

}  // namespace

void HostedJobGate::close() {
    const std::scoped_lock lock(m_mutex);
    m_closed = true;
}

HostedJobDone::HostedJobDone(std::shared_ptr<detail::HostedJobSignal> signal, QThread* thread)
    : m_signal(std::move(signal)), m_thread(thread) {}

void HostedJobDone::operator()() const {
    if (m_signal->done.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    // Quit first, so the caller that wakes on the release below finds the loop already ending.
    m_thread->quit();
    m_signal->semaphore.release();
}

namespace {

// Whether the caller should ask the job to stop now: its budget ran out, or it was cancelled.
bool stopIsDue(const QDeadlineTimer& budget, const HostedJobBounds& bounds) {
    return budget.hasExpired() || (bounds.should_cancel && bounds.should_cancel());
}

// Waits for the job behind @p signal to call done, within @p bounds. Returns false once the job
// was asked to stop and did not call done within its grace; @p overrun then says why.
bool waitForHostedJob(detail::HostedJobSignal& signal,
                      const HostedJobBounds& bounds,
                      QString* overrun) {
    const QDeadlineTimer budget = bounds.budget_ms > 0 ? QDeadlineTimer(bounds.budget_ms)
                                                       : QDeadlineTimer(QDeadlineTimer::Forever);
    QDeadlineTimer grace(QDeadlineTimer::Forever);
    bool stop_requested = false;
    while (!signal.semaphore.tryAcquire(1, kHostedJobPollSliceMs)) {
        if (!stop_requested && stopIsDue(budget, bounds)) {
            stop_requested = true;
            grace = QDeadlineTimer(bounds.stop_grace_ms);
            if (bounds.request_stop) {
                bounds.request_stop();
            }
        }
        if (stop_requested && grace.hasExpired()) {
            *overrun =
                QStringLiteral("%1 did not finish %2 ms after it was asked to stop%3")
                    .arg(bounds.what)
                    .arg(bounds.stop_grace_ms)
                    .arg(budget.hasExpired()
                             ? QStringLiteral(" (its %1 ms budget ran out)").arg(bounds.budget_ms)
                             : QString());
            return false;
        }
    }
    return true;
}

}  // namespace

HostedJobEnd runHostedJob(const HostedJobStart& start,
                          std::shared_ptr<void> state,
                          const HostedJobBounds& bounds) {
    // A wait with neither a budget nor a cancel check is the unbounded join this replaces.
    if (bounds.budget_ms <= 0 && !bounds.should_cancel) {
        logError("Refused to start {}: it has neither a time budget nor a way to cancel it",
                 bounds.what.toStdString());
        return HostedJobEnd::Abandoned;
    }

    auto signal = std::make_shared<detail::HostedJobSignal>();
    auto thread = std::make_unique<QThread>();
    auto* const context = new QObject;
    context->moveToThread(thread.get());
    QObject::connect(thread.get(), &QThread::finished, context, &QObject::deleteLater);
    const HostedJobDone done(signal, thread.get());
    QObject::connect(thread.get(), &QThread::started, context, [start, context, done] {
        start(context, done);
    });
    thread->start();

    QString overrun;
    if (!waitForHostedJob(*signal, bounds, &overrun)) {
        if (bounds.gate) {
            bounds.gate->close();
        }
        joinOrRetain(
            std::move(thread), std::move(state), std::move(signal), kHostedJobJoinMs, overrun);
        return HostedJobEnd::Abandoned;
    }
    joinOrRetain(std::move(thread),
                 std::move(state),
                 std::move(signal),
                 kHostedJobJoinMs,
                 QStringLiteral("%1 said it was done but its thread did not exit within %2 ms")
                     .arg(bounds.what)
                     .arg(kHostedJobJoinMs));
    return HostedJobEnd::Finished;
}

}  // namespace sak
