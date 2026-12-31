// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QJsonArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <optional>

/// @file ai_transcript_item.h
/// @brief One transcript item at one revision: the item snapshot the AI harness emits in its
/// itemStarted / itemUpdated / itemCompleted events and the chat UI bundle renders. The fields
/// mirror the reference harness's item snapshot (names, required and optional fields), limited to
/// what the core single-session harness uses. Fields of excluded parts are left out: team cards,
/// the verify loop and edit then-run results, file-edit patches and changed-file evidence, the
/// user's own shell rows, subagent roles (no roles, D-C19), and image content the model saw.

namespace sak::ai {

/// Provider-reported tokens of one reply or one subagent.
struct AiTokenUsage {
    qint64 input_tokens{0};
    qint64 output_tokens{0};
    qint64 cached_tokens{0};
    qint64 reasoning_tokens{0};

    bool operator==(const AiTokenUsage&) const = default;
};

/// A stored-output handle: the bytes are fetched later by @c id.
struct AiOutputRef {
    QString id;
    qint64 byte_len{0};

    bool operator==(const AiOutputRef&) const = default;
};

/// A user message's attachment as the history echoes it: metadata only, never bytes.
struct AiMessageAttachment {
    QString type;
    QString media_type;
    std::optional<qint64> width;
    std::optional<qint64> height;
    std::optional<QString> name;
    std::optional<qint64> size_bytes;
    std::optional<qint64> page_count;

    bool operator==(const AiMessageAttachment&) const = default;
};

/// A source a reply cites.
struct AiCitation {
    QString url;
    std::optional<QString> title;

    bool operator==(const AiCitation&) const = default;
};

/// A subagent's result envelope, the parts the transcript shows.
struct AiSubagentItemResult {
    QString summary;
    std::optional<QString> text;
    std::optional<QString> error_kind;

    bool operator==(const AiSubagentItemResult&) const = default;
};

/// The scrubbed display copy of a tool call's arguments while they stream; never executed.
struct AiToolArgumentPreview {
    QString text;
    bool truncated{false};
    std::optional<qint64> bytes;
    std::optional<bool> frozen;

    bool operator==(const AiToolArgumentPreview&) const = default;
};

/// Item kinds the harness emits on the wire.
inline constexpr QLatin1StringView kAiItemKindUserMessage{"userMessage"};
inline constexpr QLatin1StringView kAiItemKindAgentMessage{"agentMessage"};
inline constexpr QLatin1StringView kAiItemKindReasoning{"reasoning"};
inline constexpr QLatin1StringView kAiItemKindToolCall{"toolCall"};
inline constexpr QLatin1StringView kAiItemKindWorkflow{"workflow"};
inline constexpr QLatin1StringView kAiItemKindSubagent{"subagent"};
inline constexpr QLatin1StringView kAiItemKindCompaction{"compaction"};
/// Rows the conversation derives from events, as the chat UI does: a notice from a backendNotice,
/// an error from a failed turnCompleted. They are never an item snapshot on the wire.
inline constexpr QLatin1StringView kAiItemKindNotice{"notice"};
inline constexpr QLatin1StringView kAiItemKindError{"error"};

/// Item statuses. A status other than in-progress is terminal: the item takes no more deltas.
inline constexpr QLatin1StringView kAiItemStatusInProgress{"inProgress"};
inline constexpr QLatin1StringView kAiItemStatusCompleted{"completed"};
inline constexpr QLatin1StringView kAiItemStatusFailed{"failed"};
inline constexpr QLatin1StringView kAiItemStatusCancelled{"cancelled"};
inline constexpr QLatin1StringView kAiItemStatusInterrupted{"interrupted"};
inline constexpr QLatin1StringView kAiItemStatusRejected{"rejected"};

/// One transcript item at one revision. Optional fields are absent from the JSON when unset.
struct AiTranscriptItem {
    QString item_id;
    QString kind;
    QString status;
    std::optional<QString> turn_id;
    /// agentMessage / userMessage: the text; reasoning: the raw text when exposed.
    std::optional<QString> text;
    std::optional<QString> display_text;
    /// reasoning: the summary parts, streamed as "summary.N" deltas.
    std::optional<QStringList> summary;
    /// toolCall: the tool name and the model-authored argument JSON, verbatim.
    std::optional<QString> tool;
    std::optional<QString> args;
    /// toolCall: the transcript-visible result text (streams as "output").
    std::optional<QString> visible_output;
    std::optional<QString> failure_reason;
    std::optional<AiOutputRef> output_ref;
    /// A one-line summary for a kind the UI does not draw itself.
    std::optional<QString> fallback_text;
    /// userMessage: attachment metadata for replayed history.
    std::optional<QList<AiMessageAttachment>> attachments;
    /// subagent: the child as spawned, its control state and transitive usage.
    std::optional<QString> objective;
    std::optional<QString> subagent_id;
    std::optional<QString> child_session_id;
    std::optional<qint64> depth;
    std::optional<qint64> duration_ms;
    std::optional<QString> control_status;
    /// agentMessage: the response's tokens; subagent: the child's transitive tokens.
    std::optional<AiTokenUsage> usage;
    std::optional<AiSubagentItemResult> result;
    /// toolCall: durably backgrounded, and by whom.
    std::optional<bool> background;
    std::optional<QString> background_initiator;
    std::optional<qint64> exit_code;
    /// toolCall / subagent / compaction: a call billed on top of tokens.
    std::optional<QString> paid;
    /// agentMessage: the sources the reply cites.
    std::optional<QList<AiCitation>> citations;
    /// agentMessage: the response's dollar estimate, a canonical non-negative decimal string.
    std::optional<QString> cost_usd;
    /// workflow: the run's handle, entry, script and trigger, its children and closing message.
    std::optional<QString> workflow_run_id;
    std::optional<QString> entry_id;
    std::optional<QString> script_id;
    std::optional<QString> trigger_source;
    std::optional<QJsonArray> children;
    std::optional<QString> message;
    /// When the item was recorded, an RFC 3339 string kept as it came.
    std::optional<QString> recorded_at;
    /// toolCall: the scrubbed argument preview while the arguments stream.
    std::optional<AiToolArgumentPreview> argument_preview;

    /// Derived rows only (never encoded): a notice's level, a failed turn's error kind.
    QString notice_level;
    QString error_kind;

    bool operator==(const AiTranscriptItem&) const = default;
};

/// True for the item kinds an item snapshot may carry on the wire.
[[nodiscard]] bool aiIsWireItemKind(const QString& kind) noexcept;
/// True for the item statuses the harness uses.
[[nodiscard]] bool aiIsKnownItemStatus(const QString& status) noexcept;
/// True while the item takes deltas and updates: its status is in-progress.
[[nodiscard]] bool aiItemIsOpen(const AiTranscriptItem& item) noexcept;
/// True for an argument-preview row: a tool call whose arguments are still streaming.
[[nodiscard]] bool aiItemIsArgumentPreview(const AiTranscriptItem& item) noexcept;
/// True for a canonical non-negative decimal dollar string ("0", "12", "0.5", never "01" or
/// "1.50").
[[nodiscard]] bool aiIsCanonicalUsdAmount(const QString& amount);

}  // namespace sak::ai
