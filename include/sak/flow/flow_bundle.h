// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_bundle.h
/// @brief Moving a workflow between S.A.K. drives: export writes one .sakflow file (the workflow,
/// the parts it uses, and a manifest with the schema version and a SHA-256 of the content);
/// import checks it and shows a review before anything is saved: every command it would run
/// with its risk and S.A.K.'s class for it, the parts it adds, and what clashes. Nothing already
/// there is ever replaced: a clashing workflow id must be renamed, and a part that differs from
/// the one already there comes in under a new name.

#include "sak/flow/flow_catalog.h"
#include "sak/flow/flow_lint.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>

namespace sak::flow {

/// One action the imported workflow would run.
struct FlowBundleCommand {
    QString node_id;
    QString title;
    QString tool;
    QString operation;
    QString command;  ///< the shell command or the S.A.K. action id
    QString risk;     ///< the author's class
    QString policy_class;
};

struct FlowBundleReview {
    QString flow_id;
    QString flow_name;
    bool id_taken{false};
    QVector<FlowBundleCommand> commands;
    QStringList parts_added;
    QStringList
        parts_renamed;  ///< "<old> -> <new>": an existing part differs, so it is not replaced
    QStringList parts_reused;  ///< identical to one already there
    QJsonObject flow;          ///< the workflow as it would be saved (part references renamed)
    QHash<QString, QJsonObject> parts;  ///< the parts as they would be saved, by their final id
};

class FlowBundle {
public:
    static constexpr const char* kFormat = "sak-workflow-bundle";
    static constexpr int kVersion = 1;
    /// Largest .sakflow file read, in bytes.
    static constexpr qint64 kMaxBytes = qint64{2} * 1024 * 1024;

    /// The .sakflow bytes of workflow @p flow_id and the parts it uses.
    [[nodiscard]] static std::expected<QByteArray, QString> exportFlow(const FlowCatalog& catalog,
                                                                       const QString& flow_id);
    /// Check @p bytes and say what an import would do. Saves nothing.
    [[nodiscard]] static std::expected<FlowBundleReview, QString> review(
        const QByteArray& bytes, const FlowCatalog& catalog, const FlowLintContext& context);
    /// Save a reviewed import as @p new_id (the bundle's own id, or the technician's rename when it
    /// is taken). The workflow's origin says where it came from.
    [[nodiscard]] static std::expected<void, QString> apply(const FlowBundleReview& review,
                                                            const QString& new_id,
                                                            const QString& file_name,
                                                            FlowCatalog* catalog);
};

}  // namespace sak::flow
