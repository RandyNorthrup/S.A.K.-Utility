// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_report.cpp
/// @brief The chat's Report export (harness phase H6, owner ruling 2026-11-27): every item kind
/// lands in its section, the three formats are written, a secret planted in the log never reaches
/// a report, the reports folder is left out of the chat's files, a waiting approval is noted and
/// an answered one is not, an empty chat is refused, an old chat is reported read-only and never
/// written to, a reports folder that is a link is refused with nothing written through it, the
/// /report command names a format and never a path, and a copy goes only where the user picked.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/agent/ai_chat_report.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate_store.h"
#include "sak/ai/ai_report_render.h"

#include "../support/ai_session_chat_rig.h"
#include "../support/junction_fixture.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <windows.h>

using namespace sak::ai;
using sak::test::fileBytes;
using sak::test::folderFingerprint;

namespace {

/// Built from parts so the source holds no key-shaped literal (test_ai_credential_store.cpp).
QString plantedTail() {
    return QStringLiteral("Q7wE9rT2yU4iO6pA") + QStringLiteral("8sD0fG3hJ5kL1zX");
}

QString plantedKey() {
    return QStringLiteral("xai") + QStringLiteral("-") + plantedTail();
}

AiTranscriptItem row(const QString& item_id,
                     QLatin1StringView kind,
                     QLatin1StringView status,
                     const QString& turn_id) {
    AiTranscriptItem item;
    item.item_id = item_id;
    item.kind = QString(kind);
    item.status = QString(status);
    item.turn_id = turn_id;
    return item;
}

AiTranscriptItem textRow(const QString& item_id,
                         QLatin1StringView kind,
                         const QString& turn_id,
                         const QString& text) {
    AiTranscriptItem item = row(item_id, kind, kAiItemStatusCompleted, turn_id);
    item.text = text;
    return item;
}

AiTranscriptItem toolRow(const QString& item_id,
                         const QString& tool,
                         QLatin1StringView status,
                         const QString& turn_id,
                         const std::optional<QString>& failure = std::nullopt) {
    AiTranscriptItem item = row(item_id, kAiItemKindToolCall, status, turn_id);
    item.tool = tool;
    item.failure_reason = failure;
    return item;
}

/// The record the item log would write, but with the event as it was, unredacted: a log written
/// before redaction knew a key's shape. The report must redact on its own.
QJsonObject rawRecord(const AiAgentEvent& event) {
    QJsonObject record = aiItemLogEventRecord(event);
    record.insert(QStringLiteral("event"), aiAgentEventToJson(event));
    return record;
}

/// The records of one turn holding @p items, each started open and then finished as given; a
/// notice row as the backendNotice event it comes from.
QVector<QJsonObject> turnRecords(const QString& turn_id,
                                 const QVector<AiTranscriptItem>& items,
                                 QLatin1StringView terminal = kAiTurnTerminalCompleted,
                                 const std::optional<QString>& reason = std::nullopt) {
    QVector<QJsonObject> records{rawRecord(AiTurnStartedEvent{.turn_id = turn_id})};
    for (const AiTranscriptItem& item : items) {
        if (item.kind == kAiItemKindNotice) {
            // A notice row is never an item on the wire: the log holds the backendNotice the
            // conversation makes it from.
            records.append(rawRecord(AiBackendNoticeEvent{.level = item.notice_level,
                                                          .text = item.text.value_or(QString())}));
            continue;
        }
        AiTranscriptItem open = item;
        open.status = QString(kAiItemStatusInProgress);
        records.append(rawRecord(AiItemStartedEvent{.item = open}));
        records.append(rawRecord(AiItemCompletedEvent{.item = item}));
    }
    records.append(rawRecord(AiTurnCompletedEvent{.turn_id = turn_id,
                                                  .terminal = QString(terminal),
                                                  .reason = reason,
                                                  .error_kind = {},
                                                  .duration_ms = {}}));
    return records;
}

/// One chat on disk: a store with a started session.
struct ReportChat {
    explicit ReportChat(const QString& root) : store(std::make_shared<ConversationStore>(root)) {
        QString error;
        started = store->startSession(QStringLiteral("Printer chat"), &error);
    }

    bool append(const QVector<QJsonObject>& records) const {
        QString error;
        return store->appendItemRecords(records, &error);
    }

    [[nodiscard]] QString reportsFolder() const {
        return QDir::cleanPath(store->artifactSubdir(QStringLiteral("reports")));
    }

    std::shared_ptr<ConversationStore> store;
    bool started{false};
};

/// The first turn's last row: the answer, with one web source and one that is not.
AiTranscriptItem answerRow() {
    AiTranscriptItem answer = textRow(QStringLiteral("a1"),
                                      kAiItemKindAgentMessage,
                                      QStringLiteral("t1"),
                                      QStringLiteral("The spooler is running again."));
    answer.citations = QList<AiCitation>{
        AiCitation{.url = QStringLiteral("https://learn.microsoft.com/spooler"),
                   .title = QStringLiteral("Print Spooler")},
        AiCitation{.url = QStringLiteral("javascript:alert(1)"), .title = QStringLiteral("x")},
    };
    return answer;
}

/// A finished workflow, a failed subagent, a warning and an informational notice.
QVector<AiTranscriptItem> sideRows() {
    AiTranscriptItem workflow = row(
        QStringLiteral("w1"), kAiItemKindWorkflow, kAiItemStatusCompleted, QStringLiteral("t1"));
    workflow.entry_id = QStringLiteral("printer_reset");
    AiTranscriptItem subagent =
        row(QStringLiteral("s1"), kAiItemKindSubagent, kAiItemStatusFailed, QStringLiteral("t1"));
    subagent.objective = QStringLiteral("check the driver store");
    subagent.failure_reason = QStringLiteral("the driver store could not be read");
    AiTranscriptItem warning = textRow(QStringLiteral("n1"),
                                       kAiItemKindNotice,
                                       QStringLiteral("t1"),
                                       QStringLiteral("The event log was only partly read."));
    warning.notice_level = QString(kAiNoticeLevelWarning);
    AiTranscriptItem info = textRow(QStringLiteral("n2"),
                                    kAiItemKindNotice,
                                    QStringLiteral("t1"),
                                    QStringLiteral("Model changed to model-2."));
    info.notice_level = QString(kAiNoticeLevelInfo);
    return {workflow, subagent, warning, info};
}

/// The chat every section test reads: each kind of row once, two turns, the second failed.
bool writeEveryKind(const ReportChat& chat) {
    QVector<AiTranscriptItem> first{
        textRow(QStringLiteral("u1"),
                kAiItemKindUserMessage,
                QStringLiteral("t1"),
                QStringLiteral("Fix the printer")),
        textRow(QStringLiteral("r1"),
                kAiItemKindReasoning,
                QStringLiteral("t1"),
                QStringLiteral("private chain of thought")),
        toolRow(QStringLiteral("c1"),
                QStringLiteral("read_file"),
                kAiItemStatusCompleted,
                QStringLiteral("t1")),
        toolRow(QStringLiteral("c2"),
                QStringLiteral("run_powershell"),
                kAiItemStatusFailed,
                QStringLiteral("t1"),
                QStringLiteral("Restart-Service failed: access denied")),
        toolRow(QStringLiteral("c3"),
                QStringLiteral("delete_file"),
                kAiItemStatusRejected,
                QStringLiteral("t1"),
                QStringLiteral("The user declined.")),
    };
    first += sideRows();
    first.append(row(
        QStringLiteral("k1"), kAiItemKindCompaction, kAiItemStatusCompleted, QStringLiteral("t1")));
    first.append(answerRow());
    const QVector<AiTranscriptItem> second{textRow(QStringLiteral("u2"),
                                                   kAiItemKindUserMessage,
                                                   QStringLiteral("t2"),
                                                   QStringLiteral("And the scanner?"))};
    return chat.append(turnRecords(QStringLiteral("t1"), first)) &&
           chat.append(turnRecords(QStringLiteral("t2"),
                                   second,
                                   kAiTurnTerminalFailed,
                                   QStringLiteral("The provider refused the request.")));
}

const AiReportFinding* findingTitled(const AiReportData& data, const QString& title) {
    for (const AiReportFinding& finding : data.findings) {
        if (finding.title == title) {
            return &finding;
        }
    }
    return nullptr;
}

/// Every finding's title, one a line: what a failed lookup prints.
QString findingTitles(const AiReportData& data) {
    QStringList titles;
    for (const AiReportFinding& finding : data.findings) {
        titles.append(finding.title);
    }
    return titles.join(QLatin1Char('\n'));
}

QStringList fileNames(const QString& folder) {
    return QDir(folder).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name);
}

}  // namespace

class TestAiChatReport : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void eachItemKindLandsInItsSection();
    void aFailedToolRowIsAnIssueAndARefusedOneIsForReview();
    void aCanceledToolCallReadsCanceled();
    void theTimelineShowsACanceledActivityInUsEnglish();
    void theThreeFormatsAreWrittenIntoTheReportsFolderOnly();
    void aSecretPlantedInTheLogNeverReachesAReport();
    void theReportsFolderIsLeftOutOfTheChatsFiles();
    void aWaitingApprovalIsNotedAndAnAnsweredOneIsNot();
    void anEmptyChatAndNoChatAreRefused();
    void anOldChatIsReportedAndItsFilesAreNeverWritten();
    void aReportsFolderThatIsAJunctionIsRefused();
    void theReportCommandNamesOnlyAFormatNeverAPath();
    void aCopyGoesOnlyWhereTheUserPicked();
    void aLongChatIsBuiltQuickly();
};

void TestAiChatReport::eachItemKindLandsInItsSection() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVERIFY(writeEveryKind(chat));

    const auto data = aiBuildChatReport(*chat.store, QString());
    QVERIFY2(data.has_value(), qPrintable(data ? QString() : data.error()));
    QCOMPARE(data->session.id, chat.store->currentSessionId());
    QCOMPARE(data->summaries, QStringList{QStringLiteral("The spooler is running again.")});
    QCOMPARE(data->tool_calls, 3);
    QVERIFY(data->actions.contains(QStringLiteral("Ran read_file")));
    QVERIFY(data->actions.contains(QStringLiteral("Ran workflow printer_reset")));
    QVERIFY(data->risks.contains(QStringLiteral("The event log was only partly read.")));
    QVERIFY(data->evidence_notes.contains(QStringLiteral("Model changed to model-2.")));
    QVERIFY(data->evidence_notes.contains(
        QStringLiteral("Earlier messages in this chat were summarized to keep it within the "
                       "model's context.")));
    QVERIFY(data->evidence_notes.contains(QString(kAiChatReportReasoningLeftOut)));
    QVERIFY(findingTitled(*data, QStringLiteral("subagent: check the driver store failed")));
    const AiReportFinding* failed_turn = findingTitled(*data, QStringLiteral("A turn failed"));
    QVERIFY(failed_turn != nullptr);
    QCOMPARE(failed_turn->detail, QStringLiteral("The provider refused the request."));
    // Only the web address is a source: javascript: never becomes a live link.
    QCOMPARE(data->sources.size(), qsizetype{1});
    QCOMPARE(data->sources.first().target, QStringLiteral("https://learn.microsoft.com/spooler"));
    QVERIFY(data->transcript.contains(QStringLiteral("You: Fix the printer")));
    QVERIFY(data->transcript.contains(QStringLiteral("You: And the scanner?")));
    // The reasoning row's text is never copied anywhere.
    for (const QString& rendered : {aiRenderReport(*data, QString(), AiReportFormat::Html),
                                    aiRenderReport(*data, QString(), AiReportFormat::Markdown)}) {
        QVERIFY(!rendered.contains(QStringLiteral("private chain of thought")));
    }
}

void TestAiChatReport::aFailedToolRowIsAnIssueAndARefusedOneIsForReview() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVERIFY(writeEveryKind(chat));

    const auto data = aiBuildChatReport(*chat.store, QString());
    QVERIFY2(data.has_value(), qPrintable(data ? QString() : data.error()));
    const AiReportFinding* failed = findingTitled(*data, QStringLiteral("run_powershell failed"));
    QVERIFY(failed != nullptr);
    QCOMPARE(failed->severity, QStringLiteral("Issue"));
    QCOMPARE(failed->detail, QStringLiteral("Restart-Service failed: access denied"));
    const AiReportFinding* refused = findingTitled(*data, QStringLiteral("delete_file rejected"));
    QVERIFY(refused != nullptr);
    QCOMPARE(refused->severity, QStringLiteral("Review"));
    QVERIFY(findingTitled(*data, QStringLiteral("read_file completed")) == nullptr);
    const QString markdown = aiRenderReport(*data, QString(), AiReportFormat::Markdown);
    QVERIFY(markdown.contains(QStringLiteral("- **Issue:** run_powershell failed")));
    QVERIFY(markdown.contains(QStringLiteral("- Status: **Attention recommended**")));
}

// A tool call the user canceled reads "canceled" in US English wherever the report shows it: its
// finding, the line its finding ends with and the transcript. The item log keeps the saved status
// ("cancelled"); only the text shown changes.
void TestAiChatReport::aCanceledToolCallReadsCanceled() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    const QVector<AiTranscriptItem> items{
        textRow(QStringLiteral("u1"),
                kAiItemKindUserMessage,
                QStringLiteral("t1"),
                QStringLiteral("Clear the print queue")),
        toolRow(QStringLiteral("c1"),
                QStringLiteral("run_powershell"),
                kAiItemStatusCancelled,
                QStringLiteral("t1")),
    };
    QVERIFY(chat.append(turnRecords(QStringLiteral("t1"), items)));

    const auto data = aiBuildChatReport(*chat.store, QString());
    QVERIFY2(data.has_value(), qPrintable(data ? QString() : data.error()));
    const AiReportFinding* canceled = findingTitled(*data,
                                                    QStringLiteral("run_powershell canceled"));
    QVERIFY2(canceled != nullptr, qPrintable(findingTitles(*data)));
    QCOMPARE(canceled->severity, QStringLiteral("Review"));
    QCOMPARE(canceled->detail, QStringLiteral("It ended canceled."));
    QVERIFY2(data->transcript.contains(QStringLiteral("run_powershell: canceled")),
             qPrintable(data->transcript.join(QLatin1Char('\n'))));
    for (const AiReportFormat format :
         {AiReportFormat::Html, AiReportFormat::Markdown, AiReportFormat::PlainText}) {
        const QString rendered = aiRenderReport(*data, QString(), format);
        QVERIFY(rendered.contains(QStringLiteral("run_powershell canceled")));
        QVERIFY(!rendered.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive));
    }
}

// The Markdown report's timeline shows a canceled activity in US English. The trace keeps the
// saved state ("cancelled"), and every other state shows as saved.
void TestAiChatReport::theTimelineShowsACanceledActivityInUsEnglish() {
    AiReportData data;
    AiActivityEvent canceled;
    canceled.kind = QStringLiteral("tool_call");
    canceled.state = QStringLiteral("cancelled");
    canceled.summary = QStringLiteral("run_powershell");
    AiActivityEvent completed = canceled;
    completed.state = QStringLiteral("completed");
    completed.summary = QStringLiteral("read_file");
    data.activities = {canceled, completed};

    const QString markdown = aiRenderReport(data, QString(), AiReportFormat::Markdown);
    const QStringList timeline =
        markdown.split(QLatin1Char('\n')).filter(QStringLiteral("tool_call"));
    QVERIFY2(timeline.contains(
                 QStringLiteral("- unknown-time `canceled` tool_call: run_powershell")),
             qPrintable(timeline.join(QLatin1Char('\n'))));
    QVERIFY2(timeline.contains(QStringLiteral("- unknown-time `completed` tool_call: read_file")),
             qPrintable(timeline.join(QLatin1Char('\n'))));
}

void TestAiChatReport::theThreeFormatsAreWrittenIntoTheReportsFolderOnly() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVERIFY(writeEveryKind(chat));
    const QStringList before = folderFingerprint(root.path());

    const auto html = aiWriteChatReport(*chat.store, AiReportFormat::Html);
    const auto markdown = aiWriteChatReport(*chat.store, AiReportFormat::Markdown);
    const auto text = aiWriteChatReport(*chat.store, AiReportFormat::PlainText);
    QVERIFY2(html.has_value(), qPrintable(html ? QString() : html.error()));
    QVERIFY2(markdown.has_value(), qPrintable(markdown ? QString() : markdown.error()));
    QVERIFY2(text.has_value(), qPrintable(text ? QString() : text.error()));

    const QString reports = chat.reportsFolder();
    for (const QString& path : {*html, *markdown, *text}) {
        QCOMPARE(QDir::cleanPath(QFileInfo(path).absolutePath()), reports);
    }
    QVERIFY(html->endsWith(QStringLiteral(".html")));
    QVERIFY(markdown->endsWith(QStringLiteral(".md")));
    QVERIFY(text->endsWith(QStringLiteral(".txt")));
    QCOMPARE(fileNames(reports).size(), qsizetype{3});

    const QString html_text = QString::fromUtf8(fileBytes(*html));
    QVERIFY(html_text.contains(QStringLiteral("<h1>AI Session Report</h1>")));
    QVERIFY(html_text.contains(QStringLiteral("run_powershell failed")));
    const QString markdown_text = QString::fromUtf8(fileBytes(*markdown));
    QVERIFY(markdown_text.startsWith(QStringLiteral("# AI Session Report")));
    const QString plain = QString::fromUtf8(fileBytes(*text));
    QVERIFY(plain.startsWith(QStringLiteral("AI Session Report")));
    QVERIFY(!plain.contains(QStringLiteral("**")));

    // Nothing else in the store changed: every new file is one of the three reports.
    QStringList after = folderFingerprint(root.path());
    for (const QString& line : before) {
        QVERIFY2(after.removeOne(line), qPrintable(line));
    }
    QCOMPARE(after.size(), qsizetype{3});
    for (const QString& line : after) {
        QVERIFY2(line.contains(QStringLiteral("/reports/report_")), qPrintable(line));
    }
}

void TestAiChatReport::aSecretPlantedInTheLogNeverReachesAReport() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    const QString key = plantedKey();
    AiTranscriptItem warning = textRow(QStringLiteral("n1"),
                                       kAiItemKindNotice,
                                       QStringLiteral("t1"),
                                       QStringLiteral("warning ") + key);
    warning.notice_level = QString(kAiNoticeLevelWarning);
    QVERIFY(chat.append(turnRecords(QStringLiteral("t1"),
                                    {textRow(QStringLiteral("u1"),
                                             kAiItemKindUserMessage,
                                             QStringLiteral("t1"),
                                             QStringLiteral("my key is ") + key),
                                     toolRow(QStringLiteral("c1"),
                                             QStringLiteral("run_powershell"),
                                             kAiItemStatusFailed,
                                             QStringLiteral("t1"),
                                             QStringLiteral("refused ") + key),
                                     warning,
                                     textRow(QStringLiteral("a1"),
                                             kAiItemKindAgentMessage,
                                             QStringLiteral("t1"),
                                             QStringLiteral("I saw ") + key)})));
    // The log on disk holds the key: the report is what must take it out.
    QVERIFY(
        fileBytes(QDir(QDir(chat.store->rootDirectory()).filePath(chat.store->currentSessionId()))
                      .filePath(QStringLiteral("items.jsonl")))
            .contains(plantedTail().toUtf8()));

    for (const AiReportFormat format :
         {AiReportFormat::Html, AiReportFormat::Markdown, AiReportFormat::PlainText}) {
        const auto written = aiWriteChatReport(*chat.store, format);
        QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));
        const QByteArray bytes = fileBytes(*written);
        QVERIFY(bytes.contains("run_powershell failed"));
        QVERIFY2(!bytes.contains(plantedTail().toUtf8()), bytes.constData());
    }
}

void TestAiChatReport::theReportsFolderIsLeftOutOfTheChatsFiles() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVERIFY(writeEveryKind(chat));
    QString error;
    const QString download = chat.store->writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("driver.log"), QByteArray("ok"), &error);
    QVERIFY2(!download.isEmpty(), qPrintable(error));
    const auto earlier = aiWriteChatReport(*chat.store, AiReportFormat::Markdown);
    QVERIFY2(earlier.has_value(), qPrintable(earlier ? QString() : earlier.error()));

    const auto data = aiBuildChatReport(*chat.store, QString());
    QVERIFY2(data.has_value(), qPrintable(data ? QString() : data.error()));
    QCOMPARE(data->artifacts.size(), qsizetype{1});
    QCOMPARE(QFileInfo(data->artifacts.first().target).fileName(), QStringLiteral("driver.log"));
    QCOMPARE(data->artifacts.first().label, QStringLiteral("[downloads] driver.log"));
}

void TestAiChatReport::aWaitingApprovalIsNotedAndAnAnsweredOneIsNot() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVERIFY(writeEveryKind(chat));
    const AiHumanGateStore gates(
        QDir(chat.store->rootDirectory()).filePath(chat.store->currentSessionId()));
    const auto gate = [](const QString& id, const QString& status, const QString& question) {
        AiHumanGate out;
        out.gate_id = id;
        out.kind = QStringLiteral("tool_approval");
        out.name = QStringLiteral("run_powershell");
        out.status = status;
        out.question = question;
        return out;
    };
    QString error;
    for (AiHumanGate record :
         {gate(QStringLiteral("g1"), humanGateWaitingStatus(), QStringLiteral("Run sfc /scannow?")),
          gate(QStringLiteral("g2"),
               humanGateWaitingStatus(),
               QStringLiteral("Restart the spooler?")),
          gate(QStringLiteral("g1"),
               humanGateApprovedStatus(),
               QStringLiteral("Run sfc /scannow?"))}) {
        QVERIFY2(gates.appendGate(record, error), qPrintable(error));
    }

    const auto data = aiBuildChatReport(*chat.store, QString());
    QVERIFY2(data.has_value(), qPrintable(data ? QString() : data.error()));
    QVERIFY(data->gate_warning.isEmpty());
    QCOMPARE(data->gates.size(), qsizetype{2});
    QVERIFY(data->evidence_notes.contains(QStringLiteral("Restart the spooler?")));
    QVERIFY(!data->evidence_notes.contains(QStringLiteral("Run sfc /scannow?")));
}

void TestAiChatReport::anEmptyChatAndNoChatAreRefused() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    {
        const ConversationStore no_chat(root.path());
        const auto refused = aiBuildChatReport(no_chat, QString());
        QVERIFY(!refused.has_value());
        QCOMPARE(refused.error(), QString(kAiChatReportNoChat));
    }
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    // A turn that started and failed before any message was kept holds nothing to report.
    QVERIFY(chat.append(turnRecords(QStringLiteral("t1"), {})));
    const auto refused = aiWriteChatReport(*chat.store, AiReportFormat::Html);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error(), QString(kAiChatReportNothingYet));
    QVERIFY(fileNames(chat.reportsFolder()).isEmpty());
}

void TestAiChatReport::anOldChatIsReportedAndItsFilesAreNeverWritten() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString id;
    {
        ConversationStore old_version(root.path());
        QString error;
        QVERIFY2(old_version.startSession(QStringLiteral("Old chat"), &error), qPrintable(error));
        QVERIFY(old_version.appendTranscript(QStringLiteral("You"), QStringLiteral("hello")));
        QVERIFY(old_version.appendTranscript(QStringLiteral("Assistant"), QStringLiteral("hi")));
        id = old_version.currentSessionId();
    }
    ConversationStore store(root.path());
    QString error;
    QVERIFY2(store.openSession(id, &error), qPrintable(error));
    const QString folder = QDir(store.rootDirectory()).filePath(id);
    const QString item_log = QDir(folder).filePath(QStringLiteral("items.jsonl"));
    const QByteArray transcript_before =
        fileBytes(QDir(folder).filePath(QStringLiteral("transcript.jsonl")));

    const auto written = aiWriteChatReport(store, AiReportFormat::Markdown);
    QVERIFY2(written.has_value(), qPrintable(written ? QString() : written.error()));
    const QString markdown = QString::fromUtf8(fileBytes(*written));
    QVERIFY(markdown.contains(QStringLiteral("- You: hello")));
    QVERIFY(markdown.contains(QString(kAiLegacyChatNotice)));
    QVERIFY(!QFileInfo::exists(item_log));
    QCOMPARE(fileBytes(QDir(folder).filePath(QStringLiteral("transcript.jsonl"))),
             transcript_before);
}

void TestAiChatReport::aReportsFolderThatIsAJunctionIsRefused() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVERIFY(writeEveryKind(chat));
    const QByteArray canary("canary bytes");
    QVERIFY(sak::test::createCanary(outside.path(), QStringLiteral("canary.txt"), canary));
    QString error;
    const QString artifact_root = chat.store->artifactRootDirectory(&error);
    QVERIFY2(!artifact_root.isEmpty(), qPrintable(error));
    const QString link = QDir(artifact_root).filePath(QStringLiteral("reports"));
    QVERIFY(!QFileInfo::exists(link));
    QVERIFY(sak::test::createJunction(QDir::toNativeSeparators(link), outside.path()));

    for (const AiReportFormat format :
         {AiReportFormat::Html, AiReportFormat::Markdown, AiReportFormat::PlainText}) {
        const auto written = aiWriteChatReport(*chat.store, format);
        QVERIFY(!written.has_value());
        QVERIFY2(written.error().contains(QStringLiteral("link")),
                 qPrintable(written ? QString() : written.error()));
    }
    QVERIFY(sak::test::canaryIntact(outside.path(), QStringLiteral("canary.txt"), canary));
    QCOMPARE(fileNames(outside.path()), QStringList{QStringLiteral("canary.txt")});
    const QString native_link = QDir::toNativeSeparators(link);
    QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(native_link.utf16())) != 0);
}

void TestAiChatReport::theReportCommandNamesOnlyAFormatNeverAPath() {
    const QList<QPair<QString, AiReportFormat>> taken{
        {QString(), AiReportFormat::Html},
        {QStringLiteral("html"), AiReportFormat::Html},
        {QStringLiteral(" MD "), AiReportFormat::Markdown},
        {QStringLiteral("markdown"), AiReportFormat::Markdown},
        {QStringLiteral("txt"), AiReportFormat::PlainText},
        {QStringLiteral("Text"), AiReportFormat::PlainText},
        {QStringLiteral("plain"), AiReportFormat::PlainText},
    };
    for (const auto& [arguments, format] : taken) {
        const auto parsed = aiChatReportFormatFromArguments(arguments);
        QVERIFY2(parsed.has_value(), qPrintable(arguments));
        QCOMPARE(*parsed, format);
    }
    const QStringList refused{
        QStringLiteral("C:/Users/Public/report.html"),
        QStringLiteral("html C:\\Windows\\Temp\\r.html"),
        QStringLiteral("..\\..\\report.md"),
        QStringLiteral("\\\\server\\share\\r.txt"),
        QStringLiteral("md --out=D:/r.md"),
        QStringLiteral("pdf"),
    };
    for (const QString& arguments : refused) {
        const auto parsed = aiChatReportFormatFromArguments(arguments);
        QVERIFY2(!parsed.has_value(), qPrintable(arguments));
        QCOMPARE(parsed.error(), QString(kAiChatReportArgumentsRefused));
    }
}

void TestAiChatReport::aCopyGoesOnlyWhereTheUserPicked() {
    QTemporaryDir root;
    QTemporaryDir picked;
    QVERIFY(root.isValid());
    QVERIFY(picked.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVERIFY(writeEveryKind(chat));
    const auto report = aiWriteChatReport(*chat.store, AiReportFormat::Html);
    QVERIFY2(report.has_value(), qPrintable(report ? QString() : report.error()));
    const QStringList store_before = folderFingerprint(root.path());

    const QString destination =
        QDir(picked.path()).filePath(QStringLiteral("For the customer.html"));
    const auto copied = aiSaveReportCopy(*report, destination);
    QVERIFY2(copied.has_value(), qPrintable(copied ? QString() : copied.error()));
    QCOMPARE(fileBytes(destination), fileBytes(*report));
    QCOMPARE(fileNames(picked.path()), QStringList{QStringLiteral("For the customer.html")});
    QCOMPARE(folderFingerprint(root.path()), store_before);

    // No choice, no copy.
    QVERIFY(!aiSaveReportCopy(*report, QString()).has_value());
    QCOMPARE(fileNames(picked.path()).size(), qsizetype{1});

    // A link planted at the picked folder is never written through.
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const QByteArray canary("canary bytes");
    QVERIFY(sak::test::createCanary(outside.path(), QStringLiteral("canary.txt"), canary));
    const QString link = QDir(picked.path()).filePath(QStringLiteral("linked"));
    QVERIFY(sak::test::createJunction(QDir::toNativeSeparators(link), outside.path()));
    const auto through_link = aiSaveReportCopy(*report,
                                               QDir(link).filePath(QStringLiteral("copy.html")));
    QVERIFY(!through_link.has_value());
    QCOMPARE(fileNames(outside.path()), QStringList{QStringLiteral("canary.txt")});
    QVERIFY(sak::test::canaryIntact(outside.path(), QStringLiteral("canary.txt"), canary));
    const QString native_link = QDir::toNativeSeparators(link);
    QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(native_link.utf16())) != 0);
}

// The page's /report runs on the GUI thread: a long chat (2,000 rows in 500 turns) is read,
// built and rendered in all three formats quickly. The time is printed for the hold's note.
void TestAiChatReport::aLongChatIsBuiltQuickly() {
    constexpr int kTurns = 500;
    constexpr int kRowsPerTurn = 4;
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const ReportChat chat(root.path());
    QVERIFY(chat.started);
    QVector<QJsonObject> records;
    for (int turn = 0; turn < kTurns; ++turn) {
        const QString turn_id = QStringLiteral("t%1").arg(turn);
        const QString n = QString::number(turn);
        records +=
            turnRecords(turn_id,
                        {textRow(QStringLiteral("u") + n,
                                 kAiItemKindUserMessage,
                                 turn_id,
                                 QStringLiteral("Check disk %1").arg(turn)),
                         toolRow(QStringLiteral("c") + n,
                                 QStringLiteral("run_powershell"),
                                 turn % 2 == 0 ? kAiItemStatusCompleted : kAiItemStatusFailed,
                                 turn_id,
                                 QStringLiteral("exit code 1")),
                         toolRow(QStringLiteral("d") + n,
                                 QStringLiteral("read_file"),
                                 kAiItemStatusCompleted,
                                 turn_id),
                         textRow(QStringLiteral("a") + n,
                                 kAiItemKindAgentMessage,
                                 turn_id,
                                 QStringLiteral("Disk %1 is healthy.").arg(turn))});
    }
    QVERIFY(chat.append(records));

    QElapsedTimer timer;
    timer.start();
    const auto data = aiBuildChatReport(*chat.store, QString());
    QVERIFY2(data.has_value(), qPrintable(data ? QString() : data.error()));
    const qint64 built_ms = timer.elapsed();
    for (const AiReportFormat format :
         {AiReportFormat::Html, AiReportFormat::Markdown, AiReportFormat::PlainText}) {
        QVERIFY(!aiRenderReport(*data, QString(), format).isEmpty());
    }
    const qint64 total_ms = timer.elapsed();
    qInfo(
        "H6 report timing: %d rows in %d turns: built in %lld ms, built and rendered three "
        "times in %lld ms",
        kTurns * kRowsPerTurn,
        kTurns,
        static_cast<long long>(built_ms),
        static_cast<long long>(total_ms));
    QCOMPARE(data->tool_calls, kTurns * 2);
}

QTEST_GUILESS_MAIN(TestAiChatReport)
#include "test_ai_chat_report.moc"
