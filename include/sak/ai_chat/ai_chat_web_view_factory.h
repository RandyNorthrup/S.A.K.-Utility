// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai_chat/ai_chat_web_view.h"

#include <memory>

/// @file ai_chat_web_view_factory.h
/// @brief The seam the AI panel mounts the chat through: an AiChatWebView bound to the real web
/// host (webHostAvailability, createWebHostView with the TRUSTED profile, webHostServices).
/// Built only with SAK_WEB_HOST (the glue exists only then); the program also compiles the chat
/// bundle's resources (resources/web_chat.qrc) only then.

namespace sak::ai {

/// A chat view for @p session (not owned) with @p options, its widget a child of @p parent.
[[nodiscard]] std::unique_ptr<AiChatWebView> createAiChatWebView(IAiAgentSession* session,
                                                                 AiChatControllerOptions options,
                                                                 QWidget* parent);

}  // namespace sak::ai
