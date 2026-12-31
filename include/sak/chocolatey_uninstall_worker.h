// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/worker_base.h"

#include <QString>

#include <memory>
#include <type_traits>

/// @file chocolatey_uninstall_worker.h
/// @brief Uninstall one Chocolatey package on a worker thread, for Application Management.
///
/// The panel's Uninstall button runs this; it calls ChocolateyManager::uninstallPackage, the same
/// headless seam the AI assistant's package tool calls (choco.exe by full path after its
/// signature check, the install root in data\chocolatey: chocolatey_layout.h). The panel builds
/// no command of its own.
namespace sak {

class ChocolateyManager;

class ChocolateyUninstallWorker : public WorkerBase {
    Q_OBJECT

public:
    ChocolateyUninstallWorker(std::shared_ptr<ChocolateyManager> manager,
                              QString package_id,
                              QObject* parent = nullptr);
    ~ChocolateyUninstallWorker() override { WorkerBase::stopAndJoin(); }

    ChocolateyUninstallWorker(const ChocolateyUninstallWorker&) = delete;
    ChocolateyUninstallWorker& operator=(const ChocolateyUninstallWorker&) = delete;
    ChocolateyUninstallWorker(ChocolateyUninstallWorker&&) = delete;
    ChocolateyUninstallWorker& operator=(ChocolateyUninstallWorker&&) = delete;

Q_SIGNALS:
    /// How the uninstall went: Chocolatey's exit code, and its error or output for the log.
    void uninstallFinished(const QString& package_id,
                           bool success,
                           int exit_code,
                           const QString& message);

protected:
    auto execute() -> std::expected<void, sak::error_code> override;

private:
    std::shared_ptr<ChocolateyManager> m_manager;
    QString m_package_id;
};

static_assert(std::is_base_of_v<WorkerBase, ChocolateyUninstallWorker>);

}  // namespace sak
