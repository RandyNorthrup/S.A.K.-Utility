// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_style_constants.h
/// @brief The fixed CSS the web host sets around its generated theme variables.
///
/// The colors, radii and font are never written here: they are the CSS variables
/// web_host::themeVariables generates from the palette spec. What is here is structure: html and
/// body take the window color, the text color and the font, with no margin, so a page meets its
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

/// The scroll bars of every page the web host shows: the thin pill of S.A.K.'s own lists
/// (kWindows11ThemeScrollBarStyles: its thickness, margin and radius, and its alphas on the same
/// colors), in the theme's variables. Chromium's own bar is a thick gray one with a filled
/// triangle at either end.
inline constexpr auto kPageScrollBarRules =
    "::-webkit-scrollbar { width: 8px; height: 8px; }"
    "::-webkit-scrollbar-button { display: none; }"
    "::-webkit-scrollbar-corner { background: transparent; }"
    "::-webkit-scrollbar-track, ::-webkit-scrollbar-thumb "
    "{ border: 2px solid transparent; border-radius: 4px; background-clip: padding-box; }"
    "::-webkit-scrollbar-track { background-color: light-dark("
    "color-mix(in srgb, var(--sak-disabled) 25%, transparent), "
    "color-mix(in srgb, var(--sak-border) 25%, transparent)); }"
    "::-webkit-scrollbar-thumb { min-width: 32px; min-height: 32px; background-color: light-dark("
    "color-mix(in srgb, var(--sak-disabled) 60%, transparent), var(--sak-disabled)); }"
    "::-webkit-scrollbar-thumb:hover { background-color: light-dark("
    "color-mix(in srgb, var(--sak-highlight) 70%, transparent), var(--sak-highlight)); }";

/// The same for an email's document, which the theme script never reaches: the variables those
/// rules read (%1 disabled, %2 border, %3 highlight), then the rules (%4).
inline constexpr auto kContentScrollBarStyle =
    "<style>:root { --sak-disabled: %1; --sak-border: %2; --sak-highlight: %3; } %4</style>";

/// S.A.K.'s rules for the chat page, whose files are pinned (scripts/bundle_chat_ui.ps1). A focused
/// field shows one ring, in the accent color and on its own border, as S.A.K.'s other fields do:
/// the page draws a black ring around the field's border, 2 px outside it. A focused list keeps its
/// ring inside itself: the page's square ring ran through the heading above the list. The history's
/// "Show Archived" check box is not shown: S.A.K. archives no chat, and the page has no word to
/// hide the box by (its archiveSession covers the rows' button and key only).
inline constexpr auto kChatPageRules =
    ":root:root :is(.composer:focus-within, .palette-filter:focus-visible, "
    "input:not([type=checkbox]):focus-visible, textarea:focus-visible) "
    "{ outline-color: var(--ms-focus); outline-offset: -1px; }"
    ":root:root .popover-list:focus-visible "
    "{ outline-color: var(--ms-focus); outline-offset: calc(-1 * var(--ms-focus-width)); "
    "border-radius: var(--ms-radius); }"
    ":root:root .history-toggle { display: none; }";

/// The text-only rendering of an email whose images pass the caps (b): the notice, then the text,
/// wrapped as it was written, in the page's own font.
inline constexpr auto kTextOnlyNoticeOpen = "<p><strong>";
inline constexpr auto kTextOnlyNoticeClose = "</strong></p>";
inline constexpr auto kTextOnlyBodyOpen =
    "<pre style=\"white-space: pre-wrap; font-family: inherit; margin: 0\">";
inline constexpr auto kTextOnlyBodyClose = "</pre>";

}  // namespace sak::web_host
