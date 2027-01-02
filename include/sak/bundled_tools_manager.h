// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QString>

namespace sak {

/**
 * @brief Manages access to bundled tools and scripts
 *
 * Provides paths to bundled PowerShell modules, scripts, and executables
 * that are included in the application distribution.
 */
class BundledToolsManager {
public:
    /**
     * @brief Get singleton instance
     */
    static BundledToolsManager& instance();

    BundledToolsManager(const BundledToolsManager&) = delete;
    BundledToolsManager& operator=(const BundledToolsManager&) = delete;

    /**
     * @brief Get path to bundled tools directory
     */
    [[nodiscard]] QString toolsPath() const;

    /**
     * @brief Get path to bundled scripts directory
     */
    [[nodiscard]] QString scriptsPath() const;

    /**
     * @brief Get path to a specific PowerShell module
     * @param module_name Name of the module (e.g., "PSWindowsUpdate")
     */
    [[nodiscard]] QString psModulePath(const QString& module_name) const;

    /**
     * @brief Get path to a specific script
     * @param script_name Name of the script (e.g., "browser_cache_clear.ps1")
     */
    [[nodiscard]] QString scriptPath(const QString& script_name) const;

    /**
     * @brief Get path to a specific tool executable
     * @param category Tool category (e.g., "sysinternals")
     * @param exe_name Executable name (e.g., "PsExec.exe")
     */
    [[nodiscard]] QString toolPath(const QString& category, const QString& exe_name) const;

    /**
     * @brief Check if a bundled tool exists
     */
    [[nodiscard]] bool toolExists(const QString& category, const QString& exe_name) const;

    /**
     * @brief True when @p path may be run as a bundled tool: a real regular file, not a link
     *        itself, whose real path (every junction and symbolic link on the way resolved,
     *        no_follow::pathWithinRoot) lies inside @p root resolved the same way.
     *
     * A junction in a folder between @p root and the file, pointing outside, refuses: the
     * QFileInfo::canonicalFilePath comparison this replaces let it through, because Qt 6 does
     * not resolve a junction there. A @p root that is itself reached through a junction is fine.
     */
    [[nodiscard]] static bool isTrustedToolFile(const QString& path, const QString& root);

    /**
     * @brief Check if a bundled script exists
     */
    [[nodiscard]] bool scriptExists(const QString& script_name) const;

    /**
     * @brief Check if a bundled PowerShell module exists
     */
    [[nodiscard]] bool moduleExists(const QString& module_name) const;

    /**
     * @brief Get PowerShell command to import a bundled module
     * @param module_name Name of the module
     * @return PowerShell command string
     */
    [[nodiscard]] QString getModuleImportCommand(const QString& module_name) const;

private:
    BundledToolsManager();
    ~BundledToolsManager() = default;

    QString m_base_path;
};

}  // namespace sak
