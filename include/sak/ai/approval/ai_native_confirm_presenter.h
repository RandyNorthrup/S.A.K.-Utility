// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"

#include <QList>
#include <QString>

#include <cstdint>

/// @file ai_native_confirm_presenter.h
/// @brief The seam through which @ref AiApprovalService asks a high-stakes question with a
/// host-owned native dialog (D-C27). Script in the chat page can read and send bridge messages,
/// so the web chat never answers these: starting Unattended, the restore-point question, every
/// catastrophic step's confirmation in Assisted, and anything that leads to a UAC prompt.
///
/// present() shows the question and returns at once; it never blocks and never runs a nested
/// event loop (a dialog opened with open(), not exec()). The answer comes back later through
/// AiApprovalService::decide() with AiApprovalChannel::Native. withdraw() closes a question the
/// service settled another way (Stop, a new chat).
///
/// The real Qt implementation lands with the chat view (UI1). L4c's UnattendedSession keeps its
/// own native start dialog: when L4 merges, that dialog becomes this presenter's handling of
/// AiNativeConfirmKind::UnattendedStart (and its restore-point prompt of RestorePoint), opened
/// non-modally and answering through decide(), so the question and its words stay L4c's.

namespace sak::ai {

/// What a native confirmation is for.
enum class AiNativeConfirmKind : std::uint8_t {
    ToolCall,         ///< A tool call's high-stakes approval (catastrophic or UAC-bound).
    UnattendedStart,  ///< The one up-front Unattended danger confirmation (D-C6).
    RestorePoint,     ///< The one up-front restore-point question (D-C6).
};

/// One question for the native dialog.
struct AiNativeConfirmRequest {
    QString approval_id;
    AiNativeConfirmKind kind{AiNativeConfirmKind::ToolCall};
    /// The tool, for a tool call; empty otherwise.
    QString tool_name;
    AiApprovalSubject subject;
    /// What the dialog explains (the engine's note, or the session question's words).
    QString text;
    QList<AiApprovalChoice> choices;
    bool catastrophic{false};
    bool needs_elevation{false};
};

class IAiNativeConfirmPresenter {
public:
    IAiNativeConfirmPresenter() = default;
    virtual ~IAiNativeConfirmPresenter() = default;
    IAiNativeConfirmPresenter(const IAiNativeConfirmPresenter&) = delete;
    IAiNativeConfirmPresenter& operator=(const IAiNativeConfirmPresenter&) = delete;
    IAiNativeConfirmPresenter(IAiNativeConfirmPresenter&&) = delete;
    IAiNativeConfirmPresenter& operator=(IAiNativeConfirmPresenter&&) = delete;

    /// Shows @p request natively and returns at once.
    virtual void present(const AiNativeConfirmRequest& request) = 0;
    /// Closes the question with @p approval_id: the service settled it without its answer.
    virtual void withdraw(const QString& approval_id) = 0;
};

}  // namespace sak::ai
