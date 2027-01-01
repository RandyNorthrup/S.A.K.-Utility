// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_store_file_loader.h"

#include "sak/app_paths.h"
#include "sak/io_write_utils.h"
#include "sak/no_follow_fs.h"
#include "sak/windows_path_policy.h"
#include "sak/windows_reserved_names.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

#include <windows.h>

namespace sak::ai::detail {

namespace {

using ScopedHandle = sak::no_follow::UniqueHandle;

// The directories and files a load opens share delete: it never holds off a rename or removal of
// what it reads. The writers, and a child store's root while it is loaded, are held through
// sak::no_follow::HeldDirectory instead, which does not share delete.
constexpr DWORD kLoadShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

void appendError(QStringList* errors, const QString& message) {
    if (errors != nullptr) {
        errors->append(message);
    }
}

void setError(QString* error_message, const QString& message) {
    if (error_message != nullptr) {
        *error_message = message;
    }
}

QString lowerStoreName(const StoreFileLoadPolicy& policy) {
    return policy.store_name.toLower();
}

QString extensionPattern(const StoreFileLoadPolicy& policy) {
    return QStringLiteral("*") + policy.file_extension;
}

bool validPolicy(const StoreFileLoadPolicy& policy, QStringList* errors) {
    constexpr qint64 kMaxReadFileBytes = static_cast<qint64>(std::numeric_limits<DWORD>::max()) - 1;
    if (!policy.store_name.isEmpty() && policy.file_extension.startsWith(QLatin1Char('.')) &&
        !policy.file_type_name.isEmpty() && policy.max_file_bytes > 0 &&
        policy.max_file_bytes <= kMaxReadFileBytes && policy.max_files > 0) {
        return true;
    }
    appendError(errors, QStringLiteral("Invalid AI store file-load policy"));
    return false;
}

class ScopedFindHandle {
public:
    explicit ScopedFindHandle(HANDLE handle) : m_handle(handle) {}
    ~ScopedFindHandle() {
        if (m_handle != INVALID_HANDLE_VALUE) {
            FindClose(m_handle);
        }
    }
    ScopedFindHandle(const ScopedFindHandle&) = delete;
    ScopedFindHandle& operator=(const ScopedFindHandle&) = delete;

private:
    HANDLE m_handle;
};

/// A native path in the form this loader reports and compares: '/' separated and cleaned.
QString displayPath(const QString& native_path) {
    return QDir::cleanPath(QDir::fromNativeSeparators(native_path));
}

/// What @p handle really names (no_follow::finalPathOfHandle), '/' separated; empty when Windows
/// cannot say.
QString normalizedFinalPath(HANDLE handle) {
    return displayPath(sak::no_follow::finalPathOfHandle(handle));
}

bool sameObject(HANDLE left, HANDLE right) {
    BY_HANDLE_FILE_INFORMATION left_info{};
    BY_HANDLE_FILE_INFORMATION right_info{};
    if (GetFileInformationByHandle(left, &left_info) == 0 ||
        GetFileInformationByHandle(right, &right_info) == 0) {
        return false;
    }
    return left_info.dwVolumeSerialNumber == right_info.dwVolumeSerialNumber &&
           left_info.nFileIndexHigh == right_info.nFileIndexHigh &&
           left_info.nFileIndexLow == right_info.nFileIndexLow;
}

/// True when @p handle is a link (a junction or symbolic link) or cannot be read: refuse it.
/// no_follow's rule, so a FAT32 or exFAT volume (which answers no reparse tag at all) loads, and
/// a reparse point that redirects nothing (a OneDrive placeholder, a compressed file) is an
/// ordinary entry, as it is to every other no-follow write; the parent-identity checks below
/// still refuse any open that landed elsewhere.
bool handleIsLink(HANDLE handle) {
    const auto kind = sak::no_follow::entryKindOfHandle(handle);
    return !kind || *kind == sak::no_follow::EntryKind::Link;
}

QString win32Error(const QString& action, const QString& path, DWORD error) {
    return QStringLiteral("%1: %2 (Win32 error %3)").arg(action, path).arg(error);
}

bool loadResourceFile(const QString& path,
                      const StoreFileLoadPolicy& policy,
                      const StoreFileConsumer& consume,
                      QStringList* errors) {
    QFile file(path);
    // Binary, like the native-path read: the completeness check below compares the bytes read
    // with QFile::size(), and text mode drops every CR, so a resource embedded from a CRLF
    // checkout (Git for Windows' default, and how CI builds) always read as "incomplete". The
    // consumers normalize line endings themselves (Skill::fromMarkdown; JSON ignores CR).
    if (!file.open(QIODevice::ReadOnly)) {
        appendError(errors, QStringLiteral("%1: %2").arg(path, file.errorString()));
        return false;
    }
    const qint64 size = file.size();
    if (size < 0 || size > policy.max_file_bytes) {
        appendError(errors,
                    QStringLiteral("%1 file too large or unreadable (%2 bytes, max %3): %4")
                        .arg(policy.store_name)
                        .arg(size)
                        .arg(policy.max_file_bytes)
                        .arg(path));
        return false;
    }
    const QByteArray bytes = file.read(policy.max_file_bytes + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() != size) {
        appendError(errors,
                    QStringLiteral("Resource %1 read was incomplete: %2")
                        .arg(lowerStoreName(policy), path));
        return false;
    }
    return consume(path, bytes);
}

bool loadResourceDirectory(const QString& directory,
                           const StoreFileLoadPolicy& policy,
                           const StoreFileConsumer& consume,
                           QStringList* errors) {
    const QDir resource_directory(directory);
    if (!resource_directory.exists()) {
        appendError(errors,
                    QStringLiteral("%1 resource directory not found: %2")
                        .arg(policy.store_name, directory));
        return false;
    }
    const QStringList files =
        resource_directory.entryList({extensionPattern(policy)}, QDir::Files, QDir::Name);
    if (files.size() > policy.max_files) {
        appendError(errors,
                    QStringLiteral("%1 resource directory exceeds %2 files: %3")
                        .arg(policy.store_name)
                        .arg(policy.max_files)
                        .arg(directory));
        return false;
    }
    bool ok = true;
    for (const QString& file_name : files) {
        if (!loadResourceFile(resource_directory.filePath(file_name), policy, consume, errors)) {
            ok = false;
        }
    }
    return ok;
}

struct NativeStoreFiles {
    QStringList names;
    bool capped{false};
};

bool collectStoreFileName(const WIN32_FIND_DATAW& data,
                          const StoreFileLoadPolicy& policy,
                          NativeStoreFiles* result) {
    const QString name = QString::fromWCharArray(data.cFileName);
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
        !name.endsWith(policy.file_extension, Qt::CaseInsensitive)) {
        return true;
    }
    if (result->names.size() >= policy.max_files) {
        result->capped = true;
        return false;
    }
    result->names.append(name);
    return true;
}

std::optional<NativeStoreFiles> enumerateNativeStoreFiles(HANDLE directory_handle,
                                                          const StoreFileLoadPolicy& policy,
                                                          QStringList* errors) {
    const QString directory_path = normalizedFinalPath(directory_handle);
    if (directory_path.isEmpty()) {
        appendError(
            errors,
            QStringLiteral("Cannot resolve opened %1 directory").arg(lowerStoreName(policy)));
        return std::nullopt;
    }
    const QString pattern =
        QDir::toNativeSeparators(QDir(directory_path).filePath(extensionPattern(policy)));
    WIN32_FIND_DATAW data{};
    auto* const raw_find = FindFirstFileExW(reinterpret_cast<LPCWSTR>(pattern.utf16()),
                                            FindExInfoBasic,
                                            &data,
                                            FindExSearchNameMatch,
                                            nullptr,
                                            FIND_FIRST_EX_LARGE_FETCH);
    if (raw_find == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) {
            return NativeStoreFiles{};
        }
        appendError(
            errors,
            win32Error(QStringLiteral("Cannot enumerate %1 directory").arg(lowerStoreName(policy)),
                       directory_path,
                       error));
        return std::nullopt;
    }
    const ScopedFindHandle find_handle(raw_find);
    NativeStoreFiles result;
    while (true) {
        if (!collectStoreFileName(data, policy, &result)) {
            break;
        }
        if (FindNextFileW(raw_find, &data) == 0) {
            const DWORD error = GetLastError();
            if (error != ERROR_NO_MORE_FILES) {
                appendError(errors,
                            win32Error(QStringLiteral("%1 directory enumeration failed")
                                           .arg(policy.store_name),
                                       directory_path,
                                       error));
                return std::nullopt;
            }
            break;
        }
    }
    std::ranges::sort(result.names, [](const QString& left, const QString& right) {
        const int folded = QString::compare(left, right, Qt::CaseInsensitive);
        return folded == 0 ? left < right : folded < 0;
    });
    return result;
}

std::optional<qint64> handleFileSize(HANDLE handle) {
    LARGE_INTEGER size{};
    if (GetFileSizeEx(handle, &size) == 0 || size.QuadPart < 0) {
        return std::nullopt;
    }
    return size.QuadPart;
}

std::optional<QByteArray> readStableStoreBytes(HANDLE file_handle,
                                               const QString& display_path,
                                               const StoreFileLoadPolicy& policy,
                                               const StoreFileLoadHooks& hooks,
                                               QStringList* errors) {
    const auto size_before = handleFileSize(file_handle);
    if (!size_before || *size_before > policy.max_file_bytes) {
        appendError(errors,
                    QStringLiteral("%1 file too large or unreadable (max %2): %3")
                        .arg(policy.store_name)
                        .arg(policy.max_file_bytes)
                        .arg(display_path));
        return std::nullopt;
    }
    if (hooks.before_file_read) {
        hooks.before_file_read(display_path);
    }
    QByteArray bytes(static_cast<qsizetype>(policy.max_file_bytes + 1), Qt::Uninitialized);
    DWORD bytes_read = 0;
    if (ReadFile(
            file_handle, bytes.data(), static_cast<DWORD>(bytes.size()), &bytes_read, nullptr) ==
        0) {
        appendError(errors,
                    win32Error(QStringLiteral("Cannot read %1 file").arg(lowerStoreName(policy)),
                               display_path,
                               GetLastError()));
        return std::nullopt;
    }
    bytes.resize(static_cast<qsizetype>(bytes_read));
    const auto size_after = handleFileSize(file_handle);
    if (!size_after || *size_after > policy.max_file_bytes) {
        appendError(errors,
                    QStringLiteral("%1 file too large or changed during read: %2")
                        .arg(policy.store_name, display_path));
        return std::nullopt;
    }
    if (*size_before != *size_after || *size_after != bytes.size()) {
        appendError(errors,
                    QStringLiteral("%1 file changed during read (%2 -> %3, read %4): %5")
                        .arg(policy.store_name)
                        .arg(*size_before)
                        .arg(*size_after)
                        .arg(bytes.size())
                        .arg(display_path));
        return std::nullopt;
    }
    return bytes;
}

bool fileParentMatchesDirectory(HANDLE file_handle, HANDLE directory_handle) {
    const QString file_path = normalizedFinalPath(file_handle);
    if (file_path.isEmpty()) {
        return false;
    }
    const QString parent_path = QDir::toNativeSeparators(QFileInfo(file_path).absolutePath());
    const ScopedHandle parent(CreateFileW(reinterpret_cast<LPCWSTR>(parent_path.utf16()),
                                          FILE_READ_ATTRIBUTES,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr,
                                          OPEN_EXISTING,
                                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                          nullptr));
    return parent.valid() && !handleIsLink(parent.get()) &&
           sameObject(parent.get(), directory_handle);
}

struct StoreLoadContext {
    const StoreFileLoadPolicy& policy;
    const StoreFileLoadHooks& hooks;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const StoreFileConsumer& consume;
    QStringList* errors{};
};

bool loadNativeFile(HANDLE directory_handle,
                    const QString& display_directory,
                    const QString& file_name,
                    const StoreLoadContext& context) {
    const QString opened_directory = normalizedFinalPath(directory_handle);
    if (opened_directory.isEmpty()) {
        appendError(context.errors,
                    QStringLiteral("Cannot resolve opened %1 directory")
                        .arg(lowerStoreName(context.policy)));
        return false;
    }
    const QString opened_path =
        QDir::toNativeSeparators(QDir(opened_directory).filePath(file_name));
    const QString display_path = QDir(display_directory).filePath(file_name);
    if (context.hooks.before_file_open) {
        context.hooks.before_file_open(display_path);
    }
    const ScopedHandle file(CreateFileW(reinterpret_cast<LPCWSTR>(opened_path.utf16()),
                                        GENERIC_READ | FILE_READ_ATTRIBUTES,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr,
                                        OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT |
                                            FILE_FLAG_SEQUENTIAL_SCAN,
                                        nullptr));
    if (!file.valid()) {
        appendError(
            context.errors,
            win32Error(QStringLiteral("Cannot open %1 file").arg(lowerStoreName(context.policy)),
                       display_path,
                       GetLastError()));
        return false;
    }
    if (handleIsLink(file.get()) || !fileParentMatchesDirectory(file.get(), directory_handle)) {
        appendError(context.errors,
                    QStringLiteral("Refusing redirected %1 file outside opened directory: %2")
                        .arg(lowerStoreName(context.policy), display_path));
        return false;
    }
    const auto bytes = readStableStoreBytes(
        file.get(), display_path, context.policy, context.hooks, context.errors);
    return bytes && context.consume(display_path, *bytes);
}

bool loadNativeDirectory(const QString& directory,
                         const StoreFileLoadPolicy& policy,
                         const StoreFileLoadHooks& hooks,
                         const StoreFileConsumer& consume,
                         QStringList* errors) {
    if (!QDir::isAbsolutePath(directory)) {
        appendError(errors,
                    QStringLiteral("%1 directory must be an absolute local path: %2")
                        .arg(policy.store_name, directory));
        return false;
    }
    const QString native_directory = QDir::toNativeSeparators(QDir::cleanPath(directory));
    const ScopedHandle directory_handle(
        CreateFileW(reinterpret_cast<LPCWSTR>(native_directory.utf16()),
                    FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                    nullptr));
    if (!directory_handle.valid()) {
        appendError(
            errors,
            win32Error(QStringLiteral("Cannot open %1 directory").arg(lowerStoreName(policy)),
                       directory,
                       GetLastError()));
        return false;
    }
    if (handleIsLink(directory_handle.get())) {
        appendError(errors,
                    QStringLiteral("Refusing %1 directory reparse point: %2")
                        .arg(lowerStoreName(policy), directory));
        return false;
    }
    const auto enumeration = enumerateNativeStoreFiles(directory_handle.get(), policy, errors);
    if (!enumeration) {
        return false;
    }
    if (enumeration->capped) {
        appendError(errors,
                    QStringLiteral("%1 directory has more than %2 %3 files: %4")
                        .arg(policy.store_name)
                        .arg(policy.max_files)
                        .arg(policy.file_type_name)
                        .arg(directory));
        return false;
    }
    bool ok = true;
    const StoreLoadContext context{
        .policy = policy,
        .hooks = hooks,
        .consume = consume,
        .errors = errors,
    };
    for (const QString& file_name : enumeration->names) {
        if (!loadNativeFile(directory_handle.get(), directory, file_name, context)) {
            ok = false;
        }
    }
    return ok;
}

bool validChildPolicy(const StoreChildFileLoadPolicy& policy, QStringList* errors) {
    constexpr qint64 kMaxReadFileBytes = static_cast<qint64>(std::numeric_limits<DWORD>::max()) - 1;
    const QString file_leaf = QFileInfo(policy.file_name).fileName();
    if (!policy.store_name.isEmpty() && !policy.child_type_name.isEmpty() &&
        !policy.file_name.isEmpty() && file_leaf == policy.file_name && policy.max_file_bytes > 0 &&
        policy.max_file_bytes <= kMaxReadFileBytes && policy.max_child_directories > 0 &&
        (policy.max_enumerated_child_directories == 0 ||
         policy.max_enumerated_child_directories >= policy.max_child_directories)) {
        return true;
    }
    appendError(errors, QStringLiteral("Invalid AI child-store file-load policy"));
    return false;
}

bool validDirectChildName(const QString& name) {
    return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..") &&
           QFileInfo(name).fileName() == name && !name.contains(QLatin1Char('/')) &&
           !name.contains(QLatin1Char('\\'));
}

/// The child-store root, held by the rule its writes use (app_paths::holdFolder: in the data
/// folder the program's own folder is the anchor and "data" and below are checked; elsewhere
/// HeldDirectory::open refuses a link anywhere on the way), so a store reached through a junction
/// above the program's folder lists what it writes. Held without FILE_SHARE_DELETE for the load.
std::optional<sak::no_follow::HeldDirectory> openPinnedRootDirectory(const QString& directory,
                                                                     const QString& store_name,
                                                                     QStringList* errors) {
    if (!QDir::isAbsolutePath(directory)) {
        appendError(errors,
                    QStringLiteral("%1 root must be an absolute local path: %2")
                        .arg(store_name, directory));
        return std::nullopt;
    }
    auto held = sak::app_paths::holdFolder(directory, false);
    if (!held) {
        appendError(errors,
                    QStringLiteral("Refusing redirected %1 root: %2 (%3)")
                        .arg(store_name, directory, held.error()));
        return std::nullopt;
    }
    return std::move(*held);
}

struct OpenedChildDirectory {
    StoreChildFileLoadResult result{StoreChildFileLoadResult::Refused};
    std::optional<ScopedHandle> handle;
    QString path;
};

struct ChildDirectoryOpenRequest {
    HANDLE parent_handle;
    QString child_name;
    QString store_name;
    const StoreFileLoadHooks& hooks;
    QStringList* errors{};
};

OpenedChildDirectory childDirectoryOpenFailure(const ChildDirectoryOpenRequest& request,
                                               const QString& path,
                                               DWORD error) {
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        return {.result = StoreChildFileLoadResult::Missing, .handle = std::nullopt, .path = path};
    }
    appendError(request.errors,
                win32Error(QStringLiteral("Cannot open %1 child directory").arg(request.store_name),
                           path,
                           error));
    return {};
}

OpenedChildDirectory openPinnedChildDirectory(const ChildDirectoryOpenRequest& request) {
    if (!validDirectChildName(request.child_name)) {
        appendError(request.errors,
                    QStringLiteral("Invalid %1 child directory name: %2")
                        .arg(request.store_name, request.child_name));
        return {};
    }
    const QString parent_path = normalizedFinalPath(request.parent_handle);
    if (parent_path.isEmpty()) {
        appendError(
            request.errors,
            QStringLiteral("Cannot resolve opened %1 parent directory").arg(request.store_name));
        return {};
    }
    const QString path = QDir::cleanPath(QDir(parent_path).filePath(request.child_name));
    if (request.hooks.before_child_open) {
        request.hooks.before_child_open(path);
    }
    ScopedHandle child(
        CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()),
                    FILE_LIST_DIRECTORY | FILE_TRAVERSE | FILE_READ_ATTRIBUTES,
                    kLoadShare,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                    nullptr));
    if (!child.valid()) {
        return childDirectoryOpenFailure(request, path, GetLastError());
    }
    if (handleIsLink(child.get()) ||
        !fileParentMatchesDirectory(child.get(), request.parent_handle)) {
        appendError(request.errors,
                    QStringLiteral("Refusing redirected %1 child directory: %2")
                        .arg(request.store_name, path));
        return {};
    }
    const QString opened_path = normalizedFinalPath(child.get());
    if (opened_path.isEmpty()) {
        appendError(request.errors,
                    QStringLiteral("Cannot resolve opened %1 child directory: %2")
                        .arg(request.store_name, path));
        return {};
    }
    return {
        .result = StoreChildFileLoadResult::Loaded,
        .handle = std::move(child),
        .path = opened_path,
    };
}

struct NativeChildDirectories {
    QStringList names;
    QVector<quint64> last_write_times;  // Parallel to names: each child's ftLastWriteTime.
    bool capped{false};
};

int childEnumerationLimit(const StoreChildFileLoadPolicy& policy) {
    return policy.max_enumerated_child_directories > 0 ? policy.max_enumerated_child_directories
                                                       : policy.max_child_directories;
}

/// Keep only the @p keep most recently written children, newest first. A no-op when there
/// are no more than that.
void keepMostRecentlyWritten(NativeChildDirectories* children, int keep) {
    if (children->names.size() <= keep) {
        return;
    }
    QVector<qsizetype> order(children->names.size());
    for (qsizetype index = 0; index < order.size(); ++index) {
        order[index] = index;
    }
    std::ranges::stable_sort(order, [children](qsizetype lhs, qsizetype rhs) {
        return children->last_write_times.at(lhs) > children->last_write_times.at(rhs);
    });
    QStringList kept;
    QVector<quint64> kept_times;
    for (qsizetype index = 0; index < keep; ++index) {
        kept.append(children->names.at(order.at(index)));
        kept_times.append(children->last_write_times.at(order.at(index)));
    }
    children->names = std::move(kept);
    children->last_write_times = std::move(kept_times);
}

bool collectChildDirectoryName(const WIN32_FIND_DATAW& data,
                               const StoreChildFileLoadPolicy& policy,
                               NativeChildDirectories* result) {
    const QString name = QString::fromWCharArray(data.cFileName);
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || name == QLatin1String(".") ||
        name == QLatin1String("..")) {
        return true;
    }
    if (result->names.size() >= childEnumerationLimit(policy)) {
        result->capped = true;
        return false;
    }
    result->names.append(name);
    ULARGE_INTEGER last_write{};
    last_write.LowPart = data.ftLastWriteTime.dwLowDateTime;
    last_write.HighPart = data.ftLastWriteTime.dwHighDateTime;
    result->last_write_times.append(last_write.QuadPart);
    return true;
}

struct ChildEnumerationContext {
    QString root_path;
    const StoreChildFileLoadPolicy& policy;
    QStringList* errors{};
};

bool childEnumerationAdvanced(HANDLE find_handle,
                              WIN32_FIND_DATAW* data,
                              const ChildEnumerationContext& context,
                              bool* finished) {
    if (FindNextFileW(find_handle, data) != 0) {
        return true;
    }
    const DWORD error = GetLastError();
    *finished = error == ERROR_NO_MORE_FILES;
    if (*finished) {
        return true;
    }
    appendError(
        context.errors,
        win32Error(QStringLiteral("%1 root enumeration failed").arg(context.policy.store_name),
                   context.root_path,
                   error));
    return false;
}

std::optional<NativeChildDirectories> enumerateNativeChildDirectories(
    HANDLE root_handle, const StoreChildFileLoadPolicy& policy, QStringList* errors) {
    const QString root_path = normalizedFinalPath(root_handle);
    if (root_path.isEmpty()) {
        appendError(errors, QStringLiteral("Cannot resolve opened %1 root").arg(policy.store_name));
        return std::nullopt;
    }
    const QString pattern = QDir::toNativeSeparators(QDir(root_path).filePath(QStringLiteral("*")));
    WIN32_FIND_DATAW data{};
    auto* const raw_find = FindFirstFileExW(reinterpret_cast<LPCWSTR>(pattern.utf16()),
                                            FindExInfoBasic,
                                            &data,
                                            FindExSearchNameMatch,
                                            nullptr,
                                            FIND_FIRST_EX_LARGE_FETCH);
    if (raw_find == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND) {
            return NativeChildDirectories{};
        }
        appendError(errors,
                    win32Error(QStringLiteral("Cannot enumerate %1 root").arg(policy.store_name),
                               root_path,
                               error));
        return std::nullopt;
    }
    const ScopedFindHandle find_handle(raw_find);
    NativeChildDirectories result;
    bool finished = false;
    const ChildEnumerationContext context{
        .root_path = root_path,
        .policy = policy,
        .errors = errors,
    };
    while (!finished) {
        if (!collectChildDirectoryName(data, policy, &result)) {
            break;
        }
        if (!childEnumerationAdvanced(raw_find, &data, context, &finished)) {
            return std::nullopt;
        }
    }
    return result;
}

StoreFileLoadPolicy childFileReadPolicy(const StoreChildFileLoadPolicy& policy) {
    StoreFileLoadPolicy read_policy;
    read_policy.store_name = policy.store_name;
    read_policy.file_extension = QStringLiteral(".json");
    read_policy.file_type_name = policy.file_name;
    read_policy.max_file_bytes = policy.max_file_bytes;
    read_policy.max_files = 1;
    return read_policy;
}

struct PinnedChildFileRequest {
    HANDLE child_handle;
    QString display_child_path;
    QString child_name;
    const StoreChildFileLoadOptions& options;
    QStringList* errors{};
};

StoreChildFileLoadResult loadPinnedChildFile(const PinnedChildFileRequest& request) {
    const auto& policy = request.options.policy;
    const QString opened_child = normalizedFinalPath(request.child_handle);
    const QString opened_file =
        QDir::toNativeSeparators(QDir(opened_child).filePath(policy.file_name));
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(opened_file.utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return StoreChildFileLoadResult::Missing;
        }
        appendError(request.errors,
                    win32Error(QStringLiteral("Cannot inspect %1 file").arg(policy.store_name),
                               opened_file,
                               error));
        return StoreChildFileLoadResult::Refused;
    }
    const StoreFileLoadPolicy read_policy = childFileReadPolicy(policy);
    const StoreFileConsumer wrapped_consumer = [&](const QString&, const QByteArray& bytes) {
        return request.options.consume(request.child_name, request.display_child_path, bytes);
    };
    const StoreLoadContext context{
        .policy = read_policy,
        .hooks = request.options.hooks,
        .consume = wrapped_consumer,
        .errors = request.errors,
    };
    return loadNativeFile(
               request.child_handle, request.display_child_path, policy.file_name, context)
               ? StoreChildFileLoadResult::Loaded
               : StoreChildFileLoadResult::Refused;
}

bool validChildOptions(const StoreChildFileLoadOptions& options, QStringList* errors) {
    if (validChildPolicy(options.policy, errors) && options.consume) {
        return true;
    }
    if (!options.consume) {
        appendError(errors, QStringLiteral("AI child-store file consumer is not configured"));
    }
    return false;
}

struct OpenedChildStoreRoot {
    StoreChildFileLoadResult result{StoreChildFileLoadResult::Refused};
    std::optional<sak::no_follow::HeldDirectory> handle;
};

OpenedChildStoreRoot openChildStoreRoot(const QString& root_directory,
                                        const StoreChildFileLoadOptions& options,
                                        QStringList* errors) {
    const QString native_root = QDir::toNativeSeparators(QDir::cleanPath(root_directory));
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(native_root.utf16()));
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            return {.result = StoreChildFileLoadResult::Missing, .handle = std::nullopt};
        }
    }
    auto root = openPinnedRootDirectory(root_directory, options.policy.store_name, errors);
    if (!root) {
        return {};
    }
    return {.result = StoreChildFileLoadResult::Loaded, .handle = std::move(root)};
}

struct ChildFileLoadContext {
    HANDLE root_handle;
    QString root_directory;
    const StoreChildFileLoadOptions& options;
    QStringList* errors{};
};

StoreChildFileLoadResult loadNamedChildFile(const ChildFileLoadContext& context,
                                            const QString& child_name) {
    const auto& policy = context.options.policy;
    auto child = openPinnedChildDirectory({
        .parent_handle = context.root_handle,
        .child_name = child_name,
        .store_name = policy.store_name,
        .hooks = context.options.hooks,
        .errors = context.errors,
    });
    if (child.result != StoreChildFileLoadResult::Loaded || !child.handle) {
        return child.result;
    }
    const QString display_child =
        QDir::cleanPath(QDir(context.root_directory).filePath(child_name));
    const int prior_error_count = context.errors == nullptr ? 0 : context.errors->size();
    StoreChildFileLoadResult loaded = StoreChildFileLoadResult::Refused;
    {
        // This one file only (nothing when no lock is given): released before the next child.
        const QMutexLocker file_lock(context.options.file_lock);
        loaded = loadPinnedChildFile({
            .child_handle = child.handle->get(),
            .display_child_path = display_child,
            .child_name = child_name,
            .options = context.options,
            .errors = context.errors,
        });
    }
    if (loaded == StoreChildFileLoadResult::Refused && context.errors != nullptr &&
        context.errors->size() == prior_error_count) {
        appendError(
            context.errors,
            QStringLiteral("%1 consumer refused child: %2").arg(policy.store_name, child_name));
    }
    return loaded;
}

void appendChildDirectoryCapError(const QString& root_directory,
                                  const StoreChildFileLoadPolicy& policy,
                                  QStringList* errors) {
    appendError(errors,
                QStringLiteral("%1 root has more than %2 %3 directories: %4")
                    .arg(policy.store_name)
                    .arg(childEnumerationLimit(policy))
                    .arg(policy.child_type_name)
                    .arg(root_directory));
}

// ---------------------------------------------------------------------------------------------
// The write half: one implementation of the no-follow rule, sak::no_follow (F-L4-4).
// ---------------------------------------------------------------------------------------------

/// A name the writers may create: Win32 reads it back as the same entry. The writers name entries
/// through NT (a "\\?\" path, a rename relative to a held folder), which keeps a trailing '.' or
/// space and creates a DOS device name literally; Win32 strips the one and opens the device for
/// the other, so either would later be read as a different entry than the one written.
bool win32ReadsBackAsItself(const QString& name) {
    return !name.endsWith(QLatin1Char('.')) && !name.endsWith(QLatin1Char(' ')) &&
           !sak::isWindowsReservedName(name);
}

bool validPinRequest(const QStringList& components, int required_component_count) {
    return !components.isEmpty() && required_component_count >= 0 &&
           required_component_count <= components.size() &&
           std::ranges::none_of(components, [](const QString& component) {
               return !validDirectChildName(component) || !win32ReadsBackAsItself(component);
           });
}

/// The component @p component below @p parent, held strictly (HeldDirectory::child: not a link,
/// right under @p parent), created first when @p create is set and it is missing.
std::expected<sak::no_follow::HeldDirectory, QString> holdPinComponent(
    const sak::no_follow::HeldDirectory& parent,
    const QString& component,
    bool create,
    const StoreFileLoadHooks& hooks) {
    const QString path = displayPath(parent.filePath(component));
    if (hooks.before_child_open) {
        hooks.before_child_open(path);
    }
    auto child = parent.child(component, create);
    if (!child) {
        return std::unexpected(
            (create ? QStringLiteral("Could not hold AI store directory %1: %2")
                    : QStringLiteral("Could not hold required AI store directory %1 (it is never "
                                     "created here): %2"))
                .arg(path, child.error()));
    }
    return child;
}

/// A leaf name the pinned writers accept: a single safe child name (sak::isSafeChildName, which
/// also refuses a whitespace-laundered "." or ".." and an all-whitespace name) that Win32 reads
/// back as itself.
bool safeLeafName(const QString& filename) {
    return sak::isSafeChildName(filename) && QFileInfo(filename).fileName() == filename &&
           win32ReadsBackAsItself(filename);
}

/// Stage @p bytes as @p filename in @p directory and publish without replacing anything.
std::expected<void, QString> stageAndPublishLeaf(const sak::no_follow::HeldDirectory& directory,
                                                 const QString& filename,
                                                 const QByteArray& bytes,
                                                 const StoreFileLoadHooks& hooks) {
    const QString target_path = displayPath(directory.filePath(filename));
    auto staged = sak::no_follow::StagedFile::create(directory, filename);
    if (!staged) {
        return std::unexpected(QStringLiteral("Could not create artifact temporary file for %1: %2")
                                   .arg(target_path, staged.error()));
    }
    if (hooks.before_leaf_temp_open) {
        hooks.before_leaf_temp_open(staged->stagingPath());
    }
    if (!sak::writeFully(staged->device(), bytes)) {
        return std::unexpected(QStringLiteral("Could not write complete artifact %1: %2")
                                   .arg(target_path, staged->device().errorString()));
    }
    if (hooks.before_leaf_publish) {
        hooks.before_leaf_publish(target_path);
    }
    // NoReplace: a name taken meanwhile -- a file, a folder, a junction, a dangling link -- is
    // refused and left as it is. A failed write or publish removes the staging file by its handle
    // (StagedFile's destructor).
    if (auto published = staged->publish(sak::no_follow::Publish::NoReplace); !published) {
        return std::unexpected(QStringLiteral("Could not atomically publish artifact %1: %2")
                                   .arg(target_path, published.error()));
    }
    return {};
}

}  // namespace

bool loadStoreDirectoryFiles(const QString& directory,
                             const StoreFileLoadPolicy& policy,
                             const StoreFileLoadHooks& hooks,
                             const StoreFileConsumer& consume,
                             QStringList* errors) {
    if (!validPolicy(policy, errors) || !consume) {
        if (!consume) {
            appendError(errors, QStringLiteral("AI store file consumer is not configured"));
        }
        return false;
    }
    if (directory.startsWith(QLatin1Char(':'))) {
        return loadResourceDirectory(directory, policy, consume, errors);
    }
    return loadNativeDirectory(directory, policy, hooks, consume, errors);
}

bool loadStoreChildDirectoryFiles(const QString& root_directory,
                                  const StoreChildFileLoadOptions& options,
                                  QStringList* errors) {
    if (!validChildOptions(options, errors)) {
        return false;
    }
    auto root = openChildStoreRoot(root_directory, options, errors);
    if (root.result == StoreChildFileLoadResult::Missing) {
        return true;
    }
    if (root.result != StoreChildFileLoadResult::Loaded || !root.handle) {
        return false;
    }
    auto children = enumerateNativeChildDirectories(root.handle->handle(), options.policy, errors);
    if (!children) {
        return false;
    }
    if (children->capped) {
        appendChildDirectoryCapError(root_directory, options.policy, errors);
        return false;
    }
    keepMostRecentlyWritten(&*children, options.policy.max_child_directories);
    QStringList names = children->names;
    std::ranges::sort(names);
    const ChildFileLoadContext context{
        .root_handle = root.handle->handle(),
        .root_directory = root_directory,
        .options = options,
        .errors = errors,
    };
    for (const QString& child_name : names) {
        const StoreChildFileLoadResult loaded = loadNamedChildFile(context, child_name);
        if (loaded == StoreChildFileLoadResult::Missing) {
            continue;
        }
        if (loaded != StoreChildFileLoadResult::Loaded) {
            return false;
        }
    }
    return true;
}

StoreChildFileLoadResult loadStoreChildDirectoryFile(const QString& root_directory,
                                                     const QString& child_name,
                                                     const StoreChildFileLoadOptions& options,
                                                     QStringList* errors) {
    if (!validChildOptions(options, errors)) {
        return StoreChildFileLoadResult::Refused;
    }
    if (!validDirectChildName(child_name)) {
        appendError(errors,
                    QStringLiteral("Invalid %1 child directory name: %2")
                        .arg(options.policy.store_name, child_name));
        return StoreChildFileLoadResult::Refused;
    }
    auto root = openChildStoreRoot(root_directory, options, errors);
    if (root.result != StoreChildFileLoadResult::Loaded || !root.handle) {
        return root.result;
    }
    const ChildFileLoadContext context{
        .root_handle = root.handle->handle(),
        .root_directory = root_directory,
        .options = options,
        .errors = errors,
    };
    return loadNamedChildFile(context, child_name);
}

StoreDirectoryPin::StoreDirectoryPin(std::shared_ptr<const sak::no_follow::HeldDirectory> directory)
    : m_path(displayPath(directory->path())), m_directory(std::move(directory)) {}

StoreDirectoryPin pinOrCreateStoreDirectory(const QString& root_directory,
                                            const QStringList& components,
                                            int required_component_count,
                                            const StoreFileLoadHooks& hooks,
                                            QString* error_message) {
    if (!validPinRequest(components, required_component_count)) {
        setError(error_message, QStringLiteral("Invalid pinned store directory component list"));
        return {};
    }
    // The root is the session root under the data folder: held the way every other AI store write
    // holds it (app_paths::holdFolder: "data" and everything below it checked, the program's own
    // folder the anchor). The root itself is not created from here when it is missing; holdFolder
    // does make "data" and the folder directly under it (openDataSubdirectory), as it does for
    // every caller.
    auto held = sak::app_paths::holdFolder(root_directory, false);
    if (!held) {
        setError(error_message,
                 QStringLiteral("Could not hold AI store root %1: %2")
                     .arg(root_directory, held.error()));
        return {};
    }
    for (qsizetype index = 0; index < components.size(); ++index) {
        const bool create = index >= required_component_count;
        auto child = holdPinComponent(*held, components.at(index), create, hooks);
        if (!child) {
            setError(error_message, child.error());
            return {};
        }
        held = std::move(child);
    }
    setError(error_message, {});
    return StoreDirectoryPin(
        std::make_shared<const sak::no_follow::HeldDirectory>(std::move(*held)));
}

QString writePinnedStoreFile(const StoreDirectoryPin& directory,
                             const QString& filename,
                             const QByteArray& bytes,
                             const StoreFileLoadHooks& hooks,
                             QString* error_message) {
    if (!directory.valid()) {
        setError(error_message, QStringLiteral("Artifact write directory pin is unavailable"));
        return {};
    }
    if (!safeLeafName(filename)) {
        setError(error_message,
                 QStringLiteral("Artifact write filename is unsafe: %1").arg(filename));
        return {};
    }
    if (auto written = stageAndPublishLeaf(*directory.m_directory, filename, bytes, hooks);
        !written) {
        setError(error_message, written.error());
        return {};
    }
    setError(error_message, {});
    return displayPath(directory.m_directory->filePath(filename));
}

QString copyPinnedStoreFile(const StoreDirectoryPin& directory,
                            const QString& filename,
                            const QString& source_path,
                            QString* error_message) {
    if (!directory.valid()) {
        setError(error_message, QStringLiteral("Artifact copy directory pin is unavailable"));
        return {};
    }
    if (!safeLeafName(filename)) {
        setError(error_message,
                 QStringLiteral("Artifact copy filename is unsafe: %1").arg(filename));
        return {};
    }
    // copyFileInto reads through a link at the source (CopyFileExW); this copy does not: the
    // source must be an ordinary file by its own name, or nothing is read.
    const auto source_kind = sak::no_follow::entryKind(source_path);
    if (source_kind != sak::no_follow::EntryKind::File) {
        setError(error_message,
                 QStringLiteral("Refusing artifact source that is not an ordinary file: %1")
                     .arg(source_path));
        return {};
    }
    QString target_path = displayPath(directory.m_directory->filePath(filename));
    if (auto copied = sak::no_follow::copyFileInto(
            source_path, *directory.m_directory, filename, sak::no_follow::Publish::NoReplace);
        !copied) {
        setError(error_message,
                 QStringLiteral("Could not copy artifact %1: %2").arg(target_path, copied.error()));
        return {};
    }
    setError(error_message, {});
    return target_path;
}

}  // namespace sak::ai::detail
