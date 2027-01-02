// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_report_bar.h"

#include "sak/ai/agent/ai_chat_report.h"
#include "sak/logger.h"
#include "sak/panel_chrome.h"
#include "sak/process_runner.h"
#include "sak/style_constants.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QPushButton>
#include <QStandardPaths>
#include <QWidget>

#include <utility>

namespace sak::ai {

namespace {

QString defaultPick(QWidget* parent, const QString& suggested) {
    const QString suffix = QFileInfo(suggested).suffix();
    const QString filter = AiChatReportBar::tr("Report (*.%1)").arg(suffix);
    return QFileDialog::getSaveFileName(
        parent, AiChatReportBar::tr("Save a copy of the report"), suggested, filter);
}

/// At the user's level: from an elevated S.A.K. the desktop shell opens it, or it is refused with
/// why (sak::openLocalPathInShell, owner ruling 2026-11-27).
std::expected<void, QString> defaultOpen(const QString& path) {
    return sak::openLocalPathInShell(path);
}

}  // namespace

AiChatReportBar::AiChatReportBar(QWidget* view, PickPath pick, OpenPath open)
    : QObject(view)
    , m_view(view)
    , m_pick(pick ? std::move(pick) : PickPath(defaultPick))
    , m_open(open ? std::move(open) : OpenPath(defaultOpen)) {
    m_open_report = new QPushButton(tr("Open report"), view);
    m_open_folder = new QPushButton(tr("Open folder"), view);
    m_save_copy = new QPushButton(tr("Save a copy..."), view);
    m_save_copy->setToolTip(tr("Choose where a copy of this report goes"));
    PanelChrome* chrome = PanelChrome::of(view);
    for (QPushButton* button : {m_open_report, m_open_folder, m_save_copy}) {
        button->setStyleSheet(ui::kSecondaryButtonStyle);
        chrome->addFooterWidget(button, FooterRole::Action);
    }
    // this->open: the constructor's parameter `open` hides the member function here.
    connect(m_open_report, &QPushButton::clicked, this, [this] { this->open(m_report_path); });
    connect(m_open_folder, &QPushButton::clicked, this, [this] {
        this->open(QFileInfo(m_report_path).absolutePath());
    });
    // Queued: the press returns before the save dialog opens (scripts/check_dialog_buttons_
    // deferred.py), so a screen reader's press is not held by the dialog.
    connect(
        m_save_copy, &QPushButton::clicked, this, &AiChatReportBar::saveCopy, Qt::QueuedConnection);
    setActionsVisible(false);
}

void AiChatReportBar::setChat(const QString& chat_id) {
    m_chat_id = chat_id;
    if (isShown() && m_report_chat_id != chat_id) {
        clearReport();
    }
}

void AiChatReportBar::showReport(const QString& report_path) {
    m_report_path = report_path;
    m_report_chat_id = m_chat_id;
    setActionsVisible(true);
    say(tr("Report saved: %1").arg(QFileInfo(report_path).fileName()),
        QDir::toNativeSeparators(report_path),
        StatusTone::Normal);
}

void AiChatReportBar::clearReport() {
    m_report_path.clear();
    m_report_chat_id.clear();
    setActionsVisible(false);
    if (m_view) {
        PanelChrome::of(m_view)->setSecondary(QString::fromLatin1(kStatusKey), QString());
    }
}

void AiChatReportBar::saveCopy() {
    if (m_report_path.isEmpty()) {
        return;
    }
    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString suggested = QDir(documents).filePath(QFileInfo(m_report_path).fileName());
    const QString destination = m_pick(m_view, suggested);
    if (destination.isEmpty()) {
        return;  // the user canceled: no copy
    }
    const QString shown = QDir::toNativeSeparators(destination);
    const std::expected<void, QString> copied = aiSaveReportCopy(m_report_path, destination);
    if (!copied) {
        logWarning("AI chat: the report copy was not saved: {}", copied.error().toStdString());
        say(tr("The copy was not saved"),
            tr("%1\n%2").arg(copied.error(), shown),
            StatusTone::Error);
        return;
    }
    say(tr("Copy saved: %1").arg(QFileInfo(destination).fileName()), shown, StatusTone::Success);
}

void AiChatReportBar::open(const QString& path) {
    if (m_report_path.isEmpty()) {
        return;
    }
    const std::expected<void, QString> opened = m_open(path);
    if (!opened) {
        logWarning("AI chat: the report could not be opened: {}", opened.error().toStdString());
        say(tr("The report could not be opened"),
            tr("%1\n%2").arg(opened.error(), QDir::toNativeSeparators(path)),
            StatusTone::Error);
    }
}

// cppcheck-suppress functionConst ; it shows or hides the bar's own buttons, held by pointer
void AiChatReportBar::setActionsVisible(bool visible) {
    for (QPushButton* button : {m_open_report, m_open_folder, m_save_copy}) {
        button->setVisible(visible);
    }
}

void AiChatReportBar::say(const QString& text, const QString& tool_tip, StatusTone tone) {
    if (!m_view) {
        return;
    }
    PanelChrome::of(m_view)->setSecondary(QString::fromLatin1(kStatusKey), text, tool_tip, tone);
}

}  // namespace sak::ai
