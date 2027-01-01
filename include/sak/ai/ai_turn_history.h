// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_turn_history.h
/// @brief A chat's own record of its conversation, so a vendor that keeps none can be sent it.
///
/// OpenAI's API keeps the conversation on its server (previous_response_id). No other wire does,
/// and the ChatGPT plan route forbids it, so S.A.K. keeps the canonical items itself
/// (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.2): the technician's messages, attachments by
/// reference (never their bytes), the model's text, its function calls and their outputs, and its
/// reasoning items tagged with the vendor and model that wrote them. They go to
/// `ai_sessions/<id>/turns.jsonl`, written by ConversationStore's link-refusing append
/// (sak::no_follow) like transcript.jsonl, and redacted as the transcript is.
///
/// replay() turns them into the canonical request's history for a stateless wire. Its rules:
///  - a reasoning item goes back only to the vendor and model that wrote it (prior research's
///    "same-model" reasoning replay); otherwise it is dropped;
///  - a function call goes back only with its output, and an output only after its call: a turn
///    stopped between the two (Stop, a refused tool) leaves a pair no vendor accepts;
///  - an attachment goes back as a line naming it, not its content, which this turn's own
///    attachments carry while they are attached.

#include "sak/ai/openai_response_types.h"

#include <QJsonObject>
#include <QString>
#include <QVector>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>

namespace sak::ai {

class ConversationStore;

enum class TurnItemKind : std::uint8_t {
    UserMessage,
    Attachment,
    AssistantText,
    FunctionCall,
    FunctionOutput,
    Reasoning,
    /// H7 (compaction): the summary that stands for the turns before it (ai_compaction_history.h).
    /// A file holding one is refused by an S.A.K. build older than this kind.
    Compaction,
};

struct TurnItem {
    TurnItemKind kind{TurnItemKind::UserMessage};
    /// UserMessage and AssistantText.
    QString text;
    /// FunctionCall and FunctionOutput.
    QString call_id;
    /// FunctionCall.
    QString name;
    QString arguments_json;
    /// FunctionOutput.
    QString output;
    /// Attachment: what it is ("Image file", ...), its label and where it came from.
    QString attachment_kind;
    QString label;
    QString path;
    /// The vendor and model that produced an AssistantText, FunctionCall or Reasoning item.
    QString vendor_id;
    QString model_id;
    /// Reasoning: the vendor's own item, kept as it came.
    QJsonObject opaque;
    /// The chat turn the item belongs to (the harness's turn id), so a fork or a rewind can cut
    /// the history at a turn. Empty on a record written before turns were tagged.
    QString turn_id;
    /// H7 (compaction): Compaction only, the first turn its summary keeps verbatim after it (empty:
    /// none is kept).
    QString kept_from_turn_id;

    [[nodiscard]] QJsonObject toJson() const;
    /// Refuses (never guesses) an unknown kind, an item missing what its kind needs, or a
    /// turn_id that is not a string. A record without a turn_id is accepted (older files).
    [[nodiscard]] static std::expected<TurnItem, QString> fromJson(const QJsonObject& object);
};

class TurnHistoryStore {
public:
    explicit TurnHistoryStore(std::shared_ptr<ConversationStore> store);

    /// Appends @p items to the open session's turns.jsonl, redacted as transcript.jsonl is (a
    /// reasoning item's encrypted content is the vendor's ciphertext and is kept byte for byte).
    [[nodiscard]] bool append(const QVector<TurnItem>& items, QString* error_message) const;
    /// The items of @p session_id in order; empty optional, with the reason, when its file cannot
    /// be read or holds a record that is not a turn item.
    [[nodiscard]] std::optional<QVector<TurnItem>> load(const QString& session_id,
                                                        QString* error_message) const;

    /// The technician's message, then a reference item for each of @p attachments.
    [[nodiscard]] static QVector<TurnItem> userTurn(const QString& message,
                                                    const QVector<TurnItem>& attachments);
    /// What the model answered: its reasoning items, its text, its function calls, each tagged
    /// with @p vendor_id and @p model_id.
    [[nodiscard]] static QVector<TurnItem> responseTurn(const OpenAIResponseResult& result,
                                                        const QString& vendor_id,
                                                        const QString& model_id);
    [[nodiscard]] static QVector<TurnItem> functionOutputs(
        const QVector<OpenAIFunctionOutput>& outputs);

    /// The history to send @p model_id at @p vendor_id (see the file comment for the rules).
    [[nodiscard]] static QVector<OpenAIHistoryItem> replay(const QVector<TurnItem>& items,
                                                           const QString& vendor_id,
                                                           const QString& model_id);

private:
    std::shared_ptr<ConversationStore> m_store;
};

}  // namespace sak::ai
