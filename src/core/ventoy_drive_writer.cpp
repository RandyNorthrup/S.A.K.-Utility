// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ventoy_drive_writer.cpp
/// @brief "Add to a Ventoy drive": Ventoy for Windows from the download library, the disk checks,
///        Ventoy2Disk, and a read-back copy of the ISO onto the Ventoy partition.

#include "sak/ventoy_drive_writer.h"

#include "sak/app_paths.h"
#include "sak/bundled_tools_manager.h"
#include "sak/drive_unmounter.h"
#include "sak/file_explorer_archive_service.h"
#include "sak/image_catalog.h"
#include "sak/image_download_pipeline.h"
#include "sak/image_release_resolver.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/offline_deployment_worker.h"
#include "sak/process_runner.h"
#include "sak/windows_usb_creator.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QThread>

#include <array>
#include <functional>
#include <optional>
#include <utility>

#include <windows.h>

namespace sak {

namespace {

constexpr int kVentoy2DiskTimeoutMs = 20 * 60 * 1000;  ///< A slow stick takes minutes
constexpr int kDataVolumeWaitMs = 90'000;  ///< Windows mounts the new partition asynchronously
constexpr int kDataVolumePollMs = 500;
constexpr int kCancelPollMs = 200;
constexpr int kCliLogTailLines = 6;
constexpr int kMaxVolumeLabelChars = MAX_PATH + 1;
constexpr int kMaxVolumePathChars = 1024;
QString kProgramExe() {
    return QStringLiteral("Ventoy2Disk.exe");
}

QByteArray sha256Of(const QString& path, const std::function<bool()>& cancelled) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    constexpr qint64 kChunk = qint64{4} * 1024 * 1024;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        if (cancelled && cancelled()) {
            return {};
        }
        const QByteArray chunk = file.read(kChunk);
        if (chunk.isEmpty()) {
            return {};
        }
        hash.addData(chunk);
    }
    return hash.result();
}

QString readSmallText(const QString& path) {
    QFile file(path);
    constexpr qint64 kMaxBytes = qint64{64} * 1024;
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.read(kMaxBytes)) : QString();
}

/// The drive letter root ("E:\") Windows gives @p volume ("\\?\Volume{GUID}"), when it has one.
QString mountPointOf(const QString& volume) {
    const std::wstring name = (volume + QLatin1Char('\\')).toStdWString();
    std::wstring paths(kMaxVolumePathChars, L'\0');
    DWORD length = 0;
    if (GetVolumePathNamesForVolumeNameW(
            name.c_str(), paths.data(), static_cast<DWORD>(paths.size()), &length) == FALSE) {
        return {};
    }
    return QString::fromWCharArray(paths.c_str());  // the first of the NUL-separated list
}

QString volumeLabel(const QString& volume) {
    const std::wstring root = (volume + QLatin1Char('\\')).toStdWString();
    std::array<wchar_t, kMaxVolumeLabelChars> label{};
    if (GetVolumeInformationW(root.c_str(),
                              label.data(),
                              kMaxVolumeLabelChars,
                              nullptr,
                              nullptr,
                              nullptr,
                              nullptr,
                              0) == FALSE) {
        return {};
    }
    return QString::fromWCharArray(label.data());
}

#ifdef SAK_CORE_TEST_HOOKS
std::optional<VentoyDriveWriter::StandIns>& standIns() {
    static std::optional<VentoyDriveWriter::StandIns> stand_ins;
    return stand_ins;
}
#endif  // SAK_CORE_TEST_HOOKS

/// The release lookup's web: the network (a test's stand-in under SAK_CORE_TEST_HOOKS).
image_catalog::Fetcher releaseFetcher(const std::function<bool()>& cancelled) {
#ifdef SAK_CORE_TEST_HOOKS
    if (standIns() && standIns()->fetcher) {
        return standIns()->fetcher;
    }
#endif  // SAK_CORE_TEST_HOOKS
    return image_catalog::networkFetcher(cancelled);
}

/// The package download's transfer: the bundled aria2c (a test's stand-in under the hooks).
image_catalog::Transfer packageTransfer() {
#ifdef SAK_CORE_TEST_HOOKS
    if (standIns() && standIns()->transfer) {
        return standIns()->transfer;
    }
#endif  // SAK_CORE_TEST_HOOKS
    return image_catalog::aria2cTransfer(
        BundledToolsManager::instance().toolPath("uup", "aria2c.exe"));
}

/// The data folder that holds data\tools\ventoy (a test's own folder under the hooks).
QString dataFolder() {
#ifdef SAK_CORE_TEST_HOOKS
    if (standIns() && !standIns()->data_root.isEmpty()) {
        return standIns()->data_root;
    }
#endif  // SAK_CORE_TEST_HOOKS
    return app_paths::dataRoot();
}

/// The drive-letter root of @p volume (a test's stand-in under the hooks).
QString driveRootOf(const QString& volume) {
#ifdef SAK_CORE_TEST_HOOKS
    if (standIns() && standIns()->mount_point) {
        return standIns()->mount_point(volume);
    }
#endif  // SAK_CORE_TEST_HOOKS
    return mountPointOf(volume);
}

/// Removes one of this run's work folders. One left behind is logged, not a failure of the run: it
/// is in this run's own folder under data\temp, which is removed when the program ends.
void removeWorkFolder(const QString& path) {
    if (auto removed = no_follow::removeTree(path); !removed) {
        sak::logWarning("Add to a Ventoy drive: could not remove the work folder {}: {}",
                        path.toStdString(),
                        removed.error().toStdString());
    }
}

}  // namespace

VentoyDriveWriter::VentoyDriveWriter(QObject* parent) : QObject(parent) {}

#ifdef SAK_CORE_TEST_HOOKS
void VentoyDriveWriter::setStandInsForTesting(std::optional<StandIns> stand_ins) {
    standIns() = std::move(stand_ins);
}
#endif  // SAK_CORE_TEST_HOOKS

void VentoyDriveWriter::cancel() {
    m_cancelled = true;
}

void VentoyDriveWriter::run(const VentoyJob& job) {
    m_cancelled = false;
    m_target_written = false;
    const auto placed = addImage(job);
    if (placed) {
        Q_EMIT completed(*placed);
        return;
    }
    const QString state = m_target_written.load()
                              ? QStringLiteral(
                                    " Ventoy2Disk had started, so the drive may need "
                                    "to be made a Ventoy drive again.")
                              : QStringLiteral(" Nothing on the drive was changed.");
    sak::logError("Add to a Ventoy drive failed: {}", placed.error().toStdString());
    Q_EMIT failed(placed.error() + state);
}

std::expected<QString, QString> VentoyDriveWriter::addImage(const VentoyJob& job) {
    static const QRegularExpression kDigits(QStringLiteral("^\\d{1,3}$"));
    if (!kDigits.match(job.disk_number).hasMatch() || !QFileInfo(job.image_path).isFile()) {
        return std::unexpected(QStringLiteral("No image or no drive was chosen."));
    }
    const int disk = job.disk_number.toInt();
    Q_EMIT statusChanged(tr("Checking the drive..."));
    const auto vetted = target_disk::probe(job.disk_number, [this] { return cancelled(); });
    if (!vetted) {
        return std::unexpected(vetted.error());
    }
    const auto data_volume = dataVolumeFor(job, *vetted, disk);
    if (!data_volume) {
        return std::unexpected(data_volume.error());
    }
    return copyImage(job.image_path, *data_volume);
}

std::expected<QString, QString> VentoyDriveWriter::dataVolumeFor(
    const VentoyJob& job, const target_disk::SafetyRow& vetted, int disk) {
    const VentoyDriveLayout layout = driveLayout(disk);
    if (layout.has_ventoy) {
        if (layout.data_volume.isEmpty()) {
            return std::unexpected(QStringLiteral("Disk %1 has Ventoy, but Windows shows no "
                                                  "volume labeled \"Ventoy\" on it to copy "
                                                  "the image to.")
                                       .arg(disk));
        }
        return layout.data_volume;  // already a Ventoy drive: nothing is erased
    }
    if (!job.may_install) {
        return std::unexpected(QStringLiteral("Disk %1 is not a Ventoy drive, and erasing it to "
                                              "make one was not confirmed.")
                                   .arg(disk));
    }
    if (auto installed = install(job, vetted); !installed) {
        return std::unexpected(installed.error());
    }
    return waitForDataVolume(disk);
}

std::expected<void, QString> VentoyDriveWriter::install(const VentoyJob& job,
                                                        const target_disk::SafetyRow& vetted) {
    const auto program = obtainProgram();
    if (!program) {
        return std::unexpected(program.error());
    }
    const auto cleanup = [&program] {
        removeWorkFolder(QFileInfo(program->folder).absolutePath());
    };
    auto same =
        target_disk::stillTheSameDisk(job.disk_number, vetted, [this] { return cancelled(); });
    if (same) {
        same = runVentoy2Disk(*program, job.disk_number);
    }
    cleanup();
    return same;
}

std::expected<VentoyProgram, QString> VentoyDriveWriter::obtainProgram() {
    const auto package = cachedPackage();
    if (!package) {
        return std::unexpected(package.error());
    }
    Q_EMIT statusChanged(tr("Unpacking Ventoy for Windows..."));
    const QString unpacked = OfflineDeploymentWorker::newWorkDirPath(QStringLiteral("ventoy"));
    const auto extracted = FileExplorerArchiveService::extractZip(*package, unpacked);
    if (!extracted.ok) {
        removeWorkFolder(unpacked);
        return std::unexpected(QStringLiteral("Could not unpack %1: %2")
                                   .arg(QFileInfo(*package).fileName(),
                                        extracted.blockers.join(QStringLiteral("; "))));
    }
    const auto folder = programFolderIn(unpacked);
    const auto manifest =
        folder ? manifestOf(*folder)
               : std::expected<QMap<QString, QByteArray>, QString>(std::unexpected(folder.error()));
    if (!manifest) {
        removeWorkFolder(unpacked);
        return std::unexpected(manifest.error());
    }
    return VentoyProgram{
        .folder = *folder,
        .version = QFileInfo(*folder).fileName(),
        .manifest = *manifest,
    };
}

std::expected<QString, QString> VentoyDriveWriter::cachedPackage() {
    Q_EMIT statusChanged(tr("Looking up Ventoy for Windows..."));
    const auto catalog = image_catalog::loadBuiltInCatalog();
    const auto* entry = catalog ? catalog->find(QLatin1String(kLibraryEntry)) : nullptr;
    const QString data_root = dataFolder();
    if (entry == nullptr || data_root.isEmpty()) {
        return std::unexpected(
            QStringLiteral("The download library or the data folder could not "
                           "be read, so Ventoy cannot be fetched."));
    }
    const auto is_cancelled = [this] {
        return cancelled();
    };
    image_catalog::ReleaseResolver resolver(*catalog, releaseFetcher(is_cancelled), is_cancelled);
    const auto release = resolver.resolve(*entry);
    if (!release) {
        return std::unexpected(
            cancelled()
                ? QStringLiteral("Canceled.")
                : QStringLiteral("Could not look up Ventoy for Windows: %1").arg(release.error()));
    }
    const QString folder = QDir(data_root).filePath(QStringLiteral("tools/ventoy"));
    const QString package = QDir(folder).filePath(image_catalog::savedFileName(*release));
    const auto saved = checkSavedPackage(package,
                                         QByteArray::fromHex(release->expected_digest.toLatin1()),
                                         is_cancelled);
    if (!saved) {
        return std::unexpected(saved.error());
    }
    if (saved->has_value()) {
        return saved->value();
    }
    return downloadPackage(*catalog, *release, package);
}

std::expected<std::optional<QString>, QString> VentoyDriveWriter::checkSavedPackage(
    const QString& package, const QByteArray& expected, const std::function<bool()>& cancelled) {
    if (!QFileInfo::exists(package)) {
        return std::optional<QString>{};
    }
    if (sha256Of(package, cancelled) == expected) {
        return std::optional<QString>{package};  // checked against the digest Ventoy publishes
    }
    // Not what Ventoy published, so it goes and is fetched again. One that cannot be removed is
    // refused here, not after a download that could not then be placed over it.
    if (auto removed = no_follow::removeTree(package); !removed) {
        return std::unexpected(
            QStringLiteral("The saved Ventoy package %1 is not the one Ventoy published, and it "
                           "could not be removed: %2")
                .arg(QDir::toNativeSeparators(package), removed.error()));
    }
    return std::optional<QString>{};
}

std::expected<QString, QString> VentoyDriveWriter::downloadPackage(
    const image_catalog::Catalog& catalog,
    const image_catalog::ResolvedRelease& release,
    const QString& package) {
    if (!QDir().mkpath(QFileInfo(package).absolutePath())) {
        return std::unexpected(
            QStringLiteral("Could not create %1").arg(QFileInfo(package).absolutePath()));
    }
    Q_EMIT statusChanged(tr("Downloading Ventoy for Windows %1...").arg(release.version));
    const auto is_cancelled = [this] {
        return cancelled();
    };
    image_catalog::PipelineCallbacks callbacks;
    callbacks.cancelled = is_cancelled;
    callbacks.wait = [is_cancelled](int milliseconds) {
        for (int waited = 0; waited < milliseconds && !is_cancelled(); waited += kCancelPollMs) {
            // A download retry's backoff, on the writer's own thread.
            QThread::msleep(kCancelPollMs);
        }
    };
    const QString work = OfflineDeploymentWorker::newWorkDirPath(QStringLiteral("ventoy-download"));
    const auto downloaded = image_catalog::runImageDownload(
        {
            .catalog = &catalog,
            .release = release,
            .work_directory = work,
            .destination_path = package,
        },
        packageTransfer(),
        callbacks);
    removeWorkFolder(work);
    if (!downloaded) {
        return std::unexpected(cancelled() ? QStringLiteral("Canceled.") : downloaded.error());
    }
    return package;
}

std::expected<void, QString> VentoyDriveWriter::runVentoy2Disk(const VentoyProgram& program,
                                                               const QString& disk_number) {
    Q_EMIT statusChanged(tr("Checking Ventoy for Windows before it starts..."));
    if (auto intact = matchesManifest(program.folder, program.manifest); !intact) {
        return std::unexpected(intact.error());
    }
    Q_EMIT statusChanged(
        tr("Making disk %1 a Ventoy drive (%2)...").arg(disk_number, program.version));
    ProcessStreamingRequest request;
    request.program = QDir(program.folder).filePath(kProgramExe());
    request.args = installArguments(disk_number);
    request.timeout_ms = kVentoy2DiskTimeoutMs;
    request.working_directory = program.folder;
    // Ventoy2Disk.exe may hand over to its 64-bit build and exit: wait for the whole family.
    request.options = {
        .child_policy = ChildProcessPolicy::WaitForJobEmpty,
        .job_wait_ms = kVentoy2DiskTimeoutMs,
    };
    request.should_cancel = [this, folder = program.folder] {
        if (const auto percent = cliPercent(folder)) {
            Q_EMIT progressUpdated(*percent);  // the runner asks this often; Ventoy writes it
        }
        return cancelled();
    };
    m_target_written = true;  // from here the drive may have been erased
    const auto result = runProcessStreaming(request);
    if (result.cancelled || result.timed_out) {
        return std::unexpected(result.cancelled ? QStringLiteral("Canceled.")
                                                : QStringLiteral("Ventoy2Disk did not finish in "
                                                                 "20 minutes."));
    }
    return cliOutcome(program.folder);
}

std::expected<QString, QString> VentoyDriveWriter::waitForDataVolume(int disk) {
    Q_EMIT statusChanged(tr("Waiting for Windows to show the Ventoy partition..."));
    QString found;
    const auto outcome = WindowsUSBCreator::waitForVolume(
        [disk, &found] {
            found = driveLayout(disk).data_volume;
            return !found.isEmpty();
        },
        [this] { return cancelled(); },
        kDataVolumeWaitMs,
        kDataVolumePollMs);
    if (outcome != WindowsUSBCreator::VolumeWaitOutcome::Ready) {
        return std::unexpected(QStringLiteral("Ventoy2Disk finished, but Windows did not show "
                                              "the Ventoy partition of disk %1.")
                                   .arg(disk));
    }
    return found;
}

std::expected<QString, QString> VentoyDriveWriter::copyImage(const QString& image,
                                                             const QString& volume) {
    const QString root = driveRootOf(volume);
    if (root.isEmpty()) {
        return std::unexpected(
            QStringLiteral("The Ventoy partition has no drive letter to copy "
                           "the image to."));
    }
    const qint64 size = QFileInfo(image).size();
    if (QStorageInfo(root).bytesAvailable() < size) {
        return std::unexpected(QStringLiteral("The Ventoy drive has too little free space for "
                                              "%1.")
                                   .arg(QFileInfo(image).fileName()));
    }
    Q_EMIT statusChanged(tr("Reading the image (SHA-256)..."));
    const QByteArray digest = sha256Of(image, [this] { return cancelled(); });
    if (digest.isEmpty()) {
        return std::unexpected(cancelled() ? QStringLiteral("Canceled.")
                                           : QStringLiteral("Could not read %1").arg(image));
    }
    const QString target = QDir(root).filePath(QFileInfo(image).fileName());
    Q_EMIT statusChanged(tr("Copying %1 onto the Ventoy drive, then reading it back...")
                             .arg(QFileInfo(image).fileName()));
    // A copy that does not read back is removed before it is named: the drive keeps what it had.
    const auto copied =
        no_follow::copyFileToVerified(image, target, no_follow::Publish::ReplaceName, digest);
    if (!copied) {
        return std::unexpected(copied.error());
    }
    return QDir::toNativeSeparators(target);
}

VentoyDriveLayout VentoyDriveWriter::driveLayout(int disk) {
    return layoutOf(volumesOf(disk));
}

QList<QPair<QString, QString>> VentoyDriveWriter::volumesOf(int disk) {
#ifdef SAK_CORE_TEST_HOOKS
    if (standIns() && standIns()->volumes) {
        return standIns()->volumes(disk);
    }
#endif  // SAK_CORE_TEST_HOOKS
    const DriveUnmounter unmounter;
    bool enumerated = false;
    QList<QPair<QString, QString>> volumes;
    for (const QString& volume : unmounter.getVolumesOnDrive(disk, &enumerated)) {
        volumes.append({volume, volumeLabel(volume)});
    }
    return volumes;
}

// ============================================================================
// Pure helpers
// ============================================================================

QStringList VentoyDriveWriter::installArguments(const QString& disk_number) {
    return {
        QStringLiteral("VTOYCLI"),
        QStringLiteral("/I"),
        QStringLiteral("/PhyDrive:%1").arg(disk_number),
        QStringLiteral("/GPT"),
    };
}

std::expected<void, QString> VentoyDriveWriter::cliOutcome(const QString& folder) {
    const QString done = readSmallText(QDir(folder).filePath(QStringLiteral("cli_done.txt")));
    if (done.trimmed() == QStringLiteral("0")) {
        return {};
    }
    const QStringList log = readSmallText(QDir(folder).filePath(QStringLiteral("cli_log.txt")))
                                .split(QRegularExpression(QStringLiteral("[\\r\\n]+")),
                                       Qt::SkipEmptyParts);
    const QStringList tail = log.mid(qMax(0, log.size() - kCliLogTailLines));
    return std::unexpected(
        QStringLiteral("Ventoy2Disk reported %1.%2")
            .arg(done.isEmpty() ? QStringLiteral("no result") : QStringLiteral("a failure"),
                 tail.isEmpty()
                     ? QString()
                     : QStringLiteral(" Its log ends: ") + tail.join(QStringLiteral(" | "))));
}

std::optional<int> VentoyDriveWriter::cliPercent(const QString& folder) {
    bool ok = false;
    const int percent = readSmallText(QDir(folder).filePath(QStringLiteral("cli_percent.txt")))
                            .trimmed()
                            .toInt(&ok);
    if (!ok || percent < 0 || percent > kPercentMax) {
        return std::nullopt;
    }
    return percent;
}

std::expected<QString, QString> VentoyDriveWriter::programFolderIn(const QString& unpacked) {
    static const QRegularExpression kFolder(QStringLiteral("^ventoy-\\d+(?:\\.\\d+)+$"));
    const QStringList folders =
        QDir(unpacked).entryList(QDir::Dirs | QDir::NoDotAndDotDot).filter(kFolder);
    if (folders.size() != 1) {
        return std::unexpected(
            QStringLiteral("The Ventoy package does not hold one "
                           "ventoy-<version> folder."));
    }
    const QDir folder(QDir(unpacked).filePath(folders.first()));
    for (const QString& needed : {kProgramExe(), QStringLiteral("boot/boot.img")}) {
        if (!QFileInfo(folder.filePath(needed)).isFile()) {
            return std::unexpected(QStringLiteral("The Ventoy package has no %1.").arg(needed));
        }
    }
    if (!QFileInfo(folder.filePath(QStringLiteral("ventoy"))).isDir()) {
        return std::unexpected(QStringLiteral("The Ventoy package has no ventoy folder."));
    }
    return folder.absolutePath();
}

std::expected<QMap<QString, QByteArray>, QString> VentoyDriveWriter::manifestOf(
    const QString& folder) {
    QMap<QString, QByteArray> manifest;
    const QDir root(folder);
    QDirIterator it(folder,
                    QDir::Files | QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        if (info.isSymLink() || info.isJunction() || info.isShortcut()) {
            return std::unexpected(
                QStringLiteral("The Ventoy folder holds a link: %1").arg(info.fileName()));
        }
        if (info.isDir()) {
            continue;
        }
        const QByteArray digest = sha256Of(info.absoluteFilePath(), {});
        if (digest.isEmpty()) {
            return std::unexpected(QStringLiteral("Could not read %1").arg(info.fileName()));
        }
        manifest.insert(root.relativeFilePath(info.absoluteFilePath()), digest);
    }
    return manifest;
}

namespace {

/// The first path whose SHA-256 differs between @p recorded and @p now, or that only one has.
QString firstDifference(const QMap<QString, QByteArray>& recorded,
                        const QMap<QString, QByteArray>& now) {
    for (auto it = recorded.constBegin(); it != recorded.constEnd(); ++it) {
        if (now.value(it.key()) != it.value()) {
            return it.key();
        }
    }
    for (auto it = now.constBegin(); it != now.constEnd(); ++it) {
        if (!recorded.contains(it.key())) {
            return it.key();
        }
    }
    return {};
}

}  // namespace

std::expected<void, QString> VentoyDriveWriter::matchesManifest(
    const QString& folder, const QMap<QString, QByteArray>& manifest) {
    const auto now = manifestOf(folder);
    if (!now) {
        return std::unexpected(now.error());
    }
    if (*now == manifest && !manifest.isEmpty()) {
        return {};
    }
    const QString changed = firstDifference(manifest, *now);
    return std::unexpected(QStringLiteral("Ventoy for Windows changed after it was unpacked and "
                                          "checked (%1), so it was not started.")
                               .arg(changed.isEmpty() ? QStringLiteral("no files") : changed));
}

VentoyDriveLayout VentoyDriveWriter::layoutOf(const QList<QPair<QString, QString>>& volumes) {
    VentoyDriveLayout layout;
    for (const auto& [volume, label] : volumes) {
        if (label == QLatin1String(kVentoyEfiLabel)) {
            layout.has_ventoy = true;
        } else if (label == QLatin1String(kVentoyDataLabel) && layout.data_volume.isEmpty()) {
            layout.data_volume = volume;
        }
    }
    return layout;
}

}  // namespace sak
