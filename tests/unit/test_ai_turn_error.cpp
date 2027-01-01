// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_turn_error.cpp
/// @brief The errorKind of a failed turn, from ModelClient's failure as data: each stage and
/// transport outcome, the HTTP statuses, the quota flag and the context-overflow codes; the wire
/// names round-trip; every kind has its own sentence; only auth touches the key state; and the
/// host actions offered.

#include "sak/ai/agent/ai_turn_error.h"
#include "sak/ai/ai_model_transport.h"

#include <QSet>
#include <QtTest/QtTest>

#include <array>

using namespace sak::ai;

namespace {

ModelRequestFailure http(int status, bool quota = false, const char* code = "") {
    ModelRequestFailure failure;
    failure.stage = ModelRequestFailureStage::Transport;
    failure.outcome = ModelTransportOutcome::HttpError;
    failure.http_status = status;
    failure.quota = quota;
    failure.envelope.code = QLatin1String(code);
    failure.message = QStringLiteral("The model vendor answered HTTP %1").arg(status);
    return failure;
}

ModelRequestFailure transport(ModelTransportOutcome outcome) {
    ModelRequestFailure failure;
    failure.stage = ModelRequestFailureStage::Transport;
    failure.outcome = outcome;
    return failure;
}

ModelRequestFailure staged(ModelRequestFailureStage stage) {
    ModelRequestFailure failure;
    failure.stage = stage;
    return failure;
}

constexpr std::array kAllKinds{AiTurnErrorKind::Auth,
                               AiTurnErrorKind::Quota,
                               AiTurnErrorKind::RateLimited,
                               AiTurnErrorKind::Server,
                               AiTurnErrorKind::ContextOverflow,
                               AiTurnErrorKind::SpendCap,
                               AiTurnErrorKind::Stalled};

}  // namespace

class TestAiTurnError : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void httpStatusesMapToTheirKinds();
    void geminiQuotaBodiesMapToTheirKinds();
    void transportOutcomesMapToTheirKinds();
    void stagesMapToTheirKinds();
    void namesRoundTripAndSentencesAreDistinct();
    void onlyAuthTouchesTheKeyState();
    void actionsAreOfferedForAuthTheCapAndAnOverflow();
    void reasonLeadsWithTheSentenceAndIsRedacted();
};

void TestAiTurnError::httpStatusesMapToTheirKinds() {
    using Kind = AiTurnErrorKind;
    QCOMPARE(aiTurnErrorKindFor(http(401)), std::optional(Kind::Auth));
    QCOMPARE(aiTurnErrorKindFor(http(403)), std::optional(Kind::Auth));
    QCOMPARE(aiTurnErrorKindFor(http(402)), std::optional(Kind::Quota));
    QCOMPARE(aiTurnErrorKindFor(http(429, true)), std::optional(Kind::Quota));
    QCOMPARE(aiTurnErrorKindFor(http(429)), std::optional(Kind::RateLimited));
    QCOMPARE(aiTurnErrorKindFor(http(413)), std::optional(Kind::ContextOverflow));
    QCOMPARE(aiTurnErrorKindFor(http(400, false, "context_length_exceeded")),
             std::optional(Kind::ContextOverflow));
    QCOMPARE(aiTurnErrorKindFor(http(500)), std::optional(Kind::Server));
    QCOMPARE(aiTurnErrorKindFor(http(503)), std::optional(Kind::Server));
    // A plain 400 or 404 is none of the kinds: the failure keeps its own words.
    QVERIFY(!aiTurnErrorKindFor(http(400)).has_value());
    QVERIFY(!aiTurnErrorKindFor(http(404)).has_value());
}

// Gemini's daily cap is the plan's limit; its per-minute limit, worded "Quota exceeded" too, is
// a rate limit (the transport's quota flag from the body's QuotaFailure).
void TestAiTurnError::geminiQuotaBodiesMapToTheirKinds() {
    const auto body = [](const char* quota_id) {
        return QByteArray(
                   "{\"error\":{\"code\":429,\"status\":\"RESOURCE_EXHAUSTED\","
                   "\"message\":\"Quota exceeded for metric: generate_content_free_tier_requests\","
                   "\"details\":[{\"@type\":\"type.googleapis.com/google.rpc.QuotaFailure\","
                   "\"violations\":[{\"quotaId\":\"") +
               quota_id + "\"}]}]}}";
    };
    const bool daily = ModelTransport::isQuotaAnswer(
        body("GenerateRequestsPerDayPerProjectPerModel-FreeTier"), {});
    const bool minute = ModelTransport::isQuotaAnswer(
        body("GenerateRequestsPerMinutePerProjectPerModel-FreeTier"), {});
    QCOMPARE(aiTurnErrorKindFor(http(429, daily)), std::optional(AiTurnErrorKind::Quota));
    QCOMPARE(aiTurnErrorKindFor(http(429, minute)), std::optional(AiTurnErrorKind::RateLimited));
}

void TestAiTurnError::transportOutcomesMapToTheirKinds() {
    using Outcome = ModelTransportOutcome;
    QCOMPARE(aiTurnErrorKindFor(transport(Outcome::IdleTimedOut)),
             std::optional(AiTurnErrorKind::Stalled));
    for (const Outcome outcome : {Outcome::NetworkError,
                                  Outcome::TimedOut,
                                  Outcome::BodyTooLarge,
                                  Outcome::StreamRefused}) {
        QCOMPARE(aiTurnErrorKindFor(transport(outcome)), std::optional(AiTurnErrorKind::Server));
    }
    QVERIFY(!aiTurnErrorKindFor(transport(Outcome::Refused)).has_value());
}

void TestAiTurnError::stagesMapToTheirKinds() {
    using Stage = ModelRequestFailureStage;
    QCOMPARE(aiTurnErrorKindFor(staged(Stage::Credential)), std::optional(AiTurnErrorKind::Auth));
    QCOMPARE(aiTurnErrorKindFor(staged(Stage::SpendCap)), std::optional(AiTurnErrorKind::SpendCap));
    QCOMPARE(aiTurnErrorKindFor(staged(Stage::Response)), std::optional(AiTurnErrorKind::Server));
    QVERIFY(!aiTurnErrorKindFor(staged(Stage::Route)).has_value());
    QVERIFY(!aiTurnErrorKindFor(staged(Stage::Busy)).has_value());
}

void TestAiTurnError::namesRoundTripAndSentencesAreDistinct() {
    const QStringList expected{QStringLiteral("auth"),
                               QStringLiteral("quota"),
                               QStringLiteral("rate_limited"),
                               QStringLiteral("server"),
                               QStringLiteral("context_overflow"),
                               QStringLiteral("spend_cap"),
                               QStringLiteral("stalled")};
    QSet<QString> sentences;
    for (std::size_t index = 0; index < kAllKinds.size(); ++index) {
        const AiTurnErrorKind kind = kAllKinds.at(index);
        QCOMPARE(QString(aiTurnErrorKindName(kind)), expected.at(static_cast<qsizetype>(index)));
        QCOMPARE(aiTurnErrorKindFromName(expected.at(static_cast<qsizetype>(index))),
                 std::optional(kind));
        sentences.insert(aiTurnErrorSentence(kind));
    }
    QCOMPARE(sentences.size(), qsizetype{7});
    QVERIFY(!aiTurnErrorKindFromName(u"model_api_error").has_value());
}

void TestAiTurnError::onlyAuthTouchesTheKeyState() {
    for (const AiTurnErrorKind kind : kAllKinds) {
        QCOMPARE(aiTurnErrorTouchesKeyState(kind), kind == AiTurnErrorKind::Auth);
    }
}

void TestAiTurnError::actionsAreOfferedForAuthTheCapAndAnOverflow() {
    for (const AiTurnErrorKind kind : kAllKinds) {
        const auto action = aiTurnErrorAction(kind);
        if (kind == AiTurnErrorKind::Auth) {
            QCOMPARE(action, std::optional(AiSessionAction::OpenProviders));
        } else if (kind == AiTurnErrorKind::SpendCap) {
            QCOMPARE(action, std::optional(AiSessionAction::RaiseSpendCap));
        } else if (kind == AiTurnErrorKind::ContextOverflow) {
            // H7: compacting is what lets an overflowing chat go on (D16).
            QCOMPARE(action, std::optional(AiSessionAction::Compact));
        } else {
            QVERIFY(!action.has_value());
        }
    }
}

void TestAiTurnError::reasonLeadsWithTheSentenceAndIsRedacted() {
    ModelRequestFailure failure = http(500);
    // A vendor message that echoes a key-shaped value (built from parts for the secret scan).
    failure.message = QStringLiteral("boom ") + QStringLiteral("sk") + QLatin1Char('-') +
                      QStringLiteral("proj-") + QString(40, QLatin1Char('a'));
    const AiTurnFailure turn = aiTurnFailureFor(failure);
    QCOMPARE(turn.kind, std::optional(AiTurnErrorKind::Server));
    QVERIFY(turn.reason.startsWith(aiTurnErrorSentence(AiTurnErrorKind::Server)));
    QVERIFY(!turn.reason.contains(QString(40, QLatin1Char('a'))));
    // No kind: the failure's own words alone.
    ModelRequestFailure route = staged(ModelRequestFailureStage::Route);
    route.message = QStringLiteral("The model is empty");
    QCOMPARE(aiTurnFailureFor(route).reason, QStringLiteral("The model is empty"));
}

QTEST_GUILESS_MAIN(TestAiTurnError)
#include "test_ai_turn_error.moc"
