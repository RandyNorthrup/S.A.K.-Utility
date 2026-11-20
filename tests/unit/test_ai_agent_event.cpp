// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The agent event union and its JSON codec: one golden wire object per event kind, written by
// hand from the reference harness's event schema; round trips; and every refusal of the strict
// decoder, each with its own error.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/ai_harness_constants.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QtTest/QtTest>

#include <iterator>
#include <variant>

using namespace sak::ai;

namespace {

struct Golden {
    const char* type;
    const char* json;
};

// One wire object per kind, with every field the schema defines for it (both the required and
// the optional ones), so a field dropped from encode or renamed fails its kind's comparison.
const Golden kGoldens[] = {
    {"turnStarted", R"({"type":"turnStarted","turnId":"t1"})"},
    {"userMessageTurnChanged",
     R"({"type":"userMessageTurnChanged","userMessageId":"u1","turnId":"t2"})"},
    {"itemStarted",
     R"({"type":"itemStarted","item":{"itemId":"i1","kind":"agentMessage","status":"inProgress",
        "turnId":"t1","text":"","displayText":"Hello"}})"},
    {"toolArgumentPreview",
     R"({"type":"toolArgumentPreview","item":{"itemId":"i2","kind":"toolCall",
        "status":"inProgress","turnId":"t1","tool":"run_powershell","args":"",
        "argumentPreview":{"text":"{\"command\":\"Get-Pro","truncated":false,"bytes":19,
        "frozen":false}}})"},
    {"textDelta", R"({"type":"textDelta","itemId":"i1","field":"text","delta":"Hel"})"},
    {"itemUpdated",
     R"({"type":"itemUpdated","item":{"itemId":"s1","kind":"subagent","status":"inProgress",
        "turnId":"t1","objective":"Check the disk","subagentId":"a1","childSessionId":"c1",
        "depth":1,"controlStatus":"running","paid":"subagents",
        "usage":{"inputTokens":10,"outputTokens":4,"cachedTokens":0,"reasoningTokens":2}}})"},
    {"itemCompleted",
     R"({"type":"itemCompleted","item":{"itemId":"i3","kind":"toolCall","status":"completed",
        "turnId":"t1","tool":"run_powershell","args":"{\"command\":\"Get-Date\"}",
        "visibleOutput":"Thursday","failureReason":"none","outputRef":{"id":"o1","byteLen":8},
        "background":false,"backgroundInitiator":"model","exitCode":0,"durationMs":31,
        "recordedAt":"2026-11-19T10:00:00Z"}})"},
    {"turnCompleted",
     R"({"type":"turnCompleted","turnId":"t1","terminal":"failed","reason":"Rate limited",
        "errorKind":"rate_limited","durationMs":1200})"},
    {"turnRetry",
     R"({"type":"turnRetry","turnId":"t1","attempt":2,"maxAttempts":4,"retryDelayMs":1500,
        "reason":"server error"})"},
    {"tokenUsage",
     R"({"type":"tokenUsage","inputTokens":1200,"outputTokens":300,"cachedTokens":100,
        "reasoningTokens":50,"modelId":"muse-spark-1","packedTokensAvoided":0})"},
    {"contextUsage",
     R"({"type":"contextUsage","usedTokens":90000,"windowTokens":128000,"pressure":"medium"})"},
    {"modelChanged", R"({"type":"modelChanged","modelId":"muse-spark-1"})"},
    {"sessionStatus", R"({"type":"sessionStatus","status":"running"})"},
    {"sessionNamed", R"({"type":"sessionNamed","name":"Slow boot on the front desk PC"})"},
    {"skillsChanged", R"({"type":"skillsChanged"})"},
    {"approvalRequested",
     R"({"type":"approvalRequested","approvalId":"ap1","itemId":"i3","toolName":"run_powershell",
        "rawArgs":"{\"command\":\"Restart-Service spooler\"}",
        "requirementId":{"approvalId":"ap1","sourceIndex":0},
        "subject":{"kind":"command","command":"Restart-Service spooler","path":"C:\\x",
        "access":"write","host":"example.com","target":"spooler","toolName":"run_powershell"},
        "availableChoices":[{"choiceId":"allow_once","label":"Allow","decision":"approved",
        "scope":"once"},{"choiceId":"abort","label":"Reject","decision":"abort","scope":"once",
        "acceptsFeedback":true,"rulePreview":"none"}],
        "isJudgeEscalated":false,"isProtectedWrite":false,"note":"Assisted asks first",
        "isReplayed":false,"turnId":"t1"})"},
    {"approvalResolved",
     R"({"type":"approvalResolved","approvalId":"ap1","itemId":"i3","decision":"approved",
        "resolvedBy":"user","reason":"chosen on the card"})"},
    {"questionRequested",
     R"({"type":"questionRequested","userInputId":"q1","itemId":"i4",
        "questions":[{"id":"q1a","header":"Drive","question":"Which drive?",
        "selection":{"mode":"single","minSelections":1,"maxSelections":1},
        "options":[{"label":"C:","description":"System"},{"label":"D:"}]}],
        "isReplayed":false})"},
    {"questionSettled",
     R"({"type":"questionSettled","userInputId":"q1","outcome":"answered",
        "answers":[{"questionId":"q1a","selectedLabel":"C:","selectedLabels":["C:"],
        "freeText":"the system one"}],"clarification":"none"})"},
    {"todoChanged",
     R"({"type":"todoChanged","items":[{"text":"Scan the disk","status":"inProgress",
        "activeForm":"Scanning the disk"},{"text":"Report","status":"pending"}]})"},
    {"turnWithdrawn", R"({"type":"turnWithdrawn","turnId":"t9","reason":"stopped"})"},
    {"messageAdmitted", R"({"type":"messageAdmitted","userMessageId":"u1"})"},
    {"backendNotice",
     R"({"type":"backendNotice","level":"warning","text":"The model is busy; retrying."})"},
};

QJsonObject parseObject(const char* json) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray(json), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        qFatal("golden JSON does not parse: %s", json);
    }
    return document.object();
}

AiAgentEventDecodeFailure decodeFailure(const QByteArray& json) {
    const auto decoded = aiDecodeAgentEvent(json);
    if (decoded.has_value()) {
        // Records the failure on the running test; the sentinel below then matches nothing.
        QTest::qFail(qPrintable(QStringLiteral("decoded although it must be refused: %1")
                                    .arg(QString::fromUtf8(json.left(120)))),
                     __FILE__,
                     __LINE__);
        return AiAgentEventDecodeFailure{.code = AiAgentEventDecodeError::NotJson,
                                         .path = QStringLiteral("<decoded>"),
                                         .message = QStringLiteral("<decoded>")};
    }
    return decoded.error();
}

AiTranscriptItem fullItem() {
    AiTranscriptItem item;
    item.item_id = QStringLiteral("full");
    item.kind = QString(kAiItemKindWorkflow);
    item.status = QString(kAiItemStatusCompleted);
    item.turn_id = QStringLiteral("t1");
    item.text = QStringLiteral("text");
    item.display_text = QStringLiteral("display");
    item.summary = QStringList{QStringLiteral("a"), QStringLiteral("b")};
    item.tool = QStringLiteral("run_workflow");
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
        .page_count = std::nullopt,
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
                                       .error_kind = std::nullopt};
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

}  // namespace

class AiAgentEventTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void goldensCoverEveryKind();
    void goldensDecodeToTheirKind();
    void encodeMatchesEveryGolden();
    void goldensRoundTrip();
    void fullItemRoundTrips();
    void derivedRowFieldsAreNeverEncoded();
    void oversizedInputRefused();
    void malformedJsonRefused();
    void nonObjectRefused();
    void missingTypeRefused();
    void unknownTypeRefused();
    void leftOutKindsRefused();
    void missingRequiredFieldRefused();
    void wrongFieldTypeRefused();
    void extraFieldRefused();
    void invalidValuesRefused();
    void previewItemNarrowingEnforced();
    void decodeErrorTextsAreUnique();
};

void AiAgentEventTests::goldensCoverEveryKind() {
    QSet<QString> golden_types;
    for (const Golden& golden : kGoldens) {
        golden_types.insert(QString::fromLatin1(golden.type));
    }
    QCOMPARE(golden_types.size(), static_cast<qsizetype>(std::variant_size_v<AiAgentEvent>));
}

void AiAgentEventTests::goldensDecodeToTheirKind() {
    for (const Golden& golden : kGoldens) {
        const auto decoded = aiDecodeAgentEvent(QByteArray(golden.json));
        QVERIFY2(decoded.has_value(),
                 qPrintable(QStringLiteral("%1: %2").arg(
                     QString::fromLatin1(golden.type),
                     decoded.has_value() ? QString() : decoded.error().message)));
        QCOMPARE(aiAgentEventType(*decoded), QString::fromLatin1(golden.type));
    }
}

void AiAgentEventTests::encodeMatchesEveryGolden() {
    for (const Golden& golden : kGoldens) {
        const auto decoded = aiDecodeAgentEvent(QByteArray(golden.json));
        QVERIFY(decoded.has_value());
        const QJsonObject encoded = aiAgentEventToJson(*decoded);
        const QJsonObject expected = parseObject(golden.json);
        QVERIFY2(encoded == expected,
                 qPrintable(QStringLiteral("%1 encoded as %2")
                                .arg(QString::fromLatin1(golden.type),
                                     QString::fromUtf8(aiEncodeAgentEvent(*decoded)))));
    }
}

void AiAgentEventTests::goldensRoundTrip() {
    for (const Golden& golden : kGoldens) {
        const auto first = aiDecodeAgentEvent(QByteArray(golden.json));
        QVERIFY(first.has_value());
        const auto second = aiDecodeAgentEvent(aiEncodeAgentEvent(*first));
        QVERIFY(second.has_value());
        QVERIFY2(*first == *second, golden.type);
    }
}

void AiAgentEventTests::fullItemRoundTrips() {
    const AiAgentEvent event = AiItemCompletedEvent{.item = fullItem()};
    const auto decoded = aiDecodeAgentEvent(aiEncodeAgentEvent(event));
    QVERIFY2(decoded.has_value(),
             qPrintable(decoded.has_value() ? QString() : decoded.error().message));
    QVERIFY(*decoded == event);
    const auto item = aiTranscriptItemFromJson(aiTranscriptItemToJson(fullItem()));
    QVERIFY(item.has_value());
    QVERIFY(*item == fullItem());
}

void AiAgentEventTests::derivedRowFieldsAreNeverEncoded() {
    AiTranscriptItem item = fullItem();
    item.notice_level = QStringLiteral("warning");
    item.error_kind = QStringLiteral("rate_limited");
    const QJsonObject encoded = aiTranscriptItemToJson(item);
    QVERIFY(encoded == aiTranscriptItemToJson(fullItem()));
}

void AiAgentEventTests::oversizedInputRefused() {
    const QByteArray padding(kAiAgentEventMaxBytes, ' ');
    const QByteArray json = R"({"type":"turnStarted","turnId":"t1"})" + padding;
    QCOMPARE(decodeFailure(json).code, AiAgentEventDecodeError::OversizedInput);
    // At the limit itself the same event decodes (whitespace is valid JSON).
    const QByteArray at_limit = QByteArray(R"({"type":"turnStarted","turnId":"t1"})")
                                    .leftJustified(kAiAgentEventMaxBytes, ' ');
    QVERIFY(aiDecodeAgentEvent(at_limit).has_value());
}

void AiAgentEventTests::malformedJsonRefused() {
    QCOMPARE(decodeFailure(R"({"type":"turnStarted",)").code, AiAgentEventDecodeError::NotJson);
}

void AiAgentEventTests::nonObjectRefused() {
    QCOMPARE(decodeFailure(R"([{"type":"turnStarted","turnId":"t1"}])").code,
             AiAgentEventDecodeError::NotAnObject);
}

void AiAgentEventTests::missingTypeRefused() {
    QCOMPARE(decodeFailure(R"({"turnId":"t1"})").code, AiAgentEventDecodeError::MissingType);
    QCOMPARE(decodeFailure(R"({"type":7,"turnId":"t1"})").code,
             AiAgentEventDecodeError::MissingType);
}

void AiAgentEventTests::unknownTypeRefused() {
    // Shaped exactly like a turnStarted, so only the discriminator can refuse it.
    const auto failure = decodeFailure(R"({"type":"turnBegan","turnId":"t1"})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::UnknownType);
    QCOMPARE(failure.path, QStringLiteral("type"));
}

void AiAgentEventTests::leftOutKindsRefused() {
    const char* const left_out[] = {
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
    // Known to the protocol but deliberately not handled: refused as excluded, not as unknown.
    for (const char* json : left_out) {
        QCOMPARE(decodeFailure(QByteArray(json)).code, AiAgentEventDecodeError::ExcludedType);
    }
    QCOMPARE(aiExcludedAgentEventTypes().size(), static_cast<qsizetype>(std::size(left_out)));
}

void AiAgentEventTests::missingRequiredFieldRefused() {
    auto failure = decodeFailure(R"({"type":"turnStarted"})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::MissingField);
    QCOMPARE(failure.path, QStringLiteral("turnId"));
    failure = decodeFailure(R"({"type":"itemStarted","item":{"itemId":"i","kind":"toolCall"}})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::MissingField);
    QCOMPARE(failure.path, QStringLiteral("item.status"));
    failure = decodeFailure(
        R"({"type":"approvalResolved","approvalId":"a","itemId":"i","decision":"abort"})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::MissingField);
    QCOMPARE(failure.path, QStringLiteral("resolvedBy"));
    failure = decodeFailure(R"({"type":"todoChanged","items":[{"text":"x"}]})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::MissingField);
    QCOMPARE(failure.path, QStringLiteral("items[0].status"));
}

void AiAgentEventTests::wrongFieldTypeRefused() {
    auto failure = decodeFailure(R"({"type":"turnStarted","turnId":7})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::WrongFieldType);
    QCOMPARE(failure.path, QStringLiteral("turnId"));
    failure = decodeFailure(R"({"type":"itemStarted","item":{"itemId":"i","kind":"reasoning",
        "status":"inProgress","summary":["a",2]}})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::WrongFieldType);
    QCOMPARE(failure.path, QStringLiteral("item.summary[1]"));
    // An optional field present as null is the wrong type, not absent.
    failure = decodeFailure(
        R"({"type":"turnCompleted","turnId":"t","terminal":"completed","reason":null})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::WrongFieldType);
    QCOMPARE(failure.path, QStringLiteral("reason"));
}

void AiAgentEventTests::extraFieldRefused() {
    auto failure = decodeFailure(R"({"type":"turnStarted","turnId":"t1","agentRole":"x"})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::ExtraField);
    QCOMPARE(failure.path, QStringLiteral("agentRole"));
    // A field of an excluded part (team cards) inside an item is refused, not dropped.
    failure = decodeFailure(R"({"type":"itemStarted","item":{"itemId":"i","kind":"toolCall",
        "status":"inProgress","teamWorker":{"role":"x"}}})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::ExtraField);
    QCOMPARE(failure.path, QStringLiteral("item.teamWorker"));
    failure = decodeFailure(R"({"type":"approvalRequested","approvalId":"a","itemId":"i",
        "toolName":"t","rawArgs":"{}","requirementId":{"approvalId":"a","sourceIndex":0},
        "subject":{"kind":"command","stages":[]},"availableChoices":[],
        "isJudgeEscalated":false,"isProtectedWrite":false})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::ExtraField);
    QCOMPARE(failure.path, QStringLiteral("subject.stages"));
}

void AiAgentEventTests::invalidValuesRefused() {
    const struct {
        const char* json;
        const char* path;
    } cases[] = {
        {R"({"type":"itemStarted","item":{"itemId":"i","kind":"teamPlan","status":"inProgress"}})",
         "item.kind"},
        {R"({"type":"itemStarted","item":{"itemId":"i","kind":"notice","status":"completed"}})",
         "item.kind"},
        {R"({"type":"itemStarted","item":{"itemId":"i","kind":"toolCall","status":"bogus"}})",
         "item.status"},
        {R"({"type":"itemStarted","item":{"itemId":"","kind":"toolCall","status":"inProgress"}})",
         "item.itemId"},
        {R"({"type":"itemCompleted","item":{"itemId":"i","kind":"agentMessage",
            "status":"completed","costUsd":"0.50"}})",
         "item.costUsd"},
        {R"({"type":"turnCompleted","turnId":"t","terminal":"done"})", "terminal"},
        {R"({"type":"backendNotice","level":"debug","text":"x"})", "level"},
        {R"({"type":"contextUsage","usedTokens":1,"pressure":"extreme"})", "pressure"},
        {R"({"type":"turnRetry","turnId":"t","attempt":1.5,"maxAttempts":3,"retryDelayMs":10,
            "reason":"r"})",
         "attempt"},
        {R"({"type":"tokenUsage","inputTokens":1e300,"outputTokens":1})", "inputTokens"},
        {R"({"type":"messageAdmitted","userMessageId":""})", "userMessageId"},
        {R"({"type":"itemCompleted","item":{"itemId":"i","kind":"toolCall","status":"completed",
            "paid":"freeLunch"}})",
         "item.paid"},
    };
    for (const auto& refused : cases) {
        const auto failure = decodeFailure(QByteArray(refused.json));
        QVERIFY2(failure.code == AiAgentEventDecodeError::InvalidValue, refused.json);
        QCOMPARE(failure.path, QString::fromLatin1(refused.path));
    }
}

void AiAgentEventTests::previewItemNarrowingEnforced() {
    auto failure = decodeFailure(R"({"type":"toolArgumentPreview","item":{"itemId":"i",
        "kind":"toolCall","status":"inProgress","args":""}})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::MissingField);
    QCOMPARE(failure.path, QStringLiteral("item.argumentPreview"));
    failure = decodeFailure(R"({"type":"toolArgumentPreview","item":{"itemId":"i",
        "kind":"toolCall","status":"inProgress","argumentPreview":{"text":"","truncated":false}}})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::MissingField);
    QCOMPARE(failure.path, QStringLiteral("item.args"));
    failure = decodeFailure(R"({"type":"toolArgumentPreview","item":{"itemId":"i",
        "kind":"toolCall","status":"inProgress","args":"{}",
        "argumentPreview":{"text":"","truncated":false}}})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::InvalidValue);
    QCOMPARE(failure.path, QStringLiteral("item.args"));
    failure = decodeFailure(R"({"type":"toolArgumentPreview","item":{"itemId":"i",
        "kind":"agentMessage","status":"inProgress","args":"",
        "argumentPreview":{"text":"","truncated":false}}})");
    QCOMPARE(failure.code, AiAgentEventDecodeError::InvalidValue);
    QCOMPARE(failure.path, QStringLiteral("item.kind"));
    const QString long_text(kAiToolArgumentPreviewMaxChars + 1, QLatin1Char('x'));
    const QByteArray oversized_preview =
        QByteArray(R"({"type":"toolArgumentPreview","item":{"itemId":"i","kind":"toolCall",)"
                   R"("status":"inProgress","args":"","argumentPreview":{"text":")") +
        long_text.toLatin1() + QByteArray(R"(","truncated":true}}})");
    failure = decodeFailure(oversized_preview);
    QCOMPARE(failure.code, AiAgentEventDecodeError::InvalidValue);
    QCOMPARE(failure.path, QStringLiteral("item.argumentPreview.text"));
}

void AiAgentEventTests::decodeErrorTextsAreUnique() {
    const AiAgentEventDecodeError codes[] = {
        AiAgentEventDecodeError::OversizedInput,
        AiAgentEventDecodeError::NotJson,
        AiAgentEventDecodeError::NotAnObject,
        AiAgentEventDecodeError::MissingType,
        AiAgentEventDecodeError::UnknownType,
        AiAgentEventDecodeError::ExcludedType,
        AiAgentEventDecodeError::MissingField,
        AiAgentEventDecodeError::WrongFieldType,
        AiAgentEventDecodeError::ExtraField,
        AiAgentEventDecodeError::InvalidValue,
    };
    QSet<QString> texts;
    for (const AiAgentEventDecodeError code : codes) {
        const QString text = aiAgentEventDecodeErrorText(code);
        QVERIFY(!text.isEmpty());
        texts.insert(text);
    }
    QCOMPARE(texts.size(), static_cast<qsizetype>(std::size(codes)));
}

QTEST_GUILESS_MAIN(AiAgentEventTests)
#include "test_ai_agent_event.moc"
