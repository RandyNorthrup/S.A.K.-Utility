// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file temp_dir_check.h
/// @brief A test's temporary folders, removed the way a standard user would remove them.
///
/// QTemporaryDir removes its folder in its destructor and says nothing when it cannot. A folder the
/// test's account cannot delete (one S.A.K. made for SYSTEM and Administrators only, say) or that
/// something still holds open then stays in the person's %TEMP% for good. A suite records each
/// folder in a TempDirCheck and calls check() from cleanup(), which fails instead, naming what was
/// left.
///
/// check() removes on this thread under a copy of the process token with Administrators disabled
/// and its privileges dropped (CreateRestrictedToken), so a CI runner's administrator account fails
/// where an unelevated person's run would. Test code only: no product target includes it.

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <array>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

namespace sak::test {

/// The current user's SID as text ("S-1-5-21-..."), or empty when it cannot be read.
inline QString currentUserSidText() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return {};
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    QString text;
    if (size != 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size) != 0) {
        LPWSTR sid_text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid,
                                   &sid_text) != 0) {
            text = QString::fromWCharArray(sid_text);
            LocalFree(sid_text);
        }
    }
    CloseHandle(token);
    return text;
}

/// Give the current user full control of @p path, which this test made: its owner may always
/// change its permissions. What a test does before it removes a folder S.A.K. made for SYSTEM and
/// Administrators only. True when @p path is missing.
inline bool grantCurrentUserFullControl(const QString& path) {
    if (!QFileInfo::exists(path)) {
        return true;
    }
    const QString sid = currentUserSidText();
    if (sid.isEmpty()) {
        return false;
    }
    const std::wstring sddl = QStringLiteral("D:P(A;OICI;FA;;;%1)").arg(sid).toStdWString();
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr) == 0) {
        return false;
    }
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL dacl = nullptr;
    bool granted = false;
    if (GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) != 0 && present) {
        std::wstring native = QDir::toNativeSeparators(path).toStdWString();
        granted =
            SetNamedSecurityInfoW(native.data(),
                                  SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  nullptr,
                                  nullptr,
                                  dacl,
                                  nullptr) == ERROR_SUCCESS;
    }
    LocalFree(descriptor);
    return granted;
}

/// An impersonation token for this process's user with Administrators disabled and every
/// privilege dropped: a standard user's rights. nullptr when it cannot be made.
inline HANDLE standardUserImpersonationToken() {
    HANDLE process_token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &process_token) == 0) {
        return nullptr;
    }
    std::array<BYTE, SECURITY_MAX_SID_SIZE> administrators{};
    DWORD sid_size = static_cast<DWORD>(administrators.size());
    HANDLE restricted = nullptr;
    if (CreateWellKnownSid(
            WinBuiltinAdministratorsSid, nullptr, administrators.data(), &sid_size) != 0) {
        SID_AND_ATTRIBUTES disable{administrators.data(), 0};
        if (CreateRestrictedToken(process_token,
                                  DISABLE_MAX_PRIVILEGE,
                                  1,
                                  &disable,
                                  0,
                                  nullptr,
                                  0,
                                  nullptr,
                                  &restricted) == 0) {
            restricted = nullptr;
        }
    }
    CloseHandle(process_token);
    if (restricted == nullptr) {
        return nullptr;
    }
    HANDLE impersonation = nullptr;
    if (DuplicateToken(restricted, SecurityImpersonation, &impersonation) == 0) {
        impersonation = nullptr;
    }
    CloseHandle(restricted);
    return impersonation;
}

/// What is still in (or at) @p path, as paths relative to it; empty when @p path is gone.
inline QStringList entriesLeftIn(const QString& path) {
    if (!QFileInfo::exists(path)) {
        return {};
    }
    QStringList left{QStringLiteral(".")};
    QDirIterator entries(path,
                         QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                         QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        left.append(QDir(path).relativeFilePath(entries.next()));
    }
    return left;
}

/// Remove @p path and everything in it as a standard user would. Returns what is still there
/// afterwards (entriesLeftIn), or one line saying why the standard user's token could not be used.
inline QStringList removeAsStandardUser(const QString& path) {
    HANDLE token = standardUserImpersonationToken();
    if (token == nullptr) {
        return {QStringLiteral("no standard user's token: Windows error %1").arg(GetLastError())};
    }
    if (SetThreadToken(nullptr, token) == 0) {
        const DWORD error = GetLastError();
        CloseHandle(token);
        return {QStringLiteral("could not act as a standard user: Windows error %1").arg(error)};
    }
    QDir(path).removeRecursively();
    RevertToSelf();
    CloseHandle(token);
    return entriesLeftIn(path);
}

/// Remove @p path with this process's own rights, giving the current user full control of each
/// folder first: so a check that failed leaves nothing behind when the process can remove it.
inline void forceRemove(const QString& path) {
    if (!QFileInfo::exists(path)) {
        return;
    }
    grantCurrentUserFullControl(path);
    QDirIterator folders(path,
                         QDir::Dirs | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                         QDirIterator::Subdirectories);
    while (folders.hasNext()) {
        grantCurrentUserFullControl(folders.next());
    }
    QDir(path).removeRecursively();
}

/// The temporary folders a suite's tests made, removed and checked from its cleanup().
class TempDirCheck {
public:
    /// Take over removing @p dir: its destructor leaves it, and check() removes it.
    void record(QTemporaryDir& dir) {
        dir.setAutoRemove(false);
        m_paths.append(dir.path());
    }

    /// Remove every recorded folder as a standard user. Returns one line for each that could not be
    /// removed that way, with what was left in it; each is then removed with this process's rights
    /// where it can be, so a failed check leaves nothing behind.
    [[nodiscard]] QStringList check() {
        QStringList failures;
        for (const QString& path : std::as_const(m_paths)) {
            const QStringList left = removeAsStandardUser(path);
            if (!left.isEmpty()) {
                failures.append(
                    QStringLiteral("%1 was left behind (a standard user could not "
                                   "remove it): %2")
                        .arg(QDir::toNativeSeparators(path), left.join(QStringLiteral(", "))));
                forceRemove(path);
            }
        }
        m_paths.clear();
        return failures;
    }

private:
    QStringList m_paths;
};

}  // namespace sak::test
