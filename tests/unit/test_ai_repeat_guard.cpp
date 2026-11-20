// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_repeat_guard.cpp
/// @brief AiRepeatGuard: the canonical key ignores key order and whitespace; the guard refuses
/// only after kAiRepeatGuardThreshold consecutive identical results of one call; a different
/// result, a different call or a reset starts over.

#include "sak/ai/agent/ai_repeat_guard.h"
#include "sak/ai/ai_harness_constants.h"

#include <QtTest/QtTest>

using sak::ai::AiRepeatGuard;
using sak::ai::aiToolRepeatKey;
using sak::ai::OpenAIFunctionCall;

namespace {

OpenAIFunctionCall call(const char* arguments, const char* name = "inventory") {
    return {QStringLiteral("c"), QLatin1String(name), QLatin1String(arguments)};
}

}  // namespace

class TestAiRepeatGuard : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void keyIgnoresKeyOrderAndWhitespace();
    void refusesAfterTheThresholdOfIdenticalResults();
    void aChangedResultOrCallStartsOver();
    void resetForgets();
};

void TestAiRepeatGuard::keyIgnoresKeyOrderAndWhitespace() {
    QCOMPARE(aiToolRepeatKey(call(R"({"b":1,"a":[2,3]})")),
             aiToolRepeatKey(call(R"({ "a" : [2, 3], "b" : 1 })")));
    QVERIFY(aiToolRepeatKey(call(R"({"a":1})")) != aiToolRepeatKey(call(R"({"a":2})")));
    QVERIFY(aiToolRepeatKey(call(R"({"a":1})")) !=
            aiToolRepeatKey(call(R"({"a":1})", "run_powershell")));
    // Arguments that are not JSON are compared as written.
    QCOMPARE(aiToolRepeatKey(call("not json")), aiToolRepeatKey(call("not json")));
}

void TestAiRepeatGuard::refusesAfterTheThresholdOfIdenticalResults() {
    AiRepeatGuard guard;
    const OpenAIFunctionCall same = call(R"({"disk":0})");
    for (int run = 0; run < sak::ai::kAiRepeatGuardThreshold; ++run) {
        QVERIFY(!guard.refusalFor(same).has_value());
        guard.observe(same, QStringLiteral("{\"free\":10}"));
    }
    const auto refusal = guard.refusalFor(same);
    QVERIFY(refusal.has_value());
    QVERIFY(refusal->startsWith(QStringLiteral("refused:")));
    // Another call is not refused.
    QVERIFY(!guard.refusalFor(call(R"({"disk":1})")).has_value());
}

void TestAiRepeatGuard::aChangedResultOrCallStartsOver() {
    AiRepeatGuard guard;
    const OpenAIFunctionCall same = call(R"({"disk":0})");
    guard.observe(same, QStringLiteral("one"));
    guard.observe(same, QStringLiteral("one"));
    guard.observe(same, QStringLiteral("two"));  // the answer changed
    guard.observe(same, QStringLiteral("two"));
    QVERIFY(!guard.refusalFor(same).has_value());
    guard.observe(call(R"({"disk":1})"), QStringLiteral("two"));  // another call in between
    guard.observe(same, QStringLiteral("two"));
    guard.observe(same, QStringLiteral("two"));
    QVERIFY(!guard.refusalFor(same).has_value());
}

void TestAiRepeatGuard::resetForgets() {
    AiRepeatGuard guard;
    const OpenAIFunctionCall same = call("{}");
    for (int run = 0; run < sak::ai::kAiRepeatGuardThreshold; ++run) {
        guard.observe(same, QStringLiteral("x"));
    }
    QVERIFY(guard.refusalFor(same).has_value());
    guard.reset();
    QVERIFY(!guard.refusalFor(same).has_value());
}

QTEST_GUILESS_MAIN(TestAiRepeatGuard)
#include "test_ai_repeat_guard.moc"
