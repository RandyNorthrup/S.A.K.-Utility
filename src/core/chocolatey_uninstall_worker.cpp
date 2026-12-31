// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file chocolatey_uninstall_worker.cpp
/// @brief Uninstall one Chocolatey package on a worker thread, for Application Management.

#include "sak/chocolatey_uninstall_worker.h"

#include "sak/chocolatey_manager.h"

#include <utility>

namespace sak {

ChocolateyUninstallWorker::ChocolateyUninstallWorker(std::shared_ptr<ChocolateyManager> manager,
                                                     QString package_id,
                                                     QObject* parent)
    : WorkerBase(parent), m_manager(std::move(manager)), m_package_id(std::move(package_id)) {}

auto ChocolateyUninstallWorker::execute() -> std::expected<void, sak::error_code> {
    if (!m_manager) {
        Q_EMIT uninstallFinished(
            m_package_id, false, -1, QStringLiteral("Chocolatey is not set up"));
        return std::unexpected(sak::error_code::execution_failed);
    }
    const ChocolateyManager::Result result = m_manager->uninstallPackage(m_package_id, true);
    Q_EMIT uninstallFinished(m_package_id,
                             result.success,
                             result.exit_code,
                             result.success ? result.output : result.error_message);
    if (!result.success) {
        return std::unexpected(sak::error_code::execution_failed);
    }
    return {};
}

}  // namespace sak
