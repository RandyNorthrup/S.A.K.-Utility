// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_chatgpt_sign_in.h"

#include "sak/ai/ai_id_token.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QRegularExpression>
#include <QThread>
#include <QUrlQuery>
#include <QUuid>

#include <tuple>
#include <utility>

namespace sak::ai {
namespace {

constexpr qint64 kMsPerSecond = 1000;
constexpr QLatin1StringView kDiscoveryPath("/.well-known/openid-configuration");
constexpr QLatin1StringView kAccessTokenField("access_token");
constexpr QLatin1StringView kRefreshTokenField("refresh_token");
constexpr QLatin1StringView kExpiresAtField("expires_at");
constexpr QLatin1StringView kScopeField("scope");
constexpr QLatin1StringView kClientIdField("client_id");
constexpr QLatin1StringView kOriginField("origin");
constexpr QLatin1StringView kIssuerField("issuer");
constexpr QLatin1StringView kAccountHashField("account_hash");
constexpr QLatin1StringView kConsentField("unattended_consent");
constexpr QLatin1StringView kHostIdField("host_id");
constexpr QLatin1StringView kNotSignedIn("Not signed in to ChatGPT");
constexpr QLatin1StringView kSignInAgain(
    "Your ChatGPT sign-in has expired or was revoked; sign in with ChatGPT again");

/// The token endpoint's answers that mean the refresh token is unusable (SIWC "Refresh errors").
const QStringList& unusableGrantErrors() {
    static const QStringList kErrors{
        QStringLiteral("invalid_grant"),
        QStringLiteral("invalid_refresh_token"),
        QStringLiteral("token_expired"),
        QStringLiteral("refresh_token_expired"),
        QStringLiteral("refresh_token_invalidated"),
        QStringLiteral("refresh_token_reused"),
    };
    return kErrors;
}

[[nodiscard]] QString originOf(const QString& url) {
    return ModelTransport::originOf(QUrl(url));
}

[[nodiscard]] QString planVendor() {
    return QString::fromLatin1(kChatGptPlanVendorId);
}

[[nodiscard]] qint64 nowMs() {
    return QDateTime::currentMSecsSinceEpoch();
}

/// The failure of a call to OpenAI's sign-in endpoints, never its body (it may echo a code).
[[nodiscard]] QString callFailure(const char* what, const ModelTransportResult& result) {
    return result.http_status != 0 ? QStringLiteral("ChatGPT refused %1 (HTTP %2)")
                                         .arg(QLatin1StringView(what))
                                         .arg(result.http_status)
                                   : QStringLiteral("ChatGPT could not be reached for %1: %2")
                                         .arg(QLatin1StringView(what), result.error);
}

}  // namespace

std::expected<ChatGptDiscovery, QString> parseChatGptDiscovery(const QByteArray& body,
                                                               const QString& issuer) {
    QJsonParseError error{};
    const QJsonObject root = QJsonDocument::fromJson(body, &error).object();
    if (error.error != QJsonParseError::NoError ||
        root.value(QStringLiteral("issuer")).toString() != issuer) {
        return std::unexpected(
            QStringLiteral("ChatGPT's sign-in discovery is not for %1").arg(issuer));
    }
    ChatGptDiscovery discovery;
    discovery.authorization_endpoint =
        root.value(QStringLiteral("authorization_endpoint")).toString();
    discovery.token_endpoint = root.value(QStringLiteral("token_endpoint")).toString();
    discovery.revocation_endpoint = root.value(QStringLiteral("revocation_endpoint")).toString();
    discovery.jwks_uri = root.value(QStringLiteral("jwks_uri")).toString();
    const QString origin = originOf(issuer);
    for (const QString* endpoint : {
             &discovery.authorization_endpoint,
             &discovery.token_endpoint,
             &discovery.revocation_endpoint,
             &discovery.jwks_uri,
         }) {
        if (endpoint->isEmpty() || originOf(*endpoint) != origin) {
            return std::unexpected(QStringLiteral(
                "ChatGPT's sign-in discovery names an endpoint off its own address"));
        }
    }
    return discovery;
}

QUrl chatGptAuthorizeUrl(const ChatGptDiscovery& discovery,
                         const ChatGptAuthorizeRequest& request) {
    QUrl url(discovery.authorization_endpoint);
    QUrlQuery query;
    const bool registering = request.saved_client_id.isEmpty();
    query.addQueryItem(QStringLiteral("client_id"),
                       registering ? QString::fromLatin1(kChatGptDynamicClient)
                                   : request.saved_client_id);
    query.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
    query.addQueryItem(QStringLiteral("redirect_uri"), request.redirect_uri);
    query.addQueryItem(QStringLiteral("scope"), QString::fromLatin1(kChatGptScopes));
    query.addQueryItem(QStringLiteral("resource"), QString::fromLatin1(kChatGptResource));
    query.addQueryItem(QStringLiteral("state"), request.pkce.state);
    query.addQueryItem(QStringLiteral("nonce"), request.nonce);
    query.addQueryItem(QStringLiteral("code_challenge"), request.pkce.challenge);
    query.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
    if (registering) {
        query.addQueryItem(QStringLiteral("agent_name_hint"),
                           QString::fromLatin1(kChatGptAgentName));
    }
    query.addQueryItem(QStringLiteral("ext_agent_host_id"), request.host_id);
    // Every value percent-encoded, so a space in the scope is %20 and nothing is read twice.
    QString encoded;
    for (const auto& item : query.queryItems(QUrl::FullyDecoded)) {
        if (!encoded.isEmpty()) {
            encoded += QLatin1Char('&');
        }
        encoded += item.first + QLatin1Char('=') +
                   QString::fromLatin1(QUrl::toPercentEncoding(item.second));
    }
    url.setQuery(encoded, QUrl::StrictMode);
    return url;
}

std::expected<QString, QString> chatGptCallbackClient(const OAuthCallback& callback,
                                                      const QString& saved_client_id) {
    const QString named = callback.params.value(QStringLiteral("client_id"));
    const QString dynamic = QString::fromLatin1(kChatGptDynamicClient);
    if (named == dynamic || (saved_client_id.isEmpty() && named.isEmpty())) {
        return std::unexpected(
            QStringLiteral("ChatGPT's answer did not name the client it issued to S.A.K."));
    }
    if (!saved_client_id.isEmpty() && !named.isEmpty() && named != saved_client_id) {
        // SIWC: "reject the result rather than replacing the selected account's registration".
        return std::unexpected(
            QStringLiteral("ChatGPT's answer named another client than S.A.K.'s registration"));
    }
    return named.isEmpty() ? saved_client_id : named;
}

std::expected<ChatGptTokenAnswer, QString> parseChatGptTokenAnswer(const QByteArray& body,
                                                                   bool needs_id_token) {
    QJsonParseError error{};
    const QJsonObject root = QJsonDocument::fromJson(body, &error).object();
    ChatGptTokenAnswer answer;
    answer.access_token = root.value(kAccessTokenField).toString();
    answer.refresh_token = root.value(kRefreshTokenField).toString();
    answer.id_token = root.value(QStringLiteral("id_token")).toString();
    answer.scope = root.value(kScopeField).toString();
    answer.expires_in_secs =
        static_cast<qint64>(root.value(QStringLiteral("expires_in")).toDouble());
    if (error.error != QJsonParseError::NoError ||
        root.value(QStringLiteral("token_type"))
                .toString()
                .compare(QLatin1StringView("Bearer"), Qt::CaseInsensitive) != 0 ||
        answer.access_token.isEmpty() || answer.refresh_token.isEmpty() ||
        answer.expires_in_secs <= 0 || (needs_id_token && answer.id_token.isEmpty())) {
        return std::unexpected(QStringLiteral("ChatGPT's token answer was not complete"));
    }
    return answer;
}

bool chatGptScopeGrantsPlan(const QString& scope) {
    static const QRegularExpression kSpace(QStringLiteral("\\s+"));
    return scope.split(kSpace, Qt::SkipEmptyParts).contains(QString::fromLatin1(kChatGptPlanScope));
}

bool chatGptGrantIsUnusable(const QByteArray& error_body) {
    const QJsonObject root = QJsonDocument::fromJson(error_body).object();
    QString code = root.value(QStringLiteral("error")).toString();
    if (code.isEmpty()) {
        code =
            root.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString();
    }
    return unusableGrantErrors().contains(code);
}

QByteArray formEncoded(const QList<std::pair<QString, QString>>& fields) {
    QByteArray body;
    for (const auto& [name, value] : fields) {
        if (!body.isEmpty()) {
            body += '&';
        }
        body += QUrl::toPercentEncoding(name) + '=' + QUrl::toPercentEncoding(value);
    }
    return body;
}

ChatGptPlanAccount::ChatGptPlanAccount(ModelCredentialStore* store,
                                       ModelCredentialSource* source,
                                       BrowserLaunchSeams browser,
                                       ChatGptSignInEndpoints endpoints,
                                       QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_source(source)
    , m_browser(std::move(browser))
    , m_endpoints(std::move(endpoints)) {
    connect(
        &m_transport, &ModelTransport::finished, this, &ChatGptPlanAccount::onTransportFinished);
    connect(
        &m_loopback, &OAuthLoopbackServer::callbackReceived, this, &ChatGptPlanAccount::onCallback);
    connect(&m_loopback, &OAuthLoopbackServer::failed, this, [this](const QString& reason) {
        endSignIn(false, reason);
    });
}

ChatGptPlanAccount::~ChatGptPlanAccount() {
    m_loopback.close();
    m_transport.cancel();
}

std::optional<QJsonObject> ChatGptPlanAccount::tokenRecord() const {
    if (m_store == nullptr) {
        return std::nullopt;
    }
    const auto record = m_store->loadRecord(planVendor(), ModelCredentialKind::OAuth);
    return record ? *record : std::nullopt;
}

QString ChatGptPlanAccount::savedClientId() const {
    const auto record = m_store->loadRecord(planVendor(), ModelCredentialKind::Registration);
    const QString client = record && *record ? (*record)->value(kClientIdField).toString()
                                             : QString();
    return client == QLatin1StringView(kChatGptDynamicClient) ? QString() : client;
}

std::expected<QString, QString> ChatGptPlanAccount::hostId() {
    static const QRegularExpression kHostId(
        QStringLiteral("^urn:uuid:[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"));
    const auto record = m_store->loadRecord(planVendor(), ModelCredentialKind::HostId);
    if (!record) {
        return std::unexpected(record.error());
    }
    if (*record) {
        QString saved = (*record)->value(kHostIdField).toString();
        if (!kHostId.match(saved).hasMatch()) {
            return std::unexpected(QStringLiteral("The vault's ChatGPT host id is not readable"));
        }
        return saved;
    }
    QString made = QStringLiteral("urn:uuid:") +
                   QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
    const auto saved = m_store->saveRecord(planVendor(),
                                           ModelCredentialKind::HostId,
                                           QJsonObject{{kHostIdField, made}});
    if (!saved) {
        return std::unexpected(saved.error());
    }
    return made;
}

std::expected<void, QString> ChatGptPlanAccount::storeToken(const QJsonObject& record) {
    const auto saved = m_store->saveRecord(planVendor(), ModelCredentialKind::OAuth, record);
    if (!saved) {
        return saved;
    }
    // Read back before the token is used (a rotated refresh token is the only copy there is).
    return m_store->vault().confirmOnDisk(planVendor(), ModelCredentialKind::OAuth, record);
}

std::expected<void, QString> ChatGptPlanAccount::loadSavedSignIn() {
    if (m_store == nullptr || m_source == nullptr) {
        return std::unexpected(QStringLiteral("The ChatGPT sign-in has no vault"));
    }
    const auto record = m_store->loadRecord(planVendor(), ModelCredentialKind::OAuth);
    if (!record) {
        return std::unexpected(record.error());
    }
    if (!*record) {
        m_source->clearSignInToken(planVendor());
        return {};
    }
    ModelSignInToken token;
    token.access_token = (*record)->value(kAccessTokenField).toString();
    token.expires_at_ms = static_cast<qint64>((*record)->value(kExpiresAtField).toDouble());
    token.origin = (*record)->value(kOriginField).toString();
    token.unattended_consent = (*record)->value(kConsentField).toBool();
    if (token.origin != QLatin1StringView(kChatGptPlanOrigin) ||
        !m_source->setSignInToken(planVendor(), token)) {
        return std::unexpected(QStringLiteral("The vault's ChatGPT sign-in is not readable"));
    }
    return {};
}

bool ChatGptPlanAccount::isSignedIn() const {
    return tokenRecord().has_value();
}

bool ChatGptPlanAccount::hasUnattendedConsent() const {
    const auto record = tokenRecord();
    return record && record->value(kConsentField).toBool();
}

std::expected<void, QString> ChatGptPlanAccount::setUnattendedConsent(bool allowed) {
    auto record = tokenRecord();
    if (!record) {
        return std::unexpected(QString(kNotSignedIn));
    }
    record->insert(kConsentField, allowed);
    auto stored = storeToken(*record);
    if (!stored) {
        return stored;
    }
    m_source->setUnattendedConsent(planVendor(), allowed);
    return {};
}

std::expected<void, QString> ChatGptPlanAccount::startSignIn(bool disclosure_accepted) {
    if (!disclosure_accepted) {
        // R-SIWC-7: the disclosure comes first, and nothing starts without its Continue.
        return std::unexpected(
            QStringLiteral("Read and accept what Sign in with ChatGPT sends and keeps first"));
    }
    if (isBusy()) {
        return std::unexpected(QStringLiteral("A ChatGPT sign-in or refresh is already running"));
    }
    if (m_store == nullptr || m_source == nullptr) {
        return std::unexpected(QStringLiteral("The ChatGPT sign-in has no vault"));
    }
    auto host = hostId();
    if (!host) {
        return std::unexpected(host.error());
    }
    m_authorize_url.clear();
    m_browser_error.clear();
    m_token.reset();
    send(Operation::SignInDiscovery, m_endpoints.issuer + kDiscoveryPath);
    return {};
}

std::expected<void, QString> ChatGptPlanAccount::startSignOut() {
    if (isBusy()) {
        return std::unexpected(QStringLiteral("A ChatGPT sign-in or refresh is already running"));
    }
    if (!tokenRecord()) {
        return std::unexpected(QString(kNotSignedIn));
    }
    if (m_discovery) {
        const QJsonObject record = *tokenRecord();
        send(Operation::SignOutRevoke,
             m_discovery->revocation_endpoint,
             formEncoded({
                 {QStringLiteral("client_id"), record.value(kClientIdField).toString()},
                 {QStringLiteral("token"), record.value(kRefreshTokenField).toString()},
                 {QStringLiteral("token_type_hint"), QStringLiteral("refresh_token")},
             }));
    } else {
        send(Operation::SignOutDiscovery, m_endpoints.issuer + kDiscoveryPath);
    }
    return {};
}

void ChatGptPlanAccount::cancel() {
    if (m_operation == Operation::SignInDiscovery || m_operation == Operation::SignInCallback ||
        m_operation == Operation::SignInToken || m_operation == Operation::SignInJwks) {
        m_loopback.close();
        m_transport.cancel();
        m_operation = Operation::Idle;
        m_pkce = PkcePair();
        m_token.reset();
    }
}

void ChatGptPlanAccount::send(Operation next, const QString& url, const QByteArray& form) {
    m_operation = next;
    ModelTransportRequest request;
    request.method = form.isEmpty() ? QByteArrayLiteral("GET") : QByteArrayLiteral("POST");
    request.url = QUrl(url);
    request.body = form;
    request.headers.append({QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json")});
    if (!form.isEmpty()) {
        request.headers.append({QByteArrayLiteral("Content-Type"),
                                QByteArrayLiteral("application/x-www-form-urlencoded")});
    }
    ModelTransportPolicy policy;  // no retry: a code or a refresh token is spent once
    policy.max_body_bytes = kChatGptAnswerMaxBytes;
    m_transport.start(request, policy);
}

void ChatGptPlanAccount::onTransportFinished(const ModelTransportResult& result) {
    switch (m_operation) {
    case Operation::SignInDiscovery:
    case Operation::RefreshDiscovery:
    case Operation::SignOutDiscovery:
        onDiscovery(result);
        return;
    case Operation::SignInToken:
        onSignInToken(result);
        return;
    case Operation::SignInJwks:
        onSignInJwks(result);
        return;
    case Operation::RefreshToken:
        onRefreshToken(result);
        return;
    case Operation::SignOutRevoke:
        onRevoke(result);
        return;
    case Operation::Idle:
    case Operation::SignInCallback:
        return;
    }
}

void ChatGptPlanAccount::onDiscovery(const ModelTransportResult& result) {
    const Operation operation = m_operation;
    auto discovery = result.outcome == ModelTransportOutcome::Succeeded
                         ? parseChatGptDiscovery(result.body, m_endpoints.issuer)
                         : std::expected<ChatGptDiscovery, QString>(
                               std::unexpected(callFailure("the sign-in discovery", result)));
    if (!discovery) {
        if (operation == Operation::RefreshDiscovery) {
            finishRefresh(discovery.error());
        } else if (operation == Operation::SignOutDiscovery) {
            m_operation = Operation::Idle;
            Q_EMIT finished(false, discovery.error());
        } else {
            endSignIn(false, discovery.error());
        }
        return;
    }
    m_discovery = *discovery;
    if (operation == Operation::RefreshDiscovery) {
        beginRefresh();
        return;
    }
    if (operation == Operation::SignOutDiscovery) {
        m_operation = Operation::Idle;
        std::ignore = startSignOut();
        return;
    }
    openAuthorizePage();
}

const ChatGptDiscovery& ChatGptPlanAccount::discovery() const {
    // Every step after discovery runs only once it answered; an empty document (no endpoints) makes
    // any request refused rather than sent anywhere.
    static const ChatGptDiscovery kNone;
    return m_discovery ? *m_discovery : kNone;
}

const ChatGptTokenAnswer& ChatGptPlanAccount::token() const {
    static const ChatGptTokenAnswer kNone;
    return m_token ? *m_token : kNone;
}

void ChatGptPlanAccount::openAuthorizePage() {
    m_pkce = createPkcePair();
    m_nonce = base64UrlNoPadding(systemRandomBytes(kPkceStateBytes));
    auto redirect = m_loopback.start(m_pkce.state, QString::fromLatin1(kChatGptCallbackPath));
    auto host = hostId();
    if (!redirect || !host) {
        endSignIn(false, !redirect ? redirect.error() : host.error());
        return;
    }
    m_redirect_uri = *redirect;
    m_operation = Operation::SignInCallback;
    m_authorize_url = chatGptAuthorizeUrl(discovery(),
                                          {
                                              .redirect_uri = m_redirect_uri,
                                              .pkce = m_pkce,
                                              .nonce = m_nonce,
                                              .host_id = *host,
                                              .saved_client_id = savedClientId(),
                                          });
    auto opened = openSignInPage(m_authorize_url, m_browser);
    m_browser_error = opened ? QString()
                             : QString::fromLatin1(kBrowserLaunchFailedNote).arg(opened.error());
    Q_EMIT signInUrlReady(m_authorize_url, m_browser_error);
}

void ChatGptPlanAccount::onCallback(const OAuthCallback& callback) {
    if (m_operation != Operation::SignInCallback) {
        return;
    }
    const QString saved = savedClientId();
    auto client = chatGptCallbackClient(callback, saved);
    if (!client) {
        endSignIn(false, client.error());
        return;
    }
    if (saved.isEmpty()) {
        // The issued client is S.A.K.'s registration from now on, whatever happens next.
        auto registered = m_store->saveRecord(planVendor(),
                                              ModelCredentialKind::Registration,
                                              QJsonObject{{kClientIdField, *client}});
        if (!registered) {
            endSignIn(false, registered.error());
            return;
        }
    }
    m_client_id = *client;
    m_token = ChatGptTokenAnswer{
        .access_token = {},
        .refresh_token = {},
        .id_token = {},
        .scope = callback.params.value(QStringLiteral("scope")),
    };
    send(Operation::SignInToken,
         discovery().token_endpoint,
         formEncoded({
             {QStringLiteral("grant_type"), QStringLiteral("authorization_code")},
             {QStringLiteral("code"), callback.code},
             {QStringLiteral("client_id"), m_client_id},
             {QStringLiteral("redirect_uri"), m_redirect_uri},
             {QStringLiteral("code_verifier"), m_pkce.verifier},
             {QStringLiteral("resource"), QString::fromLatin1(kChatGptResource)},
         }));
}

void ChatGptPlanAccount::onSignInToken(const ModelTransportResult& result) {
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        endSignIn(false, callFailure("the sign-in", result));
        return;
    }
    auto answer = parseChatGptTokenAnswer(result.body, true);
    if (!answer) {
        endSignIn(false, answer.error());
        return;
    }
    if (answer->scope.isEmpty()) {
        answer->scope = m_token ? m_token->scope : QString();
    }
    if (!chatGptScopeGrantsPlan(answer->scope)) {
        // "A valid ID token alone does not authorize ChatGPT plan usage."
        endSignIn(false,
                  QStringLiteral("ChatGPT did not grant plan usage (%1) to S.A.K.")
                      .arg(QLatin1StringView(kChatGptPlanScope)));
        return;
    }
    m_token = *answer;
    send(Operation::SignInJwks, discovery().jwks_uri);
}

void ChatGptPlanAccount::onSignInJwks(const ModelTransportResult& result) {
    if (result.outcome != ModelTransportOutcome::Succeeded || !m_token) {
        endSignIn(false, callFailure("the sign-in keys", result));
        return;
    }
    const auto account = verifyIdToken(m_token->id_token.toLatin1(),
                                       result.body,
                                       {
                                           .issuer = m_endpoints.issuer,
                                           .client_id = m_client_id,
                                           .nonce = m_nonce,
                                           .allow_missing_nonce = false,
                                           .now_secs = nowMs() / kMsPerSecond,
                                       });
    if (!account) {
        endSignIn(false, account.error());
        return;
    }
    if (refusedAsAnotherAccount(*account)) {
        return;
    }
    saveSignIn(*account);
}

bool ChatGptPlanAccount::refusedAsAnotherAccount(const QString& account) {
    const auto registration = m_store->loadRecord(planVendor(), ModelCredentialKind::Registration);
    const QString registered_account = registration && *registration
                                           ? (*registration)->value(kAccountHashField).toString()
                                           : QString();
    if (account.isEmpty() || registered_account.isEmpty() || account == registered_account) {
        return false;
    }
    // Another account than the registration's: nothing is stored and its grant is revoked.
    send(Operation::SignOutRevoke,
         discovery().revocation_endpoint,
         formEncoded({
             {QStringLiteral("client_id"), m_client_id},
             {QStringLiteral("token"), token().refresh_token},
             {QStringLiteral("token_type_hint"), QStringLiteral("refresh_token")},
         }));
    m_token.reset();
    m_refused_after_revoke = QStringLiteral(
        "This ChatGPT account is not the one S.A.K. is registered for; sign in with that "
        "account");
    return true;
}

void ChatGptPlanAccount::saveSignIn(const QString& account) {
    QJsonObject kept{{kClientIdField, m_client_id}};
    if (!account.isEmpty()) {
        kept.insert(kAccountHashField, account);
    }
    QJsonObject record{
        {kAccessTokenField, token().access_token},
        {kRefreshTokenField, token().refresh_token},
        {kExpiresAtField, static_cast<double>(nowMs() + (token().expires_in_secs * kMsPerSecond))},
        {kScopeField, token().scope},
        {kClientIdField, m_client_id},
        {kOriginField, QString::fromLatin1(kChatGptPlanOrigin)},
        {kIssuerField, m_endpoints.issuer},
        {kConsentField, false},
    };
    if (!account.isEmpty()) {
        record.insert(kAccountHashField, account);
    }
    const auto registered =
        m_store->saveRecord(planVendor(), ModelCredentialKind::Registration, kept);
    const auto stored = registered ? storeToken(record) : registered;
    auto loaded = stored ? loadSavedSignIn() : stored;
    endSignIn(loaded.has_value(),
              loaded ? QString::fromLatin1(kChatGptPlanStatus) : loaded.error());
}

void ChatGptPlanAccount::endSignIn(bool ok, const QString& message) {
    if (m_operation == Operation::Idle) {
        return;
    }
    m_operation = Operation::Idle;
    m_loopback.close();
    m_pkce = PkcePair();
    m_nonce.clear();
    m_token.reset();
    Q_EMIT finished(ok, message);
}

void ChatGptPlanAccount::refreshToken(const QString& vendor_id,
                                      QObject* context,
                                      std::function<void(const QString&)> done) {
    if (QThread::currentThread() != thread()) {
        // A subagent's client on its worker thread: the refresh itself runs on this one.
        QMetaObject::invokeMethod(
            this,
            [this, vendor_id, context, done = std::move(done)] {
                refreshToken(vendor_id, context, done);
            },
            Qt::QueuedConnection);
        return;
    }
    m_waiters.append({.context = QPointer<QObject>(context), .done = std::move(done)});
    if (vendor_id != planVendor()) {
        finishRefresh(QStringLiteral("No sign-in refresh is known for %1").arg(vendor_id));
        return;
    }
    if (m_operation == Operation::RefreshDiscovery || m_operation == Operation::RefreshToken) {
        return;  // single flight: it is answered when the running refresh ends
    }
    if (m_operation != Operation::Idle) {
        finishRefresh(QStringLiteral("A ChatGPT sign-in is running; try again when it ends"));
        return;
    }
    const auto record = tokenRecord();
    if (!record) {
        finishRefresh(QString(kNotSignedIn));
        return;
    }
    if (static_cast<qint64>(record->value(kExpiresAtField).toDouble()) >
        nowMs() + kChatGptRefreshWindowMs) {
        // Refreshed meanwhile (or another copy of the token is still fresh): only reload it.
        auto loaded = loadSavedSignIn();
        finishRefresh(loaded ? QString() : loaded.error());
        return;
    }
    if (m_discovery) {
        beginRefresh();
    } else {
        send(Operation::RefreshDiscovery, m_endpoints.issuer + kDiscoveryPath);
    }
}

void ChatGptPlanAccount::beginRefresh() {
    const auto record = tokenRecord();
    if (!record) {
        finishRefresh(QString(kNotSignedIn));
        return;
    }
    send(Operation::RefreshToken,
         discovery().token_endpoint,
         formEncoded({
             {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
             {QStringLiteral("client_id"), record->value(kClientIdField).toString()},
             {QStringLiteral("refresh_token"), record->value(kRefreshTokenField).toString()},
             {QStringLiteral("resource"), QString::fromLatin1(kChatGptResource)},
         }));
}

void ChatGptPlanAccount::onRefreshToken(const ModelTransportResult& result) {
    auto record = tokenRecord();
    if (!record) {
        finishRefresh(QString(kNotSignedIn));
        return;
    }
    if (result.outcome == ModelTransportOutcome::HttpError && chatGptGrantIsUnusable(result.body)) {
        // The refresh token is spent or revoked: the token record goes, the registration stays.
        std::ignore = m_store->vault().removeRecord(planVendor(), ModelCredentialKind::OAuth);
        m_source->clearSignInToken(planVendor());
        finishRefresh(QString(kSignInAgain));
        return;
    }
    if (result.outcome != ModelTransportOutcome::Succeeded) {
        finishRefresh(callFailure("the sign-in refresh", result));  // the record is kept
        return;
    }
    auto answer = parseChatGptTokenAnswer(result.body, false);
    if (!answer) {
        finishRefresh(answer.error());
        return;
    }
    const QString scope = answer->scope.isEmpty() ? record->value(kScopeField).toString()
                                                  : answer->scope;
    if (!chatGptScopeGrantsPlan(scope)) {
        std::ignore = m_store->vault().removeRecord(planVendor(), ModelCredentialKind::OAuth);
        m_source->clearSignInToken(planVendor());
        finishRefresh(QString(kSignInAgain));
        return;
    }
    record->insert(kAccessTokenField, answer->access_token);
    record->insert(kRefreshTokenField, answer->refresh_token);
    record->insert(kExpiresAtField,
                   static_cast<double>(nowMs() + (answer->expires_in_secs * kMsPerSecond)));
    record->insert(kScopeField, scope);
    // The rotated refresh token is in the vault, read back, before the new access token is used.
    const auto stored = storeToken(*record);
    auto loaded = stored ? loadSavedSignIn() : stored;
    finishRefresh(loaded ? QString() : loaded.error());
}

void ChatGptPlanAccount::finishRefresh(const QString& error) {
    if (m_operation == Operation::RefreshDiscovery || m_operation == Operation::RefreshToken) {
        m_operation = Operation::Idle;
    }
    const QList<Waiter> waiters = std::exchange(m_waiters, {});
    for (const Waiter& waiter : waiters) {
        if (!waiter.context) {
            continue;
        }
        QMetaObject::invokeMethod(
            waiter.context.data(),
            [done = waiter.done, error] { done(error); },
            Qt::QueuedConnection);
    }
}

void ChatGptPlanAccount::onRevoke(const ModelTransportResult& result) {
    m_operation = Operation::Idle;
    if (!m_refused_after_revoke.isEmpty()) {
        // The account-mismatch path of a sign-in: nothing was stored.
        const QString message = std::exchange(m_refused_after_revoke, QString());
        m_loopback.close();
        m_pkce = PkcePair();
        m_nonce.clear();
        Q_EMIT finished(false, message);
        return;
    }
    // Sign out: the token record is deleted whatever OpenAI answered (R-SIWC-7).
    auto removed = m_store->vault().removeRecord(planVendor(), ModelCredentialKind::OAuth);
    m_source->clearSignInToken(planVendor());
    if (!removed) {
        Q_EMIT finished(false, removed.error());
        return;
    }
    Q_EMIT finished(true,
                    result.outcome == ModelTransportOutcome::Succeeded
                        ? QStringLiteral("Signed out of ChatGPT; the sign-in is revoked")
                        : QStringLiteral("Signed out of ChatGPT; OpenAI did not confirm the "
                                         "revocation (%1)")
                              .arg(callFailure("the revocation", result)));
}

}  // namespace sak::ai
