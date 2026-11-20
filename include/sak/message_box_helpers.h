// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file message_box_helpers.h
/// @brief Logged wrappers for user-visible dialogs.

#pragma once

#include "sak/logger.h"

#include <QMessageBox>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <utility>

namespace sak {

inline void logDialogWarning(const QString& title, const QString& message, const QString& context) {
    const QString resolved_context = context.isEmpty() ? title : context;
    logWarning("{}: {}", resolved_context.toStdString(), message.toStdString());
}

inline void logDialogCritical(const QString& title,
                              const QString& message,
                              const QString& context) {
    const QString resolved_context = context.isEmpty() ? title : context;
    logCritical("{}: {}", resolved_context.toStdString(), message.toStdString());
}

inline void logDialogInfo(const QString& title, const QString& message, const QString& context) {
    const QString resolved_context = context.isEmpty() ? title : context;
    logInfo("{}: {}", resolved_context.toStdString(), message.toStdString());
}

template <typename... Args>
inline QMessageBox::StandardButton showWarningLogged(QWidget* parent,
                                                     const QString& title,
                                                     const QString& message,
                                                     Args&&... args) {
    logDialogWarning(title, message, {});
    return QMessageBox::warning(parent, title, message, std::forward<Args>(args)...);
}

inline QMessageBox::StandardButton showWarningLogged(QWidget* parent,
                                                     const QString& title,
                                                     const QString& message,
                                                     const QString& log_context) {
    logDialogWarning(title, message, log_context);
    return QMessageBox::warning(parent, title, message);
}

inline QMessageBox::StandardButton showWarningLogged(QWidget* parent,
                                                     const QString& title,
                                                     const QString& message,
                                                     QString&& log_context) {
    logDialogWarning(title, message, log_context);
    return QMessageBox::warning(parent, title, message);
}

template <typename... Args>
inline QMessageBox::StandardButton showCriticalLogged(QWidget* parent,
                                                      const QString& title,
                                                      const QString& message,
                                                      Args&&... args) {
    logDialogCritical(title, message, {});
    return QMessageBox::critical(parent, title, message, std::forward<Args>(args)...);
}

inline QMessageBox::StandardButton showCriticalLogged(QWidget* parent,
                                                      const QString& title,
                                                      const QString& message,
                                                      const QString& log_context) {
    logDialogCritical(title, message, log_context);
    return QMessageBox::critical(parent, title, message);
}

inline QMessageBox::StandardButton showCriticalLogged(QWidget* parent,
                                                      const QString& title,
                                                      const QString& message,
                                                      QString&& log_context) {
    logDialogCritical(title, message, log_context);
    return QMessageBox::critical(parent, title, message);
}

template <typename... Args>
inline QMessageBox::StandardButton showInformationLogged(QWidget* parent,
                                                         const QString& title,
                                                         const QString& message,
                                                         Args&&... args) {
    logDialogInfo(title, message, {});
    return QMessageBox::information(parent, title, message, std::forward<Args>(args)...);
}

inline QMessageBox::StandardButton showInformationLogged(QWidget* parent,
                                                         const QString& title,
                                                         const QString& message,
                                                         const QString& log_context) {
    logDialogInfo(title, message, log_context);
    return QMessageBox::information(parent, title, message);
}

inline QMessageBox::StandardButton showInformationLogged(QWidget* parent,
                                                         const QString& title,
                                                         const QString& message,
                                                         QString&& log_context) {
    logDialogInfo(title, message, log_context);
    return QMessageBox::information(parent, title, message);
}

template <typename... Args>
inline QMessageBox::StandardButton showQuestionLogged(QWidget* parent,
                                                      const QString& title,
                                                      const QString& message,
                                                      Args&&... args) {
    logDialogInfo(title, message, {});
    return QMessageBox::question(parent, title, message, std::forward<Args>(args)...);
}

inline QMessageBox::StandardButton showQuestionLogged(QWidget* parent,
                                                      const QString& title,
                                                      const QString& message,
                                                      const QString& log_context) {
    logDialogInfo(title, message, log_context);
    return QMessageBox::question(parent, title, message);
}

inline QMessageBox::StandardButton showQuestionLogged(QWidget* parent,
                                                      const QString& title,
                                                      const QString& message,
                                                      QString&& log_context) {
    logDialogInfo(title, message, log_context);
    return QMessageBox::question(parent, title, message);
}

/// A message box whose text carries outside content (a mail subject, a link from an email).
struct PlainMessage {
    QMessageBox::Icon icon{QMessageBox::Information};
    QString title;
    QString text;
    QMessageBox::StandardButtons buttons{QMessageBox::Ok};
    QMessageBox::StandardButton default_button{QMessageBox::NoButton};
    QString log_text;  ///< logged in place of text when given (a link is logged redacted)
};

/// A logged message box whose text is shown exactly as written (Qt::PlainText): the static
/// QMessageBox functions read text that looks like markup as rich text (Qt::AutoText).
inline QMessageBox::StandardButton showPlainMessageLogged(QWidget* parent,
                                                          const PlainMessage& message) {
    const QString logged = message.log_text.isEmpty() ? message.text : message.log_text;
    if (message.icon == QMessageBox::Warning) {
        logDialogWarning(message.title, logged, {});
    } else if (message.icon == QMessageBox::Critical) {
        logDialogCritical(message.title, logged, {});
    } else {
        logDialogInfo(message.title, logged, {});
    }
    QMessageBox box(message.icon, message.title, message.text, message.buttons, parent);
    box.setTextFormat(Qt::PlainText);
    if (message.default_button != QMessageBox::NoButton) {
        box.setDefaultButton(message.default_button);
    }
    return static_cast<QMessageBox::StandardButton>(box.exec());
}

/// Says why a file, folder, address or Explorer window did not open (openLocalPathInShell,
/// openWebUrlInShell, openMailtoInShell, openInExplorer): a logged warning whose text (naming
/// what was to open) can be selected and copied. It opens after the current event, so a press
/// that asked for the open returns first (scripts/check_dialog_buttons_deferred.py). @p log_text
/// is logged in place of @p reason when given (an address is logged without its query).
inline void showOpenFailureLogged(QWidget* parent,
                                  const QString& reason,
                                  const QString& log_text = {}) {
    const QString title = QObject::tr("Could Not Open");
    logDialogWarning(title, log_text.isEmpty() ? reason : log_text, {});
    QTimer::singleShot(0, [owner = QPointer<QWidget>(parent), title, reason] {
        QMessageBox box(QMessageBox::Warning, title, reason, QMessageBox::Ok, owner.data());
        box.setTextFormat(Qt::PlainText);
        box.setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        box.exec();
    });
}

}  // namespace sak
