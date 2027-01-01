// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_client.h"

#include "sak/ai/ai_aws_sigv4.h"
#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_wire_anthropic.h"
#include "sak/ai/ai_model_wire_bedrock.h"
#include "sak/ai/ai_model_wire_chat.h"
#include "sak/ai/ai_model_wire_gemini.h"
#include "sak/ai/ai_model_wire_ollama.h"
#include "sak/ai/ai_model_wire_responses.h"

#include <QDateTime>
#include <QUrl>

#include <optional>
#include <utility>

namespace sak::ai {

namespace {

/// A vendor's answer that the model a request named is not there for this credential.
constexpr int kHttpNotFound = 404;

/// The session tools ask nothing of the PC: a model that cannot call tools is simply sent none
/// (owner, 2026-11-27: offered in every mode), where asking it for local tools refuses the
/// request (capabilityRefusal).
void dropSessionToolsTheModelCannotCall(OpenAIResponseRequest& request,
                                        const ModelVendorPreset& vendor) {
    if (request.enable_session_tools &&
        !ModelCapabilityRecord::fromVendorRow(vendor, request.model.trimmed()).canRunToolTurns()) {
        request.enable_session_tools = false;
        request.session_tool_definitions = {};
    }
}

/// What the model cannot do that this request asks of it; empty when it can (plan 4.2: the
/// capability check comes before the credential and before any byte is sent).
QString capabilityRefusal(const OpenAIResponseRequest& request, const ModelVendorPreset& vendor) {
    const QString model = request.model.trimmed();
    const ModelCapabilityRecord record = ModelCapabilityRecord::fromVendorRow(vendor, model);
    if (request.enable_local_tools && !record.canRunToolTurns()) {
        return QStringLiteral(
                   "%1 is not known to call tools, so it cannot run S.A.K.'s tools; choose "
                   "another model, or Chat and Research")
            .arg(model);
    }
    if (request.enable_web_search && record.hosted_web_search.state != CapabilityState::Yes) {
        return QStringLiteral("Web search is not available with %1").arg(vendor.label);
    }
    return {};
}

/// Something for the model to answer: this turn's input or tool outputs, or (for a vendor that
/// keeps no conversation, continuing after tool calls) the replayed history.
bool hasMessage(const OpenAIResponseRequest& request) {
    return !request.input.trimmed().isEmpty() || !request.function_outputs.isEmpty() ||
           !request.untrusted_input_messages.isEmpty() || !request.history.isEmpty();
}

/// Signs @p request with the IAM Identity Center role credentials @p credential carries (SigV4,
/// at the moment it is sent): the Authorization header goes as the credential, x-amz-date and
/// x-amz-security-token as the credential's own headers, all under the credential's origin rule.
std::expected<void, QString> signForAws(ModelTransportRequest* request,
                                        const AwsCredentials& keys,
                                        const QString& region) {
    const std::expected<AwsSigV4Signature, QString> signature = signAwsSigV4(
        AwsSigV4Request{
            .method = request->method,
            .url = request->url,
            .headers = {},
            .body = request->body,
            .sign_content_sha256 = false,
        },
        keys,
        AwsSigV4Scope{
            .region = region,
            .service = QString::fromLatin1(kBedrockSigningService),
            .time = QDateTime::currentDateTimeUtc(),
        });
    if (!signature) {
        return std::unexpected(signature.error());
    }
    request->credential_header = QByteArrayLiteral("Authorization");
    request->credential_value = signature->authorization;
    request->credential_extra_headers = signature->headers;
    return {};
}

/// The request to the endpoint the credential is bound to: its origin, and plain HTTP only where
/// the technician allowed it for exactly that origin; signed when the credential is AWS's.
std::expected<ModelTransportRequest, QString> transportRequest(const ModelWireHttpRequest& http,
                                                               const ModelCredential& credential,
                                                               bool stream) {
    ModelTransportRequest request;
    request.method = http.method;
    request.url = QUrl(credential.origin + http.path);
    request.body = http.body;
    request.headers = http.headers;
    request.credential_header = credential.header;
    request.credential_value = credential.value;
    request.credential_origin = credential.origin;
    request.plain_http_origin = credential.plain_http_allowed ? credential.origin : QString();
    request.stream = stream;
    request.stream_format = http.stream_format;
    if (credential.aws_credentials.has_value()) {
        if (auto signed_request =
                signForAws(&request, *credential.aws_credentials, credential.aws_region);
            !signed_request) {
            return std::unexpected(signed_request.error());
        }
    }
    return request;
}

QString transportFailure(const IModelWire& wire, const ModelTransportResult& result) {
    if (result.outcome == ModelTransportOutcome::HttpError) {
        const QString api_error = wire.decodeApiError(result.body);
        if (!api_error.trimmed().isEmpty()) {
            return api_error;
        }
    }
    return result.error;
}

ModelRequestFailure failureAt(ModelRequestFailureStage stage, const QString& message) {
    // NOLINTNEXTLINE(readability-trailing-comma) ; false positive: empty aggregate {}
    return ModelRequestFailure{.stage = stage, .envelope = {}, .message = message};
}

/// A transport failure as data: the outcome, the status, the envelope and the quota flag the
/// transport already judged, never read back out of the message's words.
ModelRequestFailure transportFailureDetail(const IModelWire& wire,
                                           const ModelTransportResult& result) {
    ModelRequestFailure failure = failureAt(ModelRequestFailureStage::Transport,
                                            transportFailure(wire, result));
    failure.outcome = result.outcome;
    failure.http_status = result.http_status;
    failure.quota = result.quota;
    if (result.outcome == ModelTransportOutcome::HttpError) {
        failure.envelope = ModelTransport::parseErrorEnvelope(result.body);
    }
    return failure;
}

constexpr const char* kRequestAlreadyRunning = "A model request is already running";

}  // namespace

std::unique_ptr<IModelWire> modelWireFor(ModelWireFamily family) {
    switch (family) {
    case ModelWireFamily::Responses:
        return std::make_unique<ResponsesWire>();
    case ModelWireFamily::Chat:
        return std::make_unique<ChatWire>();
    case ModelWireFamily::Anthropic:
        return std::make_unique<AnthropicWire>();
    case ModelWireFamily::Gemini:
        return std::make_unique<GeminiWire>();
    case ModelWireFamily::Ollama:
        return std::make_unique<OllamaWire>();
    case ModelWireFamily::BedrockConverse:
        return std::make_unique<BedrockConverseWire>();
    }
    return nullptr;
}

ModelClient::ModelClient(std::shared_ptr<const ModelCredentialSource> credentials,
                         const ModelVendorRegistry* vendors,
                         QObject* parent)
    : QObject(parent)
    , m_credentials(std::move(credentials))
    , m_vendors(vendors)
    , m_transport(new ModelTransport(this)) {
    connect(m_transport, &ModelTransport::eventReceived, this, &ModelClient::onEvent);
    connect(m_transport, &ModelTransport::finished, this, &ModelClient::onFinished);
    connect(m_transport, &ModelTransport::retrying, this, &ModelClient::requestRetrying);
}

ModelClient::~ModelClient() {
    m_transport->cancel();
}

void ModelClient::setPriceBook(std::shared_ptr<ModelPriceBook> prices) {
    m_prices = std::move(prices);
}

ModelPriceQuote ModelClient::priceQuote(const ModelVendorPreset& vendor,
                                        const QString& model_id) const {
    return m_prices ? m_prices->quote(vendor, model_id)
                    : quoteModelPrice(vendor, model_id, nullptr, nullptr);
}

ModelCapabilityRecord ModelClient::capabilityFor(const QString& vendor_id,
                                                 const QString& model_id) const {
    const ModelVendorPreset* row = vendorFor(vendor_id);
    if (row == nullptr) {
        ModelCapabilityRecord unknown;
        unknown.vendor_id = vendor_id.trimmed();
        unknown.model_id = model_id;
        return unknown;
    }
    return ModelCapabilityRecord::fromVendorRow(m_prices ? m_prices->withKnownFacts(*row) : *row,
                                                model_id);
}

const ModelVendorPreset* ModelClient::vendorFor(const QString& vendor_id) const {
    const ModelVendorRegistry* vendors = m_vendors;
    if (vendors == nullptr) {
        const auto& builtin = ModelVendorRegistry::builtin();
        vendors = builtin ? &*builtin : nullptr;
    }
    return vendors == nullptr ? nullptr : vendors->vendor(vendor_id.trimmed());
}

std::expected<ModelClient::Prepared, ModelRequestFailure> ModelClient::prepare(
    const QString& vendor_id) const {
    using Stage = ModelRequestFailureStage;
    const ModelVendorRegistry* vendors = m_vendors;
    if (vendors == nullptr) {
        const auto& builtin = ModelVendorRegistry::builtin();
        if (!builtin) {
            return std::unexpected(
                failureAt(Stage::Route,
                          QStringLiteral("The model vendor catalog could not be read: %1")
                              .arg(builtin.error())));
        }
        vendors = &*builtin;
    }
    Prepared prepared;
    const ModelVendorPreset* row = vendors->vendor(vendor_id.trimmed());
    if (row == nullptr) {
        return std::unexpected(
            failureAt(Stage::Route, QStringLiteral("Unknown model vendor \"%1\"").arg(vendor_id)));
    }
    // The capability check and the wire see what this run knows beyond the catalog: the
    // vendor's own list and the technician's facts (a local model confirmed to call tools).
    prepared.vendor =
        std::make_shared<const ModelVendorPreset>(m_prices ? m_prices->withKnownFacts(*row) : *row);
    prepared.wire = modelWireFor(prepared.vendor->family);
    if (!prepared.wire) {
        return std::unexpected(failureAt(Stage::Route,
                                         QStringLiteral("S.A.K. cannot talk to %1 yet (%2 wire)")
                                             .arg(prepared.vendor->label,
                                                  modelWireFamilyName(prepared.vendor->family))));
    }
    if (!m_credentials) {
        return std::unexpected(
            failureAt(Stage::Credential, QStringLiteral("No credentials are available")));
    }
    std::expected<ModelCredential, QString> credential =
        m_credentials->credentialFor(*prepared.vendor, m_caller);
    if (!credential) {
        return std::unexpected(failureAt(Stage::Credential, credential.error()));
    }
    prepared.credential = std::move(*credential);
    return prepared;
}

std::expected<ModelTransportRequest, QString> modelResponseTransportRequest(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const ModelCredential& credential,
    const IModelWire& wire) {
    // Azure OpenAI names its deployment where other vendors name the model (plan 3).
    OpenAIResponseRequest routed = request;
    routed.model = credential.deployment.isEmpty() ? request.model.trimmed()
                                                   : credential.deployment;
    if (routed.model.isEmpty()) {
        return std::unexpected(QStringLiteral("The model is empty"));
    }
    if (!hasMessage(routed)) {
        return std::unexpected(QStringLiteral("Message is empty"));
    }
    dropSessionToolsTheModelCannotCall(routed, vendor);
    const QString refusal = capabilityRefusal(routed, vendor);
    if (!refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    const std::expected<ModelWireHttpRequest, QString> http =
        wire.encode(routed, vendor, routed.model, ModelWireOptions{.stream = true});
    if (!http) {
        return std::unexpected(http.error());
    }
    return transportRequest(*http, credential, true);
}

void ModelClient::createResponse(const OpenAIResponseRequest& request) {
    if (isBusy()) {
        reportFailure(
            failureAt(ModelRequestFailureStage::Busy, QString::fromLatin1(kRequestAlreadyRunning)));
        return;
    }
    std::expected<Prepared, ModelRequestFailure> prepared = prepare(request.vendor_id);
    if (needsRefreshFirst(prepared)) {
        refreshThenCreate(request);
        return;
    }
    if (!prepared) {
        reportFailure(prepared.error());
        return;
    }
    // While a chat's dollar cap is set, a metered request names an output cap, so its worst case
    // is bounded (plan 4.5, the P3a-2 ruling); with no cap the bytes are what they were.
    OpenAIResponseRequest sent = request;
    const ModelPriceQuote quote = priceQuote(*prepared->vendor, request.model.trimmed());
    if (m_spend && m_spend->counts(quote) && sent.max_output_tokens <= 0) {
        sent.max_output_tokens = kChatCapOutputTokens;
    }
    const std::expected<ModelTransportRequest, QString> transport_request =
        modelResponseTransportRequest(
            sent, *prepared->vendor, prepared->credential, *prepared->wire);
    if (!transport_request) {
        reportFailure(failureAt(ModelRequestFailureStage::Route, transport_request.error()));
        return;
    }
    const auto reservation =
        reserveSpend(*prepared->vendor, sent, quote, transport_request->body.size());
    if (!reservation) {
        // Refused before a byte is sent.
        reportFailure(failureAt(ModelRequestFailureStage::SpendCap, reservation.error()));
        return;
    }
    m_reservation = *reservation;
    m_sent_body_bytes = transport_request->body.size();
    m_sent_chat = m_spend ? m_spend->chatGeneration() : 0;
    m_model = request.model.trimmed();
    m_accept_output_limited = request.accept_output_limited;
    begin(Mode::Response, std::move(*prepared), *transport_request);
}

std::expected<ChatSpendLedger::Reservation, QString> ModelClient::reserveSpend(
    const ModelVendorPreset& vendor,
    const OpenAIResponseRequest& sent,
    const ModelPriceQuote& quote,
    qint64 body_bytes) const {
    if (!m_spend) {
        return ChatSpendLedger::Reservation{};
    }
    // The conversation's last reported count plus what was added since, or the byte bound where
    // there is none yet (chatInputTokensBound, cap note 1); a vendor that keeps the conversation
    // also reads the chain so far.
    const bool chained = vendor.server_side_state && !sent.previous_response_id.trimmed().isEmpty();
    const qint64 input =
        chatInputTokensBound(m_input_baseline->last(),
                             ChatInputRequest{
                                 .vendor_id = vendor.id,
                                 .model = sent.model.trimmed(),
                                 .body_bytes = body_bytes,
                                 .chained = chained,
                                 .chained_context_tokens = chained ? m_spend->contextTokens() : 0,
                                 .chat = m_spend->chatGeneration(),
                             });
    return m_spend->reserve(quote, sent.model.trimmed(), input, sent.max_output_tokens);
}

void ModelClient::settleSpend(const std::optional<TokenUsage>& usage) {
    const ChatSpendLedger::Reservation reservation = std::exchange(m_reservation, {});
    if (!m_spend) {
        return;
    }
    // No usage (a failure, a Stop) keeps the whole reservation as uncertain spend.
    const bool reported = usage.has_value() && !usage->isEmpty();
    m_spend->settle(reservation, reported ? usage->cost_pico_usd : std::nullopt);
    if (reported) {
        m_spend->noteContextTokens(usage->input_tokens + usage->output_tokens);
    }
    // The next request's estimate starts from this one's reported input; with none reported it
    // falls back to the byte bound.
    if (reported && usage->input_tokens > 0 && m_vendor) {
        m_input_baseline->record(ChatInputPoint{
            .vendor_id = m_vendor->id,
            .model = m_model,
            .body_bytes = m_sent_body_bytes,
            .input_tokens = usage->input_tokens,
            .output_tokens = usage->output_tokens,
            .chat = m_sent_chat,
        });
    } else {
        m_input_baseline->forget();
    }
}

void ModelClient::setSpendLedger(std::shared_ptr<ChatSpendLedger> spend) {
    m_spend = std::move(spend);
}

void ModelClient::setInputBaseline(std::shared_ptr<ChatInputBaseline> baseline) {
    if (baseline) {
        m_input_baseline = std::move(baseline);
    }
}

void ModelClient::setCredentialCaller(ModelCredentialCaller caller) {
    m_caller = caller;
}

void ModelClient::setTokenRefresher(IModelTokenRefresher* refresher) {
    m_refresher = refresher;
}

bool ModelClient::needsRefreshFirst(
    const std::expected<Prepared, ModelRequestFailure>& prepared) const {
    return !prepared && prepared.error().message == QLatin1StringView(kModelTokenNeedsRefresh) &&
           m_refresher != nullptr && !m_after_refresh;
}

void ModelClient::refreshThenCreate(const OpenAIResponseRequest& request) {
    m_mode = Mode::Refreshing;
    const quint64 generation = ++m_refresh_generation;
    m_refresher->refreshToken(
        request.vendor_id.trimmed(), this, [this, generation, request](const QString& error) {
            if (generation != m_refresh_generation || m_mode != Mode::Refreshing) {
                return;  // canceled meanwhile
            }
            m_mode = Mode::Idle;
            if (!error.isEmpty()) {
                reportFailure(failureAt(ModelRequestFailureStage::Credential, error));
                return;
            }
            m_after_refresh = true;
            createResponse(request);
            m_after_refresh = false;
        });
}

void ModelClient::listModels(const QString& vendor_id) {
    if (isBusy()) {
        reportFailure(
            failureAt(ModelRequestFailureStage::Busy, QString::fromLatin1(kRequestAlreadyRunning)));
        return;
    }
    std::expected<Prepared, ModelRequestFailure> prepared = prepare(vendor_id);
    if (!prepared) {
        reportFailure(prepared.error());
        return;
    }
    if (!prepared->vendor->models_path.startsWith(QLatin1Char('/'))) {
        reportFailure(
            failureAt(ModelRequestFailureStage::Route,
                      QStringLiteral("%1 names no model list").arg(prepared->vendor->label)));
        return;
    }
    const ModelWireHttpRequest http = prepared->wire->encodeModelsList(*prepared->vendor);
    const std::expected<ModelTransportRequest, QString> request =
        transportRequest(http, prepared->credential, false);
    if (!request) {
        reportFailure(failureAt(ModelRequestFailureStage::Route, request.error()));
        return;
    }
    begin(Mode::Models, std::move(*prepared), *request);
}

void ModelClient::begin(Mode mode, Prepared prepared, const ModelTransportRequest& request) {
    m_mode = mode;
    m_vendor = prepared.vendor;
    m_wire = std::move(prepared.wire);
    m_assembler = mode == Mode::Response ? m_wire->streamAssembler() : nullptr;
    if (m_assembler) {
        // Opt-in only: every other caller keeps the refusal of a reply cut short.
        m_assembler->acceptOutputLimited(std::exchange(m_accept_output_limited, false));
    }
    Q_EMIT requestStarted();
    m_transport->start(request, ModelTransportPolicy::forQuirks(prepared.vendor->quirks));
}

void ModelClient::cancel() {
    if (!isBusy()) {
        return;
    }
    // The transport emits nothing once canceled, so the technician's Stop is never reported as
    // a failed request; it only ends the request.
    m_transport->cancel();
    m_mode = Mode::Idle;
    m_assembler.reset();
    m_wire.reset();
    settleSpend(std::nullopt);
    Q_EMIT requestFinished();
}

void ModelClient::onEvent(const SseEvent& event) {
    if (m_mode != Mode::Response || !m_assembler) {
        return;
    }
    QStringList deltas;
    const std::expected<void, QString> fed = m_assembler->feed(event, &deltas);
    if (!fed) {
        // A broken stream is refused at once; nothing more of it is read.
        m_transport->cancel();
        endWith(failureAt(ModelRequestFailureStage::Response, fed.error()));
        return;
    }
    if (!deltas.isEmpty()) {
        Q_EMIT responseTextDelta(deltas.join(QString()));
    }
}

void ModelClient::onFinished(const ModelTransportResult& result) {
    if (m_mode == Mode::Idle || !m_wire) {
        return;  // a request this client no longer runs
    }
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        const ModelRequestFailure failure = transportFailureDetail(*m_wire, result);
        if (m_mode == Mode::Response && result.outcome == ModelTransportOutcome::HttpError &&
            result.http_status == kHttpNotFound) {
            if (m_prices) {
                m_prices->recordRefusal(m_vendor->id, m_model, failure.message);
            }
            Q_EMIT modelRefused(m_vendor->id, m_model, failure.message);
        }
        endWith(failure);
        return;
    }
    if (m_mode == Mode::Response) {
        finishResponse();
        return;
    }
    finishModels(result);
}

void ModelClient::finishResponse() {
    std::expected<OpenAIResponseResult, QString> response = m_assembler->finish();
    if (!response) {
        endWith(failureAt(ModelRequestFailureStage::Response, response.error()));
        return;
    }
    response->usage.cost_pico_usd = turnCost(priceQuote(*m_vendor, m_model), response->usage);
    settleSpend(response->usage);
    m_mode = Mode::Idle;
    m_assembler.reset();
    m_wire.reset();
    Q_EMIT responseReady(*response);
    Q_EMIT requestFinished();
}

void ModelClient::finishModels(const ModelTransportResult& result) {
    const std::expected<QStringList, QString> models = m_wire->decodeModelsList(result.body);
    if (!models) {
        endWith(failureAt(ModelRequestFailureStage::Response, models.error()));
        return;
    }
    // The ids decoded, so the body is a models list: its entries carry the vendor's own facts and
    // prices. A body whose entries cannot be read still gives its ids.
    const std::expected<QVector<QJsonObject>, QString> entries = modelsListEntries(result.body);
    const QVector<QJsonObject> listed = entries ? *entries : QVector<QJsonObject>();
    if (m_prices) {
        m_prices->setListPrices(*m_vendor, listed, QDateTime::currentDateTimeUtc());
    }
    m_mode = Mode::Idle;
    m_wire.reset();
    Q_EMIT modelEntriesReady(m_vendor->id, listed);
    Q_EMIT modelsReady(*models);
    Q_EMIT requestFinished();
}

void ModelClient::endWith(const std::optional<ModelRequestFailure>& failure) {
    m_mode = Mode::Idle;
    m_assembler.reset();
    m_wire.reset();
    settleSpend(std::nullopt);
    if (failure.has_value()) {
        reportFailure(*failure);
    }
    Q_EMIT requestFinished();
}

void ModelClient::reportFailure(const ModelRequestFailure& failure) {
    Q_EMIT requestFailedDetail(failure);
    Q_EMIT requestFailed(failure.message);
}

}  // namespace sak::ai
