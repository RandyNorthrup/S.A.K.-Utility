// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file hive_lease.cpp
/// @brief Lease-named hive loads under HKEY_USERS, always unloaded (owner ruling 2026-11-17).

#include "sak/hive_lease.h"

#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QThread>

#include <array>

#include <windows.h>

namespace sak {

namespace {

constexpr int kLeaseHexDigits = 16;
constexpr int kHexBase = 16;
constexpr int kUnloadAttempts = 5;
constexpr DWORD kUnloadRetryMs = 200;
constexpr DWORD kSubkeyNameChars = 256;

/// SID -> lease key, for the leases held now.
struct LeaseMap {
    QMutex mutex;
    QHash<QString, QString> mounts;  ///< lower-case SID -> lease key
    QSet<QString> active;            ///< every lease key this process holds now
};

LeaseMap& leaseMap() {
    static LeaseMap map;
    return map;
}

/// Enable (or restore) the backup and restore privileges RegLoadKey and RegUnLoadKey need, for
/// the length of one call: they let a process read and write past ACLs, so they are never left
/// on.
class PrivilegeWindow {
public:
    PrivilegeWindow() {
        if (OpenProcessToken(
                GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &m_token) == FALSE) {
            m_token = nullptr;
            return;
        }
        m_ok = set(SE_BACKUP_NAME, true) && set(SE_RESTORE_NAME, true);
    }
    ~PrivilegeWindow() {
        if (m_token != nullptr) {
            (void)set(SE_BACKUP_NAME, false);
            (void)set(SE_RESTORE_NAME, false);
            CloseHandle(m_token);
        }
    }
    PrivilegeWindow(const PrivilegeWindow&) = delete;
    PrivilegeWindow& operator=(const PrivilegeWindow&) = delete;
    PrivilegeWindow(PrivilegeWindow&&) = delete;
    PrivilegeWindow& operator=(PrivilegeWindow&&) = delete;
    [[nodiscard]] bool ok() const { return m_ok; }

private:
    bool set(LPCWSTR name, bool on) {
        TOKEN_PRIVILEGES privileges{};
        privileges.PrivilegeCount = 1;
        if (LookupPrivilegeValueW(nullptr, name, &privileges.Privileges[0].Luid) == FALSE) {
            return false;
        }
        privileges.Privileges[0].Attributes = on ? SE_PRIVILEGE_ENABLED : 0;
        if (AdjustTokenPrivileges(m_token, FALSE, &privileges, 0, nullptr, nullptr) == FALSE) {
            return false;
        }
        return GetLastError() == ERROR_SUCCESS;  // ERROR_NOT_ALL_ASSIGNED: not held
    }

    HANDLE m_token = nullptr;
    bool m_ok = false;
};

QString win32Message(LONG code) {
    return QStringLiteral("Windows error %1").arg(code);
}

class LiveHiveLoader final : public HiveLoader {
public:
    QString load(const QString& mount_name, const QString& hive_file) override {
        const PrivilegeWindow window;
        if (!window.ok()) {
            return QStringLiteral(
                "the backup and restore privileges are not available (an "
                "administrator is needed)");
        }
        const LONG rc = RegLoadKeyW(HKEY_USERS,
                                    reinterpret_cast<LPCWSTR>(mount_name.utf16()),
                                    reinterpret_cast<LPCWSTR>(hive_file.utf16()));
        return rc == ERROR_SUCCESS ? QString() : win32Message(rc);
    }
    QString unload(const QString& mount_name) override {
        const PrivilegeWindow window;
        if (!window.ok()) {
            return QStringLiteral("the backup and restore privileges are not available");
        }
        LONG rc = ERROR_SUCCESS;
        for (int attempt = 0; attempt < kUnloadAttempts; ++attempt) {
            rc = RegUnLoadKeyW(HKEY_USERS, reinterpret_cast<LPCWSTR>(mount_name.utf16()));
            if (rc == ERROR_SUCCESS) {
                return {};
            }
            QThread::msleep(kUnloadRetryMs);  // a handle another thread is closing
        }
        return win32Message(rc);
    }
    [[nodiscard]] QStringList mounted() const override {
        QStringList names;
        std::array<wchar_t, kSubkeyNameChars> name{};
        for (DWORD index = 0;; ++index) {
            DWORD length = kSubkeyNameChars;
            const LONG rc = RegEnumKeyExW(
                HKEY_USERS, index, name.data(), &length, nullptr, nullptr, nullptr, nullptr);
            if (rc != ERROR_SUCCESS) {
                break;
            }
            names.append(QString::fromWCharArray(name.data(), static_cast<int>(length)));
        }
        return names;
    }
};

}  // namespace

std::unique_ptr<HiveLoader> makeLiveHiveLoader() {
    return std::make_unique<LiveHiveLoader>();
}

QString newLeaseName() {
    QString hex;
    for (int index = 0; index < kLeaseHexDigits; ++index) {
        hex += QString::number(QRandomGenerator::system()->bounded(kHexBase), kHexBase);
    }
    return QStringLiteral("SAK_") + hex;
}

bool isLeaseName(const QString& name) {
    static const QRegularExpression kShape(QStringLiteral("^SAK_[0-9a-f]{16}$"));
    return kShape.match(name).hasMatch();
}

std::expected<std::unique_ptr<HiveLease>, QString> HiveLease::acquire(HiveLoader& loader,
                                                                      const QString& hive_file,
                                                                      const QString& account_sid) {
    if (!account_sid.isEmpty() && accountHiveLeased(account_sid)) {
        return std::unexpected(QStringLiteral("a lease for that account is already held"));
    }
    const QString mount = newLeaseName();
    if (const QString failed = loader.load(mount, hive_file); !failed.isEmpty()) {
        return std::unexpected(QStringLiteral("%1 could not be loaded: %2").arg(hive_file, failed));
    }
    {
        LeaseMap& map = leaseMap();
        const QMutexLocker lock(&map.mutex);
        map.active.insert(mount);
        if (!account_sid.isEmpty()) {
            map.mounts.insert(account_sid.toLower(), mount);
        }
    }
    return std::unique_ptr<HiveLease>(new HiveLease(loader, mount, account_sid));
}

HiveLease::HiveLease(HiveLoader& loader, QString mount, QString account_sid)
    : m_loader(loader), m_mount(std::move(mount)), m_account_sid(std::move(account_sid)) {}

HiveLease::~HiveLease() {
    (void)release();
}

QString HiveLease::release() {
    if (m_released) {
        return {};
    }
    m_released = true;
    {
        // Out of the map first, so nothing reads through a key that is going away.
        LeaseMap& map = leaseMap();
        const QMutexLocker lock(&map.mutex);
        if (!m_account_sid.isEmpty()) {
            map.mounts.remove(m_account_sid.toLower());
        }
    }
    const QString failed = m_loader.unload(m_mount);
    LeaseMap& map = leaseMap();
    const QMutexLocker lock(&map.mutex);
    map.active.remove(m_mount);
    return failed;
}

LeaseSweep sweepLeftoverLeases(HiveLoader& loader) {
    LeaseSweep sweep;
    for (const QString& name : loader.mounted()) {
        if (!isLeaseName(name)) {
            continue;
        }
        {
            // A lease this process holds now is not a leftover.
            LeaseMap& map = leaseMap();
            const QMutexLocker lock(&map.mutex);
            if (map.active.contains(name)) {
                continue;
            }
        }
        if (const QString failed = loader.unload(name); failed.isEmpty()) {
            sweep.unloaded.append(name);
        } else {
            sweep.failed.append(name + QStringLiteral(": ") + failed);
        }
    }
    return sweep;
}

QString leasedUsersPath(const QString& path) {
    const qsizetype separator = path.indexOf(QLatin1Char('\\'));
    const QString first = separator < 0 ? path : path.left(separator);
    LeaseMap& map = leaseMap();
    const QMutexLocker lock(&map.mutex);
    const auto mount = map.mounts.constFind(first.toLower());
    if (mount == map.mounts.constEnd()) {
        return path;
    }
    return separator < 0 ? *mount : *mount + path.mid(separator);
}

bool accountHiveLeased(const QString& account_sid) {
    LeaseMap& map = leaseMap();
    const QMutexLocker lock(&map.mutex);
    return map.mounts.contains(account_sid.toLower());
}

}  // namespace sak
