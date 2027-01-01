// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file probe_view.cpp
/// @brief A program that makes a view through the library: the glue is a delay import.

int probeMakeView();

int main() {
    return probeMakeView() == 2 ? 0 : 1;
}
