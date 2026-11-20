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
#include <optional>

/// @file ai_chat_history_facts.h
/// @brief H6's history facts for the chat history list (AiSessionInfo::forked_from and
/// finished_turns), kept in each chat's manifest so a listing reads manifests only. A chat writes
/// its own as it goes (startSession, a fork or a rewind's copy, each finished turn); a chat written
/// before them is filled once from its item log by the backfill here, off the GUI thread, a few
/// chats at a time, and never from a guess: a chat whose log cannot be read keeps none.

namespace sak::ai {

/// Which finished turns of an item log count: as the log is now (a turn a restore would close
/// is not finished), or once the chat is open (its opening logged the closing, so that turn is a
/// finished, cancelled turn from then on).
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
};

/// The chats of @p root_dir without their history facts, listed once (a backfill run's one
/// listing). Empty when there are none, or when the chats could not be listed (logged).
[[nodiscard]] QVector<AiSessionInfo> aiChatsLackingHistoryFacts(const QString& root_dir);

/// One pass over @p chats (aiChatsLackingHistoryFacts, or a pass's left), skipping @p skip
/// (chats a pass already failed on): each is read from its item log and recorded
/// (ConversationStore::recordHistoryFacts), within @p budget; the rest are left for the next
/// pass. Every write is checked again under the manifest lock, so a chat the listing is stale
/// about is safe: one open in a store of this process is left alone (its store writes its own),
/// one that has its facts by then is not written, and one deleted since is skipped (logged at
/// debug, never failed). Safe on any thread.
[[nodiscard]] AiHistoryFactsPass aiBackfillChatHistoryFactsOf(const QString& root_dir,
                                                              const QVector<AiSessionInfo>& chats,
                                                              const AiHistoryFactsBudget& budget,
                                                              const QSet<QString>& skip = {});

/// One pass with its own listing: aiChatsLackingHistoryFacts, then aiBackfillChatHistoryFactsOf.
[[nodiscard]] AiHistoryFactsPass aiBackfillChatHistoryFacts(const QString& root_dir,
                                                            const AiHistoryFactsBudget& budget,
                                                            const QSet<QString>& skip = {});

/// Runs the backfill off the GUI thread: ONE listing (aiChatsLackingHistoryFacts) in its first
/// pass, then pass after pass over what is left (aiBackfillChatHistoryFactsOf), until none is
/// left; then finished(). It lives on the GUI thread (each pass's result is posted there). A
/// failed chat is logged once and not tried again in this run. An interrupted run loses nothing:
/// every chat recorded is recorded whole, and the next run goes on.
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
};

}  // namespace sak::ai
