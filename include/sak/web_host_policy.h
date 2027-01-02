// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_policy.h
/// @brief Every decision the web host makes, as plain functions with no WebEngine in sight.
///
/// WHY THIS IS ITS OWN LIBRARY (sak_web_host_policy)
/// The web host (web_host_view.h, library sak_web_host) is thin glue between QtWebEngine and the
/// rules below: which URL a page may load, which file of a bundle a request names, what the CSP
/// says, what a bridge message may hold, how shown content is cleaned and which of its images
/// it shows, what each profile allows and what color each CSS variable paints. Kept here, each
/// rule runs in a unit test that loads no Chromium, so it is proved on any machine; the glue asks
/// this library for every decision and decides nothing itself. QtCore, QtGui's image reader (an
/// inlined image's real type and pixel count) and the one secret catalog, sak_secret_redaction.
///
/// docs/WEB_HOST_PLAN.md sections 1 and 2 are the contract; this header and that plan move
/// together.

#pragma once

#include "sak/web_host_export.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <mutex>
#include <optional>

namespace sak {

/// The two profiles (plan section 2): TRUSTED for S.A.K.'s own pages, UNTRUSTED for content.
enum class WebHostProfile : std::uint8_t {
    Trusted,
    Untrusted,
};

/// One page of S.A.K.'s own, compiled in (TRUSTED), named by its qrc prefix (W-D10).
struct WebHostBundle {
    QString qrc_prefix;  ///< "/web/<name>/": loaded as qrc:/web/<name>/..., never a file
    QString entry;       ///< "index.html": a file name directly under the prefix
    /// S.A.K.'s own CSS rules for a page whose files are pinned and cannot carry them (the chat's);
    /// empty for a page of S.A.K.'s making. Constant text of the program, never made from data.
    QString page_rules;
};

/// One image an email carries, as the consumer read it from the message.
struct WebHostImage {
    QString cid;   ///< its Content-ID as written; a leading "cid:" and surrounding <> are ignored
    QString mime;  ///< image/png, jpeg, gif, webp or bmp (never svg); its bytes must agree
    QByteArray bytes;  ///< the decoded image
};

/// Content shown in the UNTRUSTED profile: a plain value, nothing of WebEngine.
struct WebHostContent {
    QString html;                ///< the body as text (the consumer decoded the mail's charset)
    QList<WebHostImage> images;  ///< the images it carries; the first of one Content-ID wins
    QString plain_text;          ///< the text part, if any: the text-only rendering uses it first
};

/// What showContent did (plan section 1).
struct ShowContentResult {
    bool ok{false};         ///< the content is being shown (as html, or as text only)
    QString error;          ///< why not, in plain words, when !ok
    bool text_only{false};  ///< the images passed the caps: shown as text under the notice
    int left_out{0};        ///< how many images were not shown (all of them when text_only)
    QStringList reasons;    ///< why, in plain words: one per image, or the notice when text_only
};

}  // namespace sak

namespace sak::web_host {

// ======================================================================================
// Schemes and limits
// ======================================================================================

/// TRUSTED pages are loaded from qrc: (W-D10), each from its own bundle prefix only.
inline constexpr auto kQrcScheme = "qrc";

inline constexpr qsizetype kMebibyte = qsizetype{1024} * 1024;
inline constexpr qsizetype kMaxBridgeMessageBytes = 1 * kMebibyte;
inline constexpr int kMaxBridgeJsonDepth = 32;
inline constexpr qsizetype kMaxBridgeTypeLength = 64;
inline constexpr qsizetype kMaxBundlePathLength = 256;
inline constexpr int kMaxBundlePathSegments = 8;
/// The html a content document is made from, in characters: the sanitizer reads no further.
inline constexpr qsizetype kMaxContentHtmlChars = 2 * kMebibyte;
inline constexpr qsizetype kMaxContentImages = 1024;
inline constexpr qsizetype kMaxContentIdLength = 256;
/// How much of a refused URL a reason quotes.
inline constexpr qsizetype kReasonUrlChars = 160;
/// Inlined images: one image, all of them, and pixels per image (a decoded 24-megapixel image is
/// about 96 MB of memory).
inline constexpr qsizetype kMaxInlineImageBytes = 512 * qsizetype{1024};
inline constexpr qsizetype kMaxInlineImagesBytes = 1 * kMebibyte;
inline constexpr qint64 kMaxInlineImagePixels = qint64{24} * 1000 * 1000;
/// The longest data: URL Chromium navigates to (url::kMaxURLChars, 2 MiB), less a margin.
inline constexpr qsizetype kMaxDataDocumentUrlChars = (2 * kMebibyte) - 1024;
/// The text-only rendering's text, in characters (each is at most 6 bytes once escaped, so the
/// document stays well inside kMaxDataDocumentUrlChars once base64 encoded).
inline constexpr qsizetype kMaxTextOnlyChars = 192 * qsizetype{1024};

// ======================================================================================
// Bundles and the TRUSTED interceptor (web_host_bundle_policy.cpp)
// ======================================================================================

/// A bundle is well formed: a qrc_prefix of exactly "/web/<name>/" (name: a lower-case letter,
/// then lower-case letters, digits and '-', at most 32), and an entry that is one .html file name.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkBundle(
    const WebHostBundle& bundle);

/// The bundle's name, "<name>" of its prefix, for messages and logs.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString bundleName(const WebHostBundle& bundle);

/// The URL a TRUSTED view loads first: qrc:/web/<name>/<entry>.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QUrl bundleEntryUrl(const WebHostBundle& bundle);

/// The entry file as a resource path, ":/web/<name>/<entry>", which the view reads and checks
/// (checkEntryPage) before it loads the page.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString bundleEntryResource(const WebHostBundle& bundle);

/// The interceptor's decision for one request of a TRUSTED page showing @p bundle. This is where
/// the per-bundle allowlist lives (W-D10): Chromium rejects a qrc path source in a CSP ("invalid
/// source ... ignored", P0 on 6.11.3), so the CSP can only say qrc:. Only a GET of qrc: with no
/// host, user, port, query or fragment, whose path has no percent escape (so no encoded slash or
/// dot) and starts with the bundle's prefix, case and all, followed by plain segments of
/// [A-Za-z0-9._-] (never ".", "..", a leading dot or an empty segment) naming a file type on the
/// allow list. QtWebChannel's script is not one of them: it is injected into the bridge's own
/// world (W-D14), never requested by the page.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkTrustedRequest(
    const QUrl& url, const QByteArray& method, const WebHostBundle& bundle);

// ======================================================================================
// CSP and the entry page (web_host_csp_policy.cpp)
// ======================================================================================

/// The one Trusted Types policy name a TRUSTED page may create (W-D14): the chat's code
/// highlighter. No other name, and no 'allow-duplicates'.
inline constexpr auto kTrustedTypesPolicyName = "sak-highlight";

// The TRUSTED page's CSP pins its scripts by SHA-256 and is built from its bundle's manifest.json:
// trustedCsp and checkTrustedBundle (web_host_manifest.h).

/// The UNTRUSTED content's CSP: images from data: only, inline style, nothing else.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString untrustedCsp();

/// The <meta http-equiv="Content-Security-Policy"> element for @p csp.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QByteArray cspMetaElement(const QString& csp);

/// A bundle's entry file is fit to load: it carries cspMetaElement(@p csp) exactly once, the only
/// Content-Security-Policy it names, before its first script and stylesheet; and every script
/// it has is a file (a src attribute), never inline.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkEntryPage(
    const QByteArray& page, const QString& csp);

// ======================================================================================
// Requests, frames and navigation (web_host_request_policy.cpp, web_host_frame_policy.cpp,
// web_host_navigation_policy.cpp)
// ======================================================================================

/// The UNTRUSTED interceptor's scheme and method rule: only a GET of data:. Every other scheme
/// (http, https, ftp, ws, wss, file, blob, qrc, ...) is refused.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkUntrustedRequest(
    const QUrl& url, const QByteArray& method);

/// What a request is for (QWebEngineUrlRequestInfo::ResourceType, without Qt's enum).
enum class RequestKind : std::uint8_t {
    MainFrame,
    SubFrame,
    Image,
    Other,
};

/// What no page may navigate to, open or embed, in any frame and either profile (W-D13): the
/// browser's own pages and tools (chrome:, devtools:, chrome-untrusted:, chrome-extension:,
/// view-source:), file: and javascript: URLs, and about: pages but about:blank. A data: document
/// as a top-level page (@p top_level) is refused unless it is the host's own (@p host_document).
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkFrameTarget(
    const QUrl& url, bool top_level, bool host_document);

/// The one host document an UNTRUSTED view may load (W-D11, one-shot): the SHA-256 of the exact
/// data: URL showContent made. The interceptor lets ONE main-frame request hashing to it through,
/// and the allowance is then spent; a second identical request is refused. A new showContent
/// replaces (revokes) an allowance not yet spent. Safe across threads.
class HostDocumentAllowance {
public:
    SAK_WEB_HOST_POLICY_API void expect(const QUrl& url);
    /// True, once, for the URL expect() named; the allowance is spent by it.
    [[nodiscard]] SAK_WEB_HOST_POLICY_API bool consume(const QUrl& url);
    [[nodiscard]] SAK_WEB_HOST_POLICY_API bool pending() const;

private:
    mutable std::mutex m_mutex;
    QByteArray m_digest;
};

/// The TRUSTED interceptor's decision for one request of kind @p kind: a main or sub frame must
/// pass checkFrameTarget (never the host's data: document; a TRUSTED page has none), then every
/// request checkTrustedRequest.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkTrustedFrameRequest(
    const QUrl& url, const QByteArray& method, RequestKind kind, const WebHostBundle& bundle);

/// One request of UNTRUSTED content, as the interceptor sees it.
struct UntrustedRequest {
    QUrl url;
    QByteArray method;
    RequestKind kind{RequestKind::Other};
};

/// The UNTRUSTED interceptor's decision: a main-frame request only when it spends @p allowance
/// (the host's own document, once); no sub-frame at all; images only as data: GETs; nothing else
/// (no style sheet, script, font or fetch).
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkUntrustedFrameRequest(
    const UntrustedRequest& request, HostDocumentAllowance& allowance);

/// What kind of navigation the page asks for (QWebEnginePage::NavigationType, without Qt's enum).
enum class NavigationKind : std::uint8_t {
    LinkClicked,
    Typed,
    FormSubmitted,
    BackForward,
    Reload,
    Redirect,
    Other,
};

/// One navigation request.
struct NavigationRequest {
    QUrl url;
    NavigationKind kind{NavigationKind::Other};
    bool main_frame{true};
    QUrl expected_initial;  ///< the URL the view itself is loading, while that load is pending
};

/// A navigation decision: allowed, or refused with a reason. A main-frame link the user clicked
/// is handed to the consumer: an http, https or mailto address as @c link_activated, any other as
/// @c link_refused (with the reason), so the consumer can tell the user why nothing happened.
struct NavigationVerdict {
    bool allowed{false};
    QString reason;
    QUrl link_activated;
    QUrl link_refused;
};

/// Both profiles: only the view's own initial load of its main frame is allowed, and only when
/// checkFrameTarget accepts it. Every other navigation (a link, a form, a redirect, a meta
/// refresh, history, a frame) is refused, and the page stays where it was. A kRefusedLinkScheme
/// URL is always refused; a main-frame click on one reaches the consumer as @c link_refused with
/// the link it carries, or with the placeholder itself when that does not decode.
[[nodiscard]] SAK_WEB_HOST_POLICY_API NavigationVerdict
decideNavigation(const NavigationRequest& request);

/// A URL quoted in a reason: secrets redacted, cut to kReasonUrlChars.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString quotedUrl(const QUrl& url);

/// The scheme a refused link of UNTRUSTED content is written as (H2). Chromium blocks a click on a
/// file:, javascript: or data: link inside the page, so it would never reach decideNavigation and
/// the user would not be told; a link written as this private scheme does reach it, and is refused
/// there with the link the email wrote.
inline constexpr auto kRefusedLinkScheme = "sak-refused";

/// What the content builder writes for a link of the email, given as a browser reads the value
/// (sak::html::LinkRewriter): nullopt keeps it, when it is empty, a fragment of the document
/// itself ("#..."), or an http, https or mailto address; any other link (javascript:, data:,
/// file:, about:, blob:, vbscript:, a protocol handler such as ms-settings:, a UNC or relative
/// path) becomes kRefusedLinkScheme ":" and the base64url (no padding) of its UTF-8. The scheme
/// is read as a browser's URL parser reads it: ASCII whitespace and control characters trimmed
/// from both ends, tabs and line breaks removed, letters compared ignoring case.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::optional<QString> refusedLinkPlaceholder(
    const QString& link);

/// The link a kRefusedLinkScheme URL carries, or nullopt when @p url is not one or its payload is
/// not exactly base64url of UTF-8 (decideNavigation refuses those too, never lets them through).
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::optional<QString> refusedLinkOriginal(const QUrl& url);

// ======================================================================================
// Bridge messages (web_host_bridge_policy.cpp, web_host_flood_policy.cpp,
// web_host_secret_guard_policy.cpp)
// ======================================================================================

/// A message from the page: at most kMaxBridgeMessageBytes of UTF-8, a JSON object at most
/// kMaxBridgeJsonDepth deep, with a "type" of a letter then letters, digits or '_' (at most
/// kMaxBridgeTypeLength), no "sak" key (the bridge's own handshake never reaches the host), and
/// no key anywhere that names a secret (sak::ai::keyNamesASecret).
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<QJsonObject, QString> parsePageMessage(
    const QString& json);

/// A message to the page: secrets redacted value by value (sak::ai::redactSecretsInJson), then
/// compact JSON of at most kMaxBridgeMessageBytes.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<QString, QString> preparePageMessage(
    const QJsonObject& message);

/// The bridge's wire (W-D14), agreed with the chat lane: document CustomEvents whose detail is
/// always a JSON string. The page dispatches kPageToHostEvent; the bridge world dispatches
/// kHostToPageEvent.
inline constexpr auto kPageToHostEvent = "sak-to-host";
inline constexpr auto kHostToPageEvent = "sak-to-page";
/// The page's handshake, answered by the bridge world itself, on every hello, once the channel is
/// up; never forwarded to the host.
inline constexpr auto kHelloMessage = R"({"sak":"hello"})";
inline constexpr auto kHostReadyMessage = R"({"sak":"host-ready"})";
/// The one object on the channel, as the bridge world reaches it.
inline constexpr auto kBridgeObjectName = "bridge";
/// What the bridge world calls on that object right after it answers a hello with
/// kHostReadyMessage, so the host learns the page is listening (WebHostBridge::hostReady).
inline constexpr auto kHelloAnsweredMethod = "helloAnswered";

/// The script the view runs in the bridge's own world (W-D14), after QtWebChannel's
/// qwebchannel.js: it listens for kPageToHostEvent on the document, answers kHelloMessage with
/// kHostReadyMessage, forwards to the host only a JSON object with a "type" and no "sak" key,
/// and drops (counts, never answers) anything else: a detail that is not a string, not JSON, or
/// of another shape. What the host sends arrives as kHostToPageEvent. The page's world never
/// sees qt.webChannelTransport.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString bridgeWorldScript();

/// The flood limits on page messages (W-D14): a page in a render loop sent 13,476 messages in
/// 11 s (the chat bundle batches at about 60 a second when busy, so 600 is ten times that).
inline constexpr int kFloodMessagesPerSecond = 600;
inline constexpr int kFloodRepeatsPerSecond = 5;

struct FloodLimits {
    int per_second{kFloodMessagesPerSecond};           ///< messages passed per one-second window
    int identical_per_second{kFloodRepeatsPerSecond};  ///< copies of one exact message per window
};

inline constexpr qint64 kFloodWindowMs = 1000;

enum class FloodVerdict : std::uint8_t {
    Passed,
    DroppedOverRate,
    DroppedRepeated,
};

/// Counts page messages per one-second window, drops what passes the limits, and summarizes the
/// drops once per window (never a line per message). The clock is the caller's: @p now_ms.
class MessageFloodGuard {
public:
    SAK_WEB_HOST_POLICY_API explicit MessageFloodGuard(FloodLimits limits = {});
    [[nodiscard]] SAK_WEB_HOST_POLICY_API FloodVerdict admit(qint64 now_ms, const QString& text);
    /// The summary of the window that ended before @p now_ms, once; nullopt when it dropped
    /// nothing or was already taken.
    [[nodiscard]] SAK_WEB_HOST_POLICY_API std::optional<QString> takeSummary(qint64 now_ms);

private:
    void rollWindow(qint64 now_ms);

    FloodLimits m_limits;
    qint64 m_window_start{-1};
    int m_passed{0};
    int m_over_rate{0};
    int m_repeated{0};
    QHash<QByteArray, int> m_repeats;
    std::optional<QString> m_summary;
};

/// The refusal a to-page message that carries a secret value gets (W-D14), followed by its type
/// only: never the value, a piece of it, its hash or its length.
inline constexpr auto kSecretRefusal = "to-page message refused: contained a credential";
/// Values shorter than this are not matched (a two-letter PIN would match half of all text).
inline constexpr qsizetype kMinGuardedSecretChars = 8;

/// Does any key or string value of @p message contain one of @p secrets (each at least
/// kMinGuardedSecretChars long)? An empty list matches nothing.
[[nodiscard]] SAK_WEB_HOST_POLICY_API bool carriesSecret(const QJsonObject& message,
                                                         const QStringList& secrets);

/// kSecretRefusal and @p message's type.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString secretRefusal(const QJsonObject& message);

// ======================================================================================
// UNTRUSTED content (web_host_cid_policy.cpp, web_host_sanitizer_policy.cpp)
// ======================================================================================

/// @p cid without a leading "cid:" (any case) and surrounding angle brackets.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString normalizedContentId(const QString& cid);

/// Does the html reference @p reference ("cid:" and a percent-encoded id, RFC 2392) name the
/// image @p cid? The reference is percent-decoded; the local part (before the last '@') must
/// match exactly and the domain (after it) ignoring case (RFC 5322 msg-id).
[[nodiscard]] SAK_WEB_HOST_POLICY_API bool contentIdMatches(const QString& reference,
                                                            const QString& cid);

/// The content ids @p html references in a src, background or url(), percent-decoded, each once,
/// in order: what the consumer needs to pass, with the same rule the host inlines by.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QStringList referencedContentIds(const QString& html);

/// The notice a text-only rendering starts with: the email's images do not fit the caps.
inline constexpr auto kImagesTooLargeNotice =
    "Images too large to preview: this email is shown as text only.";

/// The one data: document UNTRUSTED content is shown as, and how it came out.
struct InlineContent {
    QUrl url;  ///< data:text/html;charset=utf-8;base64,... (the view loads exactly this)
    bool text_only{false};  ///< the caps were exceeded: shown as text, with the notice
    QStringList left_out;  ///< why images were left out (type, bytes, a second copy; or the notice)
};

/// The content as one data: document: "<!DOCTYPE html><html><head>", the CSP meta element FIRST
/// (a later meta CSP can only add restrictions), the color scheme (light: email is shown on
/// white), "</head><body>", then sanitizeContentHtml of the html with each cid: reference that
/// names a carried image of an allowed type (png, jpeg, gif, webp, bmp; its bytes must read as
/// that type) within kMaxInlineImageBytes and kMaxInlineImagePixels made that image's data: URI;
/// any other reference becomes an empty data: URI. When the images together pass
/// kMaxInlineImagesBytes, or one passes a cap, or the document passes kMaxDataDocumentUrlChars,
/// the content is NOT refused: it is shown text-only (textOnlyDocument). Refused only when it
/// carries more than kMaxContentImages images.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<InlineContent, QString> inlineContentDocument(
    const WebHostContent& content);

/// The html cleaned by the shared tag scanner, sak::html::sanitizeHtml (sak/html_scanner.h, which
/// says what it keeps), read to kMaxContentHtmlChars, each link passed through
/// refusedLinkPlaceholder. Defense in depth: the CSP meta first is the
/// guarantee, backed by JavaScript off, refused navigation and the one-shot allowance.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString sanitizeContentHtml(const QString& html);

/// The html as safe text: sak::html::htmlAsText (scripts, styles, comments and tags removed,
/// block ends as line breaks, the common character references decoded) of at most
/// kMaxContentHtmlChars of it, cut to kMaxTextOnlyChars.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString contentAsText(const QString& html);

/// The text-only document: the same head, kImagesTooLargeNotice, then @p content's plain_text
/// (or contentAsText of its html when it has none), escaped, as preformatted text.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QByteArray textOnlyDocument(const WebHostContent& content);

/// "<!DOCTYPE html><html><head>", the CSP meta element, the light color scheme, S.A.K.'s scroll
/// bar style, "</head><body>": how every content document starts.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QByteArray contentDocumentHead();

// ======================================================================================
// Profiles (web_host_profile_policy.cpp), the runtime (web_host_runtime_policy.cpp) and its
// working directory (web_host_workdir_policy.cpp)
// ======================================================================================

/// What one profile allows. The glue applies every field; the page tests read them back from
/// the live QWebEngineProfile and QWebEngineSettings.
struct ProfileSettings {
    bool off_the_record{true};       ///< a QWebEngineProfile with no storage name
    QString storage_name;            ///< always empty: a name would make it persistent
    bool memory_http_cache{true};    ///< MemoryHttpCache, never DiskHttpCache
    bool persistent_cookies{false};  ///< NoPersistentCookies
    bool spell_check{false};
    bool javascript{false};
    bool web_channel{false};  ///< the one bridge object; TRUSTED only
    bool javascript_can_open_windows{false};
    bool javascript_can_access_clipboard{false};
    bool javascript_can_paste{false};
    bool local_content_can_access_remote_urls{false};
    bool local_content_can_access_file_urls{false};
    bool plugins{false};
    bool pdf_viewer{false};
    bool navigate_on_drop{false};
    bool screen_capture{false};
    bool auto_load_icons{false};
    bool touch_icons{false};
    bool dns_prefetch{false};
    bool hyperlink_auditing{false};
    bool full_screen{false};
    bool allow_running_insecure_content{false};
    bool geolocation_on_insecure_origins{false};
    bool webrtc_public_interfaces_only{true};
    bool error_page{false};
    bool auto_load_images{true};
    bool context_menu{false};
    bool dev_tools{false};
    bool webgl{false};  ///< TRUSTED with GPU rendering only (W-D12)
};

/// What @p profile allows in a run that renders with the GPU or not (@p gpu_rendering, the
/// runtime's RenderMode::Gpu; never in an elevated run): WebGL only for TRUSTED on the GPU.
[[nodiscard]] SAK_WEB_HOST_POLICY_API ProfileSettings profileSettings(WebHostProfile profile,
                                                                      bool gpu_rendering);

/// The environment variables chromiumFlagsFor judges.
inline constexpr auto kDisableSandboxVariable = "QTWEBENGINE_DISABLE_SANDBOX";
inline constexpr auto kRemoteDebuggingVariable = "QTWEBENGINE_REMOTE_DEBUGGING";
inline constexpr auto kChromiumFlagsVariable = "QTWEBENGINE_CHROMIUM_FLAGS";

/// The working directory QtWebEngine's objects are made in (W-D7): @p candidate, cleaned, when it
/// is an absolute folder that is neither @p system_directory nor below it. Refused (fail closed)
/// when @p candidate is empty or relative, or is the system folder: Chromium stops in a CHECK
/// during its set-up there (breakpoint, exit 0x80000003). Which folder is the candidate is the
/// program's one seam (WebHostServices::engine_folder, filled by webHostServices()).
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<QString, QString> engineWorkingDirectory(
    const QString& candidate, const QString& system_directory);

/// W-D7, scoped: runs @p create (QtWebEngine's profile and view) with the working directory
/// @p candidate, as engineWorkingDirectory checks it, and sets it back to @p restore_to before
/// returning: on success, on an error and on an exception alike, in one RAII scope. Only on the
/// application's thread. Refused with nothing run when @p candidate is refused, @p restore_to is
/// empty, or the folder cannot be entered; an error when the working directory cannot be set
/// back to @p restore_to.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> runInEngineWorkingDirectory(
    const QString& candidate,
    const QString& system_directory,
    const QString& restore_to,
    const std::function<std::expected<void, QString>()>& create);

/// The folder in this run's temporary folder QtWebEngine starts in (W-D7): data\temp\run-...\webwd.
inline constexpr auto kEngineFolderName = "webwd";

/// The SDDL allow entries that folder gets after the run folder's own (SYSTEM, Administrators and,
/// when not elevated, the person running it). None today (P0: the renderer needs none); the
/// seam for a read-and-traverse entry a page may need one day, never a write.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QStringList engineFolderReaderAces();

/// The access mask an SDDL allow entry @p ace grants (its third field, hex or a known alias), or
/// nullopt when it is not an allow entry S.A.K. can read. Pure; used to keep the reader entries
/// read-only.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::optional<quint32> sddlAllowMask(const QString& ace);

/// Chromium switches every run sets (plan section 3; W0 confirms the list on a loadable runtime).
[[nodiscard]] SAK_WEB_HOST_POLICY_API QStringList requiredChromiumSwitches();

/// How an elevated run keeps Chromium's GPU process (W-D12). Slot 2 (lane CHAT P0) decides;
/// until it proves (a), the default is (b).
enum class ElevatedGpu : std::uint8_t {
    Disabled,          ///< (b) --disable-gpu and --disable-3d-apis, and WebGL off in the profile
    SandboxedProcess,  ///< (a) Qt's own out-of-process, sandboxed GPU, with no switch added
};

/// The switches S.A.K. adds for a run (W-D12): requiredChromiumSwitches, and when @p is_elevated
/// with ElevatedGpu::Disabled also --disable-gpu and --disable-3d-apis. A run that is not
/// elevated keeps the GPU as Qt sets it. Never --no-sandbox and never a network service switch
/// (the network service stays as Chromium places it: an accepted residual for 0.10.0, W-D13);
/// nothing Qt adds is removed: these are only added to QTWEBENGINE_CHROMIUM_FLAGS.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QStringList
chromiumSwitchesFor(bool is_elevated, ElevatedGpu elevated_gpu = ElevatedGpu::Disabled);

/// How pages are drawn (W-D12, the owner's ruling of 2026-11-21).
enum class RenderMode : std::uint8_t {
    /// The default, and every elevated run: Qt Quick composes the view with Direct3D's WARP
    /// software rasterizer and Chromium draws without the GPU. No graphics driver is loaded, so
    /// nothing is written outside the app folder (P0, the cheaper of its two WARP rows).
    Software,
    /// The user's setting, honored only when not elevated: Qt's default (the GPU), whose
    /// graphics driver keeps a shader cache file in the Windows user folder.
    Gpu,
};

/// How pages are rendered, set before the first QtWebEngine object exists: environment variables
/// for Qt Quick and switches for Chromium. No application attribute (not Qt::
/// AA_ShareOpenGLContexts, which would force GL; Direct3D 11 needs none, P0).
struct RenderConfig {
    QString name;                         ///< "software" or "gpu", for the log
    RenderMode mode{RenderMode::Software};
    QHash<QString, QString> environment;  ///< variables to set (Qt Quick's RHI, Qt's caches)
    QStringList chromium_switches;        ///< added to QTWEBENGINE_CHROMIUM_FLAGS
    QStringList cleared;                  ///< inherited variables unset (clearedQtVariables)
};

/// Qt Quick's graphics back end and its software preference: what RenderMode::Software adds.
inline constexpr auto kRhiBackendVariable = "QSG_RHI_BACKEND";
inline constexpr auto kRhiPreferSoftwareVariable = "QSG_RHI_PREFER_SOFTWARE_RENDERER";

/// Qt's own shader disk caches, off in every configuration (W-D3): Qt Quick's automatic pipeline
/// cache, which makes <cache>\qtpipelinecache-<abi> below QStandardPaths::CacheLocation for every
/// view (a WebEngine view composes through Qt Quick), and the OpenGL program binary cache
/// (qtshadercache-<abi>). Qt reads this one variable for both; QSG_RHI_DISABLE_DISK_CACHE covers
/// the first only. A graphics driver's own cache is the driver's (kGpuSettingNote).
inline constexpr auto kShaderDiskCacheOffVariable = "QT_DISABLE_SHADER_DISK_CACHE";

/// The Qt variables that name a file or folder Qt writes or reads as a cache, cleared for the
/// process in every configuration before the QApplication exists (W-D3: nothing is written outside
/// the app folder, and an inherited variable does not override that): QSG_RHI_PIPELINE_CACHE_SAVE
/// and QSG_RHI_PIPELINE_CACHE_LOAD (Qt Quick's pipeline cache file, which every view would save to
/// or read from), and QML_DISK_CACHE_PATH (the QML disk cache's folder; Qt Qml loads with Qt
/// Quick).
[[nodiscard]] SAK_WEB_HOST_POLICY_API QStringList clearedQtVariables();

/// The log line for an inherited variable the run cleared: its name, never its value, which may
/// hold a path.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString clearedVariableLine(const QString& name);

/// The render configuration of a run (W-D12): software unless @p user_prefers_gpu and the run is
/// not @p is_elevated (an elevated run never keeps a GPU process, whatever the setting). Both
/// configurations set kShaderDiskCacheOffVariable and clear clearedQtVariables.
[[nodiscard]] SAK_WEB_HOST_POLICY_API RenderConfig renderConfigFor(bool is_elevated,
                                                                   bool user_prefers_gpu);

/// The plain note beside the GPU setting, for the consumer's settings page.
inline constexpr auto kGpuSettingNote =
    "With this on, the graphics driver keeps a cache file in your Windows user folder, outside "
    "S.A.K.'s folder. Takes effect the next time S.A.K. starts.";

/// The environment WebHostRuntime inherits, by name. Refused: any QTWEBENGINE_DISABLE_SANDBOX or
/// QTWEBENGINE_REMOTE_DEBUGGING (the web view then does not start, and says so), and a
/// QTWEBENGINE_CHROMIUM_FLAGS switch outside the short list a technician may need
/// (--disable-gpu, --disable-gpu-compositing). The result is the QTWEBENGINE_CHROMIUM_FLAGS value
/// to set: the inherited switches, then chromiumSwitchesFor @p is_elevated, then @p render's
/// switches, each once.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<QString, QString> chromiumFlagsFor(
    const QHash<QString, QString>& environment, bool is_elevated, const RenderConfig& render);

// ======================================================================================
// Theme (web_host_theme_policy.cpp)
// ======================================================================================

enum class ThemeMode : std::uint8_t {
    Light,
    Dark,
};

/// One CSS custom property and its value.
struct ThemeVariable {
    QString name;
    QString value;
};

/// What the page's theme is made of: the mode picks the palette spec (theme_palette_spec.h), and
/// the font is the application's.
struct ThemeInputs {
    ThemeMode mode{ThemeMode::Light};
    QString font_family;
    double font_point_size{0};
};

/// The page's CSS variables, generated from the palette spec and the design tokens; no color is
/// written here.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QList<ThemeVariable> themeVariables(
    const ThemeInputs& inputs);

/// The theme script a TRUSTED page gets (W-D10: qrc: files are served as they are, so the theme is
/// not written into the page): the variables and the color scheme on the root element, and html
/// and body painted with the window color and no margin, so the page meets the panel without a
/// seam. Set through the CSSOM, which a style-src without 'unsafe-inline' does not block.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString themeUpdateScript(const ThemeInputs& inputs);

/// The script that gives a TRUSTED page @p rules (S.A.K.'s scroll bars, then
/// WebHostBundle::page_rules) as a style sheet after its own, once per document. A constructed
/// sheet, which the page's style-src does not block.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString pageRulesScript(const QString& rules);

/// The window color of @p mode, which the view also paints behind a TRUSTED page.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString windowColor(ThemeMode mode);

/// The Windows modules Qt WebEngine's core imports that an edition of Windows can lack: Media
/// Foundation, which the N editions carry only with the Media Feature Pack (W3).
inline constexpr std::array<const char*, 3> kMediaFoundationModules = {
    "mf.dll",
    "mfplat.dll",
    "mfreadwrite.dll",
};

/// What the user is told when the web host cannot load because Media Foundation is missing
/// (coordinator, 2026-11-24). The rest of S.A.K. starts and works as it does without it.
inline constexpr auto kMediaFeaturePackReason =
    "The built-in browser (the AI chat, the workflow canvas and the email preview) needs the "
    "Windows Media Feature Pack, which this edition of Windows does not include. Install it "
    "from Settings > Apps > Optional features, then restart S.A.K.";

/// Why the web host could not load, for the user: kMediaFeaturePackReason when one of
/// kMediaFoundationModules (any case) is among @p missing_system_modules, the Windows modules
/// found missing from System32 after the load failed; @p generic_reason otherwise.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString
webHostUnavailableReason(const QStringList& missing_system_modules, const QString& generic_reason);

}  // namespace sak::web_host
