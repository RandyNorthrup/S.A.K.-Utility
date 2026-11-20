// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_screenshot_tool_handler.h"

#include <QString>

#include <expected>

/// @file ai_screen_grab.h
/// @brief The app's screen capture for take_screenshot: the primary screen, grabbed and encoded
/// as PNG. GUI thread only (QScreen and QPixmap are GUI-affine); the owner of the screenshot
/// family marshals a worker's call onto the GUI thread before it calls this.

namespace sak {

/// Grabs the primary screen and encodes it as PNG; the error says why it could not. Call it on
/// the GUI thread.
[[nodiscard]] std::expected<ai::AiScreenshotToolHandler::ScreenCapture, QString>
grabPrimaryScreenPng();

}  // namespace sak
