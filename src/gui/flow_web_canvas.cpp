// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file flow_web_canvas.cpp
/// @brief The Workflows canvas's one adapter to the web host (see flow_web_canvas.h).
///
/// SAK_WEB_HOST_ENABLED is the build's SAK_WEB_HOST option (CMakeLists.txt). Only defaultHost()
/// depends on it: with the web host it names the loader and the delay-loaded factory, which
/// every module that links sak_gui takes through sak_link_web_host; without it, it names nothing
/// of either and sak_gui links no QtWebEngine. It is a build feature, not a platform branch. The
/// order of the questions and what the panel is told are the same in both builds.

#include "sak/flow_web_canvas.h"

#include "sak/flows_bridge.h"
#include "sak/logger.h"

#if SAK_WEB_HOST_ENABLED
#include "sak/web_host_runtime.h"
#endif

#include <QUrl>
#include <QWidget>

#include <utility>

namespace sak {

namespace {

/// Where the canvas's view reports. The page has no links of its own, and none is ever followed:
/// a click on one is written in the program's log. A failed load and anything the view refuses
/// the view has already logged once (WebHostServices::log_warning), so they are not repeated here,
/// and the canvas stays. Only a page that is gone (its renderer stopped) goes to @p on_gone.
WebHostViewSinks canvasSinks(std::function<void(const QString&)> on_gone) {
    WebHostViewSinks sinks;
    sinks.link_activated = [](const QUrl& url) {
        logWarning("Workflows canvas: a link was not followed: {}",
                   url.toDisplayString().toStdString());
    };
    sinks.link_refused = [](const QUrl& url, const QString& reason) {
        logWarning("Workflows canvas: {} ({})",
                   reason.toStdString(),
                   url.toDisplayString().toStdString());
    };
    sinks.page_gone = std::move(on_gone);
    return sinks;
}

QString notShownReason() {
    return QStringLiteral(
        "The workflow canvas could not be shown, so the workflow is shown as an outline.");
}

}  // namespace

FlowWebCanvas::FlowWebCanvas(std::unique_ptr<IWebHostView> view) : m_view(std::move(view)) {}

FlowWebCanvas::~FlowWebCanvas() = default;

WebHostBundle FlowWebCanvas::bundle() {
    WebHostBundle bundle;
    bundle.qrc_prefix = QStringLiteral("/web/flows/");
    bundle.entry = QStringLiteral("index.html");
    return bundle;
}

#if SAK_WEB_HOST_ENABLED

namespace {

/// Whether the process was prepared for the web host before QApplication, and if not, why.
std::expected<void, QString> runtimePrepared() {
    if (WebHostRuntime::isPrepared()) {
        return {};
    }
    const QString refusal = WebHostRuntime::refusalReason();
    if (!refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    return std::unexpected(
        QStringLiteral("The web host was not prepared before the application started."));
}

}  // namespace

FlowWebCanvasHost FlowWebCanvas::defaultHost() {
    FlowWebCanvasHost host;
    host.prepared = &runtimePrepared;
    host.availability = [] {
        return webHostAvailability();
    };
    host.create_view = [](WebHostViewSinks sinks, QWidget* parent) {
        return createWebHostView(
            WebHostProfile::Trusted, webHostServices(), std::move(sinks), parent);
    };
    return host;
}

#else

FlowWebCanvasHost FlowWebCanvas::defaultHost() {
    // Nothing to tell the technician: this build has no canvas, and the outline is its view.
    FlowWebCanvasHost host;
    host.prepared = [] {
        return std::expected<void, QString>{};
    };
    host.availability = [] {
        WebHostAvailability none;
        none.detail =
            QStringLiteral("S.A.K. was built without the web host (SAK_WEB_HOST is OFF).");
        return none;
    };
    return host;
}

#endif

FlowCanvasAvailability FlowWebCanvas::availability(const FlowWebCanvasHost& host) {
    FlowCanvasAvailability answer;
    if (!host.prepared || !host.availability) {
        answer.user_reason = notShownReason();
        answer.detail = QStringLiteral("The workflow canvas was given no web host.");
        return answer;
    }
    if (const std::expected<void, QString> prepared = host.prepared(); !prepared) {
        answer.user_reason = QStringLiteral(
            "The workflow canvas is not available in this run, so the workflow is shown as an "
            "outline.");
        answer.detail = prepared.error();
        return answer;
    }
    // The first call that touches sak_web_host.dll: it loads, with Qt WebEngine, or says why not.
    const WebHostAvailability web = host.availability();
    if (!web.available) {
        answer.user_reason = web.user_reason;
        answer.detail = web.detail;
        return answer;
    }
    answer.available = true;
    return answer;
}

std::expected<std::unique_ptr<FlowWebCanvas>, FlowCanvasAvailability> FlowWebCanvas::create(
    const FlowWebCanvasHost& host,
    FlowsBridge* bridge,
    QWidget* parent,
    std::function<void(const QString&)> on_gone) {
    FlowCanvasAvailability answer = availability(host);
    if (!answer.available) {
        return std::unexpected(answer);
    }
    answer.available = false;
    answer.user_reason = notShownReason();
    std::unique_ptr<IWebHostView> view =
        host.create_view ? host.create_view(canvasSinks(std::move(on_gone)), parent) : nullptr;
    if (!view || view->widget() == nullptr) {
        answer.detail = QStringLiteral("The web host made no view for the workflow canvas.");
        return std::unexpected(answer);
    }
    if (const std::expected<void, QString> loaded = view->loadBundle(bundle(), bridge); !loaded) {
        // The view goes with this scope: its sinks first, then its widget.
        answer.detail = loaded.error();
        return std::unexpected(answer);
    }
    return std::make_unique<FlowWebCanvas>(std::move(view));
}

QWidget* FlowWebCanvas::widget() const {
    return m_view->widget();
}

}  // namespace sak
