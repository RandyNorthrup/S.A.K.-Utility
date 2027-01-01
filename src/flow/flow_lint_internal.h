// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Shared between flow_lint.cpp (structure) and flow_lint_policy.cpp (what a step may run).
// Not part of the library's interface.

#include "sak/flow/flow_lint.h"

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QVector>

#include <optional>

namespace sak::flow::detail {

/// Where findings go.
class LintSink {
public:
    explicit LintSink(FlowLintReport* report) : m_report(report) {}

    void error(const QString& rule, const QString& file, const QString& path, const QString& text) {
        m_report->findings.append({
            .level = QString::fromLatin1(FlowLint::kError),
            .rule = rule,
            .file = file,
            .path = path,
            .message = text,
        });
    }
    void warn(const QString& rule, const QString& file, const QString& path, const QString& text) {
        m_report->findings.append({
            .level = QString::fromLatin1(FlowLint::kWarning),
            .rule = rule,
            .file = file,
            .path = path,
            .message = text,
        });
    }

private:
    FlowLintReport* m_report;
};

/// One node's place, for findings.
struct LintSite {
    QString file;
    QString path;
};

/// The policy rules for one (resolved) node's action. @p known_placeholders empty: placeholders
/// are not checked (a part on its own cannot know which workflow fills them).
void checkNodePolicy(LintSink& sink,
                     const FlowLintContext& context,
                     const LintSite& site,
                     const QJsonObject& node,
                     const std::optional<QSet<QString>>& known_placeholders);

/// A decision's decide against its connections and the step it names.
void checkDecision(LintSink& sink,
                   const LintSite& site,
                   const QJsonObject& node,
                   const QHash<QString, QJsonObject>& nodes,
                   const QVector<QJsonObject>& main_edges_out);

/// The ${...} names a workflow's runner fills: its inputs, the run's own names, and
/// result_<step>_<field> for each step that runs an action.
[[nodiscard]] QSet<QString> knownPlaceholders(const QJsonObject& flow,
                                              const QHash<QString, QJsonObject>& nodes);

/// The secret rule on one piece of text.
void checkTextSecrets(LintSink& sink, const LintSite& site, const QString& text);

/// The workflow's inputs, id to type.
[[nodiscard]] QHash<QString, QString> inputTypesOf(const QJsonObject& flow);

/// Each item of an array in the step's arguments that names a list input is one the runner
/// expands (flowListExpansionInput): the list input as a whole value, and no other list input;
/// a whole-value input that is not a list is refused there.
void checkListItems(LintSink& sink,
                    const LintSite& site,
                    const QJsonObject& node,
                    const QHash<QString, QString>& input_types);

}  // namespace sak::flow::detail
