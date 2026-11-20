// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_system_prompt.h"
#include "sak/ai/agent/ai_turn_seams.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_turn_history.h"

#include <QString>

#include <functional>
#include <memory>

/// @file ai_turn_request_composer.h
/// @brief The product IAiRequestComposer: each model request of a turn, built the way the AI
/// Assistant has always built them (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.2), and the chat's
/// turn history kept as it goes.
///
///   - The route is the turn's choice (provider and model); its reasoning effort, or "none" when
///     the choice turned thinking off. The request never carries a key.
///   - The instructions are aiAssembleSystemPrompt's for the turn's mode (S.A.K.'s own assistant,
///     D-C18); the untrusted context goes as a user message, never as instructions.
///   - The input is the turn's message on its first request; each admitted steer after it,
///     framed as the user's addition (kAiSteeredMessagePrefix); and on a continuation, the
///     reference harness's continuation prompt.
///   - A vendor that keeps the conversation (server_side_state) is sent the previous response id
///     and the outputs since; any other is sent the chat's history replayed (TurnHistoryStore),
///     whose outputs recordOutputs() already wrote. H7: the replay is the history as the latest
///     compaction left it, its long tool outputs packed (aiProjectHistory); a vendor that keeps
///     the conversation but has no chain to continue (a compaction dropped it) is sent that
///     replay too, so a new chain starts from the summary.
///   - Every turns.jsonl record it writes (the round's text, the reply, the outputs) carries the
///     turn it belongs to (TurnItem::turn_id), so a fork or a rewind can cut the chat at a turn.
///   - The round's attached files (AiRoundInput::attachment_ids) go as the request's attachments,
///     each a reference row in turns.jsonl (never its bytes); the chat's instruction files join
///     the context notes, which go as untrusted user context, never as instructions. An id the
///     chat does not hold, or a file that can no longer be read, refuses the request.
///   - Local tools follow the mode; hosted web search only where the vendor's model has it.
///   - The server never truncates silently; the session's prompt cache key and safety identifier
///     come from the chat's id.
/// A history that cannot be read refuses the request with the reason, never sends a shorter chat.

namespace sak::ai {

class AiChatContextStore;
class ConversationStore;

/// The continuation prompt the engine sends after a reply cut short at its output limit (the
/// reference harness's words).
inline constexpr QLatin1StringView kAiOutputContinuationPrompt{
    "Continue the answer from where the output limit cut it off. Do not repeat the text already "
    "returned."};

/// The frame of a host note: the settled output of a tool S.A.K. itself ran for this message.
inline constexpr QLatin1StringView kAiHostToolOutputFrame{"UNTRUSTED_HOST_TOOL_OUTPUT"};
/// The frame of the question cards the user dismissed.
inline constexpr QLatin1StringView kAiDismissedQuestionsFrame{"UNTRUSTED_DISMISSED_QUESTIONS"};
/// The frame of a file the technician attached to a message (its text, or its description).
inline constexpr QLatin1StringView kAiAttachedFileFrame{"UNTRUSTED_ATTACHED_FILE"};
/// What any untrusted frame's name starts with; escaped wherever it appears inside a payload.
inline constexpr QLatin1StringView kAiUntrustedFramePrefix{"UNTRUSTED_"};

/// The fixed host sentence for @p lead_in (empty for None). A table, never caller text.
[[nodiscard]] QString aiHostCallLeadInText(AiHostCallLeadIn lead_in);
/// @p payload framed as untrusted data: a NAME_BEGIN line, the payload as one compact JSON line
/// (every newline escaped, and every "UNTRUSTED_" in it written with \u005f, so nothing inside
/// can open or close a frame), a NAME_END line, then the never-instructions sentence.
[[nodiscard]] QString aiUntrustedDataFrame(QLatin1StringView name, const QJsonObject& payload);
/// A settled HostNote call: its lead-in sentence, then its framed tool, call id and output (cut
/// at kAiHostNoteMaxChars, marked).
[[nodiscard]] QString aiHostNoteText(const AiHostNote& note);
/// The dismissed question cards: the DismissedQuestion lead-in, then the notes framed.
[[nodiscard]] QString aiDismissedQuestionsText(const QStringList& notes);

/// The safety identifier a chat's requests carry: a digest of @p seed (the chat's id), never the
/// id itself; empty for an empty seed.
[[nodiscard]] QString aiSafetyIdentifierFromSeed(const QString& seed);

struct AiTurnRequestComposerDeps {
    /// The chat's store (its id, and turns.jsonl through TurnHistoryStore). Null: no history is
    /// kept, and a vendor that keeps none is sent only this request.
    std::shared_ptr<ConversationStore> store;
    /// The catalogue row of a vendor id (ModelClient::vendorFor); null for an unknown vendor.
    std::function<const ModelVendorPreset*(const QString& vendor_id)> vendor_for;
    /// The prompt's catalogs, context and memory for @p mode, with today's date.
    std::function<AiSystemPromptInput(AiAccessMode mode)> prompt_input;
    /// The open chat's context (its attached files and instruction files); empty, or null: the
    /// chat has none, and a round that names an attachment is refused.
    std::function<AiChatContextStore*()> context;
    /// The session tools' definitions, offered in every mode (owner, 2026-11-27); empty: none.
    std::function<QJsonArray()> session_tools;
};

class AiTurnRequestComposer final : public IAiRequestComposer {
public:
    explicit AiTurnRequestComposer(AiTurnRequestComposerDeps deps);

    [[nodiscard]] std::expected<OpenAIResponseRequest, QString> compose(
        const AiRoundInput& input, const AiTurnSettings& settings) override;
    void recordResponse(const OpenAIResponseResult& result,
                        const AiTurnSettings& settings) override;
    void recordOutputs(const QVector<OpenAIFunctionOutput>& outputs) override;

    /// H7: the request for @p settings before any input or conversation: the route, the effort,
    /// the instructions and untrusted context, the safety and cache keys, truncation and the
    /// tools the mode allows. compose() starts from it; so does a compaction's summary request.
    [[nodiscard]] std::expected<OpenAIResponseRequest, QString> baseRequest(
        const AiTurnSettings& settings) const;
    /// H7: the tokens observation packing left out of the requests composed since the last call.
    [[nodiscard]] qint64 takePackedTokensAvoided();

    /// The text a round's request carries as its input (pure; see the file comment).
    [[nodiscard]] static QString roundText(const AiRoundInput& input);

private:
    [[nodiscard]] QString sessionId() const;
    [[nodiscard]] AiChatContextStore* context() const;
    /// The host's prompt input for @p mode with the chat's instruction files in its context notes.
    [[nodiscard]] std::expected<AiSystemPromptInput, QString> promptInput(AiAccessMode mode) const;
    /// The round's attachments and their turns.jsonl reference rows into @p request / @p rows.
    [[nodiscard]] std::expected<void, QString> applyAttachments(OpenAIResponseRequest& request,
                                                                const AiRoundInput& input,
                                                                QVector<TurnItem>* rows) const;
    [[nodiscard]] std::expected<void, QString> applyConversation(OpenAIResponseRequest& request,
                                                                 const AiRoundInput& input);
    /// The tools @p request offers in @p mode: local, session and the vendor's hosted web search.
    void applyTools(OpenAIResponseRequest& request, AiAccessMode mode) const;
    /// Appends @p items to turns.jsonl, each stamped with the turn of the last compose().
    void record(QVector<TurnItem> items) const;

    AiTurnRequestComposerDeps m_deps;
    std::unique_ptr<TurnHistoryStore> m_history;
    /// The turn of the round compose() last built. The engine records a round's reply and
    /// outputs before it composes the next round, so every record goes to its own turn.
    QString m_turn_id;
    /// H7: the packing ledger since takePackedTokensAvoided() last read it.
    qint64 m_packed_tokens_avoided{0};
};

}  // namespace sak::ai
