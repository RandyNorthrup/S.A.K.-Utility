// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <QString>

namespace sak::win32mcp {

// The browser-control extension S.A.K. uses is chrome-control-mcp's, from the Chrome Web Store:
// one extension serves both apps, each through its own native host. Its id is the store's, fixed
// at the item's first upload. The unpacked copy the release carries (browser-extension\, the
// manual fallback) has the store's public key as its manifest "key", so it loads under the same
// id and the native host's allowed_origins names one id only.
inline constexpr const char* kBrowserExtensionId = "mbkacllnbffbadcajpkkpelifdkfgcbd";
// The oldest version of the shared extension that serves S.A.K.'s host.
inline constexpr const char* kBrowserExtensionVersion = "1.16.0";
// Where Chrome fetches a force-installed store extension from.
inline constexpr const char* kChromeWebStoreUpdateUrl =
    "https://clients2.google.com/service/update2/crx";
// Microsoft Edge: Edge's own force-install policy refuses a Chrome Web Store id on a PC no
// organization manages ([BLOCKED] on testpc2, Edge 157, 2026-11-17), so Edge gets the manual
// install only. An Edge Add-ons listing would change that: its id with Edge's update URL
// (https://edge.microsoft.com/extensionwebstorebase/v1/crx) is one more writeForcelistEntry call,
// under Software\Policies\Microsoft\Edge\ExtensionInstallForcelist.
// S.A.K.'s own extension, force-installed by 0.9.3 and older (retired): its policy entries are
// removed on install and uninstall, so nothing of it is left on the PC.
inline constexpr const char* kRetiredBrowserExtensionId = "ofodhfbipljnhenjjjpbdaglkjdphoec";
inline constexpr const char* kNativeHostName = "com.sak.browsercontrol";
// The extension's own policy (chrome.storage.managed, its managed_schema.json) that lets it reach
// S.A.K.'s native host at all: without it the extension never opens a port to
// com.sak.browsercontrol, whoever registered that name. Chrome reads it from Software\Policies,
// which only administrators can write, so a program running as the user cannot turn it on. A
// REG_DWORD 1 under the extension's 3rdparty policy key; S.A.K. writes it on every turn-on and
// removes it on turn-off.
inline constexpr const char* kSakHostPolicyName = "sakHostEnabled";
// The release folder holding the unpacked shared extension, beside the program.
inline constexpr const char* kUnpackedExtensionFolderName = "browser-extension";

// Result of state(): whether browser control is set up for Chrome on this user.
enum class ExtensionInstallState {
    NotInstalled,  // no native host registration, host policy or policy entry of S.A.K.'s
    Installed,     // the native host, the host policy, and the extension coming: S.A.K.'s policy
                   // entry, or a copy already in a Chrome profile (from the store, or by hand)
    Partial,       // some without the rest (an interrupted turn-on or turn-off, or a setup from
                   // before the host policy existed)
    Error,         // could not read the registry to decide
};

// The copies of the extension Chrome and Edge profiles on this account hold (read from each
// profile's Preferences and Secure Preferences; nothing is written).
struct ExtensionCopies {
    bool from_store{false};  // in Chrome, installed from the Chrome Web Store (user or policy)
    bool by_hand{false};     // in Chrome, loaded unpacked ("Load unpacked", developer mode)
    bool in_edge{false};     // in a Microsoft Edge profile (Edge has only the manual install)
    bool unreadable{false};  // a profile's preferences could not be read
};

// Every path is injectable so unit tests exercise the real registry/file code against
// throwaway keys and temp dirs, never the user's live Chrome policy. Empty fields are
// filled with production defaults by the installer's constructor.
struct ExtensionInstallConfig {
    QString data_dir;            // the generated host manifest;
                                 // default <appDir>/data/browser_extension
    QString legacy_dir;          // where S.A.K. 0.9.3 and older wrote its files (removed on
                                 // install and uninstall); default %LOCALAPPDATA%/SAK
    QString host_exe_path;       // native host exe; default this program
    QString forcelist_key_path;  // HKCU subkey; default Chrome ExtensionInstallForcelist policy
    // HKCU subkeys holding the extension's own policy (kSakHostPolicyName) for Chrome and Edge;
    // default Software\Policies\{Google\Chrome,Microsoft\Edge}\3rdparty\extensions\<id>\policy.
    QString host_policy_key_path;
    QString edge_host_policy_key_path;
    QString native_host_key_path;       // HKCU subkey; default Chrome NativeMessagingHosts\<host>
    QString edge_native_host_key_path;  // HKCU subkey; default Edge NativeMessagingHosts\<host>
    QString sighting_path;              // where the relay records the extension answering;
                                        // default <appDir>/data/browser_bridge/extension_seen.json
    QString unpacked_dir;               // the manual fallback; default <appDir>/browser-extension
    // Chrome's and Edge's profiles; default %LOCALAPPDATA%/Google/Chrome/User Data and
    // %LOCALAPPDATA%/Microsoft/Edge/User Data.
    QString chrome_user_data_dir;
    QString edge_user_data_dir;
    QString machine_policy_key_path;     // Chrome's machine policy; default (HKLM)
                                         // SOFTWARE\Policies\Google\Chrome
    bool machine_policy_in_hkcu{false};  // tests: read the "machine" policy from HKCU instead
};

struct ExtensionInstallResult {
    bool ok = false;
    QString summary;    // one-line result for the model / status bar
    QString detail;     // paths touched or the failing step
    QString next_step;  // what the technician does now, in plain words (empty: nothing)
};

/// What to add to "the extension is not attached" when the native-messaging registration is
/// the reason: empty when @p registered_exe is empty (nothing registered says nothing about a
/// mismatch) or names @p running_exe (compared case-insensitively, as Windows compares paths).
[[nodiscard]] QString nativeHostRegistrationNote(const QString& registered_exe,
                                                 const QString& running_exe);

/// The data of the ExtensionInstallForcelist value that force-installs the shared extension from
/// the Chrome Web Store: "<store id>;<store update URL>".
[[nodiscard]] QString storeForcelistData();

/// Chrome's executable as Windows registers it (App Paths, the user's then the machine's), or
/// empty when Chrome is not installed there. Used to open chrome://extensions, which no URL
/// handler opens.
[[nodiscard]] QString chromeExecutablePath();

/// Microsoft Edge's executable the same way (msedge.exe), for edge://extensions.
[[nodiscard]] QString edgeExecutablePath();

// Headless, HKCU-only, reversible, idempotent setup of browser control: registers S.A.K.'s native
// messaging host, sets the extension's own policy that lets it reach that host, and force-installs
// the shared extension from the Chrome Web Store by its id (Chrome accepts a store force-install on
// any PC, managed or not). When a Chrome profile already holds the extension, no force-install
// entry is written: S.A.K. uses that copy, and still sets the policy. Both policies live under
// HKCU\Software\Policies, which only an administrator can write: turning browser control on or
// off needs S.A.K. running as administrator, and says so plainly when it is not.
class BrowserExtensionInstaller {
public:
    explicit BrowserExtensionInstaller(ExtensionInstallConfig config = {});

    // install(): write the host manifest, set the extension's host policy, register the host,
    //   then add the store force-install entry (never disturbing other policies) unless a profile
    //   already has the extension. Entries for the retired extension go.
    // registerHostOnly(): the manual install's half: the host manifest, the host policy and the
    //   registration, no force-install entry.
    // uninstall(): remove S.A.K.'s force-install entries (both ids), the host policy (and the
    //   policy keys it leaves empty), its host key and its files; Chrome then removes a copy
    //   S.A.K.'s policy installed. Foreign entries stay.
    ExtensionInstallResult install();
    ExtensionInstallResult registerHostOnly();
    [[nodiscard]] ExtensionInstallResult uninstall() const;

    [[nodiscard]] ExtensionInstallState state() const;
    [[nodiscard]] QString stateString()
        const;  // "installed" | "not_installed" | "partial" | "error"
    /// The copies of the extension in this account's Chrome profiles.
    [[nodiscard]] ExtensionCopies installedCopies() const;
    /// True when the machine's Chrome policy sets its own extension force-install list or blocks
    /// extensions: Chrome then ignores the per-user entry S.A.K. writes.
    [[nodiscard]] bool organizationControlsExtensions() const;
    /// Whether the unpacked manual-install folder is present, with its manifest.
    [[nodiscard]] bool unpackedExtensionPresent() const;
    /// The executable Chrome's native-messaging registration currently names for this user,
    /// or empty when nothing is registered or the registration cannot be read. Chrome starts
    /// THIS executable when the extension connects, so when it is not the one serving the
    /// assistant, the relay it starts refuses the bridge -- worth reporting rather than
    /// leaving as "not attached".
    [[nodiscard]] QString registeredHostExecutable() const;
    /// The executable this process is running from.
    [[nodiscard]] static QString runningHostExecutable();

    [[nodiscard]] const ExtensionInstallConfig& config() const { return config_; }

private:
    // What install() and registerHostOnly() share; an empty summary means it all went.
    ExtensionInstallResult prepareHost();

    ExtensionInstallConfig config_;
};

}  // namespace sak::win32mcp
