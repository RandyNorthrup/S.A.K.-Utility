// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_chocolatey_uninstall_worker.cpp
/// @brief The Uninstall button's worker (Application Management): it runs on its own thread,
///        hands the package to ChocolateyManager::uninstallPackage (the headless seam the
///        assistant's package tool also calls), and reports what Chocolatey said, failing the run
///        whenever Chocolatey did not uninstall. Nothing here starts choco.exe: a manager that is
///        not set up, one whose choco.exe is a stand-in that is not Chocolatey-signed, and a
///        package name that is not one each fail before a process is started.

#include "sak/chocolatey_manager.h"
#include "sak/chocolatey_uninstall_worker.h"
#include "sak/error_codes.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using sak::ChocolateyManager;
using sak::ChocolateyUninstallWorker;

namespace {

/// How long a run on the worker's thread may take: it starts no process, so it is quick; the
/// bound only keeps a broken run from hanging the suite.
constexpr int kRunMs = 30'000;

/// What one run of the worker reported.
struct Outcome {
    QString package_id;
    bool success{true};
    int exit_code{0};
    QString message;
    int failed_code{0};
    int finished_signals{0};
    int failed_signals{0};
};

/// Run @p worker on its thread to the end and collect what it reported.
Outcome runToTheEnd(ChocolateyUninstallWorker& worker) {
    QSignalSpy reported(&worker, &ChocolateyUninstallWorker::uninstallFinished);
    QSignalSpy failed(&worker, &WorkerBase::failed);
    QSignalSpy finished(&worker, &WorkerBase::finished);
    worker.start();
    Outcome outcome;
    if (!worker.wait(kRunMs)) {
        outcome.message = QStringLiteral("the worker did not finish");
        return outcome;
    }
    QCoreApplication::processEvents();
    if (reported.count() != 1) {
        outcome.message = QStringLiteral("uninstallFinished came %1 times").arg(reported.count());
        return outcome;
    }
    const QList<QVariant> said = reported.first();
    outcome.package_id = said.at(0).toString();
    outcome.success = said.at(1).toBool();
    outcome.exit_code = said.at(2).toInt();
    outcome.message = said.at(3).toString();
    outcome.finished_signals = static_cast<int>(finished.count());
    outcome.failed_signals = static_cast<int>(failed.count());
    if (!failed.isEmpty()) {
        outcome.failed_code = failed.first().at(0).toInt();
    }
    return outcome;
}

/// A manager set up on @p folder, which holds a choco.exe that is only a stand-in.
std::shared_ptr<ChocolateyManager> managerOnStandIn(const QTemporaryDir& folder) {
    QFile stand_in(QDir(folder.path()).filePath(QStringLiteral("choco.exe")));
    if (!stand_in.open(QIODevice::WriteOnly) || stand_in.write("MZ not Chocolatey") <= 0) {
        return nullptr;
    }
    stand_in.close();
    auto manager = std::make_shared<ChocolateyManager>();
    return manager->initialize(folder.path()) ? manager : nullptr;
}

}  // namespace

class TestChocolateyUninstallWorker : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void withoutChocolateyTheRunFailsAndSaysSo();
    void aManagerThatIsNotSetUpReportsItsOwnError();
    void aChocoThatIsNotChocolateySignedIsNeverStarted();
    void aPackageNameThatCouldBeAnOptionIsRefused();
};

// The panel builds a worker even when Chocolatey could not be set up; the run then fails at once,
// names the package it was asked for, and says why.
void TestChocolateyUninstallWorker::withoutChocolateyTheRunFailsAndSaysSo() {
    ChocolateyUninstallWorker worker(nullptr, QStringLiteral("7zip"));
    const Outcome outcome = runToTheEnd(worker);
    QCOMPARE(outcome.package_id, QStringLiteral("7zip"));
    QVERIFY2(!outcome.success, qPrintable(outcome.message));
    QCOMPARE(outcome.exit_code, -1);
    QCOMPARE(outcome.message, QStringLiteral("Chocolatey is not set up"));
    QCOMPARE(outcome.failed_signals, 1);
    QCOMPARE(outcome.finished_signals, 0);
    QCOMPARE(outcome.failed_code, static_cast<int>(sak::error_code::execution_failed));
}

// What the manager says is what the panel shows: its error when the uninstall did not happen,
// with Chocolatey's exit code, and the run fails so the panel does not report a removal.
void TestChocolateyUninstallWorker::aManagerThatIsNotSetUpReportsItsOwnError() {
    auto manager = std::make_shared<ChocolateyManager>();
    QVERIFY(!manager->isInitialized());
    ChocolateyUninstallWorker worker(manager, QStringLiteral("googlechrome"));
    const Outcome outcome = runToTheEnd(worker);
    QCOMPARE(outcome.package_id, QStringLiteral("googlechrome"));
    QVERIFY(!outcome.success);
    QCOMPARE(outcome.exit_code, -1);
    QCOMPARE(outcome.message, QStringLiteral("ChocolateyManager not initialized"));
    QCOMPARE(outcome.failed_signals, 1);
    QCOMPARE(outcome.finished_signals, 0);
    QCOMPARE(outcome.failed_code, static_cast<int>(sak::error_code::execution_failed));
}

// The worker goes through the manager's one choke point, which proves choco.exe is Chocolatey's
// before every run: a stand-in that is not signed by Chocolatey is refused, and the refusal
// reaches the panel.
void TestChocolateyUninstallWorker::aChocoThatIsNotChocolateySignedIsNeverStarted() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto manager = managerOnStandIn(folder);
    QVERIFY2(manager != nullptr, "a manager could not be set up on the stand-in choco.exe");
    QVERIFY(manager->isInitialized());
    ChocolateyUninstallWorker worker(manager, QStringLiteral("vlc"));
    const Outcome outcome = runToTheEnd(worker);
    QCOMPARE(outcome.package_id, QStringLiteral("vlc"));
    QVERIFY(!outcome.success);
    QCOMPARE(outcome.message, QStringLiteral("Bundled choco.exe failed authenticity verification"));
    QCOMPARE(outcome.failed_signals, 1);
    QCOMPARE(outcome.finished_signals, 0);
}

// The package id goes to choco.exe as an argument, so one that could be read as an option is
// refused by the manager before anything runs, and the worker passes that on.
void TestChocolateyUninstallWorker::aPackageNameThatCouldBeAnOptionIsRefused() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto manager = managerOnStandIn(folder);
    QVERIFY2(manager != nullptr, "a manager could not be set up on the stand-in choco.exe");
    ChocolateyUninstallWorker worker(manager, QStringLiteral("--force"));
    const Outcome outcome = runToTheEnd(worker);
    QCOMPARE(outcome.package_id, QStringLiteral("--force"));
    QVERIFY(!outcome.success);
    QCOMPARE(outcome.message, QStringLiteral("Invalid package name: --force"));
    QCOMPARE(outcome.failed_signals, 1);
}

QTEST_GUILESS_MAIN(TestChocolateyUninstallWorker)
#include "test_chocolatey_uninstall_worker.moc"
