// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file windows_integration_scan.cpp
/// @brief What ties a program into Windows, found by what each entry points at.
///
/// Ported from WinAppMigrator, MIT, Copyright (c) 2026 Randy Northrup:
/// crates/winappmigrator-core/src/integration_scan.rs (the reverse lookup of COM classes, ProgIDs,
/// type libraries, AppIDs, URL protocols, shell extensions, firewall rules, fonts and ODBC),
/// service_scan.rs (parse_image_path), task_scan.rs (task XML), shortcut_scan.rs (read_lnk). See
/// THIRD_PARTY_LICENSES.md.

#include "sak/windows_integration_scan.h"

#include "sak/leftover_cleanup_guard.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <vector>

#include <windows.h>

namespace sak {

namespace {

constexpr qint64 kMaxTaskXmlBytes = 1024LL * 1024;
constexpr qint64 kMaxShortcutBytes = 1024LL * 1024;
constexpr int kMaxTaskFolderDepth = 16;
constexpr std::uint32_t kDriverTypeMask = 0x00'00'00'0B;  // kernel, file system, recognizer
constexpr qsizetype kUtf16UnitBytes = 2;
constexpr DWORD kExpandBufferChars = 32'768;
constexpr std::size_t kNtPrefixCount = 4;
constexpr std::size_t kIntegrationPhaseCount = 8;
QString kClasses() {
    return QStringLiteral("SOFTWARE\\Classes");
}
QString kServices() {
    return QStringLiteral("SYSTEM\\CurrentControlSet\\Services");
}
QString kFirewallRules() {
    return QStringLiteral(
        "SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\"
        "FirewallPolicy\\FirewallRules");
}
QString kExplorer() {
    return QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion");
}

// -- .lnk layout (MS-SHLLINK) --
constexpr std::uint32_t kLnkHeaderSize = 0x4C;
constexpr qsizetype kLnkFlagsOffset = 0x14;
constexpr std::uint32_t kLnkHasTargetIdList = 0x1;
constexpr std::uint32_t kLnkHasLinkInfo = 0x2;
constexpr qsizetype kLnkIdListSizeField = 2;
constexpr qsizetype kLnkInfoHeaderSizeOffset = 0x04;
constexpr qsizetype kLnkInfoFlagsOffset = 0x08;
constexpr qsizetype kLnkInfoBaseOffset = 0x10;
constexpr qsizetype kLnkInfoSuffixOffset = 0x18;
constexpr qsizetype kLnkInfoUnicodeBaseOffset = 0x1C;
constexpr qsizetype kLnkInfoUnicodeSuffixOffset = 0x20;
constexpr std::uint32_t kLnkInfoUnicodeHeaderSize = 0x24;
constexpr std::uint32_t kLnkInfoHasLocalPath = 0x1;

template <typename T>
std::optional<T> readAt(const QByteArray& data, qsizetype offset) {
    if (offset < 0 || offset + static_cast<qsizetype>(sizeof(T)) > data.size()) {
        return std::nullopt;
    }
    T value{};
    std::memcpy(&value, data.constData() + offset, sizeof(T));
    return value;
}

std::optional<QString> ansiAt(const QByteArray& data, qsizetype offset) {
    if (offset < 0 || offset >= data.size()) {
        return std::nullopt;
    }
    const qsizetype end = data.indexOf('\0', offset);
    if (end < 0) {
        return std::nullopt;
    }
    return QString::fromLatin1(data.mid(offset, end - offset));
}

std::optional<QString> utf16At(const QByteArray& data, qsizetype offset) {
    if (offset < 0 || offset >= data.size()) {
        return std::nullopt;
    }
    QString out;
    for (qsizetype at = offset; at + 1 < data.size(); at += kUtf16UnitBytes) {
        const auto unit = readAt<char16_t>(data, at);
        if (!unit || *unit == u'\0') {
            return out;
        }
        out.append(QChar(*unit));
    }
    return std::nullopt;  // no terminator
}

QString expandVariables(const QString& text) {
    if (!text.contains(QLatin1Char('%'))) {
        return text;
    }
    std::vector<wchar_t> buffer(kExpandBufferChars);
    const DWORD chars = ExpandEnvironmentStringsW(reinterpret_cast<LPCWSTR>(text.utf16()),
                                                  buffer.data(),
                                                  kExpandBufferChars);
    if (chars == 0 || chars > kExpandBufferChars) {
        return text;
    }
    return QString::fromWCharArray(buffer.data(), static_cast<int>(chars) - 1);
}

LeftoverItem makeItem(LeftoverItem::Type type, const QString& path, const QString& description) {
    LeftoverItem item;
    item.type = type;
    item.path = path;
    item.description = description;
    item.risk = type == LeftoverItem::Type::Service ? LeftoverItem::RiskLevel::Risky
                                                    : LeftoverItem::RiskLevel::Review;
    return item;
}

/// Everything one scan reads and finds.
struct Scan {
    Scan(const SystemRecords& records_in,
         const ProgramOwnership& owned_in,
         const std::atomic<bool>& stop_in)
        : records(&records_in), owned(&owned_in), stop(&stop_in) {}
    const SystemRecords* records;
    const ProgramOwnership* owned;
    const std::atomic<bool>* stop;
    QVector<LeftoverItem> items;
    QSet<QString> classes;  ///< the program's COM classes, "{GUID}" upper case
};

QString defaultText(const Scan& scan, RegistryRoot root, const QString& path, RegistryView view) {
    const auto value = scan.records->value(root, path, view, QString());
    return value.ok() ? value.value.text().trimmed() : QString();
}

QString namedText(const Scan& scan, RegistryRoot root, const QString& path, const QString& name) {
    const auto value = scan.records->value(root, path, RegistryView::Native, name);
    return value.ok() ? value.value.text().trimmed() : QString();
}

QStringList subkeysOf(const Scan& scan, RegistryRoot root, const QString& path, RegistryView view) {
    return scan.records->subkeys(root, path, view).value;
}

// -- Services and drivers ------------------------------------------------------------------------

void scanServices(Scan& scan) {
    const QString windows = scan.records->windowsDirectory();
    for (const QString& name :
         subkeysOf(scan, RegistryRoot::LocalMachine, kServices(), RegistryView::Native)) {
        if (scan.stop->load()) {
            return;
        }
        const QString key = kServices() + QLatin1Char('\\') + name;
        const QString image = serviceImageFile(
            namedText(scan, RegistryRoot::LocalMachine, key, QStringLiteral("ImagePath")), windows);
        const QString service_dll = expandVariables(namedText(scan,
                                                              RegistryRoot::LocalMachine,
                                                              key + QStringLiteral("\\Parameters"),
                                                              QStringLiteral("ServiceDll")));
        const QString runs = scan.owned->owns(image) ? image : service_dll;
        if (runs.isEmpty() || !scan.owned->owns(runs)) {
            continue;
        }
        const auto type = scan.records->value(
            RegistryRoot::LocalMachine, key, RegistryView::Native, QStringLiteral("Type"));
        const bool driver = (type.value.dword().value_or(0) & kDriverTypeMask) != 0;
        scan.items.append(makeItem(
            LeftoverItem::Type::Service,
            name,
            QStringLiteral("%1 whose program is the program's own: %2")
                .arg(driver ? QStringLiteral("Driver") : QStringLiteral("Service"), runs)));
    }
}

// -- Scheduled tasks ----------------------------------------------------------------------------

void scanTaskFolder(Scan& scan, const QString& folder, const QString& task_path, int depth) {
    if (depth > kMaxTaskFolderDepth || scan.stop->load()) {
        return;
    }
    for (const QString& name : scan.records->listDirectory(folder).value) {
        const QString path = folder + QLatin1Char('\\') + name;
        const QString task = task_path + QLatin1Char('\\') + name;
        if (scan.records->isDirectory(path)) {
            // Windows' own tasks live under \Microsoft; a program's never do.
            if (depth > 0 || name.compare(QStringLiteral("Microsoft"), Qt::CaseInsensitive) != 0) {
                scanTaskFolder(scan, path, task, depth + 1);
            }
            continue;
        }
        const auto xml = scan.records->readFile(path, kMaxTaskXmlBytes);
        const QStringList commands = xml.ok() ? taskCommands(xml.value) : QStringList();
        const auto ours = std::ranges::find_if(commands, [&scan](const QString& command) {
            return scan.owned->owns(commandProgram(command));
        });
        if (ours != commands.cend()) {
            scan.items.append(
                makeItem(LeftoverItem::Type::ScheduledTask,
                         task,
                         QStringLiteral("Scheduled task that runs the program's own %1")
                             .arg(commandProgram(*ours))));
        }
    }
}

// -- COM ----------------------------------------------------------------------------------------

struct ClassesPlace {
    RegistryRoot root = RegistryRoot::LocalMachine;
    RegistryView view = RegistryView::Native;
    QString key_prefix;  ///< full path of its Classes key as the 64-bit API reaches this view
};

QVector<ClassesPlace> classesPlaces() {
    return {
        {
            .root = RegistryRoot::LocalMachine,
            .view = RegistryView::Native,
            .key_prefix = QStringLiteral("HKLM\\SOFTWARE\\Classes"),
        },
        {
            .root = RegistryRoot::LocalMachine,
            .view = RegistryView::Wow32,
            .key_prefix = QStringLiteral("HKLM\\SOFTWARE\\Classes\\WOW6432Node"),
        },
        {
            .root = RegistryRoot::CurrentUser,
            .view = RegistryView::Native,
            .key_prefix = QStringLiteral("HKCU\\Software\\Classes"),
        },
        {
            .root = RegistryRoot::CurrentUser,
            .view = RegistryView::Wow32,
            .key_prefix = QStringLiteral("HKCU\\Software\\Classes\\WOW6432Node"),
        },
    };
}

/// What a class's servers run: InprocServer32 and LocalServer32.
QStringList classServers(const Scan& scan, const ClassesPlace& place, const QString& class_key) {
    QStringList servers;
    for (const QString& server :
         {QStringLiteral("InprocServer32"), QStringLiteral("LocalServer32")}) {
        const QString command =
            defaultText(scan, place.root, class_key + QLatin1Char('\\') + server, place.view);
        if (!command.isEmpty()) {
            servers.append(commandProgram(command));
        }
    }
    return servers;
}

/// The AppIDs classes name, each with whether every class naming it is the program's.
using AppIdOwners = QHash<QString, bool>;

void scanClasses(Scan& scan, const ClassesPlace& place, AppIdOwners& app_ids) {
    const QString clsid_root = kClasses() + QStringLiteral("\\CLSID");
    const RegistryRoot root = place.root;
    const QString base =
        root == RegistryRoot::CurrentUser ? QStringLiteral("Software\\Classes\\CLSID") : clsid_root;
    for (const QString& clsid : subkeysOf(scan, root, base, place.view)) {
        if (scan.stop->load()) {
            return;
        }
        const QString key = base + QLatin1Char('\\') + clsid;
        const QStringList servers = classServers(scan, place, key);
        // A server that is someone else's makes the class theirs, whatever else mentions the
        // program.
        const bool ours = !servers.isEmpty() &&
                          std::ranges::all_of(servers, [&scan](const QString& server) {
                              return scan.owned->owns(server);
                          });
        const QString app_id = namedText(scan, root, key, QStringLiteral("AppID")).toUpper();
        if (!app_id.isEmpty()) {
            app_ids.insert(app_id, app_ids.value(app_id, true) && ours);
        }
        if (ours) {
            scan.classes.insert(clsid.toUpper());
            scan.items.append(makeItem(
                LeftoverItem::Type::RegistryKey,
                place.key_prefix + QStringLiteral("\\CLSID\\") + clsid,
                QStringLiteral("COM class served by the program's own %1").arg(servers.first())));
        }
    }
}

void scanAppIds(Scan& scan, const AppIdOwners& app_ids) {
    for (auto it = app_ids.cbegin(); it != app_ids.cend(); ++it) {
        if (!it.value()) {
            continue;  // another program's class names it too
        }
        const QString key = kClasses() + QStringLiteral("\\AppID\\") + it.key();
        if (scan.records->subkeys(RegistryRoot::LocalMachine, key, RegistryView::Native).ok()) {
            scan.items.append(
                makeItem(LeftoverItem::Type::RegistryKey,
                         QStringLiteral("HKLM\\") + key,
                         QStringLiteral("COM AppID only the program's own classes name")));
        }
    }
}

void scanTypeLibs(Scan& scan, const ClassesPlace& place) {
    // TypeLib is one key for both views (WOW64 redirects only CLSID, Interface and media keys).
    if (place.root != RegistryRoot::LocalMachine || place.view != RegistryView::Native) {
        return;
    }
    const QString base = kClasses() + QStringLiteral("\\TypeLib");
    for (const QString& library : subkeysOf(scan, place.root, base, place.view)) {
        QStringList files;
        const QString key = base + QLatin1Char('\\') + library;
        for (const QString& version : subkeysOf(scan, place.root, key, place.view)) {
            for (const QString& locale :
                 subkeysOf(scan, place.root, key + QLatin1Char('\\') + version, place.view)) {
                const QString at = key + QLatin1Char('\\') + version + QLatin1Char('\\') + locale;
                for (const QString& platform : subkeysOf(scan, place.root, at, place.view)) {
                    files.append(defaultText(
                        scan, place.root, at + QLatin1Char('\\') + platform, place.view));
                }
            }
        }
        files.removeAll(QString());
        if (!files.isEmpty() && std::ranges::all_of(files, [&scan](const QString& file) {
                return scan.owned->owns(expandVariables(file));
            })) {
            scan.items.append(
                makeItem(LeftoverItem::Type::RegistryKey,
                         place.key_prefix + QStringLiteral("\\TypeLib\\") + library,
                         QStringLiteral("Type library whose files are the program's own")));
        }
    }
}

// -- ProgIDs, URL protocols and verbs
// --------------------------------------------------------------

bool isClassesContainer(const QString& name) {
    static const QSet<QString> kContainers = {
        QStringLiteral("clsid"),
        QStringLiteral("appid"),
        QStringLiteral("typelib"),
        QStringLiteral("interface"),
        QStringLiteral("installer"),
        QStringLiteral("wow6432node"),
        QStringLiteral("*"),
        QStringLiteral("directory"),
        QStringLiteral("folder"),
        QStringLiteral("drive"),
        QStringLiteral("allfilesystemobjects"),
        QStringLiteral("applications"),
        QStringLiteral("systemfileassociations"),
        QStringLiteral("mime"),
        QStringLiteral("exefile"),
        QStringLiteral("lnkfile"),
        QStringLiteral("batfile"),
        QStringLiteral("cmdfile"),
        QStringLiteral("comfile"),
        QStringLiteral("piffile"),
    };
    return name.startsWith(QLatin1Char('.')) || kContainers.contains(name.toLower());
}

/// The item for Classes key @p name when it is the program's: what it opens is the program, or it
/// opens nothing and names one of the program's COM classes.
std::optional<LeftoverItem> progIdItem(const Scan& scan,
                                       const ClassesPlace& place,
                                       const QString& base,
                                       const QString& name) {
    const QString key = base + QLatin1Char('\\') + name;
    const QString opens = commandProgram(
        defaultText(scan, place.root, key + QStringLiteral("\\shell\\open\\command"), place.view));
    const QString clsid =
        defaultText(scan, place.root, key + QStringLiteral("\\CLSID"), place.view).toUpper();
    const bool by_command = !opens.isEmpty() && scan.owned->owns(opens);
    const bool by_class = opens.isEmpty() && !clsid.isEmpty() && scan.classes.contains(clsid);
    if (!by_command && !by_class) {
        return std::nullopt;
    }
    const bool protocol =
        scan.records->value(place.root, key, place.view, QStringLiteral("URL Protocol")).ok();
    QString why = QStringLiteral("ProgID of one of the program's COM classes");
    if (by_command) {
        why = (protocol ? QStringLiteral("URL protocol that opens the program's own %1")
                        : QStringLiteral("File class that opens with the program's own %1"))
                  .arg(opens);
    }
    return makeItem(LeftoverItem::Type::RegistryKey,
                    place.key_prefix + QLatin1Char('\\') + name,
                    why);
}

void scanProgIds(Scan& scan, const ClassesPlace& place) {
    if (place.view != RegistryView::Native) {
        return;  // ProgIDs and protocols are one view on Windows 7 and later
    }
    const QString base =
        place.root == RegistryRoot::CurrentUser ? QStringLiteral("Software\\Classes") : kClasses();
    for (const QString& name : subkeysOf(scan, place.root, base, place.view)) {
        if (scan.stop->load()) {
            return;
        }
        if (isClassesContainer(name)) {
            continue;
        }
        if (std::optional<LeftoverItem> item = progIdItem(scan, place, base, name)) {
            scan.items.append(*item);
        }
    }
}

/// Verbs the program added to Windows' shared classes: "*\shell\<verb>", "Directory\shell\<verb>".
void scanSharedVerbs(Scan& scan, const ClassesPlace& place) {
    if (place.view != RegistryView::Native) {
        return;
    }
    const QString base =
        place.root == RegistryRoot::CurrentUser ? QStringLiteral("Software\\Classes") : kClasses();
    for (const QString& shared : {
             QStringLiteral("*"),
             QStringLiteral("Directory"),
             QStringLiteral("Directory\\Background"),
             QStringLiteral("Folder"),
             QStringLiteral("Drive"),
             QStringLiteral("AllFilesystemObjects"),
         }) {
        const QString shell = base + QLatin1Char('\\') + shared + QStringLiteral("\\shell");
        for (const QString& verb : subkeysOf(scan, place.root, shell, place.view)) {
            const QString runs = commandProgram(
                defaultText(scan,
                            place.root,
                            shell + QLatin1Char('\\') + verb + QStringLiteral("\\command"),
                            place.view));
            if (!runs.isEmpty() && scan.owned->owns(runs)) {
                scan.items.append(makeItem(
                    LeftoverItem::Type::ShellExtension,
                    place.key_prefix + QLatin1Char('\\') + shared + QStringLiteral("\\shell\\") +
                        verb,
                    QStringLiteral("Context menu verb that runs the program's own %1").arg(runs)));
            }
        }
    }
}

// -- Shell extensions -----------------------------------------------------------------------------

void scanShellHandlers(Scan& scan, const ClassesPlace& place) {
    if (place.view != RegistryView::Native || scan.classes.isEmpty()) {
        return;
    }
    const QString base =
        place.root == RegistryRoot::CurrentUser ? QStringLiteral("Software\\Classes") : kClasses();
    static const QStringList kLists = {
        QStringLiteral("*\\shellex\\ContextMenuHandlers"),
        QStringLiteral("*\\shellex\\PropertySheetHandlers"),
        QStringLiteral("Directory\\shellex\\ContextMenuHandlers"),
        QStringLiteral("Directory\\Background\\shellex\\ContextMenuHandlers"),
        QStringLiteral("Directory\\shellex\\DragDropHandlers"),
        QStringLiteral("Folder\\shellex\\ContextMenuHandlers"),
        QStringLiteral("Drive\\shellex\\ContextMenuHandlers"),
        QStringLiteral("AllFilesystemObjects\\shellex\\ContextMenuHandlers"),
    };
    for (const QString& list : kLists) {
        const QString key = base + QLatin1Char('\\') + list;
        for (const QString& handler : subkeysOf(scan, place.root, key, place.view)) {
            const QString named =
                defaultText(scan, place.root, key + QLatin1Char('\\') + handler, place.view);
            const QString clsid = (named.isEmpty() ? handler : named).toUpper();
            if (scan.classes.contains(clsid)) {
                scan.items.append(makeItem(
                    LeftoverItem::Type::ShellExtension,
                    place.key_prefix + QLatin1Char('\\') + list + QLatin1Char('\\') + handler,
                    QStringLiteral("Shell extension handler of the program's own class %1")
                        .arg(clsid)));
            }
        }
    }
}

void scanExplorerRegistrations(Scan& scan) {
    if (scan.classes.isEmpty()) {
        return;
    }
    const QString approved = kExplorer() + QStringLiteral("\\Shell Extensions\\Approved");
    for (const RegistryValue& value :
         scan.records->values(RegistryRoot::LocalMachine, approved, RegistryView::Native).value) {
        if (scan.classes.contains(value.name.toUpper())) {
            LeftoverItem item = makeItem(
                LeftoverItem::Type::RegistryValue,
                QStringLiteral("HKLM\\") + approved,
                QStringLiteral("Approved shell extension entry of the program's own class"));
            item.registryValueName = value.name;
            scan.items.append(item);
        }
    }
    const QString overlays = kExplorer() +
                             QStringLiteral("\\Explorer\\ShellIconOverlayIdentifiers");
    for (const QString& overlay :
         subkeysOf(scan, RegistryRoot::LocalMachine, overlays, RegistryView::Native)) {
        const QString clsid = defaultText(scan,
                                          RegistryRoot::LocalMachine,
                                          overlays + QLatin1Char('\\') + overlay,
                                          RegistryView::Native);
        if (scan.classes.contains(clsid.toUpper())) {
            scan.items.append(
                makeItem(LeftoverItem::Type::ShellExtension,
                         QStringLiteral("HKLM\\") + overlays + QLatin1Char('\\') + overlay,
                         QStringLiteral("Icon overlay of the program's own class")));
        }
    }
}

void scanCom(Scan& scan) {
    AppIdOwners app_ids;
    const QVector<ClassesPlace> places = classesPlaces();
    for (const ClassesPlace& place : places) {
        scanClasses(scan, place, app_ids);
    }
    scanAppIds(scan, app_ids);
    for (const ClassesPlace& place : places) {
        scanTypeLibs(scan, place);
        scanProgIds(scan, place);
        scanSharedVerbs(scan, place);
        scanShellHandlers(scan, place);
    }
    scanExplorerRegistrations(scan);
}

// -- Firewall, fonts, ODBC, Run values
// -------------------------------------------------------------

void scanFirewall(Scan& scan) {
    for (const RegistryValue& rule :
         scan.records->values(RegistryRoot::LocalMachine, kFirewallRules(), RegistryView::Native)
             .value) {
        const QString definition = rule.text();
        const QString program =
            expandVariables(firewallRuleField(definition, QStringLiteral("App")));
        const QString name = firewallRuleField(definition, QStringLiteral("Name"));
        if (program.isEmpty() || name.isEmpty() || !scan.owned->owns(program)) {
            continue;
        }
        LeftoverItem item =
            makeItem(LeftoverItem::Type::FirewallRule,
                     name,
                     QStringLiteral("Firewall rule for the program's own %1").arg(program));
        item.firewallDirection = firewallRuleField(definition, QStringLiteral("Dir")).toLower();
        item.firewallProgram = program;
        scan.items.append(item);
    }
}

void scanFonts(Scan& scan) {
    for (const RegistryRoot root : {RegistryRoot::LocalMachine, RegistryRoot::CurrentUser}) {
        const QString fonts =
            QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");
        for (const RegistryValue& value :
             scan.records->values(root, fonts, RegistryView::Native).value) {
            // A font in Windows' own folder is registered by its bare name, and stays.
            if (scan.owned->owns(expandVariables(value.text()))) {
                LeftoverItem item =
                    makeItem(LeftoverItem::Type::RegistryValue,
                             registryRootName(root) + QLatin1Char('\\') + fonts,
                             QStringLiteral("Font registered from the program's own folder"));
                item.registryValueName = value.name;
                scan.items.append(item);
            }
        }
    }
}

/// ODBC drivers (ODBCINST.INI) or data sources (ODBC.INI) whose files are the program's, with
/// their line in the list Windows keeps of them.
void scanOdbcSection(Scan& scan,
                     const QString& section,
                     const QString& list_name,
                     RegistryView view) {
    const QString base = QStringLiteral("SOFTWARE\\ODBC\\") + section;
    const QString prefix = view == RegistryView::Wow32
                               ? QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node\\ODBC\\")
                               : QStringLiteral("HKLM\\SOFTWARE\\ODBC\\");
    for (const QString& entry : subkeysOf(scan, RegistryRoot::LocalMachine, base, view)) {
        if (entry.compare(list_name, Qt::CaseInsensitive) == 0 ||
            entry.startsWith(QStringLiteral("ODBC "))) {
            continue;
        }
        const QString key = base + QLatin1Char('\\') + entry;
        const auto values = scan.records->values(RegistryRoot::LocalMachine, key, view).value;
        const bool ours = std::ranges::any_of(values, [&scan](const RegistryValue& value) {
            const QString field = value.name.toLower();
            return (field == QLatin1String("driver") || field == QLatin1String("setup")) &&
                   scan.owned->owns(expandVariables(value.text()));
        });
        if (!ours) {
            continue;
        }
        scan.items.append(
            makeItem(LeftoverItem::Type::RegistryKey,
                     prefix + section + QLatin1Char('\\') + entry,
                     QStringLiteral("ODBC %1 whose files are the program's own").arg(section)));
        LeftoverItem listed = makeItem(LeftoverItem::Type::RegistryValue,
                                       prefix + section + QLatin1Char('\\') + list_name,
                                       QStringLiteral("Its line in the ODBC list"));
        listed.registryValueName = entry;
        scan.items.append(listed);
    }
}

void scanOdbc(Scan& scan) {
    for (const RegistryView view : {RegistryView::Native, RegistryView::Wow32}) {
        scanOdbcSection(scan, QStringLiteral("ODBCINST.INI"), QStringLiteral("ODBC Drivers"), view);
        scanOdbcSection(
            scan, QStringLiteral("ODBC.INI"), QStringLiteral("ODBC Data Sources"), view);
    }
}

void scanRunValues(Scan& scan) {
    struct Place {
        RegistryRoot root = RegistryRoot::LocalMachine;
        RegistryView view = RegistryView::Native;
        QString prefix;
    };
    const QVector<Place> places = {
        {
            .root = RegistryRoot::LocalMachine,
            .view = RegistryView::Native,
            .prefix = QStringLiteral("HKLM\\SOFTWARE"),
        },
        {
            .root = RegistryRoot::LocalMachine,
            .view = RegistryView::Wow32,
            .prefix = QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node"),
        },
        {
            .root = RegistryRoot::CurrentUser,
            .view = RegistryView::Native,
            .prefix = QStringLiteral("HKCU\\Software"),
        },
    };
    for (const Place& place : places) {
        for (const QString& run : {QStringLiteral("Run"), QStringLiteral("RunOnce")}) {
            const QString key = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\") +
                                run;
            for (const RegistryValue& value :
                 scan.records->values(place.root, key, place.view).value) {
                const QString program = commandProgram(value.text());
                if (!program.isEmpty() && scan.owned->owns(program)) {
                    LeftoverItem item = makeItem(
                        LeftoverItem::Type::StartupEntry,
                        place.prefix + QStringLiteral("\\Microsoft\\Windows\\CurrentVersion\\") +
                            run,
                        QStringLiteral("Starts the program's own %1 at sign-in").arg(program));
                    item.registryValueName = value.name;
                    scan.items.append(item);
                }
            }
        }
    }
}

// -- Shortcuts
// --------------------------------------------------------------------------------------

void scanShortcutFolder(Scan& scan, const QString& folder, LeftoverItem::Type type, int depth) {
    if (folder.isEmpty() || depth > 1) {
        return;
    }
    for (const QString& name : scan.records->listDirectory(folder).value) {
        const QString path = folder + QLatin1Char('\\') + name;
        if (scan.records->isDirectory(path)) {
            scanShortcutFolder(scan, path, type, depth + 1);
            continue;
        }
        if (!name.endsWith(QStringLiteral(".lnk"), Qt::CaseInsensitive)) {
            continue;
        }
        const auto data = scan.records->readFile(path, kMaxShortcutBytes);
        const std::optional<QString> target = data.ok() ? lnkTargetPath(data.value) : std::nullopt;
        if (target && scan.owned->owns(*target)) {
            scan.items.append(makeItem(
                type, path, QStringLiteral("Shortcut to the program's own %1").arg(*target)));
        }
    }
}

void scanShortcuts(Scan& scan) {
    const QString program_data = qEnvironmentVariable("ProgramData");
    const QString start_menu = program_data +
                               QStringLiteral("\\Microsoft\\Windows\\Start Menu\\Programs");
    if (!program_data.isEmpty()) {
        // The all-users Startup folder: whatever starts the program for every account.
        scanShortcutFolder(
            scan, start_menu + QStringLiteral("\\Startup"), LeftoverItem::Type::StartupEntry, 1);
        scanShortcutFolder(scan, start_menu, LeftoverItem::Type::File, 0);
    }
    const QString public_folder = qEnvironmentVariable("PUBLIC");
    if (!public_folder.isEmpty()) {
        scanShortcutFolder(
            scan, public_folder + QStringLiteral("\\Desktop"), LeftoverItem::Type::File, 1);
    }
}

}  // namespace

// -- Public pure readers --------------------------------------------------------------------------

bool ProgramOwnership::owns(const QString& path) const {
    if (path.trimmed().isEmpty()) {
        return false;
    }
    const QString comparable = comparableRecordPath(path);
    return files.contains(comparable) ||
           std::ranges::any_of(folders, [&comparable](const QString& folder) {
               return recordPathIsWithin(comparable, folder);
           });
}

ProgramOwnership ProgramOwnership::of(const QStringList& folders, const QStringList& files) {
    ProgramOwnership out;
    for (const QString& folder : folders) {
        const QString comparable = comparableRecordPath(folder);
        if (!comparable.isEmpty() && sharedPathNameRefusal(folder, true).isEmpty() &&
            !out.folders.contains(comparable)) {
            out.folders.append(comparable);
        }
    }
    for (const QString& file : files) {
        if (sharedPathNameRefusal(file, false).isEmpty()) {
            out.files.append(comparableRecordPath(file));
        }
    }
    return out;
}

QString serviceImageFile(const QString& image_path, const QString& windows_directory) {
    QString path = commandProgram(image_path.trimmed());
    static const std::array<QString, kNtPrefixCount> kNtPrefixes = {
        QStringLiteral("\\??\\"),
        QStringLiteral("\\\\?\\"),
        QStringLiteral("\\DosDevices\\"),
        QStringLiteral("\\GLOBAL??\\"),
    };
    for (const QString& prefix : kNtPrefixes) {
        if (path.startsWith(prefix, Qt::CaseInsensitive)) {
            path = path.mid(prefix.size());
            break;
        }
    }
    if (path.startsWith(QStringLiteral("\\SystemRoot\\"), Qt::CaseInsensitive)) {
        return windows_directory + path.mid(QStringLiteral("\\SystemRoot").size());
    }
    static const QRegularExpression kAbsolute(QStringLiteral(R"(^[A-Za-z]:\\)"));
    if (!path.isEmpty() && !kAbsolute.match(path).hasMatch() &&
        !path.startsWith(QLatin1Char('\\'))) {
        return windows_directory + QLatin1Char('\\') + path;  // "system32\drivers\x.sys"
    }
    return path;
}

QString commandProgram(const QString& command_line) {
    const QString command = expandVariables(command_line.trimmed());
    QString program;
    QString rest;
    if (command.startsWith(QLatin1Char('"'))) {
        const qsizetype close = command.indexOf(QLatin1Char('"'), 1);
        program = close < 0 ? command.mid(1) : command.mid(1, close - 1);
        rest = close < 0 ? QString() : command.mid(close + 1).trimmed();
    } else {
        static const QRegularExpression kEnd(QStringLiteral(
                                                 R"(\.(exe|dll|com|bat|cmd|sys)(?=\s|,|$))"),
                                             QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch end = kEnd.match(command);
        program = end.hasMatch() ? command.left(end.capturedEnd())
                                 : command.section(QLatin1Char(' '), 0, 0);
        rest = end.hasMatch() ? command.mid(end.capturedEnd()).trimmed() : QString();
    }
    // rundll32 is Windows'; what runs is the DLL it is handed.
    if (program.endsWith(QStringLiteral("rundll32.exe"), Qt::CaseInsensitive) && !rest.isEmpty()) {
        return commandProgram(rest.section(QLatin1Char(','), 0, 0));
    }
    return program.trimmed();
}

namespace {

/// A task file's text: UTF-16 (with or without a byte-order mark, as the Task Scheduler writes it)
/// or UTF-8, without the XML declaration, which would name the encoding of bytes no longer here.
QString taskText(const QByteArray& xml) {
    const bool utf16_bom = xml.startsWith("\xFF\xFE");
    const bool utf16_bare = xml.size() > 1 && xml.at(1) == '\0';
    QString text;
    if (utf16_bom || utf16_bare) {
        const qsizetype skip = utf16_bom ? 1 : 0;
        text = QString::fromUtf16(reinterpret_cast<const char16_t*>(xml.constData()) + skip,
                                  (xml.size() / kUtf16UnitBytes) - skip);
    } else {
        text = QString::fromUtf8(xml);
    }
    static const QRegularExpression kDeclaration(QStringLiteral(R"(^\s*<\?xml[^>]*\?>)"));
    text.remove(kDeclaration);
    return text;
}

}  // namespace

QStringList taskCommands(const QByteArray& xml) {
    QXmlStreamReader reader(taskText(xml));
    QStringList commands;
    bool in_exec = false;
    while (!reader.atEnd()) {
        reader.readNext();
        const bool is_exec = reader.name() == QLatin1String("Exec");
        if (is_exec) {
            in_exec = reader.isStartElement();
        } else if (in_exec && reader.isStartElement() &&
                   reader.name() == QLatin1String("Command")) {
            commands.append(reader.readElementText().trimmed());
        }
    }
    return reader.hasError() ? QStringList() : commands;
}

namespace {

/// The LinkInfo section of a .lnk, after its header and any shell item list, or nothing.
std::optional<QByteArray> lnkLinkInfo(const QByteArray& data) {
    if (readAt<std::uint32_t>(data, 0) != kLnkHeaderSize) {
        return std::nullopt;
    }
    const std::uint32_t flags = readAt<std::uint32_t>(data, kLnkFlagsOffset).value_or(0);
    qsizetype offset = kLnkHeaderSize;
    if ((flags & kLnkHasTargetIdList) != 0) {
        const auto list_size = readAt<std::uint16_t>(data, offset);
        if (!list_size) {
            return std::nullopt;
        }
        offset += kLnkIdListSizeField + *list_size;
    }
    if ((flags & kLnkHasLinkInfo) == 0 || offset >= data.size()) {
        return std::nullopt;
    }
    return data.mid(offset);
}

/// LinkInfo's local base path and suffix, read as Unicode when the header carries them.
std::optional<QString> unicodeLocalPath(const QByteArray& info) {
    const std::uint32_t header = readAt<std::uint32_t>(info, kLnkInfoHeaderSizeOffset).value_or(0);
    if (header < kLnkInfoUnicodeHeaderSize) {
        return std::nullopt;
    }
    const auto base = utf16At(info,
                              readAt<std::uint32_t>(info, kLnkInfoUnicodeBaseOffset).value_or(0));
    if (!base || base->isEmpty()) {
        return std::nullopt;
    }
    const auto suffix =
        utf16At(info, readAt<std::uint32_t>(info, kLnkInfoUnicodeSuffixOffset).value_or(0));
    return *base + suffix.value_or(QString());
}

}  // namespace

std::optional<QString> lnkTargetPath(const QByteArray& data) {
    const std::optional<QByteArray> info = lnkLinkInfo(data);
    if (!info || (readAt<std::uint32_t>(*info, kLnkInfoFlagsOffset).value_or(0) &
                  kLnkInfoHasLocalPath) == 0) {
        return std::nullopt;
    }
    if (std::optional<QString> unicode = unicodeLocalPath(*info)) {
        return unicode;
    }
    const auto base = ansiAt(*info, readAt<std::uint32_t>(*info, kLnkInfoBaseOffset).value_or(0));
    if (!base || base->isEmpty()) {
        return std::nullopt;
    }
    const auto suffix = ansiAt(*info,
                               readAt<std::uint32_t>(*info, kLnkInfoSuffixOffset).value_or(0));
    return *base + suffix.value_or(QString());
}

QString firewallRuleField(const QString& definition, const QString& field) {
    for (const QString& part : definition.split(QLatin1Char('|'))) {
        if (part.startsWith(field + QLatin1Char('='), Qt::CaseInsensitive)) {
            return part.mid(field.size() + 1);
        }
    }
    return {};
}

namespace {

/// The records the scan reads, passed through, noting the first read that failed: the scan's
/// readers treat a failed read as nothing there, which is right for what they find and wrong for
/// what they report, so the gap is told apart here.
class GapNotingRecords final : public SystemRecords {
public:
    explicit GapNotingRecords(const SystemRecords& inner) : m_inner(inner) {}
    ~GapNotingRecords() override = default;
    GapNotingRecords(const GapNotingRecords&) = delete;
    GapNotingRecords& operator=(const GapNotingRecords&) = delete;
    GapNotingRecords(GapNotingRecords&&) = delete;
    GapNotingRecords& operator=(GapNotingRecords&&) = delete;

    RecordRead<QStringList> subkeys(RegistryRoot root,
                                    const QString& path,
                                    RegistryView view) const override {
        return noted(m_inner.subkeys(root, path, view), root, path);
    }
    RecordRead<QVector<RegistryValue>> values(RegistryRoot root,
                                              const QString& path,
                                              RegistryView view) const override {
        return noted(m_inner.values(root, path, view), root, path);
    }
    RecordRead<RegistryValue> value(RegistryRoot root,
                                    const QString& path,
                                    RegistryView view,
                                    const QString& name) const override {
        return noted(m_inner.value(root, path, view, name), root, path);
    }
    bool isFile(const QString& path) const override { return m_inner.isFile(path); }
    bool isDirectory(const QString& path) const override { return m_inner.isDirectory(path); }
    RecordRead<QStringList> listDirectory(const QString& path) const override {
        return notedPath(m_inner.listDirectory(path), path);
    }
    RecordRead<QByteArray> readFile(const QString& path, qint64 max_bytes) const override {
        return notedPath(m_inner.readFile(path, max_bytes), path);
    }
    QString windowsDirectory() const override { return m_inner.windowsDirectory(); }
    bool onlyAdministratorsCanChange(const QString& path) const override {
        return m_inner.onlyAdministratorsCanChange(path);
    }
    QString currentUserSid() const override { return m_inner.currentUserSid(); }
    // The scan only reads.
    bool createKey(RegistryRoot /*root*/, const QString& /*path*/, RegistryView /*view*/) override {
        return false;
    }
    bool setValue(RegistryRoot /*root*/,
                  const QString& /*path*/,
                  RegistryView /*view*/,
                  const RegistryValue& /*value*/) override {
        return false;
    }

    [[nodiscard]] const IntegrationReadGaps& gaps() const { return m_gaps; }

private:
    template <typename T>
    RecordRead<T> noted(RecordRead<T> read, RegistryRoot root, const QString& path) const {
        if (read.status == ReadStatus::Failed) {
            note(registryRootName(root) + QLatin1Char('\\') + path);
        }
        return read;
    }
    template <typename T>
    RecordRead<T> notedPath(RecordRead<T> read, const QString& path) const {
        if (read.status == ReadStatus::Failed) {
            note(path);
        }
        return read;
    }
    void note(const QString& what) const {
        if (m_gaps.complete) {
            m_gaps.complete = false;
            m_gaps.first_failure = what;
        }
    }

    const SystemRecords& m_inner;
    mutable IntegrationReadGaps m_gaps;
};

QVector<LeftoverItem> scanIntegrationPhases(const SystemRecords& records,
                                            const ProgramOwnership& owned,
                                            const std::atomic<bool>& stop_requested) {
    Scan scan(records, owned, stop_requested);
    const std::array<std::function<void(Scan&)>, kIntegrationPhaseCount> phases = {
        scanServices,
        [](Scan& s) {
            scanTaskFolder(s,
                           s.records->windowsDirectory() + QStringLiteral("\\System32\\Tasks"),
                           QString(),
                           0);
        },
        scanCom,
        scanFirewall,
        scanFonts,
        scanOdbc,
        scanRunValues,
        scanShortcuts,
    };
    for (const auto& phase : phases) {
        if (stop_requested.load()) {
            break;
        }
        phase(scan);
    }
    return scan.items;
}

}  // namespace

QVector<LeftoverItem> scanWindowsIntegration(const SystemRecords& records,
                                             const ProgramOwnership& owned,
                                             const std::atomic<bool>& stop_requested,
                                             IntegrationReadGaps* gaps) {
    if (owned.isEmpty()) {
        return {};  // nothing is the program's to point at
    }
    const GapNotingRecords noting(records);
    QVector<LeftoverItem> items = scanIntegrationPhases(noting, owned, stop_requested);
    if (gaps != nullptr) {
        *gaps = noting.gaps();
    }
    return items;
}


}  // namespace sak
