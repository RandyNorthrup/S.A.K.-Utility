// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_substitution.h"

#include "sak/flow/flow_placeholders.h"

#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>

#include <cmath>
#include <optional>
#include <utility>

namespace sak::flow {

namespace {

QString kResultPrefix() {
    return QStringLiteral("result_");
}

const QRegularExpression& placeholderPattern() {
    static const QRegularExpression kPattern(QStringLiteral("\\$\\{([A-Za-z0-9_]+)\\}"));
    return kPattern;
}

struct Scope {
    const FlowRun* run{nullptr};
    const QVector<FlowInput>* inputs{nullptr};
    FlowPlaceholderContext context;
    QStringList* missing{nullptr};
};

QString underscored(QString id) {
    return id.replace(u'-', u'_');
}

/// The step a ${result_<step>_<field>} names, and the field: the longest step id wins, so
/// "scan_disk_path" is step "scan-disk" field "path" when both "scan" and "scan-disk" exist.
const FlowRunItem* resultStep(const QString& rest, const FlowRun& run, QString* field) {
    const FlowRunItem* best = nullptr;
    qsizetype best_size = 0;
    for (const FlowRunItem& item : run.items) {
        const QString step = underscored(item.node_id) + u'_';
        if (rest.startsWith(step) && rest.size() > step.size() && step.size() > best_size) {
            best = &item;
            best_size = step.size();
            *field = rest.mid(step.size());
        }
    }
    return best;
}

/// The value an earlier step reported for ${result_<step>_<field>}.
std::optional<QJsonValue> resultValue(const QString& key, const FlowRun& run) {
    QString field;
    const FlowRunItem* step = resultStep(key.mid(kResultPrefix().size()), run, &field);
    if (step == nullptr || !step->result.contains(field)) {
        return std::nullopt;
    }
    const QJsonValue value = step->result.value(field);
    const bool usable = (value.isString() && !value.toString().trimmed().isEmpty()) ||
                        value.isDouble() || value.isBool();
    return usable ? std::optional<QJsonValue>(value) : std::nullopt;
}

std::optional<QJsonValue> inputValue(const QString& key, const Scope& scope) {
    for (const FlowInput& input : *scope.inputs) {
        if (input.id != key) {
            continue;
        }
        const QString text = scope.run->inputs.value(key).toString().trimmed();
        if (input.type != QLatin1String("number")) {
            break;  // the assistant's substitutor resolves it (trimmed, lists joined)
        }
        static const QRegularExpression kWhole(QStringLiteral("^\\d{1,15}$"));
        if (!kWhole.match(text).hasMatch()) {
            return std::nullopt;
        }
        return QJsonValue(text.toDouble());
    }
    const QString text = substituteFlowPlaceholders(QStringLiteral("${%1}").arg(key),
                                                    scope.context);
    return text.trimmed().isEmpty() ? std::nullopt : std::optional<QJsonValue>(text);
}

std::optional<QJsonValue> valueOf(const QString& key, const Scope& scope) {
    return key.startsWith(kResultPrefix()) ? resultValue(key, *scope.run) : inputValue(key, scope);
}

QString asText(const QJsonValue& value) {
    if (value.isBool()) {
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }
    if (value.isDouble()) {
        return QString::number(static_cast<qint64>(std::llround(value.toDouble())));
    }
    return value.toString();
}

QJsonValue filledString(const QString& text, const Scope& scope, bool powershell) {
    const QRegularExpressionMatch whole = placeholderPattern().match(text);
    if (whole.hasMatch() && whole.capturedLength(0) == text.size()) {
        const std::optional<QJsonValue> value = valueOf(whole.captured(1), scope);
        if (!value) {
            scope.missing->append(text);
            return QString();
        }
        if (!value->isString() && !powershell) {
            return *value;  // a number stays a number
        }
    }
    QString out;
    qsizetype at = 0;
    auto matches = placeholderPattern().globalMatch(text);
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        out += text.mid(at, match.capturedStart(0) - at);
        const std::optional<QJsonValue> value = valueOf(match.captured(1), scope);
        if (!value) {
            scope.missing->append(match.captured(0));
        } else {
            const QString filled = asText(*value);
            out += powershell ? QString(filled).replace(u'\'', QStringLiteral("''")) : filled;
        }
        at = match.capturedEnd(0);
    }
    out += text.mid(at);
    return out;
}

QJsonValue filled(const QJsonValue& value, const Scope& scope, bool powershell);

QHash<QString, QString> inputTypes(const QVector<FlowInput>& inputs) {
    QHash<QString, QString> types;
    for (const FlowInput& input : inputs) {
        types.insert(input.id, input.type);
    }
    return types;
}

/// One item per entry of @p list for the array item @p item; nothing (and the list reported
/// missing) when the list has no entry.
void appendExpanded(QJsonArray* out,
                    const QJsonObject& item,
                    const QString& list,
                    const Scope& scope) {
    const std::optional<QStringList> entries = flowListEntries(scope.run->inputs.value(list));
    if (!entries) {
        scope.missing->append(QStringLiteral("${%1}").arg(list));
        return;
    }
    const QString reference = QStringLiteral("${%1}").arg(list);
    for (const QString& entry : *entries) {
        QJsonObject one;
        for (auto it = item.constBegin(); it != item.constEnd(); ++it) {
            const bool is_reference = it.value().isString() && it.value().toString() == reference;
            one.insert(it.key(),
                       is_reference ? QJsonValue(entry) : filled(it.value(), scope, false));
        }
        out->append(one);
    }
}

QJsonValue filled(const QJsonValue& value, const Scope& scope, bool powershell) {
    if (value.isString()) {
        return filledString(value.toString(), scope, powershell);
    }
    if (value.isArray()) {
        const QHash<QString, QString> types = inputTypes(*scope.inputs);
        QJsonArray out;
        for (const QJsonValue item : value.toArray()) {
            const QString list = flowListExpansionInput(item, types);
            if (list.isEmpty()) {
                out.append(filled(item, scope, false));
            } else {
                appendExpanded(&out, item.toObject(), list, scope);
            }
        }
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            out.insert(it.key(), filled(it.value(), scope, false));
        }
        return out;
    }
    return value;
}

}  // namespace

QString flowListExpansionInput(const QJsonValue& item, const QHash<QString, QString>& input_types) {
    if (!item.isObject()) {
        return {};
    }
    QStringList lists;
    const QJsonObject object = item.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const QString text = it.value().toString();
        const QRegularExpressionMatch whole = placeholderPattern().match(text);
        if (it.value().isString() && whole.hasMatch() && whole.capturedLength(0) == text.size() &&
            input_types.value(whole.captured(1)) == QLatin1String("list")) {
            lists.append(whole.captured(1));
        }
    }
    return lists.size() == 1 ? lists.first() : QString();
}

std::optional<QStringList> flowListEntries(const QJsonValue& value) {
    QStringList raw;
    if (value.isString()) {
        raw = value.toString().split(u',');
    } else if (value.isArray()) {
        for (const QJsonValue member : value.toArray()) {
            if (!member.isString()) {
                return std::nullopt;
            }
            raw.append(member.toString());
        }
    } else {
        return std::nullopt;
    }
    QStringList entries;
    for (const QString& entry : std::as_const(raw)) {
        if (!entry.trimmed().isEmpty()) {
            entries.append(entry.trimmed());
        }
    }
    return entries.isEmpty() ? std::nullopt : std::optional<QStringList>(entries);
}

FlowSubstitution substituteFlowStep(const FlowNode& node,
                                    const FlowRun& run,
                                    const QVector<FlowInput>& inputs) {
    FlowSubstitution out;
    if (!node.action) {
        return out;
    }
    // Results are read by resultValue from the run's own items, so none are passed here.
    const Scope scope{
        .run = &run,
        .inputs = &inputs,
        .context =
            FlowPlaceholderContext{
                .run_id = run.run_id,
                .workflow_id = run.flow_id,
                .user_message = run.user_message,
                .input_values = run.inputs,
                .phase_results = {},
            },
        .missing = &out.missing,
    };
    out.args = filled(node.action->args, scope, false).toObject();
    if (node.action->tool == QLatin1String("run_powershell") &&
        node.action->args.value(QStringLiteral("command")).isString()) {
        // The command is a script: every value lands inside a single-quoted literal (lint makes
        // sure of that), so its own single quotes are doubled.
        out.args.insert(QStringLiteral("command"),
                        filledString(node.action->args.value(QStringLiteral("command")).toString(),
                                     scope,
                                     true));
    }
    out.pin = filled(node.pin, scope, false).toObject();
    out.missing.removeDuplicates();
    return out;
}

}  // namespace sak::flow
