// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_tool_family_handler.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

/// @file ai_skill_tool_handler.h
/// @brief sak_skill, headless: "list" returns the skill catalog (ids, titles and descriptions,
/// never a body) and "load" returns one skill's full guidance by skill_id. A read of the app's
/// own skill store: nothing on the PC, the disk or the network, allowed under every policy.

namespace sak::ai {

class SkillStore;

class AiSkillToolHandler final : public IAiToolFamilyHandler {
public:
    /// @p skills is not owned and must outlive the handler; null means no skill store.
    explicit AiSkillToolHandler(const SkillStore* skills);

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

    /// One sak_skill call: the catalog, one skill's body, or why neither can be returned.
    [[nodiscard]] QJsonObject run(const QJsonObject& arguments) const;

private:
    [[nodiscard]] QJsonObject listResult() const;
    [[nodiscard]] QJsonObject loadResult(const QJsonObject& arguments) const;

    const SkillStore* m_skills;
};

}  // namespace sak::ai
