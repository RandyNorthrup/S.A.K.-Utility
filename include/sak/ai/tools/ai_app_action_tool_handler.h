// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/app_action_registry.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>
#include <optional>

namespace sak {
class AppActionService;
}

/// @file ai_app_action_tool_handler.h
/// @brief sak_app_action, headless: "list" returns the catalog of the app's own technician
/// actions, "run" runs one of them by id with its arguments. The action's descriptor is read
/// before the call is judged, so the judge and the card see what the action is: an unknown action,
/// a malformed argument payload or a catastrophic batch too large to review item by item is
/// refused, a catastrophic action asks for the explicit human confirmation, an administrator
/// action leads to a UAC prompt, and the card shows the confirmation preview (the action's title
/// and every argument, with invisible and reordering characters made visible). A run writes into a
/// staging folder of its own, which is published into the call's chat artifacts and removed
/// without following a link planted inside it. Stop reaches a cancellable action through the
/// call's cancel check. The family never asks; the old AI panel's in-call question (until phase
/// F) comes in through run()'s RunGate.

namespace sak::ai {

class AiAppActionToolHandler final : public IAiToolFamilyHandler {
public:
    /// Asked before a resolved action runs, with its descriptor and the argument summary the
    /// confirmation shows (@ref confirmDetail). std::nullopt lets the action run; an object is
    /// the call's result and the action does not run.
    using RunGate = std::function<std::optional<QJsonObject>(const AiToolCallContext& context,
                                                             const AppActionDescriptor& descriptor,
                                                             const QString& detail)>;

    /// What the family runs with; none of it is owned and both must outlive the handler.
    struct Services {
        /// Holds a run's staging folder for the actions that write files. Null: the app-action
        /// service is not built, and every call is refused.
        const AppActionService* service{nullptr};
        /// The actions the family lists and runs. Null: every call is refused.
        const AppActionRegistry* registry{nullptr};
    };

    explicit AiAppActionToolHandler(Services services);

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

    /// One sak_app_action call; @p gate (may be empty) is asked before a resolved action runs.
    [[nodiscard]] QJsonObject run(const AiToolCallContext& context,
                                  const QJsonObject& arguments,
                                  const RunGate& gate) const;
    /// Runs the action @p action_id with @p action_args (already parsed); @p gate as for run().
    [[nodiscard]] QJsonObject runAction(const AiToolCallContext& context,
                                        const QString& action_id,
                                        const QJsonObject& action_args,
                                        const RunGate& gate) const;
    /// True when the app-action service and its registry are there.
    [[nodiscard]] bool available() const;

    /// An action runs straight through the gate only when it is explicitly read-only AND carries
    /// no risk flag.
    [[nodiscard]] static bool isUngatedReadOnly(const AppActionDescriptor& descriptor);
    /// What a confirmation shows for a run: "Run app action '<title>'", the administrator note
    /// and @p detail.
    [[nodiscard]] static QString runPreview(const AppActionDescriptor& descriptor,
                                            const QString& detail);
    /// The confirmation's summary of @p action_args: an "items" batch one line per item with its
    /// permanent-deletion warnings on top, anything else one argument per line. Sets
    /// @p too_large_to_review (and returns nothing) for a catastrophic batch over what a human can
    /// vet in one confirmation.
    [[nodiscard]] static QString confirmDetail(const AppActionDescriptor& descriptor,
                                               const QJsonObject& action_args,
                                               bool* too_large_to_review);

private:
    /// A run the family can start: the resolved action and its confirmation summary.
    struct RunPlan {
        AppActionDescriptor descriptor;
        QString detail;
    };

    [[nodiscard]] QJsonObject listResult() const;
    [[nodiscard]] static std::expected<QJsonObject, QJsonObject> actionArguments(
        const QJsonObject& arguments);
    [[nodiscard]] std::expected<RunPlan, QJsonObject> planRun(const QString& action_id,
                                                              const QJsonObject& action_args) const;
    void prepareRun(const QJsonObject& arguments, AiToolPreparation* preparation) const;
    [[nodiscard]] QJsonObject startAction(const AiToolCallContext& context,
                                          const QString& action_id,
                                          const QJsonObject& action_args,
                                          const RunPlan& plan) const;
    [[nodiscard]] AppActionResult invokeWithStaging(const AiToolCallContext& context,
                                                    const QString& action_id,
                                                    const QJsonObject& action_args,
                                                    QString* error_message) const;
    static void cleanupStaging(const QString& staging_root,
                               AppActionResult* run,
                               QString* error_message);

    Services m_services;
};

}  // namespace sak::ai
