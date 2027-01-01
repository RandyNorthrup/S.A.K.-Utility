// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_live_run.cpp
/// @brief The live run's guards against a loopback vendor with fake keys (no network, no key).
///
/// tests/support/ai_live_run.cpp is what test_ai_live_vendors runs against the real vendors. Here
/// the same code runs against a scripted loopback vendor (support/loopback_model_vendor.h): a
/// vendor whose variable is unset is not run and nothing is sent; a key of no known shape is
/// refused before anything is sent; a clean run passes every scenario and writes its captures and
/// record with the credential header "<redacted>"; a scenario that does not fit the requests, the
/// settled or the uncertain allowance ends the vendor; a charge above its reservation stops the
/// whole run; an answer with no usage keeps its reservation as uncertain; a capture holding the key
/// is not written; a 2xx answer the wire refuses is reported as a contract contradiction; a price
/// read from the vendor's own list is exact.

#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_secret_redaction.h"

#include "../support/ai_live_run.h"
#include "../support/loopback_http_server.h"
#include "../support/loopback_model_vendor.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <cstdint>
#include <string>
#include <vector>

using sak::test::live::LiveCaps;
using sak::test::live::LiveRun;
using sak::test::live::LiveVendorPlan;
using sak::test::live::LiveVendorResult;
using sak::test::live::LiveVerdict;

namespace {

const QString kKeyVariable = QStringLiteral("SAK_LIVE_LOOP_KEY_FILE");
constexpr int kRequestsCap = 20;
constexpr qint64 kHugeInputTokens = 900'000'000;
constexpr int kScenarioCount = 4;
constexpr int kCleanRunRequests = 5;
constexpr sak::ai::PicoUsd kOnePico = 1;
constexpr sak::ai::PicoUsd kSevenMicroUsd = 7'000'000;  // 3 input at $1/M + 2 output at $2/M

/// A fake key of a shape the redactor knows (sk-), built from parts.
QString fakeKey() {
    return QStringLiteral("sk-") + QStringLiteral("livecontract") + QString(28, QLatin1Char('q'));
}

sak::ai::ModelPriceCard testPrice() {
    sak::ai::ModelPriceCard price;
    price.input = *sak::ai::parseUsdPerMillion(QStringLiteral("1.00"));
    price.output = *sak::ai::parseUsdPerMillion(QStringLiteral("2.00"));
    return price;
}

LiveVendorPlan loopPlan(LiveCaps caps = {.max_requests = kRequestsCap,
                                         .max_settled = sak::ai::kPicoUsdPerUsd,
                                         .max_uncertain = sak::ai::kPicoUsdPerUsd}) {
    return {.vendor_id = sak::test::kLoopVendor,
            .key_variable = kKeyVariable,
            .caps = caps,
            .candidates = {{.model = sak::test::kLoopToolModel,
                            .price = testPrice(),
                            .price_source = QStringLiteral("the test's own table"),
                            .effort = {},
                            .refused = {}}},
            .thinking_probe = {}};
}

std::string modelsReply() {
    return R"({"data":[{"id":"tool-model-1"}]})";
}

std::string completedWithUsage(const std::string& id,
                               const std::string& items,
                               const std::string& usage) {
    return sak::test::sseData(R"({"type":"response.completed","response":{"id":")" + id +
                              R"(","status":"completed","output":[)" + items + "]" + usage + "}}");
}

/// The five answers of a clean run: the list, the invalid model's 404, the streamed marker, the
/// tool call and the answer after it.
std::vector<sak::test::LoopbackHttpReply> cleanReplies(
    const std::string& plain_answer = sak::test::completedEvent("SAKLIVE")) {
    return {
        sak::test::jsonReply(200, modelsReply()),
        sak::test::jsonReply(
            404,
            R"({"error":{"message":"The model does not exist","type":"invalid_request_error"}})"),
        sak::test::sseReply({sak::test::deltaEvent("SAKLIVE"), plain_answer}),
        sak::test::sseReply({sak::test::completedEventWith(
            "resp_t", sak::test::functionCallItem("call_1", "sak_session_search"))}),
        sak::test::sseReply(
            {sak::test::completedEventWith("resp_2", sak::test::messageItem("PEREGRINE"))})};
}

/// A run folder, a key file and the environment the live run reads.
class LiveFixture {
public:
    explicit LiveFixture(const QString& key = fakeKey()) {
        m_run_dir = m_dir.filePath(QStringLiteral("run"));
        if (!key.isEmpty()) {
            m_key_file = m_dir.filePath(QStringLiteral("loop.key"));
            QFile file(m_key_file);
            m_ok = file.open(QIODevice::WriteOnly) && file.write(key.toUtf8() + "\n") > 0;
        }
    }

    [[nodiscard]] bool ok() const { return m_dir.isValid() && m_ok; }
    void set(const QString& name, const QString& value) { m_extra.insert(name, value); }
    [[nodiscard]] const QString& runDir() const { return m_run_dir; }

    [[nodiscard]] std::function<QString(const QString&)> environment() const {
        QHash<QString, QString> values{
            {QString::fromLatin1(sak::test::live::kLiveRunDirVariable), m_run_dir}};
        if (!m_key_file.isEmpty()) {
            values.insert(kKeyVariable, m_key_file);
        }
        values.insert(m_extra);
        return [values](const QString& name) {
            return values.value(name);
        };
    }

private:
    QTemporaryDir m_dir;
    QString m_run_dir;
    QString m_key_file;
    QHash<QString, QString> m_extra;
    bool m_ok{true};
};

struct Outcome {
    QVector<LiveVendorResult> results;
    QString stop_reason;
    QString record_refused;
    QString record;
    size_t requests{0};
    /// Each request's JSON body as the loopback vendor received it (empty for a GET).
    QVector<QJsonObject> bodies;
};

/// How a contract run loads its key: directly (a test not about the vault) or through the key
/// vault, as the shipped chat and every real run do.
enum class KeyRoute : std::uint8_t {
    Direct,
    Vault,
};

Outcome runAgainst(std::vector<sak::test::LoopbackHttpReply> replies,
                   const LiveFixture& fixture,
                   const QVector<LiveVendorPlan>& plans,
                   KeyRoute key_route = KeyRoute::Direct) {
    Outcome out;
    sak::test::ScriptedLoopbackHttpServer server(std::move(replies));
    const auto vendors = sak::test::loopbackVendors(server.origin());
    if (!server.listening() || !vendors) {
        out.stop_reason = QStringLiteral("TEST: no loopback vendor");
        return out;
    }
    LiveRun run({.environment = fixture.environment(),
                 .vendors = &*vendors,
                 .run_id = QStringLiteral("contract"),
                 .key_through_vault = key_route == KeyRoute::Vault});
    out.results = run.run(plans);
    out.stop_reason = run.stopReason();
    out.record_refused = run.writeRecord(out.results);
    QFile record(QDir(fixture.runDir()).filePath(QStringLiteral("record.md")));
    if (record.open(QIODevice::ReadOnly)) {
        out.record = QString::fromUtf8(record.readAll());
    }
    const std::vector<std::string> received = server.requests();
    out.requests = received.size();
    const std::string head_end_mark = "\r\n\r\n";
    for (const std::string& raw : received) {
        const size_t head_end = raw.find(head_end_mark);
        const std::string body = head_end == std::string::npos
                                     ? std::string()
                                     : raw.substr(head_end + head_end_mark.size());
        out.bodies.append(QJsonDocument::fromJson(QByteArray::fromStdString(body)).object());
    }
    return out;
}

/// The output cap a request body names (the Responses wire's field, or the chat wires' own).
int outputCapOf(const QJsonObject& body) {
    return body.value(QStringLiteral("max_output_tokens"))
        .toInt(body.value(QStringLiteral("max_tokens")).toInt());
}

const sak::test::live::LiveScenario* scenarioNamed(const LiveVendorResult& result,
                                                   const QString& name) {
    for (const auto& scenario : result.scenarios) {
        if (scenario.name == name) {
            return &scenario;
        }
    }
    return nullptr;
}

QStringList filesUnder(const QString& root) {
    QStringList files;
    QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        files.append(it.next());
    }
    return files;
}

}  // namespace

class AiLiveRunTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void variableUnsetIsNotRunAndSendsNothing();
    void keyOfNoKnownShapeIsRefusedBeforeAnythingIsSent();
    void cleanRunPassesAndWritesItsCapturesAndRecord();
    void scenarioOverTheSettledAllowanceEndsTheVendor();
    void scenarioOverTheRequestAllowanceEndsTheVendor();
    void scenarioOverTheUncertainAllowanceEndsTheVendor();
    void chargeAboveItsReservationStopsTheWholeRun();
    void answerWithNoUsageKeepsItsReservationAsUncertain();
    void captureHoldingTheKeyIsNotWritten();
    void refusedAnswerOfA2xxIsAContractContradiction();
    void priceReadFromTheVendorsListIsExact();
    void scansFindKeysAndShapesButNotThePlaceholder();
    void onlyTheScenariosAskedForRun();
    void anUnknownScenarioIsRefusedBeforeAnythingIsSent();
    void probeSendsNothingWhenTheWireHasNoOffForm();
    void theCheapestListedToolCallingCandidateTheVendorHasNotRefusedIsChosen();
    void noCandidateToChooseEndsTheVendorAfterTheList();
    // Round 4 (2026-11-22): the shipped chat's routes.
    void theKeyComesFromTheVaultWhichIsDeletedAfter();
    void billedRequestsGoUnderTheChatsCap();
    void theVaultIsMadeInTheRunFolderOrNothingIsSent();
    void theToolRoundTripAdmitsItsAnswerOnItsOwn();
    void theAnswerIsRefusedWhenTheCallLeftNoUsage();
};

void AiLiveRunTests::variableUnsetIsNotRunAndSendsNothing() {
    const LiveFixture fixture(QString{});
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(), fixture, {loopPlan()});
    QCOMPARE(out.results.size(), 1);
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::NotRun);
    QVERIFY2(result.reason.contains(kKeyVariable + QStringLiteral(" is not set")),
             qPrintable(result.reason));
    QCOMPARE(out.requests, size_t{0});
    QCOMPARE(result.scenarios.size(), kScenarioCount);
    for (const auto& scenario : result.scenarios) {
        QCOMPARE(scenario.verdict, LiveVerdict::NotRun);
    }
    QVERIFY2(out.record_refused.isEmpty(), qPrintable(out.record_refused));
    QVERIFY(out.record.contains(QStringLiteral("| loop | not run |")));
}

void AiLiveRunTests::keyOfNoKnownShapeIsRefusedBeforeAnythingIsSent() {
    const LiveFixture fixture(sak::test::loopTestKey());  // long enough, of no vendor's shape
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(), fixture, {loopPlan()});
    QCOMPARE(out.results.first().verdict, LiveVerdict::Refused);
    QVERIFY(out.results.first().reason.contains(QStringLiteral("shape")));
    QCOMPARE(out.requests, size_t{0});
}

void AiLiveRunTests::cleanRunPassesAndWritesItsCapturesAndRecord() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(), fixture, {loopPlan()});
    const LiveVendorResult& result = out.results.first();
    QVERIFY2(result.verdict == LiveVerdict::Passed, qPrintable(result.reason));
    QVERIFY(out.stop_reason.isEmpty());
    for (const auto& scenario : result.scenarios) {
        QVERIFY2(scenario.verdict == LiveVerdict::Passed, qPrintable(scenario.name));
    }
    QCOMPARE(out.requests, size_t{kCleanRunRequests});
    QCOMPARE(result.requests, kCleanRunRequests);
    QCOMPARE(result.settled, 3 * kSevenMicroUsd);  // three billed answers of 3 in, 2 out
    QCOMPARE(result.uncertain, sak::ai::PicoUsd{0});
    QCOMPARE(result.auth_header, QStringLiteral("Authorization"));
    QCOMPARE(result.captures_written.size(), kCleanRunRequests);
    QVERIFY(result.captures_refused.isEmpty());
    const QStringList files = filesUnder(fixture.runDir());
    QCOMPARE(files.size(), kCleanRunRequests + 1);  // the captures and record.md
    for (const QString& path : files) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY2(!bytes.contains(fakeKey().toUtf8()), qPrintable(path));
        if (path.endsWith(QStringLiteral(".json"))) {
            const QJsonObject capture = QJsonDocument::fromJson(bytes).object();
            QCOMPARE(capture.value(QStringLiteral("provider")).toString(), sak::test::kLoopVendor);
            QCOMPARE(capture.value(QStringLiteral("request"))
                         .toObject()
                         .value(QStringLiteral("headers"))
                         .toObject()
                         .value(QStringLiteral("Authorization"))
                         .toString(),
                     QStringLiteral("<redacted>"));
        }
    }
    QVERIFY2(out.record_refused.isEmpty(), qPrintable(out.record_refused));
    QVERIFY(out.record.contains(QStringLiteral("| loop | passed | tool-model-1 | 5 |")));
}

// Nothing is spent yet and the streamed answer's worst case is more than the whole allowance: it
// is not started, and the vendor ends there (the free list and invalid-model calls ran).
void AiLiveRunTests::scenarioOverTheSettledAllowanceEndsTheVendor() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(),
                                   fixture,
                                   {loopPlan({.max_requests = kRequestsCap,
                                              .max_settled = kOnePico,
                                              .max_uncertain = sak::ai::kPicoUsdPerUsd})});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Refused);
    QCOMPARE(scenarioNamed(result, QStringLiteral("streamed-answer"))->verdict,
             LiveVerdict::Refused);
    QCOMPARE(scenarioNamed(result, QStringLiteral("tool-round-trip"))->verdict,
             LiveVerdict::NotRun);
    QVERIFY(result.reason.contains(QStringLiteral("could cost up to")));
    QCOMPARE(out.requests, size_t{2});
}

void AiLiveRunTests::scenarioOverTheRequestAllowanceEndsTheVendor() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(),
                                   fixture,
                                   {loopPlan({.max_requests = 3,
                                              .max_settled = sak::ai::kPicoUsdPerUsd,
                                              .max_uncertain = sak::ai::kPicoUsdPerUsd})});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Refused);
    QCOMPARE(scenarioNamed(result, QStringLiteral("tool-round-trip"))->verdict,
             LiveVerdict::Refused);
    QVERIFY(result.reason.contains(QStringLiteral("request cap")));
    QCOMPARE(out.requests, size_t{3});
}

void AiLiveRunTests::scenarioOverTheUncertainAllowanceEndsTheVendor() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(),
                                   fixture,
                                   {loopPlan({.max_requests = kRequestsCap,
                                              .max_settled = sak::ai::kPicoUsdPerUsd,
                                              .max_uncertain = kOnePico})});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Refused);
    QCOMPARE(scenarioNamed(result, QStringLiteral("streamed-answer"))->verdict,
             LiveVerdict::Refused);
    QVERIFY(result.reason.contains(QStringLiteral("no usage")));
    QCOMPARE(out.requests, size_t{2});
}

// The streamed answer reports far more input than its request could hold: unexpected billing,
// and nothing more is started anywhere, the next vendor included.
void AiLiveRunTests::chargeAboveItsReservationStopsTheWholeRun() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const std::string huge = completedWithUsage(
        "resp_1",
        sak::test::messageItem("SAKLIVE"),
        R"(,"usage":{"input_tokens":)" + std::to_string(kHugeInputTokens) +
            R"(,"output_tokens":2,"total_tokens":)" + std::to_string(kHugeInputTokens + 2) + "}");
    const Outcome out = runAgainst(cleanReplies(huge), fixture, {loopPlan(), loopPlan()});
    QVERIFY2(out.stop_reason.startsWith(QStringLiteral("unexpected billing")),
             qPrintable(out.stop_reason));
    QCOMPARE(out.results.size(), 2);
    QCOMPARE(out.results.at(0).verdict, LiveVerdict::Failed);
    QCOMPARE(scenarioNamed(out.results.at(0), QStringLiteral("tool-round-trip"))->verdict,
             LiveVerdict::NotRun);
    QCOMPARE(out.results.at(1).verdict, LiveVerdict::NotRun);
    QVERIFY(out.results.at(1).reason.contains(QStringLiteral("the run was stopped")));
    QCOMPARE(out.requests, size_t{3});
    QVERIFY(out.record.contains(QStringLiteral("Whole run stopped: unexpected billing")));
}

void AiLiveRunTests::answerWithNoUsageKeepsItsReservationAsUncertain() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const std::string no_usage =
        completedWithUsage("resp_1", sak::test::messageItem("SAKLIVE"), "");
    const Outcome out = runAgainst(cleanReplies(no_usage), fixture, {loopPlan()});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Failed);
    const auto* streamed = scenarioNamed(result, QStringLiteral("streamed-answer"));
    QVERIFY(streamed != nullptr);
    QVERIFY(streamed->reservation > 0);
    QCOMPARE(streamed->settled, sak::ai::PicoUsd{0});
    QCOMPARE(streamed->uncertain, streamed->reservation);  // one attempt: its whole reservation
    QCOMPARE(result.uncertain, streamed->reservation);
}

// The streamed answer echoes the key: that capture is refused, the others are written, and the
// vendor does not pass.
void AiLiveRunTests::captureHoldingTheKeyIsNotWritten() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const std::string echo = sak::test::completedEvent("SAKLIVE " + fakeKey().toStdString());
    const Outcome out = runAgainst(cleanReplies(echo), fixture, {loopPlan()});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.captures_refused.size(), 1);
    QVERIFY(result.captures_refused.first().startsWith(
        QStringLiteral("captures/loop/03-streamed-answer.json")));
    QCOMPARE(result.captures_written.size(), kCleanRunRequests - 1);
    QVERIFY(!QFile::exists(
        QDir(fixture.runDir()).filePath(QStringLiteral("captures/loop/03-streamed-answer.json"))));
    QCOMPARE(result.verdict, LiveVerdict::Failed);
    QVERIFY(out.record_refused.isEmpty());
    QVERIFY(!out.record.contains(fakeKey()));
    for (const QString& path : filesUnder(fixture.runDir())) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY2(!file.readAll().contains(fakeKey().toUtf8()), qPrintable(path));
    }
}

void AiLiveRunTests::refusedAnswerOfA2xxIsAContractContradiction() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const std::string broken = sak::test::sseData("{not json");
    const Outcome out = runAgainst(cleanReplies(broken), fixture, {loopPlan()});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Failed);
    const auto* streamed = scenarioNamed(result, QStringLiteral("streamed-answer"));
    QVERIFY2(streamed->note.startsWith(QStringLiteral("contract:")), qPrintable(streamed->note));
    QCOMPARE(scenarioNamed(result, QStringLiteral("tool-round-trip"))->verdict,
             LiveVerdict::NotRun);
    QCOMPARE(out.requests, size_t{3});
}

// OpenRouter's list prices per token ("0.000001" is $1 per million): the card is exact, so three
// answers of 3 input and 2 output tokens settle at exactly three times $0.000007; a candidate the
// list does not price is not run.
void AiLiveRunTests::priceReadFromTheVendorsListIsExact() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    std::vector<sak::test::LoopbackHttpReply> replies = cleanReplies();
    replies.front() = sak::test::jsonReply(
        200,
        R"({"data":[{"id":"tool-model-0"},{"id":"tool-model-1","pricing":{"prompt":"0.000001","completion":"0.000002"}}]})");
    LiveVendorPlan plan = loopPlan();
    plan.price_from_list = true;
    plan.candidates = {{.model = QStringLiteral("tool-model-0"),
                        .price = {},
                        .price_source = QStringLiteral("list"),
                        .effort = {},
                        .refused = {}},
                       {.model = sak::test::kLoopToolModel,
                        .price = {},
                        .price_source = QStringLiteral("list"),
                        .effort = {},
                        .refused = {}}};
    const Outcome out = runAgainst(std::move(replies), fixture, {plan});
    const LiveVendorResult& result = out.results.first();
    QVERIFY2(result.verdict == LiveVerdict::Passed, qPrintable(result.reason));
    QCOMPARE(result.model, sak::test::kLoopToolModel);
    QCOMPARE(result.settled, 3 * kSevenMicroUsd);
}

void AiLiveRunTests::scansFindKeysAndShapesButNotThePlaceholder() {
    const QString plain = QStringLiteral("Zq8vR2mN4pL6") + QStringLiteral("tY1wX3cB9nM7");
    const QStringList keys{plain};
    QVERIFY(sak::test::live::liveTextHoldsASecret(QStringLiteral("echo ") + plain, keys));
    QVERIFY(!sak::test::live::liveTextHoldsASecret(QStringLiteral("echo ") + plain, {}));
    QVERIFY(sak::test::live::liveTextHoldsASecret(QStringLiteral("token ") + fakeKey(), {}));
    QVERIFY(!sak::test::live::liveTextHoldsASecret(QStringLiteral("<redacted>"), keys));
    const QJsonObject capture{
        {QStringLiteral("headers"),
         QJsonObject{{QStringLiteral("Authorization"), QStringLiteral("<redacted>")}}},
        {QStringLiteral("body"),
         QJsonObject{{QStringLiteral("list"), QJsonArray{QStringLiteral("a"), plain}}}}};
    QVERIFY(sak::test::live::liveJsonHoldsASecret(capture, keys));
    QVERIFY(!sak::test::live::liveJsonHoldsASecret(capture, {}));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString run_dir = dir.filePath(QStringLiteral("run"));
    LiveRun run({.environment = [run_dir](const QString&) { return run_dir; }, .run_id = {}});
    QVERIFY(!run.writeScanned(QStringLiteral("x.md"), plain.toUtf8(), true).isEmpty());
    QVERIFY(!QFile::exists(QDir(run_dir).filePath(QStringLiteral("x.md"))));
    QVERIFY(run.writeScanned(QStringLiteral("y.md"), QByteArrayLiteral("clean"), false).isEmpty());
    QVERIFY(QFile::exists(QDir(run_dir).filePath(QStringLiteral("y.md"))));
}

// SAK_LIVE_LOOP_SCENARIOS names what a second live run repeats: the free list, then only those
// scenarios; the rest are "not run" with the reason, and the vendor passes on what it ran.
void AiLiveRunTests::onlyTheScenariosAskedForRun() {
    LiveFixture fixture;
    QVERIFY(fixture.ok());
    fixture.set(QStringLiteral("SAK_LIVE_LOOP_SCENARIOS"), QStringLiteral(" streamed-answer "));
    const Outcome out = runAgainst({sak::test::jsonReply(200, modelsReply()),
                                    sak::test::sseReply({sak::test::deltaEvent("SAKLIVE"),
                                                         sak::test::completedEvent("SAKLIVE")})},
                                   fixture,
                                   {loopPlan()});
    const LiveVendorResult& result = out.results.first();
    QVERIFY2(result.verdict == LiveVerdict::Passed, qPrintable(result.reason));
    QCOMPARE(out.requests, size_t{2});
    QCOMPARE(scenarioNamed(result, QStringLiteral("streamed-answer"))->verdict,
             LiveVerdict::Passed);
    for (const char* name : {"invalid-model", "tool-round-trip"}) {
        const auto* scenario = scenarioNamed(result, QString::fromLatin1(name));
        QCOMPARE(scenario->verdict, LiveVerdict::NotRun);
        QCOMPARE(scenario->note, QStringLiteral("not asked for in SAK_LIVE_LOOP_SCENARIOS"));
    }
}

void AiLiveRunTests::anUnknownScenarioIsRefusedBeforeAnythingIsSent() {
    LiveFixture fixture;
    QVERIFY(fixture.ok());
    fixture.set(QStringLiteral("SAK_LIVE_LOOP_SCENARIOS"),
                QStringLiteral("streamed-answer,everything"));
    const Outcome out = runAgainst(cleanReplies(), fixture, {loopPlan()});
    QCOMPARE(out.results.first().verdict, LiveVerdict::Refused);
    QVERIFY(out.results.first().reason.contains(QStringLiteral("everything")));
    QCOMPARE(out.requests, size_t{0});
}

// The probe asks for thinking off and expects the wire to send the row's off form; a row that names
// none (the loopback vendor) sends nothing and fails, rather than spending a call on another form.
void AiLiveRunTests::probeSendsNothingWhenTheWireHasNoOffForm() {
    LiveFixture fixture;
    QVERIFY(fixture.ok());
    fixture.set(QStringLiteral("SAK_LIVE_LOOP_SCENARIOS"), QStringLiteral("thinking-off-probe"));
    LiveVendorPlan plan = loopPlan();
    plan.thinking_probe = {{.model = sak::test::kLoopToolModel,
                            .price = testPrice(),
                            .price_source = QStringLiteral("the test's own table"),
                            .effort = {},
                            .refused = {}}};
    const Outcome out = runAgainst(cleanReplies(), fixture, {plan});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Failed);
    const auto* probe = scenarioNamed(result, QStringLiteral("thinking-off-probe"));
    QVERIFY2(probe->note.startsWith(QStringLiteral("the wire sends no between_tools")),
             qPrintable(probe->note));
    QCOMPARE(probe->requests, 0);
    QCOMPARE(out.requests, size_t{1});  // the list only
}

namespace {

sak::test::live::LiveCandidate priced(const char* model, const char* input, const char* output) {
    sak::ai::ModelPriceCard price;
    price.input = *sak::ai::parseUsdPerMillion(QString::fromLatin1(input));
    price.output = *sak::ai::parseUsdPerMillion(QString::fromLatin1(output));
    return {.model = QString::fromLatin1(model),
            .price = price,
            .price_source = QStringLiteral("the test's own table"),
            .effort = {},
            .refused = {}};
}

/// Cheaper candidates the run must pass over, each for one reason, ahead of the two it may take.
QVector<sak::test::live::LiveCandidate> choiceCandidates() {
    sak::test::live::LiveCandidate refused = priced("tool-model-4", "0.01", "0.01");
    refused.refused = QStringLiteral("the vendor's answer in an earlier run");
    return {priced("tool-model-1", "1.00", "2.00"),
            priced("tool-model-3", "0.01", "0.01"),  // not in the live list
            priced("chat-model-9", "0.01", "0.01"),  // listed, not known to call tools
            refused,                                 // listed, refused by the vendor
            {.model = QStringLiteral("tool-model-6"),
             .price = {},
             .price_source = QStringLiteral("none"),
             .effort = {},
             .refused = {}},
            priced("tool-model-2", "0.50", "1.00"),
            priced("tool-model-5", "0.50", "1.00")};  // a tie: the plan's order wins
}

}  // namespace

// The live list, the row's tool-calling facts, a known price and the vendor's own refusals decide
// which model runs; of those left, the cheapest (Gemini's list held a model Google refused).
void AiLiveRunTests::theCheapestListedToolCallingCandidateTheVendorHasNotRefusedIsChosen() {
    LiveFixture fixture;
    QVERIFY(fixture.ok());
    fixture.set(QStringLiteral("SAK_LIVE_LOOP_SCENARIOS"), QStringLiteral("streamed-answer"));
    LiveVendorPlan plan = loopPlan();
    plan.candidates = choiceCandidates();
    const Outcome out = runAgainst(
        {sak::test::jsonReply(
             200,
             R"({"data":[{"id":"tool-model-1"},{"id":"chat-model-9"},{"id":"tool-model-4"},)"
             R"({"id":"tool-model-6"},{"id":"tool-model-5"},{"id":"tool-model-2"}]})"),
         sak::test::sseReply(
             {sak::test::deltaEvent("SAKLIVE"), sak::test::completedEvent("SAKLIVE")})},
        fixture,
        {plan});
    const LiveVendorResult& result = out.results.first();
    QVERIFY2(result.verdict == LiveVerdict::Passed, qPrintable(result.reason));
    QCOMPARE(result.model, QStringLiteral("tool-model-2"));
    QCOMPARE(out.requests, size_t{2});
}

void AiLiveRunTests::noCandidateToChooseEndsTheVendorAfterTheList() {
    LiveFixture fixture;
    QVERIFY(fixture.ok());
    LiveVendorPlan plan = loopPlan();
    plan.candidates = choiceCandidates();
    plan.candidates.removeLast();
    plan.candidates.removeLast();
    const Outcome out = runAgainst(
        {sak::test::jsonReply(
            200,
            R"({"data":[{"id":"chat-model-9"},{"id":"tool-model-4"},{"id":"tool-model-6"}]})")},
        fixture,
        {plan});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Failed);
    QVERIFY2(result.reason.startsWith(
                 QStringLiteral("no candidate is listed, priced, known to call "
                                "tools and not refused by the vendor")),
             qPrintable(result.reason));
    QCOMPARE(out.requests, size_t{1});
}

// D15: the key reaches its requests the way the shipped chat stores one, through the key vault
// (saved in a temporary protected vault in the run folder and loaded back from its file), and the
// vault and its folder are deleted when the vendor ends; the record says both.
void AiLiveRunTests::theKeyComesFromTheVaultWhichIsDeletedAfter() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(), fixture, {loopPlan()}, KeyRoute::Vault);
    const LiveVendorResult& result = out.results.first();
    QVERIFY2(result.verdict == LiveVerdict::Passed, qPrintable(result.reason));
    QCOMPARE(result.key_place, QStringLiteral("vault"));
    QVERIFY(result.vault_deleted);
    QVERIFY2(out.record.contains(
                 QStringLiteral("in the run folder's vault/loop and loaded back from its file); "
                                "the vault and its folder were deleted after: yes")),
             qPrintable(out.record));
    // Made in the run folder, and nothing of it is left there.
    QVERIFY(!QFileInfo::exists(QDir(fixture.runDir()).filePath(QStringLiteral("vault"))));
    // A vendor that is not run makes no vault.
    const LiveFixture keyless(QString{});
    QVERIFY(keyless.ok());
    const Outcome none = runAgainst(cleanReplies(), keyless, {loopPlan()}, KeyRoute::Vault);
    QCOMPARE(none.results.first().key_place, QString());
    QVERIFY(!none.record.contains(QStringLiteral("key vault (place")));
}

// Plan 4.5: every billed request goes under the chat's default cap, so ModelClient names its
// 16,000-token output cap and the ledger counts what the run settled; the invalid model goes with
// no cap (the cap would refuse an unpriced model before sending) and names none.
void AiLiveRunTests::billedRequestsGoUnderTheChatsCap() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(), fixture, {loopPlan()});
    const LiveVendorResult& result = out.results.first();
    QVERIFY2(result.verdict == LiveVerdict::Passed, qPrintable(result.reason));
    QCOMPARE(out.bodies.size(), qsizetype{kCleanRunRequests});
    QCOMPARE(outputCapOf(out.bodies.at(1)), 0);  // the invalid model
    for (qsizetype index = 2; index < out.bodies.size(); ++index) {
        QCOMPARE(outputCapOf(out.bodies.at(index)), sak::ai::kChatCapOutputTokens);
    }
    QCOMPARE(result.chat_settled, result.settled);
    QCOMPARE(result.chat_uncertain, sak::ai::PicoUsd{0});
    QVERIFY2(out.record.contains(QStringLiteral("ledger counted $0.000021 settled")),
             qPrintable(out.record));
}

// The coordinator's condition (2026-11-23): the temporary vault lives in the run's own folder, so
// what the driver deletes and checks covers it. A file where the run folder's vault folder goes
// leaves the vault nowhere to be made: the vendor fails before anything is sent.
void AiLiveRunTests::theVaultIsMadeInTheRunFolderOrNothingIsSent() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    QVERIFY(QDir().mkpath(fixture.runDir()));
    const QString blocker = QDir(fixture.runDir()).filePath(QStringLiteral("vault"));
    {
        QFile file(blocker);
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
    const Outcome out = runAgainst(cleanReplies(), fixture, {loopPlan()}, KeyRoute::Vault);
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Failed);
    QVERIFY2(result.reason.startsWith(QStringLiteral(
                 "the key did not come through the key vault: no folder for it in the run folder")),
             qPrintable(result.reason));
    QCOMPARE(out.requests, size_t{0});
    QVERIFY(QFileInfo(blocker).isFile());
}

namespace {

/// An uncertain allowance one tool request's worst case fits and two do not: each is at least its
/// 32,000 reserved output tokens at $2 per million ($0.064) and, with S.A.K.'s tools in a body
/// well under 45 KB, at most $0.12.
constexpr sak::ai::PicoUsd kOneToolRequestUsd = 120'000 * sak::ai::kPicoUsdPerUsd / 1'000'000;

LiveVendorPlan oneToolRequestPlan() {
    return loopPlan({.max_requests = kRequestsCap,
                     .max_settled = sak::ai::kPicoUsdPerUsd,
                     .max_uncertain = kOneToolRequestUsd});
}

}  // namespace

// Live round 4: Meta's tool round trip was refused because both of its requests were admitted at
// once. The call is admitted first and its answer once the call has settled, each under its own
// worst case: with room for one at a time, the round trip runs.
void AiLiveRunTests::theToolRoundTripAdmitsItsAnswerOnItsOwn() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    const Outcome out = runAgainst(cleanReplies(), fixture, {oneToolRequestPlan()});
    const LiveVendorResult& result = out.results.first();
    QVERIFY2(result.verdict == LiveVerdict::Passed, qPrintable(result.reason));
    QCOMPARE(out.requests, size_t{kCleanRunRequests});
    const auto* round_trip = scenarioNamed(result, QStringLiteral("tool-round-trip"));
    QVERIFY(round_trip != nullptr);
    QCOMPARE(round_trip->requests, 2);
    QVERIFY(round_trip->reservation > kOneToolRequestUsd);  // both were reserved, one at a time
}

// The call came back with no usage, so its whole reservation is booked as uncertain: the answer no
// longer fits and is not sent.
void AiLiveRunTests::theAnswerIsRefusedWhenTheCallLeftNoUsage() {
    const LiveFixture fixture;
    QVERIFY(fixture.ok());
    std::vector<sak::test::LoopbackHttpReply> replies = cleanReplies();
    replies.at(3) = sak::test::sseReply({completedWithUsage(
        "resp_t", sak::test::functionCallItem("call_1", "sak_session_search"), "")});
    const Outcome out = runAgainst(std::move(replies), fixture, {oneToolRequestPlan()});
    const LiveVendorResult& result = out.results.first();
    QCOMPARE(result.verdict, LiveVerdict::Refused);
    QVERIFY2(result.reason.startsWith(
                 QStringLiteral("tool-round-trip's next request was not started")),
             qPrintable(result.reason));
    QCOMPARE(scenarioNamed(result, QStringLiteral("tool-round-trip"))->verdict,
             LiveVerdict::Refused);
    QCOMPARE(out.requests, size_t{4});
    QVERIFY(result.uncertain > 0);
}

QTEST_GUILESS_MAIN(AiLiveRunTests)
#include "test_ai_live_run.moc"
