// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_hive_lease.cpp
/// @brief A hive S.A.K. loads is lease-named, read by its account's SID while held, and always
///        unloaded; the sweep unloads only what a crashed run left (owner ruling 2026-11-17).

#include "sak/hive_lease.h"

#include <QSet>
#include <QtTest/QtTest>

using namespace sak;

namespace {

/// HKEY_USERS of the test's own: what is loaded, and what each call did.
class FakeHiveLoader final : public HiveLoader {
public:
    QStringList names{QStringLiteral(".DEFAULT"), QStringLiteral("S-1-5-21-1-2-3-1001")};
    QStringList loads;
    QStringList unloads;
    bool failLoads = false;
    QSet<QString> failUnloadsOf;

    QString load(const QString& mountName, const QString& hiveFile) override {
        if (failLoads) {
            return QStringLiteral("Windows error 32");
        }
        loads.append(hiveFile);
        names.append(mountName);
        return {};
    }
    QString unload(const QString& mountName) override {
        unloads.append(mountName);
        if (failUnloadsOf.contains(mountName)) {
            return QStringLiteral("Windows error 5");
        }
        names.removeAll(mountName);
        return {};
    }
    QStringList mounted() const override { return names; }
};

const QString kAccount = QStringLiteral("S-1-5-21-1-2-3-1002");

}  // namespace

class TestHiveLease : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void leaseNamesHaveOneExactShape();
    void aLeaseIsUnloadedWhenItEnds();
    void aLeasedAccountIsReadThroughItsLease();
    void aLoadThatFailsHoldsNothing();
    void theSweepUnloadsOnlyWhatACrashedRunLeft();
    void aLeaseThatWouldNotUnloadIsSweptNextRun();
};

void TestHiveLease::leaseNamesHaveOneExactShape() {
    const QString name = newLeaseName();
    QVERIFY2(isLeaseName(name), qPrintable(name));
    QVERIFY(newLeaseName() != name);
    for (const char* other : {"SAK_",
                              "SAK_0123456789ABCDEF",
                              "SAK_0123456789abcdef0",
                              "XSAK_0123456789abcdef",
                              ".DEFAULT",
                              "S-1-5-21-1-2-3-1001",
                              "S-1-5-21-1-2-3-1001_Classes"}) {
        QVERIFY2(!isLeaseName(QString::fromLatin1(other)), other);
    }
    QVERIFY(isLeaseName(QStringLiteral("SAK_0123456789abcdef")));
}

void TestHiveLease::aLeaseIsUnloadedWhenItEnds() {
    FakeHiveLoader loader;
    QString mount;
    {
        auto lease = HiveLease::acquire(loader, QStringLiteral("C:\\copy\\SOFTWARE"));
        QVERIFY2(lease.has_value(), lease.has_value() ? "" : qPrintable(lease.error()));
        mount = (*lease)->mountName();
        QVERIFY(isLeaseName(mount));
        QVERIFY(loader.names.contains(mount));
    }
    QCOMPARE(loader.unloads, QStringList{mount});
    QVERIFY(!loader.names.contains(mount));
}

void TestHiveLease::aLeasedAccountIsReadThroughItsLease() {
    FakeHiveLoader loader;
    const QString key = kAccount + QStringLiteral("\\Software\\Acme");
    QCOMPARE(leasedUsersPath(key), key);
    auto lease = HiveLease::acquire(loader, QStringLiteral("X:\\Users\\b\\NTUSER.DAT"), kAccount);
    QVERIFY(lease.has_value());
    QVERIFY(accountHiveLeased(kAccount));
    QCOMPARE(leasedUsersPath(key), (*lease)->mountName() + QStringLiteral("\\Software\\Acme"));
    QCOMPARE(leasedUsersPath(kAccount.toLower()), (*lease)->mountName());
    // Another account, and a key of Windows' own, are not touched.
    QCOMPARE(leasedUsersPath(QStringLiteral("S-1-5-21-1-2-3-1001\\Software")),
             QStringLiteral("S-1-5-21-1-2-3-1001\\Software"));
    // One lease per account.
    QVERIFY(!HiveLease::acquire(loader, QStringLiteral("C:\\x"), kAccount).has_value());
    QVERIFY((*lease)->release().isEmpty());
    QVERIFY(!accountHiveLeased(kAccount));
    QCOMPARE(leasedUsersPath(key), key);
}

void TestHiveLease::aLoadThatFailsHoldsNothing() {
    FakeHiveLoader loader;
    loader.failLoads = true;
    const auto lease = HiveLease::acquire(loader, QStringLiteral("C:\\x\\NTUSER.DAT"), kAccount);
    QVERIFY(!lease.has_value());
    QVERIFY(lease.error().contains(QStringLiteral("Windows error 32")));
    QVERIFY(!accountHiveLeased(kAccount));
    QVERIFY(loader.unloads.isEmpty());
}

void TestHiveLease::theSweepUnloadsOnlyWhatACrashedRunLeft() {
    FakeHiveLoader loader;
    const QString left = QStringLiteral("SAK_0123456789abcdef");
    loader.names.append(left);
    loader.names.append(QStringLiteral("SAK_Backup"));  // not a lease's shape: never touched
    auto held = HiveLease::acquire(loader, QStringLiteral("C:\\copy\\SOFTWARE"));
    QVERIFY(held.has_value());
    const LeaseSweep sweep = sweepLeftoverLeases(loader);
    QCOMPARE(sweep.unloaded, QStringList{left});
    QVERIFY(sweep.failed.isEmpty());
    QCOMPARE(loader.unloads, QStringList{left});  // this run's own lease stays loaded
    QVERIFY(loader.names.contains((*held)->mountName()));
    QVERIFY(loader.names.contains(QStringLiteral("SAK_Backup")));
    QVERIFY(loader.names.contains(QStringLiteral("S-1-5-21-1-2-3-1001")));
}

void TestHiveLease::aLeaseThatWouldNotUnloadIsSweptNextRun() {
    FakeHiveLoader loader;
    auto lease = HiveLease::acquire(loader, QStringLiteral("C:\\copy\\SOFTWARE"));
    QVERIFY(lease.has_value());
    const QString mount = (*lease)->mountName();
    loader.failUnloadsOf.insert(mount);
    QVERIFY(!(*lease)->release().isEmpty());
    QVERIFY(loader.names.contains(mount));
    loader.failUnloadsOf.clear();
    // Released, so no longer this run's: the sweep takes it.
    QCOMPARE(sweepLeftoverLeases(loader).unloaded, QStringList{mount});
    QVERIFY(!loader.names.contains(mount));
}

QTEST_GUILESS_MAIN(TestHiveLease)
#include "test_hive_lease.moc"
