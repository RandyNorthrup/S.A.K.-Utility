// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ventoy_drive_writer.h
/// @brief "Add to a Ventoy drive": puts an ISO on a Ventoy USB drive, making the drive a Ventoy
///        drive first when it is not one and the technician has confirmed the erase.
///
/// Ventoy for Windows comes from the download library (entry "ventoy-windows"), verified against
/// the SHA-256 Ventoy publishes beside the release, and is kept in data\tools\ventoy, never in the
/// program folder. Each run unpacks it into this run's folder (data\temp\run-*), records the
/// SHA-256 of every file it unpacked, and checks them all again right before Ventoy2Disk starts,
/// by full path, with that folder as its working directory. Ventoy2Disk is given the disk's
/// number only after the disk passed the same check every eraser makes (sak::target_disk: not the
/// boot, system or a read-only disk), and again right before it starts (still the same disk).
/// It is never given /NOUSBCheck, so it refuses a disk that is not USB itself.
///
/// The ISO then goes onto the drive's Ventoy partition by a copy that is read back (SHA-256)
/// while it still has its staging name, and only then gets its real name.

#include "sak/image_catalog.h"
#include "sak/image_release_resolver.h"
#include "sak/target_disk_guard.h"

#ifdef SAK_CORE_TEST_HOOKS
#include "sak/image_download_pipeline.h"
#endif  // SAK_CORE_TEST_HOOKS

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>

#include <atomic>
#include <expected>
#include <functional>
#include <optional>

namespace sak {

/// One "add to a Ventoy drive" run.
struct VentoyJob {
    QString image_path;
    QString disk_number;      ///< Digits only
    bool may_install{false};  ///< The technician confirmed erasing a drive that has no Ventoy
};

/// Ventoy for Windows, unpacked and recorded, ready to start.
struct VentoyProgram {
    QString folder;                      ///< Holds Ventoy2Disk.exe, boot\ and ventoy\ .
    QString version;
    QMap<QString, QByteArray> manifest;  ///< Relative path -> SHA-256, taken at unpack
};

/// What is on the drive now, read from its volumes' labels.
struct VentoyDriveLayout {
    bool has_ventoy{false};  ///< Ventoy's own small partition (VTOYEFI) is there
    QString data_volume;     ///< The volume labelled "Ventoy", where images go; empty if none
};

class VentoyDriveWriter : public QObject {
    Q_OBJECT

public:
    explicit VentoyDriveWriter(QObject* parent = nullptr);

    /// Blocking; run it on a worker thread. Ends with exactly one of completed() or failed().
    void run(const VentoyJob& job);
    void cancel();
    /// Whether Ventoy2Disk was started on the drive (it erases it), so a failure can say whether
    /// the drive is as it was.
    [[nodiscard]] bool targetWasWritten() const { return m_target_written.load(); }

    static constexpr auto kVentoyEfiLabel = "VTOYEFI";
    static constexpr auto kVentoyDataLabel = "Ventoy";
    static constexpr auto kLibraryEntry = "ventoy-windows";

    /// Ventoy2Disk's command line for a fresh install on disk @p disk_number: GPT, Secure Boot
    /// support left on, and never /NOUSBCheck.
    [[nodiscard]] static QStringList installArguments(const QString& disk_number);
    /// Ventoy2Disk's verdict in @p folder: cli_done.txt holding "0" is success; "1", nothing, or
    /// anything else is a failure, with the end of cli_log.txt.
    [[nodiscard]] static std::expected<void, QString> cliOutcome(const QString& folder);
    /// cli_percent.txt in @p folder, when it holds a percentage.
    [[nodiscard]] static std::optional<int> cliPercent(const QString& folder);
    /// The one ventoy-<version> folder in @p unpacked that holds Ventoy2Disk.exe, boot\boot.img
    /// and ventoy\ .
    [[nodiscard]] static std::expected<QString, QString> programFolderIn(const QString& unpacked);
    /// The SHA-256 of every file under @p folder, by relative path.
    [[nodiscard]] static std::expected<QMap<QString, QByteArray>, QString> manifestOf(
        const QString& folder);
    /// Whether @p folder holds exactly the files of @p manifest, each with its SHA-256.
    [[nodiscard]] static std::expected<void, QString> matchesManifest(
        const QString& folder, const QMap<QString, QByteArray>& manifest);
    /// What disk @p disk holds now, from its volumes' labels (a read; nothing is changed).
    [[nodiscard]] static VentoyDriveLayout driveLayout(int disk);
    /// The layout of a drive whose volumes are @p volumes ({volume path, label}).
    [[nodiscard]] static VentoyDriveLayout layoutOf(const QList<QPair<QString, QString>>& volumes);
    /// The saved package @p package when its SHA-256 is @p expected; none when there is no saved
    /// package, or there was one that did not match and it was removed (it is fetched again); an
    /// error when one that did not match could not be removed.
    [[nodiscard]] static std::expected<std::optional<QString>, QString> checkSavedPackage(
        const QString& package, const QByteArray& expected, const std::function<bool()>& cancelled);

#ifdef SAK_CORE_TEST_HOOKS
    /// Test-only stand-ins for what a run reaches outside this process, so a suite can drive
    /// run() end to end without the network or a drive. A member left empty keeps the product's.
    struct StandIns {
        image_catalog::Fetcher fetcher;    ///< The release lookup's web, for the network
        image_catalog::Transfer transfer;  ///< The package download, for the bundled aria2c
        QString data_root;                 ///< For app_paths::dataRoot() (data\tools\ventoy)
        /// The volumes on a disk with their labels, for what Windows enumerates.
        std::function<QList<QPair<QString, QString>>(int disk)> volumes;
        /// A volume's drive-letter root, for GetVolumePathNamesForVolumeNameW.
        std::function<QString(const QString& volume)> mount_point;
    };
    /// Test-only: use @p stand_ins from now on; std::nullopt puts the product's own back.
    static void setStandInsForTesting(std::optional<StandIns> stand_ins);
#endif  // SAK_CORE_TEST_HOOKS

Q_SIGNALS:
    void statusChanged(const QString& status);
    void progressUpdated(int percent);
    void completed(const QString& placed_path);
    void failed(const QString& error);

private:
    [[nodiscard]] std::expected<QString, QString> addImage(const VentoyJob& job);
    [[nodiscard]] std::expected<QString, QString> dataVolumeFor(
        const VentoyJob& job, const target_disk::SafetyRow& vetted, int disk);
    [[nodiscard]] std::expected<VentoyProgram, QString> obtainProgram();
    [[nodiscard]] std::expected<QString, QString> cachedPackage();
    [[nodiscard]] std::expected<QString, QString> downloadPackage(
        const image_catalog::Catalog& catalog,
        const image_catalog::ResolvedRelease& release,
        const QString& package);
    [[nodiscard]] std::expected<void, QString> install(const VentoyJob& job,
                                                       const target_disk::SafetyRow& vetted);
    [[nodiscard]] std::expected<void, QString> runVentoy2Disk(const VentoyProgram& program,
                                                              const QString& disk_number);
    [[nodiscard]] std::expected<QString, QString> waitForDataVolume(int disk);
    [[nodiscard]] std::expected<QString, QString> copyImage(const QString& image,
                                                            const QString& volume);
    [[nodiscard]] static QList<QPair<QString, QString>> volumesOf(int disk);
    [[nodiscard]] bool cancelled() const { return m_cancelled.load(); }

    std::atomic<bool> m_cancelled{false};
    std::atomic<bool> m_target_written{false};
};

}  // namespace sak
