// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>

class QObject;
class QThread;

/// @file hosted_job_thread.h
/// @brief A job that runs in the event loop of a thread made for it while its caller waits, within
///        a bound, for the job to say it is done.
namespace sak {

/// How long a job's thread has to exit after the job said it is done before it is retained in
/// sak::ThreadCustody instead of joined. Only the event that called done and the thread's own
/// epilogue are left at that point.
inline constexpr int kHostedJobJoinMs = 5000;

/// How long a job has to finish once it was asked to stop, unless the caller names another grace.
inline constexpr int kHostedJobStopGraceMs = 5000;

/// How often the waiting caller looks at its cancel check.
inline constexpr int kHostedJobPollSliceMs = 50;

/// A job's own deadline plus a grace, as a budget that saturates instead of overflowing.
[[nodiscard]] constexpr int hostedJobBudget(int own_ms, int grace_ms) noexcept {
    constexpr int kMaxBudgetMs = std::numeric_limits<int>::max();
    return own_ms > kMaxBudgetMs - grace_ms ? kMaxBudgetMs : own_ms + grace_ms;
}

namespace detail {
/// What the waiting caller and the job share (hosted_job_thread.cpp).
struct HostedJobSignal;
}  // namespace detail

/// Tells the caller waiting in runHostedJob() that the job is over. Call it on the job's thread
/// once the job has written everything the caller reads; calls after the first do nothing.
class HostedJobDone {
public:
    HostedJobDone(std::shared_ptr<detail::HostedJobSignal> signal, QThread* thread);

    void operator()() const;

private:
    std::shared_ptr<detail::HostedJobSignal> m_signal;
    QThread* m_thread{nullptr};
};

/// Keeps the caller's own code -- callbacks it handed a hosted job, which may refer to the caller's
/// stack -- from running after the caller stopped waiting. The job calls such code only through
/// run(). Before runHostedJob() returns Abandoned it closes the gate: a call already inside is
/// waited for, and every later one is refused. That one wait is for the caller's own callback,
/// which only the caller can bound; everything else about an abandoned job is bounded.
class HostedJobGate final {
public:
    /// Runs @p call and returns true, or returns false without running it once the gate is
    /// closed.
    template <typename Call>
    bool run(Call&& call) {
        const std::scoped_lock lock(m_mutex);
        if (m_closed) {
            return false;
        }
        std::forward<Call>(call)();
        return true;
    }

    /// Waits for a call inside run() to come out, then refuses every later one.
    void close();

private:
    std::mutex m_mutex;
    bool m_closed{false};
};

/// How long the caller of runHostedJob() waits, and how it asks the job to stop.
struct HostedJobBounds {
    /// How long the job may run before the caller asks it to stop; 0 when the job has no limit of
    /// its own and only should_cancel ends it early. One of the two must be given.
    int budget_ms{0};
    /// Polled while waiting. Turning true asks the job to stop.
    std::function<bool()> should_cancel;
    /// Asks the job to stop. Called on the caller's thread, at most once, when should_cancel turns
    /// true or the budget runs out, so it must be safe to call from there (an atomic flag the job
    /// polls, or a call the job's object documents as thread-safe).
    std::function<void()> request_stop;
    /// How long the job has to call done once it was asked to stop before the caller gives up on
    /// it.
    int stop_grace_ms{kHostedJobStopGraceMs};
    /// Names the job in an overrun report: "LAN upload to 10.0.0.2:5201".
    QString what;
    /// The gate the job calls the caller's own code through, when it calls any (see
    /// HostedJobGate). Closed before an abandoned wait returns.
    std::shared_ptr<HostedJobGate> gate;
};

/// How a hosted job ended for its caller.
enum class HostedJobEnd : std::uint8_t {
    /// The job called done. What it wrote is complete and the caller may read it.
    Finished,
    /// The job was asked to stop because the caller cancelled it or it ran out of budget, and it
    /// did not call done within its stop grace. Its event loop was quit, which ends an
    /// event-driven job and deletes its objects; a thread still busy after kHostedJobJoinMs is in
    /// sak::ThreadCustody with the job's state. Either way the caller must not read that state.
    Abandoned,
};

/// The job's start: runs on the job's thread, with @p context living there (parent the job's
/// objects to it; it is deleted when the thread ends) and the callback that ends the wait.
using HostedJobStart = std::function<void(QObject* context, const HostedJobDone& done)>;

/// Runs a job in the event loop of a thread made for it and waits, within @p bounds, for the job
/// to call its HostedJobDone.
///
/// This replaces a stack-local QThread joined without bound: ~QThread on a running thread aborts
/// the process, so such a caller had to wait however long the job took, and nothing could cancel
/// that wait. Here the thread lives on the heap. A job that overruns its budget is asked to stop;
/// one that then overruns its stop grace is reported and handed, with @p state, to
/// sak::ThreadCustody, which keeps both alive until the thread finishes (owner decision
/// 2026-10-24, "report + contain") -- never terminated, never waited on without bound.
///
/// Everything the job writes for its caller must live in @p state (shared with @p start's
/// captures), never on the caller's stack: an abandoned job keeps running after this returns.
[[nodiscard]] HostedJobEnd runHostedJob(const HostedJobStart& start,
                                        std::shared_ptr<void> state,
                                        const HostedJobBounds& bounds);

}  // namespace sak
