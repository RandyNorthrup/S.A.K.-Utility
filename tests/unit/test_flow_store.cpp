// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_store.h"

#include "flow_test_support.h"
#include "support/junction_fixture.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const QString kId = QStringLiteral("disk-check");

std::expected<FlowStore, QString> openStore(const QTemporaryDir& dir) {
    auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    if (!root) {
        return std::unexpected(root.error());
    }
    return FlowStore::open(std::move(*root));
}

QString flowsFolder(const QTemporaryDir& dir) {
    return QDir::toNativeSeparators(dir.filePath(QStringLiteral("store/flows")));
}

bool writeRaw(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QJsonObject withoutReport() {
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.removeAt(2);
    flow.insert(QStringLiteral("nodes"), nodes);
    flow.insert(QStringLiteral("edges"),
                QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan"))});
    return flow;
}

const FlowChangeNote kNote{QStringLiteral("test"), QString()};

}  // namespace

class FlowStoreTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void createEditAndUnchangedSave();
    void staleBaseIsRefused();
    void removingStepsNeedsAReason();
    void removingOnlyAConnectionNeedsAReason();
    void invalidDocumentIsRefused();
    void badIdIsRefused();
    void deleteNeedsAReasonAndGoesToTrash();
    void restorePutsAVersionBack();
    void loadAllReportsBadFiles();
    void unreadableFileIsReplacedOnlyByItsRawRevision();
    void junctionInTheStoreIsNeverFollowed();
    void junctionInHistoryRefusesTheSave();
    void junctionAtTheHistoryFolderRefusesOpen();
    void stampChangesWithContent();
};

void FlowStoreTests::createEditAndUnchangedSave() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY2(store.has_value(), qPrintable(store ? QString() : store.error()));
    const auto created = store->write(
        FlowCollection::Flows, kId, minimalFlow(), kNote, {QString::fromLatin1(FlowBase::kNew)});
    QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().message));
    QVERIFY(created->created && created->changed);
    const auto again =
        store->write(FlowCollection::Flows, kId, minimalFlow(), kNote, {created->rev});
    QVERIFY(again.has_value());
    QVERIFY(!again->changed);
    const auto edited = store->write(
        FlowCollection::Flows, kId, minimalFlow(QStringLiteral("Disk")), kNote, {created->rev});
    QVERIFY(edited.has_value() && edited->changed && !edited->created);
    const auto read = store->read(FlowCollection::Flows, kId);
    QVERIFY(read.has_value());
    QCOMPARE(read->rev, edited->rev);
    QCOMPARE(read->document.value(QStringLiteral("name")).toString(), QStringLiteral("Disk"));
    QVERIFY(QFile::exists(dir.filePath(QStringLiteral("store/flows/disk-check.json"))));
}

void FlowStoreTests::staleBaseIsRefused() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    const auto first = store->write(FlowCollection::Flows, kId, minimalFlow(), kNote);
    QVERIFY(first.has_value());
    const auto stale = store->write(FlowCollection::Flows,
                                    kId,
                                    minimalFlow(QStringLiteral("Other")),
                                    kNote,
                                    {QStringLiteral("0123456789abcdef")});
    QVERIFY(!stale.has_value());
    QCOMPARE(stale.error().code, FlowStoreErrorCode::Stale);
    QCOMPARE(stale.error().current_rev, first->rev);
    QCOMPARE(store->read(FlowCollection::Flows, kId)->rev, first->rev);
    const auto exists = store->write(
        FlowCollection::Flows, kId, minimalFlow(), kNote, {QString::fromLatin1(FlowBase::kNew)});
    QVERIFY(!exists.has_value());
    QVERIFY(exists.error().message.contains(QStringLiteral("already exists")));
}

void FlowStoreTests::removingStepsNeedsAReason() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    QVERIFY(store->write(FlowCollection::Flows, kId, minimalFlow(), kNote).has_value());
    const auto refused = store->write(FlowCollection::Flows, kId, withoutReport(), kNote);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().code, FlowStoreErrorCode::ReasonRequired);
    QCOMPARE(refused.error().removed, QStringList{QStringLiteral("Write the report")});
    QCOMPARE(store->read(FlowCollection::Flows, kId)
                 ->document.value(QStringLiteral("nodes"))
                 .toArray()
                 .size(),
             3);
    const auto allowed = store->write(FlowCollection::Flows,
                                      kId,
                                      withoutReport(),
                                      {QStringLiteral("test"), QStringLiteral("no report needed")});
    QVERIFY(allowed.has_value());
    QCOMPARE(allowed->removed, QStringList{QStringLiteral("Write the report")});
    const auto changes = store->history().readChanges();
    QVERIFY(changes.has_value());
    QCOMPARE(changes->first().value(QStringLiteral("reason")).toString(),
             QStringLiteral("no report needed"));
}

void FlowStoreTests::removingOnlyAConnectionNeedsAReason() {
    QJsonObject old_flow = minimalFlow();
    QJsonObject new_flow = minimalFlow();
    new_flow.insert(QStringLiteral("edges"),
                    QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan"))});
    const QStringList gone = FlowStore::removedItems(old_flow, new_flow);
    QCOMPARE(gone.size(), 1);
    QVERIFY(gone.first().startsWith(QStringLiteral("connection Run scan -> Write the report")));
    // Reversing a connection keeps the link: nothing was removed.
    new_flow.insert(QStringLiteral("edges"),
                    QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                               edge(QStringLiteral("report"), QStringLiteral("scan"))});
    QVERIFY(FlowStore::removedItems(old_flow, new_flow).isEmpty());
}

void FlowStoreTests::invalidDocumentIsRefused() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("condtion"), true);
    const auto refused = store->write(FlowCollection::Flows, kId, flow, kNote);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().code, FlowStoreErrorCode::Invalid);
    QVERIFY(!refused.error().findings.isEmpty());
    QVERIFY(!store->exists(FlowCollection::Flows, kId));
}

void FlowStoreTests::badIdIsRefused() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    for (const QString& id :
         {QStringLiteral("..\\evil"), QStringLiteral("a/b"), QStringLiteral("NUL"), QString()}) {
        const auto refused = store->write(FlowCollection::Flows, id, minimalFlow(), kNote);
        QVERIFY(!refused.has_value());
        QCOMPARE(refused.error().code, FlowStoreErrorCode::BadId);
    }
}

void FlowStoreTests::deleteNeedsAReasonAndGoesToTrash() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    QVERIFY(store->write(FlowCollection::Flows, kId, minimalFlow(), kNote).has_value());
    const auto refused = store->remove(FlowCollection::Flows, kId, kNote);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().code, FlowStoreErrorCode::ReasonRequired);
    QVERIFY(store->exists(FlowCollection::Flows, kId));
    const auto removed =
        store->remove(FlowCollection::Flows, kId, {QStringLiteral("test"), QStringLiteral("gone")});
    QVERIFY2(removed.has_value(), qPrintable(removed ? QString() : removed.error().message));
    QVERIFY(!store->exists(FlowCollection::Flows, kId));
    const QStringList trash =
        QDir(dir.filePath(QStringLiteral("store/.trash"))).entryList(QDir::Files);
    QCOMPARE(trash.size(), 1);
    QVERIFY(trash.first().startsWith(QStringLiteral("flows--disk-check--")));
    const auto missing = store->remove(FlowCollection::Flows,
                                       kId,
                                       {QStringLiteral("test"), QStringLiteral("again")});
    QVERIFY(!missing.has_value());
    QCOMPARE(missing.error().code, FlowStoreErrorCode::NotFound);
}

void FlowStoreTests::restorePutsAVersionBack() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    const auto first = store->write(FlowCollection::Flows, kId, minimalFlow(), kNote);
    QVERIFY(first.has_value());
    QVERIFY(store->write(FlowCollection::Flows, kId, minimalFlow(QStringLiteral("Renamed")), kNote)
                .has_value());
    const auto versions = store->history().versions(FlowCollection::Flows, kId);
    QVERIFY(versions.has_value());
    QCOMPARE(versions->size(), 1);
    const auto restored = store->restore(FlowCollection::Flows, kId, versions->first(), kNote);
    QVERIFY2(restored.has_value(), qPrintable(restored ? QString() : restored.error().message));
    QCOMPARE(restored->rev, first->rev);
    QCOMPARE(store->history().readChanges()->first().value(QStringLiteral("reason")).toString(),
             QStringLiteral("restored the version from %1").arg(versions->first()));
    const auto bad = store->restore(FlowCollection::Flows, kId, QStringLiteral("..\\x"), kNote);
    QVERIFY(!bad.has_value());
    QCOMPARE(bad.error().code, FlowStoreErrorCode::NotFound);
}

void FlowStoreTests::loadAllReportsBadFiles() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    QVERIFY(store->write(FlowCollection::Flows, kId, minimalFlow(), kNote).has_value());
    QVERIFY(writeRaw(flowsFolder(dir) + QStringLiteral("\\Bad Name.json"), "{}"));
    QVERIFY(writeRaw(flowsFolder(dir) + QStringLiteral("\\broken.json"), "{\"a\": 1, \"a\": 2}"));
    const FlowStoreContents contents = store->loadAll();
    QCOMPARE(contents.flows.size(), 1);
    QVERIFY(contents.flows.contains(kId));
    QCOMPARE(contents.errors.size(), 2);
}

void FlowStoreTests::unreadableFileIsReplacedOnlyByItsRawRevision() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    const QByteArray broken = "{not json";
    QVERIFY(writeRaw(flowsFolder(dir) + QStringLiteral("\\disk-check.json"), broken));
    const auto read = store->read(FlowCollection::Flows, kId);
    QVERIFY(!read.has_value());
    QCOMPARE(read.error().code, FlowStoreErrorCode::Unreadable);
    const QString raw_rev =
        QStringLiteral("raw-") +
        QString::fromLatin1(
            QCryptographicHash::hash(broken, QCryptographicHash::Sha256).toHex().left(12));
    QVERIFY(!store
                 ->write(FlowCollection::Flows,
                         kId,
                         minimalFlow(),
                         kNote,
                         {QStringLiteral("raw-000000000000")})
                 .has_value());
    QVERIFY(store->write(FlowCollection::Flows, kId, minimalFlow(), kNote, {raw_rev}).has_value());
}

void FlowStoreTests::junctionInTheStoreIsNeverFollowed() {
    QTemporaryDir dir;
    QTemporaryDir canary;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    QVERIFY(sak::test::createJunction(flowsFolder(dir) + QStringLiteral("\\evil.json"),
                                      QDir::toNativeSeparators(canary.path())));
    const auto written =
        store->write(FlowCollection::Flows, QStringLiteral("evil"), minimalFlow(), kNote);
    QVERIFY(!written.has_value());
    QCOMPARE(written.error().code, FlowStoreErrorCode::Io);
    QVERIFY(QDir(canary.path()).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    QVERIFY(!store->loadAll().flows.contains(QStringLiteral("evil")));
}

void FlowStoreTests::junctionInHistoryRefusesTheSave() {
    QTemporaryDir dir;
    QTemporaryDir canary;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    const auto first = store->write(FlowCollection::Flows, kId, minimalFlow(), kNote);
    QVERIFY(first.has_value());
    QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("history/flows"))));
    QVERIFY(sak::test::createJunction(QDir::toNativeSeparators(
                                          dir.filePath(QStringLiteral("history/flows/disk-check"))),
                                      QDir::toNativeSeparators(canary.path())));
    const auto edited =
        store->write(FlowCollection::Flows, kId, minimalFlow(QStringLiteral("Changed")), kNote);
    QVERIFY(!edited.has_value());
    QCOMPARE(store->read(FlowCollection::Flows, kId)->rev, first->rev);
    QVERIFY(QDir(canary.path()).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
}

void FlowStoreTests::junctionAtTheHistoryFolderRefusesOpen() {
    QTemporaryDir dir;
    QTemporaryDir canary;
    QVERIFY(
        sak::test::createJunction(QDir::toNativeSeparators(dir.filePath(QStringLiteral("history"))),
                                  QDir::toNativeSeparators(canary.path())));
    QVERIFY(!openStore(dir).has_value());
    QVERIFY(QDir(canary.path()).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
}

void FlowStoreTests::stampChangesWithContent() {
    QTemporaryDir dir;
    auto store = openStore(dir);
    QVERIFY(store.has_value());
    const QString empty = store->stamp();
    QVERIFY(store->write(FlowCollection::Flows, kId, minimalFlow(), kNote).has_value());
    const QString one = store->stamp();
    QVERIFY(one != empty);
    QVERIFY(store
                ->write(FlowCollection::Parts,
                        QStringLiteral("part-restore-point"),
                        minimalPart(),
                        kNote)
                .has_value());
    QVERIFY(store->stamp() != one);
}

QTEST_GUILESS_MAIN(FlowStoreTests)
#include "test_flow_store.moc"
