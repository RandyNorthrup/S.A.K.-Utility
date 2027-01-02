// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/app_installation_worker.h"

#include "sak/app_scanner.h"
#include "sak/chocolatey_manager.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/migration_report.h"
#include "sak/nuget_version_range.h"
#include "sak/package_matcher.h"

#include <QMetaObject>
#include <QRegularExpression>
#include <QSet>
#include <QtConcurrent>
#include <QtGlobal>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace sak {

namespace {
constexpr size_t kSelectedJobReserveDivisor = 2;
}

namespace {

// SemVer-aware "installed satisfies requested". QVersionNumber ignores the
// prerelease tag, so it would treat an installed "1.0.0-beta" as >= a requested
// stable "1.0.0" and WRONGLY skip the install. NuGetVersion honors prerelease
// precedence (1.0.0-beta < 1.0.0), so a prerelease never satisfies a stable
// request. An unparseable installed version is not treated as newer (fail-open
// would mean silently skipping a needed install).
bool isVersionNewer(const QString& version, const NuGetVersion& requested) {
    const auto installed = NuGetVersion::parse(version);
    return installed.has_value() && installed->compare(requested) >= 0;
}

ChocolateyManager::InstallConfig makeInstallConfig(const MigrationJob& job) {
    ChocolateyManager::InstallConfig config;
    config.package_name = job.packageId;
    config.version = job.version;
    config.version_locked = !job.version.isEmpty();
    config.auto_confirm = true;
    config.force = true;
    config.allow_unofficial = false;
    return config;
}

// Stable name+version identity for a scanned app, used to compare the system
// state before and after an install (R5-P7-47). The unit separator cannot occur
// in a display name or version, so the join is unambiguous.
QString appSignature(const AppScanner::AppInfo& app) {
    return app.name + QChar(u'\x1f') + app.version;
}

// Signatures of installed apps that ALREADY match the target, captured BEFORE
// the install so the post-install system check can tell a NEW install from a
// pre-existing one (R5-P7-47). Registry keys on the app name; AppX also matches
// the package id, mirroring verifyNewSystemInstall below.
//
// @p reliable is set true only when BOTH sources enumerated completely. A
// partial pre-install snapshot can be MISSING a pre-existing matching app,
// which the post-install check would then misread as a NEW install and falsely
// certify -- so the caller must decline the system-state fallback when this is
// false (R5-G22-12). scanRegistry/scanAppX seed their scanOk out-param to true
// and clear it on any hive/AppX enumeration failure.
QSet<QString> snapshotMatchingApps(const MigrationJob& job, bool& reliable) {
    QSet<QString> present;
    const AppScanner scanner;
    bool registry_ok = true;
    for (const auto& app : scanner.scanRegistry(&registry_ok)) {
        if (AppInstallationWorker::nameIndicatesApp(app.name, job.appName)) {
            present.insert(appSignature(app));
        }
    }
    bool appx_ok = true;
    for (const auto& app : AppScanner::scanAppX(&appx_ok)) {
        if (AppInstallationWorker::nameIndicatesApp(app.name, job.appName) ||
            AppInstallationWorker::nameIndicatesApp(app.name, job.packageId)) {
            present.insert(appSignature(app));
        }
    }
    reliable = registry_ok && appx_ok;
    return present;
}

// True iff a SINGLE line of choco output names @p packageId AND reports that
// package installed successfully. Choco prints "The install of <id> was
// successful." per package, so a dependency's success line cannot certify the
// target and the id merely appearing somewhere in the transcript is not enough
// (R5-P7-47).
bool outputConfirmsInstall(const QString& output, const QString& packageId) {
    const auto lines = output.split(QChar(u'\n'), Qt::SkipEmptyParts);
    return std::any_of(lines.cbegin(), lines.cend(), [&](const QString& line) {
        return line.contains(packageId, Qt::CaseInsensitive) &&
               line.contains(QStringLiteral("was successful"), Qt::CaseInsensitive);
    });
}

// Choco's completion line "Chocolatey installed 0/Y packages." is a definitive
// failure: the system-state fallback must NOT override it (R5-P7-47).
bool chocoReportedZeroInstalled(const QString& output) {
    static const QRegularExpression kZeroPattern(
        QStringLiteral("Chocolatey installed 0/\\d+ packages"));
    return kZeroPattern.match(output).hasMatch();
}

// Registry match that is NOT in the pre-install snapshot -- a new name or a
// changed version -- so a pre-existing install cannot certify the job.
bool newInstallInRegistry(const MigrationJob& job, const QSet<QString>& preInstallApps) {
    const AppScanner scanner;
    const auto apps = scanner.scanRegistry();
    const auto new_app = std::find_if(apps.cbegin(), apps.cend(), [&](const auto& app) {
        return AppInstallationWorker::nameIndicatesApp(app.name, job.appName) &&
               !preInstallApps.contains(appSignature(app));
    });
    if (new_app == apps.cend()) {
        return false;
    }
    sak::logInfo("[AppInstallationWorker] Verified new install via registry: {}",
                 new_app->name.toStdString());
    return true;
}

// AppX/MSIX match that is NOT in the pre-install snapshot (R5-P7-47).
bool newInstallInAppX(const MigrationJob& job, const QSet<QString>& preInstallApps) {
    for (const auto& app : AppScanner::scanAppX()) {
        const bool name_match = AppInstallationWorker::nameIndicatesApp(app.name, job.appName) ||
                                AppInstallationWorker::nameIndicatesApp(app.name, job.packageId);
        if (name_match && !preInstallApps.contains(appSignature(app))) {
            sak::logInfo("[AppInstallationWorker] Verified new install via AppX: {}",
                         app.name.toStdString());
            return true;
        }
    }
    return false;
}

// Independent system check that certifies ONLY a NEW install: a registry or
// AppX app that matches the target AND was absent (by name+version) at install
// start (R5-P7-47).
bool verifyNewSystemInstall(const MigrationJob& job, const QSet<QString>& preInstallApps) {
    if (newInstallInRegistry(job, preInstallApps)) {
        return true;
    }
    if (newInstallInAppX(job, preInstallApps)) {
        return true;
    }
    sak::logWarning("[AppInstallationWorker] Could not verify a NEW install of {} ({})",
                    job.appName.toStdString(),
                    job.packageId.toStdString());
    return false;
}

}  // namespace

AppInstallationWorker::AppInstallationWorker(std::shared_ptr<ChocolateyManager> chocoManager,
                                             QObject* parent)
    : QObject(parent), m_chocoManager(std::move(chocoManager)) {
    // Register custom types for cross-thread signal delivery
    qRegisterMetaType<sak::MigrationJob>("sak::MigrationJob");
    qRegisterMetaType<sak::MigrationStatus>("sak::MigrationStatus");
    qRegisterMetaType<sak::AppInstallationWorker::Stats>("sak::AppInstallationWorker::Stats");

    // Fail closed on a null manager: skip the signal wiring here and refuse to
    // start migrations later (startMigration guards), so a null shared_ptr can
    // never be dereferenced at install time.
    if (!m_chocoManager) {
        sak::logError("[AppInstallationWorker] constructed with a null ChocolateyManager");
        return;
    }

    // Connect to Chocolatey manager signals
    connect(m_chocoManager.get(),
            &ChocolateyManager::installStarted,
            this,
            &AppInstallationWorker::onInstallStarted);
    connect(m_chocoManager.get(),
            &ChocolateyManager::installSuccess,
            this,
            &AppInstallationWorker::onInstallSuccess);
    connect(m_chocoManager.get(),
            &ChocolateyManager::installFailed,
            this,
            &AppInstallationWorker::onInstallFailed);
    connect(m_chocoManager.get(),
            &ChocolateyManager::installRetrying,
            this,
            &AppInstallationWorker::onInstallRetrying);
}

AppInstallationWorker::~AppInstallationWorker() {
    // Ensure background thread is stopped before destruction
    cancel();
    if (m_processFuture.isRunning()) {
        // SAK-ALLOW-BLOCKING: cancel() above is cooperative and the pool task dereferences
        // this worker's members, which die when this body returns. Abandoning the wait would
        // leave the task writing into freed state.
        m_processFuture.waitForFinished();
    }
}

int AppInstallationWorker::boundConcurrency(int requested) {
    return qBound(0, requested, kMaxInstallConcurrency);
}

bool AppInstallationWorker::systemStateCheckEligible(bool preInstallSnapshotReliable,
                                                     bool chocoReportedZero) {
    // Fail closed: the snapshot-based system-state check may certify an install
    // ONLY when the pre-install snapshot was complete AND choco did not report a
    // definitive zero-installed. An unreliable snapshot could omit a pre-existing
    // matching app (misread post-install as NEW); a "0 installed" line is
    // authoritative failure the fallback must never override (R5-G22-12).
    return preInstallSnapshotReliable && !chocoReportedZero;
}

int AppInstallationWorker::startMigration(std::shared_ptr<MigrationReport> report,
                                          int maxConcurrent) {
    if (!report) {
        sak::logError("[AppInstallationWorker] startMigration: report must not be null");
        return 0;
    }
    if (!m_chocoManager) {
        sak::logError("[AppInstallationWorker] startMigration: ChocolateyManager is null");
        return 0;
    }

    int totalJobs;
    QVector<QPair<int, QString>> skipped;
    {
        const QMutexLocker locker(&m_mutex);

        if (m_running) {
            sak::logWarning("[AppInstallationWorker] Installation already running");
            return 0;
        }

        m_report = report;
        m_maxConcurrent = boundConcurrency(maxConcurrent);
        m_running = true;
        m_paused = false;
        m_cancelled = false;
        m_activeJobs = 0;

        skipped = buildJobQueue();
        totalJobs = static_cast<int>(m_jobs.size());

        // Launch background processing (will wait for mutex release)
        m_processFuture = QtConcurrent::run([this] { processQueue(); });
    }
    // Mutex released - safe to emit (handlers may call getStats())
    for (const auto& item : skipped) {
        Q_EMIT jobProgress(item.first, QStringLiteral("Skipped: ") + item.second);
    }
    Q_EMIT migrationStarted(totalJobs);

    return totalJobs;
}

QVector<QPair<int, QString>> AppInstallationWorker::buildJobQueue() {
    QVector<QPair<int, QString>> skipped;
    m_jobs.clear();
    m_jobQueue.clear();

    const auto& entries = m_report->getEntries();
    const size_t entry_count = entries.size();
    m_jobs.reserve(static_cast<qsizetype>(entry_count / kSelectedJobReserveDivisor));

    for (size_t i = 0; i < entry_count; ++i) {
        const auto& entry = entries[i];
        if (!entry.selected) {
            continue;
        }
        const QString reason = migrationSkipReason(entry);
        if (!reason.isEmpty()) {
            // Record the skip explicitly instead of silently dropping a selected
            // entry, so the user can see it was not migrated and why.
            m_report->getEntry(static_cast<int>(i)).status = "skipped";
            m_report->getEntry(static_cast<int>(i)).error_message = reason;
            skipped.append({static_cast<int>(i), reason});
            continue;
        }
        m_jobs.append(makeJob(static_cast<int>(i), entry));
        m_jobQueue.enqueue(static_cast<int>(m_jobs.size() - 1));
    }
    // These selected-but-rejected entries never become jobs; remember how many so
    // getStats() can account for them in the final totals.
    m_queueRejectedSkips = static_cast<int>(skipped.size());
    return skipped;
}

QString AppInstallationWorker::migrationSkipReason(const MigrationReport::MigrationEntry& entry) {
    if (entry.choco_package.isEmpty()) {
        return QStringLiteral("No matched Chocolatey package");
    }
    if (!entry.available) {
        return QStringLiteral("Package not available in the configured feed");
    }
    if (entry.version_lock && entry.locked_version.isEmpty()) {
        // Fail closed: a lock with no version would silently install latest.
        return QStringLiteral("Version lock requested but no locked version specified");
    }
    return {};
}

MigrationJob AppInstallationWorker::makeJob(int entryIndex,
                                            const MigrationReport::MigrationEntry& entry) {
    MigrationJob job;
    job.entryIndex = entryIndex;
    job.appName = entry.app_name;
    job.packageId = entry.choco_package;
    // Skip-reason has already rejected a lock with an empty version, so a locked
    // job here always carries a concrete version; unlocked installs use latest.
    job.version = entry.version_lock ? entry.locked_version : QString();
    job.status = MigrationStatus::Queued;
    return job;
}

void AppInstallationWorker::pause() {
    const QMutexLocker locker(&m_mutex);

    if (!m_running || m_paused) {
        return;
    }

    m_paused = true;
    Q_EMIT migrationPaused();
}

void AppInstallationWorker::resume() {
    const QMutexLocker locker(&m_mutex);

    if (!m_running || !m_paused) {
        return;
    }

    m_paused = false;

    // Wake up worker thread
    m_waitCondition.wakeAll();
    Q_EMIT migrationResumed();
}

void AppInstallationWorker::cancel() {
    QVector<MigrationJob> cancelled_jobs;
    {
        const QMutexLocker locker(&m_mutex);

        if (!m_running) {
            return;
        }

        m_cancelled = true;
        m_paused = false;

        while (!m_jobQueue.isEmpty()) {
            const int jobIndex = m_jobQueue.dequeue();
            m_jobs[jobIndex].status = MigrationStatus::Cancelled;

            if (m_report) {
                m_report->getEntry(m_jobs[jobIndex].entryIndex).status = "cancelled";
            }
            cancelled_jobs.append(m_jobs[jobIndex]);
        }

        m_waitCondition.wakeAll();
    }
    // Emit outside the lock - handlers may call getStats()
    for (const auto& job : cancelled_jobs) {
        Q_EMIT jobStatusChanged(job.entryIndex, job);
    }
    Q_EMIT migrationCancelled();
}

bool AppInstallationWorker::isRunning() const {
    const QMutexLocker locker(&m_mutex);
    return m_running;
}

bool AppInstallationWorker::isPaused() const {
    const QMutexLocker locker(&m_mutex);
    return m_paused;
}

AppInstallationWorker::Stats AppInstallationWorker::getStats() const {
    const QMutexLocker locker(&m_mutex);

    Stats stats;
    stats.total = static_cast<int>(m_jobs.size());

    for (const auto& job : m_jobs) {
        switch (job.status) {
        case MigrationStatus::Pending:
            stats.pending++;
            break;
        case MigrationStatus::Queued:
            stats.queued++;
            break;
        case MigrationStatus::Installing:
            stats.installing++;
            break;
        case MigrationStatus::Success:
            stats.success++;
            break;
        case MigrationStatus::Failed:
            stats.failed++;
            break;
        case MigrationStatus::Skipped:
            stats.skipped++;
            break;
        case MigrationStatus::Cancelled:
            stats.cancelled++;
            break;
        }
    }

    // Selected entries rejected at queue construction never became jobs; fold them
    // into the totals so a completed migration accounts for ALL requested selected
    // work, not just the installable subset that reached the queue.
    stats.total += m_queueRejectedSkips;
    stats.skipped += m_queueRejectedSkips;

    return stats;
}

QVector<MigrationJob> AppInstallationWorker::getJobs() const {
    const QMutexLocker locker(&m_mutex);
    return m_jobs;
}

void AppInstallationWorker::processQueue() {
    while (true) {
        const auto action = checkQueueState();
        if (action == QueueAction::Finish) {
            return;
        }
        if (action == QueueAction::Wait) {
            continue;
        }

        int jobIndex;
        {
            const QMutexLocker locker(&m_mutex);
            // checkQueueState() confirmed the queue was non-empty, but it RELEASED
            // the mutex before returning Proceed, so the queue can be drained in
            // between: cancel() empties m_jobQueue under this same mutex. The
            // emptiness check and the dequeue must therefore both happen under
            // THIS lock.
            //
            // Without this re-check, dequeue() reaches QList::takeFirst() on an
            // empty list. That asserts in a Debug build and is UNDEFINED BEHAVIOR
            // in Release, where the assert compiles away and the read runs off the
            // front of the list. Found by the Debug/ASan suite as an intermittent
            // abort in test_app_installation_worker (about 1 run in 4).
            if (m_jobQueue.isEmpty()) {
                continue;
            }
            jobIndex = m_jobQueue.dequeue();
            m_activeJobs++;
        }

        MigrationJob job;
        bool cancelled_in_flight = false;
        {
            const QMutexLocker locker(&m_mutex);
            if (jobIndex < 0 || jobIndex >= m_jobs.size()) {
                m_activeJobs--;
                continue;
            }
            // A cancel() can land AFTER this job left the queue (dequeued just above)
            // but BEFORE the privileged install starts. cancel() only marks jobs still
            // IN the queue, so this one would otherwise install on a canceled run.
            // Fail closed: mark it canceled and release the slot without installing.
            if (m_cancelled) {
                m_activeJobs--;
                m_jobs[jobIndex].status = MigrationStatus::Cancelled;
                if (m_report) {
                    m_report->getEntry(m_jobs[jobIndex].entryIndex).status = "cancelled";
                }
                job = m_jobs[jobIndex];
                cancelled_in_flight = true;
            } else {
                job = m_jobs[jobIndex];
            }
        }
        if (cancelled_in_flight) {
            // Emit outside the lock - handlers may call getStats().
            Q_EMIT jobStatusChanged(job.entryIndex, job);
            continue;
        }

        const bool success = installPackage(jobIndex, job);
        handleJobResult(jobIndex, job, success);
    }
}

void AppInstallationWorker::handleJobResult(int jobIndex, MigrationJob& job, bool success) {
    QMutexLocker locker(&m_mutex);
    m_activeJobs--;
    if (success || !shouldRetry(job)) {
        return;
    }
    const int delay_ms = getRetryDelay(job.retryCount);
    locker.unlock();
    QThread::msleep(delay_ms);

    const QMutexLocker retry_locker(&m_mutex);
    // A cancel() may have landed during the backoff sleep and already drained the
    // queue; do not resurrect a job onto a canceled run.
    if (m_cancelled) {
        return;
    }
    job.retryCount++;
    if (jobIndex >= 0 && jobIndex < m_jobs.size()) {
        m_jobs[jobIndex] = job;
    }
    m_jobQueue.enqueue(jobIndex);
}

AppInstallationWorker::QueueAction AppInstallationWorker::checkQueueState() {
    QMutexLocker locker(&m_mutex);

    if (m_cancelled || (!m_running && m_activeJobs == 0)) {
        m_running = false;
        locker.unlock();
        Q_EMIT migrationCompleted(getStats());
        return QueueAction::Finish;
    }

    if (m_paused) {
        m_waitCondition.wait(&m_mutex);
        return QueueAction::Wait;
    }

    // Finish when there is no active job AND either the queue is drained or no
    // job can EVER launch (maxConcurrent==0 dry-run) -- otherwise the loop below
    // would busy-poll forever waiting for a slot that never opens.
    if (m_activeJobs == 0 && (m_jobQueue.isEmpty() || m_maxConcurrent <= 0)) {
        m_running = false;
        locker.unlock();
        Q_EMIT migrationCompleted(getStats());
        return QueueAction::Finish;
    }

    if (m_activeJobs >= m_maxConcurrent || m_jobQueue.isEmpty()) {
        locker.unlock();
        QThread::msleep(sak::kTimerPollingFastMs);
        return QueueAction::Wait;
    }

    return QueueAction::Proceed;
}

bool AppInstallationWorker::installPackage(int jobIndex, MigrationJob& job) {
    // Check if a newer or equal version is already installed
    QString installed_version;
    if (isNewerVersionInstalled(job, installed_version)) {
        job.status = MigrationStatus::Skipped;
        job.startTime = QDateTime::currentDateTime();
        job.endTime = job.startTime;
        const QString message = QString("Skipped %1 - newer version %2 already installed")
                                    .arg(job.appName, installed_version);
        job.errorMessage = message;
        storeJobSnapshot(jobIndex, job);
        Q_EMIT jobProgress(job.entryIndex, message);
        Q_EMIT jobStatusChanged(job.entryIndex, job);
        sak::logInfo("[AppInstallationWorker] {}", message.toStdString());
        return true;
    }

    // Update status to installing
    job.status = MigrationStatus::Installing;
    job.startTime = QDateTime::currentDateTime();
    storeJobSnapshot(jobIndex, job);
    Q_EMIT jobStatusChanged(job.entryIndex, job);
    Q_EMIT jobProgress(job.entryIndex, "Installing " + job.packageId + "...");

    // Snapshot matching apps BEFORE the install so post-install verification can
    // tell a NEW install from a pre-existing one (R5-P7-47). snapshot_reliable is
    // false if that pre-install enumeration was partial, which would let the
    // system-state fallback misread a dropped pre-existing app as a NEW install
    // and falsely certify (R5-G22-12).
    bool snapshot_reliable = true;
    const QSet<QString> pre_install_apps = snapshotMatchingApps(job, snapshot_reliable);

    const auto result = m_chocoManager->installPackage(makeInstallConfig(job));
    bool success = result.success;
    bool verification_failed = false;

    // Choco transcript first, then a snapshot-aware system check -- gated so it
    // runs (the expensive registry/AppX rescan) only when eligible: a reliable
    // pre-install snapshot and no definitive "0 installed" line. An unreliable
    // snapshot fails closed rather than risk a false certification.
    if (success) {
        const bool verified = verifyInstallation(job, result) ||
                              (systemStateCheckEligible(
                                   snapshot_reliable, chocoReportedZeroInstalled(result.output)) &&
                               verifyNewSystemInstall(job, pre_install_apps));
        verification_failed = !verified;
        success = verified;
    }

    job.endTime = QDateTime::currentDateTime();
    applyInstallOutcome(jobIndex, job, success, verification_failed, result.error_message);
    return success;
}

void AppInstallationWorker::applyInstallOutcome(int jobIndex,
                                                MigrationJob& job,
                                                bool success,
                                                bool verificationFailed,
                                                const QString& chocoError) {
    if (success) {
        job.status = MigrationStatus::Success;
        Q_EMIT jobProgress(job.entryIndex, "Successfully installed " + job.packageId);
    } else {
        job.status = MigrationStatus::Failed;
        if (verificationFailed) {
            job.errorMessage = "Installation reported success but could not be verified";
        } else if (chocoError.isEmpty()) {
            job.errorMessage = "Installation failed";
        } else {
            job.errorMessage = chocoError;
        }
        Q_EMIT jobProgress(job.entryIndex, "Failed to install " + job.packageId);
        sak::logWarning("[AppInstallationWorker] Failed: {} - {}",
                        job.packageId.toStdString(),
                        job.errorMessage.toStdString());
    }

    storeJobSnapshot(jobIndex, job);
    Q_EMIT jobStatusChanged(job.entryIndex, job);
}

// ======================================================================
// Installation Verification
// ======================================================================

bool AppInstallationWorker::verifyInstallation(const MigrationJob& job,
                                               const ChocolateyManager::Result& choco_result) {
    // Parse the choco completion line "Chocolatey installed X/Y packages." and
    // certify ONLY when the target id appears in a per-package SUCCESS line
    // ("The install of <id> was successful."), not merely somewhere in the
    // transcript -- a DEPENDENCY succeeding while the target failed must not
    // certify it (R5-P7-47). An inconclusive count line returns false so the
    // caller can fall back to an independent, snapshot-aware system check.
    static const QRegularExpression kPackageCountPattern(
        QStringLiteral("Chocolatey installed (\\d+)/(\\d+) packages"));

    const auto count_match = kPackageCountPattern.match(choco_result.output);
    if (!count_match.hasMatch()) {
        return false;
    }

    const int installed = count_match.captured(1).toInt();
    if (installed <= 0) {
        sak::logWarning("[AppInstallationWorker] Choco reports 0 packages for {}",
                        job.packageId.toStdString());
        return false;
    }

    if (outputConfirmsInstall(choco_result.output, job.packageId)) {
        return true;
    }

    sak::logWarning(
        "[AppInstallationWorker] Count line lacks a success line for {}; "
        "verifying via system",
        job.packageId.toStdString());
    return false;
}

// ======================================================================
// Pre-Install Version Check
// ======================================================================

bool AppInstallationWorker::isNewerVersionInstalled(const MigrationJob& job,
                                                    QString& installed_version) const {
    installed_version.clear();

    const auto requested = NuGetVersion::parse(job.version);
    if (!requested.has_value()) {
        return false;
    }

    const AppScanner scanner;
    const auto registry_apps = scanner.scanRegistry();
    const auto newer_registry_app =
        std::find_if(registry_apps.cbegin(), registry_apps.cend(), [&](const auto& app) {
            return nameIndicatesApp(app.name, job.appName) &&
                   isVersionNewer(app.version, *requested);
        });
    if (newer_registry_app != registry_apps.cend()) {
        installed_version = newer_registry_app->version;
        return true;
    }

    for (const auto& app : AppScanner::scanAppX()) {
        const bool name_match = nameIndicatesApp(app.name, job.appName) ||
                                nameIndicatesApp(app.name, job.packageId);
        if (name_match && isVersionNewer(app.version, *requested)) {
            installed_version = app.version;
            return true;
        }
    }

    return false;
}

bool AppInstallationWorker::nameIndicatesApp(const QString& candidate, const QString& target) {
    if (candidate.isEmpty() || target.isEmpty()) {
        return false;
    }
    // Whole-word, case-insensitive: forbid an adjacent alphanumeric on either side
    // so "Notepad" does not match "Notepadster", yet "Google Chrome" still matches
    // "Google Chrome (64-bit)" and a punctuation-tailed id like "Notepad++" still
    // matches. Using alnum lookarounds (not \b) keeps targets that END in a
    // non-word char (++) working, where \b would spuriously fail.
    const QString pattern = QStringLiteral("(?<![A-Za-z0-9])") +
                            QRegularExpression::escape(target) + QStringLiteral("(?![A-Za-z0-9])");
    const QRegularExpression re(pattern, QRegularExpression::CaseInsensitiveOption);
    return re.match(candidate).hasMatch();
}

void AppInstallationWorker::updateJobStatus(int index,
                                            MigrationStatus status,
                                            const QString& error) {
    MigrationJob job_copy;
    {
        const QMutexLocker locker(&m_mutex);

        if (index < 0 || index >= m_jobs.size()) {
            return;
        }

        m_jobs[index].status = status;
        if (!error.isEmpty()) {
            m_jobs[index].errorMessage = error;
        }
        job_copy = m_jobs[index];
    }
    Q_EMIT jobStatusChanged(job_copy.entryIndex, job_copy);
}

void AppInstallationWorker::storeJobSnapshot(int index, const MigrationJob& job) {
    const QMutexLocker locker(&m_mutex);

    if (index < 0 || index >= m_jobs.size()) {
        return;
    }

    m_jobs[index] = job;
}

bool AppInstallationWorker::shouldRetry(const MigrationJob& job) const {
    return job.status == MigrationStatus::Failed && job.retryCount < kRetryCountDefault &&
           !m_cancelled;
}

int AppInstallationWorker::getRetryDelay(int retryCount) const {
    // Exponential backoff: 5s, 10s, 20s
    return kRetryBackoffSlowMs * static_cast<int>(1U << static_cast<unsigned int>(retryCount));
}

void AppInstallationWorker::onInstallStarted(const QString& packageId) {
    Q_EMIT jobProgress(-1, "Starting installation of " + packageId);
}

void AppInstallationWorker::onInstallSuccess(const QString& packageId) {
    Q_EMIT jobProgress(-1, "Successfully installed " + packageId);
}

void AppInstallationWorker::onInstallFailed(const QString& packageId, const QString& error) {
    Q_EMIT jobProgress(-1, "Failed to install " + packageId + ": " + error);
}

void AppInstallationWorker::onInstallRetrying(const QString& packageId, int attempt) {
    Q_EMIT jobProgress(-1, QString("Retrying %1 (attempt %2)").arg(packageId).arg(attempt));
}

}  // namespace sak
