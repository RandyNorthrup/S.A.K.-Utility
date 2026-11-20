// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_profile_policy.cpp
/// @brief What each profile allows.

#include "sak/web_host_policy.h"

namespace sak::web_host {

ProfileSettings profileSettings(WebHostProfile profile, bool gpu_rendering) {
    ProfileSettings settings;
    if (profile == WebHostProfile::Trusted) {
        settings.javascript = true;
        settings.web_channel = true;
        // WebGL only on the GPU, which an elevated run never uses (W-D12).
        settings.webgl = gpu_rendering;
    }
    return settings;
}

}  // namespace sak::web_host
