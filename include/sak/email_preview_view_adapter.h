// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_preview_view_adapter.h
/// @brief The Email Inspector's one door to the web host's UNTRUSTED view.
///
/// Every call the preview makes into the web host (whether it was prepared, and its UNTRUSTED
/// view) is in email_preview_view_adapter.cpp and nowhere else, so a change to the web host's
/// interface (R5: a delay-loaded DLL, a factory, a loader check) touches one file here. The
/// availability check comes first and needs no web code: when it says no (the web host not built
/// in, or its files missing or damaged), the preview never calls into the web DLL and shows the
/// email as text.

#pragma once

#include "sak/web_host_policy.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <expected>
#include <functional>
#include <memory>

class QWidget;

namespace sak {

/// How one show came out (the web host's showContent result).
struct EmailPreviewShown {
    bool text_only{false};  ///< past a cap: the email is shown as text, under the host's notice
    int left_out{0};        ///< images the host could not show
    QStringList reasons;    ///< why, for the log
};

/// Whether the preview may use the web host at all.
struct EmailPreviewAvailability {
    bool available{false};
    QString user_reason;  ///< one plain sentence for the person when not available
    QString detail;       ///< module and Windows error: the log and the Details line only
};

/// One UNTRUSTED view, as the preview pane uses it.
class EmailPreviewView : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~EmailPreviewView() override = default;
    EmailPreviewView(const EmailPreviewView&) = delete;
    EmailPreviewView& operator=(const EmailPreviewView&) = delete;
    EmailPreviewView(EmailPreviewView&&) = delete;
    EmailPreviewView& operator=(EmailPreviewView&&) = delete;

    /// The widget to place in the pane; nothing of the web engine runs until show().
    [[nodiscard]] virtual QWidget* widget() const = 0;

    /// Shows @p content, replacing whatever the view showed; fails with a reason when the view
    /// cannot start or refuses the content.
    [[nodiscard]] virtual std::expected<EmailPreviewShown, QString> show(
        const WebHostContent& content) = 0;

Q_SIGNALS:
    /// The load show() started has ended; @p ok is false when it did not load.
    void contentReady(bool ok);
    /// The person clicked a web or mail link; it was not followed.
    void linkActivated(const QUrl& url);
    /// The person clicked a link of any other kind; it was not followed.
    void linkRefused(const QUrl& url, const QString& reason);
    /// Anything the view refused or a load that failed, in plain words, for the log.
    void pageFailed(const QString& reason);
};

/// Where the pane gets its view from. The product's is productEmailPreviewViewSource(); a test
/// gives its own (an unavailable web host, a view that must never be made).
struct EmailPreviewViewSource {
    std::function<EmailPreviewAvailability()> availability;
    std::function<std::unique_ptr<EmailPreviewView>(QWidget* parent)> make;
};

/// The web host as this program has it: unavailable with a plain reason when it is not built in
/// (SAK_WEB_HOST off) or its files will not load; otherwise UNTRUSTED views from the web host.
[[nodiscard]] EmailPreviewViewSource productEmailPreviewViewSource();

}  // namespace sak
