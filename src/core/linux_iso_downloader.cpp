// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file linux_iso_downloader.cpp
/// @brief Runs the download library's look-ups and downloads off the GUI thread.

#include "sak/linux_iso_downloader.h"

#include "sak/app_paths.h"
#include "sak/bundled_tools_manager.h"
#include "sak/format_utils.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QThread>
#include <QThreadPool>
#include <QUuid>

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

namespace {

/// Carries a task's answers to the GUI thread. It is not the downloader's child: a task may
/// finish after the downloader is gone, and then its answers are simply dropped.
class LinuxIsoTaskReporter : public QObject {
public:
    QPointer<LinuxISODownloader> target;
};

using TaskReporter = LinuxIsoTaskReporter;
using sak::image_catalog::Catalog;
using sak::image_catalog::Entry;
using sak::image_catalog::PipelineStage;
using sak::image_catalog::ResolvedRelease;

constexpr int kPercentMax = 100;
constexpr int kTenthsPerPercent = 10;
constexpr int kCancelPollMs = 100;
constexpr double kBytesPerMegabyte = 1024.0 * 1024.0;

/// Run @p body on the GUI thread, through @p reporter, if the downloader is still there.
template <typename Body>
void post(TaskReporter* reporter, Body body) {
    QMetaObject::invokeMethod(
        reporter,
        [reporter, body = std::move(body)] {
            if (reporter->target) {
                body(reporter->target.data());
            }
        },
        Qt::QueuedConnection);
}

void finishTask(TaskReporter* reporter) {
    QMetaObject::invokeMethod(
        reporter, [reporter] { reporter->deleteLater(); }, Qt::QueuedConnection);
}

/// A backoff wait that ends early on cancel.
void cancellableWait(int milliseconds, const std::shared_ptr<std::atomic<bool>>& cancelled) {
    for (int waited = 0; waited < milliseconds && !cancelled->load(); waited += kCancelPollMs) {
        // A download task's own backoff, on a pool thread, polled for cancel.
        QThread::msleep(kCancelPollMs);
    }
}

QString aria2cPath() {
    const QString path = sak::BundledToolsManager::instance().toolPath("uup", "aria2c.exe");
    return QFileInfo::exists(path) ? path : QString();
}

#ifdef SAK_CORE_TEST_HOOKS
std::optional<LinuxISODownloader::StandIns>& standIns() {
    static std::optional<LinuxISODownloader::StandIns> stand_ins;
    return stand_ins;
}
#endif  // SAK_CORE_TEST_HOOKS

/// The look-ups' web: the network (a test's stand-in under SAK_CORE_TEST_HOOKS).
sak::image_catalog::Fetcher releaseFetcher(const std::function<bool()>& cancelled) {
#ifdef SAK_CORE_TEST_HOOKS
    if (standIns() && standIns()->fetcher) {
        return standIns()->fetcher;
    }
#endif  // SAK_CORE_TEST_HOOKS
    return sak::image_catalog::networkFetcher(cancelled);
}

/// The download's transfer: the bundled aria2c at @p aria2c (a test's stand-in under the hooks).
sak::image_catalog::Transfer imageTransfer(const QString& aria2c) {
#ifdef SAK_CORE_TEST_HOOKS
    if (standIns() && standIns()->transfer) {
        return standIns()->transfer;
    }
#endif  // SAK_CORE_TEST_HOOKS
    return sak::image_catalog::aria2cTransfer(aria2c);
}

/// Removes a failed run's partial files. Any left are in this run's folder under data\temp, which
/// goes when the program ends, so a failed removal is logged, not reported.
void removeFailedRunFiles(const QString& work_directory) {
    if (auto removed = sak::no_follow::removeTree(work_directory); !removed) {
        sak::logWarning("Linux ISO download: could not remove the work folder {}: {}",
                        work_directory.toStdString(),
                        removed.error().toStdString());
    }
}

}  // namespace

// ============================================================================
// Construction
// ============================================================================

LinuxISODownloader::LinuxISODownloader(QObject* parent)
    : QObject(parent)
    , m_resolutions_cancelled(std::make_shared<std::atomic<bool>>(false))
    , m_download_cancelled(std::make_shared<std::atomic<bool>>(false)) {}

#ifdef SAK_CORE_TEST_HOOKS
void LinuxISODownloader::setStandInsForTesting(std::optional<StandIns> stand_ins) {
    standIns() = std::move(stand_ins);
}
#endif  // SAK_CORE_TEST_HOOKS

void LinuxISODownloader::loadCatalog() const {
    if (m_catalog_loaded) {
        return;
    }
    m_catalog_loaded = true;
    auto loaded = sak::image_catalog::loadBuiltInCatalog();
    if (loaded) {
        m_catalog = std::make_shared<const Catalog>(std::move(*loaded));
        sak::logInfo("Image download library: {} images", m_catalog->entries.size());
    } else {
        m_catalog_error = loaded.error();
        sak::logError("Image download library could not be loaded: {}",
                      m_catalog_error.toStdString());
    }
}

QString LinuxISODownloader::catalogError() const {
    loadCatalog();
    return m_catalog_error;
}

LinuxISODownloader::~LinuxISODownloader() {
    // No wait: every task holds only shared state, and each ends at its next cancel check.
    m_resolutions_cancelled->store(true);
    m_download_cancelled->store(true);
}

const Catalog* LinuxISODownloader::catalog() const {
    loadCatalog();
    return m_catalog.get();
}

// ============================================================================
// Looking up releases
// ============================================================================

std::optional<ResolvedRelease> LinuxISODownloader::cachedRelease(const QString& entry_id) const {
    const auto it = m_cache.constFind(entry_id);
    if (it == m_cache.constEnd() ||
        it->when.secsTo(QDateTime::currentDateTimeUtc()) > kResolutionLifetimeSeconds) {
        return std::nullopt;
    }
    return it->release;
}

void LinuxISODownloader::resolveAll() {
    if (catalog() == nullptr) {
        return;
    }
    for (const Entry& entry : m_catalog->entries) {
        if (cachedRelease(entry.id)) {
            Q_EMIT releaseResolved(entry.id);
        } else if (!m_resolving.value(entry.id) && !m_resolution_queue.contains(entry.id)) {
            m_resolution_queue.append(entry.id);
        }
    }
    startNextResolution();
}

void LinuxISODownloader::startNextResolution() {
    while (m_running_resolutions < kMaxConcurrentResolutions && !m_resolution_queue.isEmpty()) {
        const QString id = m_resolution_queue.takeFirst();
        ++m_running_resolutions;
        m_resolving.insert(id, true);
        auto* reporter = new TaskReporter;
        reporter->target = this;
        QThreadPool::globalInstance()->start(
            [reporter, catalog = m_catalog, cancelled = m_resolutions_cancelled, id] {
                const auto is_cancelled = [cancelled] {
                    return cancelled->load();
                };
                sak::image_catalog::ReleaseResolver resolver(*catalog,
                                                             releaseFetcher(is_cancelled),
                                                             is_cancelled);
                const auto result = resolver.resolve(*catalog->find(id));
                post(reporter, [id, result](LinuxISODownloader* self) {
                    if (result) {
                        self->onResolved(id, *result);
                    } else {
                        self->onResolutionFailed(id, result.error());
                    }
                });
                finishTask(reporter);
            });
    }
    if (m_running_resolutions == 0) {
        Q_EMIT releasesLookedUp();
    }
}

void LinuxISODownloader::cacheRelease(const QString& entry_id, const ResolvedRelease& release) {
    m_cache.insert(entry_id, Cached{.release = release, .when = QDateTime::currentDateTimeUtc()});
    Q_EMIT releaseResolved(entry_id);
}

void LinuxISODownloader::onResolved(const QString& entry_id, const ResolvedRelease& release) {
    m_resolving.remove(entry_id);
    --m_running_resolutions;
    cacheRelease(entry_id, release);
    startNextResolution();
}

void LinuxISODownloader::onResolutionFailed(const QString& entry_id, const QString& error) {
    m_resolving.remove(entry_id);
    --m_running_resolutions;
    sak::logWarning("Could not look up {}: {}", entry_id.toStdString(), error.toStdString());
    Q_EMIT releaseResolutionFailed(entry_id, error);
    startNextResolution();
}

QString LinuxISODownloader::defaultSavePath(const QString& entry_id) const {
    const QString data_root = sak::app_paths::dataRoot();
    const Entry* entry = catalog() != nullptr ? m_catalog->find(entry_id) : nullptr;
    if (data_root.isEmpty() || entry == nullptr) {
        return {};
    }
    // Always the vendor's versioned name (or the build date of a rolling file), never a made-up
    // "<id>.iso": two releases of one tool must not share a name in the downloads folder.
    const auto release = cachedRelease(entry_id);
    const std::optional<QString> name =
        release ? std::optional(sak::image_catalog::savedFileName(*release))
                : sak::image_catalog::pinnedSavedFileName(*entry);
    if (!name) {
        return {};
    }
    return QDir(QDir(data_root).filePath(QStringLiteral("downloads"))).filePath(*name);
}

// ============================================================================
// Downloading
// ============================================================================

struct LinuxISODownloader::DownloadTask {
    LinuxIsoTaskReporter* reporter{nullptr};
    std::shared_ptr<const Catalog> catalog;
    std::shared_ptr<std::atomic<bool>> cancelled;
    QString entry_id;
    QString save_path;
    QString work_directory;
    QString aria2c;
    std::optional<ResolvedRelease> cached;
    quint64 generation{0};
};

void LinuxISODownloader::startDownload(const QString& entry_id, const QString& save_path) {
    if (isDownloading()) {
        Q_EMIT downloadError(QStringLiteral("A download is already in progress"));
        return;
    }
    const Entry* entry = catalog() != nullptr ? m_catalog->find(entry_id) : nullptr;
    const QString aria2c = aria2cPath();
    if (entry == nullptr || aria2c.isEmpty()) {
        const QString error =
            entry == nullptr
                ? QStringLiteral("Unknown image: %1. %2").arg(entry_id, m_catalog_error)
                : QStringLiteral(
                      "aria2c.exe is missing from the bundled tools "
                      "(tools\\uup). Reinstall S.A.K. Utility.");
        sak::logError("{}", error.toStdString());
        setPhase(Phase::Failed, error);
        Q_EMIT downloadError(error);
        return;
    }
    m_download_cancelled = std::make_shared<std::atomic<bool>>(false);
    m_current_entry = entry_id;
    DownloadTask task;
    task.reporter = new LinuxIsoTaskReporter;
    task.reporter->target = this;
    task.catalog = m_catalog;
    task.cancelled = m_download_cancelled;
    task.entry_id = entry_id;
    task.save_path = save_path;
    // This run's own folder under data\temp: a partial image never sits under its final name.
    task.work_directory = QDir(QDir::tempPath())
                              .filePath(QStringLiteral("image-download-") +
                                        QUuid::createUuid().toString(QUuid::Id128));
    task.aria2c = aria2c;
    task.cached = cachedRelease(entry_id);
    task.generation = ++m_download_generation;
    setPhase(task.cached ? Phase::Downloading : Phase::ResolvingVersion,
             task.cached ? QStringLiteral("Starting the download...")
                         : QStringLiteral("Finding the current release..."));
    QThreadPool::globalInstance()->start([task] { runDownloadTask(task); });
}

void LinuxISODownloader::runDownloadTask(const DownloadTask& task) {
    const auto cancelled = task.cancelled;
    const auto is_cancelled = [cancelled] {
        return cancelled->load();
    };
    const quint64 generation = task.generation;
    TaskReporter* reporter = task.reporter;
    std::expected<ResolvedRelease, QString> release = task.cached.value_or(ResolvedRelease{});
    if (!task.cached) {
        sak::image_catalog::ReleaseResolver resolver(*task.catalog,
                                                     releaseFetcher(is_cancelled),
                                                     is_cancelled);
        release = resolver.resolve(*task.catalog->find(task.entry_id));
        if (release) {
            post(reporter, [id = task.entry_id, r = *release](LinuxISODownloader* self) {
                self->cacheRelease(id, r);
            });
        }
    }
    sak::image_catalog::PipelineCallbacks callbacks;
    callbacks.cancelled = is_cancelled;
    callbacks.wait = [cancelled](int milliseconds) {
        cancellableWait(milliseconds, cancelled);
    };
    callbacks.status = [reporter, generation](PipelineStage stage, const QString& text) {
        post(reporter, [generation, stage, text](LinuxISODownloader* self) {
            if (generation == self->m_download_generation) {
                self->onDownloadStage(stage, text);
            }
        });
    };
    callbacks.progress = [reporter, generation](const sak::image_catalog::TransferProgress& p) {
        post(reporter, [generation, p](LinuxISODownloader* self) {
            if (generation == self->m_download_generation) {
                self->onTransferProgress(p.done, p.total, p.bytes_per_second);
            }
        });
    };
    auto result = std::expected<sak::image_catalog::DownloadedImage, QString>(
        std::unexpected(release ? QString() : release.error()));
    if (release) {
        result = sak::image_catalog::runImageDownload(
            {
                .catalog = task.catalog.get(),
                .release = *release,
                .work_directory = task.work_directory,
                .destination_path = task.save_path,
            },
            imageTransfer(task.aria2c),
            callbacks);
    }
    if (!result) {
        removeFailedRunFiles(task.work_directory);
    }
    post(reporter, [generation, result](LinuxISODownloader* self) {
        if (generation != self->m_download_generation) {
            return;  // canceled, or superseded by a newer download
        }
        if (result) {
            self->onDownloadFinished(result->path, result->size, result->verification);
        } else {
            self->onDownloadFailed(result.error());
        }
    });
    finishTask(reporter);
}

void LinuxISODownloader::onDownloadStage(PipelineStage stage, const QString& text) {
    switch (stage) {
    case PipelineStage::Downloading:
        setPhase(Phase::Downloading, QStringLiteral("Downloading..."));
        break;
    case PipelineStage::Verifying:
    case PipelineStage::Unpacking:
    case PipelineStage::Placing:
        setPhase(Phase::VerifyingChecksum, QStringLiteral("Verifying..."));
        break;
    }
    Q_EMIT statusMessage(text);
}

void LinuxISODownloader::onTransferProgress(qint64 done, qint64 total, qint64 bytes_per_second) {
    if (total <= 0) {
        Q_EMIT progressUpdated(0, sak::formatBytes(done));
    } else {
        const int percent = static_cast<int>((std::min(done, total) * kPercentMax) / total);
        Q_EMIT progressUpdated(percent,
                               QStringLiteral("%1 / %2").arg(sak::formatBytes(done),
                                                             sak::formatBytes(total)),
                               percentText(done, total));
    }
    Q_EMIT speedUpdated(static_cast<double>(bytes_per_second) / kBytesPerMegabyte);
}

void LinuxISODownloader::onDownloadFinished(const QString& path,
                                            qint64 size,
                                            const QString& verification) {
    sak::logInfo("Image downloaded and verified: {} ({})",
                 path.toStdString(),
                 verification.toStdString());
    Q_EMIT statusMessage(QStringLiteral("Verified: %1").arg(verification));
    setPhase(Phase::Completed, QStringLiteral("Download complete -- verified"));
    Q_EMIT downloadComplete(path, size);
}

void LinuxISODownloader::onDownloadFailed(const QString& error) {
    sak::logError("Image download failed: {}", error.toStdString());
    setPhase(Phase::Failed, QStringLiteral("Download failed"));
    Q_EMIT downloadError(error);
}

void LinuxISODownloader::cancel() {
    m_download_cancelled->store(true);
    ++m_download_generation;  // anything the canceled task still reports is ignored
    if (isDownloading()) {
        setPhase(Phase::Idle, QStringLiteral("Canceled"));
        Q_EMIT statusMessage(
            QStringLiteral("Download canceled. Its partial files are being "
                           "removed from S.A.K.'s work folder."));
    }
}

// ============================================================================
// Helpers
// ============================================================================

void LinuxISODownloader::setPhase(Phase phase, const QString& description) {
    m_phase = phase;
    Q_EMIT phaseChanged(phase, description);
}

QString LinuxISODownloader::percentText(qint64 done, qint64 total) {
    if (total <= 0 || done <= 0) {
        return QStringLiteral("0%");
    }
    // Rounded down, as the whole percent above it is: the bar never claims more than is down.
    const qint64 tenths = (std::min(done, total) * kPercentMax * kTenthsPerPercent) / total;
    if (tenths < kTenthsPerPercent) {
        return QStringLiteral("0.%1%").arg(tenths);
    }
    return QStringLiteral("%1%").arg(tenths / kTenthsPerPercent);
}

bool LinuxISODownloader::discardDownload(const QString& save_path, QString* error) {
    if (!QFile::exists(save_path)) {
        return true;
    }
    QFile file(save_path);
    if (!file.remove()) {
        *error = QStringLiteral("Could not remove %1: %2")
                     .arg(QDir::toNativeSeparators(save_path), file.errorString());
        return false;
    }
    sak::logInfo("Removed the file the user chose to replace: {}", save_path.toStdString());
    return true;
}
