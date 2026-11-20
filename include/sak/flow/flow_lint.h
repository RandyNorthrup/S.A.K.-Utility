// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_lint.h
/// @brief Checks across every workflow and part: the schema, the rules a single document cannot
/// see, and S.A.K.'s policy rules for what a step may run.
///
/// Errors (the workflow cannot be saved or run):
///   unreadable        a file is not JSON, or its name is not a valid id
///   schema            a document breaks the schema
///   dangling-ref      a go-to or part reference points at something that does not exist
///   start             a workflow has no start step, or more than one
///   unreachable       a step cannot be reached from the start
///   goto-outgoing     a main-path connection leaves a go-to step (a go-to ends the path)
///   decision-edges    a decision's connections do not match how it decides
///   decide-target     a result: decision names something with no result (not a step or check)
///   raw-shell         a shell command where raw shell commands are not allowed
///   unknown-action    an S.A.K. action id the program does not have
///   unsafe-template   a ${...} value could reach a shell unescaped
///   unknown-placeholder  a ${...} that names nothing the runner fills
///   risk-too-low      the step's risk is below the class the policy gives its command
///   secret            text holds an email address, a password, a key or another secret
///
/// Warnings (harder to follow than it should be; strict mode fails on them too):
///   part-copy, unused-part, attach-main, flow-to-note, two-way, restates-title, placeholder,
///   goto-body, duplicate-name.

#include "sak/app_action_registry.h"
#include "sak/flow/flow_document.h"
#include "sak/flow/flow_schema.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

namespace sak::flow {

struct FlowLintFinding {
    QString level;  ///< "error" or "warning"
    QString rule;
    QString file;
    QString path;
    QString message;
};

struct FlowLintReport {
    QVector<FlowLintFinding> findings;

    [[nodiscard]] QVector<FlowLintFinding> of(const QString& level) const;
    /// True when there is an error, or (in strict mode) any finding at all.
    [[nodiscard]] bool failed(bool strict) const;
    /// The findings about one document's file.
    [[nodiscard]] QVector<FlowLintFinding> forFile(const QString& file) const;
};

/// The descriptor of an S.A.K. action id, or nothing when the program has no such action.
using FlowActionLookup = std::function<std::optional<AppActionDescriptor>(const QString& id)>;
/// The risk class the policy gives an action as written (a risk name from FlowSchema::risks()).
using FlowRiskClassifier = std::function<QString(const FlowAction& action)>;

/// What the policy rules need from the program.
struct FlowLintContext {
    /// S.A.K.'s actions. Empty: every sak_app_action step is an unknown action.
    FlowActionLookup action_lookup;
    /// Empty: FlowLint::defaultRisk with action_lookup.
    FlowRiskClassifier classifier;
    /// Whether a workflow may run its own PowerShell and cmd commands (owner, 2026-11-19: yes).
    bool allow_raw_shell{true};
};

struct FlowLintInput {
    QHash<QString, QJsonObject> flows;
    QHash<QString, QJsonObject> parts;
    /// Files that could not be read at all (FlowStoreContents::errors).
    QVector<FlowFinding> read_errors;
};

class FlowLint {
public:
    static constexpr const char* kError = "error";
    static constexpr const char* kWarning = "warning";

    /// Lint everything. Never throws on bad content.
    [[nodiscard]] static FlowLintReport run(const FlowLintInput& input,
                                            const FlowLintContext& context);
    /// The risk class S.A.K. gives @p action, read from the AI harness's permission engine's
    /// classification (flowPolicyClass in flow_policy.h, the one a run's host judges by): the
    /// engine's tool class, then a shell command by the policy's tests of its text (catastrophic,
    /// a risky change, or reading), an S.A.K. action by its descriptor, a download by its
    /// operation.
    [[nodiscard]] static QString defaultRisk(const FlowAction& action,
                                             const FlowActionLookup& lookup);
    /// Every ${key} in the string leaves of @p value, in order, without repeats.
    [[nodiscard]] static QStringList placeholdersIn(const QJsonValue& value);
    /// The labels a result decision's ways out may carry. The runner takes the way labelled with
    /// the step's outcome ("succeeded" or "failed"), and "otherwise" when none is (the step failed
    /// with no "failed" way, or did not run at all): a converted condition gates exactly as the
    /// old phase flag did.
    [[nodiscard]] static const QStringList& resultLabels();
    /// The field names a ${result_<step>_<field>} placeholder may use.
    [[nodiscard]] static const QStringList& resultFields();
};

}  // namespace sak::flow
