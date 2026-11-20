// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_uninstall_change_journal.cpp
/// @brief Every cleanup change is recorded before it is made, and undo puts it back and is safe to
///        run again. The registry, services and tasks are a fake; the journal file is real, in a
///        temporary folder.

#include "sak/uninstall_change_journal.h"

#include "../support/fake_system_records.h"

#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace sak;
using sak::test::FakeSystemRecords;

namespace {

const QString kServices = QStringLiteral("SYSTEM\\CurrentControlSet\\Services");
const QString kFirewallRules = QStringLiteral(
    "SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\FirewallRules");

class FakeSystemChanges final : public SystemChanges {
public:
    [[nodiscard]] bool serviceExists(const QString& name) const override {
        return services.contains(name);
    }
    [[nodiscard]] QString createService(const ServiceDefinition& service) override {
        services.insert(service.name, service);
        ++creates;
        return {};
    }
    [[nodiscard]] QString registerTask(const QString& taskPath, const QByteArray& xml) override {
        tasks.insert(taskPath, xml);
        ++registers;
        return {};
    }
    QMap<QString, ServiceDefinition> services;
    QMap<QString, QByteArray> tasks;
    int creates = 0;
    int registers = 0;
};

LeftoverItem item(LeftoverItem::Type type, const QString& path, const QString& value = {}) {
    LeftoverItem out;
    out.type = type;
    out.path = path;
    out.registryValueName = value;
    return out;
}

std::unique_ptr<UninstallChangeJournal> newJournal(const QTemporaryDir& dir) {
    auto journal = UninstallChangeJournal::create(QFileInfo(dir.path()).canonicalFilePath());
    if (!journal) {
        qWarning() << journal.error();
        return {};
    }
    return std::move(*journal);
}

QJsonArray entriesOf(const QString& file) {
    QFile journal(file);
    if (!journal.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(journal.readAll())
        .object()
        .value(QStringLiteral("entries"))
        .toArray();
}

void addAcmeTree(FakeSystemRecords& records) {
    records.addText(RegistryRoot::LocalMachine,
                    QStringLiteral("SOFTWARE\\Acme"),
                    QStringLiteral("Path"),
                    QStringLiteral("C:\\Program Files\\Acme"));
    records.addDword(RegistryRoot::LocalMachine,
                     QStringLiteral("SOFTWARE\\Acme\\Settings"),
                     QStringLiteral("Level"),
                     7);
}

}  // namespace

class TestUninstallChangeJournal : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void registryTreeIsExportedWholeBeforeDeletion();
    void unreadableKeyRefusesTheChange();
    void registryUndoPutsTheTreeBackAndIsSafeToRepeat();
    void registryValueUndoWritesOnlyThatValue();
    void serviceDefinitionAndKeyAreBackedUp();
    void serviceUndoCreatesItOnceAndRestoresItsKey();
    void serviceUndoRefusesAnAccountThatNeedsAPassword();
    void taskXmlIsBackedUpAndRegisteredOnUndoOnce();
    void unreadableTaskRefusesTheChange();
    void firewallRuleDefinitionsAreBackedUpAndWrittenBack();
    void firewallRuleWithNoDefinitionRefusesTheChange();
    void failedChangesAreNotUndone();
    void journalIsWrittenBeforeTheChange();
};

void TestUninstallChangeJournal::registryTreeIsExportedWholeBeforeDeletion() {
    FakeSystemRecords records;
    addAcmeTree(records);
    const auto tree =
        UninstallChangeJournal::exportRegistryTree(records, QStringLiteral("HKLM\\SOFTWARE\\Acme"));
    QVERIFY(tree.has_value());
    const QJsonArray keys = tree->value(QStringLiteral("keys")).toArray();
    QCOMPARE(keys.size(), 2);
    QCOMPARE(keys.at(1).toObject().value(QStringLiteral("path")).toString(),
             QStringLiteral("Settings"));
}

void TestUninstallChangeJournal::unreadableKeyRefusesTheChange() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    addAcmeTree(records);
    records.failKey(RegistryRoot::LocalMachine, QStringLiteral("SOFTWARE\\Acme\\Settings"));
    auto journal = newJournal(dir);
    QVERIFY(journal);
    const QString refused = journal->recordBefore(
        item(LeftoverItem::Type::RegistryKey, QStringLiteral("HKLM\\SOFTWARE\\Acme")), records);
    QVERIFY(refused.contains(QStringLiteral("could not be exported first")));
    QVERIFY(journal->isEmpty());
}

void TestUninstallChangeJournal::registryUndoPutsTheTreeBackAndIsSafeToRepeat() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    addAcmeTree(records);
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(journal
                ->recordBefore(item(LeftoverItem::Type::RegistryKey,
                                    QStringLiteral("HKLM\\SOFTWARE\\Acme")),
                               records)
                .isEmpty());
    records.removeKeyTree(RegistryRoot::LocalMachine, QStringLiteral("SOFTWARE\\Acme"));
    journal->recordOutcome(true);

    FakeSystemChanges changes;
    const auto level = [&records] {
        return records.value(RegistryRoot::LocalMachine,
                             QStringLiteral("SOFTWARE\\Acme\\Settings"),
                             RegistryView::Native,
                             QStringLiteral("Level"));
    };
    const QVector<JournalUndoStep> first =
        UninstallChangeJournal::undo(journal->filePath(), records, changes);
    QCOMPARE(first.size(), 1);
    QVERIFY2(first.first().ok, qPrintable(first.first().message));
    QVERIFY2(first.first().message.contains(QStringLiteral("written back")),
             qPrintable(first.first().message));
    QVERIFY(level().ok());
    QCOMPARE(level().value.dword().value_or(0), 7u);

    // The person changes a value after the undo; undoing again must not take it back (the live
    // run, 2026-11-17, found every value written again on the second run).
    records.addDword(RegistryRoot::LocalMachine,
                     QStringLiteral("SOFTWARE\\Acme\\Settings"),
                     QStringLiteral("Level"),
                     9);
    const QVector<JournalUndoStep> second =
        UninstallChangeJournal::undo(journal->filePath(), records, changes);
    QCOMPARE(second.size(), 1);
    QVERIFY2(second.first().ok, qPrintable(second.first().message));
    QVERIFY2(second.first().message.contains(QStringLiteral("already in place")),
             qPrintable(second.first().message));
    QCOMPARE(level().value.dword().value_or(0), 9u);
}

void TestUninstallChangeJournal::registryValueUndoWritesOnlyThatValue() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    addAcmeTree(records);
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(journal
                ->recordBefore(item(LeftoverItem::Type::RegistryValue,
                                    QStringLiteral("HKLM\\SOFTWARE\\Acme"),
                                    QStringLiteral("Path")),
                               records)
                .isEmpty());
    journal->recordOutcome(true);
    const QJsonObject entry = entriesOf(journal->filePath()).first().toObject();
    const QJsonArray keys =
        entry.value(QStringLiteral("registry")).toObject().value(QStringLiteral("keys")).toArray();
    QCOMPARE(keys.size(), 1);
    QCOMPARE(keys.first().toObject().value(QStringLiteral("values")).toArray().size(), 1);
}

void TestUninstallChangeJournal::serviceDefinitionAndKeyAreBackedUp() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    const QString key = kServices + QStringLiteral("\\AcmeSvc");
    records.addText(RegistryRoot::LocalMachine,
                    key,
                    QStringLiteral("ImagePath"),
                    QStringLiteral("\"C:\\Program Files\\Acme\\svc.exe\""));
    records.addDword(RegistryRoot::LocalMachine, key, QStringLiteral("Type"), 0x10);
    records.addDword(RegistryRoot::LocalMachine, key, QStringLiteral("Start"), 2);
    records.addText(RegistryRoot::LocalMachine,
                    key + QStringLiteral("\\Parameters"),
                    QStringLiteral("Port"),
                    QStringLiteral("8080"));
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(
        journal->recordBefore(item(LeftoverItem::Type::Service, QStringLiteral("AcmeSvc")), records)
            .isEmpty());
    const QJsonObject entry = entriesOf(journal->filePath()).first().toObject();
    QCOMPARE(
        entry.value(QStringLiteral("service")).toObject().value(QStringLiteral("start")).toInt(),
        2);
    QCOMPARE(entry.value(QStringLiteral("registry"))
                 .toObject()
                 .value(QStringLiteral("keys"))
                 .toArray()
                 .size(),
             2);
}

void TestUninstallChangeJournal::serviceUndoCreatesItOnceAndRestoresItsKey() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    const QString key = kServices + QStringLiteral("\\AcmeSvc");
    records.addText(RegistryRoot::LocalMachine,
                    key,
                    QStringLiteral("ImagePath"),
                    QStringLiteral("C:\\Acme\\svc.exe"));
    records.addDword(RegistryRoot::LocalMachine, key, QStringLiteral("Type"), 0x10);
    records.addText(RegistryRoot::LocalMachine,
                    key,
                    QStringLiteral("ObjectName"),
                    QStringLiteral("LocalSystem"));
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(
        journal->recordBefore(item(LeftoverItem::Type::Service, QStringLiteral("AcmeSvc")), records)
            .isEmpty());
    journal->recordOutcome(true);
    records.removeKeyTree(RegistryRoot::LocalMachine, key);

    FakeSystemChanges changes;
    for (int round = 0; round < 2; ++round) {
        const auto steps = UninstallChangeJournal::undo(journal->filePath(), records, changes);
        QVERIFY2(steps.first().ok, qPrintable(steps.first().message));
    }
    QCOMPARE(changes.creates, 1);  // the second undo finds it there
    QVERIFY(records.hasKey(RegistryRoot::LocalMachine, key));
}

void TestUninstallChangeJournal::serviceUndoRefusesAnAccountThatNeedsAPassword() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    const QString key = kServices + QStringLiteral("\\AcmeSvc");
    records.addText(RegistryRoot::LocalMachine,
                    key,
                    QStringLiteral("ImagePath"),
                    QStringLiteral("C:\\Acme\\svc.exe"));
    records.addDword(RegistryRoot::LocalMachine, key, QStringLiteral("Type"), 0x10);
    records.addText(RegistryRoot::LocalMachine,
                    key,
                    QStringLiteral("ObjectName"),
                    QStringLiteral(".\\svcuser"));
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(
        journal->recordBefore(item(LeftoverItem::Type::Service, QStringLiteral("AcmeSvc")), records)
            .isEmpty());
    journal->recordOutcome(true);
    FakeSystemChanges changes;
    const auto steps = UninstallChangeJournal::undo(journal->filePath(), records, changes);
    QVERIFY(!steps.first().ok);
    QVERIFY(steps.first().message.contains(QStringLiteral("password")));
    QCOMPARE(changes.creates, 0);
}

void TestUninstallChangeJournal::taskXmlIsBackedUpAndRegisteredOnUndoOnce() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    const QString file = QStringLiteral("C:\\Windows\\System32\\Tasks\\Acme\\Updater");
    records.addFile(file, QByteArray("<Task><Actions/></Task>"));
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(journal
                ->recordBefore(item(LeftoverItem::Type::ScheduledTask,
                                    QStringLiteral("\\Acme\\Updater")),
                               records)
                .isEmpty());
    journal->recordOutcome(true);
    records.removeFile(file);

    FakeSystemChanges changes;
    auto steps = UninstallChangeJournal::undo(journal->filePath(), records, changes);
    QVERIFY(steps.first().ok);
    QCOMPARE(changes.tasks.value(QStringLiteral("\\Acme\\Updater")),
             QByteArray("<Task><Actions/></Task>"));
    records.addFile(file,
                    QByteArray("<Task><Actions/></Task>"));  // the Task Scheduler wrote it again
    steps = UninstallChangeJournal::undo(journal->filePath(), records, changes);
    QVERIFY(steps.first().ok);
    QCOMPARE(changes.registers, 1);
}

void TestUninstallChangeJournal::unreadableTaskRefusesTheChange() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(
        !journal
             ->recordBefore(item(LeftoverItem::Type::ScheduledTask, QStringLiteral("\\Acme\\Gone")),
                            records)
             .isEmpty());
    QVERIFY(
        !journal
             ->recordBefore(item(LeftoverItem::Type::ScheduledTask, QStringLiteral("\\..\\..\\x")),
                            records)
             .isEmpty());
}

void TestUninstallChangeJournal::firewallRuleDefinitionsAreBackedUpAndWrittenBack() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    const QString rule = QStringLiteral(
        "v2.30|Action=Allow|Active=TRUE|Dir=In|App=C:\\Program Files\\Acme\\acme.exe|Name=Acme|");
    records.addText(RegistryRoot::LocalMachine, kFirewallRules, QStringLiteral("{RULE-1}"), rule);
    records.addText(RegistryRoot::LocalMachine,
                    kFirewallRules,
                    QStringLiteral("{RULE-2}"),
                    QStringLiteral("v2.30|Action=Allow|Dir=Out|Name=Acme|"));
    LeftoverItem target = item(LeftoverItem::Type::FirewallRule, QStringLiteral("Acme"));
    target.firewallDirection = QStringLiteral("in");
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(journal->recordBefore(target, records).isEmpty());
    journal->recordOutcome(true);
    // Only the inbound rule matches what the narrowed netsh delete removes.
    QCOMPARE(entriesOf(journal->filePath())
                 .first()
                 .toObject()
                 .value(QStringLiteral("firewall"))
                 .toArray()
                 .size(),
             1);

    FakeSystemRecords after;
    after.addKey(RegistryRoot::LocalMachine, kFirewallRules);
    FakeSystemChanges changes;
    for (int round = 0; round < 2; ++round) {
        const auto steps = UninstallChangeJournal::undo(journal->filePath(), after, changes);
        QVERIFY(steps.first().ok);
    }
    const auto restored = after.value(RegistryRoot::LocalMachine,
                                      kFirewallRules,
                                      RegistryView::Native,
                                      QStringLiteral("{RULE-1}"));
    QCOMPARE(restored.value.text(), rule);
}

void TestUninstallChangeJournal::firewallRuleWithNoDefinitionRefusesTheChange() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    records.addKey(RegistryRoot::LocalMachine, kFirewallRules);
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(
        !journal
             ->recordBefore(item(LeftoverItem::Type::FirewallRule, QStringLiteral("Acme")), records)
             .isEmpty());
}

void TestUninstallChangeJournal::failedChangesAreNotUndone() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    addAcmeTree(records);
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(journal
                ->recordBefore(item(LeftoverItem::Type::RegistryKey,
                                    QStringLiteral("HKLM\\SOFTWARE\\Acme")),
                               records)
                .isEmpty());
    journal->recordOutcome(false);
    FakeSystemChanges changes;
    QVERIFY(UninstallChangeJournal::undo(journal->filePath(), records, changes).isEmpty());
    QCOMPARE(records.writes(), 0);
}

void TestUninstallChangeJournal::journalIsWrittenBeforeTheChange() {
    QTemporaryDir dir;
    FakeSystemRecords records;
    addAcmeTree(records);
    auto journal = newJournal(dir);
    QVERIFY(journal);
    QVERIFY(journal
                ->recordBefore(item(LeftoverItem::Type::RegistryKey,
                                    QStringLiteral("HKLM\\SOFTWARE\\Acme")),
                               records)
                .isEmpty());
    // Before any outcome is known, the file already holds the backup, marked pending.
    const QJsonArray entries = entriesOf(journal->filePath());
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.first().toObject().value(QStringLiteral("state")).toString(),
             QStringLiteral("pending"));
    QVERIFY(journal->filePath().endsWith(QStringLiteral("\\journal.json")));
    QVERIFY(journal->filePath().contains(QStringLiteral("\\run-")));
}

QTEST_MAIN(TestUninstallChangeJournal)
#include "test_uninstall_change_journal.moc"
