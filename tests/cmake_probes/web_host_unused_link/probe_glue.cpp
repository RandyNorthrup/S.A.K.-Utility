// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file probe_glue.cpp
/// @brief Stand-in for sak_web_host.dll, the glue (tests/cmake_probes/web_host_unused_link): a
///        function, and a datum as WebHostView's staticMetaObject is one.

extern "C" __declspec(dllexport) int probeGlue() {
    return 2;
}

extern "C" __declspec(dllexport) int probeGlueData = 4;
