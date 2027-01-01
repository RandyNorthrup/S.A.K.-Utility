// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_turn_loop.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QJsonObject>
#include <QMetaObject>
#include <QString>
#include <QVector>

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

/// @file ai_session_item_log.h
/// @brief A chat's item log: `ai_sessions/<id>/items.jsonl`, the versioned, append-only record of
/// everything its conversation folded, from which a restarted S.A.K. restores the chat
/// (docs/AI_HARNESS_PORT_PLAN.md, phase H6). It sits beside turns.jsonl (what the model is sent
/// again) and is written by the same writer, ConversationStore's link-refusing append, inside the
/// app folder only.
///
/// One record per line, each {"item_log_version": 1, "record": <kind>, ...}:
///   - "event": one event the reducer accepted, in the H1 wire shape. An item event carries the
///     item as the conversation holds it after the fold (its streamed text included), so the
///     deltas themselves are not kept. Transient events (text deltas, argument previews, retries,
///     context usage, skillsChanged) are not kept: they change nothing a restored chat shows.
///   - "cursor": the turn cursor (the vendor's last response id and the outputs no request
///     carried yet), written whenever it changed, so a chat stopped mid-round still points at the
///     response whose calls it holds.
///   - "forkedFrom" (first line of a fork) and "forkComplete" (its last): a fork whose copy did
///     not finish is refused when opened.
///   - "rewoundInto": appended to a chat that was rewound, naming the new chat. It changes
///     nothing in the chat it is appended to; nothing is ever removed from a log.
///   - "callSettled": what one call the runner ran settled with (its call id and model-facing
///     output), so a chat reopened after S.A.K. closed mid-round owes the model the real output of
///     a call that ran, never a second run (H6 batch 3, D12).
///   - "resumePending" (the calls a reopened chat will judge again when it resumes) and
///     "resumeTaken" (the turn that judges them started): the resume plan survives a second
///     restart before the chat is resumed. A turn that hands its resume calls back unrun (its
///     settings were refused, or Stop came first) writes "resumePending" again, so a later
///     restart plans them again rather than taking them as gone.
/// Free text is redacted as the transcript is, string by string, so the log decodes again.

namespace sak::ai {

class AiAgentSession;
class ConversationStore;

inline constexpr int kAiItemLogVersion = 1;

inline constexpr QLatin1StringView kAiItemLogRecordEvent{"event"};
inline constexpr QLatin1StringView kAiItemLogRecordCursor{"cursor"};
inline constexpr QLatin1StringView kAiItemLogRecordForkedFrom{"forkedFrom"};
inline constexpr QLatin1StringView kAiItemLogRecordForkComplete{"forkComplete"};
inline constexpr QLatin1StringView kAiItemLogRecordRewoundInto{"rewoundInto"};
inline constexpr QLatin1StringView kAiItemLogRecordCallSettled{"callSettled"};
inline constexpr QLatin1StringView kAiItemLogRecordResumePending{"resumePending"};
inline constexpr QLatin1StringView kAiItemLogRecordResumeTaken{"resumeTaken"};

/// Where a forked or rewound chat came from (its "forkedFrom" record).
struct AiForkOrigin {
    QString session_id;
    /// The last turn copied; empty when no turn was (a rewind to before the first message).
    QString through_turn_id;
    /// Made by a rewind, not a fork.
    bool rewind{false};

    bool operator==(const AiForkOrigin&) const = default;
};

/// True for an event the item log keeps (see the file comment for the ones it leaves out).
[[nodiscard]] bool aiItemLogKeepsEvent(const AiAgentEvent& event);

/// The "event" record for @p event as @p folded holds it after the fold: an item event carries
/// the conversation's snapshot of its item. Redacted.
[[nodiscard]] QJsonObject aiItemLogEventRecord(const AiAgentEvent& event,
                                               const AiConversation& folded);
/// The "event" record for an event written as it is (a restore's closing events). Redacted.
[[nodiscard]] QJsonObject aiItemLogEventRecord(const AiAgentEvent& event);
[[nodiscard]] QJsonObject aiItemLogCursorRecord(const AiTurnCursor& cursor);
[[nodiscard]] QJsonObject aiItemLogForkedFromRecord(const AiForkOrigin& origin);
[[nodiscard]] QJsonObject aiItemLogForkCompleteRecord();
[[nodiscard]] QJsonObject aiItemLogRewoundIntoRecord(const QString& new_session_id,
                                                     const QString& before_turn_id);
/// What one call the runner ran settled with. The output is redacted.
[[nodiscard]] QJsonObject aiItemLogCallSettledRecord(const OpenAIFunctionOutput& output);
/// The calls a reopened chat judges again when it resumes (the arguments are kept as the model
/// wrote them: the call is sent to the tool stage again, never shown from here).
[[nodiscard]] QJsonObject aiItemLogResumePendingRecord(const QVector<OpenAIFunctionCall>& calls);
[[nodiscard]] QJsonObject aiItemLogResumeTakenRecord();

/// One decoded record.
struct AiItemLogRecord {
    QString kind;
    std::optional<AiAgentEvent> event;
    std::optional<AiTurnCursor> cursor;
    std::optional<AiForkOrigin> origin;
    /// callSettled.
    std::optional<OpenAIFunctionOutput> settled;
    /// resumePending.
    std::optional<QVector<OpenAIFunctionCall>> pending_calls;
    /// The source record as stored (what a fork copies).
    QJsonObject raw;
};

/// Decodes one stored record; refuses (never guesses) another version, an unknown kind, or a
/// record whose body does not decode.
[[nodiscard]] std::expected<AiItemLogRecord, QString> aiDecodeItemLogRecord(
    const QJsonObject& stored);

/// Writes one chat's item log while it runs. It watches its session's folded events (the fold
/// observer) and appends each kept one, then the cursor when it changed. Its store is bound to
/// the chat it was made for (ConversationStore::sessionSnapshot), so it never writes into
/// another chat after the host opens a different one.
///
/// A write that fails stops the log: nothing more is written (a log with a hole in it would
/// restore a chat that never was), the failure is logged and @p on_failure is told once.
///
/// It also watches the tool runner's settlements (IAiToolSettlementObserver; the host adds it to
/// the runner) and records each call's output, records "resumeTaken" when the session's pending
/// resume calls are taken by a turn, and "resumePending" again when the turn hands them back.
class AiSessionItemLog final : public IAiToolSettlementObserver {
public:
    using FailureSink = std::function<void(const QString& reason)>;
    /// Told the chat's id after each turnCompleted the log wrote for a turn that ran (not a
    /// restore's closing events): one more finished turn (ConversationStore::recordFinishedTurn).
    using TurnFinishedRecorder = std::function<void(const QString& session_id)>;

    explicit AiSessionItemLog(std::shared_ptr<const ConversationStore> session_store,
                              FailureSink on_failure = {});
    ~AiSessionItemLog() override;
    AiSessionItemLog(const AiSessionItemLog&) = delete;
    AiSessionItemLog& operator=(const AiSessionItemLog&) = delete;
    AiSessionItemLog(AiSessionItemLog&&) = delete;
    AiSessionItemLog& operator=(AiSessionItemLog&&) = delete;

    /// Starts recording @p session (which must outlive the log or be detached first). The
    /// session's cursor now is taken as already recorded: attach after restore().
    /// @p last_finished_turn is the restored chat's last finished turn (aiFinishedTurns), empty
    /// for a new chat.
    void attach(AiAgentSession& session, const QString& last_finished_turn = {});
    /// Stops recording; the session's fold observer is cleared.
    void detach();
    /// Sets who is told of each finished turn the log writes (none by default).
    void setTurnFinishedRecorder(TurnFinishedRecorder recorder) {
        m_turn_finished_recorder = std::move(recorder);
    }

    /// Appends @p records as they are (a restore's closing events); false, with the reason, when
    /// the log has failed or the write fails.
    [[nodiscard]] bool append(const QVector<QJsonObject>& records, QString* error_message);

    /// One call the runner settled: its output is recorded (callSettled) when the call is this
    /// chat's; another runner client's settlement is ignored.
    void toolCallSettled(const AiToolSettlement& settlement) override;

    [[nodiscard]] bool hasFailed() const noexcept { return m_failed; }
    [[nodiscard]] const QString& sessionId() const noexcept { return m_session_id; }
    /// The last finished turn of the attached chat ("" before its first), kept in memory: the
    /// last of aiFinishedTurns(store, sessionId()) while the log is attached and has not failed,
    /// without reading the log. Seeded by attach(); each turnCompleted the log writes sets it.
    [[nodiscard]] const QString& lastFinishedTurn() const noexcept { return m_last_finished_turn; }

private:
    void onFolded(const AiAgentEvent& event);
    /// After @p event's records were written: a finished turn is noted and told.
    void noteWritten(const AiAgentEvent& event);
    /// True when @p settlement is a call of this chat: its tool row is in this session's
    /// conversation, in the same turn (the runner is shared with other chats and Workflows).
    [[nodiscard]] bool isThisChatsCall(const AiToolSettlement& settlement) const;
    /// After every turn: resume calls handed back are pending again (resumePending).
    void onTurnFinished();
    void fail(const QString& reason);

    std::shared_ptr<const ConversationStore> m_store;
    QString m_session_id;
    FailureSink m_on_failure;
    TurnFinishedRecorder m_turn_finished_recorder;
    AiAgentSession* m_session{nullptr};
    QMetaObject::Connection m_turn_finished;
    AiTurnCursor m_recorded_cursor;
    QString m_last_finished_turn;
    /// Whether the session had resume calls pending when last looked at.
    bool m_resume_pending{false};
    bool m_failed{false};
};

}  // namespace sak::ai
