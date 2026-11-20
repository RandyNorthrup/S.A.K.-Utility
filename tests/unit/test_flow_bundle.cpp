// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_bundle.h"

#include "flow_test_support.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const FlowChangeNote kNote{QStringLiteral("test"), QString()};

/// A store and a catalog over it, in their own temporary folders.
struct Shop {
    QTemporaryDir built_in;
    QTemporaryDir user;
    std::unique_ptr<FlowStore> store;
    std::unique_ptr<FlowCatalog> catalog;

    Shop() {
        auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(user.path()));
        auto opened = FlowStore::open(std::move(*root));
        store = std::make_unique<FlowStore>(std::move(*opened));
        catalog = std::make_unique<FlowCatalog>(built_in.path(), store.get());
    }
};

/// A workflow whose middle step is the restore-point part.
QJsonObject flowUsingPart() {
    QJsonObject flow = minimalFlow(QStringLiteral("Uses a part"));
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("rp")},
                             {QStringLiteral("part"), QStringLiteral("part-restore-point")},
                             {QStringLiteral("x"), 0},
                             {QStringLiteral("y"), 300}});
    flow.insert(QStringLiteral("nodes"), nodes);
    flow.insert(QStringLiteral("edges"),
                QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("rp")),
                           edge(QStringLiteral("rp"), QStringLiteral("scan")),
                           edge(QStringLiteral("scan"), QStringLiteral("report"))});
    return flow;
}

/// The files in @p shop's workflow trash: what the store moved out of the way.
QStringList trashOf(const Shop& shop) {
    return QDir(shop.user.filePath(QStringLiteral("store/.trash")))
        .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
}

QByteArray exported() {
    Shop from;
    if (!from.catalog->write(
            FlowCollection::Parts, QStringLiteral("part-restore-point"), minimalPart(), kNote) ||
        !from.catalog->write(
            FlowCollection::Flows, QStringLiteral("disk-check"), flowUsingPart(), kNote)) {
        return {};
    }
    return FlowBundle::exportFlow(*from.catalog, QStringLiteral("disk-check"))
        .value_or(QByteArray());
}

}  // namespace

class FlowBundleTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void reviewListsEveryCommandAndPart();
    void clashingIdIsNeverReplaced();
    void differingPartComesInUnderANewName();
    void tamperedFileIsRefused();
    void importBreakingPolicyIsRefused();
    void refusedWorkflowSavesNoPart();
    void refusedWorkflowLeavesNoPartBehind();
};

void FlowBundleTests::reviewListsEveryCommandAndPart() {
    const QByteArray bytes = exported();
    QVERIFY(!bytes.isEmpty());
    Shop to;
    const auto review = FlowBundle::review(bytes, *to.catalog, {});
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    QCOMPARE(review->flow_id, QStringLiteral("disk-check"));
    QVERIFY(!review->id_taken);
    QCOMPARE(review->commands.size(), 1);
    QCOMPARE(review->commands.first().command, QStringLiteral("Get-Volume"));
    QCOMPARE(review->commands.first().policy_class, QStringLiteral("read_only"));
    QCOMPARE(review->parts_added, QStringList{QStringLiteral("part-restore-point")});
    QVERIFY(FlowBundle::apply(
                *review, review->flow_id, QStringLiteral("disk-check.sakflow"), to.catalog.get())
                .has_value());
    const auto saved = to.catalog->find(FlowCollection::Flows, QStringLiteral("disk-check"));
    QVERIFY(saved.has_value());
    QVERIFY(saved->document.value(QStringLiteral("origin"))
                .toString()
                .startsWith(QStringLiteral("Imported from disk-check.sakflow.")));
}

void FlowBundleTests::clashingIdIsNeverReplaced() {
    const QByteArray bytes = exported();
    Shop to;
    QVERIFY(to.catalog
                ->write(FlowCollection::Flows,
                        QStringLiteral("disk-check"),
                        minimalFlow(QStringLiteral("Mine")),
                        kNote)
                .has_value());
    const auto review = FlowBundle::review(bytes, *to.catalog, {});
    QVERIFY(review.has_value());
    QVERIFY(review->id_taken);
    QVERIFY(!FlowBundle::apply(*review,
                               QStringLiteral("disk-check"),
                               QStringLiteral("x.sakflow"),
                               to.catalog.get())
                 .has_value());
    QCOMPARE(to.catalog->find(FlowCollection::Flows, QStringLiteral("disk-check"))
                 ->document.value(QStringLiteral("name"))
                 .toString(),
             QStringLiteral("Mine"));
    QVERIFY(FlowBundle::apply(*review,
                              QStringLiteral("disk-check-2"),
                              QStringLiteral("x.sakflow"),
                              to.catalog.get())
                .has_value());
}

void FlowBundleTests::differingPartComesInUnderANewName() {
    const QByteArray bytes = exported();
    Shop to;
    QJsonObject mine = minimalPart();
    mine.insert(QStringLiteral("body"), QStringLiteral("Our shop's own wording."));
    QVERIFY(
        to.catalog->write(FlowCollection::Parts, QStringLiteral("part-restore-point"), mine, kNote)
            .has_value());
    const auto review = FlowBundle::review(bytes, *to.catalog, {});
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    QCOMPARE(review->parts_renamed,
             QStringList{QStringLiteral("part-restore-point -> part-restore-point-imported")});
    QVERIFY(FlowBundle::apply(*review,
                              QStringLiteral("disk-check"),
                              QStringLiteral("x.sakflow"),
                              to.catalog.get())
                .has_value());
    QCOMPARE(to.catalog->find(FlowCollection::Parts, QStringLiteral("part-restore-point"))
                 ->document.value(QStringLiteral("body"))
                 .toString(),
             QStringLiteral("Our shop's own wording."));
    QVERIFY(to.catalog->find(FlowCollection::Parts, QStringLiteral("part-restore-point-imported"))
                .has_value());
}

void FlowBundleTests::tamperedFileIsRefused() {
    QByteArray bytes = exported();
    bytes.replace("Get-Volume", "Get-Disks1");
    Shop to;
    const auto review = FlowBundle::review(bytes, *to.catalog, {});
    QVERIFY(!review.has_value());
    QVERIFY(review.error().contains(QStringLiteral("checksum")));
}

void FlowBundleTests::importBreakingPolicyIsRefused() {
    const QByteArray bytes = exported();
    Shop to;
    FlowLintContext no_shell;
    no_shell.allow_raw_shell = false;
    const auto review = FlowBundle::review(bytes, *to.catalog, no_shell);
    QVERIFY(!review.has_value());
    QVERIFY(review.error().contains(QStringLiteral("[raw-shell]")));
}

void FlowBundleTests::refusedWorkflowSavesNoPart() {
    // Reviewed under a policy that allows shell commands; the catalog saves under one that does
    // not. The workflow is refused before anything is saved, its new part included.
    const QByteArray bytes = exported();
    QVERIFY(!bytes.isEmpty());
    Shop to;
    const auto review = FlowBundle::review(bytes, *to.catalog, {});
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    QCOMPARE(review->parts_added, QStringList{QStringLiteral("part-restore-point")});
    FlowLintContext no_shell;
    no_shell.allow_raw_shell = false;
    to.catalog->setLintContext(no_shell);
    const auto applied =
        FlowBundle::apply(*review, review->flow_id, QStringLiteral("x.sakflow"), to.catalog.get());
    QVERIFY(!applied.has_value());
    QVERIFY2(applied.error().contains(QStringLiteral("[raw-shell]")), qPrintable(applied.error()));
    QVERIFY(!to.catalog->find(FlowCollection::Parts, QStringLiteral("part-restore-point")));
    QVERIFY(!to.catalog->find(FlowCollection::Flows, review->flow_id));
    // Nothing was saved, so nothing had to be moved out again.
    QVERIFY2(trashOf(to).isEmpty(), qPrintable(trashOf(to).join(QStringLiteral(", "))));
}

void FlowBundleTests::refusedWorkflowLeavesNoPartBehind() {
    // A file of the workflow's name the store cannot read: the catalog does not list it, so the
    // review and the check pass, and the store refuses the workflow after its part is saved.
    const QByteArray bytes = exported();
    QVERIFY(!bytes.isEmpty());
    Shop to;
    QFile damaged(to.user.filePath(QStringLiteral("store/flows/disk-check.json")));
    QVERIFY(damaged.open(QIODevice::WriteOnly));
    QVERIFY(damaged.write("{ not json") > 0);
    damaged.close();
    to.catalog->reload();
    const auto review = FlowBundle::review(bytes, *to.catalog, {});
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    QVERIFY(!review->id_taken);
    QCOMPARE(review->parts_added, QStringList{QStringLiteral("part-restore-point")});
    const auto applied =
        FlowBundle::apply(*review, review->flow_id, QStringLiteral("x.sakflow"), to.catalog.get());
    QVERIFY(!applied.has_value());
    QVERIFY2(applied.error().contains(QStringLiteral("workflow trash")),
             qPrintable(applied.error()));
    QVERIFY(!to.catalog->find(FlowCollection::Parts, QStringLiteral("part-restore-point")));
    QVERIFY(!to.store->exists(FlowCollection::Parts, QStringLiteral("part-restore-point")));
    QVERIFY(!to.catalog->find(FlowCollection::Flows, review->flow_id));
}

QTEST_GUILESS_MAIN(FlowBundleTests)
#include "test_flow_bundle.moc"
