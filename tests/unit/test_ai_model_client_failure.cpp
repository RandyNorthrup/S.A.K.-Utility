// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_client_failure.cpp
/// @brief ModelClient's failures as data and its retries, against a loopback vendor.
///
/// The turn engine names a failed turn's errorKind from requestFailedDetail(), never from the
/// message's words, and shows a retry from requestRetrying(). Each case here is one stage of
/// ModelRequestFailure (busy, route, credential, spend cap, transport, response) with what that
/// stage carries (the outcome, the HTTP status, the envelope, the quota flag), that every
/// requestFailed() has exactly one detail with the same message, and that the transport's retries
/// reach the client's signal.

#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_client.h"

#include "../support/loopback_model_vendor.h"

#include <QtTest/QtTest>

#include <memory>
#include <optional>
#include <string>

using sak::ai::ModelClient;
using sak::ai::ModelRequestFailure;
using sak::ai::ModelRequestFailureStage;
using sak::ai::ModelTransportOutcome;

namespace {

constexpr int kWaitMs = 15'000;

struct Outcome {
    QStringList messages;
    QList<ModelRequestFailure> details;
    QList<int> retry_attempts;
    QList<qint64> retry_delays;
    bool answered{false};
};

sak::ai::OpenAIResponseRequest loopRequest() {
    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = sak::test::kLoopVendor;
    request.model = sak::test::kLoopToolModel;
    request.input = QStringLiteral("hello");
    return request;
}

/// Runs @p request through @p client to its end and records every failure and retry signal.
Outcome run(ModelClient& client, const sak::ai::OpenAIResponseRequest& request) {
    Outcome out;
    QObject scope;
    QObject::connect(&client, &ModelClient::requestFailed, &scope, [&out](const QString& message) {
        out.messages.append(message);
    });
    QObject::connect(&client,
                     &ModelClient::requestFailedDetail,
                     &scope,
                     [&out](const ModelRequestFailure& failure) { out.details.append(failure); });
    QObject::connect(
        &client,
        &ModelClient::requestRetrying,
        &scope,
        [&out](int attempt, int /*max_attempts*/, qint64 delay_ms, const QString& /*reason*/) {
            out.retry_attempts.append(attempt);
            out.retry_delays.append(delay_ms);
        });
    QObject::connect(&client,
                     &ModelClient::responseReady,
                     &scope,
                     [&out](const sak::ai::OpenAIResponseResult&) { out.answered = true; });
    client.createResponse(request);
    (void)QTest::qWaitFor([&client]() { return !client.isBusy(); }, kWaitMs);
    return out;
}

/// The one failure @p out saw, checked to match its requestFailed() message.
std::optional<ModelRequestFailure> onlyFailure(const Outcome& out) {
    if (out.details.size() != 1 || out.messages.size() != 1 ||
        out.details.front().message != out.messages.front()) {
        return std::nullopt;
    }
    return out.details.front();
}

/// Runs one request against a server that answers @p reply once.
Outcome runAgainst(const sak::test::LoopbackHttpReply& reply) {
    sak::test::ScriptedLoopbackHttpServer server({reply});
    const auto vendors = sak::test::loopbackVendors(server.origin());
    if (!vendors) {
        return {};
    }
    ModelClient client(sak::test::loopCredentials(), &*vendors);
    return run(client, loopRequest());
}

}  // namespace

class AiModelClientFailureTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void unauthorisedAnswerIsATransportFailureWithItsStatus();
    void serverErrorKeepsItsStatusAndEnvelope();
    void quotaAnswerIsFlagged();
    void rateLimitIsNotQuota();
    void unknownVendorIsARouteFailure();
    void missingKeyIsACredentialFailure();
    void spendCapRefusalIsItsOwnStage();
    void brokenAnswerIsAResponseFailure();
    void secondRequestWhileBusyIsABusyFailure();
    void retriesReachTheClient();
    void successReportsNoFailure();
    void aReplyCutAtItsLimit_isRefusedUnlessTheCallerOptsIn();
};

void AiModelClientFailureTests::unauthorisedAnswerIsATransportFailureWithItsStatus() {
    const Outcome out = runAgainst(sak::test::jsonReply(
        401,
        R"({"error":{"type":"invalid_request_error","code":"invalid_api_key","message":"no"}})"));
    const auto failure = onlyFailure(out);
    QVERIFY(failure.has_value());
    QCOMPARE(failure->stage, ModelRequestFailureStage::Transport);
    QCOMPARE(failure->outcome, ModelTransportOutcome::HttpError);
    QCOMPARE(failure->http_status, 401);
    QCOMPARE(failure->envelope.code, QStringLiteral("invalid_api_key"));
    QVERIFY(!failure->quota);
}

void AiModelClientFailureTests::serverErrorKeepsItsStatusAndEnvelope() {
    const Outcome out = runAgainst(
        sak::test::jsonReply(500, R"({"error":{"type":"server_error","message":"boom"}})"));
    const auto failure = onlyFailure(out);
    QVERIFY(failure.has_value());
    QCOMPARE(failure->stage, ModelRequestFailureStage::Transport);
    QCOMPARE(failure->http_status, 500);
    QCOMPARE(failure->envelope.type, QStringLiteral("server_error"));
    QVERIFY(!failure->quota);
}

void AiModelClientFailureTests::quotaAnswerIsFlagged() {
    const Outcome out = runAgainst(sak::test::jsonReply(
        429,
        R"({"error":{"type":"insufficient_quota","code":"insufficient_quota","message":"out"}})"));
    const auto failure = onlyFailure(out);
    QVERIFY(failure.has_value());
    QCOMPARE(failure->http_status, 429);
    QVERIFY(failure->quota);
}

void AiModelClientFailureTests::rateLimitIsNotQuota() {
    const Outcome out = runAgainst(sak::test::jsonReply(
        429, R"({"error":{"type":"rate_limit_exceeded","message":"slow down"}})"));
    const auto failure = onlyFailure(out);
    QVERIFY(failure.has_value());
    QCOMPARE(failure->http_status, 429);
    QVERIFY(!failure->quota);
}

void AiModelClientFailureTests::unknownVendorIsARouteFailure() {
    sak::test::ScriptedLoopbackHttpServer server(std::vector<sak::test::LoopbackHttpReply>{});
    const auto vendors = sak::test::loopbackVendors(server.origin());
    QVERIFY(vendors);
    ModelClient client(sak::test::loopCredentials(), &*vendors);
    sak::ai::OpenAIResponseRequest request = loopRequest();
    request.vendor_id = QStringLiteral("nowhere");
    const auto failure = onlyFailure(run(client, request));
    QVERIFY(failure.has_value());
    QCOMPARE(failure->stage, ModelRequestFailureStage::Route);
    QCOMPARE(failure->http_status, 0);
    QVERIFY(server.requests().empty());
}

void AiModelClientFailureTests::missingKeyIsACredentialFailure() {
    sak::test::ScriptedLoopbackHttpServer server(std::vector<sak::test::LoopbackHttpReply>{});
    const auto vendors = sak::test::loopbackVendors(server.origin());
    QVERIFY(vendors);
    ModelClient client(std::make_shared<sak::ai::ModelCredentialSource>(), &*vendors);
    const auto failure = onlyFailure(run(client, loopRequest()));
    QVERIFY(failure.has_value());
    QCOMPARE(failure->stage, ModelRequestFailureStage::Credential);
    QVERIFY(server.requests().empty());
}

void AiModelClientFailureTests::spendCapRefusalIsItsOwnStage() {
    sak::test::ScriptedLoopbackHttpServer server(std::vector<sak::test::LoopbackHttpReply>{});
    const QJsonObject prices{{sak::test::kLoopToolModel,
                              QJsonObject{{QStringLiteral("input"), QStringLiteral("1.00")},
                                          {QStringLiteral("output"), QStringLiteral("2.00")}}}};
    const auto vendors =
        sak::test::loopbackVendors(server.origin(),
                                   true,
                                   sak::test::kLoopVendor,
                                   QJsonObject{{QStringLiteral("prices_per_million_usd"), prices}});
    QVERIFY(vendors);
    ModelClient client(sak::test::loopCredentials(), &*vendors);
    // $0.000001: no request of this model fits.
    client.setSpendLedger(std::make_shared<sak::ai::ChatSpendLedger>(sak::ai::PicoUsd{1'000'000}));
    const auto failure = onlyFailure(run(client, loopRequest()));
    QVERIFY(failure.has_value());
    QCOMPARE(failure->stage, ModelRequestFailureStage::SpendCap);
    QVERIFY(server.requests().empty());
}

void AiModelClientFailureTests::brokenAnswerIsAResponseFailure() {
    // A stream that ends without its terminal event does not decode as a complete response.
    const Outcome out = runAgainst(sak::test::sseReply({sak::test::deltaEvent("half an answer")}));
    const auto failure = onlyFailure(out);
    QVERIFY(failure.has_value());
    QCOMPARE(failure->stage, ModelRequestFailureStage::Response);
    QVERIFY(!out.answered);
}

void AiModelClientFailureTests::secondRequestWhileBusyIsABusyFailure() {
    constexpr int kHoldMs = 1500;
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({sak::test::completedEvent("late")}, kHoldMs)});
    const auto vendors = sak::test::loopbackVendors(server.origin());
    QVERIFY(vendors);
    ModelClient client(sak::test::loopCredentials(), &*vendors);
    QList<ModelRequestFailure> details;
    QObject::connect(&client,
                     &ModelClient::requestFailedDetail,
                     [&details](const ModelRequestFailure& failure) { details.append(failure); });
    client.createResponse(loopRequest());
    client.createResponse(loopRequest());
    QCOMPARE(details.size(), 1);
    QCOMPARE(details.front().stage, ModelRequestFailureStage::Busy);
    client.cancel();
}

void AiModelClientFailureTests::retriesReachTheClient() {
    const std::string busy = R"({"error":{"type":"server_error","message":"busy"}})";
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::jsonReply(503, busy), sak::test::sseReply({sak::test::completedEvent("ok")})});
    const auto vendors = sak::test::loopbackVendors(
        server.origin(),
        true,
        sak::test::kLoopVendor,
        QJsonObject{{QStringLiteral("quirks"),
                     QJsonObject{{QStringLiteral("retry_statuses"), QJsonArray{503}},
                                 {QStringLiteral("max_retries"), 1}}}});
    QVERIFY(vendors);
    ModelClient client(sak::test::loopCredentials(), &*vendors);
    const Outcome out = run(client, loopRequest());
    QVERIFY(out.answered);
    QVERIFY(out.details.isEmpty());
    QCOMPARE(out.retry_attempts, QList<int>{2});
    QCOMPARE(out.retry_delays.size(), 1);
    QVERIFY(out.retry_delays.front() > 0);
}

void AiModelClientFailureTests::successReportsNoFailure() {
    const Outcome out = runAgainst(sak::test::sseReply({sak::test::completedEvent("fine")}));
    QVERIFY(out.answered);
    QVERIFY(out.details.isEmpty());
    QVERIFY(out.messages.isEmpty());
    QVERIFY(out.retry_attempts.isEmpty());
}

// Every caller but the turn engine keeps the refusal of a reply cut short at its output limit; the
// engine's opt-in (OpenAIResponseRequest::accept_output_limited) reaches the wire's assembler.
void AiModelClientFailureTests::aReplyCutAtItsLimit_isRefusedUnlessTheCallerOptsIn() {
    const std::string cut = sak::test::sseData(
        R"({"type":"response.incomplete","response":{"id":"resp_cut","status":"incomplete",)"
        R"("incomplete_details":{"reason":"max_output_tokens"},"output":[)" +
        sak::test::messageItem("half an answer") +
        R"(],"usage":{"input_tokens":3,"output_tokens":2,"total_tokens":5}}})");
    const Outcome old_caller = runAgainst(sak::test::sseReply({cut}));
    const auto failure = onlyFailure(old_caller);
    QVERIFY(failure.has_value());
    QCOMPARE(failure->stage, ModelRequestFailureStage::Response);
    QVERIFY(!old_caller.answered);

    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({cut}), sak::test::sseReply({cut})});
    const auto vendors = sak::test::loopbackVendors(server.origin());
    QVERIFY(vendors);
    ModelClient client(sak::test::loopCredentials(), &*vendors);
    std::optional<sak::ai::OpenAIResponseResult> answer;
    QObject::connect(&client,
                     &ModelClient::responseReady,
                     [&answer](const sak::ai::OpenAIResponseResult& result) { answer = result; });
    sak::ai::OpenAIResponseRequest request = loopRequest();
    request.accept_output_limited = true;
    const Outcome engine = run(client, request);
    QVERIFY(engine.details.isEmpty());
    QVERIFY(answer.has_value());
    QVERIFY(answer->output_limited);
    QCOMPARE(answer->output_text, QStringLiteral("half an answer"));
    // The opt-in is the request's own: the same client's next request without it refuses again.
    QVERIFY(onlyFailure(run(client, loopRequest())).has_value());
}

QTEST_GUILESS_MAIN(AiModelClientFailureTests)
#include "test_ai_model_client_failure.moc"
