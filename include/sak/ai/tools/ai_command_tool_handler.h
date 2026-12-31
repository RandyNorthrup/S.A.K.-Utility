// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_execution_broker.h"
#include "sak/ai/tools/ai_elevation_holds.h"
#include "sak/ai/tools/ai_tool_family_handler.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace sak {
class ElevationBroker;
}

/// @file ai_command_tool_handler.h
/// @brief run_powershell, run_cmd and run_process, headless. A call is read by the chat path's
/// own planner (AiCommandToolPlanner::buildPlan, under the call's session policy), so the judge
/// and the card see what the chat path has always shown: the guard's block and approval reason,
/// the policy request and the display-safe preview. A standard call runs on a hosted job thread
/// in an ExecutionBroker of its own (the command and everything it starts in one kill-on-close
/// Job), streaming stdout and stderr through the call's report sink; a Stop cancels the broker,
/// which ends the whole process tree. An administrator call (requires_admin, which only
/// run_powershell may set) goes to the elevated helper through ElevationBroker::executeTask on
/// the calling worker, as the chat path's elevated runner does; with no ElevationBroker it is
/// refused. The result is the JSON the chat path sends the model. The family never asks anyone,
/// never touches a widget and holds no panel.

namespace sak::ai {

class AiCommandToolHandler final : public IAiToolFamilyHandler {
public:
    /// Records one finished command in its chat's records (the chat path's command record).
    /// Called on the worker thread that ran the command, so it must be safe to call there.
    using CommandRecorder = std::function<void(
        const AiToolCallContext& context, const QString& preview, const QJsonObject& result_json)>;

    /// What the family runs with; none of it is owned.
    struct Services {
        /// The elevated helper's broker. Null: every administrator call is refused.
        ElevationBroker* elevation{nullptr};
        /// Records each finished command; may be empty.
        CommandRecorder record_command;
        /// The holds on that broker's helper; an elevated command marks its task there, so a
        /// last release while it runs waits for it. May be null.
        std::shared_ptr<AiElevationHolds> elevation_holds;
    };

    /// The model-facing preview a result carries is cut to this many characters.
    static constexpr qsizetype kResultPreviewMaxChars = 1200;
    /// The most text one call streams through its report sink; past it a marker is reported
    /// once and the rest of the output is not streamed (the result still carries its capped
    /// stdout and stderr).
    static constexpr qsizetype kMaxStreamedOutputChars = qsizetype{4} * 1024 * 1024;
    /// What every command id this family allocates starts with ("tool_cmd_001").
    static constexpr QLatin1StringView kCommandIdPrefix{"tool_cmd_"};

    AiCommandToolHandler() = default;
    explicit AiCommandToolHandler(Services services);

    [[nodiscard]] QStringList toolNames() const override;
    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override;
    void prepare(const QString& tool_name,
                 const QJsonObject& arguments,
                 const AiToolCallContext& context,
                 AiToolPreparation* preparation) const override;
    [[nodiscard]] QJsonObject execute(const QString& tool_name,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& decision) const override;

    /// The result the model gets for a finished command: AiCommandResult::toJson(), a boolean
    /// success (it started, was neither canceled nor timed out, exited normally with code 0),
    /// the command id and the redacted @p preview cut to kResultPreviewMaxChars.
    [[nodiscard]] static QJsonObject resultJson(const QString& command_id,
                                                const QString& preview,
                                                const AiCommandResult& result);

    /// Runs @p request's PowerShell command in the elevated helper (its "RunPowerShell" task),
    /// synchronously, and converts the helper's reply. Blocks for the UAC prompt and the run;
    /// call it on a worker thread. The result is marked elevated.
    [[nodiscard]] static AiCommandResult runElevatedPowerShell(ElevationBroker& elevation,
                                                               const AiCommandRequest& request);

private:
    /// Runs a planned, non-elevated call on a hosted job and returns how it ended.
    [[nodiscard]] static AiCommandResult runStandard(const QString& tool_name,
                                                     const AiCommandRequest& request,
                                                     const QString& command_id,
                                                     const AiToolCallContext& context);
    /// Runs a planned administrator call through the elevated helper on this thread, relaying
    /// a Stop to the helper while it runs.
    [[nodiscard]] AiCommandResult runElevated(const AiCommandRequest& request,
                                              const QString& command_id,
                                              const AiToolCallContext& context) const;

    Services m_services;
};

}  // namespace sak::ai
