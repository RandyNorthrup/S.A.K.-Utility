// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_legacy_reader.h
/// @brief Reads a workflow file in the old phase-list format (S.A.K. 0.9.x and earlier, schema
/// version 1) into what FlowLegacyConverter needs, and nothing more. The Workflows tab keeps
/// reading these files to convert the technician's own; nothing runs them.
///
/// Strings are trimmed and empty list entries dropped, exactly as the old loader read them, so a
/// file converts the same as it did when the goldens (tests/fixtures/flows/converted) were made.
/// A file the old loader refused for its shape is refused here too, with the reason: a converted
/// workflow must never quietly mean something the old one did not.

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>

namespace sak::flow {

struct LegacyWorkflowInput {
    QString id;
    QString label;
    QString type;
    bool required{false};
};

struct LegacyWorkflowRequirement {
    QString id;
    QString kind;
    bool required{false};
    QString install_policy;
};

struct LegacyWorkflowPhase {
    QString id;
    QString type;
    QString agent;
    QString tool;
    QString operation;
    QJsonObject arguments;
    QString condition;
    QString prompt;
    QString expected_output;
    QString risk;
    QString completion;
    /// Set by the file, and always for a cleanup phase.
    bool always_run{false};
};

struct LegacyWorkflow {
    QString id;
    QString title;
    QString role;
    QString category;
    QString description;
    QString starter_prompt;
    QVector<LegacyWorkflowInput> required_inputs;
    QVector<LegacyWorkflowRequirement> required_software;
    QStringList instructions;
    QStringList skills;
    /// The ids of the old file's agents: the conversion drops them and says so.
    QStringList agents;
    QVector<LegacyWorkflowPhase> phases;
    QStringList acceptance_criteria;
};

class FlowLegacyReader {
public:
    /// The schema version of the old format.
    static constexpr int kSchemaVersion = 1;

    /// @p bytes as an old workflow file. Refused, with the reason, when they are not JSON or not
    /// an object, the schema version is not 1, the id, the title or the phases are missing, a
    /// phase has no id, the same id as another or a type the old runner did not know, a phase's
    /// arguments are not an object, or a "required" flag is not true or false.
    [[nodiscard]] static std::expected<LegacyWorkflow, QString> read(const QByteArray& bytes);
};

}  // namespace sak::flow
