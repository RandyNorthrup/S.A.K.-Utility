// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_naming.h"

#include "sak/ai/ai_chat_title.h"
#include "sak/ai/ai_conversation_store.h"

#include <utility>

namespace sak::ai {

std::function<std::expected<QString, QString>(const QString& name)> aiStoreRenamer(
    std::shared_ptr<ConversationStore> store) {
    return [store = std::move(store)](const QString& name) -> std::expected<QString, QString> {
        if (!store) {
            return std::unexpected(QStringLiteral("This chat is not kept anywhere to rename."));
        }
        QString error;
        if (!store->renameCurrentSession(name, &error)) {
            return std::unexpected(error);
        }
        return store->currentSessionInfo().title;
    };
}

std::function<std::optional<QString>(const QString& first_message)> aiFirstMessageTitler(
    std::shared_ptr<ConversationStore> store) {
    return [store = std::move(store)](const QString& first_message) -> std::optional<QString> {
        if (!store || store->currentSessionId().isEmpty() ||
            !isDefaultChatTitle(store->currentSessionInfo().title)) {
            return std::nullopt;
        }
        QString title = chatTitleFromFirstPrompt(first_message);
        if (title.isEmpty()) {
            return std::nullopt;
        }
        return title;
    };
}

}  // namespace sak::ai
