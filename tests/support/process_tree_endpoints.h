// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file process_tree_endpoints.h
/// @brief Every TCP and UDP endpoint owned by this process and its descendants, as Windows
///        reports them (IP Helper's owner-PID tables): any state, IPv4 and IPv6, loopback
///        included.
///
/// For a test that proves a run opened no socket at all. The tree is this process and every
/// process whose parent is in it (a Toolhelp snapshot, by parent PID), so Qt WebEngine's
/// QtWebEngineProcess children count; a process that started before this one cannot be its
/// descendant (its parent's PID was reused) and is left out. It fails closed: a snapshot or a table
/// that cannot be read is an error, never an empty list. tcp_listeners.h answers a narrower
/// question (one PID's TCP listeners) and reads a table it cannot get as none, so it is not used.

#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>

#include <iphlpapi.h>
#include <tlhelp32.h>

namespace sak::test {

/// The processes of the tree: executable name by PID.
using ProcessTree = QHash<DWORD, QString>;

/// What one look at the tree found.
struct TreeEndpoints {
    ProcessTree processes;
    /// One line per endpoint: protocol, state, local and remote address, owner.
    QStringList endpoints;
};

namespace endpoints_detail {

/// A table that grows between the size query and the read is asked for again, up to this often.
inline constexpr int kTableAttempts = 8;
/// Room for any IPv6 address text (INET6_ADDRSTRLEN is 65).
inline constexpr std::size_t kAddressChars = 80;

struct ProcessEntry {
    DWORD pid{0};
    DWORD parent{0};
    QString name;
};

/// When @p pid started (FILETIME ticks); nullopt when it cannot be opened.
inline std::optional<ULONGLONG> creationTime(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return std::nullopt;
    }
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    const BOOL read = GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    if (read == FALSE) {
        return std::nullopt;
    }
    ULARGE_INTEGER ticks{};
    ticks.LowPart = created.dwLowDateTime;
    ticks.HighPart = created.dwHighDateTime;
    return ticks.QuadPart;
}

inline std::expected<std::vector<ProcessEntry>, QString> allProcesses() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return std::unexpected(
            QStringLiteral("CreateToolhelp32Snapshot failed (error %1)").arg(GetLastError()));
    }
    std::vector<ProcessEntry> entries;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more != FALSE;
         more = Process32NextW(snapshot, &entry)) {
        entries.push_back({.pid = entry.th32ProcessID,
                           .parent = entry.th32ParentProcessID,
                           .name = QString::fromWCharArray(entry.szExeFile)});
    }
    const DWORD ended = GetLastError();
    CloseHandle(snapshot);
    if (ended != ERROR_NO_MORE_FILES || entries.empty()) {
        return std::unexpected(
            QStringLiteral("the process snapshot could not be walked (error %1)").arg(ended));
    }
    return entries;
}

/// Could @p pid be a descendant of a process that started at @p root_started? One that cannot be
/// opened is kept: the check is never weakened by what it cannot read.
inline bool mayDescend(DWORD pid, ULONGLONG root_started) {
    const auto started = creationTime(pid);
    return !started || *started >= root_started;
}

inline std::expected<ProcessTree, QString> processTreeOf(DWORD root) {
    const auto entries = allProcesses();
    if (!entries) {
        return std::unexpected(entries.error());
    }
    const auto root_started = creationTime(root);
    if (!root_started) {
        return std::unexpected(QStringLiteral("this process's start time cannot be read"));
    }
    ProcessTree tree;
    tree.insert(root, QStringLiteral("this test"));
    for (bool grew = true; grew;) {
        grew = false;
        for (const ProcessEntry& each : *entries) {
            if (!tree.contains(each.pid) && tree.contains(each.parent) &&
                mayDescend(each.pid, *root_started)) {
                tree.insert(each.pid, each.name);
                grew = true;
            }
        }
    }
    return tree;
}

/// One IP Helper table, read whole: @p fetch(buffer, size) is GetExtended{Tcp,Udp}Table.
template <class Fetch>
std::expected<std::vector<unsigned char>, QString> readTable(const char* name, Fetch fetch) {
    DWORD size = 0;
    std::vector<unsigned char> buffer;
    for (int attempt = 0; attempt < kTableAttempts; ++attempt) {
        buffer.resize(size);
        const DWORD status = fetch(buffer.empty() ? nullptr : buffer.data(), &size);
        if (status == NO_ERROR && buffer.size() >= sizeof(DWORD)) {
            return buffer;
        }
        if (status != NO_ERROR && status != ERROR_INSUFFICIENT_BUFFER) {
            return std::unexpected(QStringLiteral("the %1 table could not be read (error %2)")
                                       .arg(QLatin1String(name))
                                       .arg(status));
        }
    }
    return std::unexpected(
        QStringLiteral("the %1 table kept growing while it was read").arg(QLatin1String(name)));
}

/// The rows of @p bytes (a Table of Rows) owned by a process of @p tree, described.
template <class Table, class Row, class Describe>
std::expected<void, QString> appendRows(const std::vector<unsigned char>& bytes,
                                        const ProcessTree& tree,
                                        Describe describe,
                                        QStringList* out) {
    const auto* table = reinterpret_cast<const Table*>(bytes.data());
    const std::size_t rows_at = offsetof(Table, table);
    if (rows_at + std::size_t{table->dwNumEntries} * sizeof(Row) > bytes.size()) {
        return std::unexpected(QStringLiteral("an IP Helper table is shorter than its count"));
    }
    const auto* rows = reinterpret_cast<const Row*>(bytes.data() + rows_at);
    for (DWORD index = 0; index < table->dwNumEntries; ++index) {
        const Row& row = rows[index];
        if (tree.contains(row.dwOwningPid)) {
            out->append(QStringLiteral("%1 pid %2 (%3)")
                            .arg(describe(row))
                            .arg(row.dwOwningPid)
                            .arg(tree.value(row.dwOwningPid)));
        }
    }
    return {};
}

inline QString endpointText(int family, const void* address, DWORD port) {
    std::array<wchar_t, kAddressChars> text{};
    const QString host = InetNtopW(family, address, text.data(), text.size()) != nullptr
                             ? QString::fromWCharArray(text.data())
                             : QStringLiteral("?");
    const auto number = ntohs(static_cast<u_short>(port));
    return family == AF_INET6 ? QStringLiteral("[%1]:%2").arg(host).arg(number)
                              : QStringLiteral("%1:%2").arg(host).arg(number);
}

inline QString tcpState(DWORD state) {
    static constexpr std::array kNames{"?",
                                       "CLOSED",
                                       "LISTEN",
                                       "SYN_SENT",
                                       "SYN_RCVD",
                                       "ESTABLISHED",
                                       "FIN_WAIT1",
                                       "FIN_WAIT2",
                                       "CLOSE_WAIT",
                                       "CLOSING",
                                       "LAST_ACK",
                                       "TIME_WAIT",
                                       "DELETE_TCB"};
    return state < kNames.size() ? QString(QLatin1String(kNames.at(state)))
                                 : QStringLiteral("state %1").arg(state);
}

inline std::expected<void, QString> appendTcp4(const ProcessTree& tree, QStringList* out) {
    const auto bytes = readTable("TCP (IPv4)", [](void* buffer, DWORD* size) {
        return GetExtendedTcpTable(buffer, size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
    });
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return appendRows<MIB_TCPTABLE_OWNER_PID, MIB_TCPROW_OWNER_PID>(
        *bytes,
        tree,
        [](const MIB_TCPROW_OWNER_PID& row) {
            return QStringLiteral("tcp %1 %2 -> %3")
                .arg(tcpState(row.dwState),
                     endpointText(AF_INET, &row.dwLocalAddr, row.dwLocalPort),
                     endpointText(AF_INET, &row.dwRemoteAddr, row.dwRemotePort));
        },
        out);
}

inline std::expected<void, QString> appendTcp6(const ProcessTree& tree, QStringList* out) {
    const auto bytes = readTable("TCP (IPv6)", [](void* buffer, DWORD* size) {
        return GetExtendedTcpTable(buffer, size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0);
    });
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return appendRows<MIB_TCP6TABLE_OWNER_PID, MIB_TCP6ROW_OWNER_PID>(
        *bytes,
        tree,
        [](const MIB_TCP6ROW_OWNER_PID& row) {
            return QStringLiteral("tcp6 %1 %2 -> %3")
                .arg(tcpState(row.dwState),
                     endpointText(AF_INET6, row.ucLocalAddr, row.dwLocalPort),
                     endpointText(AF_INET6, row.ucRemoteAddr, row.dwRemotePort));
        },
        out);
}

inline std::expected<void, QString> appendUdp4(const ProcessTree& tree, QStringList* out) {
    const auto bytes = readTable("UDP (IPv4)", [](void* buffer, DWORD* size) {
        return GetExtendedUdpTable(buffer, size, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
    });
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return appendRows<MIB_UDPTABLE_OWNER_PID, MIB_UDPROW_OWNER_PID>(
        *bytes,
        tree,
        [](const MIB_UDPROW_OWNER_PID& row) {
            return QStringLiteral("udp %1").arg(
                endpointText(AF_INET, &row.dwLocalAddr, row.dwLocalPort));
        },
        out);
}

inline std::expected<void, QString> appendUdp6(const ProcessTree& tree, QStringList* out) {
    const auto bytes = readTable("UDP (IPv6)", [](void* buffer, DWORD* size) {
        return GetExtendedUdpTable(buffer, size, FALSE, AF_INET6, UDP_TABLE_OWNER_PID, 0);
    });
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return appendRows<MIB_UDP6TABLE_OWNER_PID, MIB_UDP6ROW_OWNER_PID>(
        *bytes,
        tree,
        [](const MIB_UDP6ROW_OWNER_PID& row) {
            return QStringLiteral("udp6 %1").arg(
                endpointText(AF_INET6, row.ucLocalAddr, row.dwLocalPort));
        },
        out);
}

}  // namespace endpoints_detail

/// The tree of this process and every TCP and UDP endpoint its processes own right now; why not,
/// when the snapshot or a table cannot be read.
[[nodiscard]] inline std::expected<TreeEndpoints, QString> endpointsOfThisProcessTree() {
    auto tree = endpoints_detail::processTreeOf(GetCurrentProcessId());
    if (!tree) {
        return std::unexpected(tree.error());
    }
    TreeEndpoints found{.processes = std::move(*tree), .endpoints = {}};
    // TCP and UDP, each over IPv4 and IPv6: one function per table, all of one type.
    static constexpr std::array kTables{&endpoints_detail::appendTcp4,
                                        &endpoints_detail::appendTcp6,
                                        &endpoints_detail::appendUdp4,
                                        &endpoints_detail::appendUdp6};
    for (const auto append : kTables) {
        if (const auto appended = append(found.processes, &found.endpoints); !appended) {
            return std::unexpected(appended.error());
        }
    }
    return found;
}

}  // namespace sak::test
