// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/profile_folder_listing.h"

#include <QDir>
#include <QFileInfo>

#include <filesystem>
#include <system_error>

namespace sak {

namespace {

struct ListWalk {
    const ProfileFolderReadControl* control{nullptr};
    int entries_read{0};
    bool cancelled{false};

    [[nodiscard]] bool stopNow() {
        if (!cancelled && control->is_cancelled && control->is_cancelled()) {
            cancelled = true;
        }
        return cancelled;
    }

    void counted() {
        ++entries_read;
        if (control->on_entry) {
            control->on_entry(entries_read);
        }
    }
};

struct ListTotals {
    qint64 size_bytes{0};
    int file_count{0};
};

ListTotals listEntries(const QDir& dir,
                       int depth,
                       QVector<ProfileFolderEntry>& out,
                       ListWalk& walk);

ProfileFolderEntry entryFor(const QFileInfo& info, int depth, ListWalk& walk, ListTotals& totals) {
    ProfileFolderEntry entry;
    entry.name = info.fileName();
    if (info.isDir()) {
        // A linked folder is shown but never followed: a link back up the tree would not end.
        if (info.isSymLink()) {
            entry.kind = ProfileFolderEntry::Kind::Link;
            return entry;
        }
        entry.kind = ProfileFolderEntry::Kind::Directory;
        const ListTotals below =
            listEntries(QDir(info.filePath()), depth + 1, entry.children, walk);
        entry.size_bytes = below.size_bytes;
        entry.file_count = below.file_count;
        totals.size_bytes += below.size_bytes;
        totals.file_count += below.file_count;
    } else if (info.isFile()) {
        entry.kind = ProfileFolderEntry::Kind::File;
        entry.size_bytes = info.size();
        totals.size_bytes += entry.size_bytes;
        ++totals.file_count;
    } else {
        entry.kind = ProfileFolderEntry::Kind::Other;
    }
    return entry;
}

ListTotals listEntries(const QDir& dir,
                       int depth,
                       QVector<ProfileFolderEntry>& out,
                       ListWalk& walk) {
    ListTotals totals;
    if (depth >= kProfileFolderListDepth || walk.stopNow()) {
        return totals;
    }
    const QFileInfoList infos = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name | QDir::DirsFirst);
    int listed = 0;
    for (const QFileInfo& info : infos) {
        if (walk.stopNow()) {
            return totals;
        }
        if (listed >= kProfileFolderEntriesPerFolder) {
            ProfileFolderEntry more;
            more.kind = ProfileFolderEntry::Kind::More;
            more.more_count = static_cast<int>(infos.size()) - listed;
            out.append(more);
            break;
        }
        if (!info.isReadable()) {
            continue;
        }
        out.append(entryFor(info, depth, walk, totals));
        walk.counted();
        ++listed;
    }
    return totals;
}

/// Why @p path cannot be opened, or empty when it can. QDir lists an unreadable folder as an
/// empty one, which would show a folder the backup cannot read as holding nothing.
QString openError(const QString& path) {
    std::error_code ec;
    const std::filesystem::directory_iterator probe(std::filesystem::path(path.toStdWString()), ec);
    return ec ? QString::fromStdString(ec.message()) : QString();
}

void sumFolder(const QDir& dir,
               int depth,
               CustomFolderTotals& totals,
               const std::function<bool()>& is_cancelled);

/// Adds one entry of a custom folder: a file's size, or a folder's files (links not followed).
void sumEntry(const QFileInfo& info,
              int depth,
              CustomFolderTotals& totals,
              const std::function<bool()>& is_cancelled) {
    if (info.isDir() && !info.isSymLink()) {
        sumFolder(QDir(info.filePath()), depth + 1, totals, is_cancelled);
    } else if (info.isFile()) {
        totals.size_bytes += info.size();
        ++totals.file_count;
    }
}

void sumFolder(const QDir& dir,
               int depth,
               CustomFolderTotals& totals,
               const std::function<bool()>& is_cancelled) {
    if (depth >= kCustomFolderSizeDepth || totals.file_count >= kCustomFolderSizeFileCap) {
        return;
    }
    const QFileInfoList infos =
        dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Readable);
    for (const QFileInfo& info : infos) {
        if (is_cancelled && is_cancelled()) {
            totals.cancelled = true;
            return;
        }
        if (!info.isReadable()) {
            continue;
        }
        if (totals.file_count >= kCustomFolderSizeFileCap) {
            return;
        }
        sumEntry(info, depth, totals, is_cancelled);
        if (totals.cancelled) {
            return;
        }
    }
}

}  // namespace

ProfileFolderListing readProfileFolder(const QString& profile_path,
                                       const QString& relative_path,
                                       const ProfileFolderReadControl& control) {
    ProfileFolderListing listing;
    listing.relative_path = relative_path;
    const QDir dir(QDir(profile_path).filePath(relative_path));
    listing.exists = dir.exists();
    if (!listing.exists) {
        return listing;
    }
    listing.error = openError(dir.absolutePath());
    if (!listing.error.isEmpty()) {
        return listing;
    }
    ListWalk walk{.control = &control};
    const ListTotals totals = listEntries(dir, 0, listing.children, walk);
    listing.size_bytes = totals.size_bytes;
    listing.file_count = totals.file_count;
    listing.cancelled = walk.cancelled;
    return listing;
}

CustomFolderTotals sumCustomFolder(const QString& absolute_path,
                                   const std::function<bool()>& is_cancelled) {
    CustomFolderTotals totals;
    sumFolder(QDir(absolute_path), 0, totals, is_cancelled);
    return totals;
}

}  // namespace sak
