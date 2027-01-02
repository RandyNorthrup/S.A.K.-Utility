// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_view.h
/// @brief The one way S.A.K. shows a web page: QtWebEngine behind the rules of
///        docs/WEB_HOST_PLAN.md (sak_web_host.dll, delay-loaded; R5).
///
/// No consumer creates a QWebEngineView or a QWebEngineProfile itself. WebHostRuntime
/// (web_host_runtime.h, the policy DLL) prepares the process once; each WebHostView owns one
/// off-the-record profile and one page, and asks sak_web_host_policy (web_host_policy.h) for every
/// decision: which request passes the interceptor, whether a bundle's entry file may load, how
/// content reaches its images, which navigation happens (none but the first), what the CSP says and
/// which colors the page paints. TRUSTED pages load from qrc: (W-D10) and reach S.A.K. through one
/// minimal object in a script world of their own (W-D14); UNTRUSTED content is one data: document,
/// loaded once (W-D11).

#pragma once

#include "sak/web_host_bridge.h"
#include "sak/web_host_export.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_runtime.h"
#include "sak/web_host_view_api.h"

#include <QString>
#include <QUrl>
#include <QWidget>

#include <expected>
#include <functional>
#include <memory>

namespace sak {

struct WebHostViewPrivate;

/// One page: a TRUSTED bundle of S.A.K.'s own, or UNTRUSTED content. Exported for the page
/// suites, which link sak_web_host.dll normally to reach the live page; a consumer delay-loads
/// the DLL and uses createWebHostView (web_host_view_api.h) instead.
SAK_WEB_HOST_EXPORTED_CLASS_BEGIN
class SAK_WEB_HOST_API WebHostView : public QWidget {
    Q_OBJECT

public:
    using Profile = WebHostProfile;

    /// Nothing of QtWebEngine is created until the first loadBundle or showContent. @p services
    /// are the program's working directories and log (webHostServices(), web_host_loader.h).
    WebHostView(Profile profile, WebHostServices services, QWidget* parent = nullptr);
    ~WebHostView() override;
    WebHostView(const WebHostView&) = delete;
    WebHostView& operator=(const WebHostView&) = delete;
    WebHostView(WebHostView&&) = delete;
    WebHostView& operator=(WebHostView&&) = delete;

    /// TRUSTED only: loads @p bundle. The page reaches @p bridge only through the view's own
    /// minimal proxy, in the bridge's own script world (W-D14). The bridge must outlive the
    /// view's use of it (the view does not own it); if it goes, the page stops reaching S.A.K.
    /// and the view says so. Fails with a reason in UNTRUSTED, for a malformed bundle, for a
    /// second page, or when WebHostRuntime was not prepared (then with its refusal).
    [[nodiscard]] std::expected<void, QString> loadBundle(const WebHostBundle& bundle,
                                                          WebHostBridge* bridge);

    /// UNTRUSTED only: shows @p content with JavaScript off and nothing fetched, replacing what
    /// the view showed (an allowance for the earlier document not yet spent is revoked). Says
    /// how it came out: shown or not (and why), text only, and the images left out.
    [[nodiscard]] ShowContentResult showContent(const WebHostContent& content);

    /// Re-injects the theme's variables (web_host::themeUpdateScript) and repaints the page's
    /// background: the window color behind a TRUSTED page, white behind content (email is
    /// shown on white). Also called on a palette change, so a consumer need not.
    void applyTheme();

    [[nodiscard]] Profile profile() const;

Q_SIGNALS:
    /// A link the user clicked (http, https or mailto). Never followed by the view: the
    /// consumer asks before it opens the system browser.
    void linkActivated(const QUrl& url);
    /// A link the user clicked that no browser may open (any other scheme, or what no page may
    /// reach), with the reason, so the consumer can tell the user why nothing happened.
    void linkRefused(const QUrl& url, const QString& reason);
    /// A load that failed or anything refused (a request, a navigation, a window, a file chooser,
    /// full screen, a bridge message), in plain words. Each is logged once, and the page stays
    /// where it was. A permission request is never granted and is not reported: see
    /// web_host_page.cpp.
    void pageFailed(const QString& reason);
    /// The page's renderer stopped (crashed, was killed or ended): the page is gone, and runs and
    /// loads nothing more. Said after the pageFailed for it, with the same reason (the page's
    /// label, the termination status and the exit code), and for nothing else.
    void pageGone(const QString& reason);
    /// Any load of the page ended (refused navigations included): @p ok is false when it did not
    /// load. contentReady is the one for showContent's document.
    void loadFinished(bool ok);
    /// The document the last showContent made finished loading (@p ok) or failed: exactly once
    /// per showContent that was not replaced first.
    void contentReady(bool ok);

protected:
    void changeEvent(QEvent* event) override;

private:
    [[nodiscard]] std::expected<void, QString> checkPrepared() const;
    [[nodiscard]] std::expected<void, QString> checkCanStart() const;
    [[nodiscard]] std::expected<void, QString> startPage(const WebHostBundle& bundle);
    [[nodiscard]] std::expected<void, QString> createPage(const WebHostBundle& bundle);
    void connectPage();
    void publishBridge();
    void bridgeLost(const QString& reason, bool can_retry);
    void retryBridge();
    void installThemeScript();
    void installPageRulesScript(const QString& rules);
    void installBridgeScript(const QString& channel_script);
    void loadInitial(const QUrl& url);
    void loadEnded(const QUrl& url, bool ok);
    [[nodiscard]] std::function<void(const QString&)> refusalSink();
    /// Logs @p reason (bounded per view) and emits pageFailed.
    void refuse(const QString& reason);
    /// One line in the program's log (WebHostServices::log_warning).
    void warn(const QString& line) const;

    std::unique_ptr<WebHostViewPrivate> m_private;
};
SAK_WEB_HOST_EXPORTED_CLASS_END

}  // namespace sak
