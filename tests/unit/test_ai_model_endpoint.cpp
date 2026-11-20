// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_endpoint.cpp
/// @brief Where model requests go, and the plain-HTTP gate of owner decision D10.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.3 and 4.6a: HTTPS everywhere; plain http:// without
/// asking only to a loopback address; a LAN server only after the technician's opt-in for that
/// exact origin, which another host or port clears; without it nothing is sent, and no key goes
/// anywhere. The settings live in data/config and are written without following a link.
/// Contract tests against the built-in vendor rows and a loopback server; no network beyond it.

#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_transport.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire_responses.h"

#include "../support/junction_fixture.h"
#include "../support/loopback_model_vendor.h"

#include <QDir>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>

using sak::ai::ModelCredentialSource;
using sak::ai::ModelEndpointSettings;
using sak::ai::ModelVendorPreset;

namespace {

const QString kLan = QStringLiteral("http://192.168.1.20:1234");

const ModelVendorPreset* builtinVendor(const QString& id) {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    return registry ? registry->vendor(id) : nullptr;
}

QString refusalFor(const QString& origin) {
    return QStringLiteral(
               "%1 is plain HTTP to another computer, and unencrypted HTTP has not been allowed "
               "for it; nothing was sent. Use https://, or allow unencrypted HTTP for this "
               "endpoint in its settings.")
        .arg(origin);
}

}  // namespace

class AiModelEndpointTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void fixedAndLoopbackOriginsNeedNoSetting();
    void lanHttpIsRefusedWithoutTheOptIn();
    void optInHoldsOnlyForItsExactOrigin();
    void customServerNeedsAnAddress();
    void azureOriginComesFromTheResource();
    void keyIsNeverBoundToARefusedEndpoint();
    void clientRequestCarriesTheOptInForItsOriginOnly();
    void localServerWithoutAKeyIsAskedWithoutOne();
    void settingsRoundTripAndRefuseWhatTheSettersRefuse();
    void settingsAreNeverWrittenThroughAJunction();
    void warningNamesTheOriginAndWhatGoesOverIt();
};

void AiModelEndpointTests::fixedAndLoopbackOriginsNeedNoSetting() {
    const auto* openai = builtinVendor(QStringLiteral("openai"));
    const auto* lmstudio = builtinVendor(QStringLiteral("lmstudio"));
    QVERIFY(openai != nullptr && lmstudio != nullptr);
    const auto fixed = sak::ai::resolveModelEndpoint(*openai, {});
    QVERIFY(fixed);
    QCOMPARE(fixed->origin, QStringLiteral("https://api.openai.com"));
    QVERIFY(!fixed->plain_http_allowed);
    const auto local = sak::ai::resolveModelEndpoint(*lmstudio, {});
    QVERIFY(local);
    QCOMPARE(local->origin, QStringLiteral("http://127.0.0.1:1234"));
    QVERIFY(!local->plain_http_allowed);  // loopback HTTP needs no opt-in
    ModelEndpointSettings settings;
    QVERIFY(settings.setUrl(QStringLiteral("lmstudio"), QStringLiteral("http://[::1]:4321")));
    QVERIFY(!settings.needsPlainHttpOptIn(QStringLiteral("lmstudio")));
    QVERIFY(sak::ai::resolveModelEndpoint(*lmstudio, settings.setting(QStringLiteral("lmstudio"))));
}

void AiModelEndpointTests::lanHttpIsRefusedWithoutTheOptIn() {
    const auto* lmstudio = builtinVendor(QStringLiteral("lmstudio"));
    QVERIFY(lmstudio != nullptr);
    ModelEndpointSettings settings;
    QVERIFY(settings.setUrl(QStringLiteral("lmstudio"), kLan + QStringLiteral("/")));
    QVERIFY(settings.needsPlainHttpOptIn(QStringLiteral("lmstudio")));
    const auto refused =
        sak::ai::resolveModelEndpoint(*lmstudio, settings.setting(QStringLiteral("lmstudio")));
    QVERIFY(!refused);
    QCOMPARE(refused.error(), refusalFor(kLan));

    // The same address over HTTPS needs nothing.
    QVERIFY(
        settings.setUrl(QStringLiteral("lmstudio"), QStringLiteral("https://192.168.1.20:1234")));
    QVERIFY(!settings.needsPlainHttpOptIn(QStringLiteral("lmstudio")));
    QVERIFY(sak::ai::resolveModelEndpoint(*lmstudio, settings.setting(QStringLiteral("lmstudio"))));
}

void AiModelEndpointTests::optInHoldsOnlyForItsExactOrigin() {
    const auto* lmstudio = builtinVendor(QStringLiteral("lmstudio"));
    QVERIFY(lmstudio != nullptr);
    const QString id = QStringLiteral("lmstudio");
    ModelEndpointSettings settings;
    QVERIFY(!settings.allowPlainHttp(id));  // nothing to allow yet
    QVERIFY(settings.setUrl(id, kLan));
    QVERIFY(settings.allowPlainHttp(id));
    QVERIFY(!settings.needsPlainHttpOptIn(id));
    const auto allowed = sak::ai::resolveModelEndpoint(*lmstudio, settings.setting(id));
    QVERIFY2(allowed, qPrintable(allowed ? QString() : allowed.error()));
    QCOMPARE(allowed->origin, kLan);
    QVERIFY(allowed->plain_http_allowed);

    // Setting the same address again keeps it; another port or another host clears it.
    QVERIFY(settings.setUrl(id, kLan));
    QVERIFY(!settings.needsPlainHttpOptIn(id));
    QVERIFY(settings.setUrl(id, QStringLiteral("http://192.168.1.20:1235")));
    QVERIFY(settings.needsPlainHttpOptIn(id));
    QVERIFY(!sak::ai::resolveModelEndpoint(*lmstudio, settings.setting(id)));
    QVERIFY(settings.setUrl(id, kLan));
    QVERIFY(settings.needsPlainHttpOptIn(id));  // going back does not bring it back
    QVERIFY(settings.allowPlainHttp(id));
    QVERIFY(settings.setUrl(id, QStringLiteral("http://192.168.1.21:1234")));
    QVERIFY(settings.needsPlainHttpOptIn(id));
    QVERIFY(settings.setUrl(id, kLan));
    QVERIFY(settings.allowPlainHttp(id));
    settings.revokePlainHttp(id);
    QVERIFY(!sak::ai::resolveModelEndpoint(*lmstudio, settings.setting(id)));

    // The transport takes plain HTTP only to the allowed origin, never another one.
    sak::ai::ModelTransportRequest request;
    request.url = QUrl(kLan + QStringLiteral("/v1/chat/completions"));
    QVERIFY(!sak::ai::ModelTransport::refusalFor(request).isEmpty());
    request.plain_http_origin = kLan;
    QCOMPARE(sak::ai::ModelTransport::refusalFor(request), QString());
    request.plain_http_origin = QStringLiteral("http://192.168.1.20:1235");
    QVERIFY(!sak::ai::ModelTransport::refusalFor(request).isEmpty());
    request.plain_http_origin = QStringLiteral("http://192.168.1.21:1234");
    QVERIFY(!sak::ai::ModelTransport::refusalFor(request).isEmpty());
}

void AiModelEndpointTests::customServerNeedsAnAddress() {
    const auto* custom = builtinVendor(QStringLiteral("custom"));
    QVERIFY(custom != nullptr);
    const auto none = sak::ai::resolveModelEndpoint(*custom, {});
    QVERIFY(!none);
    QCOMPARE(none.error(), QStringLiteral("Set the address of the OpenAI-compatible server first"));
    ModelEndpointSettings settings;
    for (const char* bad : {"ftp://10.0.0.2/",
                            "http://10.0.0.2:8000/v1",
                            "http://user@10.0.0.2",
                            "http://10.0.0.2/?q=1",
                            "not an address",
                            ""}) {
        QVERIFY2(!settings.setUrl(QStringLiteral("custom"), QString::fromLatin1(bad)), bad);
    }
    QVERIFY(settings.setUrl(QStringLiteral("custom"), QStringLiteral("https://LLM.example.test")));
    const auto set = sak::ai::resolveModelEndpoint(*custom,
                                                   settings.setting(QStringLiteral("custom")));
    QVERIFY(set);
    QCOMPARE(set->origin, QStringLiteral("https://llm.example.test"));
}

void AiModelEndpointTests::azureOriginComesFromTheResource() {
    const auto* azure = builtinVendor(QStringLiteral("azure"));
    QVERIFY(azure != nullptr);
    const auto unset = sak::ai::resolveModelEndpoint(*azure, {});
    QVERIFY(!unset);
    QCOMPARE(unset.error(),
             QStringLiteral("Set the Azure OpenAI resource name and deployment first"));
    ModelEndpointSettings settings;
    QVERIFY(!settings.setAzure(
        QStringLiteral("azure"), QStringLiteral("evil.example.com/x"), QStringLiteral("gpt")));
    QVERIFY(!settings.setAzure(
        QStringLiteral("azure"), QStringLiteral("contoso"), QStringLiteral("a/b")));
    QVERIFY(settings.setAzure(
        QStringLiteral("azure"), QStringLiteral("Contoso-AI"), QStringLiteral("gpt-5-deploy")));
    const auto endpoint = sak::ai::resolveModelEndpoint(*azure,
                                                        settings.setting(QStringLiteral("azure")));
    QVERIFY(endpoint);
    QCOMPARE(endpoint->origin, QStringLiteral("https://contoso-ai.openai.azure.com"));
    QCOMPARE(endpoint->deployment, QStringLiteral("gpt-5-deploy"));
}

// The key is bound to the endpoint's exact origin; an endpoint that does not resolve gets none.
void AiModelEndpointTests::keyIsNeverBoundToARefusedEndpoint() {
    const auto* lmstudio = builtinVendor(QStringLiteral("lmstudio"));
    const auto* azure = builtinVendor(QStringLiteral("azure"));
    QVERIFY(lmstudio != nullptr && azure != nullptr);
    ModelCredentialSource credentials;
    QVERIFY(credentials.setApiKey(QStringLiteral("lmstudio"), sak::test::loopTestKey()));
    QVERIFY(credentials.setApiKey(QStringLiteral("azure"), sak::test::loopTestKey()));
    ModelEndpointSettings settings;
    QVERIFY(settings.setUrl(QStringLiteral("lmstudio"), kLan));
    credentials.setEndpointSettings(settings);
    const auto refused = credentials.credentialFor(*lmstudio);
    QVERIFY(!refused);
    QCOMPARE(refused.error(), refusalFor(kLan));
    QVERIFY(!credentials.credentialFor(*azure));

    QVERIFY(settings.allowPlainHttp(QStringLiteral("lmstudio")));
    QVERIFY(settings.setAzure(
        QStringLiteral("azure"), QStringLiteral("contoso"), QStringLiteral("dep")));
    credentials.setEndpointSettings(settings);
    const auto lan = credentials.credentialFor(*lmstudio);
    QVERIFY(lan);
    QCOMPARE(lan->origin, kLan);
    QVERIFY(lan->plain_http_allowed);
    QCOMPARE(lan->header, QByteArrayLiteral("Authorization"));
    const auto cloud = credentials.credentialFor(*azure);
    QVERIFY(cloud);
    QCOMPARE(cloud->origin, QStringLiteral("https://contoso.openai.azure.com"));
    QCOMPARE(cloud->header, QByteArrayLiteral("api-key"));
    QCOMPARE(cloud->value, sak::test::loopTestKey().toUtf8());
    QCOMPARE(cloud->deployment, QStringLiteral("dep"));
}

// The request ModelClient sends carries the opt-in for its own origin only: the transport takes
// it, and without the opt-in there is no credential and so no request at all.
void AiModelEndpointTests::clientRequestCarriesTheOptInForItsOriginOnly() {
    const auto vendors = sak::test::loopbackVendors(QStringLiteral("http://127.0.0.1:9"));
    QVERIFY(vendors);
    const ModelVendorPreset* loop = vendors->vendor(sak::test::kLoopVendor);
    QVERIFY(loop != nullptr);
    const auto credentials = sak::test::loopCredentials();
    ModelEndpointSettings settings;
    QVERIFY(settings.setUrl(sak::test::kLoopVendor, kLan));
    credentials->setEndpointSettings(settings);
    QVERIFY(!credentials->credentialFor(*loop));
    QVERIFY(settings.allowPlainHttp(sak::test::kLoopVendor));
    credentials->setEndpointSettings(settings);
    const auto credential = credentials->credentialFor(*loop);
    QVERIFY2(credential, qPrintable(credential ? QString() : credential.error()));

    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = loop->id;
    request.model = QStringLiteral("lan-model");
    request.input = QStringLiteral("Hello");
    const sak::ai::ResponsesWire wire;
    const auto sent = sak::ai::modelResponseTransportRequest(request, *loop, *credential, wire);
    QVERIFY2(sent, qPrintable(sent ? QString() : sent.error()));
    QCOMPARE(sent->url.toString(), kLan + QStringLiteral("/v1/responses"));
    QCOMPARE(sent->plain_http_origin, kLan);
    QCOMPARE(sent->credential_origin, kLan);
    QCOMPARE(sak::ai::ModelTransport::refusalFor(*sent), QString());
}

// A local server whose row lets it run without a key is asked without one: no credential header
// leaves S.A.K. (a loopback server records what arrived). A cloud vendor without a key refuses.
void AiModelEndpointTests::localServerWithoutAKeyIsAskedWithoutOne() {
    sak::test::ScriptedLoopbackHttpServer server(
        {sak::test::sseReply({sak::test::completedEvent("Hi.")})});
    QVERIFY(server.listening());
    const auto vendors = sak::test::loopbackVendors(server.origin());
    QVERIFY(vendors);
    ModelVendorPreset local = *vendors->vendor(sak::test::kLoopVendor);
    local.auth_methods = {QStringLiteral("none"), QStringLiteral("api_key_optional")};
    const ModelCredentialSource credentials;
    const auto credential = credentials.credentialFor(local);
    QVERIFY2(credential, qPrintable(credential ? QString() : credential.error()));
    QVERIFY(credential->header.isEmpty() && credential->value.isEmpty());

    sak::ai::OpenAIResponseRequest request;
    request.vendor_id = local.id;
    request.model = QStringLiteral("local-model");
    request.input = QStringLiteral("Hello");
    const sak::ai::ResponsesWire wire;
    const auto transport_request =
        sak::ai::modelResponseTransportRequest(request, local, *credential, wire);
    QVERIFY2(transport_request,
             qPrintable(transport_request ? QString() : transport_request.error()));
    sak::ai::ModelTransport transport;
    std::optional<sak::ai::ModelTransportResult> result;
    QObject::connect(&transport,
                     &sak::ai::ModelTransport::finished,
                     [&result](const sak::ai::ModelTransportResult& done) { result = done; });
    transport.start(*transport_request, sak::ai::ModelTransportPolicy{});
    QVERIFY(QTest::qWaitFor([&result]() { return result.has_value(); }, 15'000));
    QCOMPARE(result->outcome, sak::ai::ModelTransportOutcome::Succeeded);
    QCOMPARE(server.requests().size(), size_t{1});
    std::string sent = server.requests().front();
    std::ranges::transform(sent, sent.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    QVERIFY(sent.find("authorization:") == std::string::npos);

    const auto* openai = builtinVendor(QStringLiteral("openai"));
    QVERIFY(openai != nullptr);
    const auto keyless = credentials.credentialFor(*openai);
    QVERIFY(!keyless);
    QCOMPARE(keyless.error(), QStringLiteral("No API key is loaded for OpenAI"));
}

void AiModelEndpointTests::settingsRoundTripAndRefuseWhatTheSettersRefuse() {
    ModelEndpointSettings settings;
    QVERIFY(settings.setUrl(QStringLiteral("lmstudio"), kLan));
    QVERIFY(settings.allowPlainHttp(QStringLiteral("lmstudio")));
    QVERIFY(settings.setUrl(QStringLiteral("ollama"), QStringLiteral("http://10.0.0.5:11434")));
    QVERIFY(settings.setAzure(
        QStringLiteral("azure"), QStringLiteral("contoso"), QStringLiteral("dep")));
    const auto back = ModelEndpointSettings::fromJson(settings.toJson());
    QVERIFY(back);
    QCOMPARE(back->toJson(), settings.toJson());
    QVERIFY(!back->needsPlainHttpOptIn(QStringLiteral("lmstudio")));
    QVERIFY(back->needsPlainHttpOptIn(QStringLiteral("ollama")));
    QCOMPARE(back->setting(QStringLiteral("azure")).azure_deployment, QStringLiteral("dep"));

    // A hand edit that moved the address keeps no opt-in.
    const QByteArray moved =
        R"({"format_version":1,"endpoints":{"lmstudio":{"url":"http://192.168.1.99:1234",)"
        R"("plain_http_origin":"http://192.168.1.20:1234"}}})";
    const auto edited = ModelEndpointSettings::fromJson(moved);
    QVERIFY(edited);
    QVERIFY(edited->needsPlainHttpOptIn(QStringLiteral("lmstudio")));

    for (const QByteArray& bad :
         {QByteArray(R"({"format_version":2,"endpoints":{}})"),
          QByteArray("[]"),
          QByteArray(R"({"format_version":1,"endpoints":{"x":"http://10.0.0.1"}})"),
          QByteArray(R"({"format_version":1,"endpoints":{"x":{"url":"file:///c:/"}}})"),
          QByteArray(R"({"format_version":1,"endpoints":{"azure":{"azure_resource":"a.b"}}})")}) {
        QVERIFY2(!ModelEndpointSettings::fromJson(bad), bad.constData());
    }
}

void AiModelEndpointTests::settingsAreNeverWrittenThroughAJunction() {
    QTemporaryDir dir;
    QTemporaryDir outside;
    QVERIFY(dir.isValid());
    QVERIFY(outside.isValid());
    ModelEndpointSettings settings;
    QVERIFY(settings.setUrl(QStringLiteral("lmstudio"), kLan));
    const QString plain = QDir(dir.path()).filePath(QStringLiteral("ai_model_endpoints.json"));
    QVERIFY(sak::ai::saveModelEndpointSettings(plain, settings));
    const auto loaded = sak::ai::loadModelEndpointSettings(plain);
    QVERIFY(loaded);
    QCOMPARE(loaded->setting(QStringLiteral("lmstudio")).url, kLan);
    QVERIFY(sak::ai::loadModelEndpointSettings(QDir(dir.path()).filePath(QStringLiteral("none"))));

    const QString canary_name = QStringLiteral("keep.txt");
    const QByteArray canary_bytes("the canary must survive");
    QVERIFY(sak::test::createCanary(outside.path(), canary_name, canary_bytes));
    const QString config = QDir(dir.path()).filePath(QStringLiteral("config"));
    QVERIFY(sak::test::createJunction(config, outside.path()));
    QVERIFY(!sak::ai::saveModelEndpointSettings(
        QDir(config).filePath(QStringLiteral("ai_model_endpoints.json")), settings));
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QVERIFY(sak::test::canaryIntact(outside.path(), canary_name, canary_bytes));
}

void AiModelEndpointTests::warningNamesTheOriginAndWhatGoesOverIt() {
    const QString text = sak::ai::plainHttpWarningText(kLan);
    QVERIFY(text.startsWith(kLan + QStringLiteral(" is not encrypted.")));
    QVERIFY(text.contains(QStringLiteral("customer data")));
    QVERIFY(text.contains(QStringLiteral("API key")));
}

QTEST_GUILESS_MAIN(AiModelEndpointTests)
#include "test_ai_model_endpoint.moc"
