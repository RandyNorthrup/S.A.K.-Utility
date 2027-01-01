// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/approval/ai_native_confirm_presenter.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

class QDialog;
class QWidget;

/// @file ai_native_confirm_dialog.h
/// @brief The host's native dialog for the questions the chat page may never answer (D-C27):
/// a catastrophic step, a step that leads to a UAC prompt, starting Unattended, and the
/// restore-point question. AiApprovalService shows them here (IAiNativeConfirmPresenter).
///
/// present() opens one window-modal dialog per question with open(), never exec(), and returns at
/// once. Each choice the service offered is one button; no button is the default, so a stray
/// Enter answers nothing. A press answers through the answer callback (the owner passes it to
/// AiApprovalService::decide with AiApprovalChannel::Native) and closes the dialog; closing it
/// any other way (Esc, the title bar) answers with the abort choice when one was offered.
/// withdraw() closes a question the service settled without it, answering nothing. A window in
/// the background is alerted (QApplication::alert). The chat page may show a look-alike card;
/// only this answer counts.

namespace sak::ai {

class AiNativeConfirmDialogPresenter final
    : public QObject
    , public IAiNativeConfirmPresenter {
    Q_OBJECT

public:
    /// The answer for one question: its approval id and the choice pressed.
    using Answer = std::function<void(const QString& approval_id, const QString& choice_id)>;

    /// @p window is the dialogs' parent (not owned).
    AiNativeConfirmDialogPresenter(QWidget* window, Answer answer, QObject* parent = nullptr);
    ~AiNativeConfirmDialogPresenter() override;
    AiNativeConfirmDialogPresenter(const AiNativeConfirmDialogPresenter&) = delete;
    AiNativeConfirmDialogPresenter& operator=(const AiNativeConfirmDialogPresenter&) = delete;
    AiNativeConfirmDialogPresenter(AiNativeConfirmDialogPresenter&&) = delete;
    AiNativeConfirmDialogPresenter& operator=(AiNativeConfirmDialogPresenter&&) = delete;

    void present(const AiNativeConfirmRequest& request) override;
    void withdraw(const QString& approval_id) override;

    /// The open dialog of @p approval_id; null when none is open.
    [[nodiscard]] QDialog* dialogFor(const QString& approval_id) const;

private:
    void answerAndClose(const QString& approval_id, const QString& choice_id);
    void closedWithoutChoice(const QString& approval_id, const QString& abort_choice_id);

    QPointer<QWidget> m_window;
    Answer m_answer;
    QHash<QString, QPointer<QDialog>> m_dialogs;
};

/// The dialog's title for a question of @p kind.
[[nodiscard]] QString aiNativeConfirmTitle(AiNativeConfirmKind kind);

}  // namespace sak::ai
