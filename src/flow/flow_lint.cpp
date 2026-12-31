// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_lint.h"

#include "flow_lint_internal.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <iterator>

namespace sak::flow {

namespace {

using detail::LintSink;
using detail::LintSite;

const QRegularExpression& placeholderTitlePattern() {
    static const QRegularExpression kPattern(QStringLiteral(
        "^(?:Untitled|Start|New (?:start|step|decision|check|rule|tool|gotcha|output|go-to))$"));
    return kPattern;
}

QStringList wordsOf(const QString& text) {
    static const QRegularExpression kWord(QStringLiteral("[a-z0-9]+"));
    QStringList out;
    auto matches = kWord.globalMatch(text.toLower());
    while (matches.hasNext()) {
        out.append(matches.next().captured(0));
    }
    return out;
}

QString text(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString();
}

/// The prose a technician reads on a node or part: what the secret rule looks at.
QString proseOf(const QJsonObject& object) {
    QStringList pieces{
        text(object, "title"),
        text(object, "sub"),
        text(object, "body"),
        text(object, "evidence"),
    };
    for (const QJsonValue check : object.value(QStringLiteral("checks")).toArray()) {
        pieces.append(check.toString());
    }
    return pieces.join(u'\n');
}

QStringList sortedKeys(const QHash<QString, QJsonObject>& table) {
    QStringList keys = table.keys();
    std::ranges::sort(keys);
    return keys;
}

/// The value @p table holds for @p key, added empty when it holds none (what operator[] does).
template <typename Value>
Value& entryOf(QHash<QString, Value>* table, const QString& key) {
    auto entry = table->find(key);
    if (entry == table->end()) {
        entry = table->insert(key, Value());
    }
    return entry.value();
}

/// The connections of one workflow, as the reachability walk and the decision checks need them.
struct Graph {
    QHash<QString, QStringList> forward;
    QHash<QString, QSet<QString>> attached;
    QHash<QString, QVector<QJsonObject>> main_out;
};

class LintRun {
public:
    LintRun(const FlowLintInput& input, const FlowLintContext& context)
        : m_input(&input), m_context(&context), m_sink(&m_report) {}

    FlowLintReport run() {
        for (const FlowFinding& finding : m_input->read_errors) {
            m_sink.error(QStringLiteral("unreadable"), finding.file, finding.path, finding.message);
        }
        schemaPass(FlowCollection::Flows, m_input->flows);
        schemaPass(FlowCollection::Parts, m_input->parts);
        for (auto it = m_input->parts.cbegin(); it != m_input->parts.cend(); ++it) {
            if (!m_bad_parts.contains(it.key())) {
                m_part_by_title.insert(text(it.value(), "title"), it.key());
            }
        }
        for (const QString& id : sortedKeys(m_input->flows)) {
            if (!m_bad_flows.contains(id)) {
                lintFlow(id, m_input->flows.value(id));
            }
        }
        partPass();
        namePass();
        return std::move(m_report);
    }

private:
    void schemaPass(FlowCollection collection, const QHash<QString, QJsonObject>& table) {
        for (const QString& id : sortedKeys(table)) {
            const QVector<FlowFinding> found =
                FlowSchema::validate(collection, id, table.value(id));
            for (const FlowFinding& finding : found) {
                m_sink.error(QStringLiteral("schema"), finding.file, finding.path, finding.message);
            }
            if (!found.isEmpty()) {
                (collection == FlowCollection::Flows ? m_bad_flows : m_bad_parts).insert(id);
            }
        }
    }

    void checkReferences(const QString& flow_id,
                         const LintSite& site,
                         const QJsonObject& raw,
                         const QJsonObject& node,
                         bool part_missing) {
        if (raw.contains(QStringLiteral("part"))) {
            const QString part = text(raw, "part");
            if (part_missing || m_bad_parts.contains(part)) {
                m_sink.error(
                    QStringLiteral("dangling-ref"),
                    site.file,
                    site.path,
                    QStringLiteral("uses the part \"%1\", which does not exist").arg(part));
            } else {
                m_used_parts.insert(part);
            }
        }
        if (text(node, "kind") != QLatin1String("goto")) {
            return;
        }
        const QString target = text(node, "goto");
        if (!m_input->flows.contains(target)) {
            m_sink.error(
                QStringLiteral("dangling-ref"),
                site.file,
                site.path,
                QStringLiteral("opens the workflow \"%1\", which does not exist").arg(target));
        } else if (target == flow_id) {
            m_sink.error(QStringLiteral("dangling-ref"),
                         site.file,
                         site.path,
                         QStringLiteral("opens its own workflow"));
        }
    }

    /// The readability warnings, on what the node itself stores (a part is checked once, as a
    /// part).
    void checkNodeText(const LintSite& site, const QJsonObject& raw) {
        const QString title = text(raw, "title");
        if (m_part_by_title.contains(title)) {
            m_sink.warn(QStringLiteral("part-copy"),
                        site.file,
                        site.path,
                        QStringLiteral("repeats the part \"%1\"; use the part instead")
                            .arg(m_part_by_title.value(title)));
        }
        if (placeholderTitlePattern().match(title).hasMatch() &&
            text(raw, "kind") != QLatin1String("start")) {
            m_sink.warn(QStringLiteral("placeholder"),
                        site.file,
                        site.path,
                        QStringLiteral("still has the placeholder title \"%1\"").arg(title));
        }
        const bool has_details = raw.contains(QStringLiteral("body")) ||
                                 raw.contains(QStringLiteral("checks"));
        if (text(raw, "kind") == QLatin1String("goto") && has_details) {
            m_sink.warn(QStringLiteral("goto-body"),
                        site.file,
                        site.path,
                        QStringLiteral("a go-to is shown as one line; move its details into the "
                                       "workflow it opens, or make it a step"));
        }
        const QStringList body = wordsOf(text(raw, "body"));
        if (!body.isEmpty() && (body == wordsOf(title) || body == wordsOf(text(raw, "sub")))) {
            m_sink.warn(QStringLiteral("restates-title"),
                        site.file,
                        site.path,
                        QStringLiteral("the details only repeat the title or summary line"));
        }
        detail::checkTextSecrets(m_sink, site, proseOf(raw));
    }

    Graph checkEdges(const QString& file,
                     const QJsonObject& flow,
                     const QHash<QString, QJsonObject>& nodes) {
        Graph graph;
        QSet<QString> pairs;
        for (const QJsonValue item : flow.value(QStringLiteral("edges")).toArray()) {
            const QJsonObject edge = item.toObject();
            const QString from = text(edge, "from");
            const QString to = text(edge, "to");
            const QString path = QStringLiteral("edges/%1>%2").arg(from, to);
            const bool side = isSide(nodes.value(from)) || isSide(nodes.value(to));
            if (text(edge, "type") == QLatin1String("flow")) {
                entryOf(&graph.forward, from).append(to);
                entryOf(&graph.main_out, from).append(edge);
                checkMainEdge(file, path, text(nodes.value(from), "kind"), side);
            } else {
                entryOf(&graph.attached, from).insert(to);
                entryOf(&graph.attached, to).insert(from);
                if (!side) {
                    m_sink.warn(QStringLiteral("attach-main"),
                                file,
                                path,
                                QStringLiteral("is a note connection between two main-path steps"));
                }
            }
            if (pairs.contains(to + u'>' + from)) {
                m_sink.warn(QStringLiteral("two-way"),
                            file,
                            path,
                            QStringLiteral("these two steps are connected in both directions"));
            }
            pairs.insert(from + u'>' + to);
        }
        return graph;
    }

    void checkMainEdge(const QString& file,
                       const QString& path,
                       const QString& from_kind,
                       bool side) {
        if (from_kind == QLatin1String("goto")) {
            m_sink.error(QStringLiteral("goto-outgoing"),
                         file,
                         path,
                         QStringLiteral("leaves a go-to step; a go-to ends the path"));
        }
        if (side) {
            m_sink.warn(QStringLiteral("flow-to-note"),
                        file,
                        path,
                        QStringLiteral("is a main-path connection but touches a rule, tool or "
                                       "gotcha; make it a note connection"));
        }
    }

    static bool isSide(const QJsonObject& node) {
        return FlowSchema::sideKinds().contains(text(node, "kind"));
    }

    void checkReach(const QString& file,
                    const QStringList& order,
                    const QString& start,
                    const Graph& graph) {
        QSet<QString> seen{start};
        QStringList todo{start};
        while (!todo.isEmpty()) {
            const QString at = todo.takeLast();
            QStringList next = graph.forward.value(at);
            next += graph.attached.value(at).values();
            for (const QString& node : next) {
                if (!seen.contains(node)) {
                    seen.insert(node);
                    todo.append(node);
                }
            }
        }
        for (const QString& id : order) {
            if (!seen.contains(id)) {
                m_sink.error(QStringLiteral("unreachable"),
                             file,
                             QStringLiteral("nodes/") + id,
                             QStringLiteral("cannot be reached from the start step"));
            }
        }
    }

    void lintFlow(const QString& flow_id, const QJsonObject& flow) {
        const QString file = FlowSchema::fileOf(FlowCollection::Flows, flow_id);
        QHash<QString, QJsonObject> nodes;
        QStringList order;
        QStringList starts;
        for (const QJsonValue item : flow.value(QStringLiteral("nodes")).toArray()) {
            const QJsonObject raw = item.toObject();
            QString missing;
            const QJsonObject node = FlowSchema::resolveNode(raw, m_input->parts, &missing);
            const QString id = text(raw, "id");
            const LintSite site{.file = file, .path = QStringLiteral("nodes/") + id};
            nodes.insert(id, node);
            order.append(id);
            if (text(node, "kind") == QLatin1String("start")) {
                starts.append(id);
            }
            checkReferences(flow_id, site, raw, node, !missing.isEmpty());
            if (!raw.contains(QStringLiteral("part"))) {
                checkNodeText(site, raw);
            }
        }
        if (starts.size() != 1) {
            m_sink.error(QStringLiteral("start"),
                         file,
                         QStringLiteral("nodes"),
                         QStringLiteral("has %1 start steps; a workflow has exactly one")
                             .arg(starts.size()));
        }
        const Graph graph = checkEdges(file, flow, nodes);
        if (starts.size() == 1) {
            checkReach(file, order, starts.first(), graph);
        }
        policyPass(file, flow, nodes, order, graph);
    }

    void policyPass(const QString& file,
                    const QJsonObject& flow,
                    const QHash<QString, QJsonObject>& nodes,
                    const QStringList& order,
                    const Graph& graph) {
        const QSet<QString> known = detail::knownPlaceholders(flow, nodes);
        const QHash<QString, QString> input_types = detail::inputTypesOf(flow);
        for (const QString& id : order) {
            const LintSite site{.file = file, .path = QStringLiteral("nodes/") + id};
            const QJsonObject node = nodes.value(id);
            detail::checkNodePolicy(m_sink, *m_context, site, node, known);
            detail::checkListItems(m_sink, site, node, input_types);
            if (text(node, "kind") == QLatin1String("decision")) {
                detail::checkDecision(m_sink, site, node, nodes, graph.main_out.value(id));
            }
        }
    }

    void partPass() {
        for (const QString& id : sortedKeys(m_input->parts)) {
            if (m_bad_parts.contains(id)) {
                continue;
            }
            const QJsonObject part = m_input->parts.value(id);
            const LintSite site{
                .file = FlowSchema::fileOf(FlowCollection::Parts, id),
                .path = QStringLiteral("(document)"),
            };
            detail::checkTextSecrets(m_sink, site, proseOf(part));
            detail::checkNodePolicy(m_sink, *m_context, site, part, std::nullopt);
            const bool opens_missing = text(part, "kind") == QLatin1String("goto") &&
                                       !m_input->flows.contains(text(part, "goto"));
            if (opens_missing) {
                m_sink.error(QStringLiteral("dangling-ref"),
                             site.file,
                             QStringLiteral("goto"),
                             QStringLiteral("opens the workflow \"%1\", which does not exist")
                                 .arg(text(part, "goto")));
            }
            if (!m_used_parts.contains(id)) {
                m_sink.warn(QStringLiteral("unused-part"),
                            site.file,
                            site.path,
                            QStringLiteral("no workflow uses this part"));
            }
        }
    }

    void namePass() {
        QHash<QString, QString> first_with_name;
        for (const QString& id : sortedKeys(m_input->flows)) {
            if (m_bad_flows.contains(id)) {
                continue;
            }
            const QString name = text(m_input->flows.value(id), "name");
            if (first_with_name.contains(name)) {
                m_sink.warn(QStringLiteral("duplicate-name"),
                            FlowSchema::fileOf(FlowCollection::Flows, id),
                            QStringLiteral("name"),
                            QStringLiteral("\"%1\" is also the name of %2")
                                .arg(name, first_with_name.value(name)));
            } else {
                first_with_name.insert(name, id);
            }
        }
    }

    const FlowLintInput* m_input{nullptr};
    const FlowLintContext* m_context{nullptr};
    FlowLintReport m_report;
    LintSink m_sink;
    QSet<QString> m_bad_flows;
    QSet<QString> m_bad_parts;
    QSet<QString> m_used_parts;
    QHash<QString, QString> m_part_by_title;
};

}  // namespace

QVector<FlowLintFinding> FlowLintReport::of(const QString& level) const {
    QVector<FlowLintFinding> out;
    std::ranges::copy_if(findings,
                         std::back_inserter(out),
                         [&level](const FlowLintFinding& finding) {
                             return finding.level == level;
                         });
    return out;
}

bool FlowLintReport::failed(bool strict) const {
    return strict ? !findings.isEmpty() : !of(QString::fromLatin1(FlowLint::kError)).isEmpty();
}

QVector<FlowLintFinding> FlowLintReport::forFile(const QString& file) const {
    QVector<FlowLintFinding> out;
    std::ranges::copy_if(findings,
                         std::back_inserter(out),
                         [&file](const FlowLintFinding& finding) { return finding.file == file; });
    return out;
}

FlowLintReport FlowLint::run(const FlowLintInput& input, const FlowLintContext& context) {
    return LintRun(input, context).run();
}

}  // namespace sak::flow
