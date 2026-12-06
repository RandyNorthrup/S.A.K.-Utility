// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The profile actions the assistant runs (backup_user_profiles, backup_offline_profiles,
// restore_user_profiles), driven through the registry with arguments they must refuse. Each
// refusal happens before anything is read or written.

#include "sak/app_action_registry.h"
#include "sak/app_mutating_actions.h"
#include "sak/user_profile_types.h"

#include <QDir>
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
        // A volume that does not exist is refused, never reported as an empty source.
        QTemporaryDir out;
        QVERIFY(out.isValid());
        const AppActionResult result = m_registry.invoke(
            QStringLiteral("backup_offline_profiles"),
            QJsonObject{{QStringLiteral("destination_directory"), out.path()},
                        {QStringLiteral("source_volume"),
                         QStringLiteral("\\\\?\\Volume{00000000-0000-0000-0000-000000000000}")}});
        QVERIFY(!result.success);
        QVERIFY(!result.message.isEmpty());
        QVERIFY(folderIsEmpty(out.path()));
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
