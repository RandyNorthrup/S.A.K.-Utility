// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_run.h
/// @brief One run of a workflow: a checklist where every step ends done (with evidence),
/// failed, or skipped (with a reason), and the run cannot be finished while a step is open.

#include "sak/flow/flow_run_host.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <optional>

namespace sak::flow {

enum class FlowItemStatus : std::uint8_t {
    Todo,
    Running,  ///< an action is out with the host
    Waiting,  ///< a question is out with a person
    Done,
    Failed,
    Skipped,
};

[[nodiscard]] QString flowItemStatusName(FlowItemStatus status);
[[nodiscard]] std::optional<FlowItemStatus> flowItemStatusFromName(const QString& name);

/// One checklist line: a node of the workflow.
struct FlowRunItem {
    QString node_id;
    QString kind;
    QString title;
    FlowItemStatus status{FlowItemStatus::Todo};
    QString outcome;   ///< "succeeded" or "failed" once it ended; empty while open or when skipped
    QString evidence;  ///< what shows it was done
    QString reason;    ///< why it was skipped or failed
    QJsonObject result;  ///< an action's result fields
    bool always{false};
    QString started_at;
    QString ended_at;

    [[nodiscard]] bool open() const;
};

/// The run's state.
enum class FlowRunState : std::uint8_t {
    Open,
    Finished,
    Abandoned,
};

struct FlowRun {
    static constexpr int kFormat = 1;

    QString run_id;
    QString flow_id;
    QString flow_name;
    QString flow_rev;
    FlowRunMode mode{FlowRunMode::Assisted};
    FlowRunDriver driver{FlowRunDriver::Technician};
    FlowRunState state{FlowRunState::Open};
    QJsonObject inputs;
    QString user_message;
    QString current;       ///< the node the run is at
    bool stopping{false};  ///< a failure or a cancel: only the always-run steps are left
    QString stop_reason;
    QVector<FlowRunItem> items;
    QStringList notices;  ///< refusals and other things the report must list
    QString created_at;
    QString updated_at;
    QString end_reason;

    [[nodiscard]] FlowRunItem* item(const QString& node_id);
    [[nodiscard]] const FlowRunItem* item(const QString& node_id) const;
    [[nodiscard]] bool hasOpenItems() const;

    /// The run as stored, with an integrity seal over everything else.
    [[nodiscard]] QJsonObject toJson() const;
    /// A stored run, refused when it is not a run of this format or its seal does not match.
    [[nodiscard]] static std::expected<FlowRun, QString> fromJson(const QJsonObject& object);
};

}  // namespace sak::flow
