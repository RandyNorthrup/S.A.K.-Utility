// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file flow_web_canvas.h
/// @brief The one place the Workflows tab makes its web canvas: whether the web host can show a
/// page in this run, and the view that shows qrc:/web/flows/ with the canvas's bridge.
///
/// Nothing else in the Workflows code names the web host's view, runtime or loader. The canvas
/// takes the web host as R5 says a consumer does (docs/WEB_HOST_PLAN.md section 1): the policy
/// DLL, linked normally, says whether main() prepared the process; webHostAvailability() is the
/// first call that touches the delay-loaded sak_web_host.dll; only when it says available is a
/// view made, through createWebHostView, never as a WebHostView, with the program's
/// WebHostServices. When the canvas cannot be shown, the panel keeps its native outline and says
/// why in plain words, and nothing of the web DLL is called.

#pragma once

#include "sak/web_host_loader.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_view_api.h"

#include <QString>

#include <expected>
#include <functional>
#include <memory>

class QWidget;

namespace sak {

class FlowsBridge;

/// Whether the canvas can be shown in this run.
struct FlowCanvasAvailability {
    bool available{false};
    /// Why not, in plain words for the technician; empty when there is nothing to tell them (a
    /// build without the web host simply has no canvas).
    QString user_reason;
    /// Why not, for the log and the Details expander.
    QString detail;
};

/// What the canvas asks of the web host, one call each, in this order. defaultHost() is the
/// program's; the panel's tests give their own, so the panel's handling of each answer is proved
/// without a loadable QtWebEngine.
struct FlowWebCanvasHost {
    /// Did main() prepare the process before the application (WebHostRuntime, policy DLL), or
    /// why not. Asked first: a run that cannot start a view never loads the web DLL.
    std::function<std::expected<void, QString>()> prepared;
    /// webHostAvailability(): loads sak_web_host.dll and what it imports, or says why not.
    std::function<WebHostAvailability()> availability;
    /// createWebHostView(TRUSTED, webHostServices(), sinks, parent). Called only after
    /// availability said available.
    std::function<std::unique_ptr<IWebHostView>(WebHostViewSinks, QWidget*)> create_view;
};

/// The canvas on screen: the web host's view, owned. Destroyed, it drops its sinks and deletes
/// the view's widget (IWebHostView's rule), so it must go before the bridge the page reaches.
class FlowWebCanvas {
public:
    explicit FlowWebCanvas(std::unique_ptr<IWebHostView> view);
    ~FlowWebCanvas();
    FlowWebCanvas(const FlowWebCanvas&) = delete;
    FlowWebCanvas& operator=(const FlowWebCanvas&) = delete;
    FlowWebCanvas(FlowWebCanvas&&) = delete;
    FlowWebCanvas& operator=(FlowWebCanvas&&) = delete;

    /// The canvas page's bundle: qrc:/web/flows/index.html.
    [[nodiscard]] static WebHostBundle bundle();

    /// The program's host: the policy DLL's runtime, the loader's webHostAvailability() and
    /// webHostServices(), and the delay-loaded createWebHostView. In a build without the web
    /// host (SAK_WEB_HOST OFF), one that says so and makes nothing.
    [[nodiscard]] static FlowWebCanvasHost defaultHost();

    /// Asked before any view is made: the process was prepared, then webHostAvailability().
    [[nodiscard]] static FlowCanvasAvailability availability(const FlowWebCanvasHost& host);

    /// availability() first; when the canvas can be shown, a TRUSTED view made by
    /// @p host.create_view, a child of @p parent, showing bundle() and reaching S.A.K. only
    /// through @p bridge. When it cannot, or the page refuses to load, the reason comes back and
    /// nothing is left behind.
    ///
    /// @p on_gone is told when the page is gone for good (its renderer stopped), with the reason,
    /// on the GUI thread and never after the canvas is destroyed. It is called from inside the
    /// view's own signal, so it must not destroy the canvas there: it queues that. The page loads
    /// nothing after it; a canvas wanted again is a new one. A refusal is not a gone page.
    [[nodiscard]] static std::expected<std::unique_ptr<FlowWebCanvas>, FlowCanvasAvailability>
    create(const FlowWebCanvasHost& host,
           FlowsBridge* bridge,
           QWidget* parent,
           std::function<void(const QString&)> on_gone);

    /// The view's widget, to put in a layout.
    [[nodiscard]] QWidget* widget() const;

private:
    std::unique_ptr<IWebHostView> m_view;
};

}  // namespace sak
