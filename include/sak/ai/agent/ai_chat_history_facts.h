// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/ai_conversation_store.h"

#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

/// @file ai_chat_history_facts.h
/// @brief H6's history facts for the chat history list (AiSessionInfo::forked_from and
/// finished_turns), kept in each chat's manifest so a listing reads manifests only. A chat writes
/// its own as it goes (startSession, a fork or a rewind's copy, each finished turn); a chat written
/// before them is filled once from its item log by the backfill here, off the GUI thread, a few
/// chats at a time, and never from a guess: a chat whose log cannot be read keeps none.

namespace sak::ai {

/// Which finished turns of an item log count: as the log is now (a turn a restore would close
/// is not finished), or once the chat is open (its opening logged the closing, so that turn is a
/// finished, canceled turn from then on).
enum class AiTurnsCounted : std::uint8_t {
    AsLogged,
    OnceOpened,
};

/// THE one place a chat's history facts, and so the turn count the history list shows, are
/// decided, from @p restored (aiLoadSession of chat @p session_id):
///  - a chat with an item log: the chat it was copied from ("" when none) and its finished turns
///    (aiFinishedTurns as logged, or every completed turn once opened, per @p counted);
///  - an old chat with only a transcript (read-only): no copy, and its user prompts
///    (ConversationStore::transcriptUserPrompts), never a 0 it does not mean;
///  - a chat with neither: "" and 0.
/// Fork and rewind cut points stay the item log's (an old chat cannot be cut). Refused when the
/// transcript cannot be read.
[[nodiscard]] std::expected<AiChatHistoryFacts, QString> aiChatHistoryFactsOf(
    const ConversationStore& store,
    const QString& session_id,
    const AiRestoredLog& restored,
    AiTurnsCounted counted);

/// Chat @p session_id's history facts as it is on disk (aiLoadSession, then aiChatHistoryFactsOf
/// as logged): what the backfill records. Refused when the chat cannot be read or restored.
[[nodiscard]] std::expected<AiChatHistoryFacts, QString> aiChatHistoryFacts(
    const ConversationStore& store, const QString& session_id);

/// A backfill pass's default budget: at most this many chats ...
inline constexpr int kAiHistoryFactsPassChats = 64;
/// ... and no new chat once this many milliseconds have gone (a pass stays short on the pool).
inline constexpr int kAiHistoryFactsPassMs = 250;
/// How long a backfill being destroyed waits for its pass to end once it has told it to stop. A
/// pass stops between chats and before it records the chat it is reading, so it ends within one
/// chat's read; a pass still queued on the pool lists nothing when it starts.
inline constexpr int kAiHistoryFactsStopWaitMs = 2000;

/// How much one backfill pass may do: at most this many chats, and no new chat once this many
/// milliseconds have gone. A pass always reads at least one chat.
struct AiHistoryFactsBudget {
    int max_chats{kAiHistoryFactsPassChats};
    int max_ms{kAiHistoryFactsPassMs};
};

/// What one backfill pass did.
struct AiHistoryFactsPass {
    /// Chats whose item log the pass read.
    int scanned{0};
    /// Chats whose facts it recorded.
    int recorded{0};
    /// Chats whose log could not be read, or whose manifest could not be written: left unrecorded.
    QStringList failed;
    /// Chats still lacking facts that this pass left for the next one (its budget ran out).
    int remaining{0};
    /// Those chats, as they were listed, for the next pass (no listing again).
    QVector<AiSessionInfo> left;
    /// The pass was told to stop: it read no chat and recorded nothing after that, and the chats
    /// it did not record are in remaining and left.
    bool stopped{false};
};

/// The chats of @p root_dir without their history facts, listed once (a backfill run's one
/// listing). Empty when there are none, or when the chats could not be listed (logged).
[[nodiscard]] QVector<AiSessionInfo> aiChatsLackingHistoryFacts(const QString& root_dir);

/// One pass over @p chats, the chats lacking their facts when listed (aiChatsLackingHistoryFacts,
/// or a pass's left), skipping @p skip (chats a pass already failed on): each is read from its
/// item log and recorded
/// (ConversationStore::recordHistoryFacts), within @p budget; the rest are left for the next
/// pass. Every write is checked again under the manifest lock, so a chat the listing is stale
/// about is safe: one open in a store of this process is left alone (its store writes its own),
/// one that has its facts by then is not written, and one deleted since is skipped (logged at
/// debug, never failed). Told to stop through @p stop, it reads no further chat, not even the one
/// every pass reads, and does not record the chat it is reading: those are left, as listed
/// (stopped). Safe on any thread.
[[nodiscard]] AiHistoryFactsPass aiBackfillChatHistoryFactsOf(const QString& root_dir,
                                                              const QVector<AiSessionInfo>& chats,
                                                              const AiHistoryFactsBudget& budget,
                                                              const QSet<QString>& skip = {},
                                                              const std::stop_token& stop = {});

/// One pass with its own listing: aiChatsLackingHistoryFacts, then aiBackfillChatHistoryFactsOf.
[[nodiscard]] AiHistoryFactsPass aiBackfillChatHistoryFacts(const QString& root_dir,
                                                            const AiHistoryFactsBudget& budget,
                                                            const QSet<QString>& skip = {});

#ifdef SAK_AI_TEST_HOOKS
/// Test-only (compiled only into tests that define SAK_AI_TEST_HOOKS): runs on the pass's thread
/// after a chat's facts are read and before they are recorded, with the chat's id, so a suite can
/// hold a pass in the middle of a chat. Empty for none.
void aiSetBeforeHistoryFactsRecordHookForTesting(std::function<void(const QString& chat_id)> hook);
#endif  // SAK_AI_TEST_HOOKS

/// What a backfill shares with its pass in flight (defined with the backfill).
struct AiHistoryFactsPassLink;

/// Runs the backfill off the GUI thread: ONE listing (aiChatsLackingHistoryFacts) in its first
/// pass, then pass after pass over what is left (aiBackfillChatHistoryFactsOf), until none is
/// left; then finished(). It lives on the GUI thread (each pass's result is posted there). A
/// failed chat is logged once and not tried again in this run. An interrupted run loses nothing:
/// every chat recorded is recorded whole, and the next run goes on. Destroying it tells a pass
/// in flight to stop and waits for it to end, at most kAiHistoryFactsStopWaitMs, so whoever owns
/// the chats' folder can let it go once the backfill is gone.
class AiChatHistoryFactsBackfill : public QObject {
    Q_OBJECT

public:
    explicit AiChatHistoryFactsBackfill(QString root_dir,
                                        AiHistoryFactsBudget budget = AiHistoryFactsBudget(),
                                        QObject* parent = nullptr);
    ~AiChatHistoryFactsBackfill() override;
    AiChatHistoryFactsBackfill(const AiChatHistoryFactsBackfill&) = delete;
    AiChatHistoryFactsBackfill& operator=(const AiChatHistoryFactsBackfill&) = delete;
    AiChatHistoryFactsBackfill(AiChatHistoryFactsBackfill&&) = delete;
    AiChatHistoryFactsBackfill& operator=(AiChatHistoryFactsBackfill&&) = delete;

    /// Starts the run (nothing when one runs).
    void start();
    [[nodiscard]] bool running() const { return m_running; }

Q_SIGNALS:
    /// One pass ended (before the next starts): @p recorded chats got their facts in it, and
    /// @p failed could not be read in it (each named once in a run: a failed chat is not tried
    /// again).
    void passFinished(int recorded, const QStringList& failed);
    /// The run ended: @p recorded chats got their facts, @p failed kept none, @p passes passes ran.
    void finished(int recorded, int failed, int passes);

private:
    void runPass();
    void passDone(const sak::ai::AiHistoryFactsPass& pass);

    QString m_root_dir;
    AiHistoryFactsBudget m_budget;
    QSet<QString> m_failed;
    /// The chats still to fill, from the run's one listing; none before it.
    std::optional<QVector<AiSessionInfo>> m_left;
    int m_recorded{0};
    int m_passes{0};
    bool m_running{false};
    /// Shared with the pass in flight: told through it to stop, and marking through it that it
    /// has ended, which the destructor waits for. The pass keeps its own reference.
    std::shared_ptr<AiHistoryFactsPassLink> m_link;
};

}  // namespace sak::ai
