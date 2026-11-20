// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The half of the relay that is the same on every platform: Chrome's stdio is
// std::cin and stdout everywhere, a frame body decodes the same way whatever
// carried it, and the handshake and the pump are written in terms of the
// platform half rather than in terms of a handle type.
//
// Only relayConnect, relayReadPipeFrame, relayWritePipeFrame, and
// awaitBrowserReply differ between a Windows named pipe and a POSIX socket;
// those live in browser_bridge_relay.cpp and browser_bridge_relay_posix.cpp.

#include "sak/win32mcp/browser_bridge_pipe.h"
#include "sak/win32mcp/browser_bridge_relay.h"
#include "sak/win32mcp/browser_bridge_security.h"
#include "sak/win32mcp/browser_extension_installer.h"
#include "sak/win32mcp/error_out.h"
#include "sak/win32mcp/native_messaging.h"

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QSet>
#include <QStringList>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace sak::win32mcp {
namespace {

// How long the exit path waits for the stdout lock before leaving without its
// flush. Every frame is written and flushed whole under that lock, so a writer
// that holds it longer than this is wedged in a write nobody will read -- and
// waiting on it would strand the very process the exit path exists to end.
constexpr int kExitFlushLockBudgetMs = 1000;

// How often the wait for the extension's attach_session answer looks at whether
// the reader thread has finished. Short, so the answer is acted on promptly; the
// wait itself is bounded by its own timeout.
constexpr int kAttachPollMs = 5;

// How often a relay that stays connected tells the app again that the extension
// is there. A port with a server behind it can stay open for hours without a new
// relay starting, and the app reads a sighting older than a few minutes as
// Chrome being closed.
constexpr qint64 kSightingRefreshMs = 60'000;

// The one lock every frame written to Chrome is written under. The pump, the
// cancel it forwards, the server watcher and the exit path's flush run on
// different threads, and two frames interleaved on stdout are not two frames:
// Chrome reads a length prefix out of the middle of a body and kills the host.
//
// Timed, so the exit path can give up on a wedged writer. Never destroyed: the
// exit watcher is a detached thread that may still reach for it while static
// destructors run after the relay returns.
std::timed_mutex& stdoutLock() {
    static auto* const kLock = new std::timed_mutex;
    return *kLock;
}

bool stdinReadExact(char* buffer, qsizetype size) {
    qsizetype offset = 0;
    while (offset < size) {
        std::cin.read(buffer + offset, static_cast<std::streamsize>(size - offset));
        const std::streamsize received = std::cin.gcount();
        if (received <= 0) {
            return false;
        }
        offset += static_cast<qsizetype>(received);
    }
    return true;
}

bool readStdinFrame(QJsonObject* out) {
    std::array<char, kNativeFrameHeaderBytes> header{};
    if (!stdinReadExact(header.data(), kNativeFrameHeaderBytes) ||
        parseFrame(QByteArray(header.data(), kNativeFrameHeaderBytes)).status ==
            NativeFrame::Status::Error) {
        return false;
    }
    const auto length = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(header.data()));
    return readFrameBody([](char* buffer, qsizetype size) { return stdinReadExact(buffer, size); },
                         length,
                         out);
}

bool writeStdoutFrame(const QJsonObject& message) {
    const QByteArray frame = encodeFrame(message);
    // Chrome terminates a native host that emits a host->browser frame over 1
    // MiB. Refuse to write an oversized frame (report failure so relayPumpOnce
    // tears the pipe down) rather than letting Chrome kill the host mid-stream.
    if (frame.size() - kNativeFrameHeaderBytes > kMaxHostToBrowserBytes) {
        return false;
    }
    // Held across the write AND the flush, so a frame leaves whole before the
    // next one starts and the exit path never flushes half of one.
    const std::scoped_lock lock(stdoutLock());
    const size_t written =
        std::fwrite(frame.constData(), 1, static_cast<size_t>(frame.size()), stdout);
    // A short write OR a failed flush means the frame did not reach Chrome
    // intact; report it so relayPumpOnce tears the pipe down instead of treating
    // a lost reply as delivered.
    return std::cmp_equal(written, frame.size()) && std::fflush(stdout) == 0;
}

// Wait for the extension's answer to `bridge_offers`, giving up after
// @p timeout_ms and filling @p wanted with the session it named.
//
// The read runs on its own thread because a blocking std::cin.read cannot be
// cancelled: on timeout the thread is ABANDONED rather than joined, and its
// buffer is kept alive by the shared state it owns, so nothing it may still
// write into has been destroyed. That is only safe because the sole caller
// exits the process immediately afterwards -- the fields the thread writes are
// never read on this path.
// The extension's answer to the offer: which server it wants, and -- from 1.9.0
// on -- its own manifest version, and from 1.10.0 its Chrome profile, which
// travel on to that server.
bool awaitAttachSession(int timeout_ms,
                        QString* wanted,
                        QString* extension_version,
                        BridgePeerProfile* profile) {
    struct Pending {
        std::atomic<bool> done{false};
        bool ok{false};
        QJsonObject frame;
    };
    const auto pending = std::make_shared<Pending>();
    std::thread reader([pending] {
        pending->ok = readStdinFrame(&pending->frame);
        pending->done.store(true, std::memory_order_release);
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (!pending->done.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(kAttachPollMs));
    }
    if (!pending->done.load(std::memory_order_acquire)) {
        reader.detach();
        return false;
    }
    reader.join();
    if (!pending->ok || pending->frame.value(QStringLiteral("type")).toString() !=
                            QLatin1String("attach_session")) {
        // Anything other than the answer to the question just asked leaves the
        // stream out of step; there is no way back to a known state from here.
        return false;
    }
    *wanted = pending->frame.value(QStringLiteral("session")).toString();
    *extension_version = bridgeVersionOrEmpty(pending->frame.value(QStringLiteral("version")));
    *profile = peerProfileFromJson(pending->frame.value(QStringLiteral("profile_name")),
                                   pending->frame.value(QStringLiteral("profile_email")));
    return true;
}

}  // namespace

QString selectRendezvousRecord(const QStringList& records, const QString& wanted) {
    if (records.isEmpty()) {
        return {};
    }
    if (wanted.isEmpty()) {
        // No server named: the extension has no work for this port -- every
        // server it was offered already has one of its ports. Connecting it to
        // the newest anyway would hand that server a second connection of the
        // same profile that answers for the first's tabs and then goes away.
        return {};
    }
    const auto match = std::ranges::find_if(records, [&wanted](const QString& record) {
        return QString::number(rendezvousRecordPid(record)) == wanted;
    });
    if (match != records.cend()) {
        return *match;
    }
    // The server it asked for is gone. Connecting to a different one would bind
    // the extension's session to a server it did not choose, which is worse than
    // reporting that the bridge is unavailable.
    return {};
}

QStringList liveRendezvousRecords(const QStringList& records) {
    QStringList live;
    // The same question the server's sweep asks of each record -- a different,
    // still-running process of this program -- so the relay and the server can
    // never disagree about which records are somebody's.
    std::ranges::copy_if(records, std::back_inserter(live), [](const QString& record) {
        return liveBridgeOwnerExists(record);
    });
    return live;
}

QStringList rendezvousServerIds(const QStringList& records) {
    QStringList ids;
    ids.reserve(records.size());
    for (const QString& record : records) {
        const qint64 pid = rendezvousRecordPid(record);
        if (pid != 0) {
            ids.append(QString::number(pid));
        }
    }
    return ids;
}

BridgeServerWatcher::BridgeServerWatcher(QStringList offered,
                                         ListFn list_live,
                                         BrowserWriteFn write,
                                         int interval_ms)
    : m_reported(std::move(offered))
    , m_list_live(std::move(list_live))
    , m_write(std::move(write))
    , m_interval_ms(interval_ms) {
    m_thread = std::thread([this] { run(); });
}

BridgeServerWatcher::~BridgeServerWatcher() {
    stop();
}

void BridgeServerWatcher::stop() {
    {
        const std::scoped_lock lock(m_mutex);
        m_stopping = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void BridgeServerWatcher::run() {
    std::unique_lock<std::mutex> lock(m_mutex);
    while (!m_cv.wait_for(lock, std::chrono::milliseconds(m_interval_ms), [this] {
        return m_stopping;
    })) {
        // Listing reads a file per record and asks the OS about each pid; none of
        // that needs the lock, and stop() should not have to wait behind it.
        lock.unlock();
        const QStringList live = m_list_live();
        const bool changed = QSet<QString>(live.cbegin(), live.cend()) !=
                             QSet<QString>(m_reported.cbegin(), m_reported.cend());
        bool sink_open = true;
        if (changed) {
            sink_open = m_write(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("bridge_servers")},
                {QStringLiteral("servers"), QJsonArray::fromStringList(live)},
            });
            if (sink_open) {
                m_reported = live;
            }
        }
        lock.lock();
        if (!sink_open) {
            // stdout is gone, so Chrome is too; the exit watcher ends the process.
            // Listing on into a closed pipe would only spin.
            return;
        }
    }
}

bool readFrameBody(const ReadExactFn& read_exact, quint32 length, QJsonObject* out) {
    QByteArray frame(kNativeFrameHeaderBytes, Qt::Uninitialized);
    qToLittleEndian<quint32>(length, reinterpret_cast<uchar*>(frame.data()));
    QByteArray body(static_cast<qsizetype>(length), Qt::Uninitialized);
    if (!read_exact(body.data(), body.size())) {
        return false;
    }
    frame.append(body);
    const NativeFrame parsed = parseFrame(frame);
    if (parsed.status != NativeFrame::Status::Ok) {
        return false;
    }
    *out = parsed.message;
    return true;
}

bool relayHandshake(NativeIpcHandle pipe,
                    const RelayHello& said,
                    QString* error,
                    QString* server_version) {
    const QString& token = said.token;
    const int protocol = said.protocol;
    const BridgePeerVersions& versions = said.versions;
    const BridgePeerProfile& profile = said.profile;
    QJsonObject hello{
        {QStringLiteral("type"), QStringLiteral("hello")},
        {QStringLiteral("token"), token},
        {QStringLiteral("protocol"), protocol},
    };
    if (!versions.extension.isEmpty()) {
        hello.insert(QStringLiteral("extension_version"), versions.extension);
    }
    if (!versions.installed.isEmpty()) {
        hello.insert(QStringLiteral("relay_version"), versions.installed);
    }
    if (!profile.name.isEmpty()) {
        hello.insert(QStringLiteral("profile_name"), profile.name);
    }
    if (!profile.email.isEmpty()) {
        hello.insert(QStringLiteral("profile_email"), profile.email);
    }
    if (!relayWritePipeFrame(pipe, hello)) {
        setError(error, QStringLiteral("Failed to send the bridge hello."));
        return false;
    }
    QJsonObject welcome;
    if (!relayReadPipeFrame(pipe, &welcome)) {
        setError(error, QStringLiteral("Bridge server closed before welcoming the relay."));
        return false;
    }
    if (welcome.value(QStringLiteral("type")).toString() != QLatin1String("welcome")) {
        setError(error,
                 QStringLiteral("Bridge server refused the relay: %1")
                     .arg(welcome.value(QStringLiteral("error")).toString()));
        return false;
    }
    // The welcome must confirm the SAME protocol version we offered, or the two
    // sides would pump frames under a version skew. Fail closed on a missing or
    // mismatched protocol value rather than trusting any frame whose type happens
    // to be "welcome".
    if (welcome.value(QStringLiteral("protocol")).toInt(-1) != protocol) {
        setError(error,
                 QStringLiteral("Bridge protocol mismatch: relay offered %1, server welcomed %2")
                     .arg(protocol)
                     .arg(welcome.value(QStringLiteral("protocol")).toInt(-1)));
        return false;
    }
    if (server_version != nullptr) {
        *server_version = bridgeVersionOrEmpty(welcome.value(QStringLiteral("version")));
    }
    return true;
}

bool relayFrameIsProgress(const QJsonObject& frame) {
    return frame.value(QStringLiteral("type")).toString() == QLatin1String("progress");
}

bool readBrowserReplyPastProgress(const BrowserReadFn& browser_read,
                                  RelayProgressQueue* progress,
                                  QJsonObject* reply) {
    for (;;) {
        QJsonObject frame;
        if (!browser_read(&frame)) {
            return false;
        }
        if (!relayFrameIsProgress(frame)) {
            *reply = std::move(frame);
            return true;
        }
        const std::scoped_lock lock(progress->m_mutex);
        if (++progress->m_seen > kMaxProgressFramesPerExchange) {
            return false;
        }
        progress->m_frames.push_back(frame);
    }
}

bool drainProgressToPipe(NativeIpcHandle pipe, RelayProgressQueue* progress) {
    std::vector<QJsonObject> beats;
    {
        // Taken under the lock and written outside it: a pipe write can block, and
        // holding the lock across one would stall the thread reading the reply.
        const std::scoped_lock lock(progress->m_mutex);
        beats.swap(progress->m_frames);
    }
    // all_of stops at the first false, so this is the loop it replaces: oldest
    // beat first, and the first write the pipe refuses ends the drain.
    return std::ranges::all_of(std::as_const(beats), [pipe](const QJsonObject& beat) {
        return relayWritePipeFrame(pipe, beat);
    });
}

bool relayPumpOnce(NativeIpcHandle pipe,
                   const BrowserReadFn& browser_read,
                   const BrowserWriteFn& browser_write,
                   std::chrono::milliseconds cancel_poll) {
    QJsonObject command;
    if (!relayReadPipeFrame(pipe, &command)) {
        return false;  // the server (MCP process) closed the pipe
    }
    if (!browser_write(command)) {
        return false;  // Chrome closed the extension port
    }
    QJsonObject reply;
    if (!awaitBrowserReply(pipe, browser_read, browser_write, &reply, cancel_poll)) {
        return false;  // the extension/Chrome went away, or the server abandoned
                       // the exchange
    }
    return relayWritePipeFrame(pipe,
                               reply);  // false if the server reset the connection
}

void watchForBrowserExit() {
    std::thread([] {
        const NativeIpcHandle input = browserStdInHandle();
        BrowserExitConfirmation confirmation;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kBrowserPresencePollMs));
            if (confirmation.observe(browserInputClosed(input))) {
                // Flush what is already buffered, then leave without unwinding: the
                // pump thread may be mid-write on the pipe, and running static
                // destructors underneath it is the one way this could turn a clean
                // exit into a crash. The server sees its client drop, which is exactly
                // what happened.
                //
                // The flush is taken under the stdout lock so it cannot land inside a
                // frame another thread is writing, and the lock is never released --
                // nothing should start a frame on the way out. It is waited for only
                // briefly: a writer that holds it longer is wedged on a pipe nobody
                // reads, it has nothing worth flushing, and waiting on it would leave
                // this process holding the server's pipe.
                if (stdoutLock().try_lock_for(std::chrono::milliseconds(kExitFlushLockBudgetMs))) {
                    static_cast<void>(std::fflush(nullptr));
                }
                std::_Exit(0);
            }
        }
    }).detach();
}

namespace {

// The live servers' ids as the watcher reports them. A listing that fails
// reads as none; the rendezvous directory is fixed for the life of the
// process, so that is a failure the offer met too, and the set it reports
// matches the one already offered rather than flapping.
QStringList liveServerIds() {
    QString ignored;
    return rendezvousServerIds(liveRendezvousRecords(browserBridgeRendezvousRecords(&ignored)));
}

// Tell the extension it never answered the offer. An extension older than this
// relay treats the offer as an unknown frame type and never answers. The
// protocol version is never exchanged on this path, so the message has to carry
// the diagnosis itself.
void reportOfferUnanswered() {
    (void)writeStdoutFrame(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("bridge_unavailable")},
        {
            QStringLiteral("error"),
            QStringLiteral("The S.A.K. browser-control extension did not answer the "
                           "bridge offer within %1 ms. It is older than this "
                           "server; reload it from the managed install.")
                .arg(kRelayAttachTimeoutMs),
        },
    });
}

// Why no server was connected to, when connecting did not say itself: none was
// published, the extension named none, or the one it named is gone.
QString unconnectedRelayError(const QStringList& records, const QString& wanted) {
    if (records.isEmpty()) {
        return QStringLiteral(
            "No running S.A.K. assistant server has "
            "published a bridge record.");
    }
    if (wanted.isEmpty()) {
        return QStringLiteral(
            "Every running S.A.K. assistant server already "
            "has a connection from this extension; this port "
            "has none to attach to.");
    }
    return QStringLiteral(
               "The S.A.K. assistant server the extension "
               "asked for (%1) is no longer published.")
        .arg(wanted);
}

// Tell the app the extension answered, and which version of it: the record its
// status reads (browser_bridge_security.h, ExtensionSighting). Best effort -- a
// sighting that cannot be written costs the technician a status line, never the
// bridge. An extension too old to name its version has nothing to record.
void recordExtensionSeen(const QString& extension_version) {
    if (extension_version.isEmpty()) {
        return;
    }
    QString ignored;
    const QString directory = browserBridgeDirectory(&ignored);
    if (directory.isEmpty()) {
        return;
    }
    (void)writeExtensionSighting(
        QDir(directory).filePath(QString::fromLatin1(kExtensionSightingFileName)),
        {.extension_version = extension_version, .seen_at_ms = QDateTime::currentMSecsSinceEpoch()},
        &ignored);
}

// Announce the bridge to the extension, then pump frames between it and the
// server on @p pipe until either side closes. Closes @p pipe.
void pumpConnectedRelay(NativeIpcHandle pipe,
                        const QStringList& offered,
                        int protocol,
                        const QString& installed,
                        const QString& extension_version) {
    (void)writeStdoutFrame(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("bridge_ready")},
        {QStringLiteral("protocol"), protocol},
        {QStringLiteral("version"), installed},
    });
    const BrowserReadFn reader = [](QJsonObject* out) {
        return readStdinFrame(out);
    };
    const BrowserWriteFn writer = [](const QJsonObject& message) {
        return writeStdoutFrame(message);
    };
    // Started only now: before bridge_ready the extension is still choosing from
    // the offer, and a second list arriving then would be one more thing for it
    // to reconcile for nothing. It writes through the same writer as the pump,
    // so its frames take the same lock.
    //
    // The watcher's listing also keeps the sighting fresh, once a minute, on the
    // thread that already wakes every second for the listing.
    qint64 sighted_at = QDateTime::currentMSecsSinceEpoch();
    // cppcheck 2.22 reads a mutable lambda with no parameter list as this function returning.
    // NOLINTNEXTLINE(readability-redundant-lambda-parameter-list) ; cppcheck misparses it without
    const BridgeServerWatcher::ListFn list_live = [extension_version, sighted_at]() mutable {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - sighted_at >= kSightingRefreshMs) {
            recordExtensionSeen(extension_version);
            sighted_at = now;
        }
        return liveServerIds();
    };
    BridgeServerWatcher watcher(offered, list_live, writer);
    while (relayPumpOnce(pipe, reader, writer)) {
        // keep pumping until either side closes
    }
    // The pipe first: the watcher never touches it, and the server should get
    // its endpoint back even if joining the watcher has to wait out a write.
    closeNativeIpcHandle(pipe);
    watcher.stop();
}

}  // namespace

int runBrowserRelay() {
    // Armed before anything else. The pump is where an unnoticed Chrome is
    // fatal -- that read blocks forever -- but every earlier phase can strand a
    // process too, and there is no phase in which carrying on without a browser
    // is the right answer.
    watchForBrowserExit();
    QString token;
    int protocol = 0;
    QString error;
    // Records are per-server, so the relay does not compute one path: it lists
    // what is published and offers that list to the extension, which picks. The
    // relay speaks first on this hop -- as it already does with bridge_ready --
    // because the extension has no filesystem access and so has no pid to name
    // until it is told one.
    //
    // Only servers that are still running. A crashed server's record stays on
    // disk until another server starts and sweeps it, and the extension picks
    // from this list without any way to tell the dead from the living.
    const QStringList records = liveRendezvousRecords(browserBridgeRendezvousRecords(&error));
    const QStringList offered = rendezvousServerIds(records);
    (void)writeStdoutFrame(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("bridge_offers")},
        {QStringLiteral("protocol"), kBrowserBridgeProtocol},
        {QStringLiteral("servers"), QJsonArray::fromStringList(offered)},
    });

    QString wanted;
    QString extension_version;
    BridgePeerProfile profile;
    if (!awaitAttachSession(kRelayAttachTimeoutMs, &wanted, &extension_version, &profile)) {
        reportOfferUnanswered();
        return 0;
    }
    recordExtensionSeen(extension_version);

    const QString chosen = selectRendezvousRecord(records, wanted);
    NativeIpcHandle pipe = kInvalidNativeIpcHandle;
    if (!chosen.isEmpty()) {
        pipe = relayConnect(chosen, &token, &protocol, &error);
    }
    if (!nativeIpcHandleIsValid(pipe) && error.isEmpty()) {
        error = unconnectedRelayError(records, wanted);
    }
    // This relay is the program Chrome starts from the installed copy, so its
    // version is the installed version: the server compares it with its own and
    // with the extension's, and the extension with its manifest.
    const QString installed = QString::fromLatin1(kBrowserExtensionVersion);
    if (!nativeIpcHandleIsValid(pipe) ||
        !relayHandshake(pipe,
                        {
                            .token = token,
                            .protocol = protocol,
                            .versions = {.extension = extension_version, .installed = installed},
                            .profile = profile,
                        },
                        &error)) {
        // Tell the extension the bridge is down so it can surface it, then exit
        // cleanly; Chrome relaunches the host on the next port connection.
        (void)writeStdoutFrame(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("bridge_unavailable")},
            {QStringLiteral("error"), error},
        });
        closeNativeIpcHandle(pipe);
        return 0;
    }
    pumpConnectedRelay(pipe, offered, protocol, installed, extension_version);
    return 0;
}

}  // namespace sak::win32mcp
