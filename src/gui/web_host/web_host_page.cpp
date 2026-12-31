// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_page.cpp
/// @brief The page: it stays where the view put it, and everything it asks for is refused.

#include "sak/web_host_internal.h"

#include <QAction>
#include <QWebEngineClientCertificateSelection>
#include <QWebEngineFileSystemAccessRequest>
#include <QWebEngineFullScreenRequest>
#include <QWebEngineNewWindowRequest>
#include <QWebEngineRegisterProtocolHandlerRequest>

namespace sak::web_host {

namespace {

NavigationKind navigationKind(QWebEnginePage::NavigationType type) {
    switch (type) {
    case QWebEnginePage::NavigationTypeLinkClicked:
        return NavigationKind::LinkClicked;
    case QWebEnginePage::NavigationTypeTyped:
        return NavigationKind::Typed;
    case QWebEnginePage::NavigationTypeFormSubmitted:
        return NavigationKind::FormSubmitted;
    case QWebEnginePage::NavigationTypeBackForward:
        return NavigationKind::BackForward;
    case QWebEnginePage::NavigationTypeReload:
        return NavigationKind::Reload;
    case QWebEnginePage::NavigationTypeRedirect:
        return NavigationKind::Redirect;
    case QWebEnginePage::NavigationTypeOther:
        break;
    }
    return NavigationKind::Other;
}

}  // namespace

WebHostPage::WebHostPage(QWebEngineProfile* profile, Sinks sinks, QObject* parent)
    : QWebEnginePage(profile, parent), m_sinks(std::move(sinks)) {
    connectRefusals();
    disableInspection();
}

void WebHostPage::expectInitialLoad(const QUrl& url) {
    m_expected_initial = url;
}

void WebHostPage::initialLoadEnded() {
    m_expected_initial.clear();
}

QUrl WebHostPage::expectedInitialLoad() const {
    return m_expected_initial;
}

bool WebHostPage::acceptNavigationRequest(const QUrl& url,
                                          NavigationType type,
                                          bool is_main_frame) {
    const NavigationVerdict verdict = decideNavigation({
        .url = url,
        .kind = navigationKind(type),
        .main_frame = is_main_frame,
        .expected_initial = m_expected_initial,
    });
    if (verdict.allowed) {
        return true;
    }
    if (!verdict.link_activated.isEmpty()) {
        // A link the user clicked is the consumer's to offer; it is not a refusal.
        m_sinks.link_activated(verdict.link_activated);
        return false;
    }
    if (!verdict.link_refused.isEmpty()) {
        // A click the consumer reports to the user, with the reason (R7).
        m_sinks.link_refused(verdict.link_refused, verdict.reason);
        return false;
    }
    m_sinks.refuse(verdict.reason);
    return false;
}

QWebEnginePage* WebHostPage::createWindow(WebWindowType /*type*/) {
    // No window, ever. Qt then emits newWindowRequested, whose handler (connectRefusals) knows
    // the URL and reports the refusal once.
    return nullptr;
}

QStringList WebHostPage::chooseFiles(FileSelectionMode /*mode*/,
                                     const QStringList& /*old_files*/,
                                     const QStringList& /*accepted_mime_types*/) {
    m_sinks.refuse(QStringLiteral("The page asked to pick a file; S.A.K.'s pages read no files."));
    return {};
}

void WebHostPage::connectRefusals() {
    // No handler for permissionRequested: a permission nothing answers is never granted. Handling
    // it needs QWebEnginePermission in this program, and Qt WebEngine 6.12.0 declares
    // QExplicitlySharedDataPointer<QWebEnginePermissionPrivate>'s destructor without exporting it,
    // so that link fails (LNK2001 on testpc2, 2026-11-20). W0 restores the explicit deny on a
    // runtime that links it.
    connect(this,
            &QWebEnginePage::newWindowRequested,
            this,
            [this](QWebEngineNewWindowRequest& request) {
                // Never accepted, so nothing opens; the reason names what no page may reach.
                const auto target = checkFrameTarget(request.requestedUrl(), true, false);
                m_sinks.refuse(target ? QStringLiteral("The page tried to open %1 in a window; "
                                                       "S.A.K.'s pages open none.")
                                            .arg(quotedUrl(request.requestedUrl()))
                                      : target.error());
            });
    connect(this,
            &QWebEnginePage::fullScreenRequested,
            this,
            [this](QWebEngineFullScreenRequest request) {
                request.reject();
                m_sinks.refuse(QStringLiteral("The page asked for full screen; it was refused."));
            });
    connect(this,
            &QWebEnginePage::fileSystemAccessRequested,
            this,
            [this](QWebEngineFileSystemAccessRequest request) {
                request.reject();
                m_sinks.refuse(
                    QStringLiteral("The page asked for the file system; it was refused."));
            });
    connect(this,
            &QWebEnginePage::registerProtocolHandlerRequested,
            this,
            [this](QWebEngineRegisterProtocolHandlerRequest request) {
                request.reject();
                m_sinks.refuse(
                    QStringLiteral("The page asked to handle a protocol; it was refused."));
            });
    connect(this,
            &QWebEnginePage::selectClientCertificate,
            this,
            [this](QWebEngineClientCertificateSelection selection) {
                selection.selectNone();
                m_sinks.refuse(QStringLiteral("The page asked for a client certificate; none."));
            });
    connect(this,
            &QWebEnginePage::authenticationRequired,
            this,
            [this](const QUrl& url, QAuthenticator* /*authenticator*/) {
                // An authenticator left empty cancels the request.
                m_sinks.refuse(
                    QStringLiteral("%1 asked for a password; none is given.").arg(quotedUrl(url)));
            });
}

void WebHostPage::disableInspection() {
    // No inspector, no source view, no saving and no other window, whatever menu or shortcut
    // reaches them (the view also shows no context menu): DevTools stay off (W-D5, W-D13).
    for (const WebAction each : {
             InspectElement,
             ViewSource,
             SavePage,
             DownloadLinkToDisk,
             DownloadImageToDisk,
             DownloadMediaToDisk,
             OpenLinkInNewWindow,
             OpenLinkInNewTab,
             OpenLinkInNewBackgroundTab,
             OpenLinkInThisWindow,
         }) {
        if (QAction* item = action(each); item != nullptr) {
            item->setEnabled(false);
            item->setVisible(false);
        }
    }
}

}  // namespace sak::web_host
