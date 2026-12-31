// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_elevation_holds.h"

#include "sak/elevated_pipe_protocol.h"
#include "sak/elevation_broker.h"
#include "sak/logger.h"

#include <QJsonObject>
#include <QString>

#include <utility>

namespace sak::ai {

namespace {

class BrokerHelper final : public IAiElevationHelper {
public:
    explicit BrokerHelper(ElevationBroker& broker) : m_broker(&broker) {}

    bool start() override {
        if (m_broker->refreshConnectedHelper()) {
            return true;
        }
        const auto result = m_broker->executeTask(
            QString::fromLatin1(kHelperKeepAliveTaskId),
            QStringLiteral("Hold administrator rights for this AI or Workflows run"),
            QJsonObject{});
        return result.has_value() && result->success;
    }
    bool refresh() override { return m_broker->refreshConnectedHelper(); }
    void shutdown() override { m_broker->shutdown(); }

private:
    ElevationBroker* m_broker;  // not owned; outlives the adapter
};

}  // namespace

std::shared_ptr<IAiElevationHelper> aiBrokerElevationHelper(ElevationBroker& broker) {
    return std::make_shared<BrokerHelper>(broker);
}

/// One holder's hold on the shared helper.
class AiElevationHolds::Hold final : public UnattendedElevationHold {
public:
    explicit Hold(std::shared_ptr<AiElevationHolds> holds) : m_holds(std::move(holds)) {}
    ~Hold() override { releaseHold(); }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    Hold(Hold&&) = delete;
    Hold& operator=(Hold&&) = delete;

    bool acquire() override {
        if (m_held) {
            return m_holds->refresh();
        }
        m_held = m_holds->acquireOne();
        return m_held;
    }
    bool refresh() override { return m_held && m_holds->refresh(); }
    void release() override { releaseHold(); }

private:
    void releaseHold() {
        if (!m_held) {
            return;
        }
        m_held = false;
        m_holds->releaseOne();
    }

    std::shared_ptr<AiElevationHolds> m_holds;
    bool m_held{false};
};

AiElevationHolds::TaskScope::TaskScope(std::shared_ptr<AiElevationHolds> holds)
    : m_holds(std::move(holds)) {
    m_holds->taskStarted();
}

AiElevationHolds::TaskScope::~TaskScope() {
    m_holds->taskEnded();
}

AiElevationHolds::AiElevationHolds(std::shared_ptr<IAiElevationHelper> helper)
    : m_helper(std::move(helper)) {}

std::shared_ptr<AiElevationHolds> AiElevationHolds::create(
    std::shared_ptr<IAiElevationHelper> helper) {
    if (!helper) {
        sak::logError("AI elevation holds were created without a helper");
        return {};
    }
    return std::shared_ptr<AiElevationHolds>(new AiElevationHolds(std::move(helper)));
}

std::unique_ptr<UnattendedElevationHold> AiElevationHolds::newHold() {
    return std::make_unique<Hold>(shared_from_this());
}

std::unique_ptr<AiElevationHolds::TaskScope> AiElevationHolds::beginTask() {
    return std::make_unique<TaskScope>(shared_from_this());
}

int AiElevationHolds::holderCount() const {
    const std::scoped_lock lock(m_mutex);
    return m_holders;
}

bool AiElevationHolds::helperShutdownPending() const {
    const std::scoped_lock lock(m_mutex);
    return m_shutdown_pending;
}

bool AiElevationHolds::acquireOne() {
    // One lock around the helper's start and shutdown, so a last release on another thread can
    // never shut down a helper this holder has just been granted.
    const std::scoped_lock lock(m_mutex);
    if (!m_helper->start()) {
        return false;
    }
    ++m_holders;
    m_shutdown_pending = false;
    return true;
}

bool AiElevationHolds::refresh() {
    const std::scoped_lock lock(m_mutex);
    return m_helper->refresh();
}

void AiElevationHolds::releaseOne() {
    const std::scoped_lock lock(m_mutex);
    Q_ASSERT(m_holders > 0);
    --m_holders;
    if (m_holders > 0) {
        return;
    }
    // The last holder let go. A task still running through the helper keeps it until it ends.
    if (m_tasks > 0) {
        m_shutdown_pending = true;
        return;
    }
    m_helper->shutdown();
}

void AiElevationHolds::taskStarted() {
    const std::scoped_lock lock(m_mutex);
    ++m_tasks;
}

void AiElevationHolds::taskEnded() {
    const std::scoped_lock lock(m_mutex);
    Q_ASSERT(m_tasks > 0);
    --m_tasks;
    if (m_tasks == 0 && m_holders == 0 && m_shutdown_pending) {
        m_shutdown_pending = false;
        m_helper->shutdown();
    }
}

}  // namespace sak::ai
