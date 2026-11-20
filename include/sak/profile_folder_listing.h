// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>
#include <QVector>

#include <cstdint>
#include <functional>

/// @file profile_folder_listing.h
/// @brief What the backup wizard's Customize dialog lists of one profile folder, read without
///        touching a widget so it can run on a worker thread while the dialog stays responsive.
namespace sak {

/// How many levels below a profile folder the Customize dialog lists: the folder's own entries
/// and their entries. A sub-folder at the last level is listed with no size of its own.
inline constexpr int kProfileFolderListDepth = 2;

/// Entries listed per folder; the rest are summed up in one "... (N more items)" row.
inline constexpr int kProfileFolderEntriesPerFolder = 500;

/// How deep, and how many files, a custom folder's size counts.
inline constexpr int kCustomFolderSizeDepth = 10;
inline constexpr int kCustomFolderSizeFileCap = 50'000;

/// One row under a profile folder.
struct ProfileFolderEntry {
    enum class Kind : std::uint8_t {
        Directory,  ///< A folder, with its own entries and the size and files beneath it
        File,       ///< A file and its size
        Link,       ///< A linked folder, which is not followed
        More,       ///< The entries past kProfileFolderEntriesPerFolder (more_count of them)
        Other,      ///< Neither file nor folder: an empty row, as the dialog always showed it
    };

    Kind kind{Kind::File};
    QString name;
    qint64 size_bytes{0};
    int file_count{0};
    int more_count{0};
    QVector<ProfileFolderEntry> children;
};

/// One profile folder, read kProfileFolderListDepth levels down.
struct ProfileFolderListing {
    QString relative_path;
    /// False when the folder does not exist ("Not Found" in the dialog).
    bool exists{false};
    /// Why a folder that exists could not be opened; empty when it was read.
    QString error;
    /// The read was stopped before it finished; nothing else here is complete.
    bool cancelled{false};
    qint64 size_bytes{0};
    int file_count{0};
    QVector<ProfileFolderEntry> children;
};

/// What a read checks while it runs. Both may be empty.
struct ProfileFolderReadControl {
    /// Polled before each entry; true stops the read.
    std::function<bool()> is_cancelled;
    /// Called after each entry with the number of entries read so far in this folder.
    std::function<void(int)> on_entry;
};

/// Reads @p relative_path under @p profile_path as the Customize dialog lists it: entries by name,
/// folders first, readable ones only, at most kProfileFolderEntriesPerFolder per folder, linked
/// folders not followed. A folder that exists but cannot be opened is returned with its error.
[[nodiscard]] ProfileFolderListing readProfileFolder(const QString& profile_path,
                                                     const QString& relative_path,
                                                     const ProfileFolderReadControl& control);

/// What a reader of profile folders looks like: readProfileFolder, or a stand-in in tests.
using ProfileFolderReader = std::function<ProfileFolderListing(
    const QString& profile_path, const QString& relative_path, const ProfileFolderReadControl&)>;

/// A custom folder's size and file count: files kCustomFolderSizeDepth levels down, counting
/// stops at kCustomFolderSizeFileCap files, linked folders are not followed.
struct CustomFolderTotals {
    qint64 size_bytes{0};
    int file_count{0};
    bool cancelled{false};
};

[[nodiscard]] CustomFolderTotals sumCustomFolder(const QString& absolute_path,
                                                 const std::function<bool()>& is_cancelled);

}  // namespace sak
