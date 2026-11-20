// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_theme.h"

#include "sak/item_view_rows.h"
#include "sak/style_constants.h"
#include "sak/windows11_theme.h"

#include <QApplication>
#include <QColor>
#include <QFont>
#include <QHash>

#include <array>

namespace sak::ai {

namespace {

/// CSS defines a point as 96/72 of its pixel.
constexpr double kCssPixelsPerPoint = 96.0 / 72.0;
constexpr int kFontPixelDecimals = 2;

constexpr AiChatThemeRole variableRole(const char* role, const char* variable) {
    return {
        .role = QLatin1StringView(role),
        .source = AiChatThemeSource::Variable,
        .variable = QLatin1StringView(variable),
    };
}

constexpr AiChatThemeRole stateRole(const char* role, AiChatThemeSource source) {
    return {.role = QLatin1StringView(role), .source = source, .variable = QLatin1StringView()};
}

// The one map from the bundle's roles to S.A.K.'s surfaces (D-C23): the window background behind
// the transcript, the card surface under cards and pop-ups, the inset surface of inputs and code,
// and the app's hover and selection.
constexpr auto kRoles = std::to_array<AiChatThemeRole>({
    variableRole("colour.surface", "--sak-window"),
    variableRole("colour.editor-surface", "--sak-window"),
    variableRole("colour.raised", "--sak-alternate"),
    variableRole("colour.overlay", "--sak-alternate"),
    variableRole("colour.input-surface", "--sak-base"),
    variableRole("colour.code-surface", "--sak-base"),
    variableRole("colour.border", "--sak-border"),
    variableRole("colour.widget-border", "--sak-border"),
    variableRole("colour.raised-border", "--sak-border"),
    variableRole("colour.input-border", "--sak-border"),
    variableRole("colour.control-border", "--sak-border"),
    variableRole("colour.checkbox-border", "--sak-border"),
    variableRole("colour.text", "--sak-text"),
    variableRole("colour.raised-text", "--sak-text"),
    variableRole("colour.input-text", "--sak-text"),
    variableRole("colour.code-text", "--sak-text"),
    variableRole("colour.on-selection", "--sak-text"),
    variableRole("colour.muted", "--sak-muted"),
    variableRole("colour.input-placeholder", "--sak-muted"),
    variableRole("colour.disabled", "--sak-disabled"),
    variableRole("colour.accent", "--sak-highlight"),
    variableRole("colour.focus", "--sak-highlight"),
    variableRole("colour.progress", "--sak-highlight"),
    variableRole("colour.on-accent", "--sak-highlighted-text"),
    variableRole("typography.font-ui", "--sak-font-family"),
    stateRole("colour.hover", AiChatThemeSource::Hover),
    stateRole("colour.toolbar-hover", AiChatThemeSource::Hover),
    stateRole("colour.selection", AiChatThemeSource::Selection),
    stateRole("typography.font-size", AiChatThemeSource::FontPixels),
});

QString valueOf(const AiChatThemeRole& role,
                const QHash<QString, QString>& variables,
                const AiChatStateColours& states,
                double point_size) {
    switch (role.source) {
    case AiChatThemeSource::Variable:
        return variables.value(QString(role.variable));
    case AiChatThemeSource::Hover:
        return states.hover;
    case AiChatThemeSource::Selection:
        return states.selection;
    case AiChatThemeSource::FontPixels:
        return aiChatFontPixels(point_size);
    }
    return {};
}

}  // namespace

std::span<const AiChatThemeRole> aiChatThemeRoles() {
    return kRoles;
}

QString aiChatFontPixels(double point_size) {
    const QString pixels =
        QString::number(point_size * kCssPixelsPerPoint, 'f', kFontPixelDecimals);
    return pixels + QStringLiteral("px");
}

QJsonObject aiChatTheme(const web_host::ThemeInputs& inputs, const AiChatStateColours& states) {
    QHash<QString, QString> variables;
    for (const web_host::ThemeVariable& variable : web_host::themeVariables(inputs)) {
        variables.insert(variable.name, variable.value);
    }
    QJsonObject roles;
    for (const AiChatThemeRole& role : kRoles) {
        roles.insert(QString(role.role), valueOf(role, variables, states, inputs.font_point_size));
    }
    const bool dark = inputs.mode == web_host::ThemeMode::Dark;
    return QJsonObject{
        {QStringLiteral("mode"), dark ? QStringLiteral("dark") : QStringLiteral("light")},
        {QStringLiteral("roles"), roles},
    };
}

web_host::ThemeInputs aiChatCurrentThemeInputs() {
    const QFont font = QApplication::font();
    return web_host::ThemeInputs{
        .mode = ui::usingDarkUiTheme() ? web_host::ThemeMode::Dark : web_host::ThemeMode::Light,
        .font_family = font.family(),
        .font_point_size = font.pointSizeF(),
    };
}

AiChatStateColours aiChatCurrentStateColours() {
    return AiChatStateColours{
        .hover = ui::rowHoverColor().name(QColor::HexRgb),
        .selection = QColor::fromString(ui::itemSelectionColor()).name(QColor::HexRgb),
    };
}

QJsonObject aiChatCurrentTheme() {
    return aiChatTheme(aiChatCurrentThemeInputs(), aiChatCurrentStateColours());
}

}  // namespace sak::ai
