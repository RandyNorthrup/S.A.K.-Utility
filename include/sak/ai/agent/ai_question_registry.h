// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_open_questions.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

/// @file ai_question_registry.h
/// @brief The one owner of a chat's question cards (phase H5): the model's ask_user calls and the
/// questions a workflow run asks both go through here, so a card is shown, answered and closed in
/// one way only (plan 1.2: path G, the workflow-input dialogs, is replaced by these cards). It
/// ports the reference harness's questions that never block.
///
/// A card and its asks:
///   - ask() validates the questions (ai_question_rules.h) and shows a card (questionRequested),
///   or,
///     when a card asking the same thing (aiQuestionKey) is waiting or open, joins that card: a
///     waiting card is not shown twice, and an open (deferred) card is shown again and waits once
///     more. Each ask hears its own end exactly once, through the callback it gave.
///   - A waiting card settles EXACTLY ONCE, by the first of: the user's answer, explanation or
///     decline; its deadline (deferral: every ask hears Deferred and the card stays on screen,
///     open); or the withdrawal of its last ask (Stop, the run stopped, the chat went away). The
///     card's questionSettled is emitted once, then each ask hears its end, answers mapped onto
///     its own question ids.
///   - An open card answered later is delivered to the chat as a user message (the late-answer
///     route, posted by the chat); a dismissed one tells the model with the next user message
///     the chat sends (claimDismissals(), taken for good only once that message reached a request).
///     More than kAiMaxOpenQuestionCards open cards expire the oldest; each turn's end reminds the
///     oldest open card up to twice (the page expands it), unless an approval waits.
///   - Each card id accepts one decision at a time. A decision on an unknown, settled or reused id
///     is refused with its own error and changes nothing; so is an answer the card's rules refuse.
///   - The cards the page shows outside the transcript (waiting, open, dismissed, and a card's last
///     state once) go to the snapshot sink after every change, whole.
///   - Ids live in memory only. A chat restored after a restart starts with no card (H6 closes the
///     old ones on the page), so an answer to a card from before the restart is refused as unknown.
/// Every question is routine: high-stakes decisions are approvals, never questions (D-C33).
/// Only the model's asks defer; a workflow run's question waits until it is answered or withdrawn.
/// Thread: the GUI thread; every sink, callback and timer runs there.

namespace sak::ai {

/// How one ask ended.
enum class AiQuestionEnd : std::uint8_t {
    /// The user chose options or wrote answers.
    Answered,
    /// The user explained in their own words instead of choosing.
    Clarified,
    /// The user declined to answer (cancelled the card).
    Declined,
    /// The card's deadline passed: the ask goes on without the answer, which may come later.
    Deferred,
    /// The asker closed it: Stop, the run stopped, the chat went away.
    Withdrawn,
};

/// What one ask ended with.
struct AiQuestionOutcome {
    /// The card the ask was shown on (an ask that joined a card has the card's id).
    QString user_input_id;
    QString origin;
    AiQuestionEnd end{AiQuestionEnd::Withdrawn};
    /// Answered: the answers, on this ask's own question ids.
    QList<AiQuestionAnswer> answers;
    QString clarification;
    /// A withdrawal's reason.
    QString reason;
    /// The card's event (questionSettled) emitted for it.
    AiQuestionSettledEvent settled;
};

/// One ask.
struct AiQuestionAsk {
    /// The transcript row the card belongs to (the ask_user call's row, a workflow item).
    QString item_id;
    /// The turn it was asked in; empty: the item's id stands in, as in the reference.
    QString turn_id;
    QList<AiQuestion> questions;
    /// Who asked (the ask_user call id, a workflow run's call); withdrawOrigin() closes its asks.
    QString origin;
    /// The card's id when the asker brings one (a workflow run's question); empty: issued here.
    QString user_input_id;
    /// The model's ask: it may join a card asking the same thing and defers at its deadline.
    /// A workflow run's question never does either.
    bool deferrable{false};
};

enum class AiQuestionError : std::uint8_t {
    UnknownQuestion,
    AlreadySettled,
    AnswerNotAccepted,
    ClarificationNotAccepted,
    NotOpen,
    NotDelivered,
};

/// Why a decision was refused: the error, and the sentence the user is shown.
struct AiQuestionRefusal {
    AiQuestionError error{AiQuestionError::UnknownQuestion};
    QString message;
};

/// Dismissed cards claimed by one message: their ids and the notes the model reads for them.
struct AiDismissalClaim {
    QStringList user_input_ids;
    QStringList notes;

    [[nodiscard]] bool isEmpty() const noexcept { return user_input_ids.isEmpty(); }
};

/// The fixed text of each registry error; every error has its own.
[[nodiscard]] QString aiQuestionErrorText(AiQuestionError error);

/// The registry's clock: now, and one-shot timers (a test drives both).
struct AiQuestionClock {
    std::function<qint64()> now_ms;
    /// Starts a timer that calls @p fire once after @p delay_ms and returns its cancel function
    /// (idempotent; a cancelled or fired timer never fires again).
    std::function<std::function<void()>(qint64 delay_ms, std::function<void()> fire)> start_timer;
};

class AiQuestionRegistry {
public:
    using EventSink = std::function<void(const AiAgentEvent& event)>;
    using IdGenerator = std::function<QString()>;
    using Settled = std::function<void(const AiQuestionOutcome& outcome)>;
    using SnapshotSink = std::function<void(const AiOpenQuestionsSnapshot& snapshot)>;
    /// Delivers a late answer as a user message: the model's text and the chat's own line. False
    /// when the chat could not take it now (the card stays open for another try).
    /// Hands a late answer to the chat to send as a user message: the card, the model's text and
    /// the chat's own line. It never sends inline: the chat posts the send and reports back
    /// through lateAnswerDelivered().
    using LateAnswerRoute = std::function<void(
        const QString& user_input_id, const QString& text, const QString& display_text)>;

    /// @p new_id issues card ids (empty: UUIDs); @p clock is the real one when left empty.
    explicit AiQuestionRegistry(IdGenerator new_id = {}, AiQuestionClock clock = {});
    ~AiQuestionRegistry();
    AiQuestionRegistry(const AiQuestionRegistry&) = delete;
    AiQuestionRegistry& operator=(const AiQuestionRegistry&) = delete;
    AiQuestionRegistry(AiQuestionRegistry&&) = delete;
    AiQuestionRegistry& operator=(AiQuestionRegistry&&) = delete;

    /// Where questionRequested and questionSettled go; empty: nowhere (nothing else changes).
    void setEventSink(EventSink sink);
    /// Where the page's card list goes; called once now and after every change.
    void setSnapshotSink(SnapshotSink sink);
    void setLateAnswerRoute(LateAnswerRoute route);
    /// The chat's id, named in every snapshot.
    void setSessionId(const QString& session_id);
    /// The defer setting (aiQuestionDeferSeconds is applied to what it returns), read when a
    /// deferrable ask shows its card. Empty: kAiQuestionDeferDefaultSeconds.
    void setDeferSeconds(std::function<int()> defer_seconds);

    /// Shows a card, or joins one asking the same thing. @p settled is called exactly once. Refused
    /// with the reason the asker reports (invalid questions, an id in use or used before, too many
    /// waiting cards); a refused ask emits nothing and never calls @p settled. Returns the card id.
    [[nodiscard]] std::expected<QString, QString> ask(const AiQuestionAsk& request,
                                                      Settled settled);

    /// The user's answers to card @p user_input_id (waiting: settles it; open: a late answer).
    [[nodiscard]] std::expected<void, AiQuestionRefusal> answer(
        const QString& user_input_id, const QList<AiQuestionAnswer>& answers);
    /// The user's own words in place of the options (waiting or open, as answer()).
    [[nodiscard]] std::expected<void, AiQuestionRefusal> clarify(const QString& user_input_id,
                                                                 const QString& text);
    /// The user declined to answer a waiting card.
    [[nodiscard]] std::expected<void, AiQuestionRefusal> decline(const QString& user_input_id);
    /// The user dismissed an open card without answering.
    [[nodiscard]] std::expected<void, AiQuestionRefusal> dismiss(const QString& user_input_id);
    /// The chat reports a late answer handed over by the route: sent (@p taken; the card is done)
    /// or not (the card is open again). Nothing for a card with no late answer under way.
    void lateAnswerDelivered(const QString& user_input_id, bool taken);

    /// The dismissed cards no message carries yet, with their notes for the model; they are claimed
    /// for the message the chat is sending, so no other message carries them too.
    [[nodiscard]] AiDismissalClaim claimDismissals();
    /// The message carrying @p claim reached a request: those cards are gone. Emits no transcript
    /// event (only the snapshot sink hears it) and never calls back into the session: the session
    /// calls it from the end of its own event delivery.
    void commitDismissals(const AiDismissalClaim& claim);
    /// The message carrying @p claim never will (it was taken back or dropped): the next one
    /// carries them.
    void releaseDismissals(const AiDismissalClaim& claim);
    /// The notes of every dismissed card not claimed yet (a peek).
    [[nodiscard]] QString dismissalNotes() const;

    /// The asker closes waiting card @p user_input_id, every ask on it. False when it is not
    /// waiting.
    bool withdraw(const QString& user_input_id, const QString& reason);
    /// Closes every waiting ask of @p origin; a card left without asks closes. Returns how many.
    qsizetype withdrawOrigin(const QString& origin, const QString& reason);
    /// Closes every waiting card. Returns how many.
    qsizetype withdrawAll(const QString& reason);

    /// A turn ended: the oldest open card is reminded, unless @p approval_waits. True when one was.
    bool endTurn(bool approval_waits);

    /// True while card @p user_input_id waits for its answer.
    [[nodiscard]] bool isOpen(const QString& user_input_id) const;
    /// Cards waiting for an answer.
    [[nodiscard]] qsizetype openCount() const;
    /// Deferred cards still on screen (they take a late answer or a dismissal).
    [[nodiscard]] qsizetype deferredCount() const;
    /// Who asked the waiting card @p user_input_id first; nullopt when it is not waiting.
    [[nodiscard]] std::optional<QString> openOrigin(const QString& user_input_id) const;
    /// The waiting card @p user_input_id as it is shown.
    [[nodiscard]] std::optional<AiQuestionRequestedEvent> openCard(
        const QString& user_input_id) const;
    [[nodiscard]] AiOpenQuestionsSnapshot snapshot() const;

private:
    struct Waiter {
        QString origin;
        QList<AiQuestion> questions;
        Settled settled;
    };
    struct Card {
        AiOpenQuestion shown;
        QList<Waiter> waiters;
        bool deferrable{false};
        /// Dismissed, and carried by a message that has not reached a request yet.
        bool claimed{false};
        std::function<void()> cancel_timer;
    };

    [[nodiscard]] QString newId() const;
    [[nodiscard]] qint64 now() const;
    [[nodiscard]] Card* findCard(const QString& user_input_id);
    [[nodiscard]] Card* sameCard(const QString& key);
    [[nodiscard]] std::expected<Card*, AiQuestionRefusal> cardOrRefuse(const QString& user_input_id,
                                                                       AiOpenQuestionState wanted);
    [[nodiscard]] std::expected<QString, QString> showNew(const AiQuestionAsk& request,
                                                          Settled settled);
    void joinCard(Card& card, const AiQuestionAsk& request, Settled settled);
    void armDeadline(Card& card);
    static void stopTimer(Card& card);
    void defer(const QString& user_input_id);
    void emitRequested(const Card& card, bool replayed) const;
    /// Settles waiting @p card: one questionSettled, then each waiter hears its end.
    void settleWaiting(const QString& user_input_id,
                       AiOpenQuestionState state,
                       AiQuestionOutcome outcome);
    [[nodiscard]] std::expected<void, AiQuestionRefusal> deliverLate(
        Card& card, const QList<AiQuestionAnswer>& answers, const QString& clarification);
    /// Shows @p card's last state once, then forgets it.
    void retire(const QString& user_input_id, AiOpenQuestionState state);
    void expireOldest();
    void rememberSettled(const QString& user_input_id);
    void emitEvent(const AiAgentEvent& event) const;
    void publish() const;

    IdGenerator m_new_id;
    AiQuestionClock m_clock;
    /// The default clock's timers belong to it.
    std::unique_ptr<QObject> m_timer_context;
    EventSink m_sink;
    SnapshotSink m_snapshot_sink;
    LateAnswerRoute m_late_answer;
    std::function<int()> m_defer_seconds;
    QString m_session_id;
    QHash<QString, Card> m_cards;
    /// Ask order, so withdrawals, expiry and reminders follow it.
    QList<QString> m_order;
    /// Cards that settled or retired: an id is never shown or decided again.
    QSet<QString> m_settled_ids;
    QList<QString> m_settled_order;
    /// A card's last state, shown once in the next snapshot.
    mutable QList<AiOpenQuestion> m_retired;
};

}  // namespace sak::ai
