// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_tool_family_handler.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

/// @file ai_session_search_tool_handler.h
/// @brief sak_session_search, headless: a text search over the saved AI chats, through the
/// call's own chat store, returning each hit's chat, source, score, snippet and time. Needs no
/// service: the store comes with the call's context.

namespace sak::ai {

class AiSessionSearchToolHandler final : public IAiToolFamilyHandler {
public:
    /// The most hits one call returns, and how many it returns when it names no max_results.
    static constexpr int kMaxResults = 100;
    static constexpr int kDefaultMaxResults = 25;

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

    /// Searches the saved chats for @p arguments' query and returns the tool's result.
    [[nodiscard]] static QJsonObject search(const AiToolCallContext& context,
                                            const QJsonObject& arguments);
    /// Why @p arguments cannot be searched for (no query); empty when they can.
    [[nodiscard]] static QString requestError(const QJsonObject& arguments);
};

}  // namespace sak::ai
