// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire.h
/// @brief One model vendor wire family as a pure codec: request bytes out, canonical result in.
///
/// A wire turns the canonical request (OpenAIResponseRequest, the shape the tool loop, the human
/// gate and redaction already use) into the bytes and headers one wire family expects, and turns
/// that wire's answer -- a whole body, or the events of a stream -- back into the canonical
/// OpenAIResponseResult. It has no network and no clock: ModelTransport carries the bytes, and
/// the credential never passes through a wire (encode returns every header except the one that
/// authenticates). Design: docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1 and 4.2.
///
/// Every decoder keeps the fail-closed rules of the original Responses parser: a malformed tool
/// call poisons the whole batch, and a response that did not complete is refused, never read as a
/// partial answer. The one exception is opt-in and stream-only: an assembler told to
/// acceptOutputLimited() returns a reply cut short at its output limit as partial text, with no
/// tool calls. A stream's text deltas are for display only; tool calls come only from the
/// complete, validated response at the stream's terminal event (owner decision D11).

#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_sse_decoder.h"
#include "sak/ai/openai_response_types.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <memory>
#include <utility>

namespace sak::ai {

/// The largest model response body S.A.K. reads, whole or streamed (64 MiB). A Responses or
/// models-list document is at most a few MiB; the cap bounds a hostile or redirected peer.
inline constexpr qint64 kModelResponseMaxBodyBytes = 64LL * 1024 * 1024;

struct ModelWireOptions {
    /// Ask for a streamed answer instead of one JSON body.
    bool stream{false};
};

/// How a streamed answer is framed on the wire.
enum class ModelStreamFormat : std::uint8_t {
    EventStream,     ///< `text/event-stream` (SseDecoder): every wire but Ollama's and Bedrock's
    JsonLines,       ///< one JSON object per line (JsonLinesDecoder): Ollama's native /api/chat
    AwsEventStream,  ///< AWS's binary event stream (AwsEventStreamDecoder): Bedrock ConverseStream
};

/// One HTTP request a wire built. The transport adds the origin and the credential.
struct ModelWireHttpRequest {
    QByteArray method;
    /// Appended to the vendor's origin, e.g. "/v1/responses".
    QString path;
    QByteArray body;
    /// Every header the wire needs except the credential's.
    QList<std::pair<QByteArray, QByteArray>> headers;
    /// How the answer streams, when it streams.
    ModelStreamFormat stream_format{ModelStreamFormat::EventStream};
};

/// Builds the canonical result from a stream's events, one at a time.
class IModelStreamAssembler {
public:
    virtual ~IModelStreamAssembler() = default;

    /// Feed the next event. Text the model streamed for display is appended to @p text_deltas.
    /// An error refuses the stream for good: every later call fails with the same reason.
    [[nodiscard]] virtual std::expected<void, QString> feed(const SseEvent& event,
                                                            QStringList* text_deltas) = 0;
    /// True once the terminal event delivered a complete, validated response.
    [[nodiscard]] virtual bool isComplete() const noexcept = 0;
    /// The stream ended: the complete response, or why there is none.
    [[nodiscard]] virtual std::expected<OpenAIResponseResult, QString> finish() = 0;

    /// Opt in to a reply cut short at its output limit (plan 0.3, the turn engine's one
    /// continuation). Off by default, so every caller that does not ask keeps the refusal it has
    /// always had. On: finish() returns the text the model wrote before the limit with
    /// OpenAIResponseResult::output_limited set, and every tool call of that reply is dropped,
    /// never returned (a call cut short may be half-formed). Any other incomplete stop is still
    /// refused.
    void acceptOutputLimited(bool accept) noexcept { m_accept_output_limited = accept; }

protected:
    [[nodiscard]] bool acceptsOutputLimited() const noexcept { return m_accept_output_limited; }

private:
    bool m_accept_output_limited{false};
};

class IModelWire {
public:
    virtual ~IModelWire() = default;

    [[nodiscard]] virtual ModelWireFamily family() const noexcept = 0;
    /// The request for @p model at @p vendor. Refuses (never guesses) a vendor of another family,
    /// a request the canonical validation rejects, or an option the vendor's row rules out.
    [[nodiscard]] virtual std::expected<ModelWireHttpRequest, QString> encode(
        const OpenAIResponseRequest& request,
        const ModelVendorPreset& vendor,
        const QString& model,
        const ModelWireOptions& options) const = 0;
    /// A whole (non-streamed) response body.
    [[nodiscard]] virtual std::expected<OpenAIResponseResult, QString> decode(
        const QByteArray& body) const = 0;
    /// A fresh assembler for one streamed response.
    [[nodiscard]] virtual std::unique_ptr<IModelStreamAssembler> streamAssembler() const = 0;
    /// The request for @p vendor's model list: a GET of its models path that asks for JSON. A
    /// wire whose vendor wants more on every request (Anthropic's version header) adds it.
    [[nodiscard]] virtual ModelWireHttpRequest encodeModelsList(
        const ModelVendorPreset& vendor) const {
        ModelWireHttpRequest http;
        http.method = QByteArrayLiteral("GET");
        http.path = vendor.models_path;
        http.headers = {{QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")}};
        return http;
    }
    /// The vendor's model list, as model ids.
    [[nodiscard]] virtual std::expected<QStringList, QString> decodeModelsList(
        const QByteArray& body) const = 0;
    /// The error an error body carries; empty when the body carries none.
    [[nodiscard]] virtual QString decodeApiError(const QByteArray& body) const = 0;
};

}  // namespace sak::ai
