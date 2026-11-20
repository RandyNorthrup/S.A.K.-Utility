// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// Converting the technician's own workflows from the old format into the store
// (flow_legacy_migration.h), and FlowLibrary::convertLegacyWorkflows, which runs it.

#include "sak/flow/flow_legacy_migration.h"

#include "sak/app_paths.h"
#include "sak/flow/flow_file_io.h"
#include "sak/flow/flow_history.h"
#include "sak/flow/flow_ids.h"
#include "sak/flow/flow_legacy_converter.h"
#include "sak/flow/flow_legacy_reader.h"
#include "sak/flow/flow_library.h"
#include "sak/flow/flow_schema.h"
#include "sak/no_follow_fs.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>

#include <expected>
#include <functional>
#include <optional>
#include <utility>

namespace sak::flow {

namespace {

/// The report's own format version.
constexpr int kReportSchema = 1;

QString kJsonSuffix() {
    return QStringLiteral(".json");
}

/// What the check finds in a document saved as an id, as FlowLibrary::check gives it.
using FlowCheck =
    std::function<QVector<FlowLintFinding>(const QString& id, const QJsonObject& document)>;

/// The error findings of @p findings, joined.
QString errorsOf(const QVector<FlowLintFinding>& findings) {
    QStringList errors;
    for (const FlowLintFinding& finding : findings) {
        if (finding.level == QLatin1String(FlowLint::kError)) {
            errors.append(finding.message);
        }
    }
    return errors.join(QStringLiteral("; "));
}

/// @p name when it is free in @p folder, otherwise the first free "<stem>-<n>.json"; empty when
/// there is none. A file moved there earlier is never replaced.
QString freeName(const no_follow::HeldDirectory& folder, const QString& name) {
    const QString stem = name.endsWith(kJsonSuffix(), Qt::CaseInsensitive)
                             ? name.chopped(kJsonSuffix().size())
                             : name;
    for (int number = 1; number <= FlowLegacyMigration::kMaxNameTries; ++number) {
        const QString candidate =
            number == 1
                ? name
                : QStringLiteral("%1-%2%3").arg(stem, QString::number(number), kJsonSuffix());
        if (no_follow::entryKind(folder.filePath(candidate)) == no_follow::EntryKind::Missing) {
            return candidate;
        }
    }
    return {};
}

/// One old file read and converted.
struct Candidate {
    QString file;
    QString legacy_id;
    QString title;
    FlowConversion conversion;
};

/// Converts the files of one old folder into the catalog's store, one at a time.
class Migrator {
public:
    /// Every pointer must outlive the migrator.
    Migrator(FlowCatalog* catalog,
             FlowCheck check,
             const no_follow::HeldDirectory* legacy,
             const no_follow::HeldDirectory* store_root,
             FlowLegacyMigration* out)
        : m_catalog(catalog)
        , m_check(std::move(check))
        , m_legacy(legacy)
        , m_store_root(store_root)
        , m_out(out) {}

    void convertFile(const QString& name) {
        std::expected<Candidate, FlowLegacyNotConverted> found = candidate(name);
        if (!found) {
            m_out->not_converted.append(found.error());
            return;
        }
        // A crash between the save and the move leaves both: the file is moved, nothing saved
        // twice.
        if (savedBefore(*found)) {
            finish(*found, QStringLiteral("an earlier start saved it"));
            return;
        }
        if (const QString why = refusal(*found); !why.isEmpty()) {
            notConverted(*found, why);
            return;
        }
        const FlowChangeNote note{
            .by = QString::fromLatin1(FlowLegacyMigration::kChangedBy),
            .reason = QStringLiteral("converted from the old workflow file %1 (\"%2\")")
                          .arg(name, found->legacy_id),
        };
        auto wrote = m_catalog->write(FlowCollection::Flows,
                                      found->conversion.id,
                                      found->conversion.flow,
                                      note,
                                      FlowBase{QString::fromLatin1(FlowBase::kNew)});
        if (!wrote) {
            notConverted(*found,
                         QStringLiteral("it could not be saved: %1").arg(wrote.error().message));
            return;
        }
        finish(*found, {});
    }

private:
    [[nodiscard]] std::expected<Candidate, FlowLegacyNotConverted> candidate(
        const QString& name) const {
        const FlowFileRead read = readFlowFile(*m_legacy, name, FlowLegacyMigration::kMaxFileBytes);
        if (read.status != FlowReadStatus::Ok) {
            return std::unexpected(FlowLegacyNotConverted{
                .legacy_id = {},
                .title = {},
                .reason = QStringLiteral("it cannot be read: %1").arg(read.error),
                .file = name,
            });
        }
        const std::expected<LegacyWorkflow, QString> legacy = FlowLegacyReader::read(read.bytes);
        if (!legacy) {
            return std::unexpected(FlowLegacyNotConverted{
                .legacy_id = {},
                .title = {},
                .reason = legacy.error(),
                .file = name,
            });
        }
        return Candidate{
            .file = name,
            .legacy_id = legacy->id,
            .title = legacy->title,
            .conversion = FlowLegacyConverter::convert(*legacy),
        };
    }

    /// Whether the technician's store already holds exactly this conversion.
    [[nodiscard]] bool savedBefore(const Candidate& found) const {
        const std::optional<FlowCatalogEntry> entry = m_catalog->find(FlowCollection::Flows,
                                                                      found.conversion.id);
        return entry && !entry->built_in &&
               FlowSchema::canonicalBytes(FlowCollection::Flows, entry->document) ==
                   FlowSchema::canonicalBytes(FlowCollection::Flows, found.conversion.flow);
    }

    /// Why @p found is not saved, or empty: an id no workflow can have, a built-in's id, another
    /// workflow's id, or an error the check finds.
    [[nodiscard]] QString refusal(const Candidate& found) const {
        const QString& id = found.conversion.id;
        if (const QString why = FlowIds::problem(id, FlowCollection::Flows); !why.isEmpty()) {
            return QStringLiteral("its id would be \"%1\", which a workflow cannot have: %2")
                .arg(id, why);
        }
        if (m_catalog->isBuiltIn(FlowCollection::Flows, id)) {
            return QStringLiteral(
                       "the built-in workflow \"%1\" replaces it (the old built-ins are "
                       "not converted again)")
                .arg(id);
        }
        if (m_catalog->find(FlowCollection::Flows, id)) {
            return QStringLiteral(
                       "a workflow with the id \"%1\" is already in the Workflows tab, "
                       "and a conversion never replaces one")
                .arg(id);
        }
        if (const QString errors = errorsOf(m_check(id, found.conversion.flow));
            !errors.isEmpty()) {
            return QStringLiteral("the check found: %1").arg(errors);
        }
        return {};
    }

    void notConverted(const Candidate& found, const QString& reason) {
        m_out->not_converted.append(FlowLegacyNotConverted{
            .legacy_id = found.legacy_id,
            .title = found.title,
            .reason = reason,
            .file = found.file,
        });
    }

    /// Record @p found as converted and move its old file into legacy/.
    void finish(const Candidate& found, QString note) {
        FlowLegacyConverted done{
            .legacy_id = found.legacy_id,
            .title = found.title,
            .flow_id = found.conversion.id,
            .file = found.file,
            .moved_to = {},
            .note = std::move(note),
        };
        const std::expected<QString, QString> moved = moveToLegacy(found.file);
        if (moved) {
            done.moved_to = *moved;
        } else {
            done.note = QStringLiteral(
                            "its old file could not be moved, so it stays where it was "
                            "(the next start moves it): %1")
                            .arg(moved.error());
        }
        m_out->converted.append(done);
    }

    /// Move the old file @p name into the store's legacy/ folder, without following a link.
    /// Returns where it went, relative to the store's folder.
    [[nodiscard]] std::expected<QString, QString> moveToLegacy(const QString& name) const {
        const QString folder_name = QString::fromLatin1(FlowLegacyMigration::kLegacyFolder);
        const std::expected<no_follow::HeldDirectory, QString> folder =
            m_store_root->child(folder_name, true);
        if (!folder) {
            return std::unexpected(folder.error());
        }
        const QString target = freeName(*folder, name);
        if (target.isEmpty()) {
            return std::unexpected(QStringLiteral("%1 has no free name left for %2")
                                       .arg(QDir::toNativeSeparators(folder->path()), name));
        }
        const std::expected<void, QString> moved = no_follow::moveInto(
            m_legacy->filePath(name), *folder, target, no_follow::Publish::NoReplace);
        if (!moved) {
            return std::unexpected(moved.error());
        }
        return folder_name + u'/' + target;
    }

    FlowCatalog* m_catalog{nullptr};
    FlowCheck m_check;
    const no_follow::HeldDirectory* m_legacy{nullptr};
    const no_follow::HeldDirectory* m_store_root{nullptr};
    FlowLegacyMigration* m_out{nullptr};
};

QJsonObject convertedJson(const FlowLegacyConverted& item) {
    return QJsonObject{
        {QStringLiteral("id"), item.legacy_id},
        {QStringLiteral("title"), item.title},
        {QStringLiteral("workflow"), item.flow_id},
        {QStringLiteral("file"), item.file},
        {QStringLiteral("moved_to"), item.moved_to},
        {QStringLiteral("note"), item.note},
    };
}

QJsonObject notConvertedJson(const FlowLegacyNotConverted& item) {
    return QJsonObject{
        {QStringLiteral("id"), item.legacy_id},
        {QStringLiteral("title"), item.title},
        {QStringLiteral("reason"), item.reason},
        {QStringLiteral("file"), item.file},
    };
}

}  // namespace

QJsonObject FlowLegacyMigration::report(const QString& when, const QString& from) const {
    QJsonArray done;
    for (const FlowLegacyConverted& item : converted) {
        done.append(convertedJson(item));
    }
    QJsonArray kept;
    for (const FlowLegacyNotConverted& item : not_converted) {
        kept.append(notConvertedJson(item));
    }
    return QJsonObject{
        {QStringLiteral("schema"), kReportSchema},
        {QStringLiteral("at"), when},
        {QStringLiteral("from"), from},
        {QStringLiteral("converted"), done},
        {QStringLiteral("not_converted"), kept},
    };
}

QStringList FlowLegacyMigration::notes() const {
    QStringList out;
    if (!error.isEmpty()) {
        out.append(QStringLiteral("Old workflows were not converted: %1").arg(error));
    }
    for (const FlowLegacyConverted& item : converted) {
        QString line = QStringLiteral(
                           "Converted the old workflow \"%1\" (%2) into the Workflows "
                           "tab as %3")
                           .arg(item.title, item.file, item.flow_id);
        if (!item.note.isEmpty()) {
            line += QStringLiteral("; ") + item.note;
        }
        out.append(line);
    }
    for (const FlowLegacyNotConverted& item : not_converted) {
        out.append(QStringLiteral("Did not convert the old workflow file %1: %2. It is kept where "
                                  "it was.")
                       .arg(item.file, item.reason));
    }
    if (!report_path.isEmpty() && !not_converted.isEmpty()) {
        out.append(QStringLiteral("The old workflows that were not converted are listed in %1")
                       .arg(QDir::toNativeSeparators(report_path)));
    }
    if (!report_error.isEmpty()) {
        out.append(
            QStringLiteral("The conversion report could not be written: %1").arg(report_error));
    }
    return out;
}

// ======================================================================
// FlowLibrary: the first open converts the old engine's workflows
// ======================================================================

void FlowLibrary::convertLegacyWorkflows(const QString& legacy_folder) {
    m_legacy_conversion = {};
    // Nothing there: the old engine never kept a workflow, and nothing is created.
    if (legacy_folder.isEmpty() ||
        no_follow::entryKind(legacy_folder) == no_follow::EntryKind::Missing) {
        return;
    }
    const QString shown = QDir::toNativeSeparators(legacy_folder);
    const std::expected<no_follow::HeldDirectory, QString> legacy =
        app_paths::holdFolder(legacy_folder, false);
    if (!legacy) {
        m_legacy_conversion.error =
            QStringLiteral("%1 cannot be opened: %2").arg(shown, legacy.error());
        return;
    }
    const std::expected<QList<FlowFileEntry>, QString> files =
        listFlowFiles(*legacy, kJsonSuffix(), FlowLegacyMigration::kMaxFiles);
    if (!files) {
        m_legacy_conversion.error =
            QStringLiteral("%1 cannot be read: %2").arg(shown, files.error());
        return;
    }
    if (files->isEmpty()) {
        return;
    }
    if (const std::optional<QString> failed = openStoreForWrite()) {
        m_legacy_conversion.error =
            QStringLiteral("there is no workflow folder to save them in: %1").arg(*failed);
        return;
    }
    Migrator migrator(
        m_catalog.get(),
        [this](const QString& id, const QJsonObject& document) { return check(id, document); },
        &*legacy,
        &m_store->rootFolder(),
        &m_legacy_conversion);
    for (const FlowFileEntry& file : *files) {
        migrator.convertFile(file.name);
    }
    relint();
    const QString report_name = QString::fromLatin1(FlowLegacyMigration::kReportName);
    const QByteArray report =
        QJsonDocument(m_legacy_conversion.report(FlowHistory::nowIso(), shown)).toJson();
    const std::expected<void, QString> wrote =
        writeFlowFile(m_store->rootFolder(), report_name, report, no_follow::Publish::ReplaceName);
    m_legacy_conversion.report_path = m_store->rootFolder().filePath(report_name);
    if (!wrote) {
        m_legacy_conversion.report_error = wrote.error();
    }
}

}  // namespace sak::flow
