// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_remote_image_fetch.cpp
/// @brief The Images switch's fetch: public addresses only, pinned, no cookies, capped, timed.

#include "sak/email_remote_image_fetch.h"

#include "sak/email_preview_content.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/web_host_policy.h"

#include <QAuthenticator>
#include <QHostInfo>
#include <QNetworkAccessManager>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include <algorithm>
#include <array>
#include <chrono>
#include <utility>

namespace sak::email_remote {

namespace {

constexpr int kIpv4InIpv6PrefixBits = 96;
constexpr std::size_t kIpv6Bytes = 16;
constexpr std::size_t kIpv4Bytes = 4;
constexpr quint32 kBitsPerByte = 8U;
constexpr int kHttpRedirectFirst = 300;
constexpr int kHttpRedirectLast = 399;
constexpr int kHttpOkFirst = 200;
constexpr int kHttpOkLast = 299;

struct Subnet {
    const char* network;
    int bits;
};

/// IPv4 ranges the QHostAddress predicates do not name.
constexpr auto kRefusedIpv4 = std::to_array<Subnet>({
    {.network = "0.0.0.0", .bits = 8},      // "this network"
    {.network = "100.64.0.0", .bits = 10},  // CGNAT
    {.network = "192.0.0.0", .bits = 24},   // IETF protocol assignments
    {.network = "198.18.0.0", .bits = 15},  // benchmarking
    {.network = "240.0.0.0", .bits = 4},    // reserved
});

/// NAT64's well-known prefix: the last 32 bits are an IPv4 address.
constexpr auto kNat64Prefix = "64:ff9b::";

/// A jar that never keeps or hands out a cookie (the request attributes say Manual as well).
class NoCookieJar final : public QNetworkCookieJar {
public:
    using QNetworkCookieJar::QNetworkCookieJar;
    [[nodiscard]] QList<QNetworkCookie> cookiesForUrl(const QUrl& /*url*/) const override {
        return {};
    }
    bool setCookiesFromUrl(const QList<QNetworkCookie>& /*cookies*/, const QUrl& /*url*/) override {
        return false;
    }
};

bool isHttpScheme(const QString& scheme) {
    return scheme == QLatin1String("http") || scheme == QLatin1String("https");
}

/// The Host header for @p url: its host, and its port when it is not the scheme's own.
QByteArray hostHeader(const QUrl& url) {
    QByteArray host = QUrl::toAce(url.host());
    if (url.host().contains(QLatin1Char(':'))) {
        host = "[" + url.host().toLatin1() + "]";
    }
    if (url.port() != -1) {
        host += ":" + QByteArray::number(url.port());
    }
    return host;
}

QString oversizeReason() {
    return QStringLiteral("it is larger than %1")
        .arg(formatBytes(static_cast<qint64>(web_host::kMaxInlineImageBytes)));
}

int statusOf(const QNetworkReply& reply) {
    return reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

bool isRedirect(const QNetworkReply& reply) {
    const int status = statusOf(reply);
    return status >= kHttpRedirectFirst && status <= kHttpRedirectLast &&
           reply.hasRawHeader("Location");
}

/// Why a finished transfer is refused before its body is looked at, or empty (a redirect is
/// not refused here: it is followed, and checked, by the caller).
QString finishedRefusal(bool over_cap, bool login_asked, const QNetworkReply& reply) {
    if (over_cap) {
        return oversizeReason();
    }
    if (login_asked) {
        return QStringLiteral("its server asked for a login, which is never given");
    }
    if (isRedirect(reply)) {
        return {};
    }
    if (reply.error() != QNetworkReply::NoError) {
        return reply.error() == QNetworkReply::OperationCanceledError
                   ? QStringLiteral("the transfer stopped or timed out")
                   : reply.errorString();
    }
    const int status = statusOf(reply);
    if (status < kHttpOkFirst || status > kHttpOkLast) {
        return QStringLiteral("the server answered %1").arg(status);
    }
    return {};
}

#ifdef SAK_CORE_TEST_HOOKS
RemoteImageFetchHooks& testHooks() {
    static RemoteImageFetchHooks hooks;
    return hooks;
}
#endif

Resolver defaultResolver() {
    return [](const QString& host, const QObject* context, ResolveDone done) {
        QHostInfo::lookupHost(host, context, [done = std::move(done)](const QHostInfo& info) {
            done(info.addresses(),
                 info.error() == QHostInfo::NoError ? QString() : info.errorString());
        });
    };
}

void resolveHost(const QString& host, const QObject* context, ResolveDone done) {
#ifdef SAK_CORE_TEST_HOOKS
    if (testHooks().resolve) {
        testHooks().resolve(host, context, std::move(done));
        return;
    }
#endif
    defaultResolver()(host, context, std::move(done));
}

bool addressAllowed(const QHostAddress& address) {
#ifdef SAK_CORE_TEST_HOOKS
    if (testHooks().address_allowed) {
        return testHooks().address_allowed(address);
    }
#endif
    return isPublicAddress(address);
}

int transferTimeoutMs() {
#ifdef SAK_CORE_TEST_HOOKS
    return testHooks().transfer_timeout_ms;
#else
    return kTransferTimeoutMs;
#endif
}

int imageTimeoutMs() {
#ifdef SAK_CORE_TEST_HOOKS
    return testHooks().image_timeout_ms;
#else
    return kImageTimeoutMs;
#endif
}

QNetworkCookieJar* makeCookieJar(QObject* parent) {
#ifdef SAK_CORE_TEST_HOOKS
    if (testHooks().make_cookie_jar) {
        return testHooks().make_cookie_jar(parent);
    }
#endif
    return new NoCookieJar(parent);
}

/// The second cookie layer, beside the jar that keeps nothing: no cookie read or written.
void setCookieControls(QNetworkRequest& request) {
#ifdef SAK_CORE_TEST_HOOKS
    if (!testHooks().manual_cookies) {
        return;
    }
#endif
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
}

/// The second login layer, beside ending the fetch on a challenge: no remembered login reused.
void setCredentialControls(QNetworkRequest& request) {
#ifdef SAK_CORE_TEST_HOOKS
    if (!testHooks().manual_credentials) {
        return;
    }
#endif
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
}

}  // namespace

#ifdef SAK_CORE_TEST_HOOKS
void setRemoteImageFetchHooksForTesting(const RemoteImageFetchHooks& hooks) {
    testHooks() = hooks;
}

void clearRemoteImageFetchHooksForTesting() {
    testHooks() = RemoteImageFetchHooks{};
}
#endif

QString urlRefusal(const QUrl& url) {
    if (!url.isValid() || !isHttpScheme(url.scheme().toLower())) {
        return QStringLiteral("only web (http or https) images are fetched");
    }
    if (url.host().isEmpty()) {
        return QStringLiteral("the address names no host");
    }
    if (!url.userName().isEmpty() || !url.password().isEmpty()) {
        return QStringLiteral("the address carries a user name or password");
    }
    return {};
}

QHostAddress normalizedAddress(const QHostAddress& address) {
    if (address.protocol() != QAbstractSocket::IPv6Protocol) {
        return address;
    }
    bool mapped = false;
    const quint32 v4 = address.toIPv4Address(&mapped);
    if (mapped) {
        return QHostAddress(v4);
    }
    if (address.isInSubnet(QHostAddress(QLatin1String(kNat64Prefix)), kIpv4InIpv6PrefixBits)) {
        const Q_IPV6ADDR bytes = address.toIPv6Address();
        std::array<quint8, kIpv6Bytes> octets{};
        std::ranges::copy(bytes.c, octets.begin());
        quint32 embedded = 0;
        for (std::size_t i = kIpv6Bytes - kIpv4Bytes; i < kIpv6Bytes; ++i) {
            embedded = (embedded << kBitsPerByte) | static_cast<quint32>(octets.at(i));
        }
        return QHostAddress(embedded);
    }
    return address;
}

namespace {

/// The local and private ranges QHostAddress names itself.
bool isNamedLocalRange(const QHostAddress& host) {
    return host.isLoopback() || host.isLinkLocal() || host.isPrivateUse() ||
           host.isUniqueLocalUnicast() || host.isSiteLocal();
}

/// Addresses that are not one host: unspecified, multicast and broadcast.
bool isNotOneHost(const QHostAddress& host) {
    return host.isNull() || host.isMulticast() || host.isBroadcast() ||
           host == QHostAddress(QHostAddress::AnyIPv4) ||
           host == QHostAddress(QHostAddress::AnyIPv6);
}

}  // namespace

bool isPublicAddress(const QHostAddress& address) {
    const QHostAddress host = normalizedAddress(address);
    if (isNotOneHost(host) || isNamedLocalRange(host)) {
        return false;
    }
    if (host.protocol() == QAbstractSocket::IPv4Protocol) {
        return std::ranges::none_of(kRefusedIpv4, [&host](const Subnet& subnet) {
            return host.isInSubnet(QHostAddress(QLatin1String(subnet.network)), subnet.bits);
        });
    }
    return true;
}

QString redirectRefusal(const QUrl& from, const QUrl& to, int followed) {
    if (followed >= kMaxRedirects) {
        return QStringLiteral("it redirected more than %1 times").arg(kMaxRedirects);
    }
    if (const QString refusal = urlRefusal(to); !refusal.isEmpty()) {
        return QStringLiteral("it redirected to an address that is not allowed: %1").arg(refusal);
    }
    if (from.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0 &&
        to.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) == 0) {
        return QStringLiteral("it redirected from https to plain http");
    }
    return {};
}

// ======================================================================================
// RemoteImageFetcher
// ======================================================================================

struct RemoteImageFetcher::Job {
    std::uint64_t message_id{0};
    QString original;  ///< the address the message names: the key the panel caches under
    QUrl current;      ///< where this hop goes (the real host, never the pinned address)
    int redirects{0};
    QNetworkReply* reply{nullptr};
    QByteArray bytes;
    QTimer* deadline{nullptr};
    bool over_cap{false};
    bool login_asked{false};
};

RemoteImageFetcher::RemoteImageFetcher(QObject* parent)
    : QObject(parent), m_network(new QNetworkAccessManager(this)) {
    // Straight to the checked address: a proxy would connect wherever it resolves the name.
    m_network->setProxy(QNetworkProxy::NoProxy);
    m_network->setCookieJar(makeCookieJar(m_network));
    m_network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    connectLoginChallenge();
    connect(m_network,
            &QNetworkAccessManager::proxyAuthenticationRequired,
            this,
            [this](const QNetworkProxy& /*proxy*/, QAuthenticator* /*authenticator*/) {
                cancelAll();
            });
}

RemoteImageFetcher::~RemoteImageFetcher() {
    cancelAll();
}

void RemoteImageFetcher::connectLoginChallenge() {
#ifdef SAK_CORE_TEST_HOOKS
    if (testHooks().answer_login) {
        connect(m_network,
                &QNetworkAccessManager::authenticationRequired,
                this,
                testHooks().answer_login);
        return;
    }
#endif
    // A login challenge ends the fetch: no credentials are ever offered for an email's image.
    connect(m_network,
            &QNetworkAccessManager::authenticationRequired,
            this,
            [this](QNetworkReply* reply, QAuthenticator* /*authenticator*/) {
                for (const auto& job : std::as_const(m_jobs)) {
                    if (job->reply == reply) {
                        job->login_asked = true;
                    }
                }
                reply->abort();
            });
}

void RemoteImageFetcher::fetch(std::uint64_t message_id, const QString& url) {
    const auto job = std::make_shared<Job>();
    job->message_id = message_id;
    job->original = url;
    job->current = QUrl(url);
    job->deadline = new QTimer(this);
    job->deadline->setSingleShot(true);
    job->deadline->setInterval(imageTimeoutMs());
    connect(job->deadline, &QTimer::timeout, this, [this, job] {
        refuse(job,
               QStringLiteral("it did not arrive within %1 seconds")
                   .arg(imageTimeoutMs() / kMillisecondsPerSecond));
    });
    m_jobs.insert(job.get(), job);
    job->deadline->start();
    start(job);
}

void RemoteImageFetcher::cancelAll() {
    const auto jobs = m_jobs.values();
    for (const auto& job : jobs) {
        end(job);
    }
}

void RemoteImageFetcher::start(const std::shared_ptr<Job>& job) {
    if (const QString refusal = urlRefusal(job->current); !refusal.isEmpty()) {
        refuse(job, refusal);
        return;
    }
    const QHostAddress literal(job->current.host());
    if (!literal.isNull()) {
        onResolved(job, {literal}, {});
        return;
    }
    const std::weak_ptr<Job> weak = job;
    resolveHost(job->current.host(),
                this,
                [this, weak](const QList<QHostAddress>& addresses, const QString& error) {
                    if (const auto alive = weak.lock(); alive && m_jobs.contains(alive.get())) {
                        onResolved(alive, addresses, error);
                    }
                });
}

void RemoteImageFetcher::onResolved(const std::shared_ptr<Job>& job,
                                    const QList<QHostAddress>& addresses,
                                    const QString& error) {
    if (!error.isEmpty() || addresses.isEmpty()) {
        refuse(job, QStringLiteral("its host could not be found"));
        return;
    }
    // Every answer must be public: one local or private answer refuses the whole fetch, so a
    // name cannot mix a decoy public address with an internal one.
    const bool all_public = std::ranges::all_of(addresses, [](const QHostAddress& address) {
        return addressAllowed(normalizedAddress(address));
    });
    if (!all_public) {
        refuse(job, QStringLiteral("its host points at a local or private address"));
        return;
    }
    connectTo(job, normalizedAddress(addresses.first()));
}

void RemoteImageFetcher::connectTo(const std::shared_ptr<Job>& job, const QHostAddress& address) {
    // The request names the checked address itself; the Host header and, for https, the
    // certificate and SNI name are the real host's, so the server and its certificate are the
    // ones the address belongs to and no second lookup can move the connection.
    QUrl pinned = job->current;
    pinned.setHost(address.toString());
    QNetworkRequest request(pinned);
    request.setRawHeader("Host", hostHeader(job->current));
    if (job->current.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0) {
        request.setPeerVerifyName(job->current.host());
    }
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    setCookieControls(request);
    setCredentialControls(request);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute,
                         QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setTransferTimeout(std::chrono::milliseconds(transferTimeoutMs()));
    job->bytes.clear();
    job->reply = m_network->get(request);
    job->reply->setReadBufferSize(web_host::kMaxInlineImageBytes + 1);
    connect(job->reply, &QNetworkReply::metaDataChanged, this, [this, job] {
        // A new response (after a login challenge Qt answered): only its own bytes count.
        job->bytes.clear();
        const int status = job->reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QVariant length = job->reply->header(QNetworkRequest::ContentLengthHeader);
        if (status >= kHttpOkFirst && status <= kHttpOkLast && length.isValid() &&
            length.toLongLong() > web_host::kMaxInlineImageBytes) {
            job->over_cap = true;
            job->reply->abort();
        }
    });
    connect(job->reply, &QNetworkReply::readyRead, this, [this, job] { onBytes(job); });
    connect(job->reply, &QNetworkReply::finished, this, [this, job] { onFinished(job); });
}

void RemoteImageFetcher::onBytes(const std::shared_ptr<Job>& job) {
    job->bytes += job->reply->readAll();
    if (job->bytes.size() > web_host::kMaxInlineImageBytes) {
        job->over_cap = true;
        job->reply->abort();
    }
}

void RemoteImageFetcher::onFinished(const std::shared_ptr<Job>& job) {
    if (!m_jobs.contains(job.get())) {
        return;
    }
    QNetworkReply* reply = job->reply;
    job->reply = nullptr;
    reply->deleteLater();
    if (const QString refusal = finishedRefusal(job->over_cap, job->login_asked, *reply);
        !refusal.isEmpty()) {
        refuse(job, refusal);
        return;
    }
    if (isRedirect(*reply)) {
        followRedirect(job, *reply);
        return;
    }
    // The last bytes count against the cap like the rest.
    job->bytes += reply->readAll();
    if (job->bytes.size() > web_host::kMaxInlineImageBytes) {
        refuse(job, oversizeReason());
        return;
    }
    succeed(job);
}

void RemoteImageFetcher::followRedirect(const std::shared_ptr<Job>& job,
                                        const QNetworkReply& reply) {
    const QUrl next = job->current.resolved(QUrl::fromEncoded(reply.rawHeader("Location")));
    if (const QString refusal = redirectRefusal(job->current, next, job->redirects);
        !refusal.isEmpty()) {
        refuse(job, refusal);
        return;
    }
    ++job->redirects;
    job->current = next;
    start(job);  // checked and resolved again, like the first address
}

void RemoteImageFetcher::succeed(const std::shared_ptr<Job>& job) {
    if (!email_preview::isPreviewImageType(email_preview::sniffImageMime(job->bytes))) {
        refuse(job, QStringLiteral("it is not a png, jpeg, gif, webp or bmp image"));
        return;
    }
    const std::uint64_t message_id = job->message_id;
    const QString url = job->original;
    const QByteArray bytes = job->bytes;
    end(job);
    Q_EMIT imageFetched(message_id, url, bytes);
}

void RemoteImageFetcher::refuse(const std::shared_ptr<Job>& job, const QString& reason) {
    if (!m_jobs.contains(job.get())) {
        return;
    }
    const std::uint64_t message_id = job->message_id;
    const QString url = job->original;
    end(job);
    Q_EMIT imageRefused(message_id, url, reason);
}

void RemoteImageFetcher::end(const std::shared_ptr<Job>& job) {
    if (!m_jobs.remove(job.get())) {
        return;
    }
    if (job->reply != nullptr) {
        QNetworkReply* reply = job->reply;
        job->reply = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (job->deadline != nullptr) {
        job->deadline->stop();
        job->deadline->deleteLater();
        job->deadline = nullptr;
    }
}

}  // namespace sak::email_remote
