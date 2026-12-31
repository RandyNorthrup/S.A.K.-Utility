// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_host_call.h"
#include "sak/ai/agent/ai_open_questions.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>
#include <optional>

/// @file ai_agent_session.h
/// @brief What the chat view asks of a conversation: the seam the turn engine (H4) implements.
/// The chat controller (ai_chat_controller.h) routes the page's commands here and the session's
/// events back to the page. Every call returns at once on the GUI thread; nothing waits for the
/// model or the user. A session refuses what it cannot do now with a reason in plain words.

namespace sak::ai {

/// One message the user sent.
struct AiSendRequest {
    /// The page's own id for the message, echoed in its acceptance.
    QString local_id;
    QString text;
    /// The host's own calls to run before the turn's first request (an attached workflow, a
    /// resumed call). Accepted only when the chat is idle: such a message never steers.
    QVector<AiHostCall> pre_round;
    /// What the chat shows for the message when the model reads something else (a late answer to
    /// a question card); empty: the text.
    QString display_text;
    /// The chat context items (AiChatContextStore ids) the user attached to this message, in
    /// order. Ids only: a path never comes this way.
    QStringList attachment_ids;
};

/// How the session took a message: a new turn, or a steer or a queued message of a running one.
struct AiSendAccepted {
    QString turn_id;
    std::optional<QString> user_message_id;
    /// The session's word for how it took the message ("started", "steered", "queued").
    QString disposition;
};

class IAiAgentSession {
public:
    using EventSink = std::function<void(const AiAgentEvent&)>;

    IAiAgentSession() = default;
    virtual ~IAiAgentSession() = default;
    IAiAgentSession(const IAiAgentSession&) = delete;
    IAiAgentSession& operator=(const IAiAgentSession&) = delete;
    IAiAgentSession(IAiAgentSession&&) = delete;
    IAiAgentSession& operator=(IAiAgentSession&&) = delete;

    /// Where the session's events go, on the GUI thread; an empty sink stops them.
    virtual void setEventSink(EventSink sink) = 0;

    /// Sends a message: a new turn when idle, a steer or a queued message while one runs.
    [[nodiscard]] virtual std::expected<AiSendAccepted, QString> sendMessage(
        const AiSendRequest& request) = 0;
    /// Takes back a queued message that has not reached a request yet.
    [[nodiscard]] virtual std::expected<void, QString> withdrawQueued(const QString& local_id,
                                                                      const QString& turn_id) = 0;
    /// Stops the running turn (Stop); nothing when idle.
    virtual void stop() = 0;
    /// The turn running now, read live (nothing keeps a copy): its id from the turnStarted the
    /// session emits until the turnCompleted that ends it (completed, failed or cancelled), as the
    /// page sees the turn; empty when none runs. A controller made while a turn runs (a Retry's)
    /// never saw its turnStarted, so it asks this when its page is ready, and the page keeps Stop.
    [[nodiscard]] virtual QString activeTurnId() const = 0;
    /// Answers a routine approval card from the chat (AiApprovalService's Web channel).
    [[nodiscard]] virtual std::expected<void, QString> decideApproval(const QString& approval_id,
                                                                      const QString& choice_id,
                                                                      const QString& feedback) = 0;
    [[nodiscard]] virtual std::expected<void, QString> answerQuestion(
        const QString& user_input_id, const QList<AiQuestionAnswer>& answers) = 0;
    [[nodiscard]] virtual std::expected<void, QString> clarifyQuestion(const QString& user_input_id,
                                                                       const QString& text) = 0;
    [[nodiscard]] virtual std::expected<void, QString> cancelQuestion(
        const QString& user_input_id) = 0;
    /// Renames the chat (the page's rename); the session reports the name it took
    /// (sessionNamed), or refuses with a reason.
    [[nodiscard]] virtual std::expected<void, QString> renameSession(const QString& name) = 0;
    /// Resumes a chat reopened with calls that were waiting for an answer when S.A.K. closed (the
    /// host's Resume action): a turn of their own judges them again. Refused when nothing waits,
    /// a turn runs or the chat compacts.
    [[nodiscard]] virtual std::expected<AiSendAccepted, QString> resume() = 0;
    /// Dismisses an open (deferred) question card without answering it.
    [[nodiscard]] virtual std::expected<void, QString> dismissQuestion(
        const QString& user_input_id) = 0;
    /// Where the chat's open question cards go (the page's "openQuestions" message), whole, after
    /// every change and once when set.
    virtual void setOpenQuestionsSink(std::function<void(const AiOpenQuestionsSnapshot&)> sink) = 0;
    /// H7: compacts the conversation now (/compact, the context meter): a summary replaces the
    /// older context. Runs like a turn (Stop ends it; messages sent meanwhile wait); refused
    /// while a turn runs, while calls wait for Resume, and when nothing was said since the last
    /// compaction.
    [[nodiscard]] virtual std::expected<void, QString> compact() = 0;
};

}  // namespace sak::ai
