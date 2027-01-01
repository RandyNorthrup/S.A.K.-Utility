// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_spend.cpp
/// @brief The per-chat dollar cap (owner decision D8, docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.5):
///        its setting in data/config ($1.00 by default, never written through a link), the
///        ledger's reservations, refusals, settlement and uncertain spend, an unpriced model
///        refused while capped, local and plan routes not counted, and ModelClient and the
///        subagents' client against a loopback vendor: the 16,000-token output cap sent only while
///        a cap is set, refused before a byte is sent, settled on the reported usage, the chain's
///        context in the reservation, and a subagent's turn counted against the same chat; the
///        input estimate (cap note 1): a long chat's reservations stay under its cap, a provider
///        that reports no usage and a chat's first turn reserve the byte bound.

#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_multi_vendor_model_client.h"
#include "sak/ai/ai_token_usage_tracker.h"

#include "../support/junction_fixture.h"
#include "../support/loopback_model_vendor.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>
#include <string>

using sak::ai::ChatSpendLedger;
using sak::ai::ModelPriceCard;
using sak::ai::ModelPriceKind;
using sak::ai::ModelPriceQuote;
using sak::ai::PicoUsd;

namespace {

constexpr PicoUsd kUsd = sak::ai::kPicoUsdPerUsd;
constexpr qint64 kMicro = 1'000'000;  // micro-dollars per dollar (per million tokens)

ModelPriceQuote pricedAt(qint64 input_usd_per_million, qint64 output_usd_per_million) {
    return {.kind = ModelPriceKind::Priced,
            .card = ModelPriceCard{.input = input_usd_per_million * kMicro,
                                   .cached_input = {},
                                   .cache_write = {},
                                   .output = output_usd_per_million * kMicro,
                                   .long_cached_input = {},
                                   .long_cache_write = {}},
            .provenance = {}};
}

/// The loop vendor priced at $1 / $2 per million tokens (its row's own price page).
std::expected<sak::ai::ModelVendorRegistry, QString> pricedLoop(const QString& origin,
                                                                bool keeps_conversation = true) {
    const QJsonObject prices{{sak::test::kLoopToolModel,
                              QJsonObject{{QStringLiteral("input"), QStringLiteral("1.00")},
                                          {QStringLiteral("output"), QStringLiteral("2.00")}}}};
    return sak::test::loopbackVendors(origin,
                                      keeps_conversation,
                                      sak::test::kLoopVendor,
                                      QJsonObject{
                                          {QStringLiteral("prices_per_million_usd"), prices}});
}

std::string answerWithUsage(const std::string& id) {
    return sak::test::sseData(
        R"({"type":"response.completed","response":{"id":")" + id +
        R"(","status":"completed","output":[)" + sak::test::messageItem("hi") +
        R"(],"usage":{"input_tokens":1000,"output_tokens":500,"total_tokens":1500}}})");
}

sak::test::LoopbackHttpReply serverError() {
    return sak::test::jsonReply(500, R"({"error":{"message":"boom"}})");
}

sak::ai::OpenAIResponseRequest loopRequest() {
    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = sak::test::kLoopVendor;
    request.model = sak::test::kLoopToolModel;
    request.input = QStringLiteral("hello");
    return request;
}

/// Runs one request through @p client and returns the failure, empty when it succeeded.
QString run(sak::ai::ModelClient& client, const sak::ai::OpenAIResponseRequest& request) {
    QString failure;
    const auto connection = QObject::connect(&client,
                                             &sak::ai::ModelClient::requestFailed,
                                             [&failure](const QString& error) { failure = error; });
    client.createResponse(request);
    (void)QTest::qWaitFor([&client]() { return !client.isBusy(); }, 15'000);
    QObject::disconnect(connection);
    return failure;
}

}  // namespace

class AiChatSpendTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void settingDefaultsToOneDollarAndRoundTrips();
    void settingIsNeverWrittenThroughAJunction();
    void ledgerRefusesWhatWouldCrossTheCap();
    void aReopenedChatsCapCountsWhatItSpent();
    void unpricedModelIsRefusedWhileCapped();
    void localAndPlanAreNotCounted();
    void requestsUnderWayCountWithTheirReservations();
    void cappedRequestNamesTheOutputCapAndSettles();
    void uncappedRequestBytesAreUnchanged();
    void refusalSendsNothing();
    void noUsageKeepsTheReservationAsUncertain();
    void theChainsContextIsReserved();
    void aSubagentsTurnCountsAgainstTheSameChat();
    // Cap note 1 (coordinator ruling 2026-11-23): the input estimate from the last reported count.
    void aLongChatsReservationsStayUnderItsCap();
    void aProviderWithoutUsageReservesTheByteBound();
    void aChatsFirstTurnReservesTheByteBound();
};

void AiChatSpendTests::settingDefaultsToOneDollarAndRoundTrips() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("config/ai_chat_spend.json"));
    const auto missing = sak::ai::loadChatSpendSettings(path);
    QVERIFY(missing && missing->cap == std::optional<PicoUsd>(kUsd));
    QVERIFY(sak::ai::saveChatSpendSettings(path, {.cap = kUsd * 5 / 2}));
    const auto two_fifty = sak::ai::loadChatSpendSettings(path);
    QVERIFY(two_fifty && two_fifty->cap == std::optional<PicoUsd>(kUsd * 5 / 2));
    QVERIFY(sak::ai::saveChatSpendSettings(path, {.cap = std::nullopt}));
    const auto none = sak::ai::loadChatSpendSettings(path);
    QVERIFY(none && !none->cap.has_value());
    QVERIFY(!sak::ai::saveChatSpendSettings(path, {.cap = 0}));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(R"({"format_version":1,"chat_cap_usd":"a lot"})");
    file.close();
    QVERIFY(!sak::ai::loadChatSpendSettings(path));
}

void AiChatSpendTests::settingIsNeverWrittenThroughAJunction() {
    QTemporaryDir dir;
    QTemporaryDir outside;
    QVERIFY(dir.isValid());
    QVERIFY(outside.isValid());
    const QString canary_name = QStringLiteral("keep.txt");
    const QByteArray canary_bytes("the canary must survive");
    QVERIFY(sak::test::createCanary(outside.path(), canary_name, canary_bytes));
    const QString config = QDir(dir.path()).filePath(QStringLiteral("config"));
    QVERIFY(sak::test::createJunction(config, outside.path()));
    QVERIFY(!sak::ai::saveChatSpendSettings(
        QDir(config).filePath(QStringLiteral("ai_chat_spend.json")), {.cap = kUsd}));
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QVERIFY(sak::test::canaryIntact(outside.path(), canary_name, canary_bytes));
}

void AiChatSpendTests::ledgerRefusesWhatWouldCrossTheCap() {
    ChatSpendLedger ledger(kUsd);
    // 100,000 input tokens at $1 and 16,000 output at $2 per million: $0.132.
    const auto first = ledger.reserve(pricedAt(1, 2), QStringLiteral("m"), 100'000, 16'000);
    QVERIFY(first && first->counted);
    QCOMPARE(first->amount, PicoUsd{132'000'000'000});
    ledger.settle(*first, 900'000'000'000);  // $0.90
    QCOMPARE(ledger.settled(), PicoUsd{900'000'000'000});
    QCOMPARE(ledger.pending(), PicoUsd{0});
    const auto refused = ledger.reserve(pricedAt(1, 2), QStringLiteral("m"), 100'000, 16'000);
    QVERIFY(!refused);
    QCOMPARE(refused.error(),
             QStringLiteral("This chat has spent $0.9000 of its $1.0000 cap; this request could "
                            "cost up to $0.1320. Raise the cap or start a new chat."));
    ledger.setCap(2 * kUsd);  // raised: it fits again
    QVERIFY(ledger.reserve(pricedAt(1, 2), QStringLiteral("m"), 100'000, 16'000));
    ledger.startChat();       // a new chat starts at nothing
    QCOMPARE(ledger.settled(), PicoUsd{0});
    QCOMPARE(ledger.pending(), PicoUsd{0});
}

// A reopened chat's cap starts at what its usage.json says it spent, not at nothing (plan 9a, the
// P3a open item): a chat that spent $0.90 of $1.00 refuses a request that could cost $0.132.
void AiChatSpendTests::aReopenedChatsCapCountsWhatItSpent() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString usage_path = QDir(dir.path()).filePath(QStringLiteral("usage.json"));
    const auto write = [&usage_path](const QJsonObject& session_total) {
        QFile file(usage_path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        const QJsonObject root{{QStringLiteral("updated_at"),
                                QStringLiteral("2026-11-20T00:00:00Z")},
                               {QStringLiteral("last_turn"), QJsonObject{}},
                               {QStringLiteral("session_total"), session_total}};
        return file.write(QJsonDocument(root).toJson()) > 0;
    };
    ChatSpendLedger ledger(kUsd);
    // A chat that never wrote usage spent nothing.
    QVERIFY(sak::ai::resumeChatSpend(ledger, usage_path));
    QCOMPARE(ledger.settled(), PicoUsd{0});

    sak::ai::TokenUsage spent;
    spent.input_tokens = 1000;
    spent.output_tokens = 100;
    spent.total_tokens = 1100;
    spent.cost_pico_usd = 900'000'000'000;  // $0.90
    QVERIFY(write(sak::ai::TokenUsageTracker::toJson(spent)));
    QCOMPARE(sak::ai::chatSpendFromUsage(usage_path).value_or(-1), PicoUsd{900'000'000'000});
    QVERIFY(sak::ai::resumeChatSpend(ledger, usage_path));
    QCOMPARE(ledger.settled(), PicoUsd{900'000'000'000});
    QVERIFY(!ledger.reserve(pricedAt(1, 2), QStringLiteral("m"), 100'000, 16'000));

    // A record that is not one is refused, and the ledger keeps what it had.
    QJsonObject bad = sak::ai::TokenUsageTracker::toJson(spent);
    bad[QStringLiteral("cost_pico_usd")] = -5.0;
    QVERIFY(write(bad));
    QVERIFY(!sak::ai::chatSpendFromUsage(usage_path));
    QVERIFY(!sak::ai::resumeChatSpend(ledger, usage_path));
    QCOMPARE(ledger.settled(), PicoUsd{900'000'000'000});
    QVERIFY(write(QJsonObject{}));
    QVERIFY(!sak::ai::chatSpendFromUsage(usage_path));
}

void AiChatSpendTests::unpricedModelIsRefusedWhileCapped() {
    ChatSpendLedger capped(kUsd);
    const ModelPriceQuote unknown{};
    const auto refused = capped.reserve(unknown, QStringLiteral("mystery-1"), 10, 10);
    QVERIFY(!refused);
    QVERIFY(refused.error().contains(QStringLiteral("price of mystery-1 is not known")));
    ChatSpendLedger uncapped(std::nullopt);
    const auto allowed = uncapped.reserve(unknown, QStringLiteral("mystery-1"), 10, 10);
    QVERIFY(allowed && !allowed->counted);
    QVERIFY(!uncapped.counts(pricedAt(1, 2)));
}

void AiChatSpendTests::localAndPlanAreNotCounted() {
    ChatSpendLedger ledger(1);  // a cap nothing billed could fit
    for (const ModelPriceKind kind : {ModelPriceKind::NoCharge, ModelPriceKind::PlanUsage}) {
        const ModelPriceQuote quote{.kind = kind, .card = {}, .provenance = {}};
        QVERIFY(!ledger.counts(quote));
        const auto reservation = ledger.reserve(quote, QStringLiteral("m"), 1'000'000, 16'000);
        QVERIFY(reservation && !reservation->counted);
        ledger.settle(*reservation, std::nullopt);
    }
    QCOMPARE(ledger.uncertain(), PicoUsd{0});
}

void AiChatSpendTests::requestsUnderWayCountWithTheirReservations() {
    ChatSpendLedger ledger(kUsd / 4);  // $0.25
    const auto first = ledger.reserve(pricedAt(1, 2), QStringLiteral("m"), 100'000, 16'000);
    QVERIFY(first);
    QCOMPARE(ledger.pending(), PicoUsd{132'000'000'000});
    // A second request at once (two subagents): the first's reservation counts.
    QVERIFY(!ledger.reserve(pricedAt(1, 2), QStringLiteral("m"), 100'000, 16'000));
    ledger.settle(*first, std::nullopt);  // no usage: its reservation is uncertain spend
    QCOMPARE(ledger.uncertain(), PicoUsd{132'000'000'000});
    QCOMPARE(ledger.pending(), PicoUsd{0});
}

void AiChatSpendTests::cappedRequestNamesTheOutputCapAndSettles() {
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({answerWithUsage("r1")})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    auto spend = std::make_shared<ChatSpendLedger>(kUsd);
    client.setSpendLedger(spend);
    QVERIFY(run(client, loopRequest()).isEmpty());
    QCOMPARE(server.requests().size(), size_t{1});
    QVERIFY(server.requests().front().find(R"("max_output_tokens":16000)") != std::string::npos);
    // 1000 x $1 + 500 x $2 per million.
    QCOMPARE(spend->settled(), PicoUsd{2'000'000'000});
    QCOMPARE(spend->pending(), PicoUsd{0});
    QCOMPARE(spend->contextTokens(), qint64{1500});
}

void AiChatSpendTests::uncappedRequestBytesAreUnchanged() {
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({answerWithUsage("r1")}),
                                                  sak::test::sseReply({answerWithUsage("r2")})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    QVERIFY(run(client, loopRequest()).isEmpty());                           // no ledger at all
    client.setSpendLedger(std::make_shared<ChatSpendLedger>(std::nullopt));  // no cap set
    QVERIFY(run(client, loopRequest()).isEmpty());
    QCOMPARE(server.requests().size(), size_t{2});
    for (const std::string& sent : server.requests()) {
        QVERIFY(sent.find("max_output_tokens") == std::string::npos);
    }
    // A request that names its own cap keeps it while capped.
    sak::test::ScriptedLoopbackHttpServer named({sak::test::sseReply({answerWithUsage("r3")})});
    const auto named_vendors = pricedLoop(named.origin());
    sak::ai::ModelClient capped(sak::test::loopCredentials(), &*named_vendors);
    capped.setSpendLedger(std::make_shared<ChatSpendLedger>(kUsd));
    sak::ai::OpenAIResponseRequest request = loopRequest();
    request.max_output_tokens = 900;
    QVERIFY(run(capped, request).isEmpty());
    QVERIFY(named.requests().front().find(R"("max_output_tokens":900)") != std::string::npos);
}

void AiChatSpendTests::refusalSendsNothing() {
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({answerWithUsage("r1")})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    client.setSpendLedger(std::make_shared<ChatSpendLedger>(kUsd / 1000));  // $0.001
    const QString failure = run(client, loopRequest());
    QVERIFY2(failure.contains(QStringLiteral("Raise the cap or start a new chat")),
             qPrintable(failure));
    QVERIFY(server.requests().empty());
    // An unpriced model is refused while capped, before a byte is sent.
    sak::ai::OpenAIResponseRequest unpriced = loopRequest();
    unpriced.model = QStringLiteral("tool-model-unpriced");
    client.setSpendLedger(std::make_shared<ChatSpendLedger>(kUsd));
    QVERIFY(run(client, unpriced).contains(QStringLiteral("is not known")));
    QVERIFY(server.requests().empty());
}

void AiChatSpendTests::noUsageKeepsTheReservationAsUncertain() {
    sak::test::ScriptedLoopbackHttpServer server({serverError()});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    auto spend = std::make_shared<ChatSpendLedger>(kUsd);
    client.setSpendLedger(spend);
    QVERIFY(!run(client, loopRequest()).isEmpty());
    QCOMPARE(server.requests().size(), size_t{1});
    // The whole worst case stays: at least the 16,000 output tokens at $2 per million.
    QVERIFY(spend->uncertain() >= PicoUsd{32'000'000'000});
    QCOMPARE(spend->settled(), PicoUsd{0});
    QCOMPARE(spend->pending(), PicoUsd{0});
}

// A vendor that keeps the conversation reads the chain so far: the last turn's 1,500 reported
// tokens are reserved at the input rate with the body's bytes.
void AiChatSpendTests::theChainsContextIsReserved() {
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({answerWithUsage("r1")}), serverError(), serverError()});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    auto spend = std::make_shared<ChatSpendLedger>(kUsd);
    client.setSpendLedger(spend);
    QVERIFY(run(client, loopRequest()).isEmpty());
    QVERIFY(!run(client, loopRequest()).isEmpty());  // a fresh request: no chain
    const PicoUsd fresh = spend->uncertain();
    sak::ai::OpenAIResponseRequest chained = loopRequest();
    chained.previous_response_id = QStringLiteral("r1");
    QVERIFY(!run(client, chained).isEmpty());
    const PicoUsd with_chain = spend->uncertain() - fresh;
    // 1,500 tokens at $1 per million, beyond the few bytes previous_response_id adds.
    QVERIFY2(with_chain - fresh >= PicoUsd{1'500'000'000},
             qPrintable(QStringLiteral("%1 then %2").arg(fresh).arg(with_chain)));
}

void AiChatSpendTests::aSubagentsTurnCountsAgainstTheSameChat() {
    sak::test::ScriptedLoopbackHttpServer server({sak::test::sseReply({answerWithUsage("r1")})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin());
    QVERIFY(vendors);
    auto spend = std::make_shared<ChatSpendLedger>(kUsd);
    sak::ai::MultiVendorModelClient subagent(sak::test::loopCredentials(), &*vendors);
    subagent.setSpendLedger(spend);
    sak::ai::IAiModelClient::Request request;
    request.vendor_id = sak::test::kLoopVendor;
    request.model = sak::test::kLoopToolModel;
    request.objective = QStringLiteral("check the disk");
    const auto token = sak::ai::CancellationToken::createRoot(QStringLiteral("chat-spend"));
    const auto response = subagent.invoke(request, token);
    QVERIFY2(response.success, qPrintable(response.error_message));
    QCOMPARE(spend->settled(), PicoUsd{2'000'000'000});
    QVERIFY(server.requests().front().find(R"("max_output_tokens":16000)") != std::string::npos);
}

namespace {

/// A completed answer reporting @p input_tokens in and @p output_tokens out.
std::string answerReporting(const std::string& id, qint64 input_tokens, qint64 output_tokens) {
    return sak::test::sseData(R"({"type":"response.completed","response":{"id":")" + id +
                              R"(","status":"completed","output":[)" +
                              sak::test::messageItem("noted") + R"(],"usage":{"input_tokens":)" +
                              std::to_string(input_tokens) + R"(,"output_tokens":)" +
                              std::to_string(output_tokens) + R"(,"total_tokens":)" +
                              std::to_string(input_tokens + output_tokens) + "}}}");
}

/// A completed answer with no usage (a provider that does not report it).
std::string answerWithoutUsage(const std::string& id) {
    return sak::test::sseData(R"({"type":"response.completed","response":{"id":")" + id +
                              R"(","status":"completed","output":[)" +
                              sak::test::messageItem("noted") + "]}}");
}

/// A request whose input is @p bytes of plain words (the conversation so far, as a vendor that
/// keeps no conversation is sent it).
sak::ai::OpenAIResponseRequest growingRequest(qsizetype bytes) {
    sak::ai::OpenAIResponseRequest request = loopRequest();
    const QString word = QStringLiteral("journal ");
    request.input = word.repeated(bytes / word.size());
    return request;
}

/// The body of each request @p server received.
QVector<qint64> bodySizes(const sak::test::ScriptedLoopbackHttpServer& server) {
    QVector<qint64> sizes;
    for (const std::string& raw : server.requests()) {
        const size_t head_end = raw.find("\r\n\r\n");
        sizes.append(
            head_end == std::string::npos ? 0 : static_cast<qint64>(raw.size() - head_end - 4));
    }
    return sizes;
}

/// The worst case the cap reserves for @p input_tokens in at $1 and 16,000 out at $2 per million.
PicoUsd worstAt(qint64 input_tokens) {
    return sak::ai::reserveCost(*pricedAt(1, 2).card, input_tokens, sak::ai::kChatCapOutputTokens);
}

constexpr int kLongChatTurns = 20;
constexpr qsizetype kTurnGrowthBytes = 8000;
constexpr qint64 kTokensPerTurn = 2000;  // the vendor's count: 4 bytes a token
constexpr qint64 kAnswerTokens = 10;

}  // namespace

// A 20-turn chat whose conversation grows 8,000 bytes a turn (2,000 tokens, as the vendor reports):
// it spends about $0.42 of a $0.50 cap. With the byte bound (8,000 x k tokens reserved at turn k)
// turn 19 was refused ($0.342 spent + $0.184 reserved); from the last reported count plus the
// bytes added since at 2 bytes a token every turn fits, and so does its spend.
void AiChatSpendTests::aLongChatsReservationsStayUnderItsCap() {
    std::vector<sak::test::LoopbackHttpReply> replies;
    for (int turn = 1; turn <= kLongChatTurns; ++turn) {
        replies.push_back(sak::test::sseReply(
            {answerReporting("r" + std::to_string(turn), kTokensPerTurn * turn, kAnswerTokens)}));
    }
    sak::test::ScriptedLoopbackHttpServer server(std::move(replies));
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin(), false);
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    constexpr PicoUsd kCap = kUsd / 2;
    auto spend = std::make_shared<ChatSpendLedger>(kCap);
    client.setSpendLedger(spend);
    PicoUsd spent = 0;
    for (int turn = 1; turn <= kLongChatTurns; ++turn) {
        const QString failure = run(client, growingRequest(kTurnGrowthBytes * turn));
        QVERIFY2(failure.isEmpty(),
                 qPrintable(QStringLiteral("turn %1: %2").arg(turn).arg(failure)));
        const std::optional<PicoUsd> cost =
            sak::ai::settleCost(*pricedAt(1, 2).card,
                                {.input_tokens = kTokensPerTurn * turn,
                                 .cached_input_tokens = 0,
                                 .cache_write_tokens = 0,
                                 .output_tokens = kAnswerTokens});
        QVERIFY(cost.has_value());
        spent += *cost;
    }
    QCOMPARE(server.requests().size(), size_t{kLongChatTurns});
    QCOMPARE(spend->settled(), spent);
    QVERIFY(spent < kCap);
    QCOMPARE(spend->uncertain(), PicoUsd{0});
    QCOMPARE(spend->pending(), PicoUsd{0});
}

// A provider that reports no usage: every turn reserves the byte bound and keeps it as uncertain.
// One that reported a count and then did not: the turn after the missing count is back on the byte
// bound.
void AiChatSpendTests::aProviderWithoutUsageReservesTheByteBound() {
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({answerReporting("r1", kTokensPerTurn, kAnswerTokens)}),
         sak::test::sseReply({answerWithoutUsage("r2")}),
         sak::test::sseReply({answerWithoutUsage("r3")})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin(), false);
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    auto spend = std::make_shared<ChatSpendLedger>(kUsd);
    client.setSpendLedger(spend);
    QVERIFY(run(client, growingRequest(kTurnGrowthBytes)).isEmpty());
    QVERIFY(run(client, growingRequest(2 * kTurnGrowthBytes)).isEmpty());
    const PicoUsd second = spend->uncertain();
    QVERIFY(run(client, growingRequest(3 * kTurnGrowthBytes)).isEmpty());
    const PicoUsd third = spend->uncertain() - second;
    const QVector<qint64> bodies = bodySizes(server);
    QCOMPARE(bodies.size(), qsizetype{3});
    // The second turn still had the first's count: well under its byte bound.
    QVERIFY2(second < worstAt(bodies.at(1)), qPrintable(QString::number(second)));
    // The third had none (the second reported no usage): the byte bound exactly.
    QCOMPARE(third, worstAt(bodies.at(2)));
}

// A chat's first turn has no count to start from: the byte bound. A new chat (startChat) starts
// over, even on a client whose last turn reported one.
void AiChatSpendTests::aChatsFirstTurnReservesTheByteBound() {
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({answerWithoutUsage("r1")}),
         sak::test::sseReply({answerReporting("r2", kTokensPerTurn, kAnswerTokens)}),
         sak::test::sseReply({answerWithoutUsage("r3")})});
    QVERIFY(server.listening());
    const auto vendors = pricedLoop(server.origin(), false);
    QVERIFY(vendors);
    sak::ai::ModelClient client(sak::test::loopCredentials(), &*vendors);
    auto spend = std::make_shared<ChatSpendLedger>(kUsd);
    client.setSpendLedger(spend);
    QVERIFY(run(client, growingRequest(kTurnGrowthBytes)).isEmpty());
    const PicoUsd first = spend->uncertain();
    QVERIFY(run(client, growingRequest(kTurnGrowthBytes)).isEmpty());  // reports a count
    spend->startChat();
    QVERIFY(run(client, growingRequest(2 * kTurnGrowthBytes)).isEmpty());
    const PicoUsd new_chat = spend->uncertain();
    const QVector<qint64> bodies = bodySizes(server);
    QCOMPARE(bodies.size(), qsizetype{3});
    QCOMPARE(first, worstAt(bodies.at(0)));
    QCOMPARE(new_chat, worstAt(bodies.at(2)));  // startChat cleared the spend: this turn's alone
}

QTEST_GUILESS_MAIN(AiChatSpendTests)
#include "test_ai_chat_spend.moc"
