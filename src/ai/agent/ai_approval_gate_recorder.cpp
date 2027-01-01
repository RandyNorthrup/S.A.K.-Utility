// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_approval_gate_recorder.h"

#include "sak/ai/ai_secret_redaction.h"
#include "sak/logger.h"

#include <utility>

namespace sak::ai {

namespace {

QString settledStatus(const AiApprovalOutcome& outcome) {
    if (outcome.cancelled) {
        return humanGateCancelledStatus();
    }
    return outcome.approved ? humanGateApprovedStatus() : humanGateRejectedStatus();
}

}  // namespace

AiApprovalGateRecorder::AiApprovalGateRecorder(AiApprovalService& approvals,
                                               QString session_dir,
                                               QObject* parent)
    : QObject(parent), m_approvals(&approvals), m_store(std::move(session_dir)) {
    connect(m_approvals,
            &AiApprovalService::approvalRequested,
            this,
            &AiApprovalGateRecorder::onRequested);
    connect(
        m_approvals, &AiApprovalService::approvalSettled, this, &AiApprovalGateRecorder::onSettled);
}

void AiApprovalGateRecorder::detach() {
    if (m_approvals != nullptr) {
        disconnect(m_approvals, nullptr, this, nullptr);
        m_approvals = nullptr;
    }
}

void AiApprovalGateRecorder::onRequested(const AiApprovalRequestedEvent& event) {
    // The service shows a card for tool calls only; its session questions are never recorded.
    AiHumanGate gate;
    gate.gate_id = event.approval_id;
    gate.kind = QString(kAiGateKindToolApproval);
    gate.name = event.tool_name;
    gate.status = humanGateWaitingStatus();
    gate.metadata.insert(QStringLiteral("item_id"), event.item_id);
    gate.metadata.insert(QStringLiteral("turn_id"), event.turn_id.value_or(QString()));
    // Matched against the model's call when the chat is reopened; redacted as the item log is,
    // so a secret in the arguments is never kept here either.
    gate.metadata.insert(QStringLiteral("raw_args"), redactSecrets(event.raw_args));
    write(std::move(gate));
}

void AiApprovalGateRecorder::onSettled(const AiApprovalOutcome& outcome) {
    if (outcome.kind != AiNativeConfirmKind::ToolCall) {
        return;
    }
    AiHumanGate gate;
    gate.gate_id = outcome.approval_id;
    gate.kind = QString(kAiGateKindToolApproval);
    gate.status = settledStatus(outcome);
    gate.decision = outcome.choice_id;
    write(std::move(gate));
}

void AiApprovalGateRecorder::write(AiHumanGate gate) {
    QString error;
    if (!m_store.appendGate(gate, error)) {
        ++m_failed_writes;
        sak::logError("AI chat could not keep an approval card's record: {}", error.toStdString());
    }
}

}  // namespace sak::ai
