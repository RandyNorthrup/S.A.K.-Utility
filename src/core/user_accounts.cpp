// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file user_accounts.cpp
/// @brief The signed-in person (explorer.exe's owner) and the accounts whose hives are loaded.

#include "sak/user_accounts.h"

#include <QRegularExpression>

#include <array>
#include <vector>

#include <windows.h>

#include <sddl.h>
#include <tlhelp32.h>

namespace sak {

namespace {

constexpr qsizetype kDriveLength = 2;  // "C:"
constexpr DWORD kAccountNameChars = 256;
QString kProfileList() {
    return QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList");
}

QString sidOfProcess(DWORD pid) {
    auto* const process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return {};
    }
    HANDLE token = nullptr;
    QString sid;
    if (OpenProcessToken(process, TOKEN_QUERY, &token) != FALSE) {
        DWORD bytes = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
        std::vector<BYTE> buffer(bytes);
        LPWSTR text = nullptr;
        if (bytes > 0 &&
            GetTokenInformation(token, TokenUser, buffer.data(), bytes, &bytes) != FALSE &&
            ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(buffer.data())->User.Sid,
                                   &text) != FALSE) {
            sid = QString::fromWCharArray(text);
            LocalFree(text);
        }
        CloseHandle(token);
    }
    CloseHandle(process);
    return sid;
}

/// The owners of the explorer.exe processes in this process's session.
QStringList explorerOwnersInThisSession() {
    DWORD session = 0;
    if (ProcessIdToSessionId(GetCurrentProcessId(), &session) == FALSE) {
        return {};
    }
    auto* const snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return {};
    }
    QStringList owners;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more != FALSE;
         more = Process32NextW(snapshot, &entry)) {
        DWORD process_session = 0;
        const bool explorer = QString::fromWCharArray(entry.szExeFile)
                                  .compare(QStringLiteral("explorer.exe"), Qt::CaseInsensitive) ==
                              0;
        if (explorer && ProcessIdToSessionId(entry.th32ProcessID, &process_session) != FALSE &&
            process_session == session) {
            owners.append(sidOfProcess(entry.th32ProcessID));
        }
    }
    CloseHandle(snapshot);
    return owners;
}

/// Whether this process's session shows a desktop: an interactive window station.
bool sessionHasDesktop() {
    auto* const station = GetProcessWindowStation();
    USEROBJECTFLAGS flags{};
    return station != nullptr &&
           GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof(flags), nullptr) != FALSE &&
           (flags.dwFlags & WSF_VISIBLE) != 0;
}

}  // namespace

QString signedInUserFrom(const QStringList& explorer_owner_sids,
                         bool session_has_desktop,
                         const QString& process_sid,
                         QString& why_not) {
    QStringList owners = explorer_owner_sids;
    owners.removeAll(QString());
    owners.removeDuplicates();
    if (owners.size() == 1) {
        return owners.first();
    }
    if (owners.size() > 1) {
        why_not = QStringLiteral("more than one account owns an Explorer in this session");
        return {};
    }
    if (!session_has_desktop) {
        return process_sid;  // no desktop: the account running this is the only one it can mean
    }
    why_not =
        QStringLiteral("no Explorer runs in this session, so who is signed in cannot be told");
    return {};
}

UserAccount signedInUser(const SystemRecords& records, QString& why_not) {
    UserAccount account;
    account.sid = signedInUserFrom(
        explorerOwnersInThisSession(), sessionHasDesktop(), records.currentUserSid(), why_not);
    if (!account.sid.isEmpty()) {
        account.profile_folder = profileFolderOf(records, account.sid);
    }
    return account;
}

QVector<UserAccount> loadedUserHives(const SystemRecords& records) {
    static const QRegularExpression kOrdinaryAccount(QStringLiteral(R"(^S-1-5-21(-\d+)+$)"));
    QVector<UserAccount> accounts;
    for (const QString& sid :
         records.subkeys(RegistryRoot::Users, QString(), RegistryView::Native).value) {
        if (kOrdinaryAccount.match(sid).hasMatch()) {
            accounts.append({.sid = sid, .profile_folder = profileFolderOf(records, sid)});
        }
    }
    return accounts;
}

QString profileFolderOf(const SystemRecords& records, const QString& sid) {
    const auto value = records.value(RegistryRoot::LocalMachine,
                                     kProfileList() + QLatin1Char('\\') + sid,
                                     RegistryView::Native,
                                     QStringLiteral("ProfileImagePath"));
    if (!value.ok()) {
        return {};
    }
    QString folder = value.value.text().trimmed();
    folder.replace(QStringLiteral("%SystemDrive%"),
                   records.windowsDirectory().left(kDriveLength),
                   Qt::CaseInsensitive);
    static const QRegularExpression kLocal(QStringLiteral(R"(^[A-Za-z]:\\.+)"));
    return kLocal.match(folder).hasMatch() ? folder : QString();
}

QVector<UnloadedAccount> unloadedUserHives(const SystemRecords& records) {
    static const QRegularExpression kOrdinaryAccount(QStringLiteral(R"(^S-1-5-21(-\d+)+$)"));
    QVector<UnloadedAccount> accounts;
    for (const QString& sid :
         records.subkeys(RegistryRoot::LocalMachine, kProfileList(), RegistryView::Native).value) {
        if (!kOrdinaryAccount.match(sid).hasMatch()) {
            continue;
        }
        // Loaded already (someone is signed in to it, or a lease of this run holds it).
        if (records.subkeys(RegistryRoot::Users, sid, RegistryView::Native).status ==
            ReadStatus::Ok) {
            continue;
        }
        const QString folder = profileFolderOf(records, sid);
        const QString hive = folder + QStringLiteral("\\NTUSER.DAT");
        if (!folder.isEmpty() && records.isFile(hive)) {
            accounts.append({.sid = sid, .profile_folder = folder, .hive_file = hive});
        }
    }
    return accounts;
}

QString accountSidOfRegistryPath(const QString& key_path) {
    static const QRegularExpression kAccountKey(
        QStringLiteral(R"(^(?:HKU|HKEY_USERS)\\(S-1-5-21(?:-\d+)+)(?:\\|$))"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = kAccountKey.match(key_path);
    return match.hasMatch() ? match.captured(1) : QString();
}

AccountPaths AccountPaths::read(const SystemRecords& records) {
    static const QRegularExpression kOrdinaryAccount(QStringLiteral(R"(^S-1-5-21(-\d+)+$)"));
    AccountPaths paths;
    paths.m_own_sid = records.currentUserSid();
    for (const QString& sid :
         records.subkeys(RegistryRoot::LocalMachine, kProfileList(), RegistryView::Native).value) {
        if (!kOrdinaryAccount.match(sid).hasMatch() ||
            sid.compare(paths.m_own_sid, Qt::CaseInsensitive) == 0) {
            continue;
        }
        const QString folder = profileFolderOf(records, sid);
        if (!folder.isEmpty()) {
            paths.m_others.append({.sid = sid, .profile_folder = folder});
        }
    }
    return paths;
}

QString AccountPaths::ownerOf(const QString& path) const {
    const QString key_account = accountSidOfRegistryPath(path);
    if (!key_account.isEmpty()) {
        return key_account.compare(m_own_sid, Qt::CaseInsensitive) == 0 ? QString() : key_account;
    }
    for (const UserAccount& account : m_others) {
        if (recordPathIsWithin(path, account.profile_folder)) {
            return account.sid;
        }
    }
    return {};
}

QString accountDisplayName(const QString& sid) {
    PSID binary = nullptr;
    if (ConvertStringSidToSidW(reinterpret_cast<LPCWSTR>(sid.utf16()), &binary) == FALSE) {
        return sid;
    }
    std::array<wchar_t, kAccountNameChars> name{};
    std::array<wchar_t, kAccountNameChars> domain{};
    DWORD name_length = kAccountNameChars;
    DWORD domain_length = kAccountNameChars;
    SID_NAME_USE use = SidTypeUnknown;  // written by LookupAccountSidW, read only when it succeeds
    const BOOL found = LookupAccountSidW(
        nullptr, binary, name.data(), &name_length, domain.data(), &domain_length, &use);
    LocalFree(binary);
    if (found == FALSE) {
        return sid;
    }
    return QString::fromWCharArray(domain.data(), static_cast<int>(domain_length)) +
           QLatin1Char('\\') + QString::fromWCharArray(name.data(), static_cast<int>(name_length));
}

}  // namespace sak
