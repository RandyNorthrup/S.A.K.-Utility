// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file path_utils.h
/// @brief Path manipulation and validation utilities
/// @details Provides cross-platform path operations with proper error handling

#pragma once

#include "error_codes.h"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace sak {

namespace detail {

/// @brief Append one code point as UTF-8. A surrogate value gets the three bytes its number maps
/// to, which is not valid UTF-8 and so can never equal the text of another name.
inline void appendCodePointAsUtf8(std::string& out, char32_t code_point) {
    constexpr char32_t kOneByteEnd = 0x80;
    constexpr char32_t kTwoByteEnd = 0x800;
    constexpr char32_t kThreeByteEnd = 0x10000;
    constexpr char32_t kTwoByteLead = 0xC0;
    constexpr char32_t kThreeByteLead = 0xE0;
    constexpr char32_t kFourByteLead = 0xF0;
    constexpr char32_t kContinuationLead = 0x80;
    constexpr char32_t kContinuationMask = 0x3F;
    constexpr unsigned int kSecondLast = 6;
    constexpr unsigned int kThirdLast = 12;
    constexpr unsigned int kFourthLast = 18;
    const auto append_byte = [&out](char32_t value) {
        out.push_back(static_cast<char>(static_cast<unsigned char>(value)));
    };
    const auto append_continuation = [&append_byte, code_point](unsigned int shift) {
        append_byte(kContinuationLead | ((code_point >> shift) & kContinuationMask));
    };
    if (code_point < kOneByteEnd) {
        append_byte(code_point);
        return;
    }
    if (code_point < kTwoByteEnd) {
        append_byte(kTwoByteLead | (code_point >> kSecondLast));
    } else if (code_point < kThreeByteEnd) {
        append_byte(kThreeByteLead | (code_point >> kThirdLast));
        append_continuation(kSecondLast);
    } else {
        append_byte(kFourByteLead | (code_point >> kFourthLast));
        append_continuation(kThirdLast);
        append_continuation(kSecondLast);
    }
    append_continuation(0);
}

}  // namespace detail

/// @brief A path as UTF-8. Use this where a path becomes text, not path::string() or
/// path::u8string(). The first converts to the system code page and throws on any character the
/// code page does not have; the second throws on half of a surrogate pair, which NTFS allows in a
/// name. Either way one oddly named file ends a whole operation. Half a pair is kept here as the
/// bytes of its own value, so two different names never give the same text.
[[nodiscard]] inline std::string pathAsUtf8(const std::filesystem::path& path) {
    constexpr char32_t kHighSurrogateFirst = 0xD800;
    constexpr char32_t kLowSurrogateFirst = 0xDC00;
    constexpr char32_t kLowSurrogateEnd = 0xE000;
    constexpr char32_t kSupplementaryFirst = 0x10000;
    constexpr unsigned int kHighSurrogateShift = 10;
    const std::wstring& name = path.native();
    std::string utf8;
    utf8.reserve(name.size());
    char32_t high = 0;  // a high surrogate still waiting for its other half
    for (const wchar_t unit : name) {
        const auto value = static_cast<char32_t>(unit);
        const bool is_low = value >= kLowSurrogateFirst && value < kLowSurrogateEnd;
        if (high != 0 && is_low) {
            detail::appendCodePointAsUtf8(
                utf8,
                kSupplementaryFirst + ((high - kHighSurrogateFirst) << kHighSurrogateShift) +
                    (value - kLowSurrogateFirst));
            high = 0;
            continue;
        }
        if (high != 0) {
            detail::appendCodePointAsUtf8(utf8, high);
            high = 0;
        }
        if (value >= kHighSurrogateFirst && value < kLowSurrogateFirst) {
            high = value;
            continue;
        }
        detail::appendCodePointAsUtf8(utf8, value);
    }
    if (high != 0) {
        detail::appendCodePointAsUtf8(utf8, high);
    }
    return utf8;
}

/// @brief Path utility functions for file system operations
/// @details Thread-safe utilities for path manipulation, validation, and normalization
class path_utils {
public:
    /// @brief Make a path relative to a base path
    /// @param path Path to make relative
    /// @param base Base path
    /// @return Expected containing relative path or error code
    [[nodiscard]] static auto makeRelative(const std::filesystem::path& path,
                                           const std::filesystem::path& base)
        -> std::expected<std::filesystem::path, error_code>;

    /// @brief Check if a path is safe (not trying to escape base directory)
    /// @param path Path to check
    /// @param base_dir Base directory
    /// @return Expected containing true if safe, false if potentially dangerous, or error code
    [[nodiscard]] static auto isSafePath(const std::filesystem::path& path,
                                         const std::filesystem::path& base_dir)
        -> std::expected<bool, error_code>;

    /// @brief Check if path matches any of the given patterns (wildcards supported)
    /// @param path Path to check
    /// @param patterns List of patterns (e.g., "*.txt", "test_*")
    /// @return True if path matches any pattern
    [[nodiscard]] static bool matchesPattern(const std::filesystem::path& path,
                                             const std::vector<std::string>& patterns) noexcept;

    /// @brief Result type for directory size + file count queries
    struct DirectorySizeInfo {
        std::uintmax_t total_bytes{0};
        std::uintmax_t file_count{0};
        /// @brief False when one or more subtrees were skipped (permission
        ///        denied) so total_bytes/file_count under-report. A caller
        ///        gating a capacity/fit decision MUST treat an incomplete
        ///        result as "unknown", never as "fits".
        bool complete{true};
        /// @brief Count of directory subtrees skipped due to permission denied.
        std::uintmax_t skipped_dirs{0};
    };

    /// @brief Calculate total size and file count of a directory (recursive)
    /// @param dir_path Directory path
    /// @return Expected containing size info or error code
    [[nodiscard]] static auto getDirectorySizeAndCount(const std::filesystem::path& dir_path)
        -> std::expected<DirectorySizeInfo, error_code>;

    /// @brief Get available disk space at path
    /// @param path Path to check
    /// @return Expected containing available bytes or error code
    [[nodiscard]] static auto getAvailableSpace(const std::filesystem::path& path)
        -> std::expected<std::uintmax_t, error_code>;

    /// @brief Test seam for the saturating byte-accumulate guard in the recursive size
    ///        walk: total + size clamped to UINTMAX, never wrapping. file_size() reports
    ///        the LOGICAL size, so attacker-created sparse files can each claim exabytes; a
    ///        wrapped total would under-report and let an oversized set be judged to fit
    ///        (fail open), so the accumulate clamps to keep a capacity check failing closed.
    [[nodiscard]] static std::uintmax_t saturatingAddSizeForTesting(std::uintmax_t total,
                                                                    std::uintmax_t size);

    /// @brief Observable outcome of the recursive size walk's directory-open step, for the
    ///        permission-denied test seam below.
    struct DirectoryOpenStepForTesting {
        /// @brief False means the whole scan fails closed (a genuine read error); true means
        ///        the walk continues (an opened directory or a permission-denied skip).
        bool continued{false};
        /// @brief DirectorySizeInfo::complete after the step -- false when a skipped subtree
        ///        flagged the result partial.
        bool complete_after{true};
        /// @brief DirectorySizeInfo::skipped_dirs after the step.
        std::uintmax_t skipped_dirs_after{0};
    };

    /// @brief Test seam for the permission-denied subtree handling in the recursive size walk.
    ///        A directory that denies enumeration is not a deterministic unit fixture on Windows
    ///        (a self-DENY ACL is bypassable by an elevated runner and breaks temp-dir cleanup),
    ///        so this runs the REAL classify + record chain the walk uses on the std::error_code
    ///        that constructing a directory_iterator on such a directory yields: a
    ///        permission_denied error is a NON-FATAL skip that flags the result incomplete
    ///        (continued=true, complete_after=false, one skipped dir), while any OTHER error fails
    ///        the whole scan closed (continued=false). This proves the flag-setting chain, not
    ///        just the error classification.
    [[nodiscard]] static DirectoryOpenStepForTesting applyDirectoryOpenErrorForTesting(
        const std::error_code& ec);

private:
    /// @brief Normalize a path (resolve .., ., remove redundant separators)
    /// @param path Path to normalize
    /// @return Expected containing normalized path or error code
    /// @note Internal only -- used by isSafePath()
    [[nodiscard]] static auto normalize(const std::filesystem::path& path)
        -> std::expected<std::filesystem::path, error_code>;

    /// @brief Simple wildcard matching (*, ?)
    /// @param str String to match
    /// @param pattern Pattern with wildcards
    /// @return True if matches
    [[nodiscard]] static bool wildcardMatch(std::string_view str,
                                            std::string_view pattern) noexcept;
};

}  // namespace sak
