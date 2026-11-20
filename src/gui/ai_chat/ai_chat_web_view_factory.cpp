// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_web_view_factory.h"

#include "sak/web_host_loader.h"
#include "sak/web_host_view_api.h"

#include <utility>

namespace sak::ai {

std::unique_ptr<AiChatWebView> createAiChatWebView(IAiAgentSession* session,
                                                   AiChatControllerOptions options,
                                                   QWidget* parent) {
    AiChatWebViewDeps deps{
        .availability = [] { return webHostAvailability(); },
        .create_view =
            [](WebHostViewSinks sinks, QWidget* view_parent) {
                return createWebHostView(
                    WebHostProfile::Trusted, webHostServices(), std::move(sinks), view_parent);
            },
    };
    return std::make_unique<AiChatWebView>(std::move(deps), session, std::move(options), parent);
}

}  // namespace sak::ai
