// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The profile actions the assistant runs (backup_user_profiles, backup_offline_profiles,
// restore_user_profiles), driven through the registry with arguments they must refuse. Each
// refusal happens before anything is read or written. The success paths read real profiles and
// volumes, so they run only where real hardware is allowed: backup_user_profiles here, and
// backup_offline_profiles and restore_user_profiles on a real letterless volume in
// test_offline_profile_source (discoverThenPrepare_realLetterlessVolume).

#include "sak/app_action_registry.h"
#include "sak/app_mutating_actions.h"
#include "sak/elevation_manager.h"
#include "sak/offline_profile_source.h"
#include "sak/user_profile_types.h"

#include "../support/test_hardware_guard.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using sak::AppActionRegistry;
using sak::AppActionResult;

namespace {

bool folderIsEmpty(const QString& path) {
    return QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty();
}

}  // namespace

class ProfileAppActionsTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase() { QVERIFY(sak::registerMutatingAppActionsInto(m_registry) > 0); }

    void backupUserProfiles_unknownPermissionModeIsRefused() {
        // A misspelled mode read as strip_all would drop the permissions the caller asked to
        // keep; it is refused instead and nothing is written.
        QTemporaryDir out;
        QVERIFY(out.isValid());
        const AppActionResult result = m_registry.invoke(
            QStringLiteral("backup_user_profiles"),
            QJsonObject{{QStringLiteral("destination_directory"), out.path()},
                        {QStringLiteral("permission_mode"), QStringLiteral("preserve")}});
        QVERIFY(!result.success);
        QVERIFY2(result.message.contains(QStringLiteral("permission_mode")),
                 qPrintable(result.message));
        QVERIFY(folderIsEmpty(out.path()));
    }

    void blankUsernameIsRefusedRatherThanWidenedToEveryProfile() {
        // An empty username list means "every profile". stringListArg drops blank entries, so a
        // blank name must be refused before any scan: dropping it would back up every user.
        for (const QString& action :
             {QStringLiteral("backup_user_profiles"), QStringLiteral("backup_offline_profiles")}) {
            QTemporaryDir out;
            QVERIFY(out.isValid());
            QJsonObject args{{QStringLiteral("destination_directory"), out.path()},
                             {QStringLiteral("usernames"), QJsonArray{QStringLiteral("   ")}}};
            if (action == QStringLiteral("backup_offline_profiles")) {
                args.insert(QStringLiteral("source_volume"), QStringLiteral("D:"));
            }
            const AppActionResult result = m_registry.invoke(action, args);
            QVERIFY2(!result.success, qPrintable(action));
            QVERIFY2(result.message.contains(QStringLiteral("usernames")),
                     qPrintable(result.message));
            QVERIFY(folderIsEmpty(out.path()));
        }
    }

    void backupOfflineProfiles_unknownPermissionModeIsRefusedBeforeAnyVolume() {
        QTemporaryDir out;
        QVERIFY(out.isValid());
        const AppActionResult result = m_registry.invoke(
            QStringLiteral("backup_offline_profiles"),
            QJsonObject{{QStringLiteral("destination_directory"), out.path()},
                        {QStringLiteral("source_volume"), QStringLiteral("D:")},
                        {QStringLiteral("permission_mode"), QStringLiteral("keep_all")}});
        QVERIFY(!result.success);
        QVERIFY2(result.message.contains(QStringLiteral("permission_mode")),
                 qPrintable(result.message));
        QVERIFY(folderIsEmpty(out.path()));
    }

    void backupOfflineProfiles_unknownVolumeIsRefused() {
        // A volume that does not exist is refused, never reported as an empty source. Under a
        // standard-user token the refusal is the elevation one, given before any volume is looked
        // at. Elevated, it must be the "no such installation" one, and finding that out reads this
        // PC's volumes, so that case runs only where real hardware is allowed.
        const bool elevated = sak::ElevationManager::isElevated();
        if (elevated) {
            SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
        }
        QTemporaryDir out;
        QVERIFY(out.isValid());
        const AppActionResult result = m_registry.invoke(
            QStringLiteral("backup_offline_profiles"),
            QJsonObject{{QStringLiteral("destination_directory"), out.path()},
                        {QStringLiteral("source_volume"),
                         QStringLiteral("\\\\?\\Volume{00000000-0000-0000-0000-000000000000}")}});
        QVERIFY(!result.success);
        if (elevated) {
            QVERIFY2(result.message.contains(
                         QStringLiteral("No offline Windows installation named")),
                     qPrintable(result.message));
        } else {
            QCOMPARE(result.message, sak::OfflineProfileSource::elevationRequiredMessage());
        }
        QVERIFY(folderIsEmpty(out.path()));
    }

    void backupUserProfiles_backsUpTheNamedAccount() {
        // The success path: the account running the test is backed up and the manifest written.
        SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();  // reads this PC's real profile
        const QString user = qEnvironmentVariable("USERNAME").trimmed();
        QVERIFY(!user.isEmpty());
        // Outside the profile: TEMP is inside it, and a backup refuses a destination there.
        QTemporaryDir out(QDir::current().filePath(QStringLiteral("profile-backup-XXXXXX")));
        QVERIFY(out.isValid());
        const AppActionResult result =
            m_registry.invoke(QStringLiteral("backup_user_profiles"),
                              QJsonObject{{QStringLiteral("destination_directory"), out.path()},
                                          {QStringLiteral("usernames"), QJsonArray{user}}});
        QVERIFY2(result.success, qPrintable(result.message));
        QVERIFY(QFileInfo::exists(QDir(out.path()).filePath(QStringLiteral("manifest.json"))));
        const QJsonArray names = result.data.value(QStringLiteral("usernames")).toArray();
        QCOMPARE(names.size(), 1);
        QCOMPARE(names.first().toString().compare(user, Qt::CaseInsensitive), 0);
    }

    void restoreUserProfiles_mappingForAUserNotInTheBackupIsRefused() {
        // Restoring the other users under their own names would not be what was asked.
        QTemporaryDir backup;
        QVERIFY(backup.isValid());
        sak::BackupManifest manifest;
        manifest.source_machine = QStringLiteral("OLDPC");
        sak::BackupUserData alice;
        alice.username = QStringLiteral("alice");
        alice.sid = QStringLiteral("S-1-5-21-1-2-3-1001");
        manifest.users.append(alice);
        manifest.manifest_checksum = manifest.computeManifestChecksum();
        const QString manifest_path = QDir(backup.path()).filePath(QStringLiteral("manifest.json"));
        QVERIFY(manifest.saveToFile(manifest_path));
        const QJsonArray mappings{
            QJsonObject{{QStringLiteral("source_username"), QStringLiteral("bob")},
                        {QStringLiteral("destination_username"), QStringLiteral("bob")}}};
        const AppActionResult result =
            m_registry.invoke(QStringLiteral("restore_user_profiles"),
                              QJsonObject{{QStringLiteral("backup_path"), backup.path()},
                                          {QStringLiteral("mappings"), mappings}});
        QVERIFY(!result.success);
        QVERIFY2(result.message.contains(QStringLiteral("'bob'")), qPrintable(result.message));
        QCOMPARE(QDir(backup.path()).entryList(QDir::Files),
                 QStringList{QStringLiteral("manifest.json")});
    }

private:
    AppActionRegistry m_registry;
};

QTEST_GUILESS_MAIN(ProfileAppActionsTests)
#include "test_profile_app_actions.moc"
