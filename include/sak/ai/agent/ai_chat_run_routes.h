// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_chat_run_events.h"

#include <QHash>
#include <QPointer>
#include <QString>

#include <expected>
#include <functional>

/// @file ai_chat_run_routes.h
/// @brief The app's one IAiChatRunEvents (phase H5): it routes each workflow run event to the
/// open chat it names, and each answer a chat's card gets back to the Workflows engine. The host
/// attaches a chat's session tool runner when the chat's session is built and detaches it before
/// the session goes away; an event for a chat that is not attached is refused, logged and counted.
/// Thread: the GUI thread.

namespace sak::ai {

class AiSessionToolRunner;

class AiChatRunRoutes final : public IAiChatRunEvents {
public:
    /// Gives a card's answer back to the run of @p chat_id that asked it
    /// (IFlowChatRuns::answerQuestion), or says why it could not.
    using AnswerRoute = std::function<std::expected<void, QString>(
        const QString& chat_id, const AiQuestionSettledEvent& settled)>;

    explicit AiChatRunRoutes(AnswerRoute answer);
    ~AiChatRunRoutes() override;
    AiChatRunRoutes(const AiChatRunRoutes&) = delete;
    AiChatRunRoutes& operator=(const AiChatRunRoutes&) = delete;
    AiChatRunRoutes(AiChatRunRoutes&&) = delete;
    AiChatRunRoutes& operator=(AiChatRunRoutes&&) = delete;

    /// Routes chat @p chat_id's run events to @p runner. Refused (false, logged) for an empty id,
    /// a null runner, or a chat already attached.
    bool attach(const QString& chat_id, AiSessionToolRunner* runner);
    /// Stops routing to chat @p chat_id's runner (its session is going away).
    void detach(const QString& chat_id);

    void postRunEvent(const QString& chat_id,
                      const QString& call_id,
                      const AiAgentEvent& event) override;

    [[nodiscard]] bool isAttached(const QString& chat_id) const;
    /// Events refused here (an unknown chat) or by the chat (see AiSessionRunItems).
    [[nodiscard]] qsizetype refusedEvents() const noexcept { return m_refused; }

private:
    AnswerRoute m_answer;
    QHash<QString, QPointer<AiSessionToolRunner>> m_chats;
    qsizetype m_refused{0};
};

}  // namespace sak::ai
