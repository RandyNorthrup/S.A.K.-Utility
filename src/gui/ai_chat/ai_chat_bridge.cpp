// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_bridge.h"

#include "sak/ai_chat/ai_webview_protocol.h"

namespace sak::ai {

AiChatBridge::AiChatBridge(QObject* parent) : WebHostBridge(parent) {}

AiChatBridge::~AiChatBridge() = default;

bool AiChatBridge::post(const QJsonObject& message) {
    if (const auto allowed = aiCheckHostMessage(message); !allowed) {
        Q_EMIT refused(allowed.error());
        return false;
    }
    postToPage(message);
    return true;
}

std::expected<void, QString> AiChatBridge::validate(const QJsonObject& message) const {
    const auto decoded = aiDecodePageMessage(message);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    return {};
}

}  // namespace sak::ai
