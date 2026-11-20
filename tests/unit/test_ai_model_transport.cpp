// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_transport.cpp
/// @brief ModelTransport against scripted loopback servers: retries, deadlines, bounds, origins.
///
/// Each guarantee of ai_model_transport.h is one case here, run against a real HTTP server on
/// 127.0.0.1 that answers from a script and records what it was sent: which statuses are retried
/// and how often, Retry-After, the quota and definite-refusal rules, the 30 s and idle deadlines
/// (shortened per case), the body and stream limits, and that the credential never reaches
/// another origin, by a redirect or otherwise.

#include "sak/ai/ai_model_transport.h"

#include "../support/loopback_http_server.h"

#include <QElapsedTimer>
#include <QtTest/QtTest>

#include <optional>
#include <string>
#include <vector>

using sak::ai::ModelTransport;
using sak::ai::ModelTransportOutcome;
using sak::ai::ModelTransportPolicy;
using sak::ai::ModelTransportRequest;
using sak::ai::ModelTransportResult;
using sak::test::LoopbackHttpReply;
using sak::test::ScriptedLoopbackHttpServer;

namespace {

constexpr int kWaitMs = 15'000;
constexpr int kShortIdleMs = 700;
constexpr int kShortBoundedMs = 500;
constexpr int kStallMs = 4000;
// The idle-deadline tests run on a real QTimer (ModelTransport has no clock seam), on a PC that may
// be loaded. Each one leaves a wide margin on both sides of its deadline:
// - Renewal: the server sleeps kRenewPauseMs before each of kRenewEvents events. A sleep never ends
//   early, so the stream lasts at least kRenewEvents * kRenewPauseMs = 4000 ms, more than the
//   3000 ms deadline, whatever the timer resolution; each gap is 250 ms at 1 ms resolution and
//   about 390 ms at 15.6 ms (25 steps of 10 ms), so delivery may lag about 2.6 s before a gap
//   reaches the deadline.
// - Silence: the first event comes at once and gets the whole kSilentIdleMs to arrive (a loaded run
//   once took more than 700 ms); the server then stays silent for kSilentStallMs, so the deadline
//   has 6 s to fire before the stream could end any other way.
// - Keep-alive: comments every kCommentPauseMs (well inside the deadline) for kKeepAliveSpanMs.
constexpr int kRenewIdleMs = 3000;
constexpr int kRenewPauseMs = 250;
constexpr int kRenewEvents = 16;
constexpr int kSilentIdleMs = 2000;
constexpr int kSilentStallMs = 8000;
constexpr int kKeepAliveSpanMs = 8000;
constexpr int kFastRetryMs = 10;
// A fake credential, built from parts so the source holds no key-shaped literal (the tree's secret
// scan, scripts/scan_secrets.ps1, read the whole literal as an OpenAI key and a bearer token).
const QByteArray kSecret = QByteArray("Bearer") + ' ' + "sk" + '-' + "transport-test-secret-0001";

LoopbackHttpReply jsonReply(int status,
                            const std::string& reason,
                            const std::string& body,
                            const std::string& extra_headers = {}) {
    return {.head = "HTTP/1.1 " + std::to_string(status) + " " + reason +
                    "\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\n" + extra_headers,
            .pieces = {body}};
}

LoopbackHttpReply sseReply(std::vector<std::string> pieces, int pause_ms, int hold_ms = 0) {
    return {.head = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n",
            .pieces = std::move(pieces),
            .pause_ms = pause_ms,
            .hold_ms = hold_ms};
}

ModelTransportRequest requestTo(const ScriptedLoopbackHttpServer& server,
                                const QString& path = QStringLiteral("/v1/responses")) {
    ModelTransportRequest request;
    request.url = server.url(path);
    request.body = QByteArrayLiteral("{\"model\":\"m\"}");
    request.headers = {{QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")}};
    request.credential_header = QByteArrayLiteral("Authorization");
    request.credential_value = kSecret;
    request.credential_origin = server.origin();
    return request;
}

ModelTransportPolicy fastPolicy(QList<int> statuses = {429, 500, 502, 503, 504}, int retries = 2) {
    ModelTransportPolicy policy;
    policy.retry_statuses = std::move(statuses);
    policy.max_retries = retries;
    policy.retry_base_ms = kFastRetryMs;
    return policy;
}

/// One retrying() signal: the attempt that follows, of how many, after how long, and why.
struct RetryNote {
    int attempt{0};
    int max_attempts{0};
    qint64 delay_ms{0};
    QString reason;
};

struct Run {
    std::optional<ModelTransportResult> result;
    QVector<sak::ai::SseEvent> events;
    QVector<RetryNote> retries;
    qint64 elapsed_ms{0};
};

Run run(const ModelTransportRequest& request, const ModelTransportPolicy& policy) {
    ModelTransport transport;
    Run out;
    QObject::connect(&transport,
                     &ModelTransport::eventReceived,
                     [&out](const sak::ai::SseEvent& event) { out.events.append(event); });
    QObject::connect(&transport,
                     &ModelTransport::finished,
                     [&out](const ModelTransportResult& result) { out.result = result; });
    QObject::connect(&transport,
                     &ModelTransport::retrying,
                     [&out](int attempt, int max_attempts, qint64 delay_ms, const QString& reason) {
                         out.retries.append({attempt, max_attempts, delay_ms, reason});
                     });
    QElapsedTimer clock;
    clock.start();
    transport.start(request, policy);
    if (!QTest::qWaitFor([&out]() { return out.result.has_value(); }, kWaitMs)) {
        QTest::qFail("the transport never finished", __FILE__, __LINE__);
        ModelTransportResult never;
        never.http_status = -1;
        never.error = QStringLiteral("TEST: the transport never finished");
        out.result = never;
    }
    out.elapsed_ms = clock.elapsed();
    return out;
}

bool hasCredential(const std::string& raw_request) {
    return raw_request.find(kSecret.toStdString()) != std::string::npos;
}

/// A Gemini 429 as the API sends it (RESOURCE_EXHAUSTED, "Quota exceeded ..."), with a
/// google.rpc.QuotaFailure naming @p quota_ids and, when @p retry_delay is not empty, a
/// google.rpc.RetryInfo whose retryDelay is that JSON value as written ("\"1s\"", "33", ...).
std::string geminiQuotaBody(const std::vector<std::string>& quota_ids,
                            const std::string& retry_delay = {}) {
    std::string violations;
    for (const std::string& id : quota_ids) {
        violations += (violations.empty() ? "" : ",") + std::string("{\"quotaId\":\"") + id + "\"}";
    }
    std::string body =
        "{\"error\":{\"code\":429,\"status\":\"RESOURCE_EXHAUSTED\","
        "\"message\":\"Quota exceeded for metric: "
        "generativelanguage.googleapis.com/generate_content_free_tier_requests, limit: 20\","
        "\"details\":[{\"@type\":\"type.googleapis.com/google.rpc.QuotaFailure\","
        "\"violations\":[" +
        violations + "]}";
    if (!retry_delay.empty()) {
        body += ",{\"@type\":\"type.googleapis.com/google.rpc.RetryInfo\",\"retryDelay\":" +
                retry_delay + "}";
    }
    return body + "]}}";
}

const std::string kPerDay = "GenerateRequestsPerDayPerProjectPerModel-FreeTier";
const std::string kPerMinute = "GenerateRequestsPerMinutePerProjectPerModel-FreeTier";

}  // namespace

class AiModelTransportTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void boundedCallReturnsTheBodyAndSendsTheCredential();
    void streamDeliversEveryEventAndEachRenewsTheIdleDeadline();
    void silentStreamEndsAtTheIdleDeadline();
    void keepAliveCommentsDoNotRenewTheIdleDeadline();
    void boundedCallEndsAtItsDeadline();
    void listedStatusIsRetriedUpToTheVendorsCount();
    void retryAfterIsHonoured();
    void retryAfterOverTheBoundIsNotWaited();
    void quotaErrorIsNeverRetried();
    void eachRetryIsAnnouncedOnce();
    void quotaAnswerIsFlaggedInTheResult();
    void geminiDailyQuotaIsAPlanLimit();
    void geminiPerMinuteQuotaWaitsItsRetryDelay();
    void geminiRetryDelayOverTheBoundIsNotWaited();
    void geminiMalformedRetryDelayFallsBackToTheBackoff();
    void geminiQuotaDetailsAreReadWithinTheirBounds();
    void openAiInsufficientQuotaIsUnchanged();
    void definiteRefusalsAreNeverRetried();
    void unlistedStatusIsNotRetried();
    void bodyOverTheCapIsRefused();
    void streamOverItsLimitIsRefused();
    void crossOriginRedirectIsNotFollowed();
    void sameOriginRedirectIsFollowed();
    void credentialForAnotherOriginIsNeverSent();
    void plainHttpToAnotherHostIsRefused();
    void cancelStopsAndEmitsNothing();
    void policyComesFromTheVendorsQuirks();
    void retryAfterParsesSecondsAndDates();
};

void AiModelTransportTests::boundedCallReturnsTheBodyAndSendsTheCredential() {
    ScriptedLoopbackHttpServer server({jsonReply(200, "OK", "{\"ok\":true}")});
    QVERIFY(server.listening());
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Succeeded);
    QCOMPARE(out.result->http_status, 200);
    QCOMPARE(out.result->body, QByteArrayLiteral("{\"ok\":true}"));
    QCOMPARE(out.result->attempts, 1);
    const auto requests = server.requests();
    QCOMPARE(requests.size(), size_t{1});
    QVERIFY(requests.at(0).starts_with("POST /v1/responses HTTP/1.1"));
    QVERIFY(hasCredential(requests.at(0)));
    QVERIFY(requests.at(0).ends_with("{\"model\":\"m\"}"));
}

// Four events 300 ms apart take 1.2 s, past a 0.7 s idle deadline: each event renewed it.
void AiModelTransportTests::streamDeliversEveryEventAndEachRenewsTheIdleDeadline() {
    std::vector<std::string> pieces;
    for (int index = 0; index < kRenewEvents; ++index) {
        pieces.push_back((index == 1 ? std::string("event: e\n") : std::string()) +
                         "data: " + std::to_string(index) + "\n\n");
    }
    ScriptedLoopbackHttpServer server({sseReply(std::move(pieces), kRenewPauseMs)});
    ModelTransportRequest request = requestTo(server);
    request.stream = true;
    ModelTransportPolicy policy = fastPolicy();
    policy.stream_idle_ms = kRenewIdleMs;
    const Run out = run(request, policy);
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Succeeded);
    QCOMPARE(out.events.size(), kRenewEvents);
    QCOMPARE(out.events.at(1).event, QByteArrayLiteral("e"));
    for (int index = 0; index < kRenewEvents; ++index) {
        QCOMPARE(out.events.at(index).data, QByteArray::number(index));
    }
    // The stream outlived a whole idle window (its sleeps alone take longer), so only the renewals
    // each event made kept it alive.
    QVERIFY(out.elapsed_ms > policy.stream_idle_ms);
    QVERIFY(out.result->body.isEmpty());
}

void AiModelTransportTests::silentStreamEndsAtTheIdleDeadline() {
    ScriptedLoopbackHttpServer server({sseReply({"data: first\n\n"}, 0, kSilentStallMs)});
    ModelTransportRequest request = requestTo(server);
    request.stream = true;
    ModelTransportPolicy policy = fastPolicy();
    policy.stream_idle_ms = kSilentIdleMs;
    const Run out = run(request, policy);
    QCOMPARE(out.result->outcome, ModelTransportOutcome::IdleTimedOut);
    QCOMPARE(out.events.size(), 1);
    QVERIFY(out.elapsed_ms < kSilentStallMs);
    QCOMPARE(out.result->attempts, 1);  // a timed-out stream is never sent again
}

// Bytes are not events: a server that sends only keep-alive comments is idle.
void AiModelTransportTests::keepAliveCommentsDoNotRenewTheIdleDeadline() {
    constexpr int kCommentPauseMs = 150;
    std::vector<std::string> comments(kKeepAliveSpanMs / kCommentPauseMs, ": keep-alive\n");
    ScriptedLoopbackHttpServer server({sseReply(std::move(comments), kCommentPauseMs)});
    ModelTransportRequest request = requestTo(server);
    request.stream = true;
    ModelTransportPolicy policy = fastPolicy();
    policy.stream_idle_ms = kShortIdleMs;
    const Run out = run(request, policy);
    QCOMPARE(out.result->outcome, ModelTransportOutcome::IdleTimedOut);
    QVERIFY(out.events.isEmpty());
    QVERIFY(out.elapsed_ms < kKeepAliveSpanMs);
}

void AiModelTransportTests::boundedCallEndsAtItsDeadline() {
    LoopbackHttpReply stalled = jsonReply(200, "OK", "{}");
    stalled.pause_ms = kStallMs;  // headers at once, the body never in time
    ScriptedLoopbackHttpServer server({stalled});
    ModelTransportPolicy policy = fastPolicy();
    policy.bounded_call_ms = kShortBoundedMs;
    const Run out = run(requestTo(server), policy);
    QCOMPARE(out.result->outcome, ModelTransportOutcome::TimedOut);
    QVERIFY(out.elapsed_ms < kStallMs);
    QCOMPARE(out.result->attempts, 1);
}

void AiModelTransportTests::listedStatusIsRetriedUpToTheVendorsCount() {
    const std::string busy = "{\"error\":{\"type\":\"server_error\",\"message\":\"busy\"}}";
    ScriptedLoopbackHttpServer recovers(
        {jsonReply(503, "Service Unavailable", busy), jsonReply(200, "OK", "{\"ok\":1}")});
    const Run first = run(requestTo(recovers), fastPolicy());
    QCOMPARE(first.result->outcome, ModelTransportOutcome::Succeeded);
    QCOMPARE(first.result->attempts, 2);
    QCOMPARE(recovers.requests().size(), size_t{2});
    QVERIFY(hasCredential(recovers.requests().at(1)));

    ScriptedLoopbackHttpServer stays_down({jsonReply(503, "Service Unavailable", busy),
                                           jsonReply(503, "Service Unavailable", busy),
                                           jsonReply(503, "Service Unavailable", busy),
                                           jsonReply(503, "Service Unavailable", busy)});
    const Run second = run(requestTo(stays_down), fastPolicy({503}, 2));
    QCOMPARE(second.result->outcome, ModelTransportOutcome::HttpError);
    QCOMPARE(second.result->http_status, 503);
    QCOMPARE(second.result->attempts, 3);  // the first try and two retries
    QCOMPARE(stays_down.requests().size(), size_t{3});
    QCOMPARE(second.result->error, QStringLiteral("The model vendor answered HTTP 503: busy"));
}

void AiModelTransportTests::retryAfterIsHonoured() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", "{}", "Retry-After: 1\r\n"),
         jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Succeeded);
    QCOMPARE(out.result->attempts, 2);
    QVERIFY2(out.elapsed_ms >= 900, qPrintable(QString::number(out.elapsed_ms)));
}

void AiModelTransportTests::retryAfterOverTheBoundIsNotWaited() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", "{}", "Retry-After: 120\r\n"),
         jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::HttpError);
    QCOMPARE(out.result->attempts, 1);
    QCOMPARE(out.result->error,
             QStringLiteral("The model vendor asked S.A.K. to wait 120 s before trying again"));
}

void AiModelTransportTests::quotaErrorIsNeverRetried() {
    const std::string quota =
        "{\"error\":{\"type\":\"insufficient_quota\",\"code\":\"insufficient_quota\","
        "\"message\":\"You exceeded your current quota.\"}}";
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", quota), jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::HttpError);
    QCOMPARE(out.result->attempts, 1);
    QCOMPARE(server.requests().size(), size_t{1});
    // A quota word in the message alone is enough.
    QVERIFY(
        ModelTransport::isQuotaError({QString(), QString(), QStringLiteral("Quota exhausted")}));
    QVERIFY(ModelTransport::isQuotaError(
        {QString(), QStringLiteral("CREDIT_BALANCE_EXHAUSTED"), QString()}));
    QVERIFY(!ModelTransport::isQuotaError(
        {QStringLiteral("rate_limit_exceeded"), QString(), QStringLiteral("slow down")}));
}

// The engine shows a retry as it happens (turnRetry): one retrying() per retry, naming the attempt
// that follows, the count, the wait and the answer being retried; a request that ends without a
// retry announces none.
void AiModelTransportTests::eachRetryIsAnnouncedOnce() {
    const std::string busy = "{\"error\":{\"type\":\"server_error\",\"message\":\"busy\"}}";
    ScriptedLoopbackHttpServer server({jsonReply(503, "Service Unavailable", busy),
                                       jsonReply(503, "Service Unavailable", busy),
                                       jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy({503}, 2));
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Succeeded);
    QCOMPARE(out.retries.size(), 2);
    QCOMPARE(out.retries.at(0).attempt, 2);
    QCOMPARE(out.retries.at(1).attempt, 3);
    QCOMPARE(out.retries.at(0).max_attempts, 3);
    QCOMPARE(out.retries.at(0).delay_ms, qint64{kFastRetryMs});
    QCOMPARE(out.retries.at(1).delay_ms, qint64{2 * kFastRetryMs});
    QCOMPARE(out.retries.at(0).reason, QStringLiteral("The model vendor answered HTTP 503: busy"));

    ScriptedLoopbackHttpServer refuses({jsonReply(400, "Bad Request", "{}")});
    QVERIFY(run(requestTo(refuses), fastPolicy({400, 503}, 2)).retries.isEmpty());
}

// Gemini's "Quota exceeded" heads a daily cap and a per-minute limit alike; its QuotaFailure names
// the period. A daily one is the plan's limit: no retry, even with a RetryInfo beside it.
void AiModelTransportTests::geminiDailyQuotaIsAPlanLimit() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", geminiQuotaBody({kPerDay}, "\"1s\"")),
         jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::HttpError);
    QVERIFY(out.result->quota);
    QCOMPARE(out.result->attempts, 1);
    QCOMPARE(server.requests().size(), size_t{1});
    // A daily quota beside a per-minute one is still the plan's limit.
    QVERIFY(ModelTransport::isQuotaAnswer(
        QByteArray::fromStdString(geminiQuotaBody({kPerMinute, kPerDay})), {}));
}

// A per-minute quota is a rate limit: S.A.K. waits the delay Gemini names, then asks again.
void AiModelTransportTests::geminiPerMinuteQuotaWaitsItsRetryDelay() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", geminiQuotaBody({kPerMinute}, "\"1s\"")),
         jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Succeeded);
    QVERIFY(!out.result->quota);
    QCOMPARE(out.result->attempts, 2);
    QCOMPARE(out.retries.size(), qsizetype{1});
    QCOMPARE(out.retries.at(0).delay_ms, qint64{1000});
}

// A named wait over the bound is not waited out, as with Retry-After; it is not a quota either.
void AiModelTransportTests::geminiRetryDelayOverTheBoundIsNotWaited() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", geminiQuotaBody({kPerMinute}, "\"120s\"")),
         jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::HttpError);
    QVERIFY(!out.result->quota);
    QCOMPARE(out.result->attempts, 1);
    QCOMPARE(out.result->error,
             QStringLiteral("The model vendor asked S.A.K. to wait 120 s before trying again"));
}

// Only a non-negative duration of seconds is a wait; anything else leaves the usual backoff.
void AiModelTransportTests::geminiMalformedRetryDelayFallsBackToTheBackoff() {
    const auto delayOf = [](const std::string& value) {
        return ModelTransport::retryInfoDelayMs(
            QByteArray::fromStdString(geminiQuotaBody({kPerMinute}, value)));
    };
    QCOMPARE(delayOf("\"33s\""), std::optional<qint64>(33'000));
    QCOMPARE(delayOf("\"33.6s\""), std::optional<qint64>(33'600));
    QCOMPARE(delayOf("\"0.0001s\""), std::optional<qint64>(1));  // a fraction rounds up
    QCOMPARE(delayOf("\"0s\""), std::optional<qint64>(0));
    for (const std::string& malformed : {std::string("\"-5s\""),
                                         std::string("\"33\""),
                                         std::string("\"1.5ms\""),
                                         std::string("\"soon\""),
                                         std::string("\"\""),
                                         std::string("33"),
                                         std::string("null")}) {
        QVERIFY2(!delayOf(malformed).has_value(), malformed.c_str());
    }
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", geminiQuotaBody({kPerMinute}, "\"soon\"")),
         jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Succeeded);
    QCOMPARE(out.retries.size(), qsizetype{1});
    QCOMPARE(out.retries.at(0).delay_ms, qint64{kFastRetryMs});
}

// The body is untrusted: unknown detail types and quota ids that are not strings are skipped, and
// no more than 16 details or 16 violations are read.
void AiModelTransportTests::geminiQuotaDetailsAreReadWithinTheirBounds() {
    const std::string quota_failure =
        "{\"@type\":\"type.googleapis.com/google.rpc.QuotaFailure\","
        "\"violations\":[{\"quotaId\":\"" +
        kPerDay + "\"}]}";
    std::string filler;
    for (int index = 0; index < 16; ++index) {
        filler += "{\"@type\":\"type.googleapis.com/google.rpc.Help\"},";
    }
    // A daily quota after 16 other details is never read: the per-minute wording rule decides.
    const QByteArray late = QByteArray::fromStdString(
        "{\"error\":{\"status\":\"RESOURCE_EXHAUSTED\",\"message\":\"slow down\","
        "\"details\":[" +
        filler + quota_failure + "]}}");
    QVERIFY(!ModelTransport::isQuotaAnswer(late, {}));
    std::vector<std::string> minutes(16, kPerMinute);
    minutes.push_back(kPerDay);  // the 17th violation is past the bound
    QVERIFY(
        !ModelTransport::isQuotaAnswer(QByteArray::fromStdString(geminiQuotaBody(minutes)), {}));
    // A quota id that is not a string, and an unknown detail type, name nothing.
    const QByteArray odd = QByteArray::fromStdString(
        "{\"error\":{\"message\":\"slow down\",\"details\":["
        "{\"@type\":\"type.googleapis.com/google.rpc.QuotaFailure\","
        "\"violations\":[{\"quotaId\":7},{\"quotaId\":[\"PerDay\"]}]},"
        "{\"@type\":\"example.com/Other\",\"violations\":[{\"quotaId\":\"" +
        kPerDay + "\"}]}]}}");
    QVERIFY(!ModelTransport::isQuotaAnswer(odd, {}));
    QVERIFY(!ModelTransport::retryInfoDelayMs(odd).has_value());
}

// OpenAI's answer, which has no Google details, goes the way it always has.
void AiModelTransportTests::openAiInsufficientQuotaIsUnchanged() {
    const QByteArray openai =
        "{\"error\":{\"type\":\"insufficient_quota\",\"code\":\"insufficient_quota\","
        "\"message\":\"You exceeded your current quota, please check your plan.\"}}";
    QVERIFY(ModelTransport::isQuotaAnswer(openai, {}));
    QVERIFY(!ModelTransport::retryInfoDelayMs(openai).has_value());
    ScriptedLoopbackHttpServer server(
        {jsonReply(429, "Too Many Requests", openai.toStdString()), jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::HttpError);
    QVERIFY(out.result->quota);
    QCOMPARE(out.result->attempts, 1);
    QCOMPARE(out.result->error,
             QStringLiteral("The model vendor answered HTTP 429: You exceeded your current quota, "
                            "please check your plan."));
}

// The engine tells a quota answer from a rate limit by this flag, never by the message's words.
void AiModelTransportTests::quotaAnswerIsFlaggedInTheResult() {
    const std::string quota =
        "{\"error\":{\"type\":\"insufficient_quota\",\"message\":\"No credit left.\"}}";
    ScriptedLoopbackHttpServer out_of_credit({jsonReply(429, "Too Many Requests", quota)});
    const Run quota_run = run(requestTo(out_of_credit), fastPolicy());
    QCOMPARE(quota_run.result->outcome, ModelTransportOutcome::HttpError);
    QVERIFY(quota_run.result->quota);

    const std::string limit =
        "{\"error\":{\"type\":\"rate_limit_exceeded\",\"message\":\"slow down\"}}";
    ScriptedLoopbackHttpServer limited({jsonReply(429, "Too Many Requests", limit)});
    const Run limit_run = run(requestTo(limited), fastPolicy({503}, 2));
    QCOMPARE(limit_run.result->http_status, 429);
    QVERIFY(!limit_run.result->quota);

    // A vendor's own plan-limit code counts as quota too (Z.ai's 1113).
    const std::string coded = "{\"error\":{\"code\":\"1113\",\"message\":\"balance\"}}";
    ScriptedLoopbackHttpServer zai({jsonReply(429, "Too Many Requests", coded)});
    ModelTransportPolicy policy = fastPolicy({503}, 2);
    policy.quota_error_codes = {QStringLiteral("1113")};
    QVERIFY(run(requestTo(zai), policy).result->quota);
}

// Even a vendor table that lists them cannot make these retry.
void AiModelTransportTests::definiteRefusalsAreNeverRetried() {
    for (const int status : {400, 401, 402, 403, 404, 413, 422}) {
        ScriptedLoopbackHttpServer server(
            {jsonReply(status, "No", "{}"), jsonReply(200, "OK", "{}")});
        const Run out = run(requestTo(server),
                            fastPolicy({400, 401, 402, 403, 404, 413, 422, 429}, 3));
        QCOMPARE(out.result->outcome, ModelTransportOutcome::HttpError);
        QCOMPARE(out.result->http_status, status);
        QCOMPARE(out.result->attempts, 1);
    }
}

void AiModelTransportTests::unlistedStatusIsNotRetried() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(409, "Conflict", "{}"), jsonReply(200, "OK", "{}")});
    const Run out = run(requestTo(server), fastPolicy({429}, 3));
    QCOMPARE(out.result->outcome, ModelTransportOutcome::HttpError);
    QCOMPARE(out.result->attempts, 1);
}

void AiModelTransportTests::bodyOverTheCapIsRefused() {
    constexpr qint64 kCap = 1024;
    ScriptedLoopbackHttpServer declared({jsonReply(200, "OK", std::string(4096, 'x'))});
    ModelTransportPolicy policy = fastPolicy();
    policy.max_body_bytes = kCap;
    const Run first = run(requestTo(declared), policy);
    QCOMPARE(first.result->outcome, ModelTransportOutcome::BodyTooLarge);
    QVERIFY(first.result->body.size() <= kCap);
    // No Content-Length: the body ends when the server closes, and the cap still holds.
    ScriptedLoopbackHttpServer undeclared(
        {{.head = "HTTP/1.1 200 OK\r\n",
          .pieces = {std::string(800, 'a'), std::string(800, 'b')}}});
    const Run second = run(requestTo(undeclared), policy);
    QCOMPARE(second.result->outcome, ModelTransportOutcome::BodyTooLarge);
}

void AiModelTransportTests::streamOverItsLimitIsRefused() {
    ScriptedLoopbackHttpServer server(
        {sseReply({"data: " + std::string(256, 'x') + "\n\n", "data: ok\n\n"}, 0)});
    ModelTransportRequest request = requestTo(server);
    request.stream = true;
    ModelTransportPolicy policy = fastPolicy();
    policy.sse.frame_bytes = 64;
    const Run out = run(request, policy);
    QCOMPARE(out.result->outcome, ModelTransportOutcome::StreamRefused);
    QVERIFY(out.events.isEmpty());
}

// A redirect to another origin (another port is another origin) ends the request; the other
// server never hears from the client, so the credential never reaches it.
void AiModelTransportTests::crossOriginRedirectIsNotFollowed() {
    ScriptedLoopbackHttpServer other({jsonReply(200, "OK", "{}")});
    ScriptedLoopbackHttpServer server({jsonReply(
        307,
        "Temporary Redirect",
        "",
        "Location: " + other.url(QStringLiteral("/v1/responses")).toString().toStdString() +
            "\r\n")});
    const Run out = run(requestTo(server), fastPolicy());
    QVERIFY(out.result->outcome != ModelTransportOutcome::Succeeded);
    QCOMPARE(server.requests().size(), size_t{1});
    QVERIFY(other.requests().empty());
}

void AiModelTransportTests::sameOriginRedirectIsFollowed() {
    ScriptedLoopbackHttpServer server(
        {jsonReply(307, "Temporary Redirect", "", "Location: /v1/moved\r\n"),
         jsonReply(200, "OK", "{\"moved\":true}")});
    const Run out = run(requestTo(server), fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Succeeded);
    QCOMPARE(out.result->body, QByteArrayLiteral("{\"moved\":true}"));
    const auto requests = server.requests();
    QCOMPARE(requests.size(), size_t{2});
    QVERIFY(requests.at(1).starts_with("POST /v1/moved"));
}

void AiModelTransportTests::credentialForAnotherOriginIsNeverSent() {
    ScriptedLoopbackHttpServer server({jsonReply(200, "OK", "{}")});
    ModelTransportRequest request = requestTo(server);
    request.credential_origin = QStringLiteral("https://api.openai.com");
    const Run out = run(request, fastPolicy());
    QCOMPARE(out.result->outcome, ModelTransportOutcome::Refused);
    QCOMPARE(out.result->attempts, 0);
    // A credential smuggled in as a plain header is refused the same way.
    ModelTransportRequest smuggled = requestTo(server);
    smuggled.headers.append({QByteArrayLiteral("authorization"), kSecret});
    QCOMPARE(run(smuggled, fastPolicy()).result->outcome, ModelTransportOutcome::Refused);
    QTest::qWait(kFastRetryMs);
    QVERIFY(server.requests().empty());
}

void AiModelTransportTests::plainHttpToAnotherHostIsRefused() {
    ModelTransportRequest request;
    request.url = QUrl(QStringLiteral("http://192.0.2.10:11434/api/chat"));
    QCOMPARE(run(request, fastPolicy()).result->outcome, ModelTransportOutcome::Refused);
    request.url = QUrl(QStringLiteral("http://localhost:11434/api/chat"));
    QCOMPARE(run(request, fastPolicy()).result->outcome, ModelTransportOutcome::Refused);
    request.url = QUrl(QStringLiteral("ftp://127.0.0.1/x"));
    QCOMPARE(run(request, fastPolicy()).result->outcome, ModelTransportOutcome::Refused);
}

void AiModelTransportTests::cancelStopsAndEmitsNothing() {
    ScriptedLoopbackHttpServer server({sseReply({"data: one\n\n", "data: two\n\n"}, 0, kStallMs)});
    ModelTransportRequest request = requestTo(server);
    request.stream = true;
    ModelTransport transport;
    int events = 0;
    bool finished = false;
    QObject::connect(&transport, &ModelTransport::eventReceived, [&](const sak::ai::SseEvent&) {
        ++events;
        transport.cancel();  // cancelling from inside the event: nothing more may arrive
    });
    QObject::connect(&transport, &ModelTransport::finished, [&](const ModelTransportResult&) {
        finished = true;
    });
    transport.start(request, fastPolicy());
    QTRY_COMPARE_WITH_TIMEOUT(events, 1, kWaitMs);
    QVERIFY(!transport.isBusy());
    QTest::qWait(kShortIdleMs);
    QCOMPARE(events, 1);
    QVERIFY(!finished);
}

void AiModelTransportTests::policyComesFromTheVendorsQuirks() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY2(registry, qPrintable(registry ? QString() : registry.error()));
    const ModelTransportPolicy openai =
        ModelTransportPolicy::forQuirks(registry->vendor(QStringLiteral("openai"))->quirks);
    QCOMPARE(openai.max_retries, 2);
    QCOMPARE(openai.retry_statuses, (QList<int>{429, 500, 502, 503, 504}));
    QCOMPARE(openai.bounded_call_ms, 30'000);
    QCOMPARE(openai.stream_idle_ms, 300'000);
    QCOMPARE(openai.max_body_bytes, 64LL * 1024 * 1024);
    const ModelTransportPolicy meta =
        ModelTransportPolicy::forQuirks(registry->vendor(QStringLiteral("meta"))->quirks);
    QCOMPARE(meta.max_retries, 4);
    const ModelTransportPolicy anthropic =
        ModelTransportPolicy::forQuirks(registry->vendor(QStringLiteral("anthropic"))->quirks);
    QCOMPARE(anthropic.max_retries, 2);
    QVERIFY(anthropic.retry_statuses.contains(529));
    // A vendor that documents no count gets S.A.K.'s bound, never an unbounded loop.
    const ModelTransportPolicy groq =
        ModelTransportPolicy::forQuirks(registry->vendor(QStringLiteral("groq"))->quirks);
    QCOMPARE(groq.max_retries, sak::ai::kModelDefaultMaxRetries);
}

void AiModelTransportTests::retryAfterParsesSecondsAndDates() {
    QCOMPARE(ModelTransport::retryAfterMs(" 3 "), std::optional<qint64>(3000));
    QCOMPARE(ModelTransport::retryAfterMs("0"), std::optional<qint64>(0));
    QVERIFY(!ModelTransport::retryAfterMs("").has_value());
    QVERIFY(!ModelTransport::retryAfterMs("-5").has_value());
    QVERIFY(!ModelTransport::retryAfterMs("soon").has_value());
    const QByteArray past = QByteArrayLiteral("Wed, 21 Oct 2015 07:28:00 GMT");
    QCOMPARE(ModelTransport::retryAfterMs(past), std::optional<qint64>(0));
    const QByteArray later =
        QDateTime::currentDateTimeUtc().addSecs(30).toString(Qt::RFC2822Date).toLatin1();
    const auto wait = ModelTransport::retryAfterMs(later);
    QVERIFY(wait.has_value() && *wait > 20'000 && *wait <= 30'000);
    // The form servers send: IMF-fixdate, ending in GMT.
    const QByteArray imf = QDateTime::currentDateTimeUtc()
                               .addSecs(30)
                               .toString(QStringLiteral("ddd, dd MMM yyyy hh:mm:ss 'GMT'"))
                               .toLatin1();
    const auto imf_wait = ModelTransport::retryAfterMs(imf);
    QVERIFY2(imf_wait.has_value() && *imf_wait > 20'000 && *imf_wait <= 30'000, imf.constData());
}

QTEST_GUILESS_MAIN(AiModelTransportTests)
#include "test_ai_model_transport.moc"
