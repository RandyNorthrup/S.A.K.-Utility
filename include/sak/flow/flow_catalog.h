// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_catalog.h
/// @brief Every workflow and part the technician can use: the built-ins compiled into the
/// program (read-only) merged with the technician's own from the store.
///
/// A built-in is never replaced: saving or deleting one is refused, and a user file with a
/// built-in's id is reported and left unused instead of silently taking its place. Duplicate
/// makes an editable copy that remembers where it came from (copiedFrom).

#include "sak/flow/flow_ids.h"
#include "sak/flow/flow_lint.h"
#include "sak/flow/flow_schema.h"
#include "sak/flow/flow_store.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QVector>

#include <expected>
#include <optional>
#include <utility>

namespace sak::flow {

struct FlowCatalogEntry {
    FlowCollection collection{FlowCollection::Flows};
    QString id;
    QJsonObject document;
    QString rev;
    bool built_in{false};
};

class FlowCatalog {
public:
    /// Where the program's built-in workflows and parts are compiled in.
    static constexpr const char* kBuiltInRoot = ":/flows/store";
    /// Largest built-in file read, in bytes.
    static constexpr qint64 kMaxBuiltInBytes = qint64{1024} * 1024;

    /// @p store may be null: then only the built-ins are listed and every write is refused.
    FlowCatalog(QString built_in_root, FlowStore* store);

    /// Read the built-ins and the store again.
    void reload();
    /// Read from and write to @p store from now on (a store made by the first change), then
    /// read everything again.
    void attachStore(FlowStore* store);

    /// The policy every save is checked against (validate on save): a document whose own file
    /// has a lint error is refused, so a workflow that could never pass S.A.K.'s policy is never
    /// stored.
    void setLintContext(FlowLintContext context) { m_lint_context = std::move(context); }
    /// The policy every save is checked against (setLintContext), so a caller saving several
    /// documents can check them all before saving the first.
    [[nodiscard]] const FlowLintContext& lintContext() const { return m_lint_context; }
    /// Lint everything in the catalog with its context.
    [[nodiscard]] FlowLintReport lint() const;

    /// Files that could not be read, and user files that clash with a built-in.
    [[nodiscard]] const QVector<FlowFinding>& errors() const { return m_errors; }
    [[nodiscard]] std::optional<FlowCatalogEntry> find(FlowCollection collection,
                                                       const QString& id) const;
    /// Every entry of @p collection, sorted by id.
    [[nodiscard]] QList<FlowCatalogEntry> entries(FlowCollection collection) const;
    /// id -> document, for part resolution and the linter.
    [[nodiscard]] QHash<QString, QJsonObject> documents(FlowCollection collection) const;
    [[nodiscard]] bool isBuiltIn(FlowCollection collection, const QString& id) const;
    /// True when this catalog's built-ins are the ones compiled into the program (kBuiltInRoot),
    /// not a folder on disk.
    [[nodiscard]] bool builtInsAreCompiledIn() const {
        return m_built_in_root == QLatin1StringView(kBuiltInRoot);
    }

    /// Save a technician's document. A built-in's id is refused.
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> write(FlowCollection collection,
                                                                       const QString& id,
                                                                       const QJsonObject& document,
                                                                       const FlowChangeNote& note,
                                                                       const FlowBase& base = {});
    /// Delete a technician's document. A built-in is refused.
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> remove(FlowCollection collection,
                                                                        const QString& id,
                                                                        const FlowChangeNote& note,
                                                                        const FlowBase& base = {});
    /// An editable copy of @p source_id saved as @p new_id: a workflow's copy names its source in
    /// copiedFrom and is called "<name> (copy)".
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> duplicate(
        FlowCollection collection,
        const QString& source_id,
        const QString& new_id,
        const FlowChangeNote& note);

    /// The built-ins under @p root (store/flows and store/parts layout), with a finding for each
    /// file that cannot be read.
    [[nodiscard]] static FlowStoreContents loadBuiltIns(const QString& root);

private:
    [[nodiscard]] std::optional<FlowStoreError> refuseBuiltIn(FlowCollection collection,
                                                              const QString& id) const;
    [[nodiscard]] std::optional<FlowStoreError> refuseLintErrors(FlowCollection collection,
                                                                 const QString& id,
                                                                 const QJsonObject& document) const;
    [[nodiscard]] QHash<QString, FlowCatalogEntry>& table(FlowCollection collection);
    [[nodiscard]] const QHash<QString, FlowCatalogEntry>& table(FlowCollection collection) const;

    QString m_built_in_root;
    FlowStore* m_store{nullptr};
    QHash<QString, FlowCatalogEntry> m_flows;
    QHash<QString, FlowCatalogEntry> m_parts;
    QVector<FlowFinding> m_errors;
    FlowLintContext m_lint_context;
};

}  // namespace sak::flow
