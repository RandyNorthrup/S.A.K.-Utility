// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file html_scanner_invariants.h
/// @brief What sak::html::sanitizeHtml's output must be for EVERY input, shared by the
///        fixed-seed property check (test_html_scanner) and the fuzz target
///        (test_fuzz_html_scanner), so the two prove one rule.
///
/// For an input of n characters: every '<' of the output starts a tag; no tag is script, meta,
/// base, link, iframe, frame, frameset, object, embed, applet or portal, in any case; no tag
/// carries an on... attribute or a form target (action, formaction); the output is at most 8n + 16
/// characters (each character grows to at most an entity); and cleaning the output again changes
/// nothing.

#pragma once

#include "sak/html_scanner.h"

#include <QRegularExpression>
#include <QSet>
#include <QString>

namespace sak::html::test {

inline constexpr qsizetype kSanitizerGrowthFactor = 8;
inline constexpr qsizetype kSanitizerGrowthSlack = 16;

/// "" when @p output, made from @p input, keeps every invariant; else the first broken one.
inline QString sanitizerInvariantBroken(const QString& input, const QString& output) {
    static const QRegularExpression kTag(
        QStringLiteral(R"(<(/?)([A-Za-z][A-Za-z0-9-]*)((?:\s[^<>]*)?)>)"));
    static const QRegularExpression kAttributeName(QStringLiteral(R"(\s([^\s="/]+))"));
    static const QSet<QString> kForbidden{QStringLiteral("script"),
                                          QStringLiteral("meta"),
                                          QStringLiteral("base"),
                                          QStringLiteral("link"),
                                          QStringLiteral("iframe"),
                                          QStringLiteral("frame"),
                                          QStringLiteral("frameset"),
                                          QStringLiteral("object"),
                                          QStringLiteral("embed"),
                                          QStringLiteral("applet"),
                                          QStringLiteral("portal")};
    if (output.size() > (kSanitizerGrowthFactor * input.size()) + kSanitizerGrowthSlack) {
        return QStringLiteral("grew from %1 to %2 characters").arg(input.size()).arg(output.size());
    }
    qsizetype tags = 0;
    auto matches = kTag.globalMatch(output);
    while (matches.hasNext()) {
        const auto tag = matches.next();
        ++tags;
        if (kForbidden.contains(tag.captured(2).toLower())) {
            return QStringLiteral("kept a <%1> tag").arg(tag.captured(2));
        }
        auto names = kAttributeName.globalMatch(tag.captured(3));
        while (names.hasNext()) {
            const QString name = names.next().captured(1);
            if (name.startsWith(QLatin1String("on"), Qt::CaseInsensitive) ||
                name.compare(QLatin1String("action"), Qt::CaseInsensitive) == 0 ||
                name.compare(QLatin1String("formaction"), Qt::CaseInsensitive) == 0) {
                return QStringLiteral("kept the attribute %1").arg(name);
            }
        }
    }
    if (output.count(QLatin1Char('<')) != tags) {
        return QStringLiteral("a '<' that starts no tag");
    }
    if (sanitizeHtml(output) != output) {
        return QStringLiteral("a second pass changed the output");
    }
    return {};
}

}  // namespace sak::html::test
