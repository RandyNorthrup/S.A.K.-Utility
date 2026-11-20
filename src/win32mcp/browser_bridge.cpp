// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_bridge.h"

#include "sak/no_follow_fs.h"
#include "sak/win32mcp/browser_contract.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>

#include <algorithm>

namespace sak::win32mcp::browser {

namespace {

QString compactJson(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

// A screenshot payload is page-influenced in size (a full-page capture scales
// with the document height). Cap the base64 length so a pathological page
// cannot flood the model context or the transport; a rejected capture returns
// an honest error, not a silent truncation. 16 MiB of base64 is ~12 MiB of PNG
// -- ample for any real viewport.
constexpr int kMaxScreenshotBase64 = 16 * 1024 * 1024;

// A printed PDF scales with the page; cap the base64 so a pathological document
// cannot flood the transport. 24 MiB of base64 is ~18 MiB of PDF; a rejected
// print returns an honest error telling the caller to narrow it with
// page_ranges.
constexpr int kMaxPdfBase64 = 24 * 1024 * 1024;

// A generic (non-snapshot/screenshot/PDF) reply -- e.g. a browser_read of page
// content -- flows straight into the model's text context as compact JSON. The
// native-messaging decoder permits a frame up to kMaxNativeMessageBytes (64
// MiB), so without a response-side cap a hostile or pathological page could
// flood the transport and the model context. 8 MiB of JSON text is far beyond
// any real page read; a larger reply is refused with an honest error, matching
// the way screenshot/PDF replies are capped rather than passed through.
constexpr int kMaxReplyTextChars = 8 * 1024 * 1024;

// The folder a browser_print PDF or a presentation screenshot lands in: the
// user's Downloads under a SAK-Utility subfolder -- the natural, visible place
// for a saved page. There is no fallback: with no Downloads folder the save is
// refused and says so. The name is timestamped and the bytes are written by US
// (the extension only returns the payload), so a page can steer neither the
// path nor the filename.
QString defaultOutputDirectory() {
    const QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (downloads.isEmpty()) {
        return {};
    }
    return QDir(downloads).filePath(QStringLiteral("SAK-Utility"));
}

QString outputStamp() {
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmss-zzz"));
}

// Write @p bytes as a new file @p name in @p directory (created when missing)
// without following a link: the server may run elevated, and the folder is one
// the signed-in user (or anything running as them) can write, so the folder is
// held, the file staged under a random name and published by a rename relative
// to the held folder, never replacing what is there. Returns the final path,
// or empty with @p error set.
QString writeOutputFile(const QString& directory,
                        const QString& name,
                        const QByteArray& bytes,
                        QString* error) {
    if (directory.isEmpty()) {
        *error = QStringLiteral("There is no Downloads folder to save into.");
        return {};
    }
    const QFileInfo folder(directory);
    auto parent = no_follow::HeldDirectory::open(folder.absolutePath());
    if (!parent) {
        *error = QStringLiteral("Cannot open the output folder: %1").arg(parent.error());
        return {};
    }
    auto held = parent->child(folder.fileName(), true);
    if (!held) {
        *error = QStringLiteral("Cannot open the output folder: %1").arg(held.error());
        return {};
    }
    auto staged = no_follow::StagedFile::create(*held, name);
    if (!staged) {
        *error = QStringLiteral("Cannot create %1: %2").arg(name, staged.error());
        return {};
    }
    // flush() inside publish() forces the buffered bytes to the OS and surfaces
    // a write error (disk full, quota) that a bare write()==size check would
    // miss, so a truncated file is never reported as a successful save.
    if (staged->device().write(bytes) != bytes.size()) {
        *error = QStringLiteral("Cannot write %1.").arg(held->filePath(name));
        return {};
    }
    QString final_path = staged->finalPath();
    if (auto published = staged->publish(no_follow::Publish::NoReplace); !published) {
        *error = QStringLiteral("Cannot save %1: %2").arg(final_path, published.error());
        return {};
    }
    return final_path;
}

// Only image types WE emit are honored; anything else is coerced to PNG so a
// tampered or unexpected mimeType can never turn the image block into an
// arbitrary content type.
QString sanitizedImageMime(const QString& mime) {
    if (mime == QLatin1String("image/png") || mime == QLatin1String("image/jpeg") ||
        mime == QLatin1String("image/webp")) {
        return mime;
    }
    return QStringLiteral("image/png");
}

// PNG header field offsets/lengths (fixed by the PNG spec): the 8-byte
// signature, the IHDR chunk type at byte 12, and the big-endian width@16 /
// height@20. Reading height@20..23 needs at least 24 bytes present.
constexpr int kPngSignatureLength = 8;
constexpr int kPngChunkTypeLength = 4;
constexpr int kPngIhdrTypeOffset = 12;
constexpr int kPngWidthOffset = 16;
constexpr int kPngHeightOffset = 20;
constexpr int kPngMinHeaderBytes = 24;

// Read the true pixel dimensions from a PNG's IHDR chunk: 8-byte signature,
// then a chunk whose type at offset 12 is "IHDR" with big-endian width@16 and
// height@20. This is the authoritative image size regardless of
// devicePixelRatio / clip / emulation, and it is a bounded, fixed-offset read
// of the (untrusted) payload. Returns false unless it is a valid PNG header
// with positive dimensions.
bool pngDimensions(const QByteArray& png, int& width, int& height) {
    // Read through QByteArray's own bounded operations rather than raw pointers:
    // GCC 16 with Qt 6.12's headers takes constData() for the one-byte empty
    // buffer on a path the size check has already ruled out, and refuses the
    // build (-Werror=array-bounds).
    static constexpr const char* kSignature = "\x89PNG\r\n\x1a\n";
    if (png.size() < kPngMinHeaderBytes ||
        png.first(kPngSignatureLength) != QByteArrayView(kSignature, kPngSignatureLength) ||
        png.sliced(kPngIhdrTypeOffset, kPngChunkTypeLength) != QByteArrayView("IHDR")) {
        return false;
    }
    const auto byte = [&png](int at) {
        return static_cast<quint32>(static_cast<unsigned char>(png.at(at)));
    };
    const auto be32 = [&byte](int offset) {
        return (byte(offset) << 24U) | (byte(offset + 1) << 16U) | (byte(offset + 2) << 8U) |
               byte(offset + 3);
    };
    width = static_cast<int>(be32(kPngWidthOffset));
    height = static_cast<int>(be32(kPngHeightOffset));
    return width > 0 && height > 0;
}

// The summary line for a screenshot, using the PNG's own IHDR dimensions when
// they can be read from the base64 (a 64-char prefix decodes to ~48 bytes, past
// IHDR at offset 24).
QString screenshotSummary(const QString& base64) {
    int width = 0;
    int height = 0;
    const QByteArray head = QByteArray::fromBase64(base64.left(64).toLatin1());
    if (pngDimensions(head, width, height)) {
        return QStringLiteral("Captured a %1x%2 PNG screenshot of the active tab.")
            .arg(width)
            .arg(height);
    }
    return QStringLiteral("Captured a PNG screenshot of the active tab.");
}

// A full-page capture of a document past Chrome's raster limit holds only its
// top (and left) slice, and the image alone looks whole. The extension reports
// the document's size and the slice's; this says so, in CSS px, so a model does
// not reason about "the whole page" from part of it. Empty when not clipped.
QString clippedNote(const QJsonObject& payload) {
    if (!payload.value(QStringLiteral("clipped")).toBool()) {
        return {};
    }
    return QStringLiteral(
               " The page is %1x%2 CSS px, past the browser's "
               "capture limit: this image holds only its top-left "
               "%3x%4.")
        .arg(payload.value(QStringLiteral("content_width")).toInt())
        .arg(payload.value(QStringLiteral("content_height")).toInt())
        .arg(payload.value(QStringLiteral("captured_width")).toInt())
        .arg(payload.value(QStringLiteral("captured_height")).toInt());
}

// The tab_id line is what tells a model sharing this server with other agents
// which tab these refs act on, so it can pass the same tab_id to the calls
// that follow. One multi-argument arg() so the page-controlled url and title
// are substituted in a single pass: chained arg() calls would rescan them, and
// a title containing "%4" would have the outline spliced into it.
QString formatSnapshot(const SnapshotView& view, qint64 tab_id) {
    const QString body = view.outline.isEmpty() ? QStringLiteral("(no interactable elements found)")
                                                : view.outline;
    return QStringLiteral("url: %1\ntitle: %2\ntab_id: %3\nelements: %4\n%5")
        .arg(view.url,
             view.title,
             QString::number(tab_id),
             QString::number(view.element_count),
             body);
}

// A find's reply: the tab line, then the matches. One multi-argument arg() so
// the page-controlled url and title are substituted in a single pass.
QString formatFind(const SnapshotView& view, qint64 tab_id, const QString& found) {
    return QStringLiteral("url: %1\ntitle: %2\ntab_id: %3\n%4")
        .arg(view.url, view.title, QString::number(tab_id), found);
}

// A snapshot shown under options: the same head, and how many of the page's
// lines these options show.
QString formatOutline(const SnapshotView& view, qint64 tab_id, const Outline& outline) {
    const QString body = outline.shown == 0
                             ? QStringLiteral("(nothing on the page matches these options)\n") +
                                   outline.text
                             : outline.text;
    return QStringLiteral(
               "url: %1\ntitle: %2\ntab_id: %3\nelements: %4\nshown: %5 of %6 "
               "lines\n%7")
        .arg(view.url,
             view.title,
             QString::number(tab_id),
             QString::number(view.element_count),
             QString::number(outline.shown),
             QString::number(outline.total),
             body);
}

// Commands that land a tab on a new document, after which any ref from that
// tab's prior snapshot is meaningless. Programmatic navigation keeps CDP
// attached (no onDetached fires), so the bridge must invalidate refs itself.
// selectTab/newTab are no longer here: they change which tab is CURRENT, and a
// ref is bound to its own tab, not to whichever one is current, so they leave
// every ref valid.
bool isNavigationCmd(const QString& cmd) {
    return cmd == QLatin1String("navigate") || cmd == QLatin1String("back") ||
           cmd == QLatin1String("forward") || cmd == QLatin1String("reload");
}

// The tab a reply says it acted on, or 0 when it names none. A malformed id
// is read as naming none, so it fails closed wherever "no tab" does.
qint64 replyTabId(const QJsonObject& frame) {
    qint64 tab = 0;
    return tabIdFromJson(frame.value(QStringLiteral("tabId")), &tab) ? tab : 0;
}

// The tab a ref index entry is bound to, or 0 when it is unbound.
qint64 entryTabId(const QJsonValue& entry) {
    qint64 tab = 0;
    return tabIdFromJson(entry.toObject().value(QStringLiteral("tabId")), &tab) ? tab : 0;
}

// The tab a ref is bound to, or 0 when it is unknown or unbound.
qint64 refTabId(const QJsonObject& ref_index, const QString& ref) {
    return entryTabId(ref_index.value(ref));
}

// Why a snapshot reply that does not name its tab installs nothing. Refs it
// could not bind would act on whichever tab is current when they are used --
// the very cross-agent retargeting tab binding exists to stop -- and the only
// extension that omits the field is one older than this server.
QString snapshotWithoutTabError() {
    return QStringLiteral(
        "The browser extension did not say which tab this snapshot came from, "
        "so its refs cannot be bound to a tab and none were kept. The extension "
        "Chrome is running is older than this server: reload the S.A.K. browser-control "
        "extension at chrome://extensions (or restart Chrome) so Chrome "
        "loads the copy installed with this server.");
}

// A result-typed frame is NOT implicitly a success: the extension may report an
// operation-level failure as {ok:false} inside the payload. When it does, fill
// `incoming` as an error (preferring the payload's own error/message text over
// a generic fallback) and report handled; otherwise leave `incoming` untouched
// so the caller proceeds to the success paths.
bool fillPayloadFailure(const QJsonObject& payload, BrowserBridgeSession::Incoming& incoming) {
    if (!payload.value(QStringLiteral("ok")).isBool() ||
        payload.value(QStringLiteral("ok")).toBool()) {
        return false;
    }
    incoming.is_error = true;
    QString message = payload.value(QStringLiteral("error")).toString();
    if (message.isEmpty()) {
        message = payload.value(QStringLiteral("message")).toString();
    }
    incoming.error = message.isEmpty() ? QStringLiteral("Browser command reported failure.")
                                       : message;
    return true;
}

// The tools whose reply is shaped by what was asked: a find, snapshot or
// read by their options, a screenshot by its purpose.
bool replyIsShaped(const QString& tool, const QJsonObject& arguments) {
    return tool == QLatin1String("browser_find") || tool == QLatin1String("browser_snapshot") ||
           tool == QLatin1String("browser_read") || tool == QLatin1String("browser_screenshot") ||
           arguments.value(QStringLiteral("snapshot")).toBool();
}

// What the next if_changed compares against: the outline as shown, under
// the options it was shown with -- the same page shown another way is not
// "unchanged". The url and title are left out: a clock in the title must
// not make a page look changed.
QString shownOutline(const OutlineOptions& options,
                     const Outline& outline,
                     const SnapshotView& view) {
    return options.any() ? QStringLiteral("ref=%1 depth=%2 filter=%3 max_chars=%4\n")
                                   .arg(options.ref)
                                   .arg(options.depth)
                                   .arg(options.filter)
                                   .arg(options.max_chars) +
                               outline.text
                         : view.outline;
}

// The reply that says a tab is unchanged since an earlier snapshot of it.
QString unchangedSnapshotText(const SnapshotView& view, qint64 tab, int repeats) {
    return QStringLiteral(
               "url: %1\ntitle: %2\ntab_id: %3\nunchanged since "
               "snapshot %4 (%5 elements); its refs still work\n")
        .arg(view.url,
             view.title,
             QString::number(tab),
             QString::number(repeats),
             QString::number(view.element_count));
}

// A present marker must be a non-negative integer within the exact-integer
// double range. A malformed value (string, negative, NaN, or beyond 2^53)
// cannot be trusted as a baseline, and casting it straight to quint64 is UB
// -- the caller fails closed by marking refs stale when this returns false.
bool trustworthyDomEpoch(const QJsonValue& epoch_value, quint64* epoch) {
    const double epoch_raw = epoch_value.toDouble(-1.0);
    // Upper bound for a trustworthy epoch: at or below the exact-integer range of
    // a double (2^53); a larger value cannot be represented losslessly and is
    // treated as malformed.
    constexpr double kMaxTrustworthyDomEpoch = 9.0e15;
    if (!epoch_value.isDouble() || epoch_raw < 0.0 || epoch_raw > kMaxTrustworthyDomEpoch) {
        return false;
    }
    *epoch = static_cast<quint64>(epoch_raw);
    return true;
}

}  // namespace

void BrowserBridgeSession::clearRefs() {
    ref_index_ = QJsonObject{};
    m_tabs.clear();  // no tab has refs, so none has a staleness or a baseline
}

void BrowserBridgeSession::onHostConnected() {
    connected_ = true;
    clearRefs();
    outstanding_id_.clear();
    outstanding_cmd_.clear();
    m_outstanding_tab_id = 0;
    ++session_epoch_;  // new browser session: any in-flight reply is for a dead
                       // one
}

void BrowserBridgeSession::onHostDisconnected() {
    connected_ = false;
    clearRefs();
    outstanding_id_.clear();
    outstanding_cmd_.clear();
    m_outstanding_tab_id = 0;
    ++session_epoch_;
}

void BrowserBridgeSession::onConnectionsChanged(bool any_connected) {
    connected_ = any_connected;
    outstanding_id_.clear();
    outstanding_cmd_.clear();
    m_outstanding_tab_id = 0;
    ++session_epoch_;
}

void BrowserBridgeSession::forgetTabs(const QSet<qint64>& tabs) {
    for (const qint64 tab : tabs) {
        dropTab(tab);
    }
}

QSet<qint64> BrowserBridgeSession::trackedTabs() const {
    QSet<qint64> tracked;
    for (auto it = m_tabs.constBegin(); it != m_tabs.constEnd(); ++it) {
        tracked.insert(it.key());
    }
    for (auto it = ref_index_.constBegin(); it != ref_index_.constEnd(); ++it) {
        tracked.insert(entryTabId(it.value()));
    }
    return tracked;
}

void BrowserBridgeSession::onDetached() {
    markAllStale();
    // A snapshot already in flight was captured against the now-detached DOM;
    // move the epoch so its reply cannot install ref_index or clear the stale
    // flag.
    ++session_epoch_;
}

void BrowserBridgeSession::retireOutstanding() {
    const qint64 tab = m_outstanding_tab_id;
    outstanding_id_.clear();
    outstanding_cmd_.clear();
    m_outstanding_tab_id = 0;
    if (tab != 0) {
        markTabStale(tab);
    } else {
        markAllStale();
    }
}

BrowserBridgeSession::TabRefState& BrowserBridgeSession::trackTab(qint64 tab_id) {
    auto it = m_tabs.find(tab_id);
    if (it == m_tabs.end()) {
        it = m_tabs.insert(tab_id, TabRefState{});
    }
    return it.value();
}

void BrowserBridgeSession::markTabStale(qint64 tab_id) {
    // A tab with no refs has nothing to invalidate, and its next snapshot starts
    // clean either way, so only a tab already tracked is marked.
    const auto it = m_tabs.find(tab_id);
    if (it != m_tabs.end()) {
        it->stale = true;
    }
}

void BrowserBridgeSession::markAllStale() {
    for (TabRefState& state : m_tabs) {
        state.stale = true;
    }
}

void BrowserBridgeSession::eraseTabRefs(qint64 tab_id) {
    for (auto it = ref_index_.begin(); it != ref_index_.end();) {
        if (entryTabId(it.value()) == tab_id) {
            it = ref_index_.erase(it);
        } else {
            ++it;
        }
    }
}

void BrowserBridgeSession::dropTab(qint64 tab_id) {
    eraseTabRefs(tab_id);
    m_tabs.remove(tab_id);
}

bool BrowserBridgeSession::refIndexStale() const {
    return std::ranges::any_of(m_tabs, [](const TabRefState& state) { return state.stale; });
}

bool BrowserBridgeSession::tabStale(qint64 tab_id) const {
    return m_tabs.value(tab_id).stale;
}

QString BrowserBridgeSession::sanitizeClientName(const QString& raw) {
    QString kept;
    kept.reserve(raw.size());
    for (const QChar ch : raw) {
        // isPrint already refuses every Other_* category: control characters,
        // format characters (bidi overrides that would reorder a tab-group
        // title), and lone surrogate halves. Line and paragraph separators are
        // "printable" by that rule and still break a one-line title, so they go
        // too.
        const QChar::Category category = ch.category();
        if (ch.isPrint() && category != QChar::Separator_Line &&
            category != QChar::Separator_Paragraph) {
            kept.append(ch);
        }
    }
    return kept.simplified().left(kMaxClientNameChars).trimmed();
}

void BrowserBridgeSession::setClientName(const QString& raw) {
    m_client_name = sanitizeClientName(raw);
}

QString BrowserBridgeSession::staleRefError(const QJsonObject& arguments) const {
    // Every ref an action carries is gated: browser_drag targets a second
    // element via to_ref and browser_fill_form one per field, so a stale tab
    // must refuse an action carrying ANY of them, not just the primary one. Only
    // the ref's OWN tab matters -- another agent's tab navigating says nothing
    // about this one's nodes.
    QStringList refs;
    for (const char* key : {"ref", "to_ref"}) {
        const QJsonValue value = arguments.value(QLatin1String(key));
        if (value.isString()) {
            refs.append(value.toString());
        }
    }
    const QJsonValue fields = arguments.value(QStringLiteral("fields"));
    for (const QJsonValue field : fields.toArray()) {
        const QJsonValue value = field.toObject().value(QStringLiteral("ref"));
        if (value.isString()) {
            refs.append(value.toString());
        }
    }
    for (const QString& ref : refs) {
        const qint64 tab = refTabId(ref_index_, ref);
        if (tab != 0 && tabStale(tab)) {
            return QStringLiteral(
                       "The page changed in tab %1 since its last snapshot; call "
                       "browser_snapshot again (with tab_id %1) before acting on an "
                       "element.")
                .arg(tab);
        }
    }
    return {};
}

BrowserBridgeSession::Outgoing BrowserBridgeSession::refuse(const QString& reason) {
    return {.frame = QJsonObject{}, .ok = false, .error = reason};
}

QString BrowserBridgeSession::argumentsError(const QString& tool,
                                             const QJsonObject& arguments) const {
    QString stale = staleRefError(arguments);
    if (!stale.isEmpty()) {
        return stale;
    }
    const ExtensionCommand command = buildExtensionCommand(tool, arguments, ref_index_);
    return command.ok ? QString() : command.error;
}

QJsonObject BrowserBridgeSession::previewCommand(const QString& tool,
                                                 const QJsonObject& arguments) const {
    if (!staleRefError(arguments).isEmpty()) {
        return {};
    }
    const ExtensionCommand command = buildExtensionCommand(tool, arguments, ref_index_);
    return command.ok ? command.command : QJsonObject{};
}

BrowserBridgeSession::Outgoing BrowserBridgeSession::beginCommand(const QString& tool,
                                                                  const QJsonObject& arguments) {
    if (!connected_) {
        return refuse(
            QStringLiteral("Browser not connected: the S.A.K. browser-control "
                           "extension is not attached."));
    }
    if (!outstanding_id_.isEmpty()) {
        return refuse(QStringLiteral("A browser action is already in progress."));
    }
    const QString stale = staleRefError(arguments);
    if (!stale.isEmpty()) {
        return refuse(stale);
    }
    const ExtensionCommand command = buildExtensionCommand(tool, arguments, ref_index_);
    if (!command.ok) {
        return refuse(command.error);
    }
    const QString id = QStringLiteral("b-%1").arg(++counter_);
    Outgoing out;
    out.ok = true;
    out.frame = command.command;
    out.frame.insert(QStringLiteral("type"), QStringLiteral("command"));
    out.frame.insert(QStringLiteral("id"), id);
    if (!m_client_name.isEmpty()) {
        out.frame.insert(QStringLiteral("client"), m_client_name);
    }
    outstanding_id_ = id;
    // Record the cmd WE sent, the tab WE named, and the epoch it was issued
    // under; state mutations on the reply are keyed to these, never to the
    // untrusted reply frame's own claim about what it was.
    outstanding_cmd_ = command.command.value(QStringLiteral("cmd")).toString();
    const bool shaped = replyIsShaped(tool, arguments);
    m_outstanding_tool = shaped ? tool : QString();
    m_outstanding_args = shaped ? arguments : QJsonObject{};
    m_outstanding_tab_id = 0;
    (void)tabIdFromJson(command.command.value(QStringLiteral("tab_id")), &m_outstanding_tab_id);
    outstanding_epoch_ = session_epoch_;
    return out;
}

BrowserBridgeSession::Outgoing BrowserBridgeSession::beginInternalCommand(
    const QString& cmd, const QJsonObject& payload) {
    if (!connected_) {
        return refuse(
            QStringLiteral("Browser not connected: the S.A.K. browser-control "
                           "extension is not attached."));
    }
    if (!outstanding_id_.isEmpty()) {
        return refuse(QStringLiteral("A browser action is already in progress."));
    }
    const QString id = QStringLiteral("b-%1").arg(++counter_);
    Outgoing out;
    out.ok = true;
    out.frame = payload;
    out.frame.insert(QStringLiteral("cmd"), cmd);
    out.frame.insert(QStringLiteral("type"), QStringLiteral("command"));
    out.frame.insert(QStringLiteral("id"), id);
    if (!m_client_name.isEmpty()) {
        out.frame.insert(QStringLiteral("client"), m_client_name);
    }
    outstanding_id_ = id;
    outstanding_cmd_ = cmd;
    m_outstanding_tool.clear();
    m_outstanding_args = QJsonObject{};
    m_outstanding_tab_id = 0;  // an upload chunk fills a buffer, not a tab
    outstanding_epoch_ = session_epoch_;
    return out;
}

qint64 BrowserBridgeSession::fillResult(const SentCommand& sent,
                                        const QJsonObject& frame,
                                        Incoming& incoming) {
    const QJsonObject payload = frame.value(QStringLiteral("payload")).toObject();
    // A result-typed frame is NOT implicitly a success: the extension may report
    // an operation-level failure as {ok:false} inside the payload. Treat that as
    // an error rather than passing the failed payload through as a successful
    // text/ref/screenshot/PDF result.
    if (fillPayloadFailure(payload, incoming)) {
        return 0;
    }
    if (sent.cmd == QLatin1String("snapshot")) {
        return fillSnapshotResult(sent.epoch, sent.tool, sent.args, frame, incoming);
    }
    if (sent.cmd == QLatin1String("read")) {
        fillReadResult(frame, sent.args, incoming);
        return 0;
    }
    if (sent.cmd == QLatin1String("screenshot")) {
        fillScreenshotResult(payload, sent.args, incoming);
        return 0;
    }
    if (sent.cmd == QLatin1String("print")) {
        fillPrintResult(payload, incoming);
        return 0;
    }
    applyCommandEffect(sent.cmd, sent.tab, frame);
    // Decided by what this server asked for, as a screenshot's purpose is: a
    // reply carrying a snapshot nobody asked for is shown as the JSON it is.
    if (sent.args.value(QStringLiteral("snapshot")).toBool() &&
        payload.value(QStringLiteral("snapshot")).isObject()) {
        return fillActionSnapshotResult(sent.epoch, frame, incoming);
    }
    fillGenericResult(frame, incoming);
    return 0;
}

qint64 BrowserBridgeSession::fillActionSnapshotResult(quint64 sent_epoch,
                                                      const QJsonObject& frame,
                                                      Incoming& incoming) {
    QJsonObject payload = frame.value(QStringLiteral("payload")).toObject();
    const QJsonObject capture = payload.take(QStringLiteral("snapshot")).toObject();
    QJsonObject action = frame;
    action.insert(QStringLiteral("payload"), payload);
    fillGenericResult(action, incoming);
    if (incoming.is_error) {
        return 0;
    }
    // The capture names the document generation it was taken in, and that must
    // be the generation the reply reports: a page replaced between the two would
    // bind these refs to nodes the tab no longer has. A browser session changed
    // underneath the whole exchange is refused the same way.
    const qint64 tab = replyTabId(frame);
    const QJsonValue captured_epoch = capture.value(QStringLiteral("domEpoch"));
    if (sent_epoch != session_epoch_ || tab == 0 || !captured_epoch.isDouble() ||
        captured_epoch != frame.value(QStringLiteral("domEpoch"))) {
        incoming.text += QStringLiteral(
            "\nThe page changed after its snapshot was taken, so none is shown; "
            "call browser_snapshot for its refs.");
        return 0;
    }
    QSet<QString> known;
    bool had_baseline = false;
    const SnapshotView view = installSnapshot(capture, tab, &known, &had_baseline);
    (void)recordSnapshot(tab, view.outline, view.element_count);
    incoming.text += QLatin1Char('\n') + formatSnapshot(view, tab);
    return tab;
}

SnapshotView BrowserBridgeSession::installSnapshot(const QJsonObject& capture,
                                                   qint64 tab,
                                                   QSet<QString>* known,
                                                   bool* had_baseline) {
    // Carry THIS tab's previous refs so a node keeps the ref it was already
    // issued: a model holding e29 from an earlier snapshot must not have it
    // silently become a different element because something above it gained a
    // ref. Only this tab's -- a backendNodeId is unique within one renderer, so
    // another tab's node 42 is a different element. Never carried once the tab
    // is stale -- set when its document may have changed (a navigation), where a
    // backendNodeId from the old document does not name the same node in the
    // new one.
    const bool stale = tabStale(tab);
    QJsonObject carried;
    if (!stale) {
        for (auto it = ref_index_.constBegin(); it != ref_index_.constEnd(); ++it) {
            if (entryTabId(it.value()) == tab) {
                carried.insert(it.key(), it.value());
                known->insert(it.key());
            }
        }
    }
    const auto state = m_tabs.constFind(tab);
    *had_baseline = !stale && state != m_tabs.constEnd() && state->snapshot_seq > 0;
    // New nodes are numbered above every ref this session has EVER issued, on
    // any tab: a ref that left the index must answer "Unknown element ref", not
    // come back naming a different node.
    const SnapshotView view = renderSnapshot(capture, carried, m_ref_high_water + 1);
    // This tab's previous refs are replaced wholesale: a node that is gone takes
    // its ref with it. Other tabs' refs are untouched.
    eraseTabRefs(tab);
    for (auto it = view.ref_index.constBegin(); it != view.ref_index.constEnd(); ++it) {
        QJsonObject entry = it.value().toObject();
        entry.insert(QStringLiteral("tabId"), tab);
        ref_index_.insert(it.key(), entry);
    }
    m_ref_high_water = std::max(m_ref_high_water, view.highest_ref);
    trackTab(tab).stale = false;
    return view;
}

int BrowserBridgeSession::recordSnapshot(qint64 tab, const QString& shown, int element_count) {
    TabRefState& state = trackTab(tab);
    const QByteArray digest = QCryptographicHash::hash(shown.toUtf8(), QCryptographicHash::Sha256);
    const int repeats =
        state.snapshot_seq > 0 && digest == state.outline_digest ? state.snapshot_seq : 0;
    state.snapshot_seq += 1;
    state.outline_digest = digest;
    state.element_count = element_count;
    return repeats;
}

qint64 BrowserBridgeSession::snapshotReplyTab(quint64 sent_epoch,
                                              const QJsonObject& frame,
                                              Incoming& incoming) {
    // Only a reply to a snapshot WE issued may install refs -- and only if the
    // browser session has not changed underneath it (no detach/reconnect since
    // we asked), so a snapshot of a now-dead DOM is never trusted for
    // act-by-ref.
    if (sent_epoch != session_epoch_) {
        incoming.text = QStringLiteral(
            "The page changed while the snapshot was "
            "being taken; call browser_snapshot "
            "again.");
        return 0;
    }
    const qint64 tab = replyTabId(frame);
    if (tab == 0) {
        incoming.is_error = true;
        incoming.error = snapshotWithoutTabError();
        // The reply still reported a DOM generation it would not attribute to a
        // tab: whatever changed cannot be placed, so every tab is suspect.
        if (frame.contains(QStringLiteral("domEpoch"))) {
            markAllStale();
        }
        return 0;
    }
    return tab;
}

qint64 BrowserBridgeSession::fillSnapshotResult(quint64 sent_epoch,
                                                const QString& sent_tool,
                                                const QJsonObject& sent_args,
                                                const QJsonObject& frame,
                                                Incoming& incoming) {
    const qint64 tab = snapshotReplyTab(sent_epoch, frame, incoming);
    if (tab == 0) {
        return 0;
    }
    InstalledSnapshot installed{.tab = tab, .known = {}, .had_baseline = false};
    SnapshotView view = installSnapshot(frame.value(QStringLiteral("payload")).toObject(),
                                        tab,
                                        &installed.known,
                                        &installed.had_baseline);
    // The capture is installed whatever the tool shows of it: a find and a
    // snapshot leave the tab's refs the same, so either serves every later call.
    if (sent_tool == QLatin1String("browser_find")) {
        FindQuery query;
        (void)findQueryFrom(sent_args, &query);  // checked when it was sent
        incoming.text = formatFind(view, tab, renderFind(view, query));
        return tab;
    }
    return fillOutlineResult(installed, view, sent_args, incoming);
}

qint64 BrowserBridgeSession::fillOutlineResult(const InstalledSnapshot& installed,
                                               SnapshotView& view,
                                               const QJsonObject& sent_args,
                                               Incoming& incoming) {
    const qint64 tab = installed.tab;
    OutlineOptions options;
    (void)outlineOptionsFrom(sent_args, &options);  // checked when it was sent
    Outline outline;
    if (options.any()) {
        outline = renderOutline(view, options);
        if (!outline.error.isEmpty()) {
            incoming.is_error = true;
            incoming.error = outline.error;
            return tab;
        }
    }
    const QString shown = shownOutline(options, outline, view);
    const int repeats = recordSnapshot(tab, shown, view.element_count);
    const bool if_changed = sent_args.value(QStringLiteral("if_changed")).toBool();
    if (if_changed && installed.had_baseline && repeats > 0) {
        incoming.text = unchangedSnapshotText(view, tab, repeats);
        return tab;
    }
    if (if_changed && installed.had_baseline) {
        markNewRefs(&view, installed.known);
        if (options.any()) {
            outline = renderOutline(view, options);
        }
    }
    incoming.text = options.any() ? formatOutline(view, tab, outline) : formatSnapshot(view, tab);
    return tab;
}

void BrowserBridgeSession::fillReadResult(const QJsonObject& frame,
                                          const QJsonObject& sent_args,
                                          Incoming& incoming) {
    ReadRequest request;
    (void)readRequestFrom(sent_args, &request);  // checked when it was sent
    QJsonObject payload = frame.value(QStringLiteral("payload")).toObject();
    const QString error = pageRead(payload, request);
    if (!error.isEmpty()) {
        incoming.is_error = true;
        incoming.error = error;
        return;
    }
    QJsonObject paged = frame;
    paged.insert(QStringLiteral("payload"), payload);
    fillGenericResult(paged, incoming);
}

void BrowserBridgeSession::applyCommandEffect(const QString& sent_cmd,
                                              qint64 sent_tab,
                                              const QJsonObject& frame) {
    // After a navigation lands, refs from that tab's prior snapshot no longer map
    // to live nodes; refuse act-by-ref there until its next snapshot. Both the
    // tab we named and the tab the reply names are marked, so a reply that
    // disagrees with the command cannot leave either one live; a reply that
    // names no tab cannot be placed at all, so every tab is marked.
    if (isNavigationCmd(sent_cmd)) {
        const qint64 acted = replyTabId(frame);
        if (sent_tab != 0) {
            markTabStale(sent_tab);
        }
        if (acted != 0) {
            markTabStale(acted);
        } else {
            markAllStale();
        }
        return;
    }
    // A closed tab's refs can never act again. The tab we named is the one the
    // extension closed; without one it closed the tab its reply names.
    if (sent_cmd == QLatin1String("closeTab")) {
        const qint64 closed = sent_tab != 0 ? sent_tab : replyTabId(frame);
        if (closed != 0) {
            dropTab(closed);
        }
        return;
    }
    // A released tab is no longer this session's to act on, whether it was
    // closed or handed back to the user. Releasing without a tab_id lets go of
    // every tab, so every ref goes.
    if (sent_cmd == QLatin1String("release")) {
        if (sent_tab != 0) {
            dropTab(sent_tab);
        } else {
            clearRefs();
        }
    }
}

void BrowserBridgeSession::fillGenericResult(const QJsonObject& frame, Incoming& incoming) {
    QJsonObject payload = frame.value(QStringLiteral("payload")).toObject();
    // Say which tab the command acted on when the payload does not already: it
    // is how browser_new_tab hands the model the tab_id to pass to every later
    // call, and how any reply confirms which tab it touched.
    const qint64 tab = replyTabId(frame);
    if (tab != 0 && !payload.contains(QStringLiteral("tab_id")) &&
        !payload.contains(QStringLiteral("tabId"))) {
        payload.insert(QStringLiteral("tab_id"), tab);
    }
    // A generic reply is echoed verbatim into the model context. Cap its size the
    // way screenshot/PDF replies are capped so a hostile/pathological page reply
    // (up to the 64 MiB decoder limit) cannot flood the transport; refuse an
    // oversized reply with an honest error.
    const QString reply_text = compactJson(payload);
    if (reply_text.size() > kMaxReplyTextChars) {
        incoming.is_error = true;
        incoming.error =
            QStringLiteral("The browser reply is too large to return; narrow the request.");
        return;
    }
    incoming.text = reply_text;
}

void BrowserBridgeSession::reconcileMissingDomEpoch(const QString& sent_cmd,
                                                    qint64 tab,
                                                    const QJsonObject& frame) {
    if (tab != 0) {
        // tabId and domEpoch travel together. Once a tab has a baseline, a reply
        // that names the tab but DROPS its marker is a downgrade that would
        // silently disable external-change detection there (a relayed,
        // web-page-influenced frame could strip it to hide a navigation) --
        // fail closed for that tab.
        const auto it = m_tabs.constFind(tab);
        if (it != m_tabs.constEnd() && it->have_dom_epoch) {
            markTabStale(tab);
        }
    } else if (frame.contains(QStringLiteral("tabId")) || commandIsTabScoped(sent_cmd)) {
        // A tabId we cannot read, or a command that acted on a tab replying as
        // if it touched none: what changed cannot be placed on one tab, so
        // every tab is suspect. Neither field on a command that never touches a
        // tab (listing tabs or windows) is the protocol working as intended.
        markAllStale();
    }
}

void BrowserBridgeSession::reconcileDomEpoch(const QString& sent_cmd,
                                             qint64 installed_tab,
                                             const QJsonObject& frame) {
    const qint64 tab = replyTabId(frame);
    if (!frame.contains(QStringLiteral("domEpoch"))) {
        reconcileMissingDomEpoch(sent_cmd, tab, frame);
        return;
    }
    // A malformed marker fails closed by marking refs stale.
    quint64 epoch = 0;
    if (!trustworthyDomEpoch(frame.value(QStringLiteral("domEpoch")), &epoch)) {
        if (tab != 0) {
            markTabStale(tab);
        } else {
            markAllStale();
        }
        return;
    }
    // A DOM generation with no tab to attribute it to: the change it reports
    // could be on any tab, so fail closed on all of them.
    if (tab == 0) {
        markAllStale();
        return;
    }
    // A snapshot just installed for this tab re-baselines it: its refs match
    // THIS DOM generation.
    if (installed_tab == tab) {
        TabRefState& state = trackTab(tab);
        state.dom_epoch = epoch;
        state.have_dom_epoch = true;
        return;
    }
    // Any other reply whose epoch differs from the tab's baseline means that
    // tab's DOM changed underneath its refs -- an EXTERNAL navigation or CDP
    // detach we did not command. Mark that tab, and only that tab, stale until
    // its next snapshot: another agent's tab navigating says nothing about this
    // one.
    const auto it = m_tabs.find(tab);
    if (it != m_tabs.end() && it->have_dom_epoch && epoch != it->dom_epoch) {
        it->stale = true;
    }
}

void BrowserBridgeSession::dropGoneTabs(const QJsonObject& frame) {
    if (!frame.contains(QStringLiteral("goneTabIds"))) {
        return;
    }
    const QJsonValue gone = frame.value(QStringLiteral("goneTabIds"));
    if (!gone.isArray()) {
        // The reply says some tabs are gone but not in a shape we can read; which
        // ones is unknown, so every tab is suspect.
        markAllStale();
        return;
    }
    bool unreadable = false;
    const QJsonArray ids = gone.toArray();
    for (const auto& entry : ids) {
        qint64 tab = 0;
        if (tabIdFromJson(entry, &tab)) {
            dropTab(tab);
        } else {
            unreadable = true;
        }
    }
    // One entry we cannot read still names SOME tab this session lost.
    if (unreadable) {
        markAllStale();
    }
}

void BrowserBridgeSession::fillScreenshotResult(const QJsonObject& payload,
                                                const QJsonObject& sent_args,
                                                Incoming& incoming) const {
    const QString data = payload.value(QStringLiteral("data")).toString();
    if (data.isEmpty()) {
        incoming.is_error = true;
        incoming.error = QStringLiteral("The browser returned an empty screenshot.");
        return;
    }
    if (data.size() > kMaxScreenshotBase64) {
        incoming.is_error = true;
        incoming.error = QStringLiteral(
            "The screenshot is too large to return; "
            "capture the viewport instead of the "
            "full page.");
        return;
    }
    // Strictly decode the payload before handing it to the client: a frame whose
    // "data" is not valid base64 is refused with an honest error rather than
    // forwarded as an opaque, unusable image block. AbortOnBase64DecodingErrors
    // rejects any stray non-base64 byte.
    const auto decoded = QByteArray::fromBase64Encoding(
        data.toLatin1(), QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) {
        incoming.is_error = true;
        incoming.error = QStringLiteral("The browser returned a malformed screenshot payload.");
        return;
    }
    // Decided by what this server asked for, not by what came back.
    if (sent_args.value(QStringLiteral("purpose")).toString() == QLatin1String("presentation")) {
        saveScreenshot(*decoded, payload, incoming);
        return;
    }
    incoming.image_base64 = data;
    incoming.image_mime = sanitizedImageMime(payload.value(QStringLiteral("mimeType")).toString());
    incoming.text = screenshotSummary(data);
    // A zoom is a different image from the view whose pixels browser_click_at
    // reads: say which part of that view it shows, and at what magnification.
    const QJsonObject zoom = payload.value(QStringLiteral("zoom")).toObject();
    if (!zoom.isEmpty()) {
        incoming.text +=
            QStringLiteral(
                " It zooms into %1,%2 %3x%4 of the viewport screenshot "
                "at %5 image pixels per screenshot pixel; "
                "browser_click_at still takes that screenshot's "
                "coordinates.")
                .arg(zoom.value(QStringLiteral("x")).toInt())
                .arg(zoom.value(QStringLiteral("y")).toInt())
                .arg(zoom.value(QStringLiteral("width")).toInt())
                .arg(zoom.value(QStringLiteral("height")).toInt())
                .arg(zoom.value(QStringLiteral("pixels_per_screenshot_pixel")).toDouble());
    }
    incoming.text += clippedNote(payload);
}

// Write a presentation screenshot beside the PDFs browser_print saves, under a
// name of our choosing: the extension returns bytes, and only this side writes
// them, so a page steers neither the path nor the name. Only a real PNG is
// written, and the reply is its path and size -- the image never enters the
// model's context.
QString BrowserBridgeSession::outputDirectory() const {
    return m_output_dir.isEmpty() ? defaultOutputDirectory() : m_output_dir;
}

void BrowserBridgeSession::saveScreenshot(const QByteArray& png,
                                          const QJsonObject& payload,
                                          Incoming& incoming) const {
    int width = 0;
    int height = 0;
    if (!pngDimensions(png, width, height)) {
        incoming.is_error = true;
        incoming.error = QStringLiteral("The browser returned a screenshot that is not a PNG.");
        return;
    }
    QString error;
    const QString path = writeOutputFile(
        outputDirectory(), QStringLiteral("screenshot-%1.png").arg(outputStamp()), png, &error);
    if (path.isEmpty()) {
        incoming.is_error = true;
        incoming.error = std::move(error);
        return;
    }
    QJsonObject reply{
        {QStringLiteral("ok"), true},
        {QStringLiteral("saved"), QDir::toNativeSeparators(path)},
        {QStringLiteral("bytes"), static_cast<int>(png.size())},
        {QStringLiteral("width"), width},
        {QStringLiteral("height"), height},
    };
    const QString clipped = clippedNote(payload);
    if (!clipped.isEmpty()) {
        reply.insert(QStringLiteral("clipped"), clipped.trimmed());
    }
    incoming.text = compactJson(reply);
}

// Decode the printed PDF, verify it is a real PDF, and write it to the output
// folder. The extension never touches the filesystem: it returns base64, and
// the bytes land on disk only here, at a path WE choose. A payload that is
// empty, oversized, or not a "%PDF-" document is refused with an honest error
// rather than written out.
void BrowserBridgeSession::fillPrintResult(const QJsonObject& payload, Incoming& incoming) const {
    const QString data = payload.value(QStringLiteral("data")).toString();
    if (data.isEmpty()) {
        incoming.is_error = true;
        incoming.error = QStringLiteral("The browser returned an empty PDF.");
        return;
    }
    if (data.size() > kMaxPdfBase64) {
        incoming.is_error = true;
        incoming.error =
            QStringLiteral("The PDF is too large to save; narrow it with page_ranges.");
        return;
    }
    const QByteArray pdf = QByteArray::fromBase64(data.toLatin1());
    if (!pdf.startsWith("%PDF-")) {
        incoming.is_error = true;
        incoming.error = QStringLiteral("The browser returned data that is not a valid PDF.");
        return;
    }
    QString error;
    const QString path = writeOutputFile(
        outputDirectory(), QStringLiteral("page-%1.pdf").arg(outputStamp()), pdf, &error);
    if (path.isEmpty()) {
        incoming.is_error = true;
        incoming.error = std::move(error);
        return;
    }
    incoming.text =
        compactJson(QJsonObject{{QStringLiteral("ok"), true},
                                {QStringLiteral("saved"), QDir::toNativeSeparators(path)},
                                {QStringLiteral("bytes"), static_cast<int>(pdf.size())}});
}

BrowserBridgeSession::Incoming BrowserBridgeSession::onReply(const QJsonObject& frame) {
    Incoming incoming;
    const QString id = frame.value(QStringLiteral("id")).toString();
    // A frame that does not carry the outstanding id is a late reply from a
    // retired op, an unsolicited event, or a stray -- drop it, never mis-pair it.
    if (outstanding_id_.isEmpty() || id != outstanding_id_) {
        return incoming;  // matched == false
    }
    const SentCommand sent{
        .cmd = outstanding_cmd_,
        .epoch = outstanding_epoch_,
        .tab = m_outstanding_tab_id,
        .tool = m_outstanding_tool,
        .args = m_outstanding_args,
    };
    outstanding_id_.clear();  // single-winner retire
    outstanding_cmd_.clear();
    m_outstanding_tab_id = 0;
    m_outstanding_tool.clear();
    m_outstanding_args = QJsonObject{};
    incoming.matched = true;

    const QString type = frame.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("result")) {
        const qint64 installed_tab = fillResult(sent, frame, incoming);
        // Only reconcile the DOM-generation baseline for a result we actually
        // accepted; an {ok:false}/failed result must not re-baseline the epoch off
        // a DOM we never snapshotted. A snapshot installed and then refused only
        // for how it was asked to be shown (a ref no longer on the page) did
        // capture that DOM, so its baseline is taken.
        if (!incoming.is_error || installed_tab != 0) {
            reconcileDomEpoch(sent.cmd, installed_tab, frame);
        }
    } else {
        incoming.is_error = true;
        if (type == QLatin1String("error")) {
            QString message = frame.value(QStringLiteral("message")).toString();
            if (message.isEmpty()) {
                message = frame.value(QStringLiteral("error")).toString();
            }
            incoming.error = message.isEmpty() ? QStringLiteral("Browser command failed.")
                                               : message;
        } else {
            incoming.error = QStringLiteral("Unexpected reply type '%1'.").arg(type);
        }
    }
    // Tabs the session lost are reported on whatever reply happens to follow
    // the loss, success or failure -- a command can fail precisely because its
    // tab was closed -- so the list is honoured on every matched reply, and
    // last, so a snapshot just installed for a tab reported gone is dropped too.
    dropGoneTabs(frame);
    return incoming;
}

}  // namespace sak::win32mcp::browser
