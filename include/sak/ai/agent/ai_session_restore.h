// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_turn_loop.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <optional>

/// @file ai_session_restore.h
/// @brief A chat brought back from its folder (docs/AI_HARNESS_PORT_PLAN.md, phase H6).
///
/// The item log is applied again, record by record, through a fresh AiConversation, so the
/// reducer checks it as it checked the live chat: a record it refuses refuses the whole restore,
/// with the line and the reason. Nothing is guessed and nothing is skipped.
///
/// What was still open when S.A.K. closed is closed, and the closing events are handed back so
/// the caller appends them to the log before recording on (the log stays a true history):
///   - an approval card still open is resolved (the call is judged again when the chat resumes;
///     its old id is never valid again), so the page never shows a card nothing will settle;
///   - an open question is settled cancelled;
///   - every item still in progress becomes interrupted, and the turn that ran ends cancelled.
/// Nothing runs when a chat is opened.
///
/// A chat from an earlier version of S.A.K. has no item log, only transcript.jsonl: it is shown
/// read-only, its messages converted as well as they map, and its file is never written.

namespace sak::ai {

class ConversationStore;

/// What a session is restored with (AiAgentSession::restore).
struct AiRestoredSession {
    AiConversation conversation;
    AiTurnCursor cursor;
    AiTokenTotals tokens;
    /// Non-empty: the chat cannot be continued; a send is refused with this text.
    QString read_only_reason;
    /// Calls that were waiting for an answer when S.A.K. closed (aiPlanResume's pre_round): the
    /// turn the next send or Resume starts sends them through the tool stage first, judged again.
    QVector<OpenAIFunctionCall> pending_calls;
};

/// What restoring a chat found.
struct AiRestoredLog {
    AiRestoredSession session;
    /// The events the restore added to close what was open; the caller appends them to the log.
    QVector<AiAgentEvent> closing;
    std::optional<AiForkOrigin> forked_from;
    /// The completed turns, in the order they started.
    QStringList completed_turns;
    /// What each call the runner ran settled with ("callSettled" records), by call id.
    QHash<QString, QString> settled_outputs;
    /// The calls of the last "resumePending" record no "resumeTaken" followed: a resume planned
    /// before an earlier restart and never taken.
    std::optional<QVector<OpenAIFunctionCall>> resume_pending;
};

/// Why a turn that was running when S.A.K. closed ended (turnCompleted.reason).
inline constexpr QLatin1StringView kAiRestoreInterruptedTurn{"S.A.K. closed while this turn ran."};
/// What an item still in progress then says (its failure reason).
inline constexpr QLatin1StringView kAiRestoreInterruptedItem{
    "interrupted: S.A.K. closed before this finished"};
/// Why an approval card still open then was closed, and what its tool row then says.
inline constexpr QLatin1StringView kAiRestoreClosedApproval{
    "S.A.K. closed before this was answered; it is judged again when the chat resumes"};
/// The notice an old chat opens with, and the refusal of a send in it.
inline constexpr QLatin1StringView kAiLegacyChatNotice{
    "This chat was made by an earlier version of S.A.K. You can read it here; continue in a new "
    "chat."};

/// Restores a chat from its item log records, in order (ConversationStore::loadItemRecords).
[[nodiscard]] std::expected<AiRestoredLog, QString> aiRestoreItemLog(
    const QVector<QJsonObject>& stored);

/// An old chat's transcript.jsonl records as a read-only conversation: the technician's messages
/// and the assistant's replies as message rows, everything else as notices, then
/// kAiLegacyChatNotice.
[[nodiscard]] AiRestoredSession aiRestoreLegacyTranscript(const QVector<QJsonObject>& transcript);

/// Opens @p session_id from @p store: its item log; with none, its old transcript read-only;
/// with neither, an empty chat. Reads only.
[[nodiscard]] std::expected<AiRestoredLog, QString> aiLoadSession(const ConversationStore& store,
                                                                  const QString& session_id);

}  // namespace sak::ai
