// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_cancellation_token.h"
#include "sak/ai/ai_tool_dispatcher.h"
#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHash>
#include <QString>

#include <memory>

namespace sak {
class HostedJobGate;
}

/// @file ai_family_tool_runner.h
/// @brief The product's tool runner: @ref IAiToolRunner over S.A.K.'s tool families. Each call
/// runs on a worker of the global thread pool, through @ref AiToolDispatcher (policy, lease,
/// health and availability in front of the family's execute()), and its result comes back by
/// queued signal to the runner's thread, where it is settled.
///
/// Stop: each call runs under its own child of the run's cancel token. cancel() raises it; a call
/// whose worker had not begun settles Cancelled, one that had begun settles Interrupted once its
/// worker returned (a family's execute() polls the token, and a command's Job is killed by the
/// broker's own cancel). A call stopped through the run's token (the caller canceled the turn)
/// ends the same way.
///
/// Configure first: add every handler and set the lease manager and health ledger before the
/// first run(); the workers share them without a lock.

namespace sak::ai {

class AiFamilyToolRunner final : public IAiToolRunner {
    Q_OBJECT

public:
    explicit AiFamilyToolRunner(QObject* parent = nullptr);
    /// Stops every running call; their workers finish in the background and nothing settles.
    /// The owner calls cancelAll() and waits for idle() first.
    ~AiFamilyToolRunner() override;
    AiFamilyToolRunner(const AiFamilyToolRunner&) = delete;
    AiFamilyToolRunner& operator=(const AiFamilyToolRunner&) = delete;
    AiFamilyToolRunner(AiFamilyToolRunner&&) = delete;
    AiFamilyToolRunner& operator=(AiFamilyToolRunner&&) = delete;

    /// Adds @p handler for every tool it names. Refused (false, logged, nothing added) when a
    /// name is already taken, the handler is null, or a call has already run.
    bool addHandler(const std::shared_ptr<const IAiToolFamilyHandler>& handler);
    /// Serializes mutating calls; without one a call that needs a lease is refused. Not owned.
    void setLeaseManager(AiLeaseManager* manager);
    /// The lease manager this runner's calls take their lease from is set: the one answer to
    /// "can a mutating call run here", for the judge's session state as for the runner.
    [[nodiscard]] bool hasLeaseManager() const;
    /// Suppresses a tool that keeps failing. Not owned.
    void setHealthLedger(AiToolHealthLedger* ledger);
    /// Whether S.A.K. runs elevated (ElevationManager::isElevated()), for the policy and for
    /// whether a call leads to a UAC prompt.
    void setHostElevated(bool host_elevated) { m_host_elevated = host_elevated; }

    [[nodiscard]] bool hasTool(const QString& tool_name) const;

    [[nodiscard]] AiToolPreparation prepare(const OpenAIFunctionCall& call,
                                            const AiToolCallContext& context) const override;
    bool cancel(const QString& call_id, const QString& reason) override;
    qsizetype cancelAll(const QString& reason) override;

Q_SIGNALS:
    // A running call's progress notes are IAiToolRunner::noteReported (reportNote).
    /// A running call wrote @p path into its chat's artifacts.
    void artifactWritten(const QString& call_id, const QString& path);

protected:
    void start(const AiToolRunRequest& request) override;

private:
    /// What a call's worker hands back.
    struct WorkResult {
        AiToolDispatcher::DispatchOutcome outcome;
        /// The worker began the call (false: it was stopped before it began).
        bool began{false};
        /// What escaped the dispatcher, when anything did.
        QString thrown;
    };

    struct Call {
        AiToolRunRequest request;
        CancellationToken token;
        QFutureWatcher<WorkResult>* watcher{nullptr};
        QElapsedTimer timer;
        bool mutating{false};
        bool stopping{false};
        QString stop_reason;
    };

    [[nodiscard]] std::shared_ptr<const IAiToolFamilyHandler> handlerFor(
        const QString& tool_name) const;
    [[nodiscard]] AiToolCallRequest policyRequestFor(const IAiToolFamilyHandler& handler,
                                                     const QString& tool_name,
                                                     const QJsonObject& arguments,
                                                     const AiToolCallContext& context,
                                                     bool human_confirmed) const;
    void fillFromPolicy(const AiToolCallRequest& policy_request,
                        const AiToolCallContext& context,
                        AiToolPreparation* preparation) const;
    [[nodiscard]] AiToolCallReport reportFor(const QString& call_id);
    void settleUnstartable(const AiToolRunRequest& request, const QString& reason);
    void onWorkFinished(const QString& call_id);
    [[nodiscard]] static QString stopReasonOf(const Call& call, bool began);
    [[nodiscard]] static AiToolSettlement settlementFor(const Call& call, const WorkResult& work);

    std::shared_ptr<AiToolDispatcher> m_dispatcher;
    QHash<QString, std::shared_ptr<const IAiToolFamilyHandler>> m_handlers;
    QHash<QString, Call> m_calls;
    std::shared_ptr<sak::HostedJobGate> m_report_gate;
    bool m_host_elevated{false};
    bool m_ran_once{false};
};

}  // namespace sak::ai
