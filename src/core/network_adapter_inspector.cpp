// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file network_adapter_inspector.cpp
/// @brief Adapter enumeration via Windows IP Helper API

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "sak/network_adapter_inspector.h"

#include "sak/logger.h"
#include "sak/process_runner.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>

#include <iphlpapi.h>

// Link against IP Helper API
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace {

constexpr unsigned long kInitialBufferSize = 15'000;
constexpr uint64_t kGigabit = 1'000'000'000ULL;
constexpr uint64_t kMegabit = 1'000'000ULL;
constexpr uint64_t kKilobit = 1000ULL;
constexpr ULONG kIpv4PrefixBits = 32;
constexpr uint32_t kIpv4OctetMask = 0xFF;
constexpr int kIpv4OctetShift3 = 24;
constexpr int kIpv4OctetShift2 = 16;
constexpr int kIpv4OctetShift1 = 8;

constexpr ULONG kGetAdapterFlags = GAA_FLAG_INCLUDE_PREFIX | GAA_FLAG_INCLUDE_GATEWAYS;
// How much of a failed query's own error a scan error quotes.
constexpr qsizetype kMaxAdapterErrorChars = 300;

// @p sa_len is the SOCKET_ADDRESS::iSockaddrLength that accompanies @p sa. It is validated
// against the fixed sockaddr the family implies BEFORE the reinterpret_cast, so a short or
// malformed record can never drive an out-of-bounds read past the supplied buffer.
bool tryIpv4String(const sockaddr* sa, int sa_len, QString& out) {
    if (sa == nullptr || sa_len < static_cast<int>(sizeof(sockaddr_in)) ||
        sa->sa_family != AF_INET) {
        return false;
    }

    std::array<char, INET_ADDRSTRLEN> ip_buf{};
    const auto* sa4 = reinterpret_cast<const sockaddr_in*>(sa);
    inet_ntop(AF_INET, &sa4->sin_addr, ip_buf.data(), sizeof(ip_buf));
    out = QString::fromLatin1(ip_buf.data());
    return true;
}

bool tryIpv6String(const sockaddr* sa, int sa_len, QString& out) {
    if (sa == nullptr || sa_len < static_cast<int>(sizeof(sockaddr_in6)) ||
        sa->sa_family != AF_INET6) {
        return false;
    }

    std::array<char, INET6_ADDRSTRLEN> ip_buf{};
    const auto* sa6 = reinterpret_cast<const sockaddr_in6*>(sa);
    inet_ntop(AF_INET6, &sa6->sin6_addr, ip_buf.data(), sizeof(ip_buf));
    out = QString::fromLatin1(ip_buf.data());
    return true;
}

QString subnetMaskFromPrefixLength(ULONG prefixLength) {
    if (prefixLength > kIpv4PrefixBits) {
        return {};
    }

    uint32_t mask = 0;
    if (prefixLength > 0) {
        mask = ~((1U << (kIpv4PrefixBits - prefixLength)) - 1U);
    }

    return QString::asprintf("%u.%u.%u.%u",
                             (mask >> kIpv4OctetShift3) & kIpv4OctetMask,
                             (mask >> kIpv4OctetShift2) & kIpv4OctetMask,
                             (mask >> kIpv4OctetShift1) & kIpv4OctetMask,
                             mask & kIpv4OctetMask);
}

QString adapterTypeFromIfType(ULONG ifType) {
    switch (ifType) {
    case IF_TYPE_ETHERNET_CSMACD:
        return QStringLiteral("Ethernet");
    case IF_TYPE_IEEE80211:
        return QStringLiteral("WiFi");
    case IF_TYPE_SOFTWARE_LOOPBACK:
        return QStringLiteral("Loopback");
    case IF_TYPE_TUNNEL:
    case IF_TYPE_PPP:
        return QStringLiteral("VPN");
    default:
        return QStringLiteral("Other");
    }
}

/// Windows' adapter address list, in the buffer that holds it, and GetAdaptersAddresses' last
/// status: the list is there only when the status is NO_ERROR.
struct AdapterAddresses {
    std::vector<std::uint8_t> buffer;
    PIP_ADAPTER_ADDRESSES addresses = nullptr;
    ULONG result = NO_ERROR;
};

AdapterAddresses queryAdapterAddresses() {
    AdapterAddresses out;
    ULONG bufferSize = kInitialBufferSize;
    out.buffer.assign(bufferSize, std::uint8_t{0});
    out.addresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(out.buffer.data());

    out.result =
        GetAdaptersAddresses(AF_UNSPEC, kGetAdapterFlags, nullptr, out.addresses, &bufferSize);
    if (out.result != ERROR_BUFFER_OVERFLOW) {
        return out;
    }

    out.buffer.assign(bufferSize, std::uint8_t{0});
    out.addresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(out.buffer.data());
    out.result =
        GetAdaptersAddresses(AF_UNSPEC, kGetAdapterFlags, nullptr, out.addresses, &bufferSize);
    return out;
}

// Windows' address list (GetAdaptersAddresses) holds only adapters with an IP stack, so a
// disabled adapter is not in it, and the panel could not offer Enable for it (L5, v0.9.3). The
// adapter list (MSFT_NetAdapter) still has it: State 3 is a disabled device, InterfaceAdminStatus 2
// an interface set down. Numbers, not the localized Status text; non-ASCII escaped so the console
// code page cannot mangle a name.
constexpr auto kDisabledAdaptersScript =
    "$a = @(Get-NetAdapter -ErrorAction Stop | Where-Object { "
    "[int]$_.CimInstanceProperties['State'].Value -eq 3 -or "
    "[int]$_.CimInstanceProperties['InterfaceAdminStatus'].Value -eq 2 } | ForEach-Object { "
    "[pscustomobject]@{ name = $_.Name; description = $_.InterfaceDescription; "
    "ifIndex = [int]$_.ifIndex; mac = $_.MacAddress; "
    "ifType = [int]$_.CimInstanceProperties['InterfaceType'].Value } }); "
    "$j = ConvertTo-Json -Compress -InputObject $a; "
    "[regex]::Replace($j, '[^\\x00-\\x7F]', { param($c) '\\u{0:x4}' -f [int][char]$c.Value })";

// The adapter list is one PowerShell query; it gets the budget Windows' own adapter tools need on
// a slow first CIM call.
constexpr int kDisabledAdaptersTimeoutMs = 30'000;

void markBluetooth(sak::NetworkAdapterInfo& info) {
    // Bluetooth PAN adapters report IF_TYPE_ETHERNET_CSMACD but are Bluetooth
    if (info.adapterType != QStringLiteral("Loopback") &&
        (info.description.contains(QStringLiteral("Bluetooth"), Qt::CaseInsensitive) ||
         info.name.contains(QStringLiteral("Bluetooth"), Qt::CaseInsensitive))) {
        info.adapterType = QStringLiteral("Bluetooth");
    }
}

void populateDhcpInfo(const IP_ADAPTER_ADDRESSES* addr, sak::NetworkAdapterInfo& info) {
    info.dhcpEnabled = ((addr->Flags & IP_ADAPTER_DHCP_ENABLED) != 0);
    if (!info.dhcpEnabled || addr->Dhcpv4Server.lpSockaddr == nullptr) {
        return;
    }

    QString ip;
    if (tryIpv4String(addr->Dhcpv4Server.lpSockaddr, addr->Dhcpv4Server.iSockaddrLength, ip)) {
        info.dhcpServer = std::move(ip);
    }
}

void populateUnicastAddresses(const IP_ADAPTER_ADDRESSES* addr, sak::NetworkAdapterInfo& info) {
    // Sole caller is buildAdapterInfo(), which is itself only reached with a non-null addr.
    Q_ASSERT(addr);
    for (const auto* ua = addr->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
        const auto* sa = ua->Address.lpSockaddr;
        const int sa_len = ua->Address.iSockaddrLength;

        QString ip;
        if (tryIpv4String(sa, sa_len, ip)) {
            info.ipv4Addresses.append(ip);

            const auto maskStr = subnetMaskFromPrefixLength(ua->OnLinkPrefixLength);
            if (!maskStr.isEmpty()) {
                info.ipv4SubnetMasks.append(maskStr);
            }
            continue;
        }

        if (tryIpv6String(sa, sa_len, ip)) {
            info.ipv6Addresses.append(ip);
        }
    }
}

void populateGateways(const IP_ADAPTER_ADDRESSES* addr, sak::NetworkAdapterInfo& info) {
    for (const auto* gw = addr->FirstGatewayAddress; gw != nullptr; gw = gw->Next) {
        const auto* sa = gw->Address.lpSockaddr;
        const int sa_len = gw->Address.iSockaddrLength;

        QString ip;
        if (tryIpv4String(sa, sa_len, ip)) {
            info.ipv4Gateway = ip;
            continue;
        }
        if (tryIpv6String(sa, sa_len, ip)) {
            info.ipv6Gateway = ip;
        }
    }
}

void populateDnsServers(const IP_ADAPTER_ADDRESSES* addr, sak::NetworkAdapterInfo& info) {
    for (const auto* dns = addr->FirstDnsServerAddress; dns != nullptr; dns = dns->Next) {
        const auto* sa = dns->Address.lpSockaddr;
        const int sa_len = dns->Address.iSockaddrLength;

        QString ip;
        if (tryIpv4String(sa, sa_len, ip)) {
            info.ipv4DnsServers.append(ip);
            continue;
        }
        if (tryIpv6String(sa, sa_len, ip)) {
            info.ipv6DnsServers.append(ip);
        }
    }
}

void populateIfStats(ULONG ifIndex, sak::NetworkAdapterInfo& info) {
    MIB_IF_ROW2 ifRow{};
    ifRow.InterfaceIndex = ifIndex;
    const DWORD status = GetIfEntry2(&ifRow);
    if (status != NO_ERROR) {
        // Surface the failed stats read instead of leaving the counters at their zero
        // defaults, where a failure is indistinguishable from genuine zero traffic. The
        // NetworkAdapterInfo struct carries no stats-valid field, so report via the log.
        sak::logWarning("GetIfEntry2 failed for interface index {}: error {}",
                        static_cast<unsigned long>(ifIndex),
                        static_cast<unsigned long>(status));
        return;
    }

    info.bytesReceived = ifRow.InOctets;
    info.bytesSent = ifRow.OutOctets;
    info.packetsReceived = ifRow.InUcastPkts + ifRow.InNUcastPkts;
    info.packetsSent = ifRow.OutUcastPkts + ifRow.OutNUcastPkts;
    info.errorsReceived = ifRow.InErrors;
    info.errorsSent = ifRow.OutErrors;
}

sak::NetworkAdapterInfo buildAdapterInfo(const IP_ADAPTER_ADDRESSES* addr) {
    // Sole caller is enumerateAdapters(), whose loop condition is addr != nullptr.
    Q_ASSERT(addr);
    sak::NetworkAdapterInfo info;

    // -- Identity --
    info.name = QString::fromWCharArray(addr->FriendlyName);
    info.description = QString::fromWCharArray(addr->Description);
    info.interfaceIndex = addr->IfIndex;
    info.adapterType = adapterTypeFromIfType(addr->IfType);
    markBluetooth(info);

    // MAC. PhysicalAddress is a fixed MAX_ADAPTER_ADDRESS_LENGTH-byte array; clamp the
    // length against it so a malformed PhysicalAddressLength cannot read past the buffer.
    if (addr->PhysicalAddressLength > 0 &&
        addr->PhysicalAddressLength <= MAX_ADAPTER_ADDRESS_LENGTH) {
        info.macAddress = sak::NetworkAdapterInspector::formatMacAddress(
            addr->PhysicalAddress, addr->PhysicalAddressLength);
    }

    // -- Status --
    info.isConnected = (addr->OperStatus == IfOperStatusUp);
    info.linkSpeedBps = sak::NetworkAdapterInspector::knownLinkSpeed(addr->TransmitLinkSpeed);
    info.mediaState = info.isConnected ? QStringLiteral("Connected")
                                       : QStringLiteral("Disconnected");

    // -- DHCP --
    populateDhcpInfo(addr, info);

    // -- Addresses --
    populateUnicastAddresses(addr, info);
    populateGateways(addr, info);
    populateDnsServers(addr, info);

    // -- Statistics --
    populateIfStats(addr->IfIndex, info);

    // -- Driver info -- (from adapter description)
    info.driverName = info.description;

    return info;
}

}  // namespace

namespace sak {

NetworkAdapterInspector::NetworkAdapterInspector(QObject* parent) : QObject(parent) {}

void NetworkAdapterInspector::scan() {
    bool ok = false;
    auto adapters = enumerateAdapters(ok);
    if (!ok) {
        // enumerateAdapters already emitted errorOccurred. Do NOT also emit a
        // success-shaped scanComplete for a failed enumeration -- that would let a
        // caller report a failed scan as a complete "0 adapters" result (fail closed).
        return;
    }
    // Disabled adapters come from the adapter list. A failed query is said, and the enabled
    // adapters are still listed: they were read, and hiding them would help nobody. A canceled
    // scan (the panel or the program closing) ends the query at once and reports nothing: the
    // query took up to its whole budget after the panel had gone, and its thread outlived the
    // controller's stop deadline (testpc2, 2026-11-21).
    if (m_cancelled.load()) {
        return;
    }
    const ProcessResult listed = runPowerShell(QString::fromLatin1(kDisabledAdaptersScript),
                                               kDisabledAdaptersTimeoutMs,
                                               /*no_profile=*/true,
                                               /*bypass_policy=*/true,
                                               [this] { return m_cancelled.load(); });
    if (listed.cancelled || m_cancelled.load()) {
        return;
    }
    if (listed.succeeded()) {
        adapters = withDisabledAdapters(std::move(adapters),
                                        parseDisabledAdaptersJson(listed.std_out.toUtf8()));
    } else {
        Q_EMIT errorOccurred(
            QStringLiteral("Disabled adapters could not be listed, so none is shown: %1")
                .arg(listed.timed_out ? QStringLiteral("Get-NetAdapter timed out")
                                      : listed.std_err.trimmed().left(kMaxAdapterErrorChars)));
    }
    Q_EMIT scanComplete(adapters);
}

QVector<NetworkAdapterInfo> NetworkAdapterInspector::parseDisabledAdaptersJson(
    const QByteArray& json) {
    QVector<NetworkAdapterInfo> disabled;
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    // One adapter may come out as a bare object rather than a one-element array.
    QJsonArray entries = doc.array();
    if (doc.isObject()) {
        entries.append(doc.object());
    }
    for (const QJsonValue value : std::as_const(entries)) {
        const QJsonObject entry = value.toObject();
        NetworkAdapterInfo info;
        info.name = entry.value(QStringLiteral("name")).toString().trimmed();
        if (info.name.isEmpty()) {
            continue;
        }
        info.description = entry.value(QStringLiteral("description")).toString();
        info.interfaceIndex = static_cast<uint32_t>(entry.value(QStringLiteral("ifIndex")).toInt());
        info.adapterType = adapterTypeFromIfType(
            static_cast<ULONG>(entry.value(QStringLiteral("ifType")).toInt()));
        markBluetooth(info);
        info.macAddress = entry.value(QStringLiteral("mac"))
                              .toString()
                              .replace(QLatin1Char('-'), QLatin1Char(':'));
        info.isConnected = false;
        info.admin_disabled = true;
        info.mediaState = QStringLiteral("Disabled");
        info.driverName = info.description;
        disabled.append(info);
    }
    return disabled;
}

QVector<NetworkAdapterInfo> NetworkAdapterInspector::withDisabledAdapters(
    QVector<NetworkAdapterInfo> active, const QVector<NetworkAdapterInfo>& disabled) {
    for (const NetworkAdapterInfo& candidate : disabled) {
        const bool listed = std::ranges::any_of(std::as_const(active), [&](const auto& adapter) {
            return adapter.name.compare(candidate.name, Qt::CaseInsensitive) == 0;
        });
        if (!listed) {
            active.append(candidate);
        }
    }
    return active;
}

std::optional<NetworkAdapterInfo> NetworkAdapterInspector::findAdapter(const QString& name) {
    const AdapterAddresses listed = queryAdapterAddresses();
    if (listed.result != NO_ERROR) {
        return std::nullopt;
    }
    for (const auto* addr = listed.addresses; addr != nullptr; addr = addr->Next) {
        if (QString::fromWCharArray(addr->FriendlyName).compare(name, Qt::CaseInsensitive) == 0) {
            return buildAdapterInfo(addr);
        }
    }
    return std::nullopt;
}

void NetworkAdapterInspector::refresh() {
    scan();
}

void NetworkAdapterInspector::cancel() {
    m_cancelled.store(true);
}

void NetworkAdapterInspector::resetCancel() {
    m_cancelled.store(false);
}

uint64_t NetworkAdapterInspector::knownLinkSpeed(uint64_t reported_bps) {
    // Windows reports a disconnected adapter's speed as the largest 64-bit value, which read
    // "18446744073709 Mbps" on testpc1's Wi-Fi adapters. It means not known.
    return reported_bps == std::numeric_limits<uint64_t>::max() ? 0 : reported_bps;
}

QString NetworkAdapterInspector::formatLinkSpeed(uint64_t bps) {
    if (bps == 0) {
        return QStringLiteral("N/A");
    }
    if (bps >= kGigabit) {
        const double gbps = static_cast<double>(bps) / static_cast<double>(kGigabit);
        return QString::number(gbps, 'f', (gbps == static_cast<int>(gbps)) ? 0 : 1) +
               QStringLiteral(" Gbps");
    }
    if (bps >= kMegabit) {
        const double mbps = static_cast<double>(bps) / static_cast<double>(kMegabit);
        return QString::number(mbps, 'f', (mbps == static_cast<int>(mbps)) ? 0 : 1) +
               QStringLiteral(" Mbps");
    }
    const double kbps = static_cast<double>(bps) / static_cast<double>(kKilobit);
    return QString::number(kbps, 'f', 0) + QStringLiteral(" Kbps");
}

QString NetworkAdapterInspector::formatMacAddress(const unsigned char* addr, unsigned long length) {
    if (addr == nullptr || length == 0) {
        return {};
    }
    QString mac;
    for (unsigned long i = 0; i < length; ++i) {
        if (i > 0) {
            mac += QLatin1Char(':');
        }
        mac += QString::asprintf("%02X", addr[i]);
    }
    return mac;
}

QVector<NetworkAdapterInfo> NetworkAdapterInspector::enumerateAdapters(bool& ok) {
    ok = false;
    QVector<NetworkAdapterInfo> adapters;

    const AdapterAddresses listed = queryAdapterAddresses();

    if (listed.result != NO_ERROR) {
        Q_EMIT errorOccurred(
            QStringLiteral("GetAdaptersAddresses failed with error %1").arg(listed.result));
        return adapters;
    }

    for (const auto* addr = listed.addresses; addr != nullptr; addr = addr->Next) {
        adapters.append(buildAdapterInfo(addr));
    }

    ok = true;
    return adapters;
}

}  // namespace sak
