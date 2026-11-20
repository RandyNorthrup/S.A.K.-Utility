// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_report.h
/// @brief The customer report of a workflow run: drafted from the checklist and the change log,
/// edited by the technician, and exported only with a QC receipt for exactly that text.
///
/// Scan note: DiagnosticReportGenerator renders hardware diagnostics (benchmarks, SMART) as
/// HTML/JSON/CSV; a run report is a different subject (steps, evidence, changes), so it is not
/// reused.

#include "sak/flow/flow_change_log.h"
#include "sak/flow/flow_qc.h"
#include "sak/flow/flow_run.h"
#include "sak/no_follow_fs.h"

#include <QByteArray>
#include <QString>
#include <QVector>

#include <expected>

namespace sak::flow {

struct FlowReportInput {
    FlowRun run;
    QVector<FlowChangeItem> changes;
    QString recommendations;
};

class FlowReportBuilder {
public:
    static constexpr const char* kReportFile = "report.txt";
    static constexpr const char* kReceiptFile = "report-receipt.json";

    /// A first draft: summary, steps with evidence, changes made, what was not done, and
    /// recommendations. The section names are the ones the built-in QC filters look for.
    [[nodiscard]] static QString draft(const FlowReportInput& input);
    /// What QC checks a report of this run against.
    [[nodiscard]] static FlowQcContext qcContext(const FlowRun& run,
                                                 const QVector<FlowChangeItem>& changes);
    /// The report's bytes, refused unless @p receipt was issued by @p engine for exactly @p text.
    [[nodiscard]] static std::expected<QByteArray, QString> exportText(const QString& text,
                                                                       const FlowQcReceipt& receipt,
                                                                       const FlowQcEngine& engine);
    /// exportText(), then the report and its receipt written into the run's folder.
    [[nodiscard]] static std::expected<void, QString> save(const no_follow::HeldDirectory& folder,
                                                           const QString& text,
                                                           const FlowQcReceipt& receipt,
                                                           const FlowQcEngine& engine);
};

}  // namespace sak::flow
