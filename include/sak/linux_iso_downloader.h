// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file linux_iso_downloader.h
/// @brief The Image Flasher's boot-image downloads: the download library (image_catalog.h), each
///        entry's current release (image_release_resolver.h), and the verified download
///        (image_download_pipeline.h), run off the GUI thread.
///
/// The class keeps its historical name because the Image Flasher panel and its dialog own it; it
/// now serves every image in the library, Linux or not.
///
/// Threading: every public method is called on the GUI thread. Resolutions and the download run
/// as tasks on the global thread pool that hold only shared state (the catalog, a cancel flag)
/// and report through a reporter object living on the GUI thread, so destroying the downloader
/// never waits on the network: it raises the cancel flag, and each task ends at its next check
/// (every fetch and transfer is bounded and polls the flag).

#include "sak/image_catalog.h"
#include "sak/image_download_pipeline.h"
#include "sak/image_release_resolver.h"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>
#include <optional>

class LinuxISODownloader : public QObject {
    Q_OBJECT

public:
    /// Download pipeline phase
    enum class Phase {
        Idle,               ///< No download in progress
        ResolvingVersion,   ///< Finding the current release and proving its checksum
        Downloading,        ///< aria2c is downloading the image
        VerifyingChecksum,  ///< Hashing the image and checking the vendor's signature
        Completed,          ///< Download and verification succeeded
        Failed              ///< An error occurred
    };
    Q_ENUM(Phase)

    /// How long a looked-up release is reused before it is looked up again.
    static constexpr int kResolutionLifetimeSeconds = 30 * 60;
    /// How many entries are looked up at once when the dialog opens.
    static constexpr int kMaxConcurrentResolutions = 4;

    explicit LinuxISODownloader(QObject* parent = nullptr);
    ~LinuxISODownloader() override;

    LinuxISODownloader(const LinuxISODownloader&) = delete;
    LinuxISODownloader& operator=(const LinuxISODownloader&) = delete;
    LinuxISODownloader(LinuxISODownloader&&) = delete;
    LinuxISODownloader& operator=(LinuxISODownloader&&) = delete;

    /// The download library, or nullptr when it could not be loaded (see catalogError()). It is
    /// loaded the first time it is asked for, so building the Image Flasher at startup does none
    /// of that work.
    [[nodiscard]] const sak::image_catalog::Catalog* catalog() const;
    [[nodiscard]] QString catalogError() const;

    /// Look up every entry's current release: releaseResolved or releaseResolutionFailed arrives
    /// for each, kMaxConcurrentResolutions at a time. A release looked up less than
    /// kResolutionLifetimeSeconds ago is answered at once from what is kept.
    void resolveAll();

    /// The release last looked up for @p entry_id, if it is still fresh.
    [[nodiscard]] std::optional<sak::image_catalog::ResolvedRelease> cachedRelease(
        const QString& entry_id) const;

    /// Where a download of @p entry_id goes by default: the program's own data\downloads folder
    /// (the portable rule: nothing of S.A.K.'s lands elsewhere on the PC unless the user picks it).
    [[nodiscard]] QString defaultSavePath(const QString& entry_id) const;

    /// Download @p entry_id to @p save_path: resolve (unless fresh), download, verify, place.
    void startDownload(const QString& entry_id, const QString& save_path);

    /// Stop the download; its partial files are removed from the work folder as the task ends.
    void cancel();

    [[nodiscard]] bool isDownloading() const {
        return m_phase != Phase::Idle && m_phase != Phase::Completed && m_phase != Phase::Failed;
    }
    [[nodiscard]] Phase currentPhase() const { return m_phase; }

    /// The share of @p total that @p done is, for the progress bar: whole percent, but one
    /// decimal below 1%. Pure.
    [[nodiscard]] static QString percentText(qint64 done, qint64 total);

    /// Remove a file at @p save_path that the user agreed to replace. False, with the file named
    /// in @p error, when it stays.
    [[nodiscard]] static bool discardDownload(const QString& save_path, QString* error);

#ifdef SAK_CORE_TEST_HOOKS
    /// Test-only stand-ins for the network, so a suite can run look-ups and downloads without it.
    /// A member left empty keeps the product's own.
    struct StandIns {
        sak::image_catalog::Fetcher fetcher;    ///< The look-ups' web, for the network
        sak::image_catalog::Transfer transfer;  ///< The download, for the bundled aria2c
    };
    /// Test-only: use @p stand_ins for look-ups and downloads started from now on; std::nullopt
    /// puts the product's own back. Set only while no look-up or download is running.
    static void setStandInsForTesting(std::optional<StandIns> stand_ins);
#endif  // SAK_CORE_TEST_HOOKS

Q_SIGNALS:
    void phaseChanged(LinuxISODownloader::Phase phase, const QString& description);
    void progressUpdated(int percent, const QString& detail, const QString& percent_text = {});
    void speedUpdated(double speedMBps);
    void downloadComplete(const QString& isoPath, qint64 fileSize);
    void downloadError(const QString& error);
    void statusMessage(const QString& message);
    /// cachedRelease(@p entry_id) now holds a fresh answer.
    void releaseResolved(const QString& entry_id);
    void releaseResolutionFailed(const QString& entry_id, const QString& error);
    /// Every look-up asked for has its answer, found or failed.
    void releasesLookedUp();

private:
    struct Cached {
        sak::image_catalog::ResolvedRelease release;
        QDateTime when;
    };

    struct DownloadTask;

    void setPhase(Phase phase, const QString& description);
    void startNextResolution();
    void cacheRelease(const QString& entry_id, const sak::image_catalog::ResolvedRelease& release);
    /// The download task's body, on a pool thread; it reaches this object only through posts.
    static void runDownloadTask(const DownloadTask& task);
    void onResolved(const QString& entry_id, const sak::image_catalog::ResolvedRelease& release);
    void onResolutionFailed(const QString& entry_id, const QString& error);
    void onTransferProgress(qint64 done, qint64 total, qint64 bytes_per_second);
    void onDownloadStage(sak::image_catalog::PipelineStage stage, const QString& text);
    void onDownloadFinished(const QString& path, qint64 size, const QString& verification);
    void onDownloadFailed(const QString& error);

    void loadCatalog() const;

    mutable std::shared_ptr<const sak::image_catalog::Catalog> m_catalog;
    mutable QString m_catalog_error;
    mutable bool m_catalog_loaded{false};
    QHash<QString, Cached> m_cache;
    QList<QString> m_resolution_queue;
    QHash<QString, bool> m_resolving;
    int m_running_resolutions{0};
    std::shared_ptr<std::atomic<bool>> m_resolutions_cancelled;
    std::shared_ptr<std::atomic<bool>> m_download_cancelled;
    Phase m_phase{Phase::Idle};
    QString m_current_entry;
    quint64 m_download_generation{0};
};
