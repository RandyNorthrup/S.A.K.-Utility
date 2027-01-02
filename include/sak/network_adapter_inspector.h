// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file network_adapter_inspector.h
/// @brief Enumerates network adapters via Windows IP Helper API

#pragma once

#include "sak/network_diagnostic_types.h"

#include <QObject>

#include <atomic>
#include <cstdint>
#include <optional>
#include <type_traits>

namespace sak {

/// @brief Enumerates all network adapters with complete configuration details
///
/// Uses GetAdaptersAddresses (IP_ADAPTER_ADDRESSES) for comprehensive
/// adapter enumeration including IPv4/IPv6 addresses, DNS servers,
/// DHCP config, link speed, and driver info.
class NetworkAdapterInspector : public QObject {
    Q_OBJECT

public:
    explicit NetworkAdapterInspector(QObject* parent = nullptr);
    ~NetworkAdapterInspector() override = default;

    NetworkAdapterInspector(const NetworkAdapterInspector&) = delete;
    NetworkAdapterInspector& operator=(const NetworkAdapterInspector&) = delete;
    NetworkAdapterInspector(NetworkAdapterInspector&&) = delete;
    NetworkAdapterInspector& operator=(NetworkAdapterInspector&&) = delete;

    /// @brief Enumerate all adapters (blocking -- run on worker thread)
    void scan();

    /// @brief Re-enumerate adapters (alias for scan)
    void refresh();

    /// @brief Ask a scan in progress to stop, from any thread: its disabled-adapter PowerShell
    ///        query is ended at once and no scanComplete follows. It holds until resetCancel().
    void cancel();

    /// @brief Let the next scan run (the controller calls it before starting one).
    void resetCancel();

    /// @brief Format link speed to human-readable string
    [[nodiscard]] static QString formatLinkSpeed(uint64_t bps);

    /// @brief The link speed an adapter reports, or 0 when it reports none (Windows gives a
    ///        disconnected adapter the largest 64-bit value).
    [[nodiscard]] static uint64_t knownLinkSpeed(uint64_t reported_bps);

    /// @brief Format MAC address bytes to colon-separated string
    [[nodiscard]] static QString formatMacAddress(const unsigned char* addr, std::uint32_t length);

    /// @brief The disabled adapters in Get-NetAdapter's JSON (the shape kDisabledAdaptersScript
    ///        prints), each marked admin_disabled, "Disabled" and not connected. Pure.
    [[nodiscard]] static QVector<NetworkAdapterInfo> parseDisabledAdaptersJson(
        const QByteArray& json);

    /// @brief @p active with every adapter of @p disabled it does not already list appended.
    [[nodiscard]] static QVector<NetworkAdapterInfo> withDisabledAdapters(
        QVector<NetworkAdapterInfo> active, const QVector<NetworkAdapterInfo>& disabled);

    /// @brief One adapter by its exact name, read now from Windows' address list (no signal).
    ///        Empty when no enabled adapter has that name or the list could not be read.
    [[nodiscard]] static std::optional<NetworkAdapterInfo> findAdapter(const QString& name);

Q_SIGNALS:
    void scanComplete(QVector<sak::NetworkAdapterInfo> adapters);
    void errorOccurred(QString error);

private:
    /// @param ok Set true only when GetAdaptersAddresses succeeded; false (with an
    ///        errorOccurred already emitted) when enumeration failed. scan() emits
    ///        scanComplete only on success so a failed enumeration is never reported as a
    ///        complete "0 adapters" scan.
    [[nodiscard]] QVector<NetworkAdapterInfo> enumerateAdapters(bool& ok);

    std::atomic<bool> m_cancelled{false};
};

}  // namespace sak

static_assert(!std::is_copy_constructible_v<sak::NetworkAdapterInspector>,
              "NetworkAdapterInspector must not be copyable.");
