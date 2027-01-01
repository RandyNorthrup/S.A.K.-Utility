// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_change_log.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace sak::flow;

namespace {

/// A secret-shaped value for the redaction test, assembled at run time (as
/// test_ai_execution_broker does) so no literal in the source looks like a real credential.
QString sampleSecret() {
    return QStringLiteral("abcdef") + QStringLiteral("1234567890");
}

FlowChangeLog logIn(const QTemporaryDir& dir) {
    auto folder = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    if (!folder) {
        qFatal("cannot hold the test folder: %s", qPrintable(folder.error()));
    }
    return FlowChangeLog(std::move(*folder));
}

FlowChangeItem change(const QString& target) {
    FlowChangeItem item;
    item.run_id = QStringLiteral("20261119-221400-0a1b2c3d");
    item.flow_id = QStringLiteral("clean-uninstall");
    item.node_id = QStringLiteral("execute-uninstall");
    item.tool = QStringLiteral("sak_package_manager");
    item.operation = QStringLiteral("uninstall");
    item.command = QStringLiteral("choco uninstall toolbar --yes token=") + sampleSecret();
    item.exit_code = 0;
    item.policy_class = QStringLiteral("system_change");
    item.approval = QStringLiteral("approval q-1: approve");
    item.target = target;
    item.status = QStringLiteral("succeeded");
    return item;
}

QByteArray readFile(const QTemporaryDir& dir) {
    QFile file(dir.filePath(QStringLiteral("changes.jsonl")));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void writeFile(const QTemporaryDir& dir, const QByteArray& bytes) {
    QFile file(dir.filePath(QStringLiteral("changes.jsonl")));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(bytes);
}

}  // namespace

class FlowChangeLogTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void appendsAndFoldsUpdates();
    void appendNeverRewritesEarlierLines();
    void editedLineIsFound();
    void removedLineIsFound();
    void commandsAreRedacted();
    void updateNeedsAKnownChangeAndStatus();
};

void FlowChangeLogTests::appendsAndFoldsUpdates() {
    QTemporaryDir dir;
    FlowChangeLog log = logIn(dir);
    const auto first = log.append(change(QStringLiteral("Toolbar Helper")));
    QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error()));
    QCOMPARE(*first, QStringLiteral("c1"));
    QCOMPARE(*log.append(change(QStringLiteral("Coupon Finder"))), QStringLiteral("c2"));
    QVERIFY(log.update(QStringLiteral("c1"),
                       QStringLiteral("verified"),
                       QStringLiteral("gone from Apps"))
                .has_value());
    const auto items = log.read();
    QVERIFY(items.has_value());
    QCOMPARE(items->size(), 2);
    QCOMPARE(items->at(0).status, QStringLiteral("verified"));
    QCOMPARE(items->at(0).updates.size(), 1);
    QCOMPARE(items->at(1).status, QStringLiteral("succeeded"));
}

void FlowChangeLogTests::appendNeverRewritesEarlierLines() {
    QTemporaryDir dir;
    FlowChangeLog log = logIn(dir);
    QVERIFY(log.append(change(QStringLiteral("A"))).has_value());
    const QByteArray before = readFile(dir);
    QVERIFY(log.append(change(QStringLiteral("B"))).has_value());
    QVERIFY(log.update(QStringLiteral("c1"), QStringLiteral("reverted"), QStringLiteral("undo"))
                .has_value());
    QVERIFY(readFile(dir).startsWith(before));
}

void FlowChangeLogTests::editedLineIsFound() {
    QTemporaryDir dir;
    FlowChangeLog log = logIn(dir);
    QVERIFY(log.append(change(QStringLiteral("Toolbar Helper"))).has_value());
    QVERIFY(log.append(change(QStringLiteral("Coupon Finder"))).has_value());
    writeFile(dir, readFile(dir).replace("Toolbar Helper", "Something Else"));
    const auto items = log.read();
    QVERIFY(!items.has_value());
    QVERIFY2(items.error().contains(QStringLiteral("altered at line 2")),
             qPrintable(items.error()));
    QVERIFY(!log.append(change(QStringLiteral("More"))).has_value());
}

void FlowChangeLogTests::removedLineIsFound() {
    QTemporaryDir dir;
    FlowChangeLog log = logIn(dir);
    for (const char* target : {"A", "B", "C"}) {
        QVERIFY(log.append(change(QString::fromLatin1(target))).has_value());
    }
    QList<QByteArray> lines = readFile(dir).split('\n');
    lines.removeAt(1);
    writeFile(dir, lines.join('\n'));
    QVERIFY(!log.read().has_value());
}

void FlowChangeLogTests::commandsAreRedacted() {
    QTemporaryDir dir;
    FlowChangeLog log = logIn(dir);
    QVERIFY(log.append(change(QStringLiteral("Toolbar"))).has_value());
    QVERIFY(!readFile(dir).contains(sampleSecret().toUtf8()));
    QVERIFY(!log.read()->first().command.contains(sampleSecret()));
}

void FlowChangeLogTests::updateNeedsAKnownChangeAndStatus() {
    QTemporaryDir dir;
    FlowChangeLog log = logIn(dir);
    QVERIFY(log.append(change(QStringLiteral("Toolbar"))).has_value());
    QVERIFY(!log.update(QStringLiteral("c9"), QStringLiteral("verified"), {}).has_value());
    QVERIFY(!log.update(QStringLiteral("c1"), QStringLiteral("deleted"), {}).has_value());
    FlowChangeItem odd = change(QStringLiteral("x"));
    odd.status = QStringLiteral("maybe");
    QVERIFY(!log.append(odd).has_value());
}

QTEST_GUILESS_MAIN(FlowChangeLogTests)
#include "test_flow_change_log.moc"
