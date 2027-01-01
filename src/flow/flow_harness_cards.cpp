// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowHarnessHost: the cards of the run view (every question the runner asks, and every
// approval), the answers the page gives them, and the run view's state for the page.

#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/flow/flow_harness_host.h"
#include "sak/logger.h"

#include <QJsonArray>
#include <QMetaObject>

#include <algorithm>

namespace sak::flow {

namespace {

/// Longest text of the run view the page is given: a step's evidence or reason, a card's text.
constexpr qsizetype kViewTextMax = 1000;

QString bounded(const QString& text) {
    return text.left(kViewTextMax);
}

ai::AiApprovalChoice offeredChoice(const QString& id, const QString& label) {
    return ai::AiApprovalChoice{
        .choice_id = id,
        .label = label,
        .decision = {},
        .scope = {},
        .accepts_feedback = {},
        .rule_preview = {},
    };
}

/// The label a runner's answer id is shown with.
QString labelFor(FlowQuestion::Kind kind, const QString& id) {
    if (kind == FlowQuestion::Kind::Evidence) {
        return id == QLatin1String("done") ? QStringLiteral("Done") : QStringLiteral("Skip");
    }
    if (kind == FlowQuestion::Kind::Check) {
        return id == QLatin1String("pass") ? QStringLiteral("Passed") : QStringLiteral("Failed");
    }
    return id;  // a decision's way out, or an input's value, is its own label
}

FlowRunCard::Kind cardKindOf(FlowQuestion::Kind kind) {
    switch (kind) {
    case FlowQuestion::Kind::Input:
        return FlowRunCard::Kind::Input;
    case FlowQuestion::Kind::Check:
        return FlowRunCard::Kind::Check;
    case FlowQuestion::Kind::Choice:
        return FlowRunCard::Kind::Choice;
    case FlowQuestion::Kind::Approval:
        return FlowRunCard::Kind::Approval;
    case FlowQuestion::Kind::Evidence:
        break;
    }
    return FlowRunCard::Kind::Evidence;
}

QString cardKindName(FlowRunCard::Kind kind) {
    switch (kind) {
    case FlowRunCard::Kind::Input:
        return QStringLiteral("input");
    case FlowRunCard::Kind::Check:
        return QStringLiteral("check");
    case FlowRunCard::Kind::Choice:
        return QStringLiteral("choice");
    case FlowRunCard::Kind::Approval:
        return QStringLiteral("approval");
    case FlowRunCard::Kind::Evidence:
        break;
    }
    return QStringLiteral("evidence");
}

/// The two answers the host's own approval card offers: go ahead once, or do not. Never one "for
/// this session": a command never gets one (D-C7), and a workflow step is a command.
QList<ai::AiApprovalChoice> ownApprovalChoices() {
    return {
        ai::AiApprovalChoice{
            .choice_id = QString(ai::kAiApprovalChoiceAllowOnce),
            .label = QStringLiteral("Allow once"),
            .decision = QString(ai::kAiApprovalDecisionApproved),
            .scope = QString(ai::kAiApprovalScopeOnce),
            .accepts_feedback = {},
            .rule_preview = {},
        },
        ai::AiApprovalChoice{
            .choice_id = QString(ai::kAiApprovalChoiceAbort),
            .label = QStringLiteral("Reject"),
            .decision = QString(ai::kAiApprovalDecisionAbort),
            .scope = QString(ai::kAiApprovalScopeOnce),
            .accepts_feedback = true,
            .rule_preview = {},
        },
    };
}

/// The service's choices on a card, less any "for this session" one (Assisted never offers it).
QList<ai::AiApprovalChoice> withoutSessionChoices(const QList<ai::AiApprovalChoice>& offered) {
    QList<ai::AiApprovalChoice> out;
    for (const ai::AiApprovalChoice& offer : offered) {
        if (offer.choice_id != ai::kAiApprovalChoiceAllowSession &&
            offer.scope != ai::kAiApprovalScopeSession) {
            out.append(offer);
        }
    }
    return out;
}

bool offers(const QList<ai::AiApprovalChoice>& choices, const QString& id) {
    return std::ranges::any_of(choices, [&id](const ai::AiApprovalChoice& offer) {
        return offer.choice_id == id;
    });
}

/// One step of the checklist; @p note is its running call's latest progress note, if any.
QJsonObject itemJson(const FlowRunItem& item, const QString& note) {
    QJsonObject out{
        {QStringLiteral("node_id"), item.node_id},
        {QStringLiteral("title"), item.title},
        {QStringLiteral("kind"), item.kind},
        {QStringLiteral("status"), flowItemStatusName(item.status)},
        {QStringLiteral("outcome"), item.outcome},
        {QStringLiteral("evidence"), bounded(item.evidence)},
        {QStringLiteral("reason"), bounded(item.reason)},
    };
    if (!note.isEmpty()) {
        out.insert(QStringLiteral("note"), bounded(note));
    }
    return out;
}

QJsonObject cardJson(const FlowRunCard& card) {
    QJsonArray choices;
    for (const ai::AiApprovalChoice& offer : card.choices) {
        choices.append(QJsonObject{
            {QStringLiteral("id"), offer.choice_id},
            {QStringLiteral("label"), offer.label},
        });
    }
    QJsonObject out{
        {QStringLiteral("id"), card.id},
        {QStringLiteral("kind"), cardKindName(card.kind)},
        {QStringLiteral("node_id"), card.node_id},
        {QStringLiteral("title"), card.title},
        {QStringLiteral("text"), bounded(card.text)},
        {QStringLiteral("choices"), choices},
        {QStringLiteral("native"), card.native},
        {QStringLiteral("error"), card.error},
        {QStringLiteral("policy_class"), card.policy_class},
    };
    if (card.kind == FlowRunCard::Kind::Approval) {
        // The chat's approval card payload, as the transcript carries it.
        out.insert(QStringLiteral("approval"),
                   ai::aiAgentEventToJson(ai::AiAgentEvent{card.event}));
    }
    return out;
}

/// What the finish lists: how each step ended, and every refusal by name.
QJsonObject finishJson(const FlowRun& run) {
    int done = 0;
    int failed = 0;
    int skipped = 0;
    QJsonArray refused;
    for (const FlowRunItem& item : run.items) {
        if (item.status == FlowItemStatus::Done) {
            ++done;
        } else if (item.status == FlowItemStatus::Failed) {
            ++failed;
        } else if (item.status == FlowItemStatus::Skipped) {
            ++skipped;
        }
        if (item.status == FlowItemStatus::Skipped &&
            item.reason.startsWith(QLatin1String("refused"))) {
            refused.append(QJsonObject{
                {QStringLiteral("title"), item.title},
                {QStringLiteral("reason"), bounded(item.reason)},
            });
        }
    }
    return QJsonObject{
        {QStringLiteral("done"), done},
        {QStringLiteral("failed"), failed},
        {QStringLiteral("skipped"), skipped},
        {QStringLiteral("refused"), refused},
        {QStringLiteral("end_reason"), run.end_reason},
    };
}

QString stateName(FlowRunState state) {
    switch (state) {
    case FlowRunState::Finished:
        return QStringLiteral("finished");
    case FlowRunState::Abandoned:
        return QStringLiteral("abandoned");
    case FlowRunState::Open:
        break;
    }
    return QStringLiteral("open");
}

}  // namespace

// ======================================================================
// Questions become cards
// ======================================================================

void FlowHarnessHost::ask(const FlowQuestion& question) {
    if (m_unwatched) {
        askUnwatched(question);
        return;
    }
    const bool approval = question.kind == FlowQuestion::Kind::Approval;
    if (approval && m_driver == FlowRunDriver::Ai && allowedOutright(question.action.request_id)) {
        // A chat runs a call the engine allows without a card, and no chat could answer one of
        // the host's own: Step by step's card before every step is the Workflows tab's.
        approveUnasked(approvalCard(question));
        return;
    }
    m_cards.append(approval ? approvalCard(question) : questionCard(question));
    Q_EMIT viewChanged();
}

bool FlowHarnessHost::allowedOutright(const QString& request_id) const {
    const auto judged = m_judged.constFind(request_id);
    return judged != m_judged.cend() && judged->approval_id.isEmpty() &&
           judged->judgement.verdict == ai::AiPermissionVerdict::Allow;
}

void FlowHarnessHost::approveUnasked(const FlowRunCard& card) {
    const auto judged = m_judged.find(card.request_id);
    if (judged != m_judged.end()) {
        judged->answered = true;
        judged->approved = true;
        judged->from_service = false;  // judged again before it runs, and refused if it now asks
        judged->approval = QString(kFlowAllowedUnasked);
    }
    deliverApproval(card, true, QString());
}

void FlowHarnessHost::askUnwatched(const FlowQuestion& question) {
    if (question.kind == FlowQuestion::Kind::Approval &&
        allowedOutright(question.action.request_id)) {
        approveUnasked(approvalCard(question));
        return;
    }
    // Nobody is left to answer: the step is skipped, never answered on anyone's behalf. Queued
    // like every answer, so the runner moves on after this call has returned.
    QMetaObject::invokeMethod(
        this,
        [this, question_id = question.question_id] {
            deliver([this, question_id] {
                const std::expected<void, QString> skipped =
                    m_runner.skipQuestion(question_id, QString(kFlowStoppedBeforeAskReason));
                if (!skipped) {
                    logWarning("Workflow run {}: a question was not skipped: {}",
                               m_run_id.toStdString(),
                               skipped.error().toStdString());
                }
                Q_EMIT viewChanged();
            });
        },
        Qt::QueuedConnection);
}

FlowRunCard FlowHarnessHost::questionCard(const FlowQuestion& question) const {
    FlowRunCard card;
    card.id = question.question_id;
    card.question_id = question.question_id;
    card.kind = cardKindOf(question.kind);
    card.node_id = question.node_id;
    card.title = question.title;
    card.text = question.text;
    for (const QString& id : question.choices) {
        card.choices.append(offeredChoice(id, labelFor(question.kind, id)));
    }
    return card;
}

FlowRunCard FlowHarnessHost::approvalCard(const FlowQuestion& question) const {
    FlowRunCard card;
    card.kind = FlowRunCard::Kind::Approval;
    card.question_id = question.question_id;
    card.request_id = question.action.request_id;
    card.node_id = question.node_id;
    card.title = question.title;
    card.text = question.text;
    card.policy_class = question.policy_class;
    const auto judged = m_judged.constFind(card.request_id);
    if (judged != m_judged.cend() && !judged->approval_id.isEmpty()) {
        // The service's own approval: its card, answered through decide() and judged again
        // there; a high-stakes one only in the native dialog the service already opened.
        card.id = judged->approval_id;
        card.approval_id = judged->approval_id;
        card.event = m_requested.value(judged->approval_id);
        card.native = judged->judgement.high_stakes;
        card.choices = withoutSessionChoices(card.event.available_choices);
        card.event.available_choices = card.choices;
        return card;
    }
    // A step the engine allows outright: Step by step still asks before it (D-C7), on a card
    // with the same payload, whose id the host issues and accepts once. What it shows is what the
    // service's card would: the call's arguments and the subject the tool runner's prepare() gave.
    card.id = question.question_id;
    card.choices = ownApprovalChoices();
    card.event.approval_id = card.id;
    card.event.item_id = card.request_id;
    card.event.tool_name = question.action.tool;
    if (judged != m_judged.cend()) {
        card.event.raw_args = judged->call.arguments_json;
        card.event.subject = judged->preparation.subject;
    }
    card.event.requirement_id = ai::AiRequirementRef{.approval_id = card.id, .source_index = 0};
    card.event.available_choices = card.choices;
    card.event.note = QStringLiteral("Step by step asks before every step");
    return card;
}

// ======================================================================
// Answers
// ======================================================================

std::expected<void, QString> FlowHarnessHost::answerCard(const QString& card_id,
                                                         const QString& choice_id,
                                                         const QString& text) {
    const auto found = std::ranges::find_if(m_cards, [&card_id](const FlowRunCard& shown) {
        return shown.id == card_id;
    });
    if (found == m_cards.end()) {
        return std::unexpected(QStringLiteral("that card is not open"));
    }
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization) ; answering removes the card
    const FlowRunCard card = *found;
    if (card.native) {
        // D-C27: page script can send this message, so a high-stakes step is never answered
        // from the page.
        logWarning(
            "Workflow run: the page answered card {}, which only the confirmation dialog "
            "answers",
            card_id.toStdString());
        return std::unexpected(
            QStringLiteral("this step is confirmed only in S.A.K.'s confirmation dialog"));
    }
    if (card.kind == FlowRunCard::Kind::Approval) {
        return answerApproval(card, choice_id, text);
    }
    if (card.kind != FlowRunCard::Kind::Input && !offers(card.choices, choice_id)) {
        return std::unexpected(QStringLiteral("that answer is not one this card offers"));
    }
    deliverAnswer(card,
                  FlowAnswer{
                      .question_id = card.question_id,
                      .choice = choice_id,
                      .text = text,
                  });
    return {};
}

std::expected<void, QString> FlowHarnessHost::answerApproval(const FlowRunCard& card,
                                                             const QString& choice_id,
                                                             const QString& text) {
    if (!offers(card.choices, choice_id)) {
        return std::unexpected(QStringLiteral("that answer is not one this card offers"));
    }
    if (!card.approval_id.isEmpty()) {
        // The service judges the call again and settles it once (onApprovalSettled).
        const auto decided =
            m_approvals->decide(card.approval_id, choice_id, text, ai::AiApprovalChannel::Web);
        if (!decided) {
            return std::unexpected(ai::aiApprovalErrorText(decided.error()));
        }
        return {};
    }
    const bool approved = choice_id == ai::kAiApprovalChoiceAllowOnce;
    const auto judged = m_judged.find(card.request_id);
    if (judged != m_judged.end()) {
        judged->answered = true;
        judged->approved = approved;
        judged->from_service = false;
        judged->approval = QStringLiteral("approval %1: %2").arg(card.id, choice_id);
    }
    removeCard(card.id);
    deliverApproval(card, approved, text);
    return {};
}

void FlowHarnessHost::deliverAnswer(const FlowRunCard& card, const FlowAnswer& answer) {
    deliver([this, card_id = card.id, answer] {
        const std::expected<void, QString> taken = m_runner.answer(answer);
        const auto open = std::ranges::find_if(m_cards, [&card_id](const FlowRunCard& shown) {
            return shown.id == card_id;
        });
        if (taken) {
            removeCard(card_id);
            closeRunIfDone();
        } else if (open != m_cards.end()) {
            open->error = taken.error();  // the card stays open and says why
        }
        Q_EMIT viewChanged();
    });
}

void FlowHarnessHost::removeCard(const QString& card_id) {
    m_cards.removeIf([&card_id](const FlowRunCard& shown) { return shown.id == card_id; });
}

// ======================================================================
// The run view
// ======================================================================

QJsonObject FlowHarnessHost::viewJson() const {
    const FlowRun& current = currentRun();
    const QHash<QString, QString> notes = stepNotes();
    QJsonArray items;
    for (const FlowRunItem& item : current.items) {
        items.append(itemJson(item, notes.value(item.node_id)));
    }
    QJsonArray notices;
    for (const QString& notice : current.notices + m_notices) {
        notices.append(bounded(notice));
    }
    QJsonArray cards;
    for (const FlowRunCard& card : m_cards) {
        cards.append(cardJson(card));
    }
    QJsonObject view{
        {QStringLiteral("run_id"), m_run_id},
        {QStringLiteral("flow_id"), current.flow_id},
        {QStringLiteral("flow_name"), current.flow_name},
        {
            QStringLiteral("mode"),
            m_mode == FlowRunMode::Unattended ? QStringLiteral("unattended")
                                              : QStringLiteral("assisted"),
        },
        {QStringLiteral("state"), stateName(current.state)},
        {QStringLiteral("stopping"), current.stopping},
        {QStringLiteral("stop_reason"), bounded(current.stop_reason)},
        {QStringLiteral("items"), items},
        {QStringLiteral("notices"), notices},
        {QStringLiteral("cards"), cards},
    };
    if (m_started && current.state != FlowRunState::Open) {
        view.insert(QStringLiteral("finish"), finishJson(current));
    }
    return view;
}

}  // namespace sak::flow
