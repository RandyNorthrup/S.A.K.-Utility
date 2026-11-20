// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_call_id.h
/// @brief A tool call's id in the form each wire accepts.
///
/// The canonical history keeps the id the model gave. Some wires refuse other vendors' ids when a
/// chat moves between vendors: Anthropic takes only [A-Za-z0-9_-], OpenAI-style chat caps the
/// length, Mistral wants exactly nine alphanumerics. An id the wire already accepts goes back
/// unchanged; anything else is rewritten deterministically (FNV-1a), so a call and its result,
/// both mapped through this function from the same canonical id, still pair.
///
/// Port of prior research's native call-id rewrite (MIT, same owner; FNV-1a over Unicode code
/// points, the same seeds, alphabet and lengths), so the two programs rewrite an id the same way.

#include <QString>

#include <cstdint>

namespace sak::ai {

enum class ModelCallIdFormat : std::uint8_t {
    Anthropic,  ///< [A-Za-z0-9_-]+
    Chat,       ///< [A-Za-z0-9_-]{1,64}
    Mistral,    ///< exactly [A-Za-z0-9]{9}
};

[[nodiscard]] QString nativeCallId(const QString& call_id, ModelCallIdFormat format);

}  // namespace sak::ai
