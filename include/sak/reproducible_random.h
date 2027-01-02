// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file reproducible_random.h
/// @brief Random generators that give the same sequence every time, for benchmarks

#pragma once

namespace sak {

/// @brief A generator whose sequence is the same on every run and every PC.
/// @details A benchmark or stress test must do the same work each time, or two results cannot be
/// compared. That is the opposite of what a secret needs: never use this for keys, nonces, tokens,
/// names another program must not guess, or anything else that has to be unpredictable.
template <typename Engine>
[[nodiscard]] Engine reproducibleEngine(typename Engine::result_type seed) {
    return Engine{seed};
}

}  // namespace sak
