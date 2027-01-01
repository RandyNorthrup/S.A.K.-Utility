// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/bundled_tools_manager.h"

#include "sak/no_follow_fs.h"

#include <QFileInfo>

namespace sak {

BundledToolsManager& BundledToolsManager::instance() {
    static BundledToolsManager instance;
    return instance;
}

BundledToolsManager::BundledToolsManager() : m_base_path(QCoreApplication::applicationDirPath()) {}

QString BundledToolsManager::toolsPath() const {
    return m_base_path + "/tools";
}

QString BundledToolsManager::scriptsPath() const {
    return m_base_path + "/scripts";
}

QString BundledToolsManager::psModulePath(const QString& module_name) const {
    return QString("%1/tools/ps_modules/%2").arg(m_base_path, module_name);
}

QString BundledToolsManager::scriptPath(const QString& script_name) const {
    return QString("%1/scripts/%2").arg(m_base_path, script_name);
}

QString BundledToolsManager::toolPath(const QString& category, const QString& exe_name) const {
    return QString("%1/tools/%2/%3").arg(m_base_path, category, exe_name);
}

bool BundledToolsManager::toolExists(const QString& category, const QString& exe_name) const {
    // Fail closed: a resolved DIRECTORY (an empty/"." exe_name collapses the path onto a parent
    // folder that exists) is not a runnable tool -- require a regular file, not mere presence.
    const QFileInfo info(toolPath(category, exe_name));
    return info.exists() && info.isFile();
}

bool BundledToolsManager::isTrustedToolFile(const QString& path, const QString& root) {
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile() || info.isSymLink() || info.isJunction()) {
        return false;
    }
    return no_follow::pathWithinRoot(path, root);
}

bool BundledToolsManager::scriptExists(const QString& script_name) const {
    const QFileInfo info(scriptPath(script_name));
    return info.exists() && info.isFile();
}

bool BundledToolsManager::moduleExists(const QString& module_name) const {
    // A PowerShell module is its own named subdirectory. An empty/"."/".." name resolves to the
    // ps_modules root (or its parent), which exists -- reject it so only a real module matches.
    const QString trimmed = module_name.trimmed();
    if (trimmed.isEmpty() || trimmed == QStringLiteral(".") || trimmed == QStringLiteral("..")) {
        return false;
    }
    const QDir module_dir(psModulePath(module_name));
    return module_dir.exists();
}

QString BundledToolsManager::getModuleImportCommand(const QString& module_name) const {
    QString module_path = psModulePath(module_name);
    // Escape for a PowerShell single-quoted string literal: a literal single quote is doubled
    // ('') so an attacker-supplied module name cannot close the quote and inject a command. Do
    // this FIRST, before any other substitution, so no earlier edit can reintroduce a bare quote.
    module_path.replace(QLatin1Char('\''), QStringLiteral("''"));
    // Escape backslashes for PowerShell
    module_path.replace("\\", "\\\\");
    return QString("Import-Module '%1' -Force").arg(module_path);
}

}  // namespace sak
