// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_subagent_runner.h"
#include "sak/ai/tools/ai_subagent_child_calls.h"
#include "sak/ai/tools/ai_tool_family_handler.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

/// @file ai_subagent_tool_handler.h
/// @brief delegate_subagent, headless: the overseer's internal tool that runs ONE scoped
/// objective on a sub-agent and returns its structured result. There are no roles, no agent
/// presets and nothing a user selects (owner ruling D-C19); every sub-agent is the same one.
///
/// What it runs with comes from the call's context, captured when the call was judged, never from
/// a widget: the model route (model_vendor_id, model, hosted_web_search), the chat's dollar cap
/// (chat_spend), the user's request, the access mode and the policy ceiling. The sub-agent's
/// policy is the requested one clamped to that ceiling (clampToolPolicy, by subset).
///
/// Spend: every request of the sub-agent reserves its worst case against the SAME ledger as the
/// chat's own requests, before it is sent (ChatSpendLedger, through the model client the maker
/// builds); a refusal ends the sub-agent with the cap's own sentence. A call whose context has no
/// ledger is refused, so a sub-agent is never run uncounted.
///
/// The sub-agent's own tool calls go through an @ref IAiToolRunner (@ref
/// AiSubagentChildCallExecutor): refused structurally, judged, run and settled exactly once each,
/// and canceled with the spawning call. execute() returns only after every child call it started
/// has settled.

namespace sak::ai {

class ChatSpendLedger;
class ModelCredentialSource;
class ModelPriceBook;
class ModelVendorRegistry;

/// The sub-agent's wall clock: the bound the panel has always given it (its workflow bound).
inline constexpr int kAiSubagentWallClockTimeoutMs = 300'000;

/// What one sub-agent's model client is made for: the spawning call's chat and route.
struct AiSubagentClientRoute {
    /// The chat's dollar cap; each request of the sub-agent reserves against it before it is sent.
    std::shared_ptr<ChatSpendLedger> spend;
    /// The route's vendor offers hosted web search for the model.
    bool hosted_web_search{false};
};

/// Makes the model client of one sub-agent run, on the worker that runs it.
using AiSubagentClientMaker =
    std::function<std::unique_ptr<IAiModelClient>(const AiSubagentClientRoute& route)>;

/// The product's maker: a MultiVendorModelClient on @p credentials, costed with @p prices (null:
/// the vendor rows and the catalog alone), routed by @p vendors (null: the built-in catalog;
/// not owned, it must outlive every sub-agent), spending against the route's ledger. Empty when
/// @p credentials is null.
[[nodiscard]] AiSubagentClientMaker aiSubagentModelClientMaker(
    std::shared_ptr<const ModelCredentialSource> credentials,
    std::shared_ptr<ModelPriceBook> prices,
    const ModelVendorRegistry* vendors = nullptr);

class AiSubagentToolHandler final : public IAiToolFamilyHandler {
public:
    struct Services {
        /// The runner the sub-agent's own tool calls go through. Not owned: it must outlive the
        /// family's calls (its owner cancels and waits for idle first). Null refuses every call.
        IAiToolRunner* child_runner{nullptr};
        /// Makes each sub-agent's model client; empty refuses every call.
        AiSubagentClientMaker make_client;
        /// The child runner serializes mutations through a lease manager (the judge's fact).
        bool lease_manager_available{false};
        int wall_clock_timeout_ms{kAiSubagentWallClockTimeoutMs};
        int child_stop_grace_ms{kAiSubagentChildStopGraceMs};
    };

    explicit AiSubagentToolHandler(Services services);

    [[nodiscard]] QStringList toolNames() const override;
    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override;
    /// Refuses a call with no objective, a call whose context has no spend ledger, and every call
    /// while the family has no child runner or no client maker.
    void prepare(const QString& tool_name,
                 const QJsonObject& arguments,
                 const AiToolCallContext& context,
                 AiToolPreparation* preparation) const override;
    /// Runs the sub-agent to its end (blocking; on a worker) and returns its result JSON:
    /// AiSubagentResult::toJson plus success, delegated_objective, effective_tool_policy and
    /// settled_tool_calls.
    [[nodiscard]] QJsonObject execute(const QString& tool_name,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& decision) const override;

private:
    [[nodiscard]] QString refusalFor(const QJsonObject& arguments,
                                     const AiToolCallContext& context) const;

    Services m_services;
    std::shared_ptr<const AiToolRunnerLink> m_link;
};

}  // namespace sak::ai
