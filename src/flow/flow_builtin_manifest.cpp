// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_builtin_manifest.h"

#include "sak/flow/flow_json.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

#include <optional>
#include <utility>

namespace sak::flow {

namespace {

QString sha256Hex(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool isSha256Hex(const QString& text) {
    static const QRegularExpression kHex(QStringLiteral("^[0-9a-f]{64}$"));
    return kHex.match(text).hasMatch();
}

QString keyOf(FlowCollection collection, const QString& id) {
    return collectionName(collection) + QStringLiteral("/") + id;
}

std::expected<FlowPinnedStep, QString> parseStep(FlowCollection collection,
                                                 const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    FlowPinnedStep step;
    step.node = object.value(QStringLiteral("node")).toString();
    step.tool = object.value(QStringLiteral("tool")).toString();
    step.command_sha256 = object.value(QStringLiteral("command_sha256")).toString();
    const QJsonValue fills = object.value(QStringLiteral("fills_inputs"));
    // A workflow's step is a node with an id; a part is itself its one step, with none.
    const bool node_ok = collection == FlowCollection::Parts ? step.node.isEmpty()
                                                             : !step.node.isEmpty();
    if (!value.isObject() || !node_ok || step.tool.isEmpty() || !isSha256Hex(step.command_sha256) ||
        !fills.isBool()) {
        return std::unexpected(
            QStringLiteral("a step needs node, tool, command_sha256 (64 "
                           "lower-case hex digits) and fills_inputs"));
    }
    step.fills_inputs = fills.toBool();
    return step;
}

std::expected<FlowPinnedDocument, QString> parseDocument(const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    const std::optional<FlowCollection> collection =
        collectionFromName(object.value(QStringLiteral("collection")).toString());
    FlowPinnedDocument document;
    document.id = object.value(QStringLiteral("id")).toString();
    document.sha256 = object.value(QStringLiteral("sha256")).toString();
    const QJsonValue steps = object.value(QStringLiteral("steps"));
    if (!value.isObject() || !collection || !FlowIds::valid(document.id, collection) ||
        !isSha256Hex(document.sha256) || !steps.isArray()) {
        return std::unexpected(
            QStringLiteral("a document needs collection, a valid id, sha256 "
                           "and steps"));
    }
    document.collection = *collection;
    for (const QJsonValue entry : steps.toArray()) {
        std::expected<FlowPinnedStep, QString> step = parseStep(document.collection, entry);
        if (!step) {
            return std::unexpected(keyOf(document.collection, document.id) + QStringLiteral(": ") +
                                   step.error());
        }
        document.steps.append(std::move(*step));
    }
    return document;
}

/// The built-ins as they are under @p root, keyed "<collection>/<id>", or why one cannot be read.
QHash<QString, FlowPinnedDocument> readBuiltIns(const QString& root, QStringList* problems) {
    QHash<QString, FlowPinnedDocument> found;
    for (const FlowCollection collection : allCollections()) {
        const QDir directory(root + QStringLiteral("/") + collectionName(collection));
        const QStringList names =
            directory.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QString& name : names) {
            FlowPinnedDocument document;
            document.collection = collection;
            document.id = name.chopped(QStringLiteral(".json").size());
            const QString key = keyOf(collection, document.id);
            QFile file(directory.filePath(name));
            if (!file.open(QIODevice::ReadOnly) || file.size() > FlowBuiltinManifest::kMaxBytes) {
                problems->append(key + QStringLiteral(": the built-in file cannot be read"));
                continue;
            }
            const QByteArray bytes = file.readAll();
            const std::expected<QJsonObject, QString> parsed = FlowJson::parseObject(bytes);
            if (!parsed) {
                problems->append(key + QStringLiteral(": cannot be read: ") + parsed.error());
                continue;
            }
            document.sha256 = FlowBuiltinManifest::documentSha256(bytes);
            document.steps = FlowBuiltinManifest::commandSteps(collection, *parsed);
            found.insert(key, std::move(document));
        }
    }
    return found;
}

QString stepDifference(const FlowPinnedStep& pinned, const FlowPinnedStep& actual) {
    if (pinned.tool != actual.tool) {
        return QStringLiteral("its tool is %1, the manifest pins %2").arg(actual.tool, pinned.tool);
    }
    if (pinned.command_sha256 != actual.command_sha256) {
        return QStringLiteral("its command is not the one the manifest pins");
    }
    if (pinned.fills_inputs != actual.fills_inputs) {
        return QStringLiteral("fills_inputs differs from the manifest");
    }
    return {};
}

void compareSteps(const QString& key,
                  const FlowPinnedDocument& pinned,
                  const FlowPinnedDocument& actual,
                  QStringList* problems) {
    QHash<QString, FlowPinnedStep> pinned_steps;
    QStringList pinned_order;
    for (const FlowPinnedStep& step : pinned.steps) {
        pinned_steps.insert(step.node, step);
        pinned_order.append(step.node);
    }
    QStringList actual_order;
    for (const FlowPinnedStep& step : actual.steps) {
        actual_order.append(step.node);
        const auto it = pinned_steps.constFind(step.node);
        if (it == pinned_steps.constEnd()) {
            problems->append(QStringLiteral("%1 step %2: not pinned").arg(key, step.node));
        } else if (const QString why = stepDifference(*it, step); !why.isEmpty()) {
            problems->append(QStringLiteral("%1 step %2: %3").arg(key, step.node, why));
        }
    }
    for (const QString& node : pinned_order) {
        if (!actual_order.contains(node)) {
            problems->append(
                QStringLiteral("%1 step %2: pinned but runs no command").arg(key, node));
        }
    }
    if (problems->isEmpty() && pinned_order != actual_order) {
        problems->append(key + QStringLiteral(": the steps are not in the pinned order"));
    }
}

}  // namespace

std::expected<FlowBuiltinManifest, QString> FlowBuiltinManifest::load(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("the built-in manifest cannot be opened"));
    }
    if (file.size() > kMaxBytes) {
        return std::unexpected(QStringLiteral("the built-in manifest is too large"));
    }
    return parse(file.readAll());
}

const FlowBuiltinManifest* FlowBuiltinManifest::shipped() {
    static const std::optional<FlowBuiltinManifest> kShipped =
        [] -> std::optional<FlowBuiltinManifest> {
        std::expected<FlowBuiltinManifest, QString> loaded = load();
        if (!loaded) {
            return std::nullopt;
        }
        return std::move(*loaded);
    }();
    return kShipped ? &*kShipped : nullptr;
}

std::expected<FlowBuiltinManifest, QString> FlowBuiltinManifest::parse(const QByteArray& bytes) {
    const std::expected<QJsonObject, QString> parsed = FlowJson::parseObject(bytes);
    if (!parsed) {
        return std::unexpected(QStringLiteral("the built-in manifest is not JSON: ") +
                               parsed.error());
    }
    if (parsed->value(QStringLiteral("format")).toInt() != kFormat ||
        parsed->value(QStringLiteral("hash")).toString() != QStringLiteral("sha256") ||
        !parsed->value(QStringLiteral("documents")).isArray()) {
        return std::unexpected(
            QStringLiteral("the built-in manifest is not format 1 with "
                           "sha256 and a documents list"));
    }
    FlowBuiltinManifest manifest;
    manifest.m_bytes = bytes;
    QSet<QString> seen;
    for (const QJsonValue entry : parsed->value(QStringLiteral("documents")).toArray()) {
        std::expected<FlowPinnedDocument, QString> document = parseDocument(entry);
        if (!document) {
            return std::unexpected(QStringLiteral("the built-in manifest: ") + document.error());
        }
        const QString key = keyOf(document->collection, document->id);
        if (seen.contains(key)) {
            return std::unexpected(QStringLiteral("the built-in manifest pins %1 twice").arg(key));
        }
        seen.insert(key);
        manifest.m_documents.append(std::move(*document));
    }
    return manifest;
}

QString FlowBuiltinManifest::documentSha256(const QByteArray& file_bytes) {
    QByteArray normalized = file_bytes;
    normalized.replace("\r\n", "\n");
    return sha256Hex(normalized);
}

QString FlowBuiltinManifest::commandSha256(const QString& command) {
    return sha256Hex(command.toUtf8());
}

QVector<FlowPinnedStep> FlowBuiltinManifest::commandSteps(FlowCollection collection,
                                                          const QJsonObject& document) {
    QVector<FlowPinnedStep> steps;
    // A workflow's steps are its nodes; a part is itself one step, with no node id.
    QJsonObject part = document;
    part.insert(QStringLiteral("id"), QString());
    const QJsonArray nodes = collection == FlowCollection::Parts
                                 ? QJsonArray{part}
                                 : document.value(QStringLiteral("nodes")).toArray();
    for (const QJsonValue value : nodes) {
        const QJsonObject node = value.toObject();
        const QJsonObject action = node.value(QStringLiteral("action")).toObject();
        const QJsonValue command =
            action.value(QStringLiteral("args")).toObject().value(QStringLiteral("command"));
        if (!command.isString()) {
            continue;
        }
        const QString text = command.toString();
        steps.append({
            .node = node.value(QStringLiteral("id")).toString(),
            .tool = action.value(QStringLiteral("tool")).toString(),
            .command_sha256 = commandSha256(text),
            .fills_inputs = text.contains(QStringLiteral("${")),
        });
    }
    return steps;
}

QString FlowBuiltinManifest::sha256() const {
    return sha256Hex(m_bytes);
}

const FlowPinnedStep* FlowBuiltinManifest::findStep(FlowCollection collection,
                                                    const QString& id,
                                                    const QString& node) const {
    for (const FlowPinnedDocument& document : m_documents) {
        if (document.collection != collection || document.id != id) {
            continue;
        }
        for (const FlowPinnedStep& step : document.steps) {
            if (step.node == node) {
                return &step;
            }
        }
        return nullptr;
    }
    return nullptr;
}

std::optional<FlowCommandProvenance> FlowBuiltinManifest::provenanceFor(
    FlowCollection collection,
    const QString& id,
    const QString& node,
    const QString& command_text) const {
    const FlowPinnedStep* step = findStep(collection, id, node);
    // A step that fills ${inputs} never carries provenance, whatever text it runs.
    if (step == nullptr || step->fills_inputs) {
        return std::nullopt;
    }
    if (commandSha256(command_text) != step->command_sha256) {
        return std::nullopt;
    }
    return FlowCommandProvenance{
        .manifest_sha256 = sha256(),
        .command_sha256 = step->command_sha256,
    };
}

QStringList FlowBuiltinManifest::verify(const QString& built_in_root) const {
    QStringList problems;
    const QHash<QString, FlowPinnedDocument> actual = readBuiltIns(built_in_root, &problems);
    QSet<QString> pinned_keys;
    for (const FlowPinnedDocument& pinned : m_documents) {
        const QString key = keyOf(pinned.collection, pinned.id);
        pinned_keys.insert(key);
        const auto it = actual.constFind(key);
        if (it == actual.constEnd()) {
            problems.append(key + QStringLiteral(": pinned but not a built-in"));
            continue;
        }
        if (it->sha256 != pinned.sha256) {
            problems.append(key +
                            QStringLiteral(": the document is not the one the manifest pins"));
        }
        QStringList step_problems;
        compareSteps(key, pinned, *it, &step_problems);
        problems.append(step_problems);
    }
    QStringList unpinned;
    for (auto it = actual.constBegin(); it != actual.constEnd(); ++it) {
        if (!pinned_keys.contains(it.key())) {
            unpinned.append(it.key() + QStringLiteral(": a built-in the manifest does not pin"));
        }
    }
    unpinned.sort();
    problems.append(unpinned);
    return problems;
}

}  // namespace sak::flow
