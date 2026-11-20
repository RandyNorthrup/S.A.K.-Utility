// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate.h"
#include "sak/ai/ai_turn_history.h"
#include "sak/ai/openai_response_types.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <optional>

/// @file ai_session_resume.h
/// @brief What a chat reopened after S.A.K. closed owes the model for the round it was in, and how
/// it is opened (harness phase H6, D12).
///
/// Every call of the conversation's history with no output (only a round S.A.K. closed in leaves
/// one) is put in exactly one of two places:
///   - pre_round: a call that was waiting for an approval, so it never ran. It goes to the session
///     as a pending resume call; the next send, or Resume, starts a turn whose pre-request host
///     round sends it through the tool stage, where AiPermissionEngine judges it again under the
///     mode and rules of that moment, with a new row and a new card. Its old approval id is dead,
///     and its old gate is marked superseded. Nothing runs when a chat is opened.
///   - settled: every other such call, with the output it settled with before S.A.K. closed (the
///     item log's callSettled records) or, with none kept, kAiResumeMayHaveRun. It is never run
///     again. A call whose kept arguments were redacted is settled too (kAiResumeArgumentsNotKept):
///     running it with "[redacted]" in place of a secret would run something else.
/// The two never share a call id, nor with the outputs the cursor already carries (checked; a
/// plan that would break it is refused). A plan made before an earlier restart and not taken yet
/// (resumePending) is kept as it was.

namespace sak::ai {

class AiAgentSession;
class AiSessionItemLog;
class ConversationStore;

/// The output of a call S.A.K. closed on whose result was not kept.
inline constexpr QLatin1StringView kAiResumeMayHaveRun{
    "interrupted: S.A.K. closed before this call finished; no result was kept, and it may have "
    "run"};
/// The output of a waiting call that cannot be run again because its arguments held a secret.
inline constexpr QLatin1StringView kAiResumeArgumentsNotKept{
    "not run: S.A.K. closed while this call waited for approval, and its arguments held a secret "
    "that is never kept; ask for it again"};

struct AiResumePlan {
    QVector<OpenAIFunctionCall> pre_round;
    QVector<OpenAIFunctionOutput> settled;
    /// The waiting gates the plan answers: each is marked superseded.
    QStringList superseded_gates;
};

/// The plan for @p restored from its turn history (@p turn_items) and its gate records
/// (@p gates, AiHumanGateStore::loadGates).
[[nodiscard]] std::expected<AiResumePlan, QString> aiPlanResume(const AiRestoredLog& restored,
                                                                const QVector<TurnItem>& turn_items,
                                                                const QVector<AiHumanGate>& gates);

/// A chat ready to be opened into a session: what it restores with, and what its item log and
/// gate log are told first.
struct AiChatOpening {
    AiRestoredSession session;
    /// Appended to the item log once the log is attached: the restore's closing events, the
    /// cursor with the plan's settled outputs, the resume plan.
    QVector<QJsonObject> log_records;
    /// Appended to the turn history: the settled outputs, each in its call's turn, so a later
    /// restore finds those calls answered.
    QVector<TurnItem> turn_records;
    /// Appended to the gate log: the superseded gates.
    QVector<AiHumanGate> gate_records;
    /// The chat's last finished turn once it is open (its closing events logged), for the item
    /// log's lastFinishedTurn().
    QString last_finished_turn;
    /// H6: the chat's history facts as they are once it is open (aiChatHistoryFactsOf, counted
    /// once opened: a turn the restore closed is a finished turn from then on; an old chat's are
    /// its transcript's user prompts). Empty when they could not be read (logged).
    std::optional<AiChatHistoryFacts> history_facts;
};

/// Reads @p session_id from @p store (its item log, turn history and gate log; reads only) and
/// plans its resume. An old chat opens read-only with nothing planned.
[[nodiscard]] std::expected<AiChatOpening, QString> aiPrepareChatOpening(
    const ConversationStore& store, const QString& session_id);

/// Opens @p opening into @p session (restore), attaches @p log, and writes the opening's records:
/// the item log first, then the turn history and the gate log of @p session_store (a store bound
/// to the chat, ConversationStore::sessionSnapshot). Nothing runs.
[[nodiscard]] std::expected<void, QString> aiOpenChat(AiChatOpening opening,
                                                      AiAgentSession& session,
                                                      AiSessionItemLog& log,
                                                      const ConversationStore& session_store);

}  // namespace sak::ai
