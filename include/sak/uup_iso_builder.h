// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/no_follow_fs.h"
#include "sak/uup_dump_api.h"

#include <QDir>
#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTextStream>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <expected>
#include <memory>
#include <optional>

/**
 * @brief Background UUP file downloader and ISO builder
 *
 * Orchestrates the complete pipeline of downloading Windows UUP files
 * via aria2c and converting them to a bootable ISO using the bundled
 * UUPMediaConverter tool. Runs in a background thread with progress
 * reporting back to the GUI thread.
 *
 * Pipeline phases:
 *   1. Preparation  (5%)  - Generate aria2c input file, set up work directory
 *   2. Download     (60%) - Download UUP files via aria2c with integrity checks
 *   3. Conversion   (35%) - Convert UUP -> ISO using UUPMediaConverter
 *
 * All bundled tools (aria2c.exe, UUPMediaConverter.exe)
 * must be present in the application's tools/uup/ directory at build time.
 * Only actual Windows UUP files are downloaded at runtime.
 *
 * Thread-Safety:
 *   - startBuild(), cancel(), and all other methods must be called on the
 *     thread that owns this object: they drive QProcess/QTimer members, which
 *     are bound to their owning thread. Marshal a cross-thread request with
 *     QMetaObject::invokeMethod(..., Qt::QueuedConnection).
 *   - Signals are emitted on this object's thread and are safe for queued
 *     cross-thread connections.
 *
 * Example:
 * @code
 * UupIsoBuilder builder;
 * connect(&builder, &UupIsoBuilder::progressUpdated,
 *     [](int percent, const QString& detail) {
 *         progressBar->setValue(percent);
 *         statusLabel->setText(detail);
 *     });
 * builder.startBuild(files, "C:/temp/uup_work", "C:/ISOs/Win11.iso");
 * @endcode
 */
class UupIsoBuilder : public QObject {
    Q_OBJECT

public:
    /// @brief Current phase of the build pipeline
    enum class Phase {
        Idle,               ///< Not started
        PreparingDownload,  ///< Setting up work directory and aria2c input
        DownloadingFiles,   ///< Downloading UUP files via aria2c
        ConvertingToISO,    ///< Converting downloaded UUP files to ISO
        Completed,          ///< ISO successfully created
        Failed              ///< An error occurred
    };
    Q_ENUM(Phase)

    explicit UupIsoBuilder(QObject* parent = nullptr);
    ~UupIsoBuilder() override;

    // Disable copy/move
    UupIsoBuilder(const UupIsoBuilder&) = delete;
    UupIsoBuilder& operator=(const UupIsoBuilder&) = delete;
    UupIsoBuilder(UupIsoBuilder&&) = delete;
    UupIsoBuilder& operator=(UupIsoBuilder&&) = delete;

    /// One build: what to download, where the ISO goes, and what it must be.
    struct BuildRequest {
        QList<UupDumpApi::FileInfo> files;  ///< From UupDumpApi::getFiles
        QString output_iso_path;            ///< Final path for the completed ISO file
        QString edition;    ///< One UUP dump edition code, or several joined with ';'
        QString lang;       ///< "en-us"
        QString update_id;  ///< Build UUID; names the work folder, so a download can resume
        /// The build UUP dump says the set is ("26300.10066"). The converter builds the base image
        /// only; the set's updates are then installed (sak::windows_image::serviceIso) and the
        /// finished ISO must report this build, or it is refused.
        QString expected_build;
    };

    /**
     * @brief Start the download and ISO build process. A request that cannot be built (no files,
     *        no path or language, no build to check against, a host DISM too old for the image)
     *        is refused with buildError before anything is downloaded.
     *
     * The work directory is named from the update id so a retried download resumes; it is cleaned
     * up only on successful completion.
     */
    void startBuild(const BuildRequest& request);

    /// @brief Why @p request cannot be built, or empty. Unit-testable.
    [[nodiscard]] static QString refusalToStart(const BuildRequest& request);
    /// The same, for a run in @p run_folder (refusalToStart passes this run's,
    /// app_paths::sessionTempDirectory()): an empty one is refused, so servicing never falls back
    /// to the PC's own temporary folder.
    [[nodiscard]] static QString refusalToStart(const BuildRequest& request,
                                                const QString& run_folder);

    /// @brief The free space a build needs on the program's drive: what is still to download,
    ///        and the servicing scratch (sak::windows_image::servicingScratchBytes). Unit-testable.
    [[nodiscard]] static qint64 requiredFreeBytes(qint64 set_bytes, qint64 present_bytes);
    /// @brief "Building this ISO needs about N GB free on X:, and Y GB is free", or empty when
    ///        @p free_bytes is enough. Unit-testable.
    [[nodiscard]] static QString roomRefusal(qint64 required_bytes,
                                             qint64 free_bytes,
                                             const QString& drive);

    /**
     * @brief Cancel the current build operation
     *
     * Terminates any running aria2c or converter processes and cleans up the
     * work directory. Must be called on this object's own thread (see the
     * Thread-Safety note above); marshal from another thread with a queued
     * QMetaObject::invokeMethod.
     */
    void cancel();

    /**
     * @brief Get the current phase
     */
    Phase currentPhase() const { return m_phase; }

    /**
     * @brief Names of expected files that are not present in @p downloadDir as a
     *        real regular file (never a directory, symlink, or junction) whose
     *        size matches the API-declared size exactly when one was declared; an
     *        unnamed expected entry is always reported. Empty means the download
     *        set is complete. Used to reject a partial aria2c result (exit code 7)
     *        before conversion. Unit-testable.
     */
    [[nodiscard]] static QStringList missingFiles(const QList<UupDumpApi::FileInfo>& expected,
                                                  const QString& downloadDir);

    /**
     * @brief Move a freshly built ISO from @p tempPath onto @p finalPath,
     *        replacing any prior ISO only now (convert-then-replace, so a failed
     *        conversion never destroys an existing good ISO). Refuses (false) unless
     *        @p tempPath is a real regular file and @p finalPath is absent or a real
     *        regular file, so a planted link is never renamed in place of an image.
     *        Unit-testable.
     */
    [[nodiscard]] static std::expected<void, QString> replaceFinalIso(const QString& temp_path,
                                                                      const QString& final_path);

    /**
     * @brief Where the converter writes the ISO for @p finalIsoPath: a file of the same name in a
     *        new folder of the run folder (QDir::tempPath(), data\temp\run-*), never beside the
     *        user's chosen path. Unit-testable.
     */
    [[nodiscard]] static QString conversionWorkPath(const QString& final_iso_path);

    /**
     * @brief Sum the API-declared sizes of @p files, rejecting negative sizes and
     *        detecting qint64 overflow. Returns nullopt (fail closed) on either, so
     *        malformed metadata cannot silently under-report the download total.
     *        Unit-testable.
     */
    [[nodiscard]] static std::optional<qint64> computeTotalDownloadBytes(
        const QList<UupDumpApi::FileInfo>& files);

    /**
     * @brief True if @p isoPath begins with a valid ISO 9660 Primary Volume
     *        Descriptor signature ("CD001" at byte offset 0x8001). A zero-exit
     *        converter that produced a non-ISO file is thereby rejected before the
     *        output is promoted to the final image. Unit-testable.
     */
    [[nodiscard]] static bool hasIso9660Signature(const QString& isoPath);

    /// The workspace @p name in @p temp_root: reused (to resume a download) only when it is ours:
    /// on NTFS, owned by Administrators or SYSTEM with a protected DACL granting only those; on
    /// FAT or exFAT, which keep no ACLs and hold no links, always, since every downloaded file is
    /// hashed again before it counts. Anything else (a link included) is removed and made new.
    [[nodiscard]] static std::expected<sak::no_follow::HeldDirectory, QString> openUupWorkspace(
        const sak::no_follow::HeldDirectory& temp_root, const QString& name);

    /**
     * @brief Check if a build is currently in progress
     */
    bool isRunning() const {
        return m_phase != Phase::Idle && m_phase != Phase::Completed && m_phase != Phase::Failed;
    }

#ifdef SAK_CORE_TEST_HOOKS
    /// Test-only: aria2c's download list for @p files, as downloadPackages writes it to
    /// @p list_path; the files already there are looked for in the UUPs folder of @p work_dir.
    [[nodiscard]] bool writeDownloadListForTesting(const QList<UupDumpApi::FileInfo>& files,
                                                   const QString& work_dir,
                                                   const QString& list_path) {
        m_files = files;
        m_workDir = work_dir;
        return generateAria2InputFile(list_path);
    }
    /// Test-only: @p output read as onAria2ReadyRead reads aria2c's output, without a process.
    void readAria2OutputForTesting(const QString& output) { readAria2Output(output); }
    /// Test-only: @p output read as onConverterReadyRead reads the converter's, and @p work_iso
    /// as the file it wrote the ISO to, which onConverterFinished then checks.
    void readConverterOutputForTesting(const QString& output, const QString& work_iso) {
        m_converter_output_path = work_iso;
        readConverterOutput(output);
    }
    /// Test-only: the converter's exit, as its finished() signal delivers it.
    void converterFinishedForTesting(int exit_code, QProcess::ExitStatus exit_status) {
        onConverterFinished(exit_code, exit_status);
    }
    /// Test-only: aria2c's exit, as its finished() signal delivers it.
    void aria2FinishedForTesting(int exit_code, QProcess::ExitStatus exit_status) {
        onAria2Finished(exit_code, exit_status);
    }
    /// Test-only: the arguments aria2c is started with.
    [[nodiscard]] QStringList aria2ArgumentsForTesting(const QString& input_file,
                                                       const QString& download_dir) const {
        return buildAria2Arguments(input_file, download_dir);
    }
#endif  // SAK_CORE_TEST_HOOKS

Q_SIGNALS:
    /**
     * @brief Emitted when the build pipeline moves to a new phase
     * @param phase The new phase
     * @param description Human-readable description of the phase
     */
    void phaseChanged(UupIsoBuilder::Phase phase, const QString& description);

    /**
     * @brief Emitted periodically with overall progress
     * @param overallPercent Progress from 0-100 across all phases
     * @param detail Human-readable detail string (current file, ETA, etc.)
     */
    void progressUpdated(int overallPercent, const QString& detail);

    /**
     * @brief Emitted during download phase with current speed
     * @param downloadSpeedMBps Current download speed in MB/s
     */
    void speedUpdated(double downloadSpeedMBps);

    /// Bytes of the build's files on disk, against the total, each time the download is measured.
    void downloadBytesUpdated(qint64 downloaded, qint64 total);

    /**
     * @brief Emitted when the ISO has been successfully created
     * @param isoPath Path to the completed ISO file
     * @param fileSize Size of the ISO file in bytes
     */
    void buildCompleted(const QString& isoPath, qint64 fileSize);

    /**
     * @brief Emitted when an error occurs during any phase
     * @param error Human-readable error description
     */
    void buildError(const QString& error);

private Q_SLOTS:
    void onAria2ReadyRead();
    void onAria2Finished(int exitCode, QProcess::ExitStatus exitStatus);
    void onConverterReadyRead();
    void onConverterFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void onProgressPollTimer();

private:
    // Phase execution
    void executePreparation();
    /// @brief Validate bundled tools and create work directory
    void prepareWorkspace();
    /// @brief Generate aria2c download manifest
    void downloadPackages();
    void executeDownload();
    /// @brief Build the full argument list for aria2c download
    QStringList buildAria2Arguments(const QString& inputFile, const QString& downloadDir) const;
    void executeConversion();
    /// @brief Validate admin privileges, create directories, and locate converter
    bool prepareConversionEnvironment(QString& uupsDir,
                                      QString& nativeConversionTempDir,
                                      QString& outputIsoPath,
                                      QString& uupMediaConverter);
    /// @brief Connect QProcess signals for the converter process
    void connectConverterSignals();
    /// @brief Start aria2c or the converter inside its own kill-on-close Job (a crash of this app
    /// ends it too), in @p working_directory (W-D9: named, never inherited); a program the Job
    /// did not capture is killed and the build fails, naming why
    void startContained(QProcess& process,
                        const QString& program,
                        const QStringList& args,
                        const QString& working_directory);
    /// @brief Reparse-check, clear, and recreate the elevated conversion temp dir
    bool ensureCleanConversionTempDir(const QString& conversionTempDir);
    /// @brief Make this build's ISO work folder in the run folder and name the converter's output
    bool prepareIsoWorkFile(const QString& final_iso, QString& output_iso_path);
    /// @brief Remove this build's ISO work folder (and any half-written ISO in it)
    void discardIsoWorkDir();
    /// @brief The converter has ended (or never started): drop this run's record that it may have
    /// a virtual disk attached in the workspace (app_paths::recordRunVirtualDiskUse)
    void releaseConversionRecord();
    /// @brief onConverterFinished's body; the slot drops the work folder when this fails
    void handleConverterExit(int exit_code, QProcess::ExitStatus exit_status);
    /// @brief Refuse, before anything is downloaded, a build the program's drive has no room for
    bool checkRoomForBuild();
    /// @brief Install the set's updates into the converter's ISO, on a worker thread
    void startServicing();
    /// @brief The servicing run ended: place the ISO that passed the gate, or fail with why
    void onServicingFinished(const QString& error, const QString& iso, const QString& summary);
    /// @brief Put the checked ISO at m_outputIsoPath and report the build complete
    void placeFinishedIso(const QString& iso, const QString& summary);
    /// @brief Validate + promote the converter output on a clean exit code
    void finalizeSuccessfulConversion();
    void cleanupWorkDir();

    // Tool path resolution
    QString findAria2Path() const;
    QString findUupMediaConverterPath() const;

    // aria2c input file generation
    bool generateAria2InputFile(const QString& outputPath);
    /// @return false (fail closed) if the entry has no valid SHA-256, or the API-sourced
    ///         url/fileName would inject an aria2 directive (newline) or escape the download
    ///         dir (traversal/absolute out=); the caller then aborts the download-list generation.
    [[nodiscard]] bool writeAria2Entry(QTextStream& stream, const UupDumpApi::FileInfo& fileInfo);
    void logAria2SkippedFiles(int skippedFiles, qint64 skippedBytes);
    void collectConverterError(const QString& line);
    /// One read of aria2c's output (its \r-updated progress lines), as onAria2ReadyRead reads it.
    void readAria2Output(const QString& output);
    /// One read of the converter's output: kept in the output tail, then parsed line by line.
    void readConverterOutput(const QString& output);

    // Check if a file is already fully downloaded and verified
    bool isFileAlreadyDownloaded(const UupDumpApi::FileInfo& fileInfo,
                                 const QString& downloadDir) const;


    // Progress parsing
    /// @brief Poll download-phase progress and emit updates
    void pollDownloadProgress();
    /// @brief Poll conversion-phase progress and emit updates
    void pollConversionProgress();
    /// @brief Check for previously downloaded files when resuming a build
    void checkResumedDownloads();
    void parseAria2Progress(const QString& line);
    void parseConverterProgress(const QString& line);
    /// @brief Parse tagged stage percentages from converter output
    /// @return true if a stage match was found
    bool parseConverterStagePercent(const QString& line, bool& hasPercent, QString& detail);
    /// @brief Parse heuristic progress patterns from converter output
    void parseConverterProgressPatterns(const QString& line, bool& hasPercent, QString& detail);

    // State
    Phase m_phase = Phase::Idle;
    std::atomic<bool> m_cancelled{false};

    // Build parameters
    QList<UupDumpApi::FileInfo> m_files;
    QString m_outputIsoPath;
    QString
        m_converter_output_path;  // work ISO the converter writes; placed at m_outputIsoPath on ok
    QString m_iso_work_dir;       // the run-folder folder holding m_converter_output_path
    QString m_expected_build;     // "26300.10066", what the finished ISO must report
    std::shared_ptr<std::atomic<bool>> m_servicing_cancel{
        std::make_shared<std::atomic<bool>>(false),
    };
    QString m_edition;
    QString m_lang;
    QString m_updateId;
    QString m_workDir;
    /// The workspace, held without following a link for the whole build (security brief 4a).
    std::unique_ptr<sak::no_follow::HeldDirectory> m_workspace;
    /// The workspace's name while the converter runs: recorded in this run's folder, since the
    /// converter attaches a virtual disk there that a killed S.A.K. would leave attached.
    QString m_conversion_record;

    qint64 m_totalDownloadBytes = 0;
    bool m_allFilesAlreadyDownloaded = false;

    // Process management
    std::unique_ptr<QProcess> m_aria2Process;
    std::unique_ptr<QProcess> m_converterProcess;

    // Progress tracking
    QElapsedTimer m_phaseTimer;
    QTimer* m_progressPollTimer = nullptr;
    int m_downloadPercent = 0;
    int m_conversionPercent = 0;
    double m_currentSpeedMBps = 0.0;
    qint64 m_downloadedBytes = 0;
    QString m_converterOutputTail;
    QStringList m_converterErrors;

    /// @brief Build a user-facing error message from collected converter errors
    QString classifyConverterFailure() const;

    // Phase weight in overall progress (must sum to 100)
    static constexpr int PHASE_PREPARE_WEIGHT = 5;
    static constexpr int PHASE_DOWNLOAD_WEIGHT = 60;
    static constexpr int PHASE_CONVERT_WEIGHT = 35;
};
