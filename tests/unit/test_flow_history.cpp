// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_history.h"
#include "sak/flow/flow_schema.h"
#include "sak/flow/flow_store.h"

#include "flow_test_support.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const QString kId = QStringLiteral("disk-check");

std::expected<FlowHistory, QString> openHistory(const QTemporaryDir& dir) {
    auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    if (!root) {
        return std::unexpected(root.error());
    }
    return FlowHistory(std::move(*root));
}

QJsonObject named(int index) {
    return minimalFlow(QStringLiteral("Version %1").arg(index));
}

}  // namespace

class FlowHistoryTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void storeKeepsReplacedVersionsNewestFirst();
    void sameContentIsKeptOnce();
    void oldVersionsArePrunedAtTheLimit();
    void journalRecordsNewestFirst();
    void journalLineWithoutNewlineIsNotGluedToTheNext();
    void readVersionRefusesBadNames();
    void versionNamesAreValidAndUnique();
};

void FlowHistoryTests::storeKeepsReplacedVersionsNewestFirst() {
    QTemporaryDir dir;
    auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    QVERIFY(root.has_value());
    auto store = FlowStore::open(std::move(*root));
    QVERIFY(store.has_value());
    const FlowChangeNote note{QStringLiteral("test"), {}};
    for (int index = 0; index < 3; ++index) {
        QVERIFY(store->write(FlowCollection::Flows, kId, named(index), note).has_value());
    }
    const auto versions = store->history().versions(FlowCollection::Flows, kId);
    QVERIFY(versions.has_value());
    QCOMPARE(versions->size(), 2);
    const auto newest = store->history().readVersion(FlowCollection::Flows, kId, versions->first());
    QVERIFY(newest.has_value());
    QCOMPARE(newest->value(QStringLiteral("name")).toString(), QStringLiteral("Version 1"));
}

void FlowHistoryTests::sameContentIsKeptOnce() {
    QTemporaryDir dir;
    auto history = openHistory(dir);
    QVERIFY(history.has_value());
    const QJsonObject doc = named(1);
    const QString rev = FlowSchema::revision(FlowCollection::Flows, doc);
    const QByteArray raw = FlowSchema::canonicalBytes(FlowCollection::Flows, doc);
    const auto first = history->keepVersion(FlowCollection::Flows, kId, doc, raw, rev);
    QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error()));
    QVERIFY(!first->isEmpty());
    const auto second = history->keepVersion(FlowCollection::Flows, kId, doc, raw, rev);
    QVERIFY(second.has_value());
    QVERIFY(second->isEmpty());
    QCOMPARE(history->versions(FlowCollection::Flows, kId)->size(), 1);
}

void FlowHistoryTests::oldVersionsArePrunedAtTheLimit() {
    QTemporaryDir dir;
    auto history = openHistory(dir);
    QVERIFY(history.has_value());
    constexpr int kExtra = 2;
    for (int index = 0; index < FlowHistory::kKeepVersions + kExtra; ++index) {
        const QJsonObject doc = named(index);
        const auto kept =
            history->keepVersion(FlowCollection::Flows,
                                 kId,
                                 doc,
                                 FlowSchema::canonicalBytes(FlowCollection::Flows, doc),
                                 FlowSchema::revision(FlowCollection::Flows, doc));
        QVERIFY2(kept.has_value(), qPrintable(kept ? QString() : kept.error()));
    }
    const auto versions = history->versions(FlowCollection::Flows, kId);
    QVERIFY(versions.has_value());
    QCOMPARE(versions->size(), FlowHistory::kKeepVersions);
    const auto newest = history->readVersion(FlowCollection::Flows, kId, versions->first());
    QCOMPARE(newest->value(QStringLiteral("name")).toString(),
             QStringLiteral("Version %1").arg(FlowHistory::kKeepVersions + kExtra - 1));
}

void FlowHistoryTests::journalRecordsNewestFirst() {
    QTemporaryDir dir;
    auto history = openHistory(dir);
    QVERIFY(history.has_value());
    QVERIFY(history
                ->journal({FlowCollection::Flows,
                           kId,
                           QStringLiteral("create"),
                           QStringLiteral("tech"),
                           QStringLiteral("Disk"),
                           {},
                           {},
                           {},
                           {}})
                .has_value());
    QVERIFY(history
                ->journal({FlowCollection::Parts,
                           QStringLiteral("part-x"),
                           QStringLiteral("delete"),
                           QStringLiteral("tech"),
                           QStringLiteral("X"),
                           QStringLiteral("unused"),
                           {},
                           {},
                           QStringLiteral("abc")})
                .has_value());
    const auto changes = history->readChanges();
    QVERIFY(changes.has_value());
    QCOMPARE(changes->size(), 2);
    QCOMPARE(changes->at(0).value(QStringLiteral("col")).toString(), QStringLiteral("parts"));
    QCOMPARE(changes->at(0).value(QStringLiteral("reason")).toString(), QStringLiteral("unused"));
    QCOMPARE(changes->at(1).value(QStringLiteral("action")).toString(), QStringLiteral("create"));
    QVERIFY(FlowSchema::realStamp(changes->at(1).value(QStringLiteral("at")).toString()));
    QCOMPARE(history->readChanges(1)->size(), 1);
}

void FlowHistoryTests::journalLineWithoutNewlineIsNotGluedToTheNext() {
    QTemporaryDir dir;
    auto history = openHistory(dir);
    QVERIFY(history.has_value());
    QFile file(dir.filePath(QStringLiteral("changes.jsonl")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{\"col\":\"flows\",\"id\":\"older\"}");
    file.close();
    QVERIFY(history
                ->journal({FlowCollection::Flows,
                           kId,
                           QStringLiteral("edit"),
                           QStringLiteral("tech"),
                           {},
                           {},
                           {},
                           {},
                           {}})
                .has_value());
    const auto changes = history->readChanges();
    QVERIFY(changes.has_value());
    QCOMPARE(changes->size(), 2);
    QCOMPARE(changes->at(1).value(QStringLiteral("id")).toString(), QStringLiteral("older"));
    QCOMPARE(changes->at(1).value(QStringLiteral("action")).toString(), QStringLiteral("edit"));
}

void FlowHistoryTests::readVersionRefusesBadNames() {
    QTemporaryDir dir;
    auto history = openHistory(dir);
    QVERIFY(history.has_value());
    for (const QString& name : {QStringLiteral("..\\..\\x"),
                                QStringLiteral("20261119"),
                                QStringLiteral("20261119-211400-123456-0a1b2c3d")}) {
        QVERIFY2(!history->readVersion(FlowCollection::Flows, kId, name).has_value(),
                 qPrintable(name));
    }
    QVERIFY(!history
                 ->readVersion(FlowCollection::Flows,
                               QStringLiteral("..\\x"),
                               QStringLiteral("20261119-211400-123456-0a1b2c3d"))
                 .has_value());
}

void FlowHistoryTests::versionNamesAreValidAndUnique() {
    const QString first = FlowHistory::versionName(QStringLiteral("0123456789abcdef"));
    const QString second = FlowHistory::versionName(QStringLiteral("0123456789abcdef"));
    QVERIFY2(FlowIds::validVersionName(first), qPrintable(first));
    QVERIFY(first.endsWith(QStringLiteral("-89abcdef")));
    QVERIFY(first != second);
    QVERIFY(FlowIds::validVersionName(FlowHistory::versionName(QStringLiteral("raw-zz"))));
}

QTEST_GUILESS_MAIN(FlowHistoryTests)
#include "test_flow_history.moc"
