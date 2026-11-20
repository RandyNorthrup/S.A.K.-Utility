// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_chat_report_bar.h
/// @brief What the host offers after the page's /report (H6 Report export, owner ruling
/// 2026-11-27): Open report, Open folder and Save a copy..., as footer actions in the chat view's
/// one footer row (its PanelChrome), with what happened said as the view's status secondary.
///
/// The report is already written in the chat's reports folder (AiChatSessionBundle::writeReport).
/// Save a copy... is the only way a copy goes anywhere else: the native save dialog, opened by the
/// user's own press on this native button (queued, so the press returns first), and the copy goes
/// exactly where the user picked (aiSaveReportCopy). Nothing the page sends opens the dialog or
/// names its path: the bar takes the report's path only from AiChatController::reportWritten,
/// which carries the path the bundle wrote.
///
/// The actions belong to the chat whose report they show: when another chat is opened or a new
/// one started (setChat), they are hidden and their status is cleared.
///
/// Open report and Open folder go through sak::openLocalPathInShell: from an elevated S.A.K. the
/// desktop shell opens them at the user's own level, never with S.A.K.'s administrator token.

#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <expected>
#include <functional>

class QPushButton;
class QWidget;

namespace sak {
enum class StatusTone : std::uint8_t;  // panel_chrome.h
}  // namespace sak

namespace sak::ai {

class AiChatReportBar : public QObject {
    Q_OBJECT

public:
    /// Asks the user where a copy goes, starting at @p suggested; empty when they canceled.
    using PickPath = std::function<QString(QWidget* parent, const QString& suggested)>;
    /// Opens a report or its folder; the reason when it could not.
    using OpenPath = std::function<std::expected<void, QString>(const QString& path)>;

    /// The view's status secondary this bar sets (PanelChrome::setSecondary).
    static constexpr const char* kStatusKey = "aiChatReport";

    /// Adds the three actions to @p view's footer row (PanelChrome::of(view), FooterRole::Action),
    /// hidden until a report is shown. A child of @p view. @p pick and @p open default to
    /// QFileDialog::getSaveFileName and sak::openLocalPathInShell; a test gives its own.
    explicit AiChatReportBar(QWidget* view, PickPath pick = {}, OpenPath open = {});

    /// The chat open in the view now. A report shown for another chat is hidden.
    void setChat(const QString& chat_id);
    /// Shows the actions for the report at @p report_path, of the chat set last
    /// (AiChatController::reportWritten).
    void showReport(const QString& report_path);
    /// Hides the actions and clears their status.
    void clearReport();

    [[nodiscard]] QString reportPath() const { return m_report_path; }
    [[nodiscard]] bool isShown() const { return !m_report_path.isEmpty(); }
    [[nodiscard]] QPushButton* openReportButton() const { return m_open_report; }
    [[nodiscard]] QPushButton* openFolderButton() const { return m_open_folder; }
    [[nodiscard]] QPushButton* saveCopyButton() const { return m_save_copy; }

private:
    void saveCopy();
    void open(const QString& path);
    void setActionsVisible(bool visible);
    void say(const QString& text, const QString& tool_tip, StatusTone tone);

    QPointer<QWidget> m_view;
    PickPath m_pick;
    OpenPath m_open;
    QString m_chat_id;
    QString m_report_chat_id;
    QString m_report_path;
    QPushButton* m_open_report{nullptr};
    QPushButton* m_open_folder{nullptr};
    QPushButton* m_save_copy{nullptr};
};

}  // namespace sak::ai
