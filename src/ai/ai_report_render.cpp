// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_report_render.cpp
/// @brief The AI session report's data and renderers, moved unchanged out of the assistant panel
/// (src/gui/ai_assistant_panel.cpp); see ai_report_render.h.

#include "sak/ai/ai_report_render.h"

#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_human_gate_store.h"
#include "sak/app_paths.h"
#include "sak/format_utils.h"
#include "sak/no_follow_fs.h"
#include "sak/report_style_constants.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <expected>
#include <utility>

namespace sak::ai {

namespace {

constexpr int kDefaultCleanReportMaxChars = kAiReportLineMaxChars;
constexpr int kReportNormalizedKeyMaxChars = 160;
constexpr int kReportFindingSeverityMaxChars = 80;
constexpr int kReportFindingDetailMaxChars = 500;
constexpr int kReportChatNameMaxChars = 240;
constexpr int kReportPathMaxChars = 500;
constexpr int kReportSummaryMaxChars = 420;
constexpr int kReportWarningMaxChars = 500;
constexpr int kReportTranscriptExcerptLimit = 25;
constexpr int kReportTranscriptExcerptMaxChars = 900;
constexpr int kReportHtmlSessionMaxChars = 80;
constexpr int kReportHtmlSeverityMaxChars = 80;
constexpr int kReportHtmlFindingTitleMaxChars = 300;
constexpr int kReportHtmlFindingDetailMaxChars = 700;
constexpr int kReportHtmlArtifactLabelMaxChars = 260;
constexpr int kReportHtmlPhaseIdMaxChars = 120;
constexpr int kReportHtmlStatusMaxChars = 80;
constexpr int kReportHtmlDurationMaxChars = 40;
constexpr int kReportHtmlPhaseSummaryMaxChars = 500;
constexpr int kReportHtmlTimestampMaxChars = 80;
constexpr int kReportHtmlActivityKindMaxChars = 80;
constexpr int kReportHtmlActivitySummaryMaxChars = 600;
constexpr int kReportHtmlPathMaxChars = 700;
constexpr int kReportHtmlSummaryItemLimit = 3;
constexpr int kReportHtmlEvidenceItemLimit = 18;
constexpr int kReportHtmlNextStepItemLimit = 10;
constexpr int kReportHtmlRiskItemLimit = 10;
constexpr int kReportHtmlActionItemLimit = 10;
constexpr int kReportHtmlEvidenceNoteItemLimit = 8;
constexpr int kReportHtmlWarningItemLimit = 3;
constexpr int kReportHtmlFindingLimit = 12;
constexpr int kReportHtmlTimelineActivityLimit = 18;
constexpr int kReadableDurationMillisecondsPerSecond = 1000;
constexpr double kReadableDurationMillisecondsPerSecondF = 1000.0;
constexpr int kReportRiskLineLimit = 12;
constexpr int kReportActionLineLimit = 14;
constexpr int kReportEvidenceSnapshotLineLimit = 24;
constexpr int kReportArtifactMarkdownLabelMaxChars = 220;
constexpr int kReportDefaultHtmlListItemLimit = 12;

QStringList jsonStringList(const QJsonValue& value) {
    QStringList values;
    if (value.isArray()) {
        const auto array = value.toArray();
        for (const auto& entry : array) {
            const QString text = entry.toString().trimmed();
            if (!text.isEmpty()) {
                values << text;
            }
        }
    } else {
        const QString text = value.toString().trimmed();
        if (!text.isEmpty()) {
            values << text;
        }
    }
    return values;
}

}  // namespace

AiReportFormat aiReportFormat(bool markdown, bool plain_text) {
    if (markdown) {
        return AiReportFormat::Markdown;
    }
    if (plain_text) {
        return AiReportFormat::PlainText;
    }
    return AiReportFormat::Html;
}

QString aiReportSuffix(AiReportFormat format) {
    switch (format) {
    case AiReportFormat::Markdown:
        return QStringLiteral("md");
    case AiReportFormat::PlainText:
        return QStringLiteral("txt");
    case AiReportFormat::Html:
    default:
        return QStringLiteral("html");
    }
}

namespace {

QString cleanReportText(const QString& value, int max_chars = kDefaultCleanReportMaxChars) {
    QString text = CredentialStore::redactSecrets(value).simplified();
    if (max_chars > 0 && text.size() > max_chars) {
        text = text.left(max_chars - 3) + QStringLiteral("...");
    }
    return text;
}

QString normalizedReportKey(QString value) {
    value = cleanReportText(value, 0).toLower();
    value.remove(QRegularExpression(QStringLiteral(
        R"(\b(low|medium|high|critical|info|informational|unknown|review|risk|issue)\s*:)")));
    value.replace(QRegularExpression(QStringLiteral(R"([^a-z0-9]+)")), QStringLiteral(" "));
    return value.simplified().left(kReportNormalizedKeyMaxChars);
}

void appendUniqueReportLine(QStringList* lines, const QString& value, int max_items) {
    if (lines == nullptr) {
        return;
    }
    const QString text = cleanReportText(value);
    if (text.isEmpty() || lines->contains(text) || lines->size() >= max_items) {
        return;
    }
    lines->append(text);
}

bool reportLineLooksOperationalNoise(const QString& value) {
    const QString text = value.trimmed().toLower();
    return text.contains(QStringLiteral("subagent exceeded advisory token budget")) ||
           text.contains(QStringLiteral("did not run local commands")) ||
           text.contains(QStringLiteral("reviewed the available workflow context only")) ||
           text.contains(QStringLiteral("checked whether each stated diagnostic conclusion"));
}

void appendReportFinding(QVector<AiReportFinding>* findings,
                         const QString& severity,
                         const QString& title,
                         const QString& detail) {
    if (findings == nullptr) {
        return;
    }
    const QString clean_title = cleanReportText(title, 260);
    if (clean_title.isEmpty() || reportLineLooksOperationalNoise(clean_title)) {
        return;
    }
    const QString key = normalizedReportKey(clean_title);
    for (const auto& existing : *findings) {
        if (normalizedReportKey(existing.title) == key) {
            return;
        }
    }
    findings->append({
        .severity = cleanReportText(severity, kReportFindingSeverityMaxChars),
        .title = clean_title,
        .detail = cleanReportText(detail, kReportFindingDetailMaxChars),
    });
}

void appendReportRisk(AiReportData* data, const QString& risk) {
    if ((data == nullptr) || reportLineLooksOperationalNoise(risk)) {
        return;
    }
    appendUniqueReportLine(&data->risks, risk, kReportRiskLineLimit);
}

}  // namespace

QVector<AiReportArtifact> aiCollectReportArtifacts(const QString& artifact_root_path,
                                                   const QString& report_path) {
    QVector<AiReportArtifact> artifacts;
    if (artifact_root_path.isEmpty()) {
        return artifacts;
    }
    const QDir artifact_root(artifact_root_path);
    QDirIterator iter(artifact_root.absolutePath(), QDir::Files, QDirIterator::Subdirectories);
    while (iter.hasNext()) {
        const QString path = iter.next();
        const QString normalized = QFileInfo(path).absoluteFilePath();
        QString normalized_slash = normalized;
        normalized_slash.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (normalized == QFileInfo(report_path).absoluteFilePath() ||
            normalized_slash.contains(QStringLiteral("/reports/"))) {
            continue;
        }
        const QString folder = artifact_root.relativeFilePath(path).section(QLatin1Char('/'), 0, 0);
        artifacts.append({
            .label = QStringLiteral("[%1] %2").arg(folder, QFileInfo(path).fileName()),
            .target = path,
            .type = QStringLiteral("file"),
        });
    }
    return artifacts;
}

QVector<AiReportArtifact> aiCollectReportSources(const QVector<OpenAIUrlCitation>& citations) {
    QVector<AiReportArtifact> sources;
    QSet<QString> seen;
    for (const auto& citation : citations) {
        if (citation.url.trimmed().isEmpty() || seen.contains(citation.url)) {
            continue;
        }
        seen.insert(citation.url);
        const QString label = citation.title.isEmpty()
                                  ? citation.url
                                  : QStringLiteral("%1 - %2").arg(citation.title, citation.url);
        sources.append({.label = label, .target = citation.url, .type = QStringLiteral("url")});
    }
    return sources;
}

QStringList aiCleanTranscriptLines(const QStringList& raw_lines) {
    QStringList transcript;
    for (const auto& line : raw_lines) {
        const QString text = cleanReportText(line, 2400);
        if (!text.isEmpty()) {
            transcript << text;
        }
    }
    return transcript;
}

namespace {

void appendStructuredFinding(const QJsonObject& finding, AiReportData* data) {
    if ((data == nullptr) || finding.isEmpty()) {
        return;
    }
    QString severity = finding.value(QStringLiteral("severity")).toString().trimmed();
    QString title = finding.value(QStringLiteral("title")).toString().trimmed();
    const QString recommendation =
        finding.value(QStringLiteral("recommendation")).toString().trimmed();
    const QStringList evidence_refs =
        jsonStringList(finding.value(QStringLiteral("evidence_refs")));

    if (severity.isEmpty()) {
        severity = QStringLiteral("Review");
    }
    if (title.isEmpty()) {
        title = recommendation;
    }

    QStringList detail_parts;
    if (!recommendation.isEmpty() && recommendation.compare(title, Qt::CaseInsensitive) != 0) {
        detail_parts << QStringLiteral("Recommendation: %1").arg(recommendation);
    }
    if (!evidence_refs.isEmpty()) {
        detail_parts
            << QStringLiteral("Evidence: %1").arg(evidence_refs.join(QStringLiteral(", ")));
    }
    appendReportFinding(&data->findings, severity, title, detail_parts.join(QStringLiteral(" ")));
}

void appendSubagentReportData(const QJsonObject& result, AiReportData* data) {
    if ((data == nullptr) || result.isEmpty()) {
        return;
    }
    appendUniqueReportLine(&data->summaries,
                           result.value(QStringLiteral("summary")).toString(),
                           kReportHtmlSummaryItemLimit);
    const auto findings = result.value(QStringLiteral("findings")).toArray();
    for (const auto& entry : findings) {
        if (entry.isObject()) {
            appendStructuredFinding(entry.toObject(), data);
        }
    }
    for (const auto& action : jsonStringList(result.value(QStringLiteral("actions_taken")))) {
        if (!reportLineLooksOperationalNoise(action)) {
            appendUniqueReportLine(&data->actions, action, kReportActionLineLimit);
        }
    }
    for (const auto& step :
         jsonStringList(result.value(QStringLiteral("recommended_next_steps")))) {
        appendUniqueReportLine(&data->next_steps, step, kReportRiskLineLimit);
    }
    for (const auto& risk : jsonStringList(result.value(QStringLiteral("risks")))) {
        appendReportRisk(data, risk);
    }
}

bool isUsefulEvidenceLine(const QString& line) {
    const QString text = line.trimmed();
    if (text.isEmpty() || text.startsWith(QStringLiteral("=="))) {
        return false;
    }
    static const QStringList kLabels{
        QStringLiteral("OsName"),
        QStringLiteral("OsBuildNumber"),
        QStringLiteral("WindowsVersion"),
        QStringLiteral("CsManufacturer"),
        QStringLiteral("CsModel"),
        QStringLiteral("CsTotalPhysicalMemory"),
        QStringLiteral("LastBootUpTime"),
        QStringLiteral("LocalDateTime"),
        QStringLiteral("DriveLetter"),
        QStringLiteral("FileSystemLabel"),
        QStringLiteral("HealthStatus"),
        QStringLiteral("OperationalStatus"),
        QStringLiteral("SizeRemaining"),
        QStringLiteral("FriendlyName"),
        QStringLiteral("Model"),
        QStringLiteral("Status"),
        QStringLiteral("InterfaceType"),
        QStringLiteral("AMServiceEnabled"),
        QStringLiteral("AntivirusEnabled"),
        QStringLiteral("RealTimeProtectionEnabled"),
        QStringLiteral("AntivirusSignatureLastUpdated"),
    };
    for (const auto& label : kLabels) {
        if (text.startsWith(label + QStringLiteral(" "))) {
            return true;
        }
    }
    return text.startsWith(QStringLiteral("[warning]")) ||
           text.contains(QStringLiteral("Microsoft-Windows-TPM-WMI")) ||
           text.contains(QStringLiteral("Service Control Manager")) ||
           text.contains(QStringLiteral("WindowsUpdateClient")) ||
           text.contains(QStringLiteral("DistributedCOM"));
}

void appendToolEvidenceSnapshot(const QJsonObject& tool_result, AiReportData* data) {
    if ((data == nullptr) || tool_result.isEmpty()) {
        return;
    }
    const QString stdout_text = tool_result.value(QStringLiteral("stdout")).toString();
    const auto lines = stdout_text.split(QRegularExpression(QStringLiteral(R"(\r?\n)")));
    for (const auto& line : lines) {
        if (data->evidence_snapshot.size() >= kReportEvidenceSnapshotLineLimit) {
            break;
        }
        if (isUsefulEvidenceLine(line)) {
            appendUniqueReportLine(&data->evidence_snapshot,
                                   line,
                                   kReportEvidenceSnapshotLineLimit);
        }
    }
    const QString stderr_text = tool_result.value(QStringLiteral("stderr")).toString().trimmed();
    if (!stderr_text.isEmpty()) {
        appendUniqueReportLine(&data->evidence_notes,
                               QStringLiteral("Command stderr: %1").arg(stderr_text),
                               kReportHtmlEvidenceItemLimit);
    }
}

void appendPhaseReportData(const AiPhaseExecution& phase, AiReportData* data) {
    if (data == nullptr) {
        return;
    }
    if (!phase.error_message.trimmed().isEmpty()) {
        appendReportFinding(
            &data->findings, QStringLiteral("Issue"), phase.phase_id, phase.error_message);
    }
    if (!phase.skip_reason.trimmed().isEmpty()) {
        appendUniqueReportLine(&data->evidence_notes,
                               phase.skip_reason,
                               kReportHtmlEvidenceItemLimit);
    }
    appendSubagentReportData(phase.metadata.value(QStringLiteral("result")).toObject(), data);
    appendSubagentReportData(phase.metadata.value(QStringLiteral("subagent_result")).toObject(),
                             data);
    appendToolEvidenceSnapshot(phase.tool_result, data);
}

void appendActivityReportData(const AiActivityEvent& activity, AiReportData* data) {
    if (data == nullptr) {
        return;
    }
    if (!activity.error.trimmed().isEmpty()) {
        appendReportFinding(
            &data->findings, QStringLiteral("Issue"), activity.kind, activity.error);
    }
    if (!activity.question_for_human.trimmed().isEmpty()) {
        appendUniqueReportLine(&data->evidence_notes,
                               activity.question_for_human,
                               kReportHtmlEvidenceItemLimit);
    }
    const QJsonObject tool_result =
        activity.metadata.value(QStringLiteral("tool_result")).toObject();
    if (tool_result.value(QStringLiteral("success")).toBool(true)) {
        return;
    }
    const QString detail = tool_result.value(QStringLiteral("error_message")).toString();
    appendReportFinding(&data->findings,
                        QStringLiteral("Issue"),
                        activity.phase_id.isEmpty() ? activity.kind : activity.phase_id,
                        detail);
}

QString overallReportStatus(const AiReportData& data) {
    for (const auto& finding : data.findings) {
        if (finding.severity.compare(QStringLiteral("Issue"), Qt::CaseInsensitive) == 0 ||
            finding.severity.compare(QStringLiteral("Risk"), Qt::CaseInsensitive) == 0 ||
            finding.severity.compare(QStringLiteral("High"), Qt::CaseInsensitive) == 0 ||
            finding.severity.compare(QStringLiteral("Critical"), Qt::CaseInsensitive) == 0 ||
            finding.severity.compare(QStringLiteral("Medium"), Qt::CaseInsensitive) == 0) {
            return QStringLiteral("Attention recommended");
        }
    }
    if (!data.risks.isEmpty()) {
        return QStringLiteral("Evidence incomplete");
    }
    return data.activities.isEmpty() && data.phases.isEmpty()
               ? QStringLiteral("No completed work recorded")
               : QStringLiteral("No blocking issues recorded");
}

void appendListSection(QStringList* lines,
                       const QString& heading,
                       const QStringList& items,
                       const QString& empty_text) {
    lines->append(QStringLiteral("## %1").arg(heading));
    lines->append(QString());
    if (items.isEmpty()) {
        lines->append(QStringLiteral("- %1").arg(empty_text));
    } else {
        for (const auto& item : items) {
            lines->append(
                QStringLiteral("- %1").arg(cleanReportText(item, kDefaultCleanReportMaxChars)));
        }
    }
    lines->append(QString());
}

void appendFindingSection(QStringList* lines, const QVector<AiReportFinding>& findings) {
    lines->append(QStringLiteral("## Key Findings"));
    lines->append(QString());
    if (findings.isEmpty()) {
        lines->append(QStringLiteral("- No issues were identified in the recorded evidence."));
    } else {
        int emitted = 0;
        for (const auto& finding : findings) {
            if (emitted >= kReportHtmlFindingLimit) {
                lines->append(QStringLiteral(
                    "- Additional lower-priority findings are retained in the session trace."));
                break;
            }
            lines->append(
                QStringLiteral("- **%1:** %2")
                    .arg(finding.severity.isEmpty() ? QStringLiteral("Review") : finding.severity,
                         finding.title));
            if (!finding.detail.isEmpty()) {
                lines->append(QStringLiteral("  - %1").arg(finding.detail));
            }
            ++emitted;
        }
    }
    lines->append(QString());
}

void appendArtifactSection(QStringList* lines,
                           const QString& heading,
                           const QVector<AiReportArtifact>& artifacts) {
    lines->append(QStringLiteral("## %1").arg(heading));
    lines->append(QString());
    if (artifacts.isEmpty()) {
        lines->append(QStringLiteral("- None recorded."));
    } else {
        for (const auto& artifact : artifacts) {
            const QString target = artifact.type == QLatin1String("url")
                                       ? CredentialStore::redactSecrets(artifact.target)
                                       : QUrl::fromLocalFile(artifact.target).toString();
            lines->append(
                QStringLiteral("- [%1](%2)")
                    .arg(cleanReportText(artifact.label, kReportArtifactMarkdownLabelMaxChars),
                         target));
        }
    }
    lines->append(QString());
}

void appendActivitySection(QStringList* lines, const QVector<AiActivityEvent>& activities) {
    lines->append(QStringLiteral("## Workflow Timeline"));
    lines->append(QString());
    if (activities.isEmpty()) {
        lines->append(QStringLiteral("- No activity events were recorded."));
    } else {
        const int start = std::max(0, static_cast<int>(activities.size()) - 18);
        for (int i = start; i < activities.size(); ++i) {
            const auto& activity = activities.at(i);
            const QString when = activity.timestamp_utc.isValid()
                                     ? activity.timestamp_utc.toString(Qt::ISODateWithMs)
                                     : QStringLiteral("unknown-time");
            lines->append(QStringLiteral("- %1 `%2` %3: %4")
                              .arg(when,
                                   aiStatusShownAs(activity.state),
                                   activity.kind,
                                   cleanReportText(activity.summary, kDefaultCleanReportMaxChars)));
        }
    }
    lines->append(QString());
}

QString reportGeneratedAtUtc() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QString phaseStatusLabel(const AiPhaseExecution& phase) {
    if (phase.skipped) {
        return QStringLiteral("Skipped");
    }
    return phase.success ? QStringLiteral("Completed") : QStringLiteral("Needs attention");
}

QString phaseSummary(const AiPhaseExecution& phase) {
    const QJsonObject result = phase.metadata.value(QStringLiteral("result")).toObject();
    QString summary = result.value(QStringLiteral("summary")).toString().trimmed();
    if (summary.isEmpty()) {
        summary = phase.metadata.value(QStringLiteral("summary")).toString().trimmed();
    }
    if (summary.isEmpty() && !phase.error_message.trimmed().isEmpty()) {
        summary = phase.error_message.trimmed();
    }
    if (summary.isEmpty() && !phase.skip_reason.trimmed().isEmpty()) {
        summary = phase.skip_reason.trimmed();
    }
    return cleanReportText(summary.isEmpty() ? phase.phase_id : summary, kReportSummaryMaxChars);
}

QString durationText(qint64 duration_ms) {
    if (duration_ms <= 0) {
        return QStringLiteral("<1 sec");
    }
    if (duration_ms < kReadableDurationMillisecondsPerSecond) {
        return QStringLiteral("%1 ms").arg(duration_ms);
    }
    return QStringLiteral("%1 sec").arg(QString::number(
        static_cast<double>(duration_ms) / kReadableDurationMillisecondsPerSecondF, 'f', 1));
}

// Any chat can be exported, about anything, so the report is named for what it holds.
constexpr auto kAiReportTitle = "AI Session Report";

void appendReportMetadataMarkdown(QStringList* lines,
                                  const AiReportData& data,
                                  const QString& report_path) {
    const QString session_url = QUrl::fromLocalFile(data.session.path).toString();
    const QString report_dir = QFileInfo(report_path).absolutePath();
    *lines << QStringLiteral("# %1").arg(QLatin1String(kAiReportTitle)) << QString();
    *lines << QStringLiteral("- Status: **%1**").arg(overallReportStatus(data));
    *lines << QStringLiteral("- Generated: %1 UTC").arg(reportGeneratedAtUtc());
    *lines << QStringLiteral("- Session: `%1`").arg(data.session.id);
    *lines << QStringLiteral("- Chat name: %1")
                  .arg(cleanReportText(data.session.title, kReportChatNameMaxChars));
    *lines << QStringLiteral("- Report directory: [%1](%2)")
                  .arg(cleanReportText(QDir::toNativeSeparators(report_dir), kReportPathMaxChars),
                       QUrl::fromLocalFile(report_dir).toString());
    *lines << QStringLiteral("- Session directory: [%1](%2)")
                  .arg(cleanReportText(QDir::toNativeSeparators(data.session.path),
                                       kReportPathMaxChars),
                       session_url);
    *lines << QStringLiteral("- Tool calls: %1").arg(data.tool_calls);
    *lines << QStringLiteral("- Total tokens: %1").arg(data.tokens.total_tokens);
    *lines << QString();
}

void appendReportBodyMarkdown(QStringList* lines, const AiReportData& data) {
    appendListSection(lines,
                      QStringLiteral("Executive Summary"),
                      data.summaries,
                      QStringLiteral(
                          "The workflow completed, but no narrative summary was recorded."));
    appendFindingSection(lines, data.findings);
    appendListSection(lines,
                      QStringLiteral("Evidence Snapshot"),
                      data.evidence_snapshot,
                      QStringLiteral("No structured evidence snapshot was available."));
    appendListSection(lines,
                      QStringLiteral("Recommended Next Steps"),
                      data.next_steps,
                      data.findings.isEmpty()
                          ? QStringLiteral("Continue normal monitoring.")
                          : QStringLiteral(
                                "Review the findings and rerun incomplete checks as needed."));
    appendListSection(lines,
                      QStringLiteral("Evidence Limits and Risks"),
                      data.risks,
                      QStringLiteral("No evidence limitations were recorded."));
    appendListSection(lines,
                      QStringLiteral("Work Performed"),
                      data.actions,
                      QStringLiteral("No change actions were recorded."));
    appendListSection(lines,
                      QStringLiteral("Evidence Notes"),
                      data.evidence_notes,
                      QStringLiteral("No extra evidence notes were recorded."));
    appendActivitySection(lines, data.activities);
    appendArtifactSection(lines, QStringLiteral("Evidence Artifacts"), data.artifacts);
    appendArtifactSection(lines, QStringLiteral("Sources"), data.sources);
}

void appendReportTranscriptMarkdown(QStringList* lines, const AiReportData& data) {
    *lines << QStringLiteral("## Appendix: Raw Transcript Excerpts") << QString();
    if (data.transcript.isEmpty()) {
        *lines << QStringLiteral("- No transcript entries were recorded.");
    } else {
        *lines << QStringLiteral(
            "These excerpts are for audit/debugging. The sections above are the technician "
            "report.");
        *lines << QString();
        for (const auto& entry : data.transcript.mid(0, kReportTranscriptExcerptLimit)) {
            *lines << QStringLiteral("- %1").arg(
                cleanReportText(entry, kReportTranscriptExcerptMaxChars));
        }
    }
    *lines << QString();
    if (!data.activity_warning.isEmpty()) {
        *lines << QStringLiteral("- Activity warning: %1")
                      .arg(cleanReportText(data.activity_warning, kReportWarningMaxChars));
    }
    if (!data.gate_warning.isEmpty()) {
        *lines << QStringLiteral("- Human-gate warning: %1")
                      .arg(cleanReportText(data.gate_warning, kReportWarningMaxChars));
    }
    if (!data.memory_warning.isEmpty()) {
        *lines << QStringLiteral("- Memory warning: %1")
                      .arg(cleanReportText(data.memory_warning, kReportWarningMaxChars));
    }
}

QString renderReportMarkdown(const AiReportData& data, const QString& report_path) {
    QStringList lines;
    appendReportMetadataMarkdown(&lines, data, report_path);
    appendReportBodyMarkdown(&lines, data);
    appendReportTranscriptMarkdown(&lines, data);
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString markdownReportToPlainText(const QString& markdown) {
    QStringList plain_lines;
    for (QString line : markdown.split(QLatin1Char('\n'))) {
        line.replace(QRegularExpression(QStringLiteral(R"(^#{1,6}\s*)")), QString());
        line.replace(QRegularExpression(QStringLiteral(R"(\[([^\]]+)\]\(([^)]+)\))")),
                     QStringLiteral("\\1 (\\2)"));
        line.replace(QStringLiteral("**"), QString());
        line.replace(QLatin1Char('`'), QString());
        plain_lines << line;
    }
    return plain_lines.join(QLatin1Char('\n'));
}

QString htmlText(const QString& value, int max_chars = 0) {
    return cleanReportText(value, max_chars).toHtmlEscaped();
}

QString htmlList(const QStringList& items,
                 const QString& empty_text,
                 int max_items = kReportDefaultHtmlListItemLimit) {
    QStringList lines;
    if (items.isEmpty()) {
        return QStringLiteral("<p class=\"empty\">%1</p>").arg(htmlText(empty_text));
    }
    const int limit = std::min(max_items, static_cast<int>(items.size()));
    lines << QStringLiteral("<ul>");
    for (int i = 0; i < limit; ++i) {
        lines << QStringLiteral("<li>%1</li>")
                     .arg(htmlText(items.at(i), kReportTranscriptExcerptMaxChars));
    }
    if (items.size() > limit) {
        lines << QStringLiteral("<li>%1 retained in the session trace.</li>")
                     .arg(countOf(items.size() - limit,
                                  QStringLiteral("more item"),
                                  QStringLiteral("more items")));
    }
    lines << QStringLiteral("</ul>");
    return lines.join(QString());
}

QString htmlSeverityClass(const QString& severity) {
    const QString value = severity.trimmed().toLower();
    if (value.contains(QStringLiteral("critical")) || value.contains(QStringLiteral("high")) ||
        value.contains(QStringLiteral("issue"))) {
        return QStringLiteral("sev-high");
    }
    if (value.contains(QStringLiteral("medium")) || value.contains(QStringLiteral("risk"))) {
        return QStringLiteral("sev-med");
    }
    if (value.contains(QStringLiteral("low")) || value.contains(QStringLiteral("info"))) {
        return QStringLiteral("sev-low");
    }
    return QStringLiteral("sev-review");
}

QString htmlFindingCards(const QVector<AiReportFinding>& findings) {
    if (findings.isEmpty()) {
        return QStringLiteral(
            "<p class=\"empty\">No issues were identified in the recorded evidence.</p>");
    }
    QStringList cards;
    cards << QStringLiteral("<div class=\"finding-grid\">");
    const int limit = std::min(kReportHtmlFindingLimit, static_cast<int>(findings.size()));
    for (int i = 0; i < limit; ++i) {
        const auto& finding = findings.at(i);
        const QString severity = finding.severity.isEmpty() ? QStringLiteral("Review")
                                                            : finding.severity;
        cards << QStringLiteral(
                     "<article class=\"finding %1\"><div class=\"severity\">%2</div>"
                     "<h3>%3</h3>")
                     .arg(htmlSeverityClass(severity),
                          htmlText(severity, kReportHtmlSeverityMaxChars),
                          htmlText(finding.title, kReportHtmlFindingTitleMaxChars));
        if (!finding.detail.isEmpty()) {
            cards << QStringLiteral("<p>%1</p>")
                         .arg(htmlText(finding.detail, kReportHtmlFindingDetailMaxChars));
        }
        cards << QStringLiteral("</article>");
    }
    if (findings.size() > limit) {
        cards << QStringLiteral("<p class=\"note\">The session trace retains %1.</p>")
                     .arg(countOf(findings.size() - limit,
                                  QStringLiteral("additional lower-priority finding"),
                                  QStringLiteral("additional lower-priority findings")));
    }
    cards << QStringLiteral("</div>");
    return cards.join(QString());
}

QString htmlArtifactList(const QVector<AiReportArtifact>& artifacts) {
    if (artifacts.isEmpty()) {
        return QStringLiteral("<p class=\"empty\">None recorded.</p>");
    }
    QStringList lines;
    lines << QStringLiteral("<ul>");
    for (const auto& artifact : artifacts) {
        const QString target = artifact.type == QLatin1String("url")
                                   ? CredentialStore::redactSecrets(artifact.target)
                                   : QUrl::fromLocalFile(artifact.target).toString();
        lines << QStringLiteral("<li><a href=\"%1\">%2</a></li>")
                     .arg(target.toHtmlEscaped(),
                          htmlText(artifact.label, kReportHtmlArtifactLabelMaxChars));
    }
    lines << QStringLiteral("</ul>");
    return lines.join(QString());
}

QString htmlWorkflowTimeline(const QVector<AiPhaseExecution>& phases,
                             const QVector<AiActivityEvent>& activities) {
    QStringList rows;
    if (!phases.isEmpty()) {
        rows << QStringLiteral(
            "<table><thead><tr><th>Phase</th><th>Status</th><th>Duration</th><th>Summary</th></"
            "tr></thead><tbody>");
        for (const auto& phase : phases) {
            rows << QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td></tr>")
                        .arg(htmlText(phase.phase_id, kReportHtmlPhaseIdMaxChars),
                             htmlText(phaseStatusLabel(phase), kReportHtmlStatusMaxChars),
                             htmlText(durationText(phase.duration_ms), kReportHtmlDurationMaxChars),
                             htmlText(phaseSummary(phase), kReportHtmlPhaseSummaryMaxChars));
        }
        rows << QStringLiteral("</tbody></table>");
        return rows.join(QString());
    }
    if (activities.isEmpty()) {
        return QStringLiteral("<p class=\"empty\">No workflow timeline was recorded.</p>");
    }
    rows << QStringLiteral("<ul>");
    const int start =
        std::max(0, static_cast<int>(activities.size()) - kReportHtmlTimelineActivityLimit);
    for (int i = start; i < activities.size(); ++i) {
        const auto& activity = activities.at(i);
        const QString when = activity.timestamp_utc.isValid()
                                 ? activity.timestamp_utc.toString(Qt::ISODateWithMs)
                                 : QStringLiteral("unknown-time");
        rows << QStringLiteral("<li><span class=\"mono\">%1</span> %2: %3</li>")
                    .arg(htmlText(when, kReportHtmlTimestampMaxChars),
                         htmlText(activity.kind, kReportHtmlActivityKindMaxChars),
                         htmlText(activity.summary, kReportHtmlActivitySummaryMaxChars));
    }
    rows << QStringLiteral("</ul>");
    return rows.join(QString());
}

QString htmlTranscriptAppendix(const QStringList& transcript) {
    if (transcript.isEmpty()) {
        return QStringLiteral("<p class=\"empty\">No transcript entries were recorded.</p>");
    }
    QStringList lines;
    lines << QStringLiteral(
        "<details><summary>Raw transcript excerpts for audit/debugging</summary>");
    lines << QStringLiteral(
        "<p class=\"note\">The sections above are the technician report. "
        "This appendix is intentionally abridged.</p><ol>");
    for (const auto& entry : transcript.mid(0, kReportTranscriptExcerptLimit)) {
        lines
            << QStringLiteral("<li>%1</li>").arg(htmlText(entry, kReportTranscriptExcerptMaxChars));
    }
    lines << QStringLiteral("</ol></details>");
    return lines.join(QString());
}

int completedReportPhaseCount(const AiReportData& data) {
    return static_cast<int>(
        std::count_if(data.phases.cbegin(), data.phases.cend(), [](const auto& phase) {
            return phase.ran && phase.success && !phase.skipped;
        }));
}

void appendReportHtmlDocumentStart(QStringList* html, const AiReportData& data) {
    *html << QStringLiteral(
                 "<!doctype html><html><head><meta charset=\"utf-8\">"
                 "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                 "<title>AI Session Report</title>") +
                 QString::fromLatin1(sak::report::kHtmlStyleTagOpen) +
                 report::aiHealthReportStyleSheet() +
                 QString::fromLatin1(sak::report::kHtmlStyleHeadMainCloseOpen);
    *html << QStringLiteral(
                 "<div class=\"hero\"><span class=\"badge\">%1</span><h1>AI Session Report</h1>"
                 "<p>Generated %2 UTC from this S.A.K. Utility AI session.</p></div>")
                 .arg(htmlText(overallReportStatus(data)), htmlText(reportGeneratedAtUtc()));
}

void appendReportHtmlMetricGrid(QStringList* html, const AiReportData& data) {
    *html << QStringLiteral("<div class=\"grid\">");
    *html << QStringLiteral(
                 "<div class=\"card\"><div class=\"label\">Session</div><div class=\"value "
                 "mono\">%1</div></div>")
                 .arg(htmlText(data.session.id, kReportHtmlSessionMaxChars));
    *html << QStringLiteral(
                 "<div class=\"card\"><div class=\"label\">Workflow Phases</div><div "
                 "class=\"value\">%1/%2 completed</div></div>")
                 .arg(completedReportPhaseCount(data))
                 .arg(data.phases.size());
    *html << QStringLiteral(
                 "<div class=\"card\"><div class=\"label\">Findings</div><div "
                 "class=\"value\">%1</div></div>")
                 .arg(data.findings.size());
    *html << QStringLiteral(
                 "<div class=\"card\"><div class=\"label\">Artifacts</div><div "
                 "class=\"value\">%1</div></div>")
                 .arg(data.artifacts.size());
    *html << QStringLiteral("</div>");
}

void appendReportHtmlNarrativeSections(QStringList* html, const AiReportData& data) {
    *html << QStringLiteral("<section><h2>Executive Summary</h2>%1</section>")
                 .arg(
                     htmlList(data.summaries,
                              QStringLiteral(
                                  "The workflow completed, but no narrative summary was recorded."),
                              kReportHtmlSummaryItemLimit));
    *html << QStringLiteral("<section><h2>Key Findings</h2>%1</section>")
                 .arg(htmlFindingCards(data.findings));
    *html << QStringLiteral("<section><h2>Evidence Snapshot</h2>%1</section>")
                 .arg(htmlList(data.evidence_snapshot,
                               QStringLiteral("No structured evidence snapshot was available."),
                               kReportHtmlEvidenceItemLimit));
    *html << QStringLiteral("<section><h2>Recommended Next Steps</h2>%1</section>")
                 .arg(htmlList(data.next_steps,
                               data.findings.isEmpty()
                                   ? QStringLiteral("Continue normal monitoring.")
                                   : QStringLiteral(
                                         "Review findings and rerun incomplete checks as needed."),
                               kReportHtmlNextStepItemLimit));
}

void appendReportHtmlEvidenceSections(QStringList* html, const AiReportData& data) {
    *html << QStringLiteral("<section><h2>Evidence Limits and Risks</h2>%1</section>")
                 .arg(htmlList(data.risks,
                               QStringLiteral("No evidence limitations were recorded."),
                               kReportHtmlRiskItemLimit));
    *html << QStringLiteral("<section><h2>Work Performed</h2>%1</section>")
                 .arg(htmlList(data.actions,
                               QStringLiteral("No change actions were recorded."),
                               kReportHtmlActionItemLimit));
    *html << QStringLiteral("<section><h2>Evidence Notes</h2>%1</section>")
                 .arg(htmlList(data.evidence_notes,
                               QStringLiteral("No extra evidence notes were recorded."),
                               kReportHtmlEvidenceNoteItemLimit));
    *html << QStringLiteral("<section><h2>Workflow Timeline</h2>%1</section>")
                 .arg(htmlWorkflowTimeline(data.phases, data.activities));
    *html << QStringLiteral("<section><h2>Evidence Artifacts</h2>%1</section>")
                 .arg(htmlArtifactList(data.artifacts));
    *html << QStringLiteral("<section><h2>Sources</h2>%1</section>")
                 .arg(htmlArtifactList(data.sources));
}

void appendReportHtmlAppendix(QStringList* html,
                              const AiReportData& data,
                              const QString& report_path) {
    const QString report_dir = QFileInfo(report_path).absolutePath();
    *html << QStringLiteral(
                 "<section><h2>Report Paths</h2><ul>"
                 "<li>Report directory: <span class=\"mono\">%1</span></li>"
                 "<li>Session directory: <span class=\"mono\">%2</span></li></ul></section>")
                 .arg(htmlText(QDir::toNativeSeparators(report_dir), kReportHtmlPathMaxChars),
                      htmlText(QDir::toNativeSeparators(data.session.path),
                               kReportHtmlPathMaxChars));
    *html << QStringLiteral("<section><h2>Appendix</h2>%1</section>")
                 .arg(htmlTranscriptAppendix(data.transcript));
}

void appendReportHtmlWarnings(QStringList* html, const AiReportData& data) {
    if (!data.activity_warning.isEmpty() || !data.gate_warning.isEmpty() ||
        !data.memory_warning.isEmpty()) {
        QStringList warnings;
        appendUniqueReportLine(&warnings, data.activity_warning, kReportHtmlWarningItemLimit);
        appendUniqueReportLine(&warnings, data.gate_warning, kReportHtmlWarningItemLimit);
        appendUniqueReportLine(&warnings, data.memory_warning, kReportHtmlWarningItemLimit);
        *html << QStringLiteral("<section><h2>Report Generation Warnings</h2>%1</section>")
                     .arg(htmlList(warnings,
                                   QStringLiteral("No report generation warnings."),
                                   kReportHtmlWarningItemLimit));
    }
}

QString renderReportHtml(const AiReportData& data, const QString& report_path) {
    QStringList html;
    appendReportHtmlDocumentStart(&html, data);
    appendReportHtmlMetricGrid(&html, data);
    appendReportHtmlNarrativeSections(&html, data);
    appendReportHtmlEvidenceSections(&html, data);
    appendReportHtmlAppendix(&html, data, report_path);
    appendReportHtmlWarnings(&html, data);
    html << QStringLiteral("</main></body></html>");
    return html.join(QString());
}

}  // namespace

// Staged in the report's folder, held without following a link, and published by a rename, so a
// link planted at the report's name or folder is never written through (owner ruling 2026-11-11,
// F-L4-1). Text mode is kept: the report's line ends are CRLF, as QSaveFile's text mode wrote.
bool aiWriteReportText(const QString& path, const QString& text, QString* error_message) {
    const QFileInfo info(path);
    const auto folder = sak::app_paths::holdFolder(info.absolutePath(), false);
    QByteArray bytes = text.toUtf8();
    bytes.replace("\n", "\r\n");  // exactly what QIODevice::Text does on Windows
    const std::expected<void, QString> written =
        folder ? sak::no_follow::replaceFile(*folder, info.fileName(), bytes)
               : std::expected<void, QString>(std::unexpected(folder.error()));
    if (!written) {
        if (error_message != nullptr) {
            *error_message = written.error();
        }
        return false;
    }
    return true;
}

QString aiResolveReportPath(const ConversationStore* conversation,
                            const QString& output_path,
                            AiReportFormat format,
                            QString* error_message) {
    if (conversation == nullptr) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No conversation store");
        }
        return {};
    }
    const QString stamp =
        QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    QString error;
    QString path = output_path.trimmed();
    if (path.isEmpty()) {
        path = conversation->artifactPath(
            QStringLiteral("reports"),
            QStringLiteral("report_%1.%2").arg(stamp, aiReportSuffix(format)),
            &error);
    } else if (QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".%1").arg(aiReportSuffix(format));
    }
    if (path.isEmpty() && (error_message != nullptr)) {
        *error_message = std::move(error);
    }
    return path;
}

bool aiEnsureReportParentDirectory(const QString& report_path, QString* error_message) {
    const QString parent_dir = QFileInfo(report_path).absolutePath();
    if (QDir().mkpath(parent_dir)) {
        return true;
    }
    if (error_message != nullptr) {
        *error_message = QStringLiteral("Could not create report directory: %1").arg(parent_dir);
    }
    return false;
}

AiReportData aiCollectReportData(const AiReportInputs& inputs,
                                 const QString& report_path,
                                 QString* error_message) {
    AiReportData data;
    data.session = inputs.conversation->currentSessionInfo();
    data.phases = inputs.phases;
    data.sources = aiCollectReportSources(inputs.citations);
    data.tool_calls = inputs.tool_calls;
    if (inputs.tokens != nullptr) {
        data.tokens = inputs.tokens->sessionTotal();
    }
    data.transcript = aiCleanTranscriptLines(
        inputs.conversation->loadTranscriptLines(data.session.id, error_message));
    QString artifact_error;
    data.artifacts = aiCollectReportArtifacts(
        inputs.conversation->artifactRootDirectory(&artifact_error), report_path);
    appendUniqueReportLine(&data.evidence_notes, artifact_error, kReportHtmlEvidenceItemLimit);
    return data;
}

void aiAppendTraceAndGateData(const AiReportInputs& inputs, AiReportData* data) {
    if ((inputs.trace != nullptr) && !inputs.trace->sessionDirectory().isEmpty()) {
        data->activities = inputs.trace->loadActivityEvents(&data->activity_warning);
    }
    if ((inputs.gates != nullptr) && !inputs.gates->sessionDirectory().isEmpty()) {
        data->gates = inputs.gates->loadGates(data->gate_warning);
    }
}

void aiEvaluateReportData(AiReportData* data) {
    for (const auto& phase : data->phases) {
        appendPhaseReportData(phase, data);
    }
    for (const auto& activity : data->activities) {
        appendActivityReportData(activity, data);
    }
    for (const auto& gate : data->gates) {
        if (gate.isPending()) {
            appendUniqueReportLine(&data->evidence_notes,
                                   gate.question,
                                   kReportHtmlEvidenceItemLimit);
        }
    }
}

QString aiRenderReport(const AiReportData& data,
                       const QString& report_path,
                       AiReportFormat format) {
    QString markdown = renderReportMarkdown(data, report_path);
    if (format == AiReportFormat::PlainText) {
        return markdownReportToPlainText(markdown);
    }
    if (format == AiReportFormat::Html) {
        return renderReportHtml(data, report_path);
    }
    return markdown;
}

void aiReportAddSummary(AiReportData& data, const QString& line) {
    appendUniqueReportLine(&data.summaries, line, kReportHtmlSummaryItemLimit);
}

void aiReportAddAction(AiReportData& data, const QString& line) {
    if (!reportLineLooksOperationalNoise(line)) {
        appendUniqueReportLine(&data.actions, line, kReportActionLineLimit);
    }
}

void aiReportAddEvidenceNote(AiReportData& data, const QString& line) {
    appendUniqueReportLine(&data.evidence_notes, line, kReportHtmlEvidenceItemLimit);
}

void aiReportAddRisk(AiReportData& data, const QString& line) {
    appendReportRisk(&data, line);
}

void aiReportAddFinding(AiReportData& data,
                        const QString& severity,
                        const QString& title,
                        const QString& detail) {
    appendReportFinding(&data.findings, severity, title, detail);
}

QString aiStatusShownAs(const QString& status) {
    if (status == QLatin1String("cancelled")) {
        return QStringLiteral("canceled");
    }
    if (status == QLatin1String("cancelling")) {
        return QStringLiteral("canceling");
    }
    return status;
}

void aiReportAppendListSection(QStringList* lines,
                               const QString& heading,
                               const QStringList& items,
                               const QString& empty_text) {
    appendListSection(lines, heading, items, empty_text);
}

}  // namespace sak::ai
