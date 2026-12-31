// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_delayload_library.cpp
/// @brief The static library's one call (web_host_delayload_library.h).

#include "web_host_delayload_library.h"

namespace sak::test {

WebHostAvailability askForTheWebHostFromALibrary() {
    return webHostAvailability();
}

}  // namespace sak::test
