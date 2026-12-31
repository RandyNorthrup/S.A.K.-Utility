// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai_chat/ai_agent_session.h"

#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <functional>

/// @file ai_chat_forwarding_session.h
/// @brief The session the chat view holds for its whole life (chat mount, Q6): it forwards every
/// call to the open chat's AiAgentSession and that session's events and signals back, so a new
/// chat switches sessions without reloading the page (the reference switches chats the same way).
///
/// bind() moves it to another session. The old session is let go of first: its signals are
/// disconnected, its event sink and open-questions sink emptied, and a generation count drops any
/// event or snapshot it still sends through a copy of an old sink, so nothing of the old chat
/// reaches the page after the switch. The sinks set here are kept and given to every session bound
/// later.
/// The old session may be destroyed only after bind() let go of it. Unbound, every call is
/// refused with the reason set by setUnboundReason() (why no chat could open).

namespace sak::ai {

class AiChatForwardingSession final
    : public QObject
    , public IAiAgentSession {
    Q_OBJECT

public:
    using OpenQuestionsSink = std::function<void(const AiOpenQuestionsSnapshot&)>;

    explicit AiChatForwardingSession(QObject* parent = nullptr);
    /// Lets go of the bound session.
    ~AiChatForwardingSession() override;
    AiChatForwardingSession(const AiChatForwardingSession&) = delete;
    AiChatForwardingSession& operator=(const AiChatForwardingSession&) = delete;
    AiChatForwardingSession(AiChatForwardingSession&&) = delete;
    AiChatForwardingSession& operator=(AiChatForwardingSession&&) = delete;

    /// Forwards to @p session and relays @p signal_source's signals (the same object in the
    /// product; neither owned). Null for both lets go of the bound session.
    void bind(IAiAgentSession* session, AiAgentSession* signal_source);
    void unbind() { bind(nullptr, nullptr); }
    /// Why calls are refused while nothing is bound; empty: "No chat is open."
    void setUnboundReason(const QString& reason) { m_unbound_reason = reason; }
    [[nodiscard]] IAiAgentSession* boundSession() const { return m_session; }

    void setEventSink(EventSink sink) override;
    [[nodiscard]] std::expected<AiSendAccepted, QString> sendMessage(
        const AiSendRequest& request) override;
    [[nodiscard]] std::expected<void, QString> withdrawQueued(const QString& local_id,
                                                              const QString& turn_id) override;
    void stop() override;
    /// The bound session's running turn; empty while nothing is bound.
    [[nodiscard]] QString activeTurnId() const override;
    [[nodiscard]] std::expected<void, QString> decideApproval(const QString& approval_id,
                                                              const QString& choice_id,
                                                              const QString& feedback) override;
    [[nodiscard]] std::expected<void, QString> answerQuestion(
        const QString& user_input_id, const QList<AiQuestionAnswer>& answers) override;
    [[nodiscard]] std::expected<void, QString> clarifyQuestion(const QString& user_input_id,
                                                               const QString& text) override;
    [[nodiscard]] std::expected<void, QString> cancelQuestion(
        const QString& user_input_id) override;
    [[nodiscard]] std::expected<void, QString> compact() override;
    [[nodiscard]] std::expected<void, QString> dismissQuestion(
        const QString& user_input_id) override;
    [[nodiscard]] std::expected<void, QString> renameSession(const QString& name) override;
    [[nodiscard]] std::expected<AiSendAccepted, QString> resume() override;
    /// Kept, and given to the bound session and to every session bound later.
    void setOpenQuestionsSink(OpenQuestionsSink sink) override;

Q_SIGNALS:
    /// The bound session's signals, relayed.
    void credentialRejected(const QString& vendor_id, const QString& reason);
    void actionOffered(sak::ai::AiSessionAction action);
    void turnFinished(const sak::ai::AiTurnOutcome& outcome);
    /// A renameSession through this forwarder (the page's header title) was taken (H6: the
    /// history list shows the new name).
    void sessionRenamed();

private:
    void relaySignalsOf(AiAgentSession* signal_source) const;
    /// Hands the bound session an event sink of this generation.
    void giveSinkToBoundSession();
    /// Hands the bound session an open-questions sink of this generation.
    void giveOpenQuestionsSinkToBoundSession();
    [[nodiscard]] QString refusal() const;

    IAiAgentSession* m_session{nullptr};
    QPointer<AiAgentSession> m_signal_source;
    EventSink m_sink;
    OpenQuestionsSink m_open_questions_sink;
    std::uint64_t m_generation{0};
    QString m_unbound_reason;
};

}  // namespace sak::ai
