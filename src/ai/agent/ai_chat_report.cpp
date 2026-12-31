// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_chat_report.h"

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/agent/ai_transcript_item.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate_store.h"
#include "sak/app_paths.h"
#include "sak/no_follow_fs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QUrl>

#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kReportsFolder{"reports"};
constexpr QLatin1StringView kSeverityIssue{"Issue"};
constexpr QLatin1StringView kSeverityReview{"Review"};
constexpr QLatin1StringView kTurnFailedTitle{"A turn failed"};
/// A report is a page of text; a file past this is not one S.A.K. wrote.
constexpr qint64 kMaxReportCopyBytes = qint64{64} * 1024 * 1024;
constexpr QLatin1StringView kCompactionNote{
    "Earlier messages in this chat were summarized to keep it within the model's context."};

/// What the item log adds up to, before it becomes the report.
struct ChatReading {
    AiReportData data;
    QVector<OpenAIUrlCitation> citations;
    QStringList transcript;
    QString last_answer;
    bool has_message{false};
    bool reasoning_left_out{false};
};

QString itemText(const AiTranscriptItem& item) {
    return item.text.value_or(item.display_text.value_or(QString()));
}

/// A source becomes a live link in the HTML report, so only a web address is kept (the panel's
/// citations are held to the same rule): never javascript:, file: or data:.
bool isWebUrl(const QString& text) {
    const QUrl url(text, QUrl::StrictMode);
    const QString scheme = url.scheme().toLower();
    return url.isValid() && !url.host().isEmpty() &&
           (scheme == QLatin1String("https") || scheme == QLatin1String("http"));
}

/// The finding an unfinished row is: a failure is an issue, a refusal or a cancel is for review;
/// a finished row is none.
std::optional<QLatin1StringView> unfinishedSeverity(const QString& status) {
    if (status == kAiItemStatusFailed || status == kAiItemStatusInterrupted) {
        return kSeverityIssue;
    }
    if (status == kAiItemStatusRejected || status == kAiItemStatusCancelled) {
        return kSeverityReview;
    }
    return std::nullopt;
}

/// A tool, workflow or subagent row: an action when it finished, a finding when it did not.
void readWork(const AiTranscriptItem& item, const QString& name, ChatReading& reading) {
    const QString shown = aiStatusShownAs(item.status);
    reading.transcript << QStringLiteral("%1: %2").arg(name, shown);
    if (item.status == kAiItemStatusCompleted) {
        aiReportAddAction(reading.data, QStringLiteral("Ran %1").arg(name));
        return;
    }
    const std::optional<QLatin1StringView> severity = unfinishedSeverity(item.status);
    if (!severity.has_value()) {
        return;
    }
    const QString detail = item.failure_reason.value_or(
        item.message.value_or(QStringLiteral("It ended %1.").arg(shown)));
    aiReportAddFinding(
        reading.data, QString(*severity), QStringLiteral("%1 %2").arg(name, shown), detail);
}

void readToolCall(const AiTranscriptItem& item, ChatReading& reading) {
    ++reading.data.tool_calls;
    readWork(item, item.tool.value_or(QStringLiteral("tool call")), reading);
}

void readWorkflow(const AiTranscriptItem& item, ChatReading& reading) {
    const QString name =
        item.entry_id.value_or(item.script_id.value_or(item.workflow_run_id.value_or(QString())));
    readWork(item, QStringLiteral("workflow %1").arg(name).trimmed(), reading);
}

void readSubagent(const AiTranscriptItem& item, ChatReading& reading) {
    readWork(item, QStringLiteral("subagent: %1").arg(item.objective.value_or(QString())), reading);
    if (item.result.has_value() && item.result->error_kind.has_value() &&
        item.status == kAiItemStatusCompleted) {
        aiReportAddFinding(reading.data,
                           QString(kSeverityIssue),
                           QStringLiteral("subagent: %1").arg(item.objective.value_or(QString())),
                           item.result->summary);
    }
}

void readAgentMessage(const AiTranscriptItem& item, ChatReading& reading) {
    const QString text = itemText(item);
    reading.transcript << QStringLiteral("Assistant: %1").arg(text);
    if (!text.trimmed().isEmpty()) {
        reading.last_answer = text;
    }
    for (const AiCitation& citation : item.citations.value_or(QList<AiCitation>{})) {
        if (isWebUrl(citation.url)) {
            reading.citations.append(OpenAIUrlCitation{
                .url = citation.url,
                .title = citation.title.value_or(QString()),
            });
        }
    }
}

void readNotice(const AiTranscriptItem& item, ChatReading& reading) {
    const QString text = itemText(item);
    reading.transcript << QStringLiteral("Notice: %1").arg(text);
    if (item.notice_level == kAiNoticeLevelWarning || item.notice_level == kAiNoticeLevelError) {
        aiReportAddRisk(reading.data, text);
    } else {
        aiReportAddEvidenceNote(reading.data, text);
    }
}

void readError(const AiTranscriptItem& item, ChatReading& reading) {
    const QString text = itemText(item);
    reading.transcript << QStringLiteral("Error: %1").arg(text);
    aiReportAddFinding(reading.data, QString(kSeverityIssue), QString(kTurnFailedTitle), text);
}

void readItem(const AiTranscriptItem& item, ChatReading& reading) {
    if (item.kind == kAiItemKindUserMessage) {
        reading.has_message = true;
        reading.transcript << QStringLiteral("You: %1").arg(itemText(item));
    } else if (item.kind == kAiItemKindAgentMessage) {
        readAgentMessage(item, reading);
    } else if (item.kind == kAiItemKindToolCall) {
        readToolCall(item, reading);
    } else if (item.kind == kAiItemKindWorkflow) {
        readWorkflow(item, reading);
    } else if (item.kind == kAiItemKindSubagent) {
        readSubagent(item, reading);
    } else if (item.kind == kAiItemKindNotice) {
        readNotice(item, reading);
    } else if (item.kind == kAiItemKindError) {
        readError(item, reading);
    } else if (item.kind == kAiItemKindCompaction) {
        aiReportAddEvidenceNote(reading.data, QString(kCompactionNote));
    } else if (item.kind == kAiItemKindReasoning) {
        reading.reasoning_left_out = true;
    }
}

/// The last record of each gate, in the order the gates opened: a card answered later is not
/// reported as waiting.
QVector<AiHumanGate> latestGates(const QVector<AiHumanGate>& records) {
    QHash<QString, qsizetype> index_of;
    QVector<AiHumanGate> latest;
    for (const AiHumanGate& gate : records) {
        const auto found = index_of.constFind(gate.gate_id);
        if (found == index_of.constEnd()) {
            index_of.insert(gate.gate_id, latest.size());
            latest.append(gate);
        } else {
            latest.replace(found.value(), gate);
        }
    }
    return latest;
}

TokenUsage reportTokens(const AiTokenTotals& totals) {
    TokenUsage usage;
    usage.input_tokens = totals.input_tokens;
    usage.cached_input_tokens = totals.cached_tokens;
    usage.output_tokens = totals.output_tokens;
    usage.reasoning_tokens = totals.reasoning_tokens;
    usage.total_tokens = totals.input_tokens + totals.output_tokens;
    return usage;
}

/// The chat's own files (the reports left out) and its approval cards.
void addChatFolder(const ConversationStore& store,
                   const QString& session_id,
                   const QString& report_path,
                   AiReportData& data) {
    QString artifact_error;
    data.artifacts = aiCollectReportArtifacts(store.artifactRootDirectory(&artifact_error),
                                              report_path);
    aiReportAddEvidenceNote(data, artifact_error);
    const AiHumanGateStore gates(QDir(store.rootDirectory()).filePath(session_id));
    data.gates = latestGates(gates.loadGates(data.gate_warning));
}

}  // namespace

std::expected<AiReportData, QString> aiBuildChatReport(const ConversationStore& store,
                                                       const QString& report_path) {
    const QString session_id = store.currentSessionId();
    if (session_id.isEmpty()) {
        return std::unexpected(QString(kAiChatReportNoChat));
    }
    const std::expected<AiRestoredLog, QString> restored = aiLoadSession(store, session_id);
    if (!restored.has_value()) {
        return std::unexpected(restored.error());
    }
    ChatReading reading;
    for (const AiTranscriptItem& item : restored->session.conversation.items()) {
        readItem(item, reading);
    }
    if (!reading.has_message) {
        return std::unexpected(QString(kAiChatReportNothingYet));
    }
    AiReportData data = std::move(reading.data);
    data.session = store.currentSessionInfo();
    data.tokens = reportTokens(restored->session.tokens);
    data.transcript = aiCleanTranscriptLines(reading.transcript);
    data.sources = aiCollectReportSources(reading.citations);
    aiReportAddSummary(data, reading.last_answer);
    aiReportAddEvidenceNote(data, restored->session.read_only_reason);
    if (reading.reasoning_left_out) {
        aiReportAddEvidenceNote(data, QString(kAiChatReportReasoningLeftOut));
    }
    addChatFolder(store, session_id, report_path, data);
    aiEvaluateReportData(&data);
    return data;
}

std::expected<QString, QString> aiWriteChatReport(const ConversationStore& store,
                                                  AiReportFormat format) {
    QString error;
    const QString planned = aiResolveReportPath(&store, QString(), format, &error);
    if (planned.isEmpty()) {
        return std::unexpected(error);
    }
    const std::expected<AiReportData, QString> data = aiBuildChatReport(store, planned);
    if (!data.has_value()) {
        return std::unexpected(data.error());
    }
    const QString text = aiRenderReport(*data, planned, format);
    QString written = store.writeArtifactFile(
        QString(kReportsFolder), QFileInfo(planned).fileName(), text.toUtf8(), &error);
    if (written.isEmpty()) {
        return std::unexpected(error);
    }
    return written;
}

std::expected<AiReportFormat, QString> aiChatReportFormatFromArguments(
    const QString& arguments_text) {
    const QString word = arguments_text.trimmed().toLower();
    if (word.isEmpty() || word == QLatin1String("html")) {
        return AiReportFormat::Html;
    }
    if (word == QLatin1String("md") || word == QLatin1String("markdown")) {
        return AiReportFormat::Markdown;
    }
    if (word == QLatin1String("txt") || word == QLatin1String("text") ||
        word == QLatin1String("plain")) {
        return AiReportFormat::PlainText;
    }
    return std::unexpected(QString(kAiChatReportArgumentsRefused));
}

std::expected<void, QString> aiSaveReportCopy(const QString& report_path,
                                              const QString& destination) {
    if (destination.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("No place was chosen for the copy."));
    }
    QFile report(report_path);
    if (!report.open(QIODevice::ReadOnly)) {
        return std::unexpected(
            QStringLiteral("The report could not be read: %1").arg(report.errorString()));
    }
    if (report.size() > kMaxReportCopyBytes) {
        return std::unexpected(QStringLiteral("The report is too large to copy."));
    }
    const QByteArray bytes = report.readAll();
    const QFileInfo target(destination);
    const auto folder = sak::app_paths::holdFolder(target.absolutePath(), false);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return sak::no_follow::replaceFile(*folder, target.fileName(), bytes);
}

}  // namespace sak::ai
