// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_command_tool_handler.h"
#include "sak/ai/tools/ai_elevation_holds.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/ai/tools/ai_screenshot_tool_handler.h"
#include "sak/ai/tools/ai_subagent_tool_handler.h"

#include <QObject>

#include <atomic>
#include <functional>
#include <memory>

/// @file ai_product_tool_runner.h
/// @brief The product's tool runner, built from app-owned services: what the chat session (H4)
/// and the Workflows engine run every tool call through. makeProductToolRunner() wires every
/// headless tool family onto the services it is given (none owned, no panel); AiToolServiceHost
/// owns one set of those services for an owner that has none of its own.

namespace sak {
class AppActionRegistry;
class AppActionService;
class ChocolateyManager;
class ElevationBroker;
class PackageListManager;
class QuickActionController;
}  // namespace sak

namespace sak::flow {
class IFlowChatRuns;
}  // namespace sak::flow

namespace sak::ai {

class AiLeaseManager;
class IAiChatRunEvents;
class AiMcpSessionPool;
class AiToolHealthLedger;
class SkillStore;

/// The services the tool families run on. Nothing here is owned; each must outlive the runner.
/// A null service leaves its family refusing every call plainly (the family says which).
struct AiToolServices {
    /// Serializes calls that change the PC; without it a call that needs a lease is refused.
    AiLeaseManager* leases{nullptr};
    /// Suppresses a tool that keeps failing; may be null.
    AiToolHealthLedger* health{nullptr};
    /// S.A.K. runs elevated (ElevationManager::isElevated()).
    bool host_elevated{false};
    ChocolateyManager* chocolatey{nullptr};
    PackageListManager* package_lists{nullptr};
    /// True while an offline operation runs; shared with whoever shows busy state.
    std::shared_ptr<std::atomic_bool> offline_running;
    /// The AI and flow side's OWN elevated broker, never ElevationBroker::sessionBroker().
    ElevationBroker* elevation{nullptr};
    /// The holds on that broker's helper (AiElevationHolds); an elevated command marks its task.
    std::shared_ptr<AiElevationHolds> elevation_holds;
    /// Records each finished command in the call's chat; may be empty.
    AiCommandToolHandler::CommandRecorder record_command;
    const AppActionService* app_actions{nullptr};
    const AppActionRegistry* app_action_registry{nullptr};
    const SkillStore* skills{nullptr};
    /// The GUI-thread screen capture (sak::grabPrimaryScreenPng through a queued call).
    AiScreenshotToolHandler::ScreenGrab screen_grab;
    /// The MCP session pool the gateway family runs Win32 MCP tools on; shared because a
    /// running call holds the family and the family holds the pool. Its owner reaps idle
    /// servers. Null: every win32_mcp_call is refused.
    std::shared_ptr<AiMcpSessionPool> mcp_pool;
    /// Called on a gateway call's worker when it returns; the pool's owner re-arms its reap.
    std::function<void()> mcp_call_finished;
    /// Makes each sub-agent's model client (delegate_subagent). Empty: delegate_subagent
    /// refuses every call.
    AiSubagentClientMaker subagent_client;
    /// The runner a sub-agent's own tool calls go through. Not owned. Null: the runner
    /// makeProductToolRunner builds (child calls share its lease, health and observers).
    IAiToolRunner* subagent_tool_runner{nullptr};
    /// Where a Workflows run's events go: the run_workflow/flow_step sink forwards every event
    /// of a run to it, unchanged and in order, on the GUI thread, with the run's chat id and
    /// the call id open on that run (include/sak/ai/agent/ai_chat_run_events.h). Not owned.
    /// Null: each event is dropped and logged.
    IAiChatRunEvents* chat_runs{nullptr};
    /// The Workflows engine's chat runs (run_workflow and flow_step). Not owned; lives on the
    /// runner's thread. Null: the runner has no workflow family.
    flow::IFlowChatRuns* flow_runs{nullptr};
};

/// The runner with every headless family on @p services. Null (logged) if a family cannot be
/// added, which is a programming error (two families claiming one tool name).
[[nodiscard]] std::unique_ptr<AiFamilyToolRunner> makeProductToolRunner(
    const AiToolServices& services, QObject* parent = nullptr);

/// One owned set of the services above, for an owner with none of its own (the chat session's
/// host). Build it on the GUI thread, when the first session needs it, never at start-up.
class AiToolServiceHost {
public:
    /// @p quick_actions: the application's quick-action controller the app actions run on.
    /// @p screen_grab: the GUI-thread capture the screenshot family calls.
    AiToolServiceHost(std::shared_ptr<QuickActionController> quick_actions,
                      AiScreenshotToolHandler::ScreenGrab screen_grab);
    /// Retires its own elevated helper (never another owner's).
    ~AiToolServiceHost();
    AiToolServiceHost(const AiToolServiceHost&) = delete;
    AiToolServiceHost& operator=(const AiToolServiceHost&) = delete;
    AiToolServiceHost(AiToolServiceHost&&) = delete;
    AiToolServiceHost& operator=(AiToolServiceHost&&) = delete;

    /// The services this host owns, for makeProductToolRunner().
    [[nodiscard]] AiToolServices services() const;
    [[nodiscard]] const std::shared_ptr<AiElevationHolds>& elevationHolds() const {
        return m_elevation_holds;
    }

private:
    struct Owned;
    std::unique_ptr<Owned> m_owned;
    std::shared_ptr<AiElevationHolds> m_elevation_holds;
    std::shared_ptr<std::atomic_bool> m_offline_running;
    AiScreenshotToolHandler::ScreenGrab m_screen_grab;
    std::shared_ptr<AiMcpSessionPool> m_mcp_pool;
};

}  // namespace sak::ai
