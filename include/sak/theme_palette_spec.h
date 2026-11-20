// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file theme_palette_spec.h
/// @brief The colour token behind each palette role, for the light and the dark theme.
///
/// THE ONE SOURCE for what a role paints. The Qt palette (windows11_theme.cpp, themePalette) and
/// the web host's CSS variables (web_host_theme_policy.cpp) both read these two specs, so a page
/// shown in a panel paints its background with the very token the panel's window does. A copy of
/// the mapping on either side would drift the way the CSS and HTML alias tables once did. Qt-free.

#pragma once

#include "sak/color_constants.h"

namespace sak::ui {

/// One theme: each member is a token from color_constants.h.
struct ThemePaletteSpec {
    const char* window;
    const char* chrome;
    const char* base;
    const char* alternate;
    const char* text;
    const char* body;
    const char* muted;
    const char* disabled;
    const char* border;
    const char* light;
    const char* dark;
    const char* shadow;
    const char* highlight;
    const char* highlighted_text;
};

inline constexpr ThemePaletteSpec kLightPaletteSpec{
    .window = kColorBgPage,
    .chrome = kColorBgPageHover,
    .base = kColorBgWhite,
    .alternate = kColorBgSurface,
    .text = kColorTextPrimary,
    .body = kColorTextBody,
    .muted = kColorTextMuted,
    .disabled = kColorTextDisabled,
    .border = kColorBorderDefault,
    .light = kColorBgWhite,
    // Dark is secondary text (File Explorer's
    // section headers and status row); slate-400
    // was 2.6:1 on white.
    .dark = kColorTextMuted,
    .shadow = kColorTextPrimary,
    .highlight = kColorPrimary,
    .highlighted_text = kColorButtonTextOnTone,
};

inline constexpr ThemePaletteSpec kDarkPaletteSpec{
    .window = kColorDarkBgPage,
    .chrome = kColorDarkBgChrome,
    .base = kColorDarkBgInput,
    .alternate = kColorDarkBgSurface,
    .text = kColorDarkTextPrimary,
    .body = kColorDarkTextBody,
    .muted = kColorDarkTextSecondary,
    .disabled = kColorDarkTextDisabled,
    .border = kColorDarkBorderDefault,
    .light = kColorDarkBgHover,
    // Dark is the muted-text role on both
    // palettes; the File Explorer's secondary
    // text uses it (slate-500 was 3.1-3.7:1 here).
    .dark = kColorDarkTextSecondary,
    .shadow = kColorDarkBgInputFocus,
    .highlight = kColorPrimary,
    .highlighted_text = kColorButtonTextOnTone,
};

}  // namespace sak::ui
