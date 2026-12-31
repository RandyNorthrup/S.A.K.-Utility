// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The technician's own workflows from the old format, converted into the workflow store the first
// time the Workflows library opens (FlowLibrary::convertLegacyWorkflows): a converted one is
// saved with a change note and its file moved to data/flows/legacy/; one that fails is listed in
// data/flows/conversion-report.json with its reason and its file stays; a second start converts
// nothing twice; an old built-in's id is not converted again; nothing is written outside the data
// folder, even through a junction; and a missing old folder creates nothing. Every folder is a
// temporary one laid out as S.A.K.'s data folder.

#include "sak/flow/flow_library.h"

#include "../support/junction_fixture.h"
#include "flow_test_support.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>

#include <expected>
#include <memory>
#include <optional>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const QString kOldFile = QStringLiteral("print_queue_check.json");
const QString kOldId = QStringLiteral("print_queue_check");
const QString kNewId = QStringLiteral("print-queue-check");

/// An old workflow file as the old engine kept one: a PowerShell step running @p command, then a
/// step the AI did, with the inputs @p inputs.
QByteArray oldWorkflow(const QString& id,
                       const QString& command = QStringLiteral("Get-Service Spooler"),
                       const QJsonArray& inputs = {}) {
    const QJsonObject scan{
        {QStringLiteral("id"), QStringLiteral("check_spooler")},
        {QStringLiteral("type"), QStringLiteral("tool_action")},
        {QStringLiteral("tool"), QStringLiteral("run_powershell")},
        {QStringLiteral("operation"), QStringLiteral("diagnose")},
        {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("command"), command}}},
        {QStringLiteral("risk"), QStringLiteral("read_only")},
        {QStringLiteral("prompt"), QStringLiteral("Check the print spooler.")},
        {QStringLiteral("completion"), QStringLiteral("The spooler's state is known.")},
    };
    const QJsonObject report{
        {QStringLiteral("id"), QStringLiteral("report")},
        {QStringLiteral("type"), QStringLiteral("delegate")},
        {QStringLiteral("agent"), QStringLiteral("writer")},
        {QStringLiteral("prompt"), QStringLiteral("Write down what was found.")},
        {QStringLiteral("completion"), QStringLiteral("The findings are written down.")},
    };
    const QJsonObject workflow{
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("id"), id},
        {QStringLiteral("title"), QStringLiteral("Print queue check")},
        {QStringLiteral("role"), QStringLiteral("Technician")},
        {QStringLiteral("category"), QStringLiteral("Diagnostics")},
        {QStringLiteral("description"), QStringLiteral("Reads the print spooler's state.")},
        {QStringLiteral("starter_prompt"), QStringLiteral("Check the print queue.")},
        {QStringLiteral("required_inputs"), inputs},
        {QStringLiteral("agents"),
         QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("writer")},
                                {QStringLiteral("model_policy"), QStringLiteral("writer")}}}},
        {QStringLiteral("phases"), QJsonArray{scan, report}},
        {QStringLiteral("acceptance_criteria"),
         QJsonArray{QStringLiteral("The spooler's state is reported.")}},
    };
    return QJsonDocument(workflow).toJson();
}

/// The store in flows/ under @p data, opened as the program opens data/flows (as
/// test_flow_library opens it): the folder above held, flows/ created when missing.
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

bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// A temporary data folder (data/ai/workflows for the old engine, data/flows for the store), a
/// built-in folder, and a library over both.
struct Stage {
    QTemporaryDir root;
    QTemporaryDir built_in;
    QString data;
    QString old_folder;
    QString flows;
    std::unique_ptr<FlowLibrary> library;
    bool ready{false};

    explicit Stage(bool with_old_folder = true)
        : data(QDir::toNativeSeparators(root.filePath(QStringLiteral("data"))))
        , old_folder(QDir::toNativeSeparators(data + QStringLiteral("/ai/workflows")))
        , flows(QDir::toNativeSeparators(data + QStringLiteral("/flows"))) {
        const QString folder = with_old_folder ? old_folder : data;
        ready = root.isValid() && built_in.isValid() && QDir().mkpath(folder) &&
                QDir(built_in.path()).mkpath(QStringLiteral("flows"));
        reopen();
    }

    /// A new start: the library opened again over the same folders.
    void reopen() {
        library.reset();
        library = FlowLibrary::openAt(built_in.path(), storeIn(data), FlowLintContext{});
    }

    bool plantOld(const QString& name, const QByteArray& bytes) const {
        return writeFile(QDir(old_folder).filePath(name), bytes);
    }

    void convert() { library->convertLegacyWorkflows(old_folder); }

    [[nodiscard]] const FlowLegacyMigration& done() const { return library->legacyConversion(); }

    [[nodiscard]] QJsonObject report() const {
        return QJsonDocument::fromJson(readFile(QDir(flows).filePath(
                                           QString::fromLatin1(FlowLegacyMigration::kReportName))))
            .object();
    }

    /// The journal's changes of workflow @p id, oldest first.
    [[nodiscard]] QVector<QJsonObject> changesOf(const QString& id) const {
        QVector<QJsonObject> out;
        const QByteArray journal =
            readFile(QDir(flows).filePath(QStringLiteral("history/changes.jsonl")));
        for (const QByteArray& line : journal.split('\n')) {
            const QJsonObject change = QJsonDocument::fromJson(line).object();
            if (change.value(QStringLiteral("id")).toString() == id) {
                out.append(change);
            }
        }
        return out;
    }

    [[nodiscard]] bool oldFileThere(const QString& name) const {
        return QFileInfo::exists(QDir(old_folder).filePath(name));
    }
};

/// The report entry of @p list (an array of the report) for the old file @p file.
QJsonObject entryFor(const QJsonObject& report, const char* list, const QString& file) {
    for (const QJsonValue item : report.value(QLatin1String(list)).toArray()) {
        if (item.toObject().value(QStringLiteral("file")).toString() == file) {
            return item.toObject();
        }
    }
    return {};
}

}  // namespace

class FlowLegacyMigrationTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aUserWorkflowLandsInTheStoreAndItsFileMovesToLegacy();
    void aFailingWorkflowIsReportedAndItsFileStays();
    void runningTwiceConvertsNothingTwice();
    void anOldBuiltInsIdIsNotConvertedAgain();
    void nothingIsWrittenOutsideTheDataFolder();
    void aMissingOrEmptyOldFolderCreatesNothing();
};

void FlowLegacyMigrationTests::aUserWorkflowLandsInTheStoreAndItsFileMovesToLegacy() {
    Stage stage;
    QVERIFY(stage.ready);
    QVERIFY(stage.plantOld(kOldFile, oldWorkflow(kOldId)));

    stage.convert();

    QVERIFY2(stage.done().not_converted.isEmpty(), qPrintable(stage.done().notes().join(u'\n')));
    QCOMPARE(stage.done().converted.size(), 1);
    QCOMPARE(stage.done().converted.first().flow_id, kNewId);
    const std::optional<FlowOpened> opened = stage.library->open(kNewId);
    QVERIFY(opened.has_value());
    QVERIFY(!opened->built_in);
    QCOMPARE(opened->document.value(QStringLiteral("name")).toString(),
             QStringLiteral("Print queue check"));
    // The store's journal says where it came from.
    const QVector<QJsonObject> changes = stage.changesOf(kNewId);
    QCOMPARE(changes.size(), 1);
    QCOMPARE(changes.first().value(QStringLiteral("by")).toString(),
             QString::fromLatin1(FlowLegacyMigration::kChangedBy));
    QVERIFY2(changes.first()
                 .value(QStringLiteral("reason"))
                 .toString()
                 .contains(QStringLiteral("converted from the old workflow file ") + kOldFile),
             qPrintable(changes.first().value(QStringLiteral("reason")).toString()));
    // The old file left the old folder for legacy/, and the report says so.
    QVERIFY(!stage.oldFileThere(kOldFile));
    QVERIFY(QFileInfo::exists(QDir(stage.flows).filePath(QStringLiteral("legacy/") + kOldFile)));
    QCOMPARE(stage.done().converted.first().moved_to, QStringLiteral("legacy/") + kOldFile);
    const QJsonObject converted = entryFor(stage.report(), "converted", kOldFile);
    QCOMPARE(converted.value(QStringLiteral("workflow")).toString(), kNewId);
    QCOMPARE(converted.value(QStringLiteral("id")).toString(), kOldId);
}

void FlowLegacyMigrationTests::aFailingWorkflowIsReportedAndItsFileStays() {
    Stage stage;
    QVERIFY(stage.ready);
    // A placeholder outside a single-quoted literal: the check refuses the converted command.
    const QJsonArray inputs{QJsonObject{{QStringLiteral("id"), QStringLiteral("service")},
                                        {QStringLiteral("label"), QStringLiteral("Service")},
                                        {QStringLiteral("type"), QStringLiteral("string")},
                                        {QStringLiteral("required"), true}}};
    const QString unsafe = QStringLiteral("restart_spooler.json");
    QVERIFY(stage.plantOld(unsafe,
                           oldWorkflow(QStringLiteral("restart_spooler"),
                                       QStringLiteral("Restart-Service ${service}"),
                                       inputs)));
    const QString broken = QStringLiteral("broken.json");
    QVERIFY(stage.plantOld(broken, "{ not json"));

    stage.convert();

    QVERIFY(stage.done().converted.isEmpty());
    QCOMPARE(stage.done().not_converted.size(), 2);
    const QJsonObject report = stage.report();
    const QJsonObject refused = entryFor(report, "not_converted", unsafe);
    QCOMPARE(refused.value(QStringLiteral("id")).toString(), QStringLiteral("restart_spooler"));
    QCOMPARE(refused.value(QStringLiteral("title")).toString(),
             QStringLiteral("Print queue check"));
    QVERIFY2(refused.value(QStringLiteral("reason"))
                 .toString()
                 .contains(QStringLiteral("the check found")),
             qPrintable(refused.value(QStringLiteral("reason")).toString()));
    const QJsonObject unreadable = entryFor(report, "not_converted", broken);
    QCOMPARE(unreadable.value(QStringLiteral("id")).toString(), QString());
    QVERIFY2(unreadable.value(QStringLiteral("reason"))
                 .toString()
                 .contains(QStringLiteral("not a workflow file")),
             qPrintable(unreadable.value(QStringLiteral("reason")).toString()));
    // Nothing is dropped: both files stay, nothing was saved and nothing moved.
    QVERIFY(stage.oldFileThere(unsafe));
    QVERIFY(stage.oldFileThere(broken));
    QVERIFY(!stage.library->open(QStringLiteral("restart-spooler")).has_value());
    QVERIFY(!QFileInfo::exists(QDir(stage.flows).filePath(QStringLiteral("legacy/") + unsafe)));
    QVERIFY(stage.done().notes().join(u'\n').contains(
        QStringLiteral("Did not convert the old workflow file ") + broken));
}

void FlowLegacyMigrationTests::runningTwiceConvertsNothingTwice() {
    Stage stage;
    QVERIFY(stage.ready);
    QVERIFY(stage.plantOld(kOldFile, oldWorkflow(kOldId)));
    stage.convert();
    QCOMPARE(stage.done().converted.size(), 1);

    // The next start: the converted file is gone from the old folder, so nothing happens.
    stage.reopen();
    stage.convert();
    QVERIFY(stage.done().converted.isEmpty());
    QVERIFY(stage.done().not_converted.isEmpty());

    // A start that saved the workflow but could not move its file finds the file again: it is
    // moved now, beside the first, and not saved a second time.
    QVERIFY(stage.plantOld(kOldFile, oldWorkflow(kOldId)));
    stage.reopen();
    stage.convert();
    QVERIFY2(stage.done().not_converted.isEmpty(), qPrintable(stage.done().notes().join(u'\n')));
    QCOMPARE(stage.done().converted.size(), 1);
    QVERIFY(stage.done().converted.first().note.contains(QStringLiteral("earlier start")));
    QCOMPARE(stage.done().converted.first().moved_to,
             QStringLiteral("legacy/print_queue_check-2.json"));
    QCOMPARE(stage.changesOf(kNewId).size(), 1);
    QVERIFY(!stage.oldFileThere(kOldFile));
}

void FlowLegacyMigrationTests::anOldBuiltInsIdIsNotConvertedAgain() {
    Stage stage;
    QVERIFY(stage.ready);
    // The Workflows tab's own built-in that replaces the old built-in of that id.
    QVERIFY(
        writeFile(QDir(stage.built_in.path())
                      .filePath(QStringLiteral("flows/") + kNewId + QStringLiteral(".json")),
                  FlowSchema::canonicalBytes(FlowCollection::Flows,
                                             minimalFlow(QStringLiteral("Print queue check")))));
    stage.reopen();
    QVERIFY(stage.plantOld(kOldFile, oldWorkflow(kOldId)));

    stage.convert();

    QVERIFY(stage.done().converted.isEmpty());
    QCOMPARE(stage.done().not_converted.size(), 1);
    QVERIFY2(stage.done().not_converted.first().reason.contains(
                 QStringLiteral("built-in workflow")),
             qPrintable(stage.done().not_converted.first().reason));
    QVERIFY(stage.oldFileThere(kOldFile));
    const std::optional<FlowOpened> opened = stage.library->open(kNewId);
    QVERIFY(opened.has_value());
    QVERIFY(opened->built_in);
    QVERIFY(stage.changesOf(kNewId).isEmpty());
}

void FlowLegacyMigrationTests::nothingIsWrittenOutsideTheDataFolder() {
    Stage stage;
    QVERIFY(stage.ready);
    // data/flows/legacy is a junction to a folder outside the data folder.
    const QString canary = QDir::toNativeSeparators(stage.root.filePath(QStringLiteral("canary")));
    QVERIFY(QDir().mkpath(canary));
    QVERIFY(QDir().mkpath(stage.flows));
    QVERIFY(
        sak::test::createJunction(QDir(stage.flows).filePath(QStringLiteral("legacy")), canary));
    stage.reopen();
    QVERIFY(stage.plantOld(kOldFile, oldWorkflow(kOldId)));

    stage.convert();

    // Saved, but the file is not moved through the junction: it stays, and the note says why.
    QCOMPARE(stage.done().converted.size(), 1);
    QVERIFY(stage.done().converted.first().moved_to.isEmpty());
    QVERIFY(!stage.done().converted.first().note.isEmpty());
    QVERIFY(stage.oldFileThere(kOldFile));
    QVERIFY(
        QDir(canary).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty());
    // Beside the data folder there is only the canary.
    QCOMPARE(QDir(stage.root.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name),
             (QStringList{QStringLiteral("canary"), QStringLiteral("data")}));
}

void FlowLegacyMigrationTests::aMissingOrEmptyOldFolderCreatesNothing() {
    Stage missing(false);
    QVERIFY(missing.ready);
    missing.convert();
    QVERIFY2(missing.done().notes().isEmpty(), qPrintable(missing.done().notes().join(u'\n')));
    QVERIFY(!QFileInfo::exists(missing.flows));

    Stage empty;
    QVERIFY(empty.ready);
    empty.convert();
    QVERIFY(empty.done().notes().isEmpty());
    QVERIFY(!QFileInfo::exists(empty.flows));
}

QTEST_GUILESS_MAIN(FlowLegacyMigrationTests)
#include "test_flow_legacy_migration.moc"
