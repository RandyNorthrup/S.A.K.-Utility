// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_steering_queue.h"

#include "sak/ai/ai_harness_constants.h"

#include <utility>

namespace sak::ai {

namespace {

qsizetype indexOf(const QList<AiQueuedMessage>& list,
                  const QString& local_id,
                  const QString& turn_id) {
    for (qsizetype index = 0; index < list.size(); ++index) {
        const AiQueuedMessage& message = list.at(index);
        if (message.local_id == local_id && message.turn_id == turn_id) {
            return index;
        }
    }
    return -1;
}

}  // namespace

std::expected<void, QString> AiSteeringQueue::steer(AiQueuedMessage message) {
    if (m_steering.size() >= kAiMaxSteeringMessages) {
        return std::unexpected(
            QStringLiteral("The running turn already holds %1 messages that wait for the model; "
                           "send this one when it answers")
                .arg(kAiMaxSteeringMessages));
    }
    m_steering.append(std::move(message));
    return {};
}

QList<AiQueuedMessage> AiSteeringQueue::admitSteering() {
    return std::exchange(m_steering, {});
}

void AiSteeringQueue::returnSteering(QList<AiQueuedMessage> messages) {
    m_steering = std::move(messages) + m_steering;
}

QList<AiQueuedMessage> AiSteeringQueue::promoteSteering(const IdGenerator& new_turn_id) {
    QList<AiQueuedMessage> promoted = std::exchange(m_steering, {});
    for (AiQueuedMessage& message : promoted) {
        message.turn_id = new_turn_id();
    }
    // Ahead of the turns queued separately, in the order sent: they belonged to the turn that
    // just ended. The cap on queued turns does not apply: these were already accepted.
    m_queued = promoted + m_queued;
    return promoted;
}

std::expected<void, QString> AiSteeringQueue::enqueue(AiQueuedMessage message) {
    if (m_queued.size() >= kAiMaxQueuedTurns) {
        return std::unexpected(QStringLiteral("%1 messages already wait for their own turn; send "
                                              "this one when the chat catches up")
                                   .arg(kAiMaxQueuedTurns));
    }
    m_queued.append(std::move(message));
    return {};
}

std::optional<AiQueuedMessage> AiSteeringQueue::takeNextTurn() {
    if (m_queued.isEmpty()) {
        return std::nullopt;
    }
    return m_queued.takeFirst();
}

QList<AiQueuedMessage> AiSteeringQueue::dropQueuedTurns() {
    return std::exchange(m_queued, {});
}

std::optional<AiWithdrawn> AiSteeringQueue::withdraw(const QString& local_id,
                                                     const QString& turn_id) {
    if (const qsizetype queued = indexOf(m_queued, local_id, turn_id); queued >= 0) {
        return AiWithdrawn{.kind = AiWithdrawnKind::QueuedTurn, .message = m_queued.takeAt(queued)};
    }
    if (const qsizetype steer = indexOf(m_steering, local_id, turn_id); steer >= 0) {
        return AiWithdrawn{.kind = AiWithdrawnKind::Steer, .message = m_steering.takeAt(steer)};
    }
    return std::nullopt;
}

}  // namespace sak::ai
