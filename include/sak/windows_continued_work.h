// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file windows_continued_work.h
/// @brief Steps whose work Windows finishes on its own after their PowerShell is killed.

#pragma once

#include <QDateTime>
#include <QMetaType>
#include <QString>

#include <cstdint>
#include <optional>

namespace sak {

/// Work a script hands to Windows that Windows carries on with when the PowerShell process that
/// started it is killed. A VM run killed each kind mid-way with Stop-Process -Force (2026-11-09):
/// a full format kept writing in the storage service for half an hour after the app and its
/// helper were gone. cipher.exe /w and convert.exe stop at once when killed, and extending a
/// partition, Clear-Disk, a quick format and Optimize-Volume -Analyze end too quickly to matter,
/// so none of those is listed.
enum class WindowsContinuedWork : std::uint8_t {
    FullFormat,       ///< Format-Volume -Full (storage job "Format Volume").
    Defragment,       ///< Optimize-Volume -Defrag (storage job "Optimize Volume").
    Retrim,           ///< Optimize-Volume -ReTrim (the same job type as a defrag).
    PartitionShrink,  ///< Resize-Partition to a smaller size (defragsvc moves the data).
    VolumeScan,       ///< Repair-Volume -Scan (storage job "Repair Volume").
    /// NVMe Sanitize: once the drive has the command it erases on its own, through a power cycle
    /// too, and nothing stops it (Sanitize Disk).
    Sanitize,
};

/// One marker line: a script writes a Begin marker just before such a cmdlet and an End marker
/// just after it, and while it runs, a Progress marker each time Windows' storage job for it
/// reports how far it is.
struct WindowsContinuedMarker {
    bool begin{false};
    WindowsContinuedWork work{WindowsContinuedWork::FullFormat};
    /// Bytes Windows works on (the volume or the partition); 0 when the script could not say.
    uint64_t size_bytes{0};
    /// A Progress marker's share done, 0 to 100, as the storage job reports it; empty on Begin
    /// and End.
    // NOLINTNEXTLINE(readability-redundant-member-init) ; clang-cl needs it for designated inits
    std::optional<int> percent{};
};

/// A step in its Windows-continued phase, as the application saw that phase begin, and how far
/// Windows has said it is since.
struct WindowsContinuedPhase {
    QString step_summary;
    WindowsContinuedMarker marker;
    QDateTime started_at;
    /// The storage job's last report, and when it came; empty until one does.
    // NOLINTNEXTLINE(readability-redundant-member-init) ; clang-cl needs it for designated inits
    std::optional<int> percent{};
    QDateTime progress_at{};
    /// Where the time left is measured from: the share's first change (the first report can come
    /// anywhere inside its whole percent), or the first change of a new pass when the share went
    /// down (a defragmentation starts each pass at 0). Invalid until the share changes.
    int baseline_percent{0};
    QDateTime baseline_at{};
    /// When the share last changed: the rate is read at changes only, so the whole-percent steps do
    /// not swing it between them.
    QDateTime changed_at{};
};

/// Seconds between two readings of the storage job while its phase runs.
inline constexpr int kStorageJobPollSeconds = 5;

/// Points the share grows, from its first change, before a time left is said. Whole-percent steps
/// make the first few rates swing: on testpc1's full format of a 31 GB stick (2026-11-17, 61 min)
/// an estimate from the first readings was off by up to 52 minutes, and from five points on by at
/// most 3 minutes 25 seconds.
inline constexpr int kWindowsContinuedMeasurePoints = 5;

/// PowerShell, one line, that runs @p statement between the two markers. The markers go straight
/// to stdout through [Console]::Out: written as pipeline output, an End marker waits behind any
/// object the cmdlet returned, which the formatter holds back until the script ends. The End
/// marker is written from a finally block, so a cmdlet that fails still closes its phase, and only
/// a killed process leaves one open. @p size_expression is PowerShell for the bytes Windows works
/// on, such as "$p.Size" or a number.
/// While @p statement runs, a work that Windows does as a storage job (a full format, a
/// defragmentation or ReTrim, a scan) is also watched from a second runspace: every
/// kStorageJobPollSeconds it reads Get-StorageJob and writes the running job's share done as a
/// Progress marker. The watch is stopped before the End marker.
[[nodiscard]] QString windowsContinuedStatement(WindowsContinuedWork work,
                                                const QString& size_expression,
                                                const QString& statement);

/// windowsContinuedStatement, with @p job_query as the command that lists Windows' storage jobs:
/// "Get-StorageJob" in every script the application builds. A test gives the path of a stand-in
/// script, since no test may start a real format.
[[nodiscard]] QString windowsContinuedStatementWatchingJobs(WindowsContinuedWork work,
                                                            const QString& size_expression,
                                                            const QString& statement,
                                                            const QString& job_query);

/// Seconds a script waits after an online file system scan before it goes on or reports done.
/// volsnap.sys (Windows 11 26100) can leave a timer queued in a volume's device object after an
/// online scan, and removing the whole disk (an unplug, an eject, a detach) within seconds frees
/// the object under it: Windows bugchecks (operation proof's crash investigation, 2026-11-12; with
/// a 10 s settle after the scan, 24 rounds of scan-then-detach under heavy load did not).
inline constexpr int kVolumeScanSettleSeconds = 15;

/// PowerShell, one statement, that says why it waits and then waits kVolumeScanSettleSeconds:
/// what follows every online scan (Repair-Volume -Scan, and chkdsk without /f).
[[nodiscard]] QString volumeScanSettleStatement();

/// PowerShell, one line: the online scan @p statement between the volume-scan markers
/// (windowsContinuedStatement), inside a try whose finally is volumeScanSettleStatement. The wait
/// runs whether the scan passed or threw, since a person who reads "failed" is as likely to pull
/// the drive at once, and an error the scan threw still stops the script, unchanged, after it.
[[nodiscard]] QString volumeScanSettledStatement(const QString& size_expression,
                                                 const QString& statement);

/// Whether @p line is a Windows-continued marker line, well formed or not: never text for a person.
[[nodiscard]] bool isWindowsContinuedMarkerLine(const QString& line);

/// The marker @p line carries, or nothing when it is not a marker line.
[[nodiscard]] std::optional<WindowsContinuedMarker> parseWindowsContinuedMarker(
    const QString& line);

/// The phase @p output leaves open -- a Begin marker with no End marker after it -- or nothing.
[[nodiscard]] std::optional<WindowsContinuedMarker> openWindowsContinuedPhase(
    const QString& output);

/// What Windows is doing, for use inside a sentence: "a full format".
[[nodiscard]] QString windowsContinuedWorkText(WindowsContinuedWork work);

/// What Windows is doing and on how much: "a full format (931.51 GB)", or without the size when
/// the script could not say.
[[nodiscard]] QString windowsContinuedWorkDescription(const WindowsContinuedMarker& marker);

/// Takes in the storage job's report @p percent, read at @p at, for @p phase.
void noteWindowsContinuedProgress(WindowsContinuedPhase& phase, int percent, const QDateTime& at);

/// The seconds left of @p phase, at the rate its share grew from its first change to its last,
/// once it has grown kWindowsContinuedMeasurePoints points: the points still to do at that rate,
/// less the time since the last change (at most one point's). Empty while that cannot be said ("the
/// time left is being worked out"), and for a work whose share starts again each pass.
[[nodiscard]] std::optional<qint64> windowsContinuedSecondsLeft(const WindowsContinuedPhase& phase);

/// The text shown while @p phase runs: what it is, that it cannot be stopped and that Windows
/// continues it even if S.A.K. Utility is closed, when it started, and how far it is: the share
/// done and the time left when Windows' progress allows one, else why there is none yet.
[[nodiscard]] QString windowsContinuedPhaseNotice(const WindowsContinuedPhase& phase);

/// The note the close prompt shows while @p phase runs: the same facts, and what exiting does
/// to the rest of the work.
[[nodiscard]] QString windowsContinuedExitNote(const WindowsContinuedPhase& phase);

/// A step's result when its process ended while @p marker's phase was open: the step may still
/// be running in Windows, and the rest of it did not run.
[[nodiscard]] QString windowsContinuedStepMessage(const QString& step_summary,
                                                  const WindowsContinuedMarker& marker);

}  // namespace sak

Q_DECLARE_METATYPE(sak::WindowsContinuedPhase)
