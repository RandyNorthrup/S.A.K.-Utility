// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QHash>
#include <QHostAddress>
#include <QLatin1StringView>
#include <QList>
#include <QString>
#include <QUrl>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

/// @file ai_web_fetch.h
/// @brief The assistant's guarded web fetch (web_fetch): one public HTTPS page, read by S.A.K.
/// from the technician's PC, for the model. The rules are the reference harness's guarded fetch,
/// brought over unchanged where S.A.K. has the same parts. Each hop of a fetch:
///
///   - checks the URL (checkAiWebFetchUrl): https only (download_file's rule too; a plain http
///     page is refused, never upgraded), no user name or password, at most
///     kAiWebFetchUrlMaxChars, no local or reserved name, no literal non-public address;
///   - resolves the name and refuses it when ANY answer is not a public address
///     (sak::net::classifyAddress): a rebinding setup mixes a public answer with a private one.
///     When an answer is IPv6, the network's NAT64 prefixes are learned (RFC 7050, once per
///     fetch) and an answer under one is judged by the IPv4 address it carries; while they
///     cannot be learned, no IPv6 answer is used;
///   - PINS the checked answers: the connection goes to one of those addresses, never to a
///     second lookup of the name, with TLS SNI, certificate verification and the Host header all
///     on the real name (IAiWebFetchTransport);
///   - follows a redirect on the same host, checked, resolved and pinned again, at most
///     kAiWebFetchMaxRedirects times; a redirect to another host is handed back to the model,
///     which fetches it in a new call (the host every call names is the host it reads);
///   - reads at most kAiWebFetchMaxBytes of an allowed content type, after decompression, within
///     kAiWebFetchTimeoutMs for the whole fetch, then turns HTML into text through S.A.K.'s one
///     tag scanner for untrusted html and leaves text as it is.
///
/// download_file takes the same path (AiWebFetcher::fetchBytes): the same URL checks, the same
/// resolve, check and pin on every hop, but a redirect to another host is followed (checked,
/// resolved and pinned like the first URL), the body is not decoded and is streamed to the
/// caller's sink within the caller's own cap and time, and any content type is taken.
///
/// What the model receives marks the page as untrusted data between markers the page cannot know;
/// what the server chose (a redirect's target, the content) stays inside them, and what is said
/// outside them is S.A.K.'s own, naming a server's type or coding only when it is a short token.
///
/// The resolver and the transport are seams (@ref AiWebFetchDeps): the product gives the system
/// resolver and the pinned HTTPS transport (aiSystemWebFetchDeps), a test gives its own. The
/// address rule is not part of either, so no seam can turn it off: whatever a resolver answers is
/// judged here before anything connects.

namespace sak::ai {

/// The whole fetch, redirects and body included, ends by this deadline.
inline constexpr int kAiWebFetchTimeoutMs = 30'000;
/// Redirects followed on the same host, each hop resolved, checked and pinned again.
inline constexpr int kAiWebFetchMaxRedirects = 5;
/// The body after any decompression; a larger page is refused, never cut.
inline constexpr qsizetype kAiWebFetchMaxBytes = qsizetype{5} * 1024 * 1024;
/// What the model receives of the page's text.
inline constexpr qsizetype kAiWebFetchMaxContentChars = 50'000;
/// A longer URL is refused: it is sent to the host, so it bounds what a URL can carry out.
inline constexpr qsizetype kAiWebFetchUrlMaxChars = 2048;
inline constexpr int kAiWebFetchDefaultPort = 443;
/// One pinned address's TLS connection; the next checked address is tried after it.
inline constexpr int kAiWebFetchConnectAttemptMs = 10'000;
/// Checked addresses a hop tries at most, in the resolver's order.
inline constexpr qsizetype kAiWebFetchMaxPinnedAddresses = 8;
/// Random bytes (as hex) in the markers around a page's content.
inline constexpr int kAiWebFetchMarkerBytes = 8;
/// A media type or a coding a server sent is named only when it is a token this long at most.
inline constexpr qsizetype kAiWebFetchTokenMaxChars = 64;
/// A network failure's detail is cut to this.
inline constexpr qsizetype kAiWebFetchDetailMaxChars = 300;
/// A 2xx answer is the page; any other is refused (a redirect is followed or handed back first).
inline constexpr int kAiWebFetchHttpSuccessMin = 200;
inline constexpr int kAiWebFetchHttpSuccessMax = 299;
/// What web_fetch asks for, and the codings it can decode.
inline constexpr QLatin1StringView kAiWebFetchAccept{
    "text/html, text/markdown, text/plain;q=0.9, application/json;q=0.8, */*;q=0.1"};
inline constexpr QLatin1StringView kAiWebFetchAcceptEncoding{"gzip, deflate"};
/// What a bytes fetch asks for: anything, as it is stored (no content coding).
inline constexpr QLatin1StringView kAiWebFetchBytesAccept{"*/*"};
inline constexpr QLatin1StringView kAiWebFetchBytesAcceptEncoding{"identity"};

/// Why a fetch did not happen or did not finish. Each has its own sentence and its own id.
enum class AiWebFetchRefusal : std::uint8_t {
    InvalidUrl,
    NotHttps,
    Credentials,
    UrlTooLong,
    ReservedHost,
    PrivateAddress,
    Unresolved,
    Nat64Unknown,
    TooManyRedirects,
    RedirectWithoutLocation,
    RedirectRefused,
    HttpStatus,
    TooLarge,
    NoContentType,
    ContentType,
    Xhtml,
    Encoding,
    Undecodable,
    Timeout,
    Cancelled,
    Certificate,
    Unreachable,
    Network,
    MalformedResponse,
    /// The body could not be kept where the caller streams it (a download's temporary file).
    Storage,
};

/// The refusal's id in a tool result ("private_address").
[[nodiscard]] QString aiWebFetchRefusalId(AiWebFetchRefusal refusal);

/// One refusal: its kind and the sentence the model reads.
struct AiWebFetchFailure {
    AiWebFetchRefusal kind{AiWebFetchRefusal::Network};
    QString reason;
};

/// A URL after the first checks: what a lookup and a connection name, or why it is refused.
struct AiWebFetchUrlCheck {
    /// The URL, its fragment dropped (it is never sent).
    QUrl url;
    /// The host in ASCII (punycode), lower case, without IPv6 brackets or a trailing dot.
    QString host;
    /// The host's address when the URL names one; nullopt for a name to look up.
    std::optional<QHostAddress> address;
    /// Set when the URL is refused.
    std::optional<AiWebFetchFailure> failure;

    [[nodiscard]] bool ok() const { return !failure.has_value(); }
};

/// The first checks on @p raw, before any lookup or approval. Pure.
[[nodiscard]] AiWebFetchUrlCheck checkAiWebFetchUrl(const QString& raw);

/// What a redirect is compared on: the host and a port other than 443.
[[nodiscard]] QString aiWebFetchApprovalHost(const QUrl& url);

/// Where one request goes: the URL as sent and the checked address it is pinned to.
struct AiWebFetchTarget {
    QUrl url;
    /// The URL's host: the name TLS sends and verifies and the Host header carries.
    QString host;
    /// The checked public address the connection is made to.
    QHostAddress address;
    quint16 port{static_cast<quint16>(kAiWebFetchDefaultPort)};
    /// The Accept and Accept-Encoding headers sent; an empty one is not sent.
    QByteArray accept;
    QByteArray accept_encoding;
};

/// A response as a transport hands it over.
struct AiWebFetchResponse {
    int status{0};
    /// Header names in lower case; a repeated header's values joined with ", ".
    QHash<QByteArray, QByteArray> headers;
    /// The body as it came off the wire (still content-coded). A transport never fills it: it
    /// streams a body to its sink. web_fetch puts here what its own sink kept.
    QByteArray body;
};

/// The Content-Length @p response declares, when it declares one number.
[[nodiscard]] std::optional<qint64> aiWebFetchDeclaredLength(const AiWebFetchResponse& response);

/// Where a transport streams a 2xx answer's body (not a redirect's or an error's), piece by
/// piece as it arrives, so no body is ever held whole unless the sink keeps it. An error stops
/// the transfer, and the transport fails with AiWebFetchTransportError::Refused. Called on the
/// transport's own thread while the caller waits for it, never after.
class IAiWebFetchBodySink {
public:
    IAiWebFetchBodySink() = default;
    virtual ~IAiWebFetchBodySink() = default;
    IAiWebFetchBodySink(const IAiWebFetchBodySink&) = delete;
    IAiWebFetchBodySink& operator=(const IAiWebFetchBodySink&) = delete;
    IAiWebFetchBodySink(IAiWebFetchBodySink&&) = delete;
    IAiWebFetchBodySink& operator=(IAiWebFetchBodySink&&) = delete;

    /// The answer's status and headers, once, before any of its body.
    [[nodiscard]] virtual std::expected<void, QString> begin(const AiWebFetchResponse& head) = 0;
    /// The next piece of the body, as it came off the wire.
    [[nodiscard]] virtual std::expected<void, QString> write(QByteArrayView bytes) = 0;
};

enum class AiWebFetchTransportError : std::uint8_t {
    /// No connection to the address (refused, no route, no answer within the attempt).
    Unreachable,
    /// The TLS certificate was not trusted for the name.
    Certificate,
    Timeout,
    Cancelled,
    /// The connection failed some other way, or closed before the response was whole.
    Network,
    /// The body sink refused the body (its cap, or where it keeps it).
    Refused,
    /// The answer is not a well-formed HTTP/1.1 response.
    Malformed,
};

struct AiWebFetchTransportFailure {
    AiWebFetchTransportError error{AiWebFetchTransportError::Network};
    /// The connection (TLS included) was up: the answer was this address's, so no other checked
    /// address is tried.
    bool connected{false};
    /// What went wrong in a few words: an error name, never a certificate's names, never text
    /// the server sent.
    QString detail;
};

/// What one seam call works within: the time left of the fetch and the turn's Stop.
struct AiWebFetchCallBounds {
    int timeout_ms{0};
    std::function<bool()> cancelled;
};

/// Looks a name up. Blocking; it ends by @p bounds' time and polls its cancel check.
class IAiWebFetchResolver {
public:
    IAiWebFetchResolver() = default;
    virtual ~IAiWebFetchResolver() = default;
    IAiWebFetchResolver(const IAiWebFetchResolver&) = delete;
    IAiWebFetchResolver& operator=(const IAiWebFetchResolver&) = delete;
    IAiWebFetchResolver(IAiWebFetchResolver&&) = delete;
    IAiWebFetchResolver& operator=(IAiWebFetchResolver&&) = delete;

    /// Every address @p host resolves to, in the resolver's order, or why it did not resolve.
    [[nodiscard]] virtual std::expected<QList<QHostAddress>, QString> resolve(
        const QString& host, const AiWebFetchCallBounds& bounds) const = 0;
};

/// Makes one GET to a pinned target. Blocking; it ends by @p bounds' time and polls its cancel
/// check. It connects to @p target's address and nothing else: it never looks a name up. A 2xx
/// answer's body goes to @p sink as it arrives; the response it returns has no body.
class IAiWebFetchTransport {
public:
    IAiWebFetchTransport() = default;
    virtual ~IAiWebFetchTransport() = default;
    IAiWebFetchTransport(const IAiWebFetchTransport&) = delete;
    IAiWebFetchTransport& operator=(const IAiWebFetchTransport&) = delete;
    IAiWebFetchTransport(IAiWebFetchTransport&&) = delete;
    IAiWebFetchTransport& operator=(IAiWebFetchTransport&&) = delete;

    [[nodiscard]] virtual std::expected<AiWebFetchResponse, AiWebFetchTransportFailure> get(
        const AiWebFetchTarget& target,
        const AiWebFetchCallBounds& bounds,
        IAiWebFetchBodySink& sink) const = 0;
};

/// A page that was read.
struct AiWebFetchPage {
    QString url;
    QString final_url;
    int status{0};
    QString content_type;
    /// The body's size after decompression.
    qsizetype bytes{0};
    /// The text was cut to kAiWebFetchMaxContentChars.
    bool truncated{false};
};

/// How one fetch ended.
struct AiWebFetchOutcome {
    enum class Kind : std::uint8_t {
        Page,
        /// A redirect to another host, handed back to the model (not followed).
        Moved,
        Failed,
    };
    Kind kind{Kind::Failed};
    AiWebFetchPage page;
    /// Moved: the redirect's target, as checked.
    QString location;
    /// Page and Moved: what the model receives (the facts, the notice and the marked content).
    QString text;
    /// Failed: why.
    AiWebFetchFailure failure;
};

/// What a bytes fetch (download_file) runs within: the caller's own limits.
struct AiWebFetchBytesLimits {
    /// The body's size, enforced while it streams.
    qint64 max_bytes{0};
    /// The whole fetch, redirects and body included.
    int timeout_ms{0};
    /// Redirects followed, to any host, each checked like the first URL.
    int max_redirects{0};
};

/// How a bytes fetch ended: the bytes were all handed to the sink, or why not.
struct AiWebFetchBytesOutcome {
    std::optional<AiWebFetchFailure> failure;
    /// The URL the body came from, after redirects.
    QString final_url;
    qint64 bytes{0};
};

/// What a fetch runs on.
struct AiWebFetchDeps {
    std::shared_ptr<const IAiWebFetchResolver> resolver;
    std::shared_ptr<const IAiWebFetchTransport> transport;
    /// The whole fetch's deadline: kAiWebFetchTimeoutMs unless a test shortens it (a longer one
    /// is cut to kAiWebFetchTimeoutMs).
    int timeout_ms{kAiWebFetchTimeoutMs};
};

/// The product's seams: this PC's resolver and the pinned HTTPS transport
/// (ai_web_fetch_transport.h).
[[nodiscard]] AiWebFetchDeps aiSystemWebFetchDeps();

/// The fetch. Thread-safe and blocking: run it on a worker.
class AiWebFetcher {
public:
    /// A one-line progress note ("Resolving docs.example.com").
    using NoteSink = std::function<void(const QString& text)>;

    explicit AiWebFetcher(AiWebFetchDeps deps);

    /// Fetches @p raw_url. Ends with the page, a redirect to another host, or why nothing was
    /// read; @p cancelled is the turn's Stop, polled throughout. Logs the host and the outcome
    /// only: a path or a query can carry what the conversation put there.
    [[nodiscard]] AiWebFetchOutcome fetch(const QString& raw_url,
                                          const std::function<bool()>& cancelled,
                                          const NoteSink& note = {}) const;

    /// download_file's fetch of @p raw_url: the same checks and pinning on every hop, redirects
    /// to other hosts followed, the body streamed to @p sink within @p limits (deps' timeout_ms is
    /// not used). The body is asked for and taken without a content coding.
    [[nodiscard]] AiWebFetchBytesOutcome fetchBytes(const QString& raw_url,
                                                    const AiWebFetchBytesLimits& limits,
                                                    IAiWebFetchBodySink& sink,
                                                    const std::function<bool()>& cancelled,
                                                    const NoteSink& note = {}) const;

private:
    AiWebFetchDeps m_deps;
};

}  // namespace sak::ai
