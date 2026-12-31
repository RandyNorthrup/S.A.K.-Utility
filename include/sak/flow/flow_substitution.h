// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_substitution.h
/// @brief Filling a step's ${...} placeholders before it runs.
///
/// Inputs, the user's message and the run's own names go through the placeholder substitutor
/// (substituteFlowPlaceholders, flow_placeholders.h), which escapes a value as the AI Assistant
/// always has: doubled single quotes inside a PowerShell single-quoted literal. Two things are
/// workflow-only and done here first:
///  - ${result_<step>_<field>} reads any field the earlier step reported (the inventory's
///    layout_hash, a hash's sha256...), not only the assistant's fixed list;
///  - a string that is exactly one placeholder of a number input (or of a numeric result) becomes
///    that number, so an action that wants an integer (a disk number) gets one;
///  - an item of an array that is an object one of whose values is exactly the placeholder of a
///    list input (flowListExpansionInput), {"package_id":"${package_ids}","version":""}, becomes
///    one item per entry of that list (flowListEntries). Only there: anywhere else a list input
///    is the assistant's joined text.
/// A placeholder with no value is reported, never filled with a blank; so is a list with no
/// entry, never expanded into an empty array.

#include "sak/flow/flow_document.h"
#include "sak/flow/flow_run.h"

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <optional>

namespace sak::flow {

struct FlowSubstitution {
    QJsonObject args;
    QJsonObject pin;
    QStringList missing;  ///< "${key}" for each placeholder with no usable value
};

/// The list input an array item expands over: @p item is an object exactly one of whose values
/// is a string that is wholly "${id}" of an input whose type (@p input_types, id to type) is
/// "list". Empty when @p item is not such an item.
[[nodiscard]] QString flowListExpansionInput(const QJsonValue& item,
                                             const QHash<QString, QString>& input_types);

/// The entries of a list input's @p value: a text split at its commas (the separator the
/// assistant joins a list with), or an array of texts, each trimmed and the empty ones dropped.
/// Nothing when no entry is left or a member is not a text.
[[nodiscard]] std::optional<QStringList> flowListEntries(const QJsonValue& value);

[[nodiscard]] FlowSubstitution substituteFlowStep(const FlowNode& node,
                                                  const FlowRun& run,
                                                  const QVector<FlowInput>& inputs);

}  // namespace sak::flow
