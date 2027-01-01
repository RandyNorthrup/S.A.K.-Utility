// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_extension_installer.h"

#include "sak/no_follow_fs.h"
#include "sak/win32mcp/browser_bridge_security.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <array>
#include <expected>
#include <iterator>
#include <limits>
#include <tuple>
#include <vector>

#include <windows.h>

namespace sak::win32mcp {
namespace {

// Oversize the module-path buffer well past MAX_PATH so a long extended-length
// executable path still fits.
constexpr int kExePathBufferMultiplier = 4;
// Registry value names are capped at 16,383 characters by Win32; size the buffer
// one larger to hold the terminating NUL.
constexpr int kRegValueNameBufferChars = 16'384;
// A host manifest is a few hundred bytes; a larger file is not one this program wrote.
constexpr qint64 kMaxHostManifestBytes = qint64{64} * 1024;

// Full path of THIS running executable. The installer runs both in the GUI app (where
// QCoreApplication is up) and in the headless MCP helper process (which has none), so on
// Windows it resolves the path from the OS directly rather than via QCoreApplication.
QString currentExeFilePath() {
    std::array<wchar_t, MAX_PATH * kExePathBufferMultiplier> buf{};
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n > 0 && n < buf.size()) {
        return QString::fromWCharArray(buf.data(), static_cast<int>(n));
    }
    return {};  // no guessed location: every path derived from this fails closed
}

// The folder the generated host manifest lives in: data/browser_extension beside the program,
// like everything else S.A.K. keeps (nothing of it lives on the PC outside its folder). Chrome
// reads it by the absolute path the registry value names.
QString defaultDataDir() {
    const QString exe = currentExeFilePath();
    if (exe.isEmpty()) {
        return {};
    }
    return QDir(QFileInfo(exe).absolutePath()).filePath(QStringLiteral("data/browser_extension"));
}

// Where S.A.K. 0.9.3 and older wrote the same files, and the protocol-1 bridge its rendezvous
// record: %LOCALAPPDATA%/SAK. Only read to remove those files; nothing is written there.
QString defaultLegacyDir() {
    const QString local_app_data = qEnvironmentVariable("LOCALAPPDATA");
    return local_app_data.isEmpty() ? QString()
                                    : QDir(local_app_data).filePath(QStringLiteral("SAK"));
}

QString appDir() {
    return QFileInfo(currentExeFilePath()).absolutePath();
}

// The update manifest S.A.K.'s retired extension was installed from (0.9.4 development builds
// wrote it beside the host manifest): only ever removed now.
QString updateXmlPath(const ExtensionInstallConfig& c) {
    return QDir(c.data_dir).filePath(QStringLiteral("browser_ext_update.xml"));
}

QString hostManifestPath(const ExtensionInstallConfig& c) {
    return QDir(c.data_dir)
        .filePath(QString::fromLatin1(kNativeHostName) + QStringLiteral(".json"));
}

QByteArray buildHostManifest(const QString& host_exe_path) {
    QJsonObject obj;
    obj[QStringLiteral("name")] = QString::fromLatin1(kNativeHostName);
    obj[QStringLiteral("description")] =
        QStringLiteral("S.A.K. Utility browser-control native messaging host");
    obj[QStringLiteral("path")] = QDir::toNativeSeparators(host_exe_path);
    obj[QStringLiteral("type")] = QStringLiteral("stdio");
    QJsonArray origins;
    origins.append(QStringLiteral("chrome-extension://") +
                   QString::fromLatin1(kBrowserExtensionId) + QStringLiteral("/"));
    obj[QStringLiteral("allowed_origins")] = origins;
    return QJsonDocument(obj).toJson(QJsonDocument::Indented);
}

// The data folder, held without following a link and created when missing: the program's
// folder may be on a drive other accounts can write to, and the app may run elevated. The
// default folder is opened from the program's own folder (the trust anchor, wherever links put
// it); an injected one (tests) strictly from its parent.
std::expected<no_follow::HeldDirectory, QString> heldDataDir(const ExtensionInstallConfig& c) {
    if (c.data_dir.isEmpty()) {
        return std::unexpected(QStringLiteral("the program's folder could not be determined"));
    }
    if (QDir::cleanPath(c.data_dir) == QDir::cleanPath(defaultDataDir())) {
        auto anchor = no_follow::HeldDirectory::openAnchor(appDir());
        if (!anchor) {
            return std::unexpected(anchor.error());
        }
        return anchor->descend(QStringLiteral("data/browser_extension"), true);
    }
    const QFileInfo folder(c.data_dir);
    auto parent = no_follow::HeldDirectory::open(folder.absolutePath());
    if (!parent) {
        return std::unexpected(parent.error());
    }
    return parent->child(folder.fileName(), true);
}

// Write one generated file into the held data folder: staged under a random name, flushed, and
// published by a rename relative to the held folder, so a reader never sees half a file, a
// failed rewrite leaves the previous good one, and a link planted at the name is replaced rather
// than followed.
bool writeDataFile(const ExtensionInstallConfig& c,
                   const QString& name,
                   const QByteArray& bytes,
                   QString* err) {
    auto folder = heldDataDir(c);
    if (!folder) {
        *err = QStringLiteral("cannot open ") + c.data_dir + QStringLiteral(": ") + folder.error();
        return false;
    }
    auto staged = no_follow::StagedFile::create(*folder, name);
    if (!staged) {
        *err = QStringLiteral("cannot write ") + folder->filePath(name) + QStringLiteral(": ") +
               staged.error();
        return false;
    }
    if (staged->device().write(bytes) != bytes.size()) {
        *err = QStringLiteral("short write ") + folder->filePath(name);
        return false;
    }
    if (auto published = staged->publish(no_follow::Publish::ReplaceName); !published) {
        *err = QStringLiteral("could not finalize ") + folder->filePath(name) +
               QStringLiteral(": ") + published.error();
        return false;
    }
    return true;
}

// The files S.A.K. 0.9.3 and older left in %LOCALAPPDATA%/SAK: the update manifest, the host
// manifest and the protocol-1 rendezvous record. Removed by name only (never the folder's other
// contents), each without following a link; the folder itself goes only if that leaves it empty.
// True when none of them is left.
bool removeLegacyFiles(const ExtensionInstallConfig& c) {
    if (c.legacy_dir.isEmpty()) {
        return true;
    }
    const QDir legacy(c.legacy_dir);
    bool all_gone = true;
    for (const QString& name : {
             QStringLiteral("browser_ext_update.xml"),
             QString::fromLatin1(kNativeHostName) + QStringLiteral(".json"),
             QStringLiteral("browser_bridge.json"),
         }) {
        all_gone = no_follow::removeTree(legacy.filePath(name)).has_value() && all_gone;
    }
    // RemoveDirectoryW refuses a folder that still holds anything, which is the point: only a
    // folder this cleanup emptied goes.
    (void)RemoveDirectoryW(
        reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(c.legacy_dir).utf16()));
    return all_gone;
}

// Where the relay records the extension answering (ExtensionSighting): data/browser_bridge beside
// the program, the folder its rendezvous records share.
QString defaultSightingPath() {
    const QString exe = currentExeFilePath();
    if (exe.isEmpty()) {
        return {};
    }
    return QDir(QFileInfo(exe).absolutePath())
        .filePath(QStringLiteral("data/browser_bridge/") +
                  QString::fromLatin1(kExtensionSightingFileName));
}

ExtensionInstallResult failure(const QString& summary,
                               const QString& detail,
                               const QString& next_step) {
    ExtensionInstallResult r;
    r.summary = summary;
    r.detail = detail;
    r.next_step = next_step;
    return r;
}

// What a technician does when a write into the program's folder or the registry fails.
QString retryStep() {
    return QStringLiteral(
        "Check that S.A.K. Utility is in a folder your account can write to (not a read-only "
        "drive), close Chrome, and turn browser control on again.");
}

// The force-install entries S.A.K. writes now (the shared store extension's) and wrote before (its
// own, retired, extension's). Both are S.A.K.'s to remove; only the first is S.A.K.'s to keep.
bool isCurrentForcelistData(const QString& data) {
    return data.startsWith(QString::fromLatin1(kBrowserExtensionId) + QStringLiteral(";"));
}

bool isRetiredForcelistData(const QString& data) {
    return data.startsWith(QString::fromLatin1(kRetiredBrowserExtensionId) + QStringLiteral(";"));
}

bool isOurForcelistData(const QString& data) {
    return isCurrentForcelistData(data) || isRetiredForcelistData(data);
}

using ForcelistMatch = bool (*)(const QString&);

// ---------------------------------------------------------------------------
// Registry-backed helpers: Chrome policy and the native host registration live in HKCU.
// ---------------------------------------------------------------------------

std::wstring toW(const QString& s) {
    return s.toStdWString();
}

// RAII HKEY.
class RegKey {
public:
    RegKey() = default;
    ~RegKey() {
        if (m_h != nullptr) {
            RegCloseKey(m_h);
        }
    }
    RegKey(const RegKey&) = delete;
    RegKey& operator=(const RegKey&) = delete;
    [[nodiscard]] HKEY get() const { return m_h; }
    HKEY* addr() { return &m_h; }
    explicit operator bool() const { return m_h != nullptr; }

private:
    HKEY m_h = nullptr;
};

// Open (creating if needed) an HKCU subkey for read+write.
bool openOrCreate(const QString& subkey, RegKey& out) {
    return RegCreateKeyExW(HKEY_CURRENT_USER,
                           toW(subkey).c_str(),
                           0,
                           nullptr,
                           REG_OPTION_NON_VOLATILE,
                           KEY_READ | KEY_SET_VALUE,
                           nullptr,
                           out.addr(),
                           nullptr) == ERROR_SUCCESS;
}

// Open an HKCU subkey read-only, returning the raw status so callers can tell a genuine
// read failure (e.g. ERROR_ACCESS_DENIED from a policy-tamper ACL) from mere absence
// (ERROR_FILE_NOT_FOUND) -- conflating the two would report an installed extension as
// absent and let uninstall() claim success while the force-install policy survives.
LSTATUS openReadStatus(const QString& subkey, RegKey& out) {
    return RegOpenKeyExW(HKEY_CURRENT_USER, toW(subkey).c_str(), 0, KEY_READ, out.addr());
}

bool setString(HKEY key, const wchar_t* name, const QString& value) {
    const std::wstring w = toW(value);
    const size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    // Bound the size before the DWORD narrowing RegSetValueExW requires: a value whose byte
    // length exceeds DWORD would wrap and register a truncated string. Our own config strings
    // are tiny, so this can only trip on a corrupt input -- fail closed instead of truncating.
    if (bytes > std::numeric_limits<DWORD>::max()) {
        return false;
    }
    return RegSetValueExW(key,
                          name,
                          0,
                          REG_SZ,
                          reinterpret_cast<const BYTE*>(w.c_str()),
                          static_cast<DWORD>(bytes)) == ERROR_SUCCESS;
}

// Read one REG_SZ value ("" name -> default), returning the raw status so callers can tell
// genuine absence (ERROR_FILE_NOT_FOUND) from a read/type error. A non-string type reports
// ERROR_UNSUPPORTED_TYPE (fail closed) so it can never be mistaken for absence.
LSTATUS readStringStatus(HKEY key, const wchar_t* name, QString& out) {
    DWORD type = 0;
    DWORD bytes = 0;
    LSTATUS status = RegQueryValueExW(key, name, nullptr, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS) {
        return status;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ) {
        return ERROR_UNSUPPORTED_TYPE;
    }
    std::vector<wchar_t> buf((bytes / sizeof(wchar_t)) + 1, L'\0');
    DWORD out_bytes = bytes;
    status = RegQueryValueExW(
        key, name, nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &out_bytes);
    if (status != ERROR_SUCCESS) {
        return status;
    }
    out = QString::fromWCharArray(buf.data());
    return ERROR_SUCCESS;
}

// Read one REG_SZ value ("" name -> default). Returns false if absent/not a string.
bool readString(HKEY key, const wchar_t* name, QString& out) {
    return readStringStatus(key, name, out) == ERROR_SUCCESS;
}

struct RegValue {
    QString m_name;
    QString m_data;
};

// Enumerate the string values under an already-open key. On any genuine enumeration or
// value-read error sets *ok=false (fail closed) and returns the partial list gathered so far;
// callers must refuse rather than act on a truncated view. *ok is true only when the walk ran
// clean to ERROR_NO_MORE_ITEMS with every REG_SZ value fully read.
std::vector<RegValue> enumStringValues(HKEY key, bool* ok) {
    std::vector<RegValue> values;
    *ok = true;
    DWORD index = 0;
    for (;;) {
        std::array<wchar_t, kRegValueNameBufferChars> name_buf{};
        auto name_len = static_cast<DWORD>(name_buf.size());
        DWORD type = 0;
        DWORD data_bytes = 0;
        LSTATUS const s = RegEnumValueW(
            key, index, name_buf.data(), &name_len, nullptr, &type, nullptr, &data_bytes);
        if (s == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (s != ERROR_SUCCESS && s != ERROR_MORE_DATA) {
            *ok = false;  // genuine enumeration error: list is truncated, do not trust it
            break;
        }
        RegValue v;
        v.m_name = QString::fromWCharArray(name_buf.data(), static_cast<int>(name_len));
        if (type == REG_SZ || type == REG_EXPAND_SZ) {
            QString data;
            if (!readString(key, v.m_name.isEmpty() ? nullptr : toW(v.m_name).c_str(), data)) {
                *ok = false;  // a value we must inspect could not be read: fail closed
                break;
            }
            v.m_data = data;
        }
        values.push_back(std::move(v));
        ++index;
    }
    return values;
}

// Lowest positive decimal name not already used (Chrome forcelist values are "1".."N").
QString firstFreeSlot(const std::vector<RegValue>& values) {
    int slot = 1;
    for (;;) {
        const QString candidate = QString::number(slot);
        const bool taken = std::ranges::any_of(values, [&candidate](const RegValue& v) {
            return v.m_name == candidate;
        });
        if (!taken) {
            return candidate;
        }
        ++slot;
    }
}

// Add (or refresh) our single force-install policy value without disturbing other
// entries. On failure returns false and sets *failDetail to the offending location.
bool writeForcelistEntry(const ExtensionInstallConfig& c, QString* fail_detail) {
    RegKey key;
    if (!openOrCreate(c.forcelist_key_path, key)) {
        *fail_detail = c.forcelist_key_path;
        return false;
    }
    bool enum_ok = false;
    const auto values = enumStringValues(key.get(), &enum_ok);
    if (!enum_ok) {
        // Cannot see the existing values: writing a slot blindly could clobber a foreign
        // policy entry or duplicate ours. Refuse rather than guess.
        *fail_detail = c.forcelist_key_path + QStringLiteral(" (could not read existing values)");
        return false;
    }
    QString slot;
    for (const auto& v : values) {
        if (isCurrentForcelistData(v.m_data)) {
            slot = v.m_name;
            break;
        }
    }
    if (slot.isEmpty()) {
        slot = firstFreeSlot(values);
    }
    if (!setString(key.get(), toW(slot).c_str(), storeForcelistData())) {
        *fail_detail = c.forcelist_key_path + QStringLiteral(" value ") + slot;
        return false;
    }
    return true;
}

// Point one browser's native host key at our generated manifest.
bool registerHostKeyAt(const QString& key_path, const ExtensionInstallConfig& c) {
    RegKey key;
    if (!openOrCreate(key_path, key)) {
        return false;
    }
    return setString(key.get(), nullptr, hostManifestPath(c));
}

// Chrome's key, and Edge's: Edge looks for a native host under its own key, and the manual install
// works in Edge too.
bool registerNativeHostKey(const ExtensionInstallConfig& c) {
    return registerHostKeyAt(c.native_host_key_path, c) &&
           (c.edge_native_host_key_path.isEmpty() ||
            registerHostKeyAt(c.edge_native_host_key_path, c));
}

// Registry presence tri-state: 1 present, 0 absent, -1 genuine read error.
int forcelistPresence(const ExtensionInstallConfig& c, ForcelistMatch matches) {
    RegKey key;
    const LSTATUS s = openReadStatus(c.forcelist_key_path, key);
    if (s == ERROR_FILE_NOT_FOUND) {
        return 0;
    }
    if (s != ERROR_SUCCESS) {
        return -1;
    }
    bool enum_ok = false;
    const auto values = enumStringValues(key.get(), &enum_ok);
    if (!enum_ok) {
        return -1;  // read error: never downgrade an unreadable key to "absent"
    }
    return std::ranges::any_of(values, [matches](const RegValue& v) { return matches(v.m_data); })
               ? 1
               : 0;
}

int nativeHostPresence(const ExtensionInstallConfig& c) {
    RegKey key;
    const LSTATUS s = openReadStatus(c.native_host_key_path, key);
    if (s == ERROR_FILE_NOT_FOUND) {
        return 0;
    }
    if (s != ERROR_SUCCESS) {
        return -1;
    }
    QString def;
    const LSTATUS read = readStringStatus(key.get(), nullptr, def);
    if (read == ERROR_FILE_NOT_FOUND) {
        return 0;  // key exists but has no default value: genuinely not registered
    }
    if (read != ERROR_SUCCESS) {
        return -1;  // unreadable/corrupt/wrong-type: never downgrade to "absent"
    }
    return def.isEmpty() ? 0 : 1;
}

// Outcome of trying to remove our force-install policy values from the forcelist key.
struct ForcelistRemoval {
    bool m_touched{false};     // at least one of our entries was deleted
    bool m_failed{false};      // an entry we own could not be deleted / key not writable
    bool m_read_error{false};  // the key exists but could not be READ (a genuine error)
};

// Remove ONLY our force-install entries (those @p matches picks), leaving foreign policy
// values intact. Fails (rather
// than reporting a silent success) if our entry cannot be removed or the key is unreadable/
// unwritable, so uninstall() never claims success while the force-install policy survives.
ForcelistRemoval removeForcelistEntries(const QString& forcelist_key_path, ForcelistMatch matches) {
    ForcelistRemoval out;
    std::vector<RegValue> values;
    {
        RegKey key;
        const LSTATUS s = openReadStatus(forcelist_key_path, key);
        if (s == ERROR_FILE_NOT_FOUND) {
            return out;  // absent: nothing of ours to remove
        }
        if (s != ERROR_SUCCESS) {
            out.m_read_error = true;
            return out;
        }
        bool enum_ok = false;
        values = enumStringValues(key.get(), &enum_ok);
        if (!enum_ok) {
            out.m_read_error = true;  // truncated view: refuse rather than claim a clean removal
            return out;
        }
    }
    RegKey wkey;
    if (!openOrCreate(forcelist_key_path, wkey)) {
        out.m_failed = true;  // our entries remain -- force-install policy stays in place
        return out;
    }
    for (const auto& v : values) {
        if (!matches(v.m_data)) {
            continue;
        }
        const LSTATUS del = RegDeleteValueW(wkey.get(),
                                            v.m_name.isEmpty() ? nullptr : toW(v.m_name).c_str());
        if (del == ERROR_SUCCESS) {
            out.m_touched = true;
        } else {
            out.m_failed = true;
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// The extension's host policy (kSakHostPolicyName): the switch, under Software\Policies, that lets
// the extension reach S.A.K.'s native host. Chrome's key, and Edge's for the manual install there.
// ---------------------------------------------------------------------------

std::vector<QString> hostPolicyKeys(const ExtensionInstallConfig& c) {
    std::vector<QString> keys{c.host_policy_key_path};
    if (!c.edge_host_policy_key_path.isEmpty()) {
        keys.push_back(c.edge_host_policy_key_path);
    }
    return keys;
}

// Set the policy value (REG_DWORD 1) under every policy key. The first refusal is returned, with
// the key it was for: ERROR_ACCESS_DENIED is the expected one when S.A.K. is not elevated, since
// only administrators can write under Software\Policies.
LSTATUS writeHostPolicy(const ExtensionInstallConfig& c, QString* fail_detail) {
    const std::wstring name = toW(QString::fromLatin1(kSakHostPolicyName));
    const DWORD on = 1;
    for (const QString& path : hostPolicyKeys(c)) {
        RegKey key;
        LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER,
                                         toW(path).c_str(),
                                         0,
                                         nullptr,
                                         REG_OPTION_NON_VOLATILE,
                                         KEY_READ | KEY_SET_VALUE,
                                         nullptr,
                                         key.addr(),
                                         nullptr);
        if (status == ERROR_SUCCESS) {
            status = RegSetValueExW(key.get(),
                                    name.c_str(),
                                    0,
                                    REG_DWORD,
                                    reinterpret_cast<const BYTE*>(&on),
                                    sizeof(on));
        }
        if (status != ERROR_SUCCESS) {
            *fail_detail = path + QStringLiteral(" value ") +
                           QString::fromLatin1(kSakHostPolicyName);
            return status;
        }
    }
    return ERROR_SUCCESS;
}

// Whether the host policy is on under one key: 1 when the value is REG_DWORD 1, 0 when the key or
// value is absent (or says off), -1 when it cannot be read.
int hostPolicyPresenceAt(const QString& path) {
    RegKey key;
    const LSTATUS opened = openReadStatus(path, key);
    if (opened == ERROR_FILE_NOT_FOUND) {
        return 0;
    }
    if (opened != ERROR_SUCCESS) {
        return -1;
    }
    DWORD type = 0;
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    const LSTATUS read = RegQueryValueExW(key.get(),
                                          toW(QString::fromLatin1(kSakHostPolicyName)).c_str(),
                                          nullptr,
                                          &type,
                                          reinterpret_cast<BYTE*>(&value),
                                          &bytes);
    if (read == ERROR_FILE_NOT_FOUND) {
        return 0;
    }
    if (read != ERROR_SUCCESS) {
        return -1;
    }
    return type == REG_DWORD && value == 1 ? 1 : 0;
}

// Over every policy key: 1 when on under all of them, -1 when one cannot be read, else 0.
int hostPolicyPresence(const ExtensionInstallConfig& c) {
    int all = 1;
    for (const QString& path : hostPolicyKeys(c)) {
        const int at = hostPolicyPresenceAt(path);
        if (at < 0) {
            return -1;
        }
        all = std::min(all, at);
    }
    return all;
}

// Whether the value is set under any policy key (for telling a half turn-on from nothing at all).
int hostPolicyAnywhere(const ExtensionInstallConfig& c) {
    int any = 0;
    for (const QString& path : hostPolicyKeys(c)) {
        const int at = hostPolicyPresenceAt(path);
        if (at < 0) {
            return -1;
        }
        any = std::max(any, at);
    }
    return any;
}

// Delete @p path when it holds no value and no subkey: a policy key S.A.K. made and left empty.
// One that holds anything (another policy for the extension, an organization's) stays. True when it
// is gone or was never there.
bool removeKeyIfEmpty(const QString& path) {
    {
        RegKey key;
        const LSTATUS opened = openReadStatus(path, key);
        if (opened == ERROR_FILE_NOT_FOUND) {
            return true;
        }
        if (opened != ERROR_SUCCESS) {
            return false;
        }
        DWORD subkeys = 0;
        DWORD values = 0;
        if (RegQueryInfoKeyW(key.get(),
                             nullptr,
                             nullptr,
                             nullptr,
                             &subkeys,
                             nullptr,
                             nullptr,
                             &values,
                             nullptr,
                             nullptr,
                             nullptr,
                             nullptr) != ERROR_SUCCESS) {
            return false;
        }
        if (subkeys != 0 || values != 0) {
            return true;  // not S.A.K.'s to remove: it holds something else
        }
    }
    const LSTATUS del = RegDeleteKeyExW(HKEY_CURRENT_USER, toW(path).c_str(), KEY_WOW64_64KEY, 0);
    return del == ERROR_SUCCESS || del == ERROR_FILE_NOT_FOUND;
}

// The key @p levels above @p path ("a\b\c" one up is "a\b").
QString parentKey(const QString& path, int levels) {
    QString out = path;
    for (int i = 0; i < levels; ++i) {
        out = out.left(std::max<qsizetype>(out.lastIndexOf(QLatin1Char('\\')), 0));
    }
    return out;
}

// The policy keys S.A.K. makes under a browser's policy root: 3rdparty\extensions\<id>\policy.
constexpr int kHostPolicyKeyDepth = 4;

// What removing the host policy came to.
struct HostPolicyRemoval {
    bool m_touched{false};  // a value was removed
    bool m_failed{false};   // a value or a key S.A.K. made could not be removed
    bool m_denied{false};   // refused for want of rights: S.A.K. is not running as administrator
};

// Whether every policy key that exists can be changed: the rights are checked for all of them
// before any is touched, so a refusal leaves the policy exactly as it was in every browser.
bool hostPolicyWritable(const ExtensionInstallConfig& c) {
    for (const QString& path : hostPolicyKeys(c)) {
        RegKey key;
        const LSTATUS opened = RegOpenKeyExW(
            HKEY_CURRENT_USER, toW(path).c_str(), 0, KEY_READ | KEY_SET_VALUE, key.addr());
        if (opened == ERROR_ACCESS_DENIED) {
            return false;
        }
    }
    return true;
}

// Remove the value from one policy key, then each of the keys S.A.K.'s write made that is empty now
// (policy, <id>, extensions, 3rdparty), innermost first; never the browser's own policy root, and
// never a key that holds anything else. Absence is fine.
void removeHostPolicyAt(const QString& path, HostPolicyRemoval* out) {
    RegKey key;
    const LSTATUS opened = RegOpenKeyExW(
        HKEY_CURRENT_USER, toW(path).c_str(), 0, KEY_READ | KEY_SET_VALUE, key.addr());
    if (opened == ERROR_FILE_NOT_FOUND) {
        return;
    }
    if (opened != ERROR_SUCCESS) {
        out->m_failed = true;
        out->m_denied = out->m_denied || opened == ERROR_ACCESS_DENIED;
        return;
    }
    const LSTATUS del = RegDeleteValueW(key.get(),
                                        toW(QString::fromLatin1(kSakHostPolicyName)).c_str());
    if (del != ERROR_SUCCESS && del != ERROR_FILE_NOT_FOUND) {
        out->m_failed = true;
        out->m_denied = out->m_denied || del == ERROR_ACCESS_DENIED;
        return;
    }
    out->m_touched = out->m_touched || del == ERROR_SUCCESS;
    for (int up = 0; up < kHostPolicyKeyDepth; ++up) {
        if (!removeKeyIfEmpty(parentKey(path, up))) {
            out->m_failed = true;
            return;
        }
    }
}

// The host policy, from every browser's key. The rights are checked for all of them first, so a
// refusal leaves the policy exactly as it was everywhere.
HostPolicyRemoval removeHostPolicy(const ExtensionInstallConfig& c) {
    HostPolicyRemoval out;
    if (!hostPolicyWritable(c)) {
        out.m_failed = true;
        out.m_denied = true;
        return out;
    }
    for (const QString& path : hostPolicyKeys(c)) {
        removeHostPolicyAt(path, &out);
    }
    return out;
}

// What a technician does when a policy write or removal is refused for want of rights.
QString administratorStep(const QString& action) {
    return QStringLiteral(
               "Chrome's policies for the extension -- the one that lets it connect to S.A.K. "
               "Utility, and the one that installs it -- can be changed only by an administrator. "
               "Restart S.A.K. Utility as administrator (Run as Admin in the status bar), then "
               "turn browser control %1 again.")
        .arg(action);
}

// Remove our native host key entirely (the leaf key is exclusively ours). Absence is fine
// (already gone); any other error means the key -- and thus the native host -- remains.
void removeNativeHostKey(const QString& native_host_key_path, bool* touched, bool* failed) {
    const LSTATUS del =
        RegDeleteKeyExW(HKEY_CURRENT_USER, toW(native_host_key_path).c_str(), KEY_WOW64_64KEY, 0);
    if (del == ERROR_SUCCESS) {
        *touched = true;
    } else if (del != ERROR_FILE_NOT_FOUND) {
        *failed = true;
    }
}

// Chrome's extension install locations (extensions::mojom::ManifestLocation) as a profile's
// preferences record them, for the ones that tell a store copy from one loaded by hand.
constexpr int kLocationInternal = 1;              // installed from the store by the user
constexpr int kLocationUnpacked = 4;              // "Load unpacked"
constexpr int kLocationExternalPrefDownload = 6;  // installed by an external preference
constexpr int kLocationPolicyDownload = 7;        // force-installed by policy from an update URL
constexpr int kLocationCommandLine = 8;           // --load-extension
constexpr int kLocationExternalPolicy = 9;        // installed by policy from a file
// A profile's preferences run to a few megabytes at most; more than this is not Chrome's.
constexpr qint64 kMaxPreferencesBytes = qint64{64} * 1024 * 1024;

// The location a preferences file records for the shared extension: 0 when it names none, -1 when
// the file is there but cannot be read as Chrome's.
int extensionLocationIn(const QString& path) {
    QFile file(path);
    if (!file.exists()) {
        return 0;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        return -1;
    }
    const QByteArray raw = file.read(kMaxPreferencesBytes + 1);
    if (raw.size() > kMaxPreferencesBytes) {
        return -1;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (!doc.isObject()) {
        return -1;
    }
    const QJsonValue entry = doc.object()
                                 .value(QStringLiteral("extensions"))
                                 .toObject()
                                 .value(QStringLiteral("settings"))
                                 .toObject()
                                 .value(QString::fromLatin1(kBrowserExtensionId));
    return entry.isObject() ? entry.toObject().value(QStringLiteral("location")).toInt(0) : 0;
}

void noteLocation(int location, ExtensionCopies* copies) {
    switch (location) {
    case kLocationInternal:
    case kLocationExternalPrefDownload:
    case kLocationPolicyDownload:
    case kLocationExternalPolicy:
        copies->from_store = true;
        break;
    case kLocationUnpacked:
    case kLocationCommandLine:
        copies->by_hand = true;
        break;
    case -1:
        copies->unreadable = true;
        break;
    default:
        break;
    }
}

// Every profile folder under a browser's user data folder ("Default", "Profile 1", ...) records
// its extensions in Preferences and Secure Preferences; both are read.
ExtensionCopies scanProfiles(const QString& user_data_dir) {
    ExtensionCopies copies;
    if (user_data_dir.isEmpty()) {
        return copies;
    }
    const QFileInfoList profiles =
        QDir(user_data_dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo& profile : profiles) {
        const QDir folder(profile.absoluteFilePath());
        for (const QString& name :
             {QStringLiteral("Secure Preferences"), QStringLiteral("Preferences")}) {
            noteLocation(extensionLocationIn(folder.filePath(name)), &copies);
        }
    }
    return copies;
}

// Whether a policy key holds any value (forcelist) or blocks every extension or ours (blocklist).
bool policyListHas(HKEY root, const QString& subkey, bool any_value) {
    RegKey key;
    if (RegOpenKeyExW(root, toW(subkey).c_str(), 0, KEY_READ, key.addr()) != ERROR_SUCCESS) {
        return false;
    }
    bool enum_ok = false;
    const auto values = enumStringValues(key.get(), &enum_ok);
    if (any_value) {
        return !values.empty();
    }
    return std::ranges::any_of(values, [](const RegValue& v) {
        return v.m_data == QStringLiteral("*") ||
               v.m_data == QString::fromLatin1(kBrowserExtensionId);
    });
}

// Fill @p field with @p value when the configuration left it empty.
void defaultTo(QString& field, const QString& value) {
    if (field.isEmpty()) {
        field = value;
    }
}

// The release's manual-install folder beside the program.
QString defaultUnpackedDir() {
    return currentExeFilePath().isEmpty()
               ? QString()
               : QDir(appDir()).filePath(QString::fromLatin1(kUnpackedExtensionFolderName));
}

// A folder under %LOCALAPPDATA% (a browser's profiles; read only, to find the copies of the
// extension), or empty when the variable is not set.
QString localAppDataPath(const QString& relative) {
    const QString local_app_data = qEnvironmentVariable("LOCALAPPDATA");
    return local_app_data.isEmpty() ? QString() : QDir(local_app_data).filePath(relative);
}

// The generated files, the relay's sighting of the extension, and any file an older S.A.K. left
// (its update manifest, %LOCALAPPDATA%/SAK), so turning browser control off leaves nothing of it
// on the PC. False when one could not be removed: the uninstall is then incomplete, and says so.
bool removeBrowserControlFiles(const ExtensionInstallConfig& c) {
    bool all_gone = no_follow::removeTree(updateXmlPath(c)).has_value();
    all_gone = no_follow::removeTree(hostManifestPath(c)).has_value() && all_gone;
    if (!c.sighting_path.isEmpty()) {
        all_gone = no_follow::removeTree(c.sighting_path).has_value() && all_gone;
    }
    return removeLegacyFiles(c) && all_gone;
}

// Whether a Chrome or Edge profile already holds the extension, however it got there.
bool holdsTheExtension(const ExtensionCopies& copies) {
    return copies.from_store || copies.by_hand || copies.in_edge;
}

}  // namespace

BrowserExtensionInstaller::BrowserExtensionInstaller(ExtensionInstallConfig config)
    : config_(std::move(config)) {
    defaultTo(config_.data_dir, defaultDataDir());
    defaultTo(config_.legacy_dir, defaultLegacyDir());
    // The app binary is itself the Chrome native messaging host (folded win32 MCP): Chrome
    // launches it with the extension origin, and main() runs the relay.
    defaultTo(config_.host_exe_path, currentExeFilePath());
    defaultTo(config_.forcelist_key_path,
              QStringLiteral("Software\\Policies\\Google\\Chrome\\ExtensionInstallForcelist"));
    const QString policy_tail = QStringLiteral("\\3rdparty\\extensions\\") +
                                QString::fromLatin1(kBrowserExtensionId) +
                                QStringLiteral("\\policy");
    defaultTo(config_.host_policy_key_path,
              QStringLiteral("Software\\Policies\\Google\\Chrome") + policy_tail);
    defaultTo(config_.edge_host_policy_key_path,
              QStringLiteral("Software\\Policies\\Microsoft\\Edge") + policy_tail);
    defaultTo(config_.sighting_path, defaultSightingPath());
    defaultTo(config_.unpacked_dir, defaultUnpackedDir());
    defaultTo(config_.chrome_user_data_dir,
              localAppDataPath(QStringLiteral("Google/Chrome/User Data")));
    defaultTo(config_.edge_user_data_dir,
              localAppDataPath(QStringLiteral("Microsoft/Edge/User Data")));
    defaultTo(config_.machine_policy_key_path,
              QStringLiteral("SOFTWARE\\Policies\\Google\\Chrome"));
    defaultTo(config_.native_host_key_path,
              QStringLiteral("Software\\Google\\Chrome\\NativeMessagingHosts\\") +
                  QString::fromLatin1(kNativeHostName));
    defaultTo(config_.edge_native_host_key_path,
              QStringLiteral("Software\\Microsoft\\Edge\\NativeMessagingHosts\\") +
                  QString::fromLatin1(kNativeHostName));
}

QString nativeHostRegistrationNote(const QString& registered_exe, const QString& running_exe) {
    if (registered_exe.isEmpty()) {
        return {};
    }
    const QString registered = QDir::cleanPath(QDir::fromNativeSeparators(registered_exe));
    const QString running = QDir::cleanPath(QDir::fromNativeSeparators(running_exe));
    if (registered.compare(running, Qt::CaseInsensitive) == 0) {
        return {};
    }
    return QStringLiteral(
               "Chrome's native-messaging host is registered to %1, but this server is %2. "
               "Chrome starts the registered executable, and the relay it starts refuses a "
               "bridge served by a different copy of S.A.K. Utility, so no browser tool can "
               "reach the extension until they match. Install the browser extension again from "
               "this copy of S.A.K. Utility to re-register it.")
        .arg(QDir::toNativeSeparators(registered), QDir::toNativeSeparators(running));
}

QString BrowserExtensionInstaller::registeredHostExecutable() const {
    // The registry names a manifest; the manifest names the executable.
    RegKey key;
    if (openReadStatus(config_.native_host_key_path, key) != ERROR_SUCCESS) {
        return {};
    }
    QString manifest_path;
    if (readStringStatus(key.get(), nullptr, manifest_path) != ERROR_SUCCESS ||
        manifest_path.isEmpty()) {
        return {};
    }
    QFile file(manifest_path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QJsonParseError parse_error;
    const QJsonDocument document = QJsonDocument::fromJson(file.read(kMaxHostManifestBytes),
                                                           &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        return {};
    }
    return document.object().value(QStringLiteral("path")).toString();
}

QString BrowserExtensionInstaller::runningHostExecutable() {
    return currentExeFilePath();
}

QString storeForcelistData() {
    return QString::fromLatin1(kBrowserExtensionId) + QStringLiteral(";") +
           QString::fromLatin1(kChromeWebStoreUpdateUrl);
}

namespace {

// A browser's executable as Windows registers it under App Paths\<exe_name>.
QString registeredAppPath(const QString& exe_name) {
    const QString subkey =
        (QStringLiteral("SOFTWARE/Microsoft/Windows/CurrentVersion/App Paths/") + exe_name)
            .replace(QLatin1Char('/'), QLatin1Char('\\'));
    for (auto* const root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        RegKey key;
        if (RegOpenKeyExW(root, toW(subkey).c_str(), 0, KEY_READ, key.addr()) != ERROR_SUCCESS) {
            continue;
        }
        QString path;
        if (readStringStatus(key.get(), nullptr, path) == ERROR_SUCCESS &&
            QFileInfo(path).isFile()) {
            return QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
        }
    }
    return {};
}

}  // namespace

QString chromeExecutablePath() {
    return registeredAppPath(QStringLiteral("chrome.exe"));
}

QString edgeExecutablePath() {
    return registeredAppPath(QStringLiteral("msedge.exe"));
}

bool BrowserExtensionInstaller::unpackedExtensionPresent() const {
    // A regular file, not merely a path: the folder is only usable with its manifest.
    return !config_.unpacked_dir.isEmpty() &&
           QFileInfo(QDir(config_.unpacked_dir).filePath(QStringLiteral("manifest.json"))).isFile();
}

ExtensionCopies BrowserExtensionInstaller::installedCopies() const {
    ExtensionCopies copies = scanProfiles(config_.chrome_user_data_dir);
    // Edge's copies are kept apart: a copy in Edge beside a store copy in Chrome is not two copies
    // in one browser.
    const ExtensionCopies edge = scanProfiles(config_.edge_user_data_dir);
    copies.in_edge = edge.from_store || edge.by_hand;
    copies.unreadable = copies.unreadable || edge.unreadable;
    return copies;
}

bool BrowserExtensionInstaller::organizationControlsExtensions() const {
    // Chrome takes a policy from the machine over the same policy from the user, so a machine
    // force-install list replaces the user entry S.A.K. writes, and a machine blocklist of every
    // extension (or of this one) keeps the store copy out.
    auto* const root = config_.machine_policy_in_hkcu ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
    const QString base = config_.machine_policy_key_path;
    return policyListHas(root, base + QStringLiteral("\\ExtensionInstallForcelist"), true) ||
           policyListHas(root, base + QStringLiteral("\\ExtensionInstallBlocklist"), false);
}

// Host manifest, legacy files, host registration and the retired extension's entries: what both
// a turn-on and a manual install need. Empty result summary means it all went.
ExtensionInstallResult BrowserExtensionInstaller::prepareHost() {
    // The extension's host policy first: it needs an administrator, and a turn-on S.A.K. cannot
    // finish must leave nothing else behind.
    QString err;
    if (const LSTATUS policy = writeHostPolicy(config_, &err); policy != ERROR_SUCCESS) {
        if (policy == ERROR_ACCESS_DENIED) {
            return failure(QStringLiteral("Turning browser control on needs administrator rights"),
                           err,
                           administratorStep(QStringLiteral("on")));
        }
        return failure(QStringLiteral("Could not set the extension's browser policy"),
                       err,
                       retryStep());
    }
    if (!writeDataFile(config_,
                       QFileInfo(hostManifestPath(config_)).fileName(),
                       buildHostManifest(config_.host_exe_path),
                       &err)) {
        return failure(QStringLiteral("Could not write native host manifest"), err, retryStep());
    }
    // What an older S.A.K. left: files in %LOCALAPPDATA%/SAK, and an update manifest beside the
    // host manifest for its own (retired) extension.
    (void)removeLegacyFiles(config_);
    // Best effort, as removeLegacyFiles: the retired extension's update manifest names an
    // extension whose policy entry is removed below, so a copy left behind is never read.
    std::ignore = no_follow::removeTree(updateXmlPath(config_));
    if (!registerNativeHostKey(config_)) {
        return failure(QStringLiteral("Could not register native host key"),
                       config_.native_host_key_path,
                       retryStep());
    }
    // The retired extension would otherwise stay force-installed beside the shared one.
    const ForcelistRemoval retired = removeForcelistEntries(config_.forcelist_key_path,
                                                            isRetiredForcelistData);
    if (retired.m_read_error || retired.m_failed) {
        return failure(QStringLiteral("Could not remove the old extension's policy entry"),
                       config_.forcelist_key_path,
                       retryStep());
    }
    return {};
}

ExtensionInstallResult BrowserExtensionInstaller::install() {
    if (ExtensionInstallResult prepared = prepareHost(); !prepared.summary.isEmpty()) {
        return prepared;
    }
    ExtensionInstallResult r;
    r.ok = true;
    const ExtensionCopies copies = installedCopies();
    if (copies.from_store || copies.by_hand) {
        // Chrome already has the extension (Chrome Control MCP's, or one loaded by hand): S.A.K.
        // uses that copy, and writes no policy that would install it a second time -- or take it
        // away from Chrome Control MCP when browser control is turned off.
        r.summary = QStringLiteral("Browser extension already in Chrome");
        r.detail = QStringLiteral("native host registered; using the copy Chrome already has");
        // A running Chrome reads the new policy only on its own schedule (seen on testpc2: not
        // within two minutes), so the copy it already has connects after a restart.
        r.next_step = QStringLiteral(
            "Close Chrome completely (every window) and open it again: Chrome reads the setting "
            "that lets the extension connect to S.A.K. when it starts.");
        return r;
    }
    QString fail_detail;
    if (!writeForcelistEntry(config_, &fail_detail)) {
        return failure(QStringLiteral("Could not write force-install policy entry"),
                       fail_detail,
                       retryStep());
    }
    r.summary = QStringLiteral("Browser extension installed");
    r.detail = QStringLiteral("id ") + QString::fromLatin1(kBrowserExtensionId) +
               QStringLiteral("; Chrome Web Store force-install + native host registered.");
    r.next_step = QStringLiteral(
        "Close Chrome completely (every window) and open it again. Chrome installs the extension "
        "from the Chrome Web Store within a minute.");
    return r;
}

ExtensionInstallResult BrowserExtensionInstaller::registerHostOnly() {
    if (ExtensionInstallResult prepared = prepareHost(); !prepared.summary.isEmpty()) {
        return prepared;
    }
    ExtensionInstallResult r;
    r.ok = true;
    r.summary = QStringLiteral("Native host registered for a manual install");
    r.detail = QStringLiteral("no policy entry written");
    r.next_step = QStringLiteral(
        "In Chrome's Extensions page: turn on Developer mode, click Load unpacked, and pick the "
        "browser-extension folder. Then close Chrome completely and open it again, so it reads "
        "the setting that lets the extension connect to S.A.K.");
    return r;
}

// Not const by design: it is the semantic pair of the (mutating) install(), and both perform an
// external registry/filesystem mutation even though neither writes a data member.
ExtensionInstallResult BrowserExtensionInstaller::uninstall() const {
    // The host policy first: it is what lets the extension reach S.A.K.'s host, and removing it
    // needs an administrator. Refused for want of rights, nothing else is touched, so the setup is
    // never left half off.
    const HostPolicyRemoval policy = removeHostPolicy(config_);
    if (policy.m_denied) {
        return failure(QStringLiteral("Turning browser control off needs administrator rights"),
                       config_.host_policy_key_path,
                       administratorStep(QStringLiteral("off")));
    }
    const ForcelistRemoval fl = removeForcelistEntries(config_.forcelist_key_path,
                                                       isOurForcelistData);
    if (fl.m_read_error) {
        return failure(QStringLiteral("Could not read Chrome policy to uninstall"),
                       config_.forcelist_key_path,
                       QStringLiteral("Nothing was removed. Check that your account can read "
                                      "its own registry settings, then turn browser control off "
                                      "again."));
    }
    bool touched = fl.m_touched || policy.m_touched;
    bool failed = fl.m_failed || policy.m_failed;
    removeNativeHostKey(config_.native_host_key_path, &touched, &failed);
    if (!config_.edge_native_host_key_path.isEmpty()) {
        removeNativeHostKey(config_.edge_native_host_key_path, &touched, &failed);
    }
    failed = !removeBrowserControlFiles(config_) || failed;

    if (failed) {
        return failure(QStringLiteral("Browser extension uninstall incomplete: the force-install "
                                      "policy or native host could not be fully removed"),
                       QStringLiteral("id ") + QString::fromLatin1(kBrowserExtensionId),
                       QStringLiteral("Close Chrome, make sure S.A.K. Utility is running as "
                                      "administrator, and turn browser control off again."));
    }
    ExtensionInstallResult r;
    r.ok = true;
    r.summary = touched ? QStringLiteral("Browser extension uninstalled")
                        : QStringLiteral("Browser extension was not installed");
    r.detail = QStringLiteral(
        "removed S.A.K.'s force-install policy entries, the extension's host policy and the "
        "native host");
    r.next_step = fl.m_touched
                      ? QStringLiteral("Chrome removes the extension the next time it starts.")
                      : QStringLiteral(
                            "The extension stays in Chrome, because S.A.K. did not install it; "
                            "remove it on Chrome's Extensions page if you no longer want it.");
    return r;
}

namespace {

// What state() decides from, each 1 present, 0 absent, -1 unreadable.
struct SetupPresence {
    int m_current{0};          // the shared extension's force-install entry
    int m_any_ours{0};         // that or the retired extension's
    int m_host{0};             // the native host registration
    int m_policy{0};           // the host policy, in every browser it is set for
    int m_policy_anywhere{0};  // the host policy, in any of them
};

SetupPresence readSetupPresence(const ExtensionInstallConfig& c) {
    return SetupPresence{
        .m_current = forcelistPresence(c, isCurrentForcelistData),
        .m_any_ours = forcelistPresence(c, isOurForcelistData),
        .m_host = nativeHostPresence(c),
        .m_policy = hostPolicyPresence(c),
        .m_policy_anywhere = hostPolicyAnywhere(c),
    };
}

bool anyUnreadable(const SetupPresence& p) {
    return std::min({p.m_current, p.m_any_ours, p.m_host, p.m_policy, p.m_policy_anywhere}) < 0;
}

}  // namespace

ExtensionInstallState BrowserExtensionInstaller::state() const {
    // A key that opens with anything other than success-or-absence is a genuine read error
    // (e.g. an ACL denying read); report Error instead of silently downgrading to
    // NotInstalled, which would mask a real force-install we simply could not see.
    const SetupPresence p = readSetupPresence(config_);
    if (anyUnreadable(p)) {
        return ExtensionInstallState::Error;
    }
    // The extension reaches the host only while its policy is on, in every browser S.A.K. set it
    // for: a setup without it (an interrupted turn-on, or one made before the policy existed) is
    // only partly set up, and Finish setup writes it.
    const bool extension_coming = p.m_current == 1 || holdsTheExtension(installedCopies());
    if (p.m_host == 1 && p.m_policy == 1 && extension_coming) {
        return ExtensionInstallState::Installed;
    }
    if (p.m_host == 1 || p.m_any_ours == 1 || p.m_policy_anywhere == 1) {
        return ExtensionInstallState::Partial;
    }
    return ExtensionInstallState::NotInstalled;
}

QString BrowserExtensionInstaller::stateString() const {
    switch (state()) {
    case ExtensionInstallState::Installed:
        return QStringLiteral("installed");
    case ExtensionInstallState::NotInstalled:
        return QStringLiteral("not_installed");
    case ExtensionInstallState::Partial:
        return QStringLiteral("partial");
    case ExtensionInstallState::Error:
        return QStringLiteral("error");
    }
    return QStringLiteral("error");
}

}  // namespace sak::win32mcp
