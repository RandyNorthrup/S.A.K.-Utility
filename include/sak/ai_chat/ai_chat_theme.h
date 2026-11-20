// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/web_host_policy.h"

#include <QJsonObject>
#include <QLatin1StringView>
#include <QString>

#include <cstdint>
#include <span>

/// @file ai_chat_theme.h
/// @brief The chat UI bundle's theme roles, from S.A.K.'s own tokens (D-C23).
///
/// The bundle paints with roles ("colour.surface", "colour.raised", ...), set from the host
/// profile's theme ({mode, roles}) and again by a hostTheme message after a theme change. Each
/// role S.A.K. sets takes the value of ONE S.A.K. source, never a colour written here:
///   - a web host theme variable ("--sak-window", ...): web_host::themeVariables, the palette spec
///     the Qt palette is made from (theme_palette_spec.h), so the chat's surface is the panel's
///     window colour, its cards the card surface and its inputs the inset surface;
///   - the row hover and the item selection of the app theme (item_view_rows.h,
///     windows11_theme.h), which the caller reads and passes in (AiChatStateColours);
///   - the application font, in CSS pixels.
/// A role left out keeps the bundle's own value for the mode.

namespace sak::ai {

/// Where a role's value comes from.
enum class AiChatThemeSource : std::uint8_t {
    /// A web host theme variable, named by AiChatThemeRole::variable.
    Variable,
    /// The app theme's row hover colour.
    Hover,
    /// The app theme's item selection colour.
    Selection,
    /// The application font size, in CSS pixels.
    FontPixels,
};

/// One bundle role and its S.A.K. source.
struct AiChatThemeRole {
    QLatin1StringView role;
    AiChatThemeSource source{AiChatThemeSource::Variable};
    QLatin1StringView variable;
};

/// The states the app theme paints and the palette spec does not hold.
struct AiChatStateColours {
    QString hover;
    QString selection;
};

/// Every role S.A.K. sets, and its source.
[[nodiscard]] std::span<const AiChatThemeRole> aiChatThemeRoles();

/// The bundle's theme object {mode: "light"|"dark", roles: {...}} for @p inputs.
[[nodiscard]] QJsonObject aiChatTheme(const web_host::ThemeInputs& inputs,
                                      const AiChatStateColours& states);

/// The application font size in CSS pixels ("12px"): a point is 96/72 CSS pixels.
[[nodiscard]] QString aiChatFontPixels(double point_size);

/// The running app's theme: its mode (usingDarkUiTheme), its font, and its hover and selection.
[[nodiscard]] web_host::ThemeInputs aiChatCurrentThemeInputs();
[[nodiscard]] AiChatStateColours aiChatCurrentStateColours();
/// aiChatTheme of the running app's theme.
[[nodiscard]] QJsonObject aiChatCurrentTheme();

}  // namespace sak::ai
