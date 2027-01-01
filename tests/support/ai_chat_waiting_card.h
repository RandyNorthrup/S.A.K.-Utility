// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_chat_waiting_card.h
/// @brief A chat S.A.K. closed while a command's approval card waited (harness phase H6), written
/// straight into its store: what a reopened chat plans a Resume for. Shared by the compaction and
/// the session host suites.

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_transcript_item.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_human_gate.h"
#include "sak/ai/ai_human_gate_store.h"
#include "sak/ai/ai_turn_history.h"

#include "loopback_model_vendor.h"

#include <QDir>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace sak::test {

/// The second turn S.A.K. closed in: it asked to run a command, and the card for it waited.
inline const QString kClosedTurn = QStringLiteral("t-closed");
inline const QString kWaitingCallId = QStringLiteral("c-waiting");
inline const QString kWaitingArgs =
    QStringLiteral("{\"command\":\"Restart-Service -Name Spooler\"}");

/// Appends to @p store's open chat a turn closed while its command's card waited: the item log's
/// open row and card, the turn history's call, and the waiting gate (as S.A.K. leaves a chat it
/// closed then). False when it could not be written.
inline bool appendATurnClosedWhileACardWaits(const sak::ai::ConversationStore& store) {
    using namespace sak::ai;
    AiTranscriptItem row;
    row.item_id = QStringLiteral("row-waiting");
    row.kind = QString(kAiItemKindToolCall);
    row.status = QString(kAiItemStatusInProgress);
    row.turn_id = kClosedTurn;
    row.tool = QStringLiteral("run_powershell");
    row.args = kWaitingArgs;
    AiApprovalRequestedEvent card;
    card.approval_id = QStringLiteral("a-waiting");
    card.item_id = row.item_id;
    card.tool_name = QStringLiteral("run_powershell");
    card.raw_args = kWaitingArgs;
    card.turn_id = kClosedTurn;
    const QVector<QJsonObject> records{
        aiItemLogEventRecord(AiTurnStartedEvent{.turn_id = kClosedTurn}),
        aiItemLogEventRecord(AiItemStartedEvent{.item = row}),
        aiItemLogEventRecord(card),
    };
    TurnItem call;
    call.kind = TurnItemKind::FunctionCall;
    call.call_id = kWaitingCallId;
    call.name = QStringLiteral("run_powershell");
    call.arguments_json = kWaitingArgs;
    call.vendor_id = kLoopVendor;
    call.model_id = kLoopToolModel;
    call.turn_id = kClosedTurn;
    AiHumanGate gate;
    gate.gate_id = card.approval_id;
    gate.kind = QString(kAiGateKindToolApproval);
    gate.name = QStringLiteral("run_powershell");
    gate.status = humanGateWaitingStatus();
    gate.metadata.insert(QStringLiteral("raw_args"), kWaitingArgs);
    gate.metadata.insert(QStringLiteral("turn_id"), kClosedTurn);
    const AiHumanGateStore gates(QDir(store.rootDirectory()).filePath(store.currentSessionId()));
    QString error;
    return store.appendItemRecords(records, &error) &&
           store.appendTurnRecords(QVector<QJsonObject>{call.toJson()}, &error) &&
           gates.appendGate(gate, error);
}

}  // namespace sak::test
