// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file conversion_report_generator.cpp
/// @brief HTML and CSV report generation for OST conversion

#include "sak/conversion_report_generator.h"

#include "sak/app_paths.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/report_style_constants.h"

#include <QFile>
#include <QTextStream>

#include <algorithm>
#include <limits>

namespace sak {

namespace {
constexpr int kSecondsPerHour = 3600;
constexpr int kSha256PreviewChars = 16;
constexpr qsizetype kReportHtmlReserveChars = 8192;
constexpr char16_t kEmDashCodePoint = 0x2014;    // Unicode em dash (U+2014)
constexpr char16_t kEllipsisCodePoint = 0x2026;  // Unicode horizontal ellipsis (U+2026)
}  // namespace

// ======================================================================
// Public API
// ======================================================================

QString ConversionReportGenerator::generateHtmlReport(const OstConversionBatchResult& batch,
                                                      const QString& output_directory) {
    if (output_directory.trimmed().isEmpty()) {
        logError("ConversionReport: refusing to write report to a blank output directory");
        return {};
    }
    const QString html = buildReportHtml(batch);
    QString report_path = output_directory + QStringLiteral("/conversion_report.html");

    const auto folder = sak::app_paths::holdFolder(output_directory, true);
    if (!folder) {
        logError("ConversionReport: failed to create the HTML report's folder {}: {}",
                 output_directory.toStdString(),
                 folder.error().toStdString());
        return {};
    }

    // Staged under a random name in the held folder (never through a link) and renamed into
    // place whole, so a short or failed write can never truncate a previously good report.
    auto file = sak::no_follow::StagedFile::create(*folder,
                                                   QStringLiteral("conversion_report.html"));
    if (!file) {
        logError("ConversionReport: failed to open report {} for writing: {}",
                 report_path.toStdString(),
                 file.error().toStdString());
        return {};
    }
    file->device().setTextModeEnabled(true);  // CRLF line ends, as before

    {
        QTextStream out(&file->device());
        out << html;
        out.flush();
        if (out.status() != QTextStream::Ok) {
            logError("ConversionReport: stream error writing report {}", report_path.toStdString());
            return {};
        }
    }

    if (const auto published = file->publish(sak::no_follow::Publish::ReplaceName); !published) {
        logError("ConversionReport: failed to finalize report {}: {}",
                 report_path.toStdString(),
                 published.error().toStdString());
        return {};
    }

    logInfo("ConversionReport: report saved to {}", report_path.toStdString());
    return report_path;
}

QString ConversionReportGenerator::csvSafeCell(const QString& value) {
    QString cell = value;

    // Formula-injection guard: email subjects/senders/message-ids are attacker-controlled. A cell
    // a spreadsheet would evaluate as a formula (leading = + - @, or a leading tab/CR that some
    // parsers strip to reveal one) gets a single-quote prefix so Excel/Calc treat it as text.
    static const QString kFormulaLeads = QStringLiteral("=+-@\t\r\n");
    if (!cell.isEmpty() && kFormulaLeads.contains(cell.at(0))) {
        cell.prepend(QLatin1Char('\''));
    }

    // RFC 4180 quoting: wrap and double internal quotes if the cell contains a comma, quote,
    // newline, or carriage return.
    static const QString kMustQuote = QStringLiteral(",\"\n\r");
    const bool needs_quote = std::ranges::any_of(cell,
                                                 [](QChar c) { return kMustQuote.contains(c); });
    if (needs_quote) {
        cell.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QStringLiteral("\"%1\"").arg(cell);
    }
    return cell;
}

int ConversionReportGenerator::writeCsvDataRows(
    QTextStream& out,
    const QVector<PstItemDetail>& items,
    const QVector<QVector<MapiProperty>>& all_properties,
    const QList<QString>& sorted_names) {
    if (items.size() != all_properties.size()) {
        // items[i] and all_properties[i] are parallel; a size mismatch means the manifest
        // request is inconsistent. Surface it rather than silently emitting a truncated
        // manifest for the common prefix.
        logError(
            "ConversionReport: CSV item/property count mismatch ({} items vs {} property sets)",
            std::to_string(items.size()),
            std::to_string(all_properties.size()));
    }
    const qsizetype count = qMin(items.size(), all_properties.size());
    for (qsizetype i = 0; i < count; ++i) {
        const auto& item = items[i];

        out << item.node_id << "," << csvSafeCell(item.subject) << ","
            << csvSafeCell(item.sender_name) << "," << csvSafeCell(item.sender_email) << ","
            << csvSafeCell(item.date.toString(Qt::ISODate)) << "," << csvSafeCell(item.message_id);

        const auto& props = all_properties[i];
        QHash<QString, QString> prop_map;
        for (const auto& prop : props) {
            prop_map[prop.property_name] = prop.display_value;
        }

        for (const auto& name : sorted_names) {
            out << "," << csvSafeCell(prop_map.value(name));
        }

        out << "\n";
    }

    return static_cast<int>(qMin<qsizetype>(count, std::numeric_limits<int>::max()));
}

namespace {
// The sorted, bounded set of property names that become pivot columns for the manifest.
//
// Bound the pivot width: a hostile mail file can declare an unbounded number of distinct
// property names, and each becomes a column emitted for every item (O(items x names)).
// Legitimate manifests use far fewer; cap fail-closed so a crafted store cannot force
// quadratic CPU/disk use.
QList<QString> collectManifestPropertyColumns(
    const QVector<QVector<MapiProperty>>& all_properties) {
    QSet<QString> prop_names;
    for (const auto& props : all_properties) {
        for (const auto& prop : props) {
            prop_names.insert(prop.property_name);
        }
    }
    QList<QString> sorted_names = prop_names.values();
    std::ranges::sort(sorted_names);

    constexpr qsizetype kMaxPropertyColumns = 4096;
    if (sorted_names.size() > kMaxPropertyColumns) {
        logWarning(
            "ConversionReport: {} distinct property names exceeds column cap {} -- truncating",
            std::to_string(sorted_names.size()),
            std::to_string(kMaxPropertyColumns));
        sorted_names = sorted_names.mid(0, kMaxPropertyColumns);
    }
    return sorted_names;
}
}  // namespace

QString ConversionReportGenerator::generateCsvManifest(
    const QVector<PstItemDetail>& items,
    const QVector<QVector<MapiProperty>>& all_properties,
    const QString& output_directory) {
    if (output_directory.trimmed().isEmpty()) {
        logError("ConversionReport: refusing to write CSV to a blank output directory");
        return {};
    }
    QString csv_path = output_directory + QStringLiteral("/properties_manifest.csv");

    const auto folder = sak::app_paths::holdFolder(output_directory, true);
    if (!folder) {
        logError("ConversionReport: failed to create the properties manifest's folder {}: {}",
                 output_directory.toStdString(),
                 folder.error().toStdString());
        return {};
    }

    // Atomic write in the held folder: a short/failed write never truncates a previously good
    // manifest, and a link is never written through.
    auto file = sak::no_follow::StagedFile::create(*folder,
                                                   QStringLiteral("properties_manifest.csv"));
    if (!file) {
        logError("ConversionReport: failed to open CSV {} for writing: {}",
                 csv_path.toStdString(),
                 file.error().toStdString());
        return {};
    }
    file->device().setTextModeEnabled(true);  // CRLF line ends, as before

    int count = 0;
    {
        QTextStream out(&file->device());

        // Header row. The final fixed column carries item.message_id (see writeCsvDataRows),
        // so name it MessageId to match the value written (P10-47).
        out << "NodeId,Subject,SenderName,SenderEmail,Date,MessageId";

        const QList<QString> sorted_names = collectManifestPropertyColumns(all_properties);
        for (const auto& name : sorted_names) {
            out << "," << csvSafeCell(name);  // property names come from data -> escape them too
        }
        out << "\n";

        count = writeCsvDataRows(out, items, all_properties, sorted_names);

        out.flush();
        if (out.status() != QTextStream::Ok) {
            logError("ConversionReport: stream error writing CSV {}", csv_path.toStdString());
            return {};
        }
    }

    if (const auto published = file->publish(sak::no_follow::Publish::ReplaceName); !published) {
        logError("ConversionReport: failed to finalize CSV {}: {}",
                 csv_path.toStdString(),
                 published.error().toStdString());
        return {};
    }

    logInfo("ConversionReport: CSV manifest saved -- {} items", std::to_string(count));
    return csv_path;
}

// ======================================================================
// Private helpers
// ======================================================================

QString ConversionReportGenerator::buildSummaryStatsHtml(const OstConversionBatchResult& batch,
                                                         qint64 duration_ms) {
    QString html;
    auto add_stat = [&](const QString& value, const QString& label) {
        html += QStringLiteral(
                    "<div class='stat'><div class='stat-value'>%1</div>"
                    "<div class='stat-label'>%2</div></div>")
                    .arg(value, label);
    };

    add_stat(QString::number(batch.files_total), QStringLiteral("Files"));
    add_stat(QString::number(batch.files_succeeded), QStringLiteral("Succeeded"));
    if (batch.files_failed > 0) {
        add_stat(QStringLiteral("<span class='error'>%1</span>").arg(batch.files_failed),
                 QStringLiteral("Failed"));
    }
    add_stat(QString::number(batch.total_items_converted), QStringLiteral("Items Converted"));
    if (batch.total_items_skipped > 0) {
        add_stat(QString::number(batch.total_items_skipped), QStringLiteral("Not Mail, Left Out"));
    }
    if (batch.total_items_recovered > 0) {
        add_stat(QString::number(batch.total_items_recovered), QStringLiteral("Items Recovered"));
    }
    add_stat(formatBytes(batch.total_bytes_written), QStringLiteral("Total Output"));
    add_stat(formatDuration(duration_ms), QStringLiteral("Duration"));
    return html;
}

namespace {
// Render a SHA-256 digest as a short, HTML-safe preview. The digest is app-computed hex; a value
// that is empty or not pure hex is treated as absent (em-dash) rather than emitted -- this both
// validates it as hex and keeps it consistent with the other escaped columns (P10-48).
QString sha256PreviewHtml(const QString& sha256) {
    const auto is_hex = [](QChar c) {
        const char16_t u = c.unicode();
        return (u >= u'0' && u <= u'9') || (u >= u'a' && u <= u'f') || (u >= u'A' && u <= u'F');
    };
    if (sha256.isEmpty() || !std::ranges::all_of(sha256, is_hex)) {
        return QString(QChar(kEmDashCodePoint));
    }
    return sha256.left(kSha256PreviewChars) + QString(QChar(kEllipsisCodePoint));
}

// The CSS status class for one file-result row.
QString fileResultRowStatusClass(const OstConversionResult& result) {
    if (result.items_failed > 0 && result.items_converted == 0) {
        // A truncated deleted-item scan left items OUT of this output, so the row must not
        // read as a clean run just because nothing that WAS enumerated failed to write.
        return QStringLiteral("error");
    }
    if (result.items_failed > 0 || !result.recovery_complete || !result.errors.isEmpty()) {
        // A file with logged errors is not a clean success even when no item was
        // individually marked failed (e.g. a checksum/open/finalization error).
        return QStringLiteral("warn");
    }
    return QStringLiteral("success");
}
}  // namespace

QString ConversionReportGenerator::buildFileResultsTableHtml(
    const OstConversionBatchResult& batch) {
    QString html;
    html += QStringLiteral(
        "<h2>File Results</h2>"
        "<table><tr>"
        "<th>Source File</th>"
        "<th>Items</th>"
        "<th>Failed</th>"
        "<th>Recovered</th>"
        "<th>Output Size</th>"
        "<th>Duration</th>"
        "<th>SHA-256</th>"
        "</tr>");

    for (const auto& result : batch.file_results) {
        qint64 file_dur = 0;
        if (result.started.isValid() && result.finished.isValid()) {
            file_dur = result.started.msecsTo(result.finished);
        }

        const QString status_class = fileResultRowStatusClass(result);

        html += QStringLiteral(
                    "<tr><td>%1</td>"
                    "<td class='%2'>%3</td>"
                    "<td class='%4'>%5</td>"
                    "<td>%6</td>"
                    "<td>%7</td>"
                    "<td>%8</td>"
                    "<td class='hash-preview'>%9</td>"
                    "</tr>")
                    .arg(result.source_path.toHtmlEscaped())
                    .arg(status_class)
                    .arg(result.items_converted)
                    .arg(result.items_failed > 0 ? QStringLiteral("error") : QString())
                    .arg(result.items_failed)
                    .arg(result.items_recovered)
                    .arg(formatBytes(result.bytes_written))
                    .arg(formatDuration(file_dur))
                    .arg(sha256PreviewHtml(result.source_sha256));
    }

    html += QStringLiteral("</table>");
    return html;
}

QString ConversionReportGenerator::buildErrorLogHtml(const OstConversionBatchResult& batch) {
    const bool has_errors = std::ranges::any_of(batch.file_results,
                                                [](const OstConversionResult& result) {
                                                    return !result.errors.isEmpty();
                                                });
    if (!has_errors) {
        return {};
    }

    QString html;
    html += QStringLiteral(
        "<h2>Error Log</h2><table>"
        "<tr><th>File</th><th>Error</th></tr>");

    constexpr int kMaxReportErrors = 500;
    int error_count = 0;
    bool truncated = false;
    for (const auto& result : batch.file_results) {
        if (truncated) {
            break;
        }
        for (const auto& err : result.errors) {
            if (error_count >= kMaxReportErrors) {
                // More errors remain than we will render. Flag it so the truncation notice
                // is emitted exactly once below: the previous inner+outer break could exit
                // at an exact-cap boundary WITHOUT emitting it, silently dropping later
                // results' errors.
                truncated = true;
                break;
            }
            html += QStringLiteral("<tr><td>%1</td><td class='error'>%2</td></tr>")
                        .arg(result.source_path.toHtmlEscaped())
                        .arg(err.toHtmlEscaped());
            ++error_count;
        }
    }
    if (truncated) {
        html += QStringLiteral(
            "<tr><td colspan='2' class='warn'>"
            "... truncated (more errors omitted)</td></tr>");
    }

    html += QStringLiteral("</table>");
    return html;
}

QString ConversionReportGenerator::buildLeftOutHtml(const OstConversionBatchResult& batch) {
    QString rows;
    for (const auto& result : batch.file_results) {
        for (auto it = result.left_out_by_class.cbegin(); it != result.left_out_by_class.cend();
             ++it) {
            rows += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td></tr>")
                        .arg(result.source_path.toHtmlEscaped(), it.key().toHtmlEscaped())
                        .arg(it.value());
        }
    }
    if (rows.isEmpty()) {
        return {};
    }
    return QStringLiteral(
               "<h2>Left Out, by Message Class</h2>"
               "<p>An MBOX holds mail. These are not mail, so they were not converted and are not "
               "failures.</p>"
               "<table><tr><th>Source File</th><th>Message Class</th><th>Items</th></tr>%1</table>")
        .arg(rows);
}

QString ConversionReportGenerator::buildReportHtml(const OstConversionBatchResult& batch) {
    qint64 duration_ms = 0;
    if (batch.batch_started.isValid() && batch.batch_finished.isValid()) {
        duration_ms = batch.batch_started.msecsTo(batch.batch_finished);
    }

    QString html;
    html.reserve(kReportHtmlReserveChars);

    html += QString::fromLatin1(report::kEnterpriseReportDocumentOpen)
                .arg(QStringLiteral("S.A.K. Utility - Conversion Report"),
                     report::enterpriseReportStyleSheet());

    html += QStringLiteral("<h1>Conversion Report</h1>");
    html += QStringLiteral("<p>Generated by S.A.K. Utility on %1</p>")
                .arg(batch.batch_finished.toString(Qt::RFC2822Date));

    html += QStringLiteral("<h2>Summary</h2><div>");
    html += buildSummaryStatsHtml(batch, duration_ms);
    html += QStringLiteral("</div>");

    html += buildFileResultsTableHtml(batch);
    html += buildLeftOutHtml(batch);
    html += buildErrorLogHtml(batch);

    html += QStringLiteral(
        "<div class='footer'>"
        "Report generated by <b>S.A.K. Utility</b> "
        "(Swiss Army Knife Utility for PC Technicians)"
        "</div></div></body></html>");

    return html;
}

QString ConversionReportGenerator::formatDuration(qint64 ms) {
    if (ms < kMillisecondsPerSecond) {
        return QStringLiteral("%1 ms").arg(ms);
    }

    const qint64 total_sec = ms / kMillisecondsPerSecond;

    if (total_sec < kSecondsPerMinute) {
        return QStringLiteral("%1 s").arg(total_sec);
    }

    qint64 minutes = total_sec / kSecondsPerMinute;
    const qint64 seconds = total_sec % kSecondsPerMinute;

    if (minutes < kSecondsPerMinute) {
        return QStringLiteral("%1 min %2 s").arg(minutes).arg(seconds);
    }

    const qint64 hours = total_sec / kSecondsPerHour;
    minutes = (total_sec % kSecondsPerHour) / kSecondsPerMinute;
    return QStringLiteral("%1 h %2 min").arg(hours).arg(minutes);
}

QString ConversionReportGenerator::formatBytes(qint64 bytes) {
    // KB now renders to one decimal instead of truncating with integer division, which is what
    // every other compact caller already did. 1536 bytes reads "1.5 KB" rather than "1 KB".
    return sak::formatBytes(bytes);
}

}  // namespace sak
