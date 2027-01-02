// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/smart_file_filter.h"

#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"

#include <QDir>

#include <algorithm>
#include <utility>

namespace sak {

namespace {

// Upper bound on an exclude-pattern's source length. Filename-matching regexes
// are short in practice; anything longer is treated as invalid rather than
// compiled, bounding the work a pathological rule can force on every filename.
constexpr int kMaxExcludePatternLength = 1024;
}  // namespace

SmartFileFilter::SmartFileFilter(SmartFilter rules) : m_rules(std::move(rules)) {
    compileRegexPatterns();

    // Convert lists to sets for faster lookup
    for (const QString& file : m_rules.dangerous_files) {
        m_dangerous_files_set.insert(file.toLower());
    }

    // Defense in depth: the registry-hive protections are non-negotiable. A caller can
    // hand us an empty or hand-built rules struct whose dangerous_files list dropped
    // them, so re-union the mandatory set -- NTUSER.DAT and friends can never be
    // filtered back in as copyable and corrupt a live profile on restore.
    for (const QString& file : SmartFilter::mandatoryDangerousFiles()) {
        m_dangerous_files_set.insert(file.toLower());
    }

    for (const QString& folder : m_rules.exclude_folders) {
        m_exclude_folders_set.insert(folder.toLower());
    }
}

void SmartFileFilter::setRules(const SmartFilter& rules) {
    m_rules = rules;
    compileRegexPatterns();

    m_dangerous_files_set.clear();
    for (const QString& file : m_rules.dangerous_files) {
        m_dangerous_files_set.insert(file.toLower());
    }
    // Mandatory registry-hive protections survive any supplied rules (see ctor).
    for (const QString& file : SmartFilter::mandatoryDangerousFiles()) {
        m_dangerous_files_set.insert(file.toLower());
    }

    m_exclude_folders_set.clear();
    for (const QString& folder : m_rules.exclude_folders) {
        m_exclude_folders_set.insert(folder.toLower());
    }
}

void SmartFileFilter::compileRegexPatterns() {
    m_compiled_patterns.clear();
    m_invalidPatterns.clear();

    for (const QString& pattern : m_rules.exclude_patterns) {
        // Record and log every rejected rule instead of dropping it silently:
        // otherwise files the user meant to exclude are processed with no
        // indication the pattern was invalid. Callers can fail closed via
        // hasInvalidPatterns().
        QString error;
        if (pattern.length() > kMaxExcludePatternLength) {
            error =
                QStringLiteral("pattern exceeds %1-character limit").arg(kMaxExcludePatternLength);
        } else {
            const QRegularExpression regex(pattern, QRegularExpression::CaseInsensitiveOption);
            if (regex.isValid()) {
                m_compiled_patterns.append(regex);
                continue;
            }
            error = regex.errorString();
        }
        const QString detail = QStringLiteral("%1: %2").arg(pattern, error);
        m_invalidPatterns.append(detail);
        logWarning("SmartFileFilter: ignoring invalid exclude pattern {}", detail.toStdString());
    }
}

bool SmartFileFilter::shouldExcludeFile(const QFileInfo& file_info,
                                        const QString& profile_path) const {
    const QString file_name = file_info.fileName();
    const QString absolute_path = file_info.absoluteFilePath();

    // 1. Check if it's a dangerous file (NTUSER.DAT, etc.)
    if (isDangerousFile(file_name)) {
        return true;
    }

    // 2. Check file size
    if (exceedsSizeLimit(file_info.size())) {
        return true;
    }

    // 3. Check filename patterns (*.tmp, *.lock, etc.)
    if (matchesPattern(file_name)) {
        return true;
    }

    // 4. Check if in excluded folder (Cache, Temp, etc.)
    const QString relative_path = QDir(profile_path).relativeFilePath(absolute_path);
    if (isInExcludedFolder(relative_path)) {
        return true;
    }

    // 5. Check if in cache directory
    if (m_rules.exclude_cache_paths && isInCacheDirectory(absolute_path)) {
        return true;
    }

    return false;
}

bool SmartFileFilter::shouldExcludeFolder(const QFileInfo& folder_info,
                                          const QString& profile_path) const {
    const QString folder_name = folder_info.fileName();
    const QString absolute_path = folder_info.absoluteFilePath();

    // Check if folder name is in exclusion list
    if (m_exclude_folders_set.contains(folder_name.toLower())) {
        return true;
    }

    // Check relative path for excluded folders
    const QString relative_path = QDir(profile_path).relativeFilePath(absolute_path);
    if (isInExcludedFolder(relative_path)) {
        return true;
    }

    // Exclude cache directories
    if (m_rules.exclude_cache_paths && isInCacheDirectory(absolute_path)) {
        return true;
    }

    return false;
}

bool SmartFileFilter::exceedsSizeLimit(qint64 size) const {
    // Only enforce limit if enabled
    if (!m_rules.enable_file_size_limit) {
        return false;
    }
    return size > m_rules.max_single_file_size_bytes;
}

bool SmartFileFilter::isDangerousFile(const QString& file_name) const {
    return m_dangerous_files_set.contains(file_name.toLower());
}

bool SmartFileFilter::matchesPattern(const QString& file_name) const {
    return std::ranges::any_of(m_compiled_patterns,

                               [&file_name](const QRegularExpression& regex) {
                                   return regex.match(file_name).hasMatch();
                               });
}

bool SmartFileFilter::isInExcludedFolder(const QString& relative_path) const {
    // relative_path is whatever QDir::relativeFilePath() returned for a caller's
    // QFileInfo, so it can legitimately be empty; an empty path simply has no
    // components and is not in an excluded folder.
    // Split path into components
    QStringList components = relative_path.split('/', Qt::SkipEmptyParts);
    components.append(relative_path.split('\\', Qt::SkipEmptyParts));

    return std::ranges::any_of(components, [this](const QString& component) {
        return m_exclude_folders_set.contains(component.toLower());
    });
}

bool SmartFileFilter::isInCacheDirectory(const QString& path) {
    // Public entry point: path comes from the caller and an empty one contains no
    // cache pattern, which the search below already reports correctly.
    QString lower_path = path.toLower();

    // Common cache directory patterns
    QStringList cache_patterns = {
        "\\cache\\",
        "\\gpucache\\",
        "\\code cache\\",
        "\\shadercache\\",
        "\\webcache\\",
        "\\service worker\\",
        "\\session storage\\",
        "/cache/",
        "/gpucache/",
        "/code cache/",
        "/shadercache/",
        "/webcache/",
        "/service worker/",
        "/session storage/",
    };

    return std::ranges::any_of(cache_patterns,

                               [&lower_path](const QString& pattern) {
                                   return lower_path.contains(pattern);
                               });
}

QString SmartFileFilter::getExclusionReason(const QFileInfo& file_info) const {
    const QString file_name = file_info.fileName();

    if (isDangerousFile(file_name)) {
        return QString("Dangerous system file: %1 (would corrupt profile)").arg(file_name);
    }

    if (exceedsSizeLimit(file_info.size()) && m_rules.enable_file_size_limit) {
        return QString("File too large: %1 (limit: %2)")
            .arg(formatBytes(file_info.size()), formatBytes(m_rules.max_single_file_size_bytes));
    }

    if (matchesPattern(file_name)) {
        return QString("Matches exclusion pattern: %1").arg(file_name);
    }

    if (m_rules.exclude_cache_paths && isInCacheDirectory(file_info.absoluteFilePath())) {
        return "Located in cache directory";
    }

    return "Excluded by filter rules";
}

}  // namespace sak
