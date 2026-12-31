// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_preview_pane.h
/// @brief Where the Email Inspector (and its calendar) shows a message: the web host's UNTRUSTED
///        view for HTML, a plain-text pane for everything else.
///
/// Message markup is shown only in the UNTRUSTED view (JavaScript off, nothing fetched, a strict
/// CSP; docs/WEB_HOST_PLAN.md). The view is made on the first HTML message, never before, so
/// opening the Email Inspector costs nothing of the web engine. When the web host is not built in,
/// its files will not load or it will not start, the message is shown as text under a plain
/// notice; no markup is ever rendered anywhere else. A link is never followed: the person is shown
/// the full address and the real site, and only a web or mail link opens, only after a yes.

#pragma once

#include "sak/email_preview_content.h"
#include "sak/email_preview_view_adapter.h"

#include <QString>
#include <QUrl>
#include <QWidget>

#include <expected>
#include <memory>

class EmailInspectorPanelTests;
class EmailPreviewPagesTests;
class EmailToolsViewsTests;
class QFrame;
class QLabel;
class QPushButton;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

namespace sak {

class BusyStrip;
class EmailSafeTextBrowser;

namespace email_preview {
/// Past this, a first preview still starting shows the busy strip.
inline constexpr int kBusyDelayMs = 200;
/// A preview that has not loaded by now is reported, with Retry.
inline constexpr int kReadyTimeoutMs = 10'000;
/// The UI standard's button height (docs/UI_STANDARD.md, kUiFieldHeight once L13 merges).
inline constexpr int kButtonHeight = 32;
}  // namespace email_preview

class EmailPreviewPane : public QWidget {
    Q_OBJECT

public:
    /// @p placeholder is what the empty pane says ("Select an email to preview its contents").
    explicit EmailPreviewPane(const QString& placeholder, QWidget* parent = nullptr);
    ~EmailPreviewPane() override;
    EmailPreviewPane(const EmailPreviewPane&) = delete;
    EmailPreviewPane& operator=(const EmailPreviewPane&) = delete;
    EmailPreviewPane(EmailPreviewPane&&) = delete;
    EmailPreviewPane& operator=(EmailPreviewPane&&) = delete;

    /// Shows @p input, replacing what was shown.
    void showMessage(const email_preview::PreviewInput& input);

    /// Shows a card S.A.K. writes itself (a sticky note) in the text pane. @p html is S.A.K.'s
    /// own template and every value from the mail file in it MUST already be escaped; no message
    /// markup ever comes this way (that goes to showMessage).
    void showHostHtml(const QString& html);

    /// Empty again, with the placeholder.
    void clear();

    /// The text the text pane shows now (empty while the web view is in front).
    [[nodiscard]] QString shownText() const;

Q_SIGNALS:
    /// A line for the panel's log: a refusal or a failed load, in plain words.
    void logOutput(const QString& message);

private:
    friend class ::EmailInspectorPanelTests;
    friend class ::EmailPreviewPagesTests;
    friend class ::EmailToolsViewsTests;

    void buildNoticeRow(QVBoxLayout* layout);
    void buildTextPage(const QString& placeholder);
    void buildErrorPage();
    void showTextPane(const QString& text, const QString& notice, const QString& detail);
    void showNotice(const QString& notice, const QString& detail);
    [[nodiscard]] bool ensureView();
    void onContentReady(bool ok);
    void onBusyDelay();
    void onReadyTimeout();
    void onRetry();
    void onLinkActivated(const QUrl& url);
    void onLinkRefused(const QUrl& url, const QString& reason);
    /// Opens a link the person said Yes to, in the child working directory (W-D9).
    [[nodiscard]] static std::expected<void, QString> openApprovedLink(const QUrl& url);
    void stopWaiting();

    EmailPreviewViewSource m_source;
    EmailPreviewAvailability m_unavailable;
    bool m_logged_unavailable{false};
    email_preview::PreviewInput m_input;
    QLabel* m_notice{nullptr};
    QToolButton* m_details_button{nullptr};
    QLabel* m_details{nullptr};
    QStackedWidget* m_stack{nullptr};
    EmailSafeTextBrowser* m_text{nullptr};
    QFrame* m_frame{nullptr};
    QVBoxLayout* m_frame_layout{nullptr};
    QWidget* m_error_page{nullptr};
    QLabel* m_error_label{nullptr};
    QPushButton* m_retry_button{nullptr};
    BusyStrip* m_busy{nullptr};
    QTimer* m_busy_delay{nullptr};
    QTimer* m_ready_timer{nullptr};
    std::unique_ptr<EmailPreviewView> m_view;
    bool m_awaiting_ready{false};
};

}  // namespace sak
