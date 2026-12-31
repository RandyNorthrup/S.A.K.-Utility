// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file probe_views.cpp
/// @brief The library of views: its one function calls into the glue.

extern "C" __declspec(dllimport) int probeGlue();

int probeMakeView() {
    return probeGlue();
}
