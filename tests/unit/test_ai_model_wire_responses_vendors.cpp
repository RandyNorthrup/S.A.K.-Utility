// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_wire_responses_vendors.cpp
/// @brief The Responses-family vendors beside OpenAI: Meta, xAI and Azure OpenAI (plan 3, 3.3).
///
/// Contract tests only, against recorded captures and the built-in rows; no live call. Meta's
/// fixtures are S.A.K.'s own live captures (live-*, run 20261119-154734, muse-spark-1.3 streamed
/// through ModelClient) and prior research's Meta tool-round captures (MIT, same owner; whole
/// bodies, 2026-10-12) where no live call replaced them (the 400 refusals, the empty-tools wrap-up,
/// the answer cut off at its cap); xAI's are prior research's stream captures (2026-10-04). Azure
/// has no capture anywhere (prior research recorded none), so it is checked by what S.A.K. would
/// send and stays not offered.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_responses.h"

#include "../support/ai_vendor_fixture.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using sak::ai::ModelVendorPreset;
using sak::ai::OpenAIResponseRequest;
using sak::ai::ResponsesWire;

namespace {

const ModelVendorPreset* builtinVendor(const QString& id) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(id) : nullptr;
}

QString apiKey() {
    return QStringLiteral("vendor-test-key-") + QString(24, QLatin1Char('k'));
}

OpenAIResponseRequest metaRequest() {
    OpenAIResponseRequest request;
    request.vendor_id = QStringLiteral("meta");
    request.model = QStringLiteral("muse-spark-1.3");
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("What time is it?");
    request.prompt_cache_key = QStringLiteral("sak-session-1");
    return request;
}

QJsonObject encodedBody(const ModelVendorPreset& vendor, const OpenAIResponseRequest& request) {
    const ResponsesWire wire;
    const auto http = wire.encode(request, vendor, request.model, {.stream = true});
    if (!http) {
        return {};
    }
    return QJsonDocument::fromJson(http->body).object();
}

bool termsQuote(const ModelVendorPreset& vendor, const QString& quote) {
    for (const auto& term : vendor.terms) {
        if (term.quote == quote && term.url.startsWith(u"https://") && !term.checked.isEmpty()) {
            return true;
        }
    }
    return false;
}

}  // namespace

class AiModelWireResponsesVendorsTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void metaRowCarriesItsRulesAndTheTerms();
    void metaListOffersSparkAndNeverAContributorModel();
    void metaIsSentStoreFalseAndNoToolChoice();
    void metaCacheKeyDigestsModelInstructionsAndTools();
    void metaRecordedAnswersDecode();
    void metaRecordedRefusalsAndIncompleteAnswersFailClosed();
    void xaiRecordedStreamsDecode();
    void xaiRecordedErrorIsReadAsItsMessage();
    void azureRequestGoesToItsResourceWithItsKeyHeader();
    void azureIsNotOfferedWithoutACapture();
};

void AiModelWireResponsesVendorsTests::metaRowCarriesItsRulesAndTheTerms() {
    const auto* meta = builtinVendor(QStringLiteral("meta"));
    QVERIFY(meta != nullptr);
    QCOMPARE(meta->family, sak::ai::ModelWireFamily::Responses);
    QCOMPARE(meta->origin_url, QStringLiteral("https://api.meta.ai"));
    QCOMPARE(meta->quirks.tool_choice, QStringLiteral("auto-only"));
    QVERIFY(meta->quirks.max_retries == std::optional<int>(4));
    QVERIFY(meta->quirks.retry_statuses.contains(429));
    QVERIFY(meta->quirks.retry_statuses.contains(503));
    QVERIFY(meta->quirks.sends_store_false);
    QCOMPARE(meta->quirks.prompt_cache_key, QStringLiteral("prefix-digest"));
    QVERIFY(!meta->server_side_state);
    QVERIFY(meta->fixture);
    QCOMPARE(meta->auth_methods, QStringList{QStringLiteral("api_key")});
    QVERIFY(termsQuote(*meta,
                       QStringLiteral("You must not submit sensitive, confidential, or personal "
                                      "information to the Contributor Services.")));
    QVERIFY(termsQuote(*meta,
                       QStringLiteral("You may not share, sell, or transfer your Meta Model "
                                      "API key with any third party without our prior "
                                      "written permission.")));
    QVERIFY(termsQuote(*meta,
                       QStringLiteral("circumvent, violate, hack, disable, or evade rate limits")));
    // The 3.3 price table, and hosted web search priced apart and not offered yet.
    const QJsonObject prices = meta->row.value(QStringLiteral("prices_per_million_usd")).toObject();
    QCOMPARE(prices.value(QStringLiteral("muse-spark-1.3"))
                 .toObject()
                 .value(QStringLiteral("output"))
                 .toString(),
             QStringLiteral("4.25"));
    QCOMPARE(prices.value(QStringLiteral("muse-ember-1.0"))
                 .toObject()
                 .value(QStringLiteral("long_context"))
                 .toObject()
                 .value(QStringLiteral("from_input_tokens"))
                 .toInt(),
             200'000);
    const QJsonObject search =
        meta->row.value(QStringLiteral("hosted_web_search_price")).toObject();
    QCOMPARE(search.value(QStringLiteral("usd_per_1000_calls")).toString(), QStringLiteral("2.50"));
    QVERIFY(sak::ai::ModelCapabilityRecord::fromVendorRow(*meta, QStringLiteral("muse-spark-1.3"))
                .hosted_web_search.state != sak::ai::CapabilityState::Yes);
}

void AiModelWireResponsesVendorsTests::metaListOffersSparkAndNeverAContributorModel() {
    const auto* meta = builtinVendor(QStringLiteral("meta"));
    QVERIFY(meta != nullptr);
    const sak::ai::ModelListSelection selection =
        sak::ai::selectToolCallingModels(*meta,
                                         {QStringLiteral("muse-spark-1.3"),
                                          QStringLiteral("muse-spark-1.3-contributor"),
                                          QStringLiteral("muse-wonder-1.0"),
                                          QStringLiteral("muse-spark-1.1")});
    // Wonder's tool calling comes from the models.dev catalogue (the row's "catalogue": meta); the
    // Contributor twin is excluded whatever the catalogue says.
    QCOMPARE(selection.offered,
             (QStringList{QStringLiteral("muse-spark-1.3"),
                          QStringLiteral("muse-wonder-1.0"),
                          QStringLiteral("muse-spark-1.1")}));
    QCOMPARE(selection.excluded, QStringList{QStringLiteral("muse-spark-1.3-contributor")});
    QVERIFY(selection.without_tools.isEmpty());
    QCOMPARE(sak::ai::ModelCapabilityRecord::fromVendorRow(*meta, QStringLiteral("muse-wonder-1.0"))
                 .tool_calling.source,
             sak::ai::CapabilitySource::Catalogue);
    QVERIFY(selection.exclude_reason.contains(QStringLiteral("Meta terms 6.2")));
    QVERIFY(sak::ai::ModelCapabilityRecord::fromVendorRow(*meta, QStringLiteral("muse-spark-1.2"))
                .context_window.value == std::optional<qint64>(1'048'576));
}

void AiModelWireResponsesVendorsTests::metaIsSentStoreFalseAndNoToolChoice() {
    const auto* meta = builtinVendor(QStringLiteral("meta"));
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    QVERIFY(meta != nullptr && openai != nullptr);
    OpenAIResponseRequest request = metaRequest();
    request.enable_local_tools = true;
    const QJsonObject body = encodedBody(*meta, request);
    QVERIFY(!body.isEmpty());
    QVERIFY(body.value(QStringLiteral("store")) == QJsonValue(false));
    QVERIFY(!body.contains(QStringLiteral("tool_choice")));  // the default, "auto", Meta's only one
    QVERIFY(!body.value(QStringLiteral("tools")).toArray().isEmpty());
    QVERIFY(!body.contains(QStringLiteral("previous_response_id")));
    QVERIFY(body.value(QStringLiteral("stream")) == QJsonValue(true));

    // OpenAI's bytes do not change: no store member, its own session key.
    request.vendor_id = QStringLiteral("openai");
    request.model = QStringLiteral("gpt-5.6-sol");
    const QJsonObject openai_body = encodedBody(*openai, request);
    QVERIFY(!openai_body.contains(QStringLiteral("store")));
    QCOMPARE(openai_body.value(QStringLiteral("prompt_cache_key")).toString(),
             QStringLiteral("sak-session-1"));
}

void AiModelWireResponsesVendorsTests::metaCacheKeyDigestsModelInstructionsAndTools() {
    const auto* meta = builtinVendor(QStringLiteral("meta"));
    QVERIFY(meta != nullptr);
    OpenAIResponseRequest request = metaRequest();
    // Computed outside S.A.K. (Python hashlib) over ["muse-spark-1.3","Be brief.",[]].
    const QString expected = QStringLiteral("sak-utility-4d4fa587e9f835ccc4c29d1708665af8");
    QCOMPARE(ResponsesWire::promptCacheDigestKey(request, request.model), expected);
    QCOMPARE(encodedBody(*meta, request).value(QStringLiteral("prompt_cache_key")).toString(),
             expected);
    // Another chat with the same prefix shares the key; a change of the prefix changes it.
    request.prompt_cache_key = QStringLiteral("sak-session-2");
    request.input = QStringLiteral("Something else entirely");
    QCOMPARE(encodedBody(*meta, request).value(QStringLiteral("prompt_cache_key")).toString(),
             expected);
    OpenAIResponseRequest other = request;
    other.instructions = QStringLiteral("Be thorough.");
    QVERIFY(ResponsesWire::promptCacheDigestKey(other, other.model) != expected);
    other = request;
    other.enable_local_tools = true;
    QVERIFY(ResponsesWire::promptCacheDigestKey(other, other.model) != expected);
    QVERIFY(ResponsesWire::promptCacheDigestKey(request, QStringLiteral("muse-spark-1.2")) !=
            expected);
}

void AiModelWireResponsesVendorsTests::metaRecordedAnswersDecode() {
    const ResponsesWire wire;
    const auto live =
        sak::test::replayCapture(wire, QStringLiteral("meta"), QStringLiteral("live-04-tool-call"));
    QVERIFY2(live.result, qPrintable(live.result ? QString() : live.result.error()));
    const auto& call = live.result;
    QCOMPARE(call->function_calls.size(), 1);
    QCOMPARE(call->function_calls.at(0).call_id,
             QStringLiteral("call_01a1f47ea15374b385d74112e89eb9e5"));
    QCOMPARE(call->function_calls.at(0).name, QStringLiteral("sak_session_search"));
    QCOMPARE(call->function_calls.at(0).arguments_json,
             QStringLiteral(R"({"max_results":5,"query":"saklive"})"));
    QCOMPARE(call->output_text,
             QStringLiteral("Checking the session index for \u201csaklive\u201d now."));
    QCOMPARE(call->reasoning_items.size(), 1);  // kept opaque, for the same model's next turn
    QCOMPARE(call->usage.input_tokens, qint64{3608});
    QCOMPARE(call->usage.output_tokens, qint64{737});
    QCOMPARE(call->usage.reasoning_tokens, qint64{648});
    const auto answer = sak::test::replayCapture(wire,
                                                 QStringLiteral("meta"),
                                                 QStringLiteral("live-05-tool-result"));
    QVERIFY2(answer.result, qPrintable(answer.result ? QString() : answer.result.error()));
    QCOMPARE(answer.result->output_text, QStringLiteral("PEREGRINE"));
    QCOMPARE(answer.result->usage.cached_input_tokens, qint64{3569});

    const auto text = wire.decode(sak::test::captureBody(sak::test::vendorCapture(
        QStringLiteral("meta"), QStringLiteral("1-wrap-up-tools-empty-choice-auto"))));
    QVERIFY(text);
    QCOMPARE(text->output_text,
             QStringLiteral(
                 "I read a.txt with the tool and now just need to tell you what it says."));
    QVERIFY(text->function_calls.isEmpty());
}

void AiModelWireResponsesVendorsTests::metaRecordedRefusalsAndIncompleteAnswersFailClosed() {
    const ResponsesWire wire;
    const auto incomplete = wire.decode(sak::test::captureBody(sak::test::vendorCapture(
        QStringLiteral("meta"), QStringLiteral("2-wrap-up-tools-omitted"))));
    QVERIFY(!incomplete);
    QCOMPARE(incomplete.error(),
             QStringLiteral("OpenAI response is incomplete: max_output_tokens"));
    for (const char* step : {"0-first-call-with-tools", "3-wrap-up-tools-kept-choice-none"}) {
        const QJsonObject capture = sak::test::vendorCapture(QStringLiteral("meta"),
                                                             QString::fromLatin1(step));
        QCOMPARE(sak::test::captureResponse(capture).value(QStringLiteral("status")).toInt(), 400);
        const QString error = wire.decodeApiError(sak::test::captureBody(capture));
        QVERIFY2(error.contains(QStringLiteral("only `\"auto\"` is supported for `tool_choice`")),
                 qPrintable(error));
        QVERIFY(!wire.decode(sak::test::captureBody(capture)));
    }
}

void AiModelWireResponsesVendorsTests::xaiRecordedStreamsDecode() {
    const ResponsesWire wire;
    const auto call = sak::test::replayCapture(wire,
                                               QStringLiteral("xai"),
                                               QStringLiteral("03-tool-call-stream"));
    QVERIFY2(call.result, qPrintable(call.result ? QString() : call.result.error()));
    QCOMPARE(call.result->function_calls.size(), 1);
    QCOMPARE(call.result->function_calls.at(0).call_id,
             QStringLiteral("call-d5a79da2-f9ad-4ca5-bcd1-883dfcd2891a-0"));
    QCOMPARE(call.result->function_calls.at(0).name, QStringLiteral("get_time"));
    QCOMPARE(call.result->usage.input_tokens, qint64{1674});
    QCOMPARE(call.result->usage.cached_input_tokens, qint64{192});

    const auto answer = sak::test::replayCapture(wire,
                                                 QStringLiteral("xai"),
                                                 QStringLiteral("04-tool-result-stream"));
    QVERIFY2(answer.result, qPrintable(answer.result ? QString() : answer.result.error()));
    QCOMPARE(answer.result->output_text, QStringLiteral("It is 2026-10-04T12:00:00Z in UTC."));
    QCOMPARE(answer.deltas.join(QString()), answer.result->output_text);
    QCOMPARE(answer.result->usage.total_tokens, qint64{1984});
    QCOMPARE(answer.result->usage.cached_input_tokens, qint64{1664});

    const auto* xai = builtinVendor(QStringLiteral("xai"));
    QVERIFY(xai != nullptr);
    QVERIFY(xai->fixture);
    QVERIFY(xai->quirks.max_retries == std::optional<int>(4));
    QVERIFY(sak::ai::ModelCapabilityRecord::fromVendorRow(*xai, QStringLiteral("grok-4.3"))
                .canRunToolTurns());
    QVERIFY(termsQuote(*xai, QStringLiteral("circumventing any rate limits or restrictions")));
}

void AiModelWireResponsesVendorsTests::xaiRecordedErrorIsReadAsItsMessage() {
    const QJsonObject capture = sak::test::vendorCapture(QStringLiteral("xai"),
                                                         QStringLiteral("05-error-invalid-model"));
    QCOMPARE(sak::test::captureResponse(capture).value(QStringLiteral("status")).toInt(), 404);
    const QString error = ResponsesWire().decodeApiError(sak::test::captureBody(capture));
    QVERIFY2(error.startsWith(QStringLiteral("The model no-such-model-m95 does not exist")),
             qPrintable(error));
}

// The v1 API at the technician's resource (https://<resource>.openai.azure.com/openai/v1/
// responses), the key in "api-key" and bound to that one origin, the deployment as the model.
void AiModelWireResponsesVendorsTests::azureRequestGoesToItsResourceWithItsKeyHeader() {
    const auto* azure = builtinVendor(QStringLiteral("azure"));
    QVERIFY(azure != nullptr);
    sak::ai::ModelCredentialSource credentials;
    QVERIFY(credentials.setApiKey(QStringLiteral("azure"), apiKey()));
    sak::ai::ModelEndpointSettings settings;
    QVERIFY(settings.setAzure(
        QStringLiteral("azure"), QStringLiteral("contoso"), QStringLiteral("gpt-deploy-1")));
    credentials.setEndpointSettings(settings);
    const auto credential = credentials.credentialFor(*azure);
    QVERIFY2(credential, qPrintable(credential ? QString() : credential.error()));

    OpenAIResponseRequest request;
    request.vendor_id = QStringLiteral("azure");
    request.model = QStringLiteral("whatever-the-box-says");
    request.instructions = QStringLiteral("Be brief.");
    request.input = QStringLiteral("Hello");
    request.previous_response_id = QStringLiteral("resp_azure_1");  // Azure keeps the chat
    const ResponsesWire wire;
    const auto sent = sak::ai::modelResponseTransportRequest(request, *azure, *credential, wire);
    QVERIFY2(sent, qPrintable(sent ? QString() : sent.error()));
    QCOMPARE(sent->url.toString(),
             QStringLiteral("https://contoso.openai.azure.com/openai/v1/responses"));
    QCOMPARE(sent->credential_header, QByteArrayLiteral("api-key"));
    QCOMPARE(sent->credential_value, apiKey().toUtf8());
    QCOMPARE(sent->credential_origin, QStringLiteral("https://contoso.openai.azure.com"));
    QVERIFY(sent->plain_http_origin.isEmpty());
    QCOMPARE(sak::ai::ModelTransport::refusalFor(*sent), QString());
    for (const auto& header : sent->headers) {
        QVERIFY(header.first.compare("Authorization", Qt::CaseInsensitive) != 0);
        QVERIFY(header.first.compare("api-key", Qt::CaseInsensitive) != 0);
    }
    const QJsonObject body = QJsonDocument::fromJson(sent->body).object();
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-deploy-1"));
    QCOMPARE(body.value(QStringLiteral("previous_response_id")).toString(),
             QStringLiteral("resp_azure_1"));
    QVERIFY(!body.contains(QStringLiteral("store")));

    // A deployment whose tool calling nothing confirms is refused a tool turn before sending.
    request.enable_local_tools = true;
    QVERIFY(!sak::ai::modelResponseTransportRequest(request, *azure, *credential, wire));
    QVERIFY(azure->quirks.max_retries == std::optional<int>(10));
    QVERIFY(azure->quirks.supports_strict_tools);
    QCOMPARE(azure->models_path, QStringLiteral("/openai/v1/models"));
}

void AiModelWireResponsesVendorsTests::azureIsNotOfferedWithoutACapture() {
    const auto* azure = builtinVendor(QStringLiteral("azure"));
    QVERIFY(azure != nullptr);
    QVERIFY(!azure->fixture);
    QVERIFY(azure->row.value(QStringLiteral("fixture_note"))
                .toString()
                .contains(QStringLiteral("not offered")));
    QVERIFY(
        sak::test::vendorCapture(QStringLiteral("azure"), QStringLiteral("anything")).isEmpty());
}

QTEST_GUILESS_MAIN(AiModelWireResponsesVendorsTests)
#include "test_ai_model_wire_responses_vendors.moc"
