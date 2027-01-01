// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_product_tool_runner.h"

#include "sak/ai/ai_lease_manager.h"
#include "sak/ai/ai_mcp_session_pool.h"
#include "sak/ai/ai_skill_store.h"
#include "sak/ai/ai_tool_health_ledger.h"
#include "sak/ai/tools/ai_app_action_tool_handler.h"
#include "sak/ai/tools/ai_download_tool_handler.h"
#include "sak/ai/tools/ai_flow_tool_handler.h"
#include "sak/ai/tools/ai_gateway_tool_handler.h"
#include "sak/ai/tools/ai_offline_tool_handler.h"
#include "sak/ai/tools/ai_package_tool_handler.h"
#include "sak/ai/tools/ai_session_search_tool_handler.h"
#include "sak/ai/tools/ai_skill_tool_handler.h"
#include "sak/ai/tools/ai_web_fetch_tool_handler.h"
#include "sak/app_action_registry.h"
#include "sak/app_action_service.h"
#include "sak/app_mutating_actions.h"
#include "sak/app_readonly_actions.h"
#include "sak/chocolatey_manager.h"
#include "sak/elevation_broker.h"
#include "sak/elevation_manager.h"
#include "sak/logger.h"
#include "sak/package_list_manager.h"

#include <QCoreApplication>
#include <QDir>
#include <QStringList>

#include <utility>
#include <vector>

namespace sak::ai {

namespace {

/// Where the bundled Chocolatey lives beside the program (the panel reads the same folder).
constexpr QLatin1StringView kBundledChocolateyFolder{"tools/chocolatey"};

std::vector<std::shared_ptr<const IAiToolFamilyHandler>> familiesFor(
    const AiToolServices& services, IAiToolRunner* product_runner) {
    const auto packages = std::make_shared<AiPackageToolHandler>(services.chocolatey);
    std::vector<std::shared_ptr<const IAiToolFamilyHandler>> families{
        packages,
        std::make_shared<AiOfflineToolHandler>(AiOfflineToolHandler::Services{
            .package_lists = services.package_lists,
            .packages = packages.get(),
            .operation_running = services.offline_running,
        }),
        std::make_shared<AiDownloadToolHandler>(),
        std::make_shared<AiCommandToolHandler>(AiCommandToolHandler::Services{
            .elevation = services.elevation,
            .record_command = services.record_command,
            .elevation_holds = services.elevation_holds,
        }),
        std::make_shared<AiAppActionToolHandler>(AiAppActionToolHandler::Services{
            .service = services.app_actions,
            .registry = services.app_action_registry,
        }),
        std::make_shared<AiGatewayToolHandler>(AiGatewayToolHandler::Services{
            .mcp_pool = services.mcp_pool,
            .call_finished = services.mcp_call_finished,
            .registry = {},
        }),
        std::make_shared<AiSubagentToolHandler>(AiSubagentToolHandler::Services{
            .child_runner = services.subagent_tool_runner != nullptr ? services.subagent_tool_runner
                                                                     : product_runner,
            .make_client = services.subagent_client,
            .lease_manager_available = services.leases != nullptr,
            .wall_clock_timeout_ms = kAiSubagentWallClockTimeoutMs,
            .child_stop_grace_ms = kAiSubagentChildStopGraceMs,
        }),
        std::make_shared<AiSkillToolHandler>(services.skills),
        std::make_shared<AiSessionSearchToolHandler>(),
        std::make_shared<AiScreenshotToolHandler>(services.screen_grab),
        std::make_shared<AiWebFetchToolHandler>(),
    };
    if (services.flow_runs != nullptr) {
        // Built here, on the runner's thread, as the family requires.
        families.push_back(std::make_shared<AiFlowToolHandler>(AiFlowToolHandler::Services{
            .runs = services.flow_runs,
            .runner = product_runner,
            .chat_runs = services.chat_runs,
        }));
    }
    return families;
}

}  // namespace

std::unique_ptr<AiFamilyToolRunner> makeProductToolRunner(const AiToolServices& services,
                                                          QObject* parent) {
    auto runner = std::make_unique<AiFamilyToolRunner>(parent);
    runner->setLeaseManager(services.leases);
    runner->setHealthLedger(services.health);
    runner->setHostElevated(services.host_elevated);
    for (const auto& family : familiesFor(services, runner.get())) {
        if (!runner->addHandler(family)) {
            sak::logError("The product tool runner could not be built: a tool family was refused");
            return {};
        }
    }
    return runner;
}

/// What the host owns, in the order it is built and the reverse of the order it goes.
struct AiToolServiceHost::Owned {
    ChocolateyManager chocolatey;
    PackageListManager package_lists;
    AiLeaseManager leases;
    AiToolHealthLedger health;
    ElevationBroker elevation;
    AppActionRegistry app_action_registry;
    AppActionService app_actions;
    SkillStore skills;

    explicit Owned(std::shared_ptr<QuickActionController> quick_actions)
        : app_actions(std::move(quick_actions)) {}
};

AiToolServiceHost::AiToolServiceHost(std::shared_ptr<QuickActionController> quick_actions,
                                     AiScreenshotToolHandler::ScreenGrab screen_grab)
    : m_owned(std::make_unique<Owned>(std::move(quick_actions)))
    , m_offline_running(std::make_shared<std::atomic_bool>(false))
    , m_screen_grab(std::move(screen_grab))
    , m_mcp_pool(std::make_shared<AiMcpSessionPool>()) {
    m_elevation_holds = AiElevationHolds::create(aiBrokerElevationHelper(m_owned->elevation));
    const QString chocolatey_path =
        QDir(QCoreApplication::applicationDirPath()).filePath(QString(kBundledChocolateyFolder));
    if (!m_owned->chocolatey.initialize(chocolatey_path)) {
        sak::logWarning("AI tool services: the bundled package manager is unavailable at {}",
                        chocolatey_path.toStdString());
    }
    (void)m_owned->app_actions.registerInto(m_owned->app_action_registry);
    (void)registerReadOnlyAppActionsInto(m_owned->app_action_registry);
    (void)registerMutatingAppActionsInto(m_owned->app_action_registry);
    QStringList skill_errors;
    if (!m_owned->skills.loadDefaults(&skill_errors)) {
        sak::logWarning("AI tool services: the skill catalog loaded with {} errors",
                        std::to_string(skill_errors.size()));
    }
}

AiToolServiceHost::~AiToolServiceHost() {
    // Only this host's own broker: its helper is the AI and flow side's, never Partition
    // Manager's (AiElevationHolds).
    m_owned->elevation.shutdown();
}

AiToolServices AiToolServiceHost::services() const {
    return AiToolServices{
        .leases = &m_owned->leases,
        .health = &m_owned->health,
        .host_elevated = ElevationManager::isElevated(),
        .chocolatey = &m_owned->chocolatey,
        .package_lists = &m_owned->package_lists,
        .offline_running = m_offline_running,
        .elevation = &m_owned->elevation,
        .elevation_holds = m_elevation_holds,
        .record_command = {},
        .app_actions = &m_owned->app_actions,
        .app_action_registry = &m_owned->app_action_registry,
        .skills = &m_owned->skills,
        .screen_grab = m_screen_grab,
        .mcp_pool = m_mcp_pool,
        .mcp_call_finished = {},
        .subagent_client = {},
        .subagent_tool_runner = nullptr,
        .chat_runs = nullptr,
        .flow_runs = nullptr,
    };
}

}  // namespace sak::ai
