// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file install_footprint.cpp
/// @brief What a program's installer recorded, captured before its uninstaller runs.
///
/// The Windows Installer, Burn and App Paths reading follows WinAppMigrator, MIT, Copyright (c)
/// 2026 Randy Northrup (crates/winappmigrator-core/src/install_source.rs: msi_component_paths,
/// component_sweep_sids, msi_products_of, is_chained_runtime, app_paths_roots, inno_log_for,
/// find_nsis_log; see THIRD_PARTY_LICENSES.md), narrowed where WinAppMigrator widens: no sweep of
/// every account's components when the program's own account has no record, and no path-text scan
/// of a log whose structure is not recognized.

#include "sak/install_footprint.h"

#include "sak/leftover_cleanup_guard.h"
#include "sak/leftover_shared_item_guard.h"
#include "sak/user_accounts.h"

#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <functional>
#include <utility>

namespace sak {

namespace {

constexpr qint64 kMaxInstallLogBytes = 256LL * 1024 * 1024;
constexpr qint64 kMaxUninstallerBytes = 64LL * 1024 * 1024;
QString kMachineSid() {
    return QStringLiteral("S-1-5-18");
}
constexpr qsizetype kCurrentUserRootLength = 4;  // "HKCU", before its separator
QString kUserData() {
    return QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData");
}
QString kDependencies() {
    return QStringLiteral("Software\\Classes\\Installer\\Dependencies");
}
QString kAppPaths() {
    return QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths");
}

/// A bundle's package that is a shared runtime it chained, not the program (WinAppMigrator
/// SHARED_RUNTIME_MARKERS): it stays installed for whatever else uses it.
bool isChainedRuntime(const QString& package_name, const QString& program_name) {
    static const QStringList kMarkers = {
        QStringLiteral(".net"),
        QStringLiteral("visual c++"),
        QStringLiteral("webview2"),
    };
    const QString package = package_name.toLower();
    const QString program = program_name.toLower();
    return std::ranges::any_of(kMarkers, [&](const QString& marker) {
        return package.contains(marker) && !program.contains(marker);
    });
}

bool isGuid(const QString& text) {
    static const QRegularExpression kGuid(QStringLiteral(R"(^\{[0-9A-Fa-f\-]{36}\}$)"));
    return kGuid.match(text).hasMatch();
}

bool isAbsoluteLocal(const QString& path) {
    static const QRegularExpression kLocal(QStringLiteral(R"(^[A-Za-z]:\\)"));
    return kLocal.match(path).hasMatch() && !path.contains(QStringLiteral("\\..\\"));
}

/// Everything one capture reads and builds.
struct Capture {
    Capture(const ProgramInfo& program_in,
            const SystemRecords& records_in,
            const std::atomic<bool>& stop_in)
        : program(&program_in), records(&records_in), stop(&stop_in) {}
    const ProgramInfo* program;
    const SystemRecords* records;
    const std::atomic<bool>* stop;
    InstallFootprint out;
    QStringList candidate_files;  ///< recorded files, before the disk is asked
    QVector<RecordedRegistryEntry> candidate_registry;
};

// -- Whose program it is ---------------------------------------------------------------------

void identifyAccount(Capture& capture) {
    const QString key = capture.program->registryKeyPath;
    InstallFootprint& out = capture.out;
    out.per_user = key.startsWith(QLatin1String("HKCU\\"), Qt::CaseInsensitive) ||
                   key.startsWith(QLatin1String("HKU\\"), Qt::CaseInsensitive);
    if (!out.per_user) {
        out.account_sid = kMachineSid();
        return;
    }
    out.account_sid = key.startsWith(QLatin1String("HKU\\"), Qt::CaseInsensitive)
                          ? key.section(QLatin1Char('\\'), 1, 1)
                          : capture.records->currentUserSid();
    out.profile_folder = profileFolderOf(*capture.records, out.account_sid);
    if (out.profile_folder.isEmpty()) {
        out.refused.append(QStringLiteral(
            "This program is installed for one account, and where that account's own folders "
            "are could not be read: no recorded file is used."));
    }
}

// -- Windows Installer -------------------------------------------------------------------------

/// The packages a Burn bundle installed: each dependency provider whose Dependents name the bundle.
QStringList bundlePackages(const Capture& capture, const QString& bundle_code) {
    const bool per_user = capture.out.per_user;
    const RegistryRoot root = per_user ? RegistryRoot::CurrentUser : RegistryRoot::LocalMachine;
    const auto providers = capture.records->subkeys(root, kDependencies(), RegistryView::Native);
    QStringList codes;
    for (const QString& provider : providers.value) {
        const QString base = kDependencies() + QLatin1Char('\\') + provider;
        const auto dependents = capture.records->subkeys(root,
                                                         base + QStringLiteral("\\Dependents"),
                                                         RegistryView::Native);
        if (!dependents.value.contains(bundle_code, Qt::CaseInsensitive)) {
            continue;
        }
        const auto code = capture.records->value(root, base, RegistryView::Native, QString());
        const auto name =
            capture.records->value(root, base, RegistryView::Native, QStringLiteral("DisplayName"));
        const QString text = code.value.text().trimmed();
        if (isGuid(text) && !isChainedRuntime(name.value.text(), capture.program->displayName) &&
            !codes.contains(text, Qt::CaseInsensitive)) {
            codes.append(text);
        }
    }
    return codes;
}

void addInstallerRecord(Capture& capture, const QString& key_path) {
    const MsiKeyPath parsed = parseMsiKeyPath(key_path);
    if (parsed.kind == MsiKeyPath::Kind::File) {
        capture.candidate_files.append(parsed.path);
    } else if (parsed.kind == MsiKeyPath::Kind::RegistryKey ||
               parsed.kind == MsiKeyPath::Kind::RegistryValue) {
        RecordedRegistryEntry entry;
        entry.key_path = parsed.path;
        entry.whole_key = parsed.kind == MsiKeyPath::Kind::RegistryKey;
        entry.value_name = parsed.value_name;
        entry.wow32 = parsed.wow32;
        capture.candidate_registry.append(entry);
    }
}

/// Sweep the account's components for values named by one of @p squished. Returns how many.
int sweepAccountComponents(Capture& capture, const QSet<QString>& squished) {
    const QString components = kUserData() + QLatin1Char('\\') + capture.out.account_sid +
                               QStringLiteral("\\Components");
    const auto names =
        capture.records->subkeys(RegistryRoot::LocalMachine, components, RegistryView::Native);
    int found = 0;
    for (const QString& component : names.value) {
        if (capture.stop->load()) {
            capture.out.refused.append(
                QStringLiteral("Stopped before every Windows Installer "
                               "record was read."));
            return found;
        }
        const auto values = capture.records->values(RegistryRoot::LocalMachine,
                                                    components + QLatin1Char('\\') + component,
                                                    RegistryView::Native);
        for (const RegistryValue& value : values.value) {
            if (squished.contains(value.name.toUpper()) && !value.text().isEmpty()) {
                addInstallerRecord(capture, value.text());
                ++found;
            }
        }
    }
    return found;
}

bool accountHasProduct(const Capture& capture, const QString& code) {
    const QString path = kUserData() + QLatin1Char('\\') + capture.out.account_sid +
                         QStringLiteral("\\Products\\") + squishGuid(code);
    return capture.records->subkeys(RegistryRoot::LocalMachine, path, RegistryView::Native).ok();
}

void readWindowsInstaller(Capture& capture) {
    const QString code = windowsInstallerProductCodeOf(*capture.program);
    if (code.isEmpty()) {
        return;
    }
    QStringList codes = {code};
    codes.append(bundlePackages(capture, code));
    QSet<QString> squished;
    for (const QString& candidate : codes) {
        if (accountHasProduct(capture, candidate)) {
            squished.insert(squishGuid(candidate));
            capture.out.product_codes.append(candidate);
        } else if (candidate.compare(code, Qt::CaseInsensitive) == 0 && codes.size() == 1) {
            capture.out.refused.append(
                QStringLiteral("Windows Installer has no record of %1 for this program's account; "
                               "other accounts' records are not read in its place.")
                    .arg(candidate));
        }
    }
    if (squished.isEmpty()) {
        return;
    }
    const int found = sweepAccountComponents(capture, squished);
    capture.out.sources.append(QStringLiteral("Windows Installer (%1 product%2): %3 records")
                                   .arg(squished.size())
                                   .arg(squished.size() == 1 ? QString() : QStringLiteral("s"))
                                   .arg(found));
}

// -- Install logs ------------------------------------------------------------------------------

/// The uninstaller's path from the entry's uninstall string, or empty.
QString uninstallerPath(const ProgramInfo& program) {
    const QString command = program.uninstallString.trimmed();
    QString exe;
    if (command.startsWith(QLatin1Char('"'))) {
        exe = command.mid(1, command.indexOf(QLatin1Char('"'), 1) - 1);
    } else {
        const qsizetype end = command.indexOf(QStringLiteral(".exe"), 0, Qt::CaseInsensitive);
        exe = end < 0 ? QString() : command.left(end + QStringLiteral(".exe").size());
    }
    return isAbsoluteLocal(exe) ? exe : QString();
}

/// Where an install log may be: the uninstaller's folder, then the install folder.
QStringList logFolders(const ProgramInfo& program) {
    QStringList folders;
    const QString uninstaller = uninstallerPath(program);
    if (!uninstaller.isEmpty()) {
        folders.append(uninstaller.left(uninstaller.lastIndexOf(QLatin1Char('\\'))));
    }
    QString location = program.installLocation.trimmed();
    location.remove(QLatin1Char('"'));
    while (location.endsWith(QLatin1Char('\\'))) {
        location.chop(1);
    }
    if (isAbsoluteLocal(location + QLatin1Char('\\')) &&
        !folders.contains(location, Qt::CaseInsensitive)) {
        folders.append(location);
    }
    return folders;
}

/// Whether a log at @p path may be taken at its word: a per-user program's log is its account's
/// to write anyway (and is held to that account's folders); a machine-wide program's must be one
/// only administrators can change, in a folder only administrators can change.
bool logIsTrusted(Capture& capture, const QString& path) {
    if (capture.out.per_user) {
        return true;
    }
    const QString folder = path.left(path.lastIndexOf(QLatin1Char('\\')));
    if (capture.records->onlyAdministratorsCanChange(path) &&
        capture.records->onlyAdministratorsCanChange(folder)) {
        return true;
    }
    capture.out.refused.append(
        QStringLiteral("%1 is where an ordinary account could change it; nothing it names is used.")
            .arg(path));
    return false;
}

QString findLog(const SystemRecords& records,
                const QStringList& folders,
                const std::function<bool(const QString&)>& is_log_name) {
    for (const QString& folder : folders) {
        const auto names = records.listDirectory(folder);
        for (const QString& name : names.value) {
            if (is_log_name(name) && records.isFile(folder + QLatin1Char('\\') + name)) {
                return folder + QLatin1Char('\\') + name;
            }
        }
    }
    return {};
}

void readInnoLog(Capture& capture, const QStringList& folders) {
    const QString log = findLog(*capture.records, folders, isInnoLogName);
    if (log.isEmpty() || !logIsTrusted(capture, log)) {
        return;
    }
    const auto data = capture.records->readFile(log, kMaxInstallLogBytes);
    const std::optional<InnoLogRecords> parsed = data.ok() ? parseInnoUninstallLog(data.value)
                                                           : std::nullopt;
    if (!parsed) {
        capture.out.refused.append(
            QStringLiteral("%1 is not an Inno Setup log this can read; nothing in it is used.")
                .arg(log));
        return;
    }
    capture.candidate_files.append(parsed->files);
    capture.candidate_registry.append(parsed->registry);
    capture.out.sources.append(QStringLiteral("Inno Setup log %1: %2 files, %3 registry records")
                                   .arg(log)
                                   .arg(parsed->files.size())
                                   .arg(parsed->registry.size()));
}

bool uninstallerIsNsis(const SystemRecords& records, const ProgramInfo& program) {
    const QString uninstaller = uninstallerPath(program);
    if (uninstaller.isEmpty()) {
        return false;
    }
    const auto data = records.readFile(uninstaller, kMaxUninstallerBytes);
    return data.ok() && data.value.contains("Nullsoft");
}

void readNsisLog(Capture& capture, const QStringList& folders) {
    const QString log = findLog(*capture.records, folders, [](const QString& name) {
        return name.compare(QStringLiteral("uninstall.log"), Qt::CaseInsensitive) == 0;
    });
    if (log.isEmpty() || !uninstallerIsNsis(*capture.records, *capture.program) ||
        !logIsTrusted(capture, log)) {
        return;
    }
    const auto data = capture.records->readFile(log, kMaxInstallLogBytes);
    const std::optional<QStringList> parsed = data.ok() ? parseNsisUninstallLog(data.value)
                                                        : std::nullopt;
    if (!parsed) {
        capture.out.refused.append(
            QStringLiteral("%1 is not an NSIS uninstall log this can read; nothing in it is used.")
                .arg(log));
        return;
    }
    capture.candidate_files.append(*parsed);
    capture.out.sources.append(
        QStringLiteral("NSIS uninstall log %1: %2 paths").arg(log).arg(parsed->size()));
}

// -- What the disk has -------------------------------------------------------------------------

bool withinProfile(const InstallFootprint& out, const QString& path) {
    return !out.profile_folder.isEmpty() &&
           recordPathIsWithin(comparableRecordPath(path), comparableRecordPath(out.profile_folder));
}

/// Keep the recorded files that exist, outside Windows' own folder, and for a per-user program
/// inside its account's profile.
void settleFiles(Capture& capture) {
    const QString windows = comparableRecordPath(capture.records->windowsDirectory());
    QSet<QString> seen;
    int outside_profile = 0;
    for (const QString& file : capture.candidate_files) {
        const QString id = comparableRecordPath(file);
        const bool folder_key = file.endsWith(QLatin1Char('\\'));
        if (seen.contains(id) || !isAbsoluteLocal(file) || recordPathIsWithin(id, windows)) {
            continue;
        }
        seen.insert(id);
        if (capture.out.per_user && !withinProfile(capture.out, file)) {
            ++outside_profile;
            continue;
        }
        if (folder_key ? capture.records->isDirectory(file) : capture.records->isFile(file)) {
            capture.out.files.append(file);
        }
    }
    if (outside_profile > 0) {
        capture.out.refused.append(
            QStringLiteral("%1 recorded paths are outside the account's own folders, and an "
                           "install for one account cannot own them; they are not used.")
                .arg(outside_profile));
    }
}

bool registryEntryAllowed(const InstallFootprint& out, const RecordedRegistryEntry& entry) {
    // A per-user install's records are its account's to write: they may only name that account's
    // own keys (its HKCU).
    return !out.per_user || entry.key_path.startsWith(QLatin1String("HKCU\\"), Qt::CaseInsensitive);
}

/// @p entry as this process reaches it: another account's HKCU is its hive under HKU\<SID>.
RecordedRegistryEntry inAccountHive(const Capture& capture, RecordedRegistryEntry entry) {
    const bool other_account = capture.out.per_user &&
                               capture.out.account_sid.compare(capture.records->currentUserSid(),
                                                               Qt::CaseInsensitive) != 0;
    if (other_account && entry.key_path.startsWith(QLatin1String("HKCU\\"), Qt::CaseInsensitive)) {
        entry.key_path = QStringLiteral("HKU\\") + capture.out.account_sid +
                         entry.key_path.mid(kCurrentUserRootLength);
    }
    return entry;
}

ReadStatus registryEntryStatus(const SystemRecords& records, const RecordedRegistryEntry& entry) {
    const std::optional<RegistryLocation> location =
        parseRegistryLocation(explicitRegistryPath(entry));
    if (!location) {
        return ReadStatus::Failed;
    }
    if (entry.whole_key) {
        return records.subkeys(location->root, location->path, RegistryView::Native).status;
    }
    return records.value(location->root, location->path, RegistryView::Native, entry.value_name)
        .status;
}

void settleRegistry(Capture& capture) {
    QSet<QString> seen;
    for (const RecordedRegistryEntry& entry : capture.candidate_registry) {
        const QString id = (explicitRegistryPath(entry) + QLatin1Char('|') + entry.value_name +
                            (entry.whole_key ? QStringLiteral("|k") : QStringLiteral("|v")))
                               .toLower();
        if (seen.contains(id) || !registryEntryAllowed(capture.out, entry)) {
            continue;
        }
        seen.insert(id);
        const RecordedRegistryEntry reached = inAccountHive(capture, entry);
        if (registryEntryStatus(*capture.records, reached) == ReadStatus::Ok) {
            capture.out.registry.append(reached);
        }
    }
}

// -- App Paths ---------------------------------------------------------------------------------

/// The folders an App Paths entry's program must be in to be this program's: the recorded roots
/// and the log folders, less any that holds others' things (Program Files, Windows, ...).
QStringList programFolders(const Capture& capture, const QStringList& log_folders) {
    const QString windows = comparableRecordPath(capture.records->windowsDirectory());
    QStringList folders;
    for (const QString& folder : capture.out.roots.folders + log_folders) {
        const bool shared = !sharedPathNameRefusal(folder, true).isEmpty() ||
                            recordPathIsWithin(comparableRecordPath(folder), windows);
        if (!shared && !folders.contains(folder, Qt::CaseInsensitive)) {
            folders.append(folder);
        }
    }
    return folders;
}

/// The App Paths entries whose program is in one of @p folders: the program says it is this one.
void readAppPaths(Capture& capture, const QStringList& folders) {
    struct Place {
        RegistryRoot root = RegistryRoot::LocalMachine;
        RegistryView view = RegistryView::Native;
        QString prefix;
    };
    QVector<Place> places = {
        {
            .root = RegistryRoot::CurrentUser,
            .view = RegistryView::Native,
            .prefix = QStringLiteral("HKCU"),
        },
    };
    if (!capture.out.per_user) {
        places = {
            {
                .root = RegistryRoot::LocalMachine,
                .view = RegistryView::Native,
                .prefix = QStringLiteral("HKLM"),
            },
            {
                .root = RegistryRoot::LocalMachine,
                .view = RegistryView::Wow32,
                .prefix = QStringLiteral("HKLM"),
            },
        };
    }
    int found = 0;
    for (const Place& place : places) {
        const auto entries = capture.records->subkeys(place.root, kAppPaths(), place.view);
        for (const QString& entry : entries.value) {
            const QString key = kAppPaths() + QLatin1Char('\\') + entry;
            const auto target = capture.records->value(place.root, key, place.view, QString());
            const QString program =
                comparableRecordPath(target.value.text().remove(QLatin1Char('"')));
            const bool ours = std::ranges::any_of(folders, [&program](const QString& folder) {
                return recordPathIsWithin(program, comparableRecordPath(folder));
            });
            if (target.ok() && ours) {
                RecordedRegistryEntry recorded;
                recorded.key_path = place.prefix + QLatin1Char('\\') + key;
                recorded.wow32 = place.view == RegistryView::Wow32;
                capture.candidate_registry.append(recorded);
                ++found;
            }
        }
    }
    if (found > 0) {
        capture.out.sources.append(QStringLiteral("App Paths: %1 entries").arg(found));
    }
}

}  // namespace

QString windowsInstallerProductCodeOf(const ProgramInfo& program) {
    static const QRegularExpression kGuid(QStringLiteral(R"(\{[0-9A-Fa-f\-]{36}\})"));
    if (program.uninstallString.contains(QStringLiteral("msiexec"), Qt::CaseInsensitive)) {
        const QRegularExpressionMatch match = kGuid.match(program.uninstallString);
        if (match.hasMatch()) {
            return match.captured(0).toUpper();
        }
    }
    const QString key_name = program.registryKeyPath.section(QLatin1Char('\\'), -1);
    return isGuid(key_name) ? key_name.toUpper() : QString();
}

InstallFootprint captureInstallFootprint(const ProgramInfo& program,
                                         const SystemRecords& records,
                                         const std::atomic<bool>& stop_requested) {
    Capture capture(program, records, stop_requested);
    capture.out.program_name = program.displayName;
    capture.out.uninstall_key_path = program.registryKeyPath;
    capture.out.captured_at = QDateTime::currentDateTimeUtc();
    identifyAccount(capture);
    if (capture.out.per_user && capture.out.profile_folder.isEmpty()) {
        return capture.out;
    }
    readWindowsInstaller(capture);
    const QStringList folders = logFolders(program);
    readInnoLog(capture, folders);
    readNsisLog(capture, folders);
    settleFiles(capture);
    const ProductNames names{.display_name = program.displayName, .publisher = program.publisher};
    capture.out.roots = minimalInstallRoots(capture.out.files, names);
    readAppPaths(capture, programFolders(capture, folders));
    settleRegistry(capture);
    return capture.out;
}

QString explicitRegistryPath(const RecordedRegistryEntry& entry) {
    if (!entry.wow32) {
        return entry.key_path;
    }
    static const QRegularExpression kClassesIn32(
        QStringLiteral(
            R"(^(HKLM\\SOFTWARE\\Classes|HKCR)\\(CLSID|Interface|DirectShow|Media Type|MediaFoundation)(\\|$))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kMachineSoftware(
        QStringLiteral(R"(^HKLM\\SOFTWARE\\(?!Classes(\\|$))(?!WOW6432Node(\\|$)))"),
        QRegularExpression::CaseInsensitiveOption);
    QString path = entry.key_path;
    const QRegularExpressionMatch classes = kClassesIn32.match(path);
    if (classes.hasMatch()) {
        return path.insert(classes.capturedEnd(1), QStringLiteral("\\WOW6432Node"));
    }
    const QRegularExpressionMatch software = kMachineSoftware.match(path);
    if (software.hasMatch()) {
        return path.insert(software.capturedEnd(0) - 1, QStringLiteral("\\WOW6432Node"));
    }
    return path;
}

QVector<LeftoverItem> footprintLeftovers(const InstallFootprint& footprint,
                                         const SystemRecords& records) {
    QVector<LeftoverItem> items;
    const QString origin = QStringLiteral("Recorded by the installer");
    for (const QString& folder : footprint.roots.folders) {
        if (records.isDirectory(folder)) {
            LeftoverItem item;
            item.type = LeftoverItem::Type::Folder;
            item.path = folder;
            item.description = origin +
                               QStringLiteral(": folder still present after the uninstall");
            item.risk = LeftoverItem::RiskLevel::Review;
            items.append(item);
        }
    }
    for (const QString& file : footprint.roots.loose_files) {
        if (records.isFile(file)) {
            LeftoverItem item;
            item.type = LeftoverItem::Type::File;
            item.path = file;
            item.description = origin + QStringLiteral(": file still present after the uninstall");
            item.risk = LeftoverItem::RiskLevel::Review;
            items.append(item);
        }
    }
    for (const RecordedRegistryEntry& entry : footprint.registry) {
        if (registryEntryStatus(records, entry) != ReadStatus::Ok) {
            continue;
        }
        LeftoverItem item;
        item.type = entry.whole_key ? LeftoverItem::Type::RegistryKey
                                    : LeftoverItem::Type::RegistryValue;
        item.path = explicitRegistryPath(entry);
        item.registryValueName = entry.value_name;
        item.description = origin + QStringLiteral(": registry entry still present");
        item.risk = LeftoverItem::RiskLevel::Review;
        items.append(item);
    }
    return items;
}

FootprintVerification verifyFootprintRemoved(const InstallFootprint& footprint,
                                             const SystemRecords& records) {
    FootprintVerification verification;
    for (const QString& folder : footprint.roots.folders) {
        ++verification.checked;
        if (records.isDirectory(folder)) {
            verification.remaining.append(folder);
        }
    }
    for (const QString& file : footprint.roots.loose_files) {
        ++verification.checked;
        if (records.isFile(file)) {
            verification.remaining.append(file);
        }
    }
    for (const RecordedRegistryEntry& entry : footprint.registry) {
        ++verification.checked;
        const ReadStatus status = registryEntryStatus(records, entry);
        const QString name = explicitRegistryPath(entry) +
                             (entry.whole_key
                                  ? QString()
                                  : QStringLiteral(" [") + entry.value_name + QLatin1Char(']'));
        if (status == ReadStatus::Ok) {
            verification.remaining.append(name);
        } else if (status == ReadStatus::Failed) {
            verification.remaining.append(name + QStringLiteral(" (could not be checked)"));
        }
    }
    return verification;
}

// -- Session store
// ---------------------------------------------------------------------------------

InstallFootprintStore& InstallFootprintStore::instance() {
    static InstallFootprintStore store;
    return store;
}

void InstallFootprintStore::remember(const InstallFootprint& footprint) {
    const QMutexLocker lock(&m_mutex);
    m_footprints.insert(footprint.uninstall_key_path.toLower(), footprint);
}

namespace {

bool footprintNames(const InstallFootprint& footprint, const LeftoverItem& item) {
    const QString path = comparableRecordPath(item.path);
    const auto within = [&path](const QString& recorded) {
        return recordPathIsWithin(path, comparableRecordPath(recorded));
    };
    const bool names_registry =
        std::ranges::any_of(footprint.registry, [&item](const RecordedRegistryEntry& entry) {
            return explicitRegistryPath(entry).compare(item.path.trimmed(), Qt::CaseInsensitive) ==
                   0;
        });
    return std::ranges::any_of(footprint.roots.folders, within) ||
           std::ranges::any_of(footprint.roots.loose_files, within) || names_registry;
}

}  // namespace

QVector<InstallFootprint> InstallFootprintStore::footprintsFor(
    const QVector<LeftoverItem>& items) const {
    const QMutexLocker lock(&m_mutex);
    QVector<InstallFootprint> out;
    for (const InstallFootprint& footprint : std::as_const(m_footprints)) {
        if (std::ranges::any_of(items, [&footprint](const LeftoverItem& item) {
                return footprintNames(footprint, item);
            })) {
            out.append(footprint);
        }
    }
    return out;
}

void InstallFootprintStore::clear() {
    const QMutexLocker lock(&m_mutex);
    m_footprints.clear();
}

}  // namespace sak
