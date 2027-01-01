// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_run_store.h"

#include "sak/flow/flow_file_io.h"
#include "sak/flow/flow_json.h"

#include <QDateTime>
#include <QRegularExpression>

#include <utility>

namespace sak::flow {

namespace {

constexpr int kRunIdRandomDigits = 8;
QString kRunFile() {
    return QStringLiteral("run.json");
}

}  // namespace

std::expected<FlowRunStore, QString> FlowRunStore::open(const no_follow::HeldDirectory& root) {
    std::expected<no_follow::HeldDirectory, QString> runs = root.child(QStringLiteral("runs"),
                                                                       true);
    if (!runs) {
        return std::unexpected(
            QStringLiteral("Cannot open the workflow runs folder: %1").arg(runs.error()));
    }
    return FlowRunStore(std::move(*runs));
}

QString FlowRunStore::newRunId() {
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-")) +
           no_follow::randomToken().left(kRunIdRandomDigits).toLower();
}

bool FlowRunStore::validRunId(const QString& run_id) {
    static const QRegularExpression kPattern(QStringLiteral("^\\d{8}-\\d{6}-[0-9a-f]{8}$"));
    return kPattern.match(run_id).hasMatch();
}

std::expected<no_follow::HeldDirectory, QString> FlowRunStore::runFolder(
    const QString& run_id) const {
    if (!validRunId(run_id)) {
        return std::unexpected(QStringLiteral("\"%1\" is not a workflow run id").arg(run_id));
    }
    return m_runs.child(run_id, true);
}

std::expected<void, QString> FlowRunStore::save(const FlowRun& run) const {
    const std::expected<no_follow::HeldDirectory, QString> folder = runFolder(run.run_id);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return writeFlowFile(*folder,
                         kRunFile(),
                         FlowJson::canonical(run.toJson(), QStringLiteral("run"), {}),
                         no_follow::Publish::ReplaceName);
}

std::expected<FlowRun, QString> FlowRunStore::load(const QString& run_id) const {
    if (!validRunId(run_id)) {
        return std::unexpected(QStringLiteral("\"%1\" is not a workflow run id").arg(run_id));
    }
    const std::expected<no_follow::HeldDirectory, QString> folder = m_runs.child(run_id, false);
    if (!folder) {
        return std::unexpected(QStringLiteral("there is no run %1").arg(run_id));
    }
    const FlowFileRead read = readFlowFile(*folder, kRunFile(), kMaxRunBytes);
    if (read.status != FlowReadStatus::Ok) {
        return std::unexpected(read.status == FlowReadStatus::Missing
                                   ? QStringLiteral("the run %1 has no run file").arg(run_id)
                                   : read.error);
    }
    const std::expected<QJsonObject, QString> parsed = FlowJson::parseObject(read.bytes);
    if (!parsed) {
        return std::unexpected(
            QStringLiteral("the run %1 cannot be read: %2").arg(run_id, parsed.error()));
    }
    return FlowRun::fromJson(*parsed);
}

std::expected<QStringList, QString> FlowRunStore::list() const {
    std::expected<QStringList, QString> folders = listFlowFolders(m_runs, kMaxRuns);
    if (!folders) {
        return std::unexpected(folders.error());
    }
    QStringList runs;
    for (const QString& name : *folders) {
        if (validRunId(name)) {
            runs.append(name);
        }
    }
    return runs;
}

}  // namespace sak::flow
