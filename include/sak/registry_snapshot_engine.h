// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file registry_snapshot_engine.h
/// @brief Registry key snapshot capture for leftover detection

#pragma once

#include "sak/advanced_uninstall_types.h"

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <type_traits>

#include <windows.h>

namespace sak {

/// What reading one key of the walk found.
struct RegistryWalkKey {
    enum class State : std::uint8_t {
        Opened,      ///< read: its children are in @c children
        Missing,     ///< gone between its parent's listing and the open (not a gap)
        Link,        ///< a registry symbolic link: never followed
        Unreadable,  ///< could not be opened; @c error says why
    };
    State state = State::Missing;
    LONG error = 0;        ///< the Win32 error of an Unreadable key
    QStringList children;  ///< an Opened key's immediate subkey names
    QString child_gap;     ///< why the child list may be incomplete (empty when it is not)
};

/// Where the walk reads keys from: the live registry, or a test's own tree.
class RegistryWalkSource {
public:
    RegistryWalkSource() = default;
    virtual ~RegistryWalkSource() = default;
    RegistryWalkSource(const RegistryWalkSource&) = delete;
    RegistryWalkSource& operator=(const RegistryWalkSource&) = delete;
    RegistryWalkSource(RegistryWalkSource&&) = delete;
    RegistryWalkSource& operator=(RegistryWalkSource&&) = delete;

    /// Read @p subkey of @p hiveName ("HKLM" or "HKCU") without following a link.
    [[nodiscard]] virtual RegistryWalkKey read(const QString& hive_name,
                                               const QString& subkey) const = 0;
};

/// What a capture could not read, named (path and reason). Empty means the snapshot is complete
/// within its bounds.
struct RegistrySnapshotGaps {
    QStringList named;  ///< the first few, each "HKLM\\SOFTWARE\\X: access denied"
    int count = 0;      ///< all of them
    /// For a report: the first named gap, and how many more there were.
    [[nodiscard]] QString summary() const;
};

/// @brief Captures a snapshot of registry keys under monitored paths
///
/// Used before and after uninstallation to identify registry keys that survived
/// the native uninstaller -- potential leftovers that should be cleaned. The
/// before/after diff is performed by the caller (LeftoverScanner::scanRegistryDiff).
class RegistrySnapshotEngine {
public:
    RegistrySnapshotEngine() = default;
    ~RegistrySnapshotEngine() = default;
    RegistrySnapshotEngine(const RegistrySnapshotEngine&) = delete;
    RegistrySnapshotEngine& operator=(const RegistrySnapshotEngine&) = delete;
    RegistrySnapshotEngine(RegistrySnapshotEngine&&) = default;
    RegistrySnapshotEngine& operator=(RegistrySnapshotEngine&&) = default;

    /// @brief Capture a snapshot of registry keys under monitored paths
    ///
    /// The walk is deliberately bounded, and the bounds are part of the contract:
    /// kDefaultMaxDepth levels below each monitored root, a per-key child budget, a total
    /// key budget, and HKLM\\SOFTWARE\\Classes excluded outright. Keys below the depth cap
    /// are out of scope for leftover detection rather than a failure; hitting a breadth or
    /// total budget IS a failure, because real keys were then dropped.
    ///
    /// Registry symbolic links (REG_LINK) are never followed and never recorded, so a cleanup
    /// can never be pointed at one; what lies behind a link is outside the monitored subtree,
    /// so a link is not a gap either (Windows ships dozens: WOW6432Node's shared keys,
    /// HKCU\\Software\\Classes). A key at the last level that will not open is recorded by the
    /// name its parent's listing gave and is not a gap: its children are beyond the depth cap,
    /// so a key there that no administrator may open (Windows has some) costs the snapshot
    /// nothing; a change in its child list is not a gap either, for the same reason.
    ///
    /// @param reliable Optional out-param. Set FALSE when anything within the bounds could
    ///        not be read (a key that would not open, a child list that failed or changed, a
    ///        breadth or total budget), so a PARTIAL snapshot is never consumed as an
    ///        authoritative, complete one. Null preserves the caller not caring -- any caller
    ///        that acts on the diff must pass it and honor it.
    /// @param gaps Optional out-param: what could not be read, named.
    /// @return Set of full key paths (e.g., "HKLM\\SOFTWARE\\CompanyName\\Product")
    [[nodiscard]] static QSet<QString> captureSnapshot(bool* reliable = nullptr,
                                                       RegistrySnapshotGaps* gaps = nullptr);

    /// captureSnapshot over @p source (the live registry by default; a test's tree).
    [[nodiscard]] static QSet<QString> captureSnapshotFrom(const RegistryWalkSource& source,
                                                           bool* reliable,
                                                           RegistrySnapshotGaps* gaps);

private:
    static constexpr int kDefaultMaxDepth = 3;

    /// @brief Monitored registry paths for snapshots
    [[nodiscard]] static const QStringList& monitoredPaths();
};

// -- Compile-Time Invariants -------------------------------------------------

static_assert(!std::is_copy_constructible_v<RegistrySnapshotEngine>,
              "RegistrySnapshotEngine must not be copy-constructible.");

}  // namespace sak
