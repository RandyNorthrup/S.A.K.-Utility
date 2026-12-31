// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/web_host_bridge.h"

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <expected>

/// @file ai_chat_bridge.h
/// @brief The chat page's bridge: the web host's WebHostBridge with the chat protocol on both
/// sides (ai_webview_protocol.h).
///
/// From the page: the base has already refused an oversized, malformed or credential-bearing
/// message; validate() then refuses every message that is not a command S.A.K.'s chat takes,
/// exactly as its schema allows it. What passes arrives as messageFromPage.
/// To the page: post() sends only what aiCheckHostMessage allows (a type the host sends, and the
/// model API as the only backend, D-C26); the base then refuses a held secret, redacts and checks
/// the size. A refusal on either side is reported through refused() and nothing passes.

namespace sak::ai {

class AiChatBridge final : public WebHostBridge {
    Q_OBJECT

public:
    explicit AiChatBridge(QObject* parent = nullptr);
    ~AiChatBridge() override;
    AiChatBridge(const AiChatBridge&) = delete;
    AiChatBridge& operator=(const AiChatBridge&) = delete;
    AiChatBridge(AiChatBridge&&) = delete;
    AiChatBridge& operator=(AiChatBridge&&) = delete;

    /// Posts @p message to the page; false (and refused()) when the protocol refuses it.
    bool post(const QJsonObject& message);

protected:
    [[nodiscard]] std::expected<void, QString> validate(const QJsonObject& message) const override;
};

}  // namespace sak::ai
