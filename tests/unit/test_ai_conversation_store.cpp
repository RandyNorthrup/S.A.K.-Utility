// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_conversation_store.h"
#include "sak/no_follow_fs.h"

#include "../support/junction_fixture.h"
#include "../support/large_allocation_counter.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <initializer_list>
#include <thread>
#include <vector>

#include <windows.h>

class AiConversationStoreTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();
    void startSession_writesManifestAndListsSession();
    void openSession_refusesSessionDirectoryJunction();
    void listSessions_listsMostRecentlyActiveAboveTheListLimit();
    void childLoader_keepsNewestAndRefusesPastTheEnumerationCeiling();
    void listSessions_rejectsOversizedManifestWithoutPartialResults();
    void listSessions_holdsOffAManifestReplaceUntilTheReadEnds();
    void anotherStoresListing_holdsOffAManifestReplaceUntilTheReadEnds();
    void aListing_holdsTheManifestLockForOneFileAtATime();
    void openSession_rejectsManifestIdThatDiffersFromDirectory();
    void openSession_refusesManifestParentSwap();
    void openSession_refusesManifestGrowthDuringRead();
    void appendTranscript_loadsDisplayLines();
    void loadTranscriptLines_rejectsMalformedJsonWithoutPartialData();
    void loadTranscriptLines_setsAsideOneLineBufferNotOnePerLine();
    void latestAssistantResponseId_returnsLastAssistantMetadata();
    void latestAssistantResponseId_rejectsMalformedTranscript();
    void listPromptedSessions_filtersUnpromptedSessions();
    void listPromptedSessions_readsManifestsNotTranscripts();
    void listPromptedSessions_backfillsALegacyManifestOnce();
    void openSession_recordsPromptFlagForALegacyManifest();
    void pruneSessionsBeyondRetention_removesLeastRecentlyActive();
    void startSession_appliesTheRetentionDefault();
    void startSession_boundsTheRemovalsPerStart();
    void clearCurrentSession_preventsAccidentalWrites();
    void writeUsage_persistsUsageJson();
    void writeUsage_requiresActiveSession();
    void commandLogPath_createsLogsDirectoryAndReturnsPath();
    void commandLogPath_confinesTraversalTokens();
    void safeArtifactDirectoryName_rejectsDotSegments();
    void artifactPath_createsSubdirectoryAndReturnsPath();
    void artifactRoot_refusesArtifactsJunction();
    void artifactSubdir_refusesJunctionLeaf();
    void artifactSubdirPinsBlockRenameUntilSessionClears();
    void artifactSubdirPinBlocksAncestorRenamesUntilSessionClears();
    void artifactSubdir_refusesNamesWin32ReadsAsAnotherEntry();
    void listSessions_refusesARootThatIsAJunction();
    void sessionSnapshot_staysOnItsSessionWhenAnotherOpens();
    void writeArtifactFile_atomicallyPublishesNewLeaf();
    void writeArtifactFile_refusesLeafPlantedBeforePublish();
    void writeArtifactFile_keepsOthersOutOfTheStagedLeaf();
    void writeArtifactFile_refusesAJunctionPlantedAtTheName();
    void writeArtifactFile_refusesAnUnsafeFilename();
    void writeArtifactFile_doesNotRecreateAMissingSessionFolder();
    void writeArtifactFile_refusesARootSwappedForAJunction();
    void copyArtifactFile_copiesAndRefusesAnExistingName();
    void copyArtifactFile_refusesALinkedSource();
    void artifactWriters_requireActiveSession();
    void writeCommandLog_usesAtomicArtifactWriter();
    void renameSession_updatesTitleAndArtifactRoot();
    void renameSession_rollsBackTheArtifactMoveWhenTheManifestFails();
    void renameSession_refusesExistingArtifactDestination();
    void renameSession_doesNotCopyWhenExactMoveFails();
    void renameSession_heldArtifactReportsTheWindowsError();
    void startSession_doesNotPresentASessionThatFailedToPersist();
    void caseOnlyRename_preservesArtifacts();
    void memoryFile_appendsEntries();
    void memoryFile_initializesStructuredSections();
    void memoryFile_trimPreservesStructuredSections();
    void searchSessions_findsTranscriptAndCommandRawLogs();
    void appendCommand_redactsSecretsInPersistedRecord();
    void appendCommand_redactsSecretsInTheResultToo();
    void appendTranscript_redactsTextAndMetadataAtPersistenceBoundary();
    void transcriptAndCommandPersistenceHaveNoDerivedIndexFallback();
    void appendTranscript_rejectsProjectedFileCap();
    void artifactSubdir_confinesSubdirToTheArtifactRoot();
    void artifactPath_rejectsAFilenameThatNamesTheDirectory();
    void safeArtifactDirectoryName_rejectsReservedAndTrailingDotNames();
    void memoryFile_trimActuallyGetsUnderTheCapForNonAsciiMemory();
    void memoryFile_refusesUnboundedExternalContent();
    void searchRejectsMalformedRawLogWithoutPartialResults();
    void concurrentReadersAndWriterDoNotDeadlockOrCorrupt();
    void writes_neverGoThroughASessionFolderSwappedForAJunction();
    void startSession_refusesARootThatIsAJunction();
};

namespace {

constexpr int kSessionDirectoryCap = 512;
constexpr qint64 kManifestByteCap = 64 * 1024;
// The race test holds a manifest open in the listing's read; the replace gets this long to try.
constexpr int kManifestReadHoldLimitMs = 10'000;
constexpr int kManifestReadPollMs = 10;
constexpr int kReplaceAttemptWindowMs = 1500;

/// Lets a held manifest read go (@p release, when given) and joins each of @p threads still
/// running. A race case keeps it in a qScopeGuard: a failed check returns at once, and a joinable
/// std::thread's destructor ends the whole suite (std::terminate), hiding every later case.
void releaseAndJoin(std::atomic<bool>* release, std::initializer_list<std::thread*> threads) {
    if (release != nullptr) {
        *release = true;
    }
    for (std::thread* thread : threads) {
        if (thread->joinable()) {
            thread->join();
        }
    }
}

// What sak::no_follow says when it refuses a link (HeldDirectory::child, HeldDirectory::open).
const QString kLinkRefusal = QStringLiteral("is a link (a junction or symbolic link)");
const QString kCanaryName = QStringLiteral("keep.txt");
const QByteArray kCanaryBytes("the canary must survive");

int createJunction(const QString& junction, const QString& target) {
    const QString command =
        QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/cmd.exe"));
    return QProcess::execute(command,
                             {QStringLiteral("/d"),
                              QStringLiteral("/c"),
                              QStringLiteral("mklink"),
                              QStringLiteral("/J"),
                              QDir::toNativeSeparators(junction),
                              QDir::toNativeSeparators(target)});
}

QByteArray manifestBytes(const QString& id, const QString& title) {
    const QString timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    return QJsonDocument(QJsonObject{{QStringLiteral("id"), id},
                                     {QStringLiteral("title"), title},
                                     {QStringLiteral("created_at"), timestamp},
                                     {QStringLiteral("updated_at"), timestamp}})
        .toJson(QJsonDocument::Compact);
}

bool writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size() && file.flush();
}

// The writer half of the concurrency fixture discards all of its return values and nothing
// downstream could see a failed append -- the test never reads the transcript back -- so if
// every append had silently failed the readers would still find a consistent session and
// every assertion would still pass, leaving that half a green no-op. The results are
// deliberately not checked one-by-one: the searches run unlocked on the reader threads, so a
// manifest commit can lose a race and return false even when the record was persisted. The
// corpus it builds must still be real -- the transcript line is written before the manifest.
void verifyWriterHalfBuiltARealCorpus(const sak::ai::ConversationStore& store,
                                      const QString& session_id,
                                      int iterations,
                                      QString& error) {
    // Pin the WRITER half of the fixture too. Its 300 return values are discarded and nothing
    // downstream could see a failed append -- the test never reads the transcript back -- so if
    // every append had silently failed the readers would still find a consistent session and
    // every assertion here would still pass, leaving that half a green no-op. The results are
    // deliberately not checked one-by-one: the searches run unlocked on the reader threads, so a
    // manifest commit can lose a race and return false even when the record was persisted. The
    // corpus it builds must still be real -- the transcript line is written before the manifest
    // is reached.
    const auto written = store.loadTranscriptLines(session_id, &error);
    QCOMPARE(written.size(), iterations);
    QVERIFY2(written.constLast().endsWith(QStringLiteral("disk check %1").arg(iterations - 1)),
             qPrintable(written.constLast()));
}

// One reader thread's body. It checks not only that a snapshot is internally consistent but
// that the artifact-path RESULTS stay correct: every refusal arm in that nested read chain
// returns an empty string with an error set, so a store that refused EVERY concurrent
// request would score exactly like a healthy one when the results are discarded.
struct ContentionReaderContext {
    sak::ai::ConversationStore& store;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const QString& session_id;
    int iterations{};
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    std::atomic<bool>& torn_read;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    std::atomic<bool>& bad_artifact_read;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const QString& expected_root;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const QString& expected_artifact;
};

auto makeContentionReader(const ContentionReaderContext& ctx) {
    return [&ctx]() {
        for (int i = 0; i < ctx.iterations; ++i) {
            const sak::ai::AiSessionInfo info = ctx.store.currentSessionInfo();
            // The session is never cleared or renamed here, so a snapshot must be
            // internally consistent: a torn read could pair a stale id with a fresh
            // path, or an empty id with a non-empty path.
            if (info.id != ctx.session_id || info.path.isEmpty()) {
                ctx.torn_read = true;
            }
            QString err;
            const QString root = ctx.store.artifactRootDirectory(&err);  // nested-read chain
            const QString artifact =
                ctx.store.artifactPath(QStringLiteral("downloads"), QStringLiteral("f.bin"), &err);
            if (root != ctx.expected_root || artifact != ctx.expected_artifact || !err.isEmpty()) {
                ctx.bad_artifact_read = true;
            }
            (void)ctx.store.currentSessionId();
            (void)ctx.store.searchSessions(QStringLiteral("disk"), 10, &err);
        }
    };
}

}  // namespace

void AiConversationStoreTests::cleanup() {
    sak::ai::ConversationStore::setBeforeManifestChildOpenHookForTesting({});
    sak::ai::ConversationStore::setBeforeManifestFileOpenHookForTesting({});
    sak::ai::ConversationStore::setBeforeManifestFileReadHookForTesting({});
    sak::ai::ConversationStore::setBeforeManifestWriteHookForTesting({});
    sak::ai::ConversationStore::setBeforeArtifactChildOpenHookForTesting({});
    sak::ai::ConversationStore::setBeforeArtifactLeafTempOpenHookForTesting({});
    sak::ai::ConversationStore::setBeforeArtifactLeafPublishHookForTesting({});
}

void AiConversationStoreTests::startSession_writesManifestAndListsSession() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY2(store.startSession(QStringLiteral("Drive Check"), &error), qPrintable(error));

    const auto sessions = store.listSessions();
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().title, QStringLiteral("Drive Check"));
    QCOMPARE(sessions.first().id, store.currentSessionId());
    QCOMPARE(sessions.first().path, store.currentSessionInfo().path);
    // The manifest must carry the WHOLE record, not merely exist: id and title round-trip through
    // disk and both timestamps are written in a parseable form (the session picker renders
    // updated_at and listSessions sorts on it).
    QFile manifest(sessions.first().path + QStringLiteral("/manifest.json"));
    QVERIFY(manifest.open(QIODevice::ReadOnly | QIODevice::Text));
    const QJsonObject manifest_root = QJsonDocument::fromJson(manifest.readAll()).object();
    QCOMPARE(manifest_root.value(QStringLiteral("id")).toString(), store.currentSessionId());
    QCOMPARE(manifest_root.value(QStringLiteral("title")).toString(),
             QStringLiteral("Drive Check"));
    QVERIFY(sessions.first().created_at.isValid());
    QVERIFY(sessions.first().updated_at.isValid());
    QCOMPARE(sessions.first().created_at, store.currentSessionInfo().created_at);
}

void AiConversationStoreTests::openSession_refusesSessionDirectoryJunction() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString id = QStringLiteral("ai_redirected");
    const QString target = QDir(root.path()).filePath(QStringLiteral("redirect_target"));
    QVERIFY(QDir().mkpath(target));
    QVERIFY(writeBytes(QDir(target).filePath(QStringLiteral("manifest.json")),
                       manifestBytes(id, QStringLiteral("Outside"))));
    const QString junction = QDir(root.path()).filePath(id);
    QCOMPARE(createJunction(junction, target), 0);

    sak::ai::ConversationStore store(root.path());
    QString error;

    QVERIFY(!store.openSession(id, &error));
    QCOMPARE(error,
             QStringLiteral("Refusing redirected AI session child directory: %1").arg(junction));
    QVERIFY(store.currentSessionId().isEmpty());
}

// Above 512 session folders the whole listing used to fail and the picker went empty. Now the
// most recently active 512 are listed: older folders (here 512 fillers, created first) drop out
// and the session in use is still there.
void AiConversationStoreTests::listSessions_listsMostRecentlyActiveAboveTheListLimit() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    for (int index = 0; index < kSessionDirectoryCap; ++index) {
        const QString filler = QDir(root.path()).filePath(QStringLiteral("filler_%1").arg(index));
        QVERIFY2(QDir().mkpath(filler), qPrintable(filler));
    }
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Legitimate"), &error));

    const auto sessions = store.listSessions(&error);

    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().id, store.currentSessionId());
    QCOMPARE(sak::ai::kAiSessionListLimit, kSessionDirectoryCap);
}

// The loader under the session list, with a small policy: it loads only the most recently
// written max_child_directories children, and past max_enumerated_child_directories it still
// refuses the whole enumeration with no partial results.
void AiConversationStoreTests::childLoader_keepsNewestAndRefusesPastTheEnumerationCeiling() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    for (const QString& name :
         {QStringLiteral("old"), QStringLiteral("mid"), QStringLiteral("new")}) {
        const QString child = QDir(root.path()).filePath(name);
        QVERIFY(QDir().mkpath(child));
        QVERIFY(writeBytes(QDir(child).filePath(QStringLiteral("record.json")), name.toUtf8()));
        QTest::qWait(20);  // distinct folder write times
    }
    QStringList loaded;
    const sak::ai::detail::StoreChildFileLoadOptions options{
        .policy = {.store_name = QStringLiteral("Test"),
                   .child_type_name = QStringLiteral("record"),
                   .file_name = QStringLiteral("record.json"),
                   .max_file_bytes = 1024,
                   .max_child_directories = 2,
                   .max_enumerated_child_directories = 3},
        .hooks = {},
        .consume = [&loaded](const QString& directory, const QString&, const QByteArray&) {
            loaded.append(directory);
            return true;
        }};
    QStringList errors;
    QVERIFY2(sak::ai::detail::loadStoreChildDirectoryFiles(root.path(), options, &errors),
             qPrintable(errors.join(QStringLiteral("; "))));
    loaded.sort();
    QCOMPARE(loaded, (QStringList{QStringLiteral("mid"), QStringLiteral("new")}));

    QVERIFY(QDir().mkpath(QDir(root.path()).filePath(QStringLiteral("fourth"))));
    loaded.clear();
    errors.clear();
    QVERIFY(!sak::ai::detail::loadStoreChildDirectoryFiles(root.path(), options, &errors));
    QVERIFY(loaded.isEmpty());
    QCOMPARE(errors.join(QStringLiteral("; ")),
             QStringLiteral("Test root has more than 3 record directories: %1").arg(root.path()));
}

void AiConversationStoreTests::listSessions_rejectsOversizedManifestWithoutPartialResults() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("First"), &error));
    QVERIFY(store.startSession(QStringLiteral("Oversized"), &error));
    const QString path =
        QDir(store.currentSessionInfo().path).filePath(QStringLiteral("manifest.json"));
    QByteArray oversized = manifestBytes(store.currentSessionId(), QStringLiteral("Oversized"));
    oversized.append(QByteArray(kManifestByteCap + 1 - oversized.size(), ' '));
    QCOMPARE(oversized.size(), kManifestByteCap + 1);
    QVERIFY(writeBytes(path, oversized));

    const auto sessions = store.listSessions(&error);

    QVERIFY(sessions.isEmpty());
    QCOMPARE(error,
             QStringLiteral("AI session file too large or unreadable (max %1): %2")
                 .arg(kManifestByteCap)
                 .arg(path));
}

// The listing holds its root by the rule the writes use (app_paths::holdFolder): a sessions root
// that is a junction is refused, so the session folders where it points are not listed.
void AiConversationStoreTests::listSessions_refusesARootThatIsAJunction() {
    QTemporaryDir temp;
    QTemporaryDir outside;
    QVERIFY(temp.isValid());
    QVERIFY(outside.isValid());
    const QString id = QStringLiteral("ai_planted");
    const QString planted = QDir(outside.path()).filePath(id);
    QVERIFY(QDir().mkpath(planted));
    QVERIFY(writeBytes(QDir(planted).filePath(QStringLiteral("manifest.json")),
                       manifestBytes(id, QStringLiteral("Outside"))));
    const QString root = QDir(temp.path()).filePath(QStringLiteral("ai_sessions"));
    QVERIFY(sak::test::createJunction(QDir::toNativeSeparators(root), outside.path()));
    sak::ai::ConversationStore store(root);
    QString error;

    const auto sessions = store.listSessions(&error);

    QVERIFY(sessions.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("Refusing redirected AI session root")),
             qPrintable(error));
    QVERIFY2(error.contains(kLinkRefusal), qPrintable(error));
    const QString native_root = QDir::toNativeSeparators(root);
    QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(native_root.utf16())) != 0);
}

void AiConversationStoreTests::openSession_rejectsManifestIdThatDiffersFromDirectory() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Original"), &error));
    const QString id = store.currentSessionId();
    const QString manifest =
        QDir(store.currentSessionInfo().path).filePath(QStringLiteral("manifest.json"));
    QVERIFY(
        writeBytes(manifest, manifestBytes(QStringLiteral("ai_other"), QStringLiteral("Other"))));
    store.clearCurrentSession();

    QVERIFY(!store.openSession(id, &error));
    QCOMPARE(error, QStringLiteral("AI session manifest id does not match directory '%1'").arg(id));
    QVERIFY(store.currentSessionId().isEmpty());
}

void AiConversationStoreTests::openSession_refusesManifestParentSwap() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Original"), &error));
    const QString id = store.currentSessionId();
    QVERIFY(writeBytes(QDir(outside.path()).filePath(QStringLiteral("manifest.json")),
                       manifestBytes(id, QStringLiteral("Forged"))));
    store.clearCurrentSession();

    bool swapped = false;
    sak::ai::ConversationStore::setBeforeManifestFileOpenHookForTesting([&](const QString&) {
        const QString backup = id + QStringLiteral("_original");
        swapped = QDir(root.path()).rename(id, backup);
        if (swapped) {
            swapped = createJunction(QDir(root.path()).filePath(id), outside.path()) == 0;
        }
    });

    QVERIFY(!store.openSession(id, &error));
    QVERIFY(swapped);
    QVERIFY2(error.contains(QStringLiteral("Refusing redirected ai session file")),
             qPrintable(error));
    QVERIFY(store.currentSessionId().isEmpty());
}

// The session picker lists manifests on the thread pool while the GUI thread renames the open
// session or records a prompt, both of which replace its manifest. Windows refuses to replace a
// file any handle has open, so a replace that landed while the listing was reading that manifest
// failed ("Could not commit manifest: Access is denied", seen in T2 2026-10-31). The listing
// reads under the store's read lock now: the replace waits for the read to end, then succeeds.
void AiConversationStoreTests::listSessions_holdsOffAManifestReplaceUntilTheReadEnds() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Listed"), &error));
    const QString id = store.currentSessionId();

    std::atomic<bool> reading{false};
    std::atomic<bool> release{false};
    std::atomic<bool> wrote_during_read{false};
    sak::ai::ConversationStore::setBeforeManifestFileReadHookForTesting([&](const QString& path) {
        if (!path.contains(id)) {
            return;
        }
        reading = true;
        for (int waited = 0; !release && waited < kManifestReadHoldLimitMs;
             waited += kManifestReadPollMs) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kManifestReadPollMs));
        }
    });
    sak::ai::ConversationStore::setBeforeManifestWriteHookForTesting([&](const QString&) {
        if (reading && !release) {
            wrote_during_read = true;
        }
    });

    QString list_error;
    bool renamed = false;
    QString rename_error;
    std::thread listing([&]() { (void)store.listSessions(&list_error); });
    std::thread rename;
    const auto joined = qScopeGuard([&] { releaseAndJoin(&release, {&listing, &rename}); });
    QTRY_VERIFY_WITH_TIMEOUT(reading.load(), kManifestReadHoldLimitMs);
    rename = std::thread(
        [&]() { renamed = store.renameCurrentSession(QStringLiteral("Renamed"), &rename_error); });
    QTest::qWait(kReplaceAttemptWindowMs);
    releaseAndJoin(&release, {&listing, &rename});

    QVERIFY2(!wrote_during_read, "the manifest was replaced while the listing was reading it");
    QVERIFY2(renamed, qPrintable(rename_error));
    QVERIFY2(list_error.isEmpty(), qPrintable(list_error));
}

// H6 review finding 3: the history-facts backfill lists through a store of its own, whose lock the
// GUI's store never takes. Every listing reads under the process-wide manifest lock too, so the
// open chat's manifest replace waits for another store's read to end, then succeeds (a failed
// replace rolled a finished-turn count back).
void AiConversationStoreTests::anotherStoresListing_holdsOffAManifestReplaceUntilTheReadEnds() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Listed"), &error));
    const QString id = store.currentSessionId();
    const sak::ai::ConversationStore other(root.path());

    std::atomic<bool> reading{false};
    std::atomic<bool> release{false};
    std::atomic<bool> wrote_during_read{false};
    sak::ai::ConversationStore::setBeforeManifestFileReadHookForTesting([&](const QString& path) {
        if (!path.contains(id) || reading) {
            return;
        }
        reading = true;
        for (int waited = 0; !release && waited < kManifestReadHoldLimitMs;
             waited += kManifestReadPollMs) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kManifestReadPollMs));
        }
    });
    sak::ai::ConversationStore::setBeforeManifestWriteHookForTesting([&](const QString&) {
        if (reading && !release) {
            wrote_during_read = true;
        }
    });

    QString list_error;
    bool renamed = false;
    QString rename_error;
    std::thread listing([&]() { (void)other.listSessions(&list_error); });
    std::thread rename;
    const auto joined = qScopeGuard([&] { releaseAndJoin(&release, {&listing, &rename}); });
    QTRY_VERIFY_WITH_TIMEOUT(reading.load(), kManifestReadHoldLimitMs);
    rename = std::thread(
        [&]() { renamed = store.renameCurrentSession(QStringLiteral("Renamed"), &rename_error); });
    QTest::qWait(kReplaceAttemptWindowMs);
    releaseAndJoin(&release, {&listing, &rename});

    QVERIFY2(!wrote_during_read, "the manifest was replaced while another store was reading it");
    QVERIFY2(renamed, qPrintable(rename_error));
    QVERIFY2(list_error.isEmpty(), qPrintable(list_error));
}

// H6 review A: a listing holds the manifest lock around each manifest it reads, never the whole
// listing, so a write on the GUI thread waits for one file at most. Each read is slowed to
// kSlowManifestReadMs (a cold disk or a scanner), making the whole listing take seconds; every
// rename made during it must finish within a small multiple of one read.
void AiConversationStoreTests::aListing_holdsTheManifestLockForOneFileAtATime() {
    constexpr int kChats = 64;
    constexpr int kSlowManifestReadMs = 40;
    constexpr qint64 kWriteBoundMs = 10LL * kSlowManifestReadMs;  // the whole listing: ~2.6 s
    QTemporaryDir root;
    QVERIFY(root.isValid());
    {
        sak::ai::ConversationStore maker(root.path());
        for (int index = 0; index < kChats; ++index) {
            QVERIFY(maker.startSession(QStringLiteral("Chat %1").arg(index)));
        }
    }
    sak::ai::ConversationStore open(root.path());
    QVERIFY(open.startSession(QStringLiteral("Open")));
    const sak::ai::ConversationStore lister(root.path());

    std::atomic<int> read{0};
    sak::ai::ConversationStore::setBeforeManifestFileReadHookForTesting([&](const QString&) {
        ++read;
        std::this_thread::sleep_for(std::chrono::milliseconds(kSlowManifestReadMs));
    });
    std::atomic<bool> listed{false};
    QString list_error;
    std::thread listing([&]() {
        (void)lister.listSessions(&list_error);
        listed = true;
    });
    const auto joined = qScopeGuard([&] { releaseAndJoin(nullptr, {&listing}); });
    QTRY_VERIFY_WITH_TIMEOUT(read.load() > 0, kManifestReadHoldLimitMs);
    qint64 slowest_ms = 0;
    int writes = 0;
    // No check while the listing runs: a refused write is kept, with its error, and checked after.
    QString refused;
    while (!listed && writes < kChats && refused.isEmpty()) {
        QElapsedTimer clock;
        clock.start();
        QString write_error;
        if (!open.renameCurrentSession(QStringLiteral("Open %1").arg(++writes), &write_error)) {
            refused = write_error.isEmpty() ? QStringLiteral("no error given") : write_error;
        }
        slowest_ms = std::max(slowest_ms, clock.elapsed());
    }
    releaseAndJoin(nullptr, {&listing});
    QVERIFY2(refused.isEmpty(),
             qPrintable(QStringLiteral("write %1 during the listing was refused: %2")
                            .arg(writes)
                            .arg(refused)));
    QVERIFY2(list_error.isEmpty(), qPrintable(list_error));
    // The bound first: a listing that held the lock throughout makes the first write wait for all
    // of it, which is what this case is about.
    QVERIFY2(slowest_ms < kWriteBoundMs,
             qPrintable(QStringLiteral("a write waited %1 ms during the listing (%2 writes)")
                            .arg(slowest_ms)
                            .arg(writes)));
    QVERIFY2(writes > 1, "the listing ended before a second write could be timed against it");
}

void AiConversationStoreTests::openSession_refusesManifestGrowthDuringRead() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Stable"), &error));
    const QString id = store.currentSessionId();
    store.clearCurrentSession();
    bool grew = false;
    sak::ai::ConversationStore::setBeforeManifestFileReadHookForTesting([&](const QString& path) {
        QFile file(path);
        grew = file.open(QIODevice::Append) && file.write(" ") == 1 && file.flush();
    });

    QVERIFY(!store.openSession(id, &error));
    QVERIFY(grew);
    QVERIFY2(error.contains(QStringLiteral("file changed during read")), qPrintable(error));
    QVERIFY(store.currentSessionId().isEmpty());
}

void AiConversationStoreTests::appendTranscript_loadsDisplayLines() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Chat"), &error));
    QVERIFY(
        store.appendTranscript(QStringLiteral("You"), QStringLiteral("check disk"), {}, &error));
    QVERIFY(
        store.appendTranscript(QStringLiteral("Assistant"), QStringLiteral("disk ok"), {}, &error));

    const auto lines = store.loadTranscriptLines(store.currentSessionId(), &error);
    QCOMPARE(lines.size(), 2);
    QCOMPARE(lines[0], QStringLiteral("\n[USER REQUEST]\ncheck disk"));
    QCOMPARE(lines[1], QStringLiteral("\n[ASSISTANT RESULT]\ndisk ok"));
}

void AiConversationStoreTests::loadTranscriptLines_rejectsMalformedJsonWithoutPartialData() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Malformed Transcript"), &error));
    QVERIFY(
        store.appendTranscript(QStringLiteral("You"), QStringLiteral("valid first"), {}, &error));
    QFile transcript(store.currentSessionInfo().path + QStringLiteral("/transcript.jsonl"));
    QVERIFY(transcript.open(QIODevice::Append));
    QCOMPARE(transcript.write("not json\n"), static_cast<qint64>(9));
    transcript.close();

    const QStringList lines = store.loadTranscriptLines(store.currentSessionId(), &error);
    QVERIFY(lines.isEmpty());
    QCOMPARE(error, QStringLiteral("Transcript line 2 is not a valid JSON object"));
}

// QFile::readLine(max) allocates all of max for every line. At the 4 MB line cap that is 4 MB set
// aside and given back for each line of a transcript, however short the line is.
void AiConversationStoreTests::loadTranscriptLines_setsAsideOneLineBufferNotOnePerLine() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Long Transcript"), &error));
    constexpr int kLines = 200;
    for (int line = 0; line < kLines; ++line) {
        QVERIFY2(store.appendTranscript(QStringLiteral("You"), QStringLiteral("line"), {}, &error),
                 qPrintable(error));
    }

    const sak::test::LargeAllocationCounter large_allocations;
    const QStringList lines = store.loadTranscriptLines(store.currentSessionId(), &error);
    QCOMPARE(lines.size(), kLines);
    QVERIFY2(sak::test::LargeAllocationCounter::count() <= sak::test::kFewLargeAllocations,
             qPrintable(QString::number(sak::test::LargeAllocationCounter::count())));
}

void AiConversationStoreTests::latestAssistantResponseId_returnsLastAssistantMetadata() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Chat"), &error));
    QVERIFY(store.appendTranscript(QStringLiteral("You"), QStringLiteral("first"), {}, &error));
    QVERIFY(store.appendTranscript(QStringLiteral("Assistant"),
                                   QStringLiteral("old"),
                                   QJsonObject{
                                       {QStringLiteral("response_id"), QStringLiteral("resp_old")}},
                                   &error));
    QVERIFY(store.appendTranscript(QStringLiteral("Tool Result"),
                                   QStringLiteral("not a chat response"),
                                   QJsonObject{{QStringLiteral("response_id"),
                                                QStringLiteral("resp_tool")}},
                                   &error));
    QVERIFY(store.appendTranscript(QStringLiteral("Assistant"),
                                   QStringLiteral("new"),
                                   QJsonObject{
                                       {QStringLiteral("response_id"), QStringLiteral("resp_new")}},
                                   &error));

    // Both loop guards must be PROVED, not merely present. As written the winning id was simply
    // "the last line in the file", so neither the role filter nor the non-empty-id guard was
    // load-bearing: the Tool Result line planted to prove the role filter sits BEFORE the final
    // assistant line. A LATER Tool Result carrying an id proves the role filter, and a LATER
    // assistant line whose id is whitespace-only proves the trim-and-non-empty guard -- a
    // streamed turn not yet assigned an id must not blank the id the next API call chains on.
    QVERIFY(
        store.appendTranscript(QStringLiteral("Assistant"),
                               QStringLiteral("streaming chunk with no id yet"),
                               QJsonObject{{QStringLiteral("response_id"), QStringLiteral("   ")}},
                               &error));
    QVERIFY(store.appendTranscript(QStringLiteral("Tool Result"),
                                   QStringLiteral("later tool result"),
                                   QJsonObject{{QStringLiteral("response_id"),
                                                QStringLiteral("resp_tool_last")}},
                                   &error));

    QCOMPARE(store.latestAssistantResponseId(store.currentSessionId(), &error),
             QStringLiteral("resp_new"));
    QVERIFY(error.isEmpty());

    // A successful lookup must CLEAR the caller's error slot, not merely leave it alone. `error`
    // was only ever written on failure and every call above succeeded, so the assertion above
    // would have passed BEFORE the call. Callers reuse one QString across store calls, so a
    // stale message left in place is reported against the wrong operation.
    error = QStringLiteral("stale failure from an earlier call");
    QCOMPARE(store.latestAssistantResponseId(store.currentSessionId(), &error),
             QStringLiteral("resp_new"));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    // A session with no transcript is "no response id", NOT a failure: the missing-file arm must
    // clear the slot too, or the caller reports a phantom error for a lookup that succeeded.
    error = QStringLiteral("stale failure from an earlier call");
    QVERIFY(
        store.latestAssistantResponseId(QStringLiteral("ai_no_such_session"), &error).isEmpty());
    QVERIFY2(error.isEmpty(), qPrintable(error));
}

void AiConversationStoreTests::latestAssistantResponseId_rejectsMalformedTranscript() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Malformed Response ID"), &error));
    QVERIFY(store.appendTranscript(QStringLiteral("Assistant"),
                                   QStringLiteral("valid first"),
                                   QJsonObject{{QStringLiteral("response_id"),
                                                QStringLiteral("resp_valid")}},
                                   &error));
    QFile transcript(store.currentSessionInfo().path + QStringLiteral("/transcript.jsonl"));
    QVERIFY(transcript.open(QIODevice::Append));
    QCOMPARE(transcript.write("not json\n"), static_cast<qint64>(9));
    transcript.close();

    QCOMPARE(store.latestAssistantResponseId(store.currentSessionId(), &error), QString());
    QCOMPARE(error, QStringLiteral("Transcript line 2 is not a valid JSON object"));
}

void AiConversationStoreTests::listPromptedSessions_filtersUnpromptedSessions() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Empty"), &error));
    const QString empty_id = store.currentSessionId();
    QVERIFY(!empty_id.isEmpty());

    QVERIFY(store.startSession(QStringLiteral("Prompted"), &error));
    const QString prompted_id = store.currentSessionId();
    QVERIFY(store.appendTranscript(QStringLiteral("You"), QStringLiteral("run scan"), {}, &error));

    // An assistant-only session HAS a transcript but no user prompt, and a user-role line whose
    // text is only whitespace is not a prompt either: the filter is on role AND text, not on
    // "the session has any transcript line at all".
    QVERIFY(store.startSession(QStringLiteral("AssistantOnly"), &error));
    const QString assistant_only_id = store.currentSessionId();
    QVERIFY(store.appendTranscript(
        QStringLiteral("Assistant"), QStringLiteral("scan finished"), {}, &error));
    QVERIFY(store.startSession(QStringLiteral("Blank"), &error));
    const QString blank_id = store.currentSessionId();
    QVERIFY(store.appendTranscript(QStringLiteral("You"), QStringLiteral("   "), {}, &error));

    const auto sessions = store.listPromptedSessions();
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().id, prompted_id);
    QCOMPARE(sessions.first().title, QStringLiteral("Prompted"));
    QVERIFY(std::none_of(sessions.cbegin(), sessions.cend(), [&](const auto& session) {
        return session.id == empty_id || session.id == assistant_only_id || session.id == blank_id;
    }));

    // The filter accepts EITHER role spelling: the panel writes "You", while an API-side or
    // imported transcript writes "user". Every session above uses "You", so the second
    // alternative was dead weight that could be deleted silently -- and coverage measures it as
    // never once true. Dropping it makes such a chat vanish from the session picker with no
    // error at all: a silently unlistable chat.
    QVERIFY(store.startSession(QStringLiteral("ApiRole"), &error));
    const QString api_role_id = store.currentSessionId();
    QVERIFY(!api_role_id.isEmpty());
    QVERIFY(store.appendTranscript(QStringLiteral("user"), QStringLiteral("run scan"), {}, &error));

    const auto with_api_role = store.listPromptedSessions();
    QCOMPARE(with_api_role.size(), 2);
    QVERIFY(std::any_of(with_api_role.cbegin(), with_api_role.cend(), [&](const auto& session) {
        return session.id == api_role_id;
    }));
    QVERIFY(std::any_of(with_api_role.cbegin(), with_api_role.cend(), [&](const auto& session) {
        return session.id == prompted_id;
    }));
}

// The picker used to re-parse every transcript.jsonl (up to 32 MiB each) to find the prompted
// sessions. The manifest now records has_prompt, so the listing never opens a transcript: a
// prompted session whose transcript is gone is still listed from its manifest.
void AiConversationStoreTests::listPromptedSessions_readsManifestsNotTranscripts() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Prompted"), &error));
    const QString prompted_id = store.currentSessionId();
    const QString prompted_path = store.currentSessionInfo().path;
    QVERIFY(store.appendTranscript(QStringLiteral("You"), QStringLiteral("run scan"), {}, &error));
    QVERIFY(store.startSession(QStringLiteral("Other"), &error));

    QFile manifest(QDir(prompted_path).filePath(QStringLiteral("manifest.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QCOMPARE(
        QJsonDocument::fromJson(manifest.readAll()).object().value(QStringLiteral("has_prompt")),
        QJsonValue(true));
    manifest.close();
    QVERIFY(QFile::remove(QDir(prompted_path).filePath(QStringLiteral("transcript.jsonl"))));

    const auto sessions = store.listPromptedSessions(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().id, prompted_id);
    QVERIFY(sessions.first().has_prompt);
}

// A manifest written before has_prompt existed is answered from its transcript ONCE, and the
// flag is written back so the next listing reads the manifest alone.
void AiConversationStoreTests::listPromptedSessions_backfillsALegacyManifestOnce() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString id = QStringLiteral("ai_20260101000000_0123abcd");
    const QString path = QDir(temp.path()).filePath(id);
    QVERIFY(QDir().mkpath(path));
    QVERIFY(writeBytes(QDir(path).filePath(QStringLiteral("manifest.json")),
                       manifestBytes(id, QStringLiteral("Legacy"))));
    const QByteArray line =
        QJsonDocument(QJsonObject{{QStringLiteral("schema_version"), 1},
                                  {QStringLiteral("role"), QStringLiteral("You")},
                                  {QStringLiteral("text"), QStringLiteral("old prompt")}})
            .toJson(QJsonDocument::Compact) +
        '\n';
    QVERIFY(writeBytes(QDir(path).filePath(QStringLiteral("transcript.jsonl")), line));
    sak::ai::ConversationStore store(temp.path());
    QString error;

    const auto first = store.listPromptedSessions(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(first.size(), 1);
    QFile manifest(QDir(path).filePath(QStringLiteral("manifest.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    const QJsonObject written = QJsonDocument::fromJson(manifest.readAll()).object();
    manifest.close();
    QCOMPARE(written.value(QStringLiteral("has_prompt")), QJsonValue(true));
    QCOMPARE(written.value(QStringLiteral("title")).toString(), QStringLiteral("Legacy"));

    QVERIFY(QFile::remove(QDir(path).filePath(QStringLiteral("transcript.jsonl"))));
    const auto second = store.listPromptedSessions(&error);
    QCOMPARE(second.size(), 1);
    QCOMPARE(second.first().id, id);
}

void AiConversationStoreTests::openSession_recordsPromptFlagForALegacyManifest() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString id = QStringLiteral("ai_20260101000000_4567cdef");
    const QString path = QDir(temp.path()).filePath(id);
    QVERIFY(QDir().mkpath(path));
    QVERIFY(writeBytes(QDir(path).filePath(QStringLiteral("manifest.json")),
                       manifestBytes(id, QStringLiteral("Legacy"))));
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY2(store.openSession(id, &error), qPrintable(error));
    QFile manifest(QDir(path).filePath(QStringLiteral("manifest.json")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QCOMPARE(
        QJsonDocument::fromJson(manifest.readAll()).object().value(QStringLiteral("has_prompt")),
        QJsonValue(false));
}

// Retention: beyond the newest N (least recently active first) store-created session folders
// are removed; the open session and folders the store did not create are never touched.
void AiConversationStoreTests::pruneSessionsBeyondRetention_removesLeastRecentlyActive() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QStringList ids;
    for (int index = 0; index < 4; ++index) {
        QVERIFY(store.startSession(QStringLiteral("Session %1").arg(index), &error));
        ids.append(store.currentSessionId());
        QTest::qWait(20);  // distinct folder write times
    }
    const QString foreign = QDir(temp.path()).filePath(QStringLiteral("not_a_session"));
    QVERIFY(QDir().mkpath(foreign));

    QCOMPARE(store.pruneSessionsBeyondRetention(2, &error), 2);
    QVERIFY2(error.isEmpty(), qPrintable(error));

    QVERIFY(!QFileInfo::exists(QDir(temp.path()).filePath(ids.at(0))));
    QVERIFY(!QFileInfo::exists(QDir(temp.path()).filePath(ids.at(1))));
    QVERIFY(QFileInfo::exists(QDir(temp.path()).filePath(ids.at(2))));
    QVERIFY(QFileInfo::exists(QDir(temp.path()).filePath(ids.at(3))));
    QVERIFY(QFileInfo::exists(foreign));
    QCOMPARE(store.currentSessionId(), ids.at(3));
}

// The documented default (kAiSessionRetentionCount) is what startSession applies.
void AiConversationStoreTests::startSession_appliesTheRetentionDefault() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    for (int index = 0; index < sak::ai::kAiSessionRetentionCount; ++index) {
        const QString name = QStringLiteral("ai_20250101%1_%2")
                                 .arg(index, 6, 10, QLatin1Char('0'))
                                 .arg(static_cast<uint>(index), 8, 16, QLatin1Char('0'));
        QVERIFY(QDir().mkpath(QDir(temp.path()).filePath(name)));
    }
    const QString oldest = QDir(temp.path()).filePath(QStringLiteral("ai_20250101000000_00000000"));
    QVERIFY(QFileInfo::exists(oldest));
    QTest::qWait(20);
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Newest"), &error));
    const QStringList remaining =
        QDir(temp.path()).entryList({QStringLiteral("ai_*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    QCOMPARE(remaining.size(), sak::ai::kAiSessionRetentionCount);
    QVERIFY(remaining.contains(store.currentSessionId()));
}

// Starting a chat runs on the GUI thread: a store far over the retention count loses at most
// kAiSessionPrunePerStartLimit folders per start (the least recently active), not all at once.
void AiConversationStoreTests::startSession_boundsTheRemovalsPerStart() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    constexpr int kOver = 20;
    const int existing = sak::ai::kAiSessionRetentionCount + kOver;
    for (int index = 0; index < existing; ++index) {
        const QString name = QStringLiteral("ai_20250101%1_%2")
                                 .arg(index, 6, 10, QLatin1Char('0'))
                                 .arg(static_cast<uint>(index), 8, 16, QLatin1Char('0'));
        QVERIFY(QDir().mkpath(QDir(temp.path()).filePath(name)));
    }
    QTest::qWait(20);
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Newest"), &error));
    const QStringList remaining =
        QDir(temp.path()).entryList({QStringLiteral("ai_*")}, QDir::Dirs | QDir::NoDotAndDotDot);
    QCOMPARE(remaining.size(), existing + 1 - sak::ai::kAiSessionPrunePerStartLimit);
    QVERIFY(remaining.contains(store.currentSessionId()));
}

void AiConversationStoreTests::clearCurrentSession_preventsAccidentalWrites() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Current"), &error));
    store.clearCurrentSession();

    QVERIFY(store.currentSessionId().isEmpty());
    // The WHOLE record is cleared, not just the id: a stale title/path left behind is still shown
    // by the panel and still names an artifact directory the next chat writes into.
    const sak::ai::AiSessionInfo cleared = store.currentSessionInfo();
    QVERIFY(cleared.id.isEmpty());
    QVERIFY(cleared.title.isEmpty());
    QVERIFY(cleared.path.isEmpty());
    QVERIFY(!cleared.created_at.isValid());
    QVERIFY(!cleared.updated_at.isValid());
    QVERIFY(
        !store.appendTranscript(QStringLiteral("System"), QStringLiteral("not saved"), {}, &error));
    QCOMPARE(error, QStringLiteral("No active AI session"));
}

void AiConversationStoreTests::writeUsage_persistsUsageJson() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Usage"), &error));

    sak::ai::TokenUsage turn;
    turn.input_tokens = 10;
    turn.cached_input_tokens = 4;
    turn.output_tokens = 5;
    turn.reasoning_tokens = 2;
    turn.total_tokens = 15;
    // Deliberately DIFFERENT from `turn` so swapping writeUsage's two arguments, or writing one
    // of them into both slots, cannot pass.
    sak::ai::TokenUsage total;
    total.input_tokens = 110;
    total.cached_input_tokens = 44;
    total.output_tokens = 55;
    total.reasoning_tokens = 22;
    total.total_tokens = 165;
    QVERIFY2(store.writeUsage(turn, total, &error), qPrintable(error));

    QFile file(store.currentSessionInfo().path + QStringLiteral("/usage.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto doc = QJsonDocument::fromJson(file.readAll());
    QVERIFY(doc.isObject());
    const QJsonObject usage_root = doc.object();
    const QJsonObject last_turn = usage_root.value(QStringLiteral("last_turn")).toObject();
    QCOMPARE(last_turn.value(QStringLiteral("input_tokens")).toInt(), 10);
    QCOMPARE(last_turn.value(QStringLiteral("cached_input_tokens")).toInt(), 4);
    QCOMPARE(last_turn.value(QStringLiteral("output_tokens")).toInt(), 5);
    QCOMPARE(last_turn.value(QStringLiteral("reasoning_tokens")).toInt(), 2);
    QCOMPARE(last_turn.value(QStringLiteral("total_tokens")).toInt(), 15);
    const QJsonObject session_total = usage_root.value(QStringLiteral("session_total")).toObject();
    QCOMPARE(session_total.value(QStringLiteral("input_tokens")).toInt(), 110);
    QCOMPARE(session_total.value(QStringLiteral("cached_input_tokens")).toInt(), 44);
    QCOMPARE(session_total.value(QStringLiteral("output_tokens")).toInt(), 55);
    QCOMPARE(session_total.value(QStringLiteral("reasoning_tokens")).toInt(), 22);
    QCOMPARE(session_total.value(QStringLiteral("total_tokens")).toInt(), 165);
    // Every other field here is pinned exactly; the timestamp alone was checked only for being
    // non-empty, which any placeholder satisfies. Its instant is not knowable but its FORM is:
    // the store writes Qt::ISODateWithMs, the same spec session dates are parsed back with.
    const QString usage_stamp = usage_root.value(QStringLiteral("updated_at")).toString();
    const QDateTime usage_written_at = QDateTime::fromString(usage_stamp, Qt::ISODateWithMs);
    QVERIFY2(usage_written_at.isValid(), qPrintable(usage_stamp));
    // ...and it is THIS write's stamp, not a frozen literal that merely parses.
    QVERIFY2(qAbs(usage_written_at.msecsTo(QDateTime::currentDateTimeUtc())) < 60'000,
             qPrintable(usage_stamp));
}

void AiConversationStoreTests::writeUsage_requiresActiveSession() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    const sak::ai::TokenUsage usage{};

    QVERIFY(!store.writeUsage(usage, usage, &error));
    QCOMPARE(error, QStringLiteral("No active AI session"));
    QVERIFY(store.currentSessionId().isEmpty());
    QCOMPARE(store.listSessions().size(), 0);
}

void AiConversationStoreTests::commandLogPath_createsLogsDirectoryAndReturnsPath() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Logs"), &error));

    const QString stdout_path =
        store.commandLogPath(QStringLiteral("cmd_001"), QStringLiteral("stdout"), &error);
    QVERIFY2(!stdout_path.isEmpty(), qPrintable(error));
    // The whole path is knowable, and a tail match cannot see WHICH directory the artifacts tree
    // hangs off -- which is exactly what confines one chat's logs to its own session folder.
    QCOMPARE(stdout_path,
             store.currentSessionInfo().path +
                 QStringLiteral("/artifacts/Logs/logs/cmd_001_stdout.txt"));

    const QFileInfo info(stdout_path);
    QVERIFY(info.absoluteDir().exists());
}

void AiConversationStoreTests::commandLogPath_confinesTraversalTokens() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Logs"), &error));

    // A traversal-shaped command_id / suffix must be sanitized so the log file stays inside
    // the session's logs directory (no "../" and no bare dot-segments in the filename).
    const QString path =
        store.commandLogPath(QStringLiteral("../../etc"), QStringLiteral(".."), &error);
    QVERIFY2(!path.isEmpty(), qPrintable(error));
    // Both tokens are fully determined by sanitizeLogToken, so pin the whole resulting path:
    // separators and reserved characters become '_' and any run of 2+ dots collapses to a single
    // '_', landing the file under THIS session's own logs directory. The QFileInfo::fileName()
    // checks below cannot fail for ANY input -- fileName() never returns a path separator, and a
    // ".." that survived sanitizing would be a DIRECTORY component, so it would be stripped from
    // the name rather than reported.
    QCOMPARE(path,
             store.currentSessionInfo().path +
                 QStringLiteral("/artifacts/Logs/logs/____etc__.txt"));

    // The sanitizer takes a per-call fallback -- "cmd" for the id, "output" for the suffix -- and
    // no fixture ever sanitized a token down to nothing, so neither fallback was ever the source
    // of the name and coverage measures both arms of that branch as unreached. A token that
    // sanitizes away entirely must fall back to its OWN default, so an emptied id or suffix
    // still names a distinct, non-degenerate file instead of every such command sharing one.
    const QString fallback_path =
        store.commandLogPath(QStringLiteral("."), QStringLiteral("  "), &error);
    QVERIFY2(!fallback_path.isEmpty(), qPrintable(error));
    QCOMPARE(fallback_path,
             store.currentSessionInfo().path +
                 QStringLiteral("/artifacts/Logs/logs/cmd_output.txt"));
}

void AiConversationStoreTests::safeArtifactDirectoryName_rejectsDotSegments() {
    // A title that is only dots would traverse/alias the parent artifacts dir; it must
    // collapse to the safe fallback rather than name the directory "." or "..".
    QCOMPARE(sak::ai::ConversationStore::safeArtifactDirectoryName(QStringLiteral(".."),
                                                                   QStringLiteral("ai_x")),
             QStringLiteral("AI Session"));
    QCOMPARE(sak::ai::ConversationStore::safeArtifactDirectoryName(QStringLiteral("."),
                                                                   QStringLiteral("ai_x")),
             QStringLiteral("AI Session"));
    QCOMPARE(sak::ai::ConversationStore::safeArtifactDirectoryName(QStringLiteral("..."),
                                                                   QStringLiteral("ai_x")),
             QStringLiteral("AI Session"));
    // A normal title is preserved.
    QCOMPARE(sak::ai::ConversationStore::safeArtifactDirectoryName(QStringLiteral("My Session"),
                                                                   QStringLiteral("ai_x")),
             QStringLiteral("My Session"));
    // EVERY member of the reserved class is replaced, not just the path separators -- '/' was
    // the only one probed anywhere in this file, and the preserved-title case contains none at
    // all. A shrunken class leaves ':' / '?' / '*' in the directory name, mkpath then fails, and
    // every artifact write for that chat turns into a fail-closed empty path.
    QCOMPARE(sak::ai::ConversationStore::safeArtifactDirectoryName(
                 QStringLiteral(R"(Report: <v2>?"x"|y*z\w/q)"), QStringLiteral("ai_x")),
             QStringLiteral("Report_ _v2___x__y_z_w_q"));
    // ...and the length cap actually truncates; it was probed nowhere. The bound lives in the
    // .cpp's anonymous namespace, so pin its value here by literal.
    constexpr qsizetype kExpectedMaxChars = 80;
    QCOMPARE(sak::ai::ConversationStore::safeArtifactDirectoryName(
                 QString(kExpectedMaxChars * 2, QLatin1Char('a')), QStringLiteral("ai_x")),
             QString(kExpectedMaxChars, QLatin1Char('a')));
}

void AiConversationStoreTests::safeArtifactDirectoryName_rejectsReservedAndTrailingDotNames() {
    const auto name = [](const QString& title) {
        return sak::ai::ConversationStore::safeArtifactDirectoryName(title, QStringLiteral("ai_x"));
    };

    // WINDOWS SILENTLY STRIPS a trailing dot or space from a path component, so "Report." and
    // "Report" are THE SAME DIRECTORY. Two sessions titled that way shared one artifact folder
    // and overwrote each other's files. The computed name must be the name the filesystem uses.
    QCOMPARE(name(QStringLiteral("Report.")), QStringLiteral("Report"));
    QCOMPARE(name(QStringLiteral("Report...")), QStringLiteral("Report"));
    QCOMPARE(name(QStringLiteral("Report")), QStringLiteral("Report"));
    // An interior dot is ordinary and must survive -- this is not "strip all dots".
    QCOMPARE(name(QStringLiteral("v1.2 notes")), QStringLiteral("v1.2 notes"));

    // The DOS device names are reserved for every extension and in every case, so mkpath on one
    // FAILS -- artifactRootDirectory then returns empty and every artifact write in that session
    // fails for a reason no message explains. "CON" is a perfectly ordinary chat title.
    for (const QString& reserved : {QStringLiteral("CON"),
                                    QStringLiteral("con"),
                                    QStringLiteral("Aux"),
                                    QStringLiteral("NUL"),
                                    QStringLiteral("COM1"),
                                    QStringLiteral("lpt9"),
                                    QStringLiteral("NUL.txt"),
                                    QStringLiteral("CON.")}) {
        QCOMPARE(name(reserved), QStringLiteral("AI Session"));
    }
    // Near-misses are NOT reserved and must keep their titles, or the guard is just deleting
    // legitimate names.
    for (const QString& ordinary : {QStringLiteral("CONSOLE"),
                                    QStringLiteral("COM0"),
                                    QStringLiteral("COM12"),
                                    QStringLiteral("LPT"),
                                    QStringLiteral("AUXILIARY")}) {
        QCOMPARE(name(ordinary), ordinary);
    }
}

void AiConversationStoreTests::artifactPath_createsSubdirectoryAndReturnsPath() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));

    const QString screenshot_path =
        store.artifactPath(QStringLiteral("screenshots"), QStringLiteral("shot_001.png"), &error);
    QVERIFY2(!screenshot_path.isEmpty(), qPrintable(error));
    // The containment assertions further down are all RELATIVE to downloads_dir, so they move
    // with a mis-rooted artifact tree; nothing here named the session directory the artifacts
    // must live under. The whole path is knowable, so pin it.
    QCOMPARE(screenshot_path,
             store.currentSessionInfo().path +
                 QStringLiteral("/artifacts/Artifacts/screenshots/shot_001.png"));
    QVERIFY(QFileInfo(screenshot_path).absoluteDir().exists());

    const QString downloads_dir = store.artifactSubdir(QStringLiteral("downloads"), &error);
    QVERIFY2(!downloads_dir.isEmpty(), qPrintable(error));
    QVERIFY(QDir(downloads_dir).exists());
    // Pin WHICH directory came back, not merely that it is non-empty: it must be the managed
    // subdirectory under THIS session's artifact root.
    QCOMPARE(downloads_dir,
             store.currentSessionInfo().path + QStringLiteral("/artifacts/Artifacts/downloads"));
    // An empty or whitespace-only subdir must be REFUSED, an arm coverage measures as never
    // taken. The guard is not decorative: QDir::filePath({}) returns the directory itself
    // unchanged and mkpath on an existing directory succeeds, so without it artifactSubdir hands
    // back the ARTIFACT ROOT and a model-chosen filename lands beside the managed subdirectories.
    error.clear();
    QVERIFY(store.artifactSubdir(QStringLiteral("   "), &error).isEmpty());
    QCOMPARE(error, QStringLiteral("Artifact subdir is empty"));
    error.clear();
    QVERIFY(store.artifactSubdir(QString(), &error).isEmpty());
    QCOMPARE(error, QStringLiteral("Artifact subdir is empty"));
    error.clear();

    // P08-01: a filename that escapes the artifact subdir must be rejected -- and rejected BY THE
    // CONTAINMENT GUARD, not by one of artifactPath's other empty-with-error return paths.
    error.clear();
    const QString escaped = store.artifactPath(QStringLiteral("downloads"),
                                               QStringLiteral("../../../../evil.txt"),
                                               &error);
    QVERIFY(escaped.isEmpty());
    QCOMPARE(error,
             QStringLiteral("Artifact filename escapes the artifact directory: "
                            "../../../../evil.txt"));
    // The other arm of the same guard: a relative filename that resolves back INSIDE the subdir
    // is accepted, so a crude "reject anything containing .." is not a passing implementation.
    error.clear();
    QCOMPARE(
        store.artifactPath(QStringLiteral("downloads"), QStringLiteral("nested/../ok.txt"), &error),
        downloads_dir + QStringLiteral("/ok.txt"));
    QVERIFY2(error.isEmpty(), qPrintable(error));
}

void AiConversationStoreTests::artifactRoot_refusesArtifactsJunction() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));
    const QString junction =
        QDir(store.currentSessionInfo().path).filePath(QStringLiteral("artifacts"));
    QCOMPARE(createJunction(junction, outside.path()), 0);

    QVERIFY(store.artifactRootDirectory(&error).isEmpty());
    QVERIFY2(error.contains(kLinkRefusal), qPrintable(error));
    QVERIFY(!QDir(QDir(outside.path()).filePath(QStringLiteral("Artifacts"))).exists());
}

void AiConversationStoreTests::artifactSubdir_refusesJunctionLeaf() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));
    const QString artifact_root = store.artifactRootDirectory(&error);
    QVERIFY2(!artifact_root.isEmpty(), qPrintable(error));
    const QString target = QDir(artifact_root).filePath(QStringLiteral("redirect_target"));
    QVERIFY(QDir().mkpath(target));
    const QString junction = QDir(artifact_root).filePath(QStringLiteral("downloads"));
    QCOMPARE(createJunction(junction, target), 0);

    QVERIFY(store.artifactSubdir(QStringLiteral("downloads"), &error).isEmpty());
    QVERIFY2(error.contains(kLinkRefusal), qPrintable(error));
}

void AiConversationStoreTests::artifactSubdirPinsBlockRenameUntilSessionClears() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));
    const QString downloads = store.artifactSubdir(QStringLiteral("downloads"), &error);
    QVERIFY2(!downloads.isEmpty(), qPrintable(error));
    const QString artifact_root = QFileInfo(downloads).absolutePath();

    QVERIFY(!QDir(artifact_root)
                 .rename(QStringLiteral("downloads"), QStringLiteral("downloads_moved")));
    QVERIFY(QDir(downloads).exists());

    store.clearCurrentSession();
    QVERIFY(
        QDir(artifact_root).rename(QStringLiteral("downloads"), QStringLiteral("downloads_moved")));
    QVERIFY(QDir(QDir(artifact_root).filePath(QStringLiteral("downloads_moved"))).exists());
}

// Only the pinned leaf is held, and that is enough: while it is open without FILE_SHARE_DELETE,
// neither the title folder nor the session folder above it can be renamed (NTFS refuses to rename
// a folder with an open handle below it). Clearing the session releases the pin.
void AiConversationStoreTests::artifactSubdirPinBlocksAncestorRenamesUntilSessionClears() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));
    const QString id = store.currentSessionId();
    const QString downloads = store.artifactSubdir(QStringLiteral("downloads"), &error);
    QVERIFY2(!downloads.isEmpty(), qPrintable(error));
    const QString title_dir = QFileInfo(downloads).absolutePath();
    const QString artifacts_dir = QFileInfo(title_dir).absolutePath();
    QCOMPARE(QFileInfo(artifacts_dir).absolutePath(), store.currentSessionInfo().path);
    const QString moved_title = QStringLiteral("Artifacts_moved");
    const QString moved_session = id + QStringLiteral("_moved");

    QVERIFY(!QDir(artifacts_dir).rename(QStringLiteral("Artifacts"), moved_title));
    QVERIFY(!QDir(temp.path()).rename(id, moved_session));

    store.clearCurrentSession();
    QVERIFY(QDir(artifacts_dir).rename(QStringLiteral("Artifacts"), moved_title));
    QVERIFY(QDir(temp.path()).rename(id, moved_session));
}

// A pin component the NT create would make literally and Win32 would read as another entry is
// refused before anything is created.
void AiConversationStoreTests::artifactSubdir_refusesNamesWin32ReadsAsAnotherEntry() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));
    const QString artifact_root = store.artifactRootDirectory(&error);
    QVERIFY2(!artifact_root.isEmpty(), qPrintable(error));
    const QStringList unsafe_subdirs{QStringLiteral("downloads."),
                                     QStringLiteral("drafts /notes"),
                                     QStringLiteral("aux"),
                                     QStringLiteral("reports/PRN.txt")};
    for (const QString& subdir : unsafe_subdirs) {
        error.clear();
        QVERIFY(store.artifactSubdir(subdir, &error).isEmpty());
        QCOMPARE(error, QStringLiteral("Invalid pinned store directory component list"));
    }
    QVERIFY(QDir(artifact_root)
                .isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot));
}

// What a tool call holds: opening, starting or clearing a session on the store does not move it.
void AiConversationStoreTests::sessionSnapshot_staysOnItsSessionWhenAnotherOpens() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY2(store.startSession(QStringLiteral("Dispatched"), &error), qPrintable(error));
    const QString dispatched = store.currentSessionId();
    const auto snapshot = store.sessionSnapshot();
    QCOMPARE(snapshot->currentSessionId(), dispatched);
    QCOMPARE(snapshot->rootDirectory(), store.rootDirectory());

    QVERIFY2(store.startSession(QStringLiteral("Opened later"), &error), qPrintable(error));
    QVERIFY(store.currentSessionId() != dispatched);
    QCOMPARE(snapshot->currentSessionId(), dispatched);
    const QString artifact = snapshot->writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("late.txt"), QByteArrayLiteral("late"), &error);
    QVERIFY2(!artifact.isEmpty(), qPrintable(error));
    QVERIFY2(artifact.contains(dispatched), qPrintable(artifact));
    QVERIFY(QFileInfo::exists(artifact));

    store.clearCurrentSession();
    QCOMPARE(snapshot->currentSessionId(), dispatched);

    // With none open the snapshot has none, and refuses a write like the store does.
    const auto none = store.sessionSnapshot();
    QCOMPARE(none->currentSessionId(), QString());
    QVERIFY(none->writeArtifactFile(QStringLiteral("downloads"),
                                    QStringLiteral("no_session.txt"),
                                    QByteArrayLiteral("late"),
                                    &error)
                .isEmpty());
}

void AiConversationStoreTests::writeArtifactFile_atomicallyPublishesNewLeaf() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Atomic"), &error));
    const QByteArray payload("artifact-bytes");

    const QString path = store.writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("payload.bin"), payload, &error);

    QVERIFY2(!path.isEmpty(), qPrintable(error));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), payload);
    // Nothing but the published leaf: no staging file (".<name>.<random>.sakpart") is left.
    QCOMPARE(QDir(QFileInfo(path).absolutePath())
                 .entryList(QDir::Files | QDir::Hidden | QDir::System | QDir::Dirs |
                            QDir::NoDotAndDotDot),
             QStringList{QStringLiteral("payload.bin")});
}

void AiConversationStoreTests::writeArtifactFile_refusesLeafPlantedBeforePublish() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Atomic"), &error));
    bool planted = false;
    sak::ai::ConversationStore::setBeforeArtifactLeafPublishHookForTesting(
        [&](const QString& target) { planted = writeBytes(target, QByteArray("attacker")); });

    const QString path = store.writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("payload.bin"), QByteArray("trusted"), &error);

    QVERIFY(planted);
    QVERIFY(path.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("Could not atomically publish artifact")),
             qPrintable(error));
    const QString target =
        store.artifactPath(QStringLiteral("downloads"), QStringLiteral("payload.bin"), &error);
    QFile file(target);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("attacker"));
}

// The staging file is made by no_follow::StagedFile under a fresh random name with CREATE_NEW, so
// a name planted beforehand is never opened (an unpredictable name cannot be planted). Once it
// exists, nobody else can write into it, rename it or delete it before it is published: the hook
// gets its real path and tries all three.
void AiConversationStoreTests::writeArtifactFile_keepsOthersOutOfTheStagedLeaf() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Atomic"), &error));
    QString staged_path;
    bool existed = false;
    bool planted = false;
    bool moved = false;
    bool removed = false;
    sak::ai::ConversationStore::setBeforeArtifactLeafTempOpenHookForTesting(
        [&](const QString& path) {
            staged_path = path;
            existed = QFileInfo::exists(path);
            planted = writeBytes(path, QByteArray("planted"));
            const QString moved_path = path + QStringLiteral(".moved");
            moved = MoveFileExW(reinterpret_cast<LPCWSTR>(path.utf16()),
                                reinterpret_cast<LPCWSTR>(moved_path.utf16()),
                                0) != 0;
            removed = DeleteFileW(reinterpret_cast<LPCWSTR>(path.utf16())) != 0;
        });

    const QString path = store.writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("payload.bin"), QByteArray("trusted"), &error);

    QVERIFY2(!path.isEmpty(), qPrintable(error));
    QVERIFY2(staged_path.endsWith(QStringLiteral(".sakpart")), qPrintable(staged_path));
    QCOMPARE(QFileInfo(staged_path).absolutePath(), QFileInfo(path).absolutePath());
    QVERIFY(existed);
    QVERIFY(!planted);
    QVERIFY(!moved);
    QVERIFY(!removed);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("trusted"));
}

// Publish::NoReplace refuses a name that is taken by a junction, here a dangling one (its target
// does not exist): the junction stays as it is and nothing is created where it points.
void AiConversationStoreTests::writeArtifactFile_refusesAJunctionPlantedAtTheName() {
    QTemporaryDir temp;
    QTemporaryDir outside;
    QVERIFY(temp.isValid());
    QVERIFY(outside.isValid());
    const QString missing = QDir(outside.path()).filePath(QStringLiteral("never_made"));
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Atomic"), &error));
    QString target;
    bool planted = false;
    sak::ai::ConversationStore::setBeforeArtifactLeafPublishHookForTesting(
        [&](const QString& path) {
            target = path;
            planted = sak::test::createJunction(QDir::toNativeSeparators(path), missing);
        });

    const QString path = store.writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("payload.bin"), QByteArray("trusted"), &error);

    QVERIFY(planted);
    QVERIFY(path.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("Could not atomically publish artifact")),
             qPrintable(error));
    QVERIFY(sak::no_follow::entryKind(target) == sak::no_follow::EntryKind::Link);
    QVERIFY(!QFileInfo::exists(missing));
    const QString native_target = QDir::toNativeSeparators(target);
    QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(native_target.utf16())) != 0);
}

// sak::isSafeChildName is stricter than no_follow's single-name rule: an all-whitespace name, a
// whitespace-laundered "..", or a ':' (a drive or an alternate data stream) is refused before
// anything is staged. So is a name the NT rename would
// publish literally and Win32 would read as another entry: a trailing '.' or space (Win32 strips
// it) or a DOS device name, with or without an extension (Win32 opens the device).
void AiConversationStoreTests::writeArtifactFile_refusesAnUnsafeFilename() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Atomic"), &error));
    const QStringList unsafe_names{QStringLiteral("   "),
                                   QStringLiteral(" .. "),
                                   QStringLiteral("report.txt."),
                                   QStringLiteral("report.txt "),
                                   QStringLiteral("CON"),
                                   QStringLiteral("nul.txt"),
                                   QStringLiteral("Com1.log"),
                                   QStringLiteral("lpt9"),
                                   QStringLiteral("notes.txt:hidden")};
    for (const QString& name : unsafe_names) {
        error.clear();
        QVERIFY(
            store.writeArtifactFile(QStringLiteral("downloads"), name, "bytes", &error).isEmpty());
        QCOMPARE(error, QStringLiteral("Artifact write filename is unsafe: %1").arg(name));
    }
    const QString downloads = store.artifactSubdir(QStringLiteral("downloads"), &error);
    QVERIFY2(!downloads.isEmpty(), qPrintable(error));
    QVERIFY(QDir(downloads).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System |
                                    QDir::NoDotAndDotDot));
}

// The session folder is a required component of the artifact pin: a session folder that has gone
// (pruned, or removed by hand) is not made again by a late artifact write.
void AiConversationStoreTests::writeArtifactFile_doesNotRecreateAMissingSessionFolder() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Gone"), &error));
    const QString session_path = store.currentSessionInfo().path;
    QVERIFY(QDir(session_path).removeRecursively());

    const QString path = store.writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("late.txt"), QByteArray("late"), &error);

    QVERIFY(path.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("Could not hold required AI store directory")),
             qPrintable(error));
    QVERIFY(!QFileInfo::exists(session_path));
}

// The pin's root is held with app_paths::holdFolder, never followed: a sessions root swapped for a
// junction to a folder holding a look-alike session folder is refused, and nothing lands there.
void AiConversationStoreTests::writeArtifactFile_refusesARootSwappedForAJunction() {
    QTemporaryDir temp;
    QTemporaryDir outside;
    QVERIFY(temp.isValid());
    QVERIFY(outside.isValid());
    QVERIFY(sak::test::createCanary(outside.path(), kCanaryName, kCanaryBytes));
    const QString root = QDir(temp.path()).filePath(QStringLiteral("ai_sessions"));
    QVERIFY(QDir().mkpath(root));
    sak::ai::ConversationStore store(root);
    QString error;
    QVERIFY2(store.startSession(QStringLiteral("Swapped root"), &error), qPrintable(error));
    const QString id = store.currentSessionId();
    QVERIFY(QDir().mkpath(QDir(outside.path()).filePath(id)));
    QVERIFY(QDir(temp.path())
                .rename(QStringLiteral("ai_sessions"), QStringLiteral("ai_sessions_original")));
    QVERIFY(sak::test::createJunction(QDir::toNativeSeparators(root), outside.path()));

    const QString path = store.writeArtifactFile(
        QStringLiteral("downloads"), QStringLiteral("late.txt"), QByteArray("late"), &error);

    QVERIFY(path.isEmpty());
    QVERIFY2(error.contains(kLinkRefusal), qPrintable(error));
    QVERIFY(QDir(QDir(outside.path()).filePath(id))
                .isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot));
    QVERIFY(sak::test::canaryIntact(outside.path(), kCanaryName, kCanaryBytes));
    const QString native_root = QDir::toNativeSeparators(root);
    QVERIFY(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(native_root.utf16())) != 0);
}

void AiConversationStoreTests::copyArtifactFile_copiesAndRefusesAnExistingName() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Copies"), &error));
    const QString source = temp.filePath(QStringLiteral("source.txt"));
    QVERIFY(writeBytes(source, QByteArray("first")));
    const QString subdir = QStringLiteral("imports");
    const QString name = QStringLiteral("copy.txt");

    const QString copied = store.copyArtifactFile(subdir, name, source, &error);
    QVERIFY2(!copied.isEmpty(), qPrintable(error));
    QCOMPARE(copied,
             store.currentSessionInfo().path +
                 QStringLiteral("/artifacts/Copies/imports/copy.txt"));
    QVERIFY(writeBytes(source, QByteArray("second")));
    QVERIFY(store.copyArtifactFile(subdir, name, source, &error).isEmpty());
    QVERIFY2(error.contains(QStringLiteral("Could not copy artifact")), qPrintable(error));

    QFile file(copied);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("first"));
    QCOMPARE(QDir(QFileInfo(copied).absolutePath())
                 .entryList(QDir::Files | QDir::Hidden | QDir::System | QDir::Dirs |
                            QDir::NoDotAndDotDot),
             QStringList{QStringLiteral("copy.txt")});
}

// no_follow::copyFileInto (CopyFileExW) reads through a file symbolic link at its source; the
// artifact copy refuses one first, so the canary's bytes are never copied into the session.
void AiConversationStoreTests::copyArtifactFile_refusesALinkedSource() {
    QTemporaryDir temp;
    QTemporaryDir outside;
    QVERIFY(temp.isValid());
    QVERIFY(outside.isValid());
    QVERIFY(sak::test::createCanary(outside.path(), kCanaryName, kCanaryBytes));
    const QString source = temp.filePath(QStringLiteral("linked_source.txt"));
    if (!sak::test::createFileSymlink(source, QDir(outside.path()).filePath(kCanaryName))) {
        QSKIP("creating a file symbolic link needs Developer Mode or an elevated run");
    }
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Copies"), &error));
    const QString subdir = QStringLiteral("imports");

    QVERIFY(store.copyArtifactFile(subdir, QStringLiteral("copy.txt"), source, &error).isEmpty());

    QCOMPARE(
        error,
        QStringLiteral("Refusing artifact source that is not an ordinary file: %1").arg(source));
    const QString imports = store.artifactSubdir(subdir, &error);
    QVERIFY2(!imports.isEmpty(), qPrintable(error));
    QVERIFY(QDir(imports).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System |
                                  QDir::NoDotAndDotDot));
    QVERIFY(sak::test::canaryIntact(outside.path(), kCanaryName, kCanaryBytes));
    QVERIFY(sak::no_follow::entryKind(source) == sak::no_follow::EntryKind::Link);
}

void AiConversationStoreTests::artifactWriters_requireActiveSession() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;

    QVERIFY(store
                .writeArtifactFile(
                    QStringLiteral("reports"), QStringLiteral("report.txt"), "data", &error)
                .isEmpty());
    QCOMPARE(error, QStringLiteral("No active AI session for artifact write"));

    const QString source_path = temp.filePath(QStringLiteral("source.txt"));
    QFile source(source_path);
    QVERIFY(source.open(QIODevice::WriteOnly));
    QCOMPARE(source.write("source"), qint64{6});
    source.close();
    QVERIFY(store
                .copyArtifactFile(
                    QStringLiteral("reports"), QStringLiteral("copy.txt"), source_path, &error)
                .isEmpty());
    QCOMPARE(error, QStringLiteral("No active AI session for artifact copy"));
}

void AiConversationStoreTests::writeCommandLog_usesAtomicArtifactWriter() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Logs"), &error));

    const QString path = store.writeCommandLog(
        QStringLiteral("cmd_001"), QStringLiteral("stdout"), QByteArray("output"), &error);

    QVERIFY2(path.endsWith(QStringLiteral("/logs/cmd_001_stdout.txt")), qPrintable(error));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("output"));
}

void AiConversationStoreTests::renameSession_updatesTitleAndArtifactRoot() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Old"), &error));
    const QString old_log =
        store.artifactPath(QStringLiteral("logs"), QStringLiteral("before.txt"), &error);
    QVERIFY2(!old_log.isEmpty(), qPrintable(error));
    QFile old_file(old_log);
    QVERIFY(old_file.open(QIODevice::WriteOnly | QIODevice::Text));
    old_file.write("before");
    old_file.close();

    QVERIFY(store.renameCurrentSession(QStringLiteral("Drive Check / SSD"), &error));
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("Drive Check / SSD"));
    // currentSessionInfo() is the IN-MEMORY record, updated before anything is persisted, so
    // the compare above cannot see the persistence half of the rename. The session picker
    // rebuilds itself from the manifest, so a rename that never reaches disk shows the OLD title
    // again after a restart. Both stamps are pinned as well: a rename is the only point where
    // created_at and updated_at diverge, so a swapped write is invisible everywhere else.
    const auto persisted = store.listSessions();
    QCOMPARE(persisted.size(), 1);
    QCOMPARE(persisted.first().title, QStringLiteral("Drive Check / SSD"));
    QCOMPARE(persisted.first().created_at, store.currentSessionInfo().created_at);
    QCOMPARE(persisted.first().updated_at, store.currentSessionInfo().updated_at);

    const QString root = store.artifactRootDirectory(&error);
    QVERIFY2(!root.isEmpty(), qPrintable(error));
    QVERIFY(root.endsWith(QStringLiteral("/artifacts/Drive Check _ SSD")));
    QVERIFY(QDir(root).exists());
    QVERIFY(QFile::exists(QDir(root).filePath(QStringLiteral("logs/before.txt"))));
}

namespace {

/// Make writeManifest fail for a session by putting a DIRECTORY where its manifest file goes.
/// QSaveFile cannot create a file over a directory, and this needs no fault-injection seam in
/// production code -- the filesystem does it.
[[nodiscard]] bool blockManifestWrites(const QString& session_path) {
    const QString manifest = QDir(session_path).filePath(QStringLiteral("manifest.json"));
    QFile::remove(manifest);
    return QDir().mkpath(manifest);
}

/// Read a file whole, returning an empty array if it cannot be opened. Used to assert that an
/// artifact still holds its BYTES after a rollback, which QFile::exists alone cannot tell you.
[[nodiscard]] QByteArray readFileContents(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

}  // namespace

void AiConversationStoreTests::renameSession_rollsBackTheArtifactMoveWhenTheManifestFails() {
    // The artifact directory is MOVED BEFORE the manifest is written, and readers derive that
    // directory from the CURRENT title. So a manifest write that fails after the move used to
    // leave the manifest naming the old title while every artifact sat under the new one --
    // reachable by nothing, with the rename reported as a plain failure.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Old"), &error));
    const QString session_path = store.currentSessionInfo().path;

    const QString log =
        store.artifactPath(QStringLiteral("logs"), QStringLiteral("before.txt"), &error);
    QVERIFY2(!log.isEmpty(), qPrintable(error));
    QFile f(log);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("before");
    f.close();

    QVERIFY(blockManifestWrites(session_path));

    error.clear();
    QVERIFY2(!store.renameCurrentSession(QStringLiteral("New"), &error),
             "a rename whose manifest cannot be written must fail");
    QVERIFY(!error.isEmpty());

    // THE IN-MEMORY RECORD IS RESTORED: the store must not claim a title it did not persist.
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("Old"));

    // AND THE DIRECTORY MOVE IS UNDONE, which is the half that loses data. Read the artifact back
    // rather than only asking whether the path exists: a rollback that recreated an empty tree
    // would satisfy an existence check while having lost the very bytes this guard protects.
    const QString artifacts = QDir(session_path).filePath(QStringLiteral("artifacts"));
    const QString restored = QDir(artifacts).filePath(QStringLiteral("Old/logs/before.txt"));
    QVERIFY2(QFile::exists(restored),
             qPrintable(QDir(artifacts).entryList(QDir::Dirs | QDir::NoDotAndDotDot).join(',')));
    QCOMPARE(readFileContents(restored), QByteArrayLiteral("before"));
    QVERIFY(!QDir(QDir(artifacts).filePath(QStringLiteral("New"))).exists());

    // NON-VACUITY: with manifest writes working again the SAME rename succeeds and does move the
    // directory, so the assertions above pin the rollback and not a rename that never happened.
    QVERIFY(QDir(QDir(session_path).filePath(QStringLiteral("manifest.json"))).removeRecursively());
    error.clear();
    QVERIFY2(store.renameCurrentSession(QStringLiteral("New"), &error), qPrintable(error));
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("New"));
    QVERIFY(QFile::exists(QDir(artifacts).filePath(QStringLiteral("New/logs/before.txt"))));
}

void AiConversationStoreTests::renameSession_refusesExistingArtifactDestination() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Old"), &error));
    const QString session_path = store.currentSessionInfo().path;

    const QString log =
        store.artifactPath(QStringLiteral("logs"), QStringLiteral("before.txt"), &error);
    QVERIFY2(!log.isEmpty(), qPrintable(error));
    QFile f(log);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("before");
    f.close();

    // A pre-existing destination can contain unrelated prior artifacts. Merging into it is
    // irreversible and can partially move files before a later failure, so refuse before moving
    // anything.
    const QString artifacts = QDir(session_path).filePath(QStringLiteral("artifacts"));
    QVERIFY(QDir().mkpath(QDir(artifacts).filePath(QStringLiteral("New/other"))));

    error.clear();
    QVERIFY(!store.renameCurrentSession(QStringLiteral("New"), &error));
    QCOMPARE(error,
             QStringLiteral("Artifact destination already exists; refusing merge: %1")
                 .arg(QDir(artifacts).filePath(QStringLiteral("New"))));
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("Old"));
    QCOMPARE(readFileContents(QDir(artifacts).filePath(QStringLiteral("Old/logs/before.txt"))),
             QByteArrayLiteral("before"));
    QVERIFY(!QFileInfo::exists(QDir(artifacts).filePath(QStringLiteral("New/logs/before.txt"))));
    QVERIFY(QDir(QDir(artifacts).filePath(QStringLiteral("New/other"))).exists());
}

void AiConversationStoreTests::renameSession_doesNotCopyWhenExactMoveFails() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Move Source"), &error));
    const QString source_root = store.artifactRootDirectory(&error);
    QVERIFY2(!source_root.isEmpty(), qPrintable(error));
    const QString source_file = QDir(source_root).filePath(QStringLiteral("locked.txt"));
    QFile file(source_file);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("do not duplicate"), static_cast<qint64>(16));
    file.close();

    const QString destination_root =
        QDir(QFileInfo(source_root).absolutePath()).filePath(QStringLiteral("Move Destination"));
    QVERIFY(QDir().mkpath(destination_root));
    const HANDLE lock = CreateFileW(reinterpret_cast<LPCWSTR>(source_file.utf16()),
                                    GENERIC_READ,
                                    FILE_SHARE_READ,
                                    nullptr,
                                    OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL,
                                    nullptr);
    QVERIFY(lock != INVALID_HANDLE_VALUE);

    QVERIFY(!store.renameCurrentSession(QStringLiteral("Move Destination"), &error));
    CloseHandle(lock);
    QVERIFY2(!QFileInfo::exists(QDir(destination_root).filePath(QStringLiteral("locked.txt"))),
             qPrintable(error));
    QVERIFY(QFileInfo::exists(source_file));
}

void AiConversationStoreTests::renameSession_heldArtifactReportsTheWindowsError() {
    // Another process holding a file inside the artifact folder (without delete sharing) makes
    // Windows refuse the folder rename. The rename must fail cleanly -- title and folder
    // unchanged -- and say which Windows status refused it, then succeed once the handle closes.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Held"), &error));
    const QString held_root = store.artifactRootDirectory(&error);
    QVERIFY2(!held_root.isEmpty(), qPrintable(error));
    const QString held_file = QDir(held_root).filePath(QStringLiteral("open.txt"));
    QFile file(held_file);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("held"), static_cast<qint64>(4));
    file.close();
    const HANDLE hold = CreateFileW(reinterpret_cast<LPCWSTR>(held_file.utf16()),
                                    GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr,
                                    OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL,
                                    nullptr);
    QVERIFY(hold != INVALID_HANDLE_VALUE);

    error.clear();
    const bool renamed_while_held = store.renameCurrentSession(QStringLiteral("Released"), &error);
    CloseHandle(hold);
    QVERIFY(!renamed_while_held);
    // The rename goes through sak::no_follow (F-L4-1), which names the NT status or Windows error
    // that refused it.
    QVERIFY2(error.contains(QStringLiteral("Could not rename artifact directory")) &&
                 (error.contains(QStringLiteral("NT status 0x")) ||
                  error.contains(QStringLiteral("Windows error "))),
             qPrintable(error));
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("Held"));
    QVERIFY(QFileInfo::exists(held_file));

    QVERIFY2(store.renameCurrentSession(QStringLiteral("Released"), &error), qPrintable(error));
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("Released"));
}

void AiConversationStoreTests::startSession_doesNotPresentASessionThatFailedToPersist() {
    // The manifest is what makes a session exist: listSessions and openSession both read it. So
    // a startSession whose manifest write fails must not leave the new id as the current session
    // -- the caller would hold a currentSessionId() no reader can find, and the panel's failure
    // path returns WITHOUT clearing it, so every later append targets a non-session directory.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("First"), &error));
    const QString first_id = store.currentSessionInfo().id;
    QVERIFY(!first_id.isEmpty());

    bool manifest_blocked = false;
    sak::ai::ConversationStore::setBeforeManifestWriteHookForTesting(
        [&](const QString& path) { manifest_blocked = QDir().mkpath(path); });

    error.clear();
    const bool started = store.startSession(QStringLiteral("Second"), &error);

    sak::ai::ConversationStore::setBeforeManifestWriteHookForTesting({});
    QVERIFY(manifest_blocked);
    QVERIFY(!started);
    // The failed session is NOT presented: the previous session is still the current one.
    QCOMPARE(store.currentSessionInfo().id, first_id);
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("First"));
}

void AiConversationStoreTests::caseOnlyRename_preservesArtifacts() {
    // P08-02: a case-only title change ("Foo" -> "foo") maps to the same physical
    // artifact directory on a case-insensitive filesystem; the rename must not
    // merge-then-delete that shared directory and destroy the artifacts.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Foo"), &error));
    const QString log =
        store.artifactPath(QStringLiteral("logs"), QStringLiteral("keep.txt"), &error);
    QVERIFY2(!log.isEmpty(), qPrintable(error));
    QFile file(log);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("keep");
    file.close();

    QVERIFY2(store.renameCurrentSession(QStringLiteral("foo"), &error), qPrintable(error));
    QCOMPARE(store.currentSessionInfo().title, QStringLiteral("foo"));

    const QString root = store.artifactRootDirectory(&error);
    QVERIFY2(!root.isEmpty(), qPrintable(error));
    QVERIFY(QFile::exists(QDir(root).filePath(QStringLiteral("logs/keep.txt"))));
}

void AiConversationStoreTests::memoryFile_appendsEntries() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Memory"), &error));
    QVERIFY(store.appendMemoryEntry(QStringLiteral("User"),
                                    QStringLiteral("Request"),
                                    QStringLiteral("check my drive"),
                                    &error));
    QVERIFY(store.appendMemoryEntry(QStringLiteral("Assistant"),
                                    QStringLiteral("Finding"),
                                    QStringLiteral("SMART OK"),
                                    &error));
    const QString memory = store.memoryText(16'000, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    // Entries are APPENDED in order, each under its own "<iso> - <kind> - <title>" heading:
    // membership alone survives a store that prepends, or that drops the kind/title heading and
    // leaves the two bodies run together with no attribution.
    const qsizetype first_at = memory.indexOf(QStringLiteral(" - User - Request\ncheck my drive"));
    const qsizetype second_at = memory.indexOf(QStringLiteral(" - Assistant - Finding\nSMART OK"));
    QVERIFY(first_at >= 0);
    QVERIFY(second_at > first_at);

    // The cap is memoryText's whole contract for the prompt builder -- keep the NEWEST max_chars
    // and announce the omission, so a memory file allowed to grow cannot flood the context
    // window -- and no call anywhere in this file gets near it: every one passes 16'000 against
    // a few hundred characters, which coverage confirms leaves that arm never taken. Deleting
    // the cap outright stayed green.
    const QString capped = store.memoryText(40, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(capped.startsWith(QStringLiteral("[older working memory omitted]")));
    QVERIFY(capped.size() < memory.size());
    // The NEWEST entry survives and the OLDEST content is what gets dropped -- a left() instead
    // of a right() would keep the marker but lose this and keep the file header.
    QVERIFY(capped.contains(QStringLiteral("SMART OK")));
    QVERIFY(!capped.contains(QStringLiteral("check my drive")));
    QVERIFY(!capped.contains(QStringLiteral("# Session Working Memory")));
}

void AiConversationStoreTests::memoryFile_initializesStructuredSections() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Memory Sections"), &error));
    QVERIFY(store.appendMemoryEntry(QStringLiteral("User"),
                                    QStringLiteral("Request"),
                                    QStringLiteral("install firefox"),
                                    &error));

    const QString memory = store.memoryText(16'000, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    // The header is a fixed literal and this file was just initialized from it, so the whole
    // prefix is knowable byte-for-byte. Six contains() calls pinned neither the section ORDER
    // nor the "- _none_" placeholders that tell the model a section is empty rather than
    // missing -- reordering the literal, or dropping every placeholder body, stayed green.
    const QString expected_header = QStringLiteral(
        "# Session Working Memory\n\n"
        "## Pinned Facts\n- _none_\n\n"
        "## Current Task\n- _none_\n\n"
        "## Decisions\n- _none_\n\n"
        "## Open Questions\n- _none_\n\n"
        "## Artifacts\n- _none_\n\n"
        "## Resolved History\n\n");
    QVERIFY2(memory.startsWith(expected_header), qPrintable(memory.left(400)));
    // The appended entry lands under Resolved History, i.e. after the entire header.
    const qsizetype entry_at = memory.indexOf(QStringLiteral(" - User - Request\ninstall firefox"));
    QVERIFY(entry_at >= expected_header.size());
}

namespace {

// All SIX sections must survive the trim, in memorySectionNames() order, each with its body.
// "Decisions" and "Artifacts" were entirely unchecked, so a compactor that dropped them --
// losing exactly the record of what was already decided and produced -- stayed green.
// Returns the offset of "## Resolved History", which the caller needs to place the marker.
qsizetype verifyMemorySectionsInOrder(const QString& text) {
    const qsizetype pinned_at = text.indexOf(QStringLiteral("## Pinned Facts"));
    const qsizetype task_at = text.indexOf(QStringLiteral("## Current Task"));
    const qsizetype decisions_at = text.indexOf(QStringLiteral("## Decisions"));
    const qsizetype questions_at = text.indexOf(QStringLiteral("## Open Questions"));
    const qsizetype artifacts_at = text.indexOf(QStringLiteral("## Artifacts"));
    const qsizetype resolved_at = text.indexOf(QStringLiteral("## Resolved History"));
    [&] {
        QVERIFY(pinned_at >= 0);
        QVERIFY(task_at > pinned_at);
        QVERIFY(decisions_at > task_at);
        QVERIFY(questions_at > decisions_at);
        QVERIFY(artifacts_at > questions_at);
        QVERIFY(resolved_at > artifacts_at);
    }();
    return resolved_at;
}

}  // namespace

void AiConversationStoreTests::memoryFile_trimPreservesStructuredSections() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Memory Trim"), &error));

    QStringList history;
    for (int i = 0; i < 9000; ++i) {
        history << QStringLiteral(
                       "## 2026-05-13T00:%1:00Z - Tool - Log\n"
                       "resolved detail %1 with a lot of repeated diagnostic text")
                       .arg(i, 2, 10, QLatin1Char('0'));
    }
    const QString memory = QStringLiteral(
                               "# Session Working Memory\n\n"
                               "## Pinned Facts\n"
                               "- Preserve Randy's package preference.\n\n"
                               "## Current Task\n"
                               "- Build the offline installer bundle.\n\n"
                               "## Decisions\n"
                               "- Use SAK built-in downloader first.\n\n"
                               "## Open Questions\n"
                               "- Confirm destination drive.\n\n"
                               "## Artifacts\n"
                               "- reports/session.md\n\n"
                               "## Resolved History\n\n%1\n")
                               .arg(history.join(QStringLiteral("\n\n")));

    QFile file(store.currentSessionInfo().path + QStringLiteral("/memory.md"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
    file.write(memory.toUtf8());
    file.close();
    QVERIFY(QFileInfo(file.fileName()).size() > 256 * 1024);

    QVERIFY(store.appendMemoryEntry(QStringLiteral("Assistant"),
                                    QStringLiteral("Latest"),
                                    QStringLiteral("Latest preserved finding"),
                                    &error));
    QFile trimmed(file.fileName());
    QVERIFY(trimmed.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString text = QString::fromUtf8(trimmed.readAll());
    trimmed.close();

    QVERIFY2(error.isEmpty(), qPrintable(error));
    const qsizetype resolved_at = verifyMemorySectionsInOrder(text);
    QVERIFY(text.contains(QStringLiteral("Preserve Randy's package preference")));
    QVERIFY(text.contains(QStringLiteral("Build the offline installer bundle")));
    QVERIFY(text.contains(QStringLiteral("Use SAK built-in downloader first")));
    QVERIFY(text.contains(QStringLiteral("Confirm destination drive")));
    QVERIFY(text.contains(QStringLiteral("reports/session.md")));
    // The compaction marker belongs to Resolved History (the only oversized section), and
    // compaction keeps the NEWEST history while dropping the oldest.
    QVERIFY(text.indexOf(QStringLiteral("[older section content compacted by SAK]")) > resolved_at);
    QVERIFY(!text.contains(QStringLiteral("resolved detail 00 with")));
    QVERIFY(text.contains(QStringLiteral("resolved detail 8999 with")));
    QVERIFY(text.contains(QStringLiteral("Latest preserved finding")));
    QVERIFY(QFileInfo(file.fileName()).size() <= 256 * 1024);
}

void AiConversationStoreTests::searchSessions_findsTranscriptAndCommandRawLogs() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Spyware scan QA"), &error));
    QVERIFY(store.appendTranscript(
        QStringLiteral("You"), QStringLiteral("Run SUPERAntiSpyware scan"), {}, &error));
    QVERIFY(store.appendCommand(QStringLiteral("Get-Process SUPERAntiSpyware"),
                                QJsonObject{{QStringLiteral("success"), false},
                                            {QStringLiteral("error_message"),
                                             QStringLiteral("health_suppressed")}},
                                &error));

    const auto results = store.searchSessions(QStringLiteral("SUPERAntiSpyware"), 10, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    // Exactly two hits: one from each authoritative raw log.
    QCOMPARE(results.size(), 2);
    // Both snippets are fully determined and each query term occurs exactly once.
    const auto transcript_hit = std::find_if(results.cbegin(), results.cend(), [](const auto& hit) {
        return hit.source == QStringLiteral("transcript");
    });
    QVERIFY(transcript_hit != results.cend());
    QCOMPARE(transcript_hit->snippet, QStringLiteral("You Run SUPERAntiSpyware scan"));
    QCOMPARE(transcript_hit->score, 1);
    QCOMPARE(transcript_hit->session.id, store.currentSessionId());
    const auto command_hit = std::find_if(results.cbegin(), results.cend(), [](const auto& hit) {
        return hit.source == QStringLiteral("command");
    });
    QVERIFY(command_hit != results.cend());
    QCOMPARE(command_hit->snippet,
             QStringLiteral("Get-Process SUPERAntiSpyware "
                            "{\"error_message\":\"health_suppressed\",\"success\":false}"));
    QCOMPARE(command_hit->score, 1);
    QCOMPARE(command_hit->session.id, store.currentSessionId());
    QVERIFY(std::any_of(results.cbegin(), results.cend(), [](const auto& hit) {
        return hit.source == QStringLiteral("transcript") &&
               hit.snippet.contains(QStringLiteral("SUPERAntiSpyware"));
    }));
    QVERIFY(std::any_of(results.cbegin(), results.cend(), [](const auto& hit) {
        return hit.source == QStringLiteral("command") &&
               hit.snippet.contains(QStringLiteral("SUPERAntiSpyware"));
    }));
}

void AiConversationStoreTests::appendCommand_redactsSecretsInPersistedRecord() {
    // P08-20 / P08-21: command records must not persist raw credentials.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Secrets"), &error));

    const QString secret = QStringLiteral("ctx7") + QStringLiteral("s") +
                           QStringLiteral("k-fc513191-580d-40c0-b244-17ea71f182b9");
    QVERIFY(store.appendCommand(QStringLiteral("Invoke-RestMethod -Headers @{ Authorization = '") +
                                    secret + QStringLiteral("' }"),
                                QJsonObject{{QStringLiteral("success"), true}},
                                &error));

    QFile commands(store.currentSessionInfo().path + QStringLiteral("/commands.jsonl"));
    QVERIFY(commands.open(QIODevice::ReadOnly | QIODevice::Text));
    const QByteArray commands_bytes = commands.readAll();
    QVERIFY(!QString::fromUtf8(commands_bytes).contains(secret));
    // Not merely "the secret is gone": the record must persist the EXACT redacted form, so a
    // command that was dropped, blanked or wholly replaced cannot pass for redaction.
    //
    // The header VALUE goes whole, because `Authorization` names a secret (keyNamesASecret).
    // This used to pin '[redacted-context7-key]': only the vendor-key rule fired here, so the same
    // header carrying a Basic credential or any non-vendor token was persisted in clear.
    const QString redacted =
        QStringLiteral("Invoke-RestMethod -Headers @{ Authorization=[redacted] }");
    const QJsonObject record = QJsonDocument::fromJson(commands_bytes.trimmed()).object();
    QCOMPARE(record.value(QStringLiteral("command")).toString(), redacted);
    QVERIFY(record.value(QStringLiteral("result"))
                .toObject()
                .value(QStringLiteral("success"))
                .toBool());
    const auto hits = store.searchSessions(QStringLiteral("Authorization=[redacted]"), 10, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(hits.size(), 1);
    QCOMPARE(hits.first().source, QStringLiteral("command"));
}

void AiConversationStoreTests::appendCommand_redactsSecretsInTheResultToo() {
    // ONLY THE COMMAND USED TO BE REDACTED. `result` is the tool result -- the captured
    // stdout/stderr of the command -- and it was written verbatim into the command log. A token
    // echoed by a command landed unredacted in durable session data.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Result secrets"), &error));

    const QString echoed_token = QStringLiteral("ab+cd/efGHIJ0123+/xyz==");
    QJsonObject nested;
    nested[QStringLiteral("stdout")] = QStringLiteral("Authorization: Bearer ") + echoed_token;
    nested[QStringLiteral("exit_code")] = 0;
    QJsonObject result;
    result[QStringLiteral("success")] = true;
    result[QStringLiteral("detail")] = nested;
    result[QStringLiteral("password")] = QStringLiteral("hunter2value");

    QVERIFY(store.appendCommand(QStringLiteral("run the thing"), result, &error));

    const QString session_path = store.currentSessionInfo().path;
    QFile persisted(session_path + QStringLiteral("/commands.jsonl"));
    QVERIFY(persisted.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString persisted_text = QString::fromUtf8(persisted.readAll());
    QVERIFY(!persisted_text.contains(echoed_token));
    QVERIFY(!persisted_text.contains(QStringLiteral("hunter2value")));

    // The record must remain a usable RECORD, not just a scrubbed one: the redaction is a tree
    // walk precisely so the document still parses and its non-secret fields survive.
    QFile commands(session_path + QStringLiteral("/commands.jsonl"));
    QVERIFY(commands.open(QIODevice::ReadOnly | QIODevice::Text));
    const QJsonObject record = QJsonDocument::fromJson(commands.readAll().trimmed()).object();
    const QJsonObject stored_result = record.value(QStringLiteral("result")).toObject();
    QVERIFY(stored_result.value(QStringLiteral("success")).toBool());
    QCOMPARE(stored_result.value(QStringLiteral("password")).toString(),
             QStringLiteral("[redacted]"));
    QCOMPARE(
        stored_result.value(QStringLiteral("detail")).toObject().value(QStringLiteral("exit_code")),
        QJsonValue(0));
}

void AiConversationStoreTests::appendTranscript_redactsTextAndMetadataAtPersistenceBoundary() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Transcript Secrets"), &error));

    const QString secret = QStringLiteral("ctx7") + QStringLiteral("sk-") +
                           QStringLiteral("fc513191-580d-40c0-b244-17ea71f182b9");
    QVERIFY(store.appendTranscript(QStringLiteral("Tool Result ") + secret,
                                   QStringLiteral("configured ") + secret,
                                   QJsonObject{{QStringLiteral("api_key"), secret}},
                                   &error));

    QFile transcript(store.currentSessionInfo().path + QStringLiteral("/transcript.jsonl"));
    QVERIFY(transcript.open(QIODevice::ReadOnly | QIODevice::Text));
    const QJsonObject record = QJsonDocument::fromJson(transcript.readLine().trimmed()).object();
    QCOMPARE(record.value(QStringLiteral("role")).toString(),
             QStringLiteral("Tool Result [redacted-context7-key]"));
    QCOMPARE(record.value(QStringLiteral("text")).toString(),
             QStringLiteral("configured [redacted-context7-key]"));
    QCOMPARE(record.value(QStringLiteral("metadata"))
                 .toObject()
                 .value(QStringLiteral("api_key"))
                 .toString(),
             QStringLiteral("[redacted]"));

    const auto hits = store.searchSessions(QStringLiteral("redacted-context7-key"), 10, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(hits.size(), 1);
    QCOMPARE(hits.first().source, QStringLiteral("transcript"));
}

void AiConversationStoreTests::transcriptAndCommandPersistenceHaveNoDerivedIndexFallback() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Raw Search Authority"), &error));
    QVERIFY(store.appendTranscript(QStringLiteral("You"), QStringLiteral("find raw"), {}, &error));
    QVERIFY(store.appendCommand(
        QStringLiteral("Get-Raw"), QJsonObject{{QStringLiteral("success"), true}}, &error));

    const QString index_path = store.currentSessionInfo().path +
                               QStringLiteral("/search_index.jsonl");
    const QString marker_path = store.currentSessionInfo().path +
                                QStringLiteral("/search_index.incomplete");
    QVERIFY(!QFileInfo::exists(index_path));
    QVERIFY(!QFileInfo::exists(marker_path));

    const auto results = store.searchSessions(QStringLiteral("raw"), 10, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(results.size(), 3);
}

void AiConversationStoreTests::appendTranscript_rejectsProjectedFileCap() {
    constexpr qint64 kTranscriptFileCapBytes = 32LL * 1024LL * 1024LL;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Transcript Cap"), &error));
    const QString path = store.currentSessionInfo().path + QStringLiteral("/transcript.jsonl");
    QFile transcript(path);
    QVERIFY(transcript.open(QIODevice::WriteOnly));
    QVERIFY(transcript.resize(kTranscriptFileCapBytes));
    transcript.close();

    QVERIFY(!store.appendTranscript(
        QStringLiteral("You"), QStringLiteral("must not cross cap"), {}, &error));
    QCOMPARE(error, QStringLiteral("transcript.jsonl exceeds the 33554432-byte file cap"));
    QCOMPARE(QFileInfo(path).size(), kTranscriptFileCapBytes);
}

void AiConversationStoreTests::memoryFile_trimActuallyGetsUnderTheCapForNonAsciiMemory() {
    // THE CAP IS BYTES, THE BUDGET WAS SPENT IN CHARACTERS. trimMemory compares
    // QFileInfo::size() -- bytes on disk -- against 256 KiB, then trimmed to a QString length
    // budget, and QString counts UTF-16 code units. For non-ASCII memory the two units disagree
    // badly: 192 Ki CHARACTERS of CJK is ~576 KiB of UTF-8, so the trim "succeeded" and left the
    // file FAR ABOVE the cap it exists to enforce -- and every later call trimmed to the same
    // oversized result, so it never converged.
    //
    // The existing trim test uses ASCII, where one character is one byte and the bug is
    // invisible. This one is deliberately non-ASCII.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Memory Trim Wide"), &error));

    // Three bytes per character in UTF-8, one QString character each.
    const QString wide_line = QString(200, QChar(0x6F22));  // CJK ideograph
    QStringList history;
    history.reserve(3000);
    for (int i = 0; i < 3000; ++i) {
        history << QStringLiteral("## entry %1\n%2").arg(i).arg(wide_line);
    }
    const QString memory = QStringLiteral(
                               "# Session Working Memory\n\n"
                               "## Pinned Facts\n- keep this\n\n"
                               "## Current Task\n- keep this too\n\n"
                               "## Decisions\n- decided\n\n"
                               "## Open Questions\n- asked\n\n"
                               "## Artifacts\n- reports/session.md\n\n"
                               "## Resolved History\n\n%1\n")
                               .arg(history.join(QStringLiteral("\n\n")));

    QFile file(store.currentSessionInfo().path + QStringLiteral("/memory.md"));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
    file.write(memory.toUtf8());
    file.close();

    constexpr qint64 kMaxMemoryBytes = 256LL * 1024LL;
    const qint64 before = QFileInfo(file.fileName()).size();
    QVERIFY2(before > kMaxMemoryBytes, qPrintable(QString::number(before)));

    QVERIFY(store.appendMemoryEntry(QStringLiteral("Assistant"),
                                    QStringLiteral("Latest"),
                                    QStringLiteral("Latest preserved finding"),
                                    &error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    // THE POINT: the file is actually under the cap afterwards, measured the same way the cap is.
    const qint64 after = QFileInfo(file.fileName()).size();
    QVERIFY2(after <= kMaxMemoryBytes,
             qPrintable(
                 QStringLiteral("trimmed to %1 bytes, cap is %2").arg(after).arg(kMaxMemoryBytes)));

    QFile trimmed(file.fileName());
    QVERIFY(trimmed.open(QIODevice::ReadOnly | QIODevice::Text));
    const QByteArray raw = trimmed.readAll();
    const QString text = QString::fromUtf8(raw);
    // Structure survives, and the newest entry is kept.
    static_cast<void>(verifyMemorySectionsInOrder(text));
    QVERIFY(text.contains(QStringLiteral("keep this")));
    QVERIFY(text.contains(QStringLiteral("Latest preserved finding")));
    // Truncation landed on a character boundary: a split UTF-8 sequence would decode to U+FFFD.
    QVERIFY2(!text.contains(QChar(0xFFFD)), "trim split a multi-byte character");
    QCOMPARE(text.toUtf8(), raw);
}

void AiConversationStoreTests::memoryFile_refusesUnboundedExternalContent() {
    constexpr qint64 kRecoveryReadCapBytes = 4LL * 1024LL * 1024LL;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Tampered Memory"), &error));

    const QString path = store.currentSessionInfo().path + QStringLiteral("/memory.md");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(kRecoveryReadCapBytes + 1));
    file.close();

    QCOMPARE(store.memoryText(16'000, &error), QString());
    QCOMPARE(
        error,
        QStringLiteral("Memory file exceeds the 4194304-byte recovery read cap: %1").arg(path));
    error.clear();
    QVERIFY(!store.appendMemoryEntry(QStringLiteral("User"),
                                     QStringLiteral("Request"),
                                     QStringLiteral("must not read attacker-sized content"),
                                     &error));
    QCOMPARE(
        error,
        QStringLiteral("Memory file exceeds the 4194304-byte recovery read cap: %1").arg(path));
    QCOMPARE(QFileInfo(path).size(), kRecoveryReadCapBytes + 1);
}

void AiConversationStoreTests::searchRejectsMalformedRawLogWithoutPartialResults() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Raw integrity"), &error));

    QVERIFY(store.appendTranscript(QStringLiteral("assistant"),
                                   QStringLiteral("SUPERAntiSpyware quick scan finished"),
                                   QJsonObject{},
                                   &error));
    QFile transcript(store.currentSessionInfo().path + QStringLiteral("/transcript.jsonl"));
    QVERIFY(transcript.open(QIODevice::Append));
    QCOMPARE(transcript.write("not json\n"), static_cast<qint64>(9));
    transcript.close();
    const auto hits = store.searchSessions(QStringLiteral("SUPERAntiSpyware"), 10, &error);
    QVERIFY(hits.isEmpty());
    QCOMPARE(error, QStringLiteral("Transcript line 2 is not a valid JSON object"));
}

void AiConversationStoreTests::artifactSubdir_confinesSubdirToTheArtifactRoot() {
    // artifactPath() confines the FILENAME, and anchors that check to the directory
    // artifactSubdir() returns. So an escaping subdir does not merely create a directory in the
    // wrong place -- it silently defeats the filename guard, because a filename inside an already
    // escaped base passes containment. This is the ground that guard stands on.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));

    const QString escaping_relative = QStringLiteral("../../../../evil");
    error.clear();
    QVERIFY2(store.artifactSubdir(escaping_relative, &error).isEmpty(), qPrintable(error));
    QCOMPARE(error,
             QStringLiteral("Artifact subdir escapes the artifact directory: %1")
                 .arg(escaping_relative));

    // An ABSOLUTE subdir is the other half: QDir::filePath returns it verbatim, so without the
    // guard it names a directory anywhere the process can write.
    const QString absolute = QDir::toNativeSeparators(temp.path()) + QStringLiteral("/outside");
    const QString absolute_forward = QDir::fromNativeSeparators(absolute);
    error.clear();
    QVERIFY2(store.artifactSubdir(absolute_forward, &error).isEmpty(), qPrintable(error));
    QVERIFY2(error.startsWith(QStringLiteral("Artifact subdir escapes")), qPrintable(error));
    QVERIFY2(!QDir(absolute_forward).exists(), "the escaping directory must never be created");

    // And the escape cannot be laundered through artifactPath's filename guard either.
    error.clear();
    QVERIFY(store.artifactPath(escaping_relative, QStringLiteral("ok.txt"), &error).isEmpty());
    QVERIFY2(!error.isEmpty(), "artifactPath must fail closed when its base escapes");

    // The other arm: a legitimate nested subdir still works, so this is not "reject anything
    // with a separator".
    error.clear();
    const QString nested = store.artifactSubdir(QStringLiteral("downloads/batch_01"), &error);
    QVERIFY2(!nested.isEmpty(), qPrintable(error));
    QVERIFY(nested.endsWith(QStringLiteral("/downloads/batch_01")));
}

void AiConversationStoreTests::artifactPath_rejectsAFilenameThatNamesTheDirectory() {
    // An empty or dot-only filename resolves to the artifact directory itself, and the
    // containment check ACCEPTS that (resolved == base) -- so the function returned a DIRECTORY
    // as a successful file path. The caller then opens it and the write fails somewhere that can
    // no longer explain why. This function promises a path to a file.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Artifacts"), &error));

    for (const QString& filename : {QString(), QStringLiteral("."), QStringLiteral("nested/..")}) {
        error.clear();
        QVERIFY2(store.artifactPath(QStringLiteral("downloads"), filename, &error).isEmpty(),
                 qPrintable(filename));
        QCOMPARE(error,
                 QStringLiteral("Artifact filename does not name a file: '%1'").arg(filename));
    }

    // Control: a real filename still resolves, so the guard is not rejecting everything.
    error.clear();
    QVERIFY(!store.artifactPath(QStringLiteral("downloads"), QStringLiteral("f.bin"), &error)
                 .isEmpty());
    QVERIFY2(error.isEmpty(), qPrintable(error));
}

void AiConversationStoreTests::concurrentReadersAndWriterDoNotDeadlockOrCorrupt() {
    // ConversationStore is reached from more than one thread: acting subagents run
    // allowlisted store-backed tools (session_search, artifact/download paths) on a
    // workflow WORKER thread while the GUI thread appends transcripts and mutates
    // the current-session record. Its recursive read/write lock must (a) never
    // deadlock -- including the nested-read chains artifactPath -> artifactSubdir ->
    // artifactRootDirectory -- and (b) keep every m_current_session read internally
    // consistent (no torn id/title/path). This test hangs on a locking bug and the
    // suite times out, which is the deadlock signal.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::ConversationStore store(temp.path());
    QString error;
    QVERIFY(store.startSession(QStringLiteral("Concurrent"), &error));
    const QString session_id = store.currentSessionId();
    QVERIFY(!session_id.isEmpty());

    constexpr int kIterations = 300;
    std::atomic<bool> torn_read{false};
    // (c) the reader RESULTS must stay CORRECT under contention, not merely not-crash. Every
    // reader result used to be cast to void, and torn_read only fires on a wrong id or an empty
    // path -- it cannot see artifactRootDirectory() or artifactPath() returning an empty string
    // with an error set. Every refusal arm in that nested chain returns exactly that, so a store
    // that refused EVERY concurrent artifact request scored identically to a healthy one. Both
    // expected values (and their directories) are established before any thread starts, so the
    // only thing a reader can observe is a contention-induced refusal.
    std::atomic<bool> bad_artifact_read{false};
    const QString expected_root = store.artifactRootDirectory(&error);
    QVERIFY2(!expected_root.isEmpty(), qPrintable(error));
    const QString expected_artifact =
        store.artifactPath(QStringLiteral("downloads"), QStringLiteral("f.bin"), &error);
    QCOMPARE(expected_artifact, expected_root + QStringLiteral("/downloads/f.bin"));

    const ContentionReaderContext reader_ctx{.store = store,
                                             .session_id = session_id,
                                             .iterations = kIterations,
                                             .torn_read = torn_read,
                                             .bad_artifact_read = bad_artifact_read,
                                             .expected_root = expected_root,
                                             .expected_artifact = expected_artifact};
    auto reader = makeContentionReader(reader_ctx);

    std::vector<std::thread> readers;
    readers.reserve(4);
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back(reader);
    }
    // Writer on this thread mirrors the GUI thread appending transcripts/commands.
    for (int i = 0; i < kIterations; ++i) {
        QString err;
        (void)store.appendTranscript(
            QStringLiteral("You"), QStringLiteral("disk check %1").arg(i), {}, &err);
    }
    for (auto& th : readers) {
        th.join();
    }

    QVERIFY(!torn_read.load());
    QVERIFY2(!bad_artifact_read.load(),
             "a reader saw an empty or mismatched artifact path under contention");

    verifyWriterHalfBuiltARealCorpus(store, session_id, kIterations, error);

    // The store is still consistent and usable after the hammering.
    QCOMPARE(store.currentSessionId(), session_id);
    const QString root = store.artifactRootDirectory(&error);
    QVERIFY2(!root.isEmpty(), qPrintable(error));
}

// F-L4-1 (owner ruling 2026-11-11). The session folders live in the data folder, which on a flash
// drive other accounts may write to. When a session folder is swapped for a junction, no write of
// the store may land where it points: the transcript and memory appends, the manifest and usage
// replaces, and the artifact write and copy (F-L4-4) all hold the folder without following a
// link, and refuse.
void AiConversationStoreTests::writes_neverGoThroughASessionFolderSwappedForAJunction() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    const QString canary_name = QStringLiteral("keep.txt");
    QVERIFY(writeBytes(QDir(outside.path()).filePath(canary_name), "the canary must survive"));
    sak::ai::ConversationStore store(root.path());
    QString error;
    QVERIFY2(store.startSession(QStringLiteral("Swapped"), &error), qPrintable(error));
    const QString id = store.currentSessionId();
    QVERIFY(QDir(root.path()).rename(id, id + QStringLiteral("_original")));
    QCOMPARE(createJunction(QDir(root.path()).filePath(id), outside.path()), 0);

    const QJsonObject no_metadata;
    QVERIFY(!store.appendTranscript(
        QStringLiteral("You"), QStringLiteral("hello"), no_metadata, &error));
    QVERIFY(!store.appendMemoryEntry(
        QStringLiteral("note"), QStringLiteral("Title"), QStringLiteral("body"), &error));
    const sak::ai::TokenUsage no_usage;
    QVERIFY(!store.writeUsage(no_usage, no_usage, &error));
    QVERIFY(store
                .writeArtifactFile(QStringLiteral("downloads"),
                                   QStringLiteral("late.txt"),
                                   QByteArray("late"),
                                   &error)
                .isEmpty());
    const QString source = QDir(root.path()).filePath(QStringLiteral("source.txt"));
    QVERIFY(writeBytes(source, QByteArray("copied")));
    const QString copy_name = QStringLiteral("copy.txt");
    QVERIFY(store.copyArtifactFile(QStringLiteral("imports"), copy_name, source, &error).isEmpty());
    QVERIFY(!store.renameCurrentSession(QStringLiteral("Renamed"), &error));

    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QFile canary(QDir(outside.path()).filePath(canary_name));
    QVERIFY(canary.open(QIODevice::ReadOnly));
    QCOMPARE(canary.readAll(), QByteArray("the canary must survive"));
}

void AiConversationStoreTests::startSession_refusesARootThatIsAJunction() {
    QTemporaryDir temp;
    QTemporaryDir outside;
    QVERIFY(temp.isValid());
    QVERIFY(outside.isValid());
    const QString root = QDir(temp.path()).filePath(QStringLiteral("ai_sessions"));
    QCOMPARE(createJunction(root, outside.path()), 0);
    sak::ai::ConversationStore store(root);
    QString error;
    QVERIFY(!store.startSession(QStringLiteral("Redirected"), &error));
    QVERIFY(QDir(outside.path()).isEmpty());
}

QTEST_GUILESS_MAIN(AiConversationStoreTests)
#include "test_ai_conversation_store.moc"
