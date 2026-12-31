// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_report_render.h
/// @brief The AI session report: what it holds and how it is written as HTML, Markdown or plain
/// text. Moved unchanged out of the assistant panel (owner ruling 2026-11-27) so the panel's
/// "Generate Report" and the chat's Report export (ai_chat_report.h) render one report.
///
/// Every string is redacted (CredentialStore::redactSecrets) and capped as it is added and again
/// as it is rendered, so a secret that reached a source is never written into a report.

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate.h"
#include "sak/ai/ai_orchestrator.h"
#include "sak/ai/ai_token_usage_tracker.h"
#include "sak/ai/ai_trace_store.h"
#include "sak/ai/openai_response_types.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

namespace sak::ai {

class AiHumanGateStore;

enum class AiReportFormat : std::uint8_t {
    Html,
    Markdown,
    PlainText,
};

struct AiReportArtifact {
    QString label;
    QString target;
    QString type;
};

struct AiReportFinding {
    QString severity;
    QString title;
    QString detail;
};

struct AiReportData {
    AiSessionInfo session;
    QVector<AiReportArtifact> artifacts;
    QVector<AiReportArtifact> sources;
    QVector<AiActivityEvent> activities;
    QVector<AiHumanGate> gates;
    QVector<AiPhaseExecution> phases;
    QStringList transcript;
    QStringList summaries;
    QStringList actions;
    QStringList next_steps;
    QStringList evidence_notes;
    QStringList evidence_snapshot;
    QStringList risks;
    QVector<AiReportFinding> findings;
    QString memory_warning;
    QString activity_warning;
    QString gate_warning;
    int tool_calls{0};
    TokenUsage tokens;
};

struct AiReportInputs {
    const ConversationStore* conversation{nullptr};
    const TraceStore* trace{nullptr};
    const AiHumanGateStore* gates{nullptr};
    const TokenUsageTracker* tokens{nullptr};
    QVector<AiPhaseExecution> phases;
    QVector<OpenAIUrlCitation> citations;
    int tool_calls{0};
};

/// The format the panel's choice names (Markdown wins over plain text; neither: HTML).
[[nodiscard]] AiReportFormat aiReportFormat(bool markdown, bool plain_text);
/// "html", "md" or "txt".
[[nodiscard]] QString aiReportSuffix(AiReportFormat format);

/// The report's path: @p output_path (given the format's suffix when it has none), else a new
/// stamped name in the open chat's reports folder. Empty, with @p error_message, when neither is
/// known.
[[nodiscard]] QString aiResolveReportPath(const ConversationStore* conversation,
                                          const QString& output_path,
                                          AiReportFormat format,
                                          QString* error_message);
[[nodiscard]] bool aiEnsureReportParentDirectory(const QString& report_path,
                                                 QString* error_message);

/// The open chat's report from the panel's sources. A transcript that could not be read sets
/// @p error_message.
[[nodiscard]] AiReportData aiCollectReportData(const AiReportInputs& inputs,
                                               const QString& report_path,
                                               QString* error_message);
void aiAppendTraceAndGateData(const AiReportInputs& inputs, AiReportData* data);
/// Turns the phases, activities and waiting gates into findings, evidence and notes.
void aiEvaluateReportData(AiReportData* data);
[[nodiscard]] QString aiRenderReport(const AiReportData& data,
                                     const QString& report_path,
                                     AiReportFormat format);

/// Writes @p text to @p path (a place the user chose) without following a link at the name or
/// its folder, published by a rename; the line ends are CRLF.
[[nodiscard]] bool aiWriteReportText(const QString& path,
                                     const QString& text,
                                     QString* error_message);

/// Every file under @p artifact_root_path but the reports (the report at @p report_path and
/// the reports folder).
[[nodiscard]] QVector<AiReportArtifact> aiCollectReportArtifacts(const QString& artifact_root_path,
                                                                 const QString& report_path);
/// One source per distinct URL.
[[nodiscard]] QVector<AiReportArtifact> aiCollectReportSources(
    const QVector<OpenAIUrlCitation>& citations);
/// The non-empty lines, redacted and capped.
[[nodiscard]] QStringList aiCleanTranscriptLines(const QStringList& raw_lines);

/// The longest a report line runs before it is cut; the panel's transcript details use it too.
inline constexpr int kAiReportLineMaxChars = 700;
/// Appends a "## @p heading" section to @p lines: each of @p items redacted and capped at
/// kAiReportLineMaxChars, or @p empty_text when there are none.
void aiReportAppendListSection(QStringList* lines,
                               const QString& heading,
                               const QStringList& items,
                               const QString& empty_text);

/// What another source adds to a report, each redacted, capped and kept once, within the
/// section's limit. A finding or risk that reads as the subagents' operational noise is dropped.
void aiReportAddSummary(AiReportData& data, const QString& line);
void aiReportAddAction(AiReportData& data, const QString& line);
void aiReportAddEvidenceNote(AiReportData& data, const QString& line);
void aiReportAddRisk(AiReportData& data, const QString& line);
void aiReportAddFinding(AiReportData& data,
                        const QString& severity,
                        const QString& title,
                        const QString& detail);

/// A saved status as a report or the panel shows it: the two cancel states in US English
/// ("canceled", "canceling"), every other status as saved. A run, an item and a trace event keep
/// "cancelled" and "cancelling" as their saved values; only the text shown changes.
[[nodiscard]] QString aiStatusShownAs(const QString& status);

}  // namespace sak::ai
