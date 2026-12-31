// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_goto.h"

#include "sak/flow/flow_lint.h"
#include "sak/flow/flow_schema.h"

#include <QHash>
#include <QJsonArray>

#include <algorithm>

namespace sak::flow {

namespace {

QString underscored(QString id) {
    return id.replace(u'-', u'_');
}

/// Every ${result_<old>_<field>} in the string leaves of @p value renamed to the new step id.
QJsonValue renamed(const QJsonValue& value, const QHash<QString, QString>& steps) {
    if (value.isString()) {
        QString text = value.toString();
        for (auto it = steps.cbegin(); it != steps.cend(); ++it) {
            for (const QString& field : FlowLint::resultFields()) {
                text.replace(QStringLiteral("${result_%1_%2}").arg(it.key(), field),
                             QStringLiteral("${result_%1_%2}").arg(it.value(), field));
            }
        }
        return text;
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const QJsonValue item : value.toArray()) {
            out.append(renamed(item, steps));
        }
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            out.insert(it.key(), renamed(it.value(), steps));
        }
        return out;
    }
    return value;
}

FlowNode prefixedNode(FlowNode node,
                      const QString& prefix,
                      const QString& flow_name,
                      const QHash<QString, QString>& steps) {
    node.id = prefix + node.id;
    node.title = flow_name + QStringLiteral(": ") + node.title;
    const QString decided = FlowSchema::decideResultNode(node.decide);
    if (!decided.isEmpty()) {
        node.decide = QStringLiteral("result:") + prefix + decided;
    }
    if (node.action) {
        node.action->args = renamed(node.action->args, steps).toObject();
    }
    return node;
}

struct Pulled {
    QString entry;  ///< the prefixed id of the pulled workflow's start
    QVector<FlowNode> nodes;
    QVector<FlowEdge> edges;
    QVector<FlowInput> inputs;
};

std::expected<FlowDoc, QString> expand(const FlowDoc& doc,
                                       const FlowDocLookup& lookup,
                                       const QStringList& chain);

std::expected<Pulled, QString> pull(const FlowNode& jump,
                                    const FlowDocLookup& lookup,
                                    const QStringList& chain) {
    if (chain.contains(jump.goto_flow)) {
        return std::unexpected(
            QStringLiteral("the workflows open each other in a loop: %1")
                .arg((chain + QStringList{jump.goto_flow}).join(QStringLiteral(" -> "))));
    }
    const std::optional<FlowDoc> target = lookup ? lookup(jump.goto_flow) : std::nullopt;
    if (!target) {
        return std::unexpected(
            QStringLiteral("\"%1\" opens the workflow \"%2\", which does not exist")
                .arg(jump.title, jump.goto_flow));
    }
    const std::expected<FlowDoc, QString> inner =
        expand(*target, lookup, chain + QStringList{jump.goto_flow});
    if (!inner) {
        return std::unexpected(inner.error());
    }
    const QString prefix = jump.id + QLatin1String(kFlowGotoSeparator);
    QHash<QString, QString> steps;
    for (const FlowNode& node : inner->nodes) {
        steps.insert(underscored(node.id), underscored(prefix + node.id));
    }
    Pulled out;
    out.entry = inner->startNode() != nullptr ? prefix + inner->startNode()->id : QString();
    for (const FlowNode& node : inner->nodes) {
        out.nodes.append(prefixedNode(node, prefix, inner->name, steps));
    }
    for (FlowEdge edge : inner->edges) {
        edge.from = prefix + edge.from;
        edge.to = prefix + edge.to;
        out.edges.append(edge);
    }
    out.inputs = inner->inputs;
    return out;
}

std::expected<FlowDoc, QString> expand(const FlowDoc& doc,
                                       const FlowDocLookup& lookup,
                                       const QStringList& chain) {
    if (chain.size() > kFlowGotoMaxDepth) {
        return std::unexpected(QStringLiteral("workflows open workflows more than %1 deep: %2")
                                   .arg(kFlowGotoMaxDepth)
                                   .arg(chain.join(QStringLiteral(" -> "))));
    }
    FlowDoc out = doc;
    out.nodes.clear();
    out.edges.clear();
    QHash<QString, QString> entries;
    QVector<FlowEdge> pulled_edges;
    for (const FlowNode& node : doc.nodes) {
        if (node.kind != QLatin1String("goto")) {
            out.nodes.append(node);
            continue;
        }
        std::expected<Pulled, QString> pulled = pull(node, lookup, chain);
        if (!pulled) {
            return std::unexpected(pulled.error());
        }
        entries.insert(node.id, pulled->entry);
        out.nodes += pulled->nodes;
        pulled_edges += pulled->edges;
        for (const FlowInput& input : std::as_const(pulled->inputs)) {
            const bool known = std::ranges::any_of(std::as_const(out.inputs),
                                                   [&input](const FlowInput& have) {
                                                       return have.id == input.id;
                                                   });
            if (!known) {
                out.inputs.append(input);
            }
        }
    }
    for (FlowEdge edge : doc.edges) {
        if (entries.contains(edge.from)) {
            continue;  // a go-to ends its path; only notes hang off it
        }
        if (entries.contains(edge.to)) {
            edge.to = entries.value(edge.to);
        }
        out.edges.append(edge);
    }
    out.edges += pulled_edges;
    return out;
}

}  // namespace

std::expected<FlowDoc, QString> expandFlowGotos(const FlowDoc& doc, const FlowDocLookup& lookup) {
    return expand(doc, lookup, {doc.id});
}

}  // namespace sak::flow
