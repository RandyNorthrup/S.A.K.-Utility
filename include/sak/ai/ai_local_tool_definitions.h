// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_local_tool_definitions.h
/// @brief The assistant's local tools (run_powershell, sak_app_action, ...) as JSON schemas.
///
/// One tool list for every wire (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.2): written in the
/// Responses shape (type "function", name, description, strict parameters with
/// additionalProperties false), and translated by each wire that needs another shape. Moved
/// unchanged out of openai_responses_client.cpp.

#include <QJsonArray>

namespace sak::ai {

[[nodiscard]] QJsonArray localToolDefinitions();

struct OpenAIResponseRequest;

/// The tools @p request offers, in the local tools' form: the local tools when
/// enable_local_tools, then the session tools when enable_session_tools, each name once (the
/// first one wins). Every wire sends exactly this list, and none when it is empty.
[[nodiscard]] QJsonArray offeredToolDefinitions(const OpenAIResponseRequest& request);

}  // namespace sak::ai
