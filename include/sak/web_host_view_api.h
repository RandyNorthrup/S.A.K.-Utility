// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_view_api.h
/// @brief What a consumer sees of the web host (R5): a plain interface and one factory exported
///        by the delay-loaded sak_web_host.dll. No QtWebEngine type and no QObject subclass of the
///        DLL appears here, so a consumer imports no data symbol from it (MSVC refuses to
///        delay-load a DLL whose data is imported: LNK1194) and loads none of it until the first
///        view is made. Ask webHostAvailability() (web_host_loader.h) first, and pass
///        webHostServices() from the same header.

#pragma once

#include "sak/web_host_bridge.h"
#include "sak/web_host_export.h"
#include "sak/web_host_policy.h"

#include <QString>
#include <QUrl>

#include <expected>
#include <functional>
#include <memory>

class QWidget;

namespace sak {

/// What the glue needs of the program and cannot take from a first-party library: a static copy
/// in the DLL would be a second, empty state (no working directory captured, no log file). The
/// delay-loading module fills it (webHostServices(), web_host_loader.h); a view refuses to start
/// while a field is missing.
struct WebHostServices {
    /// app_paths::childWorkingDirectory(): the working directory set back after QtWebEngine's
    /// objects are made (W-D7).
    QString child_working_directory;
    /// app_paths::establishEmptyDataFolder("webwd", web_host::engineFolderReaderAces()): the
    /// empty data\webwd this run made, or why not.
    std::function<std::expected<QString, QString>()> engine_folder;
    /// sak::logWarning: one line in the program's log.
    std::function<void(const QString&)> log_warning;
};

/// Where a view reports. Each is called on the GUI thread, and never after the view is gone: the
/// view drops every sink first when it is destroyed.
struct WebHostViewSinks {
    std::function<void(const QUrl&)> link_activated;
    std::function<void(const QUrl&, const QString&)> link_refused;
    std::function<void(const QString&)> page_failed;
    /// The page is gone: its renderer stopped (crashed, killed or ended), with the reason
    /// page_failed gets for it too. Said for that alone; the page runs and loads nothing after
    /// it, so a consumer that wants a page again makes a new view.
    std::function<void(const QString&)> page_gone;
    std::function<void(bool)> load_finished;
    std::function<void(bool)> content_ready;
};

/// One page (docs/WEB_HOST_PLAN.md section 1): WebHostView's rules behind a plain interface.
class IWebHostView {
public:
    IWebHostView() = default;
    /// Drops every sink, then deletes the widget.
    virtual ~IWebHostView() = default;
    IWebHostView(const IWebHostView&) = delete;
    IWebHostView& operator=(const IWebHostView&) = delete;
    IWebHostView(IWebHostView&&) = delete;
    IWebHostView& operator=(IWebHostView&&) = delete;

    [[nodiscard]] virtual std::expected<void, QString> loadBundle(const WebHostBundle& bundle,
                                                                  WebHostBridge* bridge) = 0;
    [[nodiscard]] virtual ShowContentResult showContent(const WebHostContent& content) = 0;
    virtual void applyTheme() = 0;
    /// The widget to put in a layout: a child of the parent given to createWebHostView, deleted
    /// with this view.
    [[nodiscard]] virtual QWidget* widget() const = 0;
    [[nodiscard]] virtual WebHostProfile profile() const = 0;
};

/// Makes a view of @p profile, its widget a child of @p parent, reporting to @p sinks, with the
/// program's @p services.
[[nodiscard]] SAK_WEB_HOST_API std::unique_ptr<IWebHostView> createWebHostView(
    WebHostProfile profile, WebHostServices services, WebHostViewSinks sinks, QWidget* parent);

}  // namespace sak
