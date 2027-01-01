// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_forwarding_session.h"

#include <utility>

namespace sak::ai {

AiChatForwardingSession::AiChatForwardingSession(QObject* parent) : QObject(parent) {}

AiChatForwardingSession::~AiChatForwardingSession() {
    unbind();
}

void AiChatForwardingSession::bind(IAiAgentSession* session, AiAgentSession* signal_source) {
    // Let go of the old session first: its signals, its sink, and any copy of its sink.
    if (!m_signal_source.isNull()) {
        disconnect(m_signal_source.data(), nullptr, this, nullptr);
    }
    if (m_session != nullptr) {
        m_session->setEventSink({});
        m_session->setOpenQuestionsSink({});
    }
    ++m_generation;
    m_session = session;
    m_signal_source = signal_source;
    giveSinkToBoundSession();
    giveOpenQuestionsSinkToBoundSession();
    relaySignalsOf(signal_source);
}

void AiChatForwardingSession::giveSinkToBoundSession() {
    if (m_session == nullptr) {
        return;
    }
    const QPointer<AiChatForwardingSession> self(this);
    const std::uint64_t generation = m_generation;
    m_session->setEventSink([self, generation](const AiAgentEvent& event) {
        // An event of a session this forwarder has since let go of is dropped.
        if (self.isNull() || generation != self->m_generation || !self->m_sink) {
            return;
        }
        self->m_sink(event);
    });
}

void AiChatForwardingSession::giveOpenQuestionsSinkToBoundSession() {
    if (m_session == nullptr) {
        return;
    }
    const QPointer<AiChatForwardingSession> self(this);
    const std::uint64_t generation = m_generation;
    m_session->setOpenQuestionsSink([self, generation](const AiOpenQuestionsSnapshot& snapshot) {
        // A snapshot of a session this forwarder has since let go of is dropped.
        if (self.isNull() || generation != self->m_generation || !self->m_open_questions_sink) {
            return;
        }
        self->m_open_questions_sink(snapshot);
    });
}

void AiChatForwardingSession::relaySignalsOf(AiAgentSession* signal_source) const {
    if (signal_source == nullptr) {
        return;
    }
    connect(signal_source,
            &AiAgentSession::credentialRejected,
            this,
            &AiChatForwardingSession::credentialRejected);
    connect(signal_source,
            &AiAgentSession::actionOffered,
            this,
            &AiChatForwardingSession::actionOffered);
    connect(
        signal_source, &AiAgentSession::turnFinished, this, &AiChatForwardingSession::turnFinished);
}

QString AiChatForwardingSession::refusal() const {
    return m_unbound_reason.isEmpty() ? tr("No chat is open.") : m_unbound_reason;
}

void AiChatForwardingSession::setEventSink(EventSink sink) {
    m_sink = std::move(sink);
}

std::expected<AiSendAccepted, QString> AiChatForwardingSession::sendMessage(
    const AiSendRequest& request) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->sendMessage(request);
}

std::expected<void, QString> AiChatForwardingSession::withdrawQueued(const QString& local_id,
                                                                     const QString& turn_id) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->withdrawQueued(local_id, turn_id);
}

void AiChatForwardingSession::stop() {
    if (m_session != nullptr) {
        m_session->stop();
    }
}

QString AiChatForwardingSession::activeTurnId() const {
    return m_session != nullptr ? m_session->activeTurnId() : QString();
}

std::expected<void, QString> AiChatForwardingSession::decideApproval(const QString& approval_id,
                                                                     const QString& choice_id,
                                                                     const QString& feedback) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->decideApproval(approval_id, choice_id, feedback);
}

std::expected<void, QString> AiChatForwardingSession::answerQuestion(
    const QString& user_input_id, const QList<AiQuestionAnswer>& answers) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->answerQuestion(user_input_id, answers);
}

std::expected<void, QString> AiChatForwardingSession::clarifyQuestion(const QString& user_input_id,
                                                                      const QString& text) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->clarifyQuestion(user_input_id, text);
}

std::expected<void, QString> AiChatForwardingSession::cancelQuestion(const QString& user_input_id) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->cancelQuestion(user_input_id);
}

std::expected<void, QString> AiChatForwardingSession::compact() {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->compact();
}

std::expected<void, QString> AiChatForwardingSession::dismissQuestion(
    const QString& user_input_id) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->dismissQuestion(user_input_id);
}

std::expected<void, QString> AiChatForwardingSession::renameSession(const QString& name) {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    auto renamed = m_session->renameSession(name);
    if (renamed) {
        Q_EMIT sessionRenamed();
    }
    return renamed;
}

std::expected<AiSendAccepted, QString> AiChatForwardingSession::resume() {
    if (m_session == nullptr) {
        return std::unexpected(refusal());
    }
    return m_session->resume();
}

void AiChatForwardingSession::setOpenQuestionsSink(OpenQuestionsSink sink) {
    m_open_questions_sink = std::move(sink);
    // The bound session gets a sink of this generation again, so it delivers its open cards now.
    giveOpenQuestionsSinkToBoundSession();
}

}  // namespace sak::ai
