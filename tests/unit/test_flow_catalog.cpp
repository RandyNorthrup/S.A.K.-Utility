// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_catalog.h"

#include "flow_test_support.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const QString kBuiltIn = QStringLiteral("disk-check");
const FlowChangeNote kNote{QStringLiteral("test"), QString()};

bool writeFile(const QString& path, const QByteArray& bytes) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

/// A built-in folder with one workflow and one part, laid out as the program's resources are.
bool writeBuiltIns(const QTemporaryDir& dir) {
    return writeFile(dir.filePath(QStringLiteral("flows/disk-check.json")),
                     FlowSchema::canonicalBytes(FlowCollection::Flows, minimalFlow())) &&
           writeFile(dir.filePath(QStringLiteral("parts/part-restore-point.json")),
                     FlowSchema::canonicalBytes(FlowCollection::Parts, minimalPart()));
}

std::expected<FlowStore, QString> openStore(const QTemporaryDir& dir) {
    auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    if (!root) {
        return std::unexpected(root.error());
    }
    return FlowStore::open(std::move(*root));
}

}  // namespace

class FlowCatalogTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void builtInsAndUserDocumentsMerge();
    void userFileWithABuiltInIdIsReportedAndUnused();
    void builtInCannotBeWrittenOrDeleted();
    void duplicateMakesAnEditableCopy();
    void saveRefusesPolicyErrors();
    void withoutAStoreEveryWriteIsRefused();
    void unreadableBuiltInIsReported();
};

void FlowCatalogTests::builtInsAndUserDocumentsMerge() {
    QTemporaryDir built_in;
    QTemporaryDir user;
    QVERIFY(writeBuiltIns(built_in));
    auto store = openStore(user);
    QVERIFY(store.has_value());
    QVERIFY(store
                ->write(FlowCollection::Flows,
                        QStringLiteral("my-check"),
                        minimalFlow(QStringLiteral("Mine")),
                        kNote)
                .has_value());
    FlowCatalog catalog(built_in.path(), &*store);
    QVERIFY2(catalog.errors().isEmpty(), qPrintable(catalog.errors().value(0).message));
    QCOMPARE(catalog.entries(FlowCollection::Flows).size(), 2);
    QVERIFY(catalog.isBuiltIn(FlowCollection::Flows, kBuiltIn));
    QVERIFY(!catalog.isBuiltIn(FlowCollection::Flows, QStringLiteral("my-check")));
    QVERIFY(catalog.find(FlowCollection::Parts, QStringLiteral("part-restore-point")).has_value());
    QCOMPARE(catalog.entries(FlowCollection::Flows).first().id, kBuiltIn);
}

void FlowCatalogTests::userFileWithABuiltInIdIsReportedAndUnused() {
    QTemporaryDir built_in;
    QTemporaryDir user;
    QVERIFY(writeBuiltIns(built_in));
    auto store = openStore(user);
    QVERIFY(store.has_value());
    // Planted behind the catalog's back, as an older S.A.K. would have let it be.
    QVERIFY(
        store->write(FlowCollection::Flows, kBuiltIn, minimalFlow(QStringLiteral("Shadow")), kNote)
            .has_value());
    FlowCatalog catalog(built_in.path(), &*store);
    const auto entry = catalog.find(FlowCollection::Flows, kBuiltIn);
    QVERIFY(entry.has_value());
    QVERIFY(entry->built_in);
    QCOMPARE(entry->document.value(QStringLiteral("name")).toString(),
             QStringLiteral("Check the disk"));
    QCOMPARE(catalog.errors().size(), 1);
    QVERIFY(catalog.errors().first().message.contains(QStringLiteral("a built-in already has")));
}

void FlowCatalogTests::builtInCannotBeWrittenOrDeleted() {
    QTemporaryDir built_in;
    QTemporaryDir user;
    QVERIFY(writeBuiltIns(built_in));
    auto store = openStore(user);
    QVERIFY(store.has_value());
    FlowCatalog catalog(built_in.path(), &*store);
    const auto written = catalog.write(
        FlowCollection::Flows, kBuiltIn, minimalFlow(QStringLiteral("Edited")), kNote);
    QVERIFY(!written.has_value());
    QCOMPARE(written.error().code, FlowStoreErrorCode::BuiltInReadOnly);
    QVERIFY(!store->exists(FlowCollection::Flows, kBuiltIn));
    const auto removed = catalog.remove(FlowCollection::Parts,
                                        QStringLiteral("part-restore-point"),
                                        {QStringLiteral("test"), QStringLiteral("gone")});
    QVERIFY(!removed.has_value());
    QCOMPARE(removed.error().code, FlowStoreErrorCode::BuiltInReadOnly);
}

void FlowCatalogTests::duplicateMakesAnEditableCopy() {
    QTemporaryDir built_in;
    QTemporaryDir user;
    QVERIFY(writeBuiltIns(built_in));
    auto store = openStore(user);
    QVERIFY(store.has_value());
    FlowCatalog catalog(built_in.path(), &*store);
    const auto copied = catalog.duplicate(
        FlowCollection::Flows, kBuiltIn, QStringLiteral("disk-check-mine"), kNote);
    QVERIFY2(copied.has_value(), qPrintable(copied ? QString() : copied.error().message));
    const auto entry = catalog.find(FlowCollection::Flows, QStringLiteral("disk-check-mine"));
    QVERIFY(entry.has_value());
    QVERIFY(!entry->built_in);
    QCOMPARE(entry->document.value(QStringLiteral("copiedFrom")).toString(), kBuiltIn);
    QCOMPARE(entry->document.value(QStringLiteral("name")).toString(),
             QStringLiteral("Check the disk (copy)"));
    QVERIFY(catalog
                .write(FlowCollection::Flows,
                       QStringLiteral("disk-check-mine"),
                       minimalFlow(QStringLiteral("My disk check")),
                       kNote,
                       {copied->rev})
                .has_value());
    const auto clash = catalog.duplicate(
        FlowCollection::Flows, kBuiltIn, QStringLiteral("disk-check-mine"), kNote);
    QVERIFY(!clash.has_value());
    QCOMPARE(clash.error().code, FlowStoreErrorCode::IdClash);
    QVERIFY(!catalog
                 .duplicate(FlowCollection::Flows,
                            QStringLiteral("ghost"),
                            QStringLiteral("ghost-copy"),
                            kNote)
                 .has_value());
}

void FlowCatalogTests::saveRefusesPolicyErrors() {
    QTemporaryDir built_in;
    QTemporaryDir user;
    QVERIFY(writeBuiltIns(built_in));
    auto store = openStore(user);
    QVERIFY(store.has_value());
    FlowCatalog catalog(built_in.path(), &*store);
    QJsonObject flow = minimalFlow(QStringLiteral("Cleanup"));
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(1,
                  actionStep(QStringLiteral("scan"),
                             QStringLiteral("Remove-Item C:\\Temp\\x"),
                             QStringLiteral("read_only"),
                             1));
    flow.insert(QStringLiteral("nodes"), nodes);
    const auto refused =
        catalog.write(FlowCollection::Flows, QStringLiteral("cleanup"), flow, kNote);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().code, FlowStoreErrorCode::Invalid);
    QVERIFY2(refused.error().message.contains(QStringLiteral("[risk-too-low]")),
             qPrintable(refused.error().message));
    QVERIFY(!store->exists(FlowCollection::Flows, QStringLiteral("cleanup")));
}

void FlowCatalogTests::withoutAStoreEveryWriteIsRefused() {
    QTemporaryDir built_in;
    QVERIFY(writeBuiltIns(built_in));
    FlowCatalog catalog(built_in.path(), nullptr);
    QCOMPARE(catalog.entries(FlowCollection::Flows).size(), 1);
    const auto refused =
        catalog.write(FlowCollection::Flows, QStringLiteral("mine"), minimalFlow(), kNote);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().code, FlowStoreErrorCode::Io);
}

void FlowCatalogTests::unreadableBuiltInIsReported() {
    QTemporaryDir built_in;
    QVERIFY(writeBuiltIns(built_in));
    QVERIFY(
        writeFile(built_in.filePath(QStringLiteral("flows/broken.json")), "{\"a\": 1, \"a\": 1}"));
    FlowCatalog catalog(built_in.path(), nullptr);
    QCOMPARE(catalog.errors().size(), 1);
    QCOMPARE(catalog.errors().first().file, QStringLiteral("store/flows/broken.json"));
    QVERIFY(catalog.lint().failed(false));
}

QTEST_GUILESS_MAIN(FlowCatalogTests)
#include "test_flow_catalog.moc"
