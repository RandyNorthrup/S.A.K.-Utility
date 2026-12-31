// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_chat_run_routes.h"

#include "sak/ai/agent/ai_session_tool_runner.h"
#include "sak/logger.h"

#include <utility>

namespace sak::ai {

AiChatRunRoutes::AiChatRunRoutes(AnswerRoute answer) : m_answer(std::move(answer)) {}

AiChatRunRoutes::~AiChatRunRoutes() {
    for (auto it = m_chats.cbegin(); it != m_chats.cend(); ++it) {
        if (!it.value().isNull()) {
            it.value()->runItems().setAnswerRoute({});
        }
    }
}

bool AiChatRunRoutes::attach(const QString& chat_id, AiSessionToolRunner* runner) {
    const auto existing = m_chats.constFind(chat_id);
    const bool taken = existing != m_chats.constEnd() && !existing.value().isNull();
    if (chat_id.isEmpty() || runner == nullptr || taken) {
        sak::logError(
            "AI chat run routes refused to attach chat '{}' (empty, no runner, or "
            "already attached)",
            chat_id.toStdString());
        return false;
    }
    m_chats.insert(chat_id, runner);
    if (!m_answer) {
        runner->runItems().setAnswerRoute({});
        return true;
    }
    runner->runItems().setAnswerRoute(
        [answer = m_answer, chat_id](const AiQuestionSettledEvent& settled) {
            return answer(chat_id, settled);
        });
    return true;
}

void AiChatRunRoutes::detach(const QString& chat_id) {
    const QPointer<AiSessionToolRunner> runner = m_chats.take(chat_id);
    if (!runner.isNull()) {
        runner->runItems().setAnswerRoute({});
    }
}

bool AiChatRunRoutes::isAttached(const QString& chat_id) const {
    const auto found = m_chats.constFind(chat_id);
    return found != m_chats.constEnd() && !found.value().isNull();
}

void AiChatRunRoutes::postRunEvent(const QString& chat_id,
                                   const QString& call_id,
                                   const AiAgentEvent& event) {
    const auto found = m_chats.constFind(chat_id);
    if (found == m_chats.constEnd() || found.value().isNull()) {
        ++m_refused;
        sak::logWarning("AI chat run routes refused a {} event for chat '{}', which is not open",
                        aiAgentEventType(event).toStdString(),
                        chat_id.toStdString());
        return;
    }
    if (!found.value()->runItems().postRunEvent(call_id, event)) {
        ++m_refused;
    }
}

}  // namespace sak::ai
