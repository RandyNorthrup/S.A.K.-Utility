// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/uup_iso_builder.h"

#include "sak/app_paths.h"
#include "sak/bundled_tools_manager.h"
#include "sak/elevation_manager.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/network_constants.h"
#include "sak/no_follow_fs.h"
#include "sak/offline_deployment_worker.h"
#include "sak/process_runner.h"
#include "sak/windows_image_servicer.h"
#include "sak/windows_process_job.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QTextStream>
#include <QThreadPool>

#include <algorithm>
#include <exception>
#include <limits>

#include <windows.h>

// ============================================================================
// File-scope regex patterns (kept outside functions for Lizard compatibility)
// ============================================================================

static const QRegularExpression kAria2SpeedPattern(R"(\[DL:(\d+)\])");
static const QRegularExpression kAria2HrSpeedPattern(R"(DL:([0-9.]+)\s*(KiB|MiB|GiB))");
constexpr int kProgressCreateWorkDir = 1;
constexpr int kProgressDownloadManifest = 2;
constexpr int kPercentComplete = 100;
constexpr int kPercentAlmostComplete = 99;
constexpr double kMinimumDisplaySpeedMbps = 0.01;
constexpr int kSecondsPerMinute = 60;
constexpr int kEtaSecondsFieldWidth = 2;
constexpr int kEtaSecondsBase = 10;
constexpr int kAria2SpeedValueCaptureGroup = 1;
constexpr int kAria2SpeedUnitCaptureGroup = 2;
constexpr int kImageIndexCaptureGroup = 1;
constexpr int kImageCountCaptureGroup = 2;
constexpr qint64 kSmallAria2FileThresholdBytes = 5 * sak::kBytesPerMB;
constexpr int kAria2PartialSuccessExitCode = 7;
constexpr int kAria2ErrorPreviewChars = 500;
constexpr int kConverterStartedProgressDelta = 1;
constexpr int kConverterProgressBaseApplyImage = 5;
constexpr int kConverterProgressWeightApplyImage = 45;
constexpr int kConverterProgressBasePrepareFiles = 50;
constexpr int kConverterProgressWeightPrepareFiles = 40;
constexpr int kConverterProgressBaseCreateIso = 90;
constexpr int kConverterProgressWeightCreateIso = 9;
constexpr int kConverterHeuristicImageBase = 20;
constexpr int kConverterHeuristicImageWeight = 30;
constexpr int kConverterHeuristicMetadataProgress = 5;
constexpr int kConverterHeuristicApplyImageProgress = 45;
constexpr int kConverterDoneLineMaxChars = 30;
constexpr int kConverterErrorPreviewChars = 2000;

/// Convert a human-readable aria2 speed value+unit to MB/s.
static double convertHrSpeedToMBps(double value, const QString& unit) {
    if (unit == QLatin1String("KiB")) {
        return value / sak::kBytesPerKBf;
    }
    if (unit == QLatin1String("GiB")) {
        return value * sak::kBytesPerKBf;
    }
    return value;  // MiB
}

// aria2 control-file fields are attacker-influenced (uupdump API). A newline in
// url/fileName injects arbitrary aria2 directives; an absolute, drive-qualified,
// or ".."-bearing out= value escapes the UUPs download directory. Reject fail-closed.
static bool isSafeAria2Field(const QString& value) {
    return !value.contains(QLatin1Char('\n')) && !value.contains(QLatin1Char('\r'));
}


static bool isSafeAria2OutName(const QString& name) {
    // The name is a JSON object key from the API, so it can legitimately arrive empty;
    // an empty out= value names no file at all, so refuse it like any other unsafe name.
    if (name.isEmpty() || !isSafeAria2Field(name) || name.startsWith(QLatin1Char('/')) ||
        name.startsWith(QLatin1Char('\\'))) {
        return false;
    }
    constexpr qsizetype kDriveQualifiedMinLength = 2;
    if (name.size() >= kDriveQualifiedMinLength && name.at(1) == QLatin1Char(':')) {
        return false;  // drive-qualified (e.g. C:\...)
    }
    static const QRegularExpression pathSep(QStringLiteral(R"([\\/])"));
    const QStringList segments = name.split(pathSep, Qt::SkipEmptyParts);
    return !segments.contains(QStringLiteral(".."));
}

// A bundled tool is only launched when it exists as a real regular file that is
// NOT a reparse point AND whose fully-resolved path is confined under the resolved
// bundled-tools root with a real path-segment boundary. The resolve goes through a
// handle (BundledToolsManager::isTrustedToolFile): canonicalFilePath, used here
// before, does not resolve a junctioned ancestor in Qt 6, so a planted junction that
// redirected the elevated converter/downloader outside the bundle still passed.
static bool isTrustedBundledExe(const QString& path, const QString& rootDir) {
    return sak::BundledToolsManager::isTrustedToolFile(path, rootDir);
}

// ============================================================================
// Construction / Destruction
// ============================================================================

UupIsoBuilder::UupIsoBuilder(QObject* parent) : QObject(parent) {
    m_progressPollTimer = new QTimer(this);
    m_progressPollTimer->setInterval(sak::kTimerProgressPollMs);
    connect(m_progressPollTimer, &QTimer::timeout, this, &UupIsoBuilder::onProgressPollTimer);
}

UupIsoBuilder::~UupIsoBuilder() {
    // A destructor must not throw (only an allocation can fail here). What the build started runs
    // in its own Job, which the program's end still closes.
    try {
        cancel();
    } catch (const std::exception& error) {
        sak::logError("Windows ISO build: canceling at teardown failed: {}", error.what());
    } catch (...) {
        sak::logError("Windows ISO build: canceling at teardown failed (non-standard exception)");
    }
}

// ============================================================================
// Public API
// ============================================================================

std::optional<qint64> UupIsoBuilder::computeTotalDownloadBytes(
    const QList<UupDumpApi::FileInfo>& files) {
    qint64 total = 0;
    for (const auto& file : files) {
        if (file.size < 0) {
            return std::nullopt;  // Negative metadata size -> fail closed.
        }
        if (total > std::numeric_limits<qint64>::max() - file.size) {
            return std::nullopt;  // Summation would overflow qint64 -> fail closed.
        }
        total += file.size;
    }
    return total;
}

QString UupIsoBuilder::refusalToStart(const BuildRequest& request) {
    return refusalToStart(request, sak::app_paths::sessionTempDirectory());
}

QString UupIsoBuilder::refusalToStart(const BuildRequest& request, const QString& run_folder) {
    // The ISO destination and the converter's -l argument are both required: an empty
    // path would promote the finished image onto a meaningless location and an empty
    // language would hand the converter a blank -l value.
    if (request.files.isEmpty()) {
        return "No UUP files were provided; cannot start a build";
    }
    if (request.output_iso_path.isEmpty()) {
        return "No output ISO path was provided; cannot start a build";
    }
    if (request.lang.isEmpty()) {
        return "No language was provided; cannot start a build";
    }
    // The finished ISO is checked against the build that was chosen; without it there is nothing
    // to check against, so nothing is downloaded.
    const auto build = sak::windows_image::parseBuild(request.expected_build);
    if (!build) {
        return "UUP dump did not say which build this file set is (\"" + request.expected_build +
               "\"), so the finished ISO could not be checked against it. Nothing was downloaded.";
    }
    // A host DISM older than the image (a Windows 10 host and a 24H2 image) is not refused here:
    // servicing then runs the DISM of the build itself (windows_image::serviceIso).
    // Everything a build makes is in this run's folder in the program's data folder
    // (data\temp\run-*), never the PC's own temporary folder: without it, nothing starts.
    if (run_folder.isEmpty()) {
        return "S.A.K.'s run folder in its data folder is not set up, so nothing can be "
               "downloaded or built.";
    }
    // The converter's virtual disk and the mounted images need NTFS (a flash drive is often FAT32
    // or exFAT): refused here, not an hour into the build.
    if (const QString refusal = sak::windows_image::fileSystemRefusal(
            QString::fromLatin1(QStorageInfo(run_folder).fileSystemType()));
        !refusal.isEmpty()) {
        return refusal;
    }
    // A set with updates is serviced in a mounted image, which needs a short enough path: refused
    // here, before an hour of download and conversion, when the program's folder is too deep.
    const bool updates = std::ranges::any_of(request.files, [](const auto& f) {
        return f.fileName.endsWith(QStringLiteral(".msu"), Qt::CaseInsensitive);
    });
    if (updates) {
        // The image is mounted directly in data\temp (the run folder's parent), not inside it.
        return sak::windows_image::mountPathRefusal(QFileInfo(run_folder).absolutePath());
    }
    return {};
}

void UupIsoBuilder::startBuild(const BuildRequest& request) {
    if (isRunning()) {
        Q_EMIT buildError("A build is already in progress");
        return;
    }
    if (const QString refusal = refusalToStart(request); !refusal.isEmpty()) {
        Q_EMIT buildError(refusal);
        return;
    }
    m_expected_build = request.expected_build;
    m_servicing_cancel = std::make_shared<std::atomic<bool>>(false);

    m_cancelled = false;
    m_files = request.files;
    m_outputIsoPath = request.output_iso_path;
    m_edition = request.edition;
    m_lang = request.lang;
    m_updateId = request.update_id;
    m_downloadPercent = 0;
    m_conversionPercent = 0;
    m_currentSpeedMBps = 0.0;
    m_downloadedBytes = 0;
    m_allFilesAlreadyDownloaded = false;
    m_converterOutputTail.clear();
    m_converterErrors.clear();

    // Calculate total download size, rejecting negative or overflowing metadata.
    const std::optional<qint64> total = computeTotalDownloadBytes(m_files);
    if (!total) {
        Q_EMIT buildError(
            "UUP file metadata contains a negative or overflowing size total; refusing to build");
        return;
    }
    m_totalDownloadBytes = *total;

    sak::logInfo("Starting UUP ISO build: " + std::to_string(m_files.size()) + " files, " +
                 sak::formatBytes(m_totalDownloadBytes).toStdString() +
                 " total, edition=" + m_edition.toStdString() + ", lang=" + m_lang.toStdString());

    executePreparation();
}

void UupIsoBuilder::cancel() {
    // The constructor creates m_progressPollTimer and nothing ever resets it.
    Q_ASSERT(m_progressPollTimer);
    // m_updateId is empty until startBuild(); cancel() runs from the dtor of a never-started
    // builder, so asserting it non-empty is wrong. The rest of cancel() does not use m_updateId.
    m_cancelled = true;
    m_servicing_cancel->store(true);
    m_progressPollTimer->stop();

    if (m_aria2Process && m_aria2Process->state() != QProcess::NotRunning) {
        m_aria2Process->kill();
    }
    if (m_converterProcess && m_converterProcess->state() != QProcess::NotRunning) {
        m_converterProcess->kill();
    }

    // A killed process still delivers finished()/errorOccurred() from the event loop
    // later. startBuild() clears m_cancelled, so a late signal belonging to THIS run
    // would otherwise be handled as if it belonged to the NEXT one -- failing or
    // finalizing a healthy restarted build. Cut both processes loose from this object.
    if (m_aria2Process) {
        m_aria2Process->disconnect(this);
    }
    if (m_converterProcess) {
        m_converterProcess->disconnect(this);
    }
    releaseConversionRecord();
    // The half-written ISO goes with the build. A killed converter can hold it for a moment; then
    // the next build, or the run folder's own removal at exit, takes it.
    discardIsoWorkDir();

    if (m_phase != Phase::Idle && m_phase != Phase::Completed) {
        m_phase = Phase::Failed;
        Q_EMIT phaseChanged(Phase::Failed, "Build canceled by user");
    }
}

// ============================================================================
// Tool Path Resolution
// ============================================================================

QString UupIsoBuilder::findAria2Path() const {
    auto& tools = sak::BundledToolsManager::instance();
    const QString path = tools.toolPath("uup", "aria2c.exe");
    if (isTrustedBundledExe(path, tools.toolsPath())) {
        return path;
    }

    sak::logError("aria2c.exe missing or not a trusted regular file at required bundled path");
    return {};
}

QString UupIsoBuilder::findUupMediaConverterPath() const {
    auto& tools = sak::BundledToolsManager::instance();
    const QString path = tools.toolPath("uup/uupmc", "UUPMediaConverter.exe");
    if (isTrustedBundledExe(path, tools.toolsPath())) {
        return path;
    }

    sak::logWarning(
        "UUPMediaConverter.exe not found at required bundled path. "
        "Run 'powershell -File scripts/bundle_uup_tools.ps1' "
        "to bundle required tools.");
    return {};
}

// ============================================================================
// Phase 1: Preparation
// ============================================================================

void UupIsoBuilder::executePreparation() {
    // startBuild rejects an empty file list before assigning m_files and calling here.
    Q_ASSERT(!m_files.isEmpty());
    m_phase = Phase::PreparingDownload;
    Q_EMIT phaseChanged(Phase::PreparingDownload, "Preparing download environment...");
    Q_EMIT progressUpdated(0, "Validating bundled tools...");

    prepareWorkspace();
    if (m_phase == Phase::Failed || m_cancelled || !checkRoomForBuild()) {
        return;
    }

    downloadPackages();
    if (m_phase == Phase::Failed || m_cancelled) {
        return;
    }

    Q_EMIT progressUpdated(PHASE_PREPARE_WEIGHT, "Preparation complete");
    sak::logInfo("UUP build preparation complete");

    // Proceed to download phase
    executeDownload();
}

std::expected<sak::no_follow::HeldDirectory, QString> UupIsoBuilder::openUupWorkspace(
    const sak::no_follow::HeldDirectory& temp_root, const QString& name) {
    // Elevated (the conversion needs it): SYSTEM and Administrators only.
    const QString sddl = QStringLiteral("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)");
    auto existing = temp_root.child(name, false);
    if (existing) {
        // FAT and exFAT keep no ACLs and hold no links: reuse it, and every downloaded file is
        // hashed again against the UUP hashes before it counts (isFileAlreadyDownloaded).
        if (!sak::no_follow::volumeKeepsAcls(existing->handle()) ||
            sak::no_follow::isProtectedForAdministrators(existing->handle())) {
            return existing;
        }
        sak::logWarning("UUP workspace {} is not one S.A.K. made for itself; starting fresh",
                        existing->path().toStdString());
    }
    // Not ours, a link, or missing: remove what is there (a link as itself) and make it new.
    existing = std::unexpected(QString());
    if (auto removed = sak::no_follow::removeTree(temp_root.filePath(name)); !removed) {
        return std::unexpected(removed.error());
    }
    return temp_root.createChild(name, sddl);
}

void UupIsoBuilder::prepareWorkspace() {
    // ---- Validate required tools ----
    const QString aria2Path = findAria2Path();
    if (aria2Path.isEmpty()) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            "aria2c.exe not found in bundled tools. "
            "Run scripts/bundle_uup_tools.ps1 and rebuild the application.");
        return;
    }
    sak::logInfo("Found aria2c: " + aria2Path.toStdString());

    // ---- Create work directory (deterministic name for resume support) ----
    Q_EMIT progressUpdated(kProgressCreateWorkDir, "Creating work directory...");

    auto temp_root = sak::app_paths::openDataSubdirectory(QStringLiteral("temp"));
    if (!temp_root) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            QString("Failed to open the temporary folder: %1").arg(temp_root.error()));
        return;
    }
    const QString tempBase = temp_root->path();
    if (!m_updateId.isEmpty()) {
        const QString resumeKey = m_updateId + "|" + m_lang + "|" + m_edition.toLower();
        const QString shortHash = QString::fromLatin1(
            QCryptographicHash::hash(resumeKey.toUtf8(), QCryptographicHash::Md5).toHex().left(12));
        m_workDir = QDir(tempBase).filePath(QString("sak_uup_%1").arg(shortHash));
    } else {
        const QString timestamp = QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss");
        m_workDir = QDir(tempBase).filePath(QString("sak_uup_%1").arg(timestamp));
    }

    // Security brief 4a: the workspace keeps its deterministic name so a download can resume, but
    // it is reused only when it is ours (openUupWorkspace) and is held for the whole build.
    auto workspace = openUupWorkspace(*temp_root, QFileInfo(m_workDir).fileName());
    if (!workspace) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(QString("Failed to create work directory: %1").arg(workspace.error()));
        return;
    }
    if (auto uups = workspace->child(QStringLiteral("UUPs"), true); !uups) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(QString("Failed to create the UUPs folder: %1").arg(uups.error()));
        return;
    }
    m_workspace = std::make_unique<sak::no_follow::HeldDirectory>(std::move(*workspace));
    m_workDir = m_workspace->path();

    checkResumedDownloads();

    sak::logInfo("Work directory created: " + m_workDir.toStdString());
}

void UupIsoBuilder::checkResumedDownloads() {
    // prepareWorkspace assigns m_workDir and only calls here once mkpath has succeeded.
    Q_ASSERT(!m_workDir.isEmpty());
    const QDir workDir(m_workDir);
    const QString downloadDir = workDir.filePath("UUPs");
    const QDir dlDir(downloadDir);

    if (!dlDir.exists()) {
        return;
    }

    int existingFiles = 0;
    qint64 existingBytes = 0;
    QDirIterator existingIt(dlDir.absolutePath(), QDir::Files);
    while (existingIt.hasNext()) {
        existingIt.next();
        if (existingIt.fileName().endsWith(".aria2")) {
            continue;
        }
        existingFiles++;
        existingBytes += existingIt.fileInfo().size();
    }

    if (existingFiles <= 0) {
        return;
    }

    sak::logInfo("Resuming download -- found " + std::to_string(existingFiles) +
                 " existing files (" + sak::formatBytes(existingBytes).toStdString() +
                 ") in work directory");
    Q_EMIT progressUpdated(kProgressCreateWorkDir,
                           QString("Resuming download \u2014 %1 already present (%2)")
                               .arg(sak::countOf(existingFiles, tr("file"), tr("files")),
                                    sak::formatBytes(existingBytes)));
}

void UupIsoBuilder::downloadPackages() {
    const QDir workDir(m_workDir);

    // ---- Generate aria2c input file ----
    Q_EMIT progressUpdated(kProgressDownloadManifest, "Generating download manifest...");

    const QString aria2InputPath = workDir.filePath("aria2_script.txt");
    if (!generateAria2InputFile(aria2InputPath)) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("Failed to generate aria2c download manifest");
        return;
    }

    // Check if the aria2 input file is empty (all files already downloaded)
    const QFileInfo aria2FileInfo(aria2InputPath);
    m_allFilesAlreadyDownloaded = (aria2FileInfo.size() == 0);
}

bool UupIsoBuilder::isFileAlreadyDownloaded(const UupDumpApi::FileInfo& fileInfo,
                                            const QString& downloadDir) const {
    const QString filePath = QDir(downloadDir).filePath(fileInfo.fileName);
    const QFileInfo localFile(filePath);
    if (!localFile.exists() || !localFile.isFile()) {
        return false;
    }

    // Size check -- must match expected size (if known)
    if (fileInfo.size > 0 && localFile.size() != fileInfo.size) {
        return false;
    }

    // The size alone never makes a file "verified". An entry with no checksum compares unequal
    // here, and writeAria2Entry then refuses it.
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    QCryptographicHash hasher(QCryptographicHash::Sha256);
    if (!hasher.addData(&file)) {
        return false;
    }
    return QString::fromLatin1(hasher.result().toHex()) == fileInfo.sha256.toLower();
}

bool UupIsoBuilder::writeAria2Entry(QTextStream& stream, const UupDumpApi::FileInfo& fileInfo) {
    // generateAria2InputFile skips any entry with an empty URL before calling here.
    Q_ASSERT(!fileInfo.url.isEmpty());
    // Microsoft's CDN answers over plain HTTP, so the checksum is the one thing that says a file
    // is the one Microsoft published: no entry is written without it.
    if (!isSafeAria2Field(fileInfo.url) || !UupDumpApi::isValidSha256(fileInfo.sha256) ||
        !isSafeAria2OutName(fileInfo.fileName)) {
        sak::logError("Rejected UUP file entry with unsafe aria2 url/out/checksum field");
        return false;
    }
    stream << fileInfo.url << "\n";
    stream << "  out=" << fileInfo.fileName << "\n";

    stream << "  checksum=sha-256=" << fileInfo.sha256 << "\n";

    // Smaller files don't benefit from many connections; save slots for large files
    if (fileInfo.size > 0 && fileInfo.size < kSmallAria2FileThresholdBytes) {
        stream << "  split=" << sak::kAria2SingleSplit << "\n";
        stream << "  max-connection-per-server=" << sak::kAria2SingleConn << "\n";
    }

    stream << "\n";
    return true;
}

bool UupIsoBuilder::generateAria2InputFile(const QString& outputPath) {
    // prepareWorkspace assigned m_workDir before the pipeline reached downloadPackages.
    Q_ASSERT(!m_workDir.isEmpty());
    QFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }

    QTextStream stream(&file);
    int validFiles = 0;
    int skippedFiles = 0;
    qint64 skippedBytes = 0;
    const QString downloadDir = QDir(m_workDir).filePath("UUPs");

    for (const auto& fileInfo : m_files) {
        if (fileInfo.url.isEmpty()) {
            sak::logWarning("Skipping file with empty URL: " + fileInfo.fileName.toStdString());
            continue;
        }

        if (isFileAlreadyDownloaded(fileInfo, downloadDir)) {
            skippedFiles++;
            skippedBytes += fileInfo.size;
            sak::logInfo("Already downloaded (verified): " + fileInfo.fileName.toStdString());
            continue;
        }

        if (!writeAria2Entry(stream, fileInfo)) {
            file.close();
            sak::logError(
                "UUP download-list generation aborted: a file entry has no valid SHA-256 or an "
                "unsafe name or address");
            return false;
        }
        validFiles++;
    }

    file.close();
    logAria2SkippedFiles(skippedFiles, skippedBytes);

    sak::logInfo("Generated aria2c input file: " + std::to_string(validFiles) +
                 " files to download, " + std::to_string(skippedFiles) + " already complete");

    return (validFiles > 0) || (skippedFiles > 0);
}

void UupIsoBuilder::logAria2SkippedFiles(int skippedFiles, qint64 skippedBytes) {
    // Both are accumulators the only caller starts at 0 and only increments, and
    // startBuild already rejected negative file sizes via computeTotalDownloadBytes.
    Q_ASSERT(skippedFiles >= 0);
    Q_ASSERT(skippedBytes >= 0);
    if (skippedFiles <= 0) {
        return;
    }
    sak::logInfo("Resume: skipped " + std::to_string(skippedFiles) + " already-downloaded files (" +
                 sak::formatBytes(skippedBytes).toStdString() + ")");
    Q_EMIT progressUpdated(kProgressDownloadManifest,
                           QString("Skipped %1 already-downloaded files (%2)")
                               .arg(skippedFiles)
                               .arg(sak::formatBytes(skippedBytes)));
}

// ============================================================================
// Phase 2: Download via aria2c
// ============================================================================

void UupIsoBuilder::executeDownload() {
    if (m_cancelled) {
        return;
    }
    // prepareWorkspace assigned m_workDir; the constructor created the poll timer.
    Q_ASSERT(!m_workDir.isEmpty());
    Q_ASSERT(m_progressPollTimer);

    m_phase = Phase::DownloadingFiles;
    Q_EMIT phaseChanged(Phase::DownloadingFiles, "Downloading Windows UUP files...");
    m_phaseTimer.start();

    // If all files were already downloaded and verified, skip aria2c entirely
    if (m_allFilesAlreadyDownloaded) {
        sak::logInfo("All UUP files already present -- skipping download phase");
        Q_EMIT progressUpdated(PHASE_PREPARE_WEIGHT + PHASE_DOWNLOAD_WEIGHT,
                               "All files already downloaded -- proceeding to conversion");
        executeConversion();
        return;
    }

    // Hold aria2c.exe from this check until this function returns, after it has started: nobody can
    // replace or rename it, or a folder above it, and it starts from the real path the hold names.
    auto aria2_hold = sak::no_follow::holdFileWithinRoot(
        findAria2Path(), sak::BundledToolsManager::instance().toolsPath());
    if (!aria2_hold) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("aria2c.exe refused: " + aria2_hold.error());
        return;
    }
    const QString aria2_path = aria2_hold->path;
    const QString inputFile = QDir(m_workDir).filePath("aria2_script.txt");
    const QString downloadDir = QDir(m_workDir).filePath("UUPs");

    m_aria2Process = std::make_unique<QProcess>(this);
    m_aria2Process->setProcessChannelMode(QProcess::MergedChannels);

    connect(m_aria2Process.get(),
            &QProcess::readyReadStandardOutput,
            this,
            &UupIsoBuilder::onAria2ReadyRead);
    connect(m_aria2Process.get(),
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this,
            &UupIsoBuilder::onAria2Finished);
    connect(m_aria2Process.get(), &QProcess::started, this, [this]() {
        if (!m_cancelled && m_phase == Phase::DownloadingFiles) {
            m_progressPollTimer->start();
        }
    });
    connect(
        m_aria2Process.get(), &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart && m_phase == Phase::DownloadingFiles) {
                m_phase = Phase::Failed;
                Q_EMIT buildError("Failed to start aria2c: " + m_aria2Process->errorString());
            }
        });

    const QStringList args = buildAria2Arguments(inputFile, downloadDir);

    sak::logInfo("Starting aria2c download: " + aria2_path.toStdString());
    startContained(*m_aria2Process, aria2_path, args, m_workDir);
}

void UupIsoBuilder::startContained(QProcess& process,
                                   const QString& program,
                                   const QStringList& args,
                                   const QString& working_directory) {
    auto contained = sak::ContainedProcessJob::containBeforeStart(process);
    if (contained) {
        // W-D9: named here, never inherited (this process's own is the run folder's webwd at times,
        // W-D7).
        process.setWorkingDirectory(working_directory);
        process.start(program, args);
        // A FailedToStart is reported by the process's own errorOccurred handler.
        const bool started = process.waitForStarted(sak::kTimeoutProcessStartMs);
        contained = sak::ContainedProcessJob::completeAfterStart(process, started);
    }
    if (contained) {
        return;
    }
    // completeAfterStart has killed a program it could not prove contained: its late finished()
    // must not be read as this build's result.
    process.disconnect(this);
    m_progressPollTimer->stop();
    m_phase = Phase::Failed;
    const QString message = QStringLiteral("%1 was not started inside its Job: %2")
                                .arg(QFileInfo(program).fileName(), contained.error());
    sak::logError(message.toStdString());
    Q_EMIT buildError(message);
}

QStringList UupIsoBuilder::buildAria2Arguments(const QString& inputFile,
                                               const QString& downloadDir) const {
    return {"--input-file=" + inputFile,
            "--dir=" + downloadDir,
            // -- User-Agent (critical: Microsoft CDN may block aria2c UA) --
            QStringLiteral("--user-agent=Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                           "AppleWebKit/537.36 (KHTML, like Gecko) "
                           "Chrome/131.0.0.0 Safari/537.36"),
            // -- Parallelism --
            "--max-connection-per-server=" + QString::number(sak::kAria2MaxConnsPerServer),
            "--split=" + QString::number(sak::kAria2Split),
            "--min-split-size=1M",
            "--max-concurrent-downloads=" + QString::number(sak::kMaxConcurrentScrape),
            // -- Resumability & integrity --
            "--continue=true",
            "--check-integrity=true",
            "--auto-file-renaming=false",
            "--allow-overwrite=true",
            // -- Performance tuning --
            "--file-allocation=none",
            "--disk-cache=64M",
            "--optimize-concurrent-downloads=true",
            "--stream-piece-selector=inorder",
            "--piece-length=1M",
            // -- Stall & retry handling --
            "--lowest-speed-limit=50K",
            "--max-tries=" + QString::number(sak::kAria2MaxTries),
            "--retry-wait=" + QString::number(sak::kAria2RetryWaitSec),
            "--connect-timeout=" + QString::number(sak::kAria2ConnectTimeoutSec),
            "--timeout=" + QString::number(sak::kAria2TimeoutSec),
            "--max-file-not-found=3",
            // -- Security --
            "--check-certificate=true",
            // The user's aria2.conf can name programs for aria2c to start, and this runs elevated.
            "--no-conf=true",
            // -- Output formatting --
            "--summary-interval=1",
            "--human-readable=false",
            "--enable-color=false",
            "--console-log-level=notice"};
}

void UupIsoBuilder::onAria2ReadyRead() {
    if (!m_aria2Process) {
        return;
    }

    readAria2Output(QString::fromUtf8(m_aria2Process->readAllStandardOutput()));
}

void UupIsoBuilder::readAria2Output(const QString& output) {
    // aria2c uses \r for in-place progress updates
    const QStringList lines = output.split(QRegularExpression("[\\r\\n]+"), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        parseAria2Progress(line.trimmed());
    }
}

void UupIsoBuilder::parseAria2Progress(const QString& line) {
    if (line.isEmpty()) {
        return;
    }

    // Parse download speed: [DL:12345678] (bytes/sec with --human-readable=false)
    const QRegularExpressionMatch speedMatch = kAria2SpeedPattern.match(line);
    if (speedMatch.hasMatch()) {
        const qint64 bytesPerSec = speedMatch.captured(1).toLongLong();
        m_currentSpeedMBps = static_cast<double>(bytesPerSec) / sak::kBytesPerMBf;
        Q_EMIT speedUpdated(m_currentSpeedMBps);
    }

    // Parse human-readable speed: DL:50MiB or DL:1.2GiB
    if (!speedMatch.hasMatch()) {
        const QRegularExpressionMatch hrMatch = kAria2HrSpeedPattern.match(line);
        if (hrMatch.hasMatch()) {
            m_currentSpeedMBps =
                convertHrSpeedToMBps(hrMatch.captured(kAria2SpeedValueCaptureGroup).toDouble(),
                                     hrMatch.captured(kAria2SpeedUnitCaptureGroup));
            Q_EMIT speedUpdated(m_currentSpeedMBps);
        }
    }

    // Log significant aria2c messages
    if (line.contains("Download complete:", Qt::CaseInsensitive)) {
        sak::logInfo("aria2c: " + line.toStdString());
    }

    // Detect errors
    if (line.contains("Exception caught", Qt::CaseInsensitive) ||
        (line.contains("error", Qt::CaseInsensitive) &&
         line.contains("code=", Qt::CaseInsensitive) &&
         !line.contains("code=0", Qt::CaseInsensitive))) {
        sak::logWarning("aria2c: " + line.toStdString());
    }
}

void UupIsoBuilder::onProgressPollTimer() {
    if (m_phase == Phase::DownloadingFiles && m_totalDownloadBytes > 0) {
        pollDownloadProgress();
    } else if (m_phase == Phase::ConvertingToISO) {
        pollConversionProgress();
    }
}

void UupIsoBuilder::pollDownloadProgress() {
    // onProgressPollTimer routes here only while m_totalDownloadBytes > 0 (the divisor
    // below), and prepareWorkspace assigned m_workDir before this phase began.
    Q_ASSERT(!m_workDir.isEmpty());
    Q_ASSERT(m_totalDownloadBytes > 0);
    // Scan download directory to compute actual overall progress
    const QString downloadDir = QDir(m_workDir).filePath("UUPs");
    const QDir dir(downloadDir);
    qint64 totalDownloaded = 0;

    QDirIterator it(dir.absolutePath(), QDir::Files);
    while (it.hasNext()) {
        it.next();
        totalDownloaded += it.fileInfo().size();
    }

    m_downloadedBytes = totalDownloaded;
    m_downloadPercent =
        static_cast<int>((totalDownloaded * kPercentComplete) / m_totalDownloadBytes);
    m_downloadPercent = std::min(m_downloadPercent, kPercentComplete);

    // Build progress detail string
    QString detail = QString("Downloaded %1 / %2")
                         .arg(sak::formatBytes(totalDownloaded),
                              sak::formatBytes(m_totalDownloadBytes));

    if (m_currentSpeedMBps > kMinimumDisplaySpeedMbps) {
        const double remainingMB = static_cast<double>(m_totalDownloadBytes - totalDownloaded) /
                                   sak::kBytesPerMBf;
        int etaSec = static_cast<int>(remainingMB / m_currentSpeedMBps);
        const int etaMin = etaSec / kSecondsPerMinute;
        etaSec %= kSecondsPerMinute;
        detail += QString(" | %1 MB/s | ETA: %2:%3")
                      .arg(m_currentSpeedMBps, 0, 'f', 1)
                      .arg(etaMin)
                      .arg(etaSec, kEtaSecondsFieldWidth, kEtaSecondsBase, QChar('0'));
    }

    const int overall = PHASE_PREPARE_WEIGHT +
                        (m_downloadPercent * PHASE_DOWNLOAD_WEIGHT / kPercentComplete);
    Q_EMIT downloadBytesUpdated(totalDownloaded, m_totalDownloadBytes);
    Q_EMIT progressUpdated(overall, detail);
}

void UupIsoBuilder::pollConversionProgress() {
    // onProgressPollTimer only reaches here through its ConvertingToISO branch.
    Q_ASSERT(m_phase == Phase::ConvertingToISO);
    // Watchdog: if converter has already exited but finished() was not
    // observed yet, finalize through the normal completion handler.
    if (m_converterProcess && m_converterProcess->state() == QProcess::NotRunning) {
        onConverterFinished(m_converterProcess->exitCode(), m_converterProcess->exitStatus());
        return;
    }

    // During conversion, report the growth of the work file the converter is writing (in the run
    // folder; the user's chosen path gets the ISO only once it is finished and checked).
    const QFileInfo output_iso(m_converter_output_path);
    if (output_iso.exists() && output_iso.size() > 0) {
        const qint64 iso_size = output_iso.size();
        int conversionProgress = m_conversionPercent;
        if (conversionProgress >= kPercentComplete) {
            conversionProgress = kPercentAlmostComplete;
        }
        Q_EMIT progressUpdated(
            PHASE_PREPARE_WEIGHT + PHASE_DOWNLOAD_WEIGHT +
                (conversionProgress * PHASE_CONVERT_WEIGHT / kPercentComplete),
            QString("Building bootable ISO (%1 written)...").arg(sak::formatBytes(iso_size)));
    } else if (m_converterProcess && m_converterProcess->state() == QProcess::Running) {
        int conversionProgress = m_conversionPercent;
        if (conversionProgress >= kPercentComplete) {
            conversionProgress = kPercentAlmostComplete;
        }
        const int overall = PHASE_PREPARE_WEIGHT + PHASE_DOWNLOAD_WEIGHT +
                            (conversionProgress * PHASE_CONVERT_WEIGHT / kPercentComplete);
        Q_EMIT progressUpdated(overall,
                               QString("Building Windows ISO... (%1%)").arg(conversionProgress));
    }
}

void UupIsoBuilder::onAria2Finished(int exitCode, QProcess::ExitStatus exitStatus) {
    // The constructor creates m_progressPollTimer and nothing ever resets it.
    Q_ASSERT(m_progressPollTimer);
    m_progressPollTimer->stop();

    if (m_cancelled) {
        return;
    }

    if (exitStatus == QProcess::CrashExit) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("aria2c crashed unexpectedly during download");
        return;
    }

    if (exitCode != 0 && exitCode != kAria2PartialSuccessExitCode) {
        m_phase = Phase::Failed;
        QString errorDetail;
        if (m_aria2Process) {
            errorDetail = QString::fromUtf8(m_aria2Process->readAllStandardOutput())
                              .right(kAria2ErrorPreviewChars);
        }
        Q_EMIT buildError(
            QString("Download failed (aria2c exit code %1). %2").arg(exitCode).arg(errorDetail));
        return;
    }

    if (exitCode == kAria2PartialSuccessExitCode) {
        sak::logWarning("aria2c: some downloads may be incomplete (exit code 7)");
    }

    // Verify EVERY expected UUP file is present and complete -- aria2 exit 7 means
    // some downloads failed, and a missing/truncated file would build a broken ISO.
    const QString downloadDir = QDir(m_workDir).filePath("UUPs");
    const QStringList missing = missingFiles(m_files, downloadDir);
    if (!missing.isEmpty()) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(QString("Download incomplete: %1 of %2 UUP files are missing or "
                                  "truncated (e.g. %3). Cannot build an ISO from a partial set; "
                                  "check the network connection and retry.")
                              .arg(missing.size())
                              .arg(m_files.size())
                              .arg(missing.first()));
        return;
    }

    m_downloadPercent = kPercentComplete;
    sak::logInfo("UUP file download complete: " + std::to_string(m_files.size()) + " files");

    Q_EMIT progressUpdated(PHASE_PREPARE_WEIGHT + PHASE_DOWNLOAD_WEIGHT,
                           "Download complete. Starting conversion...");

    executeConversion();
}

// ============================================================================
// Phase 3: UUP -> ISO Conversion
// ============================================================================

bool UupIsoBuilder::prepareConversionEnvironment(QString& uupsDir,
                                                 QString& nativeConversionTempDir,
                                                 QString& outputIsoPath,
                                                 QString& uupMediaConverter) {
    if (!sak::ElevationManager::isElevated()) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            "Conversion requires elevated privileges (Administrator). "
            "The UUP converter mounts a virtual disk to service the Windows images "
            "with DISM (it cleans the setup boot image and builds the upgrade "
            "editions there), and Windows allows that only to an administrator. "
            "Restart S.A.K. Utility as Administrator and try again.");
        return false;
    }

    // Native-separator path to the UUPs download folder.
    uupsDir = QDir::toNativeSeparators(QDir(m_workDir).filePath("UUPs"));
    const QString conversionTempDir = QDir(m_workDir).filePath("c");
    // A virtual disk the converter of a killed S.A.K. left attached holds its file in that folder,
    // so the folder could not be cleared: detached first, only if its run is gone.
    (void)sak::app_paths::detachStaleRunVirtualDisks();
    if (!ensureCleanConversionTempDir(conversionTempDir)) {
        return false;
    }
    nativeConversionTempDir = QDir::toNativeSeparators(conversionTempDir);

    uupMediaConverter = findUupMediaConverterPath();
    const QString finalIso =
        QDir::toNativeSeparators(QFileInfo(m_outputIsoPath).absoluteFilePath());
    if (!QFileInfo::exists(uupMediaConverter)) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            "UUPMediaConverter.exe was not found in bundled tools. "
            "Run scripts/bundle_uup_tools.ps1 and rebuild.");
        return false;
    }

    // Ensure destination directory exists before converter starts.
    const QFileInfo outputInfo(finalIso);
    if (!QDir().mkpath(outputInfo.absolutePath())) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("Failed to create output directory: " + outputInfo.absolutePath());
        return false;
    }

    return prepareIsoWorkFile(finalIso, outputIsoPath);
}

bool UupIsoBuilder::ensureCleanConversionTempDir(const QString& conversionTempDir) {
    // Inside the held workspace, never through a link: a stale one is removed without following
    // anything in it, and the new one is opened strictly.
    Q_ASSERT(m_workspace);
    const QString name = QFileInfo(conversionTempDir).fileName();
    if (auto removed = sak::no_follow::removeTree(m_workspace->filePath(name)); !removed) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("Failed to remove stale conversion temp directory: " + removed.error());
        return false;
    }
    if (auto created = m_workspace->child(name, true); !created) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("Failed to create conversion temp directory: " + created.error());
        return false;
    }
    return true;
}

QString UupIsoBuilder::conversionWorkPath(const QString& final_iso_path) {
    // A new folder in the run folder (data\temp\run-*), named for this build only: the converter
    // never writes beside the user's file, so a failed or aborted conversion leaves nothing there.
    return QDir(sak::OfflineDeploymentWorker::newWorkDirPath(QStringLiteral("uup-iso")))
        .filePath(QFileInfo(final_iso_path).fileName());
}

bool UupIsoBuilder::prepareIsoWorkFile(const QString& final_iso, QString& output_iso_path) {
    discardIsoWorkDir();  // a previous build's, if it was canceled before it could clean up
    const QString work_iso = conversionWorkPath(final_iso);
    const QString work_dir = QFileInfo(work_iso).absolutePath();
    if (!QDir().mkdir(work_dir)) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("Failed to create the ISO work folder: " +
                          QDir::toNativeSeparators(work_dir));
        return false;
    }
    m_iso_work_dir = work_dir;
    output_iso_path = QDir::toNativeSeparators(work_iso);
    m_converter_output_path = output_iso_path;
    return true;
}

void UupIsoBuilder::releaseConversionRecord() {
    if (m_conversion_record.isEmpty()) {
        return;
    }
    sak::app_paths::releaseRunVirtualDiskUse(m_conversion_record);
    m_conversion_record.clear();
}

void UupIsoBuilder::discardIsoWorkDir() {
    if (m_iso_work_dir.isEmpty()) {
        return;
    }
    if (auto removed = sak::no_follow::removeTree(m_iso_work_dir); !removed) {
        sak::logWarning("Could not remove the ISO work folder: " + removed.error().toStdString());
    }
    m_iso_work_dir.clear();
}

void UupIsoBuilder::connectConverterSignals() {
    // executeConversion make_unique's m_converterProcess on the line before this call;
    // m_progressPollTimer comes from the constructor.
    Q_ASSERT(m_converterProcess);
    Q_ASSERT(m_progressPollTimer);
    connect(m_converterProcess.get(),
            &QProcess::readyReadStandardOutput,
            this,
            &UupIsoBuilder::onConverterReadyRead);
    connect(m_converterProcess.get(),
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this,
            &UupIsoBuilder::onConverterFinished);
    connect(m_converterProcess.get(), &QProcess::started, this, [this]() {
        sak::logInfo("UUPMediaConverter process started");
        Q_EMIT progressUpdated(PHASE_PREPARE_WEIGHT + PHASE_DOWNLOAD_WEIGHT +
                                   kConverterStartedProgressDelta,
                               "UUP conversion started...");
        m_progressPollTimer->start();
    });
    connect(m_converterProcess.get(),
            &QProcess::errorOccurred,
            this,
            [this](QProcess::ProcessError error) {
                QString errorText;
                switch (error) {
                case QProcess::FailedToStart:
                    errorText = "converter failed to start";
                    break;
                case QProcess::Crashed:
                    errorText = "converter process crashed";
                    break;
                case QProcess::Timedout:
                    errorText = "converter process timed out";
                    break;
                case QProcess::WriteError:
                    errorText = "converter process write error";
                    break;
                case QProcess::ReadError:
                    errorText = "converter process read error";
                    break;
                case QProcess::UnknownError:
                default:
                    errorText = "converter process reported an unspecified QProcess error";
                    break;
                }
                sak::logError("UUPMediaConverter error: " + errorText.toStdString() + " - " +
                              m_converterProcess->errorString().toStdString());
                if (error == QProcess::FailedToStart) {
                    // finished() will NOT fire when the process never starts, so we
                    // must emit a terminal failure here or the build hangs forever.
                    releaseConversionRecord();
                    m_phase = Phase::Failed;
                    Q_EMIT buildError("UUP converter failed to start: " + errorText);
                    return;
                }
                // Other runtime errors (crash/timeout) are followed by finished(),
                // which reports the terminal failure; keep this non-terminal.
                Q_EMIT progressUpdated(PHASE_PREPARE_WEIGHT + PHASE_DOWNLOAD_WEIGHT,
                                       "Converter runtime error: " + errorText);
            });
}

void UupIsoBuilder::executeConversion() {
    if (m_cancelled) {
        return;
    }
    // prepareWorkspace assigned m_workDir before the pipeline reached this phase.
    Q_ASSERT(!m_workDir.isEmpty());

    m_phase = Phase::ConvertingToISO;
    Q_EMIT phaseChanged(Phase::ConvertingToISO, "Converting UUP files to bootable ISO...");
    m_phaseTimer.start();
    m_conversionPercent = 0;

    QString uupsDir, nativeConversionTempDir, outputIsoPath, uupMediaConverter;
    if (!prepareConversionEnvironment(
            uupsDir, nativeConversionTempDir, outputIsoPath, uupMediaConverter)) {
        return;
    }
    // Held until this function returns, after the converter has started (see executeDownload).
    auto converter_hold = sak::no_follow::holdFileWithinRoot(
        uupMediaConverter, sak::BundledToolsManager::instance().toolsPath());
    if (!converter_hold) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("UUPMediaConverter.exe refused: " + converter_hold.error());
        return;
    }
    uupMediaConverter = converter_hold->path;

    m_converterProcess = std::make_unique<QProcess>(this);
    m_converterProcess->setProcessChannelMode(QProcess::MergedChannels);

    connectConverterSignals();

    // Set environment for non-interactive execution
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("UUP_AUTOMATIC", "1");
    m_converterProcess->setProcessEnvironment(env);

    // UUPMediaConverter desktop-convert -u <UUPs> -i <ISO> -l <lang> -e <edition>
    QStringList args;
    args << "desktop-convert"
         << "-u" << uupsDir << "-i" << outputIsoPath << "-l" << m_lang << "-t"
         << nativeConversionTempDir << "--no-key-prompt";
    // One edition: the converter builds only it. Several (joined with ';'): it builds every edition
    // it can, and servicing keeps only the chosen ones (windows_image::imagesToRemove).
    if (!m_edition.isEmpty() && !m_edition.contains(QLatin1Char(';'))) {
        args << "-e" << m_edition;
    }

    // Recorded before the converter can attach its disk, so a later start knows whose it is.
    const QString workspace_name = QFileInfo(m_workDir).fileName();
    if (auto recorded = sak::app_paths::recordRunVirtualDiskUse(workspace_name); !recorded) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("Could not prepare the conversion: " + recorded.error());
        return;
    }
    m_conversion_record = workspace_name;

    sak::logInfo("Starting UUPMediaConverter: " + uupMediaConverter.toStdString() +
                 " desktop-convert -u \"" + uupsDir.toStdString() + "\" -i \"" +
                 outputIsoPath.toStdString() + "\" -l " + m_lang.toStdString());
    startContained(
        *m_converterProcess, uupMediaConverter, args, QFileInfo(uupMediaConverter).absolutePath());
}

void UupIsoBuilder::onConverterReadyRead() {
    if (!m_converterProcess) {
        return;
    }

    readConverterOutput(QString::fromUtf8(m_converterProcess->readAllStandardOutput()));
}

void UupIsoBuilder::readConverterOutput(const QString& output) {
    if (!output.isEmpty()) {
        m_converterOutputTail += output;
        constexpr int kMaxTailChars = 16'000;
        if (m_converterOutputTail.size() > kMaxTailChars) {
            m_converterOutputTail = m_converterOutputTail.right(kMaxTailChars);
        }
    }

    const QStringList lines = output.split(QRegularExpression("[\\r\\n]+"), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        parseConverterProgress(trimmed);
    }
}

void UupIsoBuilder::parseConverterProgress(const QString& line) {
    if (line.isEmpty()) {
        return;
    }

    sak::logDebug("Converter: " + line.toStdString());

    bool hasPercent = false;
    QString detail;

    // Try stage-tagged percentages first, then heuristic progress patterns.
    if (!parseConverterStagePercent(line, hasPercent, detail)) {
        parseConverterProgressPatterns(line, hasPercent, detail);
    }

    if (detail.isEmpty() && hasPercent) {
        int visiblePercent = m_conversionPercent;
        if (visiblePercent >= kPercentComplete) {
            visiblePercent = kPercentAlmostComplete;
        }
        detail = QString("Building Windows ISO... (%1%)").arg(visiblePercent);
    }

    collectConverterError(line);

    if (!detail.isEmpty()) {
        int conversionProgress = m_conversionPercent;
        if (conversionProgress >= kPercentComplete) {
            conversionProgress = kPercentAlmostComplete;
        }
        const int overall = PHASE_PREPARE_WEIGHT + PHASE_DOWNLOAD_WEIGHT +
                            (conversionProgress * PHASE_CONVERT_WEIGHT / kPercentComplete);
        Q_EMIT progressUpdated(overall, detail);
    }
}

void UupIsoBuilder::collectConverterError(const QString& line) {
    // parseConverterProgress, the only caller, returns early on an empty line.
    Q_ASSERT(!line.isEmpty());
    constexpr int kMaxTrackedErrors = 50;

    if (line.contains("error", Qt::CaseInsensitive) &&
        !line.contains("errorlevel", Qt::CaseInsensitive) &&
        !line.contains("if error", Qt::CaseInsensitive)) {
        sak::logWarning("Converter: " + line.toStdString());
        if (m_converterErrors.size() < kMaxTrackedErrors) {
            m_converterErrors.append(line);
        }
    }
}

bool UupIsoBuilder::parseConverterStagePercent(const QString& line,
                                               bool& hasPercent,
                                               QString& detail) {
    static const QRegularExpression stagePercentPattern(
        R"(\[(PreparingFiles|CreatingWindowsInstaller|CreatingISO)\]\[(\d{1,3})%\])",
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch stageMatch = stagePercentPattern.match(line);
    if (!stageMatch.hasMatch()) {
        return false;
    }

    const QString stage = stageMatch.captured(1).toLower();
    const int stagePct = stageMatch.captured(2).toInt();
    int mappedProgress = m_conversionPercent;

    if (stage == "creatingwindowsinstaller") {
        mappedProgress = kConverterProgressBaseApplyImage +
                         (stagePct * kConverterProgressWeightApplyImage / kPercentComplete);
        detail = QString("Applying Windows image (%1%)...").arg(stagePct);
    } else if (stage == "preparingfiles") {
        mappedProgress = kConverterProgressBasePrepareFiles +
                         (stagePct * kConverterProgressWeightPrepareFiles / kPercentComplete);
        detail = QString("Integrating updates and components (%1%)...").arg(stagePct);
    } else if (stage == "creatingiso") {
        mappedProgress = kConverterProgressBaseCreateIso +
                         (stagePct * kConverterProgressWeightCreateIso / kPercentComplete);
        detail = QString("Writing bootable ISO file (%1%)...").arg(stagePct);
    }

    m_conversionPercent = std::max(mappedProgress, m_conversionPercent);
    hasPercent = true;
    return true;
}

void UupIsoBuilder::parseConverterProgressPatterns(const QString& line,
                                                   bool& hasPercent,
                                                   QString& detail) {
    const bool isImageLine = line.contains("Exporting image", Qt::CaseInsensitive) ||
                             line.contains("Applying image", Qt::CaseInsensitive);

    if (isImageLine) {
        static const QRegularExpression imagePattern(R"(image\s+(\d+)\s+of\s+(\d+))",
                                                     QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch imgMatch = imagePattern.match(line);
        if (!imgMatch.hasMatch()) {
            detail = "Preparing Windows installation images...";
            m_conversionPercent = (std::max)(m_conversionPercent, kConverterHeuristicImageBase);
            return;
        }

        detail = QString("Processing Windows image %1 of %2")
                     .arg(imgMatch.captured(kImageIndexCaptureGroup),
                          imgMatch.captured(kImageCountCaptureGroup));
        const int current = imgMatch.captured(kImageIndexCaptureGroup).toInt();
        const int total = imgMatch.captured(kImageCountCaptureGroup).toInt();
        if (total <= 0) {
            return;
        }

        m_conversionPercent = (std::max)(m_conversionPercent,
                                         kConverterHeuristicImageBase +
                                             (current * kConverterHeuristicImageWeight / total));
        hasPercent = true;
        return;
    }

    if (line.contains("[ReadingMetadata]", Qt::CaseInsensitive)) {
        detail = "Analyzing Windows build metadata...";
        m_conversionPercent = (std::max)(m_conversionPercent, kConverterHeuristicMetadataProgress);
        return;
    }

    if (line.contains("[ApplyingImage]", Qt::CaseInsensitive)) {
        detail = "Applying Windows installation image...";
        m_conversionPercent = (std::max)(m_conversionPercent,
                                         kConverterHeuristicApplyImageProgress);
        return;
    }

    if (line.contains("Done", Qt::CaseInsensitive) && line.length() < kConverterDoneLineMaxChars) {
        detail = "Finalizing ISO image...";
        m_conversionPercent = kPercentComplete;
    }
}

QStringList UupIsoBuilder::missingFiles(const QList<UupDumpApi::FileInfo>& expected,
                                        const QString& downloadDir) {
    QStringList missing;
    const QDir dir(downloadDir);
    for (const auto& file : expected) {
        // An unnamed expected entry cannot be checked at all, so it can never be counted
        // as present (fail closed on malformed API metadata).
        if (file.fileName.isEmpty()) {
            missing.append(QStringLiteral("<unnamed UUP file entry>"));
            continue;
        }
        const QFileInfo info(dir.filePath(file.fileName));
        // Must be a real regular file (a directory or a planted link is not the payload),
        // and must match the API-declared size EXACTLY when one was declared: a short file
        // is a truncated partial, a long one is not the artifact aria2 was told to fetch.
        if (!info.exists() || !info.isFile() || info.isSymLink() || info.isJunction() ||
            (file.size > 0 && info.size() != file.size)) {
            missing.append(file.fileName);
        }
    }
    return missing;
}

/// Whether the two ends of the promotion are both real regular files. A link or junction at
/// either end would rename the REDIRECTION instead of the image, publishing an attacker-chosen
/// target as the finished ISO. An absent destination is fine; anything else present is not.
static bool isoPromotionEndsAreRegularFiles(const QString& tempPath, const QString& finalPath) {
    const QFileInfo tempInfo(tempPath);
    if (!tempInfo.isFile() || tempInfo.isSymLink() || tempInfo.isJunction()) {
        return false;
    }
    const QFileInfo finalInfo(finalPath);
    return !finalInfo.exists() ||
           (finalInfo.isFile() && !finalInfo.isSymLink() && !finalInfo.isJunction());
}

std::expected<void, QString> UupIsoBuilder::replaceFinalIso(const QString& temp_path,
                                                            const QString& final_path) {
    if (!isoPromotionEndsAreRegularFiles(temp_path, final_path)) {
        return std::unexpected(
            QStringLiteral("the built ISO or the chosen path is not a regular "
                           "file (a link or a folder)"));
    }
    // One step, never a backup beside the user's file: moved by handle on the same drive (the
    // rename replaces the prior ISO atomically), otherwise copied, read back, and only then given
    // the name. A prior ISO at @p finalPath stays whole until the new one has been proved.
    return sak::no_follow::placeFile(temp_path, final_path, sak::no_follow::Publish::ReplaceName);
}

bool UupIsoBuilder::hasIso9660Signature(const QString& isoPath) {
    QFile file(isoPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    // The Primary Volume Descriptor lives in sector 16 (offset 0x8000); its
    // standard identifier "CD001" begins one byte in, at offset 0x8001.
    constexpr qint64 kPvdSignatureOffset = 0x8001;
    constexpr qint64 kCd001SignatureLength = 5;
    if (!file.seek(kPvdSignatureOffset)) {
        return false;
    }
    return file.read(kCd001SignatureLength) == QByteArrayLiteral("CD001");
}

void UupIsoBuilder::onConverterFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    releaseConversionRecord();
    handleConverterExit(exitCode, exitStatus);
    if (m_phase == Phase::Failed) {
        discardIsoWorkDir();  // a failed build's half-written ISO is not kept in the run folder
    }
}

void UupIsoBuilder::handleConverterExit(int exit_code, QProcess::ExitStatus exit_status) {
    // The constructor creates m_progressPollTimer and nothing ever resets it.
    Q_ASSERT(m_progressPollTimer);
    m_progressPollTimer->stop();

    if (m_cancelled) {
        return;
    }

    // Terminal-state guard against a double invocation: the pollConversionProgress
    // watchdog may already have finalized this build (Completed), or a fatal
    // errorOccurred (e.g. FailedToStart) may already have failed it (Failed),
    // before the queued finished() signal is delivered. Re-entering with the temp
    // ISO already renamed would flip a Completed build to Failure -- so refuse any
    // second, redundant call.
    if (m_phase == Phase::Completed || m_phase == Phase::Failed) {
        return;
    }

    if (exit_status == QProcess::CrashExit) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("Converter process crashed unexpectedly");
        return;
    }

    if (exit_code != 0) {
        m_phase = Phase::Failed;
        QString errorDetail = m_converterOutputTail.trimmed();
        if (errorDetail.isEmpty() && m_converterProcess) {
            errorDetail = QString::fromUtf8(m_converterProcess->readAllStandardOutput()).trimmed();
        }
        if (errorDetail.length() > kConverterErrorPreviewChars) {
            errorDetail = errorDetail.right(kConverterErrorPreviewChars);
        }
        Q_EMIT buildError(
            QString("Converter failed with exit code %1. %2").arg(exit_code).arg(errorDetail));
        return;
    }

    sak::logInfo("UUP converter process exited with code 0");
    finalizeSuccessfulConversion();
}

namespace {

// ISO 9660 / El Torito use 2048-byte logical sectors.
constexpr qint64 kIsoLogicalBlockSize = 2048;
constexpr qint64 kElToritoBootRecordSector = 17;

// El Torito on-disk field offsets/markers (ECMA-167 / "El Torito" bootable-CD spec).
constexpr int kByteBits = 8;                        // bits per byte for LE assembly
constexpr int kLe32Bytes = 4;                       // bytes in a little-endian u32
constexpr int kCatalogPointerOffset = 0x47;         // LE u32 -> boot catalog LBA
constexpr quint8 kBootRecordDescriptorType = 0x00;  // BRVD descriptor type
constexpr int kCd001Length = 5;                     // "CD001" at offset 1
constexpr int kBootSystemIdOffset = 7;              // "EL TORITO SPECIFICATION"
constexpr int kBootSystemIdLength = 23;
constexpr int kBootCatalogEntrySize = 32;           // every catalog entry is 32 bytes
constexpr int kMinCatalogEntries = 2;               // validation entry + >=1 default
constexpr quint8 kValidationEntryHeader = 0x01;     // catalog[0]
constexpr int kValidationKeyOffset1 = 30;           // 0x55 key byte
constexpr int kValidationKeyOffset2 = 31;           // 0xAA key byte
constexpr quint8 kValidationKeyByte1 = 0x55;
constexpr quint8 kValidationKeyByte2 = 0xAA;
constexpr quint8 kBootableIndicator = 0x88;  // entry[0] of a bootable slot

// Little-endian u32 from a raw byte pointer (both-endian ISO fields store the LE
// half first).
quint32 readLe32(const quint8* p) {
    quint32 value = 0;
    for (int i = 0; i < kLe32Bytes; ++i) {
        value |= static_cast<quint32>(p[i]) << (i * kByteBits);
    }
    return value;
}

// Read exactly [length] bytes at [offset] from an open ISO; empty on any short read.
QByteArray readIsoRange(QFile& file, qint64 offset, qint64 length) {
    if (offset < 0 || length <= 0 || !file.seek(offset)) {
        return {};
    }
    const QByteArray bytes = file.read(length);
    return bytes.size() == length ? bytes : QByteArray();
}

// The El Torito Boot Record Volume Descriptor lives in sector 17: type 0x00,
// "CD001", then boot-system identifier "EL TORITO SPECIFICATION". It points (LE u32
// at offset 0x47) to the boot catalog. Returns the catalog LBA, or 0 if absent.
quint32 elToritoCatalogLba(QFile& file) {
    const QByteArray brvd =
        readIsoRange(file, kElToritoBootRecordSector * kIsoLogicalBlockSize, kIsoLogicalBlockSize);
    if (brvd.size() < kIsoLogicalBlockSize) {
        return 0;
    }
    if (static_cast<quint8>(brvd[0]) != kBootRecordDescriptorType ||
        brvd.mid(1, kCd001Length) != QByteArrayLiteral("CD001") ||
        brvd.mid(kBootSystemIdOffset, kBootSystemIdLength) !=
            QByteArrayLiteral("EL TORITO SPECIFICATION")) {
        return 0;
    }
    return readLe32(reinterpret_cast<const quint8*>(brvd.constData()) + kCatalogPointerOffset);
}

// A well-formed boot catalog opens with a validation entry (header 0x01, key bytes
// 0x55 0xAA at offsets 30-31) and carries at least one bootable entry (boot
// indicator 0x88 at a 32-byte-aligned slot: the initial/default entry or a section).
bool bootCatalogHasBootableEntry(const QByteArray& catalog) {
    if (catalog.size() < kMinCatalogEntries * kBootCatalogEntrySize) {
        return false;
    }
    const auto* p = reinterpret_cast<const quint8*>(catalog.constData());
    if (p[0] != kValidationEntryHeader || p[kValidationKeyOffset1] != kValidationKeyByte1 ||
        p[kValidationKeyOffset2] != kValidationKeyByte2) {
        return false;
    }
    for (int off = kBootCatalogEntrySize; off + kBootCatalogEntrySize <= catalog.size();
         off += kBootCatalogEntrySize) {
        if (p[off] == kBootableIndicator) {
            return true;
        }
    }
    return false;
}

// True only if [isoPath] carries a structurally valid, bootable El Torito catalog.
// Rejects a zero-exit converter output that is CD001-bearing but not bootable (its
// USB would not boot). It deliberately does NOT parse the file tree for install.wim/
// esd: real Windows/UUP ISOs store that payload in UDF, not ISO 9660 or Joliet, so a
// directory-tree parse would false-reject every genuine Windows ISO.
bool hasBootableElToritoImage(const QString& isoPath) {
    QFile file(isoPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const quint32 catalogLba = elToritoCatalogLba(file);
    if (catalogLba == 0) {
        return false;
    }
    const QByteArray catalog = readIsoRange(file,
                                            static_cast<qint64>(catalogLba) * kIsoLogicalBlockSize,
                                            kIsoLogicalBlockSize);
    return bootCatalogHasBootableEntry(catalog);
}

// Definite converter failure markers. Unlike the noisy bare "error" substring
// (collected only for diagnostics), each of these appears only when ISO creation has
// actually failed, so they are safe to hard-gate a zero-exit result on.
bool hasHardConverterFailure(const QString& log) {
    return log.contains("conversion failed", Qt::CaseInsensitive) ||
           log.contains("iso creation failed", Qt::CaseInsensitive) ||
           log.contains("failed to create iso", Qt::CaseInsensitive) ||
           log.contains("failed to create the iso", Qt::CaseInsensitive) ||
           log.contains("could not create iso", Qt::CaseInsensitive) ||
           log.contains("unable to create iso", Qt::CaseInsensitive);
}

}  // namespace

void UupIsoBuilder::finalizeSuccessfulConversion() {
    const QFileInfo built_info(m_converter_output_path);
    if (!built_info.exists() || built_info.size() <= 0) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(classifyConverterFailure());
        return;
    }

    // The work file lives in a new folder of the run folder; re-check the settled output anyway,
    // because a link in its place would otherwise be promoted as the finished image.
    if (!built_info.isFile() || built_info.isSymLink() || built_info.isJunction()) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            "The converter output is not a regular file (reparse point or "
            "directory); refusing to promote it: " +
            m_converter_output_path);
        return;
    }

    // A zero exit code is not proof of a bootable image: reject any output that
    // lacks a valid ISO 9660 volume descriptor signature (fail closed).
    if (!hasIso9660Signature(m_converter_output_path)) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            "The converter exited successfully but produced a file with no ISO 9660 "
            "volume descriptor signature (not a valid ISO): " +
            m_converter_output_path);
        return;
    }

    // A zero exit code is not proof of success: reject a zero-exit result that still
    // emitted a definite ISO-creation failure marker (the bare "error" substring is
    // too noisy to gate on -- only unambiguous failure phrases count).
    if (hasHardConverterFailure(m_converterErrors.join('\n') + '\n' + m_converterOutputTail)) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(classifyConverterFailure());
        return;
    }

    // The image must actually boot: require a valid, bootable El Torito boot catalog,
    // not merely a CD001 signature (install.wim/esd lives in UDF; see R5-P5-13).
    if (!hasBootableElToritoImage(m_converter_output_path)) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            "The converter exited successfully but produced an ISO with no "
            "valid El Torito boot catalog (it would not boot): " +
            m_converter_output_path);
        return;
    }

    // The converter built the base image only: install the set's updates, and check the build.
    startServicing();
}

void UupIsoBuilder::placeFinishedIso(const QString& iso, const QString& summary) {
    sak::logInfo("UUP ISO checked: " + summary.toStdString());
    // Success: only now replace any prior ISO with the freshly built one.
    if (auto placed = replaceFinalIso(iso, m_outputIsoPath); !placed) {
        m_phase = Phase::Failed;
        Q_EMIT buildError("ISO conversion succeeded but the finished image could not be put at " +
                          m_outputIsoPath + ": " + placed.error());
        return;
    }

    const qint64 fileSize = QFileInfo(m_outputIsoPath).size();
    cleanupWorkDir();
    m_phase = Phase::Completed;
    Q_EMIT phaseChanged(Phase::Completed, "ISO build complete!");
    Q_EMIT progressUpdated(kPercentComplete, "ISO build complete!");
    Q_EMIT buildCompleted(m_outputIsoPath, fileSize);
    sak::logInfo("UUP ISO build complete: " + m_outputIsoPath.toStdString() + " (" +
                 sak::formatBytes(fileSize).toStdString() + ")");
}

// ============================================================================
// Admin Check & Cleanup
// ============================================================================

qint64 UupIsoBuilder::requiredFreeBytes(qint64 set_bytes, qint64 present_bytes) {
    const qint64 to_download = std::max<qint64>(set_bytes - std::max<qint64>(present_bytes, 0), 0);
    return to_download + sak::windows_image::servicingScratchBytes(set_bytes);
}

QString UupIsoBuilder::roomRefusal(qint64 required_bytes, qint64 free_bytes, const QString& drive) {
    if (free_bytes >= required_bytes) {
        return {};
    }
    return QString(
               "Building this ISO needs about %1 free on %2 (the download, the conversion and "
               "installing the build's updates all happen in the program's folder), and %3 is "
               "free. Free some space, or move S.A.K. Utility to a larger drive. Nothing was "
               "downloaded.")
        .arg(sak::formatBytes(required_bytes),
             QDir::toNativeSeparators(drive),
             sak::formatBytes(free_bytes));
}

bool UupIsoBuilder::checkRoomForBuild() {
    qint64 present = 0;
    QDirIterator it(QDir(m_workDir).filePath("UUPs"), QDir::Files);
    while (it.hasNext()) {
        it.next();
        present += it.fileInfo().size();
    }
    const QStorageInfo volume(m_workDir);
    const QString refusal = roomRefusal(requiredFreeBytes(m_totalDownloadBytes, present),
                                        volume.bytesAvailable(),
                                        volume.rootPath());
    if (refusal.isEmpty()) {
        return true;
    }
    m_phase = Phase::Failed;
    Q_EMIT buildError(refusal);
    return false;
}

namespace {

/// The tools servicing runs, by full path; empty when one is missing.
std::optional<sak::windows_image::Tools> servicingTools() {
    const auto& tools = sak::BundledToolsManager::instance();
    sak::windows_image::Tools found{
        .dism = sak::system32Path(QStringLiteral("dism.exe")),
        .expand = sak::system32Path(QStringLiteral("expand.exe")),
        .seven_zip = tools.toolPath("chocolatey/tools", "7z.exe"),
        .cdimage = tools.toolPath("uup/uupmc/CDImage", "cdimage.exe"),
    };
    for (const QString& path : {found.dism, found.expand}) {
        if (path.isEmpty() || !QFileInfo(path).isFile()) {
            return std::nullopt;
        }
    }
    for (const QString& path : {found.seven_zip, found.cdimage}) {
        if (!isTrustedBundledExe(path, tools.toolsPath())) {
            return std::nullopt;
        }
    }
    found.dism_build = sak::windows_image::executableBuild(found.dism);
    return found;
}

QString servicingSummary(const sak::windows_image::ServicingReport& report) {
    QStringList images;
    for (const auto& image : report.images) {
        images.append(QString("%1 (%2) %3.%4")
                          .arg(image.name, image.edition, image.version)
                          .arg(image.sp_build));
    }
    QString summary = QString("%1; updates installed: %2")
                          .arg(images.join("; "),
                               report.updated ? report.packages.join(", ")
                                              : QStringLiteral("none in the set"));
    if (!report.recovered_mounts.isEmpty()) {
        summary += QStringLiteral("; discarded first, a mount an earlier S.A.K. run left: %1")
                       .arg(report.recovered_mounts.join(QStringLiteral(", ")));
    }
    return summary;
}

/// The servicing run's callbacks: cancel, the mount folder's hold, and progress posted to the
/// builder's own thread through @p reporter.
sak::windows_image::ServicingCallbacks servicingCallbacks(
    const QPointer<UupIsoBuilder>& guard,
    QObject* reporter,
    const std::shared_ptr<std::atomic<bool>>& cancel,
    const std::shared_ptr<QString>& mount) {
    sak::windows_image::ServicingCallbacks callbacks;
    callbacks.cancelled = [cancel] {
        return cancel->load();
    };
    // Held while empty, let go of while an image is mounted there (DISM cannot unmount from a
    // folder S.A.K. holds open).
    callbacks.before_mount = [](const QString& folder) {
        return sak::app_paths::releaseRunMountFolder(folder);
    };
    callbacks.after_mount = [](const QString& folder) {
        return sak::app_paths::checkRunMountFolder(folder);
    };
    // A new folder for every mount; @p mount follows it, so the last one is removed at the end.
    callbacks.next_mount_folder = [mount](const QString& folder) {
        auto next = sak::app_paths::replaceRunMountFolder(folder);
        if (next) {
            *mount = *next;
        }
        return next;
    };
    callbacks.progress = [guard, reporter](const QString& status, int /*percent*/) {
        QMetaObject::invokeMethod(
            reporter,
            [guard, status] {
                if (guard) {
                    Q_EMIT guard->progressUpdated(kPercentAlmostComplete, status);
                }
            },
            Qt::QueuedConnection);
    };
    return callbacks;
}

}  // namespace

void UupIsoBuilder::startServicing() {
    const auto tools = servicingTools();
    if (!tools) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(
            "DISM, expand, or the bundled 7-Zip or cdimage was not found, so the "
            "build's updates could not be installed.");
        return;
    }
    // refusalToStart checked the build before the build started; refused again, not assumed.
    const auto expected = sak::windows_image::parseBuild(m_expected_build);
    if (!expected) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(QStringLiteral("The build number \"%1\" could not be read again, so the "
                                         "build's updates could not be installed.")
                              .arg(m_expected_build));
        return;
    }
    Q_EMIT phaseChanged(Phase::ConvertingToISO, "Installing the build's updates...");
    sak::windows_image::ServicingJob job;
    job.base_iso = m_converter_output_path;
    job.uup_folder = QDir(m_workDir).filePath("UUPs");
    // This run's folder in data\temp (startBuild refused to start without one).
    job.work_folder =
        sak::windows_image::newServicingFolder(sak::app_paths::sessionTempDirectory());
    // data\temp\m<4 hex>, held and recorded by this run, removed when servicing ends.
    const auto mount = sak::app_paths::createRunMountFolder();
    if (!mount) {
        m_phase = Phase::Failed;
        Q_EMIT buildError(QStringLiteral("Could not make the folder the image is mounted at: %1")
                              .arg(mount.error()));
        return;
    }
    job.mount_folder = *mount;
    job.serviced_iso =
        QDir(m_iso_work_dir).filePath("serviced-" + QFileInfo(m_outputIsoPath).fileName());
    job.expected = *expected;
    job.editions = m_edition.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    job.temp_root = sak::app_paths::tempDirectory();
    job.tools = *tools;
    const QPointer<UupIsoBuilder> guard(this);
    auto* reporter = new QObject();  // lives on this thread; outlives the task, deleted last
    const auto cancel = m_servicing_cancel;
    const auto current_mount = std::make_shared<QString>(job.mount_folder);
    QThreadPool::globalInstance()->start([job, guard, reporter, cancel, current_mount] {
        const auto report = sak::windows_image::serviceIso(
            job, servicingCallbacks(guard, reporter, cancel, current_mount));
        if (auto removed = sak::no_follow::removeTree(job.work_folder); !removed) {
            sak::logWarning("Windows ISO servicing: could not remove the work folder {}: {}",
                            job.work_folder.toStdString(),
                            removed.error().toStdString());
        }
        sak::app_paths::removeRunMountFolder(*current_mount);
        const QString error = report ? QString() : report.error();
        const QString iso = report && report->remastered ? job.serviced_iso : job.base_iso;
        const QString summary = report ? servicingSummary(*report) : QString();
        QMetaObject::invokeMethod(
            reporter,
            [guard, reporter, error, iso, summary] {
                if (guard) {
                    guard->onServicingFinished(error, iso, summary);
                }
                reporter->deleteLater();
            },
            Qt::QueuedConnection);
    });
}

void UupIsoBuilder::onServicingFinished(const QString& error,
                                        const QString& iso,
                                        const QString& summary) {
    if (m_cancelled || m_phase != Phase::ConvertingToISO) {
        return;  // canceled meanwhile: cancel() already failed the build
    }
    if (!error.isEmpty()) {
        m_phase = Phase::Failed;
        discardIsoWorkDir();
        Q_EMIT buildError(error);
        return;
    }
    placeFinishedIso(iso, summary);
}

void UupIsoBuilder::cleanupWorkDir() {
    // finalizeSuccessfulConversion, the only caller, runs while m_phase is ConvertingToISO.
    Q_ASSERT(m_phase != Phase::Idle);
    discardIsoWorkDir();
    if (m_workDir.isEmpty()) {
        return;
    }

    // Let go of the workspace, then remove it without following any link in it. data\temp
    // stays held by app_paths for the whole run, so the name still lands inside it.
    m_workspace.reset();
    sak::logInfo("Cleaning up work directory: " + m_workDir.toStdString());
    if (auto removed = sak::no_follow::removeTree(m_workDir); !removed) {
        sak::logWarning("Could not fully remove work directory (files may be in use): " +
                        removed.error().toStdString());
    }
    m_workDir.clear();
}

namespace {

/// One converter-failure classification: if any keyword appears in the lowercased error text,
/// the operator gets this guidance. Kept as data rather than an if-chain so a new failure mode
/// is one row, and so the ORDER in which modes are tried is visible in one place: the first
/// rule whose keyword matches wins.
struct ConverterFailureRule {
    QStringList keywords;
    QString guidance;  // %1 receives the raw (not lowercased) converter errors
};

const QVector<ConverterFailureRule>& converterFailureRules() {
    static const QVector<ConverterFailureRule> kRules = {
        {{QStringLiteral("edition plan"), QStringLiteral("edition")},
         QStringLiteral("The converter could not process the selected Windows edition. "
                        "The downloaded UUP files may not contain the edition you chose, "
                        "or the edition name was not recognized by the converter.\n\n"
                        "Try selecting a different edition, or leave the edition field "
                        "blank to let the converter auto-detect available editions.\n\n"
                        "Detected errors:\n%1")},
        {{QStringLiteral("dism"), QStringLiteral("deployment image")},
         QStringLiteral("The converter encountered a DISM (Deployment Image Servicing) "
                        "error. This typically requires Administrator privileges and a "
                        "clean host environment.\n\n"
                        "Make sure S.A.K. Utility is running as Administrator and that "
                        "no other DISM operations are in progress.\n\n"
                        "Detected errors:\n%1")},
        {{QStringLiteral("disk space"),
          QStringLiteral("not enough"),
          QStringLiteral("insufficient")},
         QStringLiteral("The converter ran out of disk space. UUP-to-ISO conversion "
                        "requires significant temporary space (typically 10-20 GB).\n\n"
                        "Free disk space on the system drive and the output drive, then "
                        "retry.\n\n"
                        "Detected errors:\n%1")},
    };
    return kRules;
}

bool ruleMatches(const ConverterFailureRule& rule, const QString& lowercased_errors) {
    for (const QString& keyword : rule.keywords) {
        if (lowercased_errors.contains(keyword)) {
            return true;
        }
    }
    return false;
}

}  // namespace

QString UupIsoBuilder::classifyConverterFailure() const {
    // The only caller sets m_phase = Phase::Failed on the line before this call.
    Q_ASSERT(m_phase == Phase::Failed);
    const QString joined = m_converterErrors.join('\n').toLower();

    for (const ConverterFailureRule& rule : converterFailureRules()) {
        if (ruleMatches(rule, joined)) {
            return rule.guidance.arg(m_converterErrors.join('\n'));
        }
    }

    if (!m_converterErrors.isEmpty()) {
        return QString(
                   "The converter exited without creating an ISO file. "
                   "Errors were detected during conversion:\n\n%1")
            .arg(m_converterErrors.join('\n'));
    }

    QString tail = m_converterOutputTail.trimmed();
    constexpr int kMaxTailDisplay = 2000;
    if (tail.length() > kMaxTailDisplay) {
        tail = tail.right(kMaxTailDisplay);
    }
    return QString(
               "The converter exited without creating an ISO file and no "
               "specific error was detected.\n\nOutput path: %1\n\n"
               "Last output:\n%2")
        .arg(m_outputIsoPath, tail);
}
