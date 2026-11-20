// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file windows_continued_work.cpp
/// @brief Markers and wording for steps whose work Windows finishes on its own.

#include "sak/windows_continued_work.h"

#include "sak/partition_manager_types.h"

#include <QLocale>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cstddef>

namespace sak {

namespace {

constexpr auto kMarkerPrefix = "SAK-WINDOWS-CONTINUES";
constexpr auto kBeginField = "BEGIN";
constexpr auto kEndField = "END";
constexpr auto kProgressField = "PROGRESS";
// SAK-WINDOWS-CONTINUES|BEGIN|<work>|<bytes>, SAK-WINDOWS-CONTINUES|PROGRESS|<work>|<percent> and
// SAK-WINDOWS-CONTINUES|END|<work>.
constexpr qsizetype kBeginFieldCount = 4;
constexpr qsizetype kEndFieldCount = 3;
constexpr qsizetype kKindField = 1;
constexpr qsizetype kWorkField = 2;
constexpr qsizetype kSizeField = 3;
constexpr int kPercentAll = 100;
constexpr qint64 kSecondsPerMinute = 60;
constexpr qint64 kMinutesPerHour = 60;
// The time left is measured over three readings or more, so one reading's step is not all of it.
constexpr qint64 kMillisecondsPerSecond = 1000;

struct WorkName {
    WindowsContinuedWork work;
    const char* token;
    const char* text;
    /// Get-StorageJob's Name for this work's job; nullptr when Windows runs no storage job for it
    /// (a shrink is moved by defragsvc, with nothing to read).
    const char* storage_job;
    /// Whether the job's share starts again at 0 for each of several passes.
    bool passes;
    /// Whether the script writes the Progress markers itself, with no storage job to watch: a
    /// sanitize reads the drive's own share done (SPROG, Sanitize Status log page 0x81).
    bool drive_reports;
};

// In enumerator order, so a work's entry is found by its value.
constexpr auto kWorkNames = std::to_array<WorkName>({
    {
        .work = WindowsContinuedWork::FullFormat,
        .token = "full-format",
        .text = "a full format",
        .storage_job = "Format Volume",
        .passes = false,
        .drive_reports = false,
    },
    {
        .work = WindowsContinuedWork::Defragment,
        .token = "defragment",
        .text = "a defragmentation",
        .storage_job = "Optimize Volume",
        .passes = true,
        .drive_reports = false,
    },
    {
        .work = WindowsContinuedWork::Retrim,
        .token = "retrim",
        .text = "an SSD ReTrim",
        .storage_job = "Optimize Volume",
        .passes = true,
        .drive_reports = false,
    },
    {
        .work = WindowsContinuedWork::PartitionShrink,
        .token = "partition-shrink",
        .text = "a partition shrink",
        .storage_job = nullptr,
        .passes = false,
        .drive_reports = false,
    },
    {
        .work = WindowsContinuedWork::VolumeScan,
        .token = "volume-scan",
        .text = "a file system scan",
        .storage_job = "Repair Volume",
        .passes = false,
        .drive_reports = false,
    },
    {
        .work = WindowsContinuedWork::Sanitize,
        .token = "sanitize",
        .text = "a firmware sanitize of the drive",
        .storage_job = nullptr,
        .passes = false,
        .drive_reports = true,
    },
});

constexpr bool workNamesInEnumeratorOrder() {
    for (std::size_t index = 0; index < kWorkNames.size(); ++index) {
        if (static_cast<std::size_t>(kWorkNames.at(index).work) != index) {
            return false;
        }
    }
    return kWorkNames.size() == static_cast<std::size_t>(WindowsContinuedWork::Sanitize) + 1;
}
static_assert(workNamesInEnumeratorOrder(), "every WindowsContinuedWork has its entry, in order");

const WorkName& workName(WindowsContinuedWork work) {
    return kWorkNames.at(static_cast<std::size_t>(work));
}

std::optional<WindowsContinuedWork> workForToken(const QString& token) {
    for (const WorkName& name : kWorkNames) {
        if (token == QLatin1String(name.token)) {
            return name.work;
        }
    }
    return std::nullopt;
}

QString singleQuoted(const QString& text) {
    QString quoted = text;
    quoted.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + quoted + QLatin1Char('\'');
}

// "about 12 minutes", "about 1 hour 5 minutes", "less than a minute".
QString durationText(qint64 seconds) {
    const qint64 minutes = (seconds + kSecondsPerMinute - 1) / kSecondsPerMinute;
    if (minutes <= 1) {
        return seconds < kSecondsPerMinute ? QStringLiteral("less than a minute")
                                           : QStringLiteral("about 1 minute");
    }
    const auto unit = [](qint64 count, const char* one, const char* many) {
        return QStringLiteral("%1 %2").arg(count).arg(QLatin1String(count == 1 ? one : many));
    };
    if (minutes < kMinutesPerHour) {
        return QStringLiteral("about %1").arg(unit(minutes, "minute", "minutes"));
    }
    const qint64 rest = minutes % kMinutesPerHour;
    const QString hours = unit(minutes / kMinutesPerHour, "hour", "hours");
    return rest == 0 ? QStringLiteral("about %1").arg(hours)
                     : QStringLiteral("about %1 %2").arg(hours, unit(rest, "minute", "minutes"));
}

// The last sentence of the notice: how far Windows is, as far as it can be said.
QString progressSentence(const WindowsContinuedPhase& phase) {
    const WorkName& name = workName(phase.marker.work);
    if (name.storage_job == nullptr && !name.drive_reports) {
        return QStringLiteral(
                   "No time estimate is available: Windows does not report the progress "
                   "of %1.")
            .arg(QLatin1String(name.text));
    }
    if (!phase.percent) {
        return name.drive_reports ? QStringLiteral("The drive has not reported its progress yet.")
                                  : QStringLiteral("Windows has not reported its progress yet.");
    }
    if (name.passes) {
        return QStringLiteral(
                   "%1% of this pass done. Windows makes several passes and does not "
                   "say how many, so no time estimate is available.")
            .arg(*phase.percent);
    }
    const auto left = windowsContinuedSecondsLeft(phase);
    if (!left) {
        return QStringLiteral("%1% done; the time left is being worked out.").arg(*phase.percent);
    }
    return QStringLiteral("%1% done, %2 left.").arg(*phase.percent).arg(durationText(*left));
}

/// The share a Progress marker's fields give, 0 to 100; nothing when they give none.
std::optional<int> progressPercentOf(const QStringList& fields) {
    bool ok = false;
    const int percent = fields.size() == kBeginFieldCount ? fields.at(kSizeField).toInt(&ok) : -1;
    if (!ok || percent < 0 || percent > kPercentAll) {
        return std::nullopt;
    }
    return percent;
}

/// The size a Begin marker's fields give. The size only describes the work; a value the script
/// could not produce reads as unknown (0).
qulonglong beginSizeOf(const QStringList& fields) {
    bool ok = false;
    const qulonglong bytes = fields.at(kSizeField).toULongLong(&ok);
    return ok ? bytes : 0;
}

}  // namespace

QString windowsContinuedStatement(WindowsContinuedWork work,
                                  const QString& size_expression,
                                  const QString& statement) {
    return windowsContinuedStatementWatchingJobs(
        work, size_expression, statement, QStringLiteral("Get-StorageJob"));
}

QString windowsContinuedStatementWatchingJobs(WindowsContinuedWork work,
                                              const QString& size_expression,
                                              const QString& statement,
                                              const QString& job_query) {
    const QString prefix = QLatin1String(kMarkerPrefix);
    const WorkName& name = workName(work);
    const QString token = QLatin1String(name.token);
    // One line, so a guard that addDiskIdentityGuards puts in front of a disk-mutating line goes
    // in front of the Begin marker too, and a refused guard never leaves a phase open.
    if (name.storage_job == nullptr) {
        return QStringLiteral(
                   "[Console]::Out.WriteLine(('%1|BEGIN|%2|{0}' -f [uint64](%3))); "
                   "[Console]::Out.Flush(); try { %4 } finally { "
                   "[Console]::Out.WriteLine('%1|END|%2'); [Console]::Out.Flush() }")
            .arg(prefix, token, size_expression, statement);
    }
    // The watch runs in a runspace of its own, beside the cmdlet, and writes through the same
    // [Console]::Out, which is synchronised, so a Progress line never lands inside another line.
    // Nothing it does reaches the step's result: what it could not read is simply not reported.
    // It is stopped before the End marker, so no Progress line follows the phase's end.
    return QStringLiteral(
               "[Console]::Out.WriteLine(('%1|BEGIN|%2|{0}' -f [uint64](%3))); "
               "[Console]::Out.Flush(); "
               "$sakJobWatch = [PowerShell]::Create().AddScript({ param($out, $query, $job, "
               "$line, $seconds) $ErrorActionPreference = 'SilentlyContinue'; while ($true) { "
               "$running = @(& $query | Where-Object { $_.Name -eq $job -and "
               "\"$($_.JobState)\" -eq 'Running' }); if ($running.Count -gt 0) { "
               "$out.WriteLine($line + [int]$running[0].PercentComplete); $out.Flush() }; "
               "Start-Sleep -Seconds $seconds } }).AddArgument([Console]::Out).AddArgument(%5)"
               ".AddArgument('%6').AddArgument('%1|PROGRESS|%2|').AddArgument(%7); "
               "$null = $sakJobWatch.BeginInvoke(); try { %4 } finally { "
               "$sakJobWatch.Stop(); $sakJobWatch.Dispose(); "
               "[Console]::Out.WriteLine('%1|END|%2'); [Console]::Out.Flush() }")
        .arg(prefix,
             token,
             size_expression,
             statement,
             singleQuoted(job_query),
             QLatin1String(name.storage_job),
             QString::number(kStorageJobPollSeconds));
}

QString volumeScanSettleStatement() {
    return QStringLiteral(
               "Write-Output 'Letting Windows finish with the volume before reporting the result "
               "(a drive removed right after a scan can crash Windows).'; Start-Sleep -Seconds %1")
        .arg(kVolumeScanSettleSeconds);
}

QString volumeScanSettledStatement(const QString& size_expression, const QString& statement) {
    // One pass over both arguments: the scan's text is never read for placeholders.
    return QStringLiteral("try { %1 } finally { %2 }")
        .arg(
            windowsContinuedStatement(WindowsContinuedWork::VolumeScan, size_expression, statement),
            volumeScanSettleStatement());
}

bool isWindowsContinuedMarkerLine(const QString& line) {
    return line.trimmed().startsWith(QLatin1String(kMarkerPrefix) + QLatin1Char('|'));
}

std::optional<WindowsContinuedMarker> parseWindowsContinuedMarker(const QString& line) {
    const QStringList fields = line.trimmed().split(QLatin1Char('|'));
    if (fields.size() < kEndFieldCount || fields.constFirst() != QLatin1String(kMarkerPrefix)) {
        return std::nullopt;
    }
    const auto work = workForToken(fields.at(kWorkField));
    if (!work) {
        return std::nullopt;
    }
    WindowsContinuedMarker marker;
    marker.work = *work;
    const QString& kind = fields.at(kKindField);
    if (kind == QLatin1String(kEndField)) {
        return fields.size() == kEndFieldCount ? std::optional{marker} : std::nullopt;
    }
    if (kind == QLatin1String(kProgressField)) {
        marker.percent = progressPercentOf(fields);
        return marker.percent ? std::optional{marker} : std::nullopt;
    }
    if (kind != QLatin1String(kBeginField) || fields.size() != kBeginFieldCount) {
        return std::nullopt;
    }
    marker.begin = true;
    marker.size_bytes = beginSizeOf(fields);
    return marker;
}

std::optional<WindowsContinuedMarker> openWindowsContinuedPhase(const QString& output) {
    std::optional<WindowsContinuedMarker> open;
    for (const QString& line : output.split(QLatin1Char('\n'))) {
        const auto marker = parseWindowsContinuedMarker(line);
        if (!marker || marker->percent) {
            continue;  // A Progress line neither opens nor closes a phase.
        }
        if (marker->begin) {
            open = marker;
        } else {
            open.reset();
        }
    }
    return open;
}

QString windowsContinuedWorkText(WindowsContinuedWork work) {
    return QLatin1String(workName(work).text);
}

QString windowsContinuedWorkDescription(const WindowsContinuedMarker& marker) {
    const QString work = windowsContinuedWorkText(marker.work);
    return marker.size_bytes == 0
               ? work
               : QStringLiteral("%1 (%2)").arg(work, formatPartitionBytes(marker.size_bytes));
}

void noteWindowsContinuedProgress(WindowsContinuedPhase& phase, int percent, const QDateTime& at) {
    // The first report, or a share that went down (the next pass), starts the measure again, from
    // the share's next change.
    if (!phase.percent || percent < *phase.percent) {
        phase.baseline_at = QDateTime();
        phase.changed_at = QDateTime();
    } else if (percent > *phase.percent) {
        if (!phase.baseline_at.isValid()) {
            phase.baseline_percent = percent;
            phase.baseline_at = at;
        }
        phase.changed_at = at;
    }
    phase.percent = percent;
    phase.progress_at = at;
}

std::optional<qint64> windowsContinuedSecondsLeft(const WindowsContinuedPhase& phase) {
    if (workName(phase.marker.work).passes || !phase.percent || !phase.baseline_at.isValid()) {
        return std::nullopt;
    }
    const int done = *phase.percent - phase.baseline_percent;
    if (done < kWindowsContinuedMeasurePoints) {
        return std::nullopt;
    }
    const qint64 measured_ms = phase.baseline_at.msecsTo(phase.changed_at);
    // The time since the last change counts down the current point, and a share that stalls takes
    // off no more than one point's time: it is late, not nearly done.
    const qint64 since_ms = std::min(phase.changed_at.msecsTo(phase.progress_at),
                                     measured_ms / done);
    const qint64 left_ms = (qint64{kPercentAll - *phase.percent} * measured_ms / done) - since_ms;
    return (std::max<qint64>(left_ms, 0) + kMillisecondsPerSecond - 1) / kMillisecondsPerSecond;
}

QString windowsContinuedPhaseNotice(const WindowsContinuedPhase& phase) {
    return QStringLiteral(
               "%1: Windows is carrying out %2. This step cannot be stopped once it has started, "
               "and Windows continues it even if S.A.K. Utility is closed. Started at %3. %4")
        .arg(phase.step_summary,
             windowsContinuedWorkDescription(phase.marker),
             QLocale().toString(phase.started_at.time(), QLocale::ShortFormat),
             progressSentence(phase));
}

QString windowsContinuedExitNote(const WindowsContinuedPhase& phase) {
    return QStringLiteral(
               "%1: Windows is carrying out %2. Closing S.A.K. Utility will not stop it; Windows "
               "continues it. If you exit now, the rest of this step and anything queued after it "
               "do not run.")
        .arg(phase.step_summary, windowsContinuedWorkDescription(phase.marker));
}

QString windowsContinuedStepMessage(const QString& step_summary,
                                    const WindowsContinuedMarker& marker) {
    return QStringLiteral(
               "%1 may still be running in Windows: its script was stopped while Windows was "
               "carrying out %2, which Windows finishes on its own. The rest of this step did "
               "not run.")
        .arg(step_summary, windowsContinuedWorkDescription(marker));
}

}  // namespace sak
