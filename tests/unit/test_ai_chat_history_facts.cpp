// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_history_facts.cpp
/// @brief H6's history facts in each chat's manifest (AiSessionInfo::forked_from and
/// finished_turns), what the history list reads without opening a chat's log. Two additive keys:
/// a new chat writes both; a manifest without them (written before them, or rewritten by 0.9.4,
/// whose writer drops keys it does not know) reads with neither, and the backfill fills them from
/// the chat's item log, off the GUI thread, in bounded passes, never touching a chat a store has
/// open and never guessing for a log it cannot read. 0.9.4's own reader, frozen here from
/// v0.9.4:src/ai/ai_conversation_store.cpp, still reads a manifest that carries them. The 512-chat
/// run is timed (kAiSessionListLimit is 512).

#include "sak/ai/agent/ai_chat_history_facts.h"
#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/agent/ai_session_resume.h"
#include "sak/ai/ai_conversation_store.h"

#include "../support/ai_session_chat_rig.h"
#include "../support/junction_fixture.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QtTest/QtTest>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>

#include <windows.h>

using namespace sak::ai;
using sak::test::ChatRig;
using sak::test::fileBytes;
using sak::test::textAnswer;

namespace {

constexpr int kTimedChats = 512;
/// Generous: the run is quoted in the proof, and this only catches a run gone pathological.
constexpr qint64 kTimedChatsCeilingMs = 60'000;
constexpr int kBackfillWaitMs = 120'000;
/// The chats of a backfill destroyed in the middle of its pass, and how long the before-record
/// hook holds each: the pass would go on well past the destructor's bounded wait.
constexpr int kStoppedRunChats = 24;
constexpr unsigned long kSlowRecordMs = 150;
/// The chats the pass reaches before its backfill is destroyed.
constexpr int kReachedBeforeStop = 3;
/// The chats of a pass told to stop before it begins.
constexpr int kStoppedPassChats = 3;

const QString kManifest = QStringLiteral("manifest.json");
const QString kItems = QStringLiteral("items.jsonl");

// ---------------------------------------------------------------------------------------------
// 0.9.4's manifest reader and writer, frozen from v0.9.4 (71f7845a0)
// src/ai/ai_conversation_store.cpp: parseDate (lines 124-126), manifestPromptFieldValid (358-368),
// parseManifestBytes (370-414) and manifestJson (416-424), less the error text and the session
// path. Never updated: they are what a PC still on 0.9.4 runs.
// ---------------------------------------------------------------------------------------------

struct V094Manifest {
    QString id;
    QString title;
    QDateTime created_at;
    QDateTime updated_at;
    bool has_prompt{false};
    bool has_prompt_recorded{false};
};

QDateTime v094ParseDate(const QJsonObject& obj, const QString& key) {
    return QDateTime::fromString(obj.value(key).toString(), Qt::ISODateWithMs);
}

/// 0.9.4's manifestPromptFieldValid (lines 358-368): has_prompt absent or a boolean.
bool v094ManifestPromptFieldValid(const QJsonObject& object) {
    const QJsonValue prompt_value = object.value(QStringLiteral("has_prompt"));
    return prompt_value.isUndefined() || prompt_value.isBool();
}

std::optional<V094Manifest> v094ParseManifestBytes(const QString& directory_name,
                                                   const QByteArray& bytes) {
    QJsonParseError parse_error{};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const QJsonObject object = document.object();
    const QJsonValue id_value = object.value(QStringLiteral("id"));
    const QJsonValue title_value = object.value(QStringLiteral("title"));
    const QString id = id_value.toString();
    const QString title = title_value.toString().trimmed();
    if (!id_value.isString() || id != directory_name) {
        return std::nullopt;
    }
    if (!title_value.isString() || title.isEmpty()) {
        return std::nullopt;
    }
    const QDateTime created = v094ParseDate(object, QStringLiteral("created_at"));
    const QDateTime updated = v094ParseDate(object, QStringLiteral("updated_at"));
    if (!created.isValid() || !updated.isValid()) {
        return std::nullopt;
    }
    if (!v094ManifestPromptFieldValid(object)) {
        return std::nullopt;
    }
    const QJsonValue prompt_value = object.value(QStringLiteral("has_prompt"));
    return V094Manifest{.id = id,
                        .title = title,
                        .created_at = created,
                        .updated_at = updated,
                        .has_prompt = prompt_value.toBool(false),
                        .has_prompt_recorded = prompt_value.isBool()};
}

QByteArray v094ManifestJson(const V094Manifest& session) {
    QJsonObject root;
    root[QStringLiteral("id")] = session.id;
    root[QStringLiteral("title")] = session.title;
    root[QStringLiteral("created_at")] = session.created_at.toString(Qt::ISODateWithMs);
    root[QStringLiteral("updated_at")] = session.updated_at.toString(Qt::ISODateWithMs);
    root[QStringLiteral("has_prompt")] = session.has_prompt;
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

// ---------------------------------------------------------------------------------------------

QString manifestPath(const QString& root, const QString& id) {
    return QDir(QDir(root).filePath(id)).filePath(kManifest);
}

QJsonObject manifestObject(const QString& root, const QString& id) {
    return QJsonDocument::fromJson(fileBytes(manifestPath(root, id))).object();
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

/// Rewrites chat @p id's manifest as 0.9.4 does (it reads ours, then writes only its own keys).
bool rewriteAs094(const QString& root, const QString& id) {
    const auto read = v094ParseManifestBytes(id, fileBytes(manifestPath(root, id)));
    return read.has_value() && writeFile(manifestPath(root, id), v094ManifestJson(*read));
}

/// Sets one key of chat @p id's manifest to @p value as it stands (a hand-made manifest).
bool setManifestKey(const QString& root,
                    const QString& id,
                    const QString& key,
                    const QJsonValue& value) {
    QJsonObject object = manifestObject(root, id);
    object.insert(key, value);
    return writeFile(manifestPath(root, id), QJsonDocument(object).toJson());
}

/// Removes @p keys from chat @p id's manifest (one written by an older S.A.K.).
bool removeManifestKeys(const QString& root, const QString& id, const QStringList& keys) {
    QJsonObject object = manifestObject(root, id);
    for (const QString& key : keys) {
        object.remove(key);
    }
    return writeFile(manifestPath(root, id), QJsonDocument(object).toJson());
}

/// Chat @p id as a fresh store of @p root lists it.
std::optional<AiSessionInfo> listed(const QString& root, const QString& id) {
    const ConversationStore reader(root);
    for (const AiSessionInfo& info : reader.listSessions()) {
        if (info.id == id) {
            return info;
        }
    }
    return std::nullopt;
}

/// A chat of @p turns finished turns on @p root, counted as the product's bundle counts them,
/// closed again (its store and log are gone).
QString madeChat(const QString& root, int turns, const QString& title = QStringLiteral("Printer")) {
    ChatRig chat(root, title);
    if (!chat.started) {
        return {};
    }
    chat.open();
    chat.log->setTurnFinishedRecorder([store = chat.store](const QString& session_id) {
        QVERIFY(store->recordFinishedTurn(session_id));
    });
    for (int index = 0; index < turns; ++index) {
        chat.model.script(textAnswer(QStringLiteral("resp_%1").arg(index + 1),
                                     QStringLiteral("answer %1").arg(index + 1)));
        if (!chat.turn(QStringLiteral("message %1").arg(index + 1))) {
            return {};
        }
    }
    return chat.sessionId();
}

/// A chat of @p turns finished turns written before the history facts existed.
QString madeOldChat(const QString& root, int turns) {
    const QString id = madeChat(root, turns);
    return !id.isEmpty() && rewriteAs094(root, id) ? id : QString();
}

/// How many chats of @p root have their history facts, as a fresh store lists them.
int chatsWithFacts(const QString& root) {
    const QVector<AiSessionInfo> chats = ConversationStore(root).listSessions();
    return static_cast<int>(std::ranges::count_if(chats, [](const AiSessionInfo& chat) {
        return chat.hasHistoryFacts();
    }));
}

}  // namespace

class TestAiChatHistoryFacts : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aNewChatWritesBothFacts();
    void aManifestWithoutTheFactsReadsWithNeither();
    void aFactOfTheWrongShapeIsNoFact();
    void anUnknownKeyIsIgnored();
    void theReaderOf094ReadsAManifestWithTheFacts();
    void aManifestRewrittenBy094IsFilledAgain();
    void aFinishedTurnCountsOnlyForTheOpenChatWithFacts();
    void anOpeningCountsTheTurnItsRestoreClosed();
    void factsAreNeverWrittenIntoAChatAStoreHasOpen();
    void aSnapshotHoldsItsChatOpenUntilItGoes();
    void everySpellingOfAnOpenChatIsTheOneChat();
    void anOldChatCountsItsTranscriptsUserPrompts_andStaysInThePicker();
    void aStaleBackfillNeverTakesBackANewerCount();
    void aKeyFromALaterVersionSurvivesEveryRewrite();
    void aStoreNeverTakesBackACountAnotherHolderWrote();
    void anOvercountIsCorrectedByTheLogWhenTheChatOpens();
    void theBackfillFillsOnceFromTheItemLog();
    void aLogThatCannotBeReadKeepsNoFacts();
    void theBackfillLeavesTheOpenChatAlone();
    void aPassStopsAtItsBudgetAndTheNextGoesOn();
    void aPassReadsAtLeastOneChatWhateverItsBudget();
    void theBackfillRunsOffTheGuiThreadUntilDone();
    void aChatDeletedSinceTheListingIsSkippedNotFailed();
    void aStoppedPassReadsNoChat();
    void aBackfillDestroyedMidPass_stopsAndRecordsNothingAfter();
    void fiveHundredTwelveChatsAreFilledInTime();
};

void TestAiChatHistoryFacts::aNewChatWritesBothFacts() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ConversationStore store(root.path());
    QVERIFY(store.startSession(QStringLiteral("New chat")));
    const QJsonObject manifest = manifestObject(root.path(), store.currentSessionId());
    QCOMPARE(manifest.value(QStringLiteral("forked_from")), QJsonValue(QString()));
    QCOMPARE(manifest.value(QStringLiteral("finished_turns")), QJsonValue(0));
    const auto info = listed(root.path(), store.currentSessionId());
    QVERIFY(info.has_value());
    QVERIFY(info->hasHistoryFacts());
    QCOMPARE(*info->forked_from, QString());
    QCOMPARE(*info->finished_turns, 0);
}

void TestAiChatHistoryFacts::aManifestWithoutTheFactsReadsWithNeither() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = madeOldChat(root.path(), 1);
    QVERIFY(!id.isEmpty());
    QVERIFY(!manifestObject(root.path(), id).contains(QStringLiteral("finished_turns")));
    const auto info = listed(root.path(), id);
    QVERIFY(info.has_value());
    QVERIFY(!info->forked_from.has_value());
    QVERIFY(!info->finished_turns.has_value());
    QVERIFY(!info->hasHistoryFacts());
    // The rest reads as before.
    QCOMPARE(info->title, QStringLiteral("Printer"));
    // Opened, it is the same chat: no fact is made up on open.
    ConversationStore store(root.path());
    QVERIFY(store.openSession(id));
    QVERIFY(!store.currentSessionInfo().hasHistoryFacts());
}

void TestAiChatHistoryFacts::aFactOfTheWrongShapeIsNoFact() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ConversationStore store(root.path());
    QVERIFY(store.startSession(QStringLiteral("Shapes")));
    const QString id = store.currentSessionId();
    store.clearCurrentSession();
    const QList<QPair<QJsonValue, QJsonValue>> shapes{
        {QJsonValue(5), QJsonValue(-1)},
        {QJsonValue(true), QJsonValue(1.5)},
        {QJsonValue(QJsonObject()), QJsonValue(QStringLiteral("3"))},
        {QJsonValue(QJsonValue::Null), QJsonValue(4'294'967'296.0)},
    };
    for (const auto& [forked_from, finished_turns] : shapes) {
        QVERIFY(setManifestKey(root.path(), id, QStringLiteral("forked_from"), forked_from));
        QVERIFY(setManifestKey(root.path(), id, QStringLiteral("finished_turns"), finished_turns));
        const auto info = listed(root.path(), id);
        // The chat still lists: a fact that cannot be read is only absent.
        QVERIFY(info.has_value());
        QVERIFY2(!info->forked_from.has_value(),
                 qPrintable(QJsonDocument(manifestObject(root.path(), id)).toJson()));
        QVERIFY2(!info->finished_turns.has_value(),
                 qPrintable(QJsonDocument(manifestObject(root.path(), id)).toJson()));
    }
    QVERIFY(setManifestKey(root.path(), id, QStringLiteral("finished_turns"), QJsonValue(7.0)));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(7));
}

void TestAiChatHistoryFacts::anUnknownKeyIsIgnored() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ConversationStore store(root.path());
    QVERIFY(store.startSession(QStringLiteral("Later")));
    const QString id = store.currentSessionId();
    store.clearCurrentSession();
    QVERIFY(setManifestKey(root.path(), id, QStringLiteral("a_key_from_later"), QJsonValue(42)));
    const auto info = listed(root.path(), id);
    QVERIFY(info.has_value());
    QCOMPARE(info->title, QStringLiteral("Later"));
    QCOMPARE(info->finished_turns, std::optional<int>(0));
    QVERIFY(store.openSession(id));
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("Later"));
}

void TestAiChatHistoryFacts::theReaderOf094ReadsAManifestWithTheFacts() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = madeChat(root.path(), 2);
    QVERIFY(!id.isEmpty());
    // A fork too, so the manifest carries a forked_from that is not empty.
    ConversationStore store(root.path());
    QVERIFY(store.openSession(id));
    const auto forked = aiForkSession(store, id, std::nullopt);
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    for (const QString& chat_id : {id, forked->session_id}) {
        const QByteArray bytes = fileBytes(manifestPath(root.path(), chat_id));
        QVERIFY(bytes.contains("\"finished_turns\""));
        const auto old_read = v094ParseManifestBytes(chat_id, bytes);
        QVERIFY2(old_read.has_value(), bytes.constData());
        const auto ours = listed(root.path(), chat_id);
        QVERIFY(ours.has_value());
        QCOMPARE(old_read->id, ours->id);
        QCOMPARE(old_read->title, ours->title);
        QCOMPARE(old_read->created_at, ours->created_at);
        QCOMPARE(old_read->updated_at, ours->updated_at);
        QCOMPARE(old_read->has_prompt, ours->has_prompt);
        QVERIFY(old_read->has_prompt_recorded);
    }
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(2));
    QCOMPARE(listed(root.path(), forked->session_id)->forked_from, std::optional<QString>(id));
    QCOMPARE(listed(root.path(), forked->session_id)->finished_turns, std::optional<int>(2));
}

void TestAiChatHistoryFacts::aManifestRewrittenBy094IsFilledAgain() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = madeChat(root.path(), 2);
    QVERIFY(!id.isEmpty());
    ConversationStore store(root.path());
    QVERIFY(store.openSession(id));
    const auto forked = aiForkSession(store, id, std::nullopt);
    QVERIFY2(forked.has_value(), qPrintable(forked ? QString() : forked.error()));
    store.clearCurrentSession();
    const AiSessionInfo before = *listed(root.path(), forked->session_id);
    QVERIFY(before.hasHistoryFacts());
    QVERIFY(rewriteAs094(root.path(), forked->session_id));
    QVERIFY(!listed(root.path(), forked->session_id)->hasHistoryFacts());

    const AiHistoryFactsPass pass = aiBackfillChatHistoryFacts(root.path(), {});
    QVERIFY2(pass.failed.isEmpty(), qPrintable(pass.failed.join(u',')));
    const AiSessionInfo after = *listed(root.path(), forked->session_id);
    QCOMPARE(after.forked_from, std::optional<QString>(id));
    QCOMPARE(after.finished_turns, std::optional<int>(2));
    QCOMPARE(after.title, before.title);
    QCOMPARE(after.created_at, before.created_at);
    QCOMPARE(after.updated_at, before.updated_at);
    QCOMPARE(after.has_prompt, before.has_prompt);
}

void TestAiChatHistoryFacts::aFinishedTurnCountsOnlyForTheOpenChatWithFacts() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString old_id = madeOldChat(root.path(), 1);
    QVERIFY(!old_id.isEmpty());
    ConversationStore store(root.path());
    QVERIFY(store.startSession(QStringLiteral("Counting")));
    const QString id = store.currentSessionId();

    QVERIFY(store.recordFinishedTurn(id));
    QVERIFY(store.recordFinishedTurn(id));
    QCOMPARE(manifestObject(root.path(), id).value(QStringLiteral("finished_turns")),
             QJsonValue(2));
    QCOMPARE(store.currentSessionInfo().finished_turns, std::optional<int>(2));
    // Another chat's turn is not this chat's, nor written into the other's manifest.
    const QByteArray old_manifest = fileBytes(manifestPath(root.path(), old_id));
    QVERIFY(store.recordFinishedTurn(old_id));
    QCOMPARE(manifestObject(root.path(), id).value(QStringLiteral("finished_turns")),
             QJsonValue(2));
    QCOMPARE(fileBytes(manifestPath(root.path(), old_id)), old_manifest);
    // An open chat without facts is not counted from nothing.
    QVERIFY(store.openSession(old_id));
    QVERIFY(store.recordFinishedTurn(old_id));
    QCOMPARE(fileBytes(manifestPath(root.path(), old_id)), old_manifest);
    // Its facts recorded as it opens (the bundle's recordHistoryFactsOnOpen), it counts on.
    QVERIFY(store.recordOpenChatFacts(old_id,
                                      AiChatHistoryFacts{.forked_from = {}, .finished_turns = 1}));
    QVERIFY(store.recordFinishedTurn(old_id));
    QCOMPARE(listed(root.path(), old_id)->finished_turns, std::optional<int>(2));
    // The same facts again: nothing is written.
    const QByteArray counted = fileBytes(manifestPath(root.path(), old_id));
    QVERIFY(store.recordOpenChatFacts(old_id,
                                      AiChatHistoryFacts{.forked_from = {}, .finished_turns = 2}));
    QCOMPARE(fileBytes(manifestPath(root.path(), old_id)), counted);
    // Another chat's facts are not this chat's.
    QVERIFY(
        store.recordOpenChatFacts(id, AiChatHistoryFacts{.forked_from = {}, .finished_turns = 7}));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(2));
}

void TestAiChatHistoryFacts::anOpeningCountsTheTurnItsRestoreClosed() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString id;
    {
        ChatRig chat(root.path(), QStringLiteral("Printer"));
        QVERIFY2(chat.started, qPrintable(chat.start_error));
        chat.open();
        chat.log->setTurnFinishedRecorder([store = chat.store](const QString& session_id) {
            QVERIFY(store->recordFinishedTurn(session_id));
        });
        chat.model.script(textAnswer(QStringLiteral("resp_1"), QStringLiteral("One.")));
        QVERIFY(chat.turn(QStringLiteral("first")));
        auto held = textAnswer(QStringLiteral("resp_2"), QStringLiteral("never"));
        held.held = true;
        chat.model.script(held);
        QVERIFY(chat.session->sendMessage({.local_id = QStringLiteral("l2"),
                                           .text = QStringLiteral("long job"),
                                           .pre_round = {},
                                           .display_text = {},
                                           .attachment_ids = {}}));
        QTRY_VERIFY(chat.model.running);
        id = chat.sessionId();
        chat.log->detach();  // S.A.K. closes here
    }
    // Closed mid-turn: the log, and so the manifest, have one finished turn.
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(1));
    const ConversationStore reader(root.path());
    QCOMPARE(aiChatHistoryFacts(reader, id)->finished_turns, 1);

    // Opening it closes the running turn and logs the closing: two finished turns from then on.
    ConversationStore store(root.path());
    QVERIFY(store.openSession(id));
    auto opening = aiPrepareChatOpening(store, id);
    QVERIFY2(opening.has_value(), qPrintable(opening ? QString() : opening.error()));
    QVERIFY(opening->history_facts.has_value());
    QCOMPARE(opening->history_facts->finished_turns, 2);
    QCOMPARE(opening->history_facts->forked_from, QString());
    QString error;
    QVERIFY2(store.appendItemRecords(opening->log_records, &error), qPrintable(error));
    QCOMPARE(aiChatHistoryFacts(reader, id)->finished_turns, 2);
    QVERIFY(store.recordOpenChatFacts(id, *opening->history_facts));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(2));
}

void TestAiChatHistoryFacts::factsAreNeverWrittenIntoAChatAStoreHasOpen() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = madeOldChat(root.path(), 1);
    QVERIFY(!id.isEmpty());
    const AiSessionInfo info = *listed(root.path(), id);
    const ConversationStore writer(root.path());
    {
        ConversationStore holder(root.path());
        QVERIFY(holder.openSession(id));
        QVERIFY(ConversationStore::sessionOpenInAnyStore(info.path));
        const QByteArray before = fileBytes(manifestPath(root.path(), id));
        QString error;
        QVERIFY(!writer.recordHistoryFacts(info, {.forked_from = {}, .finished_turns = 9}, &error));
        QVERIFY2(error.contains(QStringLiteral("open")), qPrintable(error));
        QCOMPARE(fileBytes(manifestPath(root.path(), id)), before);
        // Closed again in that store: still recorded open nowhere else.
        holder.clearCurrentSession();
        QVERIFY(!ConversationStore::sessionOpenInAnyStore(info.path));
        QVERIFY(holder.openSession(id));
    }
    // The holder is gone, so the chat is open nowhere.
    QVERIFY(!ConversationStore::sessionOpenInAnyStore(info.path));
    QString error;
    QVERIFY2(writer.recordHistoryFacts(info, {.forked_from = {}, .finished_turns = 1}, &error),
             qPrintable(error));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(1));
}

void TestAiChatHistoryFacts::aSnapshotHoldsItsChatOpenUntilItGoes() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = madeOldChat(root.path(), 1);
    QVERIFY(!id.isEmpty());
    const QString path = listed(root.path(), id)->path;
    ConversationStore store(root.path());
    QVERIFY(store.openSession(id));
    // A snapshot that comes and goes leaves the store's own hold.
    store.sessionSnapshot().reset();
    QVERIFY(ConversationStore::sessionOpenInAnyStore(path));
    // A snapshot (an item log's) still writes into the chat after its store moved on.
    std::shared_ptr<const ConversationStore> snapshot = store.sessionSnapshot();
    QVERIFY(store.startSession(QStringLiteral("Next")));
    QVERIFY(ConversationStore::sessionOpenInAnyStore(path));
    const AiHistoryFactsPass held = aiBackfillChatHistoryFacts(root.path(), {});
    QVERIFY(held.failed.isEmpty());
    QVERIFY(!listed(root.path(), id)->hasHistoryFacts());
    snapshot.reset();
    QVERIFY(!ConversationStore::sessionOpenInAnyStore(path));
    const AiHistoryFactsPass free = aiBackfillChatHistoryFacts(root.path(), {});
    QCOMPARE(free.recorded, 1);
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(1));
}

// The open-chat registry keys a chat by the folder Windows really opens, case-folded: a chat held
// under one spelling of the store's folder is open under every other one (another case, a "..",
// a junction to the folder, its 8.3 name where the volume keeps one), and let go of under all.
void TestAiChatHistoryFacts::everySpellingOfAnOpenChatIsTheOneChat() {
    QTemporaryDir root;
    QTemporaryDir elsewhere;
    QVERIFY(root.isValid() && elsewhere.isValid());
    const QString id = madeOldChat(root.path(), 1);
    QVERIFY(!id.isEmpty());
    const QString alias = QDir(elsewhere.path()).filePath(QStringLiteral("alias"));
    QVERIFY(sak::test::createJunction(alias, root.path()));
    const QString real = QDir(root.path()).filePath(id);
    QStringList spellings{
        real.toUpper(),
        QDir(root.path()).filePath(QStringLiteral("sub/../") + id),
        QDir::toNativeSeparators(real),
        QDir(alias).filePath(id),
    };
    std::wstring short_name(MAX_PATH, L'\0');
    const DWORD length =
        GetShortPathNameW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(real).utf16()),
                          short_name.data(),
                          static_cast<DWORD>(short_name.size()));
    if (length > 0 && length < short_name.size()) {
        short_name.resize(length);
        spellings.append(QString::fromStdWString(short_name));  // only where 8.3 names exist
    }

    {
        // Held under an upper-case spelling of the store's folder.
        ConversationStore holder(root.path().toUpper());
        QVERIFY(holder.openSession(id));
        QVERIFY(ConversationStore::sessionOpenInAnyStore(real));
        for (const QString& spelling : spellings) {
            QVERIFY2(ConversationStore::sessionOpenInAnyStore(spelling), qPrintable(spelling));
        }
        // A snapshot holds it after its store lets go, seen under the junction's spelling too.
        auto snapshot = holder.sessionSnapshot();
        holder.clearCurrentSession();
        QVERIFY(ConversationStore::sessionOpenInAnyStore(QDir(alias).filePath(id)));
        snapshot.reset();
    }
    QVERIFY(!ConversationStore::sessionOpenInAnyStore(real));
    for (const QString& spelling : spellings) {
        QVERIFY2(!ConversationStore::sessionOpenInAnyStore(spelling), qPrintable(spelling));
    }
    QVERIFY(QDir().rmdir(alias));  // the junction itself, never what it leads to
}

// Ruling 2 and review finding 1: an old chat with only a transcript counts its user prompts (one
// function decides it, for the backfill and for opening alike), and a manifest from before
// has_prompt keeps no has_prompt after the backfill, so the session picker still answers it from
// the transcript and lists the chat (it once wrote "has_prompt": false and hid it for good).
void TestAiChatHistoryFacts::anOldChatCountsItsTranscriptsUserPrompts_andStaysInThePicker() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString id;
    {
        ConversationStore store(root.path());
        QVERIFY(store.startSession(QStringLiteral("Old chat")));
        id = store.currentSessionId();
        for (int index = 1; index <= 3; ++index) {
            QVERIFY(store.appendTranscript(
                QStringLiteral("You"), QStringLiteral("question %1").arg(index), {}));
            QVERIFY(store.appendTranscript(
                QStringLiteral("Assistant"), QStringLiteral("answer %1").arg(index), {}));
        }
    }
    QVERIFY(!QFile::exists(QDir(QDir(root.path()).filePath(id)).filePath(kItems)));
    // Its manifest as S.A.K. wrote it before has_prompt and the history facts.
    QVERIFY(removeManifestKeys(root.path(),
                               id,
                               {QStringLiteral("has_prompt"),
                                QStringLiteral("forked_from"),
                                QStringLiteral("finished_turns")}));

    const AiHistoryFactsPass pass = aiBackfillChatHistoryFacts(root.path(), {});
    QVERIFY2(pass.failed.isEmpty(), qPrintable(pass.failed.join(u',')));
    QCOMPARE(pass.recorded, 1);
    const QJsonObject filled = manifestObject(root.path(), id);
    QCOMPARE(filled.value(QStringLiteral("finished_turns")), QJsonValue(3));
    QCOMPARE(filled.value(QStringLiteral("forked_from")), QJsonValue(QString()));
    QVERIFY2(!filled.contains(QStringLiteral("has_prompt")),
             qPrintable(QJsonDocument(filled).toJson()));

    // The picker answers has_prompt from the transcript, lists the chat, and records the flag
    // without dropping the facts (review finding 4).
    const ConversationStore picker(root.path());
    const QVector<AiSessionInfo> prompted = picker.listPromptedSessions();
    QVERIFY(
        std::ranges::any_of(prompted, [&id](const AiSessionInfo& info) { return info.id == id; }));
    const QJsonObject flagged = manifestObject(root.path(), id);
    QCOMPARE(flagged.value(QStringLiteral("has_prompt")), QJsonValue(true));
    QCOMPARE(flagged.value(QStringLiteral("finished_turns")), QJsonValue(3));

    // Opening it keeps 3: the opening's facts come from the same function.
    ConversationStore store(root.path());
    QVERIFY(store.openSession(id));
    const auto opening = aiPrepareChatOpening(store, id);
    QVERIFY2(opening.has_value(), qPrintable(opening ? QString() : opening.error()));
    QVERIFY(opening->history_facts.has_value());
    QCOMPARE(opening->history_facts->finished_turns, 3);
    QVERIFY(store.recordOpenChatFacts(id, *opening->history_facts));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(3));
}

// Review finding 2: the backfill reads a chat's log outside the manifest lock. A chat opened,
// counted and closed meanwhile has facts by the time the backfill writes, and those stay.
void TestAiChatHistoryFacts::aStaleBackfillNeverTakesBackANewerCount() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = madeOldChat(root.path(), 1);
    QVERIFY(!id.isEmpty());
    const AiSessionInfo as_listed = *listed(root.path(), id);  // what the backfill listed
    QVERIFY(!as_listed.hasHistoryFacts());
    const auto as_read = aiChatHistoryFacts(ConversationStore(root.path()), id);  // and read
    QVERIFY(as_read.has_value());
    QCOMPARE(as_read->finished_turns, 1);
    {
        ConversationStore store(root.path());
        QVERIFY(store.openSession(id));
        QVERIFY(store.recordOpenChatFacts(id, {.forked_from = {}, .finished_turns = 1}));
        QVERIFY(store.recordFinishedTurn(id));
    }
    const QByteArray newer = fileBytes(manifestPath(root.path(), id));
    const ConversationStore writer(root.path());
    QString error;
    QVERIFY2(writer.recordHistoryFacts(as_listed, *as_read, &error), qPrintable(error));
    QCOMPARE(fileBytes(manifestPath(root.path(), id)), newer);
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(2));
}

// The coordinator's condition: every rewrite of a manifest keeps a key this S.A.K. does not know
// (a later version's), value unchanged: a rename, a finished turn, the facts backfill and the
// has_prompt backfill. 0.9.4 dropping OUR keys stays as documented.
void TestAiChatHistoryFacts::aKeyFromALaterVersionSurvivesEveryRewrite() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString later = QStringLiteral("a_key_from_later");
    const QJsonValue value(QJsonObject{{QStringLiteral("kept"), true}, {QStringLiteral("n"), 7}});
    const auto kept = [&](const QString& id, const char* step) {
        const QJsonObject manifest = manifestObject(root.path(), id);
        if (manifest.value(later) != value) {
            qWarning("%s: %s", step, QJsonDocument(manifest).toJson().constData());
            return false;
        }
        return true;
    };
    ConversationStore store(root.path());
    QVERIFY(store.startSession(QStringLiteral("Keys")));
    const QString id = store.currentSessionId();
    QVERIFY(setManifestKey(root.path(), id, later, value));

    QVERIFY(store.renameCurrentSession(QStringLiteral("Renamed")));
    QVERIFY(kept(id, "after a rename"));
    QCOMPARE(manifestObject(root.path(), id).value(QStringLiteral("title")),
             QJsonValue(QStringLiteral("Renamed")));
    QVERIFY(store.recordFinishedTurn(id));
    QVERIFY(kept(id, "after a finished turn"));
    QVERIFY(store.appendTranscript(QStringLiteral("You"), QStringLiteral("hello"), {}));
    QVERIFY(kept(id, "after a transcript line"));
    store.clearCurrentSession();

    QVERIFY(removeManifestKeys(root.path(),
                               id,
                               {QStringLiteral("has_prompt"),
                                QStringLiteral("forked_from"),
                                QStringLiteral("finished_turns")}));
    QVERIFY(aiBackfillChatHistoryFacts(root.path(), {}).failed.isEmpty());
    QVERIFY(kept(id, "after the facts backfill"));
    QVERIFY(manifestObject(root.path(), id).contains(QStringLiteral("finished_turns")));
    QVERIFY(!ConversationStore(root.path()).listPromptedSessions().isEmpty());
    QVERIFY(kept(id, "after the has_prompt backfill"));
    QCOMPARE(manifestObject(root.path(), id).value(QStringLiteral("has_prompt")), QJsonValue(true));
    QVERIFY(manifestObject(root.path(), id).contains(QStringLiteral("finished_turns")));
}

// Review finding 5: the legacy panel's store and the chat's can have one chat open; a write from
// the one that did not count a turn never takes the count back.
void TestAiChatHistoryFacts::aStoreNeverTakesBackACountAnotherHolderWrote() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    ConversationStore chat(root.path());
    QVERIFY(chat.startSession(QStringLiteral("Shared")));
    const QString id = chat.currentSessionId();
    ConversationStore legacy(root.path());
    QVERIFY(legacy.openSession(id));
    QCOMPARE(legacy.currentSessionInfo().finished_turns, std::optional<int>(0));
    QVERIFY(chat.recordFinishedTurn(id));
    QVERIFY(chat.recordFinishedTurn(id));
    QVERIFY(legacy.renameCurrentSession(QStringLiteral("Renamed by the other")));
    const auto after = listed(root.path(), id);
    QCOMPARE(after->title, QStringLiteral("Renamed by the other"));
    QCOMPARE(after->finished_turns, std::optional<int>(2));
    QVERIFY(chat.recordFinishedTurn(id));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(3));
}

// Review B: keeping the larger count is for one store's ordinary write against another holder's
// count, never for the log: as a chat opens, its log's count is written exactly, an overcount on
// disk corrected down (and logged), and an ordinary write after it keeps the corrected count.
void TestAiChatHistoryFacts::anOvercountIsCorrectedByTheLogWhenTheChatOpens() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = madeChat(root.path(), 1);
    QVERIFY(!id.isEmpty());
    QVERIFY(setManifestKey(root.path(), id, QStringLiteral("finished_turns"), QJsonValue(9)));
    ConversationStore store(root.path());
    QVERIFY(store.openSession(id));
    QCOMPARE(store.currentSessionInfo().finished_turns, std::optional<int>(9));
    const auto opening = aiPrepareChatOpening(store, id);
    QVERIFY2(opening.has_value(), qPrintable(opening ? QString() : opening.error()));
    QVERIFY(opening->history_facts.has_value());
    QCOMPARE(opening->history_facts->finished_turns, 1);
    QVERIFY(store.recordOpenChatFacts(id, *opening->history_facts));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(1));
    QCOMPARE(store.currentSessionInfo().finished_turns, std::optional<int>(1));
    QVERIFY(store.renameCurrentSession(QStringLiteral("Renamed")));
    QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(1));
}

void TestAiChatHistoryFacts::theBackfillFillsOnceFromTheItemLog() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString none = madeOldChat(root.path(), 0);
    const QString one = madeOldChat(root.path(), 1);
    const QString three = madeOldChat(root.path(), 3);
    const QString current = madeChat(root.path(), 2);  // written with its facts
    QVERIFY(!none.isEmpty() && !one.isEmpty() && !three.isEmpty() && !current.isEmpty());
    const QByteArray current_manifest = fileBytes(manifestPath(root.path(), current));

    const AiHistoryFactsPass first = aiBackfillChatHistoryFacts(root.path(), {});
    QCOMPARE(first.scanned, 3);
    QCOMPARE(first.recorded, 3);
    QVERIFY(first.failed.isEmpty());
    QCOMPARE(first.remaining, 0);
    QCOMPARE(listed(root.path(), none)->finished_turns, std::optional<int>(0));
    QCOMPARE(listed(root.path(), one)->finished_turns, std::optional<int>(1));
    QCOMPARE(listed(root.path(), three)->finished_turns, std::optional<int>(3));
    QCOMPARE(listed(root.path(), three)->forked_from, std::optional<QString>(QString()));
    // A chat that had its facts is not rewritten.
    QCOMPARE(fileBytes(manifestPath(root.path(), current)), current_manifest);
    // Each is what its log says (aiFinishedTurns).
    const ConversationStore reader(root.path());
    for (const QString& chat_id : {none, one, three}) {
        const auto turns = aiFinishedTurns(reader, chat_id);
        QVERIFY(turns.has_value());
        QCOMPARE(listed(root.path(), chat_id)->finished_turns,
                 std::optional<int>(static_cast<int>(turns->size())));
    }

    const AiHistoryFactsPass second = aiBackfillChatHistoryFacts(root.path(), {});
    QCOMPARE(second.scanned, 0);
    QCOMPARE(second.recorded, 0);
    QCOMPARE(second.remaining, 0);
}

void TestAiChatHistoryFacts::aLogThatCannotBeReadKeepsNoFacts() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString broken = madeOldChat(root.path(), 1);
    const QString fine = madeOldChat(root.path(), 1);
    QVERIFY(!broken.isEmpty() && !fine.isEmpty());
    const QString log_path = QDir(QDir(root.path()).filePath(broken)).filePath(kItems);
    QVERIFY(writeFile(log_path, fileBytes(log_path) + QByteArray("{ not json\n")));
    const QByteArray broken_manifest = fileBytes(manifestPath(root.path(), broken));

    const AiHistoryFactsPass pass = aiBackfillChatHistoryFacts(root.path(), {});
    QCOMPARE(pass.failed, QStringList{broken});
    QCOMPARE(pass.recorded, 1);
    QCOMPARE(fileBytes(manifestPath(root.path(), broken)), broken_manifest);
    QVERIFY(!listed(root.path(), broken)->hasHistoryFacts());
    QCOMPARE(listed(root.path(), fine)->finished_turns, std::optional<int>(1));
    // Skipped once failed, so a run does not read it again and again.
    const AiHistoryFactsPass again = aiBackfillChatHistoryFacts(root.path(), {}, {broken});
    QCOMPARE(again.scanned, 0);
    QVERIFY(again.failed.isEmpty());
}

void TestAiChatHistoryFacts::theBackfillLeavesTheOpenChatAlone() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString open_id = madeOldChat(root.path(), 2);
    const QString closed_id = madeOldChat(root.path(), 1);
    QVERIFY(!open_id.isEmpty() && !closed_id.isEmpty());
    ConversationStore store(root.path());
    QVERIFY(store.openSession(open_id));
    const QByteArray open_manifest = fileBytes(manifestPath(root.path(), open_id));

    const AiHistoryFactsPass pass = aiBackfillChatHistoryFacts(root.path(), {});
    QCOMPARE(pass.scanned, 1);
    QCOMPARE(pass.recorded, 1);
    QVERIFY(pass.failed.isEmpty());
    QCOMPARE(pass.remaining, 0);
    QCOMPARE(fileBytes(manifestPath(root.path(), open_id)), open_manifest);
    QCOMPARE(listed(root.path(), closed_id)->finished_turns, std::optional<int>(1));
}

void TestAiChatHistoryFacts::aPassStopsAtItsBudgetAndTheNextGoesOn() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QStringList ids;
    for (int index = 0; index < 5; ++index) {
        ids.append(madeOldChat(root.path(), 1));
        QVERIFY(!ids.last().isEmpty());
    }
    const AiHistoryFactsBudget two{.max_chats = 2, .max_ms = 60'000};
    const QList<int> expected_remaining{3, 1, 0};
    for (const int remaining : expected_remaining) {
        const AiHistoryFactsPass pass = aiBackfillChatHistoryFacts(root.path(), two);
        QCOMPARE(pass.remaining, remaining);
        QCOMPARE(pass.recorded, remaining == 0 ? 1 : 2);
    }
    for (const QString& id : ids) {
        QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(1));
    }
}

void TestAiChatHistoryFacts::aPassReadsAtLeastOneChatWhateverItsBudget() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QVERIFY(!madeOldChat(root.path(), 1).isEmpty());
    QVERIFY(!madeOldChat(root.path(), 1).isEmpty());
    const AiHistoryFactsPass pass = aiBackfillChatHistoryFacts(root.path(),
                                                               {.max_chats = 0, .max_ms = 0});
    QCOMPARE(pass.scanned, 1);
    QCOMPARE(pass.recorded, 1);
    QCOMPARE(pass.remaining, 1);
}

void TestAiChatHistoryFacts::theBackfillRunsOffTheGuiThreadUntilDone() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QStringList ids;
    for (int index = 0; index < 5; ++index) {
        ids.append(madeOldChat(root.path(), 1));
        QVERIFY(!ids.last().isEmpty());
    }
    AiChatHistoryFactsBackfill backfill(root.path(), {.max_chats = 2, .max_ms = 60'000});
    QSignalSpy finished(&backfill, &AiChatHistoryFactsBackfill::finished);
    backfill.start();
    QVERIFY(backfill.running());
    backfill.start();  // nothing: one runs
    QVERIFY(finished.wait(kBackfillWaitMs));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.at(0).at(0).toInt(), 5);  // recorded
    QCOMPARE(finished.at(0).at(1).toInt(), 0);  // failed
    QCOMPARE(finished.at(0).at(2).toInt(), 3);  // passes
    QVERIFY(!backfill.running());
    for (const QString& id : ids) {
        QCOMPARE(listed(root.path(), id)->finished_turns, std::optional<int>(1));
    }
}

// A chat listed at the start of a run and deleted before its slice is skipped (logged at debug):
// never failed, never written, and the other chats are filled.
void TestAiChatHistoryFacts::aChatDeletedSinceTheListingIsSkippedNotFailed() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QStringList ids;
    for (int index = 0; index < 3; ++index) {
        ids.append(madeOldChat(root.path(), 1));
        QVERIFY(!ids.last().isEmpty());
    }
    const QVector<AiSessionInfo> listed_once = aiChatsLackingHistoryFacts(root.path());
    QCOMPARE(listed_once.size(), qsizetype{3});
    QVERIFY(QDir(QDir(root.path()).filePath(ids.at(1))).removeRecursively());

    const AiHistoryFactsPass pass =
        aiBackfillChatHistoryFactsOf(root.path(), listed_once, AiHistoryFactsBudget());
    QVERIFY2(pass.failed.isEmpty(), qPrintable(pass.failed.join(u',')));
    QCOMPARE(pass.recorded, 2);
    QCOMPARE(pass.remaining, 0);
    QVERIFY(!QFileInfo::exists(QDir(root.path()).filePath(ids.at(1))));
    QCOMPARE(listed(root.path(), ids.at(0))->finished_turns, std::optional<int>(1));
    QCOMPARE(listed(root.path(), ids.at(2))->finished_turns, std::optional<int>(1));
}

// A pass told to stop before it begins reads no chat, not even the one every pass reads, and
// leaves every chat as it was listed.
void TestAiChatHistoryFacts::aStoppedPassReadsNoChat() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    for (int index = 0; index < kStoppedPassChats; ++index) {
        QVERIFY(!madeOldChat(root.path(), 1).isEmpty());
    }
    const QVector<AiSessionInfo> chats = aiChatsLackingHistoryFacts(root.path());
    QCOMPARE(chats.size(), qsizetype{kStoppedPassChats});
    std::stop_source stop;
    stop.request_stop();

    const AiHistoryFactsPass pass = aiBackfillChatHistoryFactsOf(
        root.path(), chats, AiHistoryFactsBudget(), {}, stop.get_token());
    QCOMPARE(pass.scanned, 0);
    QCOMPARE(pass.recorded, 0);
    QVERIFY(pass.failed.isEmpty());
    QCOMPARE(pass.remaining, kStoppedPassChats);
    QCOMPARE(pass.left.size(), qsizetype{kStoppedPassChats});
    QVERIFY(pass.stopped);
    QCOMPARE(chatsWithFacts(root.path()), 0);
}

// The backfill destroyed in the middle of its pass stops the pass: nothing is recorded after its
// destructor returns, so whoever owns the chats' folder can let it go, and the destructor's wait
// is bounded. Each record is held kSlowRecordMs, so an unstopped pass would outlast the wait.
void TestAiChatHistoryFacts::aBackfillDestroyedMidPass_stopsAndRecordsNothingAfter() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    for (int index = 0; index < kStoppedRunChats; ++index) {
        QVERIFY(!madeOldChat(root.path(), 1).isEmpty());
    }
    std::atomic<int> reached{0};
    aiSetBeforeHistoryFactsRecordHookForTesting([&reached](const QString& /*chat_id*/) {
        ++reached;
        QThread::msleep(kSlowRecordMs);
    });
    // However the case ends, the pass (which calls the hook on the pool) ends before the hook goes.
    const auto unhook = qScopeGuard([] {
        static_cast<void>(QThreadPool::globalInstance()->waitForDone(kBackfillWaitMs));
        aiSetBeforeHistoryFactsRecordHookForTesting({});
    });
    // One pass for every chat: only the stop can end it early.
    auto backfill = std::make_unique<AiChatHistoryFactsBackfill>(
        root.path(),
        AiHistoryFactsBudget{.max_chats = kStoppedRunChats, .max_ms = kBackfillWaitMs});
    backfill->start();
    QTRY_VERIFY_WITH_TIMEOUT(reached.load() >= kReachedBeforeStop, kBackfillWaitMs);

    QElapsedTimer clock;
    clock.start();
    backfill.reset();
    const qint64 stop_ms = clock.elapsed();
    const int recorded_at_stop = chatsWithFacts(root.path());
    QVERIFY(QThreadPool::globalInstance()->waitForDone(kBackfillWaitMs));
    // Nothing was recorded after the destructor returned ...
    QCOMPARE(chatsWithFacts(root.path()), recorded_at_stop);
    // ... the pass did not run to its end ...
    QVERIFY2(recorded_at_stop < kStoppedRunChats, qPrintable(QString::number(recorded_at_stop)));
    // ... and the destructor waited within its bound.
    QVERIFY2(stop_ms < kAiHistoryFactsStopWaitMs, qPrintable(QString::number(stop_ms)));
}

void TestAiChatHistoryFacts::fiveHundredTwelveChatsAreFilledInTime() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    // One real chat of two finished turns; its log and its 0.9.4 manifest copied under 512 ids
    // (startSession would prune past the retention count of 500).
    const QString model = madeOldChat(root.path(), 2);
    QVERIFY(!model.isEmpty());
    const QByteArray log = fileBytes(QDir(QDir(root.path()).filePath(model)).filePath(kItems));
    const auto manifest = v094ParseManifestBytes(model,
                                                 fileBytes(manifestPath(root.path(), model)));
    QVERIFY(manifest.has_value() && !log.isEmpty());
    QVERIFY(QDir(QDir(root.path()).filePath(model)).removeRecursively());
    for (int index = 0; index < kTimedChats; ++index) {
        const QString id =
            QStringLiteral("ai_20261201000000_%1").arg(index, 8, 16, QLatin1Char('0'));
        QVERIFY(QDir(root.path()).mkdir(id));
        V094Manifest copy = *manifest;
        copy.id = id;
        QVERIFY(writeFile(manifestPath(root.path(), id), v094ManifestJson(copy)));
        QVERIFY(writeFile(QDir(QDir(root.path()).filePath(id)).filePath(kItems), log));
    }
    QCOMPARE(ConversationStore(root.path()).listSessions().size(), qsizetype{kTimedChats});

    // The work is bounded by what is read, not by the clock: every manifest a listing reads goes
    // through the store's manifest-read hook, and the run's writes read none through it, so one
    // listing of 512 chats is exactly 512 reads. A run that listed again in every pass reads
    // 512 per pass.
    std::atomic<int> manifests_read{0};
    ConversationStore::setBeforeManifestFileReadHookForTesting(
        [&manifests_read](const QString&) { ++manifests_read; });
    const auto unhook =
        qScopeGuard([] { ConversationStore::setBeforeManifestFileReadHookForTesting({}); });
    AiChatHistoryFactsBackfill backfill(root.path());
    QSignalSpy finished(&backfill, &AiChatHistoryFactsBackfill::finished);
    QElapsedTimer clock;
    clock.start();
    backfill.start();
    QVERIFY(finished.wait(kBackfillWaitMs));
    const qint64 elapsed_ms = clock.elapsed();
    QCOMPARE(finished.at(0).at(0).toInt(), kTimedChats);
    QCOMPARE(finished.at(0).at(1).toInt(), 0);
    qInfo(
        "history facts backfill: %d chats in %lld ms over %d passes (default budget), %d "
        "manifests listed",
        kTimedChats,
        static_cast<long long>(elapsed_ms),
        finished.at(0).at(2).toInt(),
        manifests_read.load());
    QVERIFY2(finished.at(0).at(2).toInt() > 1, "the run should take more than one pass");
    QCOMPARE(manifests_read.load(), kTimedChats);  // one listing for the whole run
    // A backstop only: the bound that matters is the one listing above.
    QVERIFY2(elapsed_ms < kTimedChatsCeilingMs, qPrintable(QString::number(elapsed_ms)));
    ConversationStore::setBeforeManifestFileReadHookForTesting({});

    // Then a listing reads manifests only, and every one has its facts.
    QElapsedTimer list_clock;
    list_clock.start();
    const QVector<AiSessionInfo> chats = ConversationStore(root.path()).listSessions();
    qInfo("listing %lld chats with their facts: %lld ms",
          static_cast<long long>(chats.size()),
          static_cast<long long>(list_clock.elapsed()));
    QCOMPARE(chats.size(), qsizetype{kTimedChats});
    for (const AiSessionInfo& chat : chats) {
        QCOMPARE(chat.finished_turns, std::optional<int>(2));
        QCOMPARE(chat.forked_from, std::optional<QString>(QString()));
    }
}

QTEST_GUILESS_MAIN(TestAiChatHistoryFacts)
#include "test_ai_chat_history_facts.moc"
