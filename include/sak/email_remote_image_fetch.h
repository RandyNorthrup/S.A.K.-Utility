// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_remote_image_fetch.h
/// @brief The Email Inspector's Images switch: S.A.K. itself fetches a message's remote images,
///        only when the person turns the switch on, and only from the public internet.
///
/// The preview page never fetches anything (WEB_HOST_PLAN, UNTRUSTED). With the Images switch on,
/// S.A.K. downloads each remote <img> here and hands the bytes to the page as an image the
/// message carries, under the same caps and type checks. A remote address in an email is
/// attacker-chosen, so the fetch is held to these rules:
/// - http and https only, and no user name or password in the address;
/// - the host name is resolved here and EVERY answer must be a public address (no loopback,
///   private, link-local, CGNAT, unique-local, multicast, broadcast or reserved address, IPv4
///   inside IPv6 judged as IPv4); one bad answer refuses the whole fetch;
/// - the connection goes to the checked address itself (the request names the IP, the Host
///   header and the certificate and SNI name are the real host's, no proxy, HTTP/1.1), so a
///   second DNS answer cannot move it;
/// - redirects are followed by hand, at most three, each checked and resolved again, never from
///   https to http;
/// - no cookies are sent or kept, and a login challenge ends the fetch;
/// - at most web_host::kMaxInlineImageBytes per image, enforced while the bytes arrive;
/// - a time limit per transfer and per image;
/// - the bytes must read as png, jpeg, gif, webp or bmp.

#pragma once

#include <QHash>
#include <QHostAddress>
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>

#include <cstdint>
#include <functional>
#include <memory>

class QAuthenticator;
class QNetworkAccessManager;
class QNetworkCookieJar;
class QNetworkReply;
class QTimer;

namespace sak::email_remote {

/// Most redirects one image may follow.
inline constexpr int kMaxRedirects = 3;
/// Time limit for one HTTP transfer, and for one image from the first lookup to the last byte.
inline constexpr int kTransferTimeoutMs = 10'000;
inline constexpr int kImageTimeoutMs = 15'000;

/// Why @p url may not be fetched, or empty when it may: http or https, a host, no user info.
[[nodiscard]] QString urlRefusal(const QUrl& url);

/// @p address with an IPv4 address carried inside IPv6 (::ffff:a.b.c.d, 64:ff9b::a.b.c.d) taken
/// out as IPv4; any other address as it is.
[[nodiscard]] QHostAddress normalizedAddress(const QHostAddress& address);

/// Is @p address (normalized first) one the public internet routes to? Refused: loopback,
/// unspecified and 0.0.0.0/8, private (10/8, 172.16/12, 192.168/16), CGNAT (100.64/10),
/// link-local (169.254/16, fe80::/10), unique-local (fc00::/7), multicast, broadcast,
/// 192.0.0.0/24, 198.18/15 and 240/4.
[[nodiscard]] bool isPublicAddress(const QHostAddress& address);

/// Why the redirect from @p from to @p to (after @p followed earlier ones) may not be followed,
/// or empty when it may: at most kMaxRedirects, to http or https, never from https to http.
[[nodiscard]] QString redirectRefusal(const QUrl& from, const QUrl& to, int followed);

/// The answer to one host lookup: the addresses, or an error in words.
using ResolveDone = std::function<void(const QList<QHostAddress>& addresses, const QString& error)>;
/// Looks @p host up and calls @p done once, on the GUI thread, unless @p context is destroyed
/// first (then never).
using Resolver = std::function<void(const QString& host, const QObject* context, ResolveDone done)>;

#ifdef SAK_CORE_TEST_HOOKS
/// TEST BUILDS ONLY (SAK_CORE_TEST_HOOKS; never in a shipped binary, which the release scan
/// checks): what a test may change about the fetch. Each field left empty or unchanged keeps the
/// product's behaviour. A test maps its host names to 127.0.0.1 and allows exactly that address on
/// top of isPublicAddress; cookies and logins are each refused by two layers, and a test takes one
/// layer away to prove the other alone holds.
struct RemoteImageFetchHooks {
    Resolver resolve;                                          ///< empty: QHostInfo::lookupHost
    std::function<bool(const QHostAddress&)> address_allowed;  ///< empty: isPublicAddress
    int transfer_timeout_ms{kTransferTimeoutMs};
    int image_timeout_ms{kImageTimeoutMs};
    /// The jar: empty, a jar that never keeps or gives a cookie.
    std::function<QNetworkCookieJar*(QObject* parent)> make_cookie_jar;
    /// Each request's cookie load and save controls set to Manual.
    bool manual_cookies{true};
    /// A login challenge: empty, the fetch ends and no credentials are given.
    std::function<void(QNetworkReply* reply, QAuthenticator* authenticator)> answer_login;
    /// Each request's AuthenticationReuseAttribute set to Manual.
    bool manual_credentials{true};
};

/// TEST BUILDS ONLY: the hooks every fetcher made afterwards uses.
void setRemoteImageFetchHooksForTesting(const RemoteImageFetchHooks& hooks);

/// TEST BUILDS ONLY: back to the product's behaviour.
void clearRemoteImageFetchHooksForTesting();
#endif

/// Fetches remote images one by one, as the rules above say.
class RemoteImageFetcher : public QObject {
    Q_OBJECT

public:
    explicit RemoteImageFetcher(QObject* parent = nullptr);
    ~RemoteImageFetcher() override;
    RemoteImageFetcher(const RemoteImageFetcher&) = delete;
    RemoteImageFetcher& operator=(const RemoteImageFetcher&) = delete;
    RemoteImageFetcher(RemoteImageFetcher&&) = delete;
    RemoteImageFetcher& operator=(RemoteImageFetcher&&) = delete;

    /// Starts fetching @p url for the message @p message_id. The answer is imageFetched or
    /// imageRefused, exactly once, naming @p url exactly as given (the key the caller caches
    /// under).
    void fetch(std::uint64_t message_id, const QString& url);

    /// Stops every fetch under way; none of them answers.
    void cancelAll();

Q_SIGNALS:
    void imageFetched(std::uint64_t message_id, const QString& url, const QByteArray& bytes);
    void imageRefused(std::uint64_t message_id, const QString& url, const QString& reason);

private:
    struct Job;
    void connectLoginChallenge();
    void start(const std::shared_ptr<Job>& job);
    void connectTo(const std::shared_ptr<Job>& job, const QHostAddress& address);
    void onResolved(const std::shared_ptr<Job>& job,
                    const QList<QHostAddress>& addresses,
                    const QString& error);
    void onFinished(const std::shared_ptr<Job>& job);
    void followRedirect(const std::shared_ptr<Job>& job, const QNetworkReply& reply);
    static void onBytes(const std::shared_ptr<Job>& job);
    void refuse(const std::shared_ptr<Job>& job, const QString& reason);
    void succeed(const std::shared_ptr<Job>& job);
    void end(const std::shared_ptr<Job>& job);

    QNetworkAccessManager* m_network{nullptr};
    QHash<Job*, std::shared_ptr<Job>> m_jobs;
};

}  // namespace sak::email_remote
