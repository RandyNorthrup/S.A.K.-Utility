// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_tool_scheduler.h"

#include "sak/logger.h"

#include <QHash>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

/// The model-facing reason of a call the judge refused without a tool error of its own.
constexpr QLatin1StringView kJudgeRefused{"refused by S.A.K.'s tool policy"};

AiTranscriptItem toolRow(const AiToolRunRequest& request) {
    AiTranscriptItem item;
    item.item_id = request.item_id;
    item.kind = QString(kAiItemKindToolCall);
    item.status = QString(kAiItemStatusInProgress);
    item.turn_id = request.turn_id;
    item.tool = request.call.name;
    item.args = request.call.arguments_json;
    return item;
}

/// What the model is told for a call the user rejected on its card, with what they wrote.
QString rejectionReason(const AiApprovalOutcome& outcome) {
    const QString reason = outcome.reason.isEmpty()
                               ? QStringLiteral("rejected: the user declined this call")
                               : outcome.reason;
    const QString feedback = outcome.feedback.trimmed();
    return feedback.isEmpty() ? reason : reason + QStringLiteral("; the user said: ") + feedback;
}

}  // namespace

AiToolScheduler::AiToolScheduler(AiToolSchedulerDeps deps, QObject* parent)
    : QObject(parent), m_deps(std::move(deps)) {
    Q_ASSERT(m_deps.runner != nullptr && m_deps.approvals != nullptr);
    Q_ASSERT(m_deps.new_id && m_deps.emit_event);
    connect(m_deps.runner, &IAiToolRunner::settled, this, &AiToolScheduler::onRunnerSettled);
    connect(m_deps.runner, &IAiToolRunner::outputDelta, this, &AiToolScheduler::onRunnerOutput);
    connect(m_deps.approvals,
            &AiApprovalService::approvalSettled,
            this,
            &AiToolScheduler::onApprovalSettled);
}

AiToolScheduler::~AiToolScheduler() {
    if (m_busy) {
        sak::logWarning("AI tool scheduler destroyed with a tool round under way");
    }
}

// ======================================================================
// The round
// ======================================================================

void AiToolScheduler::run(const AiToolRoundInput& round, PhaseSink phase, Done done) {
    Q_ASSERT(!m_busy);
    m_round = round;
    m_phase = std::move(phase);
    m_done = std::move(done);
    m_context = m_deps.context_for ? m_deps.context_for(round) : AiToolCallContext{};
    if (round.turn_id != m_guard_turn || round.user_input_admitted) {
        m_guard.reset();
        m_guard_turn = round.turn_id;
    }
    QHash<QString, int> key_counts;
    for (const OpenAIFunctionCall& call : round.calls) {
        const QString key = aiToolRepeatKey(call);
        key_counts.insert(key, key_counts.value(key) + 1);
    }
    m_entries.clear();
    for (const OpenAIFunctionCall& call : round.calls) {
        Entry entry;
        entry.request = AiToolRunRequest{
            .call = call,
            .item_id = m_deps.new_id(),
            .turn_id = round.turn_id,
            .context = m_context,
        };
        // A call made twice in one response never overlaps its twin (the reference's rule).
        entry.overlappable = key_counts.value(aiToolRepeatKey(call)) == 1;
        m_entries.append(std::move(entry));
    }
    m_next = 0;
    m_flushed = 0;
    m_busy = true;
    m_stopping = false;
    m_stop_reason.clear();
    step();
}

void AiToolScheduler::step() {
    if (m_in_step || !m_busy) {
        return;
    }
    m_in_step = true;
    // Bounded: every pass settles a call or starts asynchronous work, and there are size() calls.
    for (qsizetype pass = 0; pass <= m_entries.size() + 1; ++pass) {
        flushInOrder();
        if (hasWork()) {
            break;
        }
        if (m_flushed == m_entries.size() || m_stopping) {
            m_in_step = false;
            finish(!m_stopping);
            return;
        }
        if (launchNext()) {
            break;
        }
    }
    m_in_step = false;
}

bool AiToolScheduler::launchNext() {
    QList<qsizetype> group;
    while (m_next < m_entries.size()) {
        const Admit admitted = admit(*(m_entries.begin() + m_next), !group.isEmpty());
        if (admitted == Admit::Stop) {
            break;
        }
        if (admitted == Admit::Skip) {
            ++m_next;
            continue;
        }
        group.append(m_next);
        ++m_next;
        if (admitted == Admit::JoinAndClose || group.size() >= kAiMaxParallelReadCalls) {
            break;
        }
    }
    for (const qsizetype index : group) {
        runEntry(*(m_entries.begin() + index));
    }
    return hasWork();
}

/// Prepares and judges @p entry as far as it can go now, in call order: settled already (skip
/// it), waiting (stop the group here), or allowed to run (with the reads before it, or alone).
AiToolScheduler::Admit AiToolScheduler::admit(Entry& entry, bool group_open) {
    if (entry.state == EntryState::Unprepared) {
        prepare(entry);
    }
    if (entry.state == EntryState::Settled) {
        return Admit::Skip;
    }
    const bool overlaps = entry.overlappable && entry.preparation.parallel_read;
    if (group_open && !overlaps) {
        return Admit::Stop;  // a call that runs alone waits for the reads before it
    }
    if (entry.state == EntryState::Prepared) {
        judge(entry);
    }
    if (entry.state == EntryState::Settled) {
        return Admit::Skip;
    }
    if (entry.state == EntryState::AwaitingApproval) {
        return Admit::Stop;  // nothing after it starts before it is answered
    }
    return overlaps ? Admit::Join : Admit::JoinAndClose;
}

void AiToolScheduler::prepare(Entry& entry) {
    entry.preparation = m_deps.runner->prepare(entry.request.call, m_context);
    entry.row_started = true;
    m_deps.emit_event(AiItemStartedEvent{.item = toolRow(entry.request)});
    if (!entry.preparation.refusal.isEmpty()) {
        settleLocally(entry, aiToolRefusedSettlement(entry.request, entry.preparation.refusal));
        return;
    }
    if (const auto refusal = m_guard.refusalFor(entry.request.call); refusal.has_value()) {
        entry.guard_refused = true;
        settleLocally(entry, aiToolRefusedSettlement(entry.request, *refusal));
        return;
    }
    entry.state = EntryState::Prepared;
}

void AiToolScheduler::judge(Entry& entry) {
    notifyPhase(AiToolPhase::Judging);
    const AiApprovalTicket ticket = m_deps.approvals->request(AiApprovalRequest{
        .item_id = entry.request.item_id,
        .raw_args = entry.request.call.arguments_json,
        .turn_id = entry.request.turn_id,
        .subject = entry.preparation.subject,
        .query = entry.preparation.query,
    });
    if (!ticket.approval_id.isEmpty()) {
        entry.approval_id = ticket.approval_id;
        entry.state = EntryState::AwaitingApproval;
        notifyPhase(AiToolPhase::AwaitingApproval);
        return;
    }
    if (ticket.judgement.verdict == AiPermissionVerdict::Allow) {
        entry.state = EntryState::Allowed;
        return;
    }
    if (!ticket.judgement.notice.isEmpty()) {
        m_deps.emit_event(AiBackendNoticeEvent{
            .level = QString(kAiNoticeLevelWarning),
            .text = ticket.judgement.notice,
        });
    }
    const QString reason = ticket.judgement.reason.isEmpty() ? QString(kJudgeRefused)
                                                             : ticket.judgement.reason;
    settleLocally(entry, aiToolRefusedSettlement(entry.request, reason));
}

void AiToolScheduler::runEntry(Entry& entry) {
    const auto accepted = m_deps.runner->run(entry.request);
    if (!accepted) {
        settleLocally(
            entry, aiToolRefusedSettlement(entry.request, aiToolRunRefusalText(accepted.error())));
        return;
    }
    entry.state = EntryState::Running;
    notifyPhase(AiToolPhase::Running);
}

void AiToolScheduler::settleLocally(Entry& entry, const AiToolSettlement& settlement) {
    if (!entry.row_started) {
        entry.row_started = true;
        m_deps.emit_event(AiItemStartedEvent{.item = toolRow(entry.request)});
    }
    entry.settlement = settlement;
    entry.state = EntryState::Settled;
}

/// Completes every settled row in call order, up to the first call not settled yet.
void AiToolScheduler::flushInOrder() {
    while (m_flushed < m_entries.size()) {
        const Entry& entry = m_entries.at(m_flushed);
        if (entry.state != EntryState::Settled || !entry.settlement.has_value()) {
            return;
        }
        const AiToolSettlement& settlement = *entry.settlement;
        AiTranscriptItem item = toolRow(entry.request);
        item.status = entry.rejected ? QString(kAiItemStatusRejected)
                                     : aiToolSettlementItemStatus(settlement);
        if (!settlement.visible_output.isEmpty()) {
            item.visible_output = settlement.visible_output;
        }
        if (!settlement.failure_reason.isEmpty()) {
            item.failure_reason = settlement.failure_reason;
        }
        item.exit_code = settlement.exit_code;
        if (settlement.duration_ms > 0) {
            item.duration_ms = settlement.duration_ms;
        }
        if (!entry.guard_refused) {
            m_guard.observe(entry.request.call, settlement.output.output);
        }
        ++m_flushed;
        m_deps.emit_event(AiItemCompletedEvent{.item = std::move(item)});
    }
}

void AiToolScheduler::finish(bool complete) {
    AiToolRoundResult result;
    result.complete = complete;
    for (const Entry& entry : m_entries) {
        Q_ASSERT(entry.settlement.has_value());
        if (entry.settlement.has_value()) {
            result.outputs.append(entry.settlement.value().output);
        }
    }
    m_busy = false;
    m_entries.clear();
    const Done done = std::exchange(m_done, {});
    m_phase = {};
    if (done) {
        done(result);
    }
}

// ======================================================================
// Answers from the runner and the approval service; Stop
// ======================================================================

void AiToolScheduler::onRunnerSettled(const AiToolSettlement& settlement) {
    Entry* entry = entryForCall(settlement.call.call_id);
    if (entry == nullptr || entry->state != EntryState::Running) {
        return;  // a call of another caller of the shared runner
    }
    entry->settlement = settlement;
    entry->state = EntryState::Settled;
    step();
}

void AiToolScheduler::onRunnerOutput(const QString& call_id, const QString& text) {
    const Entry* entry = entryForCall(call_id);
    if (entry == nullptr || entry->state != EntryState::Running) {
        return;
    }
    m_deps.emit_event(AiTextDeltaEvent{
        .item_id = entry->request.item_id,
        .field = QString(kAiDeltaFieldOutput),
        .delta = text,
    });
}

void AiToolScheduler::onApprovalSettled(const AiApprovalOutcome& outcome) {
    // One event-loop turn later: the session says approvalResolved first, then the row settles
    // (the order the chat shows them in), whichever of the two heard the service first.
    QTimer::singleShot(0, this, [this, outcome] { applyApproval(outcome); });
}

void AiToolScheduler::applyApproval(const AiApprovalOutcome& outcome) {
    Entry* entry = nullptr;
    for (Entry& candidate : m_entries) {
        if (candidate.state == EntryState::AwaitingApproval &&
            candidate.approval_id == outcome.approval_id) {
            entry = &candidate;
        }
    }
    if (entry == nullptr) {
        return;
    }
    if (outcome.approved && !m_stopping) {
        entry->request.human_confirmed = outcome.human_confirmed;
        entry->state = EntryState::Allowed;
    } else if (outcome.cancelled || m_stopping) {
        const QString reason = m_stopping ? m_stop_reason : outcome.reason;
        settleLocally(*entry, aiToolCancelledSettlement(entry->request, reason));
    } else {
        entry->rejected = true;
        settleLocally(*entry, aiToolRefusedSettlement(entry->request, rejectionReason(outcome)));
    }
    step();
}

void AiToolScheduler::stop(const QString& reason) {
    if (!m_busy || m_stopping) {
        return;
    }
    m_stopping = true;
    m_stop_reason = reason;
    m_in_step = true;  // the answers below arrive while every call is being stopped
    for (Entry& entry : m_entries) {
        stopEntry(entry, reason);
    }
    // A pending approval the service could not cancel is settled here, so no call is left open.
    for (Entry& entry : m_entries) {
        if (entry.state == EntryState::AwaitingApproval) {
            settleLocally(entry, aiToolCancelledSettlement(entry.request, reason));
        }
    }
    m_in_step = false;
    step();
}

void AiToolScheduler::stopEntry(Entry& entry, const QString& reason) {
    switch (entry.state) {
    case EntryState::AwaitingApproval:
        (void)m_deps.approvals->cancel(entry.approval_id, reason);
        return;
    case EntryState::Running:
        // Settles Interrupted through the runner once its work has stopped.
        (void)m_deps.runner->cancel(entry.request.call.call_id, QString(kAiToolInterruptedByStop));
        return;
    case EntryState::Unprepared:
    case EntryState::Prepared:
    case EntryState::Allowed:
        settleLocally(entry, aiToolCancelledSettlement(entry.request, reason));
        return;
    case EntryState::Settled:
        return;
    }
}

AiToolScheduler::Entry* AiToolScheduler::entryForCall(const QString& call_id) {
    for (Entry& entry : m_entries) {
        if (entry.request.call.call_id == call_id) {
            return &entry;
        }
    }
    return nullptr;
}

bool AiToolScheduler::hasWork() const {
    return std::ranges::any_of(m_entries, [](const Entry& entry) {
        return entry.state == EntryState::Running || entry.state == EntryState::AwaitingApproval;
    });
}

void AiToolScheduler::notifyPhase(AiToolPhase phase) const {
    if (m_phase) {
        m_phase(phase);
    }
}

}  // namespace sak::ai
