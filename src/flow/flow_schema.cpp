// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_schema.h"

#include "sak/flow/flow_json.h"

#include <QDate>
#include <QJsonArray>
#include <QRegularExpression>

#include <array>
#include <cstdint>

namespace sak::flow {

namespace {

constexpr int kHoursPerDay = 24;
constexpr int kMinutesPerHour = 60;
constexpr int kSecondsPerMinute = 60;

/// The capture groups of the timestamp pattern in FlowSchema::realStamp.
enum class StampPart : std::uint8_t {
    Year = 1,
    Month,
    Day,
    Hour,
    Minute,
    Second,
    OffsetHour,
    OffsetMinute,
};

/// Risk classes and their ranks. Classes that share a rank gate alike: reading the web is no
/// more dangerous than reading the machine, writing an artifact no more than removing one.
struct RiskRow {
    const char* name;
    int rank;
};
constexpr std::array<RiskRow, 10> kRiskRows{
    RiskRow{.name = "none", .rank = 0},
    RiskRow{.name = "read_only", .rank = 1},
    RiskRow{.name = "web_read_only", .rank = 1},
    RiskRow{.name = "download_only", .rank = 2},
    RiskRow{.name = "download_and_package", .rank = 2},
    RiskRow{.name = "artifact_write", .rank = 3},
    RiskRow{.name = "artifact_cleanup", .rank = 3},
    RiskRow{.name = "system_change", .rank = 4},
    RiskRow{.name = "destructive", .rank = 5},
    RiskRow{.name = "catastrophic", .rank = 6},
};

QStringList listOf(std::initializer_list<const char*> names) {
    QStringList out;
    for (const char* name : names) {
        out.append(QString::fromLatin1(name));
    }
    return out;
}

void dropEmpty(QJsonObject* object, const QStringList& keys) {
    for (const QString& key : keys) {
        const QJsonValue value = object->value(key);
        const bool empty_list = value.isArray() && value.toArray().isEmpty();
        const bool empty_text = value.isString() && value.toString().isEmpty();
        if (empty_list || empty_text) {
            object->remove(key);
        }
    }
}

QJsonObject tidyNode(QJsonObject node) {
    dropEmpty(&node,
              {
                  QStringLiteral("checks"),
                  QStringLiteral("links"),
                  QStringLiteral("src"),
                  QStringLiteral("sub"),
                  QStringLiteral("body"),
                  QStringLiteral("evidence"),
              });
    if (node.value(QStringLiteral("always")) == QJsonValue(false)) {
        node.remove(QStringLiteral("always"));
    }
    return node;
}

QJsonObject tidyEdge(QJsonObject edge) {
    const QString derived = edge.value(QStringLiteral("from")).toString() + u'>' +
                            edge.value(QStringLiteral("to")).toString();
    if (edge.value(QStringLiteral("id")) == QJsonValue(derived)) {
        edge.remove(QStringLiteral("id"));
    }
    if (edge.value(QStringLiteral("label")) == QJsonValue(QString())) {
        edge.remove(QStringLiteral("label"));
    }
    return edge;
}

QJsonArray mapObjects(const QJsonArray& items, QJsonObject (*map)(QJsonObject)) {
    QJsonArray out;
    for (const QJsonValue item : items) {
        out.append(item.isObject() ? QJsonValue(map(item.toObject())) : item);
    }
    return out;
}

QJsonValue mergedList(const QJsonValue& first, const QJsonValue& second) {
    QJsonArray merged;
    for (const QJsonValue& source : {first, second}) {
        for (const QJsonValue item : source.toArray()) {
            if (!merged.contains(item)) {
                merged.append(item);
            }
        }
    }
    return merged;
}

}  // namespace

// ======================================================================
// Tables
// ======================================================================

const QStringList& FlowSchema::kinds() {
    static const QStringList kValues =
        listOf({"start", "step", "decision", "check", "rule", "tool", "gotcha", "output", "goto"});
    return kValues;
}

const QStringList& FlowSchema::sideKinds() {
    static const QStringList kValues = listOf({"rule", "tool", "gotcha"});
    return kValues;
}

const QStringList& FlowSchema::groups() {
    static const QStringList kValues = listOf({
        "Diagnostics",
        "Repair",
        "Security",
        "Cleanup",
        "Software",
        "Devices",
        "Network",
        "Performance",
        "Data",
        "Reporting",
    });
    return kValues;
}

const QStringList& FlowSchema::icons() {
    static const QStringList kValues = listOf({
        "health",  "startup", "disk",    "drive",     "crash",     "update",  "search",
        "clock",   "user",    "network", "printer",   "audio",     "device",  "battery",
        "browser", "shield",  "alert",   "cleanup",   "uninstall", "install", "download",
        "package", "wrench",  "report",  "clipboard", "backup",    "migrate", "gauge",
        "key",     "mail",    "rescue",  "laptop",    "eraser",    "list",
    });
    return kValues;
}

const QStringList& FlowSchema::risks() {
    static const QStringList kValues = [] {
        QStringList out;
        for (const RiskRow& row : kRiskRows) {
            out.append(QString::fromLatin1(row.name));
        }
        return out;
    }();
    return kValues;
}

int FlowSchema::riskRank(const QString& risk) {
    for (const RiskRow& row : kRiskRows) {
        if (risk == QLatin1String(row.name)) {
            return row.rank;
        }
    }
    return -1;
}

const QStringList& FlowSchema::tools() {
    static const QStringList kValues = listOf({
        "sak_app_action",
        "run_powershell",
        "run_cmd",
        "download_file",
        "sak_package_manager",
        "sak_offline_downloader",
    });
    return kValues;
}

QStringList FlowSchema::operationsFor(const QString& tool) {
    if (isShellTool(tool)) {
        return listOf({"diagnose", "verify", "repair", "cleanup"});
    }
    if (tool == QLatin1String("sak_app_action")) {
        return listOf({"run"});
    }
    if (tool == QLatin1String("download_file")) {
        return listOf({"download"});
    }
    if (tool == QLatin1String("sak_package_manager")) {
        return listOf({
            "version",
            "search",
            "outdated",
            "is_installed",
            "installed_version",
            "install",
            "uninstall",
            "upgrade",
        });
    }
    if (tool == QLatin1String("sak_offline_downloader")) {
        return listOf({"search", "direct_download", "build_bundle", "install_bundle"});
    }
    return {};
}

bool FlowSchema::isShellTool(const QString& tool) {
    return tool == QLatin1String("run_powershell") || tool == QLatin1String("run_cmd");
}

const QStringList& FlowSchema::edgeTypes() {
    static const QStringList kValues = listOf({"flow", "attach"});
    return kValues;
}

const QStringList& FlowSchema::inputTypes() {
    static const QStringList kValues = listOf({"text", "path", "list", "choice", "number"});
    return kValues;
}

const QStringList& FlowSchema::requireKinds() {
    static const QStringList kValues =
        listOf({"sak_tool", "bundled_tool", "system_tool", "windows_component"});
    return kValues;
}

const QStringList& FlowSchema::requireInstalls() {
    static const QStringList kValues =
        listOf({"built_in_only", "already_bundled", "already_available"});
    return kValues;
}

const QStringList& FlowSchema::fromPartKeys() {
    static const QStringList kValues = listOf({
        "kind",
        "title",
        "sub",
        "body",
        "checks",
        "action",
        "risk",
        "pin",
        "evidence",
        "always",
        "decide",
        "goto",
    });
    return kValues;
}

QStringList FlowSchema::keysOf(const QString& object_kind) {
    static const QStringList kFlowKeys = listOf({
        "schema",
        "name",
        "group",
        "icon",
        "summary",
        "order",
        "inputs",
        "requires",
        "guidance",
        "origin",
        "copiedFrom",
        "editedAt",
        "updatedAt",
        "nodes",
        "edges",
    });
    static const QStringList kNodeKeys = listOf({
        "id",     "kind", "part",   "title",    "sub",    "body",     "checks",
        "action", "risk", "pin",    "evidence", "always", "decide",   "goto",
        "links",  "src",  "origin", "x",        "y",      "editedAt",
    });
    static const QStringList kPartKeys = listOf({
        "kind",
        "title",
        "sub",
        "body",
        "checks",
        "action",
        "risk",
        "pin",
        "evidence",
        "always",
        "decide",
        "goto",
        "links",
        "src",
        "origin",
        "editedAt",
        "updatedAt",
    });
    static const QHash<QString, QStringList> kTable{
        {QStringLiteral("flow"), kFlowKeys},
        {QStringLiteral("node"), kNodeKeys},
        {QStringLiteral("edge"), listOf({"id", "from", "to", "type", "label"})},
        {QStringLiteral("link"), listOf({"label", "url"})},
        {QStringLiteral("part"), kPartKeys},
        {QStringLiteral("action"), listOf({"tool", "operation", "args"})},
        {QStringLiteral("pin"), listOf({"disk_number", "model", "size_bytes"})},
        {QStringLiteral("input"), listOf({"id", "label", "type", "required", "choices"})},
        {QStringLiteral("require"), listOf({"id", "kind", "required", "install"})},
    };
    return kTable.value(object_kind);
}

QStringList FlowSchema::keyOrder(const QString& context) {
    static const QHash<QString, QString> kKindOfContext{
        {QStringLiteral("flow"), QStringLiteral("flow")},
        {QStringLiteral("flow/nodes"), QStringLiteral("node")},
        {QStringLiteral("flow/edges"), QStringLiteral("edge")},
        {QStringLiteral("flow/inputs"), QStringLiteral("input")},
        {QStringLiteral("flow/requires"), QStringLiteral("require")},
        {QStringLiteral("flow/nodes/action"), QStringLiteral("action")},
        {QStringLiteral("flow/nodes/links"), QStringLiteral("link")},
        {QStringLiteral("part"), QStringLiteral("part")},
        {QStringLiteral("part/action"), QStringLiteral("action")},
        {QStringLiteral("part/links"), QStringLiteral("link")},
    };
    return keysOf(kKindOfContext.value(context));
}

QString FlowSchema::fileOf(FlowCollection collection, const QString& id) {
    return QStringLiteral("store/%1/%2.json").arg(collectionName(collection), id);
}

bool FlowSchema::realStamp(const QString& value) {
    static const QRegularExpression kPattern(
        QStringLiteral("^(\\d{4})-(\\d\\d)-(\\d\\d)T(\\d\\d):(\\d\\d)(?::(\\d\\d)(?:\\.\\d{1,6})?)?"
                       "(?:Z|[+-](\\d\\d):(\\d\\d))$"));
    const QRegularExpressionMatch match = kPattern.match(value);
    if (!match.hasMatch()) {
        return false;
    }
    const auto part = [&match](StampPart index) {
        return match.captured(static_cast<int>(index)).toInt();
    };
    if (!QDate::isValid(part(StampPart::Year), part(StampPart::Month), part(StampPart::Day))) {
        return false;
    }
    return part(StampPart::Hour) < kHoursPerDay && part(StampPart::Minute) < kMinutesPerHour &&
           part(StampPart::Second) < kSecondsPerMinute &&
           part(StampPart::OffsetHour) < kHoursPerDay &&
           part(StampPart::OffsetMinute) < kMinutesPerHour;
}

bool FlowSchema::validDecide(const QString& value) {
    if (value == QLatin1String("technician") || value == QLatin1String("ai")) {
        return true;
    }
    return FlowIds::valid(decideResultNode(value));
}

QString FlowSchema::decideResultNode(const QString& value) {
    static const QString kPrefix = QStringLiteral("result:");
    return value.startsWith(kPrefix) ? value.mid(kPrefix.size()) : QString();
}

// ======================================================================
// Canonical form
// ======================================================================

QJsonObject FlowSchema::canonical(FlowCollection collection, const QJsonObject& document) {
    if (collection == FlowCollection::Parts) {
        return tidyNode(document);
    }
    QJsonObject flow = document;
    dropEmpty(&flow,
              {QStringLiteral("inputs"), QStringLiteral("requires"), QStringLiteral("guidance")});
    if (flow.value(QStringLiteral("nodes")).isArray()) {
        flow.insert(QStringLiteral("nodes"),
                    mapObjects(flow.value(QStringLiteral("nodes")).toArray(), tidyNode));
    }
    if (flow.value(QStringLiteral("edges")).isArray()) {
        flow.insert(QStringLiteral("edges"),
                    mapObjects(flow.value(QStringLiteral("edges")).toArray(), tidyEdge));
    }
    return flow;
}

QByteArray FlowSchema::canonicalBytes(FlowCollection collection, const QJsonObject& document) {
    const QString context = collection == FlowCollection::Flows ? QStringLiteral("flow")
                                                                : QStringLiteral("part");
    return FlowJson::canonical(canonical(collection, document), context, &FlowSchema::keyOrder);
}

QString FlowSchema::revision(FlowCollection collection, const QJsonObject& document) {
    return FlowJson::revisionOf(canonicalBytes(collection, document));
}

QJsonObject FlowSchema::upgrade(FlowCollection collection, const QJsonObject& document) {
    QJsonObject out = document;
    if (collection != FlowCollection::Flows || !out.value(QStringLiteral("edges")).isArray()) {
        return out;
    }
    QJsonArray edges;
    for (const QJsonValue item : out.value(QStringLiteral("edges")).toArray()) {
        if (!item.isObject()) {
            edges.append(item);
            continue;
        }
        QJsonObject edge = item.toObject();
        if (!edge.contains(QStringLiteral("type"))) {
            edge.insert(QStringLiteral("type"), QStringLiteral("flow"));
        }
        edge.remove(QStringLiteral("id"));
        edges.append(edge);
    }
    out.insert(QStringLiteral("edges"), edges);
    return out;
}

// ======================================================================
// Parts by reference
// ======================================================================

QJsonObject FlowSchema::resolveNode(const QJsonObject& node,
                                    const QHash<QString, QJsonObject>& parts,
                                    QString* missing_part) {
    if (!node.contains(QStringLiteral("part"))) {
        return node;
    }
    const QString part_id = node.value(QStringLiteral("part")).toString();
    QJsonObject out = node;
    if (!parts.contains(part_id)) {
        if (missing_part != nullptr) {
            *missing_part = part_id;
        }
        if (!out.contains(QStringLiteral("kind"))) {
            out.insert(QStringLiteral("kind"), QStringLiteral("step"));
        }
        if (!out.contains(QStringLiteral("title"))) {
            out.insert(QStringLiteral("title"), QStringLiteral("(missing part %1)").arg(part_id));
        }
        return out;
    }
    const QJsonObject part = parts.value(part_id);
    for (const QString& key : fromPartKeys()) {
        if (part.contains(key)) {
            out.insert(key, part.value(key));
        }
    }
    const QJsonValue links = mergedList(part.value(QStringLiteral("links")),
                                        node.value(QStringLiteral("links")));
    if (!links.toArray().isEmpty()) {
        out.insert(QStringLiteral("links"), links);
    }
    return out;
}

QJsonObject FlowSchema::resolveFlow(const QJsonObject& flow,
                                    const QHash<QString, QJsonObject>& parts) {
    QJsonObject out = flow;
    QJsonArray nodes;
    for (const QJsonValue item : flow.value(QStringLiteral("nodes")).toArray()) {
        if (item.isObject()) {
            nodes.append(resolveNode(item.toObject(), parts));
        }
    }
    out.insert(QStringLiteral("nodes"), nodes);
    return out;
}

}  // namespace sak::flow
