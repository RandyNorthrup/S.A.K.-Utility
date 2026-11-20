// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_library.h"

#include "sak/ai/ai_paths.h"
#include "sak/app_action_registry.h"
#include "sak/app_action_service.h"
#include "sak/app_mutating_actions.h"
#include "sak/app_paths.h"
#include "sak/app_readonly_actions.h"
#include "sak/flow/flow_file_io.h"
#include "sak/flow/flow_ids.h"
#include "sak/flow/flow_schema.h"
#include "sak/no_follow_fs.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <memory>
#include <tuple>
#include <utility>

namespace sak::flow {

namespace {

/// Room an id keeps for a numbered suffix ("-99").
constexpr int kNumberSuffixLength = 3;
constexpr int kIdStemLength = FlowIds::kMaxLength - kNumberSuffixLength;
/// The first numbered try ("-2"): the first try is the wanted id itself.
constexpr int kFirstNumber = 2;
/// Where a new workflow's finish step sits under its start step on the canvas.
constexpr int kBlankRowSpacing = 100;
QString kBlankIcon() {
    return QStringLiteral("list");
}
QString kCopyIdSuffix() {
    return QStringLiteral("-copy");
}
QString kFallbackId() {
    return QStringLiteral("workflow");
}
QString kStartId() {
    return QStringLiteral("start");
}
QString kFinishId() {
    return QStringLiteral("finish");
}

QString counted(int count, const QString& noun) {
    return count == 1 ? QStringLiteral("1 %1").arg(noun)
                      : QStringLiteral("%1 %2s").arg(count).arg(noun);
}

bool isIdCharacter(QChar character) {
    const char16_t code = character.unicode();
    return (code >= u'a' && code <= u'z') || (code >= u'0' && code <= u'9');
}

QString withoutTrailingHyphens(QString id) {
    while (id.endsWith(u'-')) {
        id.chop(1);
    }
    return id;
}

QJsonObject blankNode(const QString& id, const QString& kind, const QString& title, int row) {
    return QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("kind"), kind},
        {QStringLiteral("title"), title},
        {QStringLiteral("x"), 0},
        {QStringLiteral("y"), row * kBlankRowSpacing},
    };
}

/// A new workflow: a start step joined to a finish step, ready for the technician's own steps.
QJsonObject blankFlow(const QString& name) {
    const QJsonArray nodes{
        blankNode(kStartId(), QStringLiteral("start"), QStringLiteral("Start"), 0),
        blankNode(kFinishId(), QStringLiteral("output"), QStringLiteral("Finish"), 1),
    };
    const QJsonObject edge{
        {QStringLiteral("from"), kStartId()},
        {QStringLiteral("to"), kFinishId()},
        {QStringLiteral("type"), QStringLiteral("flow")},
    };
    const QJsonArray edges{edge};
    return QJsonObject{
        {QStringLiteral("schema"), FlowSchema::kVersion},
        {QStringLiteral("name"), name.left(FlowLimits::kName).trimmed()},
        {QStringLiteral("group"), FlowSchema::groups().first()},
        {QStringLiteral("icon"), kBlankIcon()},
        {QStringLiteral("summary"), QString()},
        {QStringLiteral("order"), FlowLimits::kOrder},
        {QStringLiteral("nodes"), nodes},
        {QStringLiteral("edges"), edges},
    };
}

FlowOutlineStep stepOf(const FlowNode& node) {
    FlowOutlineStep step;
    step.id = node.id;
    step.kind = node.kind;
    step.title = node.title;
    step.goto_flow = node.goto_flow;
    if (node.action) {
        step.risk = node.risk;
        step.tool = node.action->tool;
        step.command = node.action->commandText();
    }
    return step;
}

/// Node ids in the order a run meets them: the main path from the start, breadth first, then
/// every node it does not reach, in file order.
QStringList runOrder(const FlowDoc& doc) {
    QStringList order;
    QSet<QString> seen;
    if (const FlowNode* start = doc.startNode()) {
        order.append(start->id);
        seen.insert(start->id);
    }
    for (qsizetype index = 0; index < order.size(); ++index) {
        for (const FlowEdge& edge : doc.mainPathFrom(order.at(index))) {
            if (!seen.contains(edge.to)) {
                seen.insert(edge.to);
                order.append(edge.to);
            }
        }
    }
    for (const FlowNode& node : doc.nodes) {
        if (!seen.contains(node.id)) {
            order.append(node.id);
        }
    }
    return order;
}

/// The parts @p doc's steps use, each once, in file order.
QStringList partsUsedBy(const FlowDoc& doc) {
    QStringList parts;
    for (const FlowNode& node : doc.nodes) {
        if (!node.part.isEmpty() && !parts.contains(node.part)) {
            parts.append(node.part);
        }
    }
    return parts;
}

QVector<FlowOutlineStep> stepsInRunOrder(const FlowDoc& doc) {
    QVector<FlowOutlineStep> steps;
    for (const QString& id : runOrder(doc)) {
        const FlowNode* node = doc.node(id);
        if (node != nullptr && !node->isSideNote()) {
            steps.append(stepOf(*node));
        }
    }
    return steps;
}

std::expected<no_follow::HeldDirectory, QString> folderOf(const QFileInfo& file) {
    auto folder = no_follow::HeldDirectory::open(QDir::toNativeSeparators(file.absolutePath()));
    if (!folder) {
        return std::unexpected(
            QStringLiteral("the folder of %1 cannot be opened: %2")
                .arg(QDir::toNativeSeparators(file.absoluteFilePath()), folder.error()));
    }
    return folder;
}

/// The characters of a version name's time ("20261121-140207-..."), and how it reads.
constexpr int kVersionStampLength = 15;
QString versionTimeOf(const QString& name) {
    const QDateTime when = QDateTime::fromString(name.left(kVersionStampLength),
                                                 QStringLiteral("yyyyMMdd-HHmmss"));
    return when.isValid() ? when.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString();
}

/// Version @p name of workflow @p id, with who replaced it and why from @p changes (the change
/// whose previous revision ends with the name's revision tail), when the journal has it.
FlowVersionItem versionItem(const QString& id,
                            const QString& name,
                            const QVector<QJsonObject>& changes) {
    FlowVersionItem item;
    item.version = name;
    item.when = versionTimeOf(name);
    const QString tail = name.section(u'-', -1);
    for (const QJsonObject& change : changes) {
        const bool same_flow = change.value(QStringLiteral("col")).toString() ==
                                   QLatin1String("flows") &&
                               change.value(QStringLiteral("id")).toString() == id;
        if (same_flow && !tail.isEmpty() &&
            change.value(QStringLiteral("prev")).toString().endsWith(tail)) {
            item.when = change.value(QStringLiteral("at")).toString();
            item.by = change.value(QStringLiteral("by")).toString();
            item.reason = change.value(QStringLiteral("reason")).toString();
            break;
        }
    }
    return item;
}

}  // namespace

QString FlowLibraryItem::checkSummary() const {
    if (lint_errors == 0 && lint_warnings == 0) {
        return QStringLiteral("OK");
    }
    QStringList parts;
    if (lint_errors > 0) {
        parts.append(counted(lint_errors, QStringLiteral("error")));
    }
    if (lint_warnings > 0) {
        parts.append(counted(lint_warnings, QStringLiteral("warning")));
    }
    return parts.join(QStringLiteral(", "));
}

// ======================================================================
// Loading and listing
// ======================================================================

FlowLibrary::FlowLibrary(QString built_in_root,
                         std::unique_ptr<FlowStore> store,
                         FlowLintContext context,
                         QString store_error)
    : m_store_error(std::move(store_error))
    , m_store(std::move(store))
    , m_context(std::move(context)) {
    m_catalog = std::make_unique<FlowCatalog>(std::move(built_in_root), m_store.get());
    m_catalog->setLintContext(m_context);
    relint();
}

FlowLibrary::~FlowLibrary() = default;

std::unique_ptr<FlowLibrary> FlowLibrary::openAt(QString built_in_root,
                                                 FlowStoreLocation where,
                                                 FlowLintContext context) {
    Q_ASSERT(where.open);
    // Nothing saved yet: list the built-ins and leave the folder to the first change.
    if (!FlowStore::isPresent(where.folder)) {
        auto library =
            std::make_unique<FlowLibrary>(std::move(built_in_root), nullptr, std::move(context));
        library->m_location = std::move(where);
        return library;
    }
    std::expected<FlowStore, QString> store = where.open();
    if (!store) {
        return std::make_unique<FlowLibrary>(
            std::move(built_in_root), nullptr, std::move(context), store.error());
    }
    return std::make_unique<FlowLibrary>(std::move(built_in_root),
                                         std::make_unique<FlowStore>(std::move(*store)),
                                         std::move(context));
}

std::unique_ptr<FlowLibrary> FlowLibrary::openInDataFolder(FlowLintContext context) {
    // Without a data folder the path is empty, which isPresent() counts as there: the opener
    // then says why there is no folder, as it always has.
    const QString data_root = app_paths::dataRoot();
    const QString folder = data_root.isEmpty() ? QString()
                                               : QDir(data_root).filePath(QStringLiteral("flows"));
    std::unique_ptr<FlowLibrary> library =
        openAt(QString::fromLatin1(FlowCatalog::kBuiltInRoot),
               FlowStoreLocation{.folder = folder, .open = &FlowStore::openInDataFolder},
               std::move(context));
    // The technician's own workflows the old engine kept come across the first time the library
    // opens; a converted file leaves that folder, so a later start finds nothing new there.
    if (!data_root.isEmpty()) {
        library->convertLegacyWorkflows(ai::workflowLibraryDirectory());
    }
    return library;
}

void FlowLibrary::reload() {
    m_catalog->reload();
    relint();
}

void FlowLibrary::relint() {
    m_lint = m_catalog->lint();
}

QStringList FlowLibrary::loadProblems() const {
    QStringList problems;
    for (const FlowFinding& finding : m_catalog->errors()) {
        problems.append(
            QStringLiteral("%1 %2: %3").arg(finding.file, finding.path, finding.message));
    }
    return problems;
}

QVector<FlowLintFinding> FlowLibrary::findingsOf(const QString& id,
                                                 const QStringList& parts) const {
    QVector<FlowLintFinding> findings =
        m_lint.forFile(FlowSchema::fileOf(FlowCollection::Flows, id));
    // The check reports a part's own problems (a secret in its text, say) on the part's file, and
    // a run of this workflow runs that part: the workflow carries them.
    for (const QString& part : parts) {
        findings += m_lint.forFile(FlowSchema::fileOf(FlowCollection::Parts, part));
    }
    return findings;
}

FlowLibraryItem FlowLibrary::itemOf(const FlowCatalogEntry& entry) const {
    FlowLibraryItem item;
    item.id = entry.id;
    item.name = FlowStore::titleOf(entry.document);
    item.group = entry.document.value(QStringLiteral("group")).toString();
    item.built_in = entry.built_in;
    // Only the part ids are read here, so the parts themselves need not be resolved.
    const FlowDoc doc = FlowDoc::fromJson(entry.id, entry.document, {});
    for (const FlowLintFinding& finding : findingsOf(entry.id, partsUsedBy(doc))) {
        if (finding.level == QLatin1String(FlowLint::kError)) {
            ++item.lint_errors;
        } else {
            ++item.lint_warnings;
        }
    }
    return item;
}

QVector<FlowLibraryItem> FlowLibrary::items() const {
    QVector<FlowLibraryItem> out;
    for (const FlowCatalogEntry& entry : m_catalog->entries(FlowCollection::Flows)) {
        out.append(itemOf(entry));
    }
    std::ranges::stable_sort(out, [](const FlowLibraryItem& left, const FlowLibraryItem& right) {
        if (left.built_in != right.built_in) {
            return left.built_in;
        }
        const int by_name = QString::compare(left.name, right.name, Qt::CaseInsensitive);
        return by_name != 0 ? by_name < 0 : left.id < right.id;
    });
    return out;
}

std::optional<FlowLibraryItem> FlowLibrary::item(const QString& id) const {
    const std::optional<FlowCatalogEntry> entry = m_catalog->find(FlowCollection::Flows, id);
    if (!entry) {
        return std::nullopt;
    }
    return itemOf(*entry);
}

std::optional<FlowOutline> FlowLibrary::outline(const QString& id) const {
    const std::optional<FlowCatalogEntry> entry = m_catalog->find(FlowCollection::Flows, id);
    if (!entry) {
        return std::nullopt;
    }
    const FlowDoc doc =
        FlowDoc::fromJson(id, entry->document, m_catalog->documents(FlowCollection::Parts));
    FlowOutline out;
    out.id = id;
    out.name = FlowStore::titleOf(entry->document);
    out.summary = doc.summary;
    out.group = doc.group;
    out.origin = doc.origin;
    out.copied_from = doc.copied_from;
    out.built_in = entry->built_in;
    out.inputs = doc.inputs;
    out.steps = stepsInRunOrder(doc);
    out.parts = partsUsedBy(doc);
    out.findings = findingsOf(id, out.parts);
    return out;
}

std::expected<FlowRunnable, QString> FlowLibrary::runnable(const QString& id) const {
    const std::optional<FlowCatalogEntry> entry = m_catalog->find(FlowCollection::Flows, id);
    if (!entry) {
        return std::unexpected(QStringLiteral("there is no workflow \"%1\"").arg(id));
    }
    const QHash<QString, QJsonObject> parts = m_catalog->documents(FlowCollection::Parts);
    const FlowDoc doc = FlowDoc::fromJson(id, entry->document, parts);
    const qsizetype errors =
        std::ranges::count_if(findingsOf(id, partsUsedBy(doc)), [](const FlowLintFinding& finding) {
            return finding.level == QLatin1String(FlowLint::kError);
        });
    if (errors > 0) {
        return std::unexpected(
            QStringLiteral("\"%1\" cannot run: the check finds %2 in it; fix %3 first")
                .arg(doc.name,
                     errors == 1 ? QStringLiteral("an error")
                                 : QStringLiteral("%1 errors").arg(errors),
                     errors == 1 ? QStringLiteral("it") : QStringLiteral("them")));
    }
    const FlowDocLookup lookup = [this, &parts](const QString& other) -> std::optional<FlowDoc> {
        const std::optional<FlowCatalogEntry> found = m_catalog->find(FlowCollection::Flows, other);
        if (!found) {
            return std::nullopt;
        }
        return FlowDoc::fromJson(other, found->document, parts);
    };
    std::expected<FlowDoc, QString> expanded = expandFlowGotos(doc, lookup);
    if (!expanded) {
        return std::unexpected(
            QStringLiteral("\"%1\" cannot run: %2").arg(doc.name, expanded.error()));
    }
    return FlowRunnable{
        .doc = std::move(*expanded),
        .rev = entry->rev,
        .compiled_in = entry->built_in && m_catalog->builtInsAreCompiledIn(),
    };
}

FlowStepProvenance flowRunProvenance(const FlowRunnable& runnable,
                                     const FlowBuiltinManifest* manifest) {
    if (!runnable.compiled_in || manifest == nullptr) {
        return {};
    }
    return [manifest,
            id = runnable.doc.id](const QString& node,
                                  const QString& command) -> std::optional<FlowCommandProvenance> {
        return manifest->provenanceFor(FlowCollection::Flows, id, node, command);
    };
}

// ======================================================================
// What the canvas edits
// ======================================================================

std::optional<FlowOpened> FlowLibrary::open(const QString& id) const {
    const std::optional<FlowCatalogEntry> entry = m_catalog->find(FlowCollection::Flows, id);
    if (!entry) {
        return std::nullopt;
    }
    FlowOpened opened;
    opened.document = entry->document;
    opened.rev = entry->rev;
    opened.built_in = entry->built_in;
    return opened;
}

QVector<FlowLintFinding> FlowLibrary::check(const QString& id, const QJsonObject& document) const {
    // The document beside everything else as it is now, as a save would be judged: a go-to that
    // names a missing workflow or a part that is not there is found here, not at the first run.
    FlowLintInput input;
    input.flows = m_catalog->documents(FlowCollection::Flows);
    input.parts = m_catalog->documents(FlowCollection::Parts);
    input.flows.insert(id, document);
    const FlowLintReport report = FlowLint::run(input, m_context);
    return report.forFile(FlowSchema::fileOf(FlowCollection::Flows, id));
}

std::optional<FlowStoreError> FlowLibrary::refuseChange(const QString& id) {
    // A built-in is refused before anything is opened: a refused save makes no folder.
    if (m_catalog->isBuiltIn(FlowCollection::Flows, id)) {
        FlowStoreError error;
        error.code = FlowStoreErrorCode::BuiltInReadOnly;
        error.message = QStringLiteral(
                            "\"%1\" is built into S.A.K. and cannot be changed; duplicate it to "
                            "make your own copy")
                            .arg(id);
        return error;
    }
    if (const std::optional<QString> failed = openStoreForWrite()) {
        FlowStoreError error;
        error.code = FlowStoreErrorCode::Io;
        error.message = *failed;
        return error;
    }
    return std::nullopt;
}

std::expected<FlowWriteResult, FlowStoreError> FlowLibrary::save(const QString& id,
                                                                 const QJsonObject& document,
                                                                 const QString& base_rev,
                                                                 const QString& reason) {
    if (std::optional<FlowStoreError> refused = refuseChange(id)) {
        return std::unexpected(std::move(*refused));
    }
    FlowChangeNote note;
    note.by = QString::fromLatin1(kChangedBy);
    note.reason = reason;
    auto wrote =
        m_catalog->write(FlowCollection::Flows, id, document, note, FlowBase{.rev = base_rev});
    relint();
    return wrote;
}

std::expected<QVector<FlowVersionItem>, QString> FlowLibrary::versions(const QString& id) const {
    if (m_store == nullptr || m_catalog->isBuiltIn(FlowCollection::Flows, id)) {
        return QVector<FlowVersionItem>();
    }
    const std::expected<QStringList, QString> names =
        m_store->history().versions(FlowCollection::Flows, id);
    if (!names) {
        return std::unexpected(names.error());
    }
    // Who replaced each version and why is in the journal: the change whose previous revision
    // ends with the version's revision tail (its name's last part).
    const std::expected<QVector<QJsonObject>, QString> changes = m_store->history().readChanges();
    if (!changes) {
        return std::unexpected(changes.error());
    }
    QVector<FlowVersionItem> out;
    for (const QString& name : *names) {
        out.append(versionItem(id, name, *changes));
    }
    return out;
}

std::expected<FlowWriteResult, FlowStoreError> FlowLibrary::restore(const QString& id,
                                                                    const QString& version,
                                                                    const QString& base_rev) {
    if (std::optional<FlowStoreError> refused = refuseChange(id)) {
        return std::unexpected(std::move(*refused));
    }
    FlowChangeNote note;
    note.by = QString::fromLatin1(kChangedBy);
    Q_ASSERT(m_store != nullptr);
    auto restored =
        m_store->restore(FlowCollection::Flows, id, version, note, FlowBase{.rev = base_rev});
    m_catalog->reload();
    relint();
    return restored;
}

QVector<FlowPartItem> FlowLibrary::parts() const {
    QVector<FlowPartItem> out;
    for (const FlowCatalogEntry& entry : m_catalog->entries(FlowCollection::Parts)) {
        FlowPartItem item;
        item.id = entry.id;
        item.title = FlowStore::titleOf(entry.document);
        item.kind = entry.document.value(QStringLiteral("kind")).toString();
        item.risk = entry.document.value(QStringLiteral("risk")).toString();
        item.built_in = entry.built_in;
        out.append(item);
    }
    return out;
}

// ======================================================================
// Ids
// ======================================================================

QString FlowLibrary::idFromName(const QString& name) {
    QString id;
    for (const QChar character : name.toLower()) {
        if (isIdCharacter(character)) {
            id.append(character);
        } else if (!id.isEmpty() && !id.endsWith(u'-')) {
            id.append(u'-');
        }
    }
    id = withoutTrailingHyphens(id.left(kIdStemLength));
    return id.isEmpty() ? kFallbackId() : id;
}

QString FlowLibrary::freeId(const QString& wanted) const {
    const auto usable = [this](const QString& id) {
        return FlowIds::valid(id, FlowCollection::Flows) &&
               !m_catalog->find(FlowCollection::Flows, id).has_value();
    };
    if (usable(wanted)) {
        return wanted;
    }
    const QString stem = withoutTrailingHyphens(wanted.left(kIdStemLength));
    for (int number = kFirstNumber; number <= kMaxFreeIdTries; ++number) {
        const QString candidate = QStringLiteral("%1-%2").arg(stem).arg(number);
        if (usable(candidate)) {
            return candidate;
        }
    }
    return {};
}

// ======================================================================
// Changes
// ======================================================================

std::optional<QString> FlowLibrary::refuseWrite() const {
    if (canWrite()) {
        return std::nullopt;
    }
    return m_store_error.isEmpty() ? QStringLiteral("there is no workflow folder to save into")
                                   : m_store_error;
}

std::optional<QString> FlowLibrary::openStoreForWrite() {
    if (m_store == nullptr && m_location.open) {
        std::expected<FlowStore, QString> made = m_location.open();
        // Not made: the next change tries again, and this one is refused with the reason.
        if (!made) {
            return made.error();
        }
        m_store = std::make_unique<FlowStore>(std::move(*made));
        m_location = {};
        m_catalog->attachStore(m_store.get());
        relint();
    }
    return refuseWrite();
}

std::expected<QString, QString> FlowLibrary::createBlank(const QString& name) {
    if (const std::optional<QString> refused = refuseWrite()) {
        return std::unexpected(*refused);
    }
    const QString clean = name.simplified();
    if (clean.isEmpty()) {
        return std::unexpected(QStringLiteral("a workflow needs a name"));
    }
    QString id = freeId(idFromName(clean));
    if (id.isEmpty()) {
        return std::unexpected(
            QStringLiteral("there is no free id for \"%1\"; choose another name").arg(clean));
    }
    if (const std::optional<QString> failed = openStoreForWrite()) {
        return std::unexpected(*failed);
    }
    const FlowChangeNote note{
        .by = QString::fromLatin1(kChangedBy),
        .reason = QStringLiteral("created"),
    };
    auto wrote = m_catalog->write(FlowCollection::Flows,
                                  id,
                                  blankFlow(clean),
                                  note,
                                  FlowBase{QString::fromLatin1(FlowBase::kNew)});
    relint();
    if (!wrote) {
        return std::unexpected(wrote.error().message);
    }
    return id;
}

std::expected<QString, QString> FlowLibrary::duplicate(const QString& source_id) {
    if (const std::optional<QString> refused = refuseWrite()) {
        return std::unexpected(*refused);
    }
    QString id = freeId(source_id + kCopyIdSuffix());
    if (id.isEmpty()) {
        return std::unexpected(
            QStringLiteral("there is no free id for a copy of \"%1\"").arg(source_id));
    }
    if (const std::optional<QString> failed = openStoreForWrite()) {
        return std::unexpected(*failed);
    }
    const FlowChangeNote note{
        .by = QString::fromLatin1(kChangedBy),
        .reason = QStringLiteral("duplicated from %1").arg(source_id),
    };
    auto wrote = m_catalog->duplicate(FlowCollection::Flows, source_id, id, note);
    relint();
    if (!wrote) {
        return std::unexpected(wrote.error().message);
    }
    return id;
}

std::expected<void, QString> FlowLibrary::remove(const QString& id, const QString& reason) {
    if (const std::optional<QString> refused = refuseWrite()) {
        return std::unexpected(*refused);
    }
    // No store opened for this: before the first save there is nothing of the technician's own to
    // delete, and the catalog refuses (a built-in is read-only).
    const FlowChangeNote note{.by = QString::fromLatin1(kChangedBy), .reason = reason};
    auto removed = m_catalog->remove(FlowCollection::Flows, id, note);
    relint();
    if (!removed) {
        return std::unexpected(removed.error().message);
    }
    return {};
}

// ======================================================================
// Import and export
// ======================================================================

std::expected<FlowBundleReview, QString> FlowLibrary::previewImport(const QByteArray& bytes) const {
    return FlowBundle::review(bytes, *m_catalog, m_context);
}

std::expected<FlowBundleReview, QString> FlowLibrary::previewImportFile(const QString& path) const {
    const QFileInfo file(path);
    const std::expected<no_follow::HeldDirectory, QString> folder = folderOf(file);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    const FlowFileRead read = readFlowFile(*folder, file.fileName(), FlowBundle::kMaxBytes);
    if (read.status == FlowReadStatus::Missing) {
        return std::unexpected(QStringLiteral("there is no file %1")
                                   .arg(QDir::toNativeSeparators(file.absoluteFilePath())));
    }
    if (read.status != FlowReadStatus::Ok) {
        return std::unexpected(
            QStringLiteral("%1 cannot be read: %2")
                .arg(QDir::toNativeSeparators(file.absoluteFilePath()), read.error));
    }
    return previewImport(read.bytes);
}

QString FlowLibrary::importIdProblem(const QString& new_id) const {
    if (const std::optional<QString> refused = refuseWrite()) {
        return *refused;
    }
    if (const QString why = FlowIds::problem(new_id, FlowCollection::Flows); !why.isEmpty()) {
        return why;
    }
    if (m_catalog->find(FlowCollection::Flows, new_id)) {
        return QStringLiteral(
                   "a workflow with the id \"%1\" is already here, and an import never replaces "
                   "one: save this one under another id")
            .arg(new_id);
    }
    return {};
}

std::expected<void, QString> FlowLibrary::commitImport(const FlowBundleReview& review,
                                                       const QString& new_id,
                                                       const QString& file_name) {
    if (const QString why = importIdProblem(new_id); !why.isEmpty()) {
        return std::unexpected(why);
    }
    if (const std::optional<QString> failed = openStoreForWrite()) {
        return std::unexpected(*failed);
    }
    const std::expected<void, QString> applied =
        FlowBundle::apply(review, new_id, file_name, m_catalog.get());
    relint();
    if (!applied) {
        return std::unexpected(applied.error());
    }
    return {};
}

std::expected<QByteArray, QString> FlowLibrary::exportBytes(const QString& id) const {
    return FlowBundle::exportFlow(*m_catalog, id);
}

std::expected<void, QString> FlowLibrary::exportToFile(const QString& id,
                                                       const QString& path) const {
    return exportToFile(id, path, app_paths::sessionTempDirectory());
}

std::expected<void, QString> FlowLibrary::exportToFile(const QString& id,
                                                       const QString& path,
                                                       const QString& staging_folder) const {
    const QFileInfo file(path);
    const QString target = QDir::toNativeSeparators(file.absoluteFilePath());
    if (!file.fileName().endsWith(QLatin1String(kBundleSuffix), Qt::CaseInsensitive)) {
        return std::unexpected(QStringLiteral("an exported workflow's file name ends with %1")
                                   .arg(QLatin1String(kBundleSuffix)));
    }
    // The file is built in this run's temporary folder inside S.A.K.'s own folder and then moved
    // into place, so nothing but the finished file the technician chose is ever written outside
    // the app folder (owner ruling, 2026-11-20).
    if (staging_folder.isEmpty()) {
        return std::unexpected(
            QStringLiteral("%1 was not written: this run's temporary folder is not set up")
                .arg(target));
    }
    const std::expected<QByteArray, QString> bytes = exportBytes(id);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    const std::expected<no_follow::HeldDirectory, QString> staging =
        no_follow::HeldDirectory::open(QDir::toNativeSeparators(staging_folder));
    if (!staging) {
        return std::unexpected(
            QStringLiteral("%1 was not written: the temporary folder cannot be opened: %2")
                .arg(target, staging.error()));
    }
    if (auto wrote =
            writeFlowFile(*staging, file.fileName(), *bytes, no_follow::Publish::ReplaceName);
        !wrote) {
        return std::unexpected(QStringLiteral("%1 was not written: %2").arg(target, wrote.error()));
    }
    const QString staged = QDir::toNativeSeparators(QDir(staging_folder).filePath(file.fileName()));
    // placeFile moves by handle on the same volume and otherwise copies and verifies; a copy
    // leaves the staged file behind, so it is removed either way (a missing one is success).
    const std::expected<void, QString> placed =
        no_follow::placeFile(staged, target, no_follow::Publish::ReplaceName);
    const std::expected<void, QString> cleaned = no_follow::removeTree(staged);
    if (!placed) {
        return std::unexpected(
            QStringLiteral("%1 was not written: %2").arg(target, placed.error()));
    }
    if (!cleaned) {
        return std::unexpected(
            QStringLiteral("%1 was written, but its temporary copy %2 was not removed: %3")
                .arg(target, staged, cleaned.error()));
    }
    return {};
}

std::expected<QString, QString> FlowLibrary::exportFolder() {
    // The workflow folder first, then its exports folder: the data folder's helper creates and
    // holds one folder below the data folder, and each step below is checked the same way.
    std::expected<no_follow::HeldDirectory, QString> flows =
        app_paths::openDataSubdirectory(QStringLiteral("flows"));
    if (!flows) {
        return std::unexpected(
            QStringLiteral("the workflow folder in the data folder cannot be opened: %1")
                .arg(flows.error()));
    }
    std::expected<no_follow::HeldDirectory, QString> exports =
        flows->child(QString::fromLatin1(kExportFolder), true);
    if (!exports) {
        return std::unexpected(QStringLiteral("the export folder in %1 cannot be opened: %2")
                                   .arg(QDir::toNativeSeparators(flows->path()), exports.error()));
    }
    return exports->path();
}

// ======================================================================
// The program's check context
// ======================================================================

FlowLintContext appFlowLintContext(QuickActionController& quick_actions) {
    // A registry of its own only to read the descriptors from: the lookup keeps the descriptors
    // and drops the registry, so nothing this context reaches can run an action.
    AppActionRegistry registry;
    std::ignore = registerReadOnlyAppActionsInto(registry);
    std::ignore = registerMutatingAppActionsInto(registry);
    std::ignore = registerQuickActionsInto(quick_actions, registry);
    QHash<QString, AppActionDescriptor> table;
    for (const AppActionDescriptor& descriptor : registry.list()) {
        table.insert(descriptor.id, descriptor);
    }
    const auto descriptors =
        std::make_shared<const QHash<QString, AppActionDescriptor>>(std::move(table));
    FlowLintContext context;
    context.action_lookup = [descriptors](const QString& id) -> std::optional<AppActionDescriptor> {
        const auto found = descriptors->constFind(id);
        if (found == descriptors->cend()) {
            return std::nullopt;
        }
        return found.value();
    };
    return context;
}

}  // namespace sak::flow
