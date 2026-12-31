// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file system_records.cpp
/// @brief Live registry and file reads for Advanced Uninstall's record scanners.

#include "sak/system_records.h"

#include "sak/hive_lease.h"
#include "sak/no_follow_fs.h"

#include <QDir>
#include <QFileInfo>

#include <array>
#include <cstring>
#include <vector>

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#pragma comment(lib, "advapi32.lib")

namespace sak {

namespace {

constexpr DWORD kRegistryNameChars = 16'384;  // the longest key or value name Windows allows
constexpr int kDwordBytes = 4;
constexpr int kUtf16UnitBytes = 2;
constexpr qsizetype kLongPathPrefixLength = 4;
constexpr std::size_t kRegistryPrefixCount = 8;  // four roots, each spelled two ways

HKEY rootHandle(RegistryRoot root) {
    switch (root) {
    case RegistryRoot::LocalMachine:
        return HKEY_LOCAL_MACHINE;
    case RegistryRoot::CurrentUser:
        return HKEY_CURRENT_USER;
    case RegistryRoot::ClassesRoot:
        return HKEY_CLASSES_ROOT;
    case RegistryRoot::Users:
        return HKEY_USERS;
    }
    return nullptr;
}

/// @p path as Windows names it: under HKEY_USERS, a leased account's SID is its lease key.
QString windowsPath(RegistryRoot root, const QString& path) {
    return root == RegistryRoot::Users ? leasedUsersPath(path) : path;
}

REGSAM viewFlag(RegistryView view) {
    return view == RegistryView::Wow32 ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
}

ReadStatus statusOf(LONG rc) {
    if (rc == ERROR_SUCCESS) {
        return ReadStatus::Ok;
    }
    return rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND ? ReadStatus::NotFound
                                                                    : ReadStatus::Failed;
}

/// An open key, closed on leaving scope.
class OpenKey {
public:
    OpenKey(RegistryRoot root, const QString& path, RegistryView view, REGSAM access) {
        const QString windows_path = windowsPath(root, path);
        m_status = RegOpenKeyExW(rootHandle(root),
                                 reinterpret_cast<LPCWSTR>(windows_path.utf16()),
                                 0,
                                 access | viewFlag(view),
                                 &m_key);
    }
    ~OpenKey() {
        if (m_key != nullptr) {
            RegCloseKey(m_key);
        }
    }
    OpenKey(const OpenKey&) = delete;
    OpenKey& operator=(const OpenKey&) = delete;
    OpenKey(OpenKey&&) = delete;
    OpenKey& operator=(OpenKey&&) = delete;
    [[nodiscard]] LONG status() const { return m_status; }
    [[nodiscard]] HKEY get() const { return m_key; }

private:
    HKEY m_key = nullptr;
    LONG m_status = ERROR_INVALID_HANDLE;
};

/// Read value @p index of @p key into @p out. ERROR_NO_MORE_ITEMS ends an enumeration.
LONG readValueAt(HKEY key, DWORD index, RegistryValue& out) {
    std::vector<wchar_t> name(kRegistryNameChars);
    DWORD name_chars = kRegistryNameChars;
    DWORD type = 0;
    DWORD data_bytes = 0;
    LONG rc =
        RegEnumValueW(key, index, name.data(), &name_chars, nullptr, &type, nullptr, &data_bytes);
    if (rc != ERROR_SUCCESS) {
        return rc;
    }
    QByteArray data(static_cast<qsizetype>(data_bytes), '\0');
    name_chars = kRegistryNameChars;
    DWORD size = data_bytes;
    rc = RegEnumValueW(key,
                       index,
                       name.data(),
                       &name_chars,
                       nullptr,
                       &type,
                       reinterpret_cast<LPBYTE>(data.data()),
                       &size);
    if (rc != ERROR_SUCCESS) {
        return rc;  // ERROR_MORE_DATA: it grew between the two calls; the caller fails the read
    }
    data.truncate(static_cast<qsizetype>(size));
    out.name = QString::fromWCharArray(name.data(), static_cast<int>(name_chars));
    out.type = type;
    out.raw = std::move(data);
    return ERROR_SUCCESS;
}

}  // namespace

QString RegistryValue::text() const {
    const auto kind = static_cast<RegistryValueType>(type);
    if (kind != RegistryValueType::String && kind != RegistryValueType::ExpandString &&
        kind != RegistryValueType::MultiString) {
        return {};
    }
    const QString value = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData()),
                                             raw.size() / kUtf16UnitBytes);
    if (kind == RegistryValueType::MultiString) {
        const QStringList parts = value.split(QChar(u'\0'), Qt::SkipEmptyParts);
        return parts.join(QLatin1Char('\n'));
    }
    const qsizetype nul = value.indexOf(QChar(u'\0'));
    return nul < 0 ? value : value.left(nul);
}

std::optional<std::uint32_t> RegistryValue::dword() const {
    const auto kind = static_cast<RegistryValueType>(type);
    if ((kind != RegistryValueType::Dword && kind != RegistryValueType::Binary) ||
        raw.size() != kDwordBytes) {
        return std::nullopt;
    }
    std::uint32_t number = 0;
    std::memcpy(&number, raw.constData(), sizeof(number));
    return number;
}

RegistryValue RegistryValue::fromText(const QString& name, const QString& value) {
    RegistryValue out;
    out.name = name;
    out.type = static_cast<std::uint32_t>(RegistryValueType::String);
    const QString terminated = value + QChar(u'\0');
    out.raw = QByteArray(reinterpret_cast<const char*>(terminated.utf16()),
                         terminated.size() * kUtf16UnitBytes);
    return out;
}

RegistryValue RegistryValue::fromDword(const QString& name, std::uint32_t value) {
    RegistryValue out;
    out.name = name;
    out.type = static_cast<std::uint32_t>(RegistryValueType::Dword);
    out.raw = QByteArray(reinterpret_cast<const char*>(&value), sizeof(value));
    return out;
}

RecordRead<QStringList> LiveSystemRecords::subkeys(RegistryRoot root,
                                                   const QString& path,
                                                   RegistryView view) const {
    const OpenKey key(root, path, view, KEY_ENUMERATE_SUB_KEYS);
    if (key.status() != ERROR_SUCCESS) {
        return {.status = statusOf(key.status()), .value = {}};
    }
    QStringList names;
    std::vector<wchar_t> name(kRegistryNameChars);
    for (DWORD index = 0;; ++index) {
        DWORD chars = kRegistryNameChars;
        const LONG rc = RegEnumKeyExW(
            key.get(), index, name.data(), &chars, nullptr, nullptr, nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (rc != ERROR_SUCCESS) {
            return {.status = ReadStatus::Failed, .value = {}};
        }
        names.append(QString::fromWCharArray(name.data(), static_cast<int>(chars)));
    }
    return {.status = ReadStatus::Ok, .value = names};
}

RecordRead<QVector<RegistryValue>> LiveSystemRecords::values(RegistryRoot root,
                                                             const QString& path,
                                                             RegistryView view) const {
    const OpenKey key(root, path, view, KEY_QUERY_VALUE);
    if (key.status() != ERROR_SUCCESS) {
        return {.status = statusOf(key.status()), .value = {}};
    }
    QVector<RegistryValue> out;
    for (DWORD index = 0;; ++index) {
        RegistryValue entry;
        const LONG rc = readValueAt(key.get(), index, entry);
        if (rc == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (rc != ERROR_SUCCESS) {
            return {.status = ReadStatus::Failed, .value = {}};
        }
        out.append(entry);
    }
    return {.status = ReadStatus::Ok, .value = out};
}

RecordRead<RegistryValue> LiveSystemRecords::value(RegistryRoot root,
                                                   const QString& path,
                                                   RegistryView view,
                                                   const QString& name) const {
    const OpenKey key(root, path, view, KEY_QUERY_VALUE);
    if (key.status() != ERROR_SUCCESS) {
        return {.status = statusOf(key.status()), .value = {}};
    }
    DWORD type = 0;
    DWORD bytes = 0;
    const auto* value_name = reinterpret_cast<LPCWSTR>(name.utf16());
    LONG rc = RegQueryValueExW(key.get(), value_name, nullptr, &type, nullptr, &bytes);
    if (rc != ERROR_SUCCESS) {
        return {.status = statusOf(rc), .value = {}};
    }
    QByteArray data(static_cast<qsizetype>(bytes), '\0');
    rc = RegQueryValueExW(
        key.get(), value_name, nullptr, &type, reinterpret_cast<LPBYTE>(data.data()), &bytes);
    if (rc != ERROR_SUCCESS) {
        return {.status = ReadStatus::Failed, .value = {}};
    }
    data.truncate(static_cast<qsizetype>(bytes));
    RegistryValue out;
    out.name = name;
    out.type = type;
    out.raw = std::move(data);
    return {.status = ReadStatus::Ok, .value = out};
}

bool LiveSystemRecords::isFile(const QString& path) const {
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool LiveSystemRecords::isDirectory(const QString& path) const {
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(path.utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

RecordRead<QStringList> LiveSystemRecords::listDirectory(const QString& path) const {
    const QDir dir(path);
    if (!dir.exists()) {
        return {.status = ReadStatus::NotFound, .value = {}};
    }
    if (!dir.isReadable()) {
        return {.status = ReadStatus::Failed, .value = {}};
    }
    return {
        .status = ReadStatus::Ok,
        .value =
            dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System),
    };
}

RecordRead<QByteArray> LiveSystemRecords::readFile(const QString& path, qint64 max_bytes) const {
    // The file's own bytes, by Win32 and not QFile: Qt treats a .lnk shortcut as a link to its
    // target, so QFile::size() of "Remote Desktop Connection.lnk" was mstsc.exe's (over the cap)
    // and every integration scan on a clean Windows 11 reported that shortcut unreadable.
    const sak::no_follow::UniqueHandle file(
        CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
                    GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL,
                    nullptr));
    if (!file.valid()) {
        const DWORD error = GetLastError();
        const bool missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        return {.status = missing ? ReadStatus::NotFound : ReadStatus::Failed, .value = {}};
    }
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file.get(), &size) == 0 || size.QuadPart > max_bytes) {
        return {.status = ReadStatus::Failed, .value = {}};
    }
    QByteArray data(static_cast<qsizetype>(size.QuadPart), Qt::Uninitialized);
    qsizetype filled = 0;
    while (filled < data.size()) {
        DWORD read = 0;
        const auto wanted = static_cast<DWORD>(data.size() - filled);
        if (ReadFile(file.get(), data.data() + filled, wanted, &read, nullptr) == 0) {
            return {.status = ReadStatus::Failed, .value = {}};
        }
        if (read == 0) {
            break;  // the file shrank while it was read: what was there is what it holds
        }
        filled += static_cast<qsizetype>(read);
    }
    data.truncate(filled);
    return {.status = ReadStatus::Ok, .value = data};
}

QString LiveSystemRecords::windowsDirectory() const {
    std::array<wchar_t, MAX_PATH> buffer{};
    const UINT chars = GetSystemWindowsDirectoryW(buffer.data(), MAX_PATH);
    if (chars == 0 || chars >= MAX_PATH) {
        return {};
    }
    return QString::fromWCharArray(buffer.data(), static_cast<int>(chars));
}

namespace {

/// Whether @p sid is one of the accounts that administer Windows: Administrators, SYSTEM, or
/// TrustedInstaller (the service SID Windows owns its own and Program Files' folders with).
bool isAdministeringSid(PSID sid) {
    if (IsWellKnownSid(sid, WinBuiltinAdministratorsSid) != FALSE ||
        IsWellKnownSid(sid, WinLocalSystemSid) != FALSE) {
        return true;
    }
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(sid, &text) == FALSE) {
        return false;
    }
    // NT SERVICE\TrustedInstaller
    const bool trusted_installer =
        QString::fromWCharArray(text) ==
        QLatin1String("S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464");
    LocalFree(text);
    return trusted_installer;
}

/// Whether an ACE that applies to the object itself lets an account other than an administering
/// one change it.
bool aceLetsAnotherChange(const ACE_HEADER* header) {
    constexpr ACCESS_MASK kChangeRights = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA |
                                          FILE_WRITE_ATTRIBUTES | FILE_DELETE_CHILD | DELETE |
                                          WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
    if (header->AceType != ACCESS_ALLOWED_ACE_TYPE || (header->AceFlags & INHERIT_ONLY_ACE) != 0) {
        return false;  // a deny, or one that only passes to what is created inside
    }
    const auto* ace = reinterpret_cast<const ACCESS_ALLOWED_ACE*>(header);
    // IsWellKnownSid and ConvertSidToStringSidW take a non-const PSID and only read it.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast) ; the SID APIs take PSID and only read
    auto* sid = const_cast<DWORD*>(&ace->SidStart);
    return (ace->Mask & kChangeRights) != 0 && !isAdministeringSid(sid);
}

}  // namespace

bool LiveSystemRecords::onlyAdministratorsCanChange(const QString& path) const {
    PSID owner = nullptr;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD rc = GetNamedSecurityInfoW(reinterpret_cast<LPCWSTR>(path.utf16()),
                                           SE_FILE_OBJECT,
                                           OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                           &owner,
                                           nullptr,
                                           &dacl,
                                           nullptr,
                                           &descriptor);
    if (rc != ERROR_SUCCESS) {
        return false;
    }
    // A missing DACL grants everyone everything.
    bool only_administrators = owner != nullptr && dacl != nullptr && isAdministeringSid(owner);
    for (DWORD index = 0; only_administrators && index < dacl->AceCount; ++index) {
        void* header = nullptr;
        only_administrators = GetAce(dacl, index, &header) != FALSE &&
                              !aceLetsAnotherChange(static_cast<const ACE_HEADER*>(header));
    }
    LocalFree(descriptor);
    return only_administrators;
}

QString LiveSystemRecords::currentUserSid() const {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == FALSE) {
        return {};
    }
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    std::vector<BYTE> buffer(bytes);
    QString out;
    if (bytes > 0 && GetTokenInformation(token, TokenUser, buffer.data(), bytes, &bytes) != FALSE) {
        LPWSTR text = nullptr;
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
        if (ConvertSidToStringSidW(user->User.Sid, &text) != FALSE) {
            out = QString::fromWCharArray(text);
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return out;
}

bool LiveSystemRecords::createKey(RegistryRoot root, const QString& path, RegistryView view) {
    HKEY key = nullptr;
    const QString windows_path = windowsPath(root, path);
    const LONG rc = RegCreateKeyExW(rootHandle(root),
                                    reinterpret_cast<LPCWSTR>(windows_path.utf16()),
                                    0,
                                    nullptr,
                                    REG_OPTION_NON_VOLATILE,
                                    KEY_CREATE_SUB_KEY | viewFlag(view),
                                    nullptr,
                                    &key,
                                    nullptr);
    if (rc != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(key);
    return true;
}

bool LiveSystemRecords::setValue(RegistryRoot root,
                                 const QString& path,
                                 RegistryView view,
                                 const RegistryValue& value) {
    const OpenKey key(root, path, view, KEY_SET_VALUE);
    if (key.status() != ERROR_SUCCESS) {
        return false;
    }
    return RegSetValueExW(key.get(),
                          reinterpret_cast<LPCWSTR>(value.name.utf16()),
                          0,
                          value.type,
                          reinterpret_cast<const BYTE*>(value.raw.constData()),
                          static_cast<DWORD>(value.raw.size())) == ERROR_SUCCESS;
}

std::optional<RegistryLocation> parseRegistryLocation(const QString& full_key_path) {
    struct Prefix {
        const char* text;
        RegistryRoot root;
    };
    static const std::array<Prefix, kRegistryPrefixCount> kPrefixes = {
        {
            {.text = "HKEY_LOCAL_MACHINE\\", .root = RegistryRoot::LocalMachine},
            {.text = "HKEY_CURRENT_USER\\", .root = RegistryRoot::CurrentUser},
            {.text = "HKEY_CLASSES_ROOT\\", .root = RegistryRoot::ClassesRoot},
            {.text = "HKEY_USERS\\", .root = RegistryRoot::Users},
            {.text = "HKLM\\", .root = RegistryRoot::LocalMachine},
            {.text = "HKCU\\", .root = RegistryRoot::CurrentUser},
            {.text = "HKCR\\", .root = RegistryRoot::ClassesRoot},
            {.text = "HKU\\", .root = RegistryRoot::Users},
        },
    };
    const QString trimmed = full_key_path.trimmed();
    for (const Prefix& prefix : kPrefixes) {
        const QLatin1StringView text(prefix.text);
        if (trimmed.startsWith(text, Qt::CaseInsensitive)) {
            return RegistryLocation{.root = prefix.root, .path = trimmed.mid(text.size())};
        }
    }
    return std::nullopt;
}

QString registryRootName(RegistryRoot root) {
    switch (root) {
    case RegistryRoot::LocalMachine:
        return QStringLiteral("HKLM");
    case RegistryRoot::CurrentUser:
        return QStringLiteral("HKCU");
    case RegistryRoot::ClassesRoot:
        return QStringLiteral("HKCR");
    case RegistryRoot::Users:
        return QStringLiteral("HKU");
    }
    return {};
}

QString comparableRecordPath(const QString& path) {
    QString out = path.trimmed();
    out.replace(QLatin1Char('/'), QLatin1Char('\\'));
    if (out.startsWith(QLatin1String(R"(\\?\)"))) {
        out = out.mid(kLongPathPrefixLength);
    }
    while (out.endsWith(QLatin1Char('\\'))) {
        out.chop(1);
    }
    return out.toLower();
}

bool recordPathIsWithin(const QString& inner, const QString& outer) {
    if (outer.isEmpty()) {
        return false;
    }
    return inner == outer || inner.startsWith(outer + QLatin1Char('\\'));
}

}  // namespace sak
