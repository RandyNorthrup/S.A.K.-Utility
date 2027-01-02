// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file thread_custody.cpp
/// @brief Keeps an overrunning thread and the state it uses alive until the thread finishes.

#include "sak/thread_custody.h"

#include "sak/logger.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

namespace sak {

namespace {

// Reaping runs after the thread emitted finished(), so this join only waits out the last few
// instructions of QThread's own epilogue. A thread still running past it stays in custody.
constexpr qint64 kFinishedThreadJoinMs = 1000;

struct RetainedThread {
    quint64 id{0};
    /// The retained thread, or nullptr for a retained pool task (retainFuture).
    QThread* thread{nullptr};
    /// What reports a retained pool task's end; nullptr for a thread.
    QFutureWatcher<void>* watcher{nullptr};
    std::shared_ptr<void> state;
    QString reason;
};

struct Custody {
    QMutex mutex;
    std::vector<RetainedThread> threads;
    quint64 next_id{1};
};

// Deliberately never destroyed: a static destructor would run at exit and destroy state that a
// still-running retained thread is using -- the exact teardown custody exists to prevent.
Custody& custody() {
    static auto* const kInstance = new Custody;
    return *kInstance;
}

std::optional<RetainedThread> takeRetained(quint64 id) {
    Custody& registry = custody();
    const QMutexLocker lock(&registry.mutex);
    const auto found = std::ranges::find(registry.threads, id, &RetainedThread::id);
    if (found == registry.threads.end()) {
        return std::nullopt;
    }
    RetainedThread taken = std::move(*found);
    registry.threads.erase(found);
    return taken;
}

void putBack(RetainedThread retained) {
    Custody& registry = custody();
    const QMutexLocker lock(&registry.mutex);
    registry.threads.push_back(std::move(retained));
}

quint64 registerRetained(RetainedThread retained) {
    Custody& registry = custody();
    const QMutexLocker lock(&registry.mutex);
    retained.id = registry.next_id++;
    const quint64 id = retained.id;
    registry.threads.push_back(std::move(retained));
    return id;
}

// Runs on the application thread, queued after the retained thread's finished().
void reap(quint64 id) {
    std::optional<RetainedThread> retained = takeRetained(id);
    if (!retained) {
        return;  // Already reaped: finished() and the post-connect isFinished() check both fired.
    }
    if (retained->watcher != nullptr) {
        // A pool task: finished means its callable has returned, so nothing uses the state now.
        retained->watcher->disconnect();
        retained->watcher->deleteLater();
        retained->state.reset();
        return;
    }
    if (!retained->thread->wait(QDeadlineTimer(kFinishedThreadJoinMs))) {
        logError("Retained thread signaled finished but did not exit; keeping it in custody: {}",
                 retained->reason.toStdString());
        putBack(std::move(*retained));
        return;
    }
    // Destroyed outside the registry lock: a destructor may hand something else to custody.
    retained->state.reset();
}

// A stop request is the owner's own code. If it throws, the thread is waited for all the same.
void askToStop(const std::function<void()>& request_stop) noexcept {
    try {
        if (request_stop) {
            request_stop();
        }
    } catch (const std::exception& e) {
        logError("A thread's stop request failed: {}", e.what());
    } catch (...) {
        logError("A thread's stop request failed for an unknown reason");
    }
}

// Qt aborts the process when a running QThread is destroyed. Custody lets go of a thread only once
// it has finished, so one still running here is one custody could not take (out of memory): it is
// left alone until the process ends.
void deleteUnlessRunning(QThread* thread) {
    if (!thread->isRunning()) {
        const std::unique_ptr<QThread> finished(thread);
    }
}

}  // namespace

void ThreadCustody::retain(QThread* thread, std::shared_ptr<void> state, const QString& reason) {
    Q_ASSERT(thread != nullptr && state);
    if (thread == nullptr || !state) {
        logError("Thread custody was handed no thread or no state for: {}", reason.toStdString());
        return;
    }
    logError(
        "Thread did not stop within its cooperative deadline; it and the state it uses are "
        "retained until it finishes: {}",
        reason.toStdString());
    const quint64 id = registerRetained(
        RetainedThread{.thread = thread, .state = std::move(state), .reason = reason});
    QCoreApplication* const application = QCoreApplication::instance();
    if (application == nullptr) {
        return;  // No event loop will ever reap it; process exit ends the thread.
    }
    QObject::connect(
        thread, &QThread::finished, application, [id]() { reap(id); }, Qt::QueuedConnection);
    // The thread may have finished between the caller's bounded wait and the connect above.
    if (thread->isFinished()) {
        QMetaObject::invokeMethod(application, [id]() { reap(id); }, Qt::QueuedConnection);
    }
}

bool ThreadCustody::release(std::unique_ptr<QThread> thread,
                            const std::function<void()>& request_stop,
                            int stop_wait_ms) noexcept {
    if (!thread || !thread->isRunning()) {
        return true;  // Destroyed here; nothing is running in it.
    }
    askToStop(request_stop);
    if (thread->wait(QDeadlineTimer(std::max(stop_wait_ms, 0)))) {
        return true;
    }
    // Report + contain (owner decision 2026-10-24) instead of terminate() or an unbounded wait.
    // The owner gave it up: nothing it emits from now on may reach that owner.
    QObject::disconnect(thread.get(), nullptr, nullptr, nullptr);
    // A QObject parent would otherwise delete it from underneath custody.
    thread->setParent(nullptr);
    // Custody destroys it on the application thread once it finishes.
    const QCoreApplication* const application = QCoreApplication::instance();
    if (application != nullptr && thread->thread() != application->thread()) {
        thread->moveToThread(application->thread());
    }
    QThread* const raw = thread.release();
    try {
        const QString reason = QStringLiteral("%1 still running %2 ms after its stop request")
                                   .arg(QString::fromLatin1(raw->metaObject()->className()))
                                   .arg(stop_wait_ms);
        retain(raw, std::shared_ptr<QThread>(raw, &deleteUnlessRunning), reason);
    } catch (const std::exception& e) {
        logError("Custody could not take a thread that is still running; it is left alone: {}",
                 e.what());
    } catch (...) {
        logError("Custody could not take a thread that is still running; it is left alone");
    }
    return false;
}

void ThreadCustody::joinOrFailInDestructor(QThread& thread, int stop_wait_ms) noexcept {
    if (thread.wait(QDeadlineTimer(std::max(stop_wait_ms, 0)))) {
        return;
    }
    logError(
        "{} still running {} ms after its stop request was destroyed directly instead of "
        "released into thread custody",
        thread.metaObject()->className(),
        stop_wait_ms);
    qFatal(
        "%s destroyed while its thread still runs; release it through ThreadCustody (or "
        "WorkerBase::release) so it is retained instead",
        thread.metaObject()->className());
}

void ThreadCustody::retainFuture(const QFuture<void>& future,
                                 std::shared_ptr<void> state,
                                 const QString& reason) {
    Q_ASSERT(state);
    if (!state) {
        logError("Thread custody was handed no state for a pool task: {}", reason.toStdString());
        return;
    }
    if (future.isFinished()) {
        return;  // Nothing runs that could use it; the caller's reference is the last one.
    }
    logError(
        "A background task was still running when its owner went away; the state it uses is "
        "retained until it finishes: {}",
        reason.toStdString());
    QCoreApplication* const application = QCoreApplication::instance();
    if (application == nullptr) {
        // No event loop will ever reap it; process exit ends the task.
        registerRetained(RetainedThread{.state = std::move(state), .reason = reason});
        return;
    }
    Q_ASSERT(QThread::currentThread() == application->thread());
    auto* const watcher = new QFutureWatcher<void>();
    const quint64 id = registerRetained(
        RetainedThread{.watcher = watcher, .state = std::move(state), .reason = reason});
    QObject::connect(
        watcher,
        &QFutureWatcherBase::finished,
        application,
        [id] { reap(id); },
        Qt::QueuedConnection);
    watcher->setFuture(future);
    // The task may have finished between the check above and setFuture().
    if (future.isFinished()) {
        QMetaObject::invokeMethod(application, [id] { reap(id); }, Qt::QueuedConnection);
    }
}

int ThreadCustody::retainedCount() {
    Custody& registry = custody();
    const QMutexLocker lock(&registry.mutex);
    return static_cast<int>(registry.threads.size());
}

QStringList ThreadCustody::retainedReasons() {
    Custody& registry = custody();
    const QMutexLocker lock(&registry.mutex);
    QStringList reasons;
    reasons.reserve(static_cast<qsizetype>(registry.threads.size()));
    for (const RetainedThread& retained : registry.threads) {
        reasons.append(retained.reason);
    }
    return reasons;
}

}  // namespace sak
