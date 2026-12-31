// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file run_virtual_disks.cpp
/// @brief Detaches a virtual disk an S.A.K. run that is gone left attached below data\temp.

#include "sak/run_virtual_disks.h"

#include "sak/logger.h"

#include <QDir>

#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <optional>
#include <utility>
#include <vector>

#include <windows.h>

#include <initguid.h>  // defines (selectany) VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT used below
#include <virtdisk.h>

#pragma comment(lib, "virtdisk.lib")

namespace sak::run_virtual_disks {

namespace {

constexpr QChar kSeparator = QLatin1Char('\\');
/// A disk attached between two calls asks for a bigger list again; give up after a few.
constexpr int kListAttempts = 4;
/// Spare wide characters after what Windows asked for, so the list always ends in NULs.
constexpr std::size_t kSpareChars = 2;
/// The service name of Windows' virtual disk driver (vhdmp.sys), which starts on demand.
constexpr const wchar_t* kVirtualDiskDriver = L"vhdmp";

/// Detach the one disk whose file is at @p relative below @p temp_root, when the rules allow it;
/// the error says why it was left.
std::expected<void, QString> detachOne(const no_follow::HeldDirectory& temp_root,
                                       const QString& relative,
                                       const Sweep& sweep) {
    if (!sweep.gone || !sweep.gone(relative.section(kSeparator, 0, 0))) {
        return std::unexpected(QStringLiteral("a running S.A.K. is using it"));
    }
    // Every folder from data\temp down to the file is opened strictly and held while the disk is
    // detached, so nothing on the way can be a link or be swapped for one meanwhile.
    const qsizetype last = relative.lastIndexOf(kSeparator);
    std::optional<no_follow::HeldDirectory> folder;
    if (last > 0) {
        auto held = temp_root.descend(relative.left(last), false);
        if (!held) {
            return std::unexpected(held.error());
        }
        folder = std::move(*held);
    }
    const no_follow::HeldDirectory* parent = folder ? &*folder : &temp_root;
    const QString file = parent->filePath(relative.mid(last + 1));
    if (no_follow::entryKind(file) != no_follow::EntryKind::File) {
        return std::unexpected(QStringLiteral("it is not an ordinary file"));
    }
    return sweep.detach(file);
}

/// Whether Windows' virtual disk driver (the vhdmp service) is stopped, or nullopt when its state
/// cannot be read. A standard user may ask (SERVICE_QUERY_STATUS).
std::optional<bool> virtualDiskDriverStopped() {
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (manager == nullptr) {
        return std::nullopt;
    }
    std::optional<bool> stopped;
    if (SC_HANDLE driver = OpenServiceW(manager, kVirtualDiskDriver, SERVICE_QUERY_STATUS);
        driver != nullptr) {
        SERVICE_STATUS status{};
        if (QueryServiceStatus(driver, &status) != FALSE) {
            stopped = status.dwCurrentState == SERVICE_STOPPED;
        }
        CloseServiceHandle(driver);
    }
    CloseServiceHandle(manager);
    return stopped;
}

}  // namespace

std::expected<QStringList, QString> listFailure(std::uint32_t result,
                                                std::optional<bool> driver_stopped) {
    if (result == ERROR_PATH_NOT_FOUND && driver_stopped.value_or(false)) {
        return QStringList{};
    }
    return std::unexpected(
        QStringLiteral("Windows could not list the attached virtual disks (error %1)").arg(result));
}

QString relativeBelow(const QString& real_path, const QString& real_root) {
    const QString path = QDir::toNativeSeparators(real_path);
    QString root = QDir::toNativeSeparators(real_root);
    if (path.isEmpty() || root.isEmpty()) {
        return {};
    }
    if (!root.endsWith(kSeparator)) {
        root.append(kSeparator);
    }
    if (path.size() <= root.size() || !path.startsWith(root, Qt::CaseInsensitive)) {
        return {};
    }
    return path.mid(root.size());
}

std::expected<QStringList, QString> attachedVirtualDiskFiles() {
    std::vector<wchar_t> paths(kSpareChars, L'\0');
    DWORD result = ERROR_INSUFFICIENT_BUFFER;
    for (int attempt = 0; attempt < kListAttempts && result == ERROR_INSUFFICIENT_BUFFER;
         ++attempt) {
        auto size = static_cast<ULONG>(paths.size() * sizeof(wchar_t));
        result = GetAllAttachedVirtualDiskPhysicalPaths(&size, paths.data());
        if (result == ERROR_INSUFFICIENT_BUFFER) {
            // Zeroed, with spare NULs: the list always ends, whatever Windows writes into it.
            paths.assign((size / sizeof(wchar_t)) + kSpareChars, L'\0');
        }
    }
    if (result != ERROR_SUCCESS) {
        return listFailure(
            result, result == ERROR_PATH_NOT_FOUND ? virtualDiskDriverStopped() : std::nullopt);
    }
    // NUL-terminated names, ending at an empty one.
    QStringList files;
    for (const wchar_t* name = paths.data(); *name != L'\0'; name += std::wcslen(name) + 1) {
        files.append(QString::fromWCharArray(name));
    }
    return files;
}

std::expected<void, QString> detachVhd(const QString& path) {
    VIRTUAL_STORAGE_TYPE type{};
    type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_VHD;
    type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
    const std::wstring name = QDir::toNativeSeparators(path).toStdWString();
    HANDLE opened = nullptr;
    const DWORD open_result = OpenVirtualDisk(&type,
                                              name.c_str(),
                                              VIRTUAL_DISK_ACCESS_DETACH,
                                              OPEN_VIRTUAL_DISK_FLAG_NONE,
                                              nullptr,
                                              &opened);
    if (open_result != ERROR_SUCCESS) {
        return std::unexpected(QStringLiteral("Windows could not open it as a VHD, the only kind "
                                              "S.A.K.'s tools attach (error %1)")
                                   .arg(open_result));
    }
    const no_follow::UniqueHandle disk(opened);
    const DWORD detach_result = DetachVirtualDisk(disk.get(), DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
    if (detach_result != ERROR_SUCCESS) {
        return std::unexpected(
            QStringLiteral("Windows could not detach it (error %1)").arg(detach_result));
    }
    return {};
}

QStringList detachStaleDisks(const no_follow::HeldDirectory& temp_root, const Sweep& sweep) {
    const auto files = sweep.list ? sweep.list() : std::expected<QStringList, QString>{};
    if (!files) {
        sak::logWarning("Could not look for virtual disks an earlier run left attached: {}",
                        files.error().toStdString());
        return {};
    }
    const QString root = no_follow::finalPathOfHandle(temp_root.handle());
    QStringList detached;
    for (const QString& backing_file : *files) {
        // Below this install's data\temp, as the file really is: anything else is never touched.
        // no_follow::resolvedPath: opened with every link followed, named through the handle.
        const QString relative = relativeBelow(no_follow::resolvedPath(backing_file), root);
        if (relative.isEmpty()) {
            continue;
        }
        if (auto done = detachOne(temp_root, relative, sweep); !done) {
            sak::logWarning("Left a virtual disk attached, backed by {} in data\\temp: {}",
                            relative.toStdString(),
                            done.error().toStdString());
            continue;
        }
        sak::logInfo(
            "Detached a virtual disk an earlier S.A.K. run left attached, backed by {} "
            "in data\\temp",
            relative.toStdString());
        detached.append(relative);
    }
    return detached;
}

}  // namespace sak::run_virtual_disks
