// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_cancellation_token.h"
#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai/ai_tool_policy.h"

#include <QString>

#include <functional>
#include <memory>

namespace sak::ai {

class ChatSpendLedger;
class ConversationStore;
class IAiArtifactStore;

/// Where a running call reports while it works. The tool runner sets these; each is safe to call
/// from any thread, and an unset one does nothing (the report* helpers of AiToolCallContext).
struct AiToolCallReport {
    /// Streams text as the call's output (a command's stdout and stderr, a step's progress).
    std::function<void(const QString& text)> output;
    /// A one-line progress note for the chat's event list.
    std::function<void(const QString& text)> note;
    /// A file the call wrote into its chat's artifacts.
    std::function<void(const QString& path)> artifact_written;
};

/// @brief What one tool call runs with, captured when the call is dispatched and owned by it.
///
/// The assistant panel fills this on the GUI thread at dispatch (a chat tool call, a workflow
/// launch, a sub-agent's tool) and AiToolDispatcher hands it to the handler with the lease the
/// dispatch took. A handler reads its session, access mode and cancel route from here, never
/// from the panel: a session switch, a new chat or the panel's teardown while the call runs then
/// cannot redirect what it writes, widen what it may do, or swap state out from under a worker.
/// The panel's long-lived services stay on the panel (the app-action registry, package managers,
/// skill and workflow catalogs, MCP pool): nothing replaces them while it lives, and
/// AiAssistantPanel::release keeps it alive until its tool work has stopped.
struct AiToolCallContext {
    /// The chat the call was dispatched in; empty when none was open.
    QString session_id;
    /// A store bound to session_id (ConversationStore::sessionSnapshot). Const on purpose: a
    /// call writes artifacts through it, which land in its own chat whatever the panel opens
    /// meanwhile, but it cannot write the session's manifest from a stale copy. Records that
    /// touch the manifest (commands, memory) go back through the panel, which drops them when
    /// the call's chat is no longer the open one. Null when the panel had no store.
    std::shared_ptr<const ConversationStore> session_store;
    /// Where the call's files go when it is not the chat's: a Workflows-tab run's own folder
    /// (AiRunArtifactStore). Null: the chat's artifacts, through session_store
    /// (aiToolArtifactStore()).
    std::shared_ptr<const IAiArtifactStore> artifacts;
    /// The access mode the user had selected when the call was dispatched.
    AiAccessMode access_mode{AiAccessMode::Invalid};
    /// The session's tool-policy ceiling for that access mode.
    AiToolPolicy session_policy{AiToolPolicy::NoLocalExecution};
    /// The run's cancel route. It shares state with the panel's token, so Stop and teardown
    /// reach the call; an invalid token never reads as cancelled.
    CancellationToken cancel_token;
    /// The user's request for the turn the call belongs to.
    QString user_message;
    /// Set by AiToolDispatcher for a dispatch that holds a mutating lease: the lease this call
    /// runs under, released by the dispatcher when the handler returns. Empty otherwise.
    QString lease_id;
    /// Where the call reports while it runs; set by the tool runner, empty elsewhere.
    AiToolCallReport report;
    /// The chat's model route when the call was judged: what a sub-agent the call spawns
    /// talks to (delegate_subagent). Empty when the caller has none.
    QString model_vendor_id;
    QString model;
    /// That route's vendor offers hosted web search for the model.
    bool hosted_web_search{false};
    /// The chat's dollar cap (ChatSpendLedger, D8): a sub-agent's requests reserve against
    /// it as the chat's own do. Null when the caller has none; delegate_subagent then
    /// refuses.
    std::shared_ptr<ChatSpendLedger> chat_spend;
    /// Unattended's one up-front danger confirmation was accepted for the call's session
    /// (D-C6), as the permission judge reads it (AiPermissionSessionState).
    bool unattended_confirmed{false};

    [[nodiscard]] bool cancellationRequested() const noexcept {
        return cancel_token.isValid() && cancel_token.isCancellationRequested();
    }

    /// Reports @p text as the call's output, when a report sink is set.
    void reportOutput(const QString& text) const {
        if (report.output) {
            report.output(text);
        }
    }
    /// Reports @p text as a progress note, when a report sink is set.
    void reportNote(const QString& text) const {
        if (report.note) {
            report.note(text);
        }
    }
    /// Reports @p path as an artifact the call wrote, when a report sink is set.
    void reportArtifact(const QString& path) const {
        if (report.artifact_written) {
            report.artifact_written(path);
        }
    }

    /// The cancel check a long operation polls; it holds its own copy of the token, so it stays
    /// valid on any thread and after this context is gone.
    [[nodiscard]] std::function<bool()> cancelCheck() const {
        return [token = cancel_token] {
            return token.isValid() && token.isCancellationRequested();
        };
    }
};

}  // namespace sak::ai
