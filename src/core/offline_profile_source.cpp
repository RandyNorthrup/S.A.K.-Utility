// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/offline_profile_source.h"

#include "sak/app_paths.h"
#include "sak/drive_scanner.h"
#include "sak/elevation_broker.h"
#include "sak/format_utils.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/partition_executor.h"
#include "sak/partition_script_builder.h"
#include "sak/permission_manager.h"
#include "sak/windows_user_scanner.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include <windows.h>

namespace {

// Every buffer, cap and timeout this file needs is named here; the magic-number gate is not
// a suggestion, and a probe buffer is exactly the kind of number that silently truncates.
constexpr DWORD kVolumeNameBufferChars = 512;
constexpr DWORD kMountPathBufferChars = 512;
constexpr int kMountPathQueryAttempts = 3;
constexpr int kMountPathBufferGrowth = 2;
constexpr DWORD kRegistryStringBufferChars = 512;
constexpr DWORD kRegistryKeyBufferChars = 256;
// A SAM account-domain V value is a few hundred bytes; a binary value this file reads is
// refused above this, so a crafted hive cannot make the reader allocate without bound.
constexpr DWORD kRegistryBinaryMaxBytes = 65'536;
constexpr DWORD kVolumeLabelBufferChars = 256;
constexpr DWORD kErrorTextBufferChars = 512;
constexpr size_t kSamSidBytes = 24;  // 1 rev + 1 count + 6 authority + 4 sub-authorities
constexpr int kSidNtAuthority = 5;
constexpr int kSidIdentityAuthority = 21;
constexpr unsigned char kSidRevisionNt = 1;     // the revision byte every NT SID carries
constexpr int kSidMachineSubAuthorities = 4;    // 21 plus the three machine dwords
constexpr size_t kSidAuthorityFieldOffset = 2;  // IdentifierAuthority spans bytes 2..7
constexpr size_t kSidAuthorityFieldBytes = 6;
constexpr int kBitsPerByte = 8;
constexpr int kMachineRidFirst = 1;  // sub[0] is the 21 already checked; dwords follow it
constexpr int kRecoveryKeyDigits = 48;
constexpr int kRecoveryKeyGroupSize = 6;
constexpr int kGuidTailChars = 13;  // the dash-tail of a volume GUID is enough to label it
constexpr int kHelperOutputBytes = 262'144;
constexpr int kScriptTimeoutSeconds = 120;
constexpr int kHelperMessageMaxChars = 2000;
constexpr int kSizeWalkFileCap = 250'000;
constexpr int kSizeWalkDepthCap = 32;
constexpr size_t kUsersListingBufferChars = MAX_PATH + 8;
constexpr int kFileSizeHighShift = 32;  // nFileSizeHigh holds the upper 32 bits of the size
constexpr int kDriveRootChars = 2;      // "X:" -- a drive root is these two characters
// Taking a letter mapping back can be denied while something still holds the volume open
// (antivirus scanning a file just written, the shell enumerating a new volume), so removal
// retries a bounded number of times before it gives up and leaves the letter behind.
constexpr int kLetterRemoveAttempts = 3;
constexpr int kLetterRemoveDelayMs = 200;

// RegLoadKey and RegUnloadKey need SeRestorePrivilege (SE_RESTORE_NAME); there is no
// separate "load registry" privilege in the LSA privilege list. permission_manager.cpp
// enables the same privilege for registry work. The SAM's account keys carry a DACL that
// admits SYSTEM only, so reading them as an administrator also needs SeBackupPrivilege and
// a REG_OPTION_BACKUP_RESTORE open.
constexpr const wchar_t* kLoadHivePrivilegeName = SE_RESTORE_NAME;
/// SeRestorePrivilege and SeBackupPrivilege, held together while a hive is loaded.
constexpr DWORD kHivePrivilegeCount = 2;
constexpr const wchar_t* kBackupReadPrivilegeName = SE_BACKUP_NAME;
constexpr const char* kRecoveryKeyPlaceholder = "<SAK-RECOVERY-KEY-FILE>";

constexpr const char* kUnlockMarker = "SAK-OFFLINE-UNLOCK-OK";

/// @brief FormatMessage for the last Win32 error, in the shape a technician can read.
QString winErrorText(const QString& action) {
    wchar_t buffer[kErrorTextBufferChars] = {};
    const DWORD code = GetLastError();
    const DWORD written = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                         nullptr,
                                         code,
                                         0,
                                         buffer,
                                         kErrorTextBufferChars,
                                         nullptr);
    QString text = QString::fromWCharArray(buffer, static_cast<qsizetype>(written));
    while (text.endsWith(QLatin1Char('\r')) || text.endsWith(QLatin1Char('\n'))) {
        text.chop(1);
    }
    if (text.isEmpty()) {
        text = QStringLiteral("Win32 error %1").arg(code);
    }
    return QStringLiteral("%1 failed: %2").arg(action, text);
}

QString registryErrorText(const QString& action, LSTATUS status) {
    wchar_t buffer[kErrorTextBufferChars] = {};
    const DWORD written = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                         nullptr,
                                         static_cast<DWORD>(status),
                                         0,
                                         buffer,
                                         kErrorTextBufferChars,
                                         nullptr);
    QString text = QString::fromWCharArray(buffer, static_cast<qsizetype>(written));
    while (text.endsWith(QLatin1Char('\r')) || text.endsWith(QLatin1Char('\n'))) {
        text.chop(1);
    }
    if (text.isEmpty()) {
        text = QStringLiteral("registry status %1").arg(static_cast<int>(status));
    }
    return QStringLiteral("%1 failed: %2").arg(action, text);
}

// The state one HivePrivilegeHold shares with the others, and the mutex that guards it. The token
// is the process's, so the holders share ONE state: the first of them records what the token
// looked like before S.A.K. switched anything, and only the last one puts it back -- to what it
// recorded, which means a privilege PermissionManager (or anything else) had already enabled stays
// enabled, and a privilege this machinery enabled is switched off. Ref-counting the state (rather
// than a weak_ptr that expires before the destructor runs) is what keeps a concurrent acquire()
// from seeing "already enabled", recording nothing, and losing the privilege.
struct HiveHoldState {
    struct TwoPrivileges {
        DWORD PrivilegeCount;
        LUID_AND_ATTRIBUTES Privileges[kHivePrivilegeCount];
    };

    ~HiveHoldState() {
        if (token != nullptr && started) {
            // before holds exactly the privileges this machinery switched, at the values they
            // had before the first hold. One PermissionManager enabled for the whole process
            // meanwhile (a restore worker started during a scan) stays enabled.
            const wchar_t* const names[kHivePrivilegeCount] = {kLoadHivePrivilegeName,
                                                               kBackupReadPrivilegeName};
            for (DWORD index = 0; index < kHivePrivilegeCount; ++index) {
                if (sak::PermissionManager::keepsPrivilegeEnabled(names[index])) {
                    before.Privileges[index].Attributes = SE_PRIVILEGE_ENABLED;
                }
            }
            AdjustTokenPrivileges(
                token, FALSE, reinterpret_cast<TOKEN_PRIVILEGES*>(&before), 0, nullptr, nullptr);
        }
        if (token != nullptr) {
            CloseHandle(token);
        }
    }

    QString enableAndRecord() {
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token) ==
            0) {
            token = nullptr;
            return winErrorText(QStringLiteral("open this process token"));
        }
        TwoPrivileges wanted = {};
        wanted.PrivilegeCount = kHivePrivilegeCount;
        before.PrivilegeCount = kHivePrivilegeCount;
        if (!LookupPrivilegeValueW(nullptr, kLoadHivePrivilegeName, &wanted.Privileges[0].Luid) ||
            !LookupPrivilegeValueW(nullptr, kBackupReadPrivilegeName, &wanted.Privileges[1].Luid)) {
            return winErrorText(QStringLiteral("look up the backup and restore privileges"));
        }
        wanted.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        wanted.Privileges[1].Attributes = SE_PRIVILEGE_ENABLED;
        before.Privileges[0].Luid = wanted.Privileges[0].Luid;
        before.Privileges[1].Luid = wanted.Privileges[1].Luid;
        DWORD previous_size = sizeof(before);
        if (!AdjustTokenPrivileges(token,
                                   FALSE,
                                   reinterpret_cast<TOKEN_PRIVILEGES*>(&wanted),
                                   sizeof(before),
                                   reinterpret_cast<TOKEN_PRIVILEGES*>(&before),
                                   &previous_size)) {
            return winErrorText(QStringLiteral("enable the backup and restore privileges"));
        }
        started = true;
        if (GetLastError() == ERROR_NOT_ALL_ASSIGNED) {
            return QStringLiteral(
                "Administrator access with the backup and restore privileges is required to "
                "read an offline registry hive.");
        }
        return {};
    }

    HANDLE token{nullptr};
    TwoPrivileges before{};  // what the token had before this machinery enabled its two privileges
    bool started{false};     // this machinery is the reason the state exists
    int holders{0};          // guarded by hiveHoldMutex()
};

std::mutex& hiveHoldMutex() {
    return sak::PermissionManager::tokenPrivilegeMutex();
}

// The state the FIRST hold created; empty when no hold is left. Guarded by hiveHoldMutex(), which
// the state's destructor runs under, so the restore has a lock of its own.
std::shared_ptr<HiveHoldState>& hiveHoldState() {
    static std::shared_ptr<HiveHoldState> state;
    return state;
}

/// @brief SeRestorePrivilege (RegLoadKey, RegUnLoadKey) and SeBackupPrivilege (the SAM's
///        account keys) enabled for as long as an offline hive is loaded, then put back as
///        they were. The token is the process's, so concurrent holders share one state.
class HivePrivilegeHold {
public:
    static std::expected<std::shared_ptr<HivePrivilegeHold>, QString> acquire() {
        const std::lock_guard<std::mutex> lock(hiveHoldMutex());
        auto& shared = hiveHoldState();
        if (!shared) {
            // The first hold: enable and record. A failed enable leaves nothing behind.
            auto fresh = std::make_shared<HiveHoldState>();
            if (const QString error = fresh->enableAndRecord(); !error.isEmpty()) {
                return std::unexpected(error);
            }
            shared = fresh;
        }
        ++shared->holders;
        auto hold = std::shared_ptr<HivePrivilegeHold>(new HivePrivilegeHold());
        hold->m_state = shared;
        return hold;
    }

    HivePrivilegeHold(const HivePrivilegeHold&) = delete;
    HivePrivilegeHold& operator=(const HivePrivilegeHold&) = delete;

    ~HivePrivilegeHold() {
        if (!m_state) {
            return;
        }
        const std::lock_guard<std::mutex> lock(hiveHoldMutex());
        --m_state->holders;
        if (m_state->holders == 0) {
            // Last hold: let go of the shared state here, under the mutex, so the restore runs
            // before the next acquire() looks at the token.
            m_state.reset();
            hiveHoldState().reset();
        }
    }

private:
    HivePrivilegeHold() = default;
    std::shared_ptr<HiveHoldState> m_state;
};

enum class Presence {
    Present,
    Absent,
    NotReady,
    Unknown
};

/// @brief GetFileAttributesW as present, provably absent, no media, or unknown. The "absent"
///        test is DriveScanner::indicatorAbsentFor, so "no Windows here" and "locked, cannot
///        tell" stay the two different answers they are. ERROR_NOT_READY is its own answer: an
///        empty card reader or DVD drive is not a locked volume.
Presence probePath(const QString& native_path) {
    const DWORD attrs = GetFileAttributesW(native_path.toStdWString().c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        return Presence::Present;
    }
    const DWORD code = GetLastError();
    if (code == ERROR_NOT_READY) {
        return Presence::NotReady;
    }
    return DriveScanner::indicatorAbsentFor(code) ? Presence::Absent : Presence::Unknown;
}

/// @brief Mount path(s) of a volume name. An empty list is a genuine unmounted volume;
///        a failed query is an error, never an empty list (fail closed).
bool queryMountPaths(const QString& volume_name, QStringList& paths, QString& error) {
    // GetVolumePathNamesForVolumeNameW refuses a volume name without its trailing backslash
    // (ERROR_INVALID_NAME), and the stored names have none.
    const QString with_slash =
        volume_name.endsWith(QLatin1Char('\\')) ? volume_name : volume_name + QLatin1Char('\\');
    const std::wstring volume = with_slash.toStdWString();
    DWORD needed = 0;
    std::vector<wchar_t> buffer(kMountPathBufferChars);
    for (int attempt = 0; attempt < kMountPathQueryAttempts; ++attempt) {
        needed = 0;
        if (GetVolumePathNamesForVolumeNameW(
                volume.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()), &needed)) {
            // Double-NUL-terminated multi-string of mount path(s); none = genuinely unmounted.
            for (const wchar_t* p = buffer.data(); *p != L'\0'; p += wcslen(p) + 1) {
                paths.append(QString::fromWCharArray(p));
            }
            return true;
        }
        const DWORD code = GetLastError();
        if (code == ERROR_MORE_DATA && needed > buffer.size()) {
            buffer.resize(static_cast<size_t>(needed) * kMountPathBufferGrowth);
            continue;
        }
        error = winErrorText(QStringLiteral("read the mount points of %1").arg(volume_name));
        return false;
    }
    error = QStringLiteral("The mount points of %1 could not be read completely.").arg(volume_name);
    return false;
}

/// @brief The volume GUID path as this file stores it: FindFirstVolumeW and FindNextVolumeW
///        return "\\?\Volume{GUID}\", and every comparison here works on the name without it.
QString withoutTrailingBackslash(QString volume_name) {
    while (volume_name.endsWith(QLatin1Char('\\'))) {
        volume_name.chop(1);
    }
    return volume_name;
}

/// @brief Every volume in the OS mount table, GUID names without trailing backslash.
///        False with a reason when the enumeration itself failed -- never a short list
///        presented as the complete truth.
bool enumerateVolumeNames(QStringList& names, QString& error) {
    std::vector<wchar_t> first(kVolumeNameBufferChars);
    HANDLE find = FindFirstVolumeW(first.data(), kVolumeNameBufferChars);
    if (find == INVALID_HANDLE_VALUE) {
        error = winErrorText(QStringLiteral("enumerate the volumes of this machine"));
        return false;
    }
    names.append(withoutTrailingBackslash(QString::fromWCharArray(first.data())));
    bool ok = true;
    while (true) {
        std::vector<wchar_t> next(kVolumeNameBufferChars);
        if (FindNextVolumeW(find, next.data(), kVolumeNameBufferChars)) {
            names.append(withoutTrailingBackslash(QString::fromWCharArray(next.data())));
            continue;
        }
        if (GetLastError() != ERROR_NO_MORE_FILES) {
            error = winErrorText(QStringLiteral("enumerate the volumes of this machine"));
            ok = false;
        }
        break;
    }
    FindVolumeClose(find);
    return ok;
}

struct FolderListing {
    QString name;
    bool is_reparse{false};
};

/// @brief The "." and ".." entries every FindFirstFile walk returns, shared by the two walks
///        below so a skip stays one decision and the walks each read at their own bounds.
bool isDotEntry(const QString& name) {
    return name == QLatin1String(".") || name == QLatin1String("..");
}

/// @brief Direct subfolders of a Users directory, native APIs so a \\?\Volume{GUID} root
///        works as well as a drive letter. A reparse point is REPORTED, not followed:
///        elevated code follows no link (owner ruling), and junction refusal is the guard.
bool listUserFolders(const QString& users_root, QVector<FolderListing>& folders, QString& error) {
    const std::wstring pattern = (users_root + QStringLiteral("*")).toStdWString();
    WIN32_FIND_DATAW find_data = {};
    HANDLE find = FindFirstFileW(pattern.c_str(), &find_data);
    if (find == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
            return true;  // genuinely no Users directory: an empty, honest list
        }
        error = winErrorText(QStringLiteral("read %1").arg(users_root));
        return false;
    }
    bool ok = true;
    do {
        const QString name = QString::fromWCharArray(find_data.cFileName);
        if (isDotEntry(name)) {
            continue;
        }
        if ((find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            continue;
        }
        folders.push_back({name, (find_data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0});
    } while (FindNextFileW(find, &find_data));
    if (GetLastError() != ERROR_NO_MORE_FILES) {
        error = winErrorText(QStringLiteral("read %1").arg(users_root));
        ok = false;
    }
    FindClose(find);
    return ok;
}

/// @brief True when @p cancelled asked to stop; an empty function never asks. One place, so every
///        walk in this file answers the same question the same way and none of them carries a
///        branch of its own for it.
bool scanStopped(const sak::OfflineScanCancel& cancelled) {
    return cancelled && cancelled();
}

/// @brief One bounded size walk of a profile folder, carried from directory to directory: the file
///        budget every child shares, the stop request, and the total built up per call. Members
///        rather than four arguments, so the recursion passes one object and each function stays
///        short enough to read in one go.
class SizeWalker {
public:
    SizeWalker(int file_budget, const sak::OfflineScanCancel& cancelled)
        : files_remaining_(file_budget), cancelled_(cancelled) {}

    /// @brief Recursive size of @p path, bounded by file count and depth. Returns -1 unless the
    ///        walk read every entry: a walk that could not start, reached a bound, was stopped or
    ///        failed part-way is "size unknown", never a partial number shown as the size.
    [[nodiscard]] qint64 walk(const QString& path, int depth);

private:
    /// @brief Adds what one directory entry contributes, or returns false when the walk must end
    ///        with "size unknown": a stop, a link that must not be followed, a failed child, or the
    ///        file bound.
    [[nodiscard]] bool addEntry(const QString& path,
                                const WIN32_FIND_DATAW& entry,
                                int depth,
                                qint64& total);

    int files_remaining_;
    const sak::OfflineScanCancel& cancelled_;
};

qint64 SizeWalker::walk(const QString& path, int depth) {
    if (depth > kSizeWalkDepthCap) {
        return -1;
    }
    // A measured size is only worth the wait the technician is still willing to give it, so the
    // walk leaves at the next entry rather than finishing a directory that may hold 250,000 files.
    if (scanStopped(cancelled_)) {
        return -1;
    }
    const std::wstring pattern = (path + QStringLiteral("*")).toStdWString();
    WIN32_FIND_DATAW find_data = {};
    HANDLE find = FindFirstFileW(pattern.c_str(), &find_data);
    if (find == INVALID_HANDLE_VALUE) {
        return -1;
    }
    const auto close_find = qScopeGuard([find] { FindClose(find); });
    qint64 total = 0;
    do {
        if (!addEntry(path, find_data, depth, total)) {
            return -1;
        }
    } while (FindNextFileW(find, &find_data));
    return GetLastError() == ERROR_NO_MORE_FILES ? total : -1;
}

bool SizeWalker::addEntry(const QString& path,
                          const WIN32_FIND_DATAW& entry,
                          int depth,
                          qint64& total) {
    if (scanStopped(cancelled_)) {
        return false;
    }
    const QString name = QString::fromWCharArray(entry.cFileName);
    if (isDotEntry(name)) {
        return true;
    }
    const bool directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (directory) {
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            return true;  // a link is not followed, so it adds nothing to this profile
        }
        const qint64 child = walk(path + name + QStringLiteral("\\"), depth + 1);
        if (child < 0) {
            return false;
        }
        total += child;
        return true;
    }
    if (files_remaining_ <= 0) {
        return false;
    }
    --files_remaining_;
    total += (static_cast<qint64>(entry.nFileSizeHigh) << kFileSizeHighShift) +
             static_cast<qint64>(entry.nFileSizeLow);
    return true;
}

/// @brief The last path component of a hive ProfileImagePath value ("\Users\jdoe" -> "jdoe").
QString lastPathComponent(const QString& path) {
    QString trimmed = path;
    while (trimmed.endsWith(QLatin1Char('\\')) || trimmed.endsWith(QLatin1Char('/'))) {
        trimmed.chop(1);
    }
    const qsizetype slash = std::max(trimmed.lastIndexOf(QLatin1Char('\\')),
                                     trimmed.lastIndexOf(QLatin1Char('/')));
    return slash < 0 ? trimmed : trimmed.mid(slash + 1);
}

/// @brief Doubles apostrophes for embedding inside a single-quoted PowerShell literal
///        (the StagedScriptCredentials precedent): the staged path may sit under a name
///        like O'Brien, and an unescaped quote would close the literal and inject.
QString escapeSingleQuoted(const QString& value) {
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
    return escaped;
}

/// @brief True when the helper's stdout carries the script's own completion marker.
bool hasMarker(const QString& output, const char* marker) {
    return output.contains(QLatin1String(marker));
}

/// @brief The tail of helper output used in error messages; bounded so a chatty cmdlet
///        cannot paste an unbounded block into a dialog or a log.
QString outputTail(const QString& output) {
    return output.right(kHelperMessageMaxChars);
}

}  // namespace

namespace sak {

// ---------------------------------------------------------------------------
// OfflineRegistryHive
// ---------------------------------------------------------------------------

std::expected<OfflineRegistryHive, QString> OfflineRegistryHive::load(
    const QString& hive_file_path) {
    auto privileges = HivePrivilegeHold::acquire();
    if (!privileges) {
        return std::unexpected(privileges.error());
    }
    // SAK-Offline-<pid>-<random>: two rescues (or two hives of one rescue) must not collide
    // under HKLM, and the process id names the owner, so a later start's sweep unloads only a
    // key whose process is gone, never one a running copy of S.A.K. is reading.
    const std::wstring key_name = QStringLiteral("SAK-Offline-%1-%2")
                                      .arg(QCoreApplication::applicationPid())
                                      .arg(no_follow::randomToken())
                                      .toStdWString();
    const std::wstring native = QDir::toNativeSeparators(hive_file_path).toStdWString();
    const LSTATUS status = RegLoadKeyW(HKEY_LOCAL_MACHINE, key_name.c_str(), native.c_str());
    if (status != ERROR_SUCCESS) {
        return std::unexpected(registryErrorText(
            QStringLiteral("load the offline hive '%1'").arg(hive_file_path), status));
    }
    OfflineRegistryHive hive(key_name);
    hive.m_loaded = true;
    hive.m_privileges = *privileges;
    return hive;
}

QStringList OfflineRegistryHive::staleKeyNames(const QStringList& keys,
                                               const qint64 own_pid,
                                               const std::function<bool(qint64)>& alive) {
    static const QRegularExpression kOwnedKey(QStringLiteral("^SAK-Offline-(\\d+)-[0-9a-f]{32}$"),
                                              QRegularExpression::CaseInsensitiveOption);
    QStringList stale;
    for (const QString& key : keys) {
        const auto match = kOwnedKey.match(key);
        if (!match.hasMatch()) {
            continue;  // no owner to check: never ours to unload
        }
        const qint64 pid = match.captured(1).toLongLong();
        if (pid != own_pid && !(alive && alive(pid))) {
            stale.append(key);
        }
    }
    return stale;
}

namespace {

bool processIsRunning(const qint64 pid) {
    HANDLE process =
        ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        return false;
    }
    DWORD exit_code = 0;
    const bool running = ::GetExitCodeProcess(process, &exit_code) != 0 &&
                         exit_code == STILL_ACTIVE;
    ::CloseHandle(process);
    return running;
}

}  // namespace

int OfflineRegistryHive::unloadStaleKeys() {
    // A run that died with a hive loaded leaves HKLM\SAK-Offline-<pid>-* holding a copy in its
    // own run folder until reboot. Only a key whose owning process is gone is touched.
    QStringList keys;
    for (DWORD index = 0;; ++index) {
        std::vector<wchar_t> name(kRegistryKeyBufferChars);
        DWORD name_chars = kRegistryKeyBufferChars;
        const LSTATUS status = RegEnumKeyExW(HKEY_LOCAL_MACHINE,
                                             index,
                                             name.data(),
                                             &name_chars,
                                             nullptr,
                                             nullptr,
                                             nullptr,
                                             nullptr);
        if (status != ERROR_SUCCESS) {
            break;
        }
        keys.append(QString::fromWCharArray(name.data(), static_cast<int>(name_chars)));
    }
    const QStringList stale =
        staleKeyNames(keys, QCoreApplication::applicationPid(), processIsRunning);
    if (stale.isEmpty()) {
        return 0;
    }
    auto privileges = HivePrivilegeHold::acquire();
    int unloaded = 0;
    for (const QString& key : stale) {
        const LSTATUS status = privileges
                                   ? RegUnLoadKeyW(HKEY_LOCAL_MACHINE, key.toStdWString().c_str())
                                   : static_cast<LSTATUS>(ERROR_PRIVILEGE_NOT_HELD);
        if (status == ERROR_SUCCESS) {
            ++unloaded;
            continue;
        }
        logger::instance().log(
            log_level::warning,
            "An offline registry hive a previous run left loaded could not be unloaded: {}",
            registryErrorText(QStringLiteral("unload HKLM\\%1").arg(key), status).toStdString());
    }
    return unloaded;
}

OfflineRegistryHive::OfflineRegistryHive(OfflineRegistryHive&& other) noexcept
    : m_key_name(std::move(other.m_key_name))
    , m_loaded(other.m_loaded)
    , m_privileges(std::move(other.m_privileges)) {
    other.m_loaded = false;
}

OfflineRegistryHive::~OfflineRegistryHive() {
    if (!m_loaded) {
        return;
    }
    if (auto closed = unload(); !closed) {
        // A hive still mounted in HKLM is visible damage on the technician's machine.
        // It cannot be un-done here any more than the caller could, so it is LOUD, not
        // silent: the run's log carries the key Windows still holds.
        logger::instance().log(log_level::warning,
                               "Offline registry hive could not be unloaded: {}",
                               closed.error().toStdString());
    }
}

std::expected<void, QString> OfflineRegistryHive::unload() {
    if (!m_loaded) {
        return {};
    }
    const LSTATUS status = RegUnLoadKeyW(HKEY_LOCAL_MACHINE, m_key_name.c_str());
    if (status != ERROR_SUCCESS) {
        return std::unexpected(
            registryErrorText(QStringLiteral("unload the offline hive"), status));
    }
    // Verify, per the plan: an unload that Windows did not honor must not be assumed.
    HKEY probe = nullptr;
    const LSTATUS reopen =
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, m_key_name.c_str(), 0, KEY_READ, &probe);
    if (reopen == ERROR_SUCCESS) {
        RegCloseKey(probe);
        return std::unexpected(
            QStringLiteral("The offline hive key '%1' is still loaded in HKLM after unload.")
                .arg(QString::fromStdWString(m_key_name)));
    }
    m_loaded = false;
    m_privileges.reset();
    return {};
}

namespace {

/// @brief The opened sub-key of a loaded hive (caller closes it), or nullptr.
HKEY openHiveSubKey(const std::wstring& key_name,
                    const QString& sub_key,
                    const OfflineRegistryHive::KeyAccess access) {
    HKEY key = nullptr;
    const std::wstring full = key_name + L"\\" + sub_key.toStdWString();
    // REG_OPTION_BACKUP_RESTORE with SeBackupPrivilege grants read access whatever the key's
    // DACL says; the SAM's account keys admit SYSTEM only, so an administrator needs it there.
    const DWORD options =
        access == OfflineRegistryHive::KeyAccess::BackupSemantics ? REG_OPTION_BACKUP_RESTORE : 0;
    if (RegOpenKeyExW(
            HKEY_LOCAL_MACHINE, full.c_str(), options, KEY_READ | KEY_WOW64_64KEY, &key) !=
        ERROR_SUCCESS) {
        return nullptr;
    }
    return key;
}

}  // namespace

QString OfflineRegistryHive::readString(const QString& sub_key, const QString& value_name) const {
    HKEY key = openHiveSubKey(m_key_name, sub_key, KeyAccess::Normal);
    if (key == nullptr) {
        return {};
    }
    const auto close_key = qScopeGuard([key] { RegCloseKey(key); });
    std::vector<wchar_t> buffer(kRegistryStringBufferChars);
    DWORD size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(key,
                                            value_name.toStdWString().c_str(),
                                            nullptr,
                                            &type,
                                            reinterpret_cast<BYTE*>(buffer.data()),
                                            &size);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return {};
    }
    std::wstring text(buffer.data(), size / sizeof(wchar_t));
    while (!text.empty() && text.back() == L'\0') {
        text.pop_back();
    }
    return QString::fromStdWString(text);
}

std::optional<quint32> OfflineRegistryHive::readDword(const QString& sub_key,
                                                      const QString& value_name) const {
    HKEY key = openHiveSubKey(m_key_name, sub_key, KeyAccess::Normal);
    if (key == nullptr) {
        return std::nullopt;
    }
    const auto close_key = qScopeGuard([key] { RegCloseKey(key); });
    DWORD value = 0;
    DWORD size = sizeof(value);
    DWORD type = 0;
    const LSTATUS status = RegQueryValueExW(key,
                                            value_name.toStdWString().c_str(),
                                            nullptr,
                                            &type,
                                            reinterpret_cast<BYTE*>(&value),
                                            &size);
    if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(value)) {
        return std::nullopt;
    }
    return static_cast<quint32>(value);
}

QByteArray OfflineRegistryHive::readBinary(const QString& sub_key,
                                           const QString& value_name,
                                           const KeyAccess access) const {
    HKEY key = openHiveSubKey(m_key_name, sub_key, access);
    if (key == nullptr) {
        return {};
    }
    const auto close_key = qScopeGuard([key] { RegCloseKey(key); });
    DWORD needed = 0;
    DWORD type = 0;
    // The type probe must pass &type: a nullptr lpType leaves type untouched (0),
    // and the REG_BINARY check below would then reject every value on every hive.
    LSTATUS status =
        RegQueryValueExW(key, value_name.toStdWString().c_str(), nullptr, &type, nullptr, &needed);
    if (status != ERROR_SUCCESS || type != REG_BINARY || needed == 0 ||
        needed > kRegistryBinaryMaxBytes) {
        return {};
    }
    std::vector<BYTE> buffer(needed);
    DWORD size = needed;
    status = RegQueryValueExW(
        key, value_name.toStdWString().c_str(), nullptr, nullptr, buffer.data(), &size);
    if (status != ERROR_SUCCESS || size != needed) {
        return {};
    }
    return QByteArray(reinterpret_cast<const char*>(buffer.data()), static_cast<qsizetype>(size));
}

QStringList OfflineRegistryHive::subKeyNames(const QString& sub_key) const {
    HKEY key = openHiveSubKey(m_key_name, sub_key, KeyAccess::Normal);
    if (key == nullptr) {
        return {};
    }
    const auto close_key = qScopeGuard([key] { RegCloseKey(key); });
    QStringList names;
    std::vector<wchar_t> buffer(kRegistryKeyBufferChars);
    for (DWORD index = 0;; ++index) {
        DWORD size = static_cast<DWORD>(buffer.size());
        const LSTATUS status =
            RegEnumKeyExW(key, index, buffer.data(), &size, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_FILES || status == ERROR_MORE_DATA) {
            break;  // the names collected so far stand; an over-long name is not a profile SID
        }
        if (status != ERROR_SUCCESS) {
            break;
        }
        names.append(QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(size)));
    }
    return names;
}

// ---------------------------------------------------------------------------
// OfflineProfileSource: pure decision seams
// ---------------------------------------------------------------------------

QString OfflineProfileSource::normalizeVolumeRoot(const QString& root) {
    QString native = QDir::toNativeSeparators(root);
    while (native.endsWith(QLatin1Char('\\'))) {
        native.chop(1);
    }
    return native + QLatin1Char('\\');
}

bool OfflineProfileSource::isLiveSystemRoot(const QString& candidate, const QString& live_root) {
    const QString a = normalizeVolumeRoot(candidate).toUpper();
    const QString b = normalizeVolumeRoot(live_root).toUpper();
    return !a.isEmpty() && !b.isEmpty() && a == b;
}

bool OfflineProfileSource::isVolumeGuidPath(const QString& volume_name) {
    // \\?\Volume{8-4-4-4-12 hex} with no trailing backslash, checked by construction rather
    // than by a regex: the escapes a \\?\ pattern needs in a regex string hide more than
    // they reveal.
    if (!volume_name.startsWith(QStringLiteral("\\\\?\\Volume{")) ||
        !volume_name.endsWith(QLatin1Char('}'))) {
        return false;
    }
    constexpr QLatin1String kGuidPrefix("\\\\?\\Volume{");
    constexpr int kGuidInnerChars = 36;
    constexpr int kGuidDashPositions[4] = {8, 13, 18, 23};
    const QString guid = volume_name.mid(kGuidPrefix.size(),
                                         volume_name.size() - kGuidPrefix.size() - 1);
    if (guid.size() != kGuidInnerChars) {
        return false;
    }
    for (int position = 0; position < guid.size(); ++position) {
        const QChar ch = guid.at(position);
        const bool dash_expected = std::find(std::begin(kGuidDashPositions),
                                             std::end(kGuidDashPositions),
                                             position) != std::end(kGuidDashPositions);
        if (dash_expected) {
            if (ch != QLatin1Char('-')) {
                return false;
            }
        } else if (!ch.isLetterOrNumber() ||
                   !QStringLiteral("0123456789abcdefABCDEF").contains(ch)) {
            return false;
        }
    }
    return true;
}

bool OfflineProfileSource::isRunMountDirectory(const QString& directory) {
    const QString session = app_paths::sessionTempDirectory();
    if (session.isEmpty()) {
        return false;
    }
    const QString prefix = QDir::toNativeSeparators(session) + QLatin1Char('\\');
    const QString native = QDir::toNativeSeparators(directory);
    if (!native.startsWith(prefix, Qt::CaseInsensitive)) {
        return false;
    }
    const QString tail = native.mid(prefix.size());
    constexpr QLatin1String kMountPrefix("offline-");
    return tail.startsWith(kMountPrefix) && !tail.contains(QLatin1Char('\\')) &&
           tail.size() > kMountPrefix.size();
}

bool OfflineProfileSource::isReservedProfileFolderName(const QString& folder_name) {
    static const QStringList reserved = {QStringLiteral("Public"),
                                         QStringLiteral("Default"),
                                         QStringLiteral("Default User"),
                                         QStringLiteral("All Users")};
    return reserved.contains(folder_name, Qt::CaseInsensitive);
}

QString OfflineProfileSource::machineSidFromSamAccountV(const QByteArray& account_v_value) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(account_v_value.constData());
    const size_t size = static_cast<size_t>(account_v_value.size());
    if (size < kSamSidBytes) {
        return {};
    }
    // The account domain's SID is the last field of the V value's variable-length data.
    const unsigned char* sid = bytes + size - kSamSidBytes;
    // A real SID structure, not a guess: revision 1, authority 5 (NT), four sub-authorities
    // (21 + three machine dwords). Anything else parses to empty and the scanner refuses to
    // classify rather than trust an offset it could not prove.
    if (sid[0] != kSidRevisionNt || sid[1] != kSidMachineSubAuthorities) {
        return {};
    }
    quint64 authority = 0;
    for (size_t i = kSidAuthorityFieldOffset;
         i < kSidAuthorityFieldOffset + kSidAuthorityFieldBytes;
         ++i) {
        authority = (authority << kBitsPerByte) | sid[i];
    }
    if (authority != static_cast<quint64>(kSidNtAuthority)) {
        return {};
    }
    quint32 sub[kSidMachineSubAuthorities] = {};
    std::memcpy(sub,
                sid + kSidAuthorityFieldOffset + kSidAuthorityFieldBytes,
                sizeof(sub));  // little-endian on the wire and on the host
    if (sub[0] != static_cast<quint32>(kSidIdentityAuthority)) {
        return {};
    }
    // sub[0] is the 21 just proven; the three machine dwords are the rest of the string.
    QString machine_sid = QStringLiteral("S-1-5-21");
    for (int rid = kMachineRidFirst; rid < kSidMachineSubAuthorities; ++rid) {
        machine_sid += QLatin1Char('-') + QString::number(sub[rid]);
    }
    return machine_sid;
}

bool OfflineProfileSource::sidBelongsToMachine(const QString& profile_sid,
                                               const QString& machine_sid) {
    if (profile_sid.isEmpty() || machine_sid.isEmpty()) {
        return false;
    }
    return profile_sid.startsWith(machine_sid + QLatin1Char('-'), Qt::CaseInsensitive);
}

QString OfflineProfileSource::profileSkipReason(const QString& folder_name,
                                                const QString& sid,
                                                const QString& machine_sid,
                                                bool profile_list_read) {
    if (isReservedProfileFolderName(folder_name)) {
        return QStringLiteral("Built-in Windows folder, not a user account.");
    }
    if (!profile_list_read) {
        return QStringLiteral(
            "That Windows' profile list (its SOFTWARE hive) could not be read, so this folder "
            "cannot be proven to belong to a local account; offline rescue only takes local "
            "accounts.");
    }
    if (sid.isEmpty()) {
        return QStringLiteral(
            "No single account record in that Windows matches this folder "
            "(a removed account, or two records of the same name).");
    }
    if (machine_sid.isEmpty()) {
        return QStringLiteral(
            "That Windows' account authority could not be read (its SAM hive), so this "
            "account cannot be proven local; offline rescue only takes local accounts.");
    }
    if (!sidBelongsToMachine(sid, machine_sid)) {
        return QStringLiteral(
            "Domain or network-account profile; offline rescue covers local accounts only.");
    }
    return {};
}

std::expected<QString, QString> OfflineProfileSource::normalizeRecoveryKey(const QString& typed) {
    QString digits;
    digits.reserve(kRecoveryKeyDigits);
    for (const QChar& ch : typed) {
        if (ch.isLetter()) {
            return std::unexpected(
                QStringLiteral("A BitLocker recovery key is 48 digits; the typed value contains "
                               "letters."));
        }
        if (ch.isDigit()) {
            digits.append(ch);
        }
    }
    if (digits.size() != kRecoveryKeyDigits) {
        return std::unexpected(
            QStringLiteral(
                "A BitLocker recovery key is 48 digits shown in 8 groups of 6; the typed value "
                "has %1 digits.")
                .arg(digits.size()));
    }
    QString canonical;
    for (int group = 0; group < kRecoveryKeyDigits / kRecoveryKeyGroupSize; ++group) {
        if (group > 0) {
            canonical.append(QLatin1Char('-'));
        }
        canonical.append(digits.mid(group * kRecoveryKeyGroupSize, kRecoveryKeyGroupSize));
    }
    return canonical;
}

QString OfflineProfileSource::recoveryKeyFilePlaceholder() {
    return QLatin1String(kRecoveryKeyPlaceholder);
}

std::expected<QString, QString> OfflineProfileSource::bitLockerUnlockScript(
    const QString& volume_name) {
    if (!isVolumeGuidPath(volume_name)) {
        return std::unexpected(QStringLiteral("%1 is not a volume GUID path.").arg(volume_name));
    }
    // The KEY never appears here: only the path of the held file the helper reads it from.
    const QString mount = escapeSingleQuoted(volume_name + QLatin1Char('\\'));
    // The placeholder is replaced by StagedScriptCredentials with the held file's path.
    const QString key_file = recoveryKeyFilePlaceholder();
    return QStringLiteral(
               "$ErrorActionPreference = 'Stop'\n"
               "$ProgressPreference = 'SilentlyContinue'\n"
               "if (-not (Get-Command Unlock-BitLocker -ErrorAction SilentlyContinue)) { "
               "Write-Error 'This Windows has no BitLocker cmdlets (Unlock-BitLocker).'; exit 1 }\n"
               "$key = [IO.File]::ReadAllText('%1').Trim()\n"
               "Unlock-BitLocker -MountPoint '%2' -RecoveryPassword $key | Out-String\n"
               // A wrong key is not always an error from Unlock-BitLocker: on Windows Server
               // 2022 it returned normally and the volume stayed locked. Only the lock
               // state afterwards proves the unlock.
               "if ((Get-BitLockerVolume -MountPoint '%2').LockStatus -ne 'Unlocked') { "
               "Write-Error 'Windows did not unlock the volume with that recovery key.'; exit 1 }\n"
               "Write-Output '%3'\n")
        .arg(key_file, mount, QLatin1String(kUnlockMarker));
}

// ---------------------------------------------------------------------------
// OfflineProfileSource: hive facts
// ---------------------------------------------------------------------------

namespace {

/// @brief The offline machine's computer name from its own SYSTEM hive.
///
///        "CurrentControlSet" is deliberately NOT read: inside a hive it is a link
///        node whose target is an absolute registry path, so following it resolves
///        into the LIVE machine's SYSTEM hive, not the loaded copy. The offline
///        system's last-used control set is the REG_DWORD Select\Default
///        (1 -> ControlSet001).
///        No other control set is tried: a stale one would name the machine wrongly.
std::expected<QString, QString> computerNameFromSystemHive(const OfflineRegistryHive& system) {
    const std::optional<quint32> selected = system.readDword(QStringLiteral("Select"),
                                                             QStringLiteral("Default"));
    const QString control_set = selected ? OfflineProfileSource::controlSetKeyName(*selected)
                                         : QString();
    if (control_set.isEmpty()) {
        return std::unexpected(
            QStringLiteral("The offline SYSTEM hive names no valid current control set "
                           "(Select\\Default), so its computer name was not read."));
    }
    const QString name =
        system.readString(control_set + QStringLiteral("\\Control\\ComputerName\\ComputerName"),
                          QStringLiteral("ComputerName"));
    if (name.isEmpty()) {
        return std::unexpected(
            QStringLiteral("The offline SYSTEM hive's %1 holds no computer name.")
                .arg(control_set));
    }
    return name;
}

}  // namespace

QString OfflineProfileSource::controlSetKeyName(const quint32 select_default) {
    constexpr quint32 kHighestControlSet = 999;
    constexpr int kControlSetDigits = 3;
    constexpr int kDecimal = 10;
    if (select_default == 0 || select_default > kHighestControlSet) {
        return {};
    }
    return QStringLiteral("ControlSet%1")
        .arg(select_default, kControlSetDigits, kDecimal, QLatin1Char('0'));
}

namespace {

/// @brief No hive or log file is copied past this. A real SOFTWARE hive is a few hundred MB; a
///        crafted multi-gigabyte one must not fill the technician's drive.
constexpr qint64 kHiveCopyMaxBytes = 1'073'741'824;

/// @brief Remove one hive's copies. A failure is logged by the folder's own name only, never the
///        path above it (which can carry a user's name).
void removeHiveCopies(const QString& folder) {
    if (auto removed = no_follow::removeTree(folder); !removed) {
        sak::logWarning("The offline hive copies '{}' in this run's folder could not be removed",
                        lastPathComponent(folder).toStdString());
    }
}

/// @brief A fresh folder for one hive's copies in @p run_folder, with the run folder's DACL. A
///        drive that cannot hold permissions (exFAT, FAT32) is refused: a SAM or SYSTEM copy
///        there would be readable by anyone.
std::expected<no_follow::HeldDirectory, QString> createHiveCopyFolder(const QString& run_folder) {
    if (run_folder.isEmpty()) {
        return std::unexpected(QStringLiteral(
            "This run's temporary folder is not established, so the offline hives could not "
            "be copied to be read."));
    }
    auto run = no_follow::HeldDirectory::open(run_folder);
    if (!run) {
        return std::unexpected(run.error());
    }
    if (!no_follow::volumeKeepsAcls(run->handle())) {
        return std::unexpected(QStringLiteral(
            "S.A.K. runs from a drive that cannot hold permissions (exFAT or FAT32), so the "
            "offline registry hives were not copied: a copy of the SAM or SYSTEM hive there would "
            "be readable by anyone. Run S.A.K. from an NTFS drive to read this installation."));
    }
    const auto sddl = app_paths::runFolderSddl();
    if (!sddl) {
        return std::unexpected(sddl.error());
    }
    return run->createUniqueChild(QStringLiteral("hives-"), *sddl);
}

/// @brief A copy of ONE offline hive (and its transaction logs) in a fresh admin-only folder of
///        @p run_folder. RegLoadKey opens a hive read-write and replays its logs, so it is pointed
///        at the copy, never at the customer's own file: a write-blocked disk still reads, and
///        nothing on it is changed. A run folder whose drive cannot hold permissions (exFAT,
///        FAT32) is refused: a SAM or SYSTEM copy there would be readable by anyone.
std::expected<QString, QString> stageHiveCopy(const QString& config,
                                              const QString& hive,
                                              const QString& run_folder) {
    auto work = createHiveCopyFolder(run_folder);
    if (!work) {
        return std::unexpected(work.error());
    }
    const QString work_path = work->path();
    const auto fail = [&work, &work_path](const QString& error) -> std::expected<QString, QString> {
        work = std::unexpected(QString());  // let go of the folder before removing it
        removeHiveCopies(work_path);
        return std::unexpected(error);
    };
    for (const QString& suffix : {QString(), QStringLiteral(".LOG1"), QStringLiteral(".LOG2")}) {
        const QString name = hive + suffix;
        const no_follow::EntryKind kind = no_follow::entryKind(config + name);
        if (kind == no_follow::EntryKind::Missing && !suffix.isEmpty()) {
            continue;  // a hive with nothing left to replay has no log
        }
        if (kind != no_follow::EntryKind::File) {
            return fail(QStringLiteral("The offline hive file '%1' is missing or is not an "
                                       "ordinary file, so it was not read.")
                            .arg(config + name));
        }
        if (QFileInfo(config + name).size() > kHiveCopyMaxBytes) {
            return fail(QStringLiteral("The offline hive file '%1' is larger than %2, so it "
                                       "was not copied to be read.")
                            .arg(config + name)
                            .arg(sak::formatBytes(kHiveCopyMaxBytes)));
        }
        if (auto copied =
                no_follow::copyFileInto(config + name, *work, name, no_follow::Publish::NoReplace);
            !copied) {
            return fail(copied.error());
        }
    }
    return work_path + QLatin1Char('\\');
}

void noteHiveError(OfflineHiveFacts& facts, const QString& error) {
    if (!facts.errors.contains(error)) {
        facts.errors.append(error);  // one refusal of the run folder is said once, not per hive
    }
}

void readSoftwareFacts(const QString& config, const QString& run_folder, OfflineHiveFacts& facts) {
    const auto copies = stageHiveCopy(config, QStringLiteral("SOFTWARE"), run_folder);
    if (!copies) {
        noteHiveError(facts, copies.error());
        return;
    }
    // Declared before the hive, so it runs after the hive has been unloaded.
    const auto remove_copies = qScopeGuard([&copies] { removeHiveCopies(*copies); });
    auto software = OfflineRegistryHive::load(*copies + QStringLiteral("SOFTWARE"));
    if (!software) {
        noteHiveError(facts, software.error());
        return;
    }
    const QString profile_list =
        QStringLiteral("Microsoft\\Windows NT\\CurrentVersion\\ProfileList");
    for (const QString& sid : software->subKeyNames(profile_list)) {
        facts.profile_list.push_back({sid,
                                      software->readString(profile_list + QLatin1Char('\\') + sid,
                                                           QStringLiteral("ProfileImagePath"))});
    }
    facts.profile_list_ok = true;  // the list itself completed; an empty one is genuine
    if (auto closed = software->unload(); !closed) {
        noteHiveError(facts, closed.error());
    }
}

void readSystemFacts(const QString& config, const QString& run_folder, OfflineHiveFacts& facts) {
    const auto copies = stageHiveCopy(config, QStringLiteral("SYSTEM"), run_folder);
    if (!copies) {
        noteHiveError(facts, copies.error());
        return;
    }
    const auto remove_copies = qScopeGuard([&copies] { removeHiveCopies(*copies); });
    auto system = OfflineRegistryHive::load(*copies + QStringLiteral("SYSTEM"));
    if (!system) {
        noteHiveError(facts, system.error());
        return;
    }
    if (auto name = computerNameFromSystemHive(*system)) {
        facts.computer_name = *name;
    } else {
        noteHiveError(facts, name.error());
    }
    if (auto closed = system->unload(); !closed) {
        noteHiveError(facts, closed.error());
    }
}

void readSamFacts(const QString& config, const QString& run_folder, OfflineHiveFacts& facts) {
    const auto copies = stageHiveCopy(config, QStringLiteral("SAM"), run_folder);
    if (!copies) {
        noteHiveError(facts, copies.error());
        return;
    }
    const auto remove_copies = qScopeGuard([&copies] { removeHiveCopies(*copies); });
    auto sam = OfflineRegistryHive::load(*copies + QStringLiteral("SAM"));
    if (!sam) {
        noteHiveError(facts, sam.error());
        return;
    }
    facts.machine_sid = OfflineProfileSource::machineSidFromSamAccountV(
        sam->readBinary(QStringLiteral("SAM\\Domains\\Account"),
                        QStringLiteral("V"),
                        OfflineRegistryHive::KeyAccess::BackupSemantics));
    facts.machine_sid_ok = !facts.machine_sid.isEmpty();
    if (!facts.machine_sid_ok) {
        noteHiveError(facts,
                      QStringLiteral(
                          "The offline SAM hive loaded, but its account-domain record "
                          "(SAM\\Domains\\Account, value V) could not be read as a machine SID, "
                          "so no profile on it can be proven local."));
    }
    if (auto closed = sam->unload(); !closed) {
        noteHiveError(facts, closed.error());
    }
}

}  // namespace

OfflineHiveFacts OfflineProfileSource::readOfflineHives(const QString& windows_root) {
    return readOfflineHivesIn(windows_root, app_paths::sessionTempDirectory());
}

OfflineHiveFacts OfflineProfileSource::readOfflineHivesIn(const QString& windows_root,
                                                          const QString& run_folder) {
    OfflineHiveFacts facts;
    const QString config = windows_root + QStringLiteral("System32\\config\\");
    readSoftwareFacts(config, run_folder, facts);
    readSystemFacts(config, run_folder, facts);
    readSamFacts(config, run_folder, facts);
    return facts;
}

// ---------------------------------------------------------------------------
// OfflineProfileSource: discovery
// ---------------------------------------------------------------------------

QString OfflineProfileSource::elevationRequiredMessage() {
    return QStringLiteral(
        "Reading another Windows installation needs administrator access. Run S.A.K. Utility "
        "as administrator and try again.");
}

namespace {

/// @brief Resolve any mount spelling (drive letter, mount point, or volume GUID path)
///        to the volume GUID path WITHOUT its trailing backslash.
///
/// The live-system guard compares volume NAMES: GetVolumePathNameW hands back "C:\\",
/// which never equals the "\\?\\Volume{GUID}" the enumeration returns -- leaving the
/// running system listed as an offline source. Everything that guards, matches or
/// refuses a volume goes through this resolution first, so a drive letter and the GUID
/// are the same volume to the code. Empty when Windows does not know the mount.
QString resolveVolumeGuid(const QString& mount) {
    const QString trimmed = mount.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (OfflineProfileSource::isVolumeGuidPath(trimmed)) {
        return trimmed;
    }
    QString point = QDir::toNativeSeparators(trimmed);
    if (!point.endsWith(QLatin1Char('\\'))) {
        point += QLatin1Char('\\');
    }
    wchar_t guid[kVolumeNameBufferChars] = {};
    if (!GetVolumeNameForVolumeMountPointW(
            reinterpret_cast<LPCWSTR>(point.utf16()), guid, kVolumeNameBufferChars)) {
        return {};
    }
    QString name = QString::fromWCharArray(guid);
    while (name.endsWith(QLatin1Char('\\'))) {
        name.chop(1);
    }
    return OfflineProfileSource::isVolumeGuidPath(name) ? name : QString();
}

}  // namespace

QString OfflineProfileSource::liveSystemVolumeName() {
    wchar_t system_dir[MAX_PATH] = {};
    if (GetSystemWindowsDirectoryW(system_dir, MAX_PATH) == 0) {
        return {};
    }
    std::vector<wchar_t> volume(kVolumeNameBufferChars);
    if (!GetVolumePathNameW(system_dir, volume.data(), kVolumeNameBufferChars)) {
        return {};
    }
    // A drive letter is not comparable with the enumerated GUID names, so it is
    // resolved all the way to the GUID (fail closed when that resolution fails).
    return resolveVolumeGuid(QString::fromWCharArray(volume.data()));
}

namespace {

/// @brief What one volume root says about hosting a Windows installation, three-valued.
struct RootProbe {
    bool readable{true};
    bool windows_found{false};
    bool no_media{false};
    QString unread_reason;
};

RootProbe probeWindowsPresence(const QString& root) {
    RootProbe probe;
    const Presence windows = probePath(root + QStringLiteral("Windows"));
    if (windows == Presence::NotReady) {
        probe.readable = false;
        probe.no_media = true;
        probe.unread_reason = QStringLiteral(
            "This drive reported that it is not ready: usually an empty card reader or DVD "
            "drive. Nothing was assumed about its contents.");
        return probe;
    }
    if (windows == Presence::Unknown) {
        probe.readable = false;
        probe.unread_reason = QStringLiteral(
            "This volume could not be read: Windows refused to open it. A BitLocker volume "
            "reads this way until it is unlocked; if this one is encrypted, unlock it below "
            "with its recovery key and scan again. Nothing was assumed about its contents.");
        return probe;
    }
    if (windows == Presence::Absent) {
        return probe;  // readable, provably no Windows tree: not a rescue source
    }
    const Presence kernel = probePath(root + QStringLiteral("Windows\\System32\\ntoskrnl.exe"));
    if (kernel == Presence::Unknown || kernel == Presence::NotReady) {
        probe.readable = false;
        probe.unread_reason = QStringLiteral(
            "The Windows folder on this volume could not be read completely (access denied or "
            "the volume is locked). Nothing was assumed about its contents.");
        return probe;
    }
    probe.windows_found = kernel == Presence::Present;
    return probe;
}

QString volumeLabelOrTail(const QString& root, const QString& volume_name) {
    wchar_t label[kVolumeLabelBufferChars] = {};
    if (GetVolumeInformationW(root.toStdWString().c_str(),
                              label,
                              kVolumeLabelBufferChars,
                              nullptr,
                              nullptr,
                              nullptr,
                              nullptr,
                              0)) {
        const QString text = QString::fromWCharArray(label);
        if (!text.isEmpty()) {
            return text;
        }
    }
    return volume_name.right(kGuidTailChars);
}

/// @brief The SID of the hive row whose ProfileImagePath names this folder. Zero or two
///        matches are NO sid -- a guessed match between duplicates is exactly the wrong.
///        Windows keeps a profile's old key as "<SID>.bak" beside a new "<SID>"; both are the
///        same account, so the twin is counted once under its SID.
QString matchSidForFolder(const QVector<OfflineHiveProfileRow>& rows, const QString& folder_name) {
    const QString bak_suffix = QStringLiteral(".bak");
    QStringList found;
    for (const auto& row : rows) {
        if (lastPathComponent(row.profile_image_path).compare(folder_name, Qt::CaseInsensitive) !=
            0) {
            continue;
        }
        QString sid = row.sid;
        if (sid.endsWith(bak_suffix, Qt::CaseInsensitive)) {
            sid.chop(bak_suffix.size());
        }
        if (!found.contains(sid, Qt::CaseInsensitive)) {
            found.append(sid);
        }
    }
    return found.size() == 1 ? found.first() : QString();
}

/// @brief Writes what a volume's hives said onto @p source: its machine SID, its computer name and,
///        when the hives could not be read, the reason. One place, so the name the technician sees
///        and the reason it may be missing cannot disagree.
void fillHiveFacts(const OfflineHiveFacts& facts, OfflineVolumeSource& source) {
    if (!facts.errors.isEmpty()) {
        source.hive_error = facts.errors.join(QStringLiteral("; "));
    }
    source.machine_sid = facts.machine_sid;
    source.computer_name = facts.computer_name;
    if (source.computer_name.isEmpty()) {
        // Shown as a label only; the reason the hive name is missing is in hive_error.
        source.computer_name =
            QStringLiteral("%1 (computer name not read)").arg(source.display_name);
    }
}

OfflineVolumeSource buildVolumeSource(const QString& volume_name,
                                      const OfflineScanCancel& cancelled) {
    OfflineVolumeSource source;
    source.volume_name = volume_name;

    QStringList mounts;
    QString mount_error;
    if (!queryMountPaths(volume_name, mounts, mount_error)) {
        source.readable = false;
        source.unread_reason = mount_error;
        source.display_name = volume_name.right(kGuidTailChars);
        return source;
    }
    const QString root =
        mounts.isEmpty()
            ? OfflineProfileSource::normalizeVolumeRoot(volume_name + QLatin1Char('\\'))
            : OfflineProfileSource::normalizeVolumeRoot(mounts.first());
    source.root_path = mounts.isEmpty() ? QString() : root;

    const RootProbe probe = probeWindowsPresence(root);
    source.windows_found = probe.windows_found;
    source.readable = probe.readable;
    source.unread_reason = probe.unread_reason;
    source.no_media = probe.no_media;
    source.display_name = volumeLabelOrTail(root, volume_name);
    if (!source.readable || !source.windows_found) {
        return source;
    }
    if (scanStopped(cancelled)) {
        source.cancelled = true;
        return source;
    }

    const OfflineHiveFacts facts =
        OfflineProfileSource::readOfflineHives(root + QStringLiteral("Windows\\"));
    fillHiveFacts(facts, source);

    OfflineProfileScan scan = OfflineProfileSource::scanUsersDirectory(
        root + QStringLiteral("Users\\"), facts, cancelled);
    if (scan.cancelled) {
        source.cancelled = true;
        return source;
    }
    if (!scan.error.isEmpty()) {
        source.readable = false;
        source.unread_reason = scan.error;
        return source;
    }
    source.profiles = std::move(scan.entries);
    return source;
}

/// @brief Every volume but the running system's, by name, mount path and label only: no
///        probe, no hive. What a request is matched against before ONE volume is read.
OfflineSourceDiscovery listVolumeCandidates(const QString& live) {
    OfflineSourceDiscovery result;
    QStringList volume_names;
    QString enum_error;
    if (!enumerateVolumeNames(volume_names, enum_error)) {
        result.error = enum_error;
        return result;
    }
    result.enumeration_ok = true;
    for (const QString& volume_name : volume_names) {
        if (OfflineProfileSource::isLiveSystemRoot(volume_name, live)) {
            continue;
        }
        OfflineVolumeSource candidate;
        candidate.volume_name = volume_name;
        QStringList mounts;
        QString mount_error;
        if (queryMountPaths(volume_name, mounts, mount_error) && !mounts.isEmpty()) {
            candidate.root_path = OfflineProfileSource::normalizeVolumeRoot(mounts.first());
        }
        candidate.display_name = volumeLabelOrTail(candidate.root_path.isEmpty()
                                                       ? volume_name + QLatin1Char('\\')
                                                       : candidate.root_path,
                                                   volume_name);
        result.volumes.push_back(candidate);
    }
    return result;
}

/// @brief Reads every candidate volume into @p result, or records that the scan was stopped. The
///        per-volume decision lives here so discover() reads as the four refusals it must make
///        before any disk is touched, and this function as the walk it then runs.
void collectOfflineVolumes(const QStringList& volume_names,
                           const QString& live,
                           const OfflineScanCancel& cancelled,
                           OfflineSourceDiscovery& result) {
    for (const QString& volume_name : volume_names) {
        if (scanStopped(cancelled)) {
            result.cancelled = true;
            break;
        }
        if (OfflineProfileSource::isLiveSystemRoot(volume_name, live)) {
            continue;  // the running system is the live feature's job, never this one's
        }
        OfflineVolumeSource source = buildVolumeSource(volume_name, cancelled);
        if (source.cancelled) {
            result.cancelled = true;
            break;
        }
        if (source.readable && !source.windows_found) {
            continue;  // a genuinely non-Windows volume: nothing to offer, nothing to claim
        }
        result.volumes.push_back(source);
    }
    if (result.cancelled) {
        // A stopped scan returns nothing rather than what it had reached: a volume whose walk was
        // cut short lists "0 rescuable", which reads as a dead machine rather than a stopped scan.
        result.volumes.clear();
    }
}

}  // namespace

OfflineSourceDiscovery OfflineProfileSource::discover(bool is_elevated,
                                                      const OfflineScanCancel& cancelled) {
    OfflineSourceDiscovery result;
    if (!is_elevated) {
        result.error = elevationRequiredMessage();
        return result;
    }
    if (scanStopped(cancelled)) {
        result.cancelled = true;  // stopped before anything was read: no list is honest
        return result;
    }
    const QString live = liveSystemVolumeName();
    if (live.isEmpty()) {
        result.error = QStringLiteral(
            "This Windows' own volume could not be determined, so the scan refused: without "
            "it, the running system could be read as an offline one.");
        return result;
    }
    QStringList volume_names;
    QString enum_error;
    if (!enumerateVolumeNames(volume_names, enum_error)) {
        result.error = enum_error;
        return result;
    }
    result.enumeration_ok = true;
    collectOfflineVolumes(volume_names, live, cancelled, result);
    return result;
}

OfflineVolumeSource OfflineProfileSource::discoverVolume(const QString& volume_name,
                                                         bool is_elevated) {
    OfflineVolumeSource source;
    source.volume_name = volume_name;
    if (!is_elevated) {
        source.readable = false;
        source.unread_reason = elevationRequiredMessage();
        return source;
    }
    // Named however the technician or the wizard spells it, it must become the volume
    // GUID before it can be compared with the live system or enumerated: refusing a
    // drive letter with "not a GUID" would hide the honest reason ("this is the
    // running Windows") behind a syntax complaint.
    const QString guid = resolveVolumeGuid(volume_name);
    if (guid.isEmpty()) {
        source.readable = false;
        source.unread_reason =
            QStringLiteral("'%1' is not a volume on this PC, or Windows could not name it.")
                .arg(volume_name);
        return source;
    }
    source.volume_name = guid;
    const QString live = liveSystemVolumeName();
    if (live.isEmpty()) {
        source.readable = false;
        source.unread_reason = QStringLiteral("This Windows' own volume could not be determined.");
        return source;
    }
    if (isLiveSystemRoot(guid, live)) {
        source.readable = false;
        source.unread_reason = QStringLiteral(
            "This is the running Windows installation; use the live profile backup for it.");
        return source;
    }
    return buildVolumeSource(guid, {});
}

namespace {

/// @brief One Users subfolder as an entry: its identity from the hives, then its measured size and
///        its default folder selections. Nothing when the scan was stopped -- a half-measured
///        entry would be offered as a profile the technician could rescue.
std::optional<OfflineProfileEntry> buildProfileEntry(const FolderListing& folder,
                                                     const QString& users_root,
                                                     const OfflineHiveFacts& facts,
                                                     const sak::OfflineScanCancel& cancelled) {
    OfflineProfileEntry entry;
    entry.folder_name = folder.name;
    entry.profile_path = users_root + folder.name;
    if (folder.is_reparse) {
        entry.included = false;
        entry.skip_reason = QStringLiteral(
            "This folder is a link, not a real profile folder; it was not opened or measured.");
    } else {
        entry.sid = matchSidForFolder(facts.profile_list, folder.name);
        entry.sid_from_hive = !entry.sid.isEmpty();
        entry.skip_reason = OfflineProfileSource::profileSkipReason(
            folder.name, entry.sid, facts.machine_sid, facts.profile_list_ok);
        entry.included = entry.skip_reason.isEmpty();
    }
    // A link is never walked: on an offline disk "All Users" and "Default User" point at
    // absolute paths that resolve into THIS PC's own folders.
    SizeWalker size_walk(kSizeWalkFileCap, cancelled);
    entry.estimated_size_bytes =
        folder.is_reparse ? -1 : size_walk.walk(entry.profile_path + QLatin1Char('\\'), 0);
    if (scanStopped(cancelled)) {
        return std::nullopt;
    }
    if (entry.included) {
        // The nine default folders are measured folder by folder, which on a slow or failing disk
        // is the longest part of a profile after the size walk, so the stop reaches it too.
        entry.folder_selections = WindowsUserScanner::getDefaultFolderSelections(entry.profile_path,
                                                                                 cancelled);
        if (scanStopped(cancelled)) {
            return std::nullopt;
        }
    }
    return entry;
}

}  // namespace

OfflineProfileScan OfflineProfileSource::scanUsersDirectory(const QString& users_root,
                                                            const OfflineHiveFacts& facts,
                                                            const OfflineScanCancel& cancelled) {
    OfflineProfileScan result;
    QVector<FolderListing> folders;
    if (!listUserFolders(users_root, folders, result.error)) {
        return result;
    }
    result.entries.reserve(folders.size());
    for (const FolderListing& folder : folders) {
        if (scanStopped(cancelled)) {
            result.cancelled = true;
            result.entries.clear();  // a stopped walk's half list is not a list
            return result;
        }
        std::optional<OfflineProfileEntry> entry =
            buildProfileEntry(folder, users_root, facts, cancelled);
        if (!entry.has_value()) {
            result.cancelled = true;
            result.entries.clear();
            return result;
        }
        result.entries.push_back(std::move(*entry));
    }
    return result;
}

// ---------------------------------------------------------------------------
// OfflineProfileSource: elevated helper scripts (unlock, mount, unmount)
// ---------------------------------------------------------------------------

OfflineProfileSource::ElevatedScriptRunner OfflineProfileSource::sessionScriptRunner() {
    return [](const QString& script, const QString& summary) -> std::expected<QString, QString> {
        const auto broker = ElevationBroker::sessionBroker();
        QJsonObject payload;
        payload[QStringLiteral("command")] = script;
        payload[QStringLiteral("timeout_seconds")] = kScriptTimeoutSeconds;
        payload[QStringLiteral("max_output_bytes")] = kHelperOutputBytes;
        const auto result = broker->executeTask(QStringLiteral("RunPowerShell"), summary, payload);
        if (!result) {
            return std::unexpected(
                QStringLiteral("The elevation helper did not run: %1").arg(summary));
        }
        const QString output = result->data.value(QStringLiteral("stdout")).toString();
        if (!result->success) {
            const QString reason = result->error_message.isEmpty() ? outputTail(output)
                                                                   : result->error_message;
            return std::unexpected(reason);
        }
        return output;
    };
}

std::expected<QString, QString> OfflineProfileSource::unlockEncryptedVolume(
    const QString& volume_name,
    const QString& typed_recovery_key,
    const ElevatedScriptRunner& run_elevated) {
    auto key = normalizeRecoveryKey(typed_recovery_key);
    if (!key) {
        return std::unexpected(key.error());
    }
    if (!isVolumeGuidPath(volume_name)) {
        return std::unexpected(QStringLiteral("%1 is not a volume GUID path.").arg(volume_name));
    }
    auto script = bitLockerUnlockScript(volume_name);
    if (!script) {
        return std::unexpected(script.error());
    }
    PartitionScript unlock_script;
    unlock_script.script = *script;
    unlock_script.credential_files.append(
        PartitionScriptCredential{recoveryKeyFilePlaceholder(), *key});
    // Held read-only while the helper reads it; zeroed and removed when this scope ends.
    const StagedScriptCredentials staged(unlock_script);
    if (!staged.ok()) {
        return std::unexpected(
            QStringLiteral("Could not stage the recovery key: %1").arg(staged.error()));
    }
    const auto output = run_elevated(staged.script(),
                                     QStringLiteral("Unlock offline BitLocker volume"));
    if (!output) {
        return std::unexpected(output.error());
    }
    if (!hasMarker(*output, kUnlockMarker)) {
        return std::unexpected(
            QStringLiteral("The unlock did not report success: %1").arg(outputTail(*output)));
    }
    return *output;
}

namespace {

/// @brief @p path with exactly one trailing backslash, as the volume mount-point APIs want it.
std::wstring mountApiPath(const QString& path) {
    QString native = QDir::toNativeSeparators(path);
    while (native.endsWith(QLatin1Char('\\'))) {
        native.chop(1);
    }
    return (native + QLatin1Char('\\')).toStdWString();
}

/// @brief The letters this account's remembered network drives use (HKCU, key Network). The
///        elevated token does not see the technician's unelevated mappings, so they are read
///        from where Windows keeps them.
QStringList rememberedNetworkLetters() {
    QStringList letters;
    HKEY network = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Network", 0, KEY_READ, &network) != ERROR_SUCCESS) {
        return letters;  // no remembered mapping at all
    }
    for (DWORD index = 0;; ++index) {
        std::vector<wchar_t> name(kRegistryKeyBufferChars);
        DWORD name_chars = kRegistryKeyBufferChars;
        if (RegEnumKeyExW(
                network, index, name.data(), &name_chars, nullptr, nullptr, nullptr, nullptr) !=
            ERROR_SUCCESS) {
            break;
        }
        letters.append(
            QString::fromWCharArray(name.data(), static_cast<int>(name_chars)).toUpper());
    }
    RegCloseKey(network);
    return letters;
}

/// @brief The first drive letter from D: up that no volume, share or substitution uses and no
///        remembered network drive of this account claims, or empty. Mapped network drives
///        usually sit at Z: and the letters near it, so the search starts at the other end.
QString freeDriveRoot() {
    constexpr int kFirstUsableLetter = 3;  // D: and later; A: to C: are never handed out
    constexpr int kLetterCount = 26;
    const DWORD used = GetLogicalDrives();
    const QStringList remembered = rememberedNetworkLetters();
    for (int index = kFirstUsableLetter; index < kLetterCount; ++index) {
        const QString letter(QLatin1Char(static_cast<char>('A' + index)));
        if ((used & (1UL << index)) == 0 && !remembered.contains(letter)) {
            return letter + QStringLiteral(":\\");
        }
    }
    return {};
}

bool isDriveRoot(const QString& mount_point) {
    static const QRegularExpression kDriveRoot(QStringLiteral("^[A-Za-z]:\\\\?$"));
    return kDriveRoot.match(mount_point).hasMatch();
}

/// @brief The NT device a volume GUID path names (for example HarddiskVolume7 under Device), or
///        empty when Windows cannot say.
QString volumeDevicePath(const QString& volume_name) {
    QString name = volume_name;
    while (name.endsWith(QLatin1Char('\\'))) {
        name.chop(1);
    }
    name.remove(0, QStringLiteral("\\\\?\\").size());  // "Volume{GUID}"
    std::vector<wchar_t> target(kVolumeNameBufferChars);
    if (QueryDosDeviceW(name.toStdWString().c_str(), target.data(), kVolumeNameBufferChars) == 0) {
        return {};
    }
    return QString::fromWCharArray(target.data());
}

/// @brief What the drive letter of @p root points at now, or empty.
QString driveLetterTarget(const QString& root) {
    std::vector<wchar_t> target(kVolumeNameBufferChars);
    if (QueryDosDeviceW(root.left(kDriveRootChars).toStdWString().c_str(),
                        target.data(),
                        kVolumeNameBufferChars) == 0) {
        return {};
    }
    return QString::fromWCharArray(target.data());
}

std::expected<void, QString> defineDriveLetter(const QString& root, const QString& volume_name) {
    const QString device = volumeDevicePath(volume_name);
    if (device.isEmpty()) {
        return std::unexpected(
            winErrorText(QStringLiteral("find the device of %1").arg(volume_name)));
    }
    if (!DefineDosDeviceW(DDD_RAW_TARGET_PATH,
                          root.left(kDriveRootChars).toStdWString().c_str(),
                          device.toStdWString().c_str())) {
        return std::unexpected(
            winErrorText(QStringLiteral("give %1 the drive letter %2").arg(volume_name, root)));
    }
    return {};
}

std::expected<void, QString> removeDriveLetter(const QString& root, const QString& volume_name) {
    const QString device = volumeDevicePath(volume_name);
    if (device.isEmpty() || driveLetterTarget(root).compare(device, Qt::CaseInsensitive) != 0) {
        return std::unexpected(QStringLiteral("%1 no longer points at %2, so it was left alone.")
                                   .arg(root, volume_name));
    }
    // A denial here, with the letter still pointed at the volume and the mapping ours, is
    // usually a handle briefly open on the volume (the scan of a file just written, the
    // shell enumerating a new volume): wait briefly and try again, bounded. A denial that
    // survives the retries is reported with its last error, and the letter is left for the
    // technician rather than forced.
    DWORD last_code = ERROR_SUCCESS;
    for (int attempt = 0; attempt < kLetterRemoveAttempts; ++attempt) {
        if (attempt > 0) {
            Sleep(kLetterRemoveDelayMs);
        }
        if (DefineDosDeviceW(DDD_RAW_TARGET_PATH | DDD_REMOVE_DEFINITION |
                                 DDD_EXACT_MATCH_ON_REMOVE,
                             root.left(kDriveRootChars).toStdWString().c_str(),
                             device.toStdWString().c_str())) {
            return {};
        }
        last_code = GetLastError();
        if (last_code != ERROR_ACCESS_DENIED) {
            break;
        }
    }
    SetLastError(last_code);  // winErrorText reads the last error, so hand it the last failure
    return std::unexpected(winErrorText(QStringLiteral("remove the drive letter %1").arg(root)));
}

}  // namespace

OfflineMountOps offlineInProcessMountOps() {
    // The app is elevated whenever it mounts (prepareVolume refuses otherwise), so the mount
    // point is made and removed in this process: no helper task that could collide with another.
    return {
        [](const QString& mount_point, const QString& volume_name) -> std::expected<void, QString> {
            if (isDriveRoot(mount_point)) {
                return defineDriveLetter(mount_point, volume_name);
            }
            if (!SetVolumeMountPointW(mountApiPath(mount_point).c_str(),
                                      mountApiPath(volume_name).c_str())) {
                return std::unexpected(
                    winErrorText(QStringLiteral("mount %1 at %2").arg(volume_name, mount_point)));
            }
            return {};
        },
        [](const QString& mount_point, const QString& volume_name) -> std::expected<void, QString> {
            if (isDriveRoot(mount_point)) {
                return removeDriveLetter(mount_point, volume_name);
            }
            // Removes the mount point only; the volume stays online (mountvol /d, not /p).
            if (!DeleteVolumeMountPointW(mountApiPath(mount_point).c_str())) {
                return std::unexpected(
                    winErrorText(QStringLiteral("remove the mount point %1").arg(mount_point)));
            }
            return {};
        }};
}

std::expected<QString, QString> OfflineProfileSource::mountVolumeToRunDirectory(
    const QString& volume_name, const OfflineMountOps& mount_ops) {
    if (!isVolumeGuidPath(volume_name)) {
        return std::unexpected(QStringLiteral("%1 is not a volume GUID path.").arg(volume_name));
    }
    const QString session = app_paths::sessionTempDirectory();
    if (session.isEmpty()) {
        return std::unexpected(QStringLiteral("This run's temporary folder is not established."));
    }
    if (!OfflineProfileSource::folderSupportsMountPoints(session)) {
        return std::unexpected(QStringLiteral(
            "S.A.K. runs from a drive that cannot hold a mount point (exFAT or FAT32), so the "
            "volume would need a drive letter instead."));
    }
    const QString mount_dir =
        QDir(session).filePath(QStringLiteral("offline-%1").arg(no_follow::randomToken()));
    if (!QDir().mkpath(mount_dir)) {
        return std::unexpected(
            QStringLiteral("Could not create the mount directory %1.").arg(mount_dir));
    }
    const QString native_dir = QDir::toNativeSeparators(mount_dir);
    if (const auto added = mount_ops.add(native_dir, volume_name); !added) {
        QDir().rmdir(mount_dir);
        return std::unexpected(added.error());
    }
    return native_dir;
}

std::expected<void, QString> OfflineProfileSource::unmountRunDirectory(
    const QString& mount_directory, const OfflineMountOps& mount_ops) {
    if (!isRunMountDirectory(mount_directory)) {
        return std::unexpected(
            QStringLiteral("%1 is not a mount directory this run created; refusing to unmount "
                           "anything else.")
                .arg(mount_directory));
    }
    if (const auto removed = mount_ops.remove(QDir::toNativeSeparators(mount_directory), QString());
        !removed) {
        return std::unexpected(removed.error());
    }
    QDir().rmdir(QDir::fromNativeSeparators(mount_directory));  // our own now-empty directory
    return {};
}

// ---------------------------------------------------------------------------
// OfflineVolumeMount: the RAII mount the assistant action and the wizard share
// ---------------------------------------------------------------------------

bool OfflineProfileSource::folderSupportsMountPoints(const QString& folder) {
    // A run folder on an exFAT or FAT32 flash drive cannot carry a mount point, so the mount
    // takes a drive letter instead (OfflineVolumeMount::acquireForRunFolder).
    std::vector<wchar_t> root(kVolumeNameBufferChars);
    if (!GetVolumePathNameW(mountApiPath(folder).c_str(), root.data(), kVolumeNameBufferChars)) {
        return false;
    }
    DWORD flags = 0;
    if (!GetVolumeInformationW(root.data(), nullptr, 0, nullptr, nullptr, &flags, nullptr, 0)) {
        return false;
    }
    return (flags & FILE_SUPPORTS_REPARSE_POINTS) != 0;
}

std::expected<OfflineVolumeMount, QString> OfflineVolumeMount::acquire(
    const QString& volume_name, const OfflineMountOps& mount_ops) {
    return acquireForRunFolder(volume_name, app_paths::sessionTempDirectory(), mount_ops);
}

std::expected<OfflineVolumeMount, QString> OfflineVolumeMount::acquireForRunFolder(
    const QString& volume_name, const QString& run_folder, const OfflineMountOps& mount_ops) {
    if (!OfflineProfileSource::isVolumeGuidPath(volume_name)) {
        return std::unexpected(QStringLiteral("%1 is not a volume GUID path.").arg(volume_name));
    }
    if (run_folder.isEmpty() || OfflineProfileSource::folderSupportsMountPoints(run_folder)) {
        const auto directory = OfflineProfileSource::mountVolumeToRunDirectory(volume_name,
                                                                               mount_ops);
        if (!directory) {
            return std::unexpected(directory.error());
        }
        return OfflineVolumeMount(*directory, volume_name, mount_ops, false);
    }
    // exFAT or FAT32 run folder: a temporary drive letter, removed again on release.
    const QString letter = freeDriveRoot();
    if (letter.isEmpty()) {
        return std::unexpected(QStringLiteral(
            "S.A.K. runs from a drive that cannot hold a mount point (exFAT or FAT32), and no "
            "drive letter is free to mount the volume at instead."));
    }
    if (const auto added = mount_ops.add(letter, volume_name); !added) {
        return std::unexpected(added.error());
    }
    return OfflineVolumeMount(letter, volume_name, mount_ops, true);
}

OfflineVolumeMount::OfflineVolumeMount(OfflineVolumeMount&& other) noexcept
    : m_directory(std::move(other.m_directory))
    , m_volume_name(std::move(other.m_volume_name))
    , m_ops(std::move(other.m_ops))
    , m_is_drive_letter(other.m_is_drive_letter) {}

OfflineVolumeMount::~OfflineVolumeMount() {
    if (m_directory.isEmpty()) {
        return;
    }
    // A mount point left on the technician's PC is visible damage, so a release the destructor
    // could not prove is reported, never swallowed. release() keeps the directory on failure,
    // which is what makes this second attempt the last one rather than a loop.
    const auto released = release();
    if (!released) {
        sak::logWarning("The offline mount '{}' could not be removed: {}",
                        m_directory.toStdString(),
                        released.error().toStdString());
    }
}

std::expected<void, QString> OfflineVolumeMount::release() {
    if (m_directory.isEmpty()) {
        return {};  // idempotent: already released
    }
    const auto unmounted = m_is_drive_letter
                               ? m_ops.remove(m_directory, m_volume_name)
                               : OfflineProfileSource::unmountRunDirectory(m_directory, m_ops);
    if (!unmounted) {
        return std::unexpected(unmounted.error());
    }
    m_directory.clear();
    return {};
}

// ---------------------------------------------------------------------------
// OfflineProfileSource: choosing, preparing and converting one offline volume
// ---------------------------------------------------------------------------

namespace {

/// @brief "here is what the scan did find", for the refusals that list alternatives.
QString volumeOptionList(const QVector<OfflineVolumeSource>& volumes) {
    QStringList options;
    for (const OfflineVolumeSource& source : volumes) {
        options.append(QStringLiteral("%1 (%2)").arg(source.display_name, source.volume_name));
    }
    return options.isEmpty() ? QStringLiteral("none") : options.join(QStringLiteral("; "));
}

/// @brief Same list for the volumes that MATCHED a request, so an ambiguous name is answered
///        with the candidates rather than the whole scan.
QString sourceNameList(const QVector<const OfflineVolumeSource*> matches) {
    QStringList options;
    for (const OfflineVolumeSource* source : matches) {
        options.append(QStringLiteral("%1 (%2)").arg(source->display_name, source->volume_name));
    }
    return options.join(QStringLiteral("; "));
}

/// @brief The refusal for a source that was found but could not be read, or mounted and
///        still could not be read. The unmount failing on top of the read failing is said in
///        one message: the technician has to clean up both.
QString unreadSourceRefusal(const OfflineVolumeSource& source,
                            const QString& mount_directory,
                            const QString& release_error) {
    const QString read_problem = source.unread_reason.isEmpty()
                                     ? QStringLiteral("The mounted source could not be read.")
                                     : source.unread_reason;
    if (release_error.isEmpty()) {
        return mount_directory.isEmpty()
                   ? QStringLiteral("The source volume '%1' could not be read: %2")
                         .arg(source.display_name, read_problem)
                   : read_problem;
    }
    return QStringLiteral(
               "%1 The mount directory '%2' could not be removed either; remove it "
               "from an administrator prompt: %3")
        .arg(read_problem, mount_directory, release_error);
}

/// @brief "D", "D:" or "D:\\" as the root "D:\\"; empty for anything else.
QString driveLetterRoot(const QString& wanted) {
    constexpr int kLetterOnly = 1;
    constexpr int kLetterColon = 2;
    constexpr int kLetterColonSlash = 3;
    constexpr int kSlashIndex = 2;
    constexpr char16_t kLastAscii = 0x7F;
    const qsizetype size = wanted.size();
    if (size < kLetterOnly || size > kLetterColonSlash || !wanted.at(0).isLetter() ||
        wanted.at(0).unicode() > kLastAscii) {
        return {};
    }
    if (size >= kLetterColon && wanted.at(1) != QLatin1Char(':')) {
        return {};
    }
    if (size == kLetterColonSlash && wanted.at(kSlashIndex) != QLatin1Char('\\') &&
        wanted.at(kSlashIndex) != QLatin1Char('/')) {
        return {};
    }
    return wanted.left(1).toUpper() + QStringLiteral(":\\");
}

/// @brief One volume against one request, exact matches only: a short request must never
///        select a volume because it happens to occur inside a GUID.
bool volumeMatchesRequest(const OfflineVolumeSource& source, const QString& wanted) {
    if (const QString letter_root = driveLetterRoot(wanted); !letter_root.isEmpty()) {
        return source.root_path.compare(letter_root, Qt::CaseInsensitive) == 0;
    }
    QString bare = wanted;
    while (bare.endsWith(QLatin1Char('\\'))) {
        bare.chop(1);
    }
    if (bare.startsWith(QStringLiteral("\\\\?\\"))) {
        // A GUID path selects only by the whole name, whatever its case.
        return source.volume_name.compare(bare, Qt::CaseInsensitive) == 0;
    }
    if (!source.root_path.isEmpty() && OfflineProfileSource::normalizeVolumeRoot(wanted).compare(
                                           source.root_path, Qt::CaseInsensitive) == 0) {
        return true;
    }
    return source.display_name.compare(wanted, Qt::CaseInsensitive) == 0;
}

}  // namespace

std::expected<OfflineVolumeSource, QString> OfflineProfileSource::matchVolumeRequest(
    const OfflineSourceDiscovery& discovery,
    const QString& requested_volume,
    const QString& caller_label) {
    const QString wanted = requested_volume.trimmed();
    if (wanted.isEmpty()) {
        return std::unexpected(QStringLiteral("%1 needs a source volume: pick one that holds "
                                              "another Windows installation. Found: %2")
                                   .arg(caller_label, volumeOptionList(discovery.volumes)));
    }
    QVector<const OfflineVolumeSource*> found;
    for (const OfflineVolumeSource& source : discovery.volumes) {
        if (volumeMatchesRequest(source, wanted)) {
            found.append(&source);
        }
    }
    if (found.size() == 1) {
        return *found.first();
    }
    if (found.isEmpty()) {
        return std::unexpected(
            QStringLiteral(
                "No offline Windows installation named '%1'. This scan covers every volume except "
                "this PC's own running system.")
                .arg(wanted));
    }
    return std::unexpected(
        QStringLiteral("'%1' matches more than one volume: %2").arg(wanted, sourceNameList(found)));
}

namespace {

/// @brief Takes the mount of an abandoned attempt back down. Returns empty when the release
///        was proven; the reason when it was not (fail closed: the technician must know the
///        mount point is still on their PC).
QString abandonMount(std::optional<OfflineVolumeMount>& mount) {
    if (!mount.has_value()) {
        return {};
    }
    const auto released = mount->release();
    const QString error = released ? QString() : released.error();
    mount.reset();
    return error;
}

/// @brief Mounts an unmounted volume under this run's temp folder, then re-discovers it so the
///        hive facts and the profile paths exist as a walkable directory. On refusal the mount
///        is already taken back down; success moves it into prep.mount.
std::optional<QString> mountOfflineVolume(OfflineVolumeSource& source,
                                          OfflineVolumePrep& prep,
                                          const bool is_elevated,
                                          const OfflineMountOps& mount_ops) {
    auto mounted = OfflineVolumeMount::acquire(source.volume_name, mount_ops);
    if (!mounted) {
        return mounted.error();
    }
    source = OfflineProfileSource::discoverVolume(source.volume_name, is_elevated);
    if (!source.readable || source.root_path.isEmpty()) {
        const QString mount_directory = mounted->directory();
        const auto released = mounted->release();
        return unreadSourceRefusal(source,
                                   mount_directory,
                                   released ? QString() : released.error());
    }
    prep.mount.emplace(std::move(*mounted));
    return std::nullopt;
}

}  // namespace

std::expected<OfflineVolumePrep, QString> OfflineProfileSource::prepareVolume(
    const QString& requested_volume,
    const QString& caller_label,
    const bool is_elevated,
    const OfflineMountOps& mount_ops) {
    if (!is_elevated) {
        return std::unexpected(elevationRequiredMessage());
    }
    const QString live = liveSystemVolumeName();
    if (live.isEmpty()) {
        return std::unexpected(QStringLiteral(
            "This Windows' own volume could not be determined, so the request was refused: "
            "without it, the running system could be read as an offline one."));
    }
    const OfflineSourceDiscovery candidates = listVolumeCandidates(live);
    if (!candidates.enumeration_ok) {
        return std::unexpected(candidates.error);
    }
    const auto found = matchVolumeRequest(candidates, requested_volume, caller_label);
    if (!found) {
        return std::unexpected(found.error());
    }

    OfflineVolumePrep prep;
    OfflineVolumeSource source = *found;
    if (source.root_path.isEmpty()) {
        // Unmounted: mount it first and discover it once, through the mount.
        if (const auto refusal = mountOfflineVolume(source, prep, is_elevated, mount_ops)) {
            return std::unexpected(*refusal);
        }
    } else {
        source = discoverVolume(found->volume_name, is_elevated);
        if (!source.readable) {
            return std::unexpected(unreadSourceRefusal(source, QString(), QString()));
        }
    }
    if (!source.windows_found) {
        const QString release_error = abandonMount(prep.mount);
        if (!release_error.isEmpty()) {
            return std::unexpected(release_error);
        }
        return std::unexpected(
            QStringLiteral(
                "'%1' holds no Windows installation, so there is nothing to rescue from it.")
                .arg(source.display_name));
    }
    prep.source = source;
    return prep;
}

UserProfile OfflineProfileSource::toUserProfile(const OfflineProfileEntry& entry) {
    UserProfile user;
    user.username = entry.folder_name;  // honest label: v1 has no account name, only the folder
    user.sid = entry.sid_from_hive ? entry.sid : QString();
    user.profile_path = entry.profile_path;
    user.total_size_estimated = std::max<qint64>(entry.estimated_size_bytes, 0);
    user.folder_selections = entry.folder_selections;
    user.is_selected = true;
    return user;
}

}  // namespace sak
