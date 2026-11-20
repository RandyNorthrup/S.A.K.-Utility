// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file html_scanner.cpp
/// @brief The tag scanner (sanitizeHtml) and the text reducer (htmlAsText) for untrusted html.
///
/// sanitizeHtml is one pass, linear in its input, that writes every tag it keeps again rather
/// than editing the text in place: it reads a tag, and either drops it or writes it again from
/// what it read, so a tag split by a removal cannot come back together. It never backtracks: a
/// tag that runs to the end of the input (an unclosed quote, no '>') makes the rest text, as a
/// browser drops it. Where it guards a page (the web host's email preview) it is defence in
/// depth: the document's CSP meta comes first, JavaScript is off and every navigation refused.

#include "sak/html_scanner.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <optional>
#include <span>

namespace sak::html {

namespace {

/// Elements dropped with their tags: script also with its content.
constexpr auto kForbiddenElements = std::to_array<const char*>({
    "script",
    "meta",
    "base",
    "link",
    "iframe",
    "frame",
    "frameset",
    "object",
    "embed",
    "applet",
    "portal",
});

constexpr auto kScriptElement = "script";
constexpr auto kStyleElement = "style";
constexpr auto kCommentOpen = "<!--";
constexpr auto kCommentClose = "-->";
constexpr auto kEscapedLessThan = "&lt;";
/// "<!", "<?" and "</": the characters before a declaration's or an end tag's own text.
constexpr qsizetype kMarkupOpenChars = 2;
/// A '<' inside a style element: a CSS escape of the same character, so no tag can start there.
constexpr auto kCssLessThan = "\\3C ";

QString decodedEntities(const QString& text);

bool isSpace(QChar character) {
    return character == u' ' || character == u'\t' || character == u'\n' || character == u'\r' ||
           character == u'\f';
}

bool isAsciiLetter(QChar character) {
    const char16_t code = character.unicode();
    return (code >= u'a' && code <= u'z') || (code >= u'A' && code <= u'Z');
}

bool isTagNameCharacter(QChar character) {
    const char16_t code = character.unicode();
    return isAsciiLetter(character) || (code >= u'0' && code <= u'9') || code == u'-';
}

bool isAttributeNameCharacter(QChar character, bool first) {
    const char16_t code = character.unicode();
    if ((code >= u'a' && code <= u'z') || code == u'_' || code == u':') {
        return true;
    }
    return !first && ((code >= u'0' && code <= u'9') || code == u'.' || code == u'-');
}

/// Attributes that name where a form posts: dropped, so a kept form has nowhere to go.
constexpr auto kFormTargetAttributes = std::to_array<const char*>({
    "action",
    "formaction",
});

/// Attributes whose value is a link a click follows: given to the caller's LinkRewriter.
constexpr auto kLinkAttributes = std::to_array<const char*>({
    "href",
    "xlink:href",
});

bool isNamed(const QString& name, std::span<const char* const> names) {
    return std::ranges::any_of(names,
                               [&name](const char* each) { return name == QLatin1String(each); });
}

bool isForbidden(const QString& name) {
    return isNamed(name, kForbiddenElements);
}

/// An attribute S.A.K. writes again: a plain name ([a-z_:][a-z0-9_:.-]*), never an event
/// handler (on...) and never a form's target.
bool isKeptAttributeName(const QString& name) {
    if (name.isEmpty() || name.startsWith(QLatin1String("on")) ||
        isNamed(name, kFormTargetAttributes)) {
        return false;
    }
    for (qsizetype at = 0; at < name.size(); ++at) {
        if (!isAttributeNameCharacter(name.at(at), at == 0)) {
            return false;
        }
    }
    return true;
}

qsizetype skipSpaces(QStringView input, qsizetype at) {
    while (at < input.size() && isSpace(input.at(at))) {
        ++at;
    }
    return at;
}

struct Attribute {
    QString name;
    std::optional<QString> value;
};

struct Tag {
    QString name;
    QList<Attribute> attributes;
    bool self_closing{false};
    qsizetype end{0};  ///< the index just after its '>'
};

/// An attribute's value at @p at (just after '=' and any spaces); nullopt when a quote is never
/// closed. @p at ends just after the value.
std::optional<QString> readValue(QStringView input, qsizetype& at) {
    if (at >= input.size()) {
        return std::nullopt;
    }
    const QChar quote = input.at(at);
    if (quote == u'"' || quote == u'\'') {
        const qsizetype close = input.indexOf(quote, at + 1);
        if (close < 0) {
            return std::nullopt;
        }
        QString value = input.mid(at + 1, close - at - 1).toString();
        at = close + 1;
        return value;
    }
    const qsizetype start = at;
    while (at < input.size() && !isSpace(input.at(at)) && input.at(at) != u'>') {
        ++at;
    }
    return input.mid(start, at - start).toString();
}

/// One attribute at @p at (not a space, '>' or '/'); nullopt when its value's quote is never
/// closed. Always moves @p at forward.
std::optional<Attribute> readAttribute(QStringView input, qsizetype& at) {
    const qsizetype start = at;
    while (at < input.size() && !isSpace(input.at(at)) && input.at(at) != u'>' &&
           input.at(at) != u'/' && input.at(at) != u'=') {
        ++at;
    }
    if (at == start) {
        ++at;  // a stray '=': no attribute
        return Attribute{};
    }
    Attribute attribute{.name = input.mid(start, at - start).toString().toLower(), .value = {}};
    const qsizetype after = skipSpaces(input, at);
    if (after < input.size() && input.at(after) == u'=') {
        at = skipSpaces(input, after + 1);
        auto value = readValue(input, at);
        if (!value) {
            return std::nullopt;
        }
        attribute.value = std::move(value);
    }
    return attribute;
}

/// The start tag at @p at ('<' then a letter), or nullopt when it never ends (no '>', or a quote
/// that is never closed).
std::optional<Tag> readStartTag(QStringView input, qsizetype at) {
    qsizetype cursor = at + 1;
    while (cursor < input.size() && isTagNameCharacter(input.at(cursor))) {
        ++cursor;
    }
    Tag tag;
    tag.name = input.mid(at + 1, cursor - at - 1).toString().toLower();
    while (true) {
        cursor = skipSpaces(input, cursor);
        if (cursor >= input.size()) {
            return std::nullopt;
        }
        if (input.at(cursor) == u'>') {
            tag.end = cursor + 1;
            return tag;
        }
        if (input.at(cursor) == u'/') {
            ++cursor;
            tag.self_closing = cursor < input.size() && input.at(cursor) == u'>';
            continue;
        }
        tag.self_closing = false;
        auto attribute = readAttribute(input, cursor);
        if (!attribute) {
            return std::nullopt;
        }
        tag.attributes.append(std::move(*attribute));
    }
}

QString escapedValue(const QString& value) {
    QString escaped;
    escaped.reserve(value.size());
    for (const QChar character : value) {
        switch (character.unicode()) {
        case u'"':
            escaped += QLatin1String("&quot;");
            break;
        case u'<':
            escaped += QLatin1String("&lt;");
            break;
        case u'>':
            escaped += QLatin1String("&gt;");
            break;
        case u'=':
            escaped += QLatin1String("&#61;");
            break;
        case u'`':
            escaped += QLatin1String("&#96;");
            break;
        default:
            escaped += character;
        }
    }
    return escaped;
}

/// The value written for the attribute @p name read as @p value: a link the caller rewrites, or
/// the value as read.
QString writtenValue(const QString& name, const QString& value, const LinkRewriter* rewrite_link) {
    if (rewrite_link != nullptr && isNamed(name, kLinkAttributes)) {
        if (auto rewritten = (*rewrite_link)(decodedEntities(value))) {
            return escapedValue(*rewritten);
        }
    }
    return escapedValue(value);
}

QString writtenTag(const Tag& tag, const LinkRewriter* rewrite_link) {
    QString out = QLatin1Char('<') + tag.name;
    for (const Attribute& attribute : tag.attributes) {
        if (!isKeptAttributeName(attribute.name)) {
            continue;
        }
        out += QLatin1Char(' ') + attribute.name;
        if (attribute.value) {
            out += QLatin1String("=\"") +
                   writtenValue(attribute.name, *attribute.value, rewrite_link) + QLatin1Char('"');
        }
    }
    out += tag.self_closing ? QLatin1String(" />") : QLatin1String(">");
    return out;
}

/// One left-to-right pass over the html: text is copied up to each '<', which is read as a
/// comment, a declaration, an end tag or a start tag, and dropped or written again.
class TagScanner {
public:
    TagScanner(QStringView input, const LinkRewriter* rewrite_link)
        : m_input(input), m_rewrite_link(rewrite_link) {
        m_out.reserve(input.size());
    }

    QString run() {
        while (m_at < m_input.size()) {
            const qsizetype open = m_input.indexOf(u'<', m_at);
            if (open < 0) {
                m_out += m_input.mid(m_at);
                break;
            }
            m_out += m_input.mid(m_at, open - m_at);
            m_at = open;
            readMarkup();
        }
        return m_out;
    }

private:
    [[nodiscard]] QChar peek(qsizetype offset) const {
        return m_at + offset < m_input.size() ? m_input.at(m_at + offset) : QChar();
    }

    void readMarkup() {
        if (m_input.mid(m_at).startsWith(QLatin1String(kCommentOpen))) {
            skipPast(kCommentClose, QLatin1String(kCommentOpen).size());
        } else if (peek(1) == u'!' || peek(1) == u'?') {
            skipPast(">", kMarkupOpenChars);  // a doctype or a processing instruction
        } else if (peek(1) == u'/' && isAsciiLetter(peek(kMarkupOpenChars))) {
            readEndTag();
        } else if (isAsciiLetter(peek(1))) {
            readStart();
        } else {
            m_out += QLatin1String(kEscapedLessThan);
            ++m_at;
        }
    }

    /// Drops everything up to and including @p close, searched from @p from past m_at; to the
    /// end when it never comes.
    void skipPast(const char* close, qsizetype from) {
        const qsizetype found = m_input.indexOf(QLatin1String(close), m_at + from);
        m_at = found < 0 ? m_input.size() : found + QLatin1String(close).size();
    }

    /// The rest of the input, from the '<' at m_at, as text: a tag that never ends.
    void restAsText() {
        for (const QChar character : m_input.mid(m_at)) {
            if (character == u'<') {
                m_out += QLatin1String(kEscapedLessThan);
            } else {
                m_out += character;
            }
        }
        m_at = m_input.size();
    }

    void readEndTag() {
        qsizetype cursor = m_at + kMarkupOpenChars;
        while (cursor < m_input.size() && isTagNameCharacter(m_input.at(cursor))) {
            ++cursor;
        }
        const QString name = m_input.mid(m_at + kMarkupOpenChars, cursor - m_at - kMarkupOpenChars)
                                 .toString()
                                 .toLower();
        const qsizetype close = m_input.indexOf(u'>', cursor);
        if (close < 0) {
            restAsText();
            return;
        }
        if (!isForbidden(name)) {
            m_out += QLatin1String("</") + name + QLatin1Char('>');
        }
        m_at = close + 1;
    }

    void readStart() {
        const auto tag = readStartTag(m_input, m_at);
        if (!tag) {
            restAsText();
            return;
        }
        m_at = tag->end;
        if (tag->name == QLatin1String(kScriptElement)) {
            skipRawText(kScriptElement, false);
            return;
        }
        if (isForbidden(tag->name)) {
            return;
        }
        m_out += writtenTag(*tag, m_rewrite_link);
        if (tag->name == QLatin1String(kStyleElement) && !tag->self_closing) {
            skipRawText(kStyleElement, true);
        }
    }

    /// The content of a raw-text element, up to its end tag (left for the next read): dropped,
    /// or kept with each '<' written as a CSS escape.
    void skipRawText(const char* name, bool keep) {
        const QString end_tag = QLatin1String("</") + QLatin1String(name);
        qsizetype found = m_input.indexOf(end_tag, m_at, Qt::CaseInsensitive);
        if (found < 0) {
            found = m_input.size();
        }
        if (keep) {
            for (const QChar character : m_input.mid(m_at, found - m_at)) {
                if (character == u'<') {
                    m_out += QLatin1String(kCssLessThan);
                } else {
                    m_out += character;
                }
            }
        }
        m_at = found;
    }

    QStringView m_input;
    const LinkRewriter* m_rewrite_link{nullptr};
    qsizetype m_at{0};
    QString m_out;
};

QString decodedCharacterReference(const QRegularExpressionMatch& match) {
    bool parsed = false;
    constexpr int kDecimal = 10;
    constexpr int kHex = 16;
    const bool hex = match.capturedLength(1) > 0;
    const uint code = match.captured(2).toUInt(&parsed, hex ? kHex : kDecimal);
    const bool printable = parsed && (code == u'\n' || code == u'\t' || code >= u' ') &&
                           code <= QChar::LastValidCodePoint && !QChar::isSurrogate(code);
    const char32_t character = code;
    return printable ? QString::fromUcs4(&character, 1) : QString();
}

QString decodedEntities(const QString& text) {
    static const QRegularExpression kNumeric(QStringLiteral("&#(x?)([0-9A-Fa-f]{1,7});"),
                                             QRegularExpression::CaseInsensitiveOption);
    QString decoded;
    qsizetype done = 0;
    auto references = kNumeric.globalMatch(text);
    while (references.hasNext()) {
        const auto reference = references.next();
        decoded += text.mid(done, reference.capturedStart() - done);
        decoded += decodedCharacterReference(reference);
        done = reference.capturedEnd();
    }
    decoded += text.mid(done);
    decoded.replace(QStringLiteral("&nbsp;"), QStringLiteral(" "), Qt::CaseInsensitive);
    decoded.replace(QStringLiteral("&lt;"), QStringLiteral("<"), Qt::CaseInsensitive);
    decoded.replace(QStringLiteral("&gt;"), QStringLiteral(">"), Qt::CaseInsensitive);
    decoded.replace(QStringLiteral("&quot;"), QStringLiteral("\""), Qt::CaseInsensitive);
    decoded.replace(QStringLiteral("&apos;"), QStringLiteral("'"), Qt::CaseInsensitive);
    decoded.replace(QStringLiteral("&amp;"), QStringLiteral("&"), Qt::CaseInsensitive);
    return decoded;
}

}  // namespace

QString sanitizeHtml(QStringView html) {
    return TagScanner(html, nullptr).run();
}

QString sanitizeHtml(QStringView html, const LinkRewriter& rewrite_link) {
    return TagScanner(html, &rewrite_link).run();
}

QString htmlAsText(QStringView html) {
    using Option = QRegularExpression::PatternOption;
    const auto options = Option::CaseInsensitiveOption | Option::DotMatchesEverythingOption;
    static const QRegularExpression kComment(QStringLiteral("<!--.*?-->"), options);
    static const QRegularExpression kHidden(
        QStringLiteral(R"(<(script|style|head|title|template)\b[^>]*>.*?</\1\s*>)"), options);
    static const QRegularExpression kLineBreak(
        QStringLiteral(R"(<br\b[^>]*>|</(?:p|div|tr|li|h[1-6]|table|blockquote|pre)\s*>)"),
        options);
    static const QRegularExpression kTag(QStringLiteral("<[^>]*>"), options);
    static const QRegularExpression kSpaces(QStringLiteral("[ \\t\\r\\f\\x0B]+"));
    static const QRegularExpression kBlankLines(QStringLiteral("\\n\\s*\\n\\s*(?:\\n\\s*)+"));
    QString text = html.toString();
    text.remove(kComment);
    text.remove(kHidden);
    text.replace(kLineBreak, QStringLiteral("\n"));
    text.remove(kTag);
    text = decodedEntities(text);
    text.replace(kSpaces, QStringLiteral(" "));
    text.replace(kBlankLines, QStringLiteral("\n\n"));
    return text.trimmed();
}

}  // namespace sak::html
