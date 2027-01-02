// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/app_data_sources.h"

#include "sak/active_connections_monitor.h"
#include "sak/backup_destination_guard.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <array>
#include <span>

#include <windows.h>

namespace sak {

namespace {

struct CommonSource {
    const char* name{};
    const char* category{};
    const char* relative_path{};
    std::span<const char* const> processes{};
    bool selected{true};
    std::span<const char* const> include_files{};
    std::span<const char* const> exclude_files{};
};

constexpr std::array kChrome{"chrome.exe"};
constexpr std::array kFirefox{"firefox.exe"};
constexpr std::array kEdge{"msedge.exe"};
constexpr std::array kBrave{"brave.exe"};
constexpr std::array kOpera{"opera.exe"};
constexpr std::array kVivaldi{"vivaldi.exe"};
constexpr std::array kThunderbird{"thunderbird.exe"};
constexpr std::array kOutlook{"outlook.exe", "olk.exe"};
constexpr std::array kVsCode{"code.exe"};
constexpr std::array kSublime{"sublime_text.exe"};
constexpr std::array kNotepadPlus{"notepad++.exe"};
constexpr std::array kDiscord{"discord.exe"};
constexpr std::array kTelegram{"telegram.exe"};
constexpr std::array kSignal{"signal.exe"};
constexpr std::array kSlack{"slack.exe"};
constexpr std::array kSteam{"steam.exe"};
constexpr std::array kEpic{"epicgameslauncher.exe"};
constexpr std::array kOneNote{"onenote.exe"};
constexpr std::array kStickyNotes{"microsoft.notes.exe"};
constexpr std::array kSpotify{"spotify.exe"};
constexpr std::array kVlc{"vlc.exe"};
constexpr std::array kObs{"obs64.exe"};
constexpr std::array kWinScp{"winscp.exe"};
constexpr std::array kFileZilla{"filezilla.exe"};
constexpr std::array kTerminal{"windowsterminal.exe"};

constexpr std::array kPstFiles{"*.pst"};

// Firefox and Thunderbird keep profiles.ini beside their Profiles folder. It names which profile to
// open, so the parent folder is the source: a restored Profiles folder without it would sit unused
// while the program opened a new, empty profile.
constexpr std::array kCommonSources = std::to_array<CommonSource>({
    {
        .name = "Chrome Profiles",
        .category = "Browsers",
        .relative_path = "AppData/Local/Google/Chrome/User Data",
        .processes = kChrome,
    },
    {
        .name = "Firefox Profiles",
        .category = "Browsers",
        .relative_path = "AppData/Roaming/Mozilla/Firefox",
        .processes = kFirefox,
    },
    {
        .name = "Edge Profiles",
        .category = "Browsers",
        .relative_path = "AppData/Local/Microsoft/Edge/User Data",
        .processes = kEdge,
    },
    {
        .name = "Brave Profiles",
        .category = "Browsers",
        .relative_path = "AppData/Local/BraveSoftware/Brave-Browser/User Data",
        .processes = kBrave,
    },
    {
        .name = "Opera Profiles",
        .category = "Browsers",
        .relative_path = "AppData/Roaming/Opera Software/Opera Stable",
        .processes = kOpera,
    },
    {
        .name = "Vivaldi Profiles",
        .category = "Browsers",
        .relative_path = "AppData/Local/Vivaldi/User Data",
        .processes = kVivaldi,
    },

    {
        .name = "Thunderbird Profiles",
        .category = "Email",
        .relative_path = "AppData/Roaming/Thunderbird",
        .processes = kThunderbird,
    },
    // One folder, two very different things. Older Outlook keeps PST archives here, and one may be
    // the only copy of a customer's mail. An OST or NST is a copy of what the server still has,
    // tied to this Outlook profile, and can run to tens of gigabytes: worth having only if someone
    // asks.
    {
        .name = "Outlook Archives (PST)",
        .category = "Email",
        .relative_path = "AppData/Local/Microsoft/Outlook",
        .processes = kOutlook,
        .selected = true,
        .include_files = kPstFiles,
        .exclude_files = {},
    },
    {
        .name = "Outlook Cache (OST)",
        .category = "Email",
        .relative_path = "AppData/Local/Microsoft/Outlook",
        .processes = kOutlook,
        .selected = false,
        .include_files = {},
        .exclude_files = kPstFiles,
    },
    {
        .name = "Outlook Signatures",
        .category = "Email",
        .relative_path = "AppData/Roaming/Microsoft/Signatures",
        .processes = kOutlook,
    },

    {
        .name = "VS Code Settings",
        .category = "Development",
        .relative_path = "AppData/Roaming/Code/User",
        .processes = kVsCode,
    },
    {
        .name = "VS Code Extensions",
        .category = "Development",
        .relative_path = ".vscode/extensions",
        .processes = kVsCode,
    },
    {
        .name = "JetBrains Settings",
        .category = "Development",
        .relative_path = "AppData/Roaming/JetBrains",
        .processes = {},
    },
    {
        .name = "Sublime Text Settings",
        .category = "Development",
        .relative_path = "AppData/Roaming/Sublime Text 3",
        .processes = kSublime,
    },
    {
        .name = "Notepad++ Settings",
        .category = "Development",
        .relative_path = "AppData/Roaming/Notepad++",
        .processes = kNotepadPlus,
    },

    {
        .name = "Discord Data",
        .category = "Communication",
        .relative_path = "AppData/Roaming/discord",
        .processes = kDiscord,
    },
    {
        .name = "Telegram Data",
        .category = "Communication",
        .relative_path = "AppData/Roaming/Telegram Desktop",
        .processes = kTelegram,
    },
    {
        .name = "Signal Data",
        .category = "Communication",
        .relative_path = "AppData/Roaming/Signal",
        .processes = kSignal,
    },
    {
        .name = "Slack Data",
        .category = "Communication",
        .relative_path = "AppData/Roaming/Slack",
        .processes = kSlack,
    },

    {
        .name = "Steam Config",
        .category = "Gaming",
        .relative_path = "AppData/Local/Steam",
        .processes = kSteam,
    },
    {
        .name = "Epic Games Settings",
        .category = "Gaming",
        .relative_path = "AppData/Local/EpicGamesLauncher",
        .processes = kEpic,
    },
    {
        .name = "Minecraft Data",
        .category = "Gaming",
        .relative_path = "AppData/Roaming/.minecraft",
        .processes = {},
    },

    {
        .name = "OneNote Cache",
        .category = "Productivity",
        .relative_path = "AppData/Local/Microsoft/OneNote",
        .processes = kOneNote,
    },
    {
        .name = "Sticky Notes",
        .category = "Productivity",
        .relative_path =
            "AppData/Local/Packages/Microsoft.MicrosoftStickyNotes_8wekyb3d8bbwe/LocalState",
        .processes = kStickyNotes,
    },

    {
        .name = "Spotify Data",
        .category = "Media",
        .relative_path = "AppData/Roaming/Spotify",
        .processes = kSpotify,
    },
    {
        .name = "VLC Settings",
        .category = "Media",
        .relative_path = "AppData/Roaming/vlc",
        .processes = kVlc,
    },
    {
        .name = "OBS Studio",
        .category = "Media",
        .relative_path = "AppData/Roaming/obs-studio",
        .processes = kObs,
    },

    {
        .name = "PuTTY Sessions",
        .category = "Utilities",
        .relative_path = "AppData/Roaming/PuTTY",
        .processes = {},
    },
    {
        .name = "WinSCP Settings",
        .category = "Utilities",
        .relative_path = "AppData/Roaming/WinSCP",
        .processes = kWinScp,
    },
    {
        .name = "FileZilla Settings",
        .category = "Utilities",
        .relative_path = "AppData/Roaming/FileZilla",
        .processes = kFileZilla,
    },
    {
        .name = "PowerShell Profile",
        .category = "Utilities",
        .relative_path = "Documents/PowerShell",
        .processes = {},
    },
    {
        .name = "Windows Terminal Settings",
        .category = "Utilities",
        .relative_path =
            "AppData/Local/Packages/Microsoft.WindowsTerminal_8wekyb3d8bbwe/LocalState",
        .processes = kTerminal,
    },

    {
        .name = "SSH Keys",
        .category = "System",
        .relative_path = ".ssh",
        .processes = {},
        .selected = false,
    },
    {.name = "Git Config", .category = "System", .relative_path = ".gitconfig", .processes = {}},
    {
        .name = "npm Config",
        .category = "System",
        .relative_path = "AppData/Roaming/npm",
        .processes = {},
    },
    {
        .name = "pip Config",
        .category = "System",
        .relative_path = "AppData/Roaming/pip",
        .processes = {},
    },
});

}  // namespace

QVector<AppDataSourceInfo> commonAppDataSources() {
    const auto to_list = [](std::span<const char* const> names) {
        QStringList list;
        for (const char* name : names) {
            list.append(QString::fromLatin1(name));
        }
        return list;
    };
    QVector<AppDataSourceInfo> sources;
    sources.reserve(static_cast<qsizetype>(kCommonSources.size()));
    for (const CommonSource& common : kCommonSources) {
        AppDataSourceInfo info;
        info.name = QString::fromLatin1(common.name);
        info.category = QString::fromLatin1(common.category);
        info.relative_path = QString::fromLatin1(common.relative_path);
        info.selected = common.selected;
        info.include_patterns = to_list(common.include_files);
        info.exclude_patterns = to_list(common.exclude_files);
        sources.append(info);
    }
    return sources;
}

bool appDataPatternsTakeFile(const QString& file_name,
                             const QStringList& include_patterns,
                             const QStringList& exclude_patterns) {
    if (!include_patterns.isEmpty() && !QDir::match(include_patterns, file_name)) {
        return false;
    }
    return exclude_patterns.isEmpty() || !QDir::match(exclude_patterns, file_name);
}

bool backupFolderTakesFile(const FolderSelection& folder, const QString& file_name) {
    return folder.type != FolderType::ApplicationData ||
           appDataPatternsTakeFile(file_name, folder.include_patterns, folder.exclude_patterns);
}

QStringList appDataSourceProcessNames(const QString& relative_path) {
    QStringList names;
    for (const CommonSource& common : kCommonSources) {
        if (relative_path.compare(QLatin1String(common.relative_path), Qt::CaseInsensitive) != 0) {
            continue;
        }
        for (const char* process : common.processes) {
            names.append(QString::fromLatin1(process));
        }
    }
    names.removeDuplicates();  // Two rows can share a path, and so a program.
    return names;
}

QStringList runningProcessNames() {
    QSet<QString> names;
    const auto snapshot = ActiveConnectionsMonitor::snapshotProcessNames();
    for (const QString& name : snapshot) {
        names.insert(name.toLower());
    }
    return {names.cbegin(), names.cend()};
}

namespace {
struct ProgramName {
    const char* exe{};
    const char* name{};
};

// The program a person closes, for each executable a source names.
constexpr auto kProgramNames = std::to_array<ProgramName>({
    {.exe = "chrome.exe", .name = "Google Chrome"},
    {.exe = "firefox.exe", .name = "Mozilla Firefox"},
    {.exe = "msedge.exe", .name = "Microsoft Edge"},
    {.exe = "brave.exe", .name = "Brave"},
    {.exe = "opera.exe", .name = "Opera"},
    {.exe = "vivaldi.exe", .name = "Vivaldi"},
    {.exe = "thunderbird.exe", .name = "Thunderbird"},
    {.exe = "outlook.exe", .name = "Microsoft Outlook"},
    {.exe = "olk.exe", .name = "the new Outlook"},
    {.exe = "code.exe", .name = "Visual Studio Code"},
    {.exe = "sublime_text.exe", .name = "Sublime Text"},
    {.exe = "notepad++.exe", .name = "Notepad++"},
    {.exe = "discord.exe", .name = "Discord"},
    {.exe = "telegram.exe", .name = "Telegram"},
    {.exe = "signal.exe", .name = "Signal"},
    {.exe = "slack.exe", .name = "Slack"},
    {.exe = "steam.exe", .name = "Steam"},
    {.exe = "epicgameslauncher.exe", .name = "Epic Games Launcher"},
    {.exe = "onenote.exe", .name = "OneNote"},
    {.exe = "microsoft.notes.exe", .name = "Sticky Notes"},
    {.exe = "spotify.exe", .name = "Spotify"},
    {.exe = "vlc.exe", .name = "VLC"},
    {.exe = "obs64.exe", .name = "OBS Studio"},
    {.exe = "winscp.exe", .name = "WinSCP"},
    {.exe = "filezilla.exe", .name = "FileZilla"},
    {.exe = "windowsterminal.exe", .name = "Windows Terminal"},
});

QString programNameFor(const QString& exe) {
    for (const ProgramName& program : kProgramNames) {
        if (exe.compare(QLatin1String(program.exe), Qt::CaseInsensitive) == 0) {
            return QString::fromLatin1(program.name);
        }
    }
    return exe;
}

BOOL CALLBACK collectWindowedProcess(HWND window, LPARAM names) {
    if (IsWindowVisible(window) == 0 || GetWindow(window, GW_OWNER) != nullptr) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return TRUE;
    }
    std::array<wchar_t, MAX_PATH> path{};
    auto length = static_cast<DWORD>(path.size());
    if (QueryFullProcessImageNameW(process, 0, path.data(), &length) != 0) {
        reinterpret_cast<QSet<QString>*>(names)->insert(
            QFileInfo(QString::fromWCharArray(path.data(), static_cast<qsizetype>(length)))
                .fileName()
                .toLower());
    }
    CloseHandle(process);
    return TRUE;
}
}  // namespace

QStringList windowedProcessNames() {
    QSet<QString> names;
    EnumWindows(&collectWindowedProcess, reinterpret_cast<LPARAM>(&names));
    return {names.cbegin(), names.cend()};
}

QStringList appDataSourcesHeldOpen(const QVector<AppDataSourceInfo>& sources,
                                   const QStringList& running_processes,
                                   const QStringList& windowed_processes) {
    // Named by program, which is what a person closes: "Edge Profiles" named a data source, and in
    // the capture VM Edge's background processes held it with no Edge window to close.
    QStringList programs;
    QHash<QString, QStringList> held_sources;
    for (const AppDataSourceInfo& source : sources) {
        if (!source.selected) {
            continue;
        }
        for (const QString& process : appDataSourceProcessNames(source.relative_path)) {
            if (!running_processes.contains(process, Qt::CaseInsensitive)) {
                continue;
            }
            if (!programs.contains(process)) {
                programs.append(process);
            }
            QStringList& names = held_sources[process];
            if (!names.contains(source.name)) {
                names.append(source.name);
            }
        }
    }
    QStringList lines;
    for (const QString& process : programs) {
        const QString held = held_sources.value(process).join(QStringLiteral(", "));
        lines.append(windowed_processes.contains(process, Qt::CaseInsensitive)
                         ? QStringLiteral("%1 (holds %2)").arg(programNameFor(process), held)
                         : QStringLiteral("%1, running in the background with no window open "
                                          "(holds %2): end it in Task Manager")
                               .arg(programNameFor(process), held));
    }
    return lines;
}

AppDataMeasure measureAppDataSource(const AppDataSourceInfo& source,
                                    const QString& profile_path,
                                    const SmartFileFilter& filter,
                                    const std::atomic_bool* cancel) {
    AppDataMeasure measure;
    const QString absolute_path = profile_path + QLatin1Char('/') + source.relative_path;
    const QFileInfo info(absolute_path);
    if (!info.exists()) {
        return measure;
    }
    measure.exists = !source.splitsItsPath();
    if (!info.isDir()) {
        if (!filter.shouldExcludeFile(info, profile_path)) {
            measure.size_bytes = info.size();
            measure.file_count = 1;
        }
        return measure;
    }
    QDirIterator it(absolute_path,
                    QDir::Files | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        if ((cancel != nullptr) && cancel->load()) {
            return measure;
        }
        it.next();
        const QFileInfo file = it.fileInfo();
        if (!appDataPatternsTakeFile(
                file.fileName(), source.include_patterns, source.exclude_patterns)) {
            continue;
        }
        // Before the filter: a PST over a size limit is still there, and the copy says it skipped
        // it.
        measure.exists = true;
        if (!filter.shouldExcludeFile(file, profile_path)) {
            measure.size_bytes += file.size();
            ++measure.file_count;
        }
    }
    return measure;
}

QVector<AppDataSourceInfo> scanAppDataSources(const QVector<UserProfile>& users,
                                              const SmartFilter& rules,
                                              const std::atomic_bool* cancel) {
    const SmartFileFilter filter(rules.forApplicationData());
    QVector<AppDataSourceInfo> found;
    for (AppDataSourceInfo source : commonAppDataSources()) {
        for (const UserProfile& user : users) {
            if ((cancel != nullptr) && cancel->load()) {
                return found;
            }
            if (!user.is_selected) {
                continue;
            }
            const AppDataMeasure measure =
                measureAppDataSource(source, user.profile_path, filter, cancel);
            source.exists = source.exists || measure.exists;
            source.size_bytes += measure.size_bytes;
        }
        if (source.exists) {
            found.append(source);
        }
    }
    return found;
}

namespace {

/// How one source appears among one user's stored folders.
void noteStoredCopies(const AppDataSourceInfo& source,
                      const BackupUserData& user,
                      bool& copied,
                      bool& inside_a_folder,
                      qint64& stored_bytes) {
    for (const FolderSelection& folder : user.backed_up_folders) {
        if (folder.type == FolderType::ApplicationData) {
            // Two rows can share a path, so the patterns say whose copy this is.
            if (backupPathKey(folder.relative_path) == backupPathKey(source.relative_path) &&
                folder.include_patterns == source.include_patterns &&
                folder.exclude_patterns == source.exclude_patterns) {
                copied = true;
                stored_bytes += folder.size_bytes;
            }
        } else if (folder.selected &&
                   backupPathIsWithin(source.relative_path, folder.relative_path)) {
            inside_a_folder = true;
        }
    }
}

}  // namespace

QVector<AppDataSourceInfo> appDataStoredInBackup(const BackupManifest& manifest) {
    QVector<AppDataSourceInfo> stored;
    for (AppDataSourceInfo source : manifest.app_data_sources) {
        bool copied = false;
        bool inside_a_folder = false;
        qint64 stored_bytes = 0;
        for (const BackupUserData& user : manifest.users) {
            noteStoredCopies(source, user, copied, inside_a_folder, stored_bytes);
        }
        if (!copied && !inside_a_folder) {
            continue;
        }
        if (copied) {
            source.size_bytes = stored_bytes;
        }
        stored.append(source);
    }
    return stored;
}

}  // namespace sak
