// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file connectivity_tester.cpp
/// @brief Ping, Traceroute, MTR via Windows ICMP API

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// clang-format off
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>
// clang-format on
#include "sak/connectivity_tester.h"

#include <QThread>
#include <QUrl>
#include <QVariant>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numeric>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace {

constexpr int kFillByte = 0x41;     // 'A'
constexpr int kReplyExtraSize = 8;  // Extra bytes for ICMP_ECHO_REPLY

constexpr double kFullPercent = 100.0;
constexpr WORD kWinsockMajorVersion = 2;
constexpr WORD kWinsockMinorVersion = 2;

// Dynamic-property key holding a non-zero WSAStartup error code. Stored as a per-instance dynamic
// property (the header is not modified) so the destructor can skip an unbalanced WSACleanup and
// operations can fail closed with the real Winsock error instead of a misleading resolve failure.
constexpr const char* kWsaInitErrorProperty = "sak_wsaInitError";

void updateHopStats(sak::MtrHopStats& stats,
                    const sak::PingReply& reply,
                    int ttl,
                    int& max_discovered) {
    stats.sent++;

    const bool got_response = reply.success || reply.errorMessage == QStringLiteral("TTL expired");
    if (got_response) {
        stats.received++;
        stats.ipAddress = reply.replyFrom;
        stats.lastRttMs = reply.rttMs;
        stats.bestRttMs = std::min(stats.bestRttMs, reply.rttMs);
        stats.worstRttMs = std::max(stats.worstRttMs, reply.rttMs);
        stats.avgRttMs += (reply.rttMs - stats.avgRttMs) / static_cast<double>(stats.received);
        max_discovered = std::max(max_discovered, ttl);
    }

    stats.lossPercent =
        (stats.sent > 0)
            ? (1.0 - (static_cast<double>(stats.received) / static_cast<double>(stats.sent))) *
                  kFullPercent
            : 0.0;
}

}  // namespace

namespace sak {

namespace {
void computePingStats(PingResult& result, const QVector<double>& rtts) {
    result.lost = result.sent - result.received;
    result.lossPercent =
        (result.sent > 0) ? (static_cast<double>(result.lost) / result.sent) * kFullPercent : 0.0;

    if (rtts.isEmpty()) {
        return;
    }

    result.minRtt = *std::ranges::min_element(rtts);
    result.maxRtt = *std::ranges::max_element(rtts);
    result.avgRtt = std::accumulate(rtts.begin(), rtts.end(), 0.0) /
                    static_cast<double>(rtts.size());

    // Jitter = standard deviation of RTT
    if (rtts.size() <= 1) {
        return;
    }

    double sum_sq_diff = 0.0;
    for (const double rtt : rtts) {
        const double diff = rtt - result.avgRtt;
        sum_sq_diff += diff * diff;
    }
    result.jitter = std::sqrt(sum_sq_diff / static_cast<double>(rtts.size() - 1));
}

QString ipv4AddressToString(IPAddr address) {
    IN_ADDR reply_addr;
    reply_addr.S_un.S_addr = address;
    std::array<char, INET_ADDRSTRLEN> ip_buf{};
    inet_ntop(AF_INET, &reply_addr, ip_buf.data(), sizeof(ip_buf));
    return QString::fromLatin1(ip_buf.data());
}

bool isTtlExpiredStatus(ULONG status) {
    return status == IP_TTL_EXPIRED_TRANSIT || status == IP_TTL_EXPIRED_REASSEM;
}

void applySuccessfulEcho(PingReply& reply, const ICMP_ECHO_REPLY& echo_reply) {
    reply.success = true;
    reply.rttMs = static_cast<double>(echo_reply.RoundTripTime);
    reply.ttl = static_cast<int>(echo_reply.Options.Ttl);
    reply.replyFrom = ipv4AddressToString(echo_reply.Address);
}

void applyTtlExpiredEcho(PingReply& reply, const ICMP_ECHO_REPLY& echo_reply) {
    reply.success = false;
    reply.rttMs = static_cast<double>(echo_reply.RoundTripTime);
    reply.replyFrom = ipv4AddressToString(echo_reply.Address);
    reply.errorMessage = QStringLiteral("TTL expired");
}

// Translate a completed IcmpSendEcho into a PingReply. A zero num_replies is ambiguous -- a real
// timeout or a local API failure -- so the already-captured send_error, not the zero itself,
// decides which is reported.
void settleEchoOutcome(PingReply& reply,
                       const char* reply_buffer,
                       DWORD num_replies,
                       DWORD send_error,
                       double elapsed_ms) {
    if (num_replies > 0) {
        const auto* echo_reply = reinterpret_cast<const ICMP_ECHO_REPLY*>(reply_buffer);

        if (echo_reply->Status == IP_SUCCESS) {
            applySuccessfulEcho(reply, *echo_reply);
        } else if (isTtlExpiredStatus(echo_reply->Status)) {
            applyTtlExpiredEcho(reply, *echo_reply);
        } else {
            reply.success = false;
            reply.errorMessage = QStringLiteral("ICMP error status %1").arg(echo_reply->Status);
        }
    } else {
        reply.success = false;
        reply.rttMs = elapsed_ms;
        // A genuine timeout keeps its "Request timed out" label (probeHop/updateHopStats do not
        // key on it, only on "TTL expired"); any other zero-return is a real API failure and is
        // surfaced as such instead of being falsified as a timeout.
        reply.errorMessage = (send_error == IP_REQ_TIMED_OUT || send_error == 0)
                                 ? QStringLiteral("Request timed out")
                                 : QStringLiteral("ICMP echo failed (error %1)").arg(send_error);
    }
}

[[nodiscard]] QVector<MtrHopStats> initHopStats(int maxHops) {
    QVector<MtrHopStats> hopStats(maxHops);
    for (int i = 0; i < maxHops; ++i) {
        hopStats[i].hopNumber = i + 1;
        hopStats[i].bestRttMs = std::numeric_limits<double>::max();
        hopStats[i].worstRttMs = 0.0;
    }
    return hopStats;
}

[[nodiscard]] QVector<MtrHopStats> visibleHopStats(const QVector<MtrHopStats>& hopStats,
                                                   int maxDiscoveredHop) {
    QVector<MtrHopStats> visibleHops;
    const int hop_count = static_cast<int>(hopStats.size());
    const int limit = std::min(maxDiscoveredHop, hop_count);
    for (int i = 0; i < limit; ++i) {
        visibleHops.append(hopStats[i]);
    }
    return visibleHops;
}

void finalizeHopStats(QVector<MtrHopStats>& hopStats) {
    for (auto& stats : hopStats) {
        if (stats.received > 1) {
            stats.jitterMs = stats.worstRttMs - stats.bestRttMs;
        }
        if (stats.bestRttMs == std::numeric_limits<double>::max()) {
            stats.bestRttMs = 0.0;
        }
    }
}

void populateMtrResult(MtrResult& result,
                       const QVector<MtrHopStats>& hopStats,
                       int maxDiscoveredHop,
                       int completed_cycles) {
    result.hops.clear();
    const int hop_count = static_cast<int>(hopStats.size());
    const int limit = std::min(maxDiscoveredHop, hop_count);
    for (int i = 0; i < limit; ++i) {
        result.hops.append(hopStats[i]);
    }
    // Report cycles that actually completed, independent of hop responsiveness: a run in which no
    // hop ever replies still executed its cycles, so an empty hop list must not zero the count.
    result.totalCycles = completed_cycles;
}
}  // namespace

ConnectivityTester::ConnectivityTester(QObject* parent) : QObject(parent) {
    WSADATA wsa_data{};
    // WSAStartup returns the error code directly (it does not set the last-error). Record a
    // failure so operations fail closed with the true cause and the destructor skips cleanup.
    const int wsa_status = WSAStartup(MAKEWORD(kWinsockMajorVersion, kWinsockMinorVersion),
                                      &wsa_data);
    if (wsa_status != 0) {
        setProperty(kWsaInitErrorProperty, wsa_status);
    }
}

ConnectivityTester::~ConnectivityTester() {
    // Only balance a successful WSAStartup; calling WSACleanup after a failed init is incorrect.
    if (property(kWsaInitErrorProperty).toInt() == 0) {
        WSACleanup();
    }
}

void ConnectivityTester::cancel() {
    m_cancelled.store(true);
}

QString ConnectivityTester::resolveTargetIpOrEmitError(const QString& target,
                                                       const QString& operation) {
    if (const int wsa_error = property(kWsaInitErrorProperty).toInt(); wsa_error != 0) {
        Q_EMIT errorOccurred(
            QStringLiteral("%1 unavailable: Winsock initialization failed (error %2)")
                .arg(operation)
                .arg(wsa_error));
        return {};
    }

    QString trimmed = target.trimmed();
    if (trimmed.isEmpty()) {
        Q_EMIT errorOccurred(QStringLiteral("%1 target cannot be empty").arg(operation));
        return {};
    }

    QString target_ip = resolveHostname(trimmed);
    if (!target_ip.isEmpty()) {
        return target_ip;
    }

    IN_ADDR test_addr{};
    if (inet_pton(AF_INET, trimmed.toLatin1().constData(), &test_addr) == 1) {
        return trimmed;
    }

    Q_EMIT errorOccurred(QStringLiteral("Could not resolve hostname: %1").arg(trimmed));
    return {};
}

QString ConnectivityTester::resolveHostname(const QString& hostname) {
    // Sole caller resolveTargetIpOrEmitError() returns early when the trimmed target is empty.
    Q_ASSERT(!hostname.isEmpty());
    // -- Normalize user input -------------------------------------------
    // Users often paste full URLs ("https://example.com/path") or include
    // a port ("example.com:443").  Strip everything down to the bare host
    // so that getaddrinfo receives a resolvable name.
    QString host = hostname.trimmed();

    // Strip URL scheme (http://, https://, ftp://, etc.)
    if (host.contains(QStringLiteral("://"))) {
        const QUrl url(host);
        // Reject a malformed URL rather than hand-stripping the scheme: a bad URL is untrusted
        // input, and getaddrinfo below already fails closed for anything left unresolvable.
        if (!url.isValid() || url.host().isEmpty()) {
            return {};
        }
        host = url.host();
    }

    // Strip path, query, and fragment (anything after the host)
    const int slash_pos = static_cast<int>(host.indexOf(QLatin1Char('/')));
    if (slash_pos > 0) {
        host = host.left(slash_pos);
    }

    // Strip port suffix (e.g. "example.com:443")
    const int colon_pos = static_cast<int>(host.lastIndexOf(QLatin1Char(':')));
    if (colon_pos > 0) {
        const auto mayb_port = host.mid(colon_pos + 1);
        bool is_port = false;
        mayb_port.toUShort(&is_port);
        if (is_port) {
            host = host.left(colon_pos);
        }
    }

    host = host.trimmed();
    if (host.isEmpty()) {
        return {};
    }

    // -- DNS resolution -------------------------------------------------
    struct addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo* result = nullptr;
    const auto host_utf8 = host.toUtf8();
    if (getaddrinfo(host_utf8.constData(), nullptr, &hints, &result) != 0) {
        return {};
    }

    QString ip;
    if (result != nullptr) {
        auto* sa = reinterpret_cast<sockaddr_in*>(result->ai_addr);
        std::array<char, INET_ADDRSTRLEN> ip_buf{};
        inet_ntop(AF_INET, &sa->sin_addr, ip_buf.data(), sizeof(ip_buf));
        ip = QString::fromLatin1(ip_buf.data());
    }
    freeaddrinfo(result);
    return ip;
}

QString ConnectivityTester::reverseResolve(const QString& ip) {
    struct sockaddr_in sa{};
    sa.sin_family = AF_INET;
    inet_pton(AF_INET, ip.toLatin1().constData(), &sa.sin_addr);

    std::array<char, NI_MAXHOST> host{};
    if (getnameinfo(reinterpret_cast<sockaddr*>(&sa),
                    sizeof(sa),
                    host.data(),
                    sizeof(host),
                    nullptr,
                    0,
                    0) == 0) {
        QString result = QString::fromUtf8(host.data());
        if (result != ip) {
            return result;
        }
    }
    return {};
}

PingReply ConnectivityTester::sendIcmpEcho(const QString& target_ip,
                                           int timeoutMs,
                                           int packetSize,
                                           int ttl) {
    PingReply reply;
    reply.success = false;

    HANDLE h_icmp = IcmpCreateFile();
    if (h_icmp == INVALID_HANDLE_VALUE) {
        // Fail closed with the real cause: a discarded GetLastError would leave a local API
        // failure indistinguishable from a network timeout downstream.
        reply.errorMessage =
            QStringLiteral("Failed to create ICMP handle (error %1)").arg(GetLastError());
        return reply;
    }

    // Resolve target IP
    IN_ADDR dest_addr{};
    if (inet_pton(AF_INET, target_ip.toLatin1().constData(), &dest_addr) != 1) {
        IcmpCloseHandle(h_icmp);
        reply.errorMessage = QStringLiteral("Invalid IP address: ") + target_ip;
        return reply;
    }

    // Options with TTL
    IP_OPTION_INFORMATION options{};
    options.Ttl = static_cast<UCHAR>(ttl);

    // Send buffer
    const auto sendSize = static_cast<size_t>(std::max(packetSize, 1));
    std::vector<char> send_data(sendSize, static_cast<char>(kFillByte));

    // Reply buffer
    const DWORD replySize = static_cast<DWORD>(sizeof(ICMP_ECHO_REPLY)) +
                            static_cast<DWORD>(sendSize) + kReplyExtraSize;
    std::vector<char> reply_buffer(replySize);

    const auto start = std::chrono::high_resolution_clock::now();

    const DWORD num_replies = IcmpSendEcho(h_icmp,
                                           dest_addr.S_un.S_addr,
                                           send_data.data(),
                                           static_cast<WORD>(sendSize),
                                           &options,
                                           reply_buffer.data(),
                                           replySize,
                                           static_cast<DWORD>(timeoutMs));

    // Capture the extended error IMMEDIATELY: a zero return can mean IP_REQ_TIMED_OUT OR a
    // real failure (bad parameter, buffer too small, allocation failure). Reading it here,
    // before any other call can reset the thread's last-error, lets us tell them apart.
    const DWORD send_error = (num_replies == 0) ? GetLastError() : 0;

    const auto end = std::chrono::high_resolution_clock::now();

    IcmpCloseHandle(h_icmp);

    const double elapsed_ms = std::chrono::duration<double, std::milli>(end - start).count();
    settleEchoOutcome(reply, reply_buffer.data(), num_replies, send_error, elapsed_ms);

    return reply;
}

ConnectivityTester::PingConfig ConnectivityTester::sanitizeConfig(PingConfig config) {
    namespace nd = netdiag;
    config.count = std::clamp(config.count, nd::kMinPingCount, nd::kMaxPingCount);
    config.intervalMs = std::clamp(config.intervalMs, nd::kMinIntervalMs, nd::kMaxIntervalMs);
    config.timeoutMs = std::clamp(config.timeoutMs, nd::kMinPingTimeoutMs, nd::kMaxPingTimeoutMs);
    config.packetSizeBytes =
        std::clamp(config.packetSizeBytes, nd::kMinPacketSizeBytes, nd::kMaxPacketSizeBytes);
    config.ttl = std::clamp(config.ttl, nd::kMinTtl, nd::kMaxTtl);
    return config;
}

ConnectivityTester::TracerouteConfig ConnectivityTester::sanitizeConfig(TracerouteConfig config) {
    namespace nd = netdiag;
    config.maxHops = std::clamp(config.maxHops, nd::kMinHops, nd::kMaxHops);
    config.timeoutMs = std::clamp(config.timeoutMs, nd::kMinPingTimeoutMs, nd::kMaxPingTimeoutMs);
    config.probesPerHop =
        std::clamp(config.probesPerHop, nd::kMinProbesPerHop, nd::kMaxProbesPerHop);
    return config;
}

ConnectivityTester::MtrConfig ConnectivityTester::sanitizeConfig(MtrConfig config) {
    namespace nd = netdiag;
    config.cycles = std::clamp(config.cycles, nd::kMinMtrCycles, nd::kMaxMtrCycles);
    config.intervalMs = std::clamp(config.intervalMs, nd::kMinIntervalMs, nd::kMaxIntervalMs);
    config.maxHops = std::clamp(config.maxHops, nd::kMinHops, nd::kMaxHops);
    config.timeoutMs = std::clamp(config.timeoutMs, nd::kMinPingTimeoutMs, nd::kMaxPingTimeoutMs);
    return config;
}

void ConnectivityTester::ping(const PingConfig& raw_config) {
    m_cancelled.store(false);
    const PingConfig config = sanitizeConfig(raw_config);

    const QString target_ip = resolveTargetIpOrEmitError(config.target, "Ping");
    if (target_ip.isEmpty()) {
        Q_EMIT pingComplete({});
        return;
    }

    PingResult result;
    result.target = config.target;
    result.resolvedIP = target_ip;

    QVector<double> rtts;

    for (int i = 0; i < config.count; ++i) {
        if (m_cancelled.load()) {
            break;
        }

        PingReply reply =
            sendIcmpEcho(target_ip, config.timeoutMs, config.packetSizeBytes, config.ttl);
        reply.sequenceNumber = i + 1;

        if (reply.success) {
            rtts.append(reply.rttMs);
            result.received++;
        }

        result.replies.append(reply);
        Q_EMIT pingReply(reply);

        // Wait between pings (but not after the last one)
        if (i < config.count - 1 && !m_cancelled.load()) {
            QThread::sleep(std::chrono::milliseconds(config.intervalMs));
        }
    }

    // Report the number actually sent (== attempts made), not the configured count:
    // a canceled run stops early, and loss stats must reflect real attempts.
    result.sent = static_cast<int>(result.replies.size());

    computePingStats(result, rtts);

    Q_EMIT pingComplete(result);
}

void ConnectivityTester::finalizeHop(TracerouteHop& hop,
                                     const QVector<double>& rtts,
                                     const QString& hop_ip,
                                     bool resolveHostnames) {
    if (hop.timedOut) {
        return;
    }
    hop.ipAddress = hop_ip;
    hop.avgRttMs = rtts.isEmpty() ? 0.0
                                  : std::accumulate(rtts.begin(), rtts.end(), 0.0) /
                                        static_cast<double>(rtts.size());

    if (resolveHostnames && !hop_ip.isEmpty()) {
        hop.hostname = reverseResolve(hop_ip);
    }
}

TracerouteHop ConnectivityTester::probeHop(
    const QString& targetIP, int ttl, int timeoutMs, int probes, bool resolveHostnames) {
    TracerouteHop hop;
    hop.hopNumber = ttl;
    hop.timedOut = true;

    QVector<double> rtts;
    QString hop_ip;

    const std::array rtt_slots{&hop.rtt1Ms, &hop.rtt2Ms, &hop.rtt3Ms};
    const auto slot_count = static_cast<int>(rtt_slots.size());

    for (int probe_idx = 0; probe_idx < probes; ++probe_idx) {
        const PingReply reply =
            sendIcmpEcho(targetIP, timeoutMs, netdiag::kDefaultPingPacketSize, ttl);

        const bool got_response = reply.success ||
                                  reply.errorMessage == QStringLiteral("TTL expired");
        if (got_response) {
            hop_ip = reply.replyFrom;
            hop.timedOut = false;
            rtts.append(reply.rttMs);
        }

        if (probe_idx < slot_count) {
            const bool has_ip = reply.success || !reply.replyFrom.isEmpty();
            *rtt_slots.at(probe_idx) = has_ip ? reply.rttMs : -1.0;
        }
    }

    finalizeHop(hop, rtts, hop_ip, resolveHostnames);
    return hop;
}

void ConnectivityTester::traceroute(const TracerouteConfig& raw_config) {
    m_cancelled.store(false);
    const TracerouteConfig config = sanitizeConfig(raw_config);

    const QString target_ip = resolveTargetIpOrEmitError(config.target, "Traceroute");
    if (target_ip.isEmpty()) {
        Q_EMIT tracerouteComplete({});
        return;
    }

    TracerouteResult result;
    result.target = config.target;
    result.resolvedIP = target_ip;
    result.reachedTarget = false;

    for (int ttl = 1; ttl <= config.maxHops; ++ttl) {
        if (m_cancelled.load()) {
            break;
        }

        const TracerouteHop hop = probeHop(
            target_ip, ttl, config.timeoutMs, config.probesPerHop, config.resolveHostnames);
        result.hops.append(hop);
        Q_EMIT tracerouteHop(hop);

        if (!hop.timedOut && hop.ipAddress == target_ip) {
            result.reachedTarget = true;
            break;
        }
    }

    result.totalHops = static_cast<int>(result.hops.size());
    Q_EMIT tracerouteComplete(result);
}

void ConnectivityTester::runMtrCycle(const QString& target_ip,
                                     const MtrConfig& config,
                                     QVector<MtrHopStats>& hopStats,
                                     int& maxDiscoveredHop) {
    for (int ttl = 1; ttl <= config.maxHops; ++ttl) {
        if (m_cancelled.load()) {
            break;
        }

        const PingReply reply =
            sendIcmpEcho(target_ip, config.timeoutMs, netdiag::kDefaultPingPacketSize, ttl);

        updateHopStats(hopStats[ttl - 1], reply, ttl, maxDiscoveredHop);

        if (reply.success && reply.replyFrom == target_ip) {
            break;
        }
    }
}

void ConnectivityTester::mtr(const MtrConfig& raw_config) {
    m_cancelled.store(false);
    const MtrConfig config = sanitizeConfig(raw_config);

    const QString target_ip = resolveTargetIpOrEmitError(config.target, "MTR");
    if (target_ip.isEmpty()) {
        Q_EMIT mtrComplete({});
        return;
    }

    MtrResult result;
    result.target = config.target;
    result.startTime = QDateTime::currentDateTime();

    QVector<MtrHopStats> hopStats = initHopStats(config.maxHops);

    int maxDiscoveredHop = 0;
    int completed_cycles = 0;

    for (int cycle = 0; cycle < config.cycles; ++cycle) {
        if (m_cancelled.load()) {
            break;
        }

        runMtrCycle(target_ip, config, hopStats, maxDiscoveredHop);

        // Do not count or publish a cycle that cancellation cut short mid-way: it would report a
        // completed cycle when its hop sweep was interrupted.
        if (!m_cancelled.load()) {
            ++completed_cycles;
            Q_EMIT mtrUpdate(visibleHopStats(hopStats, maxDiscoveredHop), completed_cycles);
        }

        if (!m_cancelled.load() && cycle < config.cycles - 1) {
            QThread::sleep(std::chrono::milliseconds(config.intervalMs));
        }
    }

    finalizeHopStats(hopStats);

    populateMtrResult(result, hopStats, maxDiscoveredHop, completed_cycles);

    Q_EMIT mtrComplete(result);
}

}  // namespace sak
