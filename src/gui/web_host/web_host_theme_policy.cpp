// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_theme_policy.cpp
/// @brief The page's CSS variables, generated from the palette spec the Qt palette is made from.

#include "sak/design_token_constants.h"
#include "sak/theme_palette_spec.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_style_constants.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <array>

namespace sak::web_host {

namespace {

/// One palette role as a CSS variable. The color comes from the spec, never from this table.
struct PaletteRoleVariable {
    const char* name{nullptr};
    const char* ui::ThemePaletteSpec::* role{nullptr};
};

constexpr auto kPaletteRoleVariables = std::to_array<PaletteRoleVariable>({
    {.name = "--sak-window", .role = &ui::ThemePaletteSpec::window},
    {.name = "--sak-chrome", .role = &ui::ThemePaletteSpec::chrome},
    {.name = "--sak-base", .role = &ui::ThemePaletteSpec::base},
    {.name = "--sak-alternate", .role = &ui::ThemePaletteSpec::alternate},
    {.name = "--sak-text", .role = &ui::ThemePaletteSpec::text},
    {.name = "--sak-body", .role = &ui::ThemePaletteSpec::body},
    {.name = "--sak-muted", .role = &ui::ThemePaletteSpec::muted},
    {.name = "--sak-disabled", .role = &ui::ThemePaletteSpec::disabled},
    {.name = "--sak-border", .role = &ui::ThemePaletteSpec::border},
    {.name = "--sak-light", .role = &ui::ThemePaletteSpec::light},
    {.name = "--sak-dark", .role = &ui::ThemePaletteSpec::dark},
    {.name = "--sak-shadow", .role = &ui::ThemePaletteSpec::shadow},
    {.name = "--sak-highlight", .role = &ui::ThemePaletteSpec::highlight},
    {.name = "--sak-highlighted-text", .role = &ui::ThemePaletteSpec::highlighted_text},
});

struct RadiusVariable {
    const char* name{nullptr};
    int pixels{0};
};

constexpr auto kRadiusVariables = std::to_array<RadiusVariable>({
    {.name = "--sak-radius-small", .pixels = ui::kCssRadiusSmallPx},
    {.name = "--sak-radius-medium", .pixels = ui::kCssRadiusMediumPx},
    {.name = "--sak-radius-large", .pixels = ui::kCssRadiusLargePx},
});

constexpr auto kColorSchemeProperty = "color-scheme";
constexpr int kCssHexEscapeBase = 16;
constexpr char16_t kLastPrintableAscii = u'~';
constexpr char16_t kFirstPrintableAscii = u' ';

QString colorScheme(ThemeMode mode) {
    return mode == ThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light");
}

const ui::ThemePaletteSpec& paletteSpec(ThemeMode mode) {
    return mode == ThemeMode::Dark ? ui::kDarkPaletteSpec : ui::kLightPaletteSpec;
}

/// @p family as one CSS string: quotes and backslashes escaped, and anything outside printable
/// ASCII (and '<', '>', so no "</style>" can close the element) as a hex escape.
QString cssQuotedFamily(const QString& family) {
    QString quoted = QStringLiteral("\"");
    for (const QChar character : family) {
        const char16_t code = character.unicode();
        if (code == u'"' || code == u'\\') {
            quoted += QLatin1Char('\\') + character;
        } else if (code < kFirstPrintableAscii || code > kLastPrintableAscii || code == u'<' ||
                   code == u'>') {
            quoted += QStringLiteral("\\%1 ").arg(static_cast<uint>(code), 0, kCssHexEscapeBase);
        } else {
            quoted += character;
        }
    }
    return quoted + QLatin1Char('"');
}

}  // namespace

QList<ThemeVariable> themeVariables(const ThemeInputs& inputs) {
    const ui::ThemePaletteSpec& spec = paletteSpec(inputs.mode);
    QList<ThemeVariable> variables;
    for (const PaletteRoleVariable& variable : kPaletteRoleVariables) {
        variables.append({
            .name = QLatin1String(variable.name),
            .value = QLatin1String(spec.*variable.role),
        });
    }
    for (const RadiusVariable& radius : kRadiusVariables) {
        variables.append({
            .name = QLatin1String(radius.name),
            .value = QStringLiteral("%1px").arg(radius.pixels),
        });
    }
    variables.append({
        .name = QStringLiteral("--sak-font-family"),
        .value = cssQuotedFamily(inputs.font_family) + QStringLiteral(", sans-serif"),
    });
    variables.append({
        .name = QStringLiteral("--sak-font-size"),
        .value = QStringLiteral("%1pt").arg(inputs.font_point_size),
    });
    return variables;
}

QString themeUpdateScript(const ThemeInputs& inputs) {
    QJsonArray pairs;
    pairs.append(QJsonArray{QLatin1String(kColorSchemeProperty), colorScheme(inputs.mode)});
    for (const ThemeVariable& variable : themeVariables(inputs)) {
        pairs.append(QJsonArray{variable.name, variable.value});
    }
    QJsonArray base;
    for (const ThemeBaseProperty& property : kThemeBaseProperties) {
        base.append(QJsonArray{QLatin1String(property.name), QLatin1String(property.value)});
    }
    return QStringLiteral(
               "(function (pairs, base) { const root = document.documentElement; "
               "for (const pair of pairs) { root.style.setProperty(pair[0], pair[1]); } "
               "for (const element of [root, document.body]) { if (element) { "
               "for (const pair of base) { element.style.setProperty(pair[0], pair[1]); } } } "
               "})(%1, %2);")
        .arg(QString::fromUtf8(QJsonDocument(pairs).toJson(QJsonDocument::Compact)),
             QString::fromUtf8(QJsonDocument(base).toJson(QJsonDocument::Compact)));
}

QString pageRulesScript(const QString& rules) {
    // As a JSON array, so the rules reach the script as one string whatever is in them.
    const QByteArray quoted = QJsonDocument(QJsonArray{rules}).toJson(QJsonDocument::Compact);
    return QStringLiteral(
               "(function (rules) { const sheet = new CSSStyleSheet(); "
               "sheet.replaceSync(rules[0]); "
               "document.adoptedStyleSheets = [...document.adoptedStyleSheets, sheet]; })(%1);")
        .arg(QString::fromUtf8(quoted));
}

QString windowColor(ThemeMode mode) {
    return QLatin1String(paletteSpec(mode).window);
}

}  // namespace sak::web_host
