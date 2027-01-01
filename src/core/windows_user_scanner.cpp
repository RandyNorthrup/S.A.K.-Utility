// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/windows_user_scanner.h"

#include "sak/logger.h"

#include <QDir>
#include <QDirIterator>
#include <QProcess>
#include <QStandardPaths>

#include <array>
#include <limits>

#include <windows.h>

#include <lm.h>
#include <sddl.h>
#include <userenv.h>
#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "userenv.lib")

namespace sak {

namespace {
// Level 0 is names only, which is all the scan reads, and the level any account may ask for. The
// profile path and SID each come from their own lookup.
constexpr DWORD kNetUserInfoNamesLevel = 0;
constexpr int kWindowsAccountBufferChars = 256;
constexpr int kProfileSizeEstimateFileLimit = 1000;
constexpr int kFolderSelectionFileLimit = 10'000;

/// The size and number of the first @p file_limit files under a folder, in QDirIterator's order.
struct FolderTally {
    qint64 size_bytes{0};
    int file_count{0};
    bool cancelled{false};
};

FolderTally tallyFolder(const QString& folder_path,
                        int file_limit,
                        const std::function<bool()>& cancelled) {
    FolderTally tally;
    bool saturated = false;
    QDirIterator it(folder_path, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext() && tally.file_count < file_limit) {
        if (cancelled && cancelled()) {
            tally.cancelled = true;
            return tally;
        }
        it.next();
        const qint64 sz = it.fileInfo().size();
        // Saturate rather than overflow: file sizes are attacker-influenceable metadata
        // (e.g. a crafted sparse file reporting a near-INT64_MAX logical size), and signed
        // qint64 overflow is undefined behavior.
        if (sz > 0 && !saturated) {
            if (tally.size_bytes > std::numeric_limits<qint64>::max() - sz) {
                tally.size_bytes = std::numeric_limits<qint64>::max();
                saturated = true;
            } else {
                tally.size_bytes += sz;
            }
        }
        ++tally.file_count;
    }
    return tally;
}
}  // namespace

WindowsUserScanner::WindowsUserScanner(QObject* parent) : QObject(parent) {}

QVector<UserProfile> WindowsUserScanner::scanUsers() {
    // Convenience overload for callers that do not track completeness. It must NOT let a hard
    // enumeration failure pass as a genuine empty user set: scanUsers(bool&) already clears the
    // list and reports queryOk == false on a NetUserEnum failure, so surface that failure here
    // instead of silently returning an ambiguous empty vector.
    bool queryOk = false;
    QVector<UserProfile> profiles = scanUsers(queryOk);
    if (!queryOk) {
        sak::logError(
            "WindowsUserScanner::scanUsers(): enumeration failed; the empty result "
            "must not be read as 'no users found'");
    }
    return profiles;
}

QVector<UserProfile> WindowsUserScanner::scanUsers(bool& queryOk) {
    QVector<UserProfile> profiles;

    // enumerateWindowsUsers returns false only on a hard NetUserEnum failure. A drained-but-empty
    // enumeration returns true: that is a genuine "no matching accounts", not a failed read.
    queryOk = enumerateWindowsUsers(profiles, true);

    return profiles;
}

QVector<UserProfile> WindowsUserScanner::scanUserAccounts(bool& query_ok) {
    QVector<UserProfile> profiles;
    query_ok = enumerateWindowsUsers(profiles, false);
    return profiles;
}

bool WindowsUserScanner::readAccount(const wchar_t* name,
                                     const QString& current_user_lower,
                                     UserProfile& profile) {
    profile.username = QString::fromWCharArray(name);
    profile.profile_path = getProfilePath(profile.username);
    if (profile.profile_path.isEmpty() || !QDir(profile.profile_path).exists()) {
        return false;
    }
    profile.sid = getUserSID(profile.username);
    if (profile.sid.isEmpty()) {
        // Surface, do not silently swallow: the SID drives later ownership/permission
        // operations, so a profile recorded without one must be visibly flagged.
        sak::logWarning("Could not resolve SID for user {}; profile recorded without a SID",
                        profile.username.toStdString());
    }
    profile.is_current_user = (profile.username.toLower() == current_user_lower);
    return true;
}

void WindowsUserScanner::setCancelCheck(std::function<bool()> cancelled) {
    m_cancelled = std::move(cancelled);
}

bool WindowsUserScanner::cancelRequested() const {
    return m_cancelled && m_cancelled();
}

void WindowsUserScanner::sizeProfile(UserProfile& profile) const {
    profile.total_size_estimated = estimateProfileSize(profile.profile_path, m_cancelled);
    profile.folder_selections = getDefaultFolderSelections(profile.profile_path, m_cancelled);
}

bool WindowsUserScanner::enumerateWindowsUsers(QVector<UserProfile>& profiles, bool with_sizes) {
    // scanUsers(bool&) is the only caller and declares profiles as a fresh local.
    Q_ASSERT(profiles.isEmpty());
    const QString currentUserLower = getCurrentUsername().toLower();
    DWORD resumeHandle = 0;
    NET_API_STATUS status = NERR_Success;

    // Drain every page: NetUserEnum returns ERROR_MORE_DATA (not failure) when the SAM has
    // more normal accounts than fit one MAX_PREFERRED_LENGTH buffer. The single-call version
    // accepted that status and scanned only the first page, silently dropping later users.
    do {
        LPUSER_INFO_0 userInfo = nullptr;
        DWORD entriesRead = 0;
        DWORD totalEntries = 0;
        status = NetUserEnum(nullptr,                // local computer
                             kNetUserInfoNamesLevel,
                             FILTER_NORMAL_ACCOUNT,  // normal user accounts only
                             reinterpret_cast<LPBYTE*>(&userInfo),
                             MAX_PREFERRED_LENGTH,
                             &entriesRead,
                             &totalEntries,
                             &resumeHandle);
        if (status != NERR_Success && status != ERROR_MORE_DATA) {
            // Surface the exact failure instead of returning a silently-partial list: the
            // caller's queryOk already flips false, but the concrete status was being lost.
            sak::logError("NetUserEnum failed; user enumeration incomplete (status {})",
                          QString::number(status).toStdString());
            // Fail closed: drop any profiles gathered from earlier pages so a caller that
            // ignores queryOk cannot mistake a partial (failed) enumeration for a complete one.
            profiles.clear();
            return false;
        }
        for (DWORD i = 0; i < entriesRead; ++i) {
            if (cancelRequested()) {
                // A stopped scan is not a list of users: hand back none, as a failed one does.
                sak::logInfo("User scan stopped on request; no profiles returned");
                NetApiBufferFree(userInfo);
                profiles.clear();
                return false;
            }
            UserProfile profile;
            if (!readAccount(userInfo[i].usri0_name, currentUserLower, profile)) {
                continue;
            }
            if (with_sizes) {
                sizeProfile(profile);
            }
            profiles.append(profile);
            Q_EMIT userFound(profile.username);
            Q_EMIT scanProgress(static_cast<int>(profiles.size()), static_cast<int>(totalEntries));
        }
        NetApiBufferFree(userInfo);
    } while (status == ERROR_MORE_DATA);
    if (cancelRequested()) {
        sak::logInfo("User scan stopped on request; no profiles returned");
        profiles.clear();
        return false;
    }
    return true;
}

QString WindowsUserScanner::getCurrentUsername() {
    std::array<wchar_t, kWindowsAccountBufferChars> username{};
    DWORD size = kWindowsAccountBufferChars;
    if (GetUserNameW(username.data(), &size) != 0) {
        return QString::fromWCharArray(username.data());
    }
    return {};
}

QString WindowsUserScanner::getUserSID(const QString& username) {
    if (username.isEmpty()) {
        // Fail closed: an empty name is no account. LookupAccountNameW does not reliably fail on
        // one -- it can resolve to the local domain -- and callers use the returned SID to take
        // ownership and set permissions, so a non-user SID must never leave here.
        return {};
    }
    // Try to lookup SID using LookupAccountName
    const auto* usernameW = reinterpret_cast<const wchar_t*>(username.utf16());
    PSID sid = nullptr;
    DWORD sidSize = 0;
    std::array<wchar_t, kWindowsAccountBufferChars> domain{};
    DWORD domainSize = kWindowsAccountBufferChars;
    SID_NAME_USE sid_type = SidTypeUnknown;

    // First call to get required buffer size
    LookupAccountNameW(
        nullptr, usernameW, nullptr, &sidSize, domain.data(), &domainSize, &sid_type);

    if (sidSize == 0) {
        return {};
    }

    sid = static_cast<PSID>(LocalAlloc(LPTR, sidSize));
    if (sid == nullptr) {
        return {};
    }
    domainSize = kWindowsAccountBufferChars;

    if (LookupAccountNameW(
            nullptr, usernameW, sid, &sidSize, domain.data(), &domainSize, &sid_type) == 0) {
        LocalFree(sid);
        return {};
    }

    LPWSTR sidString = nullptr;
    if (ConvertSidToStringSidW(sid, &sidString) == 0) {
        LocalFree(sid);
        return {};
    }

    QString result = QString::fromWCharArray(sidString);
    LocalFree(sidString);
    LocalFree(sid);
    return result;
}

namespace {

/// @brief Expand a registry path value, handling REG_EXPAND_SZ environment variables
QString expandRegistryPath(const wchar_t* profile_dir, DWORD value_type) {
    // lookupRegistryProfilePath is the only caller and passes its own stack buffer.
    Q_ASSERT(profile_dir);
    if (value_type != REG_EXPAND_SZ) {
        return QString::fromWCharArray(profile_dir);
    }
    std::array<wchar_t, MAX_PATH> expanded_path{};
    DWORD const expanded_len =
        ExpandEnvironmentStringsW(profile_dir, expanded_path.data(), MAX_PATH);
    if (expanded_len > 0 && expanded_len <= MAX_PATH) {
        return QString::fromWCharArray(expanded_path.data());
    }
    // Fail closed: a failed or overflowing expansion must NOT fall back to the raw,
    // unexpanded %VAR% text -- that would let malformed registry data become a profile path.
    return {};
}

/// @brief Look up a user's profile path from the registry using their SID
QString lookupRegistryProfilePath(const QString& sid) {
    // getProfilePath is the only caller and returns early on an empty SID.
    Q_ASSERT(!sid.isEmpty());
    const QString regPath =
        QString(R"(SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\%1)").arg(sid);
    HKEY hKey = nullptr;
    LONG result = RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, reinterpret_cast<LPCWSTR>(regPath.utf16()), 0, KEY_READ, &hKey);

    if (result != ERROR_SUCCESS) {
        return {};
    }

    std::array<wchar_t, MAX_PATH> profile_dir{};
    DWORD buffer_size = sizeof(profile_dir);
    DWORD value_type = 0;

    result = RegQueryValueExW(hKey,
                              L"ProfileImagePath",
                              nullptr,
                              &value_type,
                              reinterpret_cast<LPBYTE>(profile_dir.data()),
                              &buffer_size);

    RegCloseKey(hKey);

    if (result != ERROR_SUCCESS) {
        return {};
    }
    if (value_type != REG_SZ && value_type != REG_EXPAND_SZ) {
        return {};
    }
    // RegQueryValueExW does NOT guarantee the returned string is NUL-terminated and can fill
    // the whole buffer; bound the read by the returned byte count and force a terminator so
    // expandRegistryPath / ExpandEnvironmentStringsW / fromWCharArray never read past
    // profile_dir. Reject a malformed length or one that left no room to terminate.
    if (buffer_size == 0 || (buffer_size % sizeof(wchar_t)) != 0 ||
        buffer_size > sizeof(profile_dir)) {
        return {};
    }
    const DWORD char_count = buffer_size / sizeof(wchar_t);
    if (char_count >= MAX_PATH) {
        return {};  // no slot left to terminate safely -> treat as hostile/malformed
    }
    profile_dir.at(char_count) = L'\0';

    QString registry_path = expandRegistryPath(profile_dir.data(), value_type);
    if (QDir(registry_path).exists()) {
        return registry_path;
    }
    return {};
}

}  // anonymous namespace

QString WindowsUserScanner::getProfilePath(const QString& username) {
    if (username.isEmpty()) {
        // Fail closed: with no name the standard-location path built below collapses to the
        // profiles root itself, which exists -- so an empty name would resolve to the parent
        // of every user's profile instead of reporting "not found".
        return {};
    }

    // AUTHORITATIVE source first: the SID -> ProfileImagePath registry mapping is where a
    // profile actually lives. A relocated profile is correct ONLY there, so it must win over
    // the guessed <SystemDrive>\Users\<name> location (no guessed-default preferred over the
    // authoritative source). lookupRegistryProfilePath already fails closed when the path it
    // names does not exist, so a stale registry entry falls through to the standard location.
    const QString sid = getUserSID(username);
    if (!sid.isEmpty()) {
        const QString registry_path = lookupRegistryProfilePath(sid);
        if (!registry_path.isEmpty()) {
            return registry_path;
        }
    }

    // Standard location only as a SECONDARY, when the authoritative lookup yielded nothing
    // Still gated by existence so a nonexistent guess is reported as
    // "not found" rather than returned.
    // No 'C:' fallback: an unset SystemDrive means the standard location cannot be resolved,
    // so report "not found" rather than guess a drive letter. The guess is not merely
    // redundant -- on a machine whose system drive is not C: but which happens to have a
    // C:\Users\Username, guessing C: would return a path that is NOT this user's profile. This
    // matches UserProfileRestoreWorker::resolveCreateNewUser, which refuses the same guess,
    // and the no-guessed-default rule already applied to the authoritative lookup above.
    const QString systemDrive = QString::fromLocal8Bit(qgetenv("SystemDrive"));
    if (systemDrive.isEmpty()) {
        return {};
    }
    const QString standardPath = systemDrive + "\\Users\\" + username;
    if (QDir(standardPath).exists()) {
        return standardPath;
    }
    return {};
}

qint64 WindowsUserScanner::sumFolderFileSizes(const QString& folder_path,
                                              int file_limit,
                                              const std::function<bool()>& cancelled) {
    return tallyFolder(folder_path, file_limit, cancelled).size_bytes;
}

qint64 WindowsUserScanner::estimateProfileSize(const QString& profile_path,
                                               const std::function<bool()>& cancelled) {
    // Public static, so profile_path arrives from another translation unit. An empty one
    // would build "/Documents", "/Desktop" and so on, which QDir resolves against the
    // current drive root -- the function would happily size an unrelated tree and report
    // it as a user's profile. 0 is already this function's answer for a profile with
    // nothing in it.
    if (profile_path.isEmpty()) {
        return 0;
    }

    qint64 totalSize = 0;

    // Quick estimate by scanning main folders (non-recursive)
    const QStringList mainFolders = {
        "Documents",
        "Desktop",
        "Pictures",
        "Videos",
        "Music",
        "Downloads",
    };

    for (const QString& folder : mainFolders) {
        const QString folder_path = profile_path + "/" + folder;
        if (!QDir(folder_path).exists()) {
            continue;
        }

        QDirIterator it(folder_path, QDir::Files, QDirIterator::Subdirectories);
        int fileCount = 0;
        while (it.hasNext() && fileCount < kProfileSizeEstimateFileLimit) {
            if (cancelled && cancelled()) {
                return totalSize;  // The caller drops a stopped scan's numbers.
            }
            it.next();
            const qint64 sz = it.fileInfo().size();
            // Saturate rather than overflow (see sumFolderFileSizes): signed qint64
            // overflow on attacker-influenceable file sizes is undefined behavior.
            if (sz > 0) {
                if (totalSize > std::numeric_limits<qint64>::max() - sz) {
                    return std::numeric_limits<qint64>::max();
                }
                totalSize += sz;
            }
            fileCount++;
        }
    }

    return totalSize;
}

QVector<FolderSelection> WindowsUserScanner::getDefaultFolderSelections(
    const QString& profile_path, const std::function<bool()>& cancelled) {
    QVector<FolderSelection> selections;

    const auto create_selection = [&](FolderType type,
                                      const QString& displayName,
                                      const QString& relativePath,
                                      bool selected) {
        FolderSelection sel;
        sel.type = type;
        sel.display_name = displayName;
        sel.relative_path = relativePath;
        sel.selected = selected;
        sel.include_patterns = QStringList{"*"};
        sel.exclude_patterns = QStringList();

        // Calculate size if folder exists
        sel.size_bytes = 0;
        sel.file_count = 0;
        const QString full_path = profile_path + "/" + relativePath;
        if (QDir(full_path).exists()) {
            // Size THIS folder directly. estimateProfileSize expects a profile
            // ROOT and scans its standard subfolders, so calling it on a single
            // folder (e.g. .../Documents) looked for .../Documents/Documents and
            // reported 0 for almost every selection.
            // One walk gives both: the size and the count of the same first files. Two walks
            // (one to size, one to count) read every file's entry twice.
            const FolderTally tally = tallyFolder(full_path, kFolderSelectionFileLimit, cancelled);
            sel.size_bytes = tally.size_bytes;
            sel.file_count = tally.file_count;
        }

        selections.append(sel);
    };

    // Standard folders (selected by default)
    create_selection(FolderType::Documents, "Documents", "Documents", true);
    create_selection(FolderType::Desktop, "Desktop", "Desktop", true);
    create_selection(FolderType::Pictures, "Pictures", "Pictures", true);
    create_selection(FolderType::Downloads, "Downloads", "Downloads", true);

    // Optional folders (not selected by default)
    create_selection(FolderType::Videos, "Videos", "Videos", false);
    create_selection(FolderType::Music, "Music", "Music", false);
    create_selection(FolderType::Favorites, "Favorites", "Favorites", false);

    // AppData (selective, not selected by default)
    create_selection(FolderType::AppData_Roaming, "AppData (Roaming)", "AppData\\Roaming", false);
    create_selection(FolderType::AppData_Local, "AppData (Local)", "AppData\\Local", false);

    return selections;
}

}  // namespace sak
