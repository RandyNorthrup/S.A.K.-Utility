// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_call_id.cpp
/// @brief Tool-call ids rewritten into the form each wire accepts.
///
/// The expected values were computed with prior research's own call-id algorithm (MIT, same
/// owner, run under Node on 2026-11-16), so the port is checked against the program it
/// came from, not against itself. A rewrite that drifted would leave a moved chat's tool result
/// unpaired from its call, and the vendor would refuse the turn.

#include "sak/ai/ai_model_call_id.h"

#include <QtTest/QtTest>

using sak::ai::ModelCallIdFormat;

class AiModelCallIdTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void idsTheWireAcceptsPassThrough_data();
    void idsTheWireAcceptsPassThrough();
    void otherIdsAreRewrittenAsTheOriginalRewritesThem_data();
    void otherIdsAreRewrittenAsTheOriginalRewritesThem();
    void rewritingIsStableAndKeepsCallsApart();
};

void AiModelCallIdTests::idsTheWireAcceptsPassThrough_data() {
    QTest::addColumn<QString>("id");
    QTest::addColumn<ModelCallIdFormat>("format");
    QTest::newRow("anthropic") << QStringLiteral("toolu_01A") << ModelCallIdFormat::Anthropic;
    QTest::newRow("chat") << QStringLiteral("call_abc123") << ModelCallIdFormat::Chat;
    QTest::newRow("mistral") << QStringLiteral("TFgpitTpa") << ModelCallIdFormat::Mistral;
}

void AiModelCallIdTests::idsTheWireAcceptsPassThrough() {
    QFETCH(QString, id);
    QFETCH(ModelCallIdFormat, format);
    QCOMPARE(sak::ai::nativeCallId(id, format), id);
}

void AiModelCallIdTests::otherIdsAreRewrittenAsTheOriginalRewritesThem_data() {
    QTest::addColumn<QString>("id");
    QTest::addColumn<ModelCallIdFormat>("format");
    QTest::addColumn<QString>("expected");
    const QString punctuated = QStringLiteral("fc_68f.9:x");
    const QString long_id(70, QLatin1Char('x'));
    const QString non_ascii = QString::fromUtf8("caf\xC3\xA9-\xF0\x9F\x98\x80");
    QTest::newRow("mistral from chat id")
        << QStringLiteral("call_abc123") << ModelCallIdFormat::Mistral
        << QStringLiteral("UYE9c7pfw");
    QTest::newRow("anthropic punctuation")
        << punctuated << ModelCallIdFormat::Anthropic << QStringLiteral("fc_68f_9_x-b13765f6");
    QTest::newRow("chat punctuation")
        << punctuated << ModelCallIdFormat::Chat << QStringLiteral("chat-b13765f6");
    QTest::newRow("mistral punctuation")
        << punctuated << ModelCallIdFormat::Mistral << QStringLiteral("SkZ5EfDeF");
    QTest::newRow("mistral from anthropic id")
        << QStringLiteral("toolu_01A") << ModelCallIdFormat::Mistral << QStringLiteral("jNvfaHV7F");
    QTest::newRow("chat over 64") << long_id << ModelCallIdFormat::Chat
                                  << QStringLiteral("chat-77f3c97d");
    QTest::newRow("anthropic has no cap") << long_id << ModelCallIdFormat::Anthropic << long_id;
    QTest::newRow("mistral long") << long_id << ModelCallIdFormat::Mistral
                                  << QStringLiteral("V9DX6bCGC");
    // Non-ASCII: hashed by code point, replaced per UTF-16 unit (the emoji is two).
    QTest::newRow("anthropic non-ascii")
        << non_ascii << ModelCallIdFormat::Anthropic << QStringLiteral("caf_-__-9a158b39");
    QTest::newRow("chat non-ascii")
        << non_ascii << ModelCallIdFormat::Chat << QStringLiteral("chat-9a158b39");
    QTest::newRow("mistral non-ascii")
        << non_ascii << ModelCallIdFormat::Mistral << QStringLiteral("HxQopCwOo");
}

void AiModelCallIdTests::otherIdsAreRewrittenAsTheOriginalRewritesThem() {
    QFETCH(QString, id);
    QFETCH(ModelCallIdFormat, format);
    QFETCH(QString, expected);
    QCOMPARE(sak::ai::nativeCallId(id, format), expected);
}

void AiModelCallIdTests::rewritingIsStableAndKeepsCallsApart() {
    const QString a = QStringLiteral("fc_one.1");
    const QString b = QStringLiteral("fc_one.2");
    for (const auto format :
         {ModelCallIdFormat::Anthropic, ModelCallIdFormat::Chat, ModelCallIdFormat::Mistral}) {
        QCOMPARE(sak::ai::nativeCallId(a, format), sak::ai::nativeCallId(a, format));
        QVERIFY(sak::ai::nativeCallId(a, format) != sak::ai::nativeCallId(b, format));
    }
}

QTEST_GUILESS_MAIN(AiModelCallIdTests)
#include "test_ai_model_call_id.moc"
