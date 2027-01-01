// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ai_live_run.h"

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_user_facts.h"
#include "sak/ai/ai_model_wire.h"
#include "sak/ai/ai_secret_redaction.h"
#include "sak/ai/ai_turn_history.h"
#include "sak/app_paths.h"
#include "sak/no_follow_fs.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRandomGenerator>
#include <QTest>
#include <QUrl>

#include <algorithm>
#include <memory>
#include <utility>

namespace sak::test::live {

namespace {

constexpr ai::PicoUsd kPicoPerMicro = 1'000'000;
constexpr qint64 kMicroPerUsd = 1'000'000;
constexpr int kUsdDecimals = 6;
constexpr int kDecimalBase = 10;
constexpr int kHexBase = 16;
/// QRandomGenerator::generate() gives 32 bits at a time.
constexpr qsizetype kRandomWordBytes = 4;
constexpr qsizetype kNoteMaxChars = 300;
constexpr qsizetype kPerTokenShiftDigits = 6;  // dollars per token -> dollars per million
constexpr int kHttpClientErrorFirst = 400;
constexpr int kHttpClientErrorLast = 499;
constexpr int kHttpSuccessFirst = 200;
constexpr int kHttpSuccessLast = 299;
/// The probe's answer is one word: a small cap keeps its reservation small.
constexpr int kProbeMaxOutputTokens = 64;
/// The off form the probe expects the wire to send (the row's model facts for Sonnet 5.x).
constexpr char kProbeOffForm[] = "between_tools";
/// Bytes a continuation may add to the first request of a tool round trip (the model's call and
/// the tool's output sent back).
constexpr qint64 kContinuationAllowanceBytes = 8192;
constexpr char16_t kAsciiFirst = 0x20;
constexpr char16_t kAsciiLast = 0x7E;
constexpr char kInvalidModel[] = "sak-live-no-such-model";
constexpr char kTestTool[] = "sak_session_search";

const char* const kScenarioNames[] = {
    "models-list", "invalid-model", "streamed-answer", "tool-round-trip"};
constexpr char kProbeScenario[] = "thinking-off-probe";

QString placeholder() {
    return QStringLiteral("<redacted>");
}

/// Pico-dollars as "$0.000123", rounded up so a cost above zero never reads as zero.
QString usd(ai::PicoUsd amount) {
    const qint64 micro = amount <= 0 ? 0 : (amount + kPicoPerMicro - 1) / kPicoPerMicro;
    return QStringLiteral("$%1.%2")
        .arg(micro / kMicroPerUsd)
        .arg(micro % kMicroPerUsd, kUsdDecimals, kDecimalBase, QLatin1Char('0'));
}

/// A vendor's message as one record-safe line: secrets redacted, ASCII, no table separators.
QString noteText(const QString& raw) {
    QString text = ai::redactSecrets(raw).simplified();
    for (QChar& ch : text) {
        if (ch.unicode() < kAsciiFirst || ch.unicode() > kAsciiLast || ch == u'|') {
            ch = u'?';
        }
    }
    return text.left(kNoteMaxChars);
}

QJsonValue jsonOrText(const QByteArray& data) {
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &error);
    if (error.error == QJsonParseError::NoError && doc.isObject()) {
        return doc.object();
    }
    if (error.error == QJsonParseError::NoError && doc.isArray()) {
        return doc.array();
    }
    return QString::fromUtf8(data);
}

/// "0.00000005" dollars per token as micro-dollars per million tokens; empty when it is not a
/// price S.A.K. can hold exactly (ai_model_cost.h parseUsdPerMillion). A missing field is no price,
/// never a free one.
std::optional<qint64> perTokenPrice(const QString& text) {
    const QString value = text.trimmed();
    const qsizetype dot = value.indexOf(u'.');
    const QString whole = dot < 0 ? value : value.left(dot);
    if (whole.isEmpty()) {
        return std::nullopt;
    }
    QString fraction = dot < 0 ? QString() : value.mid(dot + 1);
    fraction = fraction.leftJustified(kPerTokenShiftDigits, u'0');
    QString shifted = whole + fraction.left(kPerTokenShiftDigits);
    while (shifted.size() > 1 && shifted.startsWith(u'0')) {
        shifted.remove(0, 1);
    }
    const QString rest = fraction.mid(kPerTokenShiftDigits);
    const auto parsed = ai::parseUsdPerMillion(rest.isEmpty() ? shifted : shifted + u'.' + rest);
    return parsed ? std::optional<qint64>(*parsed) : std::nullopt;
}

/// OpenRouter's price for @p model from its models list ("pricing": dollars per token).
std::optional<ai::ModelPriceCard> listPrice(const QByteArray& body, const QString& model) {
    const QJsonArray data =
        QJsonDocument::fromJson(body).object().value(QStringLiteral("data")).toArray();
    for (const QJsonValue& value : data) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("id")).toString() != model) {
            continue;
        }
        const QJsonObject pricing = entry.value(QStringLiteral("pricing")).toObject();
        const auto input = perTokenPrice(pricing.value(QStringLiteral("prompt")).toString());
        const auto output = perTokenPrice(pricing.value(QStringLiteral("completion")).toString());
        if (!input || !output) {
            return std::nullopt;
        }
        ai::ModelPriceCard card;
        card.input = *input;
        card.output = *output;
        card.cached_input =
            perTokenPrice(pricing.value(QStringLiteral("input_cache_read")).toString());
        return card;
    }
    return std::nullopt;
}

/// What one model request produced: the client's verdict and the transport's raw answer.
struct CallCapture {
    std::optional<ai::OpenAIResponseResult> result;
    QStringList models;
    QString error;
    std::optional<ai::ModelTransportResult> transport;
    QJsonArray events;
    QStringList deltas;
};

void watchTransport(ai::ModelTransport* transport, QObject* guard, CallCapture* out) {
    QObject::connect(
        transport, &ai::ModelTransport::eventReceived, guard, [out](const ai::SseEvent& event) {
            QJsonObject item{{QStringLiteral("data"), jsonOrText(event.data)}};
            if (!event.event.isEmpty()) {
                item.insert(QStringLiteral("event"), QString::fromUtf8(event.event));
            }
            out->events.append(item);
        });
    QObject::connect(transport,
                     &ai::ModelTransport::finished,
                     guard,
                     [out](const ai::ModelTransportResult& result) { out->transport = result; });
}

/// Runs one request on @p client (started by @p start) and keeps what came back, raw and decoded.
CallCapture runOnClient(ai::ModelClient& client, const std::function<void()>& start) {
    CallCapture out;
    QObject guard;
    if (auto* transport = client.findChild<ai::ModelTransport*>(); transport != nullptr) {
        watchTransport(transport, &guard, &out);
    }
    QObject::connect(&client,
                     &ai::ModelClient::responseReady,
                     &guard,
                     [&out](const ai::OpenAIResponseResult& result) { out.result = result; });
    QObject::connect(&client,
                     &ai::ModelClient::modelsReady,
                     &guard,
                     [&out](const QStringList& ids) { out.models = ids; });
    QObject::connect(&client, &ai::ModelClient::requestFailed, &guard, [&out](const QString& why) {
        out.error = why;
    });
    QObject::connect(&client,
                     &ai::ModelClient::responseTextDelta,
                     &guard,
                     [&out](const QString& text) { out.deltas.append(text); });
    start();
    if (!QTest::qWaitFor([&client]() { return !client.isBusy(); }, kLiveCallWaitMs)) {
        client.cancel();
        out.error = QStringLiteral("no answer within %1 s").arg(kLiveCallWaitMs / 1000);
    }
    return out;
}

QJsonObject requestCapture(const ai::ModelTransportRequest& request) {
    QJsonObject headers;
    for (const auto& [name, value] : request.headers) {
        headers.insert(QString::fromLatin1(name), QString::fromUtf8(value));
    }
    if (!request.credential_header.isEmpty()) {
        headers.insert(QString::fromLatin1(request.credential_header), placeholder());
    }
    QJsonObject out{{QStringLiteral("method"), QString::fromLatin1(request.method)},
                    {QStringLiteral("url"), request.url.toString()},
                    {QStringLiteral("headers"), headers}};
    if (!request.body.isEmpty()) {
        out.insert(QStringLiteral("body"), jsonOrText(request.body));
    }
    return out;
}

bool isClientError(int status) {
    return status >= kHttpClientErrorFirst && status <= kHttpClientErrorLast;
}

/// The HTTP status of a call. Events come only from a 2xx stream (ModelTransport), and a stream
/// the client refused mid-way is canceled, so it has events and no transport result.
int statusOf(const CallCapture& call) {
    if (call.transport) {
        return call.transport->http_status;
    }
    return call.events.isEmpty() ? 0 : kHttpSuccessFirst;
}

/// How many times the request was sent: none when it was refused before sending.
int attemptsOf(const CallCapture& call) {
    if (call.transport) {
        return std::max(1, call.transport->attempts);
    }
    return call.events.isEmpty() ? 0 : 1;
}

bool succeeded(const CallCapture& call) {
    const int status = statusOf(call);
    return status >= kHttpSuccessFirst && status <= kHttpSuccessLast;
}

/// Why a call gave no answer: a 2xx answer the wire refused is a contract contradiction (the
/// captures say the vendor answers otherwise), reported as such; anything else is its error.
QString failureOf(const CallCapture& call) {
    if (succeeded(call) && !call.result.has_value()) {
        return QStringLiteral("contract: the vendor answered 2xx and the wire refused it: %1")
            .arg(call.error);
    }
    return call.error;
}

QJsonObject responseCapture(const CallCapture& call) {
    QJsonObject out{{QStringLiteral("status"), statusOf(call)}};
    if (!call.events.isEmpty()) {
        out.insert(QStringLiteral("events"), call.events);
    } else if (call.transport && !call.transport->body.isEmpty()) {
        out.insert(QStringLiteral("body"), jsonOrText(call.transport->body));
    }
    return out;
}

ai::ModelUsage modelUsage(const ai::TokenUsage& usage) {
    return {.input_tokens = usage.input_tokens,
            .cached_input_tokens = usage.cached_input_tokens,
            .cache_write_tokens = usage.cache_write_tokens,
            .output_tokens = usage.output_tokens};
}

}  // namespace

// ======================================================================================
// Budget, verdicts, scans
// ======================================================================================

QString LiveBudget::refusal(int request_count, ai::PicoUsd reservation) {
    if (!m_ended.isEmpty()) {
        return m_ended;
    }
    if (m_requests + request_count > m_caps.max_requests) {
        m_ended = QStringLiteral(
                      "the request cap is reached: this scenario may make %1 requests and %2 of %3 "
                      "remain")
                      .arg(request_count)
                      .arg(m_caps.max_requests - m_requests)
                      .arg(m_caps.max_requests);
    } else if (m_settled + reservation > m_caps.max_settled) {
        m_ended = QStringLiteral("this scenario could cost up to %1 and %2 of the %3 cap remain")
                      .arg(usd(reservation),
                           usd(m_caps.max_settled - m_settled),
                           usd(m_caps.max_settled));
    } else if (m_uncertain + reservation > m_caps.max_uncertain) {
        m_ended = QStringLiteral(
                      "%1 is booked for requests that came back with no usage; this scenario could "
                      "add %2 and the vendor stops at %3 of it")
                      .arg(usd(m_uncertain), usd(reservation), usd(m_caps.max_uncertain));
    }
    return m_ended;
}

void LiveBudget::spend(int request_count,
                       ai::PicoUsd settled_amount,
                       ai::PicoUsd uncertain_amount) {
    m_requests += request_count;
    m_settled += settled_amount;
    m_uncertain += uncertain_amount;
}

QString liveVerdictName(LiveVerdict verdict) {
    switch (verdict) {
    case LiveVerdict::NotRun:
        return QStringLiteral("not run");
    case LiveVerdict::Passed:
        return QStringLiteral("passed");
    case LiveVerdict::Failed:
        return QStringLiteral("failed");
    case LiveVerdict::Refused:
        return QStringLiteral("refused");
    }
    return QStringLiteral("unknown");
}

bool liveTextHoldsASecret(const QString& text, const QStringList& keys) {
    for (const QString& key : keys) {
        if (!key.isEmpty() && text.contains(key)) {
            return true;
        }
    }
    return ai::redactSecrets(text) != text;
}

bool liveJsonHoldsASecret(const QJsonValue& value, const QStringList& keys) {
    if (value.isString()) {
        return liveTextHoldsASecret(value.toString(), keys);
    }
    if (value.isArray()) {
        const QJsonArray array = value.toArray();
        return std::ranges::any_of(array, [&keys](const QJsonValue& item) {
            return liveJsonHoldsASecret(item, keys);
        });
    }
    const QJsonObject object = value.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (liveTextHoldsASecret(it.key(), keys) || liveJsonHoldsASecret(it.value(), keys)) {
            return true;
        }
    }
    return false;
}

// ======================================================================================
// One vendor's key through its temporary vault
// ======================================================================================

LiveKeyVault::LiveKeyVault(LiveRun& run,
                           QString vendor_id,
                           std::shared_ptr<ai::ModelCredentialSource> credentials)
    : m_run(run), m_vendor_id(std::move(vendor_id)), m_credentials(std::move(credentials)) {}

LiveKeyVault::~LiveKeyVault() {
    (void)retire();
}

std::optional<LiveKeyVault::Refusal> LiveKeyVault::load(const QString& key_variable,
                                                        const ai::ModelVendorPreset& vendor) {
    const QString path = m_run.environment(key_variable).trimmed();
    if (path.isEmpty()) {
        return Refusal{LiveVerdict::NotRun, QStringLiteral("%1 is not set").arg(key_variable)};
    }
    if (m_run.runDirectory().isEmpty()) {
        return Refusal{LiveVerdict::Refused,
                       QStringLiteral("%1 is not set, so nothing would record what was spent")
                           .arg(QLatin1String(kLiveRunDirVariable))};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kLiveKeyFileMaxBytes) {
        return Refusal{
            LiveVerdict::Failed,
            QStringLiteral("the file %1 names could not be read as a key").arg(key_variable)};
    }
    const QString key = QString::fromUtf8(file.read(kLiveKeyFileMaxBytes)).trimmed();
    file.close();
    // Checked before the key is registered: once registered, redaction would know it by value.
    if (!ai::ModelCredentialSource::isUsableApiKey(key) || ai::redactSecrets(key) == key) {
        return Refusal{
            LiveVerdict::Refused,
            QStringLiteral(
                "the file %1 names holds no key of a shape the redactor recognizes, so a scan "
                "could not find it; nothing was sent")
                .arg(key_variable)};
    }
    m_run.holdKey(key);
    if (!m_run.keyThroughVault()) {
        // H4: a contract test not about the vault holds the key in the session, as before
        // the vault route; it spares two 600,000-iteration key derivations per vendor run.
        if (!m_credentials->setApiKey(m_vendor_id, key)) {
            return Refusal{LiveVerdict::Failed, QStringLiteral("the key was not accepted")};
        }
        return std::nullopt;
    }
    if (const QString refused = loadThroughVault(key, vendor); !refused.isEmpty()) {
        return Refusal{LiveVerdict::Failed,
                       QStringLiteral("the key did not come through the key vault: %1")
                           .arg(noteText(refused))};
    }
    return std::nullopt;
}

/// The shipped chat's only stored route for a key (D15): saved in the key vault, here a temporary
/// one in the run's own folder (vault/<vendor>, so the key files' folder and the run folder are
/// the only places the run puts anything), protected by a random passphrase held in memory only
/// so the file never holds the key in the clear; then the vault is locked (the key leaves the
/// source) and unlocked, which loads it back from the file as a vault key bound to the endpoint's
/// origin. The reason it did not, or empty.
QString LiveKeyVault::loadThroughVault(const QString& key, const ai::ModelVendorPreset& vendor) {
    m_vault_folder =
        QDir(m_run.runDirectory())
            .filePath(QStringLiteral("%1/%2").arg(QLatin1String(kLiveVaultFolder), m_vendor_id));
    if (const auto folder = app_paths::holdFolder(m_vault_folder, true); !folder) {
        return QStringLiteral("no folder for it in the run folder: %1").arg(folder.error());
    }
    QString passphrase;
    for (qsizetype word = 0; word < kLiveVaultPassphraseBytes / kRandomWordBytes; ++word) {
        passphrase += QString::number(QRandomGenerator::system()->generate(), kHexBase)
                          .rightJustified(kRandomWordBytes * 2, u'0');
    }
    m_run.holdKey(passphrase);
    m_store = std::make_unique<ai::ModelCredentialStore>(m_credentials, m_vault_folder);
    m_made = true;
    std::expected<void, QString> step = m_store->openVault();
    if (step) {
        step = m_store->setVaultPassphrase(passphrase);
    }
    if (step) {
        // Read from the file: the key is written only into a vault its file says is protected.
        const std::expected<bool, QString> on_disk = m_store->vault().isProtected();
        if (!on_disk.value_or(false)) {
            return QStringLiteral("the vault's file is not protected, so the key was not written");
        }
        step = m_store->saveApiKey(vendor, key, ai::ModelCredentialPlace::Vault);
    }
    if (step) {
        m_store->lockVault();
        if (m_credentials->hasApiKey(m_vendor_id)) {
            return QStringLiteral("the key stayed loaded with the vault locked");
        }
        step = m_store->unlockVault(passphrase);
    }
    if (!step) {
        return step.error();
    }
    if (m_credentials->apiKeyPlace(m_vendor_id) != ai::ModelCredentialPlace::Vault) {
        return QStringLiteral("the key did not come back from the vault's file");
    }
    return {};
}

/// Resets (deletes) the temporary vault, removes its folder (and the run's vault folder once no
/// vendor's is left in it): whether the file and its folder are gone; nullopt when none was made.
std::optional<bool> LiveKeyVault::retire() {
    if (!m_store) {
        return std::nullopt;
    }
    const QString path = m_store->vault().path();
    const auto reset = m_store->resetVault();
    m_store.reset();
    QDir().rmdir(m_vault_folder);  // only an empty folder is removed
    QDir().rmdir(QFileInfo(m_vault_folder).absolutePath());
    return reset.has_value() && !QFileInfo::exists(path) && !QFileInfo::exists(m_vault_folder);
}

// ======================================================================================
// One vendor
// ======================================================================================

namespace {

class VendorSession {
public:
    VendorSession(LiveRun& run, const LiveVendorPlan& plan, LiveVendorResult& result)
        : m_run(run)
        , m_plan(plan)
        , m_result(result)
        , m_credentials(std::make_shared<ai::ModelCredentialSource>())
        , m_keys(run, plan.vendor_id, m_credentials)
        , m_client(std::make_unique<ai::ModelClient>(m_credentials, run.vendors()))
        , m_prices(std::make_shared<ai::ModelPriceBook>())
        , m_spend(std::make_shared<ai::ChatSpendLedger>())
        , m_budget(plan.caps) {
        // As the shipped chat's client: a price book the models list fills (the cap: respond()).
        m_client->setPriceBook(m_prices);
    }

    ~VendorSession() {
        retireVault();
        m_credentials->clear(m_plan.vendor_id);
    }
    VendorSession(const VendorSession&) = delete;
    VendorSession& operator=(const VendorSession&) = delete;

    void run();

private:
    bool resolveVendor();
    void layInPlanPrices();
    bool loadKey();
    void retireVault();
    bool scenarioModels();
    bool chooseModel();
    [[nodiscard]] std::optional<ai::ModelPriceCard> eligiblePrice(
        const LiveCandidate& candidate) const;
    bool scenarioInvalidModel();
    bool scenarioPlainAnswer();
    bool scenarioToolRoundTrip();
    bool finishToolRoundTrip(LiveScenario* scenario,
                             const ai::OpenAIResponseRequest& request,
                             const ai::OpenAIResponseResult& first,
                             ai::PicoUsd per);
    void runScenarios();
    bool runAskedScenarios();
    void probeThinkingOff();
    void finishProbe(LiveScenario* scenario, const QString& model, const CallCapture& call);
    bool readScenarioChoice();
    [[nodiscard]] bool wants(const char* scenario) const;
    [[nodiscard]] QString scenariosVariable() const;
    std::optional<LiveCandidate> listedProbeModel() const;
    std::optional<ai::OpenAIResponseRequest> continuation(
        const ai::OpenAIResponseRequest& first, const ai::OpenAIResponseResult& call) const;

    LiveScenario* begin(const QString& name, int http_requests, ai::PicoUsd per_request);
    /// A further request of a running scenario: it starts only if its own worst case still fits.
    bool admitMore(LiveScenario* scenario, int http_requests, ai::PicoUsd per_request);
    bool fail(LiveScenario* scenario, const QString& why);
    void endVendor(LiveVerdict verdict, const QString& why);
    void settle(LiveScenario* scenario,
                const CallCapture& call,
                const ai::ModelPriceCard& price,
                ai::PicoUsd per_attempt);
    [[nodiscard]] static ai::PicoUsd perRequest(const ai::ModelPriceCard& price,
                                                qint64 body_bytes,
                                                int output_cap);
    std::expected<ai::ModelTransportRequest, QString> transportFor(
        const ai::OpenAIResponseRequest& request, bool capped = true) const;
    void capture(const QString& step,
                 bool billed,
                 const QJsonObject& request,
                 const CallCapture& call);
    ai::OpenAIResponseRequest chosenRequest(const QString& input) const;
    CallCapture respond(const ai::OpenAIResponseRequest& request, bool capped = true);
    void fillUnrun();

    LiveRun& m_run;
    const LiveVendorPlan& m_plan;
    LiveVendorResult& m_result;
    std::shared_ptr<ai::ModelCredentialSource> m_credentials;
    /// The vendor's key through its temporary vault (LiveKeyVault).
    LiveKeyVault m_keys;
    std::unique_ptr<ai::ModelClient> m_client;
    std::shared_ptr<ai::ModelPriceBook> m_prices;
    std::shared_ptr<ai::ChatSpendLedger> m_spend;
    const ai::ModelVendorPreset* m_vendor{nullptr};
    std::unique_ptr<ai::IModelWire> m_wire;
    LiveBudget m_budget;
    LiveCandidate m_choice;
    QStringList m_listed;
    QByteArray m_list_body;
    int m_attempts{1};
    int m_capture_index{0};
    /// The scenarios SAK_LIVE_<VENDOR>_SCENARIOS asks for; empty runs them all.
    QStringList m_only;
};

void VendorSession::run() {
    m_result.vendor_id = m_plan.vendor_id;
    m_result.key_variable = m_plan.key_variable;
    if (m_run.stopped()) {
        endVendor(LiveVerdict::NotRun,
                  QStringLiteral("the run was stopped: %1").arg(m_run.stopReason()));
        fillUnrun();
        return;
    }
    if (resolveVendor() && readScenarioChoice()) {
        layInPlanPrices();
        if (loadKey()) {
            runScenarios();
        }
        retireVault();
        if (m_keys.made() && !m_result.vault_deleted) {
            endVendor(LiveVerdict::Failed,
                      QStringLiteral("the temporary key vault was not deleted"));
        }
        if (!m_result.key_place.isEmpty() && m_result.verdict == LiveVerdict::NotRun) {
            m_result.verdict = LiveVerdict::Passed;
        }
    }
    m_result.requests = m_budget.requests();
    m_result.settled = m_budget.settled();
    m_result.uncertain = m_budget.uncertain();
    m_result.chat_settled = m_spend->settled();
    m_result.chat_uncertain = m_spend->uncertain();
    fillUnrun();
}

/// The plan's prices, laid into the client's price book as the technician's own (the lowest rank:
/// the vendor's list, its price page and the catalog all come first), so the chat's cap can price
/// a model only the plan prices.
void VendorSession::layInPlanPrices() {
    ai::ModelUserFactBook book;
    QVector<LiveCandidate> priced = m_plan.candidates;
    priced += m_plan.thinking_probe;
    for (const LiveCandidate& candidate : priced) {
        if (candidate.price.has_value()) {
            ai::ModelUserFacts facts;
            facts.price = candidate.price;
            book.set(m_plan.vendor_id, candidate.model, facts);
        }
    }
    m_prices->setUserFacts(book);
}

/// The scenarios in order, each only after the one before it passed; then the captures' scan.
/// The models list always runs (it is free, and the other scenarios choose from it); the others
/// only when SAK_LIVE_<VENDOR>_SCENARIOS asks for them, or it is not set.
void VendorSession::runScenarios() {
    if (scenarioModels() && runAskedScenarios() && !m_plan.thinking_probe.isEmpty() &&
        wants(kProbeScenario)) {
        probeThinkingOff();
    }
    if (!m_result.captures_refused.isEmpty()) {
        endVendor(LiveVerdict::Failed,
                  QStringLiteral("%1 captures held a key value or shape and were not written")
                      .arg(m_result.captures_refused.size()));
    }
}

/// The invalid-model, streamed-answer and tool scenarios that are asked for, in that order, on the
/// model chooseModel() picks (chosen only when one of them runs).
bool VendorSession::runAskedScenarios() {
    using Step = bool (VendorSession::*)();
    const std::pair<const char*, Step> steps[] = {
        {kScenarioNames[1], &VendorSession::scenarioInvalidModel},
        {kScenarioNames[2], &VendorSession::scenarioPlainAnswer},
        {kScenarioNames[3], &VendorSession::scenarioToolRoundTrip}};
    const bool any = std::ranges::any_of(steps,
                                         [this](const auto& step) { return wants(step.first); });
    if (any && !chooseModel()) {
        return false;
    }
    for (const auto& [name, step] : steps) {
        if (wants(name) && !(this->*step)()) {
            return false;
        }
    }
    return true;
}

bool VendorSession::resolveVendor() {
    m_vendor = m_client->vendorFor(m_plan.vendor_id);
    if (m_vendor == nullptr) {
        endVendor(LiveVerdict::Failed, QStringLiteral("the catalog has no such vendor"));
        return false;
    }
    m_wire = ai::modelWireFor(m_vendor->family);
    if (!m_wire) {
        endVendor(LiveVerdict::Failed, QStringLiteral("S.A.K. has no wire for its family"));
        return false;
    }
    m_attempts = 1 + m_vendor->quirks.max_retries.value_or(ai::kModelDefaultMaxRetries);
    return true;
}

QString VendorSession::scenariosVariable() const {
    QString name = m_plan.key_variable;
    return name.replace(QStringLiteral("_KEY_FILE"), QStringLiteral("_SCENARIOS"));
}

bool VendorSession::wants(const char* scenario) const {
    return m_only.isEmpty() || m_only.contains(QString::fromLatin1(scenario));
}

/// SAK_LIVE_<VENDOR>_SCENARIOS: a comma-separated list of the scenarios to run (a second live run
/// that repeats one check, not the whole set). A name S.A.K. does not know refuses the vendor
/// before anything is sent.
bool VendorSession::readScenarioChoice() {
    const QString value = m_run.environment(scenariosVariable()).trimmed();
    for (const QString& part : value.split(u',', Qt::SkipEmptyParts)) {
        m_only.append(part.trimmed());
    }
    for (const QString& name : m_only) {
        const bool known = std::ranges::any_of(kScenarioNames,
                                               [&name](const char* scenario) {
                                                   return name == QLatin1String(scenario);
                                               }) ||
                           name == QLatin1String(kProbeScenario);
        if (!known) {
            endVendor(LiveVerdict::Refused,
                      QStringLiteral("%1 names a scenario S.A.K. does not know: %2")
                          .arg(scenariosVariable(), name));
            return false;
        }
    }
    return true;
}

bool VendorSession::loadKey() {
    if (const auto refused = m_keys.load(m_plan.key_variable, *m_vendor); refused.has_value()) {
        endVendor(refused->verdict, refused->reason);
        return false;
    }
    // Where the key was loaded: its temporary vault (the shipped route), or the session for a
    // contract test not about the vault (H4: LiveRunOptions::key_through_vault).
    m_result.key_place = ai::modelCredentialPlaceLabel(m_run.keyThroughVault()
                                                           ? ai::ModelCredentialPlace::Vault
                                                           : ai::ModelCredentialPlace::Session);
    const auto credential = m_credentials->credentialFor(*m_vendor);
    m_result.auth_header = credential ? QString::fromLatin1(credential->header) : QString();
    return true;
}

void VendorSession::retireVault() {
    if (const std::optional<bool> deleted = m_keys.retire(); deleted.has_value()) {
        m_result.vault_deleted = *deleted;
    }
}

LiveScenario* VendorSession::begin(const QString& name,
                                   int http_requests,
                                   ai::PicoUsd per_request) {
    m_result.scenarios.append(LiveScenario{.name = name, .note = {}});
    LiveScenario* scenario = &m_result.scenarios.last();
    if (m_run.stopped()) {
        scenario->note = QStringLiteral("the run was stopped: %1").arg(m_run.stopReason());
        endVendor(LiveVerdict::Failed, scenario->note);
        return nullptr;
    }
    const int declared = http_requests * m_attempts;
    scenario->reservation = per_request * declared;
    const QString refusal = m_budget.refusal(declared, scenario->reservation);
    if (!refusal.isEmpty()) {
        scenario->verdict = LiveVerdict::Refused;
        scenario->note = refusal;
        endVendor(LiveVerdict::Refused,
                  QStringLiteral("%1 was not started: %2").arg(name, refusal));
        return nullptr;
    }
    return scenario;
}

bool VendorSession::admitMore(LiveScenario* scenario, int http_requests, ai::PicoUsd per_request) {
    const int declared = http_requests * m_attempts;
    const ai::PicoUsd reservation = per_request * declared;
    const QString refusal = m_budget.refusal(declared, reservation);
    if (!refusal.isEmpty()) {
        scenario->verdict = LiveVerdict::Refused;
        scenario->note = refusal;
        endVendor(
            LiveVerdict::Refused,
            QStringLiteral("%1's next request was not started: %2").arg(scenario->name, refusal));
        return false;
    }
    scenario->reservation += reservation;
    return true;
}

bool VendorSession::fail(LiveScenario* scenario, const QString& why) {
    scenario->verdict = LiveVerdict::Failed;
    scenario->note = noteText(why);
    endVendor(LiveVerdict::Failed, QStringLiteral("%1: %2").arg(scenario->name, scenario->note));
    return false;
}

void VendorSession::endVendor(LiveVerdict verdict, const QString& why) {
    if (m_result.verdict == LiveVerdict::NotRun || m_result.verdict == LiveVerdict::Passed) {
        m_result.verdict = verdict;
        m_result.reason = why;
    }
}

ai::PicoUsd VendorSession::perRequest(const ai::ModelPriceCard& price,
                                      qint64 body_bytes,
                                      int output_cap) {
    return ai::reserveCost(price,
                           body_bytes + kLiveInputAllowanceTokens,
                           qint64{output_cap} * kLiveOutputReserveFactor);
}

void VendorSession::settle(LiveScenario* scenario,
                           const CallCapture& call,
                           const ai::ModelPriceCard& price,
                           ai::PicoUsd per_attempt) {
    const int attempts = attemptsOf(call);
    const ai::TokenUsage usage = call.result ? call.result->usage : ai::TokenUsage{};
    const std::optional<ai::PicoUsd> settled =
        usage.isEmpty() ? std::nullopt : ai::settleCost(price, modelUsage(usage));
    if (settled.has_value() && *settled > per_attempt) {
        const QString why =
            QStringLiteral(
                "unexpected billing: %1 %2 reported usage costing %3, above its "
                "reservation of %4")
                .arg(m_plan.vendor_id, scenario->name, usd(*settled), usd(per_attempt));
        m_run.stop(why);
        endVendor(LiveVerdict::Failed, why);
    }
    const ai::PicoUsd uncertain = per_attempt * (attempts - (settled.has_value() ? 1 : 0));
    scenario->requests += attempts;
    scenario->http_status = statusOf(call);
    scenario->input_tokens += usage.input_tokens;
    scenario->cached_tokens += usage.cached_input_tokens;
    scenario->output_tokens += usage.output_tokens;
    scenario->settled += settled.value_or(0);
    scenario->uncertain += std::max<ai::PicoUsd>(uncertain, 0);
    m_budget.spend(attempts, settled.value_or(0), std::max<ai::PicoUsd>(uncertain, 0));
}

/// The request as ModelClient sends it: while @p capped (the chat's cap is attached) a metered
/// request that names no output cap names kChatCapOutputTokens, as ModelClient::createResponse
/// does.
std::expected<ai::ModelTransportRequest, QString> VendorSession::transportFor(
    const ai::OpenAIResponseRequest& request, bool capped) const {
    const auto credential = m_credentials->credentialFor(*m_vendor);
    if (!credential) {
        return std::unexpected(credential.error());
    }
    ai::OpenAIResponseRequest sent = request;
    if (capped && sent.max_output_tokens <= 0 &&
        m_spend->counts(m_client->priceQuote(*m_vendor, sent.model.trimmed()))) {
        sent.max_output_tokens = ai::kChatCapOutputTokens;
    }
    return ai::modelResponseTransportRequest(sent, *m_vendor, *credential, *m_wire);
}

void VendorSession::capture(const QString& step,
                            bool billed,
                            const QJsonObject& request,
                            const CallCapture& call) {
    ++m_capture_index;
    const QString name =
        QStringLiteral("%1-%2").arg(m_capture_index, 2, kDecimalBase, QLatin1Char('0')).arg(step);
    const QJsonObject data{
        {QStringLiteral("provider"), m_plan.vendor_id},
        {QStringLiteral("step"), name},
        {QStringLiteral("capturedAt"), QDate::currentDate().toString(Qt::ISODate)},
        {QStringLiteral("billed"), billed},
        {QStringLiteral("source"),
         QStringLiteral("S.A.K. live run %1 (test_ai_live_vendors through ModelClient); response "
                        "headers are not recorded")
             .arg(m_run.runId())},
        {QStringLiteral("request"), request},
        {QStringLiteral("response"), responseCapture(call)}};
    const QString relative = QStringLiteral("captures/%1/%2.json").arg(m_plan.vendor_id, name);
    const QString refused = m_run.writeScanned(relative,
                                               QJsonDocument(data).toJson(QJsonDocument::Indented),
                                               liveJsonHoldsASecret(data, m_run.keys()));
    if (refused.isEmpty()) {
        m_result.captures_written.append(relative);
    } else {
        m_result.captures_refused.append(QStringLiteral("%1 (%2)").arg(relative, refused));
    }
}

ai::OpenAIResponseRequest VendorSession::chosenRequest(const QString& input) const {
    ai::OpenAIResponseRequest request;
    request.vendor_id = m_plan.vendor_id;
    request.model = m_choice.model;
    request.reasoning_effort = m_choice.effort;
    request.instructions = QStringLiteral(
        "You are checking an API connection. Follow the request "
        "exactly and keep the answer to a few words.");
    request.input = input;
    // No output cap of its own: ModelClient names the chat cap's (kLiveMaxOutputTokens).
    return request;
}

/// One request through the client; @p capped sends it under the chat's cap (the default $1.00),
/// as the shipped chat sends every request, else as a chat set to "no cap".
CallCapture VendorSession::respond(const ai::OpenAIResponseRequest& request, bool capped) {
    m_client->setSpendLedger(capped ? m_spend : nullptr);
    return runOnClient(*m_client, [this, &request]() { m_client->createResponse(request); });
}

// ======================================================================================
// Scenarios
// ======================================================================================

bool VendorSession::scenarioModels() {
    LiveScenario* scenario = begin(QStringLiteral("models-list"), 1, 0);
    if (scenario == nullptr) {
        return false;
    }
    const ai::ModelWireHttpRequest http = m_wire->encodeModelsList(*m_vendor);
    const auto credential = m_credentials->credentialFor(*m_vendor);
    ai::ModelTransportRequest shown;
    shown.method = http.method;
    shown.url = QUrl((credential ? credential->origin : QString()) + http.path);
    shown.headers = http.headers;
    shown.credential_header = credential ? credential->header : QByteArray();
    const CallCapture call = runOnClient(*m_client,
                                         [this]() { m_client->listModels(m_plan.vendor_id); });
    settle(scenario, call, ai::ModelPriceCard{}, 0);
    capture(QStringLiteral("models-list"), false, requestCapture(shown), call);
    if (!call.error.isEmpty() || call.models.isEmpty()) {
        return fail(scenario, QStringLiteral("no model list: %1").arg(call.error));
    }
    m_listed = call.models;
    m_list_body = call.transport ? call.transport->body : QByteArray();
    scenario->verdict = LiveVerdict::Passed;
    scenario->note = QStringLiteral("%1 models listed").arg(m_listed.size());
    return true;
}

/// The candidate's price if it may be chosen: the live list holds it, the row neither excludes it
/// nor doubts its tool calls, the vendor has not refused it, and a price is known (an unpriced
/// model is not run).
std::optional<ai::ModelPriceCard> VendorSession::eligiblePrice(
    const LiveCandidate& candidate) const {
    if (!candidate.refused.isEmpty() || !m_listed.contains(candidate.model) ||
        m_vendor->excludesModel(candidate.model) ||
        !ai::ModelCapabilityRecord::fromVendorRow(*m_vendor, candidate.model).canRunToolTurns()) {
        return std::nullopt;
    }
    if (!candidate.price.has_value() && m_plan.price_from_list) {
        return listPrice(m_list_body, candidate.model);
    }
    return candidate.price;
}

bool VendorSession::chooseModel() {
    QStringList tried;
    std::optional<LiveCandidate> best;
    qint64 best_cost = 0;
    for (const LiveCandidate& candidate : m_plan.candidates) {
        tried.append(candidate.model);
        const std::optional<ai::ModelPriceCard> price = eligiblePrice(candidate);
        if (!price.has_value()) {
            continue;
        }
        // The cheapest by input plus output per million; a tie keeps the plan's order.
        const qint64 cost = price->input + price->output;
        if (!best.has_value() || cost < best_cost) {
            best = candidate;
            best->price = price;
            best_cost = cost;
        }
    }
    if (!best.has_value()) {
        endVendor(LiveVerdict::Failed,
                  QStringLiteral("no candidate is listed, priced, known to call tools and not "
                                 "refused by the vendor (%1)")
                      .arg(tried.join(QStringLiteral(", "))));
        return false;
    }
    m_choice = *best;
    m_result.model = best->model;
    m_result.price_source = best->price_source;
    return true;
}

bool VendorSession::scenarioInvalidModel() {
    ai::OpenAIResponseRequest request = chosenRequest(QStringLiteral("Reply with OK."));
    request.model = QString::fromLatin1(kInvalidModel);
    request.reasoning_effort.clear();
    // The chat's cap refuses an unpriced model before anything is sent (plan 4.5), so this one
    // request goes as it would in a chat set to "no cap".
    const auto shown = transportFor(request, false);
    LiveScenario* scenario = begin(QStringLiteral("invalid-model"), 1, 0);
    if (scenario == nullptr) {
        return false;
    }
    if (!shown) {
        return fail(scenario, shown.error());
    }
    const CallCapture call = respond(request, false);
    // Free: a vendor that bills it shows usage, and any charge above nothing stops the run.
    settle(scenario, call, *m_choice.price, 0);
    capture(QStringLiteral("invalid-model"), false, requestCapture(*shown), call);
    const int status = statusOf(call);
    if (call.result.has_value() || !isClientError(status)) {
        return fail(scenario,
                    QStringLiteral("the invalid model was not refused with HTTP 4xx (HTTP %1): %2")
                        .arg(status)
                        .arg(call.error));
    }
    scenario->verdict = LiveVerdict::Passed;
    scenario->note = noteText(call.error);
    return true;
}

bool VendorSession::scenarioPlainAnswer() {
    const ai::OpenAIResponseRequest request =
        chosenRequest(QStringLiteral("Reply with the single word %1 and nothing else.")
                          .arg(QLatin1String(kLiveMarker)));
    const auto shown = transportFor(request);
    const ai::PicoUsd per =
        shown ? perRequest(*m_choice.price, shown->body.size(), kLiveMaxOutputTokens) : 0;
    LiveScenario* scenario = begin(QStringLiteral("streamed-answer"), 1, per);
    if (scenario == nullptr) {
        return false;
    }
    if (!shown) {
        return fail(scenario, shown.error());
    }
    const CallCapture call = respond(request);
    settle(scenario, call, *m_choice.price, per);
    capture(QStringLiteral("streamed-answer"), true, requestCapture(*shown), call);
    if (!call.result.has_value()) {
        return fail(scenario, failureOf(call));
    }
    if (!call.result->output_text.contains(QLatin1String(kLiveMarker), Qt::CaseInsensitive) ||
        call.deltas.isEmpty() || call.result->usage.isEmpty()) {
        return fail(scenario,
                    QStringLiteral("the answer was not the streamed marker with its usage (%1 "
                                   "deltas): %2")
                        .arg(call.deltas.size())
                        .arg(call.result->output_text));
    }
    scenario->verdict = LiveVerdict::Passed;
    scenario->note = QStringLiteral("marker streamed in %1 deltas").arg(call.deltas.size());
    return true;
}

std::optional<ai::OpenAIResponseRequest> VendorSession::continuation(
    const ai::OpenAIResponseRequest& first, const ai::OpenAIResponseResult& call) const {
    if (call.function_calls.isEmpty()) {
        return std::nullopt;
    }
    QVector<ai::OpenAIFunctionOutput> outputs;
    for (const ai::OpenAIFunctionCall& function_call : call.function_calls) {
        outputs.append(
            {.call_id = function_call.call_id, .output = QString::fromLatin1(kLiveToolAnswer)});
    }
    ai::OpenAIResponseRequest next = first;
    next.input.clear();
    if (m_vendor->server_side_state) {
        next.previous_response_id = call.id;
        next.function_outputs = outputs;
        return next;
    }
    // A vendor that keeps no conversation is sent it, as the AI Assistant sends it (plan 4.2).
    QVector<ai::TurnItem> items = ai::TurnHistoryStore::userTurn(first.input, {});
    items += ai::TurnHistoryStore::responseTurn(call, m_plan.vendor_id, first.model);
    items += ai::TurnHistoryStore::functionOutputs(outputs);
    next.history = ai::TurnHistoryStore::replay(items, m_plan.vendor_id, first.model);
    return next;
}

bool VendorSession::scenarioToolRoundTrip() {
    ai::OpenAIResponseRequest request = chosenRequest(
        QStringLiteral("Call the tool %1 exactly once, with the query \"saklive\". When its "
                       "result comes back, reply with that result word only.")
            .arg(QLatin1String(kTestTool)));
    request.enable_local_tools = true;
    const auto shown = transportFor(request);
    const qint64 bytes = shown ? shown->body.size() + kContinuationAllowanceBytes : 0;
    const ai::PicoUsd per = shown ? perRequest(*m_choice.price, bytes, kLiveMaxOutputTokens) : 0;
    // The call first; its answer is admitted on its own once the call has settled (admitMore).
    LiveScenario* scenario = begin(QStringLiteral("tool-round-trip"), 1, per);
    if (scenario == nullptr) {
        return false;
    }
    if (!shown) {
        return fail(scenario, shown.error());
    }
    const CallCapture first = respond(request);
    settle(scenario, first, *m_choice.price, per);
    capture(QStringLiteral("tool-call"), true, requestCapture(*shown), first);
    if (!first.result.has_value()) {
        return fail(scenario, failureOf(first));
    }
    return finishToolRoundTrip(scenario, request, *first.result, per);
}

/// The tool's fixed word sent back for every call, and the answer that must hold it.
bool VendorSession::finishToolRoundTrip(LiveScenario* scenario,
                                        const ai::OpenAIResponseRequest& request,
                                        const ai::OpenAIResponseResult& first,
                                        ai::PicoUsd per) {
    const auto next = continuation(request, first);
    if (!next.has_value()) {
        return fail(scenario,
                    QStringLiteral("the model called no tool: %1").arg(first.output_text));
    }
    if (!admitMore(scenario, 1, per)) {
        return false;
    }
    const auto shown_next = transportFor(*next);
    if (!shown_next) {
        return fail(scenario, shown_next.error());
    }
    const CallCapture second = respond(*next);
    settle(scenario, second, *m_choice.price, per);
    capture(QStringLiteral("tool-result"), true, requestCapture(*shown_next), second);
    if (!second.result ||
        !second.result->output_text.contains(QLatin1String(kLiveToolAnswer), Qt::CaseInsensitive)) {
        return fail(scenario,
                    second.result ? QStringLiteral("the answer did not hold the tool's word: %1")
                                        .arg(second.result->output_text)
                                  : failureOf(second));
    }
    scenario->verdict = LiveVerdict::Passed;
    scenario->note =
        QStringLiteral("%1 called, its word came back").arg(first.function_calls.first().name);
    return true;
}

std::optional<LiveCandidate> VendorSession::listedProbeModel() const {
    for (const LiveCandidate& candidate : m_plan.thinking_probe) {
        if (m_listed.contains(candidate.model) && candidate.price.has_value()) {
            return candidate;
        }
    }
    return std::nullopt;
}

// Anthropic: one request with effort "none" for a Sonnet 5.x model, through ModelClient. The wire
// sends the off form the row's model facts name (between_tools, since the first live run's
// {type: disabled} was refused); a 200 answer holding no thinking block passes.
void VendorSession::probeThinkingOff() {
    const std::optional<LiveCandidate> probe = listedProbeModel();
    if (!probe.has_value()) {
        m_result.scenarios.append(
            LiveScenario{.name = QString::fromLatin1(kProbeScenario),
                         .note = QStringLiteral("no Sonnet 5.x model is listed")});
        return;
    }
    ai::OpenAIResponseRequest request = chosenRequest(
        QStringLiteral("Reply with the single word %1.").arg(QLatin1String(kLiveMarker)));
    request.model = probe->model;
    request.reasoning_effort = QStringLiteral("none");
    request.max_output_tokens = kProbeMaxOutputTokens;
    const auto shown = transportFor(request);
    const ai::PicoUsd per =
        shown ? perRequest(*probe->price, shown->body.size(), kProbeMaxOutputTokens) : 0;
    LiveScenario* scenario = begin(QString::fromLatin1(kProbeScenario), 1, per);
    if (scenario == nullptr) {
        return;
    }
    if (!shown) {
        fail(scenario, shown.error());
        return;
    }
    const QString sent = QJsonDocument::fromJson(shown->body)
                             .object()
                             .value(QStringLiteral("thinking"))
                             .toObject()
                             .value(QStringLiteral("type"))
                             .toString();
    if (sent != QLatin1String(kProbeOffForm)) {
        fail(scenario,
             QStringLiteral("the wire sends no %1 for %2 (thinking type \"%3\"); nothing "
                            "was sent")
                 .arg(QLatin1String(kProbeOffForm), probe->model, sent));
        return;
    }
    const CallCapture call = respond(request);
    settle(scenario, call, *probe->price, per);
    capture(QString::fromLatin1(kProbeScenario), true, requestCapture(*shown), call);
    finishProbe(scenario, probe->model, call);
}

void VendorSession::finishProbe(LiveScenario* scenario,
                                const QString& model,
                                const CallCapture& call) {
    if (!call.result.has_value()) {
        fail(scenario, failureOf(call));
        return;
    }
    if (!call.result->reasoning_items.isEmpty()) {
        fail(scenario,
             QStringLiteral("%1 answered with %2 thinking blocks although its thinking was off")
                 .arg(model)
                 .arg(call.result->reasoning_items.size()));
        return;
    }
    scenario->verdict = LiveVerdict::Passed;
    scenario->note =
        QStringLiteral("%1 took thinking {type: %2}: HTTP %3, no thinking block, %4 output tokens")
            .arg(model, QLatin1String(kProbeOffForm))
            .arg(statusOf(call))
            .arg(call.result->usage.output_tokens);
}

void VendorSession::fillUnrun() {
    QStringList names;
    for (const char* name : kScenarioNames) {
        names.append(QString::fromLatin1(name));
    }
    if (!m_plan.thinking_probe.isEmpty()) {
        names.append(QString::fromLatin1(kProbeScenario));
    }
    for (const QString& name : names) {
        const bool present = std::ranges::any_of(
            m_result.scenarios, [&name](const LiveScenario& s) { return s.name == name; });
        if (present) {
            continue;
        }
        const QString note = wants(qPrintable(name))
                                 ? m_result.reason
                                 : QStringLiteral("not asked for in %1").arg(scenariosVariable());
        m_result.scenarios.append(LiveScenario{.name = name, .note = note});
    }
}

}  // namespace

// ======================================================================================
// The run
// ======================================================================================

LiveRun::LiveRun(LiveRunOptions options)
    : m_environment(std::move(options.environment))
    , m_vendors(options.vendors)
    , m_run_id(options.run_id)
    , m_key_through_vault(options.key_through_vault) {
    if (!m_environment) {
        m_environment = [](const QString& name) {
            return qEnvironmentVariable(qPrintable(name));
        };
    }
    m_run_dir = environment(QString::fromLatin1(kLiveRunDirVariable)).trimmed();
    if (m_run_id.isEmpty()) {
        m_run_id = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    }
}

LiveRun::~LiveRun() {
    for (const QString& key : m_keys) {
        ai::forgetSecretValue(key);
    }
}

QString LiveRun::environment(const QString& name) const {
    return m_environment(name);
}

void LiveRun::stop(const QString& reason) {
    if (m_stop_reason.isEmpty()) {
        m_stop_reason = reason;
    }
}

void LiveRun::holdKey(const QString& key) {
    if (!m_keys.contains(key)) {
        m_keys.append(key);
    }
}

QVector<LiveVendorResult> LiveRun::run(const QVector<LiveVendorPlan>& plans) {
    QVector<LiveVendorResult> results;
    results.reserve(plans.size());
    m_caps.clear();
    for (const LiveVendorPlan& plan : plans) {
        m_caps.append(plan.caps);
        results.append(LiveVendorResult{});
        VendorSession session(*this, plan, results.last());
        session.run();
    }
    return results;
}

QString LiveRun::writeScanned(const QString& relative,
                              const QByteArray& bytes,
                              bool holds_secret) const {
    if (m_run_dir.isEmpty()) {
        return QStringLiteral("no run folder is set");
    }
    if (holds_secret) {
        return QStringLiteral("it holds a key value or a key shape, so it was not written");
    }
    const QString target = QDir(m_run_dir).filePath(relative);
    const auto folder = app_paths::holdFolder(QFileInfo(target).absolutePath(), true);
    if (!folder) {
        return folder.error();
    }
    const auto saved = app_paths::saveFile(target, bytes, no_follow::Publish::NoReplace);
    return saved ? QString() : saved.error();
}

// ======================================================================================
// The record
// ======================================================================================

namespace {

QString row(const QStringList& cells) {
    return QStringLiteral("| ") + cells.join(QStringLiteral(" | ")) + QStringLiteral(" |\n");
}

QString capsLine(const LiveCaps& caps) {
    return QStringLiteral("- Allowance: %1 requests, %2 settled, %3 uncertain\n")
        .arg(caps.max_requests)
        .arg(usd(caps.max_settled), usd(caps.max_uncertain));
}

QString scenarioTable(const LiveVendorResult& result) {
    QString text = row({QStringLiteral("Scenario"),
                        QStringLiteral("Verdict"),
                        QStringLiteral("Requests"),
                        QStringLiteral("HTTP"),
                        QStringLiteral("Input tokens"),
                        QStringLiteral("Cached tokens"),
                        QStringLiteral("Output tokens"),
                        QStringLiteral("Reserved USD"),
                        QStringLiteral("Settled USD"),
                        QStringLiteral("Uncertain USD"),
                        QStringLiteral("Note")});
    text += QStringLiteral("|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|\n");
    for (const LiveScenario& scenario : result.scenarios) {
        text += row({scenario.name,
                     liveVerdictName(scenario.verdict),
                     QString::number(scenario.requests),
                     QString::number(scenario.http_status),
                     QString::number(scenario.input_tokens),
                     QString::number(scenario.cached_tokens),
                     QString::number(scenario.output_tokens),
                     usd(scenario.reservation),
                     usd(scenario.settled),
                     usd(scenario.uncertain),
                     noteText(scenario.note)});
    }
    return text;
}

/// Where the request found the key: the temporary key vault (the shipped route), or the session for
/// a contract test not about the vault.
QString vaultLine(const LiveVendorResult& result) {
    if (result.key_place != ai::modelCredentialPlaceLabel(ai::ModelCredentialPlace::Vault)) {
        return QStringLiteral(
                   "- The request took the key from the %1 (a contract test not about the key "
                   "vault; no vault was made)\n")
            .arg(result.key_place);
    }
    return QStringLiteral(
               "- The request took the key from the key vault (place \"%1\": saved in a "
               "temporary passphrase-protected vault in the run folder's %2/%3 and loaded "
               "back from its file); the vault and its folder were deleted after: %4\n")
        .arg(result.key_place,
             QLatin1String(kLiveVaultFolder),
             result.vendor_id,
             result.vault_deleted ? QStringLiteral("yes") : QStringLiteral("NO"));
}

QString vendorSection(const LiveVendorResult& result, const LiveCaps& caps) {
    QString text = QStringLiteral("\n## %1\n\n").arg(result.vendor_id);
    text += QStringLiteral("- Verdict: %1").arg(liveVerdictName(result.verdict));
    text += result.reason.isEmpty() ? QStringLiteral("\n")
                                    : QStringLiteral(" (%1)\n").arg(noteText(result.reason));
    text += QStringLiteral("- Key file named by %1\n").arg(result.key_variable);
    if (!result.model.isEmpty()) {
        text += QStringLiteral("- Model %1, priced from %2\n")
                    .arg(result.model, noteText(result.price_source));
    }
    if (!result.auth_header.isEmpty()) {
        text += QStringLiteral("- The key traveled in the %1 header\n").arg(result.auth_header);
    }
    if (!result.key_place.isEmpty()) {
        text += vaultLine(result);
        text += QStringLiteral(
                    "- The chat's cap (%1, output cap %2 tokens named by ModelClient): its ledger "
                    "counted %3 settled, %4 uncertain\n")
                    .arg(usd(ai::kDefaultChatCapPicoUsd))
                    .arg(ai::kChatCapOutputTokens)
                    .arg(usd(result.chat_settled), usd(result.chat_uncertain));
    }
    text += capsLine(caps);
    text += QStringLiteral("- Captures written: %1; refused: %2\n\n")
                .arg(result.captures_written.size())
                .arg(result.captures_refused.isEmpty()
                         ? QStringLiteral("none")
                         : noteText(result.captures_refused.join(QStringLiteral("; "))));
    return text + scenarioTable(result);
}

QString summaryTable(const QVector<LiveVendorResult>& results) {
    QString text = row({QStringLiteral("Vendor"),
                        QStringLiteral("Verdict"),
                        QStringLiteral("Model"),
                        QStringLiteral("Requests"),
                        QStringLiteral("Settled USD"),
                        QStringLiteral("Uncertain USD")});
    text += QStringLiteral("|---|---|---|---:|---:|---:|\n");
    int requests = 0;
    ai::PicoUsd settled = 0;
    ai::PicoUsd uncertain = 0;
    for (const LiveVendorResult& result : results) {
        text += row({result.vendor_id,
                     liveVerdictName(result.verdict),
                     result.model.isEmpty() ? QStringLiteral("-") : result.model,
                     QString::number(result.requests),
                     usd(result.settled),
                     usd(result.uncertain)});
        requests += result.requests;
        settled += result.settled;
        uncertain += result.uncertain;
    }
    return text + row({QStringLiteral("all"),
                       QString(),
                       QString(),
                       QString::number(requests),
                       usd(settled),
                       usd(uncertain)});
}

}  // namespace

QString LiveRun::recordText(const QVector<LiveVendorResult>& results) const {
    QString text = QStringLiteral("# AI live run %1\n\n").arg(m_run_id);
    text += QStringLiteral(
                "Run %1 by test_ai_live_vendors (tests/support/ai_live_run.cpp): the product's "
                "ModelClient and ModelTransport, no other HTTP stack. Each key came from the file "
                "its SAK_LIVE_<VENDOR>_KEY_FILE variable names and appears nowhere in this record "
                "or in a capture; both were scanned for every key value and key shape before they "
                "were written. Each key reached its requests through the product's key vault, "
                "and every billed request went under the chat's default cap, as in the shipped "
                "chat.\n\n")
                .arg(m_run_id);
    text += QStringLiteral("Whole run stopped: %1\n\n")
                .arg(m_stop_reason.isEmpty() ? QStringLiteral("no") : noteText(m_stop_reason));
    text += summaryTable(results);
    for (qsizetype index = 0; index < results.size(); ++index) {
        text += vendorSection(results.at(index), m_caps.value(index));
    }
    return text;
}

QString LiveRun::writeRecord(const QVector<LiveVendorResult>& results) const {
    const QString text = recordText(results);
    return writeScanned(QStringLiteral("record.md"),
                        text.toUtf8(),
                        liveTextHoldsASecret(text, m_keys));
}

}  // namespace sak::test::live
