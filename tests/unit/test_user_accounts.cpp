// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_user_accounts.cpp
/// @brief Whose data a scan reads: the signed-in person is explorer.exe's owner, not the elevated
///        account; other accounts are read only when Windows has their hive loaded.

#include "sak/user_accounts.h"

#include "../support/fake_system_records.h"

#include <QtTest/QtTest>

#include <utility>

using namespace sak;
using sak::test::FakeSystemRecords;

namespace {

const QString kPerson = QStringLiteral("S-1-5-21-1-2-3-1001");
const QString kAdmin = QStringLiteral("S-1-5-21-1-2-3-500");
const QString kProfileList =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList");

}  // namespace

class TestUserAccounts : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void explorersOwnerIsThePersonNotTheElevatedAccount();
    void twoOwnersCannotBeTold();
    void noExplorerOnADesktopCannotBeTold();
    void noDesktopMeansTheAccountRunningThis();
    void loadedHivesAreOrdinaryAccountsWithTheirProfiles();
    void profileFolderExpandsSystemDriveAndRefusesRelative();
    void unloadedHivesAreTheProfilesNobodyHasLoaded();
    void anAccountKeyNamesItsAccount();
    void eachLeftoverIsTiedToTheAccountItBelongsTo();
};

void TestUserAccounts::explorersOwnerIsThePersonNotTheElevatedAccount() {
    QString why;
    QCOMPARE(signedInUserFrom({kPerson, kPerson}, true, kAdmin, why), kPerson);
    QVERIFY(why.isEmpty());
}

void TestUserAccounts::twoOwnersCannotBeTold() {
    QString why;
    QVERIFY(signedInUserFrom({kPerson, kAdmin}, true, kAdmin, why).isEmpty());
    QVERIFY(why.contains(QStringLiteral("more than one")));
}

void TestUserAccounts::noExplorerOnADesktopCannotBeTold() {
    QString why;
    QVERIFY(signedInUserFrom({}, true, kAdmin, why).isEmpty());
    QVERIFY(!why.isEmpty());
}

void TestUserAccounts::noDesktopMeansTheAccountRunningThis() {
    QString why;
    QCOMPARE(signedInUserFrom({}, false, kAdmin, why), kAdmin);
}

void TestUserAccounts::loadedHivesAreOrdinaryAccountsWithTheirProfiles() {
    FakeSystemRecords records;
    for (const QString& sid : {kPerson,
                               kPerson + QStringLiteral("_Classes"),
                               QStringLiteral("S-1-5-18"),
                               QStringLiteral(".DEFAULT"),
                               kAdmin}) {
        records.addKey(RegistryRoot::Users, sid + QStringLiteral("\\Software"));
    }
    records.addText(RegistryRoot::LocalMachine,
                    kProfileList + QLatin1Char('\\') + kPerson,
                    QStringLiteral("ProfileImagePath"),
                    QStringLiteral("X:\\Users\\Pat"));
    const QVector<UserAccount> accounts = loadedUserHives(records);
    QCOMPARE(accounts.size(), 2);
    QCOMPARE(accounts.at(0).sid.compare(kPerson, Qt::CaseInsensitive) == 0
                 ? accounts.at(0).profile_folder
                 : accounts.at(1).profile_folder,
             QStringLiteral("X:\\Users\\Pat"));
}

void TestUserAccounts::profileFolderExpandsSystemDriveAndRefusesRelative() {
    FakeSystemRecords records;
    records.setWindowsDirectory(QStringLiteral("D:\\Windows"));
    records.addText(RegistryRoot::LocalMachine,
                    kProfileList + QLatin1Char('\\') + kPerson,
                    QStringLiteral("ProfileImagePath"),
                    QStringLiteral("%SystemDrive%\\Users\\Pat"));
    records.addText(RegistryRoot::LocalMachine,
                    kProfileList + QLatin1Char('\\') + kAdmin,
                    QStringLiteral("ProfileImagePath"),
                    QStringLiteral("Users\\Admin"));
    QCOMPARE(profileFolderOf(records, kPerson), QStringLiteral("D:\\Users\\Pat"));
    QVERIFY(profileFolderOf(records, kAdmin).isEmpty());
}

void TestUserAccounts::unloadedHivesAreTheProfilesNobodyHasLoaded() {
    // Owner ruling 2026-11-17: these are the hives S.A.K. may lease-load.
    FakeSystemRecords records;
    const QString away = QStringLiteral("S-1-5-21-1-2-3-1005");
    const QString no_hive = QStringLiteral("S-1-5-21-1-2-3-1006");
    const auto profile = [&records](const QString& sid, const QString& folder) {
        records.addText(RegistryRoot::LocalMachine,
                        kProfileList + QLatin1Char('\\') + sid,
                        QStringLiteral("ProfileImagePath"),
                        folder);
    };
    profile(kPerson, QStringLiteral("X:\\Users\\Pat"));
    profile(away, QStringLiteral("X:\\Users\\Sam"));
    profile(no_hive, QStringLiteral("X:\\Users\\Gone"));
    profile(QStringLiteral("S-1-5-18"),
            QStringLiteral("C:\\Windows\\system32\\config\\systemprofile"));
    records.addKey(RegistryRoot::Users, kPerson + QStringLiteral("\\Software"));  // signed in
    records.addFile(QStringLiteral("X:\\Users\\Pat\\NTUSER.DAT"));
    records.addFile(QStringLiteral("X:\\Users\\Sam\\NTUSER.DAT"));
    records.addFile(QStringLiteral("C:\\Windows\\system32\\config\\systemprofile\\NTUSER.DAT"));
    const QVector<UnloadedAccount> accounts = unloadedUserHives(records);
    QCOMPARE(accounts.size(), 1);
    QCOMPARE(accounts.first().sid, away);
    QCOMPARE(accounts.first().hive_file, QStringLiteral("X:\\Users\\Sam\\NTUSER.DAT"));
}

void TestUserAccounts::anAccountKeyNamesItsAccount() {
    QCOMPARE(accountSidOfRegistryPath(QStringLiteral("HKU\\S-1-5-21-1-2-3-1005\\Software\\Acme")),
             QStringLiteral("S-1-5-21-1-2-3-1005"));
    QCOMPARE(accountSidOfRegistryPath(QStringLiteral("hkey_users\\S-1-5-21-1-2-3-1005")),
             QStringLiteral("S-1-5-21-1-2-3-1005"));
    for (const char* other : {"HKU\\S-1-5-21-1-2-3-1005_Classes\\x",
                              "HKU\\S-1-5-18\\Software",
                              "HKU\\.DEFAULT\\Software",
                              "HKCU\\Software\\Acme",
                              "HKLM\\SOFTWARE\\S-1-5-21-1-2-3-1005"}) {
        QVERIFY2(accountSidOfRegistryPath(QString::fromLatin1(other)).isEmpty(), other);
    }
}

void TestUserAccounts::eachLeftoverIsTiedToTheAccountItBelongsTo() {
    FakeSystemRecords records;
    records.setCurrentUserSid(kAdmin);
    const QString sam = QStringLiteral("S-1-5-21-1-2-3-1005");
    for (const auto& [sid, folder] : {std::pair{kAdmin, QStringLiteral("X:\\Users\\Admin")},
                                      std::pair{sam, QStringLiteral("X:\\Users\\Sam")}}) {
        records.addText(RegistryRoot::LocalMachine,
                        kProfileList + QLatin1Char('\\') + sid,
                        QStringLiteral("ProfileImagePath"),
                        folder);
    }
    const AccountPaths accounts = AccountPaths::read(records);
    QCOMPARE(accounts.ownerOf(QStringLiteral("HKU\\") + sam + QStringLiteral("\\Software\\Acme")),
             sam);
    QCOMPARE(accounts.ownerOf(QStringLiteral("X:\\Users\\Sam\\AppData\\Roaming\\Acme")), sam);
    QVERIFY(accounts.ownerOf(QStringLiteral("X:\\Users\\Admin\\AppData\\Roaming\\Acme")).isEmpty());
    QVERIFY(accounts.ownerOf(QStringLiteral("HKU\\") + kAdmin + QStringLiteral("\\Software"))
                .isEmpty());
    QVERIFY(accounts.ownerOf(QStringLiteral("C:\\Program Files\\Acme")).isEmpty());
    QVERIFY(accounts.ownerOf(QStringLiteral("X:\\Users\\Samuel\\Acme")).isEmpty());
}

QTEST_MAIN(TestUserAccounts)
#include "test_user_accounts.moc"
