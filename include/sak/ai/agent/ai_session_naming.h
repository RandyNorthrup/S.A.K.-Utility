// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>

#include <expected>
#include <functional>
#include <memory>
#include <optional>

/// @file ai_session_naming.h
/// @brief How a chat gets its name (docs/AI_HARNESS_PORT_PLAN.md, phase H6), as the dependencies
/// AiAgentSession names itself through (AiAgentSessionDeps::rename and first_message_title):
///   - a chat still under its default title takes one from its first message, by S.A.K.'s rule
///     (ai_chat_title.h: chatTitleFromFirstPrompt, as the old panel did);
///   - a rename from the page renames the session where ConversationStore keeps it.
/// Either way the session then emits sessionNamed with the name the store took.

namespace sak::ai {

class ConversationStore;

/// Renames @p store's open session and returns the title it took.
[[nodiscard]] std::function<std::expected<QString, QString>(const QString& name)> aiStoreRenamer(
    std::shared_ptr<ConversationStore> store);

/// The title a first message gives @p store's open session, or none when the session already
/// has a title of its own (not a default one) or the message gives none.
[[nodiscard]] std::function<std::optional<QString>(const QString& first_message)>
aiFirstMessageTitler(std::shared_ptr<ConversationStore> store);

}  // namespace sak::ai
