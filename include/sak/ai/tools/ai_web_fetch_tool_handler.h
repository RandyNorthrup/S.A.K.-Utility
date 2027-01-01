// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/ai/tools/ai_web_fetch.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

/// @file ai_web_fetch_tool_handler.h
/// @brief web_fetch, headless: one public HTTPS page read as text for the model, by the guarded
/// fetch in ai_web_fetch.h. Tool class Network; it writes nothing on the PC and nothing into the
/// chat's artifacts. prepare() runs the URL's own checks (scheme, credentials, length, reserved
/// names, a literal non-public address), so a refused URL never reaches the judge; every DNS
/// answer is judged when execute() resolves it. execute() blocks on the worker, polls the call's
/// Stop and never asks anyone.

namespace sak::ai {

class AiWebFetchToolHandler final : public IAiToolFamilyHandler {
public:
    /// The product's: this PC's resolver and the pinned HTTPS transport.
    AiWebFetchToolHandler();
    /// Another resolver and transport (a test's). The address rule is the fetcher's, not
    /// theirs: whatever @p deps' resolver answers is judged before anything connects.
    explicit AiWebFetchToolHandler(AiWebFetchDeps deps);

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

    /// The tool result for @p outcome: success with the page's facts and its framed text, a
    /// redirect to another host handed back (success, moved), or the refusal's id and sentence.
    [[nodiscard]] static QJsonObject resultFor(const AiWebFetchOutcome& outcome);

private:
    AiWebFetcher m_fetcher;
};

}  // namespace sak::ai
