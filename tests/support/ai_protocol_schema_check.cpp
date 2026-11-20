// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ai_protocol_schema_check.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace sak::test {

namespace {

const QSet<QString>& assertionKeywords() {
    static const QSet<QString> kKeywords{
        QStringLiteral("type"),
        QStringLiteral("const"),
        QStringLiteral("enum"),
        QStringLiteral("properties"),
        QStringLiteral("required"),
        QStringLiteral("additionalProperties"),
        QStringLiteral("propertyNames"),
        QStringLiteral("items"),
        QStringLiteral("minItems"),
        QStringLiteral("maxItems"),
        QStringLiteral("minLength"),
        QStringLiteral("maxLength"),
        QStringLiteral("pattern"),
        QStringLiteral("minimum"),
        QStringLiteral("maximum"),
        QStringLiteral("exclusiveMinimum"),
        QStringLiteral("oneOf"),
        QStringLiteral("anyOf"),
    };
    return kKeywords;
}

const QSet<QString>& annotationKeywords() {
    static const QSet<QString> kKeywords{
        QStringLiteral("$schema"),
        QStringLiteral("$id"),
        QStringLiteral("title"),
        QStringLiteral("description"),
        QStringLiteral("readOnly"),
        QStringLiteral("format"),
        QStringLiteral("x-protocolVersion"),
    };
    return kKeywords;
}

bool isInteger(const QJsonValue& value) {
    if (!value.isDouble()) {
        return false;
    }
    const double number = value.toDouble();
    return std::isfinite(number) && std::trunc(number) == number;
}

bool hasType(const QJsonValue& value, const QString& type) {
    if (type == QLatin1StringView("object")) {
        return value.isObject();
    }
    if (type == QLatin1StringView("array")) {
        return value.isArray();
    }
    if (type == QLatin1StringView("string")) {
        return value.isString();
    }
    if (type == QLatin1StringView("boolean")) {
        return value.isBool();
    }
    if (type == QLatin1StringView("null")) {
        return value.isNull();
    }
    if (type == QLatin1StringView("number")) {
        return value.isDouble();
    }
    return type == QLatin1StringView("integer") && isInteger(value);
}

/// True when @p value has one of the types the "type" keyword names (one name or a list).
bool typeMatches(const QJsonValue& value, const QJsonValue& type_keyword) {
    if (type_keyword.isString()) {
        return hasType(value, type_keyword.toString());
    }
    const QJsonArray names = type_keyword.toArray();
    for (const QJsonValue& name : names) {
        if (hasType(value, name.toString())) {
            return true;
        }
    }
    return false;
}

const QRegularExpression& compiledPattern(const QString& pattern) {
    static QHash<QString, QRegularExpression> cache;
    auto found = cache.find(pattern);
    if (found == cache.end()) {
        found = cache.insert(pattern, QRegularExpression(pattern));
    }
    return found.value();
}

void collect(const QJsonValue& value,
             const QJsonObject& schema,
             const QString& path,
             QStringList& out);

void checkString(const QString& text,
                 const QJsonObject& schema,
                 const QString& path,
                 QStringList& out) {
    const qsizetype length = QStringView(text).toUcs4().size();
    if (schema.contains(QLatin1StringView("minLength")) &&
        length < schema.value(QLatin1StringView("minLength")).toInteger()) {
        out.append(path + QStringLiteral(": shorter than minLength"));
    }
    if (schema.contains(QLatin1StringView("maxLength")) &&
        length > schema.value(QLatin1StringView("maxLength")).toInteger()) {
        out.append(path + QStringLiteral(": longer than maxLength"));
    }
    if (schema.contains(QLatin1StringView("pattern")) &&
        !compiledPattern(schema.value(QLatin1StringView("pattern")).toString())
             .match(text)
             .hasMatch()) {
        out.append(path + QStringLiteral(": does not match pattern"));
    }
}

void checkNumber(double number, const QJsonObject& schema, const QString& path, QStringList& out) {
    if (schema.contains(QLatin1StringView("minimum")) &&
        number < schema.value(QLatin1StringView("minimum")).toDouble()) {
        out.append(path + QStringLiteral(": below minimum"));
    }
    if (schema.contains(QLatin1StringView("maximum")) &&
        number > schema.value(QLatin1StringView("maximum")).toDouble()) {
        out.append(path + QStringLiteral(": above maximum"));
    }
    if (schema.contains(QLatin1StringView("exclusiveMinimum")) &&
        number <= schema.value(QLatin1StringView("exclusiveMinimum")).toDouble()) {
        out.append(path + QStringLiteral(": not above exclusiveMinimum"));
    }
}

void checkArray(const QJsonArray& array,
                const QJsonObject& schema,
                const QString& path,
                QStringList& out) {
    if (schema.contains(QLatin1StringView("minItems")) &&
        array.size() < schema.value(QLatin1StringView("minItems")).toInteger()) {
        out.append(path + QStringLiteral(": fewer than minItems"));
    }
    if (schema.contains(QLatin1StringView("maxItems")) &&
        array.size() > schema.value(QLatin1StringView("maxItems")).toInteger()) {
        out.append(path + QStringLiteral(": more than maxItems"));
    }
    if (!schema.contains(QLatin1StringView("items"))) {
        return;
    }
    const QJsonObject items = schema.value(QLatin1StringView("items")).toObject();
    for (qsizetype index = 0; index < array.size(); ++index) {
        collect(array.at(index), items, QStringLiteral("%1[%2]").arg(path).arg(index), out);
    }
}

void checkMember(const QString& key,
                 const QJsonValue& member,
                 const QJsonObject& schema,
                 const QString& path,
                 QStringList& out) {
    const QString member_path = path + QLatin1Char('.') + key;
    if (schema.contains(QLatin1StringView("propertyNames"))) {
        collect(QJsonValue(key),
                schema.value(QLatin1StringView("propertyNames")).toObject(),
                member_path + QStringLiteral(" (name)"),
                out);
    }
    const QJsonObject properties = schema.value(QLatin1StringView("properties")).toObject();
    if (properties.contains(key)) {
        collect(member, properties.value(key).toObject(), member_path, out);
        return;
    }
    const QJsonValue additional = schema.value(QLatin1StringView("additionalProperties"));
    if (additional.isBool() && !additional.toBool()) {
        out.append(member_path + QStringLiteral(": property the schema does not allow"));
    } else if (additional.isObject()) {
        collect(member, additional.toObject(), member_path, out);
    }
}

void checkObject(const QJsonObject& object,
                 const QJsonObject& schema,
                 const QString& path,
                 QStringList& out) {
    const QJsonArray required = schema.value(QLatin1StringView("required")).toArray();
    for (const QJsonValue& name : required) {
        if (!object.contains(name.toString())) {
            out.append(path + QStringLiteral(": missing required ") + name.toString());
        }
    }
    for (auto member = object.constBegin(); member != object.constEnd(); ++member) {
        checkMember(member.key(), member.value(), schema, path, out);
    }
}

/// The violations of the branch whose "type" const names the instance's own discriminator, so
/// a failed oneOf says why its intended branch refused, not just that none matched.
QString discriminatedReason(const QJsonValue& value,
                            const QJsonArray& branches,
                            const QString& path) {
    const QString type = value.toObject().value(QLatin1StringView("type")).toString();
    for (const QJsonValue& branch : branches) {
        const QJsonObject schema = branch.toObject();
        const QJsonValue type_schema = schema.value(QLatin1StringView("properties"))
                                           .toObject()
                                           .value(QLatin1StringView("type"));
        if (!type.isEmpty() &&
            type_schema.toObject().value(QLatin1StringView("const")).toString() == type) {
            return aiSchemaViolations(value, schema)
                .join(QStringLiteral("; "))
                .replace(QStringLiteral("$"), path);
        }
    }
    return {};
}

void checkCombinators(const QJsonValue& value,
                      const QJsonObject& schema,
                      const QString& path,
                      QStringList& out) {
    if (schema.contains(QLatin1StringView("oneOf"))) {
        const QJsonArray branches = schema.value(QLatin1StringView("oneOf")).toArray();
        qsizetype matches = 0;
        for (const QJsonValue& branch : branches) {
            matches += aiSchemaViolations(value, branch.toObject()).isEmpty() ? 1 : 0;
        }
        if (matches != 1) {
            out.append(QStringLiteral("%1: matches %2 oneOf branches, not 1 (%3)")
                           .arg(path)
                           .arg(matches)
                           .arg(discriminatedReason(value, branches, path)));
        }
    }
    if (schema.contains(QLatin1StringView("anyOf"))) {
        const QJsonArray branches = schema.value(QLatin1StringView("anyOf")).toArray();
        const bool any = std::ranges::any_of(branches, [&value](const QJsonValue& branch) {
            return aiSchemaViolations(value, branch.toObject()).isEmpty();
        });
        if (!any) {
            out.append(path + QStringLiteral(": matches no anyOf branch"));
        }
    }
}

void checkValueKeywords(const QJsonValue& value,
                        const QJsonObject& schema,
                        const QString& path,
                        QStringList& out) {
    if (schema.contains(QLatin1StringView("const")) &&
        value != schema.value(QLatin1StringView("const"))) {
        out.append(path + QStringLiteral(": not the const value"));
    }
    if (schema.contains(QLatin1StringView("enum")) &&
        !schema.value(QLatin1StringView("enum")).toArray().contains(value)) {
        out.append(path + QStringLiteral(": not one of the enum values"));
    }
}

void collect(const QJsonValue& value,
             const QJsonObject& schema,
             const QString& path,
             QStringList& out) {
    if (schema.contains(QLatin1StringView("type")) &&
        !typeMatches(value, schema.value(QLatin1StringView("type")))) {
        out.append(path + QStringLiteral(": wrong type"));
        return;
    }
    checkValueKeywords(value, schema, path, out);
    if (value.isString()) {
        checkString(value.toString(), schema, path, out);
    } else if (value.isDouble()) {
        checkNumber(value.toDouble(), schema, path, out);
    } else if (value.isArray()) {
        checkArray(value.toArray(), schema, path, out);
    } else if (value.isObject()) {
        checkObject(value.toObject(), schema, path, out);
    }
    checkCombinators(value, schema, path, out);
}

void walkKeywords(const QJsonObject& schema, const QString& path, QStringList& out) {
    for (auto entry = schema.constBegin(); entry != schema.constEnd(); ++entry) {
        const QString& key = entry.key();
        if (!assertionKeywords().contains(key) && !annotationKeywords().contains(key)) {
            out.append(path + QStringLiteral(": ") + key);
        }
    }
    const QJsonObject properties = schema.value(QLatin1StringView("properties")).toObject();
    for (auto property = properties.constBegin(); property != properties.constEnd(); ++property) {
        walkKeywords(property.value().toObject(), path + QLatin1Char('.') + property.key(), out);
    }
    for (const QLatin1StringView key : {QLatin1StringView("items"),
                                        QLatin1StringView("additionalProperties"),
                                        QLatin1StringView("propertyNames")}) {
        if (schema.value(key).isObject()) {
            walkKeywords(schema.value(key).toObject(), path + QLatin1Char('/') + key, out);
        }
    }
    for (const QLatin1StringView key : {QLatin1StringView("oneOf"), QLatin1StringView("anyOf")}) {
        const QJsonArray branches = schema.value(key).toArray();
        for (qsizetype index = 0; index < branches.size(); ++index) {
            walkKeywords(branches.at(index).toObject(),
                         QStringLiteral("%1/%2[%3]").arg(path, key).arg(index),
                         out);
        }
    }
}

}  // namespace

QStringList aiSchemaViolations(const QJsonValue& value, const QJsonObject& schema) {
    QStringList out;
    collect(value, schema, QStringLiteral("$"), out);
    return out;
}

QStringList aiUnsupportedSchemaKeywords(const QJsonObject& schema) {
    QStringList out;
    walkKeywords(schema, QStringLiteral("#"), out);
    return out;
}

QString aiProtocolSchemaDirectory() {
    return QStringLiteral(SAK_AI_PROTOCOL_SCHEMA_DIR);
}

std::expected<QJsonObject, QString> aiLoadProtocolSchema(const QString& file_name) {
    QFile file(QDir(aiProtocolSchemaDirectory()).filePath(file_name));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("cannot open the vendored schema ") + file_name);
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::unexpected(QStringLiteral("the vendored schema does not parse: ") + file_name);
    }
    return document.object();
}

}  // namespace sak::test
