// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_page_suite.h
/// @brief What every page suite (label web-runtime) settles before its first view: software
///        rendering (W-D12), stated and checked, so a pixel or a page never depends on the PC's
///        graphics driver.
///
/// Under the offscreen platform a GPU process fails to share its images with Qt Quick
/// (d3d_image_backing "Already being accessed", Skia's write access, "Failed to make current"),
/// and the pixel checks read nothing. The product's default is software: Qt Quick on Direct3D's
/// WARP rasteriser and Chromium without the GPU. A suite settles that explicitly
/// (applyRenderPreference(false), as main() does with the setting off) and refuses to run
/// unless the process environment says so, so it can never test a GPU run by accident.

#pragma once

#include "sak/web_host_policy.h"
#include "sak/web_host_runtime.h"

#include <QString>

#include <cstdio>
#include <expected>

namespace sak::test {

/// Settles software rendering for this run, after prepareBeforeApplication; why not, if not.
inline std::expected<void, QString> settleSoftwareRendering() {
    const auto applied = WebHostRuntime::applyRenderPreference(false);
    if (!applied) {
        return std::unexpected(QStringLiteral("render preference refused: ") + applied.error());
    }
    const web_host::RenderConfig render = WebHostRuntime::renderConfig();
    const QString backend = qEnvironmentVariable(web_host::kRhiBackendVariable);
    const QString prefer_software = qEnvironmentVariable(web_host::kRhiPreferSoftwareVariable);
    const QString flags = qEnvironmentVariable(web_host::kChromiumFlagsVariable);
    std::fprintf(stdout,
                 "web host render: %s, %s=%s, %s=%s, %s=%s\n",
                 qPrintable(render.name),
                 web_host::kRhiBackendVariable,
                 qPrintable(backend),
                 web_host::kRhiPreferSoftwareVariable,
                 qPrintable(prefer_software),
                 web_host::kChromiumFlagsVariable,
                 qPrintable(flags));
    std::fflush(stdout);
    if (render.mode != web_host::RenderMode::Software) {
        return std::unexpected(
            QStringLiteral("the run renders '%1', not software").arg(render.name));
    }
    for (auto it = render.environment.cbegin(); it != render.environment.cend(); ++it) {
        if (qEnvironmentVariable(qPrintable(it.key())) != it.value()) {
            return std::unexpected(QStringLiteral("%1 is not '%2'").arg(it.key(), it.value()));
        }
    }
    for (const QString& each : render.chromium_switches) {
        if (!flags.split(QLatin1Char(' '), Qt::SkipEmptyParts).contains(each)) {
            return std::unexpected(QStringLiteral("Chromium's flags lack %1").arg(each));
        }
    }
    if (render.environment.isEmpty() || render.chromium_switches.isEmpty()) {
        return std::unexpected(QStringLiteral("the software configuration sets nothing"));
    }
    return {};
}

}  // namespace sak::test
