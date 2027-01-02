// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file port_scanner.cpp
/// @brief TCP connect scanning with service fingerprinting

#include "sak/port_scanner.h"

#include "sak/hosted_job_thread.h"

#include <QElapsedTimer>
#include <QSet>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <array>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace sak {

namespace {
constexpr int kBannerGrabTimeout = netdiag::kBannerGrabTimeoutMs;
constexpr int kBannerMaxRead = netdiag::kBannerMaxBytes;
constexpr int kMaxScanConcurrency = 256;  // upper bound on ports probed at once
// A per-connect timeout must be a positive, bounded QTimer interval: a value <= 0 makes
// the connect timer never fire (so a filtered host hangs runTcpProbe's wait forever) and
// INT_MAX would block a probe for ~25 days. Clamp the untrusted config value fail-closed.
constexpr int kMinPortScanTimeoutMs = 1;
constexpr int kMaxPortScanTimeoutMs = 60'000;
// Grace beyond a probe's own connect+banner timeouts before its wait gives up; only a thread
// that never started or a loop that never ran can consume it (matches the ai-client semaphore
// grace). Kept generous so no normal probe is ever cut short.
constexpr int kProbeThreadStartGraceMs = 30'000;
// A real hostname is <= 253 bytes and an IPv6 literal ~45; reject anything longer rather
// than hand an unbounded string to connectToHost / the HTTP Host header.
constexpr int kMaxTargetLength = 255;
constexpr auto kHttpHeadProbe = "HEAD / HTTP/1.0\r\nHost: ";
constexpr auto kHttpHeaderTerminator = "\r\n\r\n";

struct TcpProbeResult {
    bool connected{false};
    bool timed_out{false};
    QString error_message;
    /// The socket error enum, so callers classify (e.g. connection-refused) via the
    /// stable value rather than the localized errorString() text.
    QAbstractSocket::SocketError socket_error{QAbstractSocket::UnknownSocketError};
    QByteArray banner;
    double response_time_ms{0.0};
};

struct TcpProbeSettings {
    QString target;
    int banner_timeout_ms{0};
    bool grab_banner{false};
};

/// One probe's state, shared by the caller waiting in runTcpProbe() and the probe's thread. The
/// caller reads `result` only after the probe called `done`.
struct TcpProbeContext {
    explicit TcpProbeContext(TcpProbeSettings probe_settings)
        : target(std::move(probe_settings.target))
        , banner_timeout_ms(probe_settings.banner_timeout_ms)
        , grab_banner(probe_settings.grab_banner) {}

    TcpProbeResult result;
    std::optional<HostedJobDone> done;
    QString target;
    int banner_timeout_ms{0};
    bool grab_banner{false};
    QObject* owner{nullptr};
    QTcpSocket* socket{nullptr};
    QTimer* connect_timer{nullptr};
    QTimer* banner_timer{nullptr};
    QTimer* probe_timer{nullptr};
    QElapsedTimer elapsed;
    bool finished{false};
    bool probe_sent{false};
};

using TcpProbeContextPtr = std::shared_ptr<TcpProbeContext>;

void finishTcpProbe(const TcpProbeContextPtr& probe) {
    if (probe->finished) {
        return;
    }
    probe->finished = true;
    // An open port's response time is set when it connects. Taking it again here added the banner
    // wait, up to twice two seconds, and showed 4017 ms against a 3000 ms timeout.
    if (!probe->result.connected) {
        probe->result.response_time_ms = static_cast<int>(probe->elapsed.elapsed());
    }
    probe->socket->disconnectFromHost();
    probe->socket->deleteLater();
    probe->owner->deleteLater();
    if (probe->done) {  // set when the probe starts, before any of its signals can arrive
        (*probe->done)();
    }
}

void sendHttpBannerProbe(const TcpProbeContextPtr& probe) {
    if (probe->probe_sent) {
        return;
    }
    probe->probe_sent = true;
    QByteArray request{kHttpHeadProbe};
    request += probe->target.toLatin1();
    request += kHttpHeaderTerminator;
    probe->socket->write(request);
    probe->socket->flush();
    probe->banner_timer->start(probe->banner_timeout_ms);
}

void connectTcpProbeTimers(const TcpProbeContextPtr& probe) {
    QObject::connect(probe->connect_timer, &QTimer::timeout, probe->owner, [probe]() {
        probe->result.timed_out = true;
        probe->result.error_message = QStringLiteral("Connection timed out");
        probe->socket->abort();
        finishTcpProbe(probe);
    });
    QObject::connect(probe->banner_timer, &QTimer::timeout, probe->owner, [probe]() {
        finishTcpProbe(probe);
    });
    QObject::connect(probe->probe_timer, &QTimer::timeout, probe->owner, [probe]() {
        sendHttpBannerProbe(probe);
    });
}

void connectTcpProbeSocket(const TcpProbeContextPtr& probe) {
    QObject::connect(probe->socket, &QTcpSocket::connected, probe->owner, [probe]() {
        probe->connect_timer->stop();
        probe->result.connected = true;
        probe->result.response_time_ms = static_cast<int>(probe->elapsed.elapsed());
        if (!probe->grab_banner) {
            finishTcpProbe(probe);
            return;
        }
        probe->probe_timer->start(probe->banner_timeout_ms);
    });
    QObject::connect(probe->socket, &QTcpSocket::readyRead, probe->owner, [probe]() {
        probe->result.banner += probe->socket->read(kBannerMaxRead);
        finishTcpProbe(probe);
    });
    QObject::connect(probe->socket, &QTcpSocket::disconnected, probe->owner, [probe]() {
        if (probe->result.connected) {
            finishTcpProbe(probe);
        }
    });
    QObject::connect(probe->socket,
                     &QTcpSocket::errorOccurred,
                     probe->owner,
                     [probe](QAbstractSocket::SocketError error) {
                         if (probe->finished || error == QAbstractSocket::RemoteHostClosedError) {
                             return;
                         }
                         probe->result.socket_error = error;
                         probe->result.error_message = probe->socket->errorString();
                         finishTcpProbe(probe);
                     });
}

void startTcpProbe(const TcpProbeContextPtr& probe, uint16_t port, int connectTimeoutMs) {
    probe->socket = new QTcpSocket(probe->owner);
    probe->connect_timer = new QTimer(probe->owner);
    probe->connect_timer->setSingleShot(true);
    probe->banner_timer = new QTimer(probe->owner);
    probe->banner_timer->setSingleShot(true);
    probe->probe_timer = new QTimer(probe->owner);
    probe->probe_timer->setSingleShot(true);
    connectTcpProbeTimers(probe);
    connectTcpProbeSocket(probe);

    probe->elapsed.start();
    probe->connect_timer->start(connectTimeoutMs);
    probe->socket->connectToHost(probe->target, port);
}

TcpProbeResult runTcpProbe(TcpProbeSettings settings,
                           uint16_t port,
                           int connectTimeoutMs,
                           const std::function<bool()>& cancelled) {
    const QString target = settings.target;
    const int banner_timeout_ms = settings.banner_timeout_ms;
    const auto probe = std::make_shared<TcpProbeContext>(std::move(settings));
    // On every normal path the probe calls done from its own connect/banner timers (the connect
    // timer's interval is clamped positive by the caller, so it always fires within
    // connectTimeoutMs). The budget, which already exceeds the probe's own timeouts, covers what
    // nothing else can: a thread that never started, or a loop that never delivers a timer.
    // Cancel ends the probe at once: quitting its loop deletes its socket and timers, and an
    // unfinished probe has no answer worth waiting for.
    const HostedJobEnd end = runHostedJob(
        [probe, port, connectTimeoutMs](QObject* context, const HostedJobDone& done) {
            probe->done = done;
            probe->owner = new QObject(context);
            startTcpProbe(probe, port, connectTimeoutMs);
        },
        probe,
        {
            .budget_ms = connectTimeoutMs + (2 * banner_timeout_ms) + kProbeThreadStartGraceMs,
            .should_cancel = cancelled,
            .request_stop = nullptr,
            .stop_grace_ms = 0,
            .what = QStringLiteral("Port probe of %1:%2").arg(target).arg(port),
            .gate = nullptr,
        });
    if (end == HostedJobEnd::Finished) {
        return probe->result;
    }
    TcpProbeResult abandoned;
    if (cancelled && cancelled()) {
        abandoned.error_message = QStringLiteral("Port scan canceled");
    } else {
        abandoned.timed_out = true;
        abandoned.error_message = QStringLiteral("Probe did not finish in time");
    }
    return abandoned;
}

/// A well-known TCP or UDP port and the service usually behind it.
struct KnownService {
    uint16_t port{0};
    const char* name{};
};

constexpr auto kKnownServices = std::to_array<KnownService>({
    {.port = 7, .name = "Echo"},
    {.port = 9, .name = "Discard"},
    {.port = 13, .name = "Daytime"},
    {.port = 20, .name = "FTP Data"},
    {.port = 21, .name = "FTP Control"},
    {.port = 22, .name = "SSH"},
    {.port = 23, .name = "Telnet"},
    {.port = 25, .name = "SMTP"},
    {.port = 37, .name = "Time"},
    {.port = 53, .name = "DNS"},
    {.port = 67, .name = "DHCP Server"},
    {.port = 68, .name = "DHCP Client"},
    {.port = 69, .name = "TFTP"},
    {.port = 79, .name = "Finger"},
    {.port = 80, .name = "HTTP"},
    {.port = 88, .name = "Kerberos"},
    {.port = 110, .name = "POP3"},
    {.port = 111, .name = "RPCbind"},
    {.port = 113, .name = "Ident"},
    {.port = 119, .name = "NNTP"},
    {.port = 123, .name = "NTP"},
    {.port = 135, .name = "MS-RPC"},
    {.port = 137, .name = "NetBIOS Name"},
    {.port = 138, .name = "NetBIOS Datagram"},
    {.port = 139, .name = "NetBIOS Session"},
    {.port = 143, .name = "IMAP"},
    {.port = 161, .name = "SNMP"},
    {.port = 162, .name = "SNMP Trap"},
    {.port = 179, .name = "BGP"},
    {.port = 389, .name = "LDAP"},
    {.port = 443, .name = "HTTPS"},
    {.port = 445, .name = "SMB"},
    {.port = 465, .name = "SMTPS"},
    {.port = 514, .name = "Syslog"},
    {.port = 515, .name = "LPD"},
    {.port = 543, .name = "Kerberos Login"},
    {.port = 544, .name = "Kerberos Shell"},
    {.port = 548, .name = "AFP"},
    {.port = 554, .name = "RTSP"},
    {.port = 587, .name = "SMTP Submission"},
    {.port = 631, .name = "IPP/CUPS"},
    {.port = 636, .name = "LDAPS"},
    {.port = 873, .name = "Rsync"},
    {.port = 993, .name = "IMAPS"},
    {.port = 995, .name = "POP3S"},
    {.port = 1080, .name = "SOCKS"},
    {.port = 1433, .name = "MS-SQL"},
    {.port = 1434, .name = "MS-SQL Browser"},
    {.port = 1521, .name = "Oracle DB"},
    {.port = 1723, .name = "PPTP"},
    {.port = 1883, .name = "MQTT"},
    {.port = 1900, .name = "SSDP/UPnP"},
    {.port = 2049, .name = "NFS"},
    {.port = 2082, .name = "cPanel"},
    {.port = 2083, .name = "cPanel SSL"},
    {.port = 2181, .name = "ZooKeeper"},
    {.port = 2375, .name = "Docker"},
    {.port = 2376, .name = "Docker TLS"},
    {.port = 3306, .name = "MySQL"},
    {.port = 3389, .name = "RDP"},
    {.port = 3690, .name = "SVN"},
    {.port = 4443, .name = "Pharos"},
    {.port = 5000, .name = "UPnP"},
    {.port = 5060, .name = "SIP"},
    {.port = 5061, .name = "SIP TLS"},
    {.port = 5201, .name = "iPerf3"},
    {.port = 5222, .name = "XMPP Client"},
    {.port = 5269, .name = "XMPP Server"},
    {.port = 5353, .name = "mDNS"},
    {.port = 5432, .name = "PostgreSQL"},
    {.port = 5631, .name = "pcAnywhere"},
    {.port = 5672, .name = "AMQP"},
    {.port = 5900, .name = "VNC"},
    {.port = 5901, .name = "VNC :1"},
    {.port = 5938, .name = "TeamViewer"},
    {.port = 6379, .name = "Redis"},
    {.port = 6443, .name = "Kubernetes API"},
    {.port = 6667, .name = "IRC"},
    {.port = 6697, .name = "IRC SSL"},
    {.port = 7070, .name = "RealServer"},
    {.port = 8000, .name = "HTTP Alt"},
    {.port = 8008, .name = "HTTP Alt"},
    {.port = 8080, .name = "HTTP Proxy"},
    {.port = 8081, .name = "HTTP Proxy"},
    {.port = 8291, .name = "WinBox"},
    {.port = 8443, .name = "HTTPS Alt"},
    {.port = 8883, .name = "MQTT SSL"},
    {.port = 8888, .name = "HTTP Alt"},
    {.port = 9090, .name = "Web Console"},
    {.port = 9100, .name = "JetDirect"},
    {.port = 9200, .name = "Elasticsearch"},
    {.port = 9418, .name = "Git"},
    {.port = 9999, .name = "ABYSS"},
    {.port = 10'000, .name = "Webmin"},
    {.port = 11'211, .name = "Memcached"},
    {.port = 27'017, .name = "MongoDB"},
    {.port = 27'018, .name = "MongoDB Shard"},
    {.port = 28'017, .name = "MongoDB Web"},
});
}  // namespace

PortScanner::PortScanner(QObject* parent) : QObject(parent) {}

void PortScanner::cancel() {
    m_cancelled.store(true);
}

namespace {
// Code units below this are C0 control characters (U+0000..U+001F); 0x7F is DEL.
// Either in a scan target would inject headers, so both are rejected.
constexpr int kFirstNonControlCodeUnit = 0x20;
constexpr int kDeleteControlChar = 0x7F;

// Validate the untrusted scan target, returning the human-readable rejection reason and an
// empty string when the target is safe to hand to connectToHost / the HTTP Host header.
QString validateScanTarget(const QString& target) {
    if (target.isEmpty()) {
        return QStringLiteral("Target cannot be empty");
    }
    if (target.size() > kMaxTargetLength) {
        return QStringLiteral("Target is too long");
    }
    // The target is echoed verbatim into the HTTP banner-probe Host header and handed to
    // connectToHost. A control character (CR/LF/NUL/...) in an attacker- or AI-supplied
    // target would inject additional request headers; a real hostname or IP contains none,
    // so reject the whole request rather than sanitize-and-send.
    for (const QChar ch : target) {
        if (ch.unicode() < kFirstNonControlCodeUnit || ch.unicode() == kDeleteControlChar) {
            return QStringLiteral("Target contains invalid control characters");
        }
    }
    return {};
}

// Build the port set: explicit ports plus any range, de-duplicated with the invalid
// port 0 dropped. A hostile ScanConfig can carry a huge duplicate-heavy ports vector;
// the QSet bounds the real work to at most the 65535 valid TCP ports (fail closed
// against amplification) while keeping membership checks O(1) rather than O(n^2).
QVector<uint16_t> collectScanPorts(const PortScanner::ScanConfig& config) {
    QVector<uint16_t> ports;
    QSet<uint16_t> seen;
    // Reserve for the unique-port ceiling, never the (possibly huge) input count, so a
    // duplicate-heavy vector cannot drive a large hash pre-allocation.
    constexpr qsizetype kMaxUniquePorts = 65'536;
    seen.reserve(std::min<qsizetype>(config.ports.size(), kMaxUniquePorts));
    for (const uint16_t port : config.ports) {
        if (port != 0 && !seen.contains(port)) {
            seen.insert(port);
            ports.append(port);
        }
    }
    if (config.portRangeStart > 0 && config.portRangeEnd >= config.portRangeStart) {
        for (uint32_t p = config.portRangeStart; p <= config.portRangeEnd; ++p) {
            const auto port = static_cast<uint16_t>(p);
            if (!seen.contains(port)) {
                seen.insert(port);
                ports.append(port);
            }
        }
    }
    return ports;
}
}  // namespace

void PortScanner::scan(const ScanConfig& config) {
    m_cancelled.store(false);

    const QString targetError = validateScanTarget(config.target);
    if (!targetError.isEmpty()) {
        Q_EMIT errorOccurred(targetError);
        Q_EMIT scanComplete({});
        return;
    }

    const QVector<uint16_t> ports = collectScanPorts(config);
    if (ports.isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("No ports specified for scanning"));
        Q_EMIT scanComplete({});
        return;
    }

    Q_EMIT scanStarted(config.target, static_cast<int>(ports.size()));

    const QVector<PortScanResult> results = scanPortsConcurrently(config, ports);

    Q_EMIT scanComplete(results);
}

QVector<PortScanResult> PortScanner::scanPortsConcurrently(const ScanConfig& config,
                                                           const QVector<uint16_t>& ports) {
    // Honor maxConcurrent: probe up to `concurrency` ports at once (each scanPort runs
    // its own short-lived probe thread) instead of the previous strictly-serial loop.
    // Ports are processed in batches and every batch is fully joined before the next, so
    // the signals below are emitted from THIS thread in a stable, bounded order.
    const int concurrency = std::clamp(config.maxConcurrent, 1, kMaxScanConcurrency);
    QVector<PortScanResult> results;
    results.reserve(ports.size());

    int scanned = 0;
    for (int start = 0; start < ports.size() && !m_cancelled.load(); start += concurrency) {
        const int end = std::min(start + concurrency, static_cast<int>(ports.size()));

        std::vector<std::future<PortScanResult>> batch;
        batch.reserve(static_cast<size_t>(end - start));
        for (int i = start; i < end; ++i) {
            const uint16_t port = ports[i];
            try {
                batch.push_back(std::async(std::launch::async, [this, &config, port]() {
                    return scanPort(config.target, port, config.timeoutMs, config.grabBanners);
                }));
            } catch (const std::system_error&) {
                // Thread creation failed under load. std::async is the only throw source
                // here (scanPort itself fails closed via runTcpProbe's bounded wait), so
                // degrade to a deferred task that runs synchronously at get() time rather
                // than let the exception escape and terminate the scan thread.
                batch.push_back(std::async(std::launch::deferred, [this, &config, port]() {
                    return scanPort(config.target, port, config.timeoutMs, config.grabBanners);
                }));
            }
        }

        for (auto& fut : batch) {
            const PortScanResult result = fut.get();
            results.append(result);
            ++scanned;
            Q_EMIT portScanned(result);
            Q_EMIT scanProgress(scanned, static_cast<int>(ports.size()));
        }
    }

    return results;
}

PortScanResult PortScanner::scanPort(const QString& target,
                                     uint16_t port,
                                     int timeoutMs,
                                     bool grabBanner) {
    PortScanResult result;
    result.target = target;
    result.port = port;
    result.scanTimestamp = QDateTime::currentDateTime();

    // Clamp the untrusted per-connect timeout to a positive, bounded QTimer interval so the
    // connect timer always fires (no infinite wait) and cannot block for weeks.
    const int connectTimeoutMs =
        std::clamp(timeoutMs, kMinPortScanTimeoutMs, kMaxPortScanTimeoutMs);
    const TcpProbeResult probe = runTcpProbe(
        {.target = target, .banner_timeout_ms = kBannerGrabTimeout, .grab_banner = grabBanner},
        port,
        connectTimeoutMs,
        [this] { return m_cancelled.load(); });

    result.responseTimeMs = probe.response_time_ms;

    if (probe.connected) {
        result.state = PortScanResult::State::Open;
        result.serviceName = getServiceName(port);

        if (grabBanner) {
            result.banner = QString::fromUtf8(probe.banner).trimmed();
            result.banner.remove(QLatin1Char('\0'));
        }
    } else if (probe.socket_error == QAbstractSocket::ConnectionRefusedError) {
        // Classify via the stable socket-error enum, not the localized "refused" text,
        // so closed ports are detected on non-English Windows too.
        result.state = PortScanResult::State::Closed;
    } else if (probe.timed_out) {
        result.state = PortScanResult::State::Filtered;
    } else {
        result.state = PortScanResult::State::Error;
        result.errorMessage = probe.error_message;
    }

    return result;
}

QVector<PortPreset> PortScanner::getPresets() {
    static const QVector<PortPreset> kPortPresets{
        {.name = QStringLiteral("Common Services"),
         .ports = {20,  21,  22,  23,  25,  53,   80,   110,  115,  135, 139,
                   143, 443, 445, 993, 995, 1723, 3306, 3389, 5900, 8080}},
        {
            .name = QStringLiteral("Web Servers"),
            .ports = {80, 443, 8080, 8443, 8000, 8888, 9000, 9090},
        },
        {.name = QStringLiteral("Database"), .ports = {1433, 1521, 3306, 5432, 6379, 27'017, 9200}},
        {.name = QStringLiteral("File Sharing"),
         .ports = {20, 21, 22, 69, 111, 137, 138, 139, 445, 873, 2049}},
        {.name = QStringLiteral("Email"), .ports = {25, 110, 143, 465, 587, 993, 995}},
        {.name = QStringLiteral("Remote Access"), .ports = {22, 23, 3389, 5900, 5901, 5938, 8291}},
        {.name = QStringLiteral("Top 100"),
         .ports = {7,    9,    13,   21,   22,   23,     25,     26,     37,     53,    79,
                   80,   81,   88,   106,  110,  111,    113,    119,    135,    139,   143,
                   144,  179,  199,  389,  427,  443,    444,    445,    465,    513,   514,
                   515,  543,  544,  548,  554,  587,    631,    646,    873,    990,   993,
                   995,  1025, 1026, 1027, 1028, 1029,   1110,   1433,   1720,   1723,  1755,
                   1900, 2000, 2001, 2049, 2121, 2717,   3000,   3128,   3306,   3389,  3986,
                   4899, 5000, 5009, 5051, 5060, 5101,   5190,   5357,   5432,   5631,  5666,
                   5800, 5900, 5901, 6000, 6001, 6646,   7070,   8000,   8008,   8009,  8080,
                   8081, 8443, 8888, 9100, 9999, 10'000, 32'768, 49'152, 49'153, 49'154}},
    };
    return kPortPresets;
}

QString PortScanner::getServiceName(uint16_t port) {
    const auto& db = serviceDatabase();
    auto it = db.find(port);
    if (it != db.end()) {
        return it.value();
    }
    return {};
}

const QHash<uint16_t, QString>& PortScanner::serviceDatabase() {
    static const QHash<uint16_t, QString> kServiceDatabase = [] {
        QHash<uint16_t, QString> database;
        database.reserve(std::ssize(kKnownServices));
        for (const KnownService& service : kKnownServices) {
            database.insert(service.port, QString::fromLatin1(service.name));
        }
        return database;
    }();
    return kServiceDatabase;
}

}  // namespace sak
