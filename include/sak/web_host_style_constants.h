// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_style_constants.h
/// @brief The fixed CSS the web host sets around its generated theme variables.
///
/// The colours, radii and font are never written here: they are the CSS variables
/// web_host::themeVariables generates from the palette spec. What is here is structure: html and
/// body take the window colour, the text colour and the font, with no margin, so a page meets its
/// panel without a seam. It is still raw style text, so it lives in this header on the
/// check_gui_stylesheet_literals allowlist. Qt-free.

#pragma once

#include <array>

namespace sak::web_host {

/// One CSS property the theme script sets on html and on body.
struct ThemeBaseProperty {
    const char* name{nullptr};
    const char* value{nullptr};
};

/// What html and body get, through the CSSOM (W-D10: a qrc: page is served as it is).
inline constexpr auto kThemeBaseProperties = std::to_array<ThemeBaseProperty>({
    {.name = "margin", .value = "0"},
    {.name = "padding", .value = "0"},
    {.name = "background", .value = "var(--sak-window)"},
    {.name = "color", .value = "var(--sak-text)"},
    {.name = "font-family", .value = "var(--sak-font-family)"},
    {.name = "font-size", .value = "var(--sak-font-size)"},
});

/// The text-only rendering of an email whose images pass the caps (b): the notice, then the text,
/// wrapped as it was written, in the page's own font.
inline constexpr auto kTextOnlyNoticeOpen = "<p><strong>";
inline constexpr auto kTextOnlyNoticeClose = "</strong></p>";
inline constexpr auto kTextOnlyBodyOpen =
    "<pre style=\"white-space: pre-wrap; font-family: inherit; margin: 0\">";
inline constexpr auto kTextOnlyBodyClose = "</pre>";

}  // namespace sak::web_host
