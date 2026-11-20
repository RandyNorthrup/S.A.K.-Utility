// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The policy half of FlowLint: what a step may run, and how it must be labelled. The runner
// decides again from the real substituted command at run time; this is the save-time refusal,
// so a workflow that could never pass the policy is never stored.

#include "sak/ai/ai_secret_redaction.h"
#include "sak/flow/flow_placeholders.h"
#include "sak/flow/flow_policy.h"
#include "sak/flow/flow_substitution.h"

#include "flow_lint_internal.h"

#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>
#include <optional>

namespace sak::flow {

namespace {

/// An input or run name by its exact key; a step's result as "result_<step>_<field>", whatever
/// field the step reports (the runner refuses the step if the field is missing at run time).
bool placeholderKnown(const QString& key, const QSet<QString>& known) {
    if (known.contains(key)) {
        return true;
    }
    return std::ranges::any_of(known, [&key](const QString& entry) {
        return entry.startsWith(QLatin1String("result_")) && entry.endsWith(u'_') &&
               key.startsWith(entry) && key.size() > entry.size();
    });
}

const QRegularExpression& placeholderPattern() {
    // The same grammar the substitutor recognises.
    static const QRegularExpression kPattern(QStringLiteral("\\$\\{([A-Za-z0-9_]+)\\}"));
    return kPattern;
}

const QRegularExpression& emailPattern() {
    static const QRegularExpression kPattern(
        QStringLiteral("[\\w.+-]+@[\\w-]+\\.(?:com|net|org|io|dev|app|co|me|ai|edu|gov|us|uk)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    return kPattern;
}

void collectPlaceholders(const QJsonValue& value, QStringList* out) {
    if (value.isString()) {
        auto matches = placeholderPattern().globalMatch(value.toString());
        while (matches.hasNext()) {
            const QString key = matches.next().captured(1);
            if (!out->contains(key)) {
                out->append(key);
            }
        }
        return;
    }
    if (value.isArray()) {
        for (const QJsonValue item : value.toArray()) {
            collectPlaceholders(item, out);
        }
        return;
    }
    const QJsonObject object = value.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        collectPlaceholders(it.value(), out);
    }
}

void checkTemplate(detail::LintSink& sink, const detail::LintSite& site, const FlowAction& action) {
    const QString command = action.args.value(QStringLiteral("command")).toString();
    QString why;
    bool safe = true;
    if (action.tool == QLatin1String("run_powershell")) {
        safe = powerShellCommandTemplateIsSingleQuoteSafe(command, &why);
    } else if (action.tool == QLatin1String("run_cmd")) {
        safe = cmdCommandTemplateIsPlaceholderFree(command, &why);
    }
    if (!safe) {
        sink.error(
            QStringLiteral("unsafe-template"),
            site.file,
            site.path + QStringLiteral("/action"),
            QStringLiteral("the command could pass a value to the shell unescaped: %1").arg(why));
    }
}

void checkActionKnown(detail::LintSink& sink,
                      const FlowLintContext& context,
                      const detail::LintSite& site,
                      const FlowAction& action) {
    const QString where = site.path + QStringLiteral("/action");
    if (FlowSchema::isShellTool(action.tool) && !context.allow_raw_shell) {
        sink.error(QStringLiteral("raw-shell"),
                   site.file,
                   where,
                   QStringLiteral("runs its own %1 command, which this S.A.K. does not allow; use "
                                  "an S.A.K. action")
                       .arg(action.tool));
    }
    if (action.tool != QLatin1String("sak_app_action")) {
        return;
    }
    const QString id = action.args.value(QStringLiteral("id")).toString();
    if (!context.action_lookup || !context.action_lookup(id)) {
        sink.error(QStringLiteral("unknown-action"),
                   site.file,
                   where,
                   QStringLiteral("S.A.K. has no action \"%1\"").arg(id));
    }
}

void checkRisk(detail::LintSink& sink,
               const FlowLintContext& context,
               const detail::LintSite& site,
               const FlowAction& action,
               const QString& risk) {
    const QString classed = context.classifier
                                ? context.classifier(action)
                                : FlowLint::defaultRisk(action, context.action_lookup);
    if (FlowSchema::riskRank(classed) > FlowSchema::riskRank(risk)) {
        sink.error(QStringLiteral("risk-too-low"),
                   site.file,
                   site.path + QStringLiteral("/risk"),
                   QStringLiteral("the risk is \"%1\", but S.A.K. classes what this step runs as "
                                  "\"%2\"; raise the risk to at least \"%2\"")
                       .arg(risk, classed));
    }
}

}  // namespace

// ======================================================================
// FlowLint statics
// ======================================================================

const QStringList& FlowLint::resultLabels() {
    static const QStringList kLabels{
        QStringLiteral("succeeded"),
        QStringLiteral("failed"),
        QStringLiteral("otherwise"),
    };
    return kLabels;
}

const QStringList& FlowLint::resultFields() {
    // Longest first, as the substitutor matches them (see flow_placeholders.cpp).
    static const QStringList kFields{
        QStringLiteral("error_message"),
        QStringLiteral("stdout_path"),
        QStringLiteral("stderr_path"),
        QStringLiteral("source_url"),
        QStringLiteral("size_bytes"),
        QStringLiteral("exit_code"),
        QStringLiteral("success"),
        QStringLiteral("sha256"),
        QStringLiteral("path"),
    };
    return kFields;
}

QStringList FlowLint::placeholdersIn(const QJsonValue& value) {
    QStringList out;
    collectPlaceholders(value, &out);
    return out;
}

QString FlowLint::defaultRisk(const FlowAction& action, const FlowActionLookup& lookup) {
    // The permission engine's classification (flow_policy.h): the one the run's host judges by.
    return flowPolicyClass(action, lookup);
}

// ======================================================================
// detail
// ======================================================================

namespace detail {

void checkNodePolicy(LintSink& sink,
                     const FlowLintContext& context,
                     const LintSite& site,
                     const QJsonObject& node,
                     const std::optional<QSet<QString>>& known_placeholders) {
    const FlowNode typed = flowNodeFromJson(node);
    if (!typed.action) {
        return;
    }
    checkActionKnown(sink, context, site, *typed.action);
    checkTemplate(sink, site, *typed.action);
    if (known_placeholders) {
        QStringList keys = FlowLint::placeholdersIn(typed.action->args);
        keys += FlowLint::placeholdersIn(typed.pin);
        for (const QString& key : std::as_const(keys)) {
            if (!placeholderKnown(key, *known_placeholders)) {
                sink.error(QStringLiteral("unknown-placeholder"),
                           site.file,
                           site.path + QStringLiteral("/action"),
                           QStringLiteral("${%1} names no input of this workflow and no result "
                                          "of a step in it")
                               .arg(key));
            }
        }
    }
    checkRisk(sink, context, site, *typed.action, typed.risk);
}

namespace {

/// A step (it runs, or the technician does it) or a check ends succeeded or failed; nothing
/// else has a result to decide on.
bool hasOutcome(const QJsonObject& node) {
    const QString kind = node.value(QStringLiteral("kind")).toString();
    return kind == QLatin1String("step") || kind == QLatin1String("check");
}

void checkDecisionEdges(LintSink& sink,
                        const LintSite& site,
                        bool by_result,
                        const QVector<QJsonObject>& main_edges_out) {
    const qsizetype needed = by_result ? 1 : 2;
    if (main_edges_out.size() < needed) {
        // Fewer than needed is none or one, so both counts are said in words.
        const QString needs = by_result ? QStringLiteral("one way") : QStringLiteral("two ways");
        const QString has = main_edges_out.isEmpty() ? QStringLiteral("none")
                                                     : QStringLiteral("one");
        sink.error(QStringLiteral("decision-edges"),
                   site.file,
                   site.path,
                   QStringLiteral("a decision needs at least %1 out; it has %2").arg(needs, has));
    }
    const QString rule_text = by_result ? QStringLiteral(
                                              "each way out of a result decision is "
                                              "labelled \"succeeded\", \"failed\" or "
                                              "\"otherwise\", once")
                                        : QStringLiteral(
                                              "each way out of a decision needs its "
                                              "own label, which is the choice offered");
    QStringList labels;
    for (const QJsonObject& edge : main_edges_out) {
        const QString label = edge.value(QStringLiteral("label")).toString();
        const bool result_label = FlowLint::resultLabels().contains(label);
        const bool allowed = by_result ? result_label : !label.isEmpty();
        if (!allowed || labels.contains(label)) {
            sink.error(QStringLiteral("decision-edges"), site.file, site.path, rule_text);
        }
        labels.append(label);
    }
}

}  // namespace

void checkDecision(LintSink& sink,
                   const LintSite& site,
                   const QJsonObject& node,
                   const QHash<QString, QJsonObject>& nodes,
                   const QVector<QJsonObject>& main_edges_out) {
    const QString decide = node.value(QStringLiteral("decide")).toString();
    const QString target = FlowSchema::decideResultNode(decide);
    const bool by_result = !target.isEmpty();
    if (by_result && !nodes.contains(target)) {
        sink.error(QStringLiteral("decide-target"),
                   site.file,
                   site.path,
                   QStringLiteral("decides on the result of \"%1\", which is not a step in this "
                                  "workflow")
                       .arg(target));
    } else if (by_result && !hasOutcome(nodes.value(target))) {
        sink.error(QStringLiteral("decide-target"),
                   site.file,
                   site.path,
                   QStringLiteral("decides on the result of \"%1\", which is not a step or a "
                                  "check, so it has no result")
                       .arg(target));
    }
    checkDecisionEdges(sink, site, by_result, main_edges_out);
}

QSet<QString> knownPlaceholders(const QJsonObject& flow, const QHash<QString, QJsonObject>& nodes) {
    QSet<QString> known{
        QStringLiteral("user_message"),
        QStringLiteral("workflow_id"),
        QStringLiteral("flow_id"),
        QStringLiteral("run_id"),
    };
    for (const QJsonValue input : flow.value(QStringLiteral("inputs")).toArray()) {
        known.insert(input.toObject().value(QStringLiteral("id")).toString());
    }
    for (auto it = nodes.cbegin(); it != nodes.cend(); ++it) {
        if (!it.value().value(QStringLiteral("action")).isObject()) {
            continue;
        }
        known.insert(QStringLiteral("result_%1_").arg(QString(it.key()).replace(u'-', u'_')));
    }
    return known;
}

QHash<QString, QString> inputTypesOf(const QJsonObject& flow) {
    QHash<QString, QString> types;
    for (const QJsonValue input : flow.value(QStringLiteral("inputs")).toArray()) {
        types.insert(input.toObject().value(QStringLiteral("id")).toString(),
                     input.toObject().value(QStringLiteral("type")).toString());
    }
    return types;
}

namespace {

/// What is wrong with @p item, an item of an array in a step's arguments.
/// The list inputs @p item names anywhere, each once.
QStringList listInputsNamed(const QJsonObject& item, const QHash<QString, QString>& input_types) {
    QStringList lists;
    for (const QString& key : FlowLint::placeholdersIn(item)) {
        if (input_types.value(key) == QLatin1String("list") && !lists.contains(key)) {
            lists.append(key);
        }
    }
    return lists;
}

/// A value of @p item that is wholly an input that is not a list: only a list is expanded.
std::optional<QString> wholeNonListInput(const QJsonObject& item,
                                         const QHash<QString, QString>& input_types) {
    for (auto it = item.constBegin(); it != item.constEnd(); ++it) {
        const QStringList named = FlowLint::placeholdersIn(it.value());
        const bool whole = it.value().isString() && named.size() == 1 &&
                           it.value().toString() == QStringLiteral("${%1}").arg(named.first());
        const QString type = whole ? input_types.value(named.first()) : QString();
        if (whole && !type.isEmpty() && type != QLatin1String("list")) {
            return QStringLiteral(
                       "${%1} fills an item of a list but is a %2 input; only a list input is "
                       "expanded into items")
                .arg(named.first(), type);
        }
    }
    return std::nullopt;
}

std::optional<QString> listItemProblem(const QJsonObject& item,
                                       const QHash<QString, QString>& input_types) {
    if (std::optional<QString> problem = wholeNonListInput(item, input_types)) {
        return problem;
    }
    const QStringList lists = listInputsNamed(item, input_types);
    if (lists.size() > 1) {
        return QStringLiteral(
                   "an item of a list is expanded over one list input; this one names "
                   "${%1}")
            .arg(lists.join(QStringLiteral("}, ${")));
    }
    if (lists.size() == 1 && flowListExpansionInput(item, input_types).isEmpty()) {
        return QStringLiteral(
                   "${%1} is a list input: in an item of a list it is a whole value, the one the "
                   "item is expanded over")
            .arg(lists.first());
    }
    return std::nullopt;
}

void checkListItemsIn(LintSink& sink,
                      const LintSite& site,
                      const QJsonValue& value,
                      const QHash<QString, QString>& input_types) {
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            checkListItemsIn(sink, site, it.value(), input_types);
        }
        return;
    }
    if (!value.isArray()) {
        return;
    }
    for (const QJsonValue item : value.toArray()) {
        if (const std::optional<QString> problem =
                item.isObject() ? listItemProblem(item.toObject(), input_types) : std::nullopt) {
            sink.error(QStringLiteral("list-item"),
                       site.file,
                       site.path + QStringLiteral("/action/args"),
                       *problem);
        }
        checkListItemsIn(sink, site, item, input_types);
    }
}

}  // namespace

void checkListItems(LintSink& sink,
                    const LintSite& site,
                    const QJsonObject& node,
                    const QHash<QString, QString>& input_types) {
    const QJsonValue args =
        node.value(QStringLiteral("action")).toObject().value(QStringLiteral("args"));
    checkListItemsIn(sink, site, args, input_types);
}

void checkTextSecrets(LintSink& sink, const LintSite& site, const QString& text) {
    const QRegularExpressionMatch email = emailPattern().match(text);
    if (email.hasMatch()) {
        sink.error(QStringLiteral("secret"),
                   site.file,
                   site.path,
                   QStringLiteral("holds an email address (%1); a workflow never stores an email "
                                  "address or a secret")
                       .arg(email.captured(0)));
        return;
    }
    if (ai::redactSecrets(text) != text) {
        sink.error(QStringLiteral("secret"),
                   site.file,
                   site.path,
                   QStringLiteral("holds what looks like a password, key or token; a workflow "
                                  "never stores a secret"));
    }
}

}  // namespace detail

}  // namespace sak::flow
