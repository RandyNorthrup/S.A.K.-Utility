// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <optional>

/// @file system_records.h
/// @brief The registry and file reads Advanced Uninstall's record scanners make, behind one seam.
///
/// What an installer recorded (Windows Installer's component database, an Inno Setup or NSIS
/// log, App Paths, SharedDLLs) and what ties a program into Windows (services, tasks, COM, ...)
/// are read through SystemRecords, never through the Win32 API directly. The live implementation
/// (LiveSystemRecords) reads this PC; the unit suites hand the scanners a fake, since a test may
/// not depend on what happens to be installed on the PC it runs on. The few writes here exist for
/// one caller: putting back what the change journal recorded (undo).
namespace sak {

/// A registry root. Users is HKEY_USERS: the hives of the accounts that are signed in.
enum class RegistryRoot : std::uint8_t {
    LocalMachine,
    CurrentUser,
    ClassesRoot,
    Users,
};

/// Which view of a 64-bit Windows registry: the native one, or what 32-bit programs see.
enum class RegistryView : std::uint8_t {
    Native,
    Wow32,
};

/// Registry value types as Windows numbers them (REG_SZ, ...), named so no raw number is needed.
/// The base stays 32 bits: a value's raw registry type is cast to this enum (system_records.cpp),
/// and a narrower base would fold an unknown type such as 0x101 onto REG_SZ.
// NOLINTNEXTLINE(performance-enum-size) ; raw 32-bit registry types are cast to it
enum class RegistryValueType : std::uint32_t {
    None = 0,
    String = 1,
    ExpandString = 2,
    Binary = 3,
    Dword = 4,
    MultiString = 7,
    Qword = 11,
};

/// One registry value exactly as stored: its type and raw bytes, so an export can put it back.
struct RegistryValue {
    QString name;  ///< empty for the key's default value
    std::uint32_t type = 0;
    QByteArray raw;

    /// The text of a string value (REG_SZ, REG_EXPAND_SZ unexpanded, REG_MULTI_SZ joined by
    /// newlines), without the terminating NUL. Empty for any other type.
    [[nodiscard]] QString text() const;
    /// The number in a REG_DWORD (or a 4-byte REG_BINARY, as some installers write SharedDLLs).
    [[nodiscard]] std::optional<std::uint32_t> dword() const;
    /// A REG_SZ value holding @p value.
    [[nodiscard]] static RegistryValue fromText(const QString& name, const QString& value);
    /// A REG_DWORD value holding @p value.
    [[nodiscard]] static RegistryValue fromDword(const QString& name, std::uint32_t value);
};

/// How a read went. NotFound is an answer (the key or file is not there); Failed is not.
enum class ReadStatus : std::uint8_t {
    Ok,
    NotFound,
    Failed,
};

/// A read's status and, when Ok, what it read.
template <typename T>
struct RecordRead {
    ReadStatus status = ReadStatus::Failed;
    T value{};
    [[nodiscard]] bool ok() const { return status == ReadStatus::Ok; }
};

/// Registry and file reads for the record scanners. Paths are Windows paths ('\' separated).
class SystemRecords {
public:
    SystemRecords() = default;
    virtual ~SystemRecords() = default;
    SystemRecords(const SystemRecords&) = delete;
    SystemRecords& operator=(const SystemRecords&) = delete;
    SystemRecords(SystemRecords&&) = delete;
    SystemRecords& operator=(SystemRecords&&) = delete;

    /// The names of @p path's subkeys.
    [[nodiscard]] virtual RecordRead<QStringList> subkeys(RegistryRoot root,
                                                          const QString& path,
                                                          RegistryView view) const = 0;
    /// Every value of @p path.
    [[nodiscard]] virtual RecordRead<QVector<RegistryValue>> values(RegistryRoot root,
                                                                    const QString& path,
                                                                    RegistryView view) const = 0;
    /// One value of @p path (an empty @p name is the default value).
    [[nodiscard]] virtual RecordRead<RegistryValue> value(RegistryRoot root,
                                                          const QString& path,
                                                          RegistryView view,
                                                          const QString& name) const = 0;

    /// Whether @p path is a file that exists (a folder is not).
    [[nodiscard]] virtual bool isFile(const QString& path) const = 0;
    /// Whether @p path is a folder that exists.
    [[nodiscard]] virtual bool isDirectory(const QString& path) const = 0;
    /// The names in folder @p path (files and folders, no "." or "..").
    [[nodiscard]] virtual RecordRead<QStringList> listDirectory(const QString& path) const = 0;
    /// @p path's bytes, refused (Failed) when larger than @p maxBytes.
    [[nodiscard]] virtual RecordRead<QByteArray> readFile(const QString& path,
                                                          qint64 max_bytes) const = 0;
    /// This Windows' own folder (C:\Windows), from the system, never from the environment.
    [[nodiscard]] virtual QString windowsDirectory() const = 0;
    /// Whether only administrators (Administrators, SYSTEM, TrustedInstaller) can change @p path:
    /// it is owned by one of them and no other account is granted any right to write, append,
    /// delete or change its permissions. False when that cannot be read. A log an installer left
    /// in a folder anyone could write to says nothing an uninstall may delete on its word.
    [[nodiscard]] virtual bool onlyAdministratorsCanChange(const QString& path) const = 0;
    /// The SID of the account this process runs as ("S-1-5-21-..."), which is what HKCU is.
    [[nodiscard]] virtual QString currentUserSid() const = 0;

    /// Create @p path (and what is above it). For undo only.
    [[nodiscard]] virtual bool createKey(RegistryRoot root,
                                         const QString& path,
                                         RegistryView view) = 0;
    /// Write @p value to @p path, which must exist. For undo only.
    [[nodiscard]] virtual bool setValue(RegistryRoot root,
                                        const QString& path,
                                        RegistryView view,
                                        const RegistryValue& value) = 0;
};

/// SystemRecords over this PC's registry and file system. Reads never follow a registry link
/// key on purpose; file reads are plain reads (nothing here deletes or writes a file).
class LiveSystemRecords final : public SystemRecords {
public:
    LiveSystemRecords() = default;
    ~LiveSystemRecords() override = default;
    LiveSystemRecords(const LiveSystemRecords&) = delete;
    LiveSystemRecords& operator=(const LiveSystemRecords&) = delete;
    LiveSystemRecords(LiveSystemRecords&&) = delete;
    LiveSystemRecords& operator=(LiveSystemRecords&&) = delete;

    [[nodiscard]] RecordRead<QStringList> subkeys(RegistryRoot root,
                                                  const QString& path,
                                                  RegistryView view) const override;
    [[nodiscard]] RecordRead<QVector<RegistryValue>> values(RegistryRoot root,
                                                            const QString& path,
                                                            RegistryView view) const override;
    [[nodiscard]] RecordRead<RegistryValue> value(RegistryRoot root,
                                                  const QString& path,
                                                  RegistryView view,
                                                  const QString& name) const override;
    [[nodiscard]] bool isFile(const QString& path) const override;
    [[nodiscard]] bool isDirectory(const QString& path) const override;
    [[nodiscard]] RecordRead<QStringList> listDirectory(const QString& path) const override;
    [[nodiscard]] RecordRead<QByteArray> readFile(const QString& path,
                                                  qint64 max_bytes) const override;
    [[nodiscard]] QString windowsDirectory() const override;
    [[nodiscard]] bool onlyAdministratorsCanChange(const QString& path) const override;
    [[nodiscard]] QString currentUserSid() const override;
    [[nodiscard]] bool createKey(RegistryRoot root,
                                 const QString& path,
                                 RegistryView view) override;
    [[nodiscard]] bool setValue(RegistryRoot root,
                                const QString& path,
                                RegistryView view,
                                const RegistryValue& value) override;
};

/// The root and the path after it of a full key path such as "HKLM\SOFTWARE\Foo"
/// (HKLM, HKCU, HKCR, HKU, or their HKEY_ spellings, any case). Empty optional otherwise.
struct RegistryLocation {
    RegistryRoot root = RegistryRoot::LocalMachine;
    QString path;
};
[[nodiscard]] std::optional<RegistryLocation> parseRegistryLocation(const QString& full_key_path);

/// The short name a full key path starts with ("HKLM", "HKCU", "HKCR", "HKU").
[[nodiscard]] QString registryRootName(RegistryRoot root);

/// A path as the record scanners compare paths: '\' separated, lower-case, without a "\\?\"
/// prefix or a trailing separator. On the text alone.
[[nodiscard]] QString comparableRecordPath(const QString& path);

/// Whether comparable path @p inner is @p outer or inside it (both comparableRecordPath form).
[[nodiscard]] bool recordPathIsWithin(const QString& inner, const QString& outer);

}  // namespace sak
