// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/package_matcher.h"

#include <QLatin1String>
#include <QRegularExpression>

#include <array>

namespace {

constexpr double kCaseInsensitiveExactConfidence = 0.95;
// A display name carries at most a few build-detail pieces; the bound only guards the loop.
constexpr int kMaxNormalizePasses = 8;
// The bundled tool's own package: reported by `choco list`, and not an application to reinstall.
constexpr QLatin1String kChocolateyOwnPackage{"chocolatey"};

struct KnownPackage {
    const char* app_name;
    const char* choco_package;
};

// Reviewed table of display names to package ids. Every id was confirmed on the community feed
// with `choco search <id> --exact`. Keys are written as the installers write DisplayName, and go
// through the same normalization as a scanned name when they are loaded.
constexpr auto kKnownPackages = std::to_array<KnownPackage>({
    // Browsers
    {.app_name = "Google Chrome", .choco_package = "googlechrome"},
    {.app_name = "Mozilla Firefox", .choco_package = "firefox"},
    {.app_name = "Mozilla Firefox ESR", .choco_package = "firefoxesr"},
    {.app_name = "Microsoft Edge", .choco_package = "microsoft-edge"},
    {.app_name = "Opera", .choco_package = "opera"},
    {.app_name = "Opera Stable", .choco_package = "opera"},
    {.app_name = "Brave", .choco_package = "brave"},
    {.app_name = "Vivaldi", .choco_package = "vivaldi"},

    // Development tools
    {.app_name = "Visual Studio Code", .choco_package = "vscode"},
    {.app_name = "Microsoft Visual Studio Code", .choco_package = "vscode"},
    {.app_name = "Git", .choco_package = "git"},
    {.app_name = "GitHub Desktop", .choco_package = "github-desktop"},
    {.app_name = "GitHub CLI", .choco_package = "gh"},
    {.app_name = "GitKraken", .choco_package = "gitkraken"},
    {.app_name = "Docker Desktop", .choco_package = "docker-desktop"},
    {.app_name = "Node.js", .choco_package = "nodejs"},
    {.app_name = "Python", .choco_package = "python"},
    {.app_name = "Java", .choco_package = "javaruntime"},
    {.app_name = "Java 8 Update", .choco_package = "javaruntime"},
    {.app_name = "CMake", .choco_package = "cmake"},
    {.app_name = "LLVM", .choco_package = "llvm"},
    {.app_name = "Pandoc", .choco_package = "pandoc"},
    {.app_name = "PowerShell", .choco_package = "powershell-core"},

    // Compression tools
    {.app_name = "7-Zip", .choco_package = "7zip"},
    {.app_name = "WinRAR", .choco_package = "winrar"},
    {.app_name = "PeaZip", .choco_package = "peazip"},

    // Media
    {.app_name = "VLC media player", .choco_package = "vlc"},
    {.app_name = "iTunes", .choco_package = "itunes"},
    {.app_name = "Spotify", .choco_package = "spotify"},
    {.app_name = "Audacity", .choco_package = "audacity"},
    {.app_name = "HandBrake", .choco_package = "handbrake"},
    {.app_name = "MKVToolNix", .choco_package = "mkvtoolnix"},
    {.app_name = "foobar2000", .choco_package = "foobar2000"},

    // Text editors
    {.app_name = "Notepad++", .choco_package = "notepadplusplus"},
    {.app_name = "Sublime Text", .choco_package = "sublimetext4"},
    {.app_name = "Atom", .choco_package = "atom"},

    // Communication
    {.app_name = "Discord", .choco_package = "discord"},
    {.app_name = "Slack", .choco_package = "slack"},
    {.app_name = "Zoom", .choco_package = "zoom"},
    {.app_name = "Zoom Workplace", .choco_package = "zoom"},
    {.app_name = "Microsoft Teams", .choco_package = "microsoft-teams"},
    {.app_name = "Skype", .choco_package = "skype"},
    {.app_name = "Mozilla Thunderbird", .choco_package = "thunderbird"},
    {.app_name = "Telegram Desktop", .choco_package = "telegram"},
    {.app_name = "Signal", .choco_package = "signal"},

    // Utilities
    {.app_name = "PuTTY", .choco_package = "putty"},
    {.app_name = "WinSCP", .choco_package = "winscp"},
    {.app_name = "FileZilla", .choco_package = "filezilla"},
    {.app_name = "FileZilla Client", .choco_package = "filezilla"},
    {.app_name = "TeamViewer", .choco_package = "teamviewer"},
    {.app_name = "AnyDesk", .choco_package = "anydesk"},
    {.app_name = "RustDesk", .choco_package = "rustdesk"},
    {.app_name = "Wireshark", .choco_package = "wireshark"},
    {.app_name = "WinDirStat", .choco_package = "windirstat"},
    {.app_name = "TightVNC", .choco_package = "tightvnc"},
    {.app_name = "Revo Uninstaller", .choco_package = "revo-uninstaller"},
    {.app_name = "CPUID CPU-Z", .choco_package = "cpu-z"},
    {.app_name = "CPUID HWMonitor", .choco_package = "hwmonitor"},
    {.app_name = "Angry IP Scanner", .choco_package = "angryip"},
    {.app_name = "OpenVPN", .choco_package = "openvpn"},
    {.app_name = "HxD Hex Editor", .choco_package = "hxd"},
    {.app_name = "Everything", .choco_package = "everything"},
    {.app_name = "Greenshot", .choco_package = "greenshot"},
    {.app_name = "ShareX", .choco_package = "sharex"},
    {.app_name = "WizTree", .choco_package = "wiztree"},
    {.app_name = "TreeSize Free", .choco_package = "treesizefree"},
    {.app_name = "CCleaner", .choco_package = "ccleaner"},
    {.app_name = "Malwarebytes", .choco_package = "malwarebytes"},
    {.app_name = "PowerISO", .choco_package = "poweriso"},

    // Office and productivity
    {.app_name = "Adobe Acrobat", .choco_package = "adobereader"},
    {.app_name = "Adobe Acrobat Reader", .choco_package = "adobereader"},
    {.app_name = "Adobe Acrobat Reader DC", .choco_package = "adobereader"},
    {.app_name = "LibreOffice", .choco_package = "libreoffice-fresh"},
    {.app_name = "GIMP", .choco_package = "gimp"},
    {.app_name = "Inkscape", .choco_package = "inkscape"},
    {.app_name = "OBS Studio", .choco_package = "obs-studio"},
    {.app_name = "VirtualBox", .choco_package = "virtualbox"},
    {.app_name = "Oracle VirtualBox", .choco_package = "virtualbox"},
    {.app_name = "Oracle VM VirtualBox", .choco_package = "virtualbox"},
    {.app_name = "KeePass Password Safe", .choco_package = "keepass"},
    {.app_name = "Blender", .choco_package = "blender"},
    {.app_name = "paint.net", .choco_package = "paint.net"},
    {.app_name = "Krita", .choco_package = "krita"},
    {.app_name = "Dropbox", .choco_package = "dropbox"},
    {.app_name = "Google Drive", .choco_package = "googledrive"},

    // Downloads and games
    {.app_name = "qBittorrent", .choco_package = "qbittorrent"},
    {.app_name = "Steam", .choco_package = "steam"},
    {.app_name = "Epic Games Launcher", .choco_package = "epicgameslauncher"},
});

/// One trailing piece of a display name that identifies a build rather than the product. A
/// bracket group ("(x64 en-US)", "(User)"), an architecture ("-x64", " amd64"), a version
/// ("22.01", "version 0.5.1", "release 0.81", "2.7.5-I001"), or a packaging word. A word AFTER a
/// version stays: "Python 3.13.16 Documentation" is a component, not Python.
const QRegularExpression& trailingBuildDetail() {
    static const QRegularExpression kExpression(
        QStringLiteral(R"((?:\s*\([^()]*\))"
                       R"(|[\s-]+(?:x64|x86|amd64|arm64|64-bit|32-bit))"
                       R"(|\s+(?:version\s+|release\s+)?v?\d+(?:\.\d+)*(?:[-+][0-9A-Za-z.+-]+)?)"
                       R"(|\s+(?:for Windows|Desktop|Application)))"
                       R"($)"),
        QRegularExpression::CaseInsensitiveOption);
    return kExpression;
}

}  // namespace

namespace sak {

PackageMatcher::PackageMatcher() {
    initializeCommonMappings();
}

void PackageMatcher::initializeCommonMappings() {
    for (const auto& known : kKnownPackages) {
        addMapping(QLatin1String(known.app_name), QLatin1String(known.choco_package));
    }
}

std::optional<PackageMatcher::MatchResult> PackageMatcher::findMatch(
    const AppScanner::AppInfo& app) const {
    return exactMatch(normalizeAppName(app.name));
}

void PackageMatcher::applyMatches(std::vector<AppScanner::AppInfo>& apps) const {
    for (auto& app : apps) {
        if (app.source == AppScanner::AppInfo::Source::Chocolatey) {
            if (app.choco_package.compare(kChocolateyOwnPackage, Qt::CaseInsensitive) == 0) {
                app.choco_package.clear();
                app.choco_available = false;
                continue;
            }
            app.match_confidence = AppScanner::AppInfo::Confidence::High;
            continue;
        }
        if (app.source == AppScanner::AppInfo::Source::AppX) {
            continue;
        }
        const auto match = findMatch(app);
        if (!match.has_value()) {
            continue;
        }
        app.choco_package = match->choco_package;
        app.choco_available = match->available;
        app.match_confidence = AppScanner::AppInfo::Confidence::High;
    }
}

std::optional<PackageMatcher::MatchResult> PackageMatcher::exactMatch(
    const QString& app_name) const {
    if (app_name.isEmpty()) {
        return std::nullopt;
    }

    // Check direct mapping
    const auto direct = m_exact_mappings.constFind(app_name);
    if (direct != m_exact_mappings.cend()) {
        return MatchResult{
            .choco_package = direct.value(),
            .matched_name = app_name,
            .confidence = 1.0,
            .match_type = "exact",
            .available = true,
            .version = "",
        };
    }

    // Check case-insensitive
    for (auto it = m_exact_mappings.cbegin(); it != m_exact_mappings.cend(); ++it) {
        if (it.key().compare(app_name, Qt::CaseInsensitive) == 0) {
            return MatchResult{
                .choco_package = it.value(),
                .matched_name = it.key(),
                .confidence = kCaseInsensitiveExactConfidence,
                .match_type = "exact",
                .available = true,
                .version = "",
            };
        }
    }

    return std::nullopt;
}

QString PackageMatcher::normalizeAppName(const QString& app_name) {
    QString normalized = app_name.trimmed();
    for (int pass = 0; pass < kMaxNormalizePasses; ++pass) {
        const auto previous_length = normalized.length();
        normalized.remove(trailingBuildDetail());
        normalized = normalized.trimmed();
        if (normalized.length() == previous_length) {
            break;
        }
    }
    return normalized;
}

void PackageMatcher::addMapping(const QString& app_name, const QString& choco_package) {
    const QString normalized = normalizeAppName(app_name);
    if (normalized.isEmpty() || choco_package.isEmpty()) {
        // Never store a blank mapping: it would surface as an empty suggestion and cannot map
        // anything. Fail closed.
        return;
    }
    m_exact_mappings[normalized] = choco_package;
}

}  // namespace sak
