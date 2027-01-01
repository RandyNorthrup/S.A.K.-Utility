// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/user_profile_types.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

namespace sak {

/**
 * @brief Intelligent file filtering to exclude dangerous and unnecessary files
 *
 * Prevents corruption by excluding:
 * - Registry hives (NTUSER.DAT, UsrClass.dat)
 * - Lock files and temp files
 * - Cache directories
 * - Machine-specific encrypted data
 */
class SmartFileFilter {
public:
    explicit SmartFileFilter(SmartFilter rules = SmartFilter());

    /**
     * @brief Check if a file should be excluded from backup
     * @param file_info File to check
     * @param profile_path User profile root path
     * @return true if file should be EXCLUDED
     */
    [[nodiscard]] bool shouldExcludeFile(const QFileInfo& file_info,
                                         const QString& profile_path) const;

    /**
     * @brief Check if a folder should be excluded
     * @param folder_info Folder to check
     * @param profile_path User profile root path
     * @return true if folder should be EXCLUDED
     */
    [[nodiscard]] bool shouldExcludeFolder(const QFileInfo& folder_info,
                                           const QString& profile_path) const;

    /**
     * @brief Check if file exceeds size limit
     * @param size File size in bytes
     * @return true if file is too large
     */
    [[nodiscard]] bool exceedsSizeLimit(qint64 size) const;

    /**
     * @brief Get human-readable reason for exclusion
     * @param file_info File that was excluded
     * @return Reason string
     */
    [[nodiscard]] QString getExclusionReason(const QFileInfo& file_info) const;

    /**
     * @brief Get the filter rules
     */
    [[nodiscard]] const SmartFilter& getRules() const { return m_rules; }

    /**
     * @brief Update filter rules
     */
    void setRules(const SmartFilter& rules);

    /**
     * @brief Check if path is in AppData cache directory
     */
    static bool isInCacheDirectory(const QString& path);

    /**
     * @brief Check if file is a dangerous system file
     */
    [[nodiscard]] bool isDangerousFile(const QString& file_name) const;

    /**
     * @brief Exclusion patterns that failed to compile as regular expressions.
     *
     * Each entry is "<pattern>: <error>". An invalid rule is dropped from the
     * active pattern set, so callers should surface these to the user rather
     * than silently letting the intended-to-exclude files through.
     */
    [[nodiscard]] const QStringList& invalidPatterns() const { return m_invalidPatterns; }

    /**
     * @brief Whether any configured exclude pattern was rejected.
     *
     * True when at least one exclude_patterns entry failed to compile or
     * exceeded the length bound and was therefore dropped from the active set.
     * A caller that requires the exclusion set to be complete (every configured
     * pattern honored) should check this and fail closed -- refusing to proceed
     * rather than backing up files an invalid rule was meant to exclude.
     */
    [[nodiscard]] bool hasInvalidPatterns() const { return !m_invalidPatterns.isEmpty(); }

private:
    void compileRegexPatterns();
    [[nodiscard]] bool matchesPattern(const QString& file_name) const;
    [[nodiscard]] bool isInExcludedFolder(const QString& relative_path) const;

    SmartFilter m_rules;
    QVector<QRegularExpression> m_compiled_patterns;
    QStringList m_invalidPatterns;
    QSet<QString> m_dangerous_files_set;
    QSet<QString> m_exclude_folders_set;
};

}  // namespace sak
