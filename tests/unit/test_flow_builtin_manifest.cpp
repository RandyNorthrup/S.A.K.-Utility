// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flow_builtin_manifest.cpp
/// @brief The built-in manifest (resources/flows/builtin-manifest.json) against the built-ins
/// compiled in: every document and every command step pinned, nothing pinned that is not there,
/// the generator's hashing rules, every kind of difference found, and a malformed manifest
/// refused.

#include "sak/flow/flow_builtin_manifest.h"
#include "sak/flow/flow_catalog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>

#include <optional>
#include <utility>

using namespace sak::flow;

namespace {

/// SHA-256 of "abc" (FIPS 180-2, appendix B.1).
constexpr const char* kAbcSha256 =
    "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr const char* kZeroSha256 =
    "0000000000000000000000000000000000000000000000000000000000000000";

QString builtInRoot() {
    return QString::fromLatin1(FlowCatalog::kBuiltInRoot);
}

QByteArray readAll(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("cannot read %s", qPrintable(path));
    }
    return file.readAll();
}

void writeAll(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(bytes) != bytes.size()) {
        qFatal("cannot write %s", qPrintable(path));
    }
}

FlowBuiltinManifest compiledManifest() {
    const auto manifest = FlowBuiltinManifest::load();
    if (!manifest) {
        qFatal("the compiled-in manifest does not load: %s", qPrintable(manifest.error()));
    }
    return *manifest;
}

/// A copy of the compiled-in built-ins under @p dir (<dir>/flows, <dir>/parts).
void copyBuiltIns(const QTemporaryDir& dir) {
    for (const FlowCollection collection : allCollections()) {
        const QString name = collectionName(collection);
        const QDir source(builtInRoot() + u'/' + name);
        if (!QDir(dir.path()).mkpath(name)) {
            qFatal("cannot make %s", qPrintable(name));
        }
        for (const QString& file : source.entryList({QStringLiteral("*.json")}, QDir::Files)) {
            writeAll(dir.filePath(name + u'/' + file), readAll(source.filePath(file)));
        }
    }
}

/// The first pinned step of the compiled-in manifest, with its document.
std::pair<FlowPinnedDocument, FlowPinnedStep> firstPinnedStep(const FlowBuiltinManifest& manifest) {
    std::optional<std::pair<FlowPinnedDocument, FlowPinnedStep>> found;
    for (const FlowPinnedDocument& document : manifest.documents()) {
        if (!found && !document.steps.isEmpty()) {
            found.emplace(document, document.steps.first());
        }
    }
    if (!found) {
        qFatal("the manifest pins no step");
    }
    return *found;
}

/// A shell step of a built-in, as the catalog loads it: a workflow's node, or a part itself (with
/// an empty node id).
struct ShellStep {
    FlowCollection collection{FlowCollection::Flows};
    QString id;
    QString node;
    QString command;
};

QVector<ShellStep> builtInShellSteps() {
    const FlowCatalog catalog(builtInRoot(), nullptr);
    QVector<ShellStep> out;
    for (const FlowCollection collection : allCollections()) {
        for (const FlowCatalogEntry& entry : catalog.entries(collection)) {
            const QJsonArray nodes = collection == FlowCollection::Parts
                                         ? QJsonArray{entry.document}
                                         : entry.document.value(QStringLiteral("nodes")).toArray();
            for (const QJsonValue& value : nodes) {
                const QJsonObject node = value.toObject();
                const QJsonObject action = node.value(QStringLiteral("action")).toObject();
                if (action.value(QStringLiteral("tool")).toString() !=
                    QStringLiteral("run_powershell")) {
                    continue;
                }
                out.append({.collection = collection,
                            .id = entry.id,
                            .node = collection == FlowCollection::Parts
                                        ? QString()
                                        : node.value(QStringLiteral("id")).toString(),
                            .command = action.value(QStringLiteral("args"))
                                           .toObject()
                                           .value(QStringLiteral("command"))
                                           .toString()});
            }
        }
    }
    return out;
}

QByteArray manifestWith(const QJsonArray& documents, int format = FlowBuiltinManifest::kFormat) {
    return QJsonDocument(QJsonObject{{QStringLiteral("format"), format},
                                     {QStringLiteral("hash"), QStringLiteral("sha256")},
                                     {QStringLiteral("documents"), documents}})
        .toJson();
}

QJsonObject pinnedDocument(const QString& id, const QJsonArray& steps) {
    return QJsonObject{{QStringLiteral("collection"), QStringLiteral("flows")},
                       {QStringLiteral("id"), id},
                       {QStringLiteral("sha256"), QString::fromLatin1(kZeroSha256)},
                       {QStringLiteral("steps"), steps}};
}

QJsonObject pinnedStep(const QString& node, const QString& hash) {
    return QJsonObject{{QStringLiteral("node"), node},
                       {QStringLiteral("tool"), QStringLiteral("run_powershell")},
                       {QStringLiteral("command_sha256"), hash},
                       {QStringLiteral("fills_inputs"), false}};
}

QString joined(const QStringList& lines) {
    return lines.join(u'\n');
}

}  // namespace

class FlowBuiltinManifestTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void compiledBuiltInsMatchTheManifest();
    void everyBuiltInShellStepIsPinned();
    void inputFilledStepCarriesNoProvenance();
    void manifestHashIsOfItsBytes();
    void hashesFollowTheGeneratorRules();
    void changedCommandIsFound();
    void changedDocumentIsFound();
    void unpinnedAndMissingDocumentsAreFound();
    void malformedManifestIsRefused();
};

void FlowBuiltinManifestTests::compiledBuiltInsMatchTheManifest() {
    const FlowBuiltinManifest manifest = compiledManifest();
    QVERIFY(!manifest.documents().isEmpty());
    const QStringList problems = manifest.verify(builtInRoot());
    QVERIFY2(problems.isEmpty(), qPrintable(joined(problems)));
}

// Every shell step of every built-in, as the catalog loads it, is pinned with its command's hash.
void FlowBuiltinManifestTests::everyBuiltInShellStepIsPinned() {
    const FlowBuiltinManifest manifest = compiledManifest();
    const QVector<ShellStep> steps = builtInShellSteps();
    QVERIFY(!steps.isEmpty());
    bool part_seen = false;
    for (const ShellStep& step : steps) {
        const FlowPinnedStep* pinned = manifest.findStep(step.collection, step.id, step.node);
        QVERIFY2(pinned != nullptr, qPrintable(step.id + u' ' + step.node));
        QCOMPARE(pinned->command_sha256, FlowBuiltinManifest::commandSha256(step.command));
        QCOMPARE(pinned->fills_inputs, step.command.contains(QStringLiteral("${")));
        part_seen = part_seen || step.collection == FlowCollection::Parts;
    }
    QVERIFY(part_seen);  // a part is itself one step, pinned with an empty node id
    QVERIFY(manifest.findStep(FlowCollection::Flows,
                              QStringLiteral("no-such-flow"),
                              QStringLiteral("scan")) == nullptr);
}

// A built-in step that fills ${inputs} never carries provenance, not even with its template text;
// a step that fills none carries it only for its pinned command byte for byte.
void FlowBuiltinManifestTests::inputFilledStepCarriesNoProvenance() {
    const FlowBuiltinManifest manifest = compiledManifest();
    int filled = 0;
    int plain = 0;
    for (const ShellStep& step : builtInShellSteps()) {
        const std::optional<FlowCommandProvenance> provenance =
            manifest.provenanceFor(step.collection, step.id, step.node, step.command);
        if (step.command.contains(QStringLiteral("${"))) {
            ++filled;
            QVERIFY2(!provenance.has_value(), qPrintable(step.id + u' ' + step.node));
            continue;
        }
        ++plain;
        QVERIFY2(provenance.has_value(), qPrintable(step.id + u' ' + step.node));
        QCOMPARE(provenance->manifest_sha256, manifest.sha256());
        QCOMPARE(provenance->command_sha256, FlowBuiltinManifest::commandSha256(step.command));
        QVERIFY(!manifest
                     .provenanceFor(
                         step.collection, step.id, step.node, step.command + QStringLiteral(" "))
                     .has_value());
    }
    QVERIFY(filled > 0);
    QVERIFY(plain > 0);
    QVERIFY(!manifest
                 .provenanceFor(FlowCollection::Flows,
                                QStringLiteral("no-such-flow"),
                                QStringLiteral("scan"),
                                QStringLiteral("Get-Date"))
                 .has_value());
}

// The manifest's own hash is of its bytes exactly as compiled in: what CMake pins.
void FlowBuiltinManifestTests::manifestHashIsOfItsBytes() {
    const QByteArray bytes = readAll(QString::fromLatin1(FlowBuiltinManifest::kResourcePath));
    const QString expected =
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    QCOMPARE(compiledManifest().sha256(), expected);
}

void FlowBuiltinManifestTests::hashesFollowTheGeneratorRules() {
    QCOMPARE(FlowBuiltinManifest::commandSha256(QStringLiteral("abc")),
             QString::fromLatin1(kAbcSha256));
    QCOMPARE(FlowBuiltinManifest::documentSha256("abc"), QString::fromLatin1(kAbcSha256));
    // A checkout that converts line endings ships the same document.
    QCOMPARE(FlowBuiltinManifest::documentSha256("{\r\n \"a\": 1\r\n}\r\n"),
             FlowBuiltinManifest::documentSha256("{\n \"a\": 1\n}\n"));
    QVERIFY(FlowBuiltinManifest::documentSha256("a\rb") !=
            FlowBuiltinManifest::documentSha256("a\nb"));

    const QJsonObject document{
        {QStringLiteral("nodes"),
         QJsonArray{
             QJsonObject{
                 {QStringLiteral("id"), QStringLiteral("scan")},
                 {QStringLiteral("action"),
                  QJsonObject{{QStringLiteral("tool"), QStringLiteral("run_powershell")},
                              {QStringLiteral("args"),
                               QJsonObject{{QStringLiteral("command"), QStringLiteral("abc")}}}}}},
             QJsonObject{
                 {QStringLiteral("id"), QStringLiteral("install")},
                 {QStringLiteral("action"),
                  QJsonObject{{QStringLiteral("tool"), QStringLiteral("sak_package_manager")},
                              {QStringLiteral("args"),
                               QJsonObject{{QStringLiteral("package_id"), QStringLiteral("x")}}}}}},
             QJsonObject{{QStringLiteral("id"), QStringLiteral("fill")},
                         {QStringLiteral("action"),
                          QJsonObject{{QStringLiteral("tool"), QStringLiteral("run_powershell")},
                                      {QStringLiteral("args"),
                                       QJsonObject{{QStringLiteral("command"),
                                                    QStringLiteral("Get-Item ${path}")}}}}}},
         }}};
    const QVector<FlowPinnedStep> steps = FlowBuiltinManifest::commandSteps(FlowCollection::Flows,
                                                                            document);
    QCOMPARE(steps.size(), 2);  // the package step runs no command text
    QCOMPARE(steps.at(0).node, QStringLiteral("scan"));
    QCOMPARE(steps.at(0).command_sha256, QString::fromLatin1(kAbcSha256));
    QVERIFY(!steps.at(0).fills_inputs);
    QCOMPARE(steps.at(1).node, QStringLiteral("fill"));
    QVERIFY(steps.at(1).fills_inputs);

    // A part is itself one step: its command is pinned with an empty node id.
    const QJsonObject part{
        {QStringLiteral("kind"), QStringLiteral("step")},
        {QStringLiteral("action"),
         QJsonObject{{QStringLiteral("tool"), QStringLiteral("run_powershell")},
                     {QStringLiteral("args"),
                      QJsonObject{{QStringLiteral("command"), QStringLiteral("abc")}}}}}};
    const QVector<FlowPinnedStep> part_steps =
        FlowBuiltinManifest::commandSteps(FlowCollection::Parts, part);
    QCOMPARE(part_steps.size(), 1);
    QVERIFY(part_steps.at(0).node.isEmpty());
    QCOMPARE(part_steps.at(0).command_sha256, QString::fromLatin1(kAbcSha256));
}

// One command changed and the document's hash updated to match: the step is still found.
void FlowBuiltinManifestTests::changedCommandIsFound() {
    const FlowBuiltinManifest manifest = compiledManifest();
    const auto [document, step] = firstPinnedStep(manifest);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    copyBuiltIns(dir);
    QVERIFY(manifest.verify(dir.path()).isEmpty());

    const QString path = dir.filePath(collectionName(document.collection) + u'/' + document.id +
                                      QStringLiteral(".json"));
    QJsonObject json = QJsonDocument::fromJson(readAll(path)).object();
    QJsonArray nodes = json.value(QStringLiteral("nodes")).toArray();
    for (qsizetype index = 0; index < nodes.size(); ++index) {
        QJsonObject node = nodes.at(index).toObject();
        if (node.value(QStringLiteral("id")).toString() != step.node) {
            continue;
        }
        QJsonObject action = node.value(QStringLiteral("action")).toObject();
        QJsonObject args = action.value(QStringLiteral("args")).toObject();
        args.insert(QStringLiteral("command"),
                    args.value(QStringLiteral("command")).toString() +
                        QStringLiteral("; Get-Date"));
        action.insert(QStringLiteral("args"), args);
        node.insert(QStringLiteral("action"), action);
        nodes.replace(index, node);
    }
    json.insert(QStringLiteral("nodes"), nodes);
    writeAll(path, QJsonDocument(json).toJson());

    const QStringList problems = manifest.verify(dir.path());
    const QString where = collectionName(document.collection) + u'/' + document.id;
    QVERIFY2(problems.contains(where + QStringLiteral(" step ") + step.node +
                               QStringLiteral(": its command is not the one the manifest pins")),
             qPrintable(joined(problems)));
    QVERIFY2(problems.contains(where +
                               QStringLiteral(": the document is not the one the manifest pins")),
             qPrintable(joined(problems)));
}

// A document's bytes changed outside any command (its summary): the document is found, no step.
void FlowBuiltinManifestTests::changedDocumentIsFound() {
    const FlowBuiltinManifest manifest = compiledManifest();
    const auto [document, step] = firstPinnedStep(manifest);
    Q_UNUSED(step);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    copyBuiltIns(dir);
    const QString path = dir.filePath(collectionName(document.collection) + u'/' + document.id +
                                      QStringLiteral(".json"));
    QJsonObject json = QJsonDocument::fromJson(readAll(path)).object();
    json.insert(QStringLiteral("summary"), QStringLiteral("changed after it was pinned"));
    writeAll(path, QJsonDocument(json).toJson());
    const QStringList problems = manifest.verify(dir.path());
    QCOMPARE(problems.size(), 1);
    QCOMPARE(problems.first(),
             collectionName(document.collection) + u'/' + document.id +
                 QStringLiteral(": the document is not the one the manifest pins"));
}

void FlowBuiltinManifestTests::unpinnedAndMissingDocumentsAreFound() {
    const FlowBuiltinManifest manifest = compiledManifest();
    const FlowPinnedDocument& gone = manifest.documents().first();
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    copyBuiltIns(dir);
    const QString gone_name = collectionName(gone.collection) + u'/' + gone.id;
    QVERIFY(QFile::remove(dir.filePath(gone_name + QStringLiteral(".json"))));
    writeAll(dir.filePath(QStringLiteral("flows/added-later.json")),
             QJsonDocument(QJsonObject{{QStringLiteral("nodes"), QJsonArray{}}}).toJson());
    const QStringList problems = manifest.verify(dir.path());
    QVERIFY2(problems.contains(gone_name + QStringLiteral(": pinned but not a built-in")),
             qPrintable(joined(problems)));
    QVERIFY2(problems.contains(
                 QStringLiteral("flows/added-later: a built-in the manifest does not pin")),
             qPrintable(joined(problems)));
    QCOMPARE(problems.size(), 2);
}

void FlowBuiltinManifestTests::malformedManifestIsRefused() {
    const QString good_hash = QString::fromLatin1(kAbcSha256);
    const QJsonObject good = pinnedDocument(
        QStringLiteral("disk-check"), QJsonArray{pinnedStep(QStringLiteral("scan"), good_hash)});
    const auto parsed = FlowBuiltinManifest::parse(manifestWith(QJsonArray{good}));
    QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error()));
    QVERIFY(parsed->findStep(
        FlowCollection::Flows, QStringLiteral("disk-check"), QStringLiteral("scan")));

    QVERIFY(!FlowBuiltinManifest::parse("not json").has_value());
    QVERIFY(!FlowBuiltinManifest::parse(manifestWith(QJsonArray{good}, 2)).has_value());
    QVERIFY(!FlowBuiltinManifest::parse(manifestWith(QJsonArray{good, good})).has_value());
    QVERIFY(!FlowBuiltinManifest::parse(
                 manifestWith(QJsonArray{pinnedDocument(
                     QStringLiteral("disk-check"),
                     QJsonArray{pinnedStep(QStringLiteral("scan"), good_hash.toUpper())})}))
                 .has_value());
    QVERIFY(
        !FlowBuiltinManifest::parse(
             manifestWith(QJsonArray{pinnedDocument(QStringLiteral("../outside"), QJsonArray{})}))
             .has_value());
    // A part's one step has no node id; a workflow's step always has one.
    QJsonObject part_with_node = pinnedDocument(
        QStringLiteral("part-scan"), QJsonArray{pinnedStep(QStringLiteral("scan"), good_hash)});
    part_with_node.insert(QStringLiteral("collection"), QStringLiteral("parts"));
    QVERIFY(!FlowBuiltinManifest::parse(manifestWith(QJsonArray{part_with_node})).has_value());
    QVERIFY(!FlowBuiltinManifest::parse(
                 manifestWith(QJsonArray{pinnedDocument(
                     QStringLiteral("disk-check"), QJsonArray{pinnedStep(QString(), good_hash)})}))
                 .has_value());
    QJsonObject no_steps = good;
    no_steps.remove(QStringLiteral("steps"));
    QVERIFY(!FlowBuiltinManifest::parse(manifestWith(QJsonArray{no_steps})).has_value());
}

QTEST_GUILESS_MAIN(FlowBuiltinManifestTests)
#include "test_flow_builtin_manifest.moc"
