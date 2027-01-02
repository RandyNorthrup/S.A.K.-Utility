// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_chevron_style.cpp
/// @brief One chevron style, outlined (owner, 2026-11-19). No filled triangle (U+25B2-U+25C5 and
/// the media triangles) in the product's sources, as a character or as any escape that spells one;
/// every arrow and menu-indicator image the style sheets name is the outlined selector chevron
/// set, a date box's drop-down included; and every arrow, indicator and branch rule the theme
/// generates is whole: no placeholder left, every image a resource that exists, every size a
/// number with a unit.

#include "sak/file_explorer_style_constants.h"
#include "sak/style_constants.h"
#include "sak/windows11_theme.h"

#include <QApplication>
#include <QDirIterator>
#include <QFile>
#include <QRegularExpression>
#include <QtTest/QtTest>

#include <algorithm>

namespace {

bool isTriangle(char32_t code) {
    return (code >= 0x25B2 && code <= 0x25C5) || (code >= 0x23F4 && code <= 0x23F7) ||
           (code >= 0x23E9 && code <= 0x23EF) || (code >= 0x2BC5 && code <= 0x2BC8);
}

/// Escapes a C++ source spells a character with: \uXXXX, \x{...}-free hex in QChar(0x...) or
/// char16_t{0x...}, and the UTF-8 bytes \xe2\x96\xXX / \xe2\x97\xXX.
const QRegularExpression& escapePattern() {
    static const QRegularExpression kPattern(
        QStringLiteral(R"((?:\\u|\\U0000|QChar\(0x|char16_t\{0x|u'\\u)([0-9A-Fa-f]{4}))"
                       R"(|\\xe2\\x9([67])\\x([0-9a-fA-F]{2}))"));
    return kPattern;
}

/// The code point an escape match spells.
char32_t escapedCode(const QRegularExpressionMatch& match) {
    if (match.capturedLength(1) > 0) {
        return match.captured(1).toUInt(nullptr, 16);
    }
    // \xe2\x96\xNN is U+2580 + (NN - 0x80); \xe2\x97\xNN is U+25C0 + (NN - 0x80).
    const char32_t base = match.captured(2) == QLatin1String("6") ? 0x2580 : 0x25C0;
    return base + match.captured(3).toUInt(nullptr, 16) - 0x80;
}

bool lineHasTriangle(const QString& line) {
    const QList<uint> codes = line.toUcs4();
    if (std::any_of(codes.cbegin(), codes.cend(), [](uint code) {
            return isTriangle(static_cast<char32_t>(code));
        })) {
        return true;
    }
    auto matches = escapePattern().globalMatch(line);
    while (matches.hasNext()) {
        if (isTriangle(escapedCode(matches.next()))) {
            return true;
        }
    }
    return false;
}

QStringList trianglesIn(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {QStringLiteral("%1: unreadable").arg(path)};
    }
    QStringList found;
    int number = 0;
    for (const QByteArray& raw : file.readAll().split('\n')) {
        ++number;
        const QString line = QString::fromUtf8(raw);
        if (lineHasTriangle(line)) {
            found << QStringLiteral("%1:%2: %3").arg(path).arg(number).arg(line.trimmed());
        }
    }
    return found;
}

/// The images the style sheets may name for an arrow or a menu indicator.
QSet<QString> chevronSet() {
    using namespace sak::ui;
    return {kIconSelectorChevronDown,
            kIconSelectorChevronDownDark,
            kIconSelectorChevronUp,
            kIconSelectorChevronUpDark,
            kIconSelectorChevronDownDisabled,
            kIconSelectorChevronDownDisabledDark,
            kIconSelectorChevronUpDisabled,
            kIconSelectorChevronUpDisabledDark,
            kIconSelectorChevronUpOnTone,
            kIconSelectorChevronDownOnTone,
            kIconSelectorChevronLeft,
            kIconSelectorChevronLeftDark,
            kIconSelectorChevronRight,
            kIconSelectorChevronRightDark,
            kIconSelectorChevronLeftOnTone,
            kIconSelectorChevronRightOnTone,
            QString::fromLatin1(kIconBranchChevronRight),
            QString::fromLatin1(kIconBranchChevronRightDark),
            QString::fromLatin1(kIconBranchChevronDown),
            QString::fromLatin1(kIconBranchChevronDownDark)};
}

/// What the well-formedness check found in one theme's arrow, indicator and branch rules.
struct ArrowRuleFindings {
    QStringList wrong;
    int rules = 0;
    int images = 0;
    int branch_images = 0;
    int sizes = 0;
};

/// The images @p body names: each must be a resource path that exists.
void checkRuleImages(const QString& selector, const QString& body, ArrowRuleFindings& found) {
    static const QRegularExpression kUrl(QStringLiteral(R"re(url\("?([^")]*)"?\))re"));
    auto urls = kUrl.globalMatch(body);
    while (urls.hasNext()) {
        const QString path = urls.next().captured(1);
        ++found.images;
        if (selector.contains(QLatin1String("::branch"))) {
            ++found.branch_images;
        }
        if (!path.startsWith(QLatin1String(":/")) || !QFile::exists(path)) {
            found.wrong << QStringLiteral("%1: image \"%2\" is not a resource").arg(selector, path);
        }
    }
}

/// The widths, heights and paddings @p body sets: each part must be a number with a unit.
void checkRuleSizes(const QString& selector, const QString& body, ArrowRuleFindings& found) {
    static const QRegularExpression kSize(QStringLiteral(
        R"((?:^|[;\s])((?:min-|max-)?(?:width|height)|padding(?:-top|-right|-bottom|-left)?))"
        R"(\s*:\s*([^;]*))"));
    static const QRegularExpression kLength(QStringLiteral(R"(^\d+(?:\.\d+)?(?:px|pt|em|ex)$)"));
    auto sizes = kSize.globalMatch(body);
    while (sizes.hasNext()) {
        const QRegularExpressionMatch size = sizes.next();
        ++found.sizes;
        const QStringList parts = size.captured(2).simplified().split(QLatin1Char(' '));
        for (const QString& part : parts) {
            if (!kLength.match(part).hasMatch()) {
                found.wrong << QStringLiteral("%1: %2 \"%3\" is not a number with a unit")
                                   .arg(selector, size.captured(1), size.captured(2).trimmed());
                break;
            }
        }
    }
}

/// Every arrow, indicator and branch rule in @p sheet, checked.
ArrowRuleFindings checkArrowRules(const QString& sheet) {
    static const QRegularExpression kRule(QStringLiteral(R"(([^{}]+)\{([^{}]*)\})"));
    static const QRegularExpression kArrowOrBranch(QStringLiteral(
        R"(::(down-arrow|up-arrow|left-arrow|right-arrow|menu-indicator|menu-arrow|branch))"));
    static const QRegularExpression kLeftover(QStringLiteral(R"(%\d)"));
    ArrowRuleFindings found;
    auto rules = kRule.globalMatch(sheet);
    while (rules.hasNext()) {
        const QRegularExpressionMatch rule = rules.next();
        const QString selector = rule.captured(1).simplified();
        if (!kArrowOrBranch.match(selector).hasMatch()) {
            continue;
        }
        ++found.rules;
        const QString body = rule.captured(2);
        if (kLeftover.match(selector + body).hasMatch()) {
            found.wrong << QStringLiteral("%1: a placeholder is left: {%2}")
                               .arg(selector, body.simplified());
        }
        checkRuleImages(selector, body, found);
        checkRuleSizes(selector, body, found);
    }
    return found;
}

}  // namespace

class ChevronStyleTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void noTriangleGlyphInTheSources();
    void everyArrowImageIsTheOneChevronSet();
    void arrowAndBranchRulesAreWhole();
};

void ChevronStyleTests::noTriangleGlyphInTheSources() {
    const QString root = QStringLiteral(SAK_SOURCE_DIR);
    QStringList found;
    int files = 0;
    for (const char* folder : {"src", "include"}) {
        QDirIterator it(root + QLatin1Char('/') + QLatin1String(folder),
                        {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                        QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            found += trianglesIn(it.next());
            ++files;
        }
    }
    QVERIFY2(files > 100, qPrintable(QStringLiteral("only %1 source files found").arg(files)));
    QVERIFY2(found.isEmpty(),
             qPrintable(QStringLiteral("filled triangles (use the outlined chevron icon or a menu "
                                       "button's chevron):\n  %1")
                            .arg(found.join(QStringLiteral("\n  ")))));
}

void ChevronStyleTests::everyArrowImageIsTheOneChevronSet() {
    using sak::ui::AppThemeMode;
    const QString sheets = sak::ui::windows11ThemeStyleSheet(AppThemeMode::Light) +
                           sak::ui::windows11ThemeStyleSheet(AppThemeMode::Dark) +
                           sak::ui::fileExplorerShellStyleSheetText() +
                           sak::ui::kPrimaryToolButtonStyle + sak::ui::kSecondaryButtonStyle;
    static const QRegularExpression kRule(QStringLiteral(R"(([^{}]+)\{([^{}]*)\})"));
    static const QRegularExpression kArrow(QStringLiteral(
        R"(::(down-arrow|up-arrow|left-arrow|right-arrow|menu-indicator|menu-arrow))"));
    static const QRegularExpression kImage(
        QStringLiteral(R"re(image:\s*(none|url\("?([^")]+)"?\)))re"));
    const QSet<QString> allowed = chevronSet();
    QStringList wrong;
    int arrow_images = 0;
    auto rules = kRule.globalMatch(sheets);
    while (rules.hasNext()) {
        const QRegularExpressionMatch rule = rules.next();
        const QString selector = rule.captured(1).simplified();
        if (!kArrow.match(selector).hasMatch()) {
            continue;
        }
        const QRegularExpressionMatch image = kImage.match(rule.captured(2));
        if (!image.hasMatch() || image.captured(1) == QLatin1String("none")) {
            continue;
        }
        ++arrow_images;
        const QString url = image.captured(2);
        // A date edit's drop-down takes the combo's chevron too (coordinator, 2026-11-23).
        if (!allowed.contains(url)) {
            wrong << QStringLiteral("%1 -> %2").arg(selector, url);
        }
    }
    QVERIFY2(arrow_images > 0, "no arrow image found: the check would pass on nothing");
    QVERIFY2(wrong.isEmpty(),
             qPrintable(QStringLiteral("arrow images outside the chevron set:\n  %1")
                            .arg(wrong.join(QStringLiteral("\n  ")))));
}

// A chained QString::arg filled the chevron sheet's placeholders out of order (pm14): a header
// arrow's width took an image path and a branch's image took its padding. Contrast caught it late;
// this catches the class of fault in the generated text itself.
void ChevronStyleTests::arrowAndBranchRulesAreWhole() {
    using sak::ui::AppThemeMode;
    for (const AppThemeMode mode : {AppThemeMode::Light, AppThemeMode::Dark}) {
        const ArrowRuleFindings found = checkArrowRules(sak::ui::windows11ThemeStyleSheet(mode));
        const QString theme = mode == AppThemeMode::Dark ? QStringLiteral("dark")
                                                         : QStringLiteral("light");
        QVERIFY2(found.rules > 0 && found.images > 0 && found.branch_images > 0 && found.sizes > 0,
                 qPrintable(QStringLiteral("%1: %2 rules, %3 images, %4 branch images, %5 sizes: "
                                           "the check would pass on nothing")
                                .arg(theme)
                                .arg(found.rules)
                                .arg(found.images)
                                .arg(found.branch_images)
                                .arg(found.sizes)));
        QVERIFY2(found.wrong.isEmpty(),
                 qPrintable(QStringLiteral("%1 theme, arrow and branch rules not whole:\n  %2")
                                .arg(theme, found.wrong.join(QStringLiteral("\n  ")))));
    }
}

QTEST_MAIN(ChevronStyleTests)
#include "test_chevron_style.moc"
