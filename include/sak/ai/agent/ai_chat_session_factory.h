// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_approval_gate_recorder.h"
#include "sak/ai/agent/ai_chat_context.h"
#include "sak/ai/agent/ai_compaction.h"
#include "sak/ai/agent/ai_model_requester.h"
#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_tool_runner.h"
#include "sak/ai/agent/ai_system_prompt.h"
#include "sak/ai/agent/ai_tool_scheduler.h"
#include "sak/ai/agent/ai_turn_request_composer.h"
#include "sak/ai/agent/ai_vault_gate.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_report_render.h"

#include <QString>

#include <expected>
#include <functional>
#include <memory>
#include <optional>

/// @file ai_chat_session_factory.h
/// @brief The product AI chat session, wired: the one place the turn engine meets S.A.K.'s
/// services (docs/AI_HARNESS_PORT_PLAN.md 4). The chat view's host (the chat mount) builds one per
/// open chat and hands its session() to AiChatController, which drives it as IAiAgentSession.
///
/// The host owns the services and keeps them alive for the bundle's life: L4c's ModelClient (with
/// its spend ledger and price book: ChatSpendLedger is checked inside it before every request),
/// H3's tool runner (makeProductToolRunner), the approval service (whose context carries the
/// access mode and L4c's UnattendedSession, D-C6, with the native presenter for high-stakes
/// questions, D-C27), the credential store with the vault and its unlock dialog, the chat's
/// conversation store, and the model selection (D-C20).

namespace sak::ai {

class ModelClient;
class ModelCredentialStore;
class ModelSelection;

struct AiChatSessionServices {
    ModelClient* client{nullptr};
    IAiToolRunner* runner{nullptr};
    AiApprovalService* approvals{nullptr};
    ModelCredentialStore* credentials{nullptr};
    /// Null: a locked vault fails the turn with a plain reason.
    IAiVaultUnlockPresenter* vault_presenter{nullptr};
    std::shared_ptr<ConversationStore> store;
    /// The choice a starting turn takes (aiTurnSettingsFromSelection, usually).
    std::function<std::expected<AiTurnSettings, QString>()> take_turn_settings;
    /// The prompt's catalogs, context and memory for a mode.
    std::function<AiSystemPromptInput(AiAccessMode mode)> prompt_input;
    /// The session tools' definitions (H5's ask_user and todo_write, H7's recall_output);
    /// empty: none are offered.
    std::function<QJsonArray()> session_tools;
    /// What each tool call of a round runs with (chat, store snapshot, policy ceiling, cancel
    /// route, user message).
    std::function<AiToolCallContext(const AiToolRoundInput& round)> tool_context;
    /// Told when the chat's item log (items.jsonl) cannot be written; empty: logged only.
    std::function<void(const QString& reason)> item_log_failure;
    /// H5: whether a workflow may be started from the chat now (IFlowChatRuns::catalog() lists
    /// it); empty: every attached workflow is refused.
    std::function<bool(const QString& flow_id)> flow_listed;
    /// Where the chat may attach files from (the host's allowed roots through
    /// sak::no_follow::pathWithinRoot, which follows every link, so one leading out refuses).
    /// Empty, or no store: the chat has no context store and takes no attachments.
    AiChatPathAllowed path_allowed;
};

/// Everything one chat session is made of, owned together; destroyed in the reverse order.
class AiChatSessionBundle {
public:
    explicit AiChatSessionBundle(AiChatSessionServices services);
    ~AiChatSessionBundle();
    AiChatSessionBundle(const AiChatSessionBundle&) = delete;
    AiChatSessionBundle& operator=(const AiChatSessionBundle&) = delete;
    AiChatSessionBundle(AiChatSessionBundle&&) = delete;
    AiChatSessionBundle& operator=(AiChatSessionBundle&&) = delete;

    [[nodiscard]] AiAgentSession& session() noexcept { return *m_session; }
    /// H5: the chat's own tools in front of the shared runner (its question cards, its list, its
    /// workflow and sub-agent items); the app attaches it to AiChatRunRoutes by the chat's id.
    [[nodiscard]] AiSessionToolRunner& sessionTools() noexcept { return *m_session_tools; }
    /// H7: the chat's context stage (compaction, the meter, recall_output's reads).
    [[nodiscard]] AiCompaction& compaction() noexcept { return *m_compaction; }
    /// The open chat's context (its attached files and instruction files), for the host alone:
    /// its native file dialogs and pasted pictures add to it (AiChatContextStore::add). Null when
    /// the chat has no store or no path_allowed. Nothing on the model's or the page's side holds
    /// it.
    [[nodiscard]] AiChatContextStore* context() noexcept { return m_context.get(); }

    /// A new chat: the item log starts with it, and the context store points at it. Call once,
    /// before the first message.
    void startNewChat();
    /// Brings back the chat @p session_id (the store's open chat) from its folder before anything
    /// runs: its context first; then H6's aiPrepareChatOpening and aiOpenChat restore it, record
    /// the events the restore closed and the resume plan (calls that waited for an approval are
    /// judged again when the chat resumes), and attach the item log. Refused when the chat cannot
    /// be read, is not the store's open chat, or this session already started.
    [[nodiscard]] std::expected<void, QString> openChat(const QString& session_id);
    /// Forks the open chat through @p through_turn_id (its last finished turn when none) and
    /// returns a new bundle on the fork (the store's current chat), opened, holding this chat's
    /// context at the cut.
    [[nodiscard]] std::expected<std::unique_ptr<AiChatSessionBundle>, QString> fork(
        const std::optional<QString>& through_turn_id);
    /// Rewinds the open chat to before @p request's card and returns a new bundle on the
    /// rewound chat, opened, holding this chat's context at the cut, with the card's text in
    /// @p draft.
    [[nodiscard]] std::expected<std::unique_ptr<AiChatSessionBundle>, QString> rewind(
        const AiRewindRequest& request, QString* draft);
    /// H6: the open chat's report (aiWriteChatReport), written as a new file in the chat's own
    /// reports folder and nowhere else; its path, or why not. Refused while a turn runs or the
    /// chat compacts.
    [[nodiscard]] std::expected<QString, QString> writeReport(AiReportFormat format) const;

private:
    void makeSessionTools();
    void makeCompaction();
    void makeContext();
    void attachItemLog();
    /// H6: the item log (watching the runner's settlements too) and the approval cards' records.
    void makeChatLogs();
    /// H6: the open chat's history facts as its item log says once the opening wrote to it.
    void recordHistoryFactsOnOpen(const QString& session_id, const AiChatHistoryFacts& facts) const;
    /// H6's copy_context hook for a fork or a rewind of this chat (aiCopyChatContext): the
    /// source's context at the cut, written into the new chat before it is marked complete.
    [[nodiscard]] std::expected<void, QString> copyContextAcross(
        const QString& source_session_id,
        const QString& new_session_id,
        const QStringList& kept_turns) const;
    [[nodiscard]] std::expected<std::unique_ptr<AiChatSessionBundle>, QString> openCurrent();

    AiChatSessionServices m_services;
    std::unique_ptr<AiChatContextStore> m_context;
    std::unique_ptr<AiModelClientRequester> m_requester;
    std::unique_ptr<AiTurnRequestComposer> m_composer;
    std::unique_ptr<AiSessionToolRunner> m_session_tools;
    std::unique_ptr<AiToolScheduler> m_scheduler;
    std::unique_ptr<AiVaultGate> m_vault;
    std::unique_ptr<AiCompaction> m_compaction;  // H7
    std::unique_ptr<AiAgentSession> m_session;
    std::unique_ptr<AiSessionItemLog> m_item_log;
    std::unique_ptr<AiApprovalGateRecorder> m_gate_recorder;
};

/// The settings a starting turn takes from @p selection (ModelSelection::takeForTurn: a change
/// made while a turn runs applies from the next one) and @p mode, or why no turn can start: no
/// provider or model chosen, or no valid access mode.
[[nodiscard]] std::expected<AiTurnSettings, QString> aiTurnSettingsFromSelection(
    ModelSelection& selection, AiAccessMode mode);

}  // namespace sak::ai
