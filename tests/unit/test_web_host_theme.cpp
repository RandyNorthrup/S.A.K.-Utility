// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_theme.cpp
/// @brief The page's colors are the panel's: each palette role's CSS variable equals the color
///        the applied S.A.K. theme gives that role, in light and in dark. No Chromium is loaded;
///        the pixel at a live page's edge is test_web_host_pages' (W0).

#include "sak/style_constants.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_style_constants.h"
#include "sak/windows11_theme.h"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QtTest/QtTest>

using namespace sak;
using namespace sak::web_host;

namespace {

struct RoleVariable {
    QPalette::ColorRole role{};
    const char* variable{nullptr};
};

/// The roles a page paints with, by the variable that carries each.
constexpr RoleVariable kRoleVariables[] = {
    {.role = QPalette::Window, .variable = "--sak-window"},
    {.role = QPalette::WindowText, .variable = "--sak-text"},
    {.role = QPalette::Base, .variable = "--sak-base"},
    {.role = QPalette::AlternateBase, .variable = "--sak-alternate"},
    {.role = QPalette::Text, .variable = "--sak-body"},
    {.role = QPalette::Button, .variable = "--sak-chrome"},
    {.role = QPalette::Mid, .variable = "--sak-border"},
    {.role = QPalette::Highlight, .variable = "--sak-highlight"},
    {.role = QPalette::HighlightedText, .variable = "--sak-highlighted-text"},
};

QString variableValue(ThemeMode mode, const char* name) {
    const ThemeInputs inputs{.mode = mode,
                             .font_family = QStringLiteral("Segoe UI"),
                             .font_point_size = 9};
    for (const ThemeVariable& variable : themeVariables(inputs)) {
        if (variable.name == QLatin1String(name)) {
            return variable.value;
        }
    }
    return {};
}

void compareWithAppliedPalette(ui::AppThemeMode applied, ThemeMode page) {
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    QVERIFY(app != nullptr);
    ui::applyWindows11Theme(*app, applied);
    const QPalette palette = QApplication::palette();
    for (const RoleVariable& each : kRoleVariables) {
        const QString value = variableValue(page, each.variable);
        QVERIFY2(QColor::isValidColorName(value), each.variable);
        QCOMPARE(QColor(value).name(QColor::HexRgb),
                 palette.color(QPalette::Active, each.role).name(QColor::HexRgb));
    }
}

}  // namespace

class WebHostThemeTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void windowVariableMatchesTheAppliedPalette_light();
    void windowVariableMatchesTheAppliedPalette_dark();
    void pageScrollBarsAreAsThickAsTheAppsOwn();
};

void WebHostThemeTest::windowVariableMatchesTheAppliedPalette_light() {
    compareWithAppliedPalette(ui::AppThemeMode::Light, ThemeMode::Light);
}

void WebHostThemeTest::windowVariableMatchesTheAppliedPalette_dark() {
    compareWithAppliedPalette(ui::AppThemeMode::Dark, ThemeMode::Dark);
}

// The pages' scroll bars are written in CSS of their own: it says the app's sizes again, and here
// the two are held together.
void WebHostThemeTest::pageScrollBarsAreAsThickAsTheAppsOwn() {
    const QString rules = QLatin1String(sak::web_host::kPageScrollBarRules);
    const QString thickness = QString::number(ui::kUiScrollBarThickness);
    QVERIFY2(
        rules.contains(
            QStringLiteral("::-webkit-scrollbar { width: %1px; height: %1px; }").arg(thickness)),
        qPrintable(rules));
    QVERIFY2(rules.contains(QStringLiteral("{ border: %1px solid transparent; border-radius: %2px;")
                                .arg(ui::kUiScrollBarMargin)
                                .arg(ui::kUiScrollBarRadius)),
             qPrintable(rules));
}

QTEST_MAIN(WebHostThemeTest)
#include "test_web_host_theme.moc"
