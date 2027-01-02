// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/app_paths.h"

#include "sak/elevation_manager.h"
#include "sak/io_write_utils.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/run_virtual_disks.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

#include <windows.h>

#include <aclapi.h>
#include <appmodel.h>
#include <sddl.h>

namespace sak::app_paths {

namespace {

QString writableAppLocalDataLocation() {
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
}

// Build an unpredictable, per-call write-probe file name. A fixed name (the old
// ".sak_write_probe") is guessable, so a pre-planted file or symlink at that path
// could be truncated (and then deleted) by the probe -- destructive when this
// check runs from the elevated helper. pid+timestamp+counter makes the name
// impractical to pre-plant.
QString makeWriteProbeName() {
    static std::atomic<quint64> counter{0};
    const quint64 seq = counter.fetch_add(1, std::memory_order_relaxed);
    return QStringLiteral(".sak_write_probe_%1_%2_%3")
        .arg(QCoreApplication::applicationPid())
        .arg(QDateTime::currentMSecsSinceEpoch())
        .arg(seq);
}

bool isWritableDirectory(const QString& path) {
    if (path.trimmed().isEmpty()) {
        return false;
    }
    if (!QDir().mkpath(path)) {
        return false;
    }

    const QString probe_path = QDir(path).filePath(makeWriteProbeName());
    QFile probe(probe_path);
    // NewOnly is an exclusive create: it fails if ANYTHING already exists at the
    // name (a real file, or a symlink/reparse point planted to redirect us), so
    // the probe never truncates or follows a link into a victim file. Combined
    // with the unpredictable name, there is nothing to clobber.
    if (!probe.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return false;
    }
    probe.close();
    QFile::remove(probe_path);
    return true;
}

// Join a child onto a data root, propagating the fail-closed empty sentinel. When
// dataRoot() (or a derived directory) is empty, QDir(QString()).filePath(child)
// would resolve to a current-working-directory-relative path (e.g. "./config"),
// silently reintroducing the CWD-derived path this module refuses to produce. An
// empty root must stay empty so ConfigManager's mkpath fails and startup fails closed.
QString joinDataPath(const QString& root, const QString& child) {
    if (root.trimmed().isEmpty()) {
        return QString();
    }
    return QDir(root).filePath(child);
}

}  // namespace

QString applicationDirectory() {
    // Return the real executable directory only. When it is unavailable (no
    // QCoreApplication instance yet), fail closed with an empty string rather than
    // substituting the attacker-influenceable current working directory. dataRoot()
    // skips the portable branch when this is empty, so no data path is ever derived
    // from the current directory.
    return QCoreApplication::applicationDirPath();
}

bool isPackaged() {
    UINT32 length = 0;
    const LONG result = GetCurrentPackageFullName(&length, nullptr);
    return result == ERROR_INSUFFICIENT_BUFFER;
}

std::expected<QString, QString> decideDataRoot(
    bool packaged,
    const QString& app_dir,
    const QString& per_user_location,
    const std::function<bool(const QString&)>& writable) {
    if (packaged) {
        // An MSIX install's own folder is read-only by design; its per-user location IS its home.
        if (per_user_location.trimmed().isEmpty()) {
            return std::unexpected(
                QStringLiteral("Windows did not provide a data folder for this packaged install."));
        }
        return per_user_location;
    }
    if (app_dir.trimmed().isEmpty()) {
        return std::unexpected(
            QStringLiteral("The program folder could not be determined, so there is no portable "
                           "data folder to use."));
    }
    const QString portable_data = QDir(app_dir).filePath(QStringLiteral("data"));
    if (!writable || !writable(portable_data)) {
        // No fallback (owner rule): settings and logs silently moving to %LOCALAPPDATA% meant a
        // "portable" tool left data on the host and the user never knew where it went.
        return std::unexpected(
            QStringLiteral("S.A.K. Utility keeps its settings, logs and temporary files in the "
                           "\"data\" folder next to the program, and that folder is not writable:\n"
                           "%1\n\nMove the program to a folder you can write to (for example a "
                           "USB drive or your Documents folder, not Program Files or a read-only "
                           "drive), or run it with permission to write there.")
                .arg(QDir::toNativeSeparators(portable_data)));
    }
    return portable_data;
}

std::expected<QString, QString> initializeDataRoot() {
    // Decided once per process: the probe used to create data/ and write a file on EVERY path
    // lookup, and a later lookup could land somewhere else than an earlier one.
    static std::once_flag once;
    static std::expected<QString, QString> decision = std::unexpected(QString());
    std::call_once(once, []() {
        decision = decideDataRoot(isPackaged(),
                                  applicationDirectory(),
                                  writableAppLocalDataLocation(),
                                  isWritableDirectory);
    });
    return decision;
}

QString dataRoot() {
    const auto decided = initializeDataRoot();
    // Empty when undecidable: every derived path is then empty too, so nothing is written to a
    // working-directory-relative location (joinDataPath keeps the empty sentinel).
    return decided ? *decided : QString();
}
std::expected<no_follow::HeldDirectory, QString> openDataSubdirectory(const QString& name) {
    const QString root = dataRoot();
    if (root.isEmpty()) {
        return std::unexpected(QStringLiteral("There is no data folder"));
    }
    // The program's own folder (or, packaged, the per-user location) is the anchor: whatever was
    // launched is trusted wherever links put it. "data" and the folder below it are checked.
    const bool packaged = isPackaged();
    auto anchor = no_follow::HeldDirectory::openAnchor(packaged ? root : applicationDirectory());
    if (!anchor) {
        return std::unexpected(anchor.error());
    }
    return packaged ? anchor->child(name, true)
                    : anchor->descend(QStringLiteral("data/") + name, true);
}

QString configDirectory() {
    return joinDataPath(dataRoot(), QStringLiteral("config"));
}

QString configFilePath() {
    return joinDataPath(configDirectory(), QStringLiteral("Utility.ini"));
}

QString uiStateFilePath() {
    return joinDataPath(configDirectory(), QStringLiteral("ui_state.ini"));
}

QString logsDirectory() {
    return joinDataPath(dataRoot(), QStringLiteral("logs"));
}

QString crashesDirectory() {
    return joinDataPath(dataRoot(), QStringLiteral("crashes"));
}

QString tempDirectory() {
    return joinDataPath(dataRoot(), QStringLiteral("temp"));
}

// ======================================================================
// This run's temporary folder (data\temp\run-<pid>-<random>)
// ======================================================================

namespace {

// Elevated: SYSTEM and Administrators only. Not elevated: the person running it as well. Either
// way no other account can create a link or a file in it on a volume that keeps ACLs (owner,
// 2026-11-11: nothing of ours lives outside the program's folder, so this is where TEMP goes).
constexpr QLatin1StringView kElevatedRunSddl{"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"};
constexpr QLatin1StringView kRunFolderPrefix{"run-%1-"};
// The run folder's random part: 8 hex digits, not 32, so the paths DISM works with inside it stay
// short (windows_image::kMaxMountPathChars). The process ID before it is what tells a stale folder.
constexpr int kRunFolderRandomHexDigits = 8;

/// A file's identity on its volume (GetFileInformationByHandle): the same folder, not one put in
/// its place under the same name.
struct FileIdentity {
    DWORD volume{0};
    ULONGLONG index{0};
    bool operator==(const FileIdentity&) const = default;
};

/// One of this run's mount folders in data\temp: held while it is empty and nothing is mounted
/// there, let go of while an image is mounted (releaseRunMountFolder).
struct RunMount {
    QString path;
    FileIdentity identity;
    std::optional<no_follow::HeldDirectory> held;
};

struct RunTempState {
    std::optional<no_follow::HeldDirectory> temp_root;  ///< data\temp, held for the whole run
    std::optional<no_follow::HeldDirectory> run;        ///< this run's folder, held until exit
    std::vector<RunMount> mounts;                       ///< this run's mount folders in data\temp
};

// A mount folder's record in its run's folder: "<name>.mount" (createRunMountFolder).
constexpr QLatin1StringView kMountRecordSuffix{".mount"};
// A folder in data\temp where this run's work attaches a virtual disk: "<name>.vdisk"
// (recordRunVirtualDiskUse).
constexpr QLatin1StringView kVirtualDiskRecordSuffix{".vdisk"};

RunTempState& runTempState() {
    static RunTempState state;
    return state;
}

std::mutex& runTempMutex() {
    static std::mutex mutex;
    return mutex;
}

QString currentUserSidString() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return {};
    }
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    std::vector<std::byte> buffer(needed);
    QString sid_text;
    if (needed != 0 && GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed) != 0) {
        LPWSTR text = nullptr;
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
        if (ConvertSidToStringSidW(user->User.Sid, &text) != 0) {
            sid_text = QString::fromWCharArray(text);
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid_text;
}

std::expected<QString, QString> runFolderSddl() {
    if (ElevationManager::isElevated()) {
        return kElevatedRunSddl;
    }
    const QString user = currentUserSidString();
    if (user.isEmpty()) {
        return std::unexpected(QStringLiteral("Cannot read this account's identity"));
    }
    return kElevatedRunSddl + QStringLiteral("(A;OICI;FA;;;%1)").arg(user);
}

/// Under runTempMutex(): data\temp, held once for the whole run.
std::expected<no_follow::HeldDirectory*, QString> holdTempRootLocked() {
    RunTempState& state = runTempState();
    if (state.temp_root) {
        return &*state.temp_root;
    }
    auto root = openDataSubdirectory(QStringLiteral("temp"));
    if (!root) {
        return std::unexpected(root.error());
    }
    return &state.temp_root.emplace(std::move(*root));
}

bool pointTempVariablesAt(const QString& folder) {
    const QByteArray native = QDir::toNativeSeparators(folder).toLocal8Bit();
    // Both must land: half a redirect leaves children choosing between two folders.
    const bool tmp_set = qputenv("TMP", native);
    const bool temp_set = qputenv("TEMP", native);
    return tmp_set && temp_set;
}

/// data\temp and this run's folder in it, both held.
struct RunFolders {
    no_follow::HeldDirectory* temp_root{nullptr};
    no_follow::HeldDirectory* run{nullptr};
};

/// Under runTempMutex(): this run's folders, made (and TMP and TEMP pointed at the run's) the
/// first time. Every caller that then works in them does so under the same hold, so a
/// removeSessionTempDirectory() on another thread cannot take the run folder away in between.
std::expected<RunFolders, QString> runFoldersLocked() {
    RunTempState& state = runTempState();
    const auto root = holdTempRootLocked();
    if (!root) {
        return std::unexpected(root.error());
    }
    if (state.run) {
        return RunFolders{.temp_root = *root, .run = &*state.run};
    }
    const auto sddl = runFolderSddl();
    if (!sddl) {
        return std::unexpected(sddl.error());
    }
    auto run = (*root)->createUniqueChild(
        QString(kRunFolderPrefix).arg(QCoreApplication::applicationPid()),
        *sddl,
        kRunFolderRandomHexDigits);
    if (!run) {
        return std::unexpected(run.error());
    }
    if (!pointTempVariablesAt(run->path())) {
        const QString failed = run->path();
        run = std::unexpected(QString());
        if (const auto removed = no_follow::removeTree(failed); !removed) {
            sak::logWarning("Could not remove the unused temporary folder: {}",
                            removed.error().toStdString());
        }
        return std::unexpected(QStringLiteral("Cannot point TMP and TEMP at %1").arg(failed));
    }
    return RunFolders{.temp_root = *root, .run = &state.run.emplace(std::move(*run))};
}

}  // namespace

std::expected<QString, QString> establishSessionTempDirectory() {
    const std::scoped_lock lock(runTempMutex());
    const auto folders = runFoldersLocked();
    if (!folders) {
        return std::unexpected(folders.error());
    }
    return folders->run->path();
}

std::expected<std::pair<no_follow::UniqueHandle, QString>, QString> writeHeldSessionTempFile(
    const QString& name, const QByteArray& bytes) {
    if (auto established = establishSessionTempDirectory(); !established) {
        return std::unexpected(established.error());
    }
    const std::scoped_lock lock(runTempMutex());
    const RunTempState& state = runTempState();
    if (!state.run) {
        return std::unexpected(QStringLiteral("There is no temporary folder"));
    }
    auto held = no_follow::writeHeldReadOnlyFile(*state.run, name, bytes);
    if (!held) {
        return std::unexpected(held.error());
    }
    return std::pair<no_follow::UniqueHandle, QString>(std::move(*held), state.run->filePath(name));
}

QString sessionTempDirectory() {
    const std::scoped_lock lock(runTempMutex());
    const RunTempState& state = runTempState();
    return state.run ? state.run->path() : QString();
}

QProcessEnvironment withSessionTemp(QProcessEnvironment environment) {
    const auto dir = establishSessionTempDirectory();
    if (!dir) {
        return environment;  // TMP and TEMP then still name what this process already uses
    }
    const QString native = QDir::toNativeSeparators(*dir);
    environment.insert(QStringLiteral("TMP"), native);
    environment.insert(QStringLiteral("TEMP"), native);
    return environment;
}

namespace {

struct ChildWorkingDirectory {
    std::mutex mutex;
    QString path;
};

ChildWorkingDirectory& childWorkingDirectoryState() {
    static ChildWorkingDirectory state;
    return state;
}

QString systemDirectoryPath() {
    std::array<wchar_t, MAX_PATH> system{};
    const UINT length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    if (length == 0 || length >= system.size()) {
        return {};
    }
    return QString::fromWCharArray(system.data(), static_cast<qsizetype>(length));
}

}  // namespace

void captureChildWorkingDirectory() {
    ChildWorkingDirectory& state = childWorkingDirectoryState();
    const std::scoped_lock lock(state.mutex);
    if (state.path.isEmpty()) {
        state.path = QDir::toNativeSeparators(QDir::currentPath());
    }
}

QString childWorkingDirectory() {
    ChildWorkingDirectory& state = childWorkingDirectoryState();
    const std::scoped_lock lock(state.mutex);
    return state.path.isEmpty() ? systemDirectoryPath() : state.path;
}

void leaveDataFolderAsWorkingDirectory() {
    const QString root = QDir::cleanPath(dataRoot());
    const QString current = QDir::cleanPath(QDir::currentPath());
    const bool inside = !root.isEmpty() &&
                        (current.compare(root, Qt::CaseInsensitive) == 0 ||
                         current.startsWith(root + QLatin1Char('/'), Qt::CaseInsensitive));
    if (!inside) {
        return;
    }
    const std::wstring system = systemDirectoryPath().toStdWString();
    if (system.empty() || SetCurrentDirectoryW(system.c_str()) == 0) {
        sak::logWarning("Could not leave the data folder as the working directory: error {}",
                        std::to_string(GetLastError()));
    }
}

void removeSessionTempDirectory() {
    leaveDataFolderAsWorkingDirectory();
    const std::scoped_lock lock(runTempMutex());
    RunTempState& state = runTempState();
    if (!state.run) {
        return;
    }
    const QString folder = state.run->path();
    state.run.reset();  // let go of it; data\temp stays held, so the path still lands there
    if (auto removed = no_follow::removeTree(folder); !removed) {
        // Something still holds a file there (a program started from S.A.K. that outlived it):
        // the next start removes what is left.
        sak::logWarning("Could not remove this run's temporary folder: {}",
                        removed.error().toStdString());
    }
}

namespace {

/// The empty data folders this run made and holds (establishEmptyDataFolder), by name.
struct EmptyDataFolders {
    std::mutex mutex;
    std::map<QString, no_follow::HeldDirectory> held;
};

EmptyDataFolders& emptyDataFolders() {
    static EmptyDataFolders folders;
    return folders;
}

/// The data folder itself, held: the program's folder (or, packaged, the per-user location) is
/// the anchor, as for openDataSubdirectory.
std::expected<no_follow::HeldDirectory, QString> holdDataRoot() {
    const QString root = dataRoot();
    if (root.isEmpty()) {
        return std::unexpected(QStringLiteral("There is no data folder"));
    }
    const bool packaged = isPackaged();
    auto anchor = no_follow::HeldDirectory::openAnchor(packaged ? root : applicationDirectory());
    if (!anchor || packaged) {
        return anchor;
    }
    return anchor->descend(QStringLiteral("data"), true);
}

bool isEmptyFolder(const QString& path) {
    return QDir(path).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System |
                              QDir::NoDotAndDotDot);
}

/// True when another process holds @p path open without letting it be deleted: what a program
/// an earlier run started does while the folder is its working directory (W-D9 (B)).
bool heldOpenByAnotherProcess(const QString& path) {
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    HANDLE probe = CreateFileW(native.c_str(),
                               DELETE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr,
                               OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                               nullptr);
    if (probe == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_SHARING_VIOLATION;
    }
    CloseHandle(probe);
    return false;
}

/// One ACE of each DACL is the same entry: an allow entry with the same flags, rights and account.
bool sameAce(void* actual, void* expected) {
    const auto* actual_header = static_cast<const ACE_HEADER*>(actual);
    const auto* expected_header = static_cast<const ACE_HEADER*>(expected);
    if (actual_header->AceType != ACCESS_ALLOWED_ACE_TYPE ||
        expected_header->AceType != ACCESS_ALLOWED_ACE_TYPE ||
        actual_header->AceFlags != expected_header->AceFlags) {
        return false;
    }
    auto* actual_ace = static_cast<ACCESS_ALLOWED_ACE*>(actual);
    auto* expected_ace = static_cast<ACCESS_ALLOWED_ACE*>(expected);
    return actual_ace->Mask == expected_ace->Mask &&
           EqualSid(&actual_ace->SidStart, &expected_ace->SidStart) != 0;
}

/// Both descriptors' DACLs are protected, or neither is.
bool sameProtection(PSECURITY_DESCRIPTOR actual, PSECURITY_DESCRIPTOR expected) {
    SECURITY_DESCRIPTOR_CONTROL actual_control = 0;
    SECURITY_DESCRIPTOR_CONTROL expected_control = 0;
    DWORD revision = 0;
    return GetSecurityDescriptorControl(actual, &actual_control, &revision) != 0 &&
           GetSecurityDescriptorControl(expected, &expected_control, &revision) != 0 &&
           (actual_control & SE_DACL_PROTECTED) == (expected_control & SE_DACL_PROTECTED);
}

/// @p actual (a DACL as Windows keeps it) has exactly @p expected_descriptor's entries, in
/// order, with the same protection.
bool sameDacl(PSECURITY_DESCRIPTOR actual_descriptor,
              PACL actual,
              PSECURITY_DESCRIPTOR expected_descriptor) {
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL expected = nullptr;
    if (actual == nullptr ||
        GetSecurityDescriptorDacl(expected_descriptor, &present, &expected, &defaulted) == 0 ||
        expected == nullptr || !sameProtection(actual_descriptor, expected_descriptor) ||
        actual->AceCount != expected->AceCount) {
        return false;
    }
    for (DWORD index = 0; index < actual->AceCount; ++index) {
        void* actual_ace = nullptr;
        void* expected_ace = nullptr;
        if (GetAce(actual, index, &actual_ace) == 0 ||
            GetAce(expected, index, &expected_ace) == 0 || !sameAce(actual_ace, expected_ace)) {
            return false;
        }
    }
    return true;
}

/// The folder @p held has exactly the DACL @p sddl describes. On a volume that keeps no
/// permissions (FAT), where S.A.K. writes none, there is nothing to compare.
bool hasExactly(const no_follow::HeldDirectory& held, const QString& sddl) {
    if (!no_follow::volumeKeepsAcls(held.handle())) {
        return true;
    }
    PACL actual = nullptr;
    PSECURITY_DESCRIPTOR actual_descriptor = nullptr;
    if (GetSecurityInfo(held.handle(),
                        SE_FILE_OBJECT,
                        DACL_SECURITY_INFORMATION,
                        nullptr,
                        nullptr,
                        &actual,
                        nullptr,
                        &actual_descriptor) != ERROR_SUCCESS) {
        return false;
    }
    PSECURITY_DESCRIPTOR expected_descriptor = nullptr;
    const std::wstring text = sddl.toStdWString();
    const bool same = ConvertStringSecurityDescriptorToSecurityDescriptorW(
                          text.c_str(), SDDL_REVISION_1, &expected_descriptor, nullptr) != 0 &&
                      sameDacl(actual_descriptor, actual, expected_descriptor);
    LocalFree(expected_descriptor);
    LocalFree(actual_descriptor);
    return same;
}

/// W-D9 (B), the one case an earlier run's data\<name> is kept: a program that run started still
/// has it as its working directory, so it cannot be removed. Reused when it is still empty, not
/// a link, and has exactly the permissions @p sddl describes; refused otherwise.
std::expected<no_follow::HeldDirectory, QString> reuseFolderStillInUse(
    const no_follow::HeldDirectory& data, const QString& name, const QString& sddl) {
    auto existing = data.child(name, false);
    if (!existing) {
        return std::unexpected(existing.error());
    }
    if (!isEmptyFolder(existing->path())) {
        return std::unexpected(
            QStringLiteral("%1 is in use by another program and is no longer empty; S.A.K. does "
                           "not use it.")
                .arg(existing->path()));
    }
    if (!hasExactly(*existing, sddl)) {
        return std::unexpected(
            QStringLiteral("%1 is in use by another program and its permissions are not the ones "
                           "S.A.K. gives it; S.A.K. does not use it.")
                .arg(existing->path()));
    }
    return existing;
}

/// Make data\<name> this run's own empty folder with the DACL @p sddl: one an earlier run left
/// is removed first, or reused when a program still runs in it (reuseFolderStillInUse). Refused
/// when it is a link or holds anything.
std::expected<no_follow::HeldDirectory, QString> freshEmptyFolder(
    const no_follow::HeldDirectory& data, const QString& name, const QString& sddl) {
    const QString path = data.filePath(name);
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink() && !info.isJunction()) {
        return data.createChild(name, sddl);
    }
    auto existing = data.child(name, false);
    if (!existing) {
        return std::unexpected(existing.error());
    }
    if (!isEmptyFolder(existing->path())) {
        return std::unexpected(
            QStringLiteral("%1 is not empty; S.A.K. keeps nothing there, so it is left alone "
                           "and not used.")
                .arg(existing->path()));
    }
    existing = std::unexpected(QString());  // let go of it before probing or removing it
    if (heldOpenByAnotherProcess(path)) {
        return reuseFolderStillInUse(data, name, sddl);
    }
    if (const auto removed = no_follow::removeTree(path); !removed) {
        return std::unexpected(removed.error());
    }
    return data.createChild(name, sddl);
}

}  // namespace

std::expected<QString, QString> establishEmptyDataFolder(const QString& name,
                                                         const QStringList& extra_aces) {
    EmptyDataFolders& folders = emptyDataFolders();
    const std::scoped_lock lock(folders.mutex);
    if (const auto found = folders.held.find(name); found != folders.held.end()) {
        return found->second.path();
    }
    const auto data = holdDataRoot();
    if (!data) {
        return std::unexpected(data.error());
    }
    const auto sddl = runFolderSddl();
    if (!sddl) {
        return std::unexpected(sddl.error());
    }
    auto created = freshEmptyFolder(*data, name, *sddl + extra_aces.join(QString()));
    if (!created) {
        return std::unexpected(created.error());
    }
    QString path = created->path();
    folders.held.emplace(name, std::move(*created));
    return path;
}

namespace {

/// The process ID a run folder's name carries, or -1 when it is not a run folder's name.
qint64 runFolderPid(const QString& entry) {
    // run-<pid>-<8 hex> is a run folder (0.9.3's had 32 hex digits); session-<pid> is 0.9.2's.
    static const QRegularExpression kRunFolder(
        QStringLiteral("^(?:session-(\\d+)|run-(\\d+)-[0-9a-f]{8}(?:[0-9a-f]{24})?)$"));
    constexpr int kSessionPidGroup = 1;  // 0.9.2's session-<pid>
    constexpr int kRunPidGroup = 2;      // run-<pid>-<random>
    const auto match = kRunFolder.match(entry);
    if (!match.hasMatch()) {
        return -1;
    }
    const QString pid_text = match.captured(kSessionPidGroup).isEmpty()
                                 ? match.captured(kRunPidGroup)
                                 : match.captured(kSessionPidGroup);
    return pid_text.toLongLong();
}

std::optional<FileIdentity> identityOf(HANDLE handle) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(handle, &info) == 0) {
        return std::nullopt;
    }
    constexpr unsigned kHighShift = 32;
    return FileIdentity{
        .volume = info.dwVolumeSerialNumber,
        .index = (static_cast<ULONGLONG>(info.nFileIndexHigh) << kHighShift) | info.nFileIndexLow,
    };
}

/// The identity of what the name @p path itself is, opened without following a link there: a
/// junction or link put in a folder's place has its own identity, not the folder's.
std::optional<FileIdentity> identityOfName(const QString& path) {
    const std::wstring name = QDir::toNativeSeparators(path).toStdWString();
    const no_follow::UniqueHandle handle(
        CreateFileW(name.c_str(),
                    FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                    nullptr));
    return handle.valid() ? identityOf(handle.get()) : std::nullopt;
}

/// "volume:index" in hex, for a message.
QString describeIdentity(const std::optional<FileIdentity>& identity) {
    if (!identity) {
        return QStringLiteral("unreadable");
    }
    constexpr int kHexBase = 16;
    return QStringLiteral("%1:%2")
        .arg(identity->volume, 0, kHexBase)
        .arg(identity->index, 0, kHexBase);
}

/// Under runTempMutex(): this run's mount folder @p path, or null.
RunMount* runMountLocked(const QString& path) {
    for (RunMount& mount : runTempState().mounts) {
        if (mount.path.compare(QDir::toNativeSeparators(path), Qt::CaseInsensitive) == 0) {
            return &mount;
        }
    }
    return nullptr;
}

}  // namespace

namespace {

/// Under runTempMutex(): the step at which createRunMountFolderLocked is made to fail, and what
/// sees a folder before it is discarded. Only setMountFolderFaultForTesting (SAK_CORE_TEST_HOOKS)
/// sets it; in the product it stays None and empty.
struct MountFolderFaultHook {
    MountFolderFault fault{MountFolderFault::None};
    std::function<void(const QString&)> before_discard;
};

MountFolderFaultHook& mountFolderFaultHook() {
    static MountFolderFaultHook hook;
    return hook;
}

MountFolderFault mountFolderFault() {
    return mountFolderFaultHook().fault;
}

/// Under runTempMutex(): removes a mount folder this run made and will not use, @p path, and its
/// record, @p record (empty when none was written). Nothing it leaves is silent: what stays is
/// logged with its path, and the returned text (empty when everything went) says what stayed,
/// for the caller's error. A folder left unrecorded is a stale mount folder to the next start's
/// sweep (staleMountFolders), which removes it.
QString discardUnusedMountFolder(const QString& path, const QString& record) {
    if (const auto& hook = mountFolderFaultHook().before_discard) {
        hook(path);
    }
    QStringList left;
    if (auto removed = no_follow::removeTree(path); !removed) {
        sak::logWarning("Could not remove the mount folder: {}", removed.error().toStdString());
        left.append(QStringLiteral("the mount folder %1 could not be removed (%2)")
                        .arg(QDir::toNativeSeparators(path), removed.error()));
    }
    if (!record.isEmpty() && QFileInfo::exists(record) && !QFile::remove(record)) {
        sak::logWarning("Could not remove the mount folder's record: {}",
                        QDir::toNativeSeparators(record).toStdString());
        left.append(QStringLiteral("its record %1 could not be removed")
                        .arg(QDir::toNativeSeparators(record)));
    }
    return left.isEmpty() ? QString() : QStringLiteral("; ") + left.join(QStringLiteral("; "));
}

/// Under runTempMutex(): removes @p record, a record file in this run's folder (one that is not
/// there is removed). One that stays is logged with its path and why, never silently; it goes
/// with the run folder at exit, or with the next start's sweep. @p what names it in the log.
void removeRunRecord(const QString& record, std::string_view what) {
    QFile file(record);
    if (!file.exists() || file.remove()) {
        return;
    }
    sak::logWarning("Could not remove the {}: {} ({})",
                    what,
                    QDir::toNativeSeparators(record).toStdString(),
                    file.errorString().toStdString());
}

/// Under runTempMutex(), in @p folders (runFoldersLocked): a new mount folder in data\temp, held
/// and recorded ("<name>.mount" in the run folder), so a later start knows every one of them.
std::expected<QString, QString> createRunMountFolderLocked(const QString& sddl,
                                                           const RunFolders& folders) {
    RunTempState& state = runTempState();
    auto folder = folders.temp_root->createUniqueChild(QString::fromLatin1(kMountFolderPrefix),
                                                       sddl,
                                                       kMountFolderRandomHexDigits);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    const QString name = QFileInfo(folder->path()).fileName();
    const QString path = folder->path();
    const QString record_path = folders.run->filePath(name + kMountRecordSuffix);
    QFile record(record_path);
    if (mountFolderFault() == MountFolderFault::Record ||
        !record.open(QIODevice::NewOnly | QIODevice::WriteOnly)) {
        folder = std::unexpected(QString());  // let go of it before removing it
        return std::unexpected(QStringLiteral("Cannot record the mount folder %1").arg(name) +
                               discardUnusedMountFolder(path, QString()));
    }
    record.close();
    const auto identity = mountFolderFault() == MountFolderFault::Identity
                              ? std::nullopt
                              : identityOf(folder->handle());
    if (!identity) {
        folder = std::unexpected(QString());
        return std::unexpected(QStringLiteral("Cannot read the mount folder %1").arg(name) +
                               discardUnusedMountFolder(path, record_path));
    }
    state.mounts.push_back(
        RunMount{.path = path, .identity = *identity, .held = std::move(*folder)});
    return state.mounts.back().path;
}

/// Under runTempMutex(): why the folder @p path, whose image was just unmounted, may not be removed
/// (a link, or something in it), or empty when it may.
QString unmountedFolderProblem(const QString& path) {
    if (no_follow::entryKind(path) != no_follow::EntryKind::Directory) {
        return QStringLiteral("it is not an ordinary folder");
    }
    if (!QDir(path)
             .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
             .isEmpty()) {
        return QStringLiteral("it is not empty");
    }
    return {};
}

}  // namespace

#ifdef SAK_CORE_TEST_HOOKS
void setMountFolderFaultForTesting(MountFolderFault fault,
                                   std::function<void(const QString&)> before_discard) {
    const std::scoped_lock lock(runTempMutex());
    mountFolderFaultHook() = {.fault = fault, .before_discard = std::move(before_discard)};
}
#endif  // SAK_CORE_TEST_HOOKS

std::expected<QString, QString> createRunMountFolder() {
    const auto sddl = runFolderSddl();
    if (!sddl) {
        return std::unexpected(sddl.error());
    }
    const std::scoped_lock lock(runTempMutex());
    const auto folders = runFoldersLocked();
    if (!folders) {
        return std::unexpected(folders.error());
    }
    return createRunMountFolderLocked(*sddl, *folders);
}

std::expected<void, QString> releaseRunMountFolder(const QString& path) {
    const std::scoped_lock lock(runTempMutex());
    RunMount* mount = runMountLocked(path);
    if (mount == nullptr) {
        return std::unexpected(QStringLiteral("%1 is not a mount folder of this run").arg(path));
    }
    // DISM cannot unmount an image from a folder S.A.K. holds open (0xc1420117, measured on
    // testpc2 on 2026-11-17), so the hold goes for the mount.
    mount->held.reset();
    // Still the folder this run made, not a link or another folder put in its place.
    if (const auto now = identityOfName(mount->path); now != mount->identity) {
        return std::unexpected(
            QStringLiteral("Before mounting, the mount folder %1 is not the one "
                           "S.A.K. made (file %2, made as %3)")
                .arg(path, describeIdentity(now), describeIdentity(mount->identity)));
    }
    return {};
}

std::expected<void, QString> checkRunMountFolder(const QString& path) {
    const std::scoped_lock lock(runTempMutex());
    const RunMount* mount = runMountLocked(path);
    if (mount == nullptr) {
        return std::unexpected(QStringLiteral("%1 is not a mount folder of this run").arg(path));
    }
    if (mount->identity != identityOfName(mount->path)) {
        return std::unexpected(QStringLiteral("The mount folder %1 changed while the image was "
                                              "being mounted; the image was discarded")
                                   .arg(path));
    }
    return {};
}

std::expected<QString, QString> replaceRunMountFolder(const QString& path) {
    const auto sddl = runFolderSddl();
    if (!sddl) {
        return std::unexpected(sddl.error());
    }
    const std::scoped_lock lock(runTempMutex());
    RunTempState& state = runTempState();
    if (runMountLocked(path) == nullptr || !state.run) {
        return std::unexpected(QStringLiteral("%1 is not a mount folder of this run").arg(path));
    }
    // DISM's unmount of a real image can leave a new folder under the name, with an inherited,
    // unprotected DACL (testpc2, 2026-11-17): it is removed, never used again.
    if (const QString problem = unmountedFolderProblem(path); !problem.isEmpty()) {
        return std::unexpected(
            QStringLiteral("The mount folder %1 was not removed after the unmount: %2")
                .arg(path, problem));
    }
    std::erase_if(state.mounts, [&path](const RunMount& mount) {
        return mount.path.compare(QDir::toNativeSeparators(path), Qt::CaseInsensitive) == 0;
    });
    if (auto removed = no_follow::removeTree(path); !removed) {
        return std::unexpected(removed.error());
    }
    const QString old_name = QFileInfo(path).fileName();
    removeRunRecord(state.run->filePath(old_name + kMountRecordSuffix),
                    "replaced mount folder's record");
    const auto folders = runFoldersLocked();
    if (!folders) {
        return std::unexpected(folders.error());
    }
    auto fresh = createRunMountFolderLocked(*sddl, *folders);
    if (fresh) {
        sak::logInfo("Windows image servicing: the next image is mounted in a new folder, {}",
                     QDir::toNativeSeparators(*fresh).toStdString());
    }
    return fresh;
}

void removeRunMountFolder(const QString& path) {
    const std::scoped_lock lock(runTempMutex());
    RunTempState& state = runTempState();
    std::erase_if(state.mounts, [&path](const RunMount& mount) {
        return mount.path.compare(QDir::toNativeSeparators(path), Qt::CaseInsensitive) == 0;
    });
    if (auto removed = no_follow::removeTree(path); !removed) {
        sak::logWarning("Could not remove the mount folder: {}", removed.error().toStdString());
        return;  // the record stays, so the next start removes it with this run's folder
    }
    if (state.run) {
        removeRunRecord(state.run->filePath(QFileInfo(path).fileName() + kMountRecordSuffix),
                        "mount folder's record");
    }
}

std::expected<void, QString> recordRunVirtualDiskUse(const QString& entry) {
    // One plain name: the record is a file directly in this run's folder.
    const bool plain_name = !entry.isEmpty() && !entry.contains(QLatin1Char('/')) &&
                            !entry.contains(QLatin1Char('\\')) && entry != QStringLiteral(".") &&
                            entry != QStringLiteral("..");
    if (!plain_name) {
        return std::unexpected(QStringLiteral("%1 is not a folder in data\\temp").arg(entry));
    }
    const std::scoped_lock lock(runTempMutex());
    const auto folders = runFoldersLocked();
    if (!folders) {
        return std::unexpected(folders.error());
    }
    const QString record = folders->run->filePath(entry + kVirtualDiskRecordSuffix);
    QFile file(record);
    // Already recorded by this run (an earlier build here) is recorded.
    if (!file.open(QIODevice::NewOnly | QIODevice::WriteOnly) &&
        no_follow::entryKind(record) != no_follow::EntryKind::File) {
        return std::unexpected(QStringLiteral("Cannot record that this run uses %1").arg(entry));
    }
    return {};
}

void releaseRunVirtualDiskUse(const QString& entry) {
    const std::scoped_lock lock(runTempMutex());
    const RunTempState& state = runTempState();
    if (state.run && !entry.isEmpty()) {
        removeRunRecord(state.run->filePath(entry + kVirtualDiskRecordSuffix),
                        "virtual disk record");
    }
}

QStringList staleMountFolders(const QStringList& entries,
                              const QHash<QString, QString>& owner_of,
                              qint64 own_pid,
                              const std::function<bool(qint64)>& alive) {
    static const QRegularExpression kMountFolder(QStringLiteral("^m[0-9a-f]{4}$"));
    QStringList stale;
    for (const QString& entry : entries) {
        if (!kMountFolder.match(entry).hasMatch()) {
            continue;
        }
        const qint64 pid = runFolderPid(owner_of.value(entry));
        // No run records it: its run, and the record, are already gone.
        if (pid < 0 || (pid != own_pid && !(alive && alive(pid)))) {
            stale.append(entry);
        }
    }
    return stale;
}

QStringList staleSessionTempDirectories(const QStringList& entries,
                                        qint64 own_pid,
                                        const std::function<bool(qint64)>& alive) {
    QStringList stale;
    for (const QString& entry : entries) {
        const qint64 pid = runFolderPid(entry);
        if (pid < 0) {
            continue;  // not a run folder: never ours to remove
        }
        if (pid != own_pid && !(alive && alive(pid))) {
            stale.append(entry);
        }
    }
    return stale;
}

bool entryOfGoneRun(const QString& entry,
                    const QHash<QString, QStringList>& recorded_by,
                    qint64 own_pid,
                    const std::function<bool(qint64)>& alive) {
    const auto gone = [own_pid, &alive](qint64 pid) {
        return pid < 0 || (pid != own_pid && !(alive && alive(pid)));
    };
    // A file in a run's own folder is that run's, whatever the records say: a live run's converter
    // attaches its disk itself, so there is a moment when the disk is there and no record yet.
    if (const qint64 pid = runFolderPid(entry); pid >= 0) {
        return gone(pid);
    }
    // Elsewhere in data\temp: stale only when every run that records it is gone. No run records it:
    // its run, and the record, are already gone.
    const QStringList runs = recorded_by.value(entry);
    return std::ranges::all_of(runs,
                               [&gone](const QString& run) { return gone(runFolderPid(run)); });
}

namespace {
bool processIsRunning(qint64 pid) {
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

/// The folders directly in @p root (data\temp), links included.
QStringList entriesOf(const no_follow::HeldDirectory& root) {
    // Junctions list as folders here; removeTree removes a junction itself, never its target.
    return QDir(root.path())
        .entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
}

/// Under runTempMutex(), with data\temp (@p root) held: detachStaleRunVirtualDisks.
int detachStaleVirtualDisksLocked(const no_follow::HeldDirectory& root,
                                  const QStringList& entries,
                                  const run_virtual_disks::Sweep& windows) {
    QHash<QString, QStringList> recorded_by;
    for (const QString& entry : entries) {
        if (runFolderPid(entry) < 0) {
            continue;
        }
        const QStringList records = QDir(root.filePath(entry))
                                        .entryList({QStringLiteral("*") + kVirtualDiskRecordSuffix},
                                                   QDir::Files | QDir::Hidden | QDir::System);
        for (const QString& record : records) {
            const QString disk_entry = record.chopped(kVirtualDiskRecordSuffix.size());
            auto runs = recorded_by.find(disk_entry);
            if (runs == recorded_by.end()) {
                runs = recorded_by.insert(disk_entry, {});
            }
            runs->append(entry);
        }
    }
    run_virtual_disks::Sweep sweep = windows;
    sweep.gone = [&recorded_by](const QString& entry) {
        return entryOfGoneRun(
            entry, recorded_by, QCoreApplication::applicationPid(), processIsRunning);
    };
    return static_cast<int>(run_virtual_disks::detachStaleDisks(root, sweep).size());
}
}  // namespace

int detachStaleRunVirtualDisks() {
    if (!ElevationManager::isElevated()) {
        return 0;  // only an administrator can detach a disk; an elevated start does it
    }
    return detachStaleRunVirtualDisks(run_virtual_disks::Sweep{});
}

int detachStaleRunVirtualDisks(const run_virtual_disks::Sweep& windows) {
    const std::scoped_lock lock(runTempMutex());
    const auto held = holdTempRootLocked();
    if (!held) {
        sak::logWarning("Could not open the temporary folder to look for virtual disks: {}",
                        held.error().toStdString());
        return 0;
    }
    const no_follow::HeldDirectory& root = **held;
    return detachStaleVirtualDisksLocked(root, entriesOf(root), windows);
}

int removeStaleSessionTempDirectories() {
    const std::scoped_lock lock(runTempMutex());
    const auto held = holdTempRootLocked();
    if (!held) {
        sak::logWarning("Could not open the temporary folder to tidy it: {}",
                        held.error().toStdString());
        return 0;
    }
    const no_follow::HeldDirectory& root = **held;
    const QStringList entries = entriesOf(root);
    // Virtual disks first: a disk a gone run left attached holds its file, so nothing below it
    // could be removed, and the records that say whose it was are in the run folders.
    if (ElevationManager::isElevated()) {
        (void)detachStaleVirtualDisksLocked(root, entries, run_virtual_disks::Sweep{});
    }
    int removed = 0;
    // Mount folders first, while the run folders that record them are still there.
    QHash<QString, QString> owner_of;
    for (const QString& entry : entries) {
        if (runFolderPid(entry) < 0) {
            continue;
        }
        const QStringList records = QDir(root.filePath(entry))
                                        .entryList({QStringLiteral("m*") + kMountRecordSuffix},
                                                   QDir::Files | QDir::Hidden | QDir::System);
        for (const QString& record : records) {
            owner_of.insert(record.chopped(kMountRecordSuffix.size()), entry);
        }
    }
    for (const QString& entry : staleMountFolders(
             entries, owner_of, QCoreApplication::applicationPid(), processIsRunning)) {
        if (auto outcome = no_follow::removeTree(root.filePath(entry)); outcome) {
            ++removed;
        } else {
            sak::logInfo("Left an old mount folder: {}", outcome.error().toStdString());
        }
    }
    for (const QString& entry : staleSessionTempDirectories(
             entries, QCoreApplication::applicationPid(), processIsRunning)) {
        if (auto outcome = no_follow::removeTree(root.filePath(entry)); outcome) {
            ++removed;
        } else {
            // An unelevated run cannot remove an elevated run's folder; the next elevated run can.
            sak::logInfo("Left an old temporary folder: {}", outcome.error().toStdString());
        }
    }
    return removed;
}

bool ensureDirectory(const QString& path) {
    return QDir().mkpath(path);
}

namespace {

// The separator comparablePath() puts between components. Spelled as its code so no backslash
// character literal sits in the source: lizard's tokenizer loses its place on one.
constexpr char16_t kNativeSeparator = 0x5C;

/// @p full relative to @p root, or empty when it is not strictly inside it.
QString insideOf(const QString& root, const QString& full) {
    if (root.isEmpty() || full.size() <= root.size() + 1 ||
        !full.startsWith(root, Qt::CaseInsensitive) ||
        full.at(root.size()) != QChar(kNativeSeparator)) {
        return {};
    }
    return full.mid(root.size() + 1);
}

std::expected<no_follow::HeldDirectory, QString> holdOutsideDataRoot(const QString& full,
                                                                     bool create) {
    if (!create || QFileInfo::exists(full)) {
        return no_follow::HeldDirectory::open(full);
    }
    // Create from the nearest folder that exists, holding each one before making the next. A
    // drive root has no parent: a missing one (a stick that was pulled) ends the climb.
    const QFileInfo info(full);
    const QString parent_path = no_follow::comparablePath(info.absolutePath());
    if (info.fileName().isEmpty() || parent_path.isEmpty() ||
        no_follow::samePath(parent_path, full)) {
        return std::unexpected(QStringLiteral("The folder %1 does not exist").arg(full));
    }
    auto parent = holdOutsideDataRoot(parent_path, create);
    if (!parent) {
        return parent;
    }
    return parent->child(info.fileName(), true);
}

}  // namespace

std::expected<no_follow::HeldDirectory, QString> holdFolder(const QString& path, bool create) {
    const QString full = no_follow::comparablePath(path);
    if (full.isEmpty()) {
        return std::unexpected(QStringLiteral("Not a usable folder: %1").arg(path));
    }
    const QString relative = insideOf(no_follow::comparablePath(dataRoot()), full);
    if (relative.isEmpty()) {
        return holdOutsideDataRoot(full, create);
    }
    const QString first = relative.section(QChar(kNativeSeparator), 0, 0);
    const QString rest = relative.section(QChar(kNativeSeparator), 1);
    auto held = openDataSubdirectory(first);
    if (!held || rest.isEmpty()) {
        return held;
    }
    return held->descend(rest, create);
}

std::expected<no_follow::StagedFile, QString> stageFile(const QString& path) {
    const QFileInfo info(path);
    if (info.fileName().isEmpty()) {
        return std::unexpected(QStringLiteral("Not a file name: %1").arg(path));
    }
    const auto folder = holdFolder(info.absolutePath(), false);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return no_follow::StagedFile::create(*folder, info.fileName());
}

std::expected<void, QString> saveFile(const QString& path,
                                      const QByteArray& bytes,
                                      no_follow::Publish mode) {
    auto staged = stageFile(path);
    if (!staged) {
        return std::unexpected(staged.error());
    }
    if (!sak::writeFully(staged->device(), bytes)) {
        return std::unexpected(
            QStringLiteral("Could not write %1: %2")
                .arg(QDir::toNativeSeparators(path), staged->device().errorString()));
    }
    return staged->publish(mode);
}

}  // namespace sak::app_paths
