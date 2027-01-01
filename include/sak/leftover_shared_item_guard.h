// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/advanced_uninstall_types.h"
#include "sak/system_records.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <cstdint>

/// @file leftover_shared_item_guard.h
/// @brief Keep a leftover that another installed program still uses, by what Windows recorded.
///
/// leftover_cleanup_guard.h keeps what is shared by its NAME. This keeps what is shared by the
/// RECORD: a file Windows Installer lists as another product's, or a folder holding one (ported
/// from WinAppMigrator's another_app_has_a_file_in, MIT, Copyright (c) 2026 Randy Northrup; see
/// THIRD_PARTY_LICENSES.md); a file whose SharedDLLs count says more than one program uses it; a
/// folder holding or inside another installed program's folder; and a registry key another
/// product's components are keyed on. Fail closed: when those records could not all be read, a
/// file, folder or key is kept, since nothing could prove it is no one else's.
namespace sak {

/// What Windows records about everything still installed, read once per scan or cleanup run.
struct SharedItemEvidence {
    /// Files Windows Installer's component database lists for products other than the one being
    /// removed, comparableRecordPath form, sorted.
    QStringList files_of_other_products;
    /// Registry keys those components are keyed on (a value's key for a value record), in
    /// sharedEvidenceRegistryKey form, sorted.
    QStringList keys_of_other_products;
    /// Of keysOfOtherProducts, those recorded as whole keys (not one value in them).
    QSet<QString> whole_keys_of_other_products;
    /// Every component record could be read.
    bool installer_records_complete = false;
    /// SharedDLLs: file (comparableRecordPath form) -> the highest count either view gives.
    QHash<QString, std::uint32_t> shared_dll_counts;
    bool shared_dlls_complete = false;
    /// Where other installed programs' Uninstall entries say they are (comparableRecordPath form).
    QStringList other_program_folders;
    bool programs_complete = false;
};

/// What to leave out of the evidence: the program being removed, by its Uninstall entry and its
/// Windows Installer product codes (its own records are not another program's).
struct SharedEvidenceExclusions {
    QStringList uninstall_key_paths;  ///< full paths, e.g. "HKLM\SOFTWARE\...\Uninstall\{GUID}"
    QStringList product_codes;        ///< "{GUID}" form
};

/// The SharedDLLs count above which a file is shared, and kept.
inline constexpr std::uint32_t kSharedDllOwnerCount = 1;

/// A full registry key path in the form the evidence compares keys: "hklm\software\foo", lower
/// case, separators collapsed, every WOW6432Node dropped, and any Classes key (HKCR, or
/// Software\Classes under HKLM or HKCU) written as "classes\...", since HKCR is both at once.
[[nodiscard]] QString sharedEvidenceRegistryKey(const QString& full_key_path);

/// Windows Installer's packed ("squished") form of a {GUID}: each group reversed, the last two
/// groups pair by pair. Empty for anything that is not a GUID.
[[nodiscard]] QString squishGuid(const QString& guid);
/// The {GUID} a squished one stands for. Empty for anything that is not 32 hex digits.
[[nodiscard]] QString unsquishGuid(const QString& squished);

/// One Windows Installer component key path, read: a file ("C:\?WINDOWS\x.dll" loses its "?"),
/// or a registry key or value ("02:\Software\Foo\" is a key, "02:\Software\Foo\Bar" the value
/// Bar). The ones digit is the root (0 HKCR, 1 HKCU, 2 HKLM; 3, HKEY_USERS, names other accounts
/// and is not read), and 20 or more is the 64-bit view.
struct MsiKeyPath {
    enum class Kind : std::uint8_t {
        None,
        File,
        RegistryKey,
        RegistryValue,
    };
    Kind kind = Kind::None;
    QString path;        ///< the file, or the full key path ("HKLM\Software\Foo")
    QString value_name;  ///< for a RegistryValue
    bool wow32 = false;  ///< a registry record of the 32-bit view
};
[[nodiscard]] MsiKeyPath parseMsiKeyPath(const QString& key_path);

/// Why @p item must be kept because another installed program still uses it, by the records in
/// @p evidence; empty when nothing says so. Files, folders and file-backed startup entries are
/// checked against the Installer files, SharedDLLs and other programs' folders; registry keys and
/// values against the Installer's registry records. Fail closed on incomplete evidence. Pure.
[[nodiscard]] QString sharedItemEvidenceRefusal(const LeftoverItem& item,
                                                const SharedItemEvidence& evidence);

/// Every shared-item rule for @p item: by name (sharedPathNameRefusal / sharedRegistryKeyRefusal)
/// and by record (sharedItemEvidenceRefusal). Empty when none keeps it. Pure.
[[nodiscard]] QString sharedItemRefusal(const LeftoverItem& item,
                                        const SharedItemEvidence& evidence);

/// Mark each item a shared-item rule keeps: not deletable, not selected, Risky, with the reason in
/// its description. A file whose SharedDLLs count is exactly one, which may still be another
/// program's, is made Risky and unselected but stays deletable. Pure.
void applySharedItemRules(QVector<LeftoverItem>& items, const SharedItemEvidence& evidence);

/// The exclusions a cleanup batch implies: an Uninstall key the batch itself deletes is the
/// program being removed, and a {GUID} key name is its product code. Pure.
[[nodiscard]] SharedEvidenceExclusions exclusionsFromItems(const QVector<LeftoverItem>& items);

/// Read the evidence from @p records: Windows Installer's component database
/// (HKLM\...\Installer\UserData\<every SID>\Components), SharedDLLs in both views, and the
/// install locations of every Uninstall entry in HKLM (both views), HKCU and every signed-in
/// account (HKEY_USERS\<SID>). Stops, incomplete, when @p stopRequested is set.
[[nodiscard]] SharedItemEvidence readSharedItemEvidence(const SystemRecords& records,
                                                        const SharedEvidenceExclusions& exclusions,
                                                        const std::atomic<bool>& stop_requested);

}  // namespace sak
