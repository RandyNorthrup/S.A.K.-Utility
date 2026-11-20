// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_json.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using sak::flow::FlowJson;

namespace {

template <typename Expected>
QString errorText(const Expected& value) {
    return value ? QString() : value.error();
}

}  // namespace

class FlowJsonTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void parsesNestedValues();
    void refusesDuplicateKey();
    void refusesDuplicateKeyInNestedObject();
    void refusesTrailingText();
    void refusesInvalidUtf8();
    void dropsByteOrderMark();
    void refusesDeepNesting();
    void refusesInexactWholeNumber();
    void refusesRawControlCharacter();
    void decodesEscapesAndSurrogatePairs();
    void refusesLoneSurrogateEscape();
    void refusesBadLiteralsAndNumbers();
    void errorNamesLineAndColumn();
    void canonicalOrdersKeysByContext();
    void canonicalEscapesAndKeepsNonAscii();
    void canonicalRoundTripsToSameBytes();
    void revisionIsSixteenHexDigits();
};

void FlowJsonTests::parsesNestedValues() {
    const auto value = FlowJson::parse(R"({"a": [1, 2.5, true, false, null, "x"], "b": {}})");
    QVERIFY2(value.has_value(), qPrintable(errorText(value)));
    const QJsonObject object = value->toObject();
    QCOMPARE(object.value(QStringLiteral("a")).toArray().size(), 6);
    QCOMPARE(object.value(QStringLiteral("a")).toArray().at(1).toDouble(), 2.5);
    QVERIFY(object.value(QStringLiteral("b")).isObject());
}

void FlowJsonTests::refusesDuplicateKey() {
    // QJsonDocument would keep the second value; a typo'd duplicate must never pass silently.
    const auto value = FlowJson::parse(R"({"condition": "a", "condition": "b"})");
    QVERIFY(!value.has_value());
    QVERIFY2(value.error().contains(QStringLiteral("appears twice")), qPrintable(value.error()));
}

void FlowJsonTests::refusesDuplicateKeyInNestedObject() {
    const auto value = FlowJson::parse(R"({"nodes": [{"id": "a", "id": "b"}]})");
    QVERIFY(!value.has_value());
    QVERIFY(value.error().contains(QStringLiteral("\"id\"")));
}

void FlowJsonTests::refusesTrailingText() {
    QVERIFY(!FlowJson::parse(R"({"a": 1} {"b": 2})").has_value());
    QVERIFY(!FlowJson::parse(R"({"a": 1,})").has_value());
    QVERIFY(!FlowJson::parse(R"([1, 2,])").has_value());
}

void FlowJsonTests::refusesInvalidUtf8() {
    const auto value = FlowJson::parse(QByteArray("{\"a\": \"\xC3\x28\"}"));
    QVERIFY(!value.has_value());
    QVERIFY(value.error().contains(QStringLiteral("UTF-8")));
}

void FlowJsonTests::dropsByteOrderMark() {
    const auto value = FlowJson::parse(QByteArray("\xEF\xBB\xBF{\"a\": 1}"));
    QVERIFY2(value.has_value(), qPrintable(errorText(value)));
    QCOMPARE(value->toObject().value(QStringLiteral("a")).toInt(), 1);
}

void FlowJsonTests::refusesDeepNesting() {
    const QByteArray deep = QByteArray(sak::flow::kFlowJsonMaxDepth + 1, '[') +
                            QByteArray(sak::flow::kFlowJsonMaxDepth + 1, ']');
    const auto value = FlowJson::parse(deep);
    QVERIFY(!value.has_value());
    QVERIFY(value.error().contains(QStringLiteral("levels deep")));
    const QByteArray allowed = QByteArray(sak::flow::kFlowJsonMaxDepth, '[') +
                               QByteArray(sak::flow::kFlowJsonMaxDepth, ']');
    QVERIFY(FlowJson::parse(allowed).has_value());
}

void FlowJsonTests::refusesInexactWholeNumber() {
    QVERIFY(FlowJson::parse("[9007199254740992]").has_value());
    const auto value = FlowJson::parse("[9007199254740993]");
    QVERIFY(!value.has_value());
    QVERIFY(value.error().contains(QStringLiteral("too large to keep exactly")));
    QVERIFY(!FlowJson::parse("[1e400]").has_value());
}

void FlowJsonTests::refusesRawControlCharacter() {
    QVERIFY(!FlowJson::parse(QByteArray("[\"a\tb\"]")).has_value());
    QVERIFY(FlowJson::parse(QByteArray("[\"a\\tb\"]")).has_value());
}

void FlowJsonTests::decodesEscapesAndSurrogatePairs() {
    const auto value = FlowJson::parse(R"(["\"\\\/\b\f\n\r\t", "\u00e9\ud83d\ude00"])");
    QVERIFY2(value.has_value(), qPrintable(errorText(value)));
    QCOMPARE(value->toArray().at(0).toString(), QStringLiteral("\"\\/\b\f\n\r\t"));
    QCOMPARE(value->toArray().at(1).toString(), QString::fromUtf8("\xC3\xA9\xF0\x9F\x98\x80"));
}

void FlowJsonTests::refusesLoneSurrogateEscape() {
    QVERIFY(!FlowJson::parse(R"(["\ud83d"])").has_value());
    QVERIFY(!FlowJson::parse(R"(["\ude00"])").has_value());
    QVERIFY(!FlowJson::parse(R"(["\ud83dx"])").has_value());
    QVERIFY(!FlowJson::parse(R"(["\u12g4"])").has_value());
}

void FlowJsonTests::refusesBadLiteralsAndNumbers() {
    for (const char* bad : {"[NaN]",
                            "[Infinity]",
                            "[01]",
                            "[1.]",
                            "[-]",
                            "[1e]",
                            "[tru]",
                            "['a']",
                            "[\"\\x\"]",
                            "{a: 1}",
                            ""}) {
        QVERIFY2(!FlowJson::parse(QByteArray(bad)).has_value(), bad);
    }
    QVERIFY(FlowJson::parse("[-0.5e-3, 0, 12E+2]").has_value());
}

void FlowJsonTests::errorNamesLineAndColumn() {
    const auto value = FlowJson::parse("{\n  \"a\": 1,\n  \"a\": 2\n}");
    QVERIFY(!value.has_value());
    QVERIFY2(value.error().contains(QStringLiteral("line 3")), qPrintable(value.error()));
}

void FlowJsonTests::canonicalOrdersKeysByContext() {
    const QJsonObject object{
        {QStringLiteral("zeta"), 1},
        {QStringLiteral("name"), QStringLiteral("n")},
        {QStringLiteral("items"),
         QJsonArray{QJsonObject{{QStringLiteral("b"), 1}, {QStringLiteral("a"), 2}}}}};
    const auto order = [](const QString& context) {
        if (context == QLatin1String("doc")) {
            return QStringList{QStringLiteral("name"), QStringLiteral("items")};
        }
        if (context == QLatin1String("doc/items")) {
            return QStringList{QStringLiteral("b"), QStringLiteral("a")};
        }
        return QStringList();
    };
    const QByteArray expected =
        "{\n \"name\": \"n\",\n \"items\": [\n  {\n   \"b\": 1,\n   \"a\": 2\n  }\n ],\n"
        " \"zeta\": 1\n}\n";
    QCOMPARE(FlowJson::canonical(object, QStringLiteral("doc"), order), expected);
}

void FlowJsonTests::canonicalEscapesAndKeepsNonAscii() {
    const QJsonObject object{{QStringLiteral("t"), QString::fromUtf8("a\"b\\c\nd\x01\xC3\xA9")},
                             {QStringLiteral("e"), QJsonArray()},
                             {QStringLiteral("n"), 2.5}};
    const QByteArray expected =
        "{\n \"e\": [],\n \"n\": 2.5,\n \"t\": \"a\\\"b\\\\c\\nd\\u0001"
        "\xC3\xA9\"\n}\n";
    QCOMPARE(FlowJson::canonical(object, {}, {}), expected);
}

void FlowJsonTests::canonicalRoundTripsToSameBytes() {
    const QByteArray text = R"({"b": [1, {"y": "\u00e9", "x": -3}], "a": "z"})";
    const auto first = FlowJson::parse(text);
    QVERIFY(first.has_value());
    const QByteArray once = FlowJson::canonical(*first, {}, {});
    const auto second = FlowJson::parse(once);
    QVERIFY(second.has_value());
    QCOMPARE(FlowJson::canonical(*second, {}, {}), once);
}

void FlowJsonTests::revisionIsSixteenHexDigits() {
    const QString rev = FlowJson::revisionOf("abc");
    QCOMPARE(rev.size(), sak::flow::kFlowRevisionLength);
    // SHA-256("abc") starts ba7816bf8f01cfea.
    QCOMPARE(rev, QStringLiteral("ba7816bf8f01cfea"));
    QVERIFY(FlowJson::revisionOf("abd") != rev);
}

QTEST_GUILESS_MAIN(FlowJsonTests)
#include "test_flow_json.moc"
