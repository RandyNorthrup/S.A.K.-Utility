// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QtGlobal>

/// @file ai_harness_constants.h
/// @brief Tunables of the AI harness port (0.10.0): the conversation model, the event codec, the
/// approval service and the turn engine. Each value states where it comes from. The harness's
/// later caps (display clip, compaction) are added by the phase that uses them.

namespace sak::ai {

/// Largest serialized agent event the codec decodes, in bytes. An event carries at most one tool
/// row's visible output (the model-facing output is capped far below this by the broker and, later,
/// by observation packing), so anything larger is malformed or hostile and is refused before it is
/// parsed.
inline constexpr qsizetype kAiAgentEventMaxBytes = qsizetype{4} * 1024 * 1024;

/// Largest tool-argument preview text an event may carry, in characters: the reference harness's
/// own cap on the scrubbed display copy of a call's arguments while they stream.
inline constexpr qsizetype kAiToolArgumentPreviewMaxChars = 16'000;

/// Transcript rows one conversation holds. A session that reaches it is refused further rows
/// (compaction, H7, keeps real sessions far below it); without a bound a runaway host could grow
/// the transcript until the process runs out of memory.
inline constexpr qsizetype kAiConversationMaxItems = 50'000;

/// Approvals the approval service holds open at once. Each open approval is one tool call of one
/// model response, and a response is accepted with at most 32 calls until H3 removes that cap
/// (plan 0.3), so more than this many pending at once means a caller leaked approvals.
inline constexpr qsizetype kAiMaxPendingApprovals = 32;

/// Settled approval ids the service remembers, so a replayed decision is refused as settled
/// rather than unknown (both are refused). Older ids still refuse, as unknown.
inline constexpr qsizetype kAiSettledApprovalIdsKept = 1024;

/// Tool calls one tool runner holds at once: the reference harness's parallel read-class calls
/// (plan 0.3). Calls that change the PC run one at a time, so this is also the bound on a batch
/// the scheduler overlaps.
inline constexpr qsizetype kAiMaxParallelReadCalls = 4;

/// Settled tool-call ids a tool runner remembers, so a replayed call id is refused as settled.
/// Older ids fall out; a model response holds far fewer calls than this.
inline constexpr qsizetype kAiToolRunnerSettledIdsKept = 1024;

// ======================================================================
// The turn engine (H4): docs/AI_HARNESS_PORT_PLAN.md 0.3
// ======================================================================

/// Model requests one turn may make that answer tool calls: the reference harness's cap (plan
/// 0.3, owner ruling: 50, not S.A.K.'s old 12). Every call is still judged by policy and the
/// approval service, and the repeat guard still applies.
inline constexpr int kAiMaxToolRoundsPerTurn = 50;
/// Continuations one turn may send after a reply cut short at its output limit (plan 0.3).
inline constexpr int kAiMaxOutputContinuationsPerTurn = 1;
/// Identical calls (one canonical-JSON key) in one turn before the repeat guard refuses the next
/// (plan 0.3: the reference's 3, in one unified guard).
inline constexpr int kAiRepeatGuardThreshold = 3;
/// Messages the user may steer into one running turn before a request admits them. Each is a
/// message typed while the turn runs; more than this before one request means a runaway caller.
inline constexpr qsizetype kAiMaxSteeringMessages = 32;
/// Messages waiting for their own turn (sent while a turn was finishing). Bounded for the same
/// reason.
inline constexpr qsizetype kAiMaxQueuedTurns = 32;
/// The most of a host note's tool output the first request carries (the rest is cut, marked).
inline constexpr qsizetype kAiHostNoteMaxChars = 16'000;

// ======================================================================
// Questions and todos (H5): the reference harness's values where it has them
// ======================================================================

/// Questions one ask_user call may put on one card. The reference sets no bound; a card with
/// more than this cannot be read and answered on one screen, so a larger ask is refused and the
/// model is told why.
inline constexpr qsizetype kAiMaxQuestionsPerAsk = 16;
/// Options one question may offer, for the same reason.
inline constexpr qsizetype kAiMaxOptionsPerQuestion = 32;
/// Longest question id the model may choose, in characters: the reference's own bound on
/// question handles (QUESTION_ID_MAX_CHARS).
inline constexpr qsizetype kAiQuestionIdMaxChars = 100;
/// Longest clarification (the user's own words in place of the options), in characters: the
/// reference's CLARIFICATION_MAX_CHARS.
inline constexpr qsizetype kAiClarificationMaxChars = 500;
/// Questions the registry holds waiting at once. Each waits on one ask_user call or one
/// workflow run's open call, and a runner holds at most kAiMaxParallelReadCalls calls, so more
/// than this means a caller leaked questions.
inline constexpr qsizetype kAiMaxPendingQuestions = 32;
/// Settled question ids the registry remembers, so a replayed answer is refused as settled.
inline constexpr qsizetype kAiSettledQuestionIdsKept = 1024;
/// Deferred cards the page keeps on screen at once (the reference's OPEN_QUESTIONS_MAX): past
/// it, the oldest expires.
inline constexpr qsizetype kAiMaxOpenQuestionCards = 20;
/// Times one open card is brought back to the user's attention at a turn's end
/// (QUESTION_REMINDERS_MAX).
inline constexpr qint64 kAiQuestionRemindersMax = 2;
/// How long a model's question card waits before it defers (the reference's QUESTION_DEFER_*,
/// shared with the chat's settings page): never, the bounds a setting is clamped into, the default.
inline constexpr int kAiQuestionDeferNeverSeconds = 0;
inline constexpr int kAiQuestionDeferMinSeconds = 10;
inline constexpr int kAiQuestionDeferMaxSeconds = 3600;
inline constexpr int kAiQuestionDeferDefaultSeconds = 60;
/// Items one todo_write list may hold. The reference sets no bound; a list longer than this is
/// not a plan anyone can follow in the chat, so it is refused and the old list stands.
inline constexpr qsizetype kAiMaxTodoItems = 100;
/// Longest todo item text (and its present-tense form), in characters.
inline constexpr qsizetype kAiTodoTextMaxChars = 500;

// ======================================================================
// Context: compaction, the context meter and observation packing (H7):
// docs/AI_HARNESS_PORT_PLAN.md 0.3 and F1. The reference harness's values.
// ======================================================================

/// The automatic-compaction latch (F1, owner ruling 2026-11-20: S.A.K. runs its own paired
/// evaluation and turns automatic compaction on only if it passes). On: the evaluation passed for
/// both vendors on d5cb27a99 (B4, 2026-12-07), so besides the user's own compaction (/compact,
/// the meter) a chat compacts on its own: near the window, when it pays, or once in a turn after
/// an overflow. aiAutoCompactionEvaluated() is its one reader, so every gate flips together.
inline constexpr bool kAiAutoCompactionEvaluated = true;
[[nodiscard]] constexpr bool aiAutoCompactionEvaluated() noexcept {
    return kAiAutoCompactionEvaluated;
}

/// Ordinary requests that must follow a compaction before cost alone may start another.
inline constexpr int kAiAutoCompactionCooldownRequests = 2;
/// The share of the window the context must fill before cost alone may compact.
inline constexpr double kAiAutoCompactionMinOccupancy = 1.0 / 2.0;
/// The share of the window past which a compaction runs whatever it costs.
inline constexpr double kAiAutoCompactionNearWindow = 9.0 / 10.0;
/// Summary requests one compaction is charged for in the cost model (a structured attempt and its
/// plain-text fallback).
inline constexpr qint64 kAiAutoCompactionSummaryRequests = 2;

/// The verbatim tail a compaction keeps: whole trailing turns, at most this many tokens...
inline constexpr qint64 kAiCompactionTailMaxTokens = 20'000;
/// ...and at most this share of the window, so a small window keeps a small tail.
inline constexpr double kAiCompactionTailWindowFraction = 0.08;
/// The summary's output cap: at most this many tokens...
inline constexpr qint64 kAiCompactionSummaryMaxTokens = 8192;
/// ...and at most this share of the window.
inline constexpr double kAiCompactionSummaryWindowFraction = 0.05;

/// The lower token estimate of dispatched text: UTF-8 bytes per token (a request is measured by
/// what it sends, placeholders at their packed size).
inline constexpr qint64 kAiContextBytesPerToken = 4;
/// The context meter's levels: medium from this share of the window, high from the next.
inline constexpr double kAiContextPressureMedium = 0.7;
inline constexpr double kAiContextPressureHigh = 0.9;

/// Observation packing: a tool output longer than this many characters rides whole for its first
/// kAiObsPackWholeSends requests, then as a placeholder the model pages back with recall_output.
inline constexpr qsizetype kAiObsPackThresholdChars = 8000;
inline constexpr int kAiObsPackWholeSends = 2;
/// The first and last lines a placeholder keeps.
inline constexpr qsizetype kAiObsPackHeadLines = 4;
inline constexpr qsizetype kAiObsPackTailLines = 4;
/// One recalled page, under the threshold so a page is never packed itself.
inline constexpr qsizetype kAiObsPackPageChars = 4000;
/// The ids an unknown-id error names (the newest), keeping it bounded.
inline constexpr qsizetype kAiObsPackRecallIdLimit = 8;
/// Random bytes (hex) in the markers around one recalled page, fresh for each recall, so the
/// original cannot close the untrusted block itself.
inline constexpr qsizetype kAiObsPackMarkerBytes = 8;
/// The ledger's estimate: characters per token (an estimate, never a bill).
inline constexpr qsizetype kAiObsPackCharsPerToken = 4;
/// A placeholder that falls back to one line keeps about this many characters of it.
inline constexpr qsizetype kAiObsPackSingleLineExcerptChars = 1024;
/// An output longer than this is packed from its first send.
inline constexpr qsizetype kAiObsPackImmediateChars = 1'000'000;

}  // namespace sak::ai
