// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file advanced_search_types.h
/// @brief Shared data types for the Advanced Search panel
///
/// Contains the core value types used across the search worker, controller,
/// panel UI, and metadata extractors: SearchMatch, SearchConfig,
/// SearchPreferences, and RegexPatternInfo.

#pragma once

#include "sak/file_management_file_system.h"
#include "sak/layout_constants.h"

#include <QDir>
#include <QMetaType>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <type_traits>

namespace sak {

inline constexpr int kAdvancedSearchDefaultContextLines = 2;
/// Upper bound for context_lines. A negative value silently inverts the context
/// window and INT_MIN overflows the line_index +/- ctx arithmetic (UB), so the
/// worker clamps the configured value into [0, this] before use.
inline constexpr int kAdvancedSearchMaxContextLines = 1000;
inline constexpr int kAdvancedSearchDefaultFileSizeMb = 50;
inline constexpr qint64 kAdvancedSearchDefaultFileSizeBytes =
    static_cast<qint64>(kAdvancedSearchDefaultFileSizeMb) * kBytesPerMB;
inline constexpr int kAdvancedSearchNetworkTimeoutSec = 5;
inline constexpr int kAdvancedSearchPreviewFileSizeMb = 10;


// -- SearchMatch -------------------------------------------------------------

/// @brief Represents a single search match within a file
struct SearchMatch {
    QString file_path;           ///< Full path (or archive_path/internal_path)
    int line_number = 0;         ///< 1-based line number (byte offset for binary)
    QString line_content;        ///< Content of the matching line
    int match_start = 0;         ///< Character offset of match start within line
    int match_end = 0;           ///< Character offset of match end within line
    QStringList context_before;  ///< Lines before the match, bounded by the clamped configuration
    QStringList context_after;   ///< Lines after the match, bounded by the clamped configuration
};

// -- SearchConfig ------------------------------------------------------------

/// @brief Search configuration / options passed to the search worker
struct SearchConfig {
    QString root_path;                        ///< Directory or file to search
    QString pattern;                          ///< Search pattern (text or regex)
    FileManagementTarget file_system_target;  ///< Optional raw/image filesystem target
    bool use_file_system_target = false;      ///< Search through FileManagementFileSystemBridge

    // Search mode flags
    bool case_sensitive = false;
    bool use_regex = false;
    bool whole_word = false;
    bool search_image_metadata = false;  ///< EXIF/GPS metadata search
    bool search_file_metadata = false;   ///< PDF/Office/audio/video metadata
    bool search_in_archives = false;     ///< Search inside ZIP/EPUB
    bool hex_search = false;             ///< Binary/hex search mode
    /// Skip reparse-point (symlink/junction) entries during the local directory walk. Defaults to
    /// true by default for every caller: it adds QDir::NoSymLinks to the QDirIterator filter,
    /// which excludes an entry via a non-following isSymLink() check BEFORE isFile()/open()
    /// resolve the target -- so a planted symlink to a UNC share is never opened (its first
    /// following stat would leak the credential hash via SMB/NTLM). A caller with a verified
    /// requirement to follow file links must opt out explicitly.
    bool skip_symlinks = true;

    // Filtering
    QStringList file_extensions;  ///< Empty = all files
    /// Exclusion regex patterns
    QStringList exclude_patterns = {
        R"(\.git)",
        R"(\.svn)",
        R"(__pycache__)",
        R"(node_modules)",
        R"(\.pyc$)",
        R"(\.exe$)",
        R"(\.dll$)",
        R"(\.so$)",
        R"(\.bin$)",
    };

    // Limits
    int context_lines = kAdvancedSearchDefaultContextLines;
    int max_results = 0;
    qint64 max_file_size = kAdvancedSearchDefaultFileSizeBytes;
    int network_timeout_sec = kAdvancedSearchNetworkTimeoutSec;
};

// -- RegexPatternInfo --------------------------------------------------------

/// @brief A regex pattern preset (built-in or user-defined)
struct RegexPatternInfo {
    QString key;           ///< Unique identifier (e.g., "emails")
    QString label;         ///< Display label (e.g., "Email addresses")
    QString pattern;       ///< Regex pattern string
    bool enabled = false;  ///< Currently active in combined search
};

// -- SearchPreferences -------------------------------------------------------

/// @brief Persistent search preferences
struct SearchPreferences {
    int max_results = 0;
    int max_preview_file_size_mb = kAdvancedSearchPreviewFileSizeMb;
    int max_search_file_size_mb = kAdvancedSearchDefaultFileSizeMb;

    int context_lines = kAdvancedSearchDefaultContextLines;
};

// -- File type classification sets -------------------------------------------

/// @brief Image file extensions supporting metadata extraction
inline const QSet<QString>& imageExtensions() {
    static const QSet<QString> kNames{
        "jpg",
        "jpeg",
        "png",
        "tiff",
        "tif",
        "gif",
        "bmp",
        "webp",
        "heic",
        "heif",
    };
    return kNames;
}

/// @brief File extensions routed through the file-metadata search path.
///
/// Depth of extraction is NOT uniform across this set. Only a subset has a
/// format-specific parser: pdf (leading Info-dictionary region only), the
/// ZIP-based Office/OpenDocument/EPUB formats (docx/xlsx/pptx/odt/ods/odp/epub),
/// and mp3 (ID3v2). Every other extension here (audio/video containers,
/// databases, json/csv/xml, rtf, screenwriting) receives filesystem metadata
/// only (name, size, type, timestamps) -- still searchable, but not a deep
/// content/tag parse. They remain in the set so they are handled here rather
/// than being byte-searched as opaque binaries.
inline const QSet<QString>& fileMetadataExtensions() {
    static const QSet<QString> kNames{
        // Documents
        "pdf",
        "docx",
        "xlsx",
        "pptx",
        // OpenDocument
        "odt",
        "ods",
        "odp",
        // eBooks
        "epub",
        // Structured data
        "json",
        "csv",
        "xml",
        // Rich text
        "rtf",
        // Database
        "sqlite",
        "sqlite3",
        "db",
        // Audio
        "mp3",
        "flac",
        "m4a",
        "ogg",
        "wma",
        "wav",
        // Video
        "mp4",
        "avi",
        "mkv",
        "mov",
        "wmv",
        // Screenwriting
        "fdx",
        "fountain",
        "celtx",
    };
    return kNames;
}

/// @brief Archive extensions that can be searched internally
inline const QSet<QString>& archiveExtensions() {
    static const QSet<QString> kNames{"zip", "epub"};
    return kNames;
}

// -- Compile-Time Invariants --------------------------------------------------

/// SearchMatch must be default-constructible for QVector usage.
static_assert(std::is_default_constructible_v<SearchMatch>,
              "SearchMatch must be default-constructible.");

/// SearchConfig must be default-constructible with sane defaults.
static_assert(std::is_default_constructible_v<SearchConfig>,
              "SearchConfig must be default-constructible.");

/// SearchPreferences must be default-constructible.
static_assert(std::is_default_constructible_v<SearchPreferences>,
              "SearchPreferences must be default-constructible.");

/// RegexPatternInfo must be default-constructible.
static_assert(std::is_default_constructible_v<RegexPatternInfo>,
              "RegexPatternInfo must be default-constructible.");

/// All data types must be copyable for signal/slot passing.
static_assert(std::is_copy_constructible_v<SearchMatch>,
              "SearchMatch must be copy-constructible for signal/slot.");
static_assert(std::is_copy_constructible_v<SearchConfig>,
              "SearchConfig must be copy-constructible for signal/slot.");
static_assert(std::is_copy_constructible_v<RegexPatternInfo>,
              "RegexPatternInfo must be copy-constructible for signal/slot.");
static_assert(std::is_copy_constructible_v<SearchPreferences>,
              "SearchPreferences must be copy-constructible for signal/slot.");

/// @brief The first line of a search preview, naming the file with backslashes, as the results
///        list beside it does. The preview read "File: C:/SAK-Samples/Docs/sample-notes.txt" above
///        a list in backslashes (review 3).
[[nodiscard]] inline QString searchPreviewFileLine(const QString& file_path) {
    return QStringLiteral("File: %1\n").arg(QDir::toNativeSeparators(file_path));
}

}  // namespace sak

Q_DECLARE_METATYPE(sak::SearchMatch)
Q_DECLARE_METATYPE(QVector<sak::SearchMatch>)
