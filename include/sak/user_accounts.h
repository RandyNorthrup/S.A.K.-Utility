// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/system_records.h"

#include <QString>
#include <QStringList>
#include <QVector>

/// @file user_accounts.h
/// @brief Whose data a scan reads: the person signed in at the PC, and every account whose
///        registry hive Windows already has loaded.
///
/// S.A.K. runs elevated, and an elevated process can belong to another administrator, named at the
/// UAC prompt, whose %APPDATA% and HKEY_CURRENT_USER are not the person's at the PC. The signed-in
/// person is the owner of this session's explorer.exe (WinAppMigrator's path_utils::signed_in_user,
/// MIT, Copyright (c) 2026 Randy Northrup; see THIRD_PARTY_LICENSES.md). Other accounts are read
/// through HKEY_USERS\<SID> when Windows has their hive loaded, with their folders from
/// ProfileList.
///
/// An account whose hive is not loaded (nobody signed in to it) is read by loading its NTUSER.DAT
/// for the length of the read under a lease (hive_lease.h; owner ruling 2026-11-17).
namespace sak {

/// An account and where its profile is.
struct UserAccount {
    QString sid;
    QString profile_folder;  ///< from ProfileList; empty when it could not be read
};

/// Who is signed in, from the owners of this session's explorer.exe processes: the one owner when
/// they all agree; the account running this when the session has no desktop at all (a scheduled
/// task, ssh, a build agent: no one else it could be meant for); otherwise nobody, with @p whyNot
/// saying why (more than one owner, or none in a session that has a desktop). Pure.
[[nodiscard]] QString signedInUserFrom(const QStringList& explorer_owner_sids,
                                       bool session_has_desktop,
                                       const QString& process_sid,
                                       QString& why_not);

/// The signed-in person on this PC (signedInUserFrom over the live session), with their profile
/// folder from @p records' ProfileList. An empty sid, with @p whyNot, when it cannot be told.
[[nodiscard]] UserAccount signedInUser(const SystemRecords& records, QString& why_not);

/// Every ordinary account (S-1-5-21-...) whose hive is loaded under HKEY_USERS, with its profile
/// folder. Classes hives and Windows' own accounts are left out.
[[nodiscard]] QVector<UserAccount> loadedUserHives(const SystemRecords& records);

/// @p sid's profile folder from ProfileList, or empty.
[[nodiscard]] QString profileFolderOf(const SystemRecords& records, const QString& sid);

/// An ordinary account whose hive Windows has not loaded, and the hive file to lease-load it from.
struct UnloadedAccount {
    QString sid;
    QString profile_folder;
    QString hive_file;  ///< <profile>\NTUSER.DAT
};

/// Every ordinary account (S-1-5-21-...) in ProfileList whose hive is not loaded under
/// HKEY_USERS and whose NTUSER.DAT is there, from @p records.
[[nodiscard]] QVector<UnloadedAccount> unloadedUserHives(const SystemRecords& records);

/// The ordinary account (S-1-5-21-...) a key path names under HKEY_USERS ("HKU\<SID>\..." or
/// "HKEY_USERS\<SID>\..."), or empty for any other path. Pure.
[[nodiscard]] QString accountSidOfRegistryPath(const QString& key_path);

/// Which other account a leftover's path belongs to: a key under HKEY_USERS\<SID>, or a file in
/// that account's profile folder. Read once from ProfileList; "other" is any ordinary account
/// but the one this process runs as.
class AccountPaths {
public:
    [[nodiscard]] static AccountPaths read(const SystemRecords& records);
    /// The other account @p path belongs to, or empty (the machine's, or this account's).
    [[nodiscard]] QString ownerOf(const QString& path) const;

private:
    QString m_own_sid;
    QVector<UserAccount> m_others;  ///< every other ordinary account with a profile folder
};

/// @p sid's account name ("PC\name"), or @p sid itself when Windows cannot name it. Live.
[[nodiscard]] QString accountDisplayName(const QString& sid);

}  // namespace sak
