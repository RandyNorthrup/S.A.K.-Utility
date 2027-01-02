// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_preview_pane.cpp
/// @brief The Email Inspector's preview: the UNTRUSTED web view for HTML, plain text otherwise.

#include "sak/email_preview_pane.h"

#include "sak/busy_feedback.h"
#include "sak/email_safe_text_browser.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/process_runner.h"
#include "sak/style_constants.h"
#include "sak/web_host_policy.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace sak {

namespace {

// The stack's pages.
constexpr int kTextPage = 0;
constexpr int kWebPage = 1;
constexpr int kErrorPage = 2;

QString unavailableNotice(const QString& user_reason) {
    return EmailPreviewPane::tr("This email is shown as text only. %1").arg(user_reason).trimmed();
}

QString failedNotice() {
    return EmailPreviewPane::tr(
        "This email is shown as text only because the preview could not be shown.");
}

}  // namespace

EmailPreviewPane::EmailPreviewPane(const QString& placeholder, QWidget* parent)
    : QWidget(parent)
    , m_source(productEmailPreviewViewSource())
    , m_stack(new QStackedWidget(this))
    ,
    // The web view's place: made empty here, filled on the first HTML message (ensureView), so
    // opening the panel loads nothing of the web engine.
    m_frame(new QFrame(m_stack))
    , m_frame_layout(new QVBoxLayout(m_frame))
    , m_busy(new BusyStrip(this))
    , m_busy_delay(new QTimer(this))
    , m_ready_timer(new QTimer(this)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingTight);
    buildNoticeRow(layout);
    layout->addWidget(m_busy);

    buildTextPage(placeholder);
    m_frame->setObjectName(QStringLiteral("emailPreviewFrame"));
    m_frame->setFrameShape(QFrame::StyledPanel);
    m_frame->setStyleSheet(ui::kEmailPreviewFrameStyle);
    m_frame_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    m_stack->insertWidget(kWebPage, m_frame);
    buildErrorPage();
    m_stack->setCurrentIndex(kTextPage);
    layout->addWidget(m_stack, 1);

    m_busy_delay->setSingleShot(true);
    m_busy_delay->setInterval(email_preview::kBusyDelayMs);
    connect(m_busy_delay, &QTimer::timeout, this, &EmailPreviewPane::onBusyDelay);
    m_ready_timer->setSingleShot(true);
    m_ready_timer->setInterval(email_preview::kReadyTimeoutMs);
    connect(m_ready_timer, &QTimer::timeout, this, &EmailPreviewPane::onReadyTimeout);
}

EmailPreviewPane::~EmailPreviewPane() = default;

void EmailPreviewPane::buildNoticeRow(QVBoxLayout* layout) {
    auto* row = new QHBoxLayout();
    row->setSpacing(ui::kSpacingSmall);
    // Notices and details are shown as written, never read as markup.
    m_notice = new QLabel(this);
    m_notice->setTextFormat(Qt::PlainText);
    m_notice->setWordWrap(true);
    m_notice->setVisible(false);
    row->addWidget(m_notice, 1);
    m_details_button = new QToolButton(this);
    m_details_button->setText(tr("Details"));
    m_details_button->setCheckable(true);
    m_details_button->setAutoRaise(true);
    // The name holds the word on the button (the accessibility audit's rule), and says what it is.
    m_details_button->setAccessibleName(tr("Details on why the preview is text only"));
    m_details_button->setAccessibleDescription(tr("Shows or hides the reason under the notice"));
    m_details_button->setVisible(false);
    row->addWidget(m_details_button, 0, Qt::AlignTop);
    layout->addLayout(row);
    m_details = new QLabel(this);
    m_details->setTextFormat(Qt::PlainText);
    m_details->setWordWrap(true);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setVisible(false);
    layout->addWidget(m_details);
    connect(m_details_button, &QToolButton::toggled, m_details, &QLabel::setVisible);
}

void EmailPreviewPane::buildTextPage(const QString& placeholder) {
    m_text = new EmailSafeTextBrowser(m_stack);
    m_text->setAccessibleName(QStringLiteral("Email Content"));
    m_text->setPlaceholderText(placeholder);
    m_text->setStyleSheet(ui::emailContentBrowserStyle());
    m_stack->insertWidget(kTextPage, m_text);
}

void EmailPreviewPane::buildErrorPage() {
    m_error_page = new QWidget(m_stack);
    auto* layout = new QVBoxLayout(m_error_page);
    m_error_label = new QLabel(tr("The message preview did not start in time."), m_error_page);
    m_error_label->setTextFormat(Qt::PlainText);
    m_error_label->setWordWrap(true);
    layout->addWidget(m_error_label);
    m_retry_button = new QPushButton(tr("Retry"), m_error_page);
    m_retry_button->setFixedHeight(email_preview::kButtonHeight);
    m_retry_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_retry_button->setAccessibleName(tr("Retry the message preview"));
    connect(m_retry_button, &QPushButton::clicked, this, &EmailPreviewPane::onRetry);
    layout->addWidget(m_retry_button, 0, Qt::AlignLeft);
    layout->addStretch(1);
    m_stack->insertWidget(kErrorPage, m_error_page);
}

void EmailPreviewPane::showMessage(const email_preview::PreviewInput& input) {
    stopWaiting();
    m_input = input;
    if (!email_preview::usesWebView(input)) {
        if (!input.header_html.isEmpty()) {
            // A task, journal entry or appointment with no HTML body: S.A.K.'s own card.
            showHostHtml(email_preview::hostCardHtml(input));
            m_input = input;
            return;
        }
        // The HTML switch is authoritative: off (or no HTML body) shows the text body only.
        showTextPane(email_preview::switchedOffText(input), {}, {});
        return;
    }
    if (!ensureView()) {
        // The web host is not there or will not load: the email as text, and no web code runs.
        showTextPane(email_preview::previewText(input),
                     unavailableNotice(m_unavailable.user_reason),
                     m_unavailable.detail);
        return;
    }
    const auto shown = m_view->show(email_preview::buildContent(input));
    if (!shown) {
        Q_EMIT logOutput(tr("Message preview: %1").arg(shown.error()));
        showTextPane(email_preview::previewText(input), failedNotice(), shown.error());
        return;
    }
    for (const QString& reason : shown->reasons) {
        Q_EMIT logOutput(tr("Message preview: %1").arg(reason));
    }
    showNotice(email_preview::leftOutNotice(shown->left_out), {});
    m_stack->setCurrentIndex(kWebPage);
    m_awaiting_ready = true;
    m_busy_delay->start();
    m_ready_timer->start();
}

void EmailPreviewPane::showHostHtml(const QString& html) {
    stopWaiting();
    m_input = {};
    showNotice({}, {});
    // S.A.K.'s own card, its outside values escaped by the caller; the browser loads nothing.
    m_text->setHtml(html);
    m_stack->setCurrentIndex(kTextPage);
}

void EmailPreviewPane::clear() {
    stopWaiting();
    m_input = {};
    showNotice({}, {});
    m_text->clear();
    m_stack->setCurrentIndex(kTextPage);
}

QString EmailPreviewPane::shownText() const {
    return m_stack->currentIndex() == kTextPage ? m_text->toPlainText() : QString();
}

void EmailPreviewPane::showTextPane(const QString& text,
                                    const QString& notice,
                                    const QString& detail) {
    showNotice(notice, detail);
    // Plain text only: no markup from the mail file is read here.
    m_text->setPlainText(text);
    m_stack->setCurrentIndex(kTextPage);
}

void EmailPreviewPane::showNotice(const QString& notice, const QString& detail) {
    m_notice->setText(notice);
    m_notice->setVisible(!notice.isEmpty());
    m_details->setText(detail);
    m_details_button->setChecked(false);
    m_details_button->setVisible(!detail.isEmpty());
    m_details->setVisible(false);
}

bool EmailPreviewPane::ensureView() {
    if (m_view) {
        return true;
    }
    // Asked first, with no web code: when the web host is missing or damaged the web DLL is
    // never called.
    const EmailPreviewAvailability web = m_source.availability();
    if (!web.available) {
        m_unavailable = web;
        if (!m_logged_unavailable) {
            m_logged_unavailable = true;
            Q_EMIT logOutput(
                tr("Message preview is text only: %1 (%2)").arg(web.user_reason, web.detail));
        }
        return false;
    }
    m_view = m_source.make(m_frame);
    if (!m_view) {
        m_unavailable = {
            .available = false,
            .user_reason = failedNotice(),
            .detail = tr("the built-in browser made no view"),
        };
        return false;
    }
    m_frame_layout->addWidget(m_view->widget());
    connect(m_view.get(), &EmailPreviewView::contentReady, this, &EmailPreviewPane::onContentReady);
    connect(
        m_view.get(), &EmailPreviewView::linkActivated, this, &EmailPreviewPane::onLinkActivated);
    connect(m_view.get(), &EmailPreviewView::linkRefused, this, &EmailPreviewPane::onLinkRefused);
    connect(m_view.get(), &EmailPreviewView::pageFailed, this, [this](const QString& reason) {
        Q_EMIT logOutput(tr("Message preview: %1").arg(reason));
    });
    return true;
}

void EmailPreviewPane::onContentReady(bool ok) {
    if (!m_awaiting_ready) {
        return;
    }
    stopWaiting();
    if (!ok) {
        showTextPane(email_preview::previewText(m_input), failedNotice(), {});
    }
}

void EmailPreviewPane::onBusyDelay() {
    if (m_awaiting_ready) {
        m_busy->start(tr("Opening the preview..."));
    }
}

void EmailPreviewPane::onReadyTimeout() {
    if (!m_awaiting_ready) {
        return;
    }
    stopWaiting();
    Q_EMIT logOutput(tr("Message preview: the web view did not load within %1 seconds.")
                         .arg(email_preview::kReadyTimeoutMs / kMillisecondsPerSecond));
    m_stack->setCurrentIndex(kErrorPage);
}

void EmailPreviewPane::onRetry() {
    // A fresh view: whatever held the old one up goes with it.
    m_view.reset();
    showMessage(m_input);
}

void EmailPreviewPane::stopWaiting() {
    m_awaiting_ready = false;
    m_busy_delay->stop();
    m_ready_timer->stop();
    if (m_busy->isBusy()) {
        m_busy->finish();
    }
}

void EmailPreviewPane::onLinkActivated(const QUrl& url) {
    const email_preview::LinkVerdict verdict = email_preview::judgeLink(url);
    if (verdict.action == email_preview::LinkAction::Refuse) {
        onLinkRefused(url, verdict.reason);
        return;
    }
    const auto answer =
        showPlainMessageLogged(this,
                               {
                                   .icon = QMessageBox::Question,
                                   .title = tr("Open Link"),
                                   .text = email_preview::linkQuestion(verdict),
                                   .buttons = QMessageBox::Yes | QMessageBox::No,
                                   .default_button = QMessageBox::No,
                                   .log_text = tr("Asked whether to open a link from an email: %1")
                                                   .arg(web_host::quotedUrl(verdict.url)),
                               });
    if (answer != QMessageBox::Yes) {
        return;
    }
    if (auto opened = openApprovedLink(verdict.url); !opened) {
        // The address is the email's text: logged without it.
        showOpenFailureLogged(this, opened.error(), tr("A link from an email did not open."));
    }
}

std::expected<void, QString> EmailPreviewPane::openApprovedLink(const QUrl& url) {
    // The program the shell starts gets the child working directory, never ours (W-D9): a web
    // link through the browser helper, a mail link through the mail helper. judgeLink asked only
    // about these three schemes; anything else is refused here too.
    const QString scheme = url.scheme();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        return sak::openWebUrlInShell(url);
    }
    if (scheme == QLatin1String("mailto")) {
        return sak::openMailtoInShell(url);
    }
    sak::logWarning("A link from an email with the scheme '{}' was not opened.",
                    scheme.toStdString());
    return std::unexpected(tr("Only a web or mail link from an email is opened."));
}

void EmailPreviewPane::onLinkRefused(const QUrl& url, const QString& reason) {
    const email_preview::LinkVerdict verdict = email_preview::judgeLink(url);
    const QString why = verdict.action == email_preview::LinkAction::Refuse ? verdict.reason
                                                                            : reason;
    showPlainMessageLogged(this,
                           {
                               .icon = QMessageBox::Information,
                               .title = tr("Link Not Opened"),
                               .text = why,
                               .buttons = QMessageBox::Ok,
                               .default_button = QMessageBox::Ok,
                               .log_text = tr("A link from an email was not opened: %1 (%2)")
                                               .arg(web_host::quotedUrl(url), why),
                           });
}

}  // namespace sak
