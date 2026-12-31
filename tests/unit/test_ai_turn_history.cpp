// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_turn_history.cpp
/// @brief TurnHistoryStore (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.2): the session's canonical
/// turn items in turns.jsonl, written without following a link and redacted as the transcript
/// is, and the replay a vendor that keeps no conversation is sent, through ResponsesWire.

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_model_wire_responses.h"
#include "sak/ai/ai_turn_history.h"

#include "../support/junction_fixture.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using sak::ai::ConversationStore;
using sak::ai::OpenAIHistoryItem;
using sak::ai::TurnHistoryStore;
using sak::ai::TurnItem;
using sak::ai::TurnItemKind;

namespace {

const QString kOpenAi = QStringLiteral("openai");
const QString kModel = QStringLiteral("gpt-5.6-sol");

TurnItem textItem(TurnItemKind kind, const QString& text) {
    TurnItem item;
    item.kind = kind;
    item.text = text;
    return item;
}

TurnItem callItem(const QString& call_id) {
    TurnItem item;
    item.kind = TurnItemKind::FunctionCall;
    item.call_id = call_id;
    item.name = QStringLiteral("read_file");
    item.arguments_json = QStringLiteral("{\"path\":\"C:/x.txt\"}");
    item.vendor_id = kOpenAi;
    item.model_id = kModel;
    return item;
}

TurnItem outputItem(const QString& call_id) {
    TurnItem item;
    item.kind = TurnItemKind::FunctionOutput;
    item.call_id = call_id;
    item.output = QStringLiteral("{\"ok\":true}");
    return item;
}

QJsonObject reasoningObject(const QString& encrypted) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("reasoning")},
                       {QStringLiteral("id"), QStringLiteral("rs_1")},
                       {QStringLiteral("encrypted_content"), encrypted}};
}

TurnItem reasoningItem(const QString& vendor, const QString& model) {
    TurnItem item;
    item.kind = TurnItemKind::Reasoning;
    item.vendor_id = vendor;
    item.model_id = model;
    item.opaque = reasoningObject(QStringLiteral("opaque-ciphertext"));
    return item;
}

/// One line per replayed item, so a whole replay compares in one QCOMPARE.
QStringList describe(const QVector<OpenAIHistoryItem>& history) {
    QStringList lines;
    for (const OpenAIHistoryItem& item : history) {
        switch (item.type) {
        case OpenAIHistoryItem::Type::UserMessage:
            lines << QStringLiteral("user:%1").arg(item.text);
            break;
        case OpenAIHistoryItem::Type::AssistantMessage:
            lines << QStringLiteral("assistant:%1").arg(item.text);
            break;
        case OpenAIHistoryItem::Type::FunctionCall:
            lines << QStringLiteral("call:%1:%2").arg(item.call_id, item.name);
            break;
        case OpenAIHistoryItem::Type::FunctionOutput:
            lines << QStringLiteral("output:%1").arg(item.call_id);
            break;
        case OpenAIHistoryItem::Type::Reasoning:
            lines << QStringLiteral("reasoning:%1")
                         .arg(item.opaque.value(QStringLiteral("id")).toString());
            break;
        }
    }
    return lines;
}

/// The secret shapes are put together at run time so the source holds no key-shaped literal.
QString openAiShapedKey() {
    return QStringLiteral("sk-") + QStringLiteral("turnhistory0123456789abcdef");
}

QString awsShapedKeyId() {
    return QStringLiteral("AKIA") + QStringLiteral("TURNHISTORYTEST1");
}

}  // namespace

class AiTurnHistoryTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyKindRoundTripsThroughJson();
    void unknownOrIncompleteItemIsRefused();
    void turnIdRoundTripsAndAnUntaggedRecordStillLoads();
    void appendWritesTurnsJsonlInOrderAndLoadReadsItBack();
    void appendRedactsAsTheTranscriptDoes();
    void loadRefusesARecordThatIsNotATurnItem();
    void appendNeverGoesThroughASessionFolderSwappedForAJunction();
    void responseTurnTagsTheModelsItems();
    void replayKeepsTheConversationInOrder();
    void replayDropsReasoningWhenTheVendorChanges();
    void replayDropsReasoningWhenTheModelChanges();
    void replayKeepsReasoningForTheModelThatWroteIt();
    void replayDropsAnUnansweredCallAndAnOrphanOutput();
    void replayNamesAttachmentsWithoutTheirContent();
    void wireSendsTheHistoryBeforeThisTurn();
    void wireRefusesHistoryTogetherWithAPreviousResponse();
    void wireRefusesABrokenHistoryItem();
};

void AiTurnHistoryTests::everyKindRoundTripsThroughJson() {
    TurnItem attachment;
    attachment.kind = TurnItemKind::Attachment;
    attachment.attachment_kind = QStringLiteral("Image file");
    attachment.label = QStringLiteral("screen.png");
    attachment.path = QStringLiteral("C:/shots/screen.png");
    const QVector<TurnItem> items{textItem(TurnItemKind::UserMessage, QStringLiteral("hi")),
                                  attachment,
                                  textItem(TurnItemKind::AssistantText, QStringLiteral("hello")),
                                  callItem(QStringLiteral("call_1")),
                                  outputItem(QStringLiteral("call_1")),
                                  reasoningItem(kOpenAi, kModel)};
    for (const TurnItem& item : items) {
        const auto back = TurnItem::fromJson(item.toJson());
        QVERIFY(back.has_value());
        QCOMPARE(back->toJson(), item.toJson());
        QCOMPARE(static_cast<int>(back->kind), static_cast<int>(item.kind));
    }
}

void AiTurnHistoryTests::unknownOrIncompleteItemIsRefused() {
    QVERIFY(!TurnItem::fromJson(QJsonObject{{QStringLiteral("kind"), QStringLiteral("memo")}}));
    QVERIFY(!TurnItem::fromJson(QJsonObject{}));
    TurnItem call = callItem(QStringLiteral("call_1"));
    call.name.clear();
    QVERIFY(!TurnItem::fromJson(call.toJson()));
    TurnItem output = outputItem(QString());
    QVERIFY(!TurnItem::fromJson(output.toJson()));
    TurnItem reasoning = reasoningItem(kOpenAi, QString());
    QVERIFY(!TurnItem::fromJson(reasoning.toJson()));
    TurnItem not_reasoning = reasoningItem(kOpenAi, kModel);
    not_reasoning.opaque = QJsonObject{{QStringLiteral("type"), QStringLiteral("message")}};
    QVERIFY(!TurnItem::fromJson(not_reasoning.toJson()));
}

void AiTurnHistoryTests::turnIdRoundTripsAndAnUntaggedRecordStillLoads() {
    // A record written before turns were tagged has no turn_id: it loads, untagged, and writes
    // back exactly as it came (no empty turn_id field appears).
    const QJsonObject old_record{{QStringLiteral("kind"), QStringLiteral("user_message")},
                                 {QStringLiteral("text"), QStringLiteral("hi")}};
    const auto old_item = TurnItem::fromJson(old_record);
    QVERIFY(old_item.has_value());
    QVERIFY(old_item->turn_id.isEmpty());
    QCOMPARE(old_item->toJson(), old_record);

    TurnItem tagged = callItem(QStringLiteral("call_7"));
    tagged.turn_id = QStringLiteral("turn-42");
    const QJsonObject json = tagged.toJson();
    QCOMPARE(json.value(QStringLiteral("turn_id")).toString(), QStringLiteral("turn-42"));
    const auto back = TurnItem::fromJson(json);
    QVERIFY(back.has_value());
    QCOMPARE(back->turn_id, QStringLiteral("turn-42"));
    QCOMPARE(back->toJson(), json);

    QJsonObject not_text = json;
    not_text.insert(QStringLiteral("turn_id"), 42);
    const auto refused = TurnItem::fromJson(not_text);
    QVERIFY(!refused.has_value());
    QVERIFY(refused.error().contains(QStringLiteral("turn_id")));
}

void AiTurnHistoryTests::appendWritesTurnsJsonlInOrderAndLoadReadsItBack() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto store = std::make_shared<ConversationStore>(root.path());
    QString error;
    QVERIFY2(store->startSession(QStringLiteral("Turns"), &error), qPrintable(error));
    const TurnHistoryStore history(store);
    const QVector<TurnItem> first{textItem(TurnItemKind::UserMessage, QStringLiteral("one"))};
    const QVector<TurnItem> second{textItem(TurnItemKind::AssistantText, QStringLiteral("two")),
                                   callItem(QStringLiteral("call_1"))};
    QVERIFY2(history.append(first, &error), qPrintable(error));
    QVERIFY2(history.append(second, &error), qPrintable(error));

    const QString path =
        QDir(store->currentSessionInfo().path).filePath(QStringLiteral("turns.jsonl"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll().count('\n'), 3);

    const auto loaded = history.load(store->currentSessionId(), &error);
    QVERIFY2(loaded.has_value(), qPrintable(error));
    QCOMPARE(loaded->size(), 3);
    QCOMPARE(loaded->at(0).text, QStringLiteral("one"));
    QCOMPARE(loaded->at(1).text, QStringLiteral("two"));
    QCOMPARE(loaded->at(2).call_id, QStringLiteral("call_1"));

    // A session with no turns yet has an empty history, not an error.
    QVERIFY2(store->startSession(QStringLiteral("Empty"), &error), qPrintable(error));
    const auto empty = history.load(store->currentSessionId(), &error);
    QVERIFY2(empty.has_value(), qPrintable(error));
    QVERIFY(empty->isEmpty());
}

void AiTurnHistoryTests::appendRedactsAsTheTranscriptDoes() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto store = std::make_shared<ConversationStore>(root.path());
    QString error;
    QVERIFY2(store->startSession(QStringLiteral("Secrets"), &error), qPrintable(error));
    const TurnHistoryStore history(store);
    const QString key = openAiShapedKey();
    TurnItem call = callItem(QStringLiteral("call_1"));
    call.arguments_json = QStringLiteral("{\"key\":\"%1\"}").arg(key);
    TurnItem output = outputItem(QStringLiteral("call_1"));
    output.output = QStringLiteral("printed %1").arg(key);
    TurnItem reasoning = reasoningItem(kOpenAi, kModel);
    // The vendor's ciphertext is kept byte for byte even where it looks like a key; the rest of
    // the item is redacted.
    const QString ciphertext = QStringLiteral("blob %1 blob").arg(awsShapedKeyId());
    reasoning.opaque = reasoningObject(ciphertext);
    reasoning.opaque.insert(QStringLiteral("summary"), QStringLiteral("saw %1").arg(key));
    const QVector<TurnItem> items{textItem(TurnItemKind::UserMessage,
                                           QStringLiteral("my key is %1").arg(key)),
                                  call,
                                  output,
                                  reasoning};
    QVERIFY2(history.append(items, &error), qPrintable(error));

    QFile file(QDir(store->currentSessionInfo().path).filePath(QStringLiteral("turns.jsonl")));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray written = file.readAll();
    QVERIFY(!written.contains(key.toUtf8()));
    QVERIFY(written.contains(awsShapedKeyId().toUtf8()));

    const auto loaded = history.load(store->currentSessionId(), &error);
    QVERIFY2(loaded.has_value(), qPrintable(error));
    QCOMPARE(loaded->at(0).text, QStringLiteral("my key is sk-...[redacted]"));
    QVERIFY(!loaded->at(1).arguments_json.contains(key));
    QCOMPARE(loaded->at(2).output, QStringLiteral("printed sk-...[redacted]"));
    QCOMPARE(loaded->at(3).opaque.value(QStringLiteral("encrypted_content")).toString(),
             ciphertext);
    QVERIFY(!loaded->at(3).opaque.value(QStringLiteral("summary")).toString().contains(key));
}

void AiTurnHistoryTests::loadRefusesARecordThatIsNotATurnItem() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    auto store = std::make_shared<ConversationStore>(root.path());
    QString error;
    QVERIFY2(store->startSession(QStringLiteral("Broken"), &error), qPrintable(error));
    QVERIFY2(store->appendTurnRecords(
                 {textItem(TurnItemKind::UserMessage, QStringLiteral("ok")).toJson(),
                  QJsonObject{{QStringLiteral("kind"), QStringLiteral("memo")}}},
                 &error),
             qPrintable(error));
    const TurnHistoryStore history(store);
    QVERIFY(!history.load(store->currentSessionId(), &error).has_value());
    QVERIFY2(error.startsWith(QStringLiteral("Turn history line 2:")), qPrintable(error));
    QVERIFY(!history.load(QStringLiteral("../outside"), &error).has_value());
}

void AiTurnHistoryTests::appendNeverGoesThroughASessionFolderSwappedForAJunction() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    const QString canary_name = QStringLiteral("keep.txt");
    const QByteArray canary_bytes("the canary must survive");
    QVERIFY(sak::test::createCanary(outside.path(), canary_name, canary_bytes));
    auto store = std::make_shared<ConversationStore>(root.path());
    QString error;
    QVERIFY2(store->startSession(QStringLiteral("Swapped"), &error), qPrintable(error));
    const QString id = store->currentSessionId();
    QVERIFY(QDir(root.path()).rename(id, id + QStringLiteral("_original")));
    QVERIFY(sak::test::createJunction(QDir(root.path()).filePath(id), outside.path()));

    const TurnHistoryStore history(store);
    QVERIFY(!history.append({textItem(TurnItemKind::UserMessage, QStringLiteral("hi"))}, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QVERIFY(sak::test::canaryIntact(outside.path(), canary_name, canary_bytes));
}

void AiTurnHistoryTests::responseTurnTagsTheModelsItems() {
    const QJsonObject body{
        {QStringLiteral("id"), QStringLiteral("resp_1")},
        {QStringLiteral("status"), QStringLiteral("completed")},
        {QStringLiteral("output"),
         QJsonArray{reasoningObject(QStringLiteral("cipher")),
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("message")},
                                {QStringLiteral("content"),
                                 QJsonArray{QJsonObject{
                                     {QStringLiteral("type"), QStringLiteral("output_text")},
                                     {QStringLiteral("text"), QStringLiteral("Reading it")}}}}},
                    QJsonObject{{QStringLiteral("type"), QStringLiteral("function_call")},
                                {QStringLiteral("call_id"), QStringLiteral("call_7")},
                                {QStringLiteral("name"), QStringLiteral("read_file")},
                                {QStringLiteral("arguments"), QStringLiteral("{}")}}}}};
    QString error;
    const auto result = sak::ai::ResponsesWire::parseResponseObject(
        QJsonDocument(body).toJson(QJsonDocument::Compact), &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(result.reasoning_items.size(), 1);

    const QVector<TurnItem> items = TurnHistoryStore::responseTurn(result, kOpenAi, kModel);
    QCOMPARE(items.size(), 3);
    QCOMPARE(static_cast<int>(items.at(0).kind), static_cast<int>(TurnItemKind::Reasoning));
    QCOMPARE(items.at(0).opaque, reasoningObject(QStringLiteral("cipher")));
    QCOMPARE(items.at(1).text, QStringLiteral("Reading it"));
    QCOMPARE(items.at(2).call_id, QStringLiteral("call_7"));
    for (const TurnItem& item : items) {
        QCOMPARE(item.vendor_id, kOpenAi);
        QCOMPARE(item.model_id, kModel);
    }
}

void AiTurnHistoryTests::replayKeepsTheConversationInOrder() {
    const QVector<TurnItem> items{textItem(TurnItemKind::UserMessage, QStringLiteral("find x")),
                                  textItem(TurnItemKind::AssistantText, QStringLiteral("looking")),
                                  callItem(QStringLiteral("call_1")),
                                  outputItem(QStringLiteral("call_1")),
                                  textItem(TurnItemKind::AssistantText, QStringLiteral("found")),
                                  textItem(TurnItemKind::UserMessage, QStringLiteral("thanks"))};
    QCOMPARE(describe(TurnHistoryStore::replay(items, kOpenAi, kModel)),
             (QStringList{QStringLiteral("user:find x"),
                          QStringLiteral("assistant:looking"),
                          QStringLiteral("call:call_1:read_file"),
                          QStringLiteral("output:call_1"),
                          QStringLiteral("assistant:found"),
                          QStringLiteral("user:thanks")}));
}

void AiTurnHistoryTests::replayDropsReasoningWhenTheVendorChanges() {
    const QVector<TurnItem> items{textItem(TurnItemKind::UserMessage, QStringLiteral("q")),
                                  reasoningItem(kOpenAi, kModel),
                                  textItem(TurnItemKind::AssistantText, QStringLiteral("a"))};
    QCOMPARE(describe(TurnHistoryStore::replay(items, QStringLiteral("meta"), kModel)),
             (QStringList{QStringLiteral("user:q"), QStringLiteral("assistant:a")}));
}

void AiTurnHistoryTests::replayDropsReasoningWhenTheModelChanges() {
    const QVector<TurnItem> items{textItem(TurnItemKind::UserMessage, QStringLiteral("q")),
                                  reasoningItem(kOpenAi, kModel),
                                  textItem(TurnItemKind::AssistantText, QStringLiteral("a"))};
    QCOMPARE(describe(TurnHistoryStore::replay(items, kOpenAi, QStringLiteral("gpt-5.6-luna"))),
             (QStringList{QStringLiteral("user:q"), QStringLiteral("assistant:a")}));
}

void AiTurnHistoryTests::replayKeepsReasoningForTheModelThatWroteIt() {
    const QVector<TurnItem> items{textItem(TurnItemKind::UserMessage, QStringLiteral("q")),
                                  reasoningItem(kOpenAi, kModel),
                                  textItem(TurnItemKind::AssistantText, QStringLiteral("a"))};
    const QVector<OpenAIHistoryItem> history = TurnHistoryStore::replay(items, kOpenAi, kModel);
    QCOMPARE(describe(history),
             (QStringList{QStringLiteral("user:q"),
                          QStringLiteral("reasoning:rs_1"),
                          QStringLiteral("assistant:a")}));
    QCOMPARE(history.at(1).opaque, reasoningObject(QStringLiteral("opaque-ciphertext")));
}

void AiTurnHistoryTests::replayDropsAnUnansweredCallAndAnOrphanOutput() {
    // A turn stopped after the model asked for call_1 (no output), an output whose call was
    // never recorded, and a second output for an answered call: none can go back.
    const QVector<TurnItem> items{textItem(TurnItemKind::UserMessage, QStringLiteral("q")),
                                  callItem(QStringLiteral("call_1")),
                                  outputItem(QStringLiteral("call_lost")),
                                  textItem(TurnItemKind::UserMessage, QStringLiteral("again")),
                                  callItem(QStringLiteral("call_2")),
                                  outputItem(QStringLiteral("call_2")),
                                  outputItem(QStringLiteral("call_2"))};
    QCOMPARE(describe(TurnHistoryStore::replay(items, kOpenAi, kModel)),
             (QStringList{QStringLiteral("user:q"),
                          QStringLiteral("user:again"),
                          QStringLiteral("call:call_2:read_file"),
                          QStringLiteral("output:call_2")}));
}

void AiTurnHistoryTests::replayNamesAttachmentsWithoutTheirContent() {
    TurnItem attachment;
    attachment.attachment_kind = QStringLiteral("Text file");
    attachment.label = QStringLiteral("notes.txt");
    attachment.path = QStringLiteral("C:/work/notes.txt");
    const QVector<TurnItem> items = TurnHistoryStore::userTurn(QStringLiteral("read this"),
                                                               {attachment});
    QCOMPARE(items.size(), 2);
    QCOMPARE(static_cast<int>(items.at(1).kind), static_cast<int>(TurnItemKind::Attachment));
    QCOMPARE(describe(TurnHistoryStore::replay(items, kOpenAi, kModel)),
             QStringList{QStringLiteral(
                 "user:read this\n[Attached earlier and not sent again: Text file notes.txt]")});
}

void AiTurnHistoryTests::wireSendsTheHistoryBeforeThisTurn() {
    sak::ai::OpenAIResponseRequest request;
    request.instructions = QStringLiteral("be brief");
    request.input = QStringLiteral("and now?");
    request.history =
        TurnHistoryStore::replay({textItem(TurnItemKind::UserMessage, QStringLiteral("q")),
                                  reasoningItem(kOpenAi, kModel),
                                  textItem(TurnItemKind::AssistantText, QStringLiteral("a")),
                                  callItem(QStringLiteral("call_1")),
                                  outputItem(QStringLiteral("call_1"))},
                                 kOpenAi,
                                 kModel);
    const QJsonObject payload =
        QJsonDocument::fromJson(sak::ai::ResponsesWire::buildPayload(request, kModel, false))
            .object();
    const auto user = [](const QString& text) {
        return QJsonObject{
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("content"),
             QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("input_text")},
                                    {QStringLiteral("text"), text}}}}};
    };
    const QJsonArray expected{
        user(QStringLiteral("q")),
        reasoningObject(QStringLiteral("opaque-ciphertext")),
        QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                    {QStringLiteral("content"),
                     QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("output_text")},
                                            {QStringLiteral("text"), QStringLiteral("a")}}}}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("function_call")},
                    {QStringLiteral("call_id"), QStringLiteral("call_1")},
                    {QStringLiteral("name"), QStringLiteral("read_file")},
                    {QStringLiteral("arguments"), QStringLiteral("{\"path\":\"C:/x.txt\"}")}},
        QJsonObject{{QStringLiteral("type"), QStringLiteral("function_call_output")},
                    {QStringLiteral("call_id"), QStringLiteral("call_1")},
                    {QStringLiteral("output"), QStringLiteral("{\"ok\":true}")}},
        user(QStringLiteral("and now?"))};
    QCOMPARE(payload.value(QStringLiteral("input")).toArray(), expected);
    QVERIFY(!payload.contains(QStringLiteral("previous_response_id")));
}

void AiTurnHistoryTests::wireRefusesHistoryTogetherWithAPreviousResponse() {
    sak::ai::OpenAIResponseRequest request;
    request.input = QStringLiteral("next");
    request.previous_response_id = QStringLiteral("resp_1");
    request.history = {OpenAIHistoryItem{.type = OpenAIHistoryItem::Type::UserMessage,
                                         .text = QStringLiteral("q"),
                                         .call_id = {},
                                         .name = {},
                                         .arguments_json = {},
                                         .output = {},
                                         .opaque = {}}};
    QVERIFY(!sak::ai::ResponsesWire::requestError(request).isEmpty());
    QVERIFY(sak::ai::ResponsesWire::buildPayload(request, kModel, false).isEmpty());
    request.previous_response_id.clear();
    QVERIFY2(sak::ai::ResponsesWire::requestError(request).isEmpty(),
             qPrintable(sak::ai::ResponsesWire::requestError(request)));
}

void AiTurnHistoryTests::wireRefusesABrokenHistoryItem() {
    sak::ai::OpenAIResponseRequest request;
    request.input = QStringLiteral("next");
    OpenAIHistoryItem call;
    call.type = OpenAIHistoryItem::Type::FunctionCall;
    call.call_id = QStringLiteral("call_1");
    request.history = {call};  // no name
    QCOMPARE(sak::ai::ResponsesWire::requestError(request),
             QStringLiteral("History item 0 is a function call missing its call_id or name"));
    QVERIFY(sak::ai::ResponsesWire::buildPayload(request, kModel, false).isEmpty());
    OpenAIHistoryItem reasoning;
    reasoning.type = OpenAIHistoryItem::Type::Reasoning;
    request.history = {reasoning};
    QVERIFY(!sak::ai::ResponsesWire::requestError(request).isEmpty());
}

QTEST_GUILESS_MAIN(AiTurnHistoryTests)
#include "test_ai_turn_history.moc"
