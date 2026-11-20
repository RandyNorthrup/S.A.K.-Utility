// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>
#include <QStringList>

#include <expected>
#include <memory>

/// @file hive_lease.h
/// @brief Loading a registry hive Windows has not loaded, for as long as S.A.K. reads it.
///
/// Owner ruling, 2026-11-17: S.A.K. may temporarily load another account's hive (an account not
/// signed in) and the hives copied from an offline Windows. A hive is loaded under a lease-named
/// key, HKEY_USERS\SAK_<16 hex digits>, never under the account's own SID (so it is never taken
/// for a signed-in account), and is always unloaded when the lease ends. A run that crashed leaves
/// its lease mounted; the sweep at the start of the next Advanced Uninstall run unloads every key
/// with that exact shape, and nothing else.
///
/// While a lease for an account is held, S.A.K.'s registry access (system_records.h) reads
/// HKEY_USERS\<SID>\... through the lease's key, so the rest of Advanced Uninstall names the
/// account's keys by its SID whether Windows or S.A.K. loaded the hive.
namespace sak {

/// Loads and unloads hives under HKEY_USERS. The live one enables the backup and restore
/// privileges only for the call; tests hand in their own.
class HiveLoader {
public:
    HiveLoader() = default;
    virtual ~HiveLoader() = default;
    HiveLoader(const HiveLoader&) = delete;
    HiveLoader& operator=(const HiveLoader&) = delete;
    HiveLoader(HiveLoader&&) = delete;
    HiveLoader& operator=(HiveLoader&&) = delete;

    /// Load @p hiveFile as HKEY_USERS\@p mountName. Empty on success, otherwise why not.
    [[nodiscard]] virtual QString load(const QString& mount_name, const QString& hive_file) = 0;
    /// Unload HKEY_USERS\@p mountName. Empty on success, otherwise why not.
    [[nodiscard]] virtual QString unload(const QString& mount_name) = 0;
    /// The names under HKEY_USERS now.
    [[nodiscard]] virtual QStringList mounted() const = 0;
};

/// The live loader (RegLoadKeyW / RegUnLoadKeyW). Needs an elevated token.
[[nodiscard]] std::unique_ptr<HiveLoader> makeLiveHiveLoader();

/// A fresh lease name: "SAK_" and 16 random hex digits.
[[nodiscard]] QString newLeaseName();
/// Whether @p name has exactly a lease's shape (what the sweep may unload).
[[nodiscard]] bool isLeaseName(const QString& name);

/// One loaded hive, unloaded when this ends (or by release()).
class HiveLease {
public:
    /// Load @p hiveFile under a new lease name. When @p accountSid is given, S.A.K.'s registry
    /// access reads HKEY_USERS\<accountSid> through it while the lease is held.
    [[nodiscard]] static std::expected<std::unique_ptr<HiveLease>, QString> acquire(
        HiveLoader& loader, const QString& hive_file, const QString& account_sid = {});

    HiveLease(const HiveLease&) = delete;
    HiveLease& operator=(const HiveLease&) = delete;
    HiveLease(HiveLease&&) = delete;
    HiveLease& operator=(HiveLease&&) = delete;
    ~HiveLease();

    /// The key it is loaded under, below HKEY_USERS ("SAK_0123456789abcdef").
    [[nodiscard]] const QString& mountName() const { return m_mount; }
    /// Unload now. Empty on success, otherwise why not (the sweep unloads it next run).
    QString release();

private:
    HiveLease(HiveLoader& loader, QString mount, QString account_sid);

    HiveLoader& m_loader;
    QString m_mount;
    QString m_account_sid;
    bool m_released = false;
};

/// What the sweep did.
struct LeaseSweep {
    QStringList unloaded;  ///< lease keys a previous run left loaded, now unloaded
    QStringList failed;    ///< ones that would not unload, and why
};

/// Unload every lease key a previous run left under HKEY_USERS (a crash between load and
/// unload). Touches no key without a lease's exact shape.
[[nodiscard]] LeaseSweep sweepLeftoverLeases(HiveLoader& loader);

/// HKEY_USERS-relative @p path with a leased account's SID replaced by its lease key; any other
/// path as it is. Used by system_records.cpp for every HKEY_USERS access.
[[nodiscard]] QString leasedUsersPath(const QString& path);
/// Whether a lease for @p accountSid is held now.
[[nodiscard]] bool accountHiveLeased(const QString& account_sid);

}  // namespace sak
