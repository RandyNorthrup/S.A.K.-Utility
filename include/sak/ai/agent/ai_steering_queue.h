// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

/// @file ai_steering_queue.h
/// @brief The messages a user sends while a turn runs: steering for the running turn, and turns
/// waiting for their own run (docs/AI_HARNESS_PORT_PLAN.md 2, fixing D4-D6).
///
/// The rules are the reference harness's:
///   - A message sent while a turn runs steers it. The next request of that turn admits every
///     steer waiting (the engine says messageAdmitted for each); a steer cannot be taken back
///     after that.
///   - Steering no request admitted when the turn ends is never dropped: each steer becomes a
///     turn of its own, at the FRONT of the queue and in the order it was sent, so it runs before
///     anything queued separately (the engine says userMessageTurnChanged). That holds on every
///     exit: a final answer, a failure, a Stop, the round cap.
///   - A message sent while the turn is finishing waits as a queued turn of its own.
///   - Stop withdraws every queued turn (each with a reason, never silently).
///   - A queued turn or a waiting steer can be withdrawn until a request takes it.
/// Plain data: no thread, timer or signal. Both lists are bounded.

namespace sak::ai {

/// One message of the user that is not in a request yet.
struct AiQueuedMessage {
    /// The page's own id for the message.
    QString local_id;
    QString user_message_id;
    /// The turn it belongs to: the running turn for a steer, its own turn when queued.
    QString turn_id;
    QString text;
    /// Host notes the message carries to the model, framed as untrusted data (the cards of
    /// dismissed questions); never part of its text.
    QStringList host_notes;
    /// What the chat shows for it when that differs from what the model reads (a late answer to a
    /// question card, a message with notes before it); empty: the text.
    QString display_text;
    /// The chat context items attached to the message (AiSendRequest::attachment_ids); they go
    /// with it, to the request that admits it.
    QStringList attachment_ids;

    bool operator==(const AiQueuedMessage&) const = default;
};

/// What withdraw() took back.
enum class AiWithdrawnKind : std::uint8_t {
    QueuedTurn,
    Steer,
};

struct AiWithdrawn {
    AiWithdrawnKind kind{AiWithdrawnKind::QueuedTurn};
    AiQueuedMessage message;
};

class AiSteeringQueue {
public:
    using IdGenerator = std::function<QString()>;

    /// Adds a steer for the running turn; refused past kAiMaxSteeringMessages.
    [[nodiscard]] std::expected<void, QString> steer(AiQueuedMessage message);
    /// Every waiting steer, in the order sent, now in a request: they leave the queue.
    [[nodiscard]] QList<AiQueuedMessage> admitSteering();
    [[nodiscard]] bool hasSteering() const noexcept { return !m_steering.isEmpty(); }
    /// Steering admitSteering() took for a request that was never sent: back in front of any
    /// steer sent since, in its order (it was already accepted, so no bound refuses it).
    void returnSteering(QList<AiQueuedMessage> messages);

    /// The turn ended with steering no request admitted: each steer becomes its own turn (a new
    /// id from @p new_turn_id), ahead of the queued turns and in the order sent. Returns them.
    [[nodiscard]] QList<AiQueuedMessage> promoteSteering(const IdGenerator& new_turn_id);

    /// Adds a turn that waits for its own run; refused past kAiMaxQueuedTurns.
    [[nodiscard]] std::expected<void, QString> enqueue(AiQueuedMessage message);
    /// The next waiting turn, out of the queue; nullopt when none waits.
    [[nodiscard]] std::optional<AiQueuedMessage> takeNextTurn();
    /// Every queued turn, out of the queue (Stop); steering stays for promoteSteering().
    [[nodiscard]] QList<AiQueuedMessage> dropQueuedTurns();

    /// Takes back the message the page sent as @p local_id: a queued turn when @p turn_id is its
    /// own turn, or a waiting steer of @p turn_id. nullopt once a request took it (too late).
    [[nodiscard]] std::optional<AiWithdrawn> withdraw(const QString& local_id,
                                                      const QString& turn_id);

    [[nodiscard]] qsizetype steeringCount() const noexcept { return m_steering.size(); }
    [[nodiscard]] qsizetype queuedTurnCount() const noexcept { return m_queued.size(); }
    [[nodiscard]] const QList<AiQueuedMessage>& queuedTurns() const noexcept { return m_queued; }

private:
    QList<AiQueuedMessage> m_steering;
    QList<AiQueuedMessage> m_queued;
};

}  // namespace sak::ai
