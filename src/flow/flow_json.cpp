// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_json.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QStringDecoder>

#include <algorithm>
#include <cmath>
#include <optional>

namespace sak::flow {

namespace {

/// 2^53: the largest whole number a double holds exactly. A larger one would be stored rounded,
/// so the reader refuses it rather than keep a different number than the file says.
constexpr double kMaxExactWhole = 9'007'199'254'740'992.0;
constexpr qint64 kMaxExactWholeInteger = 9'007'199'254'740'992LL;
constexpr char16_t kByteOrderMark = 0xFEFF;
constexpr int kHexDigitsPerEscape = 4;
constexpr int kHexBase = 16;
constexpr int kCanonicalIndent = 1;
constexpr char kFirstPrintable = 0x20;
/// Characters of the backslash-u before an escape's hex digits, and the last hex digits of a
/// control character's escape.
constexpr qsizetype kEscapeLeadLength = 2;
constexpr qsizetype kControlEscapeHexDigits = 2;
/// The two quotes around a string.
constexpr qsizetype kQuoteCount = 2;
constexpr QStringView kTrue = u"true";
constexpr QStringView kFalse = u"false";
constexpr QStringView kNull = u"null";

/// The one-character escapes JSON defines, and what each one stands for.
constexpr QStringView kEscapeLetters = u"\"\\/bfnrt";
constexpr QStringView kEscapeMeanings = u"\"\\/\b\f\n\r\t";

bool isAsciiDigit(QChar ch) {
    return ch >= u'0' && ch <= u'9';
}

bool isHexDigit(QChar ch) {
    return isAsciiDigit(ch) || (ch >= u'a' && ch <= u'f') || (ch >= u'A' && ch <= u'F');
}

// ======================================================================
// Strict reader
// ======================================================================

class StrictParser {
public:
    explicit StrictParser(const QString& text) : m_text(text) {}

    std::expected<QJsonValue, QString> run() {
        std::optional<QJsonValue> value = parseValue();
        if (value) {
            skipWhitespace();
            if (!atEnd()) {
                fail(QStringLiteral("there is more text after the JSON value"));
                value.reset();
            }
        }
        if (!value) {
            return std::unexpected(m_error);
        }
        return *value;
    }

private:
    std::optional<QJsonValue> parseValue() {
        skipWhitespace();
        if (atEnd()) {
            fail(QStringLiteral("the text ends where a value was expected"));
            return std::nullopt;
        }
        const QChar ch = peek();
        if (ch == u'{') {
            return parseObject();
        }
        if (ch == u'[') {
            return parseArray();
        }
        if (ch == u'"') {
            std::optional<QString> text = parseString();
            return text ? std::optional<QJsonValue>(QJsonValue(*text)) : std::nullopt;
        }
        if (ch == u'-' || isAsciiDigit(ch)) {
            return parseNumber();
        }
        return parseLiteral();
    }

    bool parseMember(QJsonObject* object) {
        skipWhitespace();
        if (peek() != u'"') {
            return fail(QStringLiteral("an object key must be text in double quotes"));
        }
        const std::optional<QString> key = parseString();
        if (!key) {
            return false;
        }
        if (object->contains(*key)) {
            return fail(QStringLiteral("the key \"%1\" appears twice in one object").arg(*key));
        }
        skipWhitespace();
        if (peek() != u':') {
            return fail(QStringLiteral("a colon must follow the key \"%1\"").arg(*key));
        }
        ++m_pos;
        const std::optional<QJsonValue> value = parseValue();
        if (!value) {
            return false;
        }
        object->insert(*key, *value);
        return true;
    }

    std::optional<QJsonValue> parseObject() {
        if (!enter()) {
            return std::nullopt;
        }
        QJsonObject object;
        skipWhitespace();
        if (peek() == u'}') {
            ++m_pos;
            leave();
            return QJsonValue(object);
        }
        while (parseMember(&object)) {
            skipWhitespace();
            const QChar next = atEnd() ? QChar() : m_text.at(m_pos++);
            if (next == u'}') {
                leave();
                return QJsonValue(object);
            }
            if (next != u',') {
                fail(QStringLiteral("expected a comma or a closing brace in an object"));
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<QJsonValue> parseArray() {
        if (!enter()) {
            return std::nullopt;
        }
        QJsonArray array;
        skipWhitespace();
        if (peek() == u']') {
            ++m_pos;
            leave();
            return QJsonValue(array);
        }
        while (true) {
            const std::optional<QJsonValue> item = parseValue();
            if (!item) {
                return std::nullopt;
            }
            array.append(*item);
            skipWhitespace();
            const QChar next = atEnd() ? QChar() : m_text.at(m_pos++);
            if (next == u']') {
                leave();
                return QJsonValue(array);
            }
            if (next != u',') {
                fail(QStringLiteral("expected a comma or a closing bracket in a list"));
                return std::nullopt;
            }
        }
    }

    std::optional<QString> parseString() {
        ++m_pos;  // the opening quote
        QString out;
        while (!atEnd()) {
            const QChar ch = m_text.at(m_pos++);
            if (ch == u'"') {
                return out;
            }
            if (ch == u'\\') {
                if (!parseEscape(&out)) {
                    return std::nullopt;
                }
                continue;
            }
            if (ch.unicode() < kFirstPrintable) {
                fail(
                    QStringLiteral("text contains a raw control character; write it as an escape"));
                return std::nullopt;
            }
            out.append(ch);
        }
        fail(QStringLiteral("text is not closed by a double quote"));
        return std::nullopt;
    }

    bool parseEscape(QString* out) {
        if (atEnd()) {
            return fail(QStringLiteral("the text ends inside an escape"));
        }
        const QChar letter = m_text.at(m_pos++);
        if (letter == u'u') {
            return parseUnicodeEscape(out);
        }
        const qsizetype found = kEscapeLetters.indexOf(letter);
        if (found < 0) {
            return fail(QStringLiteral("\\%1 is not an escape JSON knows").arg(letter));
        }
        out->append(kEscapeMeanings.at(found));
        return true;
    }

    std::optional<char16_t> parseHex4() {
        if (m_pos + kHexDigitsPerEscape > m_text.size()) {
            fail(QStringLiteral("a \\u escape needs four hex digits"));
            return std::nullopt;
        }
        const QStringView digits = m_text.sliced(m_pos, kHexDigitsPerEscape);
        if (!std::ranges::all_of(digits, isHexDigit)) {
            fail(QStringLiteral("a \\u escape needs four hex digits"));
            return std::nullopt;
        }
        m_pos += kHexDigitsPerEscape;
        bool ok = false;
        const ushort code = digits.toUShort(&ok, kHexBase);
        Q_ASSERT(ok);
        return static_cast<char16_t>(code);
    }

    bool parseUnicodeEscape(QString* out) {
        const std::optional<char16_t> first = parseHex4();
        if (!first) {
            return false;
        }
        if (QChar::isLowSurrogate(*first)) {
            return fail(QStringLiteral("a \\u escape names half of a character on its own"));
        }
        if (!QChar::isHighSurrogate(*first)) {
            out->append(QChar(*first));
            return true;
        }
        const bool escape_follows = m_pos + 1 < m_text.size() && m_text.at(m_pos) == u'\\' &&
                                    m_text.at(m_pos + 1) == u'u';
        if (!escape_follows) {
            return fail(
                QStringLiteral("a \\u escape for the first half of a character has no "
                               "second half"));
        }
        m_pos += kEscapeLeadLength;
        const std::optional<char16_t> second = parseHex4();
        if (!second) {
            return false;
        }
        if (!QChar::isLowSurrogate(*second)) {
            return fail(
                QStringLiteral("a \\u escape for the first half of a character is "
                               "followed by something else"));
        }
        out->append(QChar(*first));
        out->append(QChar(*second));
        return true;
    }

    void skipDigits() {
        while (!atEnd() && isAsciiDigit(peek())) {
            ++m_pos;
        }
    }

    bool scanInteger() {
        if (peek() == u'-') {
            ++m_pos;
        }
        if (peek() == u'0') {
            ++m_pos;
            return true;
        }
        if (!isAsciiDigit(peek())) {
            return fail(QStringLiteral("a number needs a digit after its minus sign"));
        }
        skipDigits();
        return true;
    }

    /// The optional fraction and exponent. @p whole is cleared when either is present.
    bool scanFractionAndExponent(bool* whole) {
        if (peek() == u'.') {
            ++m_pos;
            *whole = false;
            if (!isAsciiDigit(peek())) {
                return fail(QStringLiteral("a decimal point must be followed by a digit"));
            }
            skipDigits();
        }
        if (peek() == u'e' || peek() == u'E') {
            ++m_pos;
            *whole = false;
            if (peek() == u'+' || peek() == u'-') {
                ++m_pos;
            }
            if (!isAsciiDigit(peek())) {
                return fail(QStringLiteral("an exponent must have digits"));
            }
            skipDigits();
        }
        return true;
    }

    std::optional<QJsonValue> parseNumber() {
        const qsizetype start = m_pos;
        bool whole = true;
        if (!scanInteger() || !scanFractionAndExponent(&whole)) {
            return std::nullopt;
        }
        const QStringView digits = m_text.sliced(start, m_pos - start);
        bool ok = false;
        const double value = digits.toDouble(&ok);
        if (!ok || !std::isfinite(value)) {
            fail(QStringLiteral("the number is too large"));
            return std::nullopt;
        }
        // Judged on the digits, not the double: 2^53 + 1 reads back as 2^53.
        bool exact = false;
        const qint64 integral = whole ? digits.toLongLong(&exact) : 0;
        if (whole &&
            (!exact || integral > kMaxExactWholeInteger || integral < -kMaxExactWholeInteger)) {
            fail(QStringLiteral("the whole number is too large to keep exactly"));
            return std::nullopt;
        }
        return QJsonValue(value);
    }

    std::optional<QJsonValue> parseLiteral() {
        const QStringView rest = m_text.sliced(m_pos);
        if (rest.startsWith(kTrue)) {
            m_pos += kTrue.size();
            return QJsonValue(true);
        }
        if (rest.startsWith(kFalse)) {
            m_pos += kFalse.size();
            return QJsonValue(false);
        }
        if (rest.startsWith(kNull)) {
            m_pos += kNull.size();
            return QJsonValue(QJsonValue::Null);
        }
        fail(
            QStringLiteral("expected a value (text, a number, a list, an object, true, false "
                           "or null)"));
        return std::nullopt;
    }

    void skipWhitespace() {
        while (!atEnd()) {
            const QChar ch = peek();
            if (ch != u' ' && ch != u'\t' && ch != u'\n' && ch != u'\r') {
                return;
            }
            ++m_pos;
        }
    }

    bool enter() {
        ++m_pos;  // the opening bracket or brace
        if (++m_depth > kFlowJsonMaxDepth) {
            return fail(QStringLiteral("nested more than %1 levels deep").arg(kFlowJsonMaxDepth));
        }
        return true;
    }

    void leave() { --m_depth; }

    [[nodiscard]] bool atEnd() const { return m_pos >= m_text.size(); }
    [[nodiscard]] QChar peek() const { return atEnd() ? QChar() : m_text.at(m_pos); }

    bool fail(const QString& why) {
        if (m_error.isEmpty()) {
            const qsizetype upto = std::min(m_pos, m_text.size());
            const QStringView before = m_text.first(upto);
            const qsizetype line = before.count(u'\n') + 1;
            const qsizetype column = upto - before.lastIndexOf(u'\n');
            m_error = QStringLiteral("not valid JSON at line %1, column %2: %3")
                          .arg(line)
                          .arg(column)
                          .arg(why);
        }
        return false;
    }

    QStringView m_text;
    qsizetype m_pos{0};
    int m_depth{0};
    QString m_error;
};

std::expected<QString, QString> decodeJsonText(const QByteArray& bytes) {
    if (bytes.size() > kFlowJsonMaxBytes) {
        return std::unexpected(QStringLiteral("the JSON text is %1 bytes; the limit is %2")
                                   .arg(bytes.size())
                                   .arg(kFlowJsonMaxBytes));
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    QString text = decoder.decode(bytes);
    if (decoder.hasError()) {
        return std::unexpected(QStringLiteral("the JSON text is not valid UTF-8"));
    }
    if (text.startsWith(QChar(kByteOrderMark))) {
        text.remove(0, 1);
    }
    return text;
}

// ======================================================================
// Canonical writer
// ======================================================================

QByteArray quoted(const QString& text) {
    const QByteArray utf8 = text.toUtf8();
    QByteArray out;
    out.reserve(utf8.size() + kQuoteCount);
    out += '"';
    for (const char byte : utf8) {
        switch (byte) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (byte >= 0 && byte < kFirstPrintable) {
                out += "\\u00";
                out += QByteArray::number(static_cast<int>(byte), kHexBase)
                           .rightJustified(kControlEscapeHexDigits, '0');
            } else {
                out += byte;
            }
        }
    }
    out += '"';
    return out;
}

QByteArray number(double value) {
    Q_ASSERT(std::isfinite(value));
    if (value == std::floor(value) && std::fabs(value) <= kMaxExactWhole) {
        return QByteArray::number(static_cast<qint64>(value));
    }
    return QByteArray::number(value, 'g', QLocale::FloatingPointShortest);
}

class CanonicalWriter {
public:
    explicit CanonicalWriter(const FlowKeyOrder& order) : m_order(&order) {}

    void value(const QJsonValue& item, const QString& context, int depth) {
        switch (item.type()) {
        case QJsonValue::Object:
            object(item.toObject(), context, depth);
            return;
        case QJsonValue::Array:
            array(item.toArray(), context, depth);
            return;
        case QJsonValue::String:
            m_out += quoted(item.toString());
            return;
        case QJsonValue::Double:
            m_out += number(item.toDouble());
            return;
        case QJsonValue::Bool:
            m_out += item.toBool() ? "true" : "false";
            return;
        default:
            m_out += "null";
        }
    }

    [[nodiscard]] QByteArray take() { return std::move(m_out); }

private:
    [[nodiscard]] QStringList orderedKeys(const QJsonObject& object, const QString& context) const {
        const QStringList listed = *m_order ? (*m_order)(context) : QStringList();
        QStringList keys;
        for (const QString& key : listed) {
            if (object.contains(key)) {
                keys.append(key);
            }
        }
        for (const QString& key : object.keys()) {
            if (!listed.contains(key)) {
                keys.append(key);
            }
        }
        return keys;
    }

    void object(const QJsonObject& item, const QString& context, int depth) {
        if (item.isEmpty()) {
            m_out += "{}";
            return;
        }
        m_out += '{';
        const QStringList keys = orderedKeys(item, context);
        for (qsizetype index = 0; index < keys.size(); ++index) {
            m_out += index == 0 ? "" : ",";
            newline(depth + 1);
            m_out += quoted(keys.at(index));
            m_out += ": ";
            value(item.value(keys.at(index)), context + u'/' + keys.at(index), depth + 1);
        }
        newline(depth);
        m_out += '}';
    }

    void array(const QJsonArray& item, const QString& context, int depth) {
        if (item.isEmpty()) {
            m_out += "[]";
            return;
        }
        m_out += '[';
        for (qsizetype index = 0; index < item.size(); ++index) {
            m_out += index == 0 ? "" : ",";
            newline(depth + 1);
            value(item.at(index), context, depth + 1);
        }
        newline(depth);
        m_out += ']';
    }

    void newline(int depth) {
        m_out += '\n';
        m_out += QByteArray(static_cast<qsizetype>(depth) * kCanonicalIndent, ' ');
    }

    const FlowKeyOrder* m_order{nullptr};
    QByteArray m_out;
};

}  // namespace

// ======================================================================
// FlowJson
// ======================================================================

std::expected<QJsonValue, QString> FlowJson::parse(const QByteArray& bytes) {
    const std::expected<QString, QString> text = decodeJsonText(bytes);
    if (!text) {
        return std::unexpected(text.error());
    }
    return StrictParser(*text).run();
}

std::expected<QJsonObject, QString> FlowJson::parseObject(const QByteArray& bytes) {
    const std::expected<QJsonValue, QString> value = parse(bytes);
    if (!value) {
        return std::unexpected(value.error());
    }
    if (!value->isObject()) {
        return std::unexpected(QStringLiteral("the JSON text is not an object"));
    }
    return value->toObject();
}

QByteArray FlowJson::canonical(const QJsonValue& value,
                               const QString& context,
                               const FlowKeyOrder& order) {
    CanonicalWriter writer(order);
    writer.value(value, context, 0);
    QByteArray out = writer.take();
    out += '\n';
    return out;
}

QByteArray FlowJson::line(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QString FlowJson::revisionOf(const QByteArray& bytes) {
    const QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    return QString::fromLatin1(digest.left(kFlowRevisionLength));
}

}  // namespace sak::flow
