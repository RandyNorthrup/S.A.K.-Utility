// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_resume.h"

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_approval_gate_recorder.h"
#include "sak/ai/agent/ai_chat_history_facts.h"
#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate_store.h"
#include "sak/logger.h"

#include <QDir>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kRedactionMarker{"[redacted]"};

/// The calls of the history with no output anywhere after them, in call order. A call id named
/// twice is refused: the history cannot say which call an output would answer.
std::expected<QVector<TurnItem>, QString> unansweredCalls(const QVector<TurnItem>& items) {
    QSet<QString> answered;
    QSet<QString> called;
    for (const TurnItem& item : items) {
        if (item.kind == TurnItemKind::FunctionOutput) {
            answered.insert(item.call_id);
        } else if (item.kind == TurnItemKind::FunctionCall) {
            if (called.contains(item.call_id)) {
                return std::unexpected(QStringLiteral("The chat's history names one call twice: %1")
                                           .arg(item.call_id));
            }
            called.insert(item.call_id);
        }
    }
    QVector<TurnItem> calls;
    for (const TurnItem& item : items) {
        if (item.kind == TurnItemKind::FunctionCall && !answered.contains(item.call_id)) {
            calls.append(item);
        }
    }
    return calls;
}

/// The latest record of every tool-approval gate still waiting, in the order they were opened.
QVector<AiHumanGate> waitingGates(const QVector<AiHumanGate>& gates) {
    QHash<QString, AiHumanGate> latest;
    QStringList order;
    for (const AiHumanGate& gate : gates) {
        if (gate.gate_id.isEmpty() || !isKnownHumanGateStatus(gate.status)) {
            continue;  // a malformed record never decides a gate (ai_human_gate.h)
        }
        if (!latest.contains(gate.gate_id)) {
            order.append(gate.gate_id);
        }
        latest.insert(gate.gate_id, gate);
    }
    QVector<AiHumanGate> waiting;
    for (const QString& id : order) {
        const AiHumanGate gate = latest.value(id);
        if (gate.isPending() && gate.kind == kAiGateKindToolApproval) {
            waiting.append(gate);
        }
    }
    return waiting;
}

/// The planning state: what is placed, and the waiting gates not matched yet.
struct Placing {
    AiResumePlan plan;
    QSet<QString> placed;
    QVector<AiHumanGate> waiting;
    QSet<qsizetype> taken;
};

/// The first gate not yet taken that names @p call as its card did (tool and arguments).
qsizetype matchingGate(const Placing& placing, const TurnItem& call) {
    for (qsizetype index = 0; index < placing.waiting.size(); ++index) {
        const AiHumanGate& gate = placing.waiting.at(index);
        if (!placing.taken.contains(index) && gate.name == call.name &&
            gate.metadata.value(QStringLiteral("raw_args")).toString() == call.arguments_json) {
            return index;
        }
    }
    return -1;
}

OpenAIFunctionCall callOf(const TurnItem& item) {
    return {.call_id = item.call_id, .name = item.name, .arguments_json = item.arguments_json};
}

/// A plan an earlier restart made and no turn took yet keeps its calls, while they still wait.
void placeEarlierPlan(Placing& placing,
                      const AiRestoredLog& restored,
                      const QSet<QString>& unanswered) {
    if (!restored.resume_pending.has_value()) {
        return;
    }
    for (const OpenAIFunctionCall& call : *restored.resume_pending) {
        if (unanswered.contains(call.call_id) && !placing.placed.contains(call.call_id)) {
            placing.plan.pre_round.append(call);
            placing.placed.insert(call.call_id);
        }
    }
}

void placeCall(Placing& placing, const TurnItem& call, const QHash<QString, QString>& settled) {
    placing.placed.insert(call.call_id);
    const qsizetype gate = matchingGate(placing, call);
    if (gate >= 0) {
        placing.taken.insert(gate);
        placing.plan.superseded_gates.append(placing.waiting.at(gate).gate_id);
        if (!call.arguments_json.contains(kRedactionMarker)) {
            placing.plan.pre_round.append(callOf(call));
            return;
        }
        placing.plan.settled.append(
            {.call_id = call.call_id, .output = QString(kAiResumeArgumentsNotKept)});
        return;
    }
    const auto output = settled.constFind(call.call_id);
    placing.plan.settled.append({
        .call_id = call.call_id,
        .output = output != settled.constEnd() ? *output : QString(kAiResumeMayHaveRun),
    });
}

/// True when no call id is in two of: the pre-round, the settled outputs, the cursor's outputs.
bool disjoint(const AiResumePlan& plan, const AiTurnCursor& cursor) {
    QSet<QString> seen;
    const auto add = [&seen](const QString& call_id) {
        if (seen.contains(call_id)) {
            return false;
        }
        seen.insert(call_id);
        return true;
    };
    for (const OpenAIFunctionOutput& output : cursor.unsent_outputs) {
        if (!add(output.call_id)) {
            return false;
        }
    }
    for (const OpenAIFunctionOutput& output : plan.settled) {
        if (!add(output.call_id)) {
            return false;
        }
    }
    return std::ranges::all_of(plan.pre_round, [&add](const OpenAIFunctionCall& call) {
        return add(call.call_id);
    });
}

QString sessionDirectory(const ConversationStore& store, const QString& session_id) {
    return QDir(store.rootDirectory()).filePath(session_id);
}

std::expected<QVector<TurnItem>, QString> loadTurnItems(const ConversationStore& store,
                                                        const QString& session_id) {
    QString error;
    const auto stored = store.loadTurnRecords(session_id, &error);
    if (!stored.has_value()) {
        return std::unexpected(error);
    }
    QVector<TurnItem> items;
    for (const QJsonObject& object : *stored) {
        auto item = TurnItem::fromJson(object);
        if (!item) {
            return std::unexpected(item.error());
        }
        items.append(std::move(*item));
    }
    return items;
}

std::expected<QVector<AiHumanGate>, QString> loadGates(const ConversationStore& store,
                                                       const QString& session_id) {
    const AiHumanGateStore gates(sessionDirectory(store, session_id));
    QString error;
    QVector<AiHumanGate> loaded = gates.loadGates(error);
    if (!error.isEmpty()) {
        // A gate log read in part cannot say which calls wait: refuse rather than guess.
        return std::unexpected(error);
    }
    return loaded;
}

/// The settled outputs as turn history records, each in its call's turn, so a later restore
/// finds the call answered.
QVector<TurnItem> settledTurnItems(const AiResumePlan& plan, const QVector<TurnItem>& items) {
    QHash<QString, QString> turn_of;
    for (const TurnItem& item : items) {
        if (item.kind == TurnItemKind::FunctionCall) {
            turn_of.insert(item.call_id, item.turn_id);
        }
    }
    QVector<TurnItem> out;
    for (const OpenAIFunctionOutput& output : plan.settled) {
        TurnItem item;
        item.kind = TurnItemKind::FunctionOutput;
        item.call_id = output.call_id;
        item.output = output.output;
        item.turn_id = turn_of.value(output.call_id);
        out.append(std::move(item));
    }
    return out;
}

bool samePending(const std::optional<QVector<OpenAIFunctionCall>>& earlier,
                 const QVector<OpenAIFunctionCall>& now) {
    if (!earlier.has_value() || earlier->size() != now.size()) {
        return false;
    }
    for (qsizetype index = 0; index < now.size(); ++index) {
        if (earlier->at(index).call_id != now.at(index).call_id) {
            return false;
        }
    }
    return true;
}

QVector<AiHumanGate> supersededGates(const QStringList& gate_ids) {
    QVector<AiHumanGate> out;
    for (const QString& gate_id : gate_ids) {
        AiHumanGate gate;
        gate.gate_id = gate_id;
        gate.kind = QString(kAiGateKindToolApproval);
        gate.status = humanGateSkippedStatus();
        gate.response_summary = QString(kAiGateSupersededByResume);
        out.append(std::move(gate));
    }
    return out;
}

/// @p opening gets @p restored's session with @p plan applied, and the records that keep it.
void applyPlan(AiChatOpening& opening,
               AiRestoredLog restored,
               const AiResumePlan& plan,
               const QVector<TurnItem>& items) {
    opening.session = std::move(restored.session);
    opening.session.cursor.unsent_outputs.append(plan.settled);
    opening.session.pending_calls = plan.pre_round;
    opening.turn_records = settledTurnItems(plan, items);
    if (!plan.settled.isEmpty()) {
        opening.log_records.append(aiItemLogCursorRecord(opening.session.cursor));
    }
    if (!plan.pre_round.isEmpty() && !samePending(restored.resume_pending, plan.pre_round)) {
        opening.log_records.append(aiItemLogResumePendingRecord(plan.pre_round));
    }
    opening.gate_records = supersededGates(plan.superseded_gates);
}

}  // namespace

std::expected<AiResumePlan, QString> aiPlanResume(const AiRestoredLog& restored,
                                                  const QVector<TurnItem>& turn_items,
                                                  const QVector<AiHumanGate>& gates) {
    auto calls = unansweredCalls(turn_items);
    if (!calls) {
        return std::unexpected(calls.error());
    }
    Placing placing;
    placing.waiting = waitingGates(gates);
    // A call the cursor already answers settled before S.A.K. closed: it is placed nowhere.
    for (const OpenAIFunctionOutput& output : restored.session.cursor.unsent_outputs) {
        placing.placed.insert(output.call_id);
    }
    QSet<QString> unanswered;
    for (const TurnItem& call : *calls) {
        unanswered.insert(call.call_id);
    }
    placeEarlierPlan(placing, restored, unanswered);
    for (const TurnItem& call : *calls) {
        if (!placing.placed.contains(call.call_id)) {
            placeCall(placing, call, restored.settled_outputs);
        }
    }
    if (!disjoint(placing.plan, restored.session.cursor)) {
        return std::unexpected(
            QStringLiteral("The chat's resume plan would answer one call twice, so it is not "
                           "opened."));
    }
    return std::move(placing.plan);
}

std::expected<AiChatOpening, QString> aiPrepareChatOpening(const ConversationStore& store,
                                                           const QString& session_id) {
    auto restored = aiLoadSession(store, session_id);
    if (!restored) {
        return std::unexpected(restored.error());
    }
    AiChatOpening opening;
    for (const AiAgentEvent& event : restored->closing) {
        opening.log_records.append(aiItemLogEventRecord(event));
    }
    // H6's history facts as the chat will be once open, by the one function that decides them
    // (an old chat's: its transcript's user prompts). One that cannot be read opens the chat all
    // the same, and its manifest keeps what it has.
    if (auto facts =
            aiChatHistoryFactsOf(store, session_id, *restored, AiTurnsCounted::OnceOpened)) {
        opening.history_facts = std::move(*facts);
    } else {
        sak::logWarning("AI chat {} history facts were not read as it opened: {}",
                        session_id.toStdString(),
                        facts.error().toStdString());
    }
    if (!restored->session.read_only_reason.isEmpty()) {
        opening.session = std::move(restored->session);
        return opening;  // an old chat: read-only, nothing to plan
    }
    auto items = loadTurnItems(store, session_id);
    if (!items) {
        return std::unexpected(items.error());
    }
    auto gates = loadGates(store, session_id);
    if (!gates) {
        return std::unexpected(gates.error());
    }
    // aiOpenChat logs the closing events, so a turn the restore closed is a finished (canceled)
    // turn of the log once the chat is open: the last of every completed turn, the closed ones
    // included.
    const QStringList& completed = restored->completed_turns;
    opening.last_finished_turn = completed.isEmpty() ? QString() : completed.last();
    auto plan = aiPlanResume(*restored, *items, *gates);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    applyPlan(opening, std::move(*restored), *plan, *items);
    return opening;
}

std::expected<void, QString> aiOpenChat(AiChatOpening opening,
                                        AiAgentSession& session,
                                        AiSessionItemLog& log,
                                        const ConversationStore& session_store) {
    // The item log first: once it holds the cursor and the plan, a later restore answers each
    // call once whatever happens below.
    if (auto restored = session.restore(std::move(opening.session)); !restored) {
        return std::unexpected(restored.error());
    }
    log.attach(session, opening.last_finished_turn);
    QString error;
    if (!log.append(opening.log_records, &error)) {
        return std::unexpected(error);
    }
    QVector<QJsonObject> turn_records;
    for (const TurnItem& item : opening.turn_records) {
        turn_records.append(item.toJson());
    }
    if (!session_store.appendTurnRecords(turn_records, &error)) {
        return std::unexpected(error);
    }
    const AiHumanGateStore gates(
        QDir(session_store.rootDirectory()).filePath(session_store.currentSessionId()));
    for (AiHumanGate& gate : opening.gate_records) {
        if (!gates.appendGate(gate, error)) {
            return std::unexpected(error);
        }
    }
    return {};
}

}  // namespace sak::ai
