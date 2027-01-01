// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QJsonArray>

/// @file ai_session_tool_definitions.h
/// @brief The session's own tools as JSON schemas (phase H5): ask_user (a question card) and
/// todo_write (the task list). They run nothing on the PC, so they are offered in every access
/// mode, Chat and Research included. Same shape as localToolDefinitions() (Responses "function"
/// tools, strict parameters with additionalProperties false), translated by each wire that needs
/// another shape. A request carries them only when it opts in, so the old panel never sees them.

namespace sak::ai {

/// ask_user and todo_write; with @p offer_recall, H7's recall_output too (offered while
/// observation packing runs: the model pages a packed output back with it).
[[nodiscard]] QJsonArray aiSessionToolDefinitions(bool offer_recall = false);

}  // namespace sak::ai
