// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file probe_data.cpp
/// @brief A program that imports data from the glue, as a page suite does (a signal's
///        staticMetaObject): it links only when it imports the glue normally.

extern "C" __declspec(dllimport) int probeGlueData;

int main() {
    return probeGlueData == 4 ? 0 : 1;
}
