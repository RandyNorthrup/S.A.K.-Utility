// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_goto.h
/// @brief A go-to step pulls the workflow it opens into the run: its steps are copied in with
/// the go-to's id as a prefix ("<go-to>--<step>", which no stored id can spell), the go-to's way
/// in leads to the copy's start, and the copy's decisions and ${result_...} placeholders are
/// renamed with it. A loop of workflows opening each other is refused.

#include "sak/flow/flow_document.h"

#include <QString>

#include <expected>
#include <functional>
#include <optional>

namespace sak::flow {

/// The workflow with id @p id, parts resolved, or nothing.
using FlowDocLookup = std::function<std::optional<FlowDoc>(const QString& id)>;

/// Deepest chain of workflows opening workflows.
inline constexpr int kFlowGotoMaxDepth = 4;
/// What joins a go-to's id to the steps it pulls in.
inline constexpr const char* kFlowGotoSeparator = "--";

/// @p doc with every go-to replaced by the workflow it opens.
[[nodiscard]] std::expected<FlowDoc, QString> expandFlowGotos(const FlowDoc& doc,
                                                              const FlowDocLookup& lookup);

}  // namespace sak::flow
