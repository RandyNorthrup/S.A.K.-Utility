// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file probe_policy.cpp
/// @brief Stand-in for sak_web_host_policy.dll (tests/cmake_probes/web_host_unused_link).

extern "C" __declspec(dllexport) int probePolicy() {
    return 1;
}
