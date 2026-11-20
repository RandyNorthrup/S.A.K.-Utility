// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file offline_windows.cpp
/// @brief Inventory of an offline Windows from copies of its hives (owner ruling 2026-11-17).

#include "sak/offline_windows.h"

#include "sak/app_paths.h"
#include "sak/no_follow_fs.h"

#include <QDir>
#include <QRegularExpression>

#include <array>
#include <utility>
#include <vector>

#include <windows.h>

namespace sak {

namespace {

constexpr int kMaxOfflineProfiles = 64;
constexpr DWORD kVolumeNameChars = MAX_PATH + 1;
QString kUninstall() {
    return QStringLiteral("Microsoft\\Windows\\CurrentVersion\\Uninstall");
}

QString withTrailingSeparator(const QString& path) {
    QString native = QDir::toNativeSeparators(path.trimmed());
    if (!native.endsWith(QLatin1Char('\\'))) {
        native += QLatin1Char('\\');
    }
    return native;
}

/// Why @p root cannot be read as an offline Windows, or empty.
QString rootRefusal(const QString& root, const OfflineWindowsHost& host) {
    static const QRegularExpression kLocalPath(QStringLiteral(R"(^[A-Za-z]:\\)"));
    if (!kLocalPath.match(root).hasMatch()) {
        return QStringLiteral("%1 is not a local drive or folder").arg(root);
    }
    if (!host.isFile(root + QStringLiteral("Windows\\System32\\config\\SOFTWARE"))) {
        return QStringLiteral("%1 holds no Windows (no Windows\\System32\\config\\SOFTWARE)")
            .arg(root);
    }
    if (QDir::toNativeSeparators(root + QStringLiteral("Windows"))
            .compare(QDir::toNativeSeparators(host.runningWindowsDirectory()),
                     Qt::CaseInsensitive) == 0) {
        return QStringLiteral("%1 is the Windows running now, not an offline one").arg(root);
    }
    const QString file_system = host.fileSystemOf(root);
    if (file_system.compare(QLatin1String("NTFS"), Qt::CaseInsensitive) != 0) {
        return QStringLiteral(
                   "%1 is on a %2 volume. S.A.K. reads an offline Windows only from NTFS: the "
                   "copies of its registry must go in a folder only administrators can open, and "
                   "FAT32 and exFAT cannot protect one. Nothing was read.")
            .arg(root, file_system.isEmpty() ? QStringLiteral("unknown") : file_system);
    }
    return {};
}

/// The copies and their leases: unloaded first, then deleted, when this goes.
struct WorkArea {
    OfflineWindowsHost& host;
    QString folder;
    QStringList& notes;
    std::vector<std::unique_ptr<HiveLease>> leases;

    WorkArea(OfflineWindowsHost& owner, QString path, QStringList& report_notes)
        : host(owner), folder(std::move(path)), notes(report_notes) {}
    WorkArea(const WorkArea&) = delete;
    WorkArea& operator=(const WorkArea&) = delete;
    WorkArea(WorkArea&&) = delete;
    WorkArea& operator=(WorkArea&&) = delete;
    ~WorkArea() {
        leases.clear();
        if (const QString failed = host.removeFolder(folder); !failed.isEmpty()) {
            notes.append(
                QStringLiteral("The copies in %1 could not be deleted: %2").arg(folder, failed));
        }
    }

    /// Copy a hive and its logs in as @p name, and lease the copy. Its lease key, or why not.
    std::expected<QString, QString> load(const QString& hive_file, const QString& name) {
        const QString copy = folder + QLatin1Char('\\') + name;
        if (const QString failed = host.copyFile(hive_file, copy); !failed.isEmpty()) {
            return std::unexpected(failed);
        }
        for (const char* log : {".LOG1", ".LOG2"}) {
            const QString source = hive_file + QLatin1String(log);
            if (host.isFile(source)) {
                (void)host.copyFile(source, copy + QLatin1String(log));
            }
        }
        auto lease = HiveLease::acquire(host.loader(), copy);
        if (!lease) {
            return std::unexpected(lease.error());
        }
        leases.push_back(std::move(*lease));
        return leases.back()->mountName();
    }
};

QString textOf(const QVector<RegistryValue>& values, const QString& name) {
    for (const RegistryValue& value : values) {
        if (value.name.compare(name, Qt::CaseInsensitive) == 0) {
            return value.text().trimmed();
        }
    }
    return {};
}

bool isSystemComponent(const QVector<RegistryValue>& values) {
    for (const RegistryValue& value : values) {
        if (value.name.compare(QLatin1String("SystemComponent"), Qt::CaseInsensitive) == 0) {
            return value.dword().value_or(0) != 0;
        }
    }
    return false;
}

/// The programs under @p uninstallKey (below HKEY_USERS) of a loaded copy.
void readPrograms(const SystemRecords& records,
                  const QString& uninstall_key,
                  const QString& account,
                  bool wow32,
                  OfflineInventory& inventory) {
    const auto names = records.subkeys(RegistryRoot::Users, uninstall_key, RegistryView::Native);
    if (names.status == ReadStatus::Failed) {
        inventory.notes.append(QStringLiteral("%1 could not be read").arg(uninstall_key));
        return;
    }
    for (const QString& name : names.value) {
        const auto values = records.values(RegistryRoot::Users,
                                           uninstall_key + QLatin1Char('\\') + name,
                                           RegistryView::Native);
        const QString display = textOf(values.value, QStringLiteral("DisplayName"));
        if (display.isEmpty() || isSystemComponent(values.value)) {
            continue;
        }
        inventory.programs.append({
            .account = account,
            .display_name = display,
            .display_version = textOf(values.value, QStringLiteral("DisplayVersion")),
            .publisher = textOf(values.value, QStringLiteral("Publisher")),
            .install_location = textOf(values.value, QStringLiteral("InstallLocation")),
            .wow32 = wow32,
        });
    }
}

void readMachine(WorkArea& work, const QString& root, OfflineInventory& inventory) {
    const auto mount = work.load(root + QStringLiteral("Windows\\System32\\config\\SOFTWARE"),
                                 QStringLiteral("SOFTWARE"));
    if (!mount) {
        inventory.notes.append(
            QStringLiteral("The machine's programs were not read: %1").arg(mount.error()));
        return;
    }
    const SystemRecords& records = work.host.records();
    readPrograms(records, *mount + QLatin1Char('\\') + kUninstall(), {}, false, inventory);
    readPrograms(
        records, *mount + QStringLiteral("\\WOW6432Node\\") + kUninstall(), {}, true, inventory);
}

void readProfiles(WorkArea& work, const QString& root, OfflineInventory& inventory) {
    static const QStringList kNotAccounts = {
        QStringLiteral("Default"),
        QStringLiteral("Default User"),
        QStringLiteral("Public"),
        QStringLiteral("All Users"),
    };
    int index = 0;
    for (const QString& profile : work.host.subfolders(root + QStringLiteral("Users"))) {
        const QString hive = root + QStringLiteral("Users\\") + profile +
                             QStringLiteral("\\NTUSER.DAT");
        if (kNotAccounts.contains(profile, Qt::CaseInsensitive) || !work.host.isFile(hive)) {
            continue;
        }
        if (++index > kMaxOfflineProfiles) {
            inventory.notes.append(
                QStringLiteral("Only the first %1 profiles were read").arg(kMaxOfflineProfiles));
            return;
        }
        const auto mount = work.load(hive, QStringLiteral("user%1.DAT").arg(index));
        if (!mount) {
            inventory.notes.append(
                QStringLiteral("The programs of %1 were not read: %2").arg(profile, mount.error()));
            continue;
        }
        inventory.accounts.append(profile);
        readPrograms(work.host.records(),
                     *mount + QStringLiteral("\\Software\\") + kUninstall(),
                     profile,
                     false,
                     inventory);
    }
}

/// The live host.
class LiveOfflineHost final : public OfflineWindowsHost {
public:
    LiveOfflineHost() : m_loader(makeLiveHiveLoader()) {}

    [[nodiscard]] QString fileSystemOf(const QString& root) const override {
        std::array<wchar_t, kVolumeNameChars> volume{};
        std::array<wchar_t, kVolumeNameChars> file_system{};
        if (GetVolumePathNameW(reinterpret_cast<LPCWSTR>(root.utf16()),
                               volume.data(),
                               kVolumeNameChars) == FALSE ||
            GetVolumeInformationW(volume.data(),
                                  nullptr,
                                  0,
                                  nullptr,
                                  nullptr,
                                  nullptr,
                                  file_system.data(),
                                  kVolumeNameChars) == FALSE) {
            return {};
        }
        return QString::fromWCharArray(file_system.data());
    }
    [[nodiscard]] bool readOnlyVolume(const QString& root) const override {
        std::array<wchar_t, kVolumeNameChars> volume{};
        DWORD flags = 0;
        return GetVolumePathNameW(reinterpret_cast<LPCWSTR>(root.utf16()),
                                  volume.data(),
                                  kVolumeNameChars) != FALSE &&
               GetVolumeInformationW(
                   volume.data(), nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) != FALSE &&
               (flags & FILE_READ_ONLY_VOLUME) != 0;
    }
    [[nodiscard]] QString runningWindowsDirectory() const override {
        return m_records.windowsDirectory();
    }
    [[nodiscard]] bool isFile(const QString& path) const override { return m_records.isFile(path); }
    [[nodiscard]] QStringList subfolders(const QString& folder) const override {
        return QDir(folder).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    }
    std::expected<QString, QString> createWorkFolder() override {
        auto parent = app_paths::openDataSubdirectory(QStringLiteral("offline-hives"));
        if (!parent) {
            return std::unexpected(parent.error());
        }
        // Administrators and SYSTEM only: the copies hold the other Windows' whole registry.
        auto run = parent->createUniqueChild(QStringLiteral("run-"),
                                             QStringLiteral("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"));
        if (!run) {
            return std::unexpected(run.error());
        }
        return run->path();
    }
    QString copyFile(const QString& source, const QString& target) override {
        auto copied = no_follow::copyFileTo(source, target, no_follow::Publish::NoReplace);
        return copied ? QString() : copied.error();
    }
    QString removeFolder(const QString& folder) override {
        auto removed = no_follow::removeTree(folder);
        return removed ? QString() : removed.error();
    }
    HiveLoader& loader() override { return *m_loader; }
    [[nodiscard]] const SystemRecords& records() const override { return m_records; }

private:
    std::unique_ptr<HiveLoader> m_loader;
    LiveSystemRecords m_records;
};

}  // namespace

std::unique_ptr<OfflineWindowsHost> makeLiveOfflineHost() {
    return std::make_unique<LiveOfflineHost>();
}

std::expected<OfflineInventory, QString> inventoryOfflineWindows(const QString& windows_root,
                                                                 OfflineWindowsHost& host) {
    const QString root = withTrailingSeparator(windows_root);
    if (const QString refusal = rootRefusal(root, host); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    OfflineInventory inventory;
    inventory.windows_root = root;
    inventory.file_system = host.fileSystemOf(root);
    inventory.read_only_volume = host.readOnlyVolume(root);
    auto folder = host.createWorkFolder();
    if (!folder) {
        return std::unexpected(
            QStringLiteral("No protected folder for the copies: %1").arg(folder.error()));
    }
    {
        WorkArea work(host, *folder, inventory.notes);
        readMachine(work, root, inventory);
        readProfiles(work, root, inventory);
    }  // unloaded and deleted here
    return inventory;
}

}  // namespace sak
