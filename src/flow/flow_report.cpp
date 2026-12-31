// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_report.h"

#include "sak/flow/flow_file_io.h"
#include "sak/flow/flow_json.h"

namespace sak::flow {

namespace {

QString kBranchNotTaken() {
    return QStringLiteral("not on the path this run took");
}

QString itemLine(const FlowRunItem& item) {
    const QString status = flowItemStatusName(item.status);
    const QString detail = item.status == FlowItemStatus::Done ? item.evidence : item.reason;
    return detail.isEmpty() ? QStringLiteral("- %1: %2").arg(item.title, status)
                            : QStringLiteral("- %1: %2 (%3)").arg(item.title, status, detail);
}

QStringList stepLines(const FlowRun& run) {
    QStringList lines;
    for (const FlowRunItem& item : run.items) {
        const bool shown = item.kind != QLatin1String("start") &&
                           (item.status != FlowItemStatus::Skipped ||
                            item.reason != kBranchNotTaken());
        if (shown) {
            lines.append(itemLine(item));
        }
    }
    return lines;
}

QStringList changeLines(const QVector<FlowChangeItem>& changes) {
    QStringList lines;
    for (const FlowChangeItem& change : changes) {
        const QString what = change.target.isEmpty() ? change.operation : change.target;
        lines.append(QStringLiteral("- %1 (%2, %3)").arg(what, change.tool, change.status));
    }
    return lines;
}

QStringList notDoneLines(const FlowRun& run) {
    QStringList lines;
    for (const FlowRunItem& item : run.items) {
        const bool not_done = item.status == FlowItemStatus::Failed ||
                              (item.status == FlowItemStatus::Skipped &&
                               item.reason != kBranchNotTaken());
        if (not_done) {
            lines.append(itemLine(item));
        }
    }
    for (const QString& notice : run.notices) {
        lines.append(QStringLiteral("- ") + notice);
    }
    return lines;
}

QString section(const QString& title, const QStringList& lines, const QString& empty) {
    return QStringLiteral("## %1\n\n%2\n").arg(title, lines.isEmpty() ? empty : lines.join(u'\n'));
}

}  // namespace

QString FlowReportBuilder::draft(const FlowReportInput& input) {
    const FlowRun& run = input.run;
    QString text = QStringLiteral("# %1\n\n").arg(run.flow_name);
    text += QStringLiteral("Run %1, started %2.\n\n").arg(run.run_id, run.created_at);
    text += section(QStringLiteral("Steps"), stepLines(run), QStringLiteral("No steps ran."));
    text += u'\n';
    text += section(QStringLiteral("Changes made"),
                    changeLines(input.changes),
                    QStringLiteral("No changes were made to this PC."));
    text += u'\n';
    text += section(QStringLiteral("Not done"),
                    notDoneLines(run),
                    QStringLiteral("Every step on the path was completed."));
    text += u'\n';
    text += section(QStringLiteral("Recommendations"),
                    input.recommendations.trimmed().isEmpty()
                        ? QStringList()
                        : QStringList{input.recommendations.trimmed()},
                    QStringLiteral("None."));
    return text;
}

FlowQcContext FlowReportBuilder::qcContext(const FlowRun& run,
                                           const QVector<FlowChangeItem>& changes) {
    FlowQcContext context;
    for (const FlowRunItem& item : run.items) {
        context.steps.append({
            .title = item.title,
            .status = flowItemStatusName(item.status),
            .reason = item.reason,
        });
    }
    for (const FlowChangeItem& change : changes) {
        context.changes.append({
            .target = change.target,
            .operation = change.operation,
            .status = change.status,
        });
    }
    return context;
}

std::expected<QByteArray, QString> FlowReportBuilder::exportText(const QString& text,
                                                                 const FlowQcReceipt& receipt,
                                                                 const FlowQcEngine& engine) {
    if (!engine.receiptCovers(receipt, text)) {
        return std::unexpected(
            QStringLiteral("the report has no QC receipt for this exact text; "
                           "run QC on it before exporting"));
    }
    return text.toUtf8();
}

std::expected<void, QString> FlowReportBuilder::save(const no_follow::HeldDirectory& folder,
                                                     const QString& text,
                                                     const FlowQcReceipt& receipt,
                                                     const FlowQcEngine& engine) {
    const std::expected<QByteArray, QString> bytes = exportText(text, receipt, engine);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    if (auto wrote =
            writeFlowFile(folder,
                          QString::fromLatin1(kReceiptFile),
                          FlowJson::canonical(receipt.toJson(), QStringLiteral("receipt"), {}),
                          no_follow::Publish::ReplaceName);
        !wrote) {
        return std::unexpected(wrote.error());
    }
    return writeFlowFile(
        folder, QString::fromLatin1(kReportFile), *bytes, no_follow::Publish::ReplaceName);
}

}  // namespace sak::flow
