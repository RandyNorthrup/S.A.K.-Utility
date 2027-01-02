// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_store_file_loader.h"
#include "sak/ai/ai_token_usage_tracker.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QReadWriteLock>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

// Global-namespace unit-test class, befriended below so it can exercise the pure static
// path-safety seams (safeArtifactDirectoryName / commandLogPath) directly.
class AiConversationStoreTests;

namespace sak::ai {

inline constexpr int kDefaultMemoryTextMaxChars = 16'000;

/// The session picker lists at most this many sessions: the most recently active ones (by the
/// session folder's last-write time, which every manifest write moves). More folders than this
/// no longer empties the list.
inline constexpr int kAiSessionListLimit = 512;

/// Retention policy (documented default): when a new chat session is started, sessions beyond
/// the newest kAiSessionRetentionCount (least recently active first) are deleted with their
/// transcripts and artifacts. The session being started and the one open are never deleted,
/// and only folders this store created (named ai_<UTC timestamp>_<8 hex>) are touched.
inline constexpr int kAiSessionRetentionCount = 500;
/// Starting a chat runs on the GUI thread, so one start removes at most this many old folders;
/// a store far over the limit converges over later starts instead of freezing the window once.
inline constexpr int kAiSessionPrunePerStartLimit = 8;
static_assert(kAiSessionRetentionCount <= kAiSessionListLimit,
              "retained sessions must all be listable");

struct AiSessionInfo {
    QString id;
    QString title;
    QString path;
    QDateTime created_at;
    QDateTime updated_at;
    /// Whether the transcript holds a user prompt. Kept in the manifest so the session picker
    /// reads manifests only and never re-parses a transcript.
    bool has_prompt{false};
    // ---- H6 history facts, kept in the manifest so the chat history list reads manifests only.
    // Each is none until recorded: a chat written before them, or one whose item log could not be
    // read; aiBackfillChatHistoryFacts fills it from the item log, never from a guess. (Whether a
    // chat is named needs no fact: it is a title that is not the default one, isDefaultChatTitle.)
    /// The chat this one was copied from by a fork or a rewind; "" when it is no copy.
    std::optional<QString> forked_from;
    /// The chat's finished turns: the turns a fork or a rewind can cut at (aiFinishedTurns).
    std::optional<int> finished_turns;

    /// True when both history facts are recorded.
    [[nodiscard]] bool hasHistoryFacts() const {
        return forked_from.has_value() && finished_turns.has_value();
    }
};

/// What a chat's item log says for its history facts (AiSessionInfo::forked_from and
/// finished_turns).
struct AiChatHistoryFacts {
    QString forked_from;
    int finished_turns{0};
};

struct AiSessionSearchResult {
    AiSessionInfo session;
    QString source;
    QString snippet;
    int score{0};
    QDateTime timestamp_utc;
};

class ConversationStore {
    friend class ::AiConversationStoreTests;  // unit-test seam for the pure static path guards

public:
    explicit ConversationStore(QString root_dir = {});
    /// Lets go of the chat it has open (the process-wide open-chat record).
    ~ConversationStore();
    ConversationStore(const ConversationStore&) = delete;
    ConversationStore& operator=(const ConversationStore&) = delete;
    ConversationStore(ConversationStore&&) = delete;
    ConversationStore& operator=(ConversationStore&&) = delete;

    [[nodiscard]] QString rootDirectory() const;
    [[nodiscard]] QString currentSessionId() const;
    [[nodiscard]] AiSessionInfo currentSessionInfo() const;

    /// @brief A store on this root bound to the session open now (none if none is open).
    ///
    /// Opening, starting or clearing a session on this store later does not move it, so a tool
    /// call that captured it at dispatch writes its artifacts into the chat it ran for. It is
    /// const: its session record is a copy, so writing the manifest through it could undo a
    /// change made here since (a rename); manifest writes stay on this store.
    [[nodiscard]] std::shared_ptr<const ConversationStore> sessionSnapshot() const;

    [[nodiscard]] static QString defaultRootDirectory();

    [[nodiscard]] bool ensureRoot(QString* error_message = nullptr) const;
    [[nodiscard]] QVector<AiSessionInfo> listSessions(QString* error_message = nullptr) const;
    /// Sessions whose transcript holds a user prompt, from the manifests alone. A manifest
    /// written before has_prompt existed is answered from its transcript once and then has the
    /// field written back, so later listings never parse it again.
    [[nodiscard]] QVector<AiSessionInfo> listPromptedSessions(
        QString* error_message = nullptr) const;
    /// Applies the retention policy (kAiSessionRetentionCount); startSession runs it. Returns
    /// how many session folders were removed; failures are reported, never fatal.
    int pruneSessionsBeyondRetention(int keep = kAiSessionRetentionCount,
                                     QString* error_message = nullptr) const;
    [[nodiscard]] QStringList loadTranscriptLines(const QString& session_id,
                                                  QString* error_message = nullptr) const;
    [[nodiscard]] QString latestAssistantResponseId(const QString& session_id,
                                                    QString* error_message = nullptr) const;
    [[nodiscard]] QVector<AiSessionSearchResult> searchSessions(
        const QString& query, int max_results = 50, QString* error_message = nullptr) const;

    [[nodiscard]] bool startSession(const QString& title, QString* error_message = nullptr);
    [[nodiscard]] bool openSession(const QString& session_id, QString* error_message = nullptr);
    void clearCurrentSession();
    [[nodiscard]] bool renameCurrentSession(const QString& title, QString* error_message = nullptr);
    /// H6: chat @p session_id, the open chat, finished a turn (its item log wrote the turn's
    /// turnCompleted): its finished_turns goes up by one. Nothing when another chat is open, or
    /// when the chat has none recorded (recordOpenChatFacts sets them as a chat opens).
    [[nodiscard]] bool recordFinishedTurn(const QString& session_id,
                                          QString* error_message = nullptr);
    /// H6: the open chat is a copy of @p source_session_id made by a fork or a rewind, holding
    /// @p kept_turns finished turns (the turns the copy kept, not the source's).
    [[nodiscard]] bool recordCopiedFrom(const QString& source_session_id,
                                        int kept_turns,
                                        QString* error_message = nullptr);
    /// H6: the open chat @p session_id has @p facts, as its item log says now that it is open
    /// (AiChatOpening::history_facts): written when the manifest says otherwise (a chat written
    /// before the facts existed, a turn the opening's restore closed, a count that failed to be
    /// written). Nothing when another chat is open or the manifest already says so.
    [[nodiscard]] bool recordOpenChatFacts(const QString& session_id,
                                           const AiChatHistoryFacts& facts,
                                           QString* error_message = nullptr);
    /// H6: records @p facts in the manifest of @p session (a chat this process does not have
    /// open in any store: never the open chat, whose manifest is its store's own). The manifest is
    /// read again under the process-wide manifest lock and only the facts change, in one atomic
    /// replace. False, with the reason, when it is open somewhere or cannot be written.
    [[nodiscard]] bool recordHistoryFacts(const AiSessionInfo& session,
                                          const AiChatHistoryFacts& facts,
                                          QString* error_message = nullptr) const;
    /// H6: how many user prompts chat @p session_id's old transcript holds (none without one), by
    /// the reader AiSessionInfo::has_prompt is answered with: an old chat's turn count for the
    /// history list. Empty, with the reason, when the transcript cannot be read.
    [[nodiscard]] std::optional<int> transcriptUserPrompts(const QString& session_id,
                                                           QString* error_message = nullptr) const;
    /// True while a store of this process has the chat at @p session_path open.
    [[nodiscard]] static bool sessionOpenInAnyStore(const QString& session_path);

    [[nodiscard]] bool appendTranscript(const QString& role,
                                        const QString& text,
                                        const QJsonObject& metadata = {},
                                        QString* error_message = nullptr);
    /// @brief Appends records to the open session's turns.jsonl (TurnHistoryStore's file), one
    /// line each, through the same link-refusing append as the transcript. Written as given:
    /// TurnHistoryStore redacts them first. Stops at the first record that cannot be written.
    [[nodiscard]] bool appendTurnRecords(const QVector<QJsonObject>& records,
                                         QString* error_message = nullptr) const;
    /// @brief The turns.jsonl records of @p session_id in order (none when it has no file yet);
    /// empty optional, with the reason, when the file cannot be read.
    [[nodiscard]] std::optional<QVector<QJsonObject>> loadTurnRecords(
        const QString& session_id, QString* error_message = nullptr) const;
    /// @brief Appends records to the open session's items.jsonl (AiSessionItemLog's file), one
    /// line each, through the same link-refusing append. Stops at the first that cannot be written.
    [[nodiscard]] bool appendItemRecords(const QVector<QJsonObject>& records,
                                         QString* error_message = nullptr) const;
    /// @brief The items.jsonl records of @p session_id in order (none when it has no file yet);
    /// empty optional, with the reason, when the file cannot be read.
    [[nodiscard]] std::optional<QVector<QJsonObject>> loadItemRecords(
        const QString& session_id, QString* error_message = nullptr) const;
    /// @brief The transcript.jsonl records of @p session_id as stored, in order (an old chat
    /// opened read-only); empty optional, with the reason, when the file cannot be read.
    [[nodiscard]] std::optional<QVector<QJsonObject>> loadTranscriptRecords(
        const QString& session_id, QString* error_message = nullptr) const;
    [[nodiscard]] bool appendCommand(const QString& command,
                                     const QJsonObject& result,
                                     QString* error_message = nullptr);
    /// @brief Returns an absolute path under
    /// `<session>/artifacts/<chat-name>/logs/` for command output, creating the
    /// directory on demand. Returns an empty QString if no session is active or
    /// the directory cannot be created.
    [[nodiscard]] QString commandLogPath(const QString& command_id,
                                         const QString& suffix,
                                         QString* error_message = nullptr) const;

    /// @brief Returns an absolute path under
    /// `<session>/artifacts/<chat-name>/<subdir>/`, creating the directory on
    /// demand. `subdir` is one of "screenshots", "downloads", "reports",
    /// "logs", "scripts".
    [[nodiscard]] QString artifactSubdir(const QString& subdir,
                                         QString* error_message = nullptr) const;
    [[nodiscard]] QString artifactRootDirectory(QString* error_message = nullptr) const;

    /// @brief Returns an absolute path to a file inside an artifact subdir.
    [[nodiscard]] QString artifactPath(const QString& subdir,
                                       const QString& filename,
                                       QString* error_message = nullptr) const;
    /// @brief Atomically create one new managed artifact without exposing a writable leaf path.
    [[nodiscard]] QString writeArtifactFile(const QString& subdir,
                                            const QString& filename,
                                            const QByteArray& bytes,
                                            QString* error_message = nullptr) const;
    [[nodiscard]] QString copyArtifactFile(const QString& subdir,
                                           const QString& filename,
                                           const QString& source_path,
                                           QString* error_message = nullptr) const;
    [[nodiscard]] QString writeCommandLog(const QString& command_id,
                                          const QString& suffix,
                                          const QByteArray& bytes,
                                          QString* error_message = nullptr) const;
    [[nodiscard]] QString memoryText(int max_chars = kDefaultMemoryTextMaxChars,
                                     QString* error_message = nullptr) const;
    [[nodiscard]] bool appendMemoryEntry(const QString& kind,
                                         const QString& title,
                                         const QString& text,
                                         QString* error_message = nullptr);
    [[nodiscard]] bool appendContext(const QString& kind,
                                     const QString& label,
                                     const QString& path,
                                     qint64 size_bytes,
                                     QString* error_message = nullptr);
    /// @brief Appends @p record to the open session's context.jsonl as given (appendContext's
    /// fields, and AiChatContextStore's own), through the same link-refusing append.
    [[nodiscard]] bool appendContextRecord(const QJsonObject& record,
                                           QString* error_message = nullptr);
    /// @brief The context.jsonl records of @p session_id in order (none when it has no file yet);
    /// empty optional, with the reason, when the file cannot be read.
    [[nodiscard]] std::optional<QVector<QJsonObject>> loadContextRecords(
        const QString& session_id, QString* error_message = nullptr) const;
    [[nodiscard]] bool writeUsage(const TokenUsage& turn,
                                  const TokenUsage& session_total,
                                  QString* error_message = nullptr);

#ifdef SAK_AI_TEST_HOOKS
    // Test-only (compiled only into tests that define SAK_AI_TEST_HOOKS): race hooks run just
    // before the store opens, reads or publishes a file, so a test can swap the path underneath it.
    // The manifest file-open, file-read and write hooks run under the process-wide manifest lock
    // (it is not recursive): such a hook must never list, open or write a store, or it deadlocks.
    // Sleeping, setting flags, renaming or making folders is fine.
    static void setBeforeManifestChildOpenHookForTesting(std::function<void(const QString&)> hook);
    static void setBeforeManifestFileOpenHookForTesting(std::function<void(const QString&)> hook);
    static void setBeforeManifestFileReadHookForTesting(std::function<void(const QString&)> hook);
    static void setBeforeManifestWriteHookForTesting(std::function<void(const QString&)> hook);
    static void setBeforeArtifactChildOpenHookForTesting(std::function<void(const QString&)> hook);
    static void setBeforeArtifactLeafTempOpenHookForTesting(
        std::function<void(const QString&)> hook);
    static void setBeforeArtifactLeafPublishHookForTesting(
        std::function<void(const QString&)> hook);
    /// The root a store made without one uses instead of the program's own data folder; empty
    /// restores that. A suite that builds the assistant panel gives each case an empty store of
    /// its own, so no test reads or writes the program's session store.
    static void setDefaultRootDirectoryForTesting(QString root_dir);
#endif  // SAK_AI_TEST_HOOKS

private:
    [[nodiscard]] QString sessionPath(const QString& session_id) const;
    [[nodiscard]] QString currentSessionPath() const;
    /// How a manifest write treats a larger finished_turns already on disk: kept (an ordinary
    /// write of this store's record, which another holder of the chat may have counted past), or
    /// replaced exactly (the count was just read from the chat's own log, the authority).
    enum class TurnCountWrite : std::uint8_t {
        KeepLarger,
        Exact,
    };
    [[nodiscard]] bool writeManifest(QString* error_message = nullptr,
                                     TurnCountWrite counts = TurnCountWrite::KeepLarger) const;
    /// Retention core; @p current_id is never removed. Takes no lock on m_lock.
    int pruneSessionFolders(int keep,
                            const QString& current_id,
                            int max_removals,
                            QString* error_message) const;
    /// Backfills has_prompt into a legacy manifest that lacks it.
    [[nodiscard]] bool backfillPromptFlag(const AiSessionInfo& session,
                                          QString* error_message) const;
    /// Every record of @p filename in @p session_path, or the reason it cannot be read.
    [[nodiscard]] static std::optional<QVector<QJsonObject>> loadSessionRecords(
        const QString& session_path,
        const QString& filename,
        const QString& label,
        qint64 file_cap,
        QString* error_message);
    [[nodiscard]] bool appendJsonLine(const QString& filename,
                                      QJsonObject object,
                                      QString* error_message = nullptr) const;
    [[nodiscard]] QString pinnedArtifactDirectory(const QString& subdir,
                                                  QString* error_message) const;
    [[nodiscard]] detail::StoreDirectoryPin pinnedArtifactDirectoryPin(
        const QString& subdir, QString* error_message) const;
    void clearArtifactDirectoryPins() const;
    [[nodiscard]] static QJsonObject usageToJson(const TokenUsage& usage);
    [[nodiscard]] static QString safeArtifactDirectoryName(const QString& title,
                                                           const QString& fallback_id);
    /// What renameArtifactDirectory actually did, so a caller rolls back only a completed move.
    /// A pre-existing destination is refused; artifacts are never merged or copied as fallback.
    enum class ArtifactRenameOutcome : std::uint8_t {
        NoChange,
        Renamed,
        Failed,
    };

    [[nodiscard]] static ArtifactRenameOutcome renameArtifactDirectory(
        const QString& old_name,
        const QString& new_name,
        const QString& artifacts_root,
        QString* error_message);

    QString m_root_dir;
    AiSessionInfo m_current_session;
    // H6: the open-chat registry key this store (or snapshot) holds for m_current_session, kept
    // as taken: the folder may be gone, or reached another way, by the time it is let go.
    QString m_open_folder_key;
    // Guards m_current_session against concurrent access: acting subagents run
    // allowlisted store-backed tools (session_search, artifact/download paths) on
    // a workflow WORKER thread while the GUI thread appends transcripts/commands
    // and mutates the current-session record. Recursive so public methods that
    // call other public methods (artifactPath -> artifactSubdir; writeUsage ->
    // startSession) do not self-deadlock. Readers share; writers are exclusive.
    // m_root_dir is set once in the constructor and never reassigned, so it is read lock-free.
    mutable QReadWriteLock m_lock{QReadWriteLock::Recursive};
    mutable QMutex m_artifact_pin_mutex;
    mutable QHash<QString, detail::StoreDirectoryPin> m_artifact_directory_pins;
};

}  // namespace sak::ai
