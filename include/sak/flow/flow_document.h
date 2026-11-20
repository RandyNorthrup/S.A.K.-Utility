// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_document.h
/// @brief Typed, read-only views of a workflow that passed FlowSchema::validate, with its part
/// references resolved. The runner, the linter and the converter read these instead of picking
/// keys out of JSON in a dozen places.

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace sak::flow {

/// What a step runs.
struct FlowAction {
    QString tool;
    QString operation;
    QJsonObject args;

    /// args.command for a shell tool, args.id for an S.A.K. action, otherwise empty.
    [[nodiscard]] QString commandText() const;
};

struct FlowInput {
    QString id;
    QString label;
    QString type;
    bool required{false};
    QStringList choices;
};

struct FlowNode {
    QString id;
    QString kind;
    QString part;  ///< the part it references, when it does
    QString title;
    QString sub;
    QString body;
    QStringList checks;
    std::optional<FlowAction> action;
    QString risk;
    QJsonObject pin;  ///< disk_number, model, size_bytes: the disk a destructive step may touch
    QString evidence;
    bool always{false};
    QString decide;
    QString goto_flow;
    int x{0};
    int y{0};

    [[nodiscard]] bool isSideNote() const;
};

struct FlowEdge {
    QString from;
    QString to;
    QString type;
    QString label;

    [[nodiscard]] bool isMainPath() const { return type == QLatin1String("flow"); }
};

/// One workflow, typed.
struct FlowDoc {
    QString id;
    QString name;
    QString group;
    QString icon;
    QString summary;
    int order{0};
    QVector<FlowInput> inputs;
    QStringList guidance;
    QString origin;
    QString copied_from;
    QVector<FlowNode> nodes;
    QVector<FlowEdge> edges;

    /// The typed view of @p flow (validated), with parts resolved from @p parts.
    [[nodiscard]] static FlowDoc fromJson(const QString& id,
                                          const QJsonObject& flow,
                                          const QHash<QString, QJsonObject>& parts);

    [[nodiscard]] const FlowNode* node(const QString& node_id) const;
    /// The one start node, or nullptr when there is none or more than one.
    [[nodiscard]] const FlowNode* startNode() const;
    /// The main-path edges leaving @p node_id, in file order.
    [[nodiscard]] QVector<FlowEdge> mainPathFrom(const QString& node_id) const;
};

/// One node's typed view (no part resolution: pass a resolved node).
[[nodiscard]] FlowNode flowNodeFromJson(const QJsonObject& node);

}  // namespace sak::flow
