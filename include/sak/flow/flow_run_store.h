// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_run_store.h
/// @brief Workflow runs on disk: runs/<run-id>/run.json, written whole after every change of a
/// step, in the program's data folder (data/flows/runs). A run's change log and report sit in
/// the same folder.

#include "sak/flow/flow_run.h"
#include "sak/no_follow_fs.h"

#include <QString>
#include <QStringList>

#include <expected>

namespace sak::flow {

class FlowRunStore {
public:
    /// Most runs listed.
    static constexpr int kMaxRuns = 5000;
    /// Largest run file read, in bytes.
    static constexpr qint64 kMaxRunBytes = qint64{4} * 1024 * 1024;

    /// The runs under @p root (created when missing).
    [[nodiscard]] static std::expected<FlowRunStore, QString> open(
        const no_follow::HeldDirectory& root);

    /// A new run id: local time and 8 random hex digits, e.g. 20261119-221400-0a1b2c3d.
    [[nodiscard]] static QString newRunId();
    [[nodiscard]] static bool validRunId(const QString& run_id);

    [[nodiscard]] std::expected<void, QString> save(const FlowRun& run) const;
    [[nodiscard]] std::expected<FlowRun, QString> load(const QString& run_id) const;
    /// Every run id, oldest first.
    [[nodiscard]] std::expected<QStringList, QString> list() const;
    /// The held folder of one run (created when missing), for its change log and report.
    [[nodiscard]] std::expected<no_follow::HeldDirectory, QString> runFolder(
        const QString& run_id) const;
    /// The held folder every run is under, as it was opened (never resolved again): a run's
    /// artifacts are kept in its own folder below it (ai::AiRunArtifactStore).
    [[nodiscard]] const no_follow::HeldDirectory& root() const noexcept { return m_runs; }

private:
    explicit FlowRunStore(no_follow::HeldDirectory runs) : m_runs(std::move(runs)) {}
    no_follow::HeldDirectory m_runs;
};

}  // namespace sak::flow
