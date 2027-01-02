// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_internal.h
/// @brief The QtWebEngine pieces behind WebHostView. Each decides nothing: it asks
///        web_host_policy.h and acts on the answer.

#pragma once

#include "sak/web_host_policy.h"
#include "sak/web_host_view_api.h"

#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineUrlRequestInterceptor>

#include <functional>
#include <memory>

class QWebEngineProfile;

namespace sak::web_host {

/// The bridge's own script world (W-D14): QtWebChannel's transport and the bridge script live
/// here, never in the page's world, so the page's scripts cannot reach the channel.
inline constexpr quint32 kSakBridgeWorld = QWebEngineScript::UserWorld + 1;

/// Hands a refusal, in plain words, to the view that owns the piece.
using RefusalSink = std::function<void(const QString& reason)>;

/// W-D7, scoped: runs @p create, which makes a page's QtWebEngine profile and view, with the
/// working directory the run folder's webwd (@p services' engine_folder), and sets it back to
/// @p services' child_working_directory before returning, whatever @p create did (one RAII
/// scope, the GUI thread only; runInEngineWorkingDirectory). Chromium stops in a CHECK during its
/// set-up (breakpoint, exit 0x80000003) when the working directory is the system folder. The DLL
/// search hardening is not touched.
[[nodiscard]] std::expected<void, QString> createEngineObjects(
    const WebHostServices& services, const std::function<std::expected<void, QString>()>& create);

/// Applies profileSettings(@p profile, the runtime's render mode) to a new off-the-record
/// profile owned by @p parent. Returns null, with the reason through @p refuse, when the profile
/// Qt made is not what the policy asks for (it is then deleted).
[[nodiscard]] QWebEngineProfile* createProfile(WebHostProfile profile,
                                               QObject* parent,
                                               const RefusalSink& refuse);

/// What one view's interceptor lets through: TRUSTED, its bundle's own qrc: prefix
/// (checkTrustedFrameRequest); UNTRUSTED, the host's one document, once, and nothing else
/// (checkUntrustedFrameRequest).
struct RequestScope {
    WebHostProfile profile{WebHostProfile::Untrusted};
    WebHostBundle bundle;
    std::shared_ptr<HostDocumentAllowance> allowance;  ///< UNTRUSTED: the one-shot host document
};

/// Every request a view's page makes, decided by the policy for its RequestScope.
class RequestInterceptor final : public QWebEngineUrlRequestInterceptor {
public:
    RequestInterceptor(RequestScope scope, RefusalSink refuse, QObject* parent);
    void interceptRequest(QWebEngineUrlRequestInfo& info) override;

private:
    RequestScope m_scope;
    RefusalSink m_refuse;
};

/// The page: no navigation but the view's first load (decideNavigation), no window, no file
/// chooser, no full screen, no inspector, and no permission granted.
class WebHostPage final : public QWebEnginePage {
public:
    struct Sinks {
        RefusalSink refuse;
        std::function<void(const QUrl&)> link_activated;
        std::function<void(const QUrl&, const QString&)> link_refused;
    };
    WebHostPage(QWebEngineProfile* profile, Sinks sinks, QObject* parent);

    /// The URL the view is loading; cleared when that load ends, after which every navigation
    /// is refused.
    void expectInitialLoad(const QUrl& url);
    void initialLoadEnded();
    [[nodiscard]] QUrl expectedInitialLoad() const;

protected:
    bool acceptNavigationRequest(const QUrl& url, NavigationType type, bool is_main_frame) override;
    QWebEnginePage* createWindow(WebWindowType type) override;
    QStringList chooseFiles(FileSelectionMode mode,
                            const QStringList& old_files,
                            const QStringList& accepted_mime_types) override;

private:
    void connectRefusals();
    void disableInspection();

    Sinks m_sinks;
    QUrl m_expected_initial;
};

}  // namespace sak::web_host
