// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_legacy_converter.h
/// @brief Turns a workflow in the old phase-list format (read by FlowLegacyReader) into a
/// workflow graph, keeping every command byte for byte and the order the old runner used.
///
///   phases        a main-path chain from a start step to a finish step
///   tool_action   a step that runs the same tool with the same arguments
///   cleanup       a step marked to always run (with its tool when it has one)
///   delegate      a plain step: the AI does it in a chat run, the technician in a standalone one
///   overseer      a check
///   condition     a result decision before the gated step: "succeeded"/"failed" to the step,
///                 "otherwise" past it, exactly as the old phase flag gated it
///   acceptance    the finish step's checks
///   role, agents  dropped (no roles; the model comes from the selection chain)
///
/// Everything the conversion had to change is listed in FlowConversion::notes and in the
/// workflow's origin, so a reviewer sees it.

#include "sak/flow/flow_legacy_reader.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace sak::flow {

struct FlowConversion {
    QString id;
    QJsonObject flow;
    QStringList notes;
};

class FlowLegacyConverter {
public:
    [[nodiscard]] static FlowConversion convert(const LegacyWorkflow& legacy);
    /// snake_case to kebab-case: "full_pc_health_check" -> "full-pc-health-check".
    [[nodiscard]] static QString idFor(const QString& legacy_id);
    /// "collect_evidence" -> "Collect evidence".
    [[nodiscard]] static QString titleFor(const QString& legacy_id);
};

}  // namespace sak::flow
