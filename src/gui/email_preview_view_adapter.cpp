// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_preview_view_adapter.cpp
/// @brief The only file of the Email Inspector that names the web host.
///
/// The web host's glue is sak_web_host.dll, delay-loaded (WEB_HOST_PLAN R5): this file asks the
/// loader whether it can be loaded (webHostAvailability, which loads it and QtWebEngine the
/// first time it is asked) and makes a view through its one exported function
/// (createWebHostView), which hands back a plain interface and reports through sinks. The pane
/// asks only when the first HTML message is shown, so nothing of QtWebEngine loads before then.

#include "sak/email_preview_view_adapter.h"

#include <QCoreApplication>

#ifdef SAK_WEB_HOST
#include "sak/web_host_loader.h"
#include "sak/web_host_runtime.h"
#include "sak/web_host_view_api.h"

#include <QPointer>
#endif

namespace sak {

#ifdef SAK_WEB_HOST

namespace {

/// The web host's UNTRUSTED view behind the pane's interface.
class WebHostPreviewView final : public EmailPreviewView {
public:
    explicit WebHostPreviewView(QWidget* parent)
        : m_view(createWebHostView(WebHostProfile::Untrusted,
                                   webHostServices(),
                                   sinks(QPointer<WebHostPreviewView>(this)),
                                   parent)) {}

    /// The view drops its sinks first, then deletes its widget.
    ~WebHostPreviewView() override = default;
    WebHostPreviewView(const WebHostPreviewView&) = delete;
    WebHostPreviewView& operator=(const WebHostPreviewView&) = delete;
    WebHostPreviewView(WebHostPreviewView&&) = delete;
    WebHostPreviewView& operator=(WebHostPreviewView&&) = delete;

    [[nodiscard]] bool isMade() const { return m_view != nullptr; }

    [[nodiscard]] QWidget* widget() const override { return m_view->widget(); }

    [[nodiscard]] std::expected<EmailPreviewShown, QString> show(
        const WebHostContent& content) override {
        const ShowContentResult shown = m_view->showContent(content);
        if (!shown.ok) {
            return std::unexpected(shown.error);
        }
        return EmailPreviewShown{
            .text_only = shown.text_only,
            .left_out = shown.left_out,
            .reasons = shown.reasons,
        };
    }

private:
    /// Each sink re-emits on this object; a guarded pointer, so nothing reaches it once it is gone.
    static WebHostViewSinks sinks(const QPointer<WebHostPreviewView>& self) {
        return {
            .link_activated =
                [self](const QUrl& url) {
                    if (self) {
                        Q_EMIT self->linkActivated(url);
                    }
                },
            .link_refused =
                [self](const QUrl& url, const QString& reason) {
                    if (self) {
                        Q_EMIT self->linkRefused(url, reason);
                    }
                },
            .page_failed =
                [self](const QString& reason) {
                    if (self) {
                        Q_EMIT self->pageFailed(reason);
                    }
                },
            .page_gone = {},
            .load_finished = {},
            .content_ready =
                [self](bool ok) {
                    if (self) {
                        Q_EMIT self->contentReady(ok);
                    }
                },
        };
    }

    std::unique_ptr<IWebHostView> m_view;
};

EmailPreviewAvailability availability() {
    // Asked first, with no web code: the policy DLL knows whether main() prepared the process.
    if (!WebHostRuntime::isPrepared()) {
        return {
            .available = false,
            .user_reason = QCoreApplication::translate("EmailPreview",
                                                       "The built-in browser could not start."),
            .detail = WebHostRuntime::refusalReason(),
        };
    }
    // Loads sak_web_host.dll and QtWebEngine the first time; a missing or damaged file is a
    // plain answer, never a crash.
    const WebHostAvailability web = webHostAvailability();
    return {.available = web.available, .user_reason = web.user_reason, .detail = web.detail};
}

}  // namespace

EmailPreviewViewSource productEmailPreviewViewSource() {
    return {
        .availability = availability,
        .make = [](QWidget* parent) -> std::unique_ptr<EmailPreviewView> {
            auto view = std::make_unique<WebHostPreviewView>(parent);
            if (!view->isMade()) {
                return nullptr;
            }
            return view;
        },
    };
}

#else

EmailPreviewViewSource productEmailPreviewViewSource() {
    return {
        .availability =
            [] {
                return EmailPreviewAvailability{
                    .available = false,
                    .user_reason = QCoreApplication::translate(
                        "EmailPreview", "This copy of S.A.K. has no built-in browser."),
                    .detail = QStringLiteral("built without SAK_WEB_HOST"),
                };
            },
        .make = [](QWidget* /*parent*/) -> std::unique_ptr<EmailPreviewView> { return nullptr; },
    };
}

#endif

}  // namespace sak
