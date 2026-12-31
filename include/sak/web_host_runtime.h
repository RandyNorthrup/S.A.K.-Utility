// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_runtime.h
/// @brief The web host's process-wide set-up (sak_web_host_policy.dll): what main() calls before
///        the QApplication exists, and the state every view reads.
///
/// It lives in the policy DLL, which the program links normally and which loads no QtWebEngine,
/// so main() prepares the process without loading the delay-loaded glue (R5), and the program and
/// sak_web_host.dll read one copy of the state. It links no first-party library with state of its
/// own: main() passes whether the run is elevated.

#pragma once

#include "sak/web_host_export.h"
#include "sak/web_host_policy.h"

#include <QString>
#include <QStringList>

#include <expected>

namespace sak {

class SAK_WEB_HOST_POLICY_API WebHostRuntime {
public:
    /// Once, from main(), BEFORE the QApplication exists. Refuses an environment that turns off
    /// the sandbox or opens a debugging port, and sets Chromium's switches for an elevated run or
    /// not (@p is_elevated, main()'s ElevationManager answer) with software rendering, the
    /// default (W-D12). It registers no URL scheme (W-D10). Fails closed with a reason, which
    /// every view then gives instead of a page (the rest of S.A.K. runs); a second call, or a call
    /// after the QApplication exists, is refused.
    [[nodiscard]] static std::expected<void, QString> prepareBeforeApplication(bool is_elevated);

    /// Once the settings are read and before the first view: the user's GPU setting (W-D12).
    /// GPU rendering only when @p user_prefers_gpu and the run is not elevated; otherwise
    /// software stays. Refused when the run was not prepared or a view has already started its
    /// QtWebEngine (the configuration is then fixed for this run).
    [[nodiscard]] static std::expected<void, QString> applyRenderPreference(bool user_prefers_gpu);

    /// Did prepareBeforeApplication succeed in this process?
    [[nodiscard]] static bool isPrepared();

    /// Why prepareBeforeApplication refused, in plain words; empty when it did not refuse.
    [[nodiscard]] static QString refusalReason();

    /// The render configuration in force: software until applyRenderPreference chose the GPU.
    [[nodiscard]] static web_host::RenderConfig renderConfig();

    /// The inherited variables the render configuration cleared (web_host::clearedQtVariables
    /// that the process inherited set), for main() to log once the log exists, one line each
    /// (web_host::clearedVariableLine). Empty before prepareBeforeApplication succeeded.
    [[nodiscard]] static QStringList clearedInheritedVariables();

    /// The glue calls this as a view makes its first QtWebEngine object; from then on the render
    /// configuration is fixed.
    static void noteEngineStarting();
};

}  // namespace sak
