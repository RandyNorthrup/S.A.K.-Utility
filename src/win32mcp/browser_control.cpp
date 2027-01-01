// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_control.h"

#include "sak/format_utils.h"
#include "sak/win32mcp/browser_contract.h"
#include "sak/win32mcp/browser_extension_installer.h"
#include "sak/win32mcp/browser_uploads.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QSet>
#include <QStringList>
#include <QVersionNumber>

#include <cstddef>
#include <iterator>
#include <thread>

namespace sak::win32mcp {

namespace {

// What an extension reports when the bridge it was handed speaks another
// protocol version -- matched by text because it arrives as the extension's
// own error message, not as a field.
constexpr QLatin1StringView kProtocolMismatchMarker{"Bridge protocol mismatch"};

// The one thing that fixes a protocol mismatch. Chrome does not reload an
// unpacked extension when its files change, so after an update the copy
// Chrome is running is routinely older (or newer) than the server talking to
// it, and the mismatch text alone names the versions without saying what to
// do about them.
QString protocolMismatchGuidance() {
    return QStringLiteral(
        " Reload the S.A.K. browser-control extension at chrome://extensions (or "
        "restart Chrome) so Chrome loads the copy installed with this server.");
}

// What an extension answers a command its own table does not have -- a command
// newer than it is, from a newer server.
constexpr QLatin1StringView kUnknownCommandMarker{"Unknown command: "};

QString serverVersionText() {
    return QString::fromLatin1(kBrowserExtensionVersion);
}

// The version the extension reported, or a description when it did not say.
QString extensionVersionText(const BridgePeerVersions& peer) {
    return peer.extension.isEmpty() ? QStringLiteral("(it did not say its version)")
                                    : peer.extension;
}

// Whether the running extension is behind this server: older, or silent about
// its version.
bool extensionBehind(const BridgePeerVersions& peer) {
    return peer.extension.isEmpty() || QVersionNumber::fromString(peer.extension) <
                                           QVersionNumber::fromString(serverVersionText());
}

// The fewest connections at which a listing call goes to every connection and
// the replies are merged. With fewer -- one profile -- the call goes to it,
// exactly as before.
constexpr std::size_t kFanOutMinConnections = 2;

// An error ToolResult saying @p text.
ToolResult errorResult(const QString& text) {
    return {.text = text, .is_error = true, .image_base64 = {}, .image_mime = {}};
}

// The tools that open a tab or window, or change a profile-wide setting, and so
// take a `profile` argument naming the Chrome profile to do it in.
bool takesProfile(const QString& name) {
    return name == QLatin1String("browser_new_tab") || name == QLatin1String("browser_window") ||
           name == QLatin1String("browser_cookies") || name == QLatin1String("browser_permission");
}

// A tab named outright, or through a ref bound to it; 0 when the call names none.
qint64 tabNamedBy(const QJsonObject& arguments, const QJsonObject& ref_index) {
    if (arguments.value(QStringLiteral("tab_id")).isDouble()) {
        return arguments.value(QStringLiteral("tab_id")).toInteger();
    }
    for (const QString& key : {QStringLiteral("ref"), QStringLiteral("to_ref")}) {
        const QString ref = arguments.value(key).toString();
        if (!ref.isEmpty()) {
            return ref_index.value(ref).toObject().value(QStringLiteral("tabId")).toInteger();
        }
    }
    return 0;
}

// Whether the call opens a new tab or window, which goes to the profile the
// user last focused.
bool opensTabOrWindow(const QString& name, const QJsonObject& arguments) {
    return name == QLatin1String("browser_new_tab") ||
           (name == QLatin1String("browser_window") &&
            arguments.value(QStringLiteral("action"))
                    .toString()
                    .compare(QStringLiteral("new"), Qt::CaseInsensitive) == 0);
}

// The calls that are not one command: their files go first, in pieces the
// bridge can carry, and the command that uses them follows.
bool carriesFiles(const QString& name, const QJsonObject& arguments) {
    return name == QLatin1String("browser_upload") || (name == QLatin1String("browser_clipboard") &&
                                                       arguments.contains(QStringLiteral("paths")));
}

// What every connection's reply to a fanned-out call adds up to.
struct FanOutReplies {
    QJsonArray tabs;
    QJsonArray your_tabs;
    QJsonArray windows;
    QJsonArray closed;
    QJsonArray handed_back;
    QJsonArray kept_open;
    QJsonArray not_closed;
    QJsonArray profiles;
    QJsonArray failed;
    qint64 count{0};
    qint64 still_held{0};
    bool capped{false};
};

QJsonObject withProfile(const QJsonValue& entry, const QString& profile) {
    QJsonObject object = entry.toObject();
    object.insert(QStringLiteral("profile"), profile);
    return object;
}

template <typename Transform>
void appendEach(QJsonArray& into, const QJsonArray& from, const Transform& transform) {
    for (const auto& entry : from) {
        into.append(transform(entry));
    }
}

// Add one profile's successful reply to the merge.
void addFanOutReply(FanOutReplies& replies, const QJsonObject& payload, const QString& profile) {
    replies.profiles.append(profile);
    const auto tag = [&](const QJsonValue& entry) {
        return withProfile(entry, profile);
    };
    const auto keep = [](const QJsonValue& entry) {
        return entry;
    };
    appendEach(replies.tabs, payload.value(QStringLiteral("tabs")).toArray(), tag);
    appendEach(replies.your_tabs, payload.value(QStringLiteral("your_tabs")).toArray(), tag);
    appendEach(replies.windows, payload.value(QStringLiteral("windows")).toArray(), tag);
    appendEach(replies.closed, payload.value(QStringLiteral("closed")).toArray(), keep);
    appendEach(replies.handed_back, payload.value(QStringLiteral("handed_back")).toArray(), keep);
    appendEach(replies.kept_open, payload.value(QStringLiteral("kept_open")).toArray(), keep);
    appendEach(replies.not_closed, payload.value(QStringLiteral("not_closed")).toArray(), keep);
    replies.count += payload.value(QStringLiteral("count")).toInteger();
    replies.still_held += payload.value(QStringLiteral("tabs_still_held")).toInteger();
    replies.capped = replies.capped || payload.value(QStringLiteral("capped")).toBool();
}

// The merged reply of a fanned-out @p name.
QJsonObject mergedFanOutReply(const QString& name, const FanOutReplies& replies) {
    QJsonObject merged{{QStringLiteral("profiles"), replies.profiles}};
    if (name == QLatin1String("browser_tabs")) {
        merged.insert(QStringLiteral("tabs"), replies.tabs);
        merged.insert(QStringLiteral("your_tabs"), replies.your_tabs);
        merged.insert(QStringLiteral("count"), static_cast<double>(replies.count));
        merged.insert(QStringLiteral("capped"), replies.capped);
    } else if (name == QLatin1String("browser_windows")) {
        merged.insert(QStringLiteral("windows"), replies.windows);
    } else {
        merged.insert(QStringLiteral("ok"), replies.failed.isEmpty());
        merged.insert(QStringLiteral("closed"), replies.closed);
        merged.insert(QStringLiteral("handed_back"), replies.handed_back);
        merged.insert(QStringLiteral("kept_open"), replies.kept_open);
        if (!replies.not_closed.isEmpty()) {
            merged.insert(QStringLiteral("not_closed"), replies.not_closed);
        }
        merged.insert(QStringLiteral("tabs_still_held"), static_cast<double>(replies.still_held));
    }
    if (!replies.failed.isEmpty()) {
        merged.insert(QStringLiteral("failed"), replies.failed);
    }
    return merged;
}

// The file names a call carries, as given.
QStringList requestedPaths(const QJsonObject& arguments) {
    QStringList paths;
    const QJsonArray requested = arguments.value(QStringLiteral("paths")).toArray();
    // `const auto &`: a QJsonArray's iterator hands back QJsonValueConstRef, and
    // binding that to a QJsonValue reference converts through a temporary on
    // every element.
    for (const auto& value : requested) {
        paths.append(value.toString());
    }
    return paths;
}

// Held whole until assigned: a clipboard's files, which the worker keeps
// until a paste, and every file for an extension older than 1.11.0, which
// keeps each piece in its worker. Both stay at the bound that has always
// applied, and a refusal says which applies and what would lift it.
QString heldWholeBound(const QString& name, const QString& versions) {
    return name == QLatin1String("browser_upload")
               ? QStringLiteral(
                     "The Chrome extension running is %1, which holds a file "
                     "whole and carries at most 16 MiB; reload the S.A.K. browser-control "
                     "extension "
                     "at chrome://extensions to send larger files.")
                     .arg(versions.isEmpty() ? QStringLiteral("older than 1.9.0") : versions)
               : QStringLiteral("A clipboard holds a file whole, at most 16 MiB.");
}

// Say which file and where it stopped: "the upload failed" leaves a caller
// with several files and no idea which one to look at.
ToolResult pieceFailure(const QString& file, int seq, int total, const QString& why) {
    return errorResult(QStringLiteral("Sending %1 failed at piece %2 of %3: %4")
                           .arg(file)
                           .arg(seq + 1)
                           .arg(total)
                           .arg(why));
}

}  // namespace

QString bridgeVersionNotice(const QString& server, const BridgePeerVersions& peer) {
    // In S.A.K. the relay Chrome starts is always this same executable (the
    // relay refuses a bridge served by another image), so the installed copy
    // cannot disagree with the server; only the extension Chrome is running can.
    // It is the shared Chrome Control MCP extension, which the Chrome Web Store
    // keeps up to date: one older than this S.A.K. needs has not updated yet,
    // and one newer is fine.
    const QVersionNumber running = QVersionNumber::fromString(server);
    const QVersionNumber extension = QVersionNumber::fromString(peer.extension);
    if (peer.extension.isEmpty()) {
        return QStringLiteral(
                   "Note: the browser-control extension Chrome is running did not say its "
                   "version; this S.A.K. Utility needs %1 or newer. Chrome updates it from "
                   "the Chrome Web Store on its own; to update now, press Update at "
                   "chrome://extensions with Developer mode on.")
            .arg(server);
    }
    if (extension < running) {
        return QStringLiteral(
                   "Note: Chrome is running browser-control extension %1, older than the %2 "
                   "this S.A.K. Utility needs, so what %2 changed is missing. Chrome updates "
                   "it from the Chrome Web Store on its own; to update now, press Update at "
                   "chrome://extensions with Developer mode on.")
            .arg(peer.extension, server);
    }
    return {};
}

bool BrowserControl::start(QString* error) {
    started_ = pipe_.start(error);
    if (started_) {
        // start() publishes the rendezvous record: an extension that is running
        // will find it within one of its retry periods, so a call made in the next
        // little while is worth holding for that rather than refusing.
        m_published_at = Clock::now();
    }
    return started_;
}

void BrowserControl::stop() {
    pipe_.stop();
    started_ = false;
}

QJsonArray BrowserControl::toolCatalog() {
    return browser::browserToolCatalog();
}

bool BrowserControl::handles(const QString& name) {
    // The browser_* tools drive the live extension through the bridge. One
    // family shares the prefix but is native and served by invokeTool, and
    // routing it here would fail with "browser not connected" for a call that
    // never needed a browser: browser_extension_* sets Chrome up in the first
    // place.
    return name.startsWith(QStringLiteral("browser_")) &&
           !name.startsWith(QStringLiteral("browser_extension_"));
}

// Reconcile with the pipe server's connections -- one per Chrome profile whose
// extension reached this server. A new connection is a new profile (or the same
// one back after a reload): nothing is known of its tabs yet. A connection that
// has gone takes the refs and routing of its own tabs with it, and of any tab
// no remaining connection is known to hold -- which, with one profile, is
// every tab, exactly as a reconnect always cleared them. Called on the MCP
// thread immediately before each tool call, so the session never acts on a
// connection it has not accounted for.
void BrowserControl::syncConnections() {
    const QList<BridgeConnectionInfo> live = pipe_.connections();
    if (!live.isEmpty()) {
        m_last_connected_at = Clock::now();
    }
    QSet<quint64> present;
    const bool added = recordNewConnections(live, &present);
    const bool lost = dropDepartedConnections(present);
    if (lost) {
        forgetDepartedTabs(present);
    }
    const bool changed = added || lost;
    if (changed || session_.connected() != !live.isEmpty()) {
        session_.onConnectionsChanged(!live.isEmpty());
    }
}

bool BrowserControl::recordNewConnections(const QList<BridgeConnectionInfo>& live,
                                          QSet<quint64>* present) {
    bool added = false;
    for (const BridgeConnectionInfo& info : live) {
        present->insert(info.id);
        if (!m_known.contains(info.id)) {
            m_known.emplace(info.id,
                            Known{
                                .info = info,
                                .name = info.profile.name,
                                .email = info.profile.email,
                                .notice_due = true,
                            });
            added = true;
        }
    }
    return added;
}

bool BrowserControl::dropDepartedConnections(const QSet<quint64>& present) {
    bool lost = false;
    for (auto it = m_known.begin(); it != m_known.end();) {
        if (present.contains(it->first)) {
            ++it;
            continue;
        }
        if (m_current_connection == it->first) {
            m_current_connection = 0;
        }
        it = m_known.erase(it);
        lost = true;
    }
    return lost;
}

void BrowserControl::forgetDepartedTabs(const QSet<quint64>& present) {
    QSet<qint64> forget;
    for (const qint64 tab : session_.trackedTabs()) {
        if (!present.contains(m_tab_owner.value(tab, 0))) {
            forget.insert(tab);
        }
    }
    session_.forgetTabs(forget);
    for (auto it = m_tab_owner.begin(); it != m_tab_owner.end();) {
        it = present.contains(it.value()) ? std::next(it) : m_tab_owner.erase(it);
    }
    for (auto it = m_window_owner.begin(); it != m_window_owner.end();) {
        it = present.contains(it.value()) ? std::next(it) : m_window_owner.erase(it);
    }
}

bool BrowserControl::relayPlausiblyAttaching() const {
    const Clock::time_point now = Clock::now();
    const auto recent = [now](const std::optional<Clock::time_point>& when) {
        return when.has_value() && now - *when < kRelayAttachGrace;
    };
    return recent(m_published_at) || recent(m_last_connected_at);
}

void BrowserControl::awaitAttachingRelay() const {
    const Clock::time_point deadline = Clock::now() + m_relay_attach_wait;
    while (!pipe_.clientConnected() && Clock::now() < deadline) {
        std::this_thread::sleep_for(kRelayAttachPoll);
    }
}

ToolResult BrowserControl::invoke(const QString& name, const QJsonObject& arguments) {
    m_last_route = 0;
    ToolResult result = dispatch(name, arguments);
    if (result.is_error && result.text.contains(kProtocolMismatchMarker)) {
        result.text += protocolMismatchGuidance();
    }
    // The extension's own words say only that it does not know the command;
    // that this server is newer than it, and what to do, is known only here.
    const auto route = m_known.find(m_last_route);
    if (result.is_error && result.text.startsWith(kUnknownCommandMarker) &&
        route != m_known.end() && extensionBehind(route->second.info.versions)) {
        result.text += QStringLiteral(
                           ". Chrome is running S.A.K. browser-control extension %1, "
                           "older than this server (%2), which added it: reload "
                           "the extension at chrome://extensions (or restart "
                           "Chrome).")
                           .arg(extensionVersionText(route->second.info.versions),
                                serverVersionText());
    }
    return result;
}

QString BrowserControl::takeVersionNotice() {
    QStringList told;
    for (auto& [id, known] : m_known) {
        if (!known.notice_due) {
            continue;
        }
        known.notice_due = false;
        const QString notice = bridgeVersionNotice(serverVersionText(), known.info.versions);
        if (notice.isEmpty()) {
            continue;
        }
        told << (m_known.size() > 1
                     ? QStringLiteral("In Chrome profile %1: %2").arg(profileName(id), notice)
                     : notice);
    }
    return told.join(QLatin1Char(' '));
}

QJsonObject BrowserControl::connectionVersions() const {
    const bool connected = pipe_.clientConnected();
    const BridgePeerVersions peer = pipe_.peerVersions();
    const auto version_or_null = [](const QString& version) {
        return version.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(version);
    };
    QJsonArray profiles;
    for (const BridgeConnectionInfo& info : pipe_.connections()) {
        const auto known = m_known.find(info.id);
        const QString profile_name = info.profile.name.isEmpty() ? QStringLiteral("unnamed")
                                                                 : info.profile.name;
        const QString name = known != m_known.end() && !known->second.name.isEmpty()
                                 ? known->second.name
                                 : profile_name;
        const QString email = known != m_known.end() ? known->second.email : info.profile.email;
        profiles.append(QJsonObject{
            {QStringLiteral("name"), name},
            {QStringLiteral("email"), version_or_null(email)},
            {QStringLiteral("extension_version"), version_or_null(info.versions.extension)},
            {QStringLiteral("installed_version"), version_or_null(info.versions.installed)},
            {QStringLiteral("notice"), bridgeVersionNotice(serverVersionText(), info.versions)},
        });
    }
    return QJsonObject{
        {QStringLiteral("connected"), connected},
        // How many times a browser has attached to this server: a count that
        // keeps climbing is a bridge that keeps dropping, and one that moved is
        // a new connection -- after an extension reload, say.
        {
            QStringLiteral("connections"),
            static_cast<double>(pipe_.connectionGeneration()),
        },
        {QStringLiteral("server_version"), serverVersionText()},
        {QStringLiteral("extension_version"), version_or_null(peer.extension)},
        {QStringLiteral("installed_version"), version_or_null(peer.installed)},
        {
            QStringLiteral("notice"),
            connected ? bridgeVersionNotice(serverVersionText(), peer) : QString(),
        },
        {QStringLiteral("profiles"), profiles},
    };
}

QString BrowserControl::profileName(quint64 id) const {
    const auto known = m_known.find(id);
    if (known == m_known.end() || known->second.name.isEmpty()) {
        return QStringLiteral("unnamed");
    }
    return known->second.name;
}

QJsonObject BrowserControl::askProfile(quint64 id) {
    QJsonObject payload;
    const ToolResult asked =
        exchange(id, session_.beginInternalCommand(QStringLiteral("profileState"), {}), &payload);
    if (asked.is_error) {
        return {};  // an extension older than profiles: it cannot say
    }
    return payload;
}

quint64 BrowserControl::connectionForProfile(const QString& profile, QString* error) {
    const QString wanted = profile.trimmed();
    QStringList names;
    for (auto& [id, known] : m_known) {
        (void)askProfile(id);  // refreshes the name: it may have been renamed
        names << profileName(id);
        if (known.name.compare(wanted, Qt::CaseInsensitive) == 0 ||
            (!known.email.isEmpty() && known.email.compare(wanted, Qt::CaseInsensitive) == 0)) {
            return id;
        }
    }
    *error = QStringLiteral(
                 "No Chrome profile named \"%1\" is connected to "
                 "this server; connected: %2.")
                 .arg(wanted,
                      names.isEmpty() ? QStringLiteral("none") : names.join(QStringLiteral(", ")));
    return 0;
}

quint64 BrowserControl::lastFocusedConnection() {
    if (m_known.empty()) {
        return 0;
    }
    if (m_known.size() == 1) {
        return m_known.begin()->first;
    }
    quint64 best = 0;
    double best_at = -1;
    for (const auto& [id, known] : m_known) {
        const QJsonObject state = askProfile(id);
        if (state.value(QStringLiteral("focused")).toBool()) {
            return id;  // the user is in this profile's window right now
        }
        const double at = state.value(QStringLiteral("focused_at")).toDouble();
        // Ties -- nothing ever focused -- go to the oldest connection, which is
        // the first one met.
        if (at > best_at) {
            best = id;
            best_at = at;
        }
    }
    return best;
}

quint64 BrowserControl::currentConnection() {
    if (m_current_connection != 0 && m_known.contains(m_current_connection)) {
        return m_current_connection;
    }
    return lastFocusedConnection();
}

quint64 BrowserControl::ownerOfTab(qint64 tab_id) {
    const auto known = m_tab_owner.find(tab_id);
    if (known != m_tab_owner.end() && m_known.contains(known.value())) {
        return known.value();
    }
    for (const auto& [id, connection] : m_known) {
        QJsonObject payload;
        const ToolResult asked =
            exchange(id,
                     session_.beginInternalCommand(QStringLiteral("findTab"),
                                                   QJsonObject{{QStringLiteral("tab_id"), tab_id}}),
                     &payload);
        if (!asked.is_error && payload.value(QStringLiteral("exists")).toBool()) {
            m_tab_owner.insert(tab_id, id);
            return id;
        }
    }
    return 0;
}

quint64 BrowserControl::ownerOfWindow(qint64 window_id) {
    const auto known = m_window_owner.find(window_id);
    if (known != m_window_owner.end() && m_known.contains(known.value())) {
        return known.value();
    }
    for (const auto& [id, connection] : m_known) {
        (void)exchange(id, session_.beginCommand(QStringLiteral("browser_windows"), {}));
        const auto found = m_window_owner.find(window_id);
        if (found != m_window_owner.end()) {
            return found.value();
        }
    }
    return 0;
}

bool BrowserControl::fansOut(const QString& name, const QJsonObject& arguments) const {
    if (m_known.size() < kFanOutMinConnections) {
        return false;  // one profile: the call goes to it, exactly as before
    }
    return name == QLatin1String("browser_tabs") || name == QLatin1String("browser_windows") ||
           (name == QLatin1String("browser_release") &&
            !arguments.contains(QStringLiteral("tab_id")));
}

quint64 BrowserControl::routeOne(const QString& name,
                                 const QJsonObject& arguments,
                                 QString* error) {
    if (m_known.empty()) {
        return 0;  // nothing connected: the session refuses as it always has
    }
    const QString profile = arguments.value(QStringLiteral("profile")).toString();
    if (takesProfile(name) && !profile.trimmed().isEmpty()) {
        return connectionForProfile(profile, error);
    }
    if (m_known.size() == 1) {
        return m_known.begin()->first;
    }
    const qint64 tab_id = tabNamedBy(arguments, session_.refIndex());
    if (tab_id > 0) {
        // Not found anywhere: the agent's current profile answers, as the one
        // browser always did, that it has no such tab.
        return ownerOrCurrent(ownerOfTab(tab_id));
    }
    if (name == QLatin1String("browser_window") &&
        arguments.value(QStringLiteral("window_id")).isDouble()) {
        return ownerOrCurrent(
            ownerOfWindow(arguments.value(QStringLiteral("window_id")).toInteger()));
    }
    if (opensTabOrWindow(name, arguments)) {
        return lastFocusedConnection();
    }
    return currentConnection();
}

quint64 BrowserControl::ownerOrCurrent(quint64 owner) {
    return owner != 0 ? owner : currentConnection();
}

void BrowserControl::learnFromReply(quint64 id, const QJsonObject& reply) {
    if (reply.value(QStringLiteral("tabId")).isDouble()) {
        m_tab_owner.insert(reply.value(QStringLiteral("tabId")).toInteger(), id);
    }
    const QJsonObject payload = reply.value(QStringLiteral("payload")).toObject();
    if (payload.value(QStringLiteral("tab_id")).isDouble()) {
        m_tab_owner.insert(payload.value(QStringLiteral("tab_id")).toInteger(), id);
    }
    if (payload.value(QStringLiteral("window_id")).isDouble()) {
        m_window_owner.insert(payload.value(QStringLiteral("window_id")).toInteger(), id);
    }
    learnListedOwners(id, payload);
    learnProfileName(id, payload);
}

void BrowserControl::learnListedOwners(quint64 id, const QJsonObject& payload) {
    for (const QString& list : {QStringLiteral("tabs"), QStringLiteral("your_tabs")}) {
        for (const auto& entry : payload.value(list).toArray()) {
            const QJsonObject tab = entry.toObject();
            const QJsonValue tab_id = tab.contains(QStringLiteral("tab_id"))
                                          ? tab.value(QStringLiteral("tab_id"))
                                          : tab.value(QStringLiteral("id"));
            if (tab_id.isDouble()) {
                m_tab_owner.insert(tab_id.toInteger(), id);
            }
            if (tab.value(QStringLiteral("window_id")).isDouble()) {
                m_window_owner.insert(tab.value(QStringLiteral("window_id")).toInteger(), id);
            }
        }
    }
    for (const auto& entry : payload.value(QStringLiteral("windows")).toArray()) {
        const QJsonValue window_id = entry.toObject().value(QStringLiteral("window_id"));
        if (window_id.isDouble()) {
            m_window_owner.insert(window_id.toInteger(), id);
        }
    }
}

void BrowserControl::learnProfileName(quint64 id, const QJsonObject& payload) {
    // The profile's name as the extension says it now: renamed on the options
    // page since it attached, or first known now.
    const auto known = m_known.find(id);
    if (known == m_known.end()) {
        return;
    }
    const QJsonValue name = payload.contains(QStringLiteral("profile_name"))
                                ? payload.value(QStringLiteral("profile_name"))
                                : payload.value(QStringLiteral("profile"));
    const BridgePeerProfile said =
        peerProfileFromJson(name, payload.value(QStringLiteral("profile_email")));
    if (!said.name.isEmpty()) {
        known->second.name = said.name;
    }
    if (!said.email.isEmpty()) {
        known->second.email = said.email;
    }
}

ToolResult BrowserControl::fanOut(const QString& name, const QJsonObject& arguments) {
    FanOutReplies replies;
    for (const auto& [id, known] : m_known) {
        QJsonObject payload;
        const ToolResult one = exchange(id, session_.beginCommand(name, arguments), &payload);
        const QString profile = profileName(id);
        if (one.is_error) {
            replies.failed.append(QJsonObject{
                {QStringLiteral("profile"), profile},
                {QStringLiteral("error"), one.text},
            });
            continue;
        }
        addFanOutReply(replies, payload, profile);
    }
    if (replies.profiles.isEmpty() && !replies.failed.isEmpty()) {
        return {
            .text = replies.failed.first().toObject().value(QStringLiteral("error")).toString(),
            .is_error = true,
            .image_base64 = {},
            .image_mime = {},
        };
    }
    const QJsonObject merged = mergedFanOutReply(name, replies);
    return {
        .text = QString::fromUtf8(QJsonDocument(merged).toJson(QJsonDocument::Compact)),
        .is_error = false,
        .image_base64 = {},
        .image_mime = {},
    };
}

ToolResult BrowserControl::dispatch(const QString& name, const QJsonObject& arguments) {
    if (std::optional<ToolResult> refusal = ensureBridgeReady()) {
        return *refusal;
    }
    syncConnections();
    if (fansOut(name, arguments)) {
        return fanOut(name, arguments);
    }
    QString route_error;
    const quint64 target = routeOne(name, arguments, &route_error);
    if (!route_error.isEmpty()) {
        return {.text = route_error, .is_error = true, .image_base64 = {}, .image_mime = {}};
    }
    m_last_route = target;
    if (target != 0) {
        m_current_connection = target;
    }
    if (carriesFiles(name, arguments)) {
        return invokeWithFiles(target, name, arguments);
    }
    return sendOne(target, name, arguments);
}

std::optional<ToolResult> BrowserControl::ensureBridgeReady() {
    // A server that stood down at launch (another instance owned the bridge at
    // that instant) tries again on demand: the owner may have been a short-lived
    // tool listing that has long since exited, and a browser tool call is the
    // moment the bridge is wanted.
    if (!started_) {
        QString why;
        if (!start(&why)) {
            return ToolResult{
                .text = QStringLiteral("Browser control is unavailable: %1")
                            .arg(why.isEmpty() ? QStringLiteral("the bridge pipe failed to start.")
                                               : why),
                .is_error = true,
                .image_base64 = {},
                .image_mime = {},
            };
        }
    }
    // No relay yet: make sure the extension can still find this server. The
    // rendezvous record can be lost to a concurrent short-lived instance that
    // wrote it last and removed it on exit; re-publishing it here means the
    // extension's next reconnect lands on this session without a restart.
    if (!pipe_.clientConnected()) {
        QString why;
        if (!pipe_.ensurePublished(&why)) {
            return ToolResult{
                .text = QStringLiteral("Browser not connected: %1").arg(why),
                .is_error = true,
                .image_base64 = {},
                .image_mime = {},
            };
        }
        // The first call of a newly started agent routinely lands before the
        // extension has found this server, and a call just after an extension
        // reload lands while it reattaches. Refusing those sends the agent off to
        // diagnose a browser that is seconds from working, so they wait a little
        // -- but only when an attachment is plausibly on its way, so a server with
        // no browser at all still answers at once.
        if (relayPlausiblyAttaching()) {
            awaitAttachingRelay();
        }
    }
    return std::nullopt;
}

ToolResult BrowserControl::sendOne(quint64 target,
                                   const QString& name,
                                   const QJsonObject& arguments) {
    const browser::BrowserBridgeSession::Outgoing outgoing = session_.beginCommand(name, arguments);
    // "The extension is not attached" is true but unhelpful when the reason is
    // that Chrome starts a DIFFERENT copy of this program: the relay it launches
    // refuses a bridge served by another image, correctly, and the operator is
    // left with nothing to act on. Say which executable is registered and which
    // one is serving.
    if (!outgoing.ok && !pipe_.clientConnected()) {
        const BrowserExtensionInstaller installer;
        const QString note =
            nativeHostRegistrationNote(installer.registeredHostExecutable(),
                                       BrowserExtensionInstaller::runningHostExecutable());
        if (!note.isEmpty()) {
            return {
                .text = outgoing.error + QStringLiteral(" ") + note,
                .is_error = true,
                .image_base64 = {},
                .image_mime = {},
            };
        }
    }
    return exchange(target, outgoing);
}

ToolResult BrowserControl::exchange(quint64 id,
                                    const browser::BrowserBridgeSession::Outgoing& outgoing,
                                    QJsonObject* reply_payload) {
    if (!outgoing.ok) {
        return {.text = outgoing.error, .is_error = true, .image_base64 = {}, .image_mime = {}};
    }
    const BrowserBridgePipeServer::Exchange exchange =
        id != 0 ? pipe_.sendCommandAwaitReply(id, outgoing.frame)
                : pipe_.sendCommandAwaitReply(outgoing.frame);
    if (!exchange.ok) {
        // The transport failed (no relay, or a deadline/reset). Retire the
        // outstanding op so a late-arriving reply for it can never be mis-paired to
        // the next call.
        session_.retireOutstanding();
        return {.text = exchange.error, .is_error = true, .image_base64 = {}, .image_mime = {}};
    }
    const browser::BrowserBridgeSession::Incoming incoming = session_.onReply(exchange.reply);
    if (!incoming.matched) {
        return {
            .text = QStringLiteral("The browser reply did not correlate to the request."),
            .is_error = true,
            .image_base64 = {},
            .image_mime = {},
        };
    }
    if (id != 0) {
        learnFromReply(id, exchange.reply);
    }
    if (reply_payload != nullptr) {
        *reply_payload = exchange.reply.value(QStringLiteral("payload")).toObject();
    }
    if (incoming.is_error) {
        return {.text = incoming.error, .is_error = true, .image_base64 = {}, .image_mime = {}};
    }
    return {
        .text = incoming.text,
        .is_error = false,
        .image_base64 = incoming.image_base64,
        .image_mime = incoming.image_mime,
    };
}

ToolResult BrowserControl::invokeWithFiles(quint64 id,
                                           const QString& name,
                                           const QJsonObject& arguments) {
    // Refuse a malformed call before any file is read or sent: chunks that went
    // ahead of a command the contract then rejects would sit in the extension's
    // buffer, which holds only a few uploads, until the session ended.
    const QString refused = session_.argumentsError(name, arguments);
    if (!refused.isEmpty()) {
        return {.text = refused, .is_error = true, .image_base64 = {}, .image_mime = {}};
    }
    // Read and bound the files BEFORE anything is sent: a refusal that arrives
    // after half a file is on the wire has already spent the bridge on bytes the
    // page was never going to get.
    const QStringList paths = requestedPaths(arguments);
    // Every upload is confirmed by the technician in the app's own prompt, which names each
    // path, so no folder list narrows it further.
    const QString roots;
    if (name == QLatin1String("browser_upload") && extensionStagesUploads(id)) {
        return uploadInPieces(id, name, arguments, paths, roots);
    }
    const QString held_whole = heldWholeBound(name, connectionExtensionVersion(id));
    const browser::UploadBatch batch =
        browser::readUploadFiles(paths, roots, name, browser::kMaxUploadFileBytes, held_whole);
    if (!batch.ok) {
        return {.text = batch.error, .is_error = true, .image_base64 = {}, .image_mime = {}};
    }
    return sendHeldWhole(id, name, arguments, batch);
}

ToolResult BrowserControl::sendHeldWhole(quint64 id,
                                         const QString& name,
                                         const QJsonObject& arguments,
                                         const browser::UploadBatch& batch) {
    // Every file gets an id of its own so the extension can hold several at once
    // and match each piece to the file it belongs to. Every piece goes to the
    // profile the command itself goes to, which holds the files it names.
    QJsonArray manifest;
    int index = 0;
    for (const browser::UploadFile& file : batch.files) {
        const QString upload_id = QStringLiteral("u-%1-%2").arg(++m_upload_counter).arg(index++);
        const int total = static_cast<int>(file.chunks.size());
        for (int seq = 0; seq < total; ++seq) {
            const browser::BrowserBridgeSession::Outgoing chunk =
                session_.beginInternalCommand(QStringLiteral("uploadChunk"),
                                              QJsonObject{
                                                  {QStringLiteral("upload_id"), upload_id},
                                                  {QStringLiteral("seq"), seq},
                                                  {QStringLiteral("total"), total},
                                                  {QStringLiteral("data"), file.chunks.at(seq)},
                                              });
            const ToolResult sent = exchange(id, chunk);
            if (sent.is_error) {
                return pieceFailure(file.name, seq, total, sent.text);
            }
        }
        manifest.append(QJsonObject{
            {QStringLiteral("upload_id"), upload_id},
            {QStringLiteral("name"), file.name},
            {QStringLiteral("mime"), file.mime},
            {QStringLiteral("size"), file.size},
        });
    }
    // The element is resolved the way every other by-ref tool resolves it, and
    // the manifest is added to that translated command: the paths themselves stop
    // here, so nothing downstream ever learns where on the disk a file came from.
    browser::BrowserBridgeSession::Outgoing apply = session_.beginCommand(name, arguments);
    if (apply.ok) {
        apply.frame.insert(QStringLiteral("files"), manifest);
    }
    return exchange(id, apply);
}

QString BrowserControl::connectionExtensionVersion(quint64 id) const {
    const auto known = m_known.find(id);
    if (known != m_known.end()) {
        return known->second.info.versions.extension;
    }
    // Not routed through the connection map (one connection, before it was
    // synced): the newest connection's, which is the one being used.
    return pipe_.peerVersions().extension;
}

bool BrowserControl::extensionStagesUploads(quint64 id) const {
    // uploadStage arrived with chrome-control-mcp 1.11.0, which S.A.K.'s first
    // protocol-2 extension (0.4.0) already carries; an older extension answers
    // it with "Unknown command", and a protocol-1 one is refused at the
    // handshake. (S.A.K. numbers its extension on its own scale: comparing with
    // chrome-control-mcp's numbers would call every S.A.K. extension old.)
    static const QVersionNumber kStagesUploads(1, 11, 0);
    return QVersionNumber::fromString(connectionExtensionVersion(id)) >= kStagesUploads;
}

ToolResult BrowserControl::uploadInPieces(quint64 id,
                                          const QString& name,
                                          const QJsonObject& arguments,
                                          const QStringList& paths,
                                          const QString& roots) {
    // In the one byte style every size the app shows uses (sak::formatBytes, test_one_byte_format).
    const QString over_cap = QStringLiteral("Files over %1 are not sent.")
                                 .arg(sak::formatBytes(browser::kDefaultUploadCapBytes));
    const browser::UploadPlan plan =
        browser::planUploadFiles(paths, roots, browser::kDefaultUploadCapBytes, over_cap, name);
    if (!plan.ok) {
        return {.text = plan.error, .is_error = true, .image_base64 = {}, .image_mime = {}};
    }
    // Each piece goes where the file will be used, so the page can hold it
    // until the last arrives: the tab the upload names (or the session's own),
    // and the element its ref names, translated exactly as the upload itself
    // will be. Without a ref the extension uses the picker the page opened.
    const QJsonObject target = session_.previewCommand(name, arguments);
    QJsonObject address;
    for (const QString& key : {QStringLiteral("tab_id"), QStringLiteral("backendNodeId")}) {
        if (target.contains(key)) {
            address.insert(key, target.value(key));
        }
    }
    QJsonArray manifest;
    int index = 0;
    for (const browser::UploadSource& file : plan.files) {
        const QString upload_id = QStringLiteral("u-%1-%2").arg(++m_upload_counter).arg(index++);
        browser::UploadPieceReader reader(file);
        const int total = reader.total();
        for (int seq = 0; seq < total; ++seq) {
            QString data;
            QString error;
            if (!reader.next(&data, &error)) {
                return {.text = error, .is_error = true, .image_base64 = {}, .image_mime = {}};
            }
            QJsonObject piece = address;
            piece.insert(QStringLiteral("upload_id"), upload_id);
            piece.insert(QStringLiteral("seq"), seq);
            piece.insert(QStringLiteral("total"), total);
            piece.insert(QStringLiteral("size"), static_cast<double>(file.size));
            piece.insert(QStringLiteral("data"), data);
            const ToolResult sent =
                exchange(id, session_.beginInternalCommand(QStringLiteral("uploadStage"), piece));
            if (sent.is_error) {
                return pieceFailure(file.name, seq, total, sent.text);
            }
        }
        manifest.append(QJsonObject{
            {QStringLiteral("upload_id"), upload_id},
            {QStringLiteral("name"), file.name},
            {QStringLiteral("mime"), file.mime},
            {QStringLiteral("size"), static_cast<double>(file.size)},
        });
    }
    browser::BrowserBridgeSession::Outgoing apply = session_.beginCommand(name, arguments);
    if (apply.ok) {
        apply.frame.insert(QStringLiteral("files"), manifest);
    }
    return exchange(id, apply);
}

}  // namespace sak::win32mcp
