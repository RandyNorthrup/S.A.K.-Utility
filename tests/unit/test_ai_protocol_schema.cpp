// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The H1 codec against the chat protocol's JSON Schema, vendored byte for byte under
// tests/fixtures/ai_protocol_schema: every event kind and every item kind the codec encodes, with
// every field it writes, conforms; every kind the schema has is either handled or refused as known
// but excluded; the vendored bytes match their recorded hashes; and the check itself refuses.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_agent_event_json.h"

#include "../support/ai_protocol_schema_check.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QtTest/QtTest>

#include <iterator>
#include <variant>

using namespace sak::ai;
using sak::test::aiLoadProtocolSchema;
using sak::test::aiSchemaViolations;
using sak::test::aiUnsupportedSchemaKeywords;

namespace {

const QStringList kSchemaFiles{
    QStringLiteral("agent-event.schema.json"),
    QStringLiteral("item-snapshot.schema.json"),
    QStringLiteral("host-to-webview.schema.json"),
    QStringLiteral("webview-to-host.schema.json"),
};

const QString kSourceCommit = QStringLiteral("07c94bd118b4cf030763dd6820b32fed0dc76142");

QJsonObject loadOrFail(const QString& name) {
    const auto schema = aiLoadProtocolSchema(name);
    if (!schema.has_value()) {
        QTest::qFail(qPrintable(schema.error()), __FILE__, __LINE__);
        return {};
    }
    return *schema;
}

/// One item of @p kind with every field the codec writes.
AiTranscriptItem fullItem(QLatin1StringView kind) {
    AiTranscriptItem item;
    item.item_id = QStringLiteral("item-") + kind;
    item.kind = QString(kind);
    item.status = QString(kAiItemStatusCompleted);
    item.turn_id = QStringLiteral("t1");
    item.text = QStringLiteral("text");
    item.display_text = QStringLiteral("display");
    item.summary = QStringList{QStringLiteral("a"), QStringLiteral("b")};
    item.tool = QStringLiteral("run_powershell");
    item.args = QStringLiteral("{}");
    item.visible_output = QStringLiteral("out");
    item.failure_reason = QStringLiteral("why");
    item.output_ref = AiOutputRef{.id = QStringLiteral("o"), .byte_len = 3};
    item.fallback_text = QStringLiteral("fallback");
    item.attachments = QList<AiMessageAttachment>{AiMessageAttachment{
        .type = QStringLiteral("image"),
        .media_type = QStringLiteral("image/png"),
        .width = 640,
        .height = 480,
        .name = QStringLiteral("shot.png"),
        .size_bytes = 1024,
        .page_count = 1,
    }};
    item.objective = QStringLiteral("objective");
    item.subagent_id = QStringLiteral("sub");
    item.child_session_id = QStringLiteral("child");
    item.depth = 1;
    item.duration_ms = 77;
    item.control_status = QStringLiteral("closed");
    item.usage = AiTokenUsage{
        .input_tokens = 1, .output_tokens = 2, .cached_tokens = 3, .reasoning_tokens = 4};
    item.result = AiSubagentItemResult{.summary = QStringLiteral("done"),
                                       .text = QStringLiteral("all done"),
                                       .error_kind = QStringLiteral("none")};
    item.background = true;
    item.background_initiator = QStringLiteral("user");
    item.exit_code = -1;
    item.paid = QStringLiteral("webSearch");
    item.citations = QList<AiCitation>{AiCitation{.url = QStringLiteral("https://example.com"),
                                                  .title = QStringLiteral("Example")}};
    item.cost_usd = QStringLiteral("0.0125");
    item.workflow_run_id = QStringLiteral("run");
    item.entry_id = QStringLiteral("entry");
    item.script_id = QStringLiteral("script");
    item.trigger_source = QStringLiteral("model");
    item.children = QJsonArray{QJsonObject{{QStringLiteral("childId"), QStringLiteral("c")}}};
    item.message = QStringLiteral("closing");
    item.recorded_at = QStringLiteral("2026-11-19T10:00:00Z");
    item.argument_preview = AiToolArgumentPreview{
        .text = QStringLiteral("{"), .truncated = true, .bytes = 1, .frozen = true};
    return item;
}

AiApprovalRequestedEvent fullApprovalRequested() {
    AiApprovalRequestedEvent event;
    event.approval_id = QStringLiteral("ap1");
    event.item_id = QStringLiteral("c1");
    event.tool_name = QStringLiteral("run_powershell");
    event.raw_args = QStringLiteral("{}");
    event.requirement_id = AiRequirementRef{.approval_id = QStringLiteral("ap1"),
                                            .source_index = 0};
    event.subject = AiApprovalSubject{.kind = QStringLiteral("command"),
                                      .command = QStringLiteral("Get-Date"),
                                      .path = QStringLiteral("C:\\x"),
                                      .access = QStringLiteral("write"),
                                      .host = QStringLiteral("example.com"),
                                      .target = QStringLiteral("spooler"),
                                      .tool_name = QStringLiteral("run_powershell")};
    event.available_choices = {AiApprovalChoice{.choice_id = QStringLiteral("allow_once"),
                                                .label = QStringLiteral("Allow once"),
                                                .decision = QStringLiteral("approved"),
                                                .scope = QStringLiteral("once"),
                                                .accepts_feedback = false,
                                                .rule_preview = QStringLiteral("none")}};
    event.is_judge_escalated = true;
    event.is_protected_write = false;
    event.note = QStringLiteral("note");
    event.is_replayed = false;
    event.turn_id = QStringLiteral("t1");
    return event;
}

AiQuestionRequestedEvent fullQuestionRequested() {
    return AiQuestionRequestedEvent{
        .user_input_id = QStringLiteral("q1"),
        .item_id = QStringLiteral("i4"),
        .questions = {AiQuestion{
            .id = QStringLiteral("q1a"),
            .header = QStringLiteral("Drive"),
            .question = QStringLiteral("Which drive?"),
            .selection = AiQuestionSelection{.mode = QStringLiteral("single"),
                                             .min_selections = 1,
                                             .max_selections = 1},
            .options = {AiQuestionOption{.label = QStringLiteral("C:"),
                                         .description = QStringLiteral("System")}},
        }},
        .is_replayed = false,
    };
}

/// Every event kind the codec handles, each with every field it can write.
QList<AiAgentEvent> everyEvent() {
    AiTranscriptItem preview = fullItem(kAiItemKindToolCall);
    preview.status = QString(kAiItemStatusInProgress);
    preview.args = QString();
    return {
        AiTurnStartedEvent{.turn_id = QStringLiteral("t1")},
        AiUserMessageTurnChangedEvent{.user_message_id = QStringLiteral("u1"),
                                      .turn_id = QStringLiteral("t2")},
        AiItemStartedEvent{.item = fullItem(kAiItemKindAgentMessage)},
        AiToolArgumentPreviewEvent{.item = preview},
        AiTextDeltaEvent{.item_id = QStringLiteral("i1"),
                         .field = QStringLiteral("text"),
                         .delta = QStringLiteral("He")},
        AiItemUpdatedEvent{.item = fullItem(kAiItemKindSubagent)},
        AiItemCompletedEvent{.item = fullItem(kAiItemKindWorkflow)},
        AiTurnCompletedEvent{.turn_id = QStringLiteral("t1"),
                             .terminal = QString(kAiTurnTerminalFailed),
                             .reason = QStringLiteral("Rate limited"),
                             .error_kind = QStringLiteral("rate_limited"),
                             .duration_ms = 1200},
        AiTurnRetryEvent{.turn_id = QStringLiteral("t1"),
                         .attempt = 2,
                         .max_attempts = 4,
                         .retry_delay_ms = 1500,
                         .reason = QStringLiteral("server error")},
        AiTokenUsageEvent{.input_tokens = 1200,
                          .output_tokens = 300,
                          .cached_tokens = 100,
                          .reasoning_tokens = 50,
                          .model_id = QStringLiteral("muse-spark-1"),
                          .packed_tokens_avoided = 0},
        AiContextUsageEvent{
            .used_tokens = 90'000, .window_tokens = 128'000, .pressure = QStringLiteral("medium")},
        AiModelChangedEvent{.model_id = QStringLiteral("muse-spark-1")},
        AiSessionStatusEvent{.status = QStringLiteral("running")},
        AiSessionNamedEvent{.name = QStringLiteral("Printer")},
        AiSkillsChangedEvent{},
        fullApprovalRequested(),
        AiApprovalResolvedEvent{.approval_id = QStringLiteral("ap1"),
                                .item_id = QStringLiteral("c1"),
                                .decision = QStringLiteral("approved"),
                                .resolved_by = QStringLiteral("user"),
                                .reason = QStringLiteral("chosen")},
        fullQuestionRequested(),
        AiQuestionSettledEvent{
            .user_input_id = QStringLiteral("q1"),
            .outcome = QStringLiteral("answered"),
            .answers = {AiQuestionAnswer{.question_id = QStringLiteral("q1a"),
                                         .selected_label = QStringLiteral("C:"),
                                         .selected_labels = QStringList{QStringLiteral("C:")},
                                         .free_text = QStringLiteral("the system one")}},
            .clarification = QStringLiteral("none")},
        AiTodoChangedEvent{.items = {AiTodoItem{.text = QStringLiteral("Scan"),
                                                .status = QStringLiteral("inProgress"),
                                                .active_form = QStringLiteral("Scanning")}}},
        AiTurnWithdrawnEvent{.turn_id = QStringLiteral("t9"), .reason = QStringLiteral("stopped")},
        AiMessageAdmittedEvent{.user_message_id = QStringLiteral("u1")},
        AiBackendNoticeEvent{.level = QString(kAiNoticeLevelWarning),
                             .text = QStringLiteral("Retrying")},
    };
}

/// The discriminator values the agent-event schema's branches name.
QSet<QString> schemaEventTypes(const QJsonObject& schema) {
    QSet<QString> types;
    const QJsonArray branches = schema.value(QLatin1StringView("oneOf")).toArray();
    for (const QJsonValue& branch : branches) {
        types.insert(branch.toObject()
                         .value(QLatin1StringView("properties"))
                         .toObject()
                         .value(QLatin1StringView("type"))
                         .toObject()
                         .value(QLatin1StringView("const"))
                         .toString());
    }
    return types;
}

}  // namespace

class AiProtocolSchemaTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void vendoredFilesMatchTheirProvenance();
    void schemasUseOnlyTheCheckedKeywords();
    void checkRefusesViolations();
    void everyEncodedEventConforms();
    void everyItemKindConforms();
    void everySchemaKindIsHandledOrExcluded();
    void excludedKindsAreKnownButRefused();
};

void AiProtocolSchemaTests::vendoredFilesMatchTheirProvenance() {
    QFile provenance(
        QDir(sak::test::aiProtocolSchemaDirectory()).filePath(QStringLiteral("PROVENANCE.txt")));
    QVERIFY(provenance.open(QIODevice::ReadOnly));
    const QString text = QString::fromLatin1(provenance.readAll());
    QVERIFY(text.contains(kSourceCommit));
    QSet<QString> recorded;
    for (const QString& line : text.split(QLatin1Char('\n'))) {
        const QStringList parts = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (parts.size() != 3 || parts.at(0) != QLatin1StringView("sha256")) {
            continue;
        }
        QFile file(QDir(sak::test::aiProtocolSchemaDirectory()).filePath(parts.at(2)));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(parts.at(2)));
        const QByteArray digest =
            QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex();
        QCOMPARE(QString::fromLatin1(digest), parts.at(1));
        recorded.insert(parts.at(2));
    }
    QCOMPARE(recorded, QSet<QString>(kSchemaFiles.begin(), kSchemaFiles.end()));
}

void AiProtocolSchemaTests::schemasUseOnlyTheCheckedKeywords() {
    for (const QString& name : kSchemaFiles) {
        const QJsonObject schema = loadOrFail(name);
        QVERIFY2(!schema.isEmpty(), qPrintable(name));
        const QStringList unsupported = aiUnsupportedSchemaKeywords(schema);
        QVERIFY2(unsupported.isEmpty(),
                 qPrintable(name + QStringLiteral(": ") +
                            unsupported.mid(0, 5).join(QStringLiteral(", "))));
    }
}

void AiProtocolSchemaTests::checkRefusesViolations() {
    const QJsonObject schema = QJsonDocument::fromJson(R"({
        "type": "object",
        "properties": {
            "kind": {"type": "string", "enum": ["a", "b"]},
            "code": {"type": "string", "pattern": "^x[0-9]+$", "maxLength": 4},
            "count": {"type": "integer", "minimum": 0},
            "list": {"type": "array", "items": {"type": "string"}, "maxItems": 1},
            "fixed": {"type": "string", "const": "k"}
        },
        "required": ["kind"],
        "additionalProperties": false
    })")
                                   .object();
    const auto refused = [&schema](const char* json) {
        return !aiSchemaViolations(QJsonDocument::fromJson(json).object(), schema).isEmpty();
    };
    QVERIFY(!refused(R"({"kind":"a","code":"x12","count":3,"list":["s"],"fixed":"k"})"));
    QVERIFY(refused(R"({})"));
    QVERIFY(refused(R"({"kind":"c"})"));
    QVERIFY(refused(R"({"kind":"a","extra":1})"));
    QVERIFY(refused(R"({"kind":"a","code":"y12"})"));
    QVERIFY(refused(R"({"kind":"a","code":"x1234"})"));
    QVERIFY(refused(R"({"kind":"a","count":1.5})"));
    QVERIFY(refused(R"({"kind":"a","count":-1})"));
    QVERIFY(refused(R"({"kind":"a","list":["s","t"]})"));
    QVERIFY(refused(R"({"kind":"a","list":[1]})"));
    QVERIFY(refused(R"({"kind":"a","fixed":"j"})"));
    QVERIFY(refused(R"({"kind":7})"));
    const QJsonObject one_of =
        QJsonDocument::fromJson(R"({"oneOf":[{"type":"string"},{"type":"string","maxLength":3}]})")
            .object();
    // oneOf needs exactly one branch: one is fine, two and none are refused.
    QVERIFY(aiSchemaViolations(QJsonValue(QStringLiteral("long text")), one_of).isEmpty());
    QVERIFY(!aiSchemaViolations(QJsonValue(QStringLiteral("ab")), one_of).isEmpty());
    QVERIFY(!aiSchemaViolations(QJsonValue(5), one_of).isEmpty());
    QVERIFY(!aiUnsupportedSchemaKeywords(
                 QJsonDocument::fromJson(R"({"type":"object","$ref":"#/x"})").object())
                 .isEmpty());
}

void AiProtocolSchemaTests::everyEncodedEventConforms() {
    const QJsonObject schema = loadOrFail(QStringLiteral("agent-event.schema.json"));
    QSet<QString> covered;
    for (const AiAgentEvent& event : everyEvent()) {
        const QJsonObject encoded = aiAgentEventToJson(event);
        const QStringList violations = aiSchemaViolations(encoded, schema);
        QVERIFY2(violations.isEmpty(),
                 qPrintable(aiAgentEventType(event) + QStringLiteral(": ") +
                            violations.join(QStringLiteral("; "))));
        covered.insert(aiAgentEventType(event));
    }
    QCOMPARE(covered.size(), static_cast<qsizetype>(std::variant_size_v<AiAgentEvent>));
}

void AiProtocolSchemaTests::everyItemKindConforms() {
    const QJsonObject item_schema = loadOrFail(QStringLiteral("item-snapshot.schema.json"));
    const QJsonObject event_schema = loadOrFail(QStringLiteral("agent-event.schema.json"));
    for (const QLatin1StringView kind : {kAiItemKindUserMessage,
                                         kAiItemKindAgentMessage,
                                         kAiItemKindReasoning,
                                         kAiItemKindToolCall,
                                         kAiItemKindWorkflow,
                                         kAiItemKindSubagent,
                                         kAiItemKindCompaction}) {
        const AiTranscriptItem item = fullItem(kind);
        const QStringList alone = aiSchemaViolations(aiTranscriptItemToJson(item), item_schema);
        QVERIFY2(alone.isEmpty(),
                 qPrintable(QString(kind) + QStringLiteral(": ") +
                            alone.join(QStringLiteral("; "))));
        const QStringList in_event = aiSchemaViolations(
            aiAgentEventToJson(AiItemCompletedEvent{.item = item}), event_schema);
        QVERIFY2(in_event.isEmpty(),
                 qPrintable(QString(kind) + QStringLiteral(": ") +
                            in_event.join(QStringLiteral("; "))));
    }
}

void AiProtocolSchemaTests::everySchemaKindIsHandledOrExcluded() {
    const QSet<QString> schema_types =
        schemaEventTypes(loadOrFail(QStringLiteral("agent-event.schema.json")));
    QSet<QString> handled;
    for (const AiAgentEvent& event : everyEvent()) {
        handled.insert(aiAgentEventType(event));
    }
    const QStringList excluded_list = aiExcludedAgentEventTypes();
    const QSet<QString> excluded(excluded_list.begin(), excluded_list.end());
    QVERIFY(!handled.intersects(excluded));
    const QSet<QString> ours = handled + excluded;
    QVERIFY2(schema_types == ours,
             qPrintable(QStringLiteral("only in the schema: %1; only here: %2")
                            .arg(QStringList((schema_types - ours).values()).join(u','),
                                 QStringList((ours - schema_types).values()).join(u','))));
}

void AiProtocolSchemaTests::excludedKindsAreKnownButRefused() {
    const QJsonObject schema = loadOrFail(QStringLiteral("agent-event.schema.json"));
    const char* const samples[] = {
        R"({"type":"schedulesChanged","jobs":[]})",
        R"({"type":"goalChanged","goal":null})",
        R"({"type":"approvalCaution","approvalId":"a","requirementId":{"approvalId":"a",
            "sourceIndex":0}})",
        R"({"type":"elicitationRequested","elicitationId":"e","server":"s","message":"m",
            "fields":[]})",
        R"({"type":"elicitationSettled","elicitationId":"e","action":"cancel"})",
        R"({"type":"approvalUpdated","approvalId":"a","requirementId":{"approvalId":"a",
            "sourceIndex":0},"subject":{"kind":"command"},"availableChoices":[]})",
        R"({"type":"effortChanged","effort":"high"})",
        R"({"type":"approvalModeChanged","mode":"manual"})",
        R"({"type":"viewGap"})",
    };
    for (const char* json : samples) {
        // Valid in the protocol, so the refusal is a decision, not a malformed message.
        const QStringList violations =
            aiSchemaViolations(QJsonDocument::fromJson(QByteArray(json)).object(), schema);
        QVERIFY2(violations.isEmpty(), json);
        const auto decoded = aiDecodeAgentEvent(QByteArray(json));
        QVERIFY2(!decoded.has_value(), json);
        QCOMPARE(decoded.error().code, AiAgentEventDecodeError::ExcludedType);
    }
    QCOMPARE(aiExcludedAgentEventTypes().size(), static_cast<qsizetype>(std::size(samples)));
}

QTEST_GUILESS_MAIN(AiProtocolSchemaTests)
#include "test_ai_protocol_schema.moc"
