// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file leftover_shared_item_guard.cpp
/// @brief Keep a leftover another installed program still uses, by what Windows recorded.
///
/// The Windows Installer reading here (squished GUIDs, component key paths, the per-SID component
/// sweep) is ported from WinAppMigrator, MIT, Copyright (c) 2026 Randy Northrup:
/// crates/winappmigrator-core/src/install_source.rs (squish_guid, msi_file_path,
/// msi_registry_key, msi_files_of_others) and near_match.rs (another_app_has_a_file_in). See
/// THIRD_PARTY_LICENSES.md.

#include "sak/leftover_shared_item_guard.h"

#include "sak/leftover_cleanup_guard.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>

namespace sak {

namespace {

constexpr int kGuidHexDigits = 32;
constexpr int kGuidFirstGroupEnd = 8;
constexpr int kGuidSecondGroupEnd = 12;
constexpr int kGuidThirdGroupEnd = 16;
constexpr int kGuidPairDigits = 2;  // the last two groups are byte-swapped pair by pair
constexpr int kMsiPathCapture = 2;
constexpr int kMsiRootModulus = 10;
constexpr int kMsi64BitViewCode = 20;
constexpr int kMsiRootClasses = 0;
constexpr int kMsiRootCurrentUser = 1;
constexpr int kMsiRootLocalMachine = 2;
constexpr std::array<qsizetype, 4> kGuidDashPositions = {8, 13, 18, 23};
// "C:\?WINDOWS\x.dll": a component that counts references to a shared file marks it so.
constexpr qsizetype kMsiSharedFileMarkerIndex = 3;
constexpr std::size_t kMsiRootCount = 3;

QString kUserDataPath() {
    return QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\UserData");
}
QString kSharedDllsPath() {
    return QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\SharedDLLs");
}
QString kUninstallPath() {
    return QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall");
}

/// @p text with the characters of [begin, end) reversed.
QString reversedRange(const QString& text, int begin, int end) {
    QString part = text.mid(begin, end - begin);
    std::ranges::reverse(part);
    return part;
}

/// Whether sorted @p sorted holds @p folder or a path inside it. Everything inside a folder
/// starts with "<folder>\", so it sorts together right at that prefix.
bool sortedHasWithin(const QStringList& sorted, const QString& folder) {
    if (std::ranges::binary_search(sorted, folder)) {
        return true;
    }
    const QString prefix = folder + QLatin1Char('\\');
    const auto first = std::ranges::lower_bound(sorted, prefix);
    return first != sorted.cend() && first->startsWith(prefix);
}

QString fileRefusal(const QString& path, const SharedItemEvidence& evidence) {
    if (std::ranges::binary_search(evidence.files_of_other_products, path)) {
        return QStringLiteral(
            "kept: Windows Installer lists this file for another installed "
            "product");
    }
    if (evidence.shared_dll_counts.value(path) > kSharedDllOwnerCount) {
        return QStringLiteral("kept: SharedDLLs says %1 programs use this file")
            .arg(evidence.shared_dll_counts.value(path));
    }
    return {};
}

QString otherProgramFolderRefusal(const QString& path, const SharedItemEvidence& evidence) {
    for (const QString& folder : evidence.other_program_folders) {
        if (recordPathIsWithin(path, folder)) {
            return QStringLiteral("kept: it is inside another installed program's folder");
        }
        if (recordPathIsWithin(folder, path)) {
            return QStringLiteral("kept: it holds another installed program's folder");
        }
    }
    return {};
}

QString folderRefusal(const QString& path, const SharedItemEvidence& evidence) {
    if (sortedHasWithin(evidence.files_of_other_products, path)) {
        return QStringLiteral(
            "kept: Windows Installer lists a file in it for another installed "
            "product");
    }
    for (auto it = evidence.shared_dll_counts.cbegin(); it != evidence.shared_dll_counts.cend();
         ++it) {
        if (it.value() > kSharedDllOwnerCount && recordPathIsWithin(it.key(), path)) {
            return QStringLiteral("kept: SharedDLLs says a file in it is used by %1 programs")
                .arg(it.value());
        }
    }
    return {};
}

QString incompleteFileEvidenceRefusal(const SharedItemEvidence& evidence) {
    if (!evidence.installer_records_complete) {
        return QStringLiteral(
            "kept: not every Windows Installer record could be read, so no one "
            "can say another product does not use it");
    }
    if (!evidence.shared_dlls_complete) {
        return QStringLiteral("kept: the SharedDLLs counts could not be read");
    }
    if (!evidence.programs_complete) {
        return QStringLiteral("kept: the list of installed programs could not be read");
    }
    return {};
}

QString pathEvidenceRefusal(const QString& raw_path, bool is_folder, const SharedItemEvidence& ev) {
    if (QString incomplete = incompleteFileEvidenceRefusal(ev); !incomplete.isEmpty()) {
        return incomplete;
    }
    const QString path = comparableRecordPath(raw_path);
    QString refusal = is_folder ? folderRefusal(path, ev) : fileRefusal(path, ev);
    if (refusal.isEmpty()) {
        refusal = otherProgramFolderRefusal(path, ev);
    }
    return refusal;
}

/// Whether @p key, or a key above it, is one another product's components keyed on whole.
bool insideWholeKeyOfOther(const QString& key, const SharedItemEvidence& evidence) {
    QString walk = key;
    while (!walk.isEmpty()) {
        if (evidence.whole_keys_of_other_products.contains(walk)) {
            return true;
        }
        const qsizetype slash = walk.lastIndexOf(QLatin1Char('\\'));
        walk = slash < 0 ? QString() : walk.left(slash);
    }
    return false;
}

QString registryEvidenceRefusal(const LeftoverItem& item, const SharedItemEvidence& evidence) {
    if (!evidence.installer_records_complete) {
        return QStringLiteral(
            "kept: not every Windows Installer record could be read, so no one "
            "can say another product does not use this key");
    }
    const QString key = sharedEvidenceRegistryKey(item.path);
    if (key.isEmpty()) {
        return {};
    }
    const bool deletes_whole_key = item.type != LeftoverItem::Type::RegistryValue &&
                                   item.registryValueName.isEmpty();
    if (deletes_whole_key && sortedHasWithin(evidence.keys_of_other_products, key)) {
        return QStringLiteral(
            "kept: Windows Installer records this key, or one in it, for "
            "another installed product");
    }
    if (insideWholeKeyOfOther(key, evidence)) {
        return QStringLiteral(
            "kept: it is inside a key Windows Installer records for another "
            "installed product");
    }
    return {};
}

bool isPathItem(const LeftoverItem& item) {
    using Type = LeftoverItem::Type;
    return item.type == Type::File || item.type == Type::Folder ||
           (item.type == Type::StartupEntry && item.registryValueName.isEmpty());
}

bool isRegistryItem(const LeftoverItem& item) {
    using Type = LeftoverItem::Type;
    return item.type == Type::RegistryKey || item.type == Type::RegistryValue ||
           item.type == Type::ShellExtension ||
           (item.type == Type::StartupEntry && !item.registryValueName.isEmpty());
}

}  // namespace

QString sharedEvidenceRegistryKey(const QString& full_key_path) {
    const std::optional<RegistryLocation> location = parseRegistryLocation(full_key_path);
    if (!location) {
        return {};
    }
    QStringList parts = cleanupNormalizedSubkey(location->path).split(QLatin1Char('\\'));
    parts.removeAll(QStringLiteral("wow6432node"));
    parts.removeAll(QString());
    const QString body = parts.join(QLatin1Char('\\'));
    const QString classes = QStringLiteral("software\\classes");
    const bool machine_or_user = location->root == RegistryRoot::LocalMachine ||
                                 location->root == RegistryRoot::CurrentUser;
    if (location->root == RegistryRoot::ClassesRoot) {
        return body.isEmpty() ? QStringLiteral("classes") : QStringLiteral("classes\\") + body;
    }
    if (machine_or_user && recordPathIsWithin(body, classes)) {
        return QStringLiteral("classes") + body.mid(classes.size());
    }
    return registryRootName(location->root).toLower() + QLatin1Char('\\') + body;
}

QString squishGuid(const QString& guid) {
    QString hex;
    for (const QChar ch : guid) {
        if (ch.isDigit() ||
            (ch.toLower() >= QLatin1Char('a') && ch.toLower() <= QLatin1Char('f'))) {
            hex.append(ch.toUpper());
        }
    }
    if (hex.size() != kGuidHexDigits) {
        return {};
    }
    QString out = reversedRange(hex, 0, kGuidFirstGroupEnd) +
                  reversedRange(hex, kGuidFirstGroupEnd, kGuidSecondGroupEnd) +
                  reversedRange(hex, kGuidSecondGroupEnd, kGuidThirdGroupEnd);
    for (int index = kGuidThirdGroupEnd; index < kGuidHexDigits; index += kGuidPairDigits) {
        out.append(hex.at(index + 1));
        out.append(hex.at(index));
    }
    return out;
}

QString unsquishGuid(const QString& squished) {
    static const QRegularExpression kHex(QStringLiteral("^[0-9A-Fa-f]{32}$"));
    if (!kHex.match(squished).hasMatch()) {
        return {};
    }
    // Squishing is its own inverse on the hex digits; only the braces and dashes come back.
    QString hex = squishGuid(QStringLiteral("{") + squished + QStringLiteral("}"));
    for (const qsizetype position : kGuidDashPositions) {
        hex.insert(position, QLatin1Char('-'));
    }
    return QStringLiteral("{") + hex + QStringLiteral("}");
}

namespace {

/// A component key path naming a file ("C:\?WINDOWS\x.dll" loses its "?"), or Kind::None.
MsiKeyPath msiFileKeyPath(const QString& key_path) {
    static const QRegularExpression kFile(QStringLiteral(R"(^[A-Za-z]:\\)"));
    MsiKeyPath out;
    if (!kFile.match(key_path).hasMatch()) {
        return out;
    }
    out.kind = MsiKeyPath::Kind::File;
    out.path = key_path;
    if (out.path.size() > kMsiSharedFileMarkerIndex &&
        out.path.at(kMsiSharedFileMarkerIndex) == QLatin1Char('?')) {
        out.path.remove(kMsiSharedFileMarkerIndex, 1);
    }
    return out;
}

/// "Software\Foo\" is the key Software\Foo; "Software\Foo\Bar" is its value Bar.
MsiKeyPath msiRegistryKeyPath(const QString& root, const QString& recorded, bool wow32) {
    MsiKeyPath out;
    QString rest = recorded;
    out.wow32 = wow32;
    if (rest.endsWith(QLatin1Char('\\'))) {
        rest.chop(1);
        out.kind = MsiKeyPath::Kind::RegistryKey;
    } else {
        const qsizetype slash = rest.lastIndexOf(QLatin1Char('\\'));
        if (slash <= 0) {
            return {};
        }
        out.kind = MsiKeyPath::Kind::RegistryValue;
        out.value_name = rest.mid(slash + 1);
        rest = rest.left(slash);
    }
    if (rest.isEmpty()) {
        return {};
    }
    out.path = root + QLatin1Char('\\') + rest;
    return out;
}

}  // namespace

MsiKeyPath parseMsiKeyPath(const QString& key_path) {
    static const QRegularExpression kRegistry(QStringLiteral(R"(^(\d{1,2}):\\(.*)$)"));
    const QRegularExpressionMatch registry = kRegistry.match(key_path);
    if (!registry.hasMatch()) {
        return msiFileKeyPath(key_path);
    }
    const int code = registry.captured(1).toInt();
    static const std::array<QString, kMsiRootCount> kRoots = {
        QStringLiteral("HKCR"),
        QStringLiteral("HKCU"),
        QStringLiteral("HKLM"),
    };
    const int root = code % kMsiRootModulus;
    if (root != kMsiRootClasses && root != kMsiRootCurrentUser && root != kMsiRootLocalMachine) {
        return {};  // HKEY_USERS: other accounts' keys, never read for one program
    }
    return msiRegistryKeyPath(kRoots.at(static_cast<std::size_t>(root)),
                              registry.captured(kMsiPathCapture),
                              code < kMsi64BitViewCode);
}

QString sharedItemEvidenceRefusal(const LeftoverItem& item, const SharedItemEvidence& evidence) {
    if (isPathItem(item)) {
        return pathEvidenceRefusal(item.path, item.type == LeftoverItem::Type::Folder, evidence);
    }
    if (isRegistryItem(item)) {
        return registryEvidenceRefusal(item, evidence);
    }
    return {};
}

QString sharedItemRefusal(const LeftoverItem& item, const SharedItemEvidence& evidence) {
    // Another account's key gets the rules its HKCU key gets (owner ruling 2026-11-17).
    if (isRegistryItem(item)) {
        if (const QString own = accountKeyAsCurrentUser(item.path); own != item.path) {
            LeftoverItem as_own = item;
            as_own.path = own;
            return sharedItemRefusal(as_own, evidence);
        }
    }
    if (isPathItem(item)) {
        const QString by_name = sharedPathNameRefusal(item.path,
                                                      item.type == LeftoverItem::Type::Folder);
        if (!by_name.isEmpty()) {
            return by_name;
        }
    }
    const bool whole_key = item.type == LeftoverItem::Type::RegistryKey ||
                           item.type == LeftoverItem::Type::ShellExtension;
    if (whole_key) {
        const QString by_name = sharedRegistryKeyRefusal(item.path);
        if (!by_name.isEmpty()) {
            return by_name;
        }
    }
    return sharedItemEvidenceRefusal(item, evidence);
}

void applySharedItemRules(QVector<LeftoverItem>& items, const SharedItemEvidence& evidence) {
    for (LeftoverItem& item : items) {
        const QString refusal = sharedItemRefusal(item, evidence);
        if (!refusal.isEmpty()) {
            item.deletable = false;
            item.selected = false;
            item.risk = LeftoverItem::RiskLevel::Risky;
            item.description += QStringLiteral(" -- ") + refusal;
            continue;
        }
        const QString path = comparableRecordPath(item.path);
        if (isPathItem(item) && evidence.shared_dll_counts.value(path) == kSharedDllOwnerCount) {
            item.selected = false;
            item.risk = LeftoverItem::RiskLevel::Risky;
            item.description += QStringLiteral(
                " -- SharedDLLs still counts one program using this file; check it is not "
                "another's");
        }
    }
}

SharedEvidenceExclusions exclusionsFromItems(const QVector<LeftoverItem>& items) {
    static const QRegularExpression kGuid(QStringLiteral(R"(^\{[0-9A-Fa-f\-]{36}\}$)"));
    SharedEvidenceExclusions out;
    for (const LeftoverItem& item : items) {
        if (item.type != LeftoverItem::Type::RegistryKey) {
            continue;
        }
        const std::optional<RegistryLocation> location = parseRegistryLocation(item.path);
        if (!location) {
            continue;
        }
        QStringList parts = cleanupNormalizedSubkey(location->path).split(QLatin1Char('\\'));
        parts.removeAll(QStringLiteral("wow6432node"));
        const QString below = parts.join(QLatin1Char('\\'));
        const QString uninstall = kUninstallPath().toLower() + QLatin1Char('\\');
        if (!below.startsWith(uninstall) || below.mid(uninstall.size()).contains('\\')) {
            continue;
        }
        out.uninstall_key_paths.append(item.path);
        const QString leaf = item.path.section(QLatin1Char('\\'), -1);
        if (kGuid.match(leaf).hasMatch()) {
            out.product_codes.append(leaf);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// Reading the evidence
// ---------------------------------------------------------------------------------------------

namespace {

struct InstallerSweep {
    QStringList files;
    QStringList keys;
    QSet<QString> whole_keys;
    bool complete = true;
};

void addComponentRecord(const QString& key_path, InstallerSweep& sweep) {
    const MsiKeyPath parsed = parseMsiKeyPath(key_path);
    switch (parsed.kind) {
    case MsiKeyPath::Kind::File:
        sweep.files.append(comparableRecordPath(parsed.path));
        break;
    case MsiKeyPath::Kind::RegistryKey: {
        const QString key = sharedEvidenceRegistryKey(parsed.path);
        sweep.keys.append(key);
        sweep.whole_keys.insert(key);
        break;
    }
    case MsiKeyPath::Kind::RegistryValue:
        sweep.keys.append(sharedEvidenceRegistryKey(parsed.path));
        break;
    case MsiKeyPath::Kind::None:
        break;
    }
}

void sweepComponent(const SystemRecords& records,
                    const QString& component_key,
                    const QSet<QString>& excluded_squished,
                    InstallerSweep& sweep) {
    const auto values =
        records.values(RegistryRoot::LocalMachine, component_key, RegistryView::Native);
    if (!values.ok()) {
        sweep.complete = false;
        return;
    }
    for (const RegistryValue& value : values.value) {
        if (excluded_squished.contains(value.name.toUpper())) {
            continue;
        }
        const QString key_path = value.text();
        if (!key_path.isEmpty()) {
            addComponentRecord(key_path, sweep);
        }
    }
}

void sweepSid(const SystemRecords& records,
              const QString& sid,
              const QSet<QString>& excluded_squished,
              const std::atomic<bool>& stop_requested,
              InstallerSweep& sweep) {
    const QString components = kUserDataPath() + QLatin1Char('\\') + sid +
                               QStringLiteral("\\Components");
    const auto names =
        records.subkeys(RegistryRoot::LocalMachine, components, RegistryView::Native);
    if (names.status == ReadStatus::NotFound) {
        return;  // an account with nothing installed per-user has no components
    }
    if (!names.ok()) {
        sweep.complete = false;
        return;
    }
    for (const QString& component : names.value) {
        if (stop_requested.load()) {
            sweep.complete = false;
            return;
        }
        sweepComponent(
            records, components + QLatin1Char('\\') + component, excluded_squished, sweep);
    }
}

InstallerSweep sweepInstallerRecords(const SystemRecords& records,
                                     const SharedEvidenceExclusions& exclusions,
                                     const std::atomic<bool>& stop_requested) {
    InstallerSweep sweep;
    QSet<QString> excluded;
    for (const QString& code : exclusions.product_codes) {
        excluded.insert(squishGuid(code));
    }
    const auto sids =
        records.subkeys(RegistryRoot::LocalMachine, kUserDataPath(), RegistryView::Native);
    if (sids.status == ReadStatus::NotFound) {
        return sweep;  // nothing on this PC was installed by Windows Installer: an answer
    }
    if (!sids.ok()) {
        sweep.complete = false;
        return sweep;
    }
    for (const QString& sid : sids.value) {
        sweepSid(records, sid, excluded, stop_requested, sweep);
    }
    return sweep;
}

bool readSharedDlls(const SystemRecords& records, QHash<QString, std::uint32_t>& counts) {
    bool complete = true;
    for (const RegistryView view : {RegistryView::Native, RegistryView::Wow32}) {
        const auto values = records.values(RegistryRoot::LocalMachine, kSharedDllsPath(), view);
        if (values.status == ReadStatus::NotFound) {
            continue;
        }
        if (!values.ok()) {
            complete = false;
            continue;
        }
        for (const RegistryValue& value : values.value) {
            const QString path = comparableRecordPath(value.name);
            const std::uint32_t count = value.dword().value_or(0);
            counts.insert(path, std::max(count, counts.value(path)));
        }
    }
    return complete;
}

/// The folder an Uninstall entry says its program is in, when that can stand for one program.
QString programFolderOf(const SystemRecords& records,
                        RegistryRoot root,
                        const QString& entry_key,
                        RegistryView view) {
    const auto location = records.value(root, entry_key, view, QStringLiteral("InstallLocation"));
    if (!location.ok()) {
        return {};
    }
    const QString folder = location.value.text().trimmed().remove(QLatin1Char('"'));
    static const QRegularExpression kLocal(QStringLiteral(R"(^[A-Za-z]:\\.+)"));
    // A location that is a shared folder ("C:\Program Files") would make all in it one
    // program's.
    if (!kLocal.match(folder).hasMatch() || !sharedPathNameRefusal(folder, true).isEmpty()) {
        return {};
    }
    return comparableRecordPath(folder);
}

struct UninstallHive {
    RegistryRoot root = RegistryRoot::LocalMachine;
    QString path;
    QString full_prefix;
    RegistryView view = RegistryView::Native;
};

QVector<UninstallHive> uninstallHives(const SystemRecords& records, bool& complete) {
    const QString wow = QStringLiteral(
        "HKLM\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\"
        "CurrentVersion\\Uninstall");
    QVector<UninstallHive> hives = {
        {
            .root = RegistryRoot::LocalMachine,
            .path = kUninstallPath(),
            .full_prefix = QStringLiteral("HKLM\\") + kUninstallPath(),
            .view = RegistryView::Native,
        },
        {
            .root = RegistryRoot::LocalMachine,
            .path = kUninstallPath(),
            .full_prefix = wow,
            .view = RegistryView::Wow32,
        },
        {
            .root = RegistryRoot::CurrentUser,
            .path = kUninstallPath(),
            .full_prefix = QStringLiteral("HKCU\\") + kUninstallPath(),
            .view = RegistryView::Native,
        },
    };
    const auto users = records.subkeys(RegistryRoot::Users, QString(), RegistryView::Native);
    if (!users.ok()) {
        complete = false;
        return hives;
    }
    for (const QString& sid : users.value) {
        if (!sid.endsWith(QStringLiteral("_Classes"), Qt::CaseInsensitive)) {
            const QString path = sid + QLatin1Char('\\') + kUninstallPath();
            hives.append({
                .root = RegistryRoot::Users,
                .path = path,
                .full_prefix = QStringLiteral("HKU\\") + path,
                .view = RegistryView::Native,
            });
        }
    }
    return hives;
}

QStringList readOtherProgramFolders(const SystemRecords& records,
                                    const SharedEvidenceExclusions& exclusions,
                                    bool& complete) {
    QSet<QString> excluded;
    for (const QString& key : exclusions.uninstall_key_paths) {
        excluded.insert(sharedEvidenceRegistryKey(key).section(QLatin1Char('\\'), -1));
    }
    QStringList folders;
    for (const UninstallHive& hive : uninstallHives(records, complete)) {
        const auto entries = records.subkeys(hive.root, hive.path, hive.view);
        if (entries.status == ReadStatus::NotFound) {
            continue;
        }
        if (!entries.ok()) {
            complete = false;
            continue;
        }
        for (const QString& entry : entries.value) {
            if (excluded.contains(entry.toLower())) {
                continue;
            }
            const QString folder = programFolderOf(
                records, hive.root, hive.path + QLatin1Char('\\') + entry, hive.view);
            if (!folder.isEmpty()) {
                folders.append(folder);
            }
        }
    }
    folders.removeDuplicates();
    return folders;
}

}  // namespace

SharedItemEvidence readSharedItemEvidence(const SystemRecords& records,
                                          const SharedEvidenceExclusions& exclusions,
                                          const std::atomic<bool>& stop_requested) {
    SharedItemEvidence evidence;
    InstallerSweep sweep = sweepInstallerRecords(records, exclusions, stop_requested);
    sweep.files.sort();
    sweep.files.removeDuplicates();
    sweep.keys.sort();
    sweep.keys.removeDuplicates();
    evidence.files_of_other_products = sweep.files;
    evidence.keys_of_other_products = sweep.keys;
    evidence.whole_keys_of_other_products = sweep.whole_keys;
    evidence.installer_records_complete = sweep.complete && !stop_requested.load();
    evidence.shared_dlls_complete = readSharedDlls(records, evidence.shared_dll_counts);
    bool programs_complete = true;
    evidence.other_program_folders =
        readOtherProgramFolders(records, exclusions, programs_complete);
    evidence.programs_complete = programs_complete;
    return evidence;
}

}  // namespace sak
