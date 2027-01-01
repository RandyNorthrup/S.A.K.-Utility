// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_human_gate_store.h"
#include "sak/ai/approval/ai_approval_service.h"

#include <QObject>
#include <QString>

/// @file ai_approval_gate_recorder.h
/// @brief Keeps a chat's open tool-call approvals in its folder (human_gates.jsonl, through
/// AiHumanGateStore), so a chat reopened after S.A.K. closed knows which calls were waiting for
/// an answer (harness phase H6, D12). A gate record holds the call as its card showed it (the
/// tool, its arguments, its row and turn), never the verdict or the choices: a resumed call can
/// only be judged again (ai_session_resume.h).
///
/// Each card the approval service opens writes a waiting record; each one it settles writes the
/// settled record (status "approved", "rejected" or "cancelled"). The host calls detach() before
/// teardown, so closing S.A.K. never reads as the user's cancel. The session's own questions
/// (starting Unattended, the restore point) are not kept: a reopened chat always asks them again.

namespace sak::ai {

/// The gate kind of a tool-call approval.
inline constexpr QLatin1StringView kAiGateKindToolApproval{"tool_approval"};
/// Why a gate a reopened chat judges again no longer waits (its record's response summary).
inline constexpr QLatin1StringView kAiGateSupersededByResume{
    "judged again when the chat resumes, with a new card"};

class AiApprovalGateRecorder : public QObject {
    Q_OBJECT

public:
    /// Records @p approvals' cards into the gate log of @p session_dir (the chat's folder).
    AiApprovalGateRecorder(AiApprovalService& approvals,
                           QString session_dir,
                           QObject* parent = nullptr);

    /// Stops recording.
    void detach();
    /// Writes that failed (each is logged); zero when every card was kept.
    [[nodiscard]] int failedWrites() const noexcept { return m_failed_writes; }

private:
    void onRequested(const AiApprovalRequestedEvent& event);
    void onSettled(const AiApprovalOutcome& outcome);
    void write(AiHumanGate gate);

    AiApprovalService* m_approvals{nullptr};
    AiHumanGateStore m_store;
    int m_failed_writes{0};
};

}  // namespace sak::ai
