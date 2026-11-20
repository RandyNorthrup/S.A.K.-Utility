// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_client.h
/// @brief One model request at a time, to any vendor whose wire S.A.K. speaks.
///
/// The AI Assistant panel's model client (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1, 4.2). A
/// request names its route -- OpenAIResponseRequest::vendor_id and ::model -- and never carries a
/// secret: the client asks its ModelCredentialSource for the vendor's credential as it sends. It
/// checks what the model can do first (a model whose tool calling is not confirmed is refused a
/// tool turn), encodes with the vendor's IModelWire, sends with ModelTransport (one origin per
/// credential, bounded, the vendor's retry table) and decodes.
///
/// A response streams where the wire streams (owner decision D11): responseTextDelta() carries the
/// text as it arrives, for display only; responseReady() comes once, with the complete response
/// the wire validated at the stream's end, and tool calls come only from it. The signals are those
/// OpenAIResponsesClient had, so the panel's handlers are unchanged: requestStarted() once a
/// request is under way, then responseReady() / modelsReady() or requestFailed(), then
/// requestFinished(). A request refused before it starts emits requestFailed() alone. cancel()
/// emits requestFinished() and never requestFailed().
///
/// Every response's usage carries its cost (plan 4.5): TokenUsage::cost_pico_usd, the vendor's own
/// figure where it gives one, else the usage priced by the model's price quote (the client's
/// ModelPriceBook: the vendor's list prices, its price page, the models.dev catalogue, the
/// technician's price), zero for a local server, empty when unknown. A models list also updates
/// the book's list prices and is given whole to modelEntriesReady().

#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire.h"
#include "sak/ai/openai_response_types.h"

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>

namespace sak::ai {

/// Where a model request failed: what requestFailedDetail() reports beside requestFailed().
enum class ModelRequestFailureStage : std::uint8_t {
    Busy,        ///< another request of this client was still running
    Route,       ///< refused before sending: the catalogue, vendor, wire, model, message or what
                 ///< the model cannot do
    Credential,  ///< no usable credential for the vendor (none saved, a sign-in not refreshed)
    SpendCap,    ///< the chat's dollar cap refused it before a byte was sent
    Transport,   ///< sent, and the transport ended without a usable answer
    Response,    ///< the vendor answered, and the answer did not decode as a complete response
};

/// One failed request, as data: the stage, and for a transport failure its outcome, HTTP status,
/// error envelope and quota flag. @c message is exactly what requestFailed() carries.
struct ModelRequestFailure {
    ModelRequestFailureStage stage{ModelRequestFailureStage::Route};
    /// Transport only: how the transport ended (Refused otherwise).
    ModelTransportOutcome outcome{ModelTransportOutcome::Refused};
    /// Transport only: the HTTP status of the last answer (0 without one).
    int http_status{0};
    /// Transport only: the vendor's error envelope, when its error body had one.
    ModelApiErrorEnvelope envelope;
    /// Transport only: the answer is a quota or plan limit (ModelTransportResult::quota).
    bool quota{false};
    QString message;
};

/// The vendor the AI Assistant uses until the provider picker (P3) lets the technician choose.
inline constexpr const char* kDefaultModelVendorId = "openai";

/// The wire for @p family; null for a family S.A.K. does not speak yet.
[[nodiscard]] std::unique_ptr<IModelWire> modelWireFor(ModelWireFamily family);

/// The transport request ModelClient sends for @p request to @p vendor with @p credential, or
/// why it sends none: an empty model or message, what the model cannot do (capabilities first,
/// plan 4.2), or what the wire refuses. The URL is the credential's own origin plus the wire's
/// path, and Azure's deployment stands in for the model. Pure: nothing is sent.
[[nodiscard]] std::expected<ModelTransportRequest, QString> modelResponseTransportRequest(
    const OpenAIResponseRequest& request,
    const ModelVendorPreset& vendor,
    const ModelCredential& credential,
    const IModelWire& wire);

class ModelClient : public QObject {
    Q_OBJECT

public:
    /// @p vendors is the catalogue to route by: null means the built-in one. A test passes its own
    /// (a vendor whose origin is a loopback test server); it must outlive the client.
    explicit ModelClient(std::shared_ptr<const ModelCredentialSource> credentials,
                         const ModelVendorRegistry* vendors = nullptr,
                         QObject* parent = nullptr);
    ~ModelClient() override;

    ModelClient(const ModelClient&) = delete;
    ModelClient& operator=(const ModelClient&) = delete;

    /// The prices this client costs its turns with, shared with the subagents' client (the panel
    /// owns it). Null (the default) prices from the vendor rows and the catalogue alone.
    void setPriceBook(std::shared_ptr<ModelPriceBook> prices);
    /// The chat's dollar cap (ai_chat_spend.h), shared with the chat's subagent clients. Null (the
    /// default) counts nothing and leaves the request bytes as they are.
    void setSpendLedger(std::shared_ptr<ChatSpendLedger> spend);
    /// The conversation's last reported request, which the cap's input estimate starts from
    /// (chatInputTokensBound). Each client has its own; a client that sends one request of a longer
    /// conversation (a subagent's) is given the conversation's.
    void setInputBaseline(std::shared_ptr<ChatInputBaseline> baseline);
    /// Who this client's turns are (R-SIWC-3, R-SIWC-4): an assistant turn by default; the chat
    /// sets UnattendedSession::modelCredentialCaller() while an unattended session is on.
    void setCredentialCaller(ModelCredentialCaller caller);
    /// Refreshes a sign-in token that is within its refresh window before a turn is sent (the
    /// ChatGPT plan's account, not owned; it must outlive the client). Null: such a turn fails.
    void setTokenRefresher(IModelTokenRefresher* refresher);
    /// The quote this client would cost @p model_id at @p vendor with.
    [[nodiscard]] ModelPriceQuote priceQuote(const ModelVendorPreset& vendor,
                                             const QString& model_id) const;

    void createResponse(const OpenAIResponseRequest& request);
    /// The vendor's model ids, as its models list gives them.
    void listModels(const QString& vendor_id);
    void cancel();

    [[nodiscard]] bool isBusy() const noexcept { return m_mode != Mode::Idle; }
    /// The row this client routes @p vendor_id by (its catalogue, or the built-in one); null when
    /// there is no such vendor or the catalogue cannot be read.
    [[nodiscard]] const ModelVendorPreset* vendorFor(const QString& vendor_id) const;
    /// H7: what this client knows of @p model_id at @p vendor_id -- the row's capability record
    /// with the price book's known facts laid in (the vendor's own list, the technician's facts,
    /// a local model's context window among them), as a request's capability check sees it. Every
    /// fact unknown for an unknown vendor.
    [[nodiscard]] ModelCapabilityRecord capabilityFor(const QString& vendor_id,
                                                      const QString& model_id) const;

Q_SIGNALS:
    void requestStarted();
    void requestFinished();
    void responseReady(const sak::ai::OpenAIResponseResult& result);
    void modelsReady(const QStringList& model_ids);
    /// The models list's entries as the vendor sent them (the facts and prices the picker shows),
    /// emitted just before modelsReady().
    void modelEntriesReady(const QString& vendor_id, const QVector<QJsonObject>& entries);
    /// The vendor refused @p model_id (HTTP 404 to a request for it), in its own @p message;
    /// emitted just before requestFailed() and recorded in the price book.
    void modelRefused(const QString& vendor_id, const QString& model_id, const QString& message);
    void requestFailed(const QString& error_message);
    /// The failure requestFailed() reports, as data (stage, outcome, status, envelope, quota),
    /// emitted just before it with the same message. Every requestFailed() has one.
    void requestFailedDetail(const sak::ai::ModelRequestFailure& failure);
    /// The transport retries the running request: attempt @p attempt of @p max_attempts after
    /// @p delay_ms, because of @p reason (ModelTransport::retrying).
    void requestRetrying(int attempt, int max_attempts, qint64 delay_ms, const QString& reason);
    /// Text the model streamed, as it arrives; never the answer itself.
    void responseTextDelta(const QString& text);

private:
    enum class Mode : std::uint8_t {
        Idle,
        Response,
        Models,
        Refreshing,  ///< waiting for the sign-in token's refresh before a turn is sent
    };

    struct Prepared {
        /// The vendor's row with the price book's known facts laid in (withKnownFacts).
        std::shared_ptr<const ModelVendorPreset> vendor;
        std::unique_ptr<IModelWire> wire;
        ModelCredential credential;
    };

    [[nodiscard]] std::expected<Prepared, ModelRequestFailure> prepare(
        const QString& vendor_id) const;
    void begin(Mode mode, Prepared prepared, const ModelTransportRequest& request);
    /// The token's refresh, then @p request again (once).
    void refreshThenCreate(const OpenAIResponseRequest& request);
    /// True when @p prepared failed only because a sign-in token is inside its refresh window and
    /// a refresher is set (and this is not already the request after a refresh).
    [[nodiscard]] bool needsRefreshFirst(
        const std::expected<Prepared, ModelRequestFailure>& prepared) const;
    void onEvent(const sak::ai::SseEvent& event);
    void onFinished(const sak::ai::ModelTransportResult& result);
    void finishResponse();
    void finishModels(const ModelTransportResult& result);
    /// The running request ended: with @p failure, or with nothing to report (success).
    void endWith(const std::optional<ModelRequestFailure>& failure);
    /// Reports @p failure: requestFailedDetail(), then requestFailed() with its message.
    void reportFailure(const ModelRequestFailure& failure);
    [[nodiscard]] std::expected<ChatSpendLedger::Reservation, QString> reserveSpend(
        const ModelVendorPreset& vendor,
        const OpenAIResponseRequest& sent,
        const ModelPriceQuote& quote,
        qint64 body_bytes) const;
    /// The running request ended: its reservation settles on @p usage (empty: uncertain).
    void settleSpend(const std::optional<TokenUsage>& usage);

    std::shared_ptr<const ModelCredentialSource> m_credentials;
    const ModelVendorRegistry* m_vendors{nullptr};
    std::shared_ptr<ModelPriceBook> m_prices;
    std::shared_ptr<ChatSpendLedger> m_spend;
    std::shared_ptr<ChatInputBaseline> m_input_baseline{std::make_shared<ChatInputBaseline>()};
    ChatSpendLedger::Reservation m_reservation;
    /// The running request's body bytes, recorded with its reported input (cap note 1).
    qint64 m_sent_body_bytes{0};
    /// The chat it was sent in (ChatSpendLedger::chatGeneration).
    std::uint64_t m_sent_chat{0};
    ModelTransport* m_transport{nullptr};
    /// The running request's vendor and model (its turn is costed by them).
    std::shared_ptr<const ModelVendorPreset> m_vendor;
    QString m_model;
    std::unique_ptr<IModelWire> m_wire;
    std::unique_ptr<IModelStreamAssembler> m_assembler;
    Mode m_mode{Mode::Idle};
    ModelCredentialCaller m_caller{ModelCredentialCaller::AssistantTurn};
    IModelTokenRefresher* m_refresher{nullptr};
    quint64 m_refresh_generation{0};
    /// The request being sent follows a refresh: a token still not fresh fails it.
    bool m_after_refresh{false};
    /// The response being started accepted a reply cut short at its output limit.
    bool m_accept_output_limited{false};
};

}  // namespace sak::ai
