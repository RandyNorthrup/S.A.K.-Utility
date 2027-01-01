// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// What the Workflows tab does with workflows, headless: the list with its check results, the
// outline, new, duplicate (copiedFrom), delete (a built-in refused), the import review (every
// command, a clash never replaces) and export, and a store that is not there until the first save.
// Every library sits on temporary folders.

#include "sak/app_action_service.h"
#include "sak/flow/flow_library.h"
#include "sak/quick_action_controller.h"

#include "../support/junction_fixture.h"
#include "flow_test_support.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const QString kDiskCheck = QStringLiteral("disk-check");
const QString kRiskyBuiltIn = QStringLiteral("risky-cleanup");
/// A part whose own text breaks a rule (it holds an email address).
const QString kLeakyPart = QStringLiteral("part-call-ahead");

/// A built-in folder, a store and a library over both, each in its own temporary folder. Every
/// test checks ready first: a store that did not open leaves no library.
struct Shelf {
    QTemporaryDir built_in;
    QTemporaryDir user;
    std::unique_ptr<FlowLibrary> library;
    bool ready{false};

    Shelf() {
        auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(user.path()));
        if (!built_in.isValid() || !root) {
            return;
        }
        auto opened = FlowStore::open(std::move(*root));
        if (!opened) {
            return;
        }
        library = std::make_unique<FlowLibrary>(built_in.path(),
                                                std::make_unique<FlowStore>(std::move(*opened)),
                                                FlowLintContext{});
        ready = true;
    }

    /// Plant @p document as the built-in @p id of @p collection, then read everything again.
    bool plant(FlowCollection collection, const QString& id, const QJsonObject& document) {
        const QString folder = collection == FlowCollection::Flows ? QStringLiteral("flows")
                                                                   : QStringLiteral("parts");
        if (!ready || !QDir(built_in.path()).mkpath(folder)) {
            return false;
        }
        QFile file(built_in.filePath(QStringLiteral("%1/%2.json").arg(folder, id)));
        if (!file.open(QIODevice::WriteOnly)) {
            return false;
        }
        const QByteArray bytes = FlowSchema::canonicalBytes(collection, document);
        const bool written = file.write(bytes) == bytes.size();
        file.close();
        library->reload();
        return written;
    }

    /// Plant @p flow as the built-in workflow @p id.
    bool plantBuiltIn(const QString& id, const QJsonObject& flow) {
        return plant(FlowCollection::Flows, id, flow);
    }

    /// Plant @p part as the built-in part @p id.
    bool plantBuiltInPart(const QString& id, const QJsonObject& part) {
        return plant(FlowCollection::Parts, id, part);
    }
};

/// start -> scan (read-only) -> wipe (a risky command) -> report.
QJsonObject twoCommandFlow() {
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Get-Volume"),
                       QStringLiteral("read_only"),
                       1),
            actionStep(QStringLiteral("tidy"),
                       QStringLiteral("Remove-Item C:\\Temp\\x"),
                       QStringLiteral("system_change"),
                       2),
            node(QStringLiteral("report"),
                 QStringLiteral("output"),
                 QStringLiteral("Write the report"),
                 3)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                   edge(QStringLiteral("scan"), QStringLiteral("tidy")),
                   edge(QStringLiteral("tidy"), QStringLiteral("report"))},
        QStringLiteral("Tidy the temp folder"));
}

/// A built-in whose step claims less risk than its command has: the check finds an error.
QJsonObject riskyFlow() {
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Remove-Item C:\\Temp\\x"),
                       QStringLiteral("read_only"),
                       1)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan"))},
        QStringLiteral("Risky cleanup"));
}

/// minimalFlow() with kLeakyPart between its start and its scan.
QJsonObject flowUsingTheLeakyPart() {
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.append(partRef(QStringLiteral("call"), kLeakyPart, 3));
    flow.insert(QStringLiteral("nodes"), nodes);
    flow.insert(QStringLiteral("edges"),
                QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("call")),
                           edge(QStringLiteral("call"), QStringLiteral("scan")),
                           edge(QStringLiteral("scan"), QStringLiteral("report"))});
    return flow;
}

/// The command of @p review at step @p node_id, or nullptr.
const FlowBundleCommand* commandAt(const FlowBundleReview& review, const QString& node_id) {
    for (const FlowBundleCommand& command : review.commands) {
        if (command.node_id == node_id) {
            return &command;
        }
    }
    return nullptr;
}

/// Write @p flow as the built-in workflow @p id under @p built_in.
bool writeBuiltIn(const QTemporaryDir& built_in, const QString& id, const QJsonObject& flow) {
    if (!QDir(built_in.path()).mkpath(QStringLiteral("flows"))) {
        return false;
    }
    QFile file(built_in.filePath(QStringLiteral("flows/%1.json").arg(id)));
    const QByteArray bytes = FlowSchema::canonicalBytes(FlowCollection::Flows, flow);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

/// The store in flows/ under @p data, opened as the program opens data/flows: the folder above
/// held, flows/ created when missing, nothing followed.
FlowStoreLocation storeIn(const QString& data) {
    const QString native = QDir::toNativeSeparators(data);
    return FlowStoreLocation{
        .folder = QDir(data).filePath(QStringLiteral("flows")),
        .open = [native]() -> std::expected<FlowStore, QString> {
            auto parent = sak::no_follow::HeldDirectory::open(native);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            auto root = parent->child(QStringLiteral("flows"), true);
            if (!root) {
                return std::unexpected(root.error());
            }
            return FlowStore::open(std::move(*root));
        },
    };
}

/// True when @p library lists exactly the one built-in it was given, and nothing of its own.
bool listsOnlyTheBuiltIn(const FlowLibrary& library) {
    const QVector<FlowLibraryItem> items = library.items();
    return items.size() == 1 && items.first().id == kDiskCheck && items.first().built_in;
}

QString idsOf(const QVector<FlowOutlineStep>& steps) {
    QStringList ids;
    for (const FlowOutlineStep& step : steps) {
        ids.append(step.id);
    }
    return ids.join(u',');
}

}  // namespace

class FlowLibraryTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void listsBuiltInsFirstWithTheirCheck();
    void checkCarriesThePartsItUses();
    void outlineFollowsTheRunOrder();
    void newWorkflowGetsAFreeIdFromItsName();
    void duplicateRemembersItsSource();
    void builtInDeleteIsRefused();
    void deleteNeedsAReason();
    void reviewListsEveryCommand();
    void reviewSortsEveryPart();
    void importClashNeverReplaces();
    void exportThenImportRoundTrips();
    void exportRefusesAnotherSuffix();
    void exportRefusesWithoutARunFolder();
    void withoutAStoreEveryChangeIsRefused();
    void aStoreNotThereYetIsMadeByTheFirstSave();
    void exportsAloneAreNoStore();
    void aLinkOrAFileWhereTheStoreGoesIsRefused();
    void appContextKnowsTheProgramsActions();
};

void FlowLibraryTests::listsBuiltInsFirstWithTheirCheck() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    QVERIFY(shelf.plantBuiltIn(kDiskCheck, minimalFlow()));
    QVERIFY(shelf.plantBuiltIn(kRiskyBuiltIn, riskyFlow()));
    const auto mine = shelf.library->createBlank(QStringLiteral("A shop check"));
    QVERIFY2(mine.has_value(), qPrintable(mine ? QString() : mine.error()));
    const QVector<FlowLibraryItem> items = shelf.library->items();
    QCOMPARE(items.size(), 3);
    QVERIFY(items.at(0).built_in);
    QVERIFY(items.at(1).built_in);
    QVERIFY(!items.at(2).built_in);
    QCOMPARE(items.at(0).id, kDiskCheck);  // "Check the disk" before "Risky cleanup"
    QCOMPARE(items.at(2).name, QStringLiteral("A shop check"));
    QCOMPARE(items.at(0).lint_errors, 0);
    QCOMPARE(items.at(1).id, kRiskyBuiltIn);
    QVERIFY2(items.at(1).lint_errors > 0, qPrintable(items.at(1).checkSummary()));
    QVERIFY(items.at(1).checkSummary().contains(QStringLiteral("error")));
}

void FlowLibraryTests::checkCarriesThePartsItUses() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    QJsonObject leaky = minimalPart();
    leaky.insert(QStringLiteral("body"), QStringLiteral("Mail the result to tech@example.com."));
    QVERIFY(shelf.plantBuiltInPart(kLeakyPart, leaky));
    QVERIFY(shelf.plantBuiltIn(kDiskCheck, flowUsingTheLeakyPart()));
    // The workflow's own file is sound; the part it runs is not, so neither is the workflow.
    const std::optional<FlowLibraryItem> item = shelf.library->item(kDiskCheck);
    QVERIFY(item.has_value());
    QCOMPARE(item->lint_errors, 1);
    QCOMPARE(item->checkSummary(), QStringLiteral("1 error"));
    const QVector<FlowLibraryItem> items = shelf.library->items();
    QCOMPARE(items.size(), 1);
    QCOMPARE(items.first().lint_errors, 1);
    const std::optional<FlowOutline> outline = shelf.library->outline(kDiskCheck);
    QVERIFY(outline.has_value());
    QCOMPARE(outline->parts, QStringList{kLeakyPart});
    const QString part_file = FlowSchema::fileOf(FlowCollection::Parts, kLeakyPart);
    bool found = false;
    for (const FlowLintFinding& finding : outline->findings) {
        found = found || (finding.rule == QLatin1String("secret") && finding.file == part_file);
    }
    QVERIFY2(found, qPrintable(QStringLiteral("%1 findings").arg(outline->findings.size())));
}

void FlowLibraryTests::outlineFollowsTheRunOrder() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    QJsonObject flow = minimalFlow();
    // The file lists the finish first; the outline lists the steps as a run meets them.
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    const QJsonValue report = nodes.takeAt(2);
    nodes.prepend(report);
    flow.insert(QStringLiteral("nodes"), nodes);
    flow.insert(QStringLiteral("inputs"),
                QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("drive")},
                                       {QStringLiteral("label"), QStringLiteral("Drive letter")},
                                       {QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("required"), true}}});
    QVERIFY(shelf.plantBuiltIn(kDiskCheck, flow));
    const std::optional<FlowOutline> outline = shelf.library->outline(kDiskCheck);
    QVERIFY(outline.has_value());
    QCOMPARE(outline->name, QStringLiteral("Check the disk"));
    QCOMPARE(outline->summary, QStringLiteral("Reads the disk's health."));
    QVERIFY(outline->built_in);
    QCOMPARE(idsOf(outline->steps), QStringLiteral("begin,scan,report"));
    QCOMPARE(outline->steps.at(1).risk, QStringLiteral("read_only"));
    QCOMPARE(outline->steps.at(1).command, QStringLiteral("Get-Volume"));
    QCOMPARE(outline->inputs.size(), 1);
    QCOMPARE(outline->inputs.first().label, QStringLiteral("Drive letter"));
    QVERIFY(!shelf.library->outline(QStringLiteral("no-such-workflow")).has_value());
}

void FlowLibraryTests::newWorkflowGetsAFreeIdFromItsName() {
    QCOMPARE(FlowLibrary::idFromName(QStringLiteral("  Printer jam!! (front) ")),
             QStringLiteral("printer-jam-front"));
    QCOMPARE(FlowLibrary::idFromName(QStringLiteral("***")), QStringLiteral("workflow"));
    Shelf shelf;
    QVERIFY(shelf.ready);
    const auto first = shelf.library->createBlank(QStringLiteral("Printer jam"));
    QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error()));
    QCOMPARE(*first, QStringLiteral("printer-jam"));
    const auto second = shelf.library->createBlank(QStringLiteral("Printer jam"));
    QVERIFY(second.has_value());
    QCOMPARE(*second, QStringLiteral("printer-jam-2"));
    // "new" is a page name in the editor, so it is never an id.
    const auto reserved = shelf.library->createBlank(QStringLiteral("New"));
    QVERIFY(reserved.has_value());
    QCOMPARE(*reserved, QStringLiteral("new-2"));
    QVERIFY(!shelf.library->createBlank(QStringLiteral("   ")).has_value());
    const std::optional<FlowOutline> outline = shelf.library->outline(*first);
    QVERIFY(outline.has_value());
    QCOMPARE(idsOf(outline->steps), QStringLiteral("start,finish"));
    QVERIFY(!outline->built_in);
}

void FlowLibraryTests::duplicateRemembersItsSource() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    QVERIFY(shelf.plantBuiltIn(kDiskCheck, minimalFlow()));
    const auto copy = shelf.library->duplicate(kDiskCheck);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QCOMPARE(*copy, QStringLiteral("disk-check-copy"));
    const std::optional<FlowOutline> outline = shelf.library->outline(*copy);
    QVERIFY(outline.has_value());
    QCOMPARE(outline->copied_from, kDiskCheck);
    QVERIFY(!outline->built_in);
    QCOMPARE(outline->name, QStringLiteral("Check the disk (copy)"));
    const auto again = shelf.library->duplicate(kDiskCheck);
    QVERIFY(again.has_value());
    QCOMPARE(*again, QStringLiteral("disk-check-copy-2"));
    // A copy of the user's own copy names that copy as its source.
    const auto of_copy = shelf.library->duplicate(*copy);
    QVERIFY(of_copy.has_value());
    const std::optional<FlowOutline> of_copy_outline = shelf.library->outline(*of_copy);
    QVERIFY(of_copy_outline.has_value());
    QCOMPARE(of_copy_outline->copied_from, *copy);
}

void FlowLibraryTests::builtInDeleteIsRefused() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    QVERIFY(shelf.plantBuiltIn(kDiskCheck, minimalFlow()));
    const auto removed = shelf.library->remove(kDiskCheck, QStringLiteral("not used here"));
    QVERIFY(!removed.has_value());
    QVERIFY2(removed.error().contains(QStringLiteral("built into S.A.K.")),
             qPrintable(removed.error()));
    QVERIFY(shelf.library->item(kDiskCheck).has_value());
}

void FlowLibraryTests::deleteNeedsAReason() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    const auto mine = shelf.library->createBlank(QStringLiteral("Old habit"));
    QVERIFY(mine.has_value());
    QVERIFY(!shelf.library->remove(*mine, QString()).has_value());
    QVERIFY(shelf.library->item(*mine).has_value());
    const auto removed = shelf.library->remove(*mine, QStringLiteral("replaced by the new one"));
    QVERIFY2(removed.has_value(), qPrintable(removed ? QString() : removed.error()));
    QVERIFY(!shelf.library->item(*mine).has_value());
}

void FlowLibraryTests::reviewListsEveryCommand() {
    Shelf from;
    QVERIFY(from.ready);
    QVERIFY(from.plantBuiltIn(kDiskCheck, twoCommandFlow()));
    const auto bytes = from.library->exportBytes(kDiskCheck);
    QVERIFY2(bytes.has_value(), qPrintable(bytes ? QString() : bytes.error()));
    Shelf to;
    QVERIFY(to.ready);
    const auto review = to.library->previewImport(*bytes);
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    QCOMPARE(review->commands.size(), 2);
    QCOMPARE(review->commands.at(0).command, QStringLiteral("Get-Volume"));
    QCOMPARE(review->commands.at(0).risk, QStringLiteral("read_only"));
    QCOMPARE(review->commands.at(1).command, QStringLiteral("Remove-Item C:\\Temp\\x"));
    QCOMPARE(review->commands.at(1).risk, QStringLiteral("system_change"));
    // S.A.K.'s own class for each: the read-only command reads, the removal changes the system.
    QCOMPARE(review->commands.at(0).policy_class, QStringLiteral("read_only"));
    QCOMPARE(review->commands.at(1).policy_class, QStringLiteral("system_change"));
    QVERIFY(!review->id_taken);
    QVERIFY(to.library->importIdProblem(review->flow_id).isEmpty());
    QVERIFY(!to.library->item(kDiskCheck).has_value());  // a review saves nothing
}

void FlowLibraryTests::reviewSortsEveryPart() {
    Shelf from;
    QVERIFY(from.ready);
    QVERIFY(from.plantBuiltInPart(QString::fromLatin1(kSamePartId), sameWordsPart()));
    QVERIFY(from.plantBuiltInPart(QString::fromLatin1(kDifferingPartId), minimalPart()));
    QVERIFY(from.plantBuiltInPart(QString::fromLatin1(kCommandPartId), commandPart()));
    QVERIFY(from.plantBuiltIn(kDiskCheck, flowUsingThreeParts()));
    const auto bytes = from.library->exportBytes(kDiskCheck);
    QVERIFY2(bytes.has_value(), qPrintable(bytes ? QString() : bytes.error()));
    Shelf to;
    QVERIFY(to.ready);
    QVERIFY(to.plantBuiltInPart(QString::fromLatin1(kSamePartId), sameWordsPart()));
    QVERIFY(to.plantBuiltInPart(QString::fromLatin1(kDifferingPartId), ourDifferingPart()));
    const auto review = to.library->previewImport(*bytes);
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    const QString renamed = QString::fromLatin1(kDifferingPartId) + QStringLiteral("-imported");
    QCOMPARE(review->parts_added, QStringList{QString::fromLatin1(kCommandPartId)});
    QCOMPARE(review->parts_renamed,
             QStringList{QString::fromLatin1(kDifferingPartId) + QStringLiteral(" -> ") + renamed});
    QCOMPARE(review->parts_reused, QStringList{QString::fromLatin1(kSamePartId)});
    // The command lives in the part, and the review shows it at the step that uses the part.
    QCOMPARE(review->commands.size(), 1);
    const FlowBundleCommand* clear = commandAt(*review, QStringLiteral("clear"));
    QVERIFY(clear != nullptr);
    QCOMPARE(clear->command, QString::fromLatin1(kPartCommand));
    QCOMPARE(clear->risk, QString::fromLatin1(kPartCommandClass));
    QCOMPARE(clear->policy_class, QString::fromLatin1(kPartCommandClass));
    const auto committed =
        to.library->commitImport(*review, kDiskCheck, QStringLiteral("x.sakflow"));
    QVERIFY2(committed.has_value(), qPrintable(committed ? QString() : committed.error()));
    const std::optional<FlowOutline> outline = to.library->outline(kDiskCheck);
    QVERIFY(outline.has_value());
    QCOMPARE(outline->parts,
             (QStringList{
                 QString::fromLatin1(kSamePartId), renamed, QString::fromLatin1(kCommandPartId)}));
}

void FlowLibraryTests::importClashNeverReplaces() {
    Shelf from;
    QVERIFY(from.ready);
    QVERIFY(from.plantBuiltIn(kDiskCheck, minimalFlow()));
    const auto bytes = from.library->exportBytes(kDiskCheck);
    QVERIFY(bytes.has_value());
    Shelf to;
    QVERIFY(to.ready);
    const auto mine = to.library->createBlank(QStringLiteral("Disk check"));
    QVERIFY(mine.has_value());
    QCOMPARE(*mine, kDiskCheck);
    const auto review = to.library->previewImport(*bytes);
    QVERIFY(review.has_value());
    QVERIFY(review->id_taken);
    QVERIFY(!to.library->importIdProblem(kDiskCheck).isEmpty());
    QVERIFY(
        !to.library->commitImport(*review, kDiskCheck, QStringLiteral("x.sakflow")).has_value());
    const std::optional<FlowLibraryItem> kept = to.library->item(kDiskCheck);
    QVERIFY(kept.has_value());
    QCOMPARE(kept->name, QStringLiteral("Disk check"));
    QVERIFY(!to.library->importIdProblem(QStringLiteral("Not An Id")).isEmpty());
    const QString renamed = to.library->freeId(kDiskCheck);
    QCOMPARE(renamed, QStringLiteral("disk-check-2"));
    const auto committed = to.library->commitImport(*review, renamed, QStringLiteral("x.sakflow"));
    QVERIFY2(committed.has_value(), qPrintable(committed ? QString() : committed.error()));
    const std::optional<FlowLibraryItem> still_kept = to.library->item(kDiskCheck);
    const std::optional<FlowLibraryItem> imported = to.library->item(renamed);
    QVERIFY(still_kept.has_value());
    QVERIFY(imported.has_value());
    QCOMPARE(still_kept->name, QStringLiteral("Disk check"));
    QCOMPARE(imported->name, QStringLiteral("Check the disk"));
}

void FlowLibraryTests::exportThenImportRoundTrips() {
    Shelf from;
    QVERIFY(from.ready);
    QVERIFY(from.plantBuiltIn(kDiskCheck, twoCommandFlow()));
    QTemporaryDir out;
    QTemporaryDir staging;
    QVERIFY(out.isValid() && staging.isValid());
    const QString path = out.filePath(QStringLiteral("disk-check.sakflow"));
    const auto exported = from.library->exportToFile(kDiskCheck, path, staging.path());
    QVERIFY2(exported.has_value(), qPrintable(exported ? QString() : exported.error()));
    // Built in the staging folder and moved into place: nothing is left behind there, and the
    // chosen folder holds only the finished file.
    QVERIFY(QDir(staging.path()).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden));
    QCOMPARE(QDir(out.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden),
             QStringList{QStringLiteral("disk-check.sakflow")});
    Shelf to;
    QVERIFY(to.ready);
    const auto review = to.library->previewImportFile(path);
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    const auto committed =
        to.library->commitImport(*review, review->flow_id, QStringLiteral("disk-check.sakflow"));
    QVERIFY2(committed.has_value(), qPrintable(committed ? QString() : committed.error()));
    const std::optional<FlowOutline> original = from.library->outline(kDiskCheck);
    const std::optional<FlowOutline> imported = to.library->outline(kDiskCheck);
    QVERIFY(original.has_value() && imported.has_value());
    QVERIFY(!imported->built_in);
    QCOMPARE(imported->name, original->name);
    QCOMPARE(idsOf(imported->steps), idsOf(original->steps));
    for (qsizetype index = 0; index < original->steps.size(); ++index) {
        QCOMPARE(imported->steps.at(index).command, original->steps.at(index).command);
        QCOMPARE(imported->steps.at(index).risk, original->steps.at(index).risk);
    }
    QVERIFY2(imported->origin.startsWith(QStringLiteral("Imported from disk-check.sakflow")),
             qPrintable(imported->origin));
    QVERIFY(!to.library->previewImportFile(out.filePath(QStringLiteral("missing.sakflow")))
                 .has_value());
}

void FlowLibraryTests::exportRefusesAnotherSuffix() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    QVERIFY(shelf.plantBuiltIn(kDiskCheck, minimalFlow()));
    QTemporaryDir out;
    const QString path = out.filePath(QStringLiteral("disk-check.json"));
    QTemporaryDir staging;
    QVERIFY(staging.isValid());
    // A real staging folder, so the suffix is the only reason left to refuse.
    QVERIFY(!shelf.library->exportToFile(kDiskCheck, path, staging.path()).has_value());
    QVERIFY(!QFile::exists(path));
}

void FlowLibraryTests::exportRefusesWithoutARunFolder() {
    Shelf shelf;
    QVERIFY(shelf.ready);
    QVERIFY(shelf.plantBuiltIn(kDiskCheck, minimalFlow()));
    QTemporaryDir out;
    QVERIFY(out.isValid());
    const QString path = out.filePath(QStringLiteral("disk-check.sakflow"));
    const auto exported = shelf.library->exportToFile(kDiskCheck, path, QString());
    QVERIFY(!exported.has_value());
    QVERIFY2(exported.error().contains(QStringLiteral("temporary folder is not set up")),
             qPrintable(exported.error()));
    QVERIFY(QDir(out.path()).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden));
}

void FlowLibraryTests::withoutAStoreEveryChangeIsRefused() {
    QTemporaryDir built_in;
    const QString why = QStringLiteral("the data folder is read-only");
    FlowLibrary library(built_in.path(), nullptr, FlowLintContext{}, why);
    QVERIFY(!library.canWrite());
    const auto created = library.createBlank(QStringLiteral("Anything"));
    QVERIFY(!created.has_value());
    QCOMPARE(created.error(), why);
    QCOMPARE(library.importIdProblem(QStringLiteral("anything")), why);
    QVERIFY(library.items().isEmpty());
}

// Viewing creates nothing (owner ruling, 2026-11-20): with no data/flows yet the library lists the
// built-ins, keeps changes allowed, and leaves the folder alone, checking an import id included;
// the first save makes the store and succeeds.
void FlowLibraryTests::aStoreNotThereYetIsMadeByTheFirstSave() {
    QTemporaryDir built_in;
    QTemporaryDir data;
    QVERIFY(built_in.isValid() && data.isValid());
    QVERIFY(writeBuiltIn(built_in, kDiskCheck, minimalFlow()));
    const QString folder = QDir(data.path()).filePath(QStringLiteral("flows"));
    const auto library = FlowLibrary::openAt(built_in.path(), storeIn(data.path()), {});
    QVERIFY2(!QFileInfo::exists(folder), "opening the library made the workflow folder");
    QVERIFY(listsOnlyTheBuiltIn(*library));
    QVERIFY(library->canWrite());
    QVERIFY(library->storeError().isEmpty());
    QVERIFY(library->loadProblems().isEmpty());
    QVERIFY(library->importIdProblem(QStringLiteral("shop-check")).isEmpty());
    QVERIFY2(!QFileInfo::exists(folder), "checking an import id made the workflow folder");

    const auto made = library->createBlank(QStringLiteral("Shop check"));
    QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error()));
    QVERIFY(QFileInfo(QDir(folder).filePath(QStringLiteral("store/flows"))).isDir());
    QVERIFY(QFileInfo(QDir(folder).filePath(QStringLiteral("history"))).isDir());
    const std::optional<FlowLibraryItem> mine = library->item(*made);
    QVERIFY(mine.has_value());
    QVERIFY(!mine.value_or(FlowLibraryItem{.id = {}, .name = {}, .group = {}, .built_in = true})
                 .built_in);
    QCOMPARE(library->items().size(), 2);
}

// The Export dialog's folder (flows/exports) can be there before anything is saved; it is no
// store, so viewing still makes none, and the first change (a duplicate of a built-in) does.
void FlowLibraryTests::exportsAloneAreNoStore() {
    QTemporaryDir built_in;
    QTemporaryDir data;
    QVERIFY(built_in.isValid() && data.isValid());
    QVERIFY(writeBuiltIn(built_in, kDiskCheck, minimalFlow()));
    QVERIFY(QDir(data.path()).mkpath(QStringLiteral("flows/exports")));
    const QString store = QDir(data.path()).filePath(QStringLiteral("flows/store"));
    const auto library = FlowLibrary::openAt(built_in.path(), storeIn(data.path()), {});
    QVERIFY2(!QFileInfo::exists(store), "opening the library made the store");
    QVERIFY(listsOnlyTheBuiltIn(*library));
    QVERIFY(library->canWrite());
    const auto copy = library->duplicate(kDiskCheck);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QVERIFY(QFileInfo(QDir(store).filePath(QStringLiteral("flows"))).isDir());
    QCOMPARE(library->items().size(), 2);
}

// Fail closed, as before: a junction or a file where data/flows goes is refused when the library
// opens, never followed, and nothing is written through it.
void FlowLibraryTests::aLinkOrAFileWhereTheStoreGoesIsRefused() {
    const QByteArray canary("still here");
    QTemporaryDir built_in;
    QTemporaryDir temp;
    QVERIFY(built_in.isValid() && temp.isValid());
    QVERIFY(writeBuiltIn(built_in, kDiskCheck, minimalFlow()));
    const QString linked = temp.filePath(QStringLiteral("linked"));
    const QString elsewhere = temp.filePath(QStringLiteral("elsewhere"));
    QVERIFY(QDir().mkpath(linked));
    QVERIFY(sak::test::createCanary(elsewhere, QStringLiteral("canary.txt"), canary));
    QVERIFY(QDir(elsewhere).mkpath(QStringLiteral("store")));
    QVERIFY(sak::test::createJunction(
        QDir::toNativeSeparators(QDir(linked).filePath(QStringLiteral("flows"))), elsewhere));
    const QString filed = temp.filePath(QStringLiteral("filed"));
    QVERIFY(QDir().mkpath(filed));
    QFile file(QDir(filed).filePath(QStringLiteral("flows")));
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write("not a folder") > 0);
    file.close();
    for (const QString& data : {linked, filed}) {
        const auto library = FlowLibrary::openAt(built_in.path(), storeIn(data), {});
        QVERIFY2(!library->canWrite(), qPrintable(data));
        QVERIFY2(!library->storeError().isEmpty(), qPrintable(data));
        QVERIFY(listsOnlyTheBuiltIn(*library));
        QVERIFY(!library->createBlank(QStringLiteral("Anything")).has_value());
    }
    QVERIFY(sak::test::canaryIntact(elsewhere, QStringLiteral("canary.txt"), canary));
    QVERIFY(!QFileInfo::exists(QDir(elsewhere).filePath(QStringLiteral("store/flows"))));
}

void FlowLibraryTests::appContextKnowsTheProgramsActions() {
    const std::shared_ptr<sak::QuickActionController> quick = sak::createAppQuickActionController();
    QVERIFY(quick != nullptr);
    const FlowLintContext context = appFlowLintContext(*quick);
    QVERIFY(static_cast<bool>(context.action_lookup));
    QVERIFY(context.action_lookup(QStringLiteral("diagnostics.smart_scan")).has_value());
    QVERIFY(context.action_lookup(QStringLiteral("action.verify_system_files")).has_value());
    QVERIFY(!context.action_lookup(QStringLiteral("diagnostics.no_such_action")).has_value());
    // A changing action keeps the flags the risk class is read from.
    const std::optional<sak::AppActionDescriptor> uninstall =
        context.action_lookup(QStringLiteral("software.uninstall_program"));
    QVERIFY(uninstall.has_value());
    QVERIFY(!uninstall->read_only);
    QVERIFY(uninstall->mutating);
    QVERIFY(uninstall->destructive);
    QVERIFY(!uninstall->catastrophic);
}

QTEST_GUILESS_MAIN(FlowLibraryTests)
#include "test_flow_library.moc"
