// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_catalog.h"

#include "sak/flow/flow_json.h"

#include <QDir>
#include <QFile>

#include <algorithm>
#include <utility>

namespace sak::flow {

namespace {

QString kJsonPattern() {
    return QStringLiteral("*.json");
}
QString kCopySuffix() {
    return QStringLiteral(" (copy)");
}

FlowStoreError catalogError(FlowStoreErrorCode code, const QString& message) {
    FlowStoreError error;
    error.code = code;
    error.message = message;
    return error;
}

void loadBuiltInCollection(const QString& folder,
                           FlowCollection collection,
                           QHash<QString, FlowStoredDoc>* target,
                           QVector<FlowFinding>* errors) {
    const QDir directory(folder);
    const QStringList names = directory.entryList({kJsonPattern()}, QDir::Files, QDir::Name);
    for (const QString& name : names) {
        const QString id = name.chopped(QStringLiteral(".json").size());
        const QString where = FlowSchema::fileOf(collection, id);
        if (const QString why = FlowIds::problem(id, collection); !why.isEmpty()) {
            errors->append({.file = where, .path = QStringLiteral("(file name)"), .message = why});
            continue;
        }
        QFile file(directory.filePath(name));
        if (!file.open(QIODevice::ReadOnly) || file.size() > FlowCatalog::kMaxBuiltInBytes) {
            errors->append({
                .file = where,
                .path = QStringLiteral("(document)"),
                .message = QStringLiteral("the built-in file cannot be read"),
            });
            continue;
        }
        const std::expected<QJsonObject, QString> parsed = FlowJson::parseObject(file.readAll());
        if (!parsed) {
            errors->append({
                .file = where,
                .path = QStringLiteral("(document)"),
                .message = QStringLiteral("cannot be read: ") + parsed.error(),
            });
            continue;
        }
        target->insert(id, {.document = *parsed, .rev = FlowSchema::revision(collection, *parsed)});
    }
}

}  // namespace

FlowCatalog::FlowCatalog(QString built_in_root, FlowStore* store)
    : m_built_in_root(std::move(built_in_root)), m_store(store) {
    reload();
}

FlowStoreContents FlowCatalog::loadBuiltIns(const QString& root) {
    FlowStoreContents contents;
    for (const FlowCollection collection : allCollections()) {
        loadBuiltInCollection(root + QStringLiteral("/") + collectionName(collection),
                              collection,
                              collection == FlowCollection::Flows ? &contents.flows
                                                                  : &contents.parts,
                              &contents.errors);
    }
    return contents;
}

void FlowCatalog::attachStore(FlowStore* store) {
    m_store = store;
    reload();
}

void FlowCatalog::reload() {
    m_flows.clear();
    m_parts.clear();
    const FlowStoreContents built_in = loadBuiltIns(m_built_in_root);
    m_errors = built_in.errors;
    const FlowStoreContents user = m_store != nullptr ? m_store->loadAll() : FlowStoreContents{};
    m_errors += user.errors;
    for (const FlowCollection collection : allCollections()) {
        QHash<QString, FlowCatalogEntry>& entries = table(collection);
        for (auto it = built_in.of(collection).cbegin(); it != built_in.of(collection).cend();
             ++it) {
            entries.insert(it.key(),
                           {
                               .collection = collection,
                               .id = it.key(),
                               .document = it.value().document,
                               .rev = it.value().rev,
                               .built_in = true,
                           });
        }
        for (auto it = user.of(collection).cbegin(); it != user.of(collection).cend(); ++it) {
            if (entries.contains(it.key())) {
                m_errors.append({
                    .file = FlowSchema::fileOf(collection, it.key()),
                    .path = QStringLiteral("(file name)"),
                    .message = QStringLiteral("a built-in already has the id \"%1\", so this copy "
                                              "is not used; rename it")
                                   .arg(it.key()),
                });
                continue;
            }
            entries.insert(it.key(),
                           {
                               .collection = collection,
                               .id = it.key(),
                               .document = it.value().document,
                               .rev = it.value().rev,
                               .built_in = false,
                           });
        }
    }
}

QHash<QString, FlowCatalogEntry>& FlowCatalog::table(FlowCollection collection) {
    return collection == FlowCollection::Flows ? m_flows : m_parts;
}

const QHash<QString, FlowCatalogEntry>& FlowCatalog::table(FlowCollection collection) const {
    return collection == FlowCollection::Flows ? m_flows : m_parts;
}

std::optional<FlowCatalogEntry> FlowCatalog::find(FlowCollection collection,
                                                  const QString& id) const {
    const auto it = table(collection).constFind(id);
    if (it == table(collection).cend()) {
        return std::nullopt;
    }
    return it.value();
}

QList<FlowCatalogEntry> FlowCatalog::entries(FlowCollection collection) const {
    QList<FlowCatalogEntry> out = table(collection).values();
    std::ranges::sort(out, [](const FlowCatalogEntry& left, const FlowCatalogEntry& right) {
        return left.id < right.id;
    });
    return out;
}

QHash<QString, QJsonObject> FlowCatalog::documents(FlowCollection collection) const {
    QHash<QString, QJsonObject> out;
    for (auto it = table(collection).cbegin(); it != table(collection).cend(); ++it) {
        out.insert(it.key(), it.value().document);
    }
    return out;
}

bool FlowCatalog::isBuiltIn(FlowCollection collection, const QString& id) const {
    const auto it = table(collection).constFind(id);
    return it != table(collection).cend() && it.value().built_in;
}

std::optional<FlowStoreError> FlowCatalog::refuseBuiltIn(FlowCollection collection,
                                                         const QString& id) const {
    if (isBuiltIn(collection, id)) {
        return catalogError(FlowStoreErrorCode::BuiltInReadOnly,
                            QStringLiteral("\"%1\" is built into S.A.K. and cannot be changed; "
                                           "duplicate it to make your own copy")
                                .arg(id));
    }
    if (m_store == nullptr) {
        return catalogError(FlowStoreErrorCode::Io,
                            QStringLiteral("there is no workflow folder to save into"));
    }
    return std::nullopt;
}

FlowLintReport FlowCatalog::lint() const {
    const FlowLintInput input{
        .flows = documents(FlowCollection::Flows),
        .parts = documents(FlowCollection::Parts),
        .read_errors = m_errors,
    };
    return FlowLint::run(input, m_lint_context);
}

std::optional<FlowStoreError> FlowCatalog::refuseLintErrors(FlowCollection collection,
                                                            const QString& id,
                                                            const QJsonObject& document) const {
    FlowLintInput input{
        .flows = documents(FlowCollection::Flows),
        .parts = documents(FlowCollection::Parts),
        .read_errors = {},
    };
    (collection == FlowCollection::Flows ? input.flows : input.parts).insert(id, document);
    const FlowLintReport report = FlowLint::run(input, m_lint_context);
    const QString file = FlowSchema::fileOf(collection, id);
    QVector<FlowFinding> errors;
    for (const FlowLintFinding& finding : report.forFile(file)) {
        if (finding.level == QLatin1String(FlowLint::kError)) {
            errors.append({
                .file = file,
                .path = finding.path,
                .message = QStringLiteral("[%1] %2").arg(finding.rule, finding.message),
            });
        }
    }
    if (errors.isEmpty()) {
        return std::nullopt;
    }
    FlowStoreError error = catalogError(FlowStoreErrorCode::Invalid,
                                        QStringLiteral("the workflow breaks S.A.K.'s rules: %1: %2")
                                            .arg(errors.first().path, errors.first().message));
    error.findings = errors;
    return error;
}

std::expected<FlowWriteResult, FlowStoreError> FlowCatalog::write(FlowCollection collection,
                                                                  const QString& id,
                                                                  const QJsonObject& document,
                                                                  const FlowChangeNote& note,
                                                                  const FlowBase& base) {
    if (auto refused = refuseBuiltIn(collection, id)) {
        return std::unexpected(*refused);
    }
    if (auto refused = refuseLintErrors(collection, id, document)) {
        return std::unexpected(*refused);
    }
    auto result = m_store->write(collection, id, document, note, base);
    if (result) {
        reload();
    }
    return result;
}

std::expected<FlowWriteResult, FlowStoreError> FlowCatalog::remove(FlowCollection collection,
                                                                   const QString& id,
                                                                   const FlowChangeNote& note,
                                                                   const FlowBase& base) {
    if (auto refused = refuseBuiltIn(collection, id)) {
        return std::unexpected(*refused);
    }
    auto result = m_store->remove(collection, id, note, base);
    if (result) {
        reload();
    }
    return result;
}

std::expected<FlowWriteResult, FlowStoreError> FlowCatalog::duplicate(FlowCollection collection,
                                                                      const QString& source_id,
                                                                      const QString& new_id,
                                                                      const FlowChangeNote& note) {
    const std::optional<FlowCatalogEntry> source = find(collection, source_id);
    if (!source) {
        return std::unexpected(
            catalogError(FlowStoreErrorCode::NotFound,
                         QStringLiteral("there is no \"%1\" to duplicate").arg(source_id)));
    }
    if (find(collection, new_id)) {
        return std::unexpected(catalogError(
            FlowStoreErrorCode::IdClash,
            QStringLiteral("\"%1\" is already taken; pick another id for the copy").arg(new_id)));
    }
    QJsonObject copy = source->document;
    if (collection == FlowCollection::Flows) {
        copy.insert(QStringLiteral("copiedFrom"), source_id);
        const QString name = copy.value(QStringLiteral("name")).toString();
        copy.insert(QStringLiteral("name"),
                    name.left(FlowLimits::kName - kCopySuffix().size()).trimmed() + kCopySuffix());
    }
    return write(collection, new_id, copy, note, FlowBase{QString::fromLatin1(FlowBase::kNew)});
}

}  // namespace sak::flow
