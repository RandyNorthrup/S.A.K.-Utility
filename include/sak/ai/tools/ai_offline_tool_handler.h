// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_package_tool_handler.h"
#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/hosted_job_thread.h"
#include "sak/offline_deployment_worker.h"
#include "sak/package_list_manager.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

/// @file ai_offline_tool_handler.h
/// @brief sak_offline_downloader, headless: the package-list presets, a package search, and the
/// three operations (direct_download, build_bundle, install_bundle) run by an
/// OfflineDeploymentWorker on a hosted job thread, one at a time. Output goes into the call's
/// chat artifacts through a managed staging folder unless the call names an output_dir, which
/// must be absolute, outside the system, program and Start Menu trees, and reached through no
/// link or junction. A Stop cancels the worker; one that does not end within its grace is
/// reported and contained. The family never asks; the old AI panel's in-call question (until
/// phase F) comes in through run()'s OperationGate.

namespace sak::ai {

class AiOfflineToolHandler final : public IAiToolFamilyHandler {
public:
    /// Asked before an operation runs; false refuses it.
    using OperationGate = std::function<bool(
        const AiToolCallContext& context, const QString& operation, const QJsonObject& arguments)>;

    /// What the family runs with; none of it is owned.
    struct Services {
        PackageListManager* package_lists{nullptr};
        /// The package search the "search" operation uses.
        const AiPackageToolHandler* packages{nullptr};
        /// True while an operation runs (busy checks and the shutdown prompt read it too).
        std::shared_ptr<std::atomic_bool> operation_running;
    };

    explicit AiOfflineToolHandler(Services services);

    [[nodiscard]] QStringList toolNames() const override;
    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override;
    void prepare(const QString& tool_name,
                 const QJsonObject& arguments,
                 const AiToolCallContext& context,
                 AiToolPreparation* preparation) const override;
    [[nodiscard]] QJsonObject execute(const QString& tool_name,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& decision) const override;

    /// One sak_offline_downloader call; @p gate (may be empty) is asked before an operation.
    [[nodiscard]] QJsonObject run(const AiToolCallContext& context,
                                  const QJsonObject& arguments,
                                  const OperationGate& gate) const;
    /// One operation (direct_download, build_bundle or install_bundle) of a call.
    [[nodiscard]] QJsonObject runOperation(const AiToolCallContext& context,
                                           const QJsonObject& arguments,
                                           const QString& operation,
                                           const OperationGate& gate) const;
    [[nodiscard]] bool operationRunning() const;

    /// direct_download and build_bundle take a package list; install_bundle takes a manifest.
    [[nodiscard]] static bool needsPackages(const QString& operation);

private:
    struct RunResult {
        QString manifest_written;
        QString operation_error;
        QStringList log_lines;
        QJsonArray package_events;
        BatchStats final_stats;
        bool completed{false};
    };

    [[nodiscard]] static QJsonObject presetsResult();
    [[nodiscard]] QJsonObject searchResult(const AiToolCallContext& context,
                                           const QJsonObject& arguments,
                                           const QString& query) const;
    [[nodiscard]] static QString outputDirectory(const AiToolCallContext& context,
                                                 const QString& operation,
                                                 const QJsonObject& arguments,
                                                 QString* error_message);
    [[nodiscard]] RunResult executeOperation(const AiToolCallContext& context,
                                             const QString& operation,
                                             const QVector<QPair<QString, QString>>& packages,
                                             const QString& output_dir,
                                             const QJsonObject& arguments) const;
    /// What an operation's worker reports into: the job's end, the result, the call's reports
    /// and the gate that closes them once the caller stopped waiting.
    struct WorkerHooks {
        sak::HostedJobDone done;
        RunResult* run{nullptr};
        AiToolCallContext context;
        std::shared_ptr<sak::HostedJobGate> gate;
    };
    /// One operation's checked inputs: its packages, where its output goes and where the worker
    /// writes (a managed staging folder when the call named no output_dir).
    struct OperationPlan {
        QVector<QPair<QString, QString>> packages;
        QString output_dir;
        QString worker_output_dir;
        bool managed_output{false};
    };

    [[nodiscard]] static std::optional<OperationPlan> planOperation(
        const AiToolCallContext& context,
        const QJsonObject& arguments,
        const QString& operation,
        QString* error);
    static void connectWorker(const OfflineDeploymentWorker* worker,
                              const QObject* job_context,
                              const WorkerHooks& hooks);
    static void startWorker(OfflineDeploymentWorker* worker,
                            const QString& operation,
                            const QVector<QPair<QString, QString>>& packages,
                            const QString& output_dir,
                            const QJsonObject& arguments);
    static void reportStarted(const AiToolCallContext& context,
                              const QString& operation,
                              const QString& output_dir,
                              const QJsonObject& arguments);
    static void publishManagedArtifacts(const AiToolCallContext& context,
                                        bool managed_output,
                                        const QString& worker_output_dir,
                                        const QString& output_dir,
                                        RunResult* run_result);
    static void cleanupManagedStaging(bool managed_output,
                                      const QString& worker_output_dir,
                                      RunResult* run_result);
    static void reportArtifacts(const AiToolCallContext& context,
                                const QString& output_dir,
                                const QString& manifest_path,
                                QJsonObject* result);
    [[nodiscard]] static QJsonObject resultJson(const QString& operation,
                                                const QString& output_dir,
                                                const RunResult& run_result);

    Services m_services;
};

}  // namespace sak::ai
