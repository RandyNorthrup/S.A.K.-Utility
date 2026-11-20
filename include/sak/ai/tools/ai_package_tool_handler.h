// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_package_tool_planner.h"
#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/chocolatey_manager.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <functional>
#include <vector>

/// @file ai_package_tool_handler.h
/// @brief sak_package_manager, headless: the bundled Chocolatey's version, search, outdated,
/// is_installed and installed_version reads, and the install, uninstall and upgrade changes. An
/// install of a package already present is skipped and says so. The family never asks: the
/// tool runner judges a change before it runs. The one caller that still asks inside the call
/// (the old AI panel, until phase F) hands run() a ChangeGate.

namespace sak::ai {

class AiPackageToolHandler final : public IAiToolFamilyHandler {
public:
    /// Asked once a change has passed its preflight, with the change's preview. An empty object
    /// lets the change run; anything else is the call's result and the change does not run.
    using ChangeGate =
        std::function<QJsonObject(const AiToolCallContext& context, const QString& preview)>;

    /// @p chocolatey is not owned and must outlive the handler; null means no package manager.
    explicit AiPackageToolHandler(ChocolateyManager* chocolatey);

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

    /// One sak_package_manager call; @p gate (may be empty) is asked before a change runs.
    [[nodiscard]] QJsonObject run(const AiToolCallContext& context,
                                  const QJsonObject& arguments,
                                  const ChangeGate& gate) const;
    /// The search result of one or more queries ("queries", else @p query), as the tool returns it.
    [[nodiscard]] QJsonObject searchResult(const AiToolCallContext& context,
                                           const QJsonObject& arguments,
                                           const QString& query) const;
    /// True when the bundled package manager is there and initialized.
    [[nodiscard]] bool available() const;

    /// What the card shows for a change: "Install Chocolatey package 'git' ...".
    [[nodiscard]] static QString changePreview(const QString& operation,
                                               const QString& package_id,
                                               const QString& version);
    [[nodiscard]] static bool isReadOperation(const QString& operation);
    [[nodiscard]] static bool isChangeOperation(const QString& operation);
    /// The trimmed, lower-cased package id, or empty when it carries any character outside
    /// [a-z0-9_.+-] or is over-long: refused, never repaired into a different package.
    [[nodiscard]] static QString safePackageToken(const QString& value);
    [[nodiscard]] static QJsonArray packageInfoToJson(
        const std::vector<ChocolateyManager::PackageInfo>& packages);

private:
    [[nodiscard]] QJsonObject queryOperation(const AiToolCallContext& context,
                                             const QJsonObject& arguments,
                                             const AiPackageToolPlan& plan) const;
    [[nodiscard]] QJsonObject packageOperation(const AiToolCallContext& context,
                                               const AiPackageToolPlan& plan,
                                               const ChangeGate& gate) const;
    [[nodiscard]] QJsonObject preflight(const AiToolCallContext& context,
                                        const AiPackageToolPlan& plan) const;
    [[nodiscard]] QJsonObject readResult(const QString& operation, const QString& package_id) const;
    [[nodiscard]] QJsonObject alreadyInstalledResult(const AiToolCallContext& context,
                                                     const AiPackageToolPlan& plan,
                                                     const QString& installed_version) const;
    [[nodiscard]] QJsonObject executeChange(const AiToolCallContext& context,
                                            const AiPackageToolPlan& plan,
                                            const QString& preview) const;
    [[nodiscard]] QJsonObject runChange(const AiPackageToolPlan& plan) const;
    [[nodiscard]] QJsonObject versionResult() const;

    ChocolateyManager* m_chocolatey;
};

}  // namespace sak::ai
