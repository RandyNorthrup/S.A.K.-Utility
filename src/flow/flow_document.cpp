// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_document.h"

#include "sak/flow/flow_schema.h"

#include <QJsonArray>

namespace sak::flow {

namespace {

QStringList stringList(const QJsonValue& value) {
    QStringList out;
    for (const QJsonValue item : value.toArray()) {
        out.append(item.toString());
    }
    return out;
}

QString text(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString();
}

FlowInput inputFromJson(const QJsonObject& input) {
    FlowInput out;
    out.id = text(input, "id");
    out.label = text(input, "label");
    out.type = text(input, "type");
    out.required = input.value(QStringLiteral("required")).toBool();
    out.choices = stringList(input.value(QStringLiteral("choices")));
    return out;
}

}  // namespace

QString FlowAction::commandText() const {
    if (FlowSchema::isShellTool(tool)) {
        return args.value(QStringLiteral("command")).toString();
    }
    if (tool == QLatin1String("sak_app_action")) {
        return args.value(QStringLiteral("id")).toString();
    }
    return {};
}

bool FlowNode::isSideNote() const {
    return FlowSchema::sideKinds().contains(kind);
}

FlowNode flowNodeFromJson(const QJsonObject& node) {
    FlowNode out;
    out.id = text(node, "id");
    out.kind = text(node, "kind");
    out.part = text(node, "part");
    out.title = text(node, "title");
    out.sub = text(node, "sub");
    out.body = text(node, "body");
    out.checks = stringList(node.value(QStringLiteral("checks")));
    if (node.value(QStringLiteral("action")).isObject()) {
        const QJsonObject action = node.value(QStringLiteral("action")).toObject();
        out.action = FlowAction{
            .tool = text(action, "tool"),
            .operation = text(action, "operation"),
            .args = action.value(QStringLiteral("args")).toObject(),
        };
    }
    out.risk = text(node, "risk");
    out.pin = node.value(QStringLiteral("pin")).toObject();
    out.evidence = text(node, "evidence");
    out.always = node.value(QStringLiteral("always")).toBool();
    out.decide = text(node, "decide");
    out.goto_flow = text(node, "goto");
    out.x = node.value(QStringLiteral("x")).toInt();
    out.y = node.value(QStringLiteral("y")).toInt();
    return out;
}

FlowDoc FlowDoc::fromJson(const QString& id,
                          const QJsonObject& flow,
                          const QHash<QString, QJsonObject>& parts) {
    FlowDoc out;
    out.id = id;
    out.name = text(flow, "name");
    out.group = text(flow, "group");
    out.icon = text(flow, "icon");
    out.summary = text(flow, "summary");
    out.order = flow.value(QStringLiteral("order")).toInt();
    for (const QJsonValue input : flow.value(QStringLiteral("inputs")).toArray()) {
        out.inputs.append(inputFromJson(input.toObject()));
    }
    out.guidance = stringList(flow.value(QStringLiteral("guidance")));
    out.origin = text(flow, "origin");
    out.copied_from = text(flow, "copiedFrom");
    for (const QJsonValue node : flow.value(QStringLiteral("nodes")).toArray()) {
        out.nodes.append(flowNodeFromJson(FlowSchema::resolveNode(node.toObject(), parts)));
    }
    for (const QJsonValue item : flow.value(QStringLiteral("edges")).toArray()) {
        const QJsonObject edge = item.toObject();
        out.edges.append({
            .from = text(edge, "from"),
            .to = text(edge, "to"),
            .type = text(edge, "type"),
            .label = text(edge, "label"),
        });
    }
    return out;
}

const FlowNode* FlowDoc::node(const QString& node_id) const {
    for (const FlowNode& item : nodes) {
        if (item.id == node_id) {
            return &item;
        }
    }
    return nullptr;
}

const FlowNode* FlowDoc::startNode() const {
    const FlowNode* found = nullptr;
    for (const FlowNode& item : nodes) {
        // A start pulled in by a go-to ("<go-to>--<step>") is not this workflow's start.
        if (item.kind != QLatin1String("start") || item.id.contains(QStringLiteral("--"))) {
            continue;
        }
        if (found != nullptr) {
            return nullptr;
        }
        found = &item;
    }
    return found;
}

QVector<FlowEdge> FlowDoc::mainPathFrom(const QString& node_id) const {
    QVector<FlowEdge> out;
    for (const FlowEdge& edge : edges) {
        if (edge.from == node_id && edge.isMainPath()) {
            out.append(edge);
        }
    }
    return out;
}

}  // namespace sak::flow
