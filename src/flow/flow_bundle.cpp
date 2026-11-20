// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_bundle.h"

#include "sak/flow/flow_document.h"
#include "sak/flow/flow_json.h"
#include "sak/flow/flow_schema.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>

namespace sak::flow {

namespace {

constexpr int kMaxRenameTries = 99;
/// The first numbered rename ("-imported-2"); the first try has no number.
constexpr int kFirstNumberedRename = 2;
QString kImportedSuffix() {
    return QStringLiteral("-imported");
}

QString sha256(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray payloadBytes(const QJsonObject& payload) {
    return FlowJson::canonical(payload, QStringLiteral("bundle"), {});
}

QStringList partsUsed(const QJsonObject& flow) {
    QStringList parts;
    for (const QJsonValue item : flow.value(QStringLiteral("nodes")).toArray()) {
        const QString part = item.toObject().value(QStringLiteral("part")).toString();
        if (!part.isEmpty() && !parts.contains(part)) {
            parts.append(part);
        }
    }
    return parts;
}

std::expected<QJsonObject, QString> readPayload(const QByteArray& bytes) {
    if (bytes.size() > FlowBundle::kMaxBytes) {
        return std::unexpected(
            QStringLiteral("the workflow file is larger than %1 bytes").arg(FlowBundle::kMaxBytes));
    }
    const std::expected<QJsonObject, QString> file = FlowJson::parseObject(bytes);
    if (!file) {
        return std::unexpected(QStringLiteral("the workflow file is not readable: ") +
                               file.error());
    }
    const QJsonObject manifest = file->value(QStringLiteral("manifest")).toObject();
    QJsonObject payload = file->value(QStringLiteral("payload")).toObject();
    if (manifest.value(QStringLiteral("format")).toString() != QLatin1String(FlowBundle::kFormat) ||
        manifest.value(QStringLiteral("version")).toInt() != FlowBundle::kVersion ||
        manifest.value(QStringLiteral("schema")).toInt() != FlowSchema::kVersion) {
        return std::unexpected(
            QStringLiteral("the file is not an S.A.K. workflow of a version this "
                           "S.A.K. reads"));
    }
    if (manifest.value(QStringLiteral("sha256")).toString() != sha256(payloadBytes(payload))) {
        return std::unexpected(
            QStringLiteral("the workflow file was changed after it was exported "
                           "(its checksum does not match)"));
    }
    return payload;
}

/// A free part id for an incoming part that differs from the one already there.
QString freePartId(const QString& id,
                   const FlowCatalog& catalog,
                   const QHash<QString, QJsonObject>& taken) {
    QString candidate = id + kImportedSuffix();
    for (int index = kFirstNumberedRename; index <= kMaxRenameTries; ++index) {
        if (!catalog.find(FlowCollection::Parts, candidate) && !taken.contains(candidate) &&
            FlowIds::valid(candidate, FlowCollection::Parts)) {
            return candidate;
        }
        candidate = id + kImportedSuffix() + QStringLiteral("-%1").arg(index);
    }
    return {};
}

std::expected<void, QString> placeParts(const QJsonArray& parts,
                                        const FlowCatalog& catalog,
                                        FlowBundleReview* review,
                                        QHash<QString, QString>* renames) {
    for (const QJsonValue item : parts) {
        const QString id = item.toObject().value(QStringLiteral("id")).toString();
        const QJsonObject doc = item.toObject().value(QStringLiteral("document")).toObject();
        if (const auto findings = FlowSchema::validate(FlowCollection::Parts, id, doc);
            !findings.isEmpty()) {
            return std::unexpected(QStringLiteral("the part %1 is not valid: %2: %3")
                                       .arg(id, findings.first().path, findings.first().message));
        }
        const std::optional<FlowCatalogEntry> existing = catalog.find(FlowCollection::Parts, id);
        if (!existing) {
            review->parts_added.append(id);
            review->parts.insert(id, doc);
        } else if (FlowSchema::canonicalBytes(FlowCollection::Parts, existing->document) ==
                   FlowSchema::canonicalBytes(FlowCollection::Parts, doc)) {
            review->parts_reused.append(id);
        } else {
            const QString renamed = freePartId(id, catalog, review->parts);
            if (renamed.isEmpty()) {
                return std::unexpected(
                    QStringLiteral("no free name for the incoming part %1").arg(id));
            }
            renames->insert(id, renamed);
            review->parts_renamed.append(id + QStringLiteral(" -> ") + renamed);
            review->parts.insert(renamed, doc);
        }
    }
    return {};
}

QJsonObject withPartsRenamed(QJsonObject flow, const QHash<QString, QString>& renames) {
    QJsonArray nodes;
    for (const QJsonValue item : flow.value(QStringLiteral("nodes")).toArray()) {
        QJsonObject node = item.toObject();
        const QString part = node.value(QStringLiteral("part")).toString();
        if (renames.contains(part)) {
            node.insert(QStringLiteral("part"), renames.value(part));
        }
        nodes.append(node);
    }
    flow.insert(QStringLiteral("nodes"), nodes);
    return flow;
}

/// The errors the check finds in every file an import would save: workflow @p flow_id and each
/// of @p parts, checked together with everything already in @p catalog. A part is checked here
/// as well as the workflow, because a part the catalog would refuse is otherwise found only
/// after the parts before it are saved.
std::expected<void, QString> lintImport(const QString& flow_id,
                                        const QJsonObject& flow,
                                        const QHash<QString, QJsonObject>& parts,
                                        const FlowCatalog& catalog,
                                        const FlowLintContext& context) {
    FlowLintInput input;
    input.flows = catalog.documents(FlowCollection::Flows);
    input.parts = catalog.documents(FlowCollection::Parts);
    input.flows.insert(flow_id, flow);
    // Each file the import saves, and how an error in it is named ("" for the workflow's own).
    QHash<QString, QString> saved_files;
    saved_files.insert(FlowSchema::fileOf(FlowCollection::Flows, flow_id), QString());
    for (auto it = parts.cbegin(); it != parts.cend(); ++it) {
        input.parts.insert(it.key(), it.value());
        saved_files.insert(FlowSchema::fileOf(FlowCollection::Parts, it.key()),
                           QStringLiteral("the part %1 ").arg(it.key()));
    }
    QStringList errors;
    for (const FlowLintFinding& finding : FlowLint::run(input, context).findings) {
        if (finding.level == QLatin1String(FlowLint::kError) &&
            saved_files.contains(finding.file)) {
            errors.append(QStringLiteral("[%1] %2%3: %4")
                              .arg(finding.rule,
                                   saved_files.value(finding.file),
                                   finding.path,
                                   finding.message));
        }
    }
    if (!errors.isEmpty()) {
        return std::unexpected(QStringLiteral("the workflow breaks S.A.K.'s rules: ") +
                               errors.join(QStringLiteral("; ")));
    }
    return {};
}

/// The workflow as an import saves it: its origin says which file it came from, and it is
/// nobody's copy here.
QJsonObject importedFlow(QJsonObject flow, const QString& file_name) {
    QString origin = QStringLiteral("Imported from %1.").arg(file_name);
    const QString earlier = flow.value(QStringLiteral("origin")).toString();
    if (!earlier.isEmpty()) {
        origin += u' ' + earlier;
    }
    flow.insert(QStringLiteral("origin"), origin.left(FlowLimits::kOrigin));
    flow.remove(QStringLiteral("copiedFrom"));
    return flow;
}

/// A part an import saved, and the revision it saved, so taking it out again removes only that.
struct SavedPart {
    QString id;
    QString rev;
};

/// @p failure, after the parts in @p saved are taken out again so a failed import leaves nothing
/// behind. The store removes nothing without a reason: each goes to the workflow trash with the
/// reason given here, and the message says so. A part that cannot be taken out is named, with
/// why, so nothing is left behind silently.
QString undoSavedParts(const QVector<SavedPart>& saved,
                       const QString& file_name,
                       FlowCatalog* catalog,
                       const QString& failure) {
    if (saved.isEmpty()) {
        return failure;
    }
    FlowChangeNote note;
    note.by = QStringLiteral("import");
    note.reason =
        QStringLiteral("the import from %1 failed, so the part it saved is taken out again")
            .arg(file_name);
    QStringList removed;
    QStringList left;
    for (qsizetype index = saved.size() - 1; index >= 0; --index) {
        const SavedPart& part = saved.at(index);
        const auto gone = catalog->remove(FlowCollection::Parts, part.id, note, FlowBase{part.rev});
        if (gone) {
            removed.prepend(part.id);
        } else {
            left.prepend(QStringLiteral("%1 (%2)").arg(part.id, gone.error().message));
        }
    }
    QString message = failure;
    if (!removed.isEmpty()) {
        message += QStringLiteral(
                       "; the parts this import had saved (%1) were moved to the workflow trash "
                       "again, with the reason \"%2\"")
                       .arg(removed.join(QStringLiteral(", ")), note.reason);
    }
    if (!left.isEmpty()) {
        message += QStringLiteral(
                       "; these parts this import saved could not be taken out and are "
                       "still there: %1")
                       .arg(left.join(QStringLiteral("; ")));
    }
    return message;
}

void listCommands(FlowBundleReview* review, const FlowLintContext& context) {
    const FlowDoc doc = FlowDoc::fromJson(review->flow_id, review->flow, review->parts);
    for (const FlowNode& node : doc.nodes) {
        if (!node.action) {
            continue;
        }
        const QString policy = context.classifier
                                   ? context.classifier(*node.action)
                                   : FlowLint::defaultRisk(*node.action, context.action_lookup);
        review->commands.append({
            .node_id = node.id,
            .title = node.title,
            .tool = node.action->tool,
            .operation = node.action->operation,
            .command = node.action->commandText(),
            .risk = node.risk,
            .policy_class = policy,
        });
    }
}

}  // namespace

std::expected<QByteArray, QString> FlowBundle::exportFlow(const FlowCatalog& catalog,
                                                          const QString& flow_id) {
    const std::optional<FlowCatalogEntry> flow = catalog.find(FlowCollection::Flows, flow_id);
    if (!flow) {
        return std::unexpected(
            QStringLiteral("there is no workflow \"%1\" to export").arg(flow_id));
    }
    QJsonArray parts;
    for (const QString& part_id : partsUsed(flow->document)) {
        const std::optional<FlowCatalogEntry> part = catalog.find(FlowCollection::Parts, part_id);
        if (!part) {
            return std::unexpected(
                QStringLiteral("the workflow uses the part %1, which is missing").arg(part_id));
        }
        parts.append(QJsonObject{
            {QStringLiteral("id"), part_id},
            {QStringLiteral("document"), part->document},
        });
    }
    const QJsonObject entry{
        {QStringLiteral("id"), flow_id},
        {QStringLiteral("document"), flow->document},
    };
    const QJsonObject payload{
        {QStringLiteral("flow"), entry},
        {QStringLiteral("parts"), parts},
    };
    const QDateTime time = QDateTime::currentDateTime();
    const QString created = time.toOffsetFromUtc(time.offsetFromUtc()).toString(Qt::ISODate);
    const QJsonObject manifest{
        {QStringLiteral("format"), QString::fromLatin1(kFormat)},
        {QStringLiteral("version"), kVersion},
        {QStringLiteral("schema"), FlowSchema::kVersion},
        {QStringLiteral("created"), created},
        {QStringLiteral("sha256"), sha256(payloadBytes(payload))},
    };
    const QJsonObject bundle{
        {QStringLiteral("manifest"), manifest},
        {QStringLiteral("payload"), payload},
    };
    return FlowJson::canonical(bundle, QStringLiteral("bundle"), {});
}

std::expected<FlowBundleReview, QString> FlowBundle::review(const QByteArray& bytes,
                                                            const FlowCatalog& catalog,
                                                            const FlowLintContext& context) {
    const std::expected<QJsonObject, QString> payload = readPayload(bytes);
    if (!payload) {
        return std::unexpected(payload.error());
    }
    FlowBundleReview review;
    const QJsonObject flow = payload->value(QStringLiteral("flow")).toObject();
    review.flow_id = flow.value(QStringLiteral("id")).toString();
    if (const QString why = FlowIds::problem(review.flow_id, FlowCollection::Flows);
        !why.isEmpty()) {
        return std::unexpected(QStringLiteral("the workflow's id is not valid: ") + why);
    }
    QHash<QString, QString> renames;
    if (auto placed = placeParts(
            payload->value(QStringLiteral("parts")).toArray(), catalog, &review, &renames);
        !placed) {
        return std::unexpected(placed.error());
    }
    review.flow = withPartsRenamed(flow.value(QStringLiteral("document")).toObject(), renames);
    review.flow_name = review.flow.value(QStringLiteral("name")).toString();
    review.id_taken = catalog.find(FlowCollection::Flows, review.flow_id).has_value();
    if (auto linted = lintImport(review.flow_id, review.flow, review.parts, catalog, context);
        !linted) {
        return std::unexpected(linted.error());
    }
    for (const QString& reused : std::as_const(review.parts_reused)) {
        if (const std::optional<FlowCatalogEntry> part = catalog.find(FlowCollection::Parts,
                                                                      reused)) {
            review.parts.insert(reused, part->document);
        }
    }
    listCommands(&review, context);
    for (const QString& reused : std::as_const(review.parts_reused)) {
        review.parts.remove(reused);  // already there: nothing to save
    }
    return review;
}

std::expected<void, QString> FlowBundle::apply(const FlowBundleReview& review,
                                               const QString& new_id,
                                               const QString& file_name,
                                               FlowCatalog* catalog) {
    if (catalog->find(FlowCollection::Flows, new_id)) {
        return std::unexpected(
            QStringLiteral("\"%1\" is already taken; import it under another id").arg(new_id));
    }
    // Everything is checked before anything is saved, against the policy the catalog saves
    // with, so a workflow or part the catalog would refuse never leaves the others saved.
    const QJsonObject flow = importedFlow(review.flow, file_name);
    if (auto linted = lintImport(new_id, flow, review.parts, *catalog, catalog->lintContext());
        !linted) {
        return std::unexpected(linted.error());
    }
    FlowChangeNote note;
    note.by = QStringLiteral("import");
    note.reason = QStringLiteral("imported from %1").arg(file_name);
    const FlowBase fresh{QString::fromLatin1(FlowBase::kNew)};
    QVector<SavedPart> saved;
    for (auto it = review.parts.cbegin(); it != review.parts.cend(); ++it) {
        auto wrote = catalog->write(FlowCollection::Parts, it.key(), it.value(), note, fresh);
        if (!wrote) {
            return std::unexpected(undoSavedParts(saved,
                                                  file_name,
                                                  catalog,
                                                  QStringLiteral("the part %1 was not saved: %2")
                                                      .arg(it.key(), wrote.error().message)));
        }
        SavedPart part;
        part.id = it.key();
        part.rev = wrote->rev;
        saved.append(part);
    }
    if (auto wrote = catalog->write(FlowCollection::Flows, new_id, flow, note, fresh); !wrote) {
        // Still possible after the check: the store refuses (a file of that name it cannot
        // read, a disk error) or another writer got there first.
        return std::unexpected(undoSavedParts(saved, file_name, catalog, wrote.error().message));
    }
    return {};
}

}  // namespace sak::flow
