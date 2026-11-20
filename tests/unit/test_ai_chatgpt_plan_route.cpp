// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chatgpt_plan_route.cpp
/// @brief The ChatGPT plan route (plan 3 row "OpenAI (ChatGPT plan)", 4.4): the Responses wire's
///        plan rules (streamed, store false, no max_output_tokens, no previous_response_id), the
///        plan errors classified both as an HTTP error body and mid-stream (the stream replayed
///        from the seeded capture), the transport not retrying the usage limit (429) and retrying
///        the unavailable 503 a bounded number of times, the plan's model list, "plan usage" for
///        cost, and ModelClient refreshing a token inside its window before the turn goes out.

#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_wire_responses.h"

#include "../support/ai_vendor_fixture.h"
#include "../support/loopback_model_vendor.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QSignalSpy>
#include <QtTest/QtTest>

#include <memory>
#include <optional>
#include <string>

using sak::test::jsonReply;
using sak::test::ScriptedLoopbackHttpServer;

namespace {

constexpr int kWaitMs = 15'000;
const QString kPlan = QStringLiteral("openai-plan");
const QString kLimitCode = QStringLiteral("subscription_sharing_usage_limit_exceeded");

const sak::ai::ModelVendorPreset& planRow() {
    static const sak::ai::ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const auto* found = registry ? registry->vendor(kPlan) : nullptr;
    return found != nullptr ? *found : kNone;
}

sak::ai::OpenAIResponseRequest turn() {
    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = kPlan;
    request.model = QStringLiteral("gpt-6-sol");
    request.input = QStringLiteral("hello");
    request.max_output_tokens = 500;
    return request;
}

std::string errorBody(const QString& code) {
    return QJsonDocument(QJsonObject{{QStringLiteral("error"),
                                      QJsonObject{{QStringLiteral("code"), code},
                                                  {QStringLiteral("message"), QStringLiteral("m")},
                                                  {QStringLiteral("type"),
                                                   QStringLiteral("invalid_request_error")}}}})
        .toJson(QJsonDocument::Compact)
        .toStdString();
}

/// The fake access token the refresher hands out. The test looks for it after the authorization
/// scheme, joined at run time: "Bearer " and a token in one literal is a key shape to the secret
/// scan.
const char kFreshAccessToken[] = "at-fresh-access-token";

/// A refresher that hands the source a fresh token and records each call.
class FakeRefresher final : public sak::ai::IModelTokenRefresher {
public:
    explicit FakeRefresher(sak::ai::ModelCredentialSource* source, QString origin)
        : m_source(source), m_origin(std::move(origin)) {}
    void refreshToken(const QString& vendor_id,
                      QObject* context,
                      std::function<void(const QString&)> done) override {
        calls.append(vendor_id);
        sak::ai::ModelSignInToken token;
        token.access_token = QString::fromLatin1(kFreshAccessToken);
        token.expires_at_ms = QDateTime::currentMSecsSinceEpoch() + 3'600'000;
        token.origin = m_origin;
        (void)m_source->setSignInToken(vendor_id, token);
        QMetaObject::invokeMethod(
            context, [done = std::move(done)] { done(QString()); }, Qt::QueuedConnection);
    }
    QStringList calls;

private:
    sak::ai::ModelCredentialSource* m_source;
    QString m_origin;
};

}  // namespace

class AiChatGptPlanRouteTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theWireKeepsThePlanRules();
    void planErrorsAreNamedFromAnHttpErrorBody();
    void planErrorsAreNamedMidStream();
    void theUsageLimitIsNeverRetriedAndThe503IsRetriedBounded();
    void thePlanModelListAndPlanUsage();
    void aTokenInsideItsWindowIsRefreshedBeforeTheTurn();
};

void AiChatGptPlanRouteTests::theWireKeepsThePlanRules() {
    QVERIFY(!planRow().id.isEmpty());
    QVERIFY(planRow().quirks.chatgpt_plan);
    QVERIFY(!planRow().server_side_state);
    const sak::ai::ResponsesWire wire;
    const auto http = wire.encode(
        turn(), planRow(), QStringLiteral("gpt-6-sol"), sak::ai::ModelWireOptions{.stream = true});
    QVERIFY2(http.has_value(), http.has_value() ? "" : qPrintable(http.error()));
    const QJsonObject body = QJsonDocument::fromJson(http->body).object();
    QCOMPARE(body.value(QStringLiteral("stream")), QJsonValue(true));
    QCOMPARE(body.value(QStringLiteral("store")), QJsonValue(false));
    QVERIFY(!body.contains(QStringLiteral("max_output_tokens")));
    QVERIFY(!body.contains(QStringLiteral("temperature")));
    QVERIFY(!body.contains(QStringLiteral("previous_response_id")));
    QCOMPARE(http->path, QStringLiteral("/v1/responses"));
    // Not streamed, or continuing a server-side conversation: refused before anything is sent.
    QVERIFY(!wire.encode(turn(),
                         planRow(),
                         QStringLiteral("gpt-6-sol"),
                         sak::ai::ModelWireOptions{.stream = false})
                 .has_value());
    sak::ai::OpenAIResponseRequest chained = turn();
    chained.previous_response_id = QStringLiteral("resp_1");
    QVERIFY(!wire.encode(chained,
                         planRow(),
                         QStringLiteral("gpt-6-sol"),
                         sak::ai::ModelWireOptions{.stream = true})
                 .has_value());
    // The OpenAI API-key row keeps its own bytes: the cap stays where a request names one.
    const auto* openai = sak::ai::ModelVendorRegistry::builtin()->vendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr && !openai->quirks.chatgpt_plan);
    QVERIFY(!openai->auth_methods.contains(QStringLiteral("chatgpt_plan")));
}

void AiChatGptPlanRouteTests::planErrorsAreNamedFromAnHttpErrorBody() {
    const sak::ai::ResponsesWire wire;
    QCOMPARE(wire.decodeApiError(QByteArray::fromStdString(errorBody(kLimitCode))),
             sak::ai::chatGptPlanErrorText(kLimitCode));
    for (const char* code :
         {"subscription_sharing_usage_unavailable", "subscription_sharing_user_unavailable"}) {
        QCOMPARE(wire.decodeApiError(
                     QByteArray::fromStdString(errorBody(QString::fromLatin1(code)))),
                 QStringLiteral("ChatGPT plan usage is unavailable right now; try again later."));
    }
    QVERIFY(sak::ai::chatGptPlanErrorText(kLimitCode).contains(QStringLiteral("Usage")));
    QVERIFY(sak::ai::chatGptPlanErrorText(QStringLiteral("insufficient_quota")).isEmpty());
}

void AiChatGptPlanRouteTests::planErrorsAreNamedMidStream() {
    const QJsonObject capture =
        sak::test::vendorCapture(kPlan, QStringLiteral("seed-01-usage-limit-stream"));
    QVERIFY(!capture.isEmpty());
    const sak::ai::ResponsesWire wire;
    const auto replay = sak::test::replayStream(
        wire, sak::test::captureStreamBytes(sak::test::captureEvents(capture)));
    QVERIFY(!replay.result.has_value());
    QCOMPARE(replay.result.error(), sak::ai::chatGptPlanErrorText(kLimitCode));
}

void AiChatGptPlanRouteTests::theUsageLimitIsNeverRetriedAndThe503IsRetriedBounded() {
    sak::ai::ModelTransportPolicy policy =
        sak::ai::ModelTransportPolicy::forQuirks(planRow().quirks);
    policy.retry_base_ms = 10;
    QCOMPARE(policy.max_retries, 3);
    QVERIFY(!policy.retry_statuses.contains(429));
    const auto run = [&policy](std::vector<sak::test::LoopbackHttpReply> replies) {
        ScriptedLoopbackHttpServer server(std::move(replies));
        sak::ai::ModelTransport transport;
        std::optional<sak::ai::ModelTransportResult> result;
        QObject::connect(&transport,
                         &sak::ai::ModelTransport::finished,
                         &transport,
                         [&result](const sak::ai::ModelTransportResult& r) { result = r; });
        sak::ai::ModelTransportRequest request;
        request.url = server.url(QStringLiteral("/v1/responses"));
        request.body = "{}";
        transport.start(request, policy);
        QElapsedTimer timer;
        timer.start();
        while (!result && timer.elapsed() < kWaitMs) {
            QTest::qWait(10);
        }
        return std::pair{result, server.requests().size()};
    };
    const auto limited = run({jsonReply(429, errorBody(kLimitCode)), jsonReply(200, "{}")});
    QVERIFY(limited.first.has_value());
    QCOMPARE(limited.first->outcome, sak::ai::ModelTransportOutcome::HttpError);
    QCOMPARE(limited.first->http_status, 429);
    QCOMPARE(limited.second, size_t{1});
    const auto unavailable =
        run({jsonReply(503, errorBody(QStringLiteral("subscription_sharing_usage_unavailable"))),
             jsonReply(503, errorBody(QStringLiteral("subscription_sharing_user_unavailable"))),
             jsonReply(200, "{}")});
    QVERIFY(unavailable.first.has_value());
    QCOMPARE(unavailable.first->outcome, sak::ai::ModelTransportOutcome::Succeeded);
    QCOMPARE(unavailable.first->attempts, 3);
    const auto exhausted = run({jsonReply(503, errorBody(QStringLiteral("x"))),
                                jsonReply(503, errorBody(QStringLiteral("x"))),
                                jsonReply(503, errorBody(QStringLiteral("x"))),
                                jsonReply(503, errorBody(QStringLiteral("x"))),
                                jsonReply(200, "{}")});
    QVERIFY(exhausted.first.has_value());
    QCOMPARE(exhausted.first->outcome, sak::ai::ModelTransportOutcome::HttpError);
    QCOMPARE(exhausted.second, size_t{4});  // the first try and three retries
}

void AiChatGptPlanRouteTests::thePlanModelListAndPlanUsage() {
    const sak::ai::ResponsesWire wire;
    const auto models = wire.decodeModelsList(
        R"({"models":[{"slug":"gpt-6-sol","display_name":"GPT-6 Sol","visibility":"list"},)"
        R"({"slug":"gpt-6-internal","visibility":"hide"},{"slug":"gpt-5.6-luna","visibility":"list"}]})");
    QVERIFY(models.has_value());
    QCOMPARE(*models, (QStringList{QStringLiteral("gpt-5.6-luna"), QStringLiteral("gpt-6-sol")}));
    // An API key's list is read as before.
    QCOMPARE(*wire.decodeModelsList(R"({"data":[{"id":"gpt-5.6-sol"}]})"),
             QStringList{QStringLiteral("gpt-5.6-sol")});
    QCOMPARE(
        sak::ai::quoteModelPrice(planRow(), QStringLiteral("gpt-6-sol"), nullptr, nullptr).label(),
        QStringLiteral("plan usage"));
}

void AiChatGptPlanRouteTests::aTokenInsideItsWindowIsRefreshedBeforeTheTurn() {
    ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({sak::test::deltaEvent("hi"), sak::test::completedEvent("hi")})});
    QVERIFY(server.listening());
    const QJsonObject plan_quirks{{QStringLiteral("chatgpt_plan"), true},
                                  {QStringLiteral("sends_store_false"), true}};
    const auto vendors = sak::test::loopbackVendors(
        server.origin(),
        false,
        QStringLiteral("plan-loop"),
        QJsonObject{{QStringLiteral("auth"), QJsonArray{QStringLiteral("chatgpt_plan")}},
                    {QStringLiteral("quirks"), plan_quirks},
                    {QStringLiteral("hosted_web_search"), false}});
    QVERIFY2(vendors.has_value(), vendors.has_value() ? "" : qPrintable(vendors.error()));
    auto source = std::make_shared<sak::ai::ModelCredentialSource>();
    sak::ai::ModelSignInToken old_token;
    old_token.access_token = QStringLiteral("at-old-access-token");
    old_token.expires_at_ms = QDateTime::currentMSecsSinceEpoch() + 20'000;  // inside 60 s
    old_token.origin = server.origin();
    QVERIFY(source->setSignInToken(QStringLiteral("plan-loop"), old_token));
    FakeRefresher refresher(source.get(), server.origin());
    sak::ai::ModelClient client(source, &*vendors);
    client.setTokenRefresher(&refresher);
    QSignalSpy ready(&client, &sak::ai::ModelClient::responseReady);
    QSignalSpy failed(&client, &sak::ai::ModelClient::requestFailed);
    sak::ai::OpenAIResponseRequest request = turn();
    request.vendor_id = QStringLiteral("plan-loop");
    request.model = QStringLiteral("tool-model");
    client.createResponse(request);
    QTRY_VERIFY_WITH_TIMEOUT(ready.count() + failed.count() > 0, kWaitMs);
    QVERIFY2(failed.isEmpty(),
             failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
    QCOMPARE(refresher.calls, QStringList{QStringLiteral("plan-loop")});
    const auto requests = server.requests();
    QCOMPARE(requests.size(), size_t{1});
    const QByteArray sent = QByteArray::fromStdString(requests.front());
    QVERIFY(sent.contains(QByteArrayLiteral("Bearer ") + QByteArray(kFreshAccessToken)));
    QVERIFY(!sent.contains("at-old-access-token"));
    QVERIFY(sent.contains("\"store\":false"));
    QVERIFY(!sent.contains("max_output_tokens"));
    // Without a refresher the same turn fails plainly and sends nothing.
    QVERIFY(source->setSignInToken(QStringLiteral("plan-loop"), old_token));
    sak::ai::ModelClient bare(source, &*vendors);
    QSignalSpy bare_failed(&bare, &sak::ai::ModelClient::requestFailed);
    bare.createResponse(request);
    QTRY_COMPARE_WITH_TIMEOUT(bare_failed.count(), 1, kWaitMs);
    QCOMPARE(bare_failed.first().first().toString(),
             QString::fromLatin1(sak::ai::kModelTokenNeedsRefresh));
    QCOMPARE(server.requests().size(), size_t{1});
}

QTEST_GUILESS_MAIN(AiChatGptPlanRouteTests)
#include "test_ai_chatgpt_plan_route.moc"
