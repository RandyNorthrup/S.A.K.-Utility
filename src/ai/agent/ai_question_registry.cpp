// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_question_registry.h"

#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/ai_harness_constants.h"
#include "sak/logger.h"

#include <QDateTime>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <utility>

namespace sak::ai {

namespace {

constexpr std::array<QLatin1StringView, 6> kErrorTexts{
    QLatin1StringView("No open question in this chat has that id"),
    QLatin1StringView("That question was already answered or closed"),
    QLatin1StringView("The answer was not accepted"),
    QLatin1StringView("The explanation was not accepted"),
    QLatin1StringView("That question cannot take this now"),
    QLatin1StringView("The late answer could not be sent to the chat now; try again"),
};
static_assert(kErrorTexts.size() == static_cast<std::size_t>(AiQuestionError::NotDelivered) + 1,
              "every question error has its text");

constexpr std::array<QLatin1StringView, 9> kStateNames{
    QLatin1StringView("waiting"),
    QLatin1StringView("open"),
    QLatin1StringView("answered"),
    QLatin1StringView("cancelled"),
    QLatin1StringView("clarified"),
    QLatin1StringView("answeredLater"),
    QLatin1StringView("answeredOnReask"),
    QLatin1StringView("dismissed"),
    QLatin1StringView("expired"),
};
static_assert(kStateNames.size() == static_cast<std::size_t>(AiOpenQuestionState::Expired) + 1,
              "every card state has its wire word");

constexpr qint64 kMsPerSecond = 1000;

std::unexpected<AiQuestionRefusal> refuse(AiQuestionError error, const QString& detail = {}) {
    QString message = aiQuestionErrorText(error);
    if (!detail.isEmpty()) {
        message += QStringLiteral(": ") + detail;
    }
    return std::unexpected(AiQuestionRefusal{.error = error, .message = message});
}

/// The real clock: wall time, and timers owned by @p context (they die with it).
AiQuestionClock realClock(QObject* context) {
    return AiQuestionClock{
        .now_ms = [] { return QDateTime::currentMSecsSinceEpoch(); },
        .start_timer = [context](qint64 delay_ms,
                                 std::function<void()> fire) -> std::function<void()> {
            auto* timer = new QTimer(context);
            timer->setSingleShot(true);
            QObject::connect(timer, &QTimer::timeout, timer, [timer, fire = std::move(fire)] {
                timer->deleteLater();
                fire();
            });
            timer->start(std::chrono::milliseconds(delay_ms));
            return [guarded = QPointer<QTimer>(timer)] {
                if (!guarded.isNull()) {
                    guarded->stop();
                    guarded->deleteLater();
                }
            };
        },
    };
}

}  // namespace

QString aiQuestionErrorText(AiQuestionError error) {
    const auto index = static_cast<std::size_t>(error);
    if (index >= kErrorTexts.size()) {
        return QStringLiteral("Question registry error code is out of range");
    }
    return {kErrorTexts.at(index)};
}

QString aiOpenQuestionStateName(AiOpenQuestionState state) {
    const auto index = static_cast<std::size_t>(state);
    if (index >= kStateNames.size()) {
        return QStringLiteral("expired");
    }
    return {kStateNames.at(index)};
}

AiQuestionRegistry::AiQuestionRegistry(IdGenerator new_id, AiQuestionClock clock)
    : m_new_id(std::move(new_id))
    , m_clock(std::move(clock))
    , m_timer_context(std::make_unique<QObject>()) {
    if (!m_clock.now_ms || !m_clock.start_timer) {
        m_clock = realClock(m_timer_context.get());
    }
}

AiQuestionRegistry::~AiQuestionRegistry() {
    for (Card& card : m_cards) {
        stopTimer(card);
    }
}

void AiQuestionRegistry::setEventSink(EventSink sink) {
    m_sink = std::move(sink);
}

void AiQuestionRegistry::setSnapshotSink(SnapshotSink sink) {
    m_snapshot_sink = std::move(sink);
    publish();
}

void AiQuestionRegistry::setLateAnswerRoute(LateAnswerRoute route) {
    m_late_answer = std::move(route);
}

void AiQuestionRegistry::setSessionId(const QString& session_id) {
    m_session_id = session_id;
    for (Card& card : m_cards) {
        card.shown.session_id = session_id;
    }
}

void AiQuestionRegistry::setDeferSeconds(std::function<int()> defer_seconds) {
    m_defer_seconds = std::move(defer_seconds);
}

QString AiQuestionRegistry::newId() const {
    return m_new_id ? m_new_id() : QUuid::createUuid().toString(QUuid::WithoutBraces);
}

qint64 AiQuestionRegistry::now() const {
    return m_clock.now_ms();
}

void AiQuestionRegistry::emitEvent(const AiAgentEvent& event) const {
    if (m_sink) {
        m_sink(event);
    }
}

AiQuestionRegistry::Card* AiQuestionRegistry::findCard(const QString& user_input_id) {
    const auto found = m_cards.find(user_input_id);
    return found == m_cards.end() ? nullptr : &found.value();
}

// ======================================================================
// Asking
// ======================================================================

std::expected<QString, QString> AiQuestionRegistry::ask(const AiQuestionAsk& request,
                                                        Settled settled) {
    Q_ASSERT(settled);
    if (const auto valid = aiValidateQuestions(request.questions); !valid) {
        return std::unexpected(valid.error());
    }
    if (request.deferrable && request.user_input_id.isEmpty()) {
        if (Card* same = sameCard(aiQuestionKey(request.questions)); same != nullptr) {
            joinCard(*same, request, std::move(settled));
            return same->shown.user_input_id;
        }
    }
    return showNew(request, std::move(settled));
}

AiQuestionRegistry::Card* AiQuestionRegistry::sameCard(const QString& key) {
    for (const QString& id : std::as_const(m_order)) {
        Card* card = findCard(id);
        if (card == nullptr) {
            continue;  // m_order names only cards m_cards holds; never trusted blindly
        }
        const bool live = card->shown.state == AiOpenQuestionState::Waiting ||
                          card->shown.state == AiOpenQuestionState::Open;
        if (card->deferrable && live && card->shown.key == key) {
            return card;
        }
    }
    return nullptr;
}

std::expected<QString, QString> AiQuestionRegistry::showNew(const AiQuestionAsk& request,
                                                            Settled settled) {
    if (openCount() >= kAiMaxPendingQuestions) {
        return std::unexpected(
            QStringLiteral("too many questions are already waiting for the "
                           "user; wait for their answers first"));
    }
    QString id = request.user_input_id.isEmpty() ? newId() : request.user_input_id;
    if (id.isEmpty() || m_cards.contains(id) || m_settled_ids.contains(id)) {
        sak::logError("AI question registry refused a card under an id already in use: '{}'",
                      id.toStdString());
        return std::unexpected(
            QStringLiteral("a question with this id is already open or was "
                           "already answered"));
    }
    Card card;
    card.shown = AiOpenQuestion{
        .user_input_id = id,
        .session_id = m_session_id,
        .item_id = request.item_id,
        .turn_id = request.turn_id.isEmpty() ? request.item_id : request.turn_id,
        .questions = request.questions,
        .key = aiQuestionKey(request.questions),
        .state = AiOpenQuestionState::Waiting,
        .asked_at_ms = now(),
        .deadline_at_ms = {},
        .deferred_at_ms = {},
    };
    card.waiters.append(Waiter{
        .origin = request.origin,
        .questions = request.questions,
        .settled = std::move(settled),
    });
    card.deferrable = request.deferrable;
    // The card as stored: insert() hands back the entry it made, so no second lookup can miss.
    Card& shown = m_cards.insert(id, std::move(card)).value();
    m_order.append(id);
    armDeadline(shown);
    emitRequested(shown, false);
    publish();
    return id;
}

void AiQuestionRegistry::joinCard(Card& card, const AiQuestionAsk& request, Settled settled) {
    // The card keeps its own questions, row and turn; the new ask hears answers on its own ids.
    card.waiters.append(Waiter{
        .origin = request.origin,
        .questions = request.questions,
        .settled = std::move(settled),
    });
    if (card.shown.state == AiOpenQuestionState::Open) {
        card.shown.state = AiOpenQuestionState::Waiting;
        armDeadline(card);
        emitRequested(card, true);
    }
    publish();
}

void AiQuestionRegistry::emitRequested(const Card& card, bool replayed) const {
    emitEvent(AiQuestionRequestedEvent{
        .user_input_id = card.shown.user_input_id,
        .item_id = card.shown.item_id,
        .questions = card.shown.questions,
        .is_replayed = replayed ? std::optional<bool>(true) : std::nullopt,
    });
}

void AiQuestionRegistry::armDeadline(Card& card) {
    stopTimer(card);
    card.shown.deadline_at_ms.reset();
    if (!card.deferrable) {
        return;
    }
    const int seconds = aiQuestionDeferSeconds(m_defer_seconds ? m_defer_seconds()
                                                               : kAiQuestionDeferDefaultSeconds);
    if (seconds == 0) {
        return;  // never defer
    }
    const qint64 delay = static_cast<qint64>(seconds) * kMsPerSecond;
    card.shown.deadline_at_ms = now() + delay;
    card.cancel_timer = m_clock.start_timer(delay,
                                            [this, id = card.shown.user_input_id] { defer(id); });
}

void AiQuestionRegistry::stopTimer(Card& card) {
    if (card.cancel_timer) {
        std::exchange(card.cancel_timer, {})();
    }
}

void AiQuestionRegistry::defer(const QString& user_input_id) {
    Card* card = findCard(user_input_id);
    if (card == nullptr || card->shown.state != AiOpenQuestionState::Waiting) {
        return;
    }
    card->cancel_timer = {};
    card->shown.state = AiOpenQuestionState::Open;
    card->shown.deferred_at_ms =
        card->shown.deferred_at_ms.value_or(std::max(card->shown.asked_at_ms, now()));
    const QList<Waiter> waiters = std::exchange(card->waiters, {});
    const AiQuestionSettledEvent settled{
        .user_input_id = user_input_id,
        .outcome = QString(kAiQuestionOutcomeDeferred),
        .answers = {},
        .clarification = {},
    };
    emitEvent(settled);
    expireOldest();
    publish();
    for (const Waiter& waiter : waiters) {
        waiter.settled(AiQuestionOutcome{
            .user_input_id = user_input_id,
            .origin = waiter.origin,
            .end = AiQuestionEnd::Deferred,
            .answers = {},
            .clarification = {},
            .reason = {},
            .settled = settled,
        });
    }
}

// ======================================================================
// Decisions: one per id at a time
// ======================================================================

std::expected<AiQuestionRegistry::Card*, AiQuestionRefusal> AiQuestionRegistry::cardOrRefuse(
    const QString& user_input_id, AiOpenQuestionState wanted) {
    Card* card = findCard(user_input_id);
    if (card != nullptr && card->shown.state == wanted) {
        return card;
    }
    if (card != nullptr) {
        return refuse(AiQuestionError::NotOpen);
    }
    if (m_settled_ids.contains(user_input_id)) {
        sak::logWarning("AI question registry refused a second decision on question '{}'",
                        user_input_id.toStdString());
        return refuse(AiQuestionError::AlreadySettled);
    }
    sak::logWarning("AI question registry refused a decision on unknown question '{}'",
                    user_input_id.toStdString());
    return refuse(AiQuestionError::UnknownQuestion);
}

std::expected<void, AiQuestionRefusal> AiQuestionRegistry::answer(
    const QString& user_input_id, const QList<AiQuestionAnswer>& answers) {
    const Card* card = findCard(user_input_id);
    const bool deferred = card != nullptr && card->shown.state == AiOpenQuestionState::Open;
    const auto found = cardOrRefuse(
        user_input_id, deferred ? AiOpenQuestionState::Open : AiOpenQuestionState::Waiting);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (const auto valid = aiValidateQuestionAnswers((*found)->shown.questions, answers); !valid) {
        return refuse(AiQuestionError::AnswerNotAccepted, valid.error());
    }
    if (deferred) {
        return deliverLate(**found, answers, QString());
    }
    const AiOpenQuestionState state = (*found)->shown.deferred_at_ms.has_value()
                                          ? AiOpenQuestionState::AnsweredOnReask
                                          : AiOpenQuestionState::Answered;
    settleWaiting(user_input_id,
                  state,
                  AiQuestionOutcome{
                      .user_input_id = {},
                      .origin = {},
                      .end = AiQuestionEnd::Answered,
                      .answers = answers,
                      .clarification = {},
                      .reason = {},
                      .settled =
                          AiQuestionSettledEvent{
                              .user_input_id = {},
                              .outcome = QString(kAiQuestionOutcomeAnswered),
                              .answers = answers,
                              .clarification = {},
                          },
                  });
    return {};
}

std::expected<void, AiQuestionRefusal> AiQuestionRegistry::clarify(const QString& user_input_id,
                                                                   const QString& text) {
    const Card* card = findCard(user_input_id);
    const bool deferred = card != nullptr && card->shown.state == AiOpenQuestionState::Open;
    const auto found = cardOrRefuse(
        user_input_id, deferred ? AiOpenQuestionState::Open : AiOpenQuestionState::Waiting);
    if (!found) {
        return std::unexpected(found.error());
    }
    const auto clarification = aiValidateClarification(text);
    if (!clarification) {
        return refuse(AiQuestionError::ClarificationNotAccepted, clarification.error());
    }
    if (deferred) {
        return deliverLate(**found, {}, *clarification);
    }
    settleWaiting(user_input_id,
                  AiOpenQuestionState::Clarified,
                  AiQuestionOutcome{
                      .user_input_id = {},
                      .origin = {},
                      .end = AiQuestionEnd::Clarified,
                      .answers = {},
                      .clarification = *clarification,
                      .reason = {},
                      .settled =
                          AiQuestionSettledEvent{
                              .user_input_id = {},
                              .outcome = QString(kAiQuestionOutcomeClarified),
                              .answers = {},
                              .clarification = *clarification,
                          },
                  });
    return {};
}

std::expected<void, AiQuestionRefusal> AiQuestionRegistry::decline(const QString& user_input_id) {
    if (const auto found = cardOrRefuse(user_input_id, AiOpenQuestionState::Waiting); !found) {
        return std::unexpected(found.error());
    }
    settleWaiting(user_input_id,
                  AiOpenQuestionState::Cancelled,
                  AiQuestionOutcome{
                      .user_input_id = {},
                      .origin = {},
                      .end = AiQuestionEnd::Declined,
                      .answers = {},
                      .clarification = {},
                      .reason = {},
                      .settled =
                          AiQuestionSettledEvent{
                              .user_input_id = {},
                              .outcome = QString(kAiQuestionOutcomeCancelled),
                              .answers = {},
                              .clarification = {},
                          },
                  });
    return {};
}

std::expected<void, AiQuestionRefusal> AiQuestionRegistry::deliverLate(
    Card& card, const QList<AiQuestionAnswer>& answers, const QString& clarification) {
    if (!m_late_answer) {
        return refuse(AiQuestionError::NotDelivered);
    }
    const QString id = card.shown.user_input_id;
    // Marked first: a second answer before the chat reports back is refused, never sent twice.
    card.shown.state = AiOpenQuestionState::AnsweredLater;
    publish();
    m_late_answer(id,
                  aiQuestionLateAnswerText(id, card.shown.questions, answers, clarification),
                  aiQuestionLateAnswerDisplay(card.shown.questions));
    return {};
}

void AiQuestionRegistry::lateAnswerDelivered(const QString& user_input_id, bool taken) {
    Card* card = findCard(user_input_id);
    if (card == nullptr || card->shown.state != AiOpenQuestionState::AnsweredLater) {
        return;
    }
    if (taken) {
        retire(user_input_id, AiOpenQuestionState::AnsweredLater);
    } else {
        card->shown.state = AiOpenQuestionState::Open;
    }
    publish();
}

std::expected<void, AiQuestionRefusal> AiQuestionRegistry::dismiss(const QString& user_input_id) {
    const auto found = cardOrRefuse(user_input_id, AiOpenQuestionState::Open);
    if (!found) {
        return std::unexpected(found.error());
    }
    (*found)->shown.state = AiOpenQuestionState::Dismissed;
    publish();
    return {};
}

QString AiQuestionRegistry::dismissalNotes() const {
    QStringList notes;
    for (const QString& id : m_order) {
        const auto found = m_cards.constFind(id);
        if (found == m_cards.cend()) {
            continue;
        }
        const Card& card = found.value();
        if (card.shown.state == AiOpenQuestionState::Dismissed && !card.claimed) {
            notes.append(aiQuestionDismissedText(id));
        }
    }
    return notes.join(QLatin1Char('\n'));
}

AiDismissalClaim AiQuestionRegistry::claimDismissals() {
    AiDismissalClaim claim;
    for (const QString& id : std::as_const(m_order)) {
        Card* card = findCard(id);
        if (card != nullptr && card->shown.state == AiOpenQuestionState::Dismissed &&
            !card->claimed) {
            card->claimed = true;
            claim.user_input_ids.append(id);
            claim.notes.append(aiQuestionDismissedText(id));
        }
    }
    return claim;
}

void AiQuestionRegistry::commitDismissals(const AiDismissalClaim& claim) {
    for (const QString& id : claim.user_input_ids) {
        const Card* card = findCard(id);
        if (card != nullptr && card->claimed) {
            m_cards.remove(id);
            m_order.removeAll(id);
            rememberSettled(id);
        }
    }
    if (!claim.isEmpty()) {
        publish();
    }
}

void AiQuestionRegistry::releaseDismissals(const AiDismissalClaim& claim) {
    for (const QString& id : claim.user_input_ids) {
        if (Card* card = findCard(id); card != nullptr) {
            card->claimed = false;
        }
    }
}

// ======================================================================
// Settling, withdrawals, expiry, reminders
// ======================================================================

void AiQuestionRegistry::settleWaiting(const QString& user_input_id,
                                       AiOpenQuestionState state,
                                       AiQuestionOutcome outcome) {
    // Taken out and remembered first: whatever the sinks or the askers do next, this id can never
    // settle again.
    Card card = m_cards.take(user_input_id);
    m_order.removeAll(user_input_id);
    stopTimer(card);
    rememberSettled(user_input_id);
    outcome.user_input_id = user_input_id;
    outcome.settled.user_input_id = user_input_id;
    emitEvent(outcome.settled);
    card.shown.state = state;
    m_retired.append(card.shown);
    publish();
    for (const Waiter& waiter : std::as_const(card.waiters)) {
        AiQuestionOutcome heard = outcome;
        heard.origin = waiter.origin;
        if (outcome.end == AiQuestionEnd::Answered) {
            const auto mapped =
                aiAnswersForAsk(card.shown.questions, outcome.answers, waiter.questions);
            if (mapped) {
                heard.answers = *mapped;
            }
        }
        waiter.settled(heard);
    }
}

bool AiQuestionRegistry::withdraw(const QString& user_input_id, const QString& reason) {
    const Card* card = findCard(user_input_id);
    if (card == nullptr || card->shown.state != AiOpenQuestionState::Waiting) {
        return false;
    }
    settleWaiting(user_input_id,
                  AiOpenQuestionState::Cancelled,
                  AiQuestionOutcome{
                      .user_input_id = {},
                      .origin = {},
                      .end = AiQuestionEnd::Withdrawn,
                      .answers = {},
                      .clarification = {},
                      .reason = reason,
                      .settled =
                          AiQuestionSettledEvent{
                              .user_input_id = {},
                              .outcome = QString(kAiQuestionOutcomeCancelled),
                              .answers = {},
                              .clarification = {},
                          },
                  });
    return true;
}

qsizetype AiQuestionRegistry::withdrawOrigin(const QString& origin, const QString& reason) {
    qsizetype closed = 0;
    const QList<QString> order = m_order;
    for (const QString& id : order) {
        Card* card = findCard(id);
        if (card == nullptr || card->shown.state != AiOpenQuestionState::Waiting) {
            continue;
        }
        const auto others = std::ranges::count_if(card->waiters, [&origin](const Waiter& waiter) {
            return waiter.origin != origin;
        });
        const qsizetype mine = card->waiters.size() - others;
        if (mine == 0) {
            continue;
        }
        closed += mine;
        if (others == 0) {
            (void)withdraw(id, reason);  // the card's last asks: the card closes
            continue;
        }
        // Others still wait on the card: only these asks hear that they were withdrawn.
        QList<Waiter> leaving;
        card->waiters.removeIf([&](const Waiter& waiter) {
            const bool match = waiter.origin == origin;
            if (match) {
                leaving.append(waiter);
            }
            return match;
        });
        for (const Waiter& waiter : std::as_const(leaving)) {
            waiter.settled(AiQuestionOutcome{
                .user_input_id = id,
                .origin = origin,
                .end = AiQuestionEnd::Withdrawn,
                .answers = {},
                .clarification = {},
                .reason = reason,
                // NOLINTNEXTLINE(readability-trailing-comma) ; false positive: empty aggregate {}
                .settled = {},
            });
        }
    }
    return closed;
}

qsizetype AiQuestionRegistry::withdrawAll(const QString& reason) {
    const QList<QString> order = m_order;
    qsizetype closed = 0;
    for (const QString& id : order) {
        closed += withdraw(id, reason) ? 1 : 0;
    }
    return closed;
}

void AiQuestionRegistry::retire(const QString& user_input_id, AiOpenQuestionState state) {
    Card card = m_cards.take(user_input_id);
    m_order.removeAll(user_input_id);
    stopTimer(card);
    rememberSettled(user_input_id);
    card.shown.state = state;
    m_retired.append(card.shown);
}

void AiQuestionRegistry::expireOldest() {
    while (deferredCount() > kAiMaxOpenQuestionCards) {
        const auto oldest = std::ranges::find_if(m_order, [this](const QString& id) {
            return m_cards.value(id).shown.state == AiOpenQuestionState::Open;
        });
        if (oldest == m_order.cend()) {
            return;
        }
        // A copy (the temporary): retire() removes the id from m_order.
        retire(QString(*oldest), AiOpenQuestionState::Expired);
    }
}

bool AiQuestionRegistry::endTurn(bool approval_waits) {
    if (approval_waits) {
        return false;
    }
    // The oldest open card not yet reminded twice.
    const auto due = std::ranges::find_if(std::as_const(m_order), [this](const QString& id) {
        const Card* card = findCard(id);
        return card != nullptr && card->shown.state == AiOpenQuestionState::Open &&
               card->shown.reminders < kAiQuestionRemindersMax;
    });
    if (due == m_order.cend()) {
        return false;
    }
    ++findCard(*due)->shown.reminders;
    publish();
    return true;
}

void AiQuestionRegistry::rememberSettled(const QString& user_input_id) {
    m_settled_ids.insert(user_input_id);
    m_settled_order.append(user_input_id);
    while (m_settled_order.size() > kAiSettledQuestionIdsKept) {
        m_settled_ids.remove(m_settled_order.takeFirst());
    }
}

// ======================================================================
// What the page reads
// ======================================================================

bool AiQuestionRegistry::isOpen(const QString& user_input_id) const {
    const auto found = m_cards.constFind(user_input_id);
    return found != m_cards.constEnd() && found->shown.state == AiOpenQuestionState::Waiting;
}

qsizetype AiQuestionRegistry::openCount() const {
    return std::count_if(m_cards.cbegin(), m_cards.cend(), [](const Card& card) {
        return card.shown.state == AiOpenQuestionState::Waiting;
    });
}

qsizetype AiQuestionRegistry::deferredCount() const {
    return std::count_if(m_cards.cbegin(), m_cards.cend(), [](const Card& card) {
        return card.shown.state == AiOpenQuestionState::Open;
    });
}

std::optional<QString> AiQuestionRegistry::openOrigin(const QString& user_input_id) const {
    const auto found = m_cards.constFind(user_input_id);
    if (found == m_cards.constEnd() || found->shown.state != AiOpenQuestionState::Waiting ||
        found->waiters.isEmpty()) {
        return std::nullopt;
    }
    return found->waiters.front().origin;
}

std::optional<AiQuestionRequestedEvent> AiQuestionRegistry::openCard(
    const QString& user_input_id) const {
    if (!isOpen(user_input_id)) {
        return std::nullopt;
    }
    const AiOpenQuestion& shown = m_cards.constFind(user_input_id)->shown;
    return AiQuestionRequestedEvent{
        .user_input_id = shown.user_input_id,
        .item_id = shown.item_id,
        .questions = shown.questions,
        .is_replayed = {},
    };
}

AiOpenQuestionsSnapshot AiQuestionRegistry::snapshot() const {
    AiOpenQuestionsSnapshot out{.session_id = m_session_id, .questions = {}};
    for (const QString& id : m_order) {
        if (const auto found = m_cards.constFind(id); found != m_cards.cend()) {
            out.questions.append(found->shown);
        }
    }
    out.questions.append(m_retired);
    std::ranges::stable_sort(out.questions, {}, &AiOpenQuestion::asked_at_ms);
    return out;
}

void AiQuestionRegistry::publish() const {
    if (m_snapshot_sink) {
        m_snapshot_sink(snapshot());
    }
    m_retired.clear();
}

// ======================================================================
// The page's message
// ======================================================================

namespace {

/// The reference's backend name for a session whose model runs through S.A.K.'s own engine.
constexpr QLatin1StringView kModelApiBackend{"modelApi"};

QJsonObject openQuestionJson(const AiOpenQuestion& card) {
    // The questions in their wire shape, written by the event codec.
    const QJsonObject requested = aiAgentEventToJson(AiQuestionRequestedEvent{
        .user_input_id = card.user_input_id,
        .item_id = card.item_id,
        .questions = card.questions,
        .is_replayed = {},
    });
    QJsonObject out{
        {QStringLiteral("userInputId"), card.user_input_id},
        {QStringLiteral("sessionId"), card.session_id},
        {QStringLiteral("itemId"), card.item_id},
        {QStringLiteral("turnId"), card.turn_id},
        {QStringLiteral("questions"), requested.value(QLatin1StringView("questions"))},
        {QStringLiteral("key"), card.key},
        {QStringLiteral("state"), aiOpenQuestionStateName(card.state)},
        {QStringLiteral("askedAt"), card.asked_at_ms},
        {QStringLiteral("reminders"), card.reminders},
        {QStringLiteral("backend"), QString(kModelApiBackend)},
    };
    if (card.deadline_at_ms.has_value()) {
        out.insert(QStringLiteral("deadlineAt"), *card.deadline_at_ms);
    }
    if (card.deferred_at_ms.has_value()) {
        out.insert(QStringLiteral("deferredAt"), *card.deferred_at_ms);
    }
    return out;
}

}  // namespace

QJsonObject aiOpenQuestionsMessageJson(const AiOpenQuestionsSnapshot& snapshot) {
    QJsonArray questions;
    for (const AiOpenQuestion& card : snapshot.questions) {
        questions.append(openQuestionJson(card));
    }
    const QJsonObject body{
        {QStringLiteral("sessionId"), snapshot.session_id},
        {QStringLiteral("questions"), questions},
    };
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("openQuestions")},
        {QStringLiteral("snapshot"), body},
    };
}

}  // namespace sak::ai
