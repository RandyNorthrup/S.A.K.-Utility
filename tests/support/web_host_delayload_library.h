// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_delayload_library.h
/// @brief A static library that asks for the web host, as a library of views will (sak_gui):
///        it links sak_web_host_delayload PUBLIC, so test_web_host_loading_library, which links
///        only this library, delay-loads the glue and compiles the loader in through it.

#pragma once

#include "sak/web_host_loader.h"

namespace sak::test {

/// webHostAvailability(), called from inside the static library.
[[nodiscard]] WebHostAvailability askForTheWebHostFromALibrary();

}  // namespace sak::test
