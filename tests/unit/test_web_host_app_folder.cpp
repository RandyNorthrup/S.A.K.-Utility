// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_app_folder.cpp
/// @brief A page session writes nothing outside the app folder (W-D3; label web-runtime, W0).
///
/// The guarantee is the environment: while pages are shown, this process's TEMP and TMP and those
/// of every QtWebEngineProcess it started (read from each child's own environment block) name a
/// folder inside the app folder. Lane L6c's TEMP defense in depth (7f43f409 on l6c-hand) adds the
/// product side at integration; this tree sets both in app_paths::establishSessionTempDirectory.
///
/// The test runs as the application does: TEMP and TMP point at this run's folder under data\temp
/// (app_paths::establishSessionTempDirectory) before Chromium starts. Before the web host prepares,
/// every Qt variable that names a cache file or folder (web_host::clearedQtVariables) is set to a
/// path at the top of %LOCALAPPDATA%, as a technician's environment might; while pages are shown
/// none of them may be set, and nothing may be written there. Then a TRUSTED page and
/// UNTRUSTED content are shown and closed, and before-and-after snapshots must be the same:
/// %APPDATA%, %LOCALAPPDATA% and ProgramData (every entry whose path names QtWebEngine, Chromium,
/// crashpad, Chromium's temporary folders or this program, read four levels deep and in full
/// inside such a folder); kWatchedFolders (driver caches, crash dumps, Qt's application folders
/// in full; the user's own TEMP and TMP and WinINet's folders by their own names only, where a
/// new temporary-looking name counts); the top level of %USERPROFILE% and ProgramData; and the
/// keys under HKCU\Software.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/web_host_loader.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_view.h"
#include "sak/windows11_theme.h"

#include "../support/web_host_page_suite.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <vector>

#include <windows.h>

#include <tlhelp32.h>
#include <winternl.h>

using namespace sak;

namespace {

constexpr int kLoadTimeoutMs = 30'000;
constexpr int kSessionMs = 3000;
constexpr int kAfterCloseMs = 3000;
/// How deep below each root the snapshot reads folders that are neither marked nor watched.
constexpr int kSnapshotDepth = 4;
/// A safety bound, far above what the scoped walk reads; reaching it fails the test.
constexpr qsizetype kMaxScannedEntries = 500'000;

/// The user's own TEMP, before the run's folder replaced it.
QString& userTemp() {
    static QString path;
    return path;
}

/// The user's own TMP, before the run's folder replaced it.
QString& userTmp() {
    static QString path;
    return path;
}

/// How a folder of the snapshot is read.
enum class Reading : std::uint8_t {
    Scoped,      ///< kSnapshotDepth deep from its root; only marked entries count
    TopLevel,    ///< a shared folder: its own names only, never below; a new temporary name counts
    EveryFile,   ///< every level; every file counts, and a folder only when it is new
    Everything,  ///< every level; every entry counts
};

/// A folder the snapshot always reads in full, wherever it is: where a Chromium, Qt or graphics
/// driver write lands when it escapes the app folder. @c folder is below the environment
/// variable's folder; "<org>" and "<app>" are the application's organization and name.
struct WatchedFolder {
    const char* variable;
    const char* folder;
    Reading reading;
};

/// Name prefixes of the temporary files and folders Chromium and Qt make, each with its source: a
/// NEW entry with one of these names in a shared folder (TEMP, TMP, WinINet's) is a write of the
/// session, even though the folder itself is shared with every other program.
constexpr auto kTemporaryNamePrefixes = std::to_array<const char*>({
    "scoped_dir",               // base::ScopedTempDir (Chromium)
    ".org.chromium.Chromium.",  // base::CreateTemporaryFile's name (Chromium)
    "chrome_drag",              // a dragged file's folder (Chromium)
    "chrome_url_fetcher",       // a URL fetcher's response file (Chromium)
    "crashpad",                 // Crashpad's database and its reports (Chromium)
    "qtwebengine",              // QtWebEngine's own folders
    "qt_temp.",                 // QTemporaryFile's default template (Qt)
});

/// The shapes of random temporary names (case ignored): GetTempFileName's "tmp" and up to four
/// hex digits, and its "XXXX.tmp" when Chromium gives no prefix; QTemporaryFile's "<app>.XXXXXX"
/// (this program's name and six letters or digits).
QList<QRegularExpression> temporaryNameShapes() {
    const auto options = QRegularExpression::CaseInsensitiveOption;
    return {QRegularExpression(QStringLiteral("^tmp[0-9a-f]{1,4}\\.tmp$"), options),
            QRegularExpression(QStringLiteral("^[0-9a-f]{1,4}\\.tmp$"), options),
            QRegularExpression(
                QStringLiteral("^%1\\.[a-z0-9]{6}$")
                    .arg(QRegularExpression::escape(QCoreApplication::applicationName())),
                options)};
}

bool isTemporaryName(const QString& name) {
    const QString lower = name.toLower();
    const bool prefixed = std::ranges::any_of(kTemporaryNamePrefixes, [&lower](const char* each) {
        return lower.startsWith(QString::fromLatin1(each).toLower());
    });
    static const QList<QRegularExpression> kShapes = temporaryNameShapes();
    return prefixed || std::ranges::any_of(kShapes, [&name](const QRegularExpression& shape) {
               return shape.match(name).hasMatch();
           });
}

constexpr auto kWatchedFolders = std::to_array<WatchedFolder>({
    // Chromium's temporary folders (scoped_dir*, crashpad's) land in the user's own TEMP or TMP
    // (captured before the run's folder replaced them) or %LOCALAPPDATA%\Temp. Every program
    // writes there, and a PC's TEMP can hold millions of entries: only the folder's own names
    // are read, never what is below them, and a new one named like a temporary counts.
    {.variable = "TEMP", .folder = "", .reading = Reading::TopLevel},
    {.variable = "TMP", .folder = "", .reading = Reading::TopLevel},
    {.variable = "LOCALAPPDATA", .folder = "Temp", .reading = Reading::TopLevel},
    // Qt's default WebEngine profile, its cache and QStandardPaths' application folders:
    // <org>\<app> below LocalAppData and AppData (just <app> when no organization is set, as in
    // this test). Nothing else writes there.
    {.variable = "LOCALAPPDATA", .folder = "<org>", .reading = Reading::Everything},
    {.variable = "LOCALAPPDATA", .folder = "<app>", .reading = Reading::Everything},
    {.variable = "APPDATA", .folder = "<org>", .reading = Reading::Everything},
    {.variable = "APPDATA", .folder = "<app>", .reading = Reading::Everything},
    // A graphics driver's shader caches: written when a GPU process loads the driver, which the
    // software default never does (W-D12). These and the crash folders below are Windows' own: a
    // file in them counts, a folder's changed time does not (WER touched WER\Temp during a
    // session on testpc2 with no report written, 2026-11-23); a crash or a cache leaves files.
    {.variable = "LOCALAPPDATA", .folder = "D3DSCache", .reading = Reading::EveryFile},
    {.variable = "LOCALAPPDATA", .folder = "NVIDIA\\DXCache", .reading = Reading::EveryFile},
    {.variable = "LOCALAPPDATA", .folder = "NVIDIA\\GLCache", .reading = Reading::EveryFile},
    {.variable = "LOCALAPPDATA", .folder = "AMD\\DxCache", .reading = Reading::EveryFile},
    {.variable = "LOCALAPPDATA", .folder = "AMD\\DxcCache", .reading = Reading::EveryFile},
    {.variable = "LOCALAPPDATA", .folder = "Intel\\ShaderCache", .reading = Reading::EveryFile},
    // Windows Error Reporting: a crashed QtWebEngineProcess leaves a dump or a report here.
    {.variable = "LOCALAPPDATA", .folder = "CrashDumps", .reading = Reading::EveryFile},
    {.variable = "ProgramData", .folder = "Microsoft\\Windows\\WER", .reading = Reading::EveryFile},
    // WinINet's cache, cookies and index database: a network stack that is not Chromium's would
    // write here. Windows and its own programs write there all the time: read as TEMP is.
    {.variable = "LOCALAPPDATA",
     .folder = "Microsoft\\Windows\\INetCache",
     .reading = Reading::TopLevel},
    {.variable = "LOCALAPPDATA",
     .folder = "Microsoft\\Windows\\INetCookies",
     .reading = Reading::TopLevel},
    {.variable = "LOCALAPPDATA",
     .folder = "Microsoft\\Windows\\WebCache",
     .reading = Reading::TopLevel},
});

/// What a QtWebEngine write leaves in a path, in lower case: its own folder names, Chromium's
/// temporary folders, and this program's name (QStandardPaths' application folders). Cache and
/// store names Chromium shares with the installed browsers (GPUCache, Local Storage, ...) are not
/// markers: a browser running beside the test writes those in its own folders.
QStringList writeMarkers() {
    return {QStringLiteral("qtwebengine"),
            QStringLiteral("chromium"),
            QStringLiteral("crashpad"),
            QStringLiteral("scoped_dir"),
            QCoreApplication::applicationName().toLower()};
}

/// A folder still to read: its path, how deep below its root, and how it is read.
struct PendingFolder {
    QString path;
    int depth{0};
    Reading reading{Reading::Scoped};
};

bool isMarked(const QString& path, const QStringList& markers) {
    const QString lower = path.toLower();
    return std::ranges::any_of(markers,
                               [&lower](const QString& marker) { return lower.contains(marker); });
}

/// Every entry that counts, with its last write time: each root read kSnapshotDepth levels deep,
/// every marked folder in full, and every folder of kWatchedFolders in full wherever it is. A
/// whole-profile walk passed half a million entries on a well-used profile (testpc2,
/// 2026-11-22) and proved nothing more. Links and junctions are never followed.
struct SnapshotWalk {
    QStringList markers;
    QHash<QString, QDateTime> entries;
    QSet<QString> shared;  ///< temporary-looking names in shared (TopLevel) folders, by path
    QList<PendingFolder> pending;
    QHash<QString, Reading> visited;  ///< each folder read so far (lower case), and how
    qsizetype scanned{0};
};

/// A shared folder's own names, streamed (never all in memory, never below it): only those named
/// like a Chromium or Qt temporary, or marked, are kept. Its size does not count against
/// kMaxScannedEntries: one listing, at any size, is bounded in time and holds only the matches.
void readTopLevel(SnapshotWalk& walk, const QString& folder) {
    QDirIterator names(folder,
                       QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    while (names.hasNext()) {
        names.next();
        const QString name = names.fileName();
        if (isTemporaryName(name) || isMarked(name, walk.markers)) {
            walk.shared.insert(names.filePath());
        }
    }
}

/// Is @p folder still to be read? Each folder is read once, the strongest way any root or watched
/// folder reaches it (on testpc2, 2026-11-23, TEMP reached four ways passed the entry bound).
bool firstVisit(SnapshotWalk& walk, const PendingFolder& folder) {
    const QString key = QDir::cleanPath(QDir::fromNativeSeparators(folder.path)).toLower();
    const auto seen = walk.visited.constFind(key);
    if (seen != walk.visited.cend() && *seen >= folder.reading) {
        return false;
    }
    walk.visited.insert(key, folder.reading);
    return true;
}

/// Records @p entry when it counts under @p reading: with its time, or, a folder of an EveryFile
/// folder, with none (new or not, never its time).
void recordEntry(SnapshotWalk& walk, const QFileInfo& entry, Reading reading) {
    if (reading == Reading::Everything || (reading == Reading::EveryFile && !entry.isDir())) {
        walk.entries.insert(entry.filePath(), entry.lastModified());
    } else if (reading == Reading::EveryFile) {
        walk.entries.insert(entry.filePath(), QDateTime());
    }
}

/// Reads one folder of the walk: records the entries that count, queues the folders to read next.
/// A marked entry, and everything below it, always counts.
void readFolder(SnapshotWalk& walk, const PendingFolder& folder) {
    const auto filters = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
    for (const QFileInfo& entry : QDir(folder.path).entryInfoList(filters)) {
        ++walk.scanned;
        const Reading reading = isMarked(entry.fileName(), walk.markers) ? Reading::Everything
                                                                         : folder.reading;
        recordEntry(walk, entry, reading);
        const bool descend = reading != Reading::Scoped || folder.depth + 1 < kSnapshotDepth;
        if (entry.isDir() && !entry.isSymLink() && !entry.isJunction() && descend) {
            walk.pending.append(
                {.path = entry.filePath(), .depth = folder.depth + 1, .reading = reading});
        }
    }
}

/// The value of @p variable as the user had it: TEMP and TMP from before the run replaced them.
QString userFolder(const char* variable) {
    if (qstrcmp(variable, "TEMP") == 0) {
        return userTemp();
    }
    if (qstrcmp(variable, "TMP") == 0) {
        return userTmp();
    }
    return qEnvironmentVariable(variable);
}

/// kWatchedFolders that exist on this PC, each with how it is read. A row naming "<org>" is left
/// out when no organization is set (it would name the variable's whole folder).
QList<PendingFolder> watchedFolders() {
    QList<PendingFolder> folders;
    const QString organization = QCoreApplication::organizationName();
    for (const WatchedFolder& each : kWatchedFolders) {
        QString below = QString::fromLatin1(each.folder);
        if (below.contains(QLatin1String("<org>")) && organization.isEmpty()) {
            continue;
        }
        below.replace(QLatin1String("<org>"), organization);
        below.replace(QLatin1String("<app>"), QCoreApplication::applicationName());
        const QString base = userFolder(each.variable);
        const QString path = below.isEmpty() ? base : QDir(base).filePath(below);
        if (!base.isEmpty() && QFileInfo(path).isDir()) {
            folders.append({.path = path, .depth = 0, .reading = each.reading});
        }
    }
    return folders;
}

QHash<QString, QDateTime> markedEntries(const QStringList& roots,
                                        QSet<QString>* shared,
                                        bool* bounded) {
    SnapshotWalk walk{.markers = writeMarkers(),
                      .entries = {},
                      .shared = {},
                      .pending = {},
                      .visited = {},
                      .scanned = 0};
    for (const QString& root : roots) {
        walk.pending.append(
            {.path = root,
             .depth = 0,
             .reading = isMarked(root, walk.markers) ? Reading::Everything : Reading::Scoped});
    }
    walk.pending.append(watchedFolders());
    // Watched folders are queued last, so they are read first and a root's scoped walk skips them.
    while (!walk.pending.isEmpty() && walk.scanned < kMaxScannedEntries) {
        const PendingFolder folder = walk.pending.takeLast();
        if (!firstVisit(walk, folder)) {
            continue;
        }
        if (folder.reading == Reading::TopLevel) {
            readTopLevel(walk, folder.path);
        } else {
            readFolder(walk, folder);
        }
    }
    *bounded = walk.scanned < kMaxScannedEntries;
    *shared = walk.shared;
    return walk.entries;
}

QStringList topLevelNames(const QString& folder) {
    return QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                  QDir::NoDotAndDotDot);
}

QStringList userSoftwareKeys() {
    QSettings software(QStringLiteral("HKEY_CURRENT_USER\\Software"), QSettings::NativeFormat);
    return software.childGroups();
}

struct Snapshot {
    QHash<QString, QDateTime> marked;
    QSet<QString> shared;
    QStringList profile_top;
    QStringList program_data_top;
    QStringList software_keys;
    bool bounded{false};
};

Snapshot takeSnapshot() {
    const QString program_data = qEnvironmentVariable("ProgramData");
    Snapshot snapshot;
    // The user's own TEMP and TMP are watched folders (kWatchedFolders), read in full.
    snapshot.marked = markedEntries(
        {qEnvironmentVariable("APPDATA"), qEnvironmentVariable("LOCALAPPDATA"), program_data},
        &snapshot.shared,
        &snapshot.bounded);
    snapshot.profile_top = topLevelNames(qEnvironmentVariable("USERPROFILE"));
    snapshot.program_data_top = topLevelNames(program_data);
    snapshot.software_keys = userSoftwareKeys();
    return snapshot;
}

QStringList added(const QStringList& before, const QStringList& after) {
    QStringList extra;
    for (const QString& name : after) {
        if (!before.contains(name)) {
            extra.append(name);
        }
    }
    return extra;
}

QStringList changedEntries(const Snapshot& before, const Snapshot& after) {
    QStringList changed;
    for (auto it = after.marked.cbegin(); it != after.marked.cend(); ++it) {
        if (!before.marked.contains(it.key()) || before.marked.value(it.key()) != it.value()) {
            changed.append(it.key());
        }
    }
    return changed;
}

class QuietBridge final : public WebHostBridge {
    Q_OBJECT

public:
    using WebHostBridge::WebHostBridge;

protected:
    std::expected<void, QString> validate(const QJsonObject& /*message*/) const override {
        return {};
    }
};

/// Offsets in a 64-bit process: PEB::ProcessParameters, and RTL_USER_PROCESS_PARAMETERS::
/// Environment and ::EnvironmentSize (stable since Windows Vista; winternl.h leaves them out).
constexpr std::size_t kPebProcessParametersOffset = 0x20;
constexpr std::size_t kParametersEnvironmentOffset = 0x80;
constexpr std::size_t kParametersEnvironmentSizeOffset = 0x3F0;
constexpr SIZE_T kMaxEnvironmentBytes = SIZE_T{1} << 20;

template <typename T>
bool readRemote(HANDLE process, const void* address, T* value) {
    SIZE_T read = 0;
    return ReadProcessMemory(process, address, value, sizeof(T), &read) != 0 && read == sizeof(T);
}

/// The environment block of @p process, whose PEB is at @p peb; nullopt when it cannot be read.
std::optional<QStringList> environmentAt(HANDLE process, const char* peb) {
    const char* parameters = nullptr;
    const char* environment = nullptr;
    SIZE_T bytes = 0;
    if (!readRemote(process, peb + kPebProcessParametersOffset, &parameters) ||
        !readRemote(process, parameters + kParametersEnvironmentOffset, &environment) ||
        !readRemote(process, parameters + kParametersEnvironmentSizeOffset, &bytes) || bytes == 0 ||
        bytes > kMaxEnvironmentBytes) {
        return std::nullopt;
    }
    std::vector<wchar_t> block(bytes / sizeof(wchar_t) + 1, L'\0');
    SIZE_T read = 0;
    if (ReadProcessMemory(process, environment, block.data(), bytes, &read) == 0) {
        return std::nullopt;
    }
    return QString::fromWCharArray(block.data(), static_cast<qsizetype>(read / sizeof(wchar_t)))
        .split(QLatin1Char('\0'), Qt::SkipEmptyParts);
}

/// The environment block of process @p pid ("NAME=value" strings), read from its memory; nullopt
/// when it cannot be read.
std::optional<QStringList> environmentOf(DWORD pid) {
    using QueryProcess = NTSTATUS(NTAPI*)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);
    const auto query = reinterpret_cast<QueryProcess>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    if (query == nullptr) {
        return std::nullopt;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (process == nullptr) {
        return std::nullopt;
    }
    std::optional<QStringList> result;
    PROCESS_BASIC_INFORMATION basic{};
    ULONG length = 0;
    if (query(process, ProcessBasicInformation, &basic, sizeof(basic), &length) >= 0 &&
        basic.PebBaseAddress != nullptr) {
        result = environmentAt(
            process, static_cast<const char*>(static_cast<const void*>(basic.PebBaseAddress)));
    }
    CloseHandle(process);
    return result;
}

/// The QtWebEngineProcess children of this process.
QList<DWORD> webEngineChildren() {
    QList<DWORD> children;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return children;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more != 0;
         more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ParentProcessID == GetCurrentProcessId() &&
            QString::fromWCharArray(entry.szExeFile)
                    .compare(QLatin1String("QtWebEngineProcess.exe"), Qt::CaseInsensitive) == 0) {
            children.append(entry.th32ProcessID);
        }
    }
    CloseHandle(snapshot);
    return children;
}

/// The value of @p name in an environment block, or a null string.
QString variableIn(const QStringList& environment, const QString& name) {
    for (const QString& each : environment) {
        if (each.startsWith(name + QLatin1Char('='), Qt::CaseInsensitive)) {
            return each.mid(name.size() + 1);
        }
    }
    return {};
}

/// Is @p path a folder inside the app folder's data root?
bool insideAppFolder(const QString& path) {
    const QString root = QDir::cleanPath(QDir::fromNativeSeparators(app_paths::dataRoot())) +
                         QLatin1Char('/');
    return !path.isEmpty() &&
           QDir::cleanPath(QDir::fromNativeSeparators(path)).startsWith(root, Qt::CaseInsensitive);
}

/// While pages are shown: TEMP and TMP of this process and of every QtWebEngineProcess child
/// whose environment can be read (at least one must be) name folders inside the app folder.
void checkTemporaryFoldersOfTheSession() {
    for (const char* name : {"TEMP", "TMP"}) {
        QVERIFY2(insideAppFolder(qEnvironmentVariable(name)),
                 qPrintable(QStringLiteral("this process's %1 is %2")
                                .arg(QLatin1String(name), qEnvironmentVariable(name))));
    }
    const QList<DWORD> children = webEngineChildren();
    QVERIFY2(!children.isEmpty(), "no QtWebEngineProcess child while pages are shown");
    int read = 0;
    for (const DWORD child : children) {
        const auto environment = environmentOf(child);
        if (!environment) {
            continue;
        }
        ++read;
        for (const char* name : {"TEMP", "TMP"}) {
            const QString value = variableIn(*environment, QLatin1String(name));
            QVERIFY2(insideAppFolder(value),
                     qPrintable(QStringLiteral("QtWebEngineProcess %1's %2 is '%3'")
                                    .arg(child)
                                    .arg(QLatin1String(name), value)));
        }
    }
    QVERIFY2(read > 0,
             qPrintable(QStringLiteral("none of %1 QtWebEngineProcess children could be read")
                            .arg(children.size())));
}

/// Where main() points each inherited Qt cache variable (web_host::clearedQtVariables) before the
/// web host prepares: a file or folder at the top of %LOCALAPPDATA% named after this program,
/// which the snapshot reads (a marked entry), so a write there fails the test as any other would.
QString cacheCanaryPath(const QString& variable) {
    return QDir::toNativeSeparators(qEnvironmentVariable("LOCALAPPDATA") +
                                    QStringLiteral("/test_web_host_app_folder.") +
                                    variable.toLower());
}

/// While pages are shown: none of the Qt variables that name a cache file or folder, which main()
/// set before the web host prepared, is set in this process (prepareBeforeApplication clears
/// them, W-D3; an inherited one would make Qt Quick save its pipeline cache outside the app
/// folder).
void checkCacheVariablesOfTheSession() {
    for (const QString& name : web_host::clearedQtVariables()) {
        QVERIFY2(!qEnvironmentVariableIsSet(qPrintable(name)),
                 qPrintable(QStringLiteral("%1 is still set while pages are shown").arg(name)));
    }
}

/// Shows one TRUSTED page and one UNTRUSTED content side by side, then closes both.
void runPageSession() {
    auto window = std::make_unique<QWidget>();
    auto* layout = new QVBoxLayout(window.get());
    auto* trusted = new WebHostView(WebHostProfile::Trusted, sak::webHostServices(), window.get());
    auto* untrusted =
        new WebHostView(WebHostProfile::Untrusted, sak::webHostServices(), window.get());
    layout->addWidget(trusted);
    layout->addWidget(untrusted);
    window->show();
    QSignalSpy trusted_loaded(trusted, &WebHostView::loadFinished);
    QSignalSpy untrusted_loaded(untrusted, &WebHostView::loadFinished);
    QuietBridge bridge;
    const WebHostBundle bundle{.qrc_prefix = QStringLiteral("/web/test/"),
                               .entry = QStringLiteral("index.html")};
    QVERIFY(trusted->loadBundle(bundle, &bridge).has_value());
    QVERIFY(untrusted
                ->showContent(
                    {.html = QStringLiteral("<p>content</p>"), .images = {}, .plain_text = {}})
                .ok);
    QTRY_COMPARE_WITH_TIMEOUT(trusted_loaded.count(), 1, kLoadTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(untrusted_loaded.count(), 1, kLoadTimeoutMs);
    QTest::qWait(kSessionMs);
    checkTemporaryFoldersOfTheSession();
    checkCacheVariablesOfTheSession();
    window.reset();
    QTest::qWait(kAfterCloseMs);
}

}  // namespace

class WebHostAppFolderTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void pageSession_writesNothingOutsideTheAppFolder();
};

void WebHostAppFolderTest::pageSession_writesNothingOutsideTheAppFolder() {
    QVERIFY(!userTemp().isEmpty());
    QVERIFY(QDir::tempPath() != QDir::fromNativeSeparators(userTemp()));
    const Snapshot before = takeSnapshot();
    QVERIFY2(before.bounded, "the snapshot hit its entry limit; it would miss writes");
    runPageSession();
    if (QTest::currentTestFailed()) {
        return;
    }
    const Snapshot after = takeSnapshot();
    QVERIFY(after.bounded);
    QStringList problems;
    for (const QString& path : changedEntries(before, after)) {
        problems.append(QStringLiteral("written: %1").arg(path));
    }
    for (const QString& path : after.shared) {
        if (!before.shared.contains(path) && isTemporaryName(QFileInfo(path).fileName())) {
            problems.append(QStringLiteral("new temporary entry in a shared folder: %1").arg(path));
        }
    }
    for (const QString& name : added(before.profile_top, after.profile_top)) {
        problems.append(QStringLiteral("new in the user's profile folder: %1").arg(name));
    }
    for (const QString& name : added(before.program_data_top, after.program_data_top)) {
        problems.append(QStringLiteral("new in ProgramData: %1").arg(name));
    }
    for (const QString& name : added(before.software_keys, after.software_keys)) {
        problems.append(QStringLiteral("new key HKCU\\Software\\%1").arg(name));
    }
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
    // webwd in this run's folder, where QtWebEngine's objects are made (W-D7), stays empty.
    const QDir engine_folder(QDir(app_paths::sessionTempDirectory())
                                 .filePath(QLatin1String(web_host::kEngineFolderName)));
    const auto all = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
    QVERIFY2(engine_folder.exists(), qPrintable(engine_folder.path()));
    QVERIFY2(engine_folder.isEmpty(all), qPrintable(engine_folder.entryList(all).join(' ')));
}

int main(int argc, char** argv) {
    userTemp() = qEnvironmentVariable("TEMP");
    userTmp() = qEnvironmentVariable("TMP");
    // As a technician's environment might: every Qt variable that names a cache file or folder,
    // pointed outside the app folder. The run must clear them all (W-D3).
    for (const QString& name : web_host::clearedQtVariables()) {
        qputenv(name.toLatin1().constData(), cacheCanaryPath(name).toLocal8Bit());
    }
    const auto prepared =
        WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    QApplication app(argc, argv);
    // Software rendering, settled and checked (tests/support/web_host_page_suite.h, H4).
    if (const auto software = sak::test::settleSoftwareRendering(); !software) {
        std::fprintf(stderr, "not software rendering: %s\n", qPrintable(software.error()));
        return 1;
    }
    if (!app_paths::initializeDataRoot()) {
        std::fprintf(stderr, "no data folder\n");
        return 1;
    }
    const auto run_temp = app_paths::establishSessionTempDirectory();
    if (!run_temp) {
        std::fprintf(stderr, "no run folder: %s\n", qPrintable(run_temp.error()));
        return 1;
    }
    ui::applyWindows11Theme(app, ui::AppThemeMode::Light);
    WebHostAppFolderTest test;
    const int result = QTest::qExec(&test, argc, argv);
    app_paths::removeSessionTempDirectory();
    // Nothing of QtWebEngine's may keep the run's folder, its own webwd included (W-D7).
    if (QFileInfo::exists(*run_temp)) {
        std::fprintf(stderr, "the run folder outlived the run: %s\n", qPrintable(*run_temp));
        return 1;
    }
    return result;
}

#include "test_web_host_app_folder.moc"
