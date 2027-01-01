// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file no_follow_fs.h
/// @brief File-system operations that never follow a junction or symbolic link.
///
/// S.A.K. Utility runs from wherever it was unpacked (a USB stick, a data drive, a share) and can
/// run as administrator. A folder another account can write to -- the program's own data folder
/// on such a drive, or a folder the person picked as a destination -- can hold a junction or a
/// symbolic link that turns an administrator's write or delete into one aimed somewhere else, such
/// as System32. Every operation here names its target by a HANDLE that was opened without following
/// a link and then checked, and keeps that handle open so the target cannot be swapped:
///
///  - HeldDirectory: a directory opened without following a link, checked to be exactly the
///    directory named (it is not a link, and no folder above it redirected the open), and held
///    without FILE_SHARE_DELETE, so neither it nor any folder above it can be renamed, replaced or
///    removed while it is held (measured on NTFS: renaming an ancestor of a held directory is
///    refused with access denied).
///  - StagedFile: a new file written under a fresh random name inside a held directory with
///    CREATE_NEW (so a planted name is never opened), and published under its real name by a
///    rename relative to the held directory's handle, after FlushFileBuffers. Replacing an existing
///    name replaces that name: a file or a file link there is replaced, never written through; a
///    folder or a junction there refuses (Windows renames no file over a directory).
///  - removeTree: a recursive delete that removes a link itself and never what it points at.
///
/// "Link" means a name-surrogate reparse point (a junction, a directory or file symbolic link).
/// Other reparse points (OneDrive placeholders, deduplicated files) are ordinary files and folders
/// to these functions, because they do not redirect a path; the final-path check catches any that
/// did. FAT, FAT32 and exFAT volumes cannot hold reparse points at all.

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace sak::no_follow {

/// Owns one Win32 HANDLE and closes it. INVALID_HANDLE_VALUE is stored as "no handle".
class UniqueHandle {
public:
    UniqueHandle() = default;
    explicit UniqueHandle(void* handle) noexcept;
    ~UniqueHandle();
    UniqueHandle(UniqueHandle&& other) noexcept;
    UniqueHandle& operator=(UniqueHandle&& other) noexcept;
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    [[nodiscard]] void* get() const noexcept { return m_handle; }
    [[nodiscard]] bool valid() const noexcept { return m_handle != nullptr; }
    /// Give up ownership without closing.
    [[nodiscard]] void* release() noexcept;
    void reset() noexcept;

private:
    void* m_handle{nullptr};
};

/// The path an open handle really names (GetFinalPathNameByHandleW, DOS form): "C:\dir\file", or
/// "\\server\share\dir" on a share. Empty when Windows cannot say.
[[nodiscard]] QString finalPathOfHandle(void* handle);

/// @p path made absolute, with long names and '\' separators (GetFullPathNameW, then
/// GetLongPathNameW when the path exists). Junctions in it are NOT resolved, so it differs from
/// finalPathOfHandle of the same file exactly when something on the way was redirected. Empty on
/// failure.
[[nodiscard]] QString comparablePath(const QString& path);

/// True when @p a and @p b name the same path (Windows compares names without case).
[[nodiscard]] bool samePath(const QString& a, const QString& b);

/// Where the existing file or folder @p path really is: opened FOLLOWING every junction and
/// symbolic link on the way, then named by finalPathOfHandle. QFileInfo::canonicalFilePath is not
/// this: with Qt 6 it resolves a symbolic link but not a junction (measured with Qt 6.12.0 on
/// 2026-11-17, a junction in a folder above or at the name comes back as spelled), so a
/// containment check built on it lets a junction through. Empty when it cannot be opened or named.
[[nodiscard]] QString resolvedPath(const QString& path);

/// True when @p path is @p root or lies below it, comparing the two strings as they stand:
/// without case, '/' and '\' alike, on a separator boundary (C:\App does not hold C:\AppX), a
/// drive root included. Pure: pass resolvedPath() results. False when either is empty.
[[nodiscard]] bool pathIsSameOrBelow(const QString& path, const QString& root);

/// True when the existing @p path, resolved (resolvedPath), is @p root or lies below it, with
/// @p root resolved the same way: a junction or symbolic link anywhere below the root that leads
/// out of it refuses, while a root that is itself reached through one (S.A.K. unpacked into a
/// junctioned folder) is fine. False when either cannot be resolved: it fails closed. A check by
/// name: whatever is later opened or started by that name can be redirected in between unless
/// something holds the path (a held handle, or a HeldDirectory).
[[nodiscard]] bool pathWithinRoot(const QString& path, const QString& root);

/// An existing file held open while a program is started from it: see holdFile().
struct HeldFile {
    UniqueHandle handle;
    QString path;  ///< where it really is (finalPathOfHandle): start the program by this path
};

/// @p path opened following every link, for reading, sharing reading only. While the handle is
/// open nobody can write, replace, rename or delete the file, nor rename a folder above it, and
/// Windows can still start a program from it. Refused unless it is a regular file. Start the
/// program by HeldFile::path and close the handle once it has started: what runs is then the file
/// that was checked, with no gap between the check and the start.
[[nodiscard]] std::expected<HeldFile, QString> holdFile(const QString& path);

/// holdFile(), refused unless the held file's real path lies under @p root resolved
/// (pathIsSameOrBelow against resolvedPath(@p root)), so the check is on the handle that is used.
[[nodiscard]] std::expected<HeldFile, QString> holdFileWithinRoot(const QString& path,
                                                                  const QString& root);

/// What one name is, read without following it.
enum class EntryKind : uint8_t {
    Missing,    ///< nothing has that name
    File,       ///< an ordinary file
    Directory,  ///< an ordinary directory
    Link,       ///< a junction or symbolic link (to a file or a directory)
    Other,      ///< present but unreadable
};

/// What the name @p path itself is. Never follows a link at the last component; Windows still
/// resolves the folders above it, so pair this with a HeldDirectory for anything that matters.
[[nodiscard]] EntryKind entryKind(const QString& path);

/// What the open @p handle is: File, Directory or Link (never Missing). On every file system,
/// FAT32 and exFAT included (see attributesFromAnswers).
[[nodiscard]] std::expected<EntryKind, QString> entryKindOfHandle(void* handle);

/// Pure: a handle's attributes and reparse tag from the two answers Windows can give.
/// FileAttributeTagInfo (@p tag_attributes, @p reparse_tag) is what NTFS and ReFS answer; FAT32
/// and exFAT refuse it (measured on the VM, 2026-11-11: ERROR_INVALID_PARAMETER), and then
/// FileBasicInfo's @p basic_attributes are the attributes and the tag is 0, since those file
/// systems hold no reparse point. A reparse attribute with no tag to read refuses (std::nullopt).
struct AttributeAnswers {
    std::optional<unsigned long> tag_attributes;
    unsigned long reparse_tag{0};
    std::optional<unsigned long> basic_attributes;
};
[[nodiscard]] std::optional<std::pair<unsigned long, unsigned long>> attributesFromAnswers(
    const AttributeAnswers& answers);

/// True when the open @p handle's owner is Administrators or SYSTEM and its DACL is protected and
/// grants access only to those two: a folder an elevated S.A.K. made for itself, which no other
/// account can have planted or changed. False when that cannot be read.
[[nodiscard]] bool isProtectedForAdministrators(void* handle);

/// True when the volume holding @p path keeps ACLs (NTFS, ReFS); false for FAT, FAT32 and exFAT.
[[nodiscard]] bool volumeKeepsAcls(void* handle);

/// A directory held open: see the file comment.
class HeldDirectory {
public:
    /// Open @p path strictly: it must exist, be a directory and not a link, and no folder on the
    /// way may be a link either. A mapped network drive or a SUBST drive letter is fine: the check
    /// starts below the drive's own root. The error names the real folder when a link redirected
    /// it.
    [[nodiscard]] static std::expected<HeldDirectory, QString> open(const QString& path);

    /// Open the folder S.A.K. itself runs from, wherever links put it: what was launched is the
    /// trust anchor, and every folder opened below it with child() or descend() is checked
    /// strictly.
    [[nodiscard]] static std::expected<HeldDirectory, QString> openAnchor(const QString& path);

    /// The single entry @p name inside this directory, opened strictly. When it is missing and
    /// @p create is set, it is created first. A link there is refused, never followed or removed.
    [[nodiscard]] std::expected<HeldDirectory, QString> child(const QString& name,
                                                              bool create) const;

    /// child() for each '/' or '\' separated component of @p relative in turn.
    [[nodiscard]] std::expected<HeldDirectory, QString> descend(const QString& relative,
                                                                bool create) const;

    /// A new directory @p name inside this one, created with fail-if-exists (a name already there,
    /// a link included, refuses) and, on a volume that keeps ACLs, the protected DACL @p sddl.
    [[nodiscard]] std::expected<HeldDirectory, QString> createChild(const QString& name,
                                                                    const QString& sddl) const;

    /// A fresh directory inside this one, named @p prefix followed by @p random_hex_digits random
    /// hex digits (32 at most), created with fail-if-exists. On a volume that keeps ACLs it gets
    /// the protected DACL @p sddl (pass an empty string to inherit), so nobody outside it can
    /// create a link or a file in it.
    [[nodiscard]] std::expected<HeldDirectory, QString> createUniqueChild(
        const QString& prefix,
        const QString& sddl,
        int random_hex_digits = kFullRandomHexDigits) const;

    static constexpr int kFullRandomHexDigits = 32;

    /// The directory's real path, '\' separated.
    [[nodiscard]] const QString& path() const noexcept { return m_path; }
    /// @p name inside this directory, '\' separated.
    [[nodiscard]] QString filePath(const QString& name) const;
    [[nodiscard]] void* handle() const noexcept { return m_handle.get(); }
    [[nodiscard]] bool isOpen() const noexcept { return m_handle.valid(); }

private:
    HeldDirectory(UniqueHandle handle, QString path);
    UniqueHandle m_handle;
    QString m_path;
};

/// What publish() does when the real name is already taken.
enum class Publish : uint8_t {
    NoReplace,    ///< fail, leaving what is there untouched
    ReplaceName,  ///< replace that NAME (a file link there is replaced, its target never touched; a
                  ///< folder or junction there refuses)
};

/// A new file written under a fresh random name inside a held directory: see the file comment.
class StagedFile {
public:
    /// Stage @p name inside @p directory. The staging name is ".<name>.<32 random hex>.sakpart".
    [[nodiscard]] static std::expected<StagedFile, QString> create(const HeldDirectory& directory,
                                                                   const QString& name);
    StagedFile(StagedFile&& other) noexcept;
    StagedFile& operator=(StagedFile&& other) noexcept;
    StagedFile(const StagedFile&) = delete;
    StagedFile& operator=(const StagedFile&) = delete;
    /// Removes the staged file unless it was published.
    ~StagedFile();

    /// Open for writing over the staging file's own handle.
    [[nodiscard]] QFile& device() { return *m_file; }
    [[nodiscard]] const QString& stagingPath() const noexcept { return m_staging_path; }
    /// The path it is published at.
    [[nodiscard]] QString finalPath() const;

    /// Flush, then rename the staging file to its real name relative to the held directory.
    [[nodiscard]] std::expected<void, QString> publish(Publish mode);
    /// Delete the staging file now (by its handle). Safe to call twice.
    void discard() noexcept;

private:
    StagedFile() = default;
    std::unique_ptr<QFile> m_file;
    UniqueHandle m_directory;  ///< a duplicate of the held directory's handle
    QString m_directory_path;
    QString m_name;
    QString m_staging_path;
    bool m_done{false};
};

/// Copy @p source to @p name inside @p directory through a staged file (CopyFileW into the random
/// staging name, so attributes, times and alternate streams come along as they did with
/// QFile::copy, then a rename by handle). A link at @p source is followed for READING only. The
/// copy is flushed to the disk before its name is published, as StagedFile::publish does. A
/// read-only source's attribute is cleared on the staging copy (so it can be flushed, and
/// removed when the publish is refused) and put back once it is published.
[[nodiscard]] std::expected<void, QString> copyFileInto(const QString& source,
                                                        const HeldDirectory& directory,
                                                        const QString& name,
                                                        Publish mode);

/// Judges a staged copy, by its staging path, before it is published under its real name.
using StagedCheck = std::function<std::expected<void, QString>(const QString& staging_path)>;

/// copyFileInto(), with @p before_publish asked about the staged copy first: the copy gets its
/// real name only if the check passes, and is deleted otherwise.
[[nodiscard]] std::expected<void, QString> copyFileIntoChecked(const QString& source,
                                                               const HeldDirectory& directory,
                                                               const QString& name,
                                                               Publish mode,
                                                               const StagedCheck& before_publish);

/// Copy @p source to @p target, read the staged copy back, and give it its name only when its
/// SHA-256 is @p expected_sha256. A copy that does not read back never appears under its name.
[[nodiscard]] std::expected<void, QString> copyFileToVerified(const QString& source,
                                                              const QString& target,
                                                              Publish mode,
                                                              const QByteArray& expected_sha256);

/// Put a finished file (a downloaded image, a built ISO) at @p target: moved by handle when
/// @p target is on the same volume, otherwise copyFileToVerified() against @p known_sha256 (or the
/// source's own SHA-256 when that is empty). Nothing ever sits under @p target's name unproved.
[[nodiscard]] std::expected<void, QString> placeFile(const QString& source,
                                                     const QString& target,
                                                     Publish mode,
                                                     const QByteArray& known_sha256 = {});

/// Move the name @p source (a link there moves as a link) to @p name inside @p directory, by a
/// rename relative to the held directory's handle. Same volume only, like MoveFileExW without
/// MOVEFILE_COPY_ALLOWED.
[[nodiscard]] std::expected<void, QString> moveInto(const QString& source,
                                                    const HeldDirectory& directory,
                                                    const QString& name,
                                                    Publish mode);

/// copyFileInto() the folder of @p target (opened with HeldDirectory::open) under @p target's name.
[[nodiscard]] std::expected<void, QString> copyFileTo(const QString& source,
                                                      const QString& target,
                                                      Publish mode);

/// moveInto() the folder of @p target (opened with HeldDirectory::open) under @p target's name.
[[nodiscard]] std::expected<void, QString> moveTo(const QString& source,
                                                  const QString& target,
                                                  Publish mode);

/// Remove @p path and everything under it without following any link: a link (the top one or any
/// inside) is removed itself, and what it points at is never touched. Read-only files are removed
/// too. A missing @p path is success.
///
/// The guarantee covers the tree and @p path itself, NOT the folders above it: @p path is opened as
/// spelled, so a junction above it is followed. The caller holds or resolves the parent folder
/// first (HeldDirectory::open / app_paths::holdFolder, then the held folder's filePath()), as File
/// Management's folder delete does; data-folder callers rely on reaching a portable copy through a
/// junction above its own folder, so removeTree does not refuse one itself.
[[nodiscard]] std::expected<void, QString> removeTree(const QString& path);

/// A new, empty, ordinary file at @p name inside @p directory, created with CREATE_NEW without
/// following a link, for appending. @p deny_write leaves FILE_SHARE_WRITE out, so while it is open
/// nobody else can write it; it can still be read. The handle has GENERIC_WRITE (no DELETE).
[[nodiscard]] std::expected<UniqueHandle, QString> createNewFile(const HeldDirectory& directory,
                                                                 const QString& name,
                                                                 bool deny_write);

/// A new file @p name in @p directory holding exactly @p bytes, then held read-only (security brief
/// 4a, for a script a tool reads by name, such as diskpart /s). It is written through a CREATE_NEW
/// handle that shares reading only, closed, reopened for reading sharing reading only, and read
/// back to prove nobody changed it in the moment between. While the returned handle is open
/// nobody else can open the file to write, rename or delete it, even on FAT, where no ACL keeps
/// another account out; a reader that shares writing (diskpart opens its script with _wfopen,
/// which does) still can. Close the handle, then remove the file, once the reader is done.
[[nodiscard]] std::expected<UniqueHandle, QString> writeHeldReadOnlyFile(
    const HeldDirectory& directory, const QString& name, const QByteArray& bytes);

/// Append @p bytes to the ordinary file @p name inside @p directory, creating it when missing,
/// without following a link: a link at that name, or a folder, is refused and nothing is written.
/// The bytes go in as one write; when it falls short, the file is cut back to its old length, and
/// the error says whether that worked, so a failed append never leaves half a record behind.
/// With @p expected_size of 0 or more, the append is refused unless the file is still exactly
/// that long (a caller that measured it first, so a concurrent writer is noticed, not merged).
[[nodiscard]] std::expected<void, QString> appendToFile(const HeldDirectory& directory,
                                                        const QString& name,
                                                        const QByteArray& bytes,
                                                        qint64 expected_size = -1);

/// Write @p bytes as the whole content of @p name inside @p directory: a StagedFile written and
/// published with Publish::ReplaceName, so a reader sees the old file or the new one, never half,
/// and a link at the name is replaced, never written through.
[[nodiscard]] std::expected<void, QString> replaceFile(const HeldDirectory& directory,
                                                       const QString& name,
                                                       const QByteArray& bytes);

/// Delete the single name @p name inside @p directory by a handle opened without following a link
/// (a link there is removed itself, never what it points at). A missing name is success; a folder
/// is refused (removeTree is the call for a folder).
[[nodiscard]] std::expected<void, QString> removeFile(const HeldDirectory& directory,
                                                      const QString& name);

/// 32 random hex digits from the system's cryptographic generator.
[[nodiscard]] QString randomToken();

}  // namespace sak::no_follow
