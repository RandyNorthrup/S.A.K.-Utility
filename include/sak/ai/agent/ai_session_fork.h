// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>
#include <QStringList>

#include <expected>
#include <functional>
#include <optional>

/// @file ai_session_fork.h
/// @brief Fork and rewind a chat (docs/AI_HARNESS_PORT_PLAN.md, phase H6), as the reference
/// harness does them: both make a NEW chat holding a copy of the source's finished turns up to a
/// cut, and the source is never changed.
///
///   - Fork copies the finished turns through the chosen one (all of them when none is chosen).
///     The turn running now is never copied. The new chat is titled "<source> (fork)", or
///     "(fork 2)", "(fork 3)" ... when that title is taken.
///   - Rewind (a user card's "Rewind Conversation to Here") is a fork cut just before that card's
///     turn, with the card's text handed back for the composer. The new chat keeps the source's
///     title. The source keeps every line of its log; one "rewoundInto" line is appended to it,
///     naming the new chat, so history can show where it went. Undo is opening the source again.
///
/// What a copy carries: the item log's records of the kept turns (with the chat-wide records
/// before the cut: the model, notices, todos), the turn cursor at the cut, and the turn history
/// (turns.jsonl) records of the kept turns. Not carried: the source's name, token totals and
/// spend (a copy starts at zero), pending approvals and questions (only finished turns are
/// copied). A copy is framed by a "forkedFrom" first line and a "forkComplete" last line; one
/// whose copy did not finish is refused when opened.
///
/// The new chat becomes the store's open session; when anything fails the store goes back to
/// the session that was open.
///
/// A caller that keeps more of a chat than these files (the chat's context, H4) copies it
/// through an AiForkCopyHook, inside the frame: a copy whose hook failed has no forkComplete
/// line and is refused when opened, like any copy that did not finish.

namespace sak::ai {

class ConversationStore;
struct AiRestoredLog;

/// A new chat made by a fork or a rewind.
struct AiForkedSession {
    QString session_id;
    QString title;
    /// Rewind only: the card's text, for the composer.
    QString draft;
};

/// What the page sends for "Rewind Conversation to Here", checked against the source before
/// anything changes.
struct AiRewindRequest {
    QString source_session_id;
    /// The user card.
    QString item_id;
    QString turn_id;
    /// The finished turn before the card's (none when the card is the chat's first).
    std::optional<QString> last_turn_id;
    QString text;
};

/// What a fork or a rewind is copying, for a caller that copies more of the chat (H4's context).
struct AiForkCopy {
    QString source_session_id;
    /// The new chat: the store's open session while the hook runs.
    QString new_session_id;
    /// The source's finished turns the copy keeps, in order. Empty: a rewind to before the
    /// first message (rows written before any turn still belong to it).
    QStringList kept_turns;
};

/// Runs once per copy, after the copy's item log records and turn history are written and
/// before its forkComplete line. A failure stops the copy there: no forkComplete, so the copy is
/// refused when opened, the store goes back to the source session, and the fork or rewind
/// returns the hook's reason. Empty: nothing more is copied.
using AiForkCopyHook = std::function<std::expected<void, QString>(const AiForkCopy& copy)>;

/// The finished turns of @p session_id, in the order they started: the turns its item log holds a
/// turnCompleted for, less those a restore had to close (they were running when S.A.K. closed).
/// These are the turns a fork or a rewind can cut at. A chat with no item log yet (new, or an
/// old read-only one) has none. Refused when the item log cannot be read or restored (a fork
/// copy that never finished, for one).
[[nodiscard]] std::expected<QStringList, QString> aiFinishedTurns(const ConversationStore& store,
                                                                  const QString& session_id);
/// The same, from an item log restored already (aiRestoreItemLog, aiLoadSession).
[[nodiscard]] QStringList aiFinishedTurns(const AiRestoredLog& restored);

/// "<source> (fork)", or the first "<source> (fork N)" (N from 2) not in @p existing_titles.
[[nodiscard]] QString aiForkTitle(const QString& source_title, const QStringList& existing_titles);

/// Forks @p source_session_id through @p through_turn_id (its last finished turn when none).
[[nodiscard]] std::expected<AiForkedSession, QString> aiForkSession(
    ConversationStore& store,
    const QString& source_session_id,
    const std::optional<QString>& through_turn_id,
    const AiForkCopyHook& copy_context = {});

/// Rewinds the open chat to before @p request's card. Refused unless the source is the open
/// session and the request names one of its user cards exactly as the chat holds it.
[[nodiscard]] std::expected<AiForkedSession, QString> aiRewindSession(
    ConversationStore& store,
    const AiRewindRequest& request,
    const AiForkCopyHook& copy_context = {});

}  // namespace sak::ai
