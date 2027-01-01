// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_library.h
/// @brief What the Workflows tab does with the technician's workflows, without a widget: list
/// them (built-in and the technician's own, with their check results), outline one, make a new
/// one, duplicate, delete with a reason, review and commit an import, and export.
///
/// The Widgets panel calls this today and the web canvas's bridge will call it later, so both
/// show and change exactly the same thing. It holds no rule of its own: saving, the built-in
/// guard, copiedFrom, the id rule and the import review are FlowCatalog's, FlowStore's, FlowIds'
/// and FlowBundle's, and every refusal they give is passed on as it is.

#include "sak/flow/flow_builtin_manifest.h"
#include "sak/flow/flow_bundle.h"
#include "sak/flow/flow_catalog.h"
#include "sak/flow/flow_document.h"
#include "sak/flow/flow_goto.h"
#include "sak/flow/flow_legacy_migration.h"
#include "sak/flow/flow_lint.h"
#include "sak/flow/flow_store.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <functional>
#include <memory>
#include <optional>

namespace sak {
class QuickActionController;
}

namespace sak::flow {

/// One workflow in the library list.
struct FlowLibraryItem {
    QString id;
    QString name;
    QString group;  ///< the category
    bool built_in{false};
    /// What the check found in the workflow and in every part it uses: a workflow is only as
    /// sound as its parts.
    int lint_errors{0};
    int lint_warnings{0};

    /// "OK", "1 warning", "2 errors, 1 warning".
    [[nodiscard]] QString checkSummary() const;
};

/// One step of an outline, in the order a run meets it.
struct FlowOutlineStep {
    QString id;
    QString kind;
    QString title;
    QString risk;       ///< the author's risk class; empty when the step runs nothing
    QString tool;       ///< what runs it; empty when the step runs nothing
    QString command;    ///< the shell command or S.A.K. action id
    QString goto_flow;  ///< the workflow a go-to step opens
};

/// A read-only outline of one workflow.
struct FlowOutline {
    QString id;
    QString name;
    QString summary;
    QString group;
    QString origin;
    QString copied_from;
    bool built_in{false};
    QVector<FlowInput> inputs;
    /// The main path from the start step, then any step it does not reach, in file order. Side
    /// notes (rule, tool, gotcha) are left out.
    QVector<FlowOutlineStep> steps;
    /// The parts its steps use, each once, in file order.
    QStringList parts;
    /// What the check found in the workflow's own file and in the file of every part it uses (a
    /// part's finding names that part's file).
    QVector<FlowLintFinding> findings;
};

/// One workflow as the canvas opens it: the stored document, the revision a save names as its
/// base, and whether it is built in (read-only).
struct FlowOpened {
    QJsonObject document;
    QString rev;
    bool built_in{false};
};

/// One workflow made ready to run: parts resolved and go-to steps pulled in (expandFlowGotos),
/// and the revision the run names.
struct FlowRunnable {
    FlowDoc doc;
    QString rev;
    /// The catalog's answer, never the document's: the workflow is a built-in compiled into the
    /// program (FlowCatalog::kBuiltInRoot). A technician's workflow, whatever it holds, and a
    /// built-in read from a folder on disk are not.
    bool compiled_in{false};
};

/// What gives each step of a run of @p runnable its provenance: @p manifest's provenanceFor the
/// step, keyed by the workflow's id, only for a compiled-in built-in (FlowRunnable::compiled_in)
/// and only with a manifest. Empty otherwise: no step of the run carries provenance.
[[nodiscard]] FlowStepProvenance flowRunProvenance(const FlowRunnable& runnable,
                                                   const FlowBuiltinManifest* manifest);

/// One kept version of a technician's workflow (the content a save replaced), newest first.
struct FlowVersionItem {
    QString version;  ///< the version's name in the history folder
    QString when;     ///< when it was replaced: the journal's time, else read from its name
    QString by;       ///< who replaced it, when the journal says
    QString reason;   ///< why, when the journal says
};

/// One part in the parts library.
struct FlowPartItem {
    QString id;
    QString title;
    QString kind;
    QString risk;  ///< empty when the part runs nothing
    bool built_in{false};
};

/// Where the technician's own workflows are kept: the store's folder (data/flows), and how to
/// open the store there, creating what is missing without following a link.
struct FlowStoreLocation {
    QString folder;
    std::function<std::expected<FlowStore, QString>()> open;
};

class FlowLibrary {
public:
    /// Who the store's journal says made a change from the Workflows tab.
    static constexpr const char* kChangedBy = "technician";
    /// The file name ending of an exported workflow.
    static constexpr const char* kBundleSuffix = ".sakflow";
    /// Numbered tries for a free id ("-2" to "-99") before giving up.
    static constexpr int kMaxFreeIdTries = 99;
    /// The folder below the data folder's workflow folder (data/flows) the Export dialog opens.
    static constexpr const char* kExportFolder = "exports";

    /// The built-ins under @p built_in_root and the technician's own in @p store. @p store may be
    /// null: then only the built-ins are listed and every change is refused with
    /// @p store_error.
    FlowLibrary(QString built_in_root,
                std::unique_ptr<FlowStore> store,
                FlowLintContext context,
                QString store_error = {});
    /// The built-ins under @p built_in_root and the store at @p where. A store not there yet
    /// (FlowStore::isPresent) is no error and nothing is created: the built-ins are listed,
    /// changes stay allowed, and the first change opens the store with @p where's opener. A store
    /// that is there but cannot be opened (a link or a file in its place included) leaves only
    /// the built-ins, and storeError() says why nothing else is.
    [[nodiscard]] static std::unique_ptr<FlowLibrary> openAt(QString built_in_root,
                                                             FlowStoreLocation where,
                                                             FlowLintContext context);
    /// openAt() with the program's built-ins and data/flows, opened through
    /// FlowStore::openInDataFolder: viewing the library creates nothing in the data folder, except
    /// that the technician's own workflows from the old format, when data/ai/workflows holds any,
    /// are converted into it (convertLegacyWorkflows).
    [[nodiscard]] static std::unique_ptr<FlowLibrary> openInDataFolder(FlowLintContext context);

    FlowLibrary(const FlowLibrary&) = delete;
    FlowLibrary& operator=(const FlowLibrary&) = delete;
    FlowLibrary(FlowLibrary&&) = delete;
    FlowLibrary& operator=(FlowLibrary&&) = delete;
    ~FlowLibrary();

    /// Read the built-ins and the store again, and check everything again.
    void reload();

    /// False when there is no store to save into and none can be made (storeError() says why).
    [[nodiscard]] bool canWrite() const {
        return m_store != nullptr || static_cast<bool>(m_location.open);
    }
    [[nodiscard]] const QString& storeError() const { return m_store_error; }
    /// Files that could not be read, and user files that clash with a built-in.
    [[nodiscard]] QStringList loadProblems() const;

    /// Every workflow: the built-ins first, then the technician's own, each by name.
    [[nodiscard]] QVector<FlowLibraryItem> items() const;
    [[nodiscard]] std::optional<FlowLibraryItem> item(const QString& id) const;
    [[nodiscard]] std::optional<FlowOutline> outline(const QString& id) const;

    // -- What the canvas edits (the canvas's bridge calls these; the rules stay the store's) --

    /// Workflow @p id as stored, with its revision; nothing when there is no such workflow.
    [[nodiscard]] std::optional<FlowOpened> open(const QString& id) const;
    /// What the check finds in @p document saved as workflow @p id, beside every other workflow
    /// and part as they are now: the schema, the cross-document rules and S.A.K.'s policy rules,
    /// for that one file. Saves nothing.
    [[nodiscard]] QVector<FlowLintFinding> check(const QString& id,
                                                 const QJsonObject& document) const;
    /// Save @p document as the technician's workflow @p id over revision @p base_rev (FlowBase:
    /// empty checks nothing, FlowBase::kNew means "not there yet"). Every refusal is the
    /// catalog's or the store's as it is: a built-in (BuiltInReadOnly), a document that breaks
    /// the schema or a policy rule (Invalid), a base that is no longer what is stored (Stale),
    /// and steps removed with an empty @p reason (ReasonRequired, with what was removed).
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> save(const QString& id,
                                                                      const QJsonObject& document,
                                                                      const QString& base_rev,
                                                                      const QString& reason);
    /// The kept versions of the technician's workflow @p id, newest first; none for a built-in or
    /// before the first save.
    [[nodiscard]] std::expected<QVector<FlowVersionItem>, QString> versions(
        const QString& id) const;
    /// Put version @p version of workflow @p id back over revision @p base_rev (the current
    /// content is kept as a version first). A built-in is refused.
    [[nodiscard]] std::expected<FlowWriteResult, FlowStoreError> restore(const QString& id,
                                                                         const QString& version,
                                                                         const QString& base_rev);
    /// Every part, built-in and the technician's own, by id.
    [[nodiscard]] QVector<FlowPartItem> parts() const;

    /// Workflow @p id ready for FlowRunner::start: refused when there is no such workflow, when
    /// the check finds an error in it or in a part it uses (an error refuses the run), and when
    /// its go-to steps cannot be pulled in (a missing workflow, a loop).
    [[nodiscard]] std::expected<FlowRunnable, QString> runnable(const QString& id) const;

    /// An id made from a workflow's name: lower-case letters and digits joined by hyphens, short
    /// enough for a numbered suffix ("Printer jam!" -> "printer-jam"; nothing usable ->
    /// "workflow").
    [[nodiscard]] static QString idFromName(const QString& name);
    /// @p wanted when it is a valid workflow id nobody has, otherwise the first free
    /// "<wanted>-<n>"; empty when there is none.
    [[nodiscard]] QString freeId(const QString& wanted) const;

    /// Save a new workflow named @p name with a start and a finish step. Returns its id.
    [[nodiscard]] std::expected<QString, QString> createBlank(const QString& name);
    /// Save an editable copy of @p source_id (built-in or not). Returns the copy's id.
    [[nodiscard]] std::expected<QString, QString> duplicate(const QString& source_id);
    /// Move the technician's workflow @p id to the store's trash. A built-in is refused, and so
    /// is an empty reason.
    [[nodiscard]] std::expected<void, QString> remove(const QString& id, const QString& reason);

    /// Check a .sakflow file's bytes and say what an import would do. Saves nothing.
    [[nodiscard]] std::expected<FlowBundleReview, QString> previewImport(
        const QByteArray& bytes) const;
    /// previewImport() of the file at @p path, read without following a link.
    [[nodiscard]] std::expected<FlowBundleReview, QString> previewImportFile(
        const QString& path) const;
    /// Why @p new_id cannot take an import (not a valid id, or already taken), or empty.
    [[nodiscard]] QString importIdProblem(const QString& new_id) const;
    /// Save a reviewed import as @p new_id. A taken id is refused: nothing is ever replaced.
    [[nodiscard]] std::expected<void, QString> commitImport(const FlowBundleReview& review,
                                                            const QString& new_id,
                                                            const QString& file_name);

    /// The .sakflow bytes of @p id and the parts it uses.
    [[nodiscard]] std::expected<QByteArray, QString> exportBytes(const QString& id) const;
    /// Write @p id as the .sakflow file @p path (replacing a file of that name the technician
    /// chose to replace): built in this run's temporary folder in S.A.K.'s folder, then moved
    /// into place (no_follow::placeFile). Refused when that folder is not set up.
    [[nodiscard]] std::expected<void, QString> exportToFile(const QString& id,
                                                            const QString& path) const;
    /// exportToFile() building the file in @p staging_folder (tests give a temporary folder).
    [[nodiscard]] std::expected<void, QString> exportToFile(const QString& id,
                                                            const QString& path,
                                                            const QString& staging_folder) const;
    /// The folder the Export dialog opens in: data/flows/exports in S.A.K.'s own folder (the
    /// per-user data folder when packaged), created when missing and opened without following a
    /// link (app_paths::openDataSubdirectory). Only where the dialog starts: the technician may
    /// still save anywhere.
    [[nodiscard]] static std::expected<QString, QString> exportFolder();

    [[nodiscard]] const FlowCatalog& catalog() const { return *m_catalog; }
    [[nodiscard]] const FlowLintContext& lintContext() const { return m_context; }

    // -- The technician's workflows from the old format (flow_legacy_migration.h) --

    /// Convert each old workflow file in @p legacy_folder (the old engine's data/ai/workflows)
    /// into the store with a change note saying so, write conversion-report.json in the store's
    /// folder and move each saved file into its legacy/ folder; a file that is not saved stays and
    /// is listed with the reason. A missing or empty @p legacy_folder changes and creates nothing.
    void convertLegacyWorkflows(const QString& legacy_folder);
    /// What the last convertLegacyWorkflows() did.
    [[nodiscard]] const FlowLegacyMigration& legacyConversion() const {
        return m_legacy_conversion;
    }

private:
    [[nodiscard]] std::optional<QString> refuseWrite() const;
    /// Opens the store the first change needs (m_location), creating its folders; the error
    /// when it cannot.
    [[nodiscard]] std::optional<QString> openStoreForWrite();
    /// Why the technician's workflow @p id cannot be changed now (a built-in, or no store and
    /// none can be made), as the store's error; nothing when it can.
    [[nodiscard]] std::optional<FlowStoreError> refuseChange(const QString& id);
    [[nodiscard]] FlowLibraryItem itemOf(const FlowCatalogEntry& entry) const;
    /// The findings in workflow @p id's file and in the files of @p parts.
    [[nodiscard]] QVector<FlowLintFinding> findingsOf(const QString& id,
                                                      const QStringList& parts) const;
    void relint();

    QString m_store_error;
    std::unique_ptr<FlowStore> m_store;
    /// Where the store goes while it is not there yet; empty once it is open, or when it cannot
    /// be.
    FlowStoreLocation m_location;
    std::unique_ptr<FlowCatalog> m_catalog;
    FlowLintContext m_context;
    FlowLintReport m_lint;
    FlowLegacyMigration m_legacy_conversion;
};

/// The check context of the running program: every action S.A.K. registers (the read-only and
/// changing app actions, and @p quick_actions' quick actions), by id. Only the descriptors are
/// kept; nothing here can run an action.
[[nodiscard]] FlowLintContext appFlowLintContext(QuickActionController& quick_actions);

}  // namespace sak::flow
