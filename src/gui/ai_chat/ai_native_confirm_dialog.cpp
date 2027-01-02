// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_native_confirm_dialog.h"

#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/logger.h"
#include "sak/style_constants.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QList>
#include <QPalette>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

#include <optional>
#include <utility>

namespace sak::ai {

namespace {

QLabel* plainLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

/// One row of what the step touches: a plain label (no colon) and the value.
struct SubjectRow {
    QString label;
    QString value;
};

/// What the step touches: the tool, the command, the path, the host, the target.
QList<SubjectRow> subjectRows(const AiNativeConfirmRequest& request) {
    QList<SubjectRow> rows;
    const auto add = [&rows](const char* label, const std::optional<QString>& value) {
        if (value && !value->isEmpty()) {
            rows.append(
                {.label = QCoreApplication::translate("AiNativeConfirm", label), .value = *value});
        }
    };
    add("Tool",
        request.tool_name.isEmpty() ? std::nullopt : std::optional<QString>(request.tool_name));
    add("Command", request.subject.command);
    add("Path", request.subject.path);
    add("Host", request.subject.host);
    add("Target", request.subject.target);
    return rows;
}

QStringList warningLines(const AiNativeConfirmRequest& request) {
    QStringList lines;
    if (request.catastrophic) {
        lines.append(QCoreApplication::translate(
            "AiNativeConfirm", "This step can destroy data or leave Windows unable to start."));
    }
    if (request.needs_elevation) {
        lines.append(QCoreApplication::translate(
            "AiNativeConfirm", "Windows will ask for administrator permission to run it."));
    }
    return lines;
}

QString abortChoiceOf(const AiNativeConfirmRequest& request) {
    for (const AiApprovalChoice& choice : request.choices) {
        if (choice.decision == kAiApprovalDecisionAbort) {
            return choice.choice_id;
        }
    }
    return {};
}

}  // namespace

QString aiNativeConfirmTitle(AiNativeConfirmKind kind) {
    switch (kind) {
    case AiNativeConfirmKind::UnattendedStart:
        return QCoreApplication::translate("AiNativeConfirm", "Start Unattended mode");
    case AiNativeConfirmKind::RestorePoint:
        return QCoreApplication::translate("AiNativeConfirm", "Create a restore point first");
    case AiNativeConfirmKind::ToolCall:
        break;
    }
    return QCoreApplication::translate("AiNativeConfirm", "Confirm a high-risk step");
}

AiNativeConfirmDialogPresenter::AiNativeConfirmDialogPresenter(QWidget* window,
                                                               Answer answer,
                                                               QObject* parent)
    : QObject(parent), m_window(window), m_answer(std::move(answer)) {}

AiNativeConfirmDialogPresenter::~AiNativeConfirmDialogPresenter() {
    // The dialogs belong to the window; none answers once the presenter is gone.
    for (const QPointer<QDialog>& dialog : std::exchange(m_dialogs, {})) {
        if (!dialog.isNull()) {
            dialog->disconnect(this);
            dialog->deleteLater();
        }
    }
}

void AiNativeConfirmDialogPresenter::present(const AiNativeConfirmRequest& request) {
    if (QDialog* open = dialogFor(request.approval_id)) {
        open->raise();
        return;
    }
    auto* dialog = new QDialog(m_window.data());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(aiNativeConfirmTitle(request.kind));
    dialog->setAccessibleName(dialog->windowTitle());
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(
        ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge);
    layout->setSpacing(ui::kSpacingMedium);
    layout->addWidget(plainLabel(request.text, dialog));
    auto* subject = new QFormLayout();
    for (const SubjectRow& row : subjectRows(request)) {
        QLabel* value = plainLabel(row.value, dialog);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        subject->addRow(row.label, value);
    }
    layout->addLayout(subject);
    for (const QString& line : warningLines(request)) {
        layout->addWidget(plainLabel(line, dialog));
    }
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    const QString approval_id = request.approval_id;
    for (const AiApprovalChoice& choice : request.choices) {
        auto* button = new QPushButton(choice.label, dialog);
        // No default button: Enter must not answer a question this serious.
        button->setAutoDefault(false);
        button->setDefault(false);
        button->setObjectName(choice.choice_id);
        // The way out never looks like the choice that runs the step.
        button->setStyleSheet(choice.decision == kAiApprovalDecisionAbort
                                  ? ui::kSecondaryButtonStyle
                                  : ui::kPrimaryButtonStyle);
        const QString choice_id = choice.choice_id;
        connect(button, &QPushButton::clicked, this, [this, approval_id, choice_id] {
            answerAndClose(approval_id, choice_id);
        });
        buttons->addWidget(button);
    }
    layout->addLayout(buttons);
    const QString abort_choice = abortChoiceOf(request);
    connect(dialog, &QDialog::rejected, this, [this, approval_id, abort_choice] {
        closedWithoutChoice(approval_id, abort_choice);
    });
    m_dialogs.insert(approval_id, dialog);
    dialog->open();
    if (!m_window.isNull() && !m_window->isActiveWindow()) {
        QApplication::alert(m_window.data());
    }
}

void AiNativeConfirmDialogPresenter::withdraw(const QString& approval_id) {
    const QPointer<QDialog> dialog = m_dialogs.take(approval_id);
    if (!dialog.isNull()) {
        // Out of the map first: the close answers nothing.
        dialog->reject();
    }
}

QDialog* AiNativeConfirmDialogPresenter::dialogFor(const QString& approval_id) const {
    return m_dialogs.value(approval_id).data();
}

void AiNativeConfirmDialogPresenter::answerAndClose(const QString& approval_id,
                                                    const QString& choice_id) {
    const QPointer<QDialog> dialog = m_dialogs.take(approval_id);
    if (dialog.isNull()) {
        return;
    }
    if (m_answer) {
        m_answer(approval_id, choice_id);
    }
    dialog->accept();
}

void AiNativeConfirmDialogPresenter::closedWithoutChoice(const QString& approval_id,
                                                         const QString& abort_choice_id) {
    if (!m_dialogs.contains(approval_id)) {
        return;
    }
    m_dialogs.remove(approval_id);
    if (abort_choice_id.isEmpty()) {
        logWarning("AI chat: a native question was closed and offered no abort choice ({})",
                   approval_id.toStdString());
        return;
    }
    if (m_answer) {
        m_answer(approval_id, abort_choice_id);
    }
}

}  // namespace sak::ai
