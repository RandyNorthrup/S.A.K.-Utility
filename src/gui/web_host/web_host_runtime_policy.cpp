// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_runtime_policy.cpp
/// @brief The Chromium switches a run sets (by elevation, W-D12), the environment a run refuses,
///        and the render configuration (software unless the user chose the GPU, W-D12; Qt's
///        shader disk caches off and Qt's cache-path variables cleared in both, W-D3).

#include "sak/web_host_policy.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>

namespace sak::web_host {

namespace {

/// Switches an inherited QTWEBENGINE_CHROMIUM_FLAGS may carry: a technician on a PC whose GPU
/// driver draws the page wrongly turns the GPU off. Every other switch is refused, because the
/// ones that matter here (--no-sandbox, --single-process, --remote-debugging-port,
/// --user-data-dir, --disable-web-security) undo a rule of plan section 2 or 3.
constexpr auto kInheritableSwitches = std::to_array<const char*>({
    "--disable-gpu",
    "--disable-gpu-compositing",
});

bool isInheritable(const QString& chromium_switch) {
    return std::ranges::any_of(kInheritableSwitches, [&chromium_switch](const char* allowed) {
        return chromium_switch == QLatin1String(allowed);
    });
}

/// What every render configuration sets (W-D3): Qt's shader disk caches off. Without it, Qt
/// Quick's automatic pipeline cache makes %LOCALAPPDATA%\<app>\cache\qtpipelinecache-<abi> when
/// the first view starts (a hosted CI runner, 2026-11-29); nothing is cached on disk instead.
QHash<QString, QString> qtDiskCachesOff() {
    return {{QString::fromLatin1(kShaderDiskCacheOffVariable), QStringLiteral("1")}};
}

}  // namespace

QStringList clearedQtVariables() {
    return {
        QStringLiteral("QSG_RHI_PIPELINE_CACHE_SAVE"),
        QStringLiteral("QSG_RHI_PIPELINE_CACHE_LOAD"),
        QStringLiteral("QML_DISK_CACHE_PATH"),
    };
}

QString clearedVariableLine(const QString& name) {
    return QStringLiteral(
               "Web host: cleared the inherited %1; Qt would keep or read a cache file outside "
               "S.A.K.'s folder.")
        .arg(name);
}

QStringList requiredChromiumSwitches() {
    return {
        // The GPU's shader cache is a disk cache below the profile's path; nothing of S.A.K.'s
        // is written outside its folder (W-D3).
        QStringLiteral("--disable-gpu-shader-disk-cache"),
        // No crash report leaves the PC, and none is written where the app does not live.
        QStringLiteral("--disable-breakpad"),
    };
}

QStringList chromiumSwitchesFor(bool is_elevated, ElevatedGpu elevated_gpu) {
    QStringList switches = requiredChromiumSwitches();
    if (is_elevated && elevated_gpu == ElevatedGpu::Disabled) {
        // An elevated run's GPU process holds the administrator's token and talks to the driver;
        // with no GPU there is no such process (W-D12, (b) until slot 2 proves (a)).
        switches.append(QStringLiteral("--disable-gpu"));
        switches.append(QStringLiteral("--disable-3d-apis"));
    }
    return switches;
}

std::expected<QString, QString> chromiumFlagsFor(const QHash<QString, QString>& environment,
                                                 bool is_elevated,
                                                 const RenderConfig& render) {
    if (environment.contains(QLatin1String(kDisableSandboxVariable))) {
        return std::unexpected(QStringLiteral(
            "QTWEBENGINE_DISABLE_SANDBOX is set; S.A.K. shows no web page without Chromium's "
            "sandbox."));
    }
    if (environment.contains(QLatin1String(kRemoteDebuggingVariable))) {
        // The view refuses to start and says why; the rest of S.A.K. runs (W-D13).
        return std::unexpected(QStringLiteral(
            "The web view will not start while the QTWEBENGINE_REMOTE_DEBUGGING environment "
            "variable is set; remove it and restart S.A.K."));
    }
    static const QRegularExpression kWhitespace(QStringLiteral("\\s+"));
    QStringList switches = environment.value(QLatin1String(kChromiumFlagsVariable))
                               .split(kWhitespace, Qt::SkipEmptyParts);
    for (const QString& inherited : switches) {
        if (!isInheritable(inherited)) {
            return std::unexpected(
                QStringLiteral("QTWEBENGINE_CHROMIUM_FLAGS carries '%1'; S.A.K. accepts only "
                               "--disable-gpu and --disable-gpu-compositing there.")
                    .arg(inherited.left(kReasonUrlChars)));
        }
    }
    for (const QString& required : chromiumSwitchesFor(is_elevated) + render.chromium_switches) {
        if (!switches.contains(required)) {
            switches.append(required);
        }
    }
    return switches.join(QLatin1Char(' '));
}

RenderConfig renderConfigFor(bool is_elevated, bool user_prefers_gpu) {
    if (user_prefers_gpu && !is_elevated) {
        // Qt's default: Direct3D 11 on the GPU, and Chromium's GPU path. The graphics driver
        // writes its shader cache in the user's folder (P0: the Intel driver's ShaderCache on
        // every launch); the setting's note says so.
        return {
            .name = QStringLiteral("gpu"),
            .mode = RenderMode::Gpu,
            .environment = qtDiskCachesOff(),
            .chromium_switches = {},
            .cleared = clearedQtVariables(),
        };
    }
    // The owner's default for every view, and every elevated run (W-D12): Qt Quick composes on
    // Direct3D's WARP software rasteriser and Chromium draws without the GPU (P0's cheaper WARP
    // row: no graphics driver loaded, nothing written outside the app folder).
    QHash<QString, QString> environment = qtDiskCachesOff();
    environment.insert(QString::fromLatin1(kRhiBackendVariable), QStringLiteral("d3d11"));
    environment.insert(QString::fromLatin1(kRhiPreferSoftwareVariable), QStringLiteral("1"));
    return {
        .name = QStringLiteral("software"),
        .mode = RenderMode::Software,
        .environment = environment,
        .chromium_switches =
            {
                QStringLiteral("--disable-gpu"),
                QStringLiteral("--disable-3d-apis"),
            },
        .cleared = clearedQtVariables(),
    };
}

QString webHostUnavailableReason(const QStringList& missing_system_modules,
                                 const QString& generic_reason) {
    const bool media_foundation =
        std::ranges::any_of(kMediaFoundationModules, [&](const char* module) {
            return missing_system_modules.contains(QLatin1String(module), Qt::CaseInsensitive);
        });
    return media_foundation ? QString::fromLatin1(kMediaFeaturePackReason) : generic_reason;
}

}  // namespace sak::web_host
