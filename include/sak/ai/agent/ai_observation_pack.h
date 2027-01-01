// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_compaction_history.h"

#include <QJsonObject>
#include <QLatin1StringView>
#include <QString>
#include <QVector>

/// @file ai_observation_pack.h
/// @brief Observation packing and recall_output (docs/AI_HARNESS_PORT_PLAN.md 0.3 and H7): the
/// reference harness's design (itself NVIDIA SoL-Pi's ObservationPack, upstream MIT), on S.A.K.'s
/// turn history. Pure functions.
///
/// A tool output longer than kAiObsPackThresholdChars rides whole for its first
/// kAiObsPackWholeSends requests, then as a placeholder naming its id (the call id), its size and
/// its first and last lines; the model pages the original back with recall_output. The swap is
/// sticky. An output longer than kAiObsPackImmediateChars is packed from its first send. A
/// placeholder that would not save at least half is not used (the recall round trip costs more).
///
/// The count of whole sends is DERIVED from the history, not kept beside it: every request the
/// model answered left its response in turns.jsonl, so an output has ridden whole once for each
/// response recorded after it, and the request being built is one more. A request that failed
/// before it was answered is not counted. Being derived, the packed state survives a restart, a
/// fork and a rewind exactly. A compaction starts the count over for the tail it keeps (from
/// AiCompactedHistory::fresh_from), as the reference's reset does.
///
/// Originals stay in turns.jsonl. recall_output reads them from the history as compacted: an
/// output a compaction summarized is gone from the conversation and its id is unknown. A recalled
/// page is the slice exactly as the tool returned it, framed as untrusted tool data between markers
/// made fresh for each recall, so the slice cannot close the frame itself.
///
/// On a vendor that keeps the conversation itself (previous_response_id) each output is sent once
/// and the vendor keeps it; packing then only applies past kAiObsPackImmediateChars, and a
/// compaction is what shrinks such a chat (it starts the chain again from the summary).

namespace sak::ai {

inline constexpr QLatin1StringView kAiRecallOutputToolName{"recall_output"};

/// The history a request carries with its packable outputs projected, and what that left out.
struct AiPackedHistory {
    QVector<TurnItem> items;
    /// The ledger's estimate of the tokens this request leaves out (an estimate, never a bill).
    qint64 tokens_avoided{0};
    qsizetype packed_outputs{0};
};

/// The estimated tokens of @p chars characters (the ledger's rule of thumb), rounded up.
[[nodiscard]] qint64 aiEstimatePackTokens(qsizetype chars);

/// @p history for the request about to be sent: each output over the threshold whole while it is
/// new, a placeholder once packed. Everything else is unchanged.
[[nodiscard]] AiPackedHistory aiPackHistory(const AiCompactedHistory& history);

/// What a request is sent of a chat that keeps no conversation of its own (or has no chain left):
/// @p items as the latest compaction left them, the long outputs packed, replayed for @p model_id
/// at @p vendor_id (TurnHistoryStore::replay's rules); and what packing left out.
struct AiProjectedHistory {
    QVector<OpenAIHistoryItem> history;
    qint64 tokens_avoided{0};
};
[[nodiscard]] AiProjectedHistory aiProjectHistory(const QVector<TurnItem>& items,
                                                  const QString& vendor_id,
                                                  const QString& model_id);

/// The placeholder for the output of @p call_id whose text is @p original; empty when packing would
/// not save at least half (or cannot fit under the threshold).
[[nodiscard]] QString aiPackPlaceholder(const QString& call_id, const QString& original);

/// recall_output's definition (a Responses "function" tool), offered while packing runs.
[[nodiscard]] QJsonObject aiRecallOutputDefinition();

/// What a recall_output call settles with: @p output is what the model gets; @p visible_output
/// and @p failure_reason are the row's.
struct AiRecallOutcome {
    QString output;
    QString visible_output;
    /// Empty when a page was read back.
    QString failure_reason;

    [[nodiscard]] bool ok() const noexcept { return failure_reason.isEmpty(); }
};

/// Pages a packed original of @p history back for the model's @p arguments_json ({id, offset?,
/// search?}), its frame marked with @p marker (hex; fresh for each recall).
[[nodiscard]] AiRecallOutcome aiRecallOutput(const AiCompactedHistory& history,
                                             const QString& arguments_json,
                                             const QString& marker);
/// The same with a fresh random marker of kAiObsPackMarkerBytes bytes.
[[nodiscard]] AiRecallOutcome aiRecallOutput(const AiCompactedHistory& history,
                                             const QString& arguments_json);

}  // namespace sak::ai
