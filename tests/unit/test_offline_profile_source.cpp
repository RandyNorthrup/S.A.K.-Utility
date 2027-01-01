// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_offline_profile_source.cpp
/// @brief Unit tests for the offline profile rescue seams: pure decisions, a temp-tree
///        Users scan with a junction canary, and the recovery-key staging lifecycle.

#include "sak/app_action_registry.h"
#include "sak/app_mutating_actions.h"
#include "sak/app_paths.h"
#include "sak/no_follow_fs.h"
#include "sak/offline_profile_source.h"

#include "../support/junction_fixture.h"
#include "../support/test_hardware_guard.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QtTest>

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>

#include <windows.h>

#include <ntsecapi.h>
#include <sddl.h>

using namespace sak;

namespace {

/// @brief A SAM\Domains\Account "V" value as Windows stores it: variable-length data whose
///        last 24 bytes are the account domain's SID (revision 1, four sub-authorities,
///        authority 5, then 21 and three machine dwords). That layout is pinned against a SAM
///        saved from the live machine by readOfflineHives_liveMachineHives; this fixture pins
///        the parser's shape rules.
QByteArray makeSamAccountV(quint32 a, quint32 b, quint32 c, int leading_size = 0x100) {
    constexpr int kSidBytes = 24;
    QByteArray sid(kSidBytes, '\0');
    auto* p = reinterpret_cast<unsigned char*>(sid.data());
    p[0] = 1;  // revision
    p[1] = 4;  // four sub-authorities: 21, a, b, c
    p[7] = 5;  // the 6-byte big-endian authority (bytes 2..7): NT
    const quint32 subs[4] = {21, a, b, c};
    memcpy(p + 8, subs, sizeof(subs));
    return QByteArray(leading_size, '\x7A') + sid;
}

/// @brief Offset of the SID inside a makeSamAccountV value.
int samSidOffset(const QByteArray& value) {
    return static_cast<int>(value.size()) - 24;
}

OfflineHiveFacts makeFacts(const QString& machine_sid, const QVector<OfflineHiveProfileRow>& rows) {
    OfflineHiveFacts facts;
    facts.machine_sid = machine_sid;
    facts.machine_sid_ok = !machine_sid.isEmpty();
    facts.profile_list = rows;
    facts.profile_list_ok = true;
    return facts;
}

OfflineProfileEntry findEntry(const QVector<OfflineProfileEntry>& entries, const QString& name) {
    for (const auto& entry : entries) {
        if (entry.folder_name.compare(name, Qt::CaseInsensitive) == 0) {
            return entry;
        }
    }
    return {};
}

}  // namespace

class TestOfflineProfileSource : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void normalizeVolumeRoot_trailingSlash();
    void isVolumeGuidPath_shape();
    void isLiveSystemRoot_sameVolumeSpelledDifferently();
    void isReservedProfileFolderName_builtins();
    void machineSidFromSamAccountV_parsesTrailingSid();
    void machineSidFromSamAccountV_rejectsGarbage();
    void controlSetKeyName_padsAndRejects();
    void matchVolumeRequest_exactOnly();
    void sidBelongsToMachine_prefixAndEmpty();
    void profileSkipReason_everyCase();
    void normalizeRecoveryKey_canonicalAndRejects();
    void bitLockerUnlockScript_carriesPlaceholderNotKey();
    void bitLockerUnlockScript_rejectsBadInputs();
    void unlockEncryptedVolume_stagesKeyAndShredsIt();
    void unlockEncryptedVolume_runnerFailureStillShreds();
    void unlockEncryptedVolume_keyThatLeavesItLockedIsRefused();
    void scanUsersDirectory_tempTreeDecisions();
    void scanUsersDirectory_junctionRefusedCanaryIntact();
    void scanUsersDirectory_sizeWalkSkipsJunctionOutsideRoot();
    void scanUsersDirectory_unreadableHivesSkipEveryFolder();
    void scanUsersDirectory_missingUsersIsGenuineEmpty();
    void scanUsersDirectory_bakTwinMatchedOnce();
    void staleKeyNames_onlyKeysWhoseOwnerIsGone();
    void scanUsersDirectory_stopsWhenAskedToAndDropsTheHalfList();
    void scanUsersDirectory_stoppedDuringFolderMeasurementDropsTheProfile();
    void scanUsersDirectory_stopInsideOneFoldersWalkDropsTheProfile();
    void discover_stoppedBeforeEnumeratingReportsCancelledWithNoList();
    void discover_unelevatedRefuses();
    void discoverVolume_rejectsNonGuidAndLiveSystem();
    void readOfflineHives_liveMachineHives();
    void readBinary_oversizedValueIsRefused();
    void unmountRunDirectory_refusesForeignPath();
    void mountVolumeToRunDirectory_requiresGuidAndSessionTemp();
    void mountAndUnmount_realVolumeWithoutLetter();
    void discoverThenPrepare_realLetterlessVolume();
    void exfatRunFolder_mountsAtADriveLetter();
    void backupOfflineProfiles_noHiveAndNoJunctionFromInsideAFolder();
};

void TestOfflineProfileSource::normalizeVolumeRoot_trailingSlash() {
    QCOMPARE(OfflineProfileSource::normalizeVolumeRoot(QStringLiteral("E:")),
             QStringLiteral("E:\\"));
    QCOMPARE(OfflineProfileSource::normalizeVolumeRoot(QStringLiteral("E:/")),
             QStringLiteral("E:\\"));
    QCOMPARE(OfflineProfileSource::normalizeVolumeRoot(QStringLiteral("E:\\\\")),
             QStringLiteral("E:\\"));
}

void TestOfflineProfileSource::isVolumeGuidPath_shape() {
    const QString good = QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcdef}");
    QVERIFY(OfflineProfileSource::isVolumeGuidPath(good));
    QVERIFY(!OfflineProfileSource::isVolumeGuidPath(good + QLatin1Char('\\')));  // trailing slash
    QVERIFY(!OfflineProfileSource::isVolumeGuidPath(QStringLiteral("E:\\")));
    QVERIFY(!OfflineProfileSource::isVolumeGuidPath(
        QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcde}")));   // short
    QVERIFY(!OfflineProfileSource::isVolumeGuidPath(
        QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcdeg}")));  // non-hex
    QVERIFY(!OfflineProfileSource::isVolumeGuidPath(
        QStringLiteral("\\\\?\\Volume{1234567890abcdef0123456789abcdef}")));      // no dashes
}

void TestOfflineProfileSource::isLiveSystemRoot_sameVolumeSpelledDifferently() {
    const QString guid = QStringLiteral("\\\\?\\Volume{aaaa0000-0000-0000-0000-000000000001}");
    QVERIFY(OfflineProfileSource::isLiveSystemRoot(guid, guid));
    QVERIFY(OfflineProfileSource::isLiveSystemRoot(guid + QLatin1Char('\\'), guid));
    QVERIFY(OfflineProfileSource::isLiveSystemRoot(guid.toLower(), guid.toUpper()));
    QVERIFY(!OfflineProfileSource::isLiveSystemRoot(guid, QStringLiteral("C:\\")));
    QVERIFY(!OfflineProfileSource::isLiveSystemRoot(QString(), guid));  // empty never matches
}

void TestOfflineProfileSource::isReservedProfileFolderName_builtins() {
    QVERIFY(OfflineProfileSource::isReservedProfileFolderName(QStringLiteral("Public")));
    QVERIFY(OfflineProfileSource::isReservedProfileFolderName(QStringLiteral("public")));
    QVERIFY(OfflineProfileSource::isReservedProfileFolderName(QStringLiteral("Default")));
    QVERIFY(OfflineProfileSource::isReservedProfileFolderName(QStringLiteral("Default User")));
    QVERIFY(OfflineProfileSource::isReservedProfileFolderName(QStringLiteral("All Users")));
    QVERIFY(!OfflineProfileSource::isReservedProfileFolderName(QStringLiteral("alice")));
}

void TestOfflineProfileSource::machineSidFromSamAccountV_parsesTrailingSid() {
    const QString sid = OfflineProfileSource::machineSidFromSamAccountV(
        makeSamAccountV(0x11'22'33'44, 0x55'66'77'88, 0x99'aa'bb'cc));
    // Pinned as literal decimals, not recomputed from the hex inputs: the decimal
    // form is what the manifest and the wizard carry. 0x11223344 = 287454020,
    // 0x55667788 = 1432778632, 0x99aabbcc = 2578103244.
    QCOMPARE(sid, QStringLiteral("S-1-5-21-287454020-1432778632-2578103244"));
    // Exactly the SID is enough; one byte short is not.
    QCOMPARE(OfflineProfileSource::machineSidFromSamAccountV(makeSamAccountV(1, 2, 3, 0)),
             QStringLiteral("S-1-5-21-1-2-3"));
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(makeSamAccountV(1, 2, 3, 0).mid(1))
                .isEmpty());
    // The layout an earlier synthesized fixture used -- a SID at offset 0x0C of "F" with
    // filler after it -- is not where Windows keeps it, and parses to nothing.
    QByteArray synthesized_f(512, '\x7A');
    const QByteArray sid_bytes = makeSamAccountV(1, 2, 3, 0);
    synthesized_f.replace(0x0C, sid_bytes.size(), sid_bytes);
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(synthesized_f).isEmpty());
}

void TestOfflineProfileSource::machineSidFromSamAccountV_rejectsGarbage() {
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(QByteArray()).isEmpty());
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(QByteArray(512, '\x00')).isEmpty());
    QByteArray wrong_revision = makeSamAccountV(1, 2, 3);
    wrong_revision[samSidOffset(wrong_revision)] = 2;
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(wrong_revision).isEmpty());
    QByteArray wrong_count = makeSamAccountV(1, 2, 3);
    wrong_count[samSidOffset(wrong_count) + 1] = 5;
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(wrong_count).isEmpty());
    QByteArray wrong_authority = makeSamAccountV(1, 2, 3);
    wrong_authority[samSidOffset(wrong_authority) + 7] = 18;  // authority 18, not 5
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(wrong_authority).isEmpty());
    QByteArray wrong_identity = makeSamAccountV(1, 2, 3);
    const quint32 subs[4] = {16, 1, 2, 3};  // first sub-authority is not 21
    memcpy(wrong_identity.data() + samSidOffset(wrong_identity) + 8, subs, sizeof(subs));
    QVERIFY(OfflineProfileSource::machineSidFromSamAccountV(wrong_identity).isEmpty());
}

void TestOfflineProfileSource::controlSetKeyName_padsAndRejects() {
    // Select\Default is a REG_DWORD; 1 names ControlSet001, never "ControlSet1".
    QCOMPARE(OfflineProfileSource::controlSetKeyName(1), QStringLiteral("ControlSet001"));
    QCOMPARE(OfflineProfileSource::controlSetKeyName(2), QStringLiteral("ControlSet002"));
    QCOMPARE(OfflineProfileSource::controlSetKeyName(12), QStringLiteral("ControlSet012"));
    QCOMPARE(OfflineProfileSource::controlSetKeyName(999), QStringLiteral("ControlSet999"));
    QVERIFY(OfflineProfileSource::controlSetKeyName(0).isEmpty());
    QVERIFY(OfflineProfileSource::controlSetKeyName(1000).isEmpty());
}

void TestOfflineProfileSource::matchVolumeRequest_exactOnly() {
    OfflineSourceDiscovery discovery;
    discovery.enumeration_ok = true;
    OfflineVolumeSource lettered;
    lettered.root_path = QStringLiteral("D:\\");
    lettered.volume_name = QStringLiteral("\\\\?\\Volume{11111111-2222-3333-4444-555555555555}");
    lettered.display_name = QStringLiteral("Data (D:)");
    OfflineVolumeSource unlettered;
    unlettered.volume_name = QStringLiteral("\\\\?\\Volume{eeeeeeee-eeee-eeee-eeee-eeeeeeeeeeee}");
    unlettered.display_name = QStringLiteral("Old disk");
    discovery.volumes = {lettered, unlettered};
    const QString label = QStringLiteral("test");

    for (const QString& spelling : {QStringLiteral("D"),
                                    QStringLiteral("d:"),
                                    QStringLiteral("D:\\"),
                                    QStringLiteral("D:/")}) {
        const auto found = OfflineProfileSource::matchVolumeRequest(discovery, spelling, label);
        QVERIFY2(found.has_value(), qPrintable(spelling));
        QCOMPARE(found->volume_name, lettered.volume_name);
    }
    for (const QString& spelling : {unlettered.volume_name,
                                    unlettered.volume_name + QLatin1Char('\\'),
                                    unlettered.volume_name.toUpper()}) {
        const auto found = OfflineProfileSource::matchVolumeRequest(discovery, spelling, label);
        QVERIFY2(found.has_value(), qPrintable(spelling));
        QCOMPARE(found->volume_name, unlettered.volume_name);
    }
    QVERIFY(OfflineProfileSource::matchVolumeRequest(discovery, QStringLiteral("Old disk"), label)
                .has_value());
    // A short request must not select a volume because it occurs inside a GUID or a label.
    for (const QString& spelling : {QStringLiteral("E"),
                                    QStringLiteral("e:"),
                                    QStringLiteral("eeee"),
                                    QStringLiteral("\\\\?\\Volume{eeeeeeee"),
                                    QStringLiteral("Old"),
                                    QStringLiteral("D:\\Users")}) {
        QVERIFY2(!OfflineProfileSource::matchVolumeRequest(discovery, spelling, label).has_value(),
                 qPrintable(spelling));
    }
}

void TestOfflineProfileSource::sidBelongsToMachine_prefixAndEmpty() {
    const QString machine = QStringLiteral("S-1-5-21-1-2-3");
    QVERIFY(
        OfflineProfileSource::sidBelongsToMachine(QStringLiteral("S-1-5-21-1-2-3-1001"), machine));
    QVERIFY(OfflineProfileSource::sidBelongsToMachine(QStringLiteral("s-1-5-21-1-2-3-500"),
                                                      machine.toUpper()));
    // Domain account: same shape, different authority.
    QVERIFY(
        !OfflineProfileSource::sidBelongsToMachine(QStringLiteral("S-1-5-21-9-9-9-1001"), machine));
    // A machine that is a SID PREFIX of another machine is NOT a member of it: -4 is a
    // different machine, not a RID of this one.
    QVERIFY(!OfflineProfileSource::sidBelongsToMachine(QStringLiteral("S-1-5-21-1-2-34"), machine));
    QVERIFY(!OfflineProfileSource::sidBelongsToMachine(QString(), machine));
    QVERIFY(!OfflineProfileSource::sidBelongsToMachine(QStringLiteral("S-1-5-21-1-2-3-1001"),
                                                       QString()));
}

void TestOfflineProfileSource::profileSkipReason_everyCase() {
    const QString machine = QStringLiteral("S-1-5-21-1-2-3");
    QVERIFY(
        OfflineProfileSource::profileSkipReason(QStringLiteral("Public"), QString(), machine, true)
            .contains(QStringLiteral("Built-in")));
    // ProfileList unreadable: fail closed. Nothing proves the folder is a local account, so it
    QVERIFY(OfflineProfileSource::profileSkipReason(
                QStringLiteral("alice"), QStringLiteral("S-1-5-21-1-2-3-1001"), machine, false)
                .contains(QStringLiteral("could not be read")));
    // Hive read, folder with no account record: skipped, not guessed.
    QVERIFY(
        OfflineProfileSource::profileSkipReason(QStringLiteral("ghost"), QString(), machine, true)
            .contains(QStringLiteral("No single account record")));
    // Hive read, ProfileList fine but SAM unreadable: cannot PROVE local, so skipped.
    QVERIFY(OfflineProfileSource::profileSkipReason(
                QStringLiteral("alice"), QStringLiteral("S-1-5-21-1-2-3-1001"), QString(), true)
                .contains(QStringLiteral("SAM")));
    // Domain profile: skipped with its reason.
    QVERIFY(OfflineProfileSource::profileSkipReason(
                QStringLiteral("jsmith"), QStringLiteral("S-1-5-21-9-9-9-1001"), machine, true)
                .contains(QStringLiteral("Domain")));
    // Local profile: included.
    QVERIFY(OfflineProfileSource::profileSkipReason(
                QStringLiteral("alice"), QStringLiteral("S-1-5-21-1-2-3-1001"), machine, true)
                .isEmpty());
}

void TestOfflineProfileSource::normalizeRecoveryKey_canonicalAndRejects() {
    const QString typed =
        QStringLiteral("  111111-222222-333333-444444-555555-666666-777777-888888  ");
    auto good = OfflineProfileSource::normalizeRecoveryKey(typed);
    QVERIFY(good.has_value());
    QCOMPARE(*good, QStringLiteral("111111-222222-333333-444444-555555-666666-777777-888888"));
    // Spaces and stray punctuation between groups are the shape people actually type.
    auto spaced = OfflineProfileSource::normalizeRecoveryKey(
        QStringLiteral("111111 222222 333333 444444 555555 666666 777777 888888"));
    QVERIFY(spaced.has_value());
    QCOMPARE(*spaced, *good);
    // 47 digits: refused, and the error counts without echoing digits.
    auto short_key = OfflineProfileSource::normalizeRecoveryKey(
        QStringLiteral("11111122222233333344444455555566666677777788888"));
    QVERIFY(!short_key.has_value());
    QVERIFY(short_key.error().contains(QStringLiteral("47")));
    QVERIFY(!short_key.error().contains(QStringLiteral("111111")));
    auto letters = OfflineProfileSource::normalizeRecoveryKey(
        QStringLiteral("111111-222222-333333-444444-555555-666666-777777-88888A"));
    QVERIFY(!letters.has_value());
    QVERIFY(letters.error().contains(QStringLiteral("letters")));
}

void TestOfflineProfileSource::bitLockerUnlockScript_carriesPlaceholderNotKey() {
    const QString volume = QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcdef}");
    auto script = OfflineProfileSource::bitLockerUnlockScript(volume);
    QVERIFY(script.has_value());
    QVERIFY(script->contains(QStringLiteral("Unlock-BitLocker")));
    QVERIFY(
        script->contains(QStringLiteral("-MountPoint '\\\\?\\Volume{12345678-90ab-cdef-0123-"
                                        "456789abcdef}\\'")));
    // The key file is named only by the placeholder StagedScriptCredentials replaces.
    QVERIFY(script->contains(OfflineProfileSource::recoveryKeyFilePlaceholder()));
    QVERIFY(script->contains(QStringLiteral("SAK-OFFLINE-UNLOCK-OK")));
    // The script never takes the key at all. A volume GUID legitimately holds long digit runs,
    // so the check is for the RECOVERY-KEY shape (six digits, dash, six digits).
    QVERIFY(!script->contains(QRegularExpression(QStringLiteral("\\d{6}-\\d{6}"))));
}

void TestOfflineProfileSource::bitLockerUnlockScript_rejectsBadInputs() {
    QVERIFY(!OfflineProfileSource::bitLockerUnlockScript(QStringLiteral("E:")).has_value());
    QVERIFY(!OfflineProfileSource::bitLockerUnlockScript(QStringLiteral("\\\\?\\Volume{bad-guid}"))
                 .has_value());
    QVERIFY(!OfflineProfileSource::bitLockerUnlockScript(QString()).has_value());
}

namespace {

/// @brief Runs @p script in Windows PowerShell and returns its standard output, or the failure.
///        Used as the elevated-script runner so a generated script's own text is what runs, not
///        a copy of it.
std::expected<QString, QString> runPowerShellScript(const QString& script) {
    // A script file runs as one script, the way the elevation helper runs it: a terminating
    // error ends it with a failure (read from standard input, each statement would run on its
    // own and the next one would still run after a Stop). The file is held read-only in this
    // run's folder while PowerShell reads it. Its text is not on the command line, so the
    // hardware guard's command-line scan does not see it; the unit-test scripts that use this
    // runner put a stand-in in front of every cmdlet that would touch a device.
    // Windows PowerShell reads a script file without a byte-order mark as ANSI.
    const QByteArray bytes = (QChar(QChar::ByteOrderMark) + script).toUtf8();
    auto staged = sak::app_paths::writeHeldSessionTempFile(
        QStringLiteral("sak-test-script-%1.ps1").arg(no_follow::randomToken()), bytes);
    if (!staged) {
        return std::unexpected(QStringLiteral("could not stage the script: ") + staged.error());
    }
    const QString script_path = staged->second;
    const auto remove_script = qScopeGuard([&staged, &script_path] {
        staged->first.reset();
        QFile::remove(script_path);
    });
    QProcess shell;
    shell.start(QDir(qEnvironmentVariable("SystemRoot"))
                    .filePath(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe")),
                {QStringLiteral("-NoProfile"),
                 QStringLiteral("-NonInteractive"),
                 QStringLiteral("-ExecutionPolicy"),
                 QStringLiteral("Bypass"),
                 QStringLiteral("-File"),
                 QDir::toNativeSeparators(script_path)});
    if (!shell.waitForStarted(10'000)) {
        return std::unexpected(
            QStringLiteral("could not start powershell.exe: %1").arg(shell.errorString()));
    }
    shell.closeWriteChannel();
    if (!shell.waitForFinished(180'000)) {
        shell.kill();
        shell.waitForFinished(5000);
        return std::unexpected(QStringLiteral("powershell.exe timed out"));
    }
    const QString output = QString::fromLocal8Bit(shell.readAllStandardOutput());
    if (shell.exitStatus() != QProcess::NormalExit || shell.exitCode() != 0) {
        return std::unexpected(
            QStringLiteral("powershell.exe exit %1: %2 %3")
                .arg(shell.exitCode())
                .arg(output, QString::fromLocal8Bit(shell.readAllStandardError())));
    }
    return output;
}

/// @brief The staged key file's path, read out of the script the way the script reads it.
QString stagedKeyPathIn(const QString& script) {
    const QString anchor = QStringLiteral("ReadAllText('");
    const int start = script.indexOf(anchor);
    const int end = start < 0 ? -1 : script.indexOf(QLatin1Char('\''), start + anchor.size());
    if (start < 0 || end <= start) {
        return {};
    }
    return script.mid(start + anchor.size(), end - start - anchor.size())
        .replace(QStringLiteral("''"), QStringLiteral("'"));
}

/// @brief A stand-in Unlock-BitLocker that reports what it was given, so the generated
///        unlock script runs end to end without touching a real volume.
const char* const kUnlockBitLockerStandIn =
    "function Unlock-BitLocker { param([string]$MountPoint, [string]$RecoveryPassword) "
    "[Console]::Out.WriteLine('STANDIN-MOUNT=' + $MountPoint); "
    "[Console]::Out.WriteLine('STANDIN-KEY=' + $RecoveryPassword); "
    "$global:SakStandInUnlocked = $true }\n"
    "function Get-BitLockerVolume { param([string]$MountPoint) "
    "[pscustomobject]@{ LockStatus = $(if ($global:SakStandInUnlocked) { 'Unlocked' } "
    "else { 'Locked' }) } }\n";

/// @brief What Windows Server 2022 did with a wrong recovery key: Unlock-BitLocker returned
///        normally and the volume stayed locked.
const char* const kUnlockBitLockerIgnoringStandIn =
    "function Unlock-BitLocker { param([string]$MountPoint, [string]$RecoveryPassword) }\n"
    "function Get-BitLockerVolume { param([string]$MountPoint) "
    "[pscustomobject]@{ LockStatus = 'Locked' } }\n";

}  // namespace

void TestOfflineProfileSource::unlockEncryptedVolume_stagesKeyAndShredsIt() {
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    const QString session = sak::app_paths::sessionTempDirectory();
    QVERIFY(!session.isEmpty());

    // A QVERIFY inside a lambda that returns std::expected is a compile error, so the runner
    // records what it saw and the slot asserts on it after the call. The runner RUNS the staged
    // script (with a stand-in Unlock-BitLocker), so the key file it reads is the real one.
    QString captured_script;
    QString staged_path;
    QString script_output;
    OfflineProfileSource::ElevatedScriptRunner runner =
        [&](const QString& script, const QString&) -> std::expected<QString, QString> {
        captured_script = script;
        staged_path = stagedKeyPathIn(script);
        auto output = runPowerShellScript(QLatin1String(kUnlockBitLockerStandIn) + script);
        script_output = output ? *output : output.error();
        return output;
    };

    const QString volume = QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcdef}");
    const QString key = QStringLiteral("111111-222222-333333-444444-555555-666666-777777-888888");
    // Typed the way people type it; the staged file holds the normalized form.
    const auto result = OfflineProfileSource::unlockEncryptedVolume(
        volume,
        QStringLiteral(" 111111 222222 333333 444444 555555 666666 777777 888888 "),
        runner);
    QVERIFY2(result.has_value(), qPrintable(result ? QString() : result.error()));
    QVERIFY2(script_output.contains(QStringLiteral("STANDIN-KEY=") + key),
             qPrintable(script_output));
    QVERIFY2(script_output.contains(QStringLiteral("STANDIN-MOUNT=") + volume + QLatin1Char('\\')),
             qPrintable(script_output));
    QVERIFY(!staged_path.isEmpty());
    QVERIFY(QDir::fromNativeSeparators(staged_path)
                .startsWith(QDir::fromNativeSeparators(session), Qt::CaseInsensitive));
    // The digits never entered the script text; only the held file's path did.
    QVERIFY(!captured_script.contains(QStringLiteral("111111")));
    QVERIFY(!captured_script.contains(OfflineProfileSource::recoveryKeyFilePlaceholder()));
    // After the run the staged key file is gone (zeroed and removed).
    QVERIFY(!QFileInfo::exists(staged_path));
}

void TestOfflineProfileSource::unlockEncryptedVolume_runnerFailureStillShreds() {
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    QString staged_path;
    bool held_while_running = false;
    OfflineProfileSource::ElevatedScriptRunner failing =
        [&](const QString& script, const QString&) -> std::expected<QString, QString> {
        staged_path = stagedKeyPathIn(script);
        held_while_running = QFileInfo::exists(staged_path);
        return std::unexpected(QStringLiteral("helper refused"));
    };
    const QString volume = QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcdef}");
    const auto result = OfflineProfileSource::unlockEncryptedVolume(
        volume, QStringLiteral("111111-222222-333333-444444-555555-666666-777777-888888"), failing);
    QVERIFY(!result.has_value());
    QCOMPARE(result.error(), QStringLiteral("helper refused"));
    QVERIFY(!staged_path.isEmpty());
    QVERIFY(held_while_running);
    QVERIFY(!QFileInfo::exists(staged_path));
}

void TestOfflineProfileSource::unlockEncryptedVolume_keyThatLeavesItLockedIsRefused() {
    // The generated script runs against a stand-in that, like the real cmdlet given a wrong
    // key on Windows Server 2022, returns normally and leaves the volume locked.
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    QString staged_path;
    OfflineProfileSource::ElevatedScriptRunner runner =
        [&](const QString& script, const QString&) -> std::expected<QString, QString> {
        staged_path = stagedKeyPathIn(script);
        return runPowerShellScript(QLatin1String(kUnlockBitLockerIgnoringStandIn) + script);
    };
    const QString volume = QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcdef}");
    const auto result = OfflineProfileSource::unlockEncryptedVolume(
        volume, QStringLiteral("111111-222222-333333-444444-555555-666666-777777-888888"), runner);
    QVERIFY(!result.has_value());
    QVERIFY2(result.error().contains(QStringLiteral("did not unlock")), qPrintable(result.error()));
    QVERIFY(!result.error().contains(QStringLiteral("111111")));
    QVERIFY(!staged_path.isEmpty());
    QVERIFY(!QFileInfo::exists(staged_path));
}

void TestOfflineProfileSource::scanUsersDirectory_tempTreeDecisions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("Users\\alice\\Documents")));
    QVERIFY(root.mkpath(QStringLiteral("Users\\Public")));
    QVERIFY(root.mkpath(QStringLiteral("Users\\ghost")));
    QFile doc(root.filePath(QStringLiteral("Users\\alice\\Documents\\a.txt")));
    QVERIFY(doc.open(QIODevice::WriteOnly));
    doc.write("hello");  // 5 bytes, the one file the size walk will see
    doc.close();

    const QString machine = QStringLiteral("S-1-5-21-1-2-3");
    const OfflineHiveFacts facts = makeFacts(
        machine,
        {
            {QStringLiteral("S-1-5-21-1-2-3-1001"), QStringLiteral("\\Users\\alice")},
            {QStringLiteral("S-1-5-21-9-9-9-1001"), QStringLiteral("\\Users\\domainuser")},
        });

    const OfflineProfileScan scan = OfflineProfileSource::scanUsersDirectory(
        QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) + '\\', facts);
    QVERIFY(scan.error.isEmpty());
    QVERIFY(!scan.cancelled);
    const QVector<OfflineProfileEntry>& entries = scan.entries;

    const OfflineProfileEntry alice = findEntry(entries, QStringLiteral("alice"));
    QVERIFY(alice.included);
    QVERIFY(alice.skip_reason.isEmpty());
    QCOMPARE(alice.sid, QStringLiteral("S-1-5-21-1-2-3-1001"));
    QVERIFY(alice.sid_from_hive);
    QCOMPARE(alice.estimated_size_bytes, static_cast<qint64>(5));

    QVERIFY(!findEntry(entries, QStringLiteral("Public")).included);
    QVERIFY(findEntry(entries, QStringLiteral("Public"))
                .skip_reason.contains(QStringLiteral("Built-in")));

    // A folder no hive row names is skipped, not rescued under a guessed identity.
    const OfflineProfileEntry ghost = findEntry(entries, QStringLiteral("ghost"));
    QVERIFY(!ghost.included);
    QVERIFY(ghost.skip_reason.contains(QStringLiteral("No single account record")));

    // A hive row no folder answers to is simply not a discoverable profile: it cannot be
    // listed as skipped either (there is nothing on disk to point at).
    QVERIFY(findEntry(entries, QStringLiteral("domainuser")).folder_name.isEmpty());
}

void TestOfflineProfileSource::scanUsersDirectory_junctionRefusedCanaryIntact() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("Users\\real")));
    // createJunction makes the link folder itself (CreateDirectoryW), so "trojan"
    // must NOT exist yet -- mkpath'ing it would fail the junction creation.
    // The junction's TARGET lives outside Users and holds a canary: following it would
    // read (or worse, hand over) files no profile owns.
    QVERIFY(root.mkpath(QStringLiteral("outside")));
    QVERIFY(sak::test::createCanary(root.filePath(QStringLiteral("outside")),
                                    QStringLiteral("canary.bin"),
                                    QByteArray("SECRET")));
    QVERIFY(sak::test::createJunction(root.filePath(QStringLiteral("Users\\trojan")),
                                      root.filePath(QStringLiteral("outside"))));

    const QString machine = QStringLiteral("S-1-5-21-1-2-3");
    const OfflineHiveFacts facts = makeFacts(machine, {});
    const OfflineProfileScan scan = OfflineProfileSource::scanUsersDirectory(
        QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) + '\\', facts);
    QVERIFY(scan.error.isEmpty());
    QVERIFY(!scan.cancelled);
    const QVector<OfflineProfileEntry>& entries = scan.entries;

    const OfflineProfileEntry trojan = findEntry(entries, QStringLiteral("trojan"));
    QVERIFY(!trojan.included);
    QVERIFY(trojan.skip_reason.contains(QStringLiteral("link")));
    QCOMPARE(trojan.estimated_size_bytes, static_cast<qint64>(-1));  // never measured
    QVERIFY(sak::test::canaryIntact(root.filePath(QStringLiteral("outside")),
                                    QStringLiteral("canary.bin"),
                                    QByteArray("SECRET")));
}

void TestOfflineProfileSource::scanUsersDirectory_sizeWalkSkipsJunctionOutsideRoot() {
    // A junction INSIDE a real profile folder that points outside the offline Users tree: the
    // size walk must not follow it, so the profile's estimate is its own bytes only and the
    // target's canary is untouched.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("Users\\alice\\Documents")));
    QFile doc(root.filePath(QStringLiteral("Users\\alice\\Documents\\a.txt")));
    QVERIFY(doc.open(QIODevice::WriteOnly));
    doc.write("hello");
    doc.close();
    QVERIFY(root.mkpath(QStringLiteral("outside")));
    constexpr int kCanaryBytes = 65'536;
    const QByteArray big(kCanaryBytes, 'x');
    QVERIFY(sak::test::createCanary(
        root.filePath(QStringLiteral("outside")), QStringLiteral("canary.bin"), big));
    QVERIFY(sak::test::createJunction(root.filePath(QStringLiteral("Users\\alice\\Linked")),
                                      root.filePath(QStringLiteral("outside"))));

    const QString machine = QStringLiteral("S-1-5-21-1-2-3");
    const OfflineHiveFacts facts = makeFacts(
        machine, {{QStringLiteral("S-1-5-21-1-2-3-1001"), QStringLiteral("\\Users\\alice")}});
    const OfflineProfileScan scan = OfflineProfileSource::scanUsersDirectory(
        QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) + '\\', facts);
    QVERIFY(scan.error.isEmpty());
    QVERIFY(!scan.cancelled);

    const OfflineProfileEntry alice = findEntry(scan.entries, QStringLiteral("alice"));
    QVERIFY(alice.included);
    QCOMPARE(alice.estimated_size_bytes, static_cast<qint64>(5));
    QVERIFY(sak::test::canaryIntact(
        root.filePath(QStringLiteral("outside")), QStringLiteral("canary.bin"), big));
}

void TestOfflineProfileSource::scanUsersDirectory_unreadableHivesSkipEveryFolder() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("Users\\alice")));

    // Nothing readable: fail closed. A folder name alone proves no local account, so the
    // folder is listed with its reason and never offered for rescue.
    OfflineHiveFacts facts;
    facts.errors.append(QStringLiteral("SOFTWARE could not be loaded"));
    const OfflineProfileScan scan = OfflineProfileSource::scanUsersDirectory(
        QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) + '\\', facts);
    QVERIFY(scan.error.isEmpty());
    QVERIFY(!scan.cancelled);
    const QVector<OfflineProfileEntry>& entries = scan.entries;
    QCOMPARE(entries.size(), 1);
    QVERIFY(!entries.at(0).included);
    QVERIFY(entries.at(0).sid.isEmpty());
    QVERIFY(entries.at(0).skip_reason.contains(QStringLiteral("could not be read")));

    // ProfileList read but SAM not: the matching SID still cannot be proven local.
    OfflineHiveFacts no_sam = makeFacts(QString(), {});
    OfflineHiveProfileRow row;
    row.sid = QStringLiteral("S-1-5-21-1-2-3-1001");
    row.profile_image_path = QStringLiteral("\\Users\\alice");
    no_sam.profile_list = {row};
    const OfflineProfileScan unproven = OfflineProfileSource::scanUsersDirectory(
        QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) + '\\', no_sam);
    QCOMPARE(unproven.entries.size(), 1);
    QVERIFY(!unproven.entries.at(0).included);
    QVERIFY(unproven.entries.at(0).skip_reason.contains(QStringLiteral("SAM")));
}

void TestOfflineProfileSource::scanUsersDirectory_missingUsersIsGenuineEmpty() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const OfflineProfileScan scan = OfflineProfileSource::scanUsersDirectory(
        QDir::toNativeSeparators(dir.path()) + QStringLiteral("\\Users\\"),
        makeFacts(QStringLiteral("S-1-5-21-1-2-3"), {}));
    QVERIFY(scan.entries.isEmpty());
    QVERIFY(!scan.cancelled);
    QVERIFY(scan.error.isEmpty());  // empty WITH no error = genuine, not a failure
}

void TestOfflineProfileSource::scanUsersDirectory_stopsWhenAskedToAndDropsTheHalfList() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    for (const QString& name :
         {QStringLiteral("alice"), QStringLiteral("bob"), QStringLiteral("carol")}) {
        QVERIFY(root.mkpath(QStringLiteral("Users\\") + name + QStringLiteral("\\Documents")));
        QFile file(
            root.filePath(QStringLiteral("Users\\") + name + QStringLiteral("\\Documents\\a.txt")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("hello");
        file.close();
    }
    // Hives that could not be read: every folder is listed as skipped, which does not change
    // that each one is still MEASURED -- the walk is the long part, so it is the part a stop
    // must interrupt.
    OfflineHiveFacts facts;
    facts.errors.append(QStringLiteral("SOFTWARE could not be loaded"));
    const QString users_root = QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) +
                               '\\';

    int full_asks = 0;
    const OfflineProfileScan full =
        OfflineProfileSource::scanUsersDirectory(users_root, facts, [&full_asks] {
            ++full_asks;
            return false;
        });
    QVERIFY(!full.cancelled);
    QVERIFY(full.error.isEmpty());
    QCOMPARE(full.entries.size(), 3);
    QVERIFY(full_asks > 3);  // the walk really consults the check, more than once per folder

    int asked = 0;
    const OfflineProfileScan stopped = OfflineProfileSource::scanUsersDirectory(
        users_root, facts, [&asked] { return ++asked >= 2; });
    QVERIFY(stopped.cancelled);
    // A stopped walk hands back nothing: a half list would be read as the whole list.
    QVERIFY(stopped.entries.isEmpty());
    QVERIFY(stopped.error.isEmpty());  // stopping is a choice, not a failure
    QVERIFY2(asked < full_asks, "a stopped walk must read less of the disk than a full one");

    // Stopped only at the very end, when entries had already been collected: the half list is
    // dropped rather than handed back, which is the part a caller would otherwise show as the
    // whole list.
    int late_asked = 0;
    const OfflineProfileScan late = OfflineProfileSource::scanUsersDirectory(
        users_root, facts, [&late_asked, full_asks] { return ++late_asked >= full_asks - 1; });
    QVERIFY(late.cancelled);
    QVERIFY(late.entries.isEmpty());
    QVERIFY(late.error.isEmpty());
    // The stop landed at the last question a full walk asks, so entries HAD been collected by
    // then: the case proves the collected list is dropped, not that nothing was ever read.
    QVERIFY(late_asked > asked);

    // Stopped at the boundary between two profiles, with the first already collected: the walk
    // then returns at the top of its loop, and the collected list must be dropped there too --
    // not only where a profile was cut in half.
    QCOMPARE(full_asks % 3, 0);  // three alike profiles: a boundary is one third of the walk
    const int per_profile = full_asks / 3;
    int between_asked = 0;
    const OfflineProfileScan between =
        OfflineProfileSource::scanUsersDirectory(users_root, facts, [&between_asked, per_profile] {
            return ++between_asked >= per_profile + 1;
        });
    QVERIFY(between.cancelled);
    QVERIFY(between.entries.isEmpty());
    QVERIFY(between.error.isEmpty());
}

void TestOfflineProfileSource::scanUsersDirectory_stoppedDuringFolderMeasurementDropsTheProfile() {
    // An included profile is MEASURED folder by folder after its size walk: nine default folders,
    // up to 10,000 files each, walked twice (size, then count). On a failing disk that is the
    // longest part of a profile, and it is where a stop arrives as often as anywhere else, so it
    // must reach it -- a check only between profiles would read on for tens of thousands of
    // entries after the press.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("Users\\alice\\Documents")));
    QVERIFY(root.mkpath(QStringLiteral("Users\\alice\\Desktop")));
    for (const QString& folder : {QStringLiteral("Documents"), QStringLiteral("Desktop")}) {
        for (int file_number = 0; file_number < 3; ++file_number) {
            QFile file(root.filePath(QStringLiteral("Users\\alice\\") + folder +
                                     QStringLiteral("\\f%1.txt").arg(file_number)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("hello");
        }
    }
    const OfflineHiveFacts facts =
        makeFacts(QStringLiteral("S-1-5-21-1-2-3"),
                  {{QStringLiteral("S-1-5-21-1-2-3-1001"), QStringLiteral("\\Users\\alice")}});
    const QString users_root = QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) +
                               '\\';

    int full_asks = 0;
    const OfflineProfileScan full =
        OfflineProfileSource::scanUsersDirectory(users_root, facts, [&full_asks] {
            ++full_asks;
            return false;
        });
    QVERIFY(!full.cancelled);
    QCOMPARE(full.entries.size(), 1);
    QVERIFY(full.entries.at(0).included);
    QVERIFY(!full.entries.at(0).folder_selections.isEmpty());  // the phase this test stops

    int late_asked = 0;
    const OfflineProfileScan late = OfflineProfileSource::scanUsersDirectory(
        users_root, facts, [&late_asked, full_asks] { return ++late_asked >= full_asks - 1; });
    QVERIFY(late.cancelled);
    QVERIFY(late.entries.isEmpty());
    QVERIFY(late.error.isEmpty());
}

void TestOfflineProfileSource::scanUsersDirectory_stopInsideOneFoldersWalkDropsTheProfile() {
    // A folder that is not included skips the folder-by-folder measurement, so its size walk is
    // the last thing that asks whether to stop. Its entries are read one at a time inside a single
    // directory that can hold thousands of files, so the check has to sit on each entry: a walk
    // that only asked between directories would read the whole folder no matter how soon the
    // technician pressed Stop.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("Users\\ghost\\Documents")));
    constexpr int kFilesInOneFolder = 40;
    for (int file_number = 0; file_number < kFilesInOneFolder; ++file_number) {
        QFile file(
            root.filePath(QStringLiteral("Users\\ghost\\Documents\\f%1.txt").arg(file_number)));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("hello");
    }
    // Unreadable hives: the folder is listed as skipped, and a skipped folder is measured but not
    // measured folder by folder, which is exactly the shape that leaves the size walk last.
    OfflineHiveFacts facts;
    facts.errors.append(QStringLiteral("SOFTWARE could not be loaded"));
    const QString users_root = QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) +
                               '\\';

    int full_asks = 0;
    const OfflineProfileScan full =
        OfflineProfileSource::scanUsersDirectory(users_root, facts, [&full_asks] {
            ++full_asks;
            return false;
        });
    QVERIFY(!full.cancelled);
    QCOMPARE(full.entries.size(), 1);
    QVERIFY(!full.entries.at(0).included);   // no folder measurement: the size walk asks last
    QVERIFY(full_asks > kFilesInOneFolder);  // one question per entry, not one per directory

    // Stopped at the last entry the full walk read: the per-entry check ends the walk there,
    // rather than finishing the directory first.
    int last_entry_asked = 0;
    const OfflineProfileScan last_entry =
        OfflineProfileSource::scanUsersDirectory(users_root, facts, [&last_entry_asked, full_asks] {
            return ++last_entry_asked >= full_asks - 1;
        });
    QVERIFY(last_entry.cancelled);
    QVERIFY(last_entry.entries.isEmpty());

    // Stopped on the next question, the check that runs after the walk has read the whole folder:
    // the measured entry is still dropped rather than offered with a size a stop cut short. This
    // is the last question a full walk asks, so only the check after the walk can answer it.
    int after_walk_asked = 0;
    const OfflineProfileScan after_walk =
        OfflineProfileSource::scanUsersDirectory(users_root, facts, [&after_walk_asked, full_asks] {
            return ++after_walk_asked >= full_asks;
        });
    QVERIFY(after_walk.cancelled);
    QVERIFY(after_walk.entries.isEmpty());
    QVERIFY(after_walk.error.isEmpty());
}

void TestOfflineProfileSource::discover_stoppedBeforeEnumeratingReportsCancelledWithNoList() {
    // A stop that arrived before the first volume is answered by the scan itself, before the live
    // system volume is asked for: a cancelled result with no list and no error, so the caller says
    // the scan was stopped rather than that the machine has nothing to rescue.
    const OfflineSourceDiscovery stopped = OfflineProfileSource::discover(true,
                                                                          [] { return true; });
    QVERIFY(stopped.cancelled);
    QVERIFY(!stopped.enumeration_ok);
    QVERIFY(stopped.volumes.isEmpty());
    QVERIFY(stopped.error.isEmpty());

    // The elevation refusal still wins: it is what the caller has to fix, and calling it
    // "cancelled" would hide the real reason nothing ran.
    const OfflineSourceDiscovery unelevated = OfflineProfileSource::discover(false,
                                                                             [] { return true; });
    QVERIFY(!unelevated.cancelled);
    QCOMPARE(unelevated.error, OfflineProfileSource::elevationRequiredMessage());
}

void TestOfflineProfileSource::discover_unelevatedRefuses() {
    const auto result = OfflineProfileSource::discover(false);
    QVERIFY(!result.enumeration_ok);  // an empty list must never read as a scan
    QCOMPARE(result.error, OfflineProfileSource::elevationRequiredMessage());
    QVERIFY(!OfflineProfileSource::elevationRequiredMessage().isEmpty());
    QVERIFY(result.volumes.isEmpty());
}

void TestOfflineProfileSource::discoverVolume_rejectsNonGuidAndLiveSystem() {
    // discoverVolume reads hives from the mounted root and never launches the
    // elevated helper, so there is nothing to inject here; the no-launch
    // property belongs to mount/unmount/unlock, which do take a runner.
    const auto unknown =
        OfflineProfileSource::discoverVolume(QStringLiteral("\\\\.\\SakNoSuchMount-9f31"), true);
    QVERIFY(!unknown.readable);
    QVERIFY(unknown.unread_reason.contains(QStringLiteral("not a volume")));

    const auto unelevated = OfflineProfileSource::discoverVolume(
        QStringLiteral("\\\\?\\Volume{12345678-90ab-cdef-0123-456789abcdef}"), false);
    QVERIFY(!unelevated.readable);
    QCOMPARE(unelevated.unread_reason, OfflineProfileSource::elevationRequiredMessage());

    const QString live = OfflineProfileSource::liveSystemVolumeName();
    if (!live.isEmpty()) {  // on a real Windows, the live volume is refused by name
        QVERIFY(OfflineProfileSource::isVolumeGuidPath(live));  // resolved, never "C:"
        const auto live_source = OfflineProfileSource::discoverVolume(live, true);
        QVERIFY(!live_source.readable);
        QVERIFY(live_source.unread_reason.contains(QStringLiteral("running Windows")));
        // The same volume spelled as its drive letter is the SAME refusal: a
        // technician typing C: must not be told to scan the running system.
        const QString system_drive = qEnvironmentVariable("SystemDrive").trimmed();  // e.g. "C:"
        if (!system_drive.isEmpty()) {
            const auto by_letter = OfflineProfileSource::discoverVolume(system_drive, true);
            QVERIFY(!by_letter.readable);
            QVERIFY(by_letter.unread_reason.contains(QStringLiteral("running Windows")));
            QCOMPARE(by_letter.volume_name, live);
        }
    }
}

namespace {

/// @brief True when this process holds an elevated token, the only token that can
///        enable SeRestorePrivilege and call RegLoadKey.
bool processIsElevated() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool elevated =
        GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != 0 &&
        elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

/// @brief Copies a loaded live registry tree into a hive file -- the shape an offline
///        disk hands the scanner. Returns the failure text, empty on success.
/// @brief SHA-256 of @p path, or empty when it cannot be read.
QByteArray fileSha256(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    return hash.result();
}

QString saveLiveTreeAsHive(const QString& key_name, const QString& hive_path) {
    QProcess reg;
    reg.start(QStringLiteral("reg.exe"),
              {QStringLiteral("save"),
               QStringLiteral("HKLM\\") + key_name,
               hive_path,
               QStringLiteral("/y")});
    if (!reg.waitForStarted(5000)) {
        return QStringLiteral("could not start reg.exe");
    }
    if (!reg.waitForFinished(120'000)) {
        reg.kill();
        reg.waitForFinished(5000);
        return QStringLiteral("reg.exe timed out saving %1").arg(key_name);
    }
    if (reg.exitStatus() != QProcess::NormalExit || reg.exitCode() != 0) {
        return QStringLiteral("reg save %1 failed: %2")
            .arg(key_name, QString::fromLocal8Bit(reg.readAllStandardError()).trimmed());
    }
    return {};
}

/// @brief This machine's account-domain SID from the LSA, the authority the SAM saved from
///        it must name. Empty when the query fails.
QString liveAccountDomainSid() {
    LSA_OBJECT_ATTRIBUTES attributes{};
    LSA_HANDLE policy = nullptr;
    if (LsaOpenPolicy(nullptr, &attributes, POLICY_VIEW_LOCAL_INFORMATION, &policy) != 0) {
        return {};
    }
    PPOLICY_ACCOUNT_DOMAIN_INFO info = nullptr;
    const NTSTATUS status = LsaQueryInformationPolicy(policy,
                                                      PolicyAccountDomainInformation,
                                                      reinterpret_cast<PVOID*>(&info));
    LsaClose(policy);
    QString sid;
    if (status == 0 && info != nullptr && info->DomainSid != nullptr) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(info->DomainSid, &text) != 0) {
            sid = QString::fromWCharArray(text);
            LocalFree(text);
        }
    }
    if (info != nullptr) {
        LsaFreeMemory(info);
    }
    return sid;
}

/// @brief The SID of the account running the test, from its token.
QString currentUserSid() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return {};
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QByteArray buffer(static_cast<int>(size), '\0');
    QString sid;
    if (size > 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size) != 0) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &text) !=
            0) {
            sid = QString::fromWCharArray(text);
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

}  // namespace

/// @brief Saves this PC's live SOFTWARE, SYSTEM and SAM into @p config. Empty on success.
QString saveLiveMachineHives(const QString& config) {
    // The real SAM, saved under backup privilege (reg.exe enables SeBackupPrivilege): its
    // Domains\Account key opens only with backup semantics, and its machine SID sits at the end
    // of "V". A synthesized hive proved only the synthesis.
    for (const QString& hive :
         {QStringLiteral("SOFTWARE"), QStringLiteral("SYSTEM"), QStringLiteral("SAM")}) {
        if (const QString error = saveLiveTreeAsHive(hive, config + hive); !error.isEmpty()) {
            return error;
        }
    }
    return {};
}

void TestOfflineProfileSource::readOfflineHives_liveMachineHives() {
    // The elevated hive test the header's subkey-path comment refers to. This is the
    // only end-to-end proof of the WHOLE load path: the SeRestorePrivilege lookup and
    // enable (a wrong privilege name failed that lookup on every machine, silently,
    // until 2026-11-23), RegLoadKey, the ProfileList read, the ComputerName read and
    // the SAM machine-SID parse. The live hives are locked by the kernel and cannot
    // be reloaded, so the test saves copies of them first -- exactly the shape an
    // offline disk hands the scanner: hive files read from a dead system.
    if (!processIsElevated()) {
        QSKIP(
            "Loading offline hives needs the SeRestorePrivilege of an elevated token; "
            "an elevated run proves it");
    }
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();  // saves this PC's real SAM, SYSTEM and SOFTWARE

    // The saved hives hold this machine's account database, so they live only in an admin-only
    // folder of this run (never %TEMP% at large) and are removed on every way out of the test.
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    auto run_folder = no_follow::HeldDirectory::open(sak::app_paths::sessionTempDirectory());
    QVERIFY2(run_folder.has_value(), qPrintable(run_folder ? QString() : run_folder.error()));
    auto fixture = run_folder->createUniqueChild(
        QStringLiteral("livehives-"), QStringLiteral("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"));
    QVERIFY2(fixture.has_value(), qPrintable(fixture ? QString() : fixture.error()));
    const QString root = fixture->path();
    fixture = std::unexpected(QString());
    const auto remove_fixture = qScopeGuard([&root] { (void)no_follow::removeTree(root); });
    const QString config = root + QStringLiteral("\\System32\\config\\");
    QVERIFY(QDir().mkpath(config));

    const QString saved = saveLiveMachineHives(config);
    QVERIFY2(saved.isEmpty(), qPrintable(saved));
    const QByteArray sam_before = fileSha256(config + QStringLiteral("SAM"));
    QVERIFY(!sam_before.isEmpty());

    const OfflineHiveFacts facts =
        OfflineProfileSource::readOfflineHives(root + QStringLiteral("\\"));
    QVERIFY2(facts.errors.isEmpty(), qPrintable(facts.errors.join(QStringLiteral("; "))));
    // Windows loaded COPIES: the saved hive is byte-for-byte what it was, no SAK-Offline-*
    // key is left in HKLM, and no copy folder is left in the run folder.
    QCOMPARE(fileSha256(config + QStringLiteral("SAM")), sam_before);
    QCOMPARE(OfflineRegistryHive::unloadStaleKeys(), 0);
    QVERIFY(QDir(sak::app_paths::sessionTempDirectory())
                .entryList({QStringLiteral("hives-*")}, QDir::AllEntries | QDir::System)
                .isEmpty());
    QVERIFY(facts.profile_list_ok);
    const QString live_sid = liveAccountDomainSid();
    QVERIFY2(!live_sid.isEmpty(), "the LSA did not name this machine's account domain");
    QCOMPARE(facts.machine_sid, live_sid);
    QVERIFY(facts.machine_sid_ok);
    QCOMPARE(facts.computer_name.compare(qEnvironmentVariable("COMPUTERNAME"), Qt::CaseInsensitive),
             0);

    // The account running the test must appear in the real hive's ProfileList under its own
    // SID. It may be local (S-1-5-21-<this machine>), a domain account or an Entra ID account
    // (S-1-12-1-...): the classification against the saved SAM must agree either way.
    const QString user_sid = currentUserSid();
    QVERIFY(!user_sid.isEmpty());
    bool found_current_user = false;
    for (const OfflineHiveProfileRow& row : facts.profile_list) {
        if (row.sid.compare(user_sid, Qt::CaseInsensitive) == 0) {
            QVERIFY(!row.profile_image_path.isEmpty());
            QCOMPARE(OfflineProfileSource::sidBelongsToMachine(row.sid, facts.machine_sid),
                     OfflineProfileSource::sidBelongsToMachine(user_sid, live_sid));
            found_current_user = true;
        }
    }
    QVERIFY2(found_current_user,
             qPrintable(QStringLiteral("ProfileList held %1 rows, none for current user")
                            .arg(facts.profile_list.size())));
}

namespace {

/// @brief Mount operations that touch no disk and record that they ran.
OfflineMountOps recordingMountOps(bool& ran) {
    return {[&ran](const QString&, const QString&) -> std::expected<void, QString> {
                ran = true;
                return {};
            },
            [&ran](const QString&, const QString&) -> std::expected<void, QString> {
                ran = true;
                return {};
            }};
}

}  // namespace

void TestOfflineProfileSource::staleKeyNames_onlyKeysWhoseOwnerIsGone() {
    // The startup sweep unloads a key only when the process its name records is gone: a second
    // elevated launch, or a copy started from another folder, leaves a running scan's key alone.
    const QString token = QStringLiteral("0123456789abcdef0123456789abcdef");
    const QStringList keys{QStringLiteral("SAK-Offline-100-") + token,
                           QStringLiteral("SAK-Offline-200-") + token,
                           QStringLiteral("SAK-Offline-300-") + token,
                           QStringLiteral("SAK-Offline-") + token,
                           QStringLiteral("SAK-Offline-x-") + token,
                           QStringLiteral("SOFTWARE")};
    const auto alive = [](const qint64 pid) {
        return pid == 200;
    };
    QCOMPARE(OfflineRegistryHive::staleKeyNames(keys, 100, alive),
             QStringList{QStringLiteral("SAK-Offline-300-") + token});
    QCOMPARE(OfflineRegistryHive::staleKeyNames(keys, 300, alive),
             QStringList{QStringLiteral("SAK-Offline-100-") + token});
}

void TestOfflineProfileSource::scanUsersDirectory_bakTwinMatchedOnce() {
    // Windows keeps a profile's old key as "<SID>.bak" beside "<SID>": both name one account, so
    // the folder is matched once. Two different SIDs claiming one folder stay unproven.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("Users\\alice")));
    QVERIFY(root.mkpath(QStringLiteral("Users\\bob")));
    const QString machine = QStringLiteral("S-1-5-21-1-2-3");
    const OfflineHiveFacts facts =
        makeFacts(machine,
                  {{machine + QStringLiteral("-1001"), QStringLiteral("\\Users\\alice")},
                   {machine + QStringLiteral("-1001.bak"), QStringLiteral("\\Users\\alice")},
                   {machine + QStringLiteral("-1002"), QStringLiteral("\\Users\\bob")},
                   {machine + QStringLiteral("-1003"), QStringLiteral("\\Users\\bob")}});
    const OfflineProfileScan scan = OfflineProfileSource::scanUsersDirectory(
        QDir::toNativeSeparators(root.filePath(QStringLiteral("Users"))) + '\\', facts);
    QVERIFY(scan.error.isEmpty());
    QVERIFY(!scan.cancelled);
    const OfflineProfileEntry alice = findEntry(scan.entries, QStringLiteral("alice"));
    QVERIFY(alice.included);
    QCOMPARE(alice.sid, machine + QStringLiteral("-1001"));
    const OfflineProfileEntry bob = findEntry(scan.entries, QStringLiteral("bob"));
    QCOMPARE(bob.folder_name, QStringLiteral("bob"));
    QVERIFY(!bob.included);
    QVERIFY(bob.sid.isEmpty());
}

namespace {

/// @brief A new hive file at @p hive_file holding the key "values" with the REG_BINARY values
///        "big" and "small". Empty on success.
QString buildBinaryHive(const QString& hive_file, const QByteArray& big, const QByteArray& small) {
    HKEY app = nullptr;
    if (RegLoadAppKeyW(hive_file.toStdWString().c_str(), &app, KEY_ALL_ACCESS, 0, 0) !=
        ERROR_SUCCESS) {
        return QStringLiteral("RegLoadAppKey could not create ") + hive_file;
    }
    HKEY values = nullptr;
    const LSTATUS created =
        RegCreateKeyExW(app, L"values", 0, nullptr, 0, KEY_WRITE, nullptr, &values, nullptr);
    LSTATUS set_big = created;
    LSTATUS set_small = created;
    if (created == ERROR_SUCCESS) {
        set_big = RegSetValueExW(values,
                                 L"big",
                                 0,
                                 REG_BINARY,
                                 reinterpret_cast<const BYTE*>(big.constData()),
                                 static_cast<DWORD>(big.size()));
        set_small = RegSetValueExW(values,
                                   L"small",
                                   0,
                                   REG_BINARY,
                                   reinterpret_cast<const BYTE*>(small.constData()),
                                   static_cast<DWORD>(small.size()));
        RegCloseKey(values);
    }
    RegCloseKey(app);
    if (created != ERROR_SUCCESS || set_big != ERROR_SUCCESS || set_small != ERROR_SUCCESS) {
        return QStringLiteral("writing the test hive failed: %1 %2 %3")
            .arg(created)
            .arg(set_big)
            .arg(set_small);
    }
    return {};
}

}  // namespace

void TestOfflineProfileSource::readBinary_oversizedValueIsRefused() {
    // A crafted hive with a huge binary value is not read into memory: readBinary refuses past
    // its cap and still reads a value under it. The hive is built from nothing (RegLoadAppKey
    // creates it) in an admin-only folder of this run, so this PC's registry is not touched.
    if (!processIsElevated()) {
        QSKIP(
            "Loading a hive needs the SeRestorePrivilege of an elevated token; an elevated run "
            "proves it");
    }
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    auto run_folder = no_follow::HeldDirectory::open(sak::app_paths::sessionTempDirectory());
    QVERIFY2(run_folder.has_value(), qPrintable(run_folder ? QString() : run_folder.error()));
    auto fixture = run_folder->createUniqueChild(
        QStringLiteral("binhive-"), QStringLiteral("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"));
    QVERIFY2(fixture.has_value(), qPrintable(fixture ? QString() : fixture.error()));
    const QString root = fixture->path();
    fixture = std::unexpected(QString());
    const auto remove_fixture = qScopeGuard([&root] { (void)no_follow::removeTree(root); });
    const QString hive_file = root + QStringLiteral("\\TEST");

    constexpr int kOverCap = 65'537;  // one byte past the reader's 64 KiB cap
    const QByteArray big(kOverCap, 'Z');
    const QByteArray small("sak-binary");
    const QString built = buildBinaryHive(hive_file, big, small);
    QVERIFY2(built.isEmpty(), qPrintable(built));

    // The app hive is let go of once its last handle closes; Windows may take a moment.
    constexpr int kLoadAttempts = 50;
    constexpr unsigned long kRetryMs = 100;
    std::optional<std::expected<OfflineRegistryHive, QString>> hive;
    for (int attempt = 0; attempt < kLoadAttempts; ++attempt) {
        hive.emplace(OfflineRegistryHive::load(hive_file));
        if (hive->has_value()) {
            break;
        }
        QThread::msleep(kRetryMs);
    }
    QVERIFY2(hive->has_value(), qPrintable(hive->has_value() ? QString() : hive->error()));
    QCOMPARE((*hive)->readBinary(QStringLiteral("values"), QStringLiteral("small")), small);
    QVERIFY((*hive)->readBinary(QStringLiteral("values"), QStringLiteral("big")).isEmpty());
    const auto unloaded = (*hive)->unload();
    QVERIFY2(unloaded.has_value(), qPrintable(unloaded ? QString() : unloaded.error()));
}

void TestOfflineProfileSource::unmountRunDirectory_refusesForeignPath() {
    bool runner_ran = false;
    const OfflineMountOps runner = recordingMountOps(runner_ran);
    const auto foreign = OfflineProfileSource::unmountRunDirectory(QStringLiteral("C:\\Windows"),
                                                                   runner);
    QVERIFY(!foreign.has_value());
    QVERIFY(!runner_ran);  // unmount only ever touches a directory this run created
    const auto empty_path = OfflineProfileSource::unmountRunDirectory(QString(), runner);
    QVERIFY(!empty_path.has_value());
    QVERIFY(!runner_ran);
}

void TestOfflineProfileSource::mountVolumeToRunDirectory_requiresGuidAndSessionTemp() {
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    bool runner_ran = false;
    const OfflineMountOps runner = recordingMountOps(runner_ran);
    const auto bad = OfflineProfileSource::mountVolumeToRunDirectory(QStringLiteral("E:"), runner);
    QVERIFY(!bad.has_value());
    QVERIFY(!runner_ran);

    // A path inside this run's temp folder named like a mount directory IS one; anything
    // else (even a sibling spelling) is not.
    const QString session = sak::app_paths::sessionTempDirectory();
    QVERIFY(OfflineProfileSource::isRunMountDirectory(
        QDir(session).filePath(QStringLiteral("offline-a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6"))));
    QVERIFY(!OfflineProfileSource::isRunMountDirectory(
        QDir(session).filePath(QStringLiteral("notoffline-x"))));
    QVERIFY(
        !OfflineProfileSource::isRunMountDirectory(QStringLiteral("C:\\Windows\\Temp\\offline-x")));
    QVERIFY(!OfflineProfileSource::isRunMountDirectory(
        QDir(session).filePath(QStringLiteral("offline-a\\b"))));
}

namespace {

/// @brief A script that makes a 64 MB VHDX at @p vhdx with one NTFS volume and no drive
///        letter, attached, and prints the volume's GUID path and (empty) letter.
QString letterlessVhdxScript(const QString& vhdx,
                             const QString& work_dir,
                             const QString& quoted_vhdx,
                             const QString& file_system = QStringLiteral("NTFS"),
                             int maximum_mb = 64) {
    // diskpart makes and partitions the disk; Format-Volume formats it, because diskpart's
    // format answers "Incorrect function" when started from this test binary.
    return QStringLiteral(
               "$ErrorActionPreference = 'Stop'\n"
               "$script = \"create vdisk file=`\"%1`\" maximum=%5 type=expandable`r`n"
               "select vdisk file=`\"%1`\"`r`nattach vdisk`r`ncreate partition primary`r`n"
               "remove all noerr`r`n\"\n"
               "$file = Join-Path '%2' 'create.txt'\n"
               "[IO.File]::WriteAllText($file, $script)\n"
               "$said = & diskpart.exe /s $file | Out-String\n"
               "if ($LASTEXITCODE -ne 0) { Write-Error ('diskpart exit ' + $LASTEXITCODE + ': ' + "
               "$said); exit 1 }\n"
               "$partition = Get-DiskImage -ImagePath '%3' | Get-Disk | Get-Partition | "
               "Where-Object { $_.Type -ne 'Reserved' }\n"
               "$volume = $partition | Format-Volume -FileSystem %4 -NewFileSystemLabel "
               "SAKOFFLINE -Confirm:$false\n"
               "[Console]::Out.WriteLine('PATH=' + $volume.Path)\n"
               "[Console]::Out.WriteLine('LETTER=' + $volume.DriveLetter)\n")
        .arg(vhdx, work_dir, quoted_vhdx, file_system)
        .arg(maximum_mb);
}

constexpr DWORD kCanaryReadBytes = 32;
/// Room for this PC's real SOFTWARE, SYSTEM and SAM hives.
constexpr int kRescueVhdxMegabytes = 1024;

/// @brief The first bytes of @p path read with plain Win32 calls, or the Windows error code.
std::expected<QByteArray, DWORD> readSmallFile(const std::wstring& path) {
    HANDLE handle = CreateFileW(path.c_str(),
                                GENERIC_READ,
                                FILE_SHARE_READ,
                                nullptr,
                                OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(GetLastError());
    }
    char buffer[kCanaryReadBytes] = {};
    DWORD read = 0;
    const BOOL read_ok = ReadFile(handle, buffer, kCanaryReadBytes, &read, nullptr);
    const DWORD error = read_ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!read_ok) {
        return std::unexpected(error);
    }
    return QByteArray(buffer, static_cast<int>(read));
}

}  // namespace

void TestOfflineProfileSource::mountAndUnmount_realVolumeWithoutLetter() {
    // The real flow on a real volume: a VHDX with one NTFS partition and no drive letter is
    // mounted through its \\?\Volume{GUID}\ path by the product's own in-process mount,
    // written and read through the mount directory, then unmounted the same way. The unmount
    // removes only the mount point (DeleteVolumeMountPointW, mountvol /d), so the volume must
    // still answer by its GUID path afterwards; mountvol /p would have taken it offline.
    if (!processIsElevated()) {
        QSKIP(
            "Attaching a virtual disk and mounting its volume needs an elevated token; an "
            "elevated run proves it");
    }
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString vhdx = QDir::toNativeSeparators(dir.filePath(QStringLiteral("offline.vhdx")));
    const QString quoted_vhdx = QString(vhdx).replace(QStringLiteral("'"), QStringLiteral("''"));

    const auto created = runPowerShellScript(
        letterlessVhdxScript(vhdx, QDir::toNativeSeparators(dir.path()), quoted_vhdx));
    const auto detach = qScopeGuard([&] {
        (void)runPowerShellScript(
            QStringLiteral("Dismount-DiskImage -ImagePath '%1' | Out-Null\n").arg(quoted_vhdx));
    });
    QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error()));
    const QRegularExpressionMatch path_match =
        QRegularExpression(QStringLiteral("PATH=(\\S+)")).match(*created);
    QVERIFY2(path_match.hasMatch(), qPrintable(*created));
    QString volume_name = path_match.captured(1);
    QVERIFY(volume_name.endsWith(QLatin1Char('\\')));
    volume_name.chop(1);
    QVERIFY2(OfflineProfileSource::isVolumeGuidPath(volume_name), qPrintable(volume_name));
    QVERIFY2(QRegularExpression(QStringLiteral("LETTER=\\s*$"), QRegularExpression::MultilineOption)
                 .match(*created)
                 .hasMatch(),
             qPrintable(*created));  // no drive letter: the GUID path is the only way in

    const OfflineMountOps runner = sak::offlineInProcessMountOps();  // what the product runs
    const auto mounted = OfflineProfileSource::mountVolumeToRunDirectory(volume_name, runner);
    QVERIFY2(mounted.has_value(), qPrintable(mounted ? QString() : mounted.error()));
    QVERIFY(OfflineProfileSource::isRunMountDirectory(*mounted));
    // Discovery reads the mount points by the stored name (no trailing backslash), which
    // Windows refuses unless the name is given its backslash.
    const OfflineVolumeSource seen = OfflineProfileSource::discoverVolume(volume_name, true);
    QVERIFY2(seen.root_path.compare(OfflineProfileSource::normalizeVolumeRoot(*mounted),
                                    Qt::CaseInsensitive) == 0,
             qPrintable(seen.root_path + QStringLiteral(" / ") + seen.unread_reason));
    {
        QFile canary(QDir(*mounted).filePath(QStringLiteral("canary.txt")));
        QVERIFY(canary.open(QIODevice::WriteOnly));
        QCOMPARE(canary.write("sak offline canary"), qint64(18));
    }

    const auto unmounted = OfflineProfileSource::unmountRunDirectory(*mounted, runner);
    QVERIFY2(unmounted.has_value(), qPrintable(unmounted ? QString() : unmounted.error()));
    QVERIFY(!QFileInfo::exists(*mounted));

    // Still online: the file written through the mount point reads back by the GUID path.
    const std::wstring canary_path = (volume_name + QStringLiteral("\\canary.txt")).toStdWString();
    const auto read_back = readSmallFile(canary_path);
    QVERIFY2(read_back.has_value(),
             qPrintable(QStringLiteral("volume offline after unmount: error %1")
                            .arg(read_back ? 0UL : read_back.error())));
    QCOMPARE(*read_back, QByteArray("sak offline canary"));
}

namespace {

/// @brief A VHDX in @p dir with one @p file_system volume and no drive letter: its GUID path
///        without the trailing backslash, as the product stores it, or the reason it failed.
std::expected<QString, QString> createLetterlessVolume(const QTemporaryDir& dir,
                                                       const QString& name,
                                                       const QString& file_system,
                                                       int maximum_mb = 64) {
    const QString vhdx = QDir::toNativeSeparators(dir.filePath(name));
    const QString quoted = QString(vhdx).replace(QStringLiteral("'"), QStringLiteral("''"));
    const auto created = runPowerShellScript(letterlessVhdxScript(
        vhdx, QDir::toNativeSeparators(dir.path()), quoted, file_system, maximum_mb));
    if (!created) {
        return std::unexpected(created.error());
    }
    const QRegularExpressionMatch path =
        QRegularExpression(QStringLiteral("PATH=(\\S+)")).match(*created);
    const bool lettered = !QRegularExpression(QStringLiteral("LETTER=\\s*$"),
                                              QRegularExpression::MultilineOption)
                               .match(*created)
                               .hasMatch();
    if (!path.hasMatch() || lettered) {
        return std::unexpected(QStringLiteral("unexpected VHDX setup output: ") + *created);
    }
    QString volume = path.captured(1);
    volume.chop(1);
    return volume;
}

/// @brief Detaches every VHDX in @p dir.
void detachVhdxIn(const QTemporaryDir& dir) {
    (void)runPowerShellScript(
        QStringLiteral("Get-ChildItem -LiteralPath '%1' -Filter *.vhdx | ForEach-Object { "
                       "Dismount-DiskImage -ImagePath $_.FullName | Out-Null }\n")
            .arg(QString(QDir::toNativeSeparators(dir.path()))
                     .replace(QStringLiteral("'"), QStringLiteral("''"))));
}

/// @brief A minimal offline Windows under @p root: a kernel file, this PC's real hives saved
///        into its config folder, and a profile folder for @p user. Empty on success.
namespace {

/// @brief backup_offline_profiles rescues @p user from @p volume, and restore_user_profiles puts
///        the planted @p document back into this account's profile (removed again). Empty on
///        success, else what went wrong.
QString backupAndRestoreThroughActions(const QString& volume,
                                       const QString& user,
                                       const QString& document) {
    AppActionRegistry registry;
    if (sak::registerMutatingAppActionsInto(registry) <= 0) {
        return QStringLiteral("no mutating action was registered");
    }
    QTemporaryDir backup;
    const AppActionResult backed_up =
        registry.invoke(QStringLiteral("backup_offline_profiles"),
                        QJsonObject{{QStringLiteral("destination_directory"), backup.path()},
                                    {QStringLiteral("source_volume"), volume},
                                    {QStringLiteral("usernames"), QJsonArray{user}}});
    if (!backed_up.success ||
        !QFileInfo::exists(QDir(backup.path()).filePath(QStringLiteral("manifest.json")))) {
        return QStringLiteral("backup_offline_profiles: ") + backed_up.message;
    }
    const QString restored =
        QDir(qEnvironmentVariable("USERPROFILE")).filePath(QStringLiteral("Documents/") + document);
    if (QFileInfo::exists(restored)) {
        return restored + QStringLiteral(" existed before the restore");
    }
    const auto remove_restored = qScopeGuard([&restored] { QFile::remove(restored); });
    const QJsonObject mapping{{QStringLiteral("source_username"), user},
                              {QStringLiteral("destination_username"), user},
                              {QStringLiteral("mode"), QStringLiteral("merge_into_destination")}};
    const AppActionResult put_back = registry.invoke(
        QStringLiteral("restore_user_profiles"),
        QJsonObject{{QStringLiteral("backup_path"), backup.path()},
                    {QStringLiteral("mappings"), QJsonArray{mapping}},
                    {QStringLiteral("conflict_mode"), QStringLiteral("skip_duplicate")}});
    if (!put_back.success) {
        return QStringLiteral("restore_user_profiles: ") + put_back.message;
    }
    return QFile::exists(restored) ? QString() : restored + QStringLiteral(" was not restored");
}

/// @brief The root of the highest drive letter nothing uses ("X:\\"), or empty.
QString freeDriveLetterRoot() {
    for (char drive = 'Z'; drive >= 'D'; --drive) {
        if ((GetLogicalDrives() & (1UL << (drive - 'A'))) == 0) {
            return QString(QLatin1Char(drive)) + QStringLiteral(":\\");
        }
    }
    return {};
}

/// @brief How many entries @p folder holds besides "." and "..", or -1 when it cannot be listed.
int entryCountIn(const QString& folder) {
    WIN32_FIND_DATAW found{};
    HANDLE find = FindFirstFileW((folder + QStringLiteral("\\*")).toStdWString().c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) {
        return -1;
    }
    int entries = 0;
    do {
        const QString name = QString::fromWCharArray(found.cFileName);
        if (name != QStringLiteral(".") && name != QStringLiteral("..")) {
            ++entries;
        }
    } while (FindNextFileW(find, &found));
    FindClose(find);
    return entries;
}

/// @brief Creates the default profile folders besides Documents under @p profile.
bool makeProfileFolders(const QString& profile) {
    for (const QString& folder : {QStringLiteral("Desktop"),
                                  QStringLiteral("Pictures"),
                                  QStringLiteral("Videos"),
                                  QStringLiteral("Music"),
                                  QStringLiteral("Downloads")}) {
        if (!QDir().mkpath(profile + QStringLiteral("\\") + folder)) {
            return false;
        }
    }
    return true;
}

}  // namespace

/// @brief Gives @p folder the protected admin-only DACL the real-hive test's folder has, so the
///        live SAM and SYSTEM saved into it are not readable by Users. Empty on success.
QString protectForAdministrators(const QString& folder) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr) == 0) {
        return QStringLiteral("could not build the admin-only security descriptor");
    }
    const BOOL set =
        SetFileSecurityW(QDir::toNativeSeparators(folder).toStdWString().c_str(),
                         DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                         descriptor);
    LocalFree(descriptor);
    return set != 0 ? QString() : QStringLiteral("could not protect ") + folder;
}

QString plantWindowsInstallation(const QString& root,
                                 const QString& user,
                                 const QString& document_name) {
    const QString config = root + QStringLiteral("\\Windows\\System32\\config\\");
    const QString profile = root + QStringLiteral("\\Users\\") + user;
    const QString documents = profile + QStringLiteral("\\Documents");
    if (!QDir().mkpath(config) || !QDir().mkpath(documents)) {
        return QStringLiteral("could not create the folders under ") + root;
    }
    if (!makeProfileFolders(profile)) {
        return QStringLiteral("could not create the folders under ") + root;
    }
    // This PC's real SAM and SYSTEM go in here: admin-only, as in the real-hive test.
    if (const QString error = protectForAdministrators(config); !error.isEmpty()) {
        return error;
    }
    for (const QString& file : {root + QStringLiteral("\\Windows\\System32\\ntoskrnl.exe"),
                                profile + QStringLiteral("\\NTUSER.DAT"),
                                documents + QStringLiteral("\\") + document_name}) {
        QFile out(file);
        if (!out.open(QIODevice::WriteOnly) || out.write("sak") != 3) {
            return QStringLiteral("could not write ") + file;
        }
    }
    for (const QString& hive :
         {QStringLiteral("SOFTWARE"), QStringLiteral("SYSTEM"), QStringLiteral("SAM")}) {
        if (const QString error = saveLiveTreeAsHive(hive, config + hive); !error.isEmpty()) {
            return error;
        }
    }
    return {};
}

}  // namespace

void TestOfflineProfileSource::discoverThenPrepare_realLetterlessVolume() {
    // What discover() hands the page and the assistant is exactly what prepareVolume() and
    // isVolumeGuidPath() must accept: a letterless volume found by FindNextVolumeW (which
    // ends its names in a backslash) is offered, matched, mounted and read end to end.
    if (!processIsElevated()) {
        QSKIP("Attaching a virtual disk needs an elevated token; an elevated run proves it");
    }
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto detach = qScopeGuard([&dir] { detachVhdxIn(dir); });
    const auto volume = createLetterlessVolume(
        dir, QStringLiteral("rescue.vhdx"), QStringLiteral("NTFS"), kRescueVhdxMegabytes);
    QVERIFY2(volume.has_value(), qPrintable(volume ? QString() : volume.error()));
    const QString user = qEnvironmentVariable("USERNAME").trimmed();
    QVERIFY(!user.isEmpty());
    const OfflineMountOps ops = sak::offlineInProcessMountOps();
    const QString document = QStringLiteral("sak-rescue-%1.txt").arg(no_follow::randomToken());
    {
        const auto mounted = OfflineProfileSource::mountVolumeToRunDirectory(*volume, ops);
        QVERIFY2(mounted.has_value(), qPrintable(mounted ? QString() : mounted.error()));
        const auto unmount =
            qScopeGuard([&] { (void)OfflineProfileSource::unmountRunDirectory(*mounted, ops); });
        const QString planted = plantWindowsInstallation(*mounted, user, document);
        QVERIFY2(planted.isEmpty(), qPrintable(planted));
    }

    const OfflineSourceDiscovery found = OfflineProfileSource::discover(true);
    QVERIFY2(found.enumeration_ok, qPrintable(found.error));
    const auto row = std::find_if(found.volumes.cbegin(), found.volumes.cend(), [&](const auto& v) {
        return v.volume_name.compare(*volume, Qt::CaseInsensitive) == 0;
    });
    QVERIFY2(row != found.volumes.cend(), qPrintable(*volume));
    QVERIFY(OfflineProfileSource::isVolumeGuidPath(row->volume_name));

    auto prep = OfflineProfileSource::prepareVolume(row->volume_name, QStringLiteral("test"), true);
    QVERIFY2(prep.has_value(), qPrintable(prep ? QString() : prep.error()));
    QVERIFY(prep->mount.has_value());
    QVERIFY(prep->source.windows_found);
    const auto profile = std::find_if(
        prep->source.profiles.cbegin(), prep->source.profiles.cend(), [&](const auto& e) {
            return e.folder_name.compare(user, Qt::CaseInsensitive) == 0;
        });
    QVERIFY2(profile != prep->source.profiles.cend(), qPrintable(user));
    QCOMPARE(profile->included,
             OfflineProfileSource::sidBelongsToMachine(currentUserSid(), liveAccountDomainSid()));
    QVERIFY(profile->estimated_size_bytes >= 0);
    const auto released = prep->mount->release();
    QVERIFY2(released.has_value(), qPrintable(released ? QString() : released.error()));
    const auto read_back = readSmallFile(
        (*volume + QStringLiteral("\\Users\\") + user + QStringLiteral("\\NTUSER.DAT"))
            .toStdWString());
    QVERIFY(read_back.has_value());  // released with /d semantics: still online

    // The assistant's actions on the same volume rescue and restore the planted profile.
    QVERIFY2(profile->included, "the account running this elevated test must be a local account");
    const QString through_actions = backupAndRestoreThroughActions(*volume, user, document);
    QVERIFY2(through_actions.isEmpty(), qPrintable(through_actions));
}

void TestOfflineProfileSource::exfatRunFolder_mountsAtADriveLetter() {
    // S.A.K. on an exFAT flash drive: its run folder cannot hold a mount point, so the
    // offline volume is mounted at a free drive letter instead, and the letter is removed again.
    if (!processIsElevated()) {
        QSKIP("Attaching a virtual disk needs an elevated token; an elevated run proves it");
    }
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto detach = qScopeGuard([&dir] { detachVhdxIn(dir); });
    const auto exfat =
        createLetterlessVolume(dir, QStringLiteral("stick.vhdx"), QStringLiteral("exFAT"));
    QVERIFY2(exfat.has_value(), qPrintable(exfat ? QString() : exfat.error()));
    const auto target =
        createLetterlessVolume(dir, QStringLiteral("target.vhdx"), QStringLiteral("NTFS"));
    QVERIFY2(target.has_value(), qPrintable(target ? QString() : target.error()));
    const QString exfat_root = *exfat + QLatin1Char('\\');
    QVERIFY(!OfflineProfileSource::folderSupportsMountPoints(exfat_root));
    QVERIFY(
        OfflineProfileSource::folderSupportsMountPoints(sak::app_paths::sessionTempDirectory()));

    auto mount = OfflineVolumeMount::acquireForRunFolder(*target,
                                                         exfat_root,
                                                         sak::offlineInProcessMountOps());
    QVERIFY2(mount.has_value(), qPrintable(mount ? QString() : mount.error()));
    const QString letter = mount->directory();
    QVERIFY2(QRegularExpression(QStringLiteral("^[D-Z]:\\\\$")).match(letter).hasMatch(),
             qPrintable(letter));
    {
        QFile canary(letter + QStringLiteral("canary.txt"));
        QVERIFY(canary.open(QIODevice::WriteOnly));
        QCOMPARE(canary.write("sak"), qint64(3));
    }
    const auto released = mount->release();
    QVERIFY2(released.has_value(), qPrintable(released ? QString() : released.error()));
    const DWORD drives = GetLogicalDrives();
    QCOMPARE(drives & (1UL << (letter.at(0).toLatin1() - 'A')), 0UL);
    QVERIFY(readSmallFile((*target + QStringLiteral("\\canary.txt")).toStdWString()).has_value());

    // The hives are never copied onto that drive: a SAM or SYSTEM copy on exFAT carries no
    // permissions, so anyone could read it, and it stays behind if the stick is pulled.
    // The exFAT volume at an ordinary drive letter, as a stick S.A.K. runs from has one.
    const QString stick_root = freeDriveLetterRoot();
    QVERIFY(!stick_root.isEmpty());
    QVERIFY(SetVolumeMountPointW(stick_root.toStdWString().c_str(),
                                 (*exfat + QLatin1Char('\\')).toStdWString().c_str()) != 0);
    const auto release_stick = qScopeGuard(
        [&stick_root] { (void)DeleteVolumeMountPointW(stick_root.toStdWString().c_str()); });
    const QString exfat_run = stick_root + QStringLiteral("run");
    QVERIFY(QDir().mkpath(exfat_run));
    const OfflineHiveFacts facts = OfflineProfileSource::readOfflineHivesIn(
        QStringLiteral("C:\\SAK-no-such-windows\\"), exfat_run);
    QCOMPARE(facts.errors.size(), 1);
    QVERIFY2(facts.errors.first().contains(QStringLiteral("cannot hold permissions")),
             qPrintable(facts.errors.first()));
    QVERIFY(!facts.profile_list_ok);
    QVERIFY(!facts.machine_sid_ok);
    QCOMPARE(entryCountIn(exfat_run), 0);
}

namespace {

/// @brief The names of every file under @p folder, at any depth.
QStringList fileNamesUnder(const QString& folder) {
    QStringList names;
    QDirIterator it(folder,
                    QDir::Files | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        names.append(QFileInfo(it.next()).fileName());
    }
    return names;
}

/// @brief Plants keep.txt, NTUSER.DAT and UsrClass.dat in @p folder, plus a junction named
/// Linked that points at @p target. Returns an error text, empty on success.
QString plantHivesAndJunctionIn(const QString& folder, const QString& target) {
    if (!QDir().mkpath(folder)) {
        return QStringLiteral("Could not create %1").arg(folder);
    }
    for (const QString& name : {QStringLiteral("keep.txt"),
                                QStringLiteral("NTUSER.DAT"),
                                QStringLiteral("UsrClass.dat")}) {
        QFile out(folder + QStringLiteral("\\") + name);
        if (!out.open(QIODevice::WriteOnly) || out.write("sak") != 3) {
            return QStringLiteral("Could not write %1").arg(out.fileName());
        }
    }
    if (!sak::test::createJunction(folder + QStringLiteral("\\Linked"), target)) {
        return QStringLiteral("Could not create the junction in %1").arg(folder);
    }
    return {};
}

/// @brief True if the action's warnings report a refused reparse point whose path ends in
/// @p suffix.
bool warnsOfRefusedLink(const QJsonObject& data, const QString& suffix) {
    const QJsonArray warnings = data.value(QStringLiteral("warnings")).toArray();
    return std::any_of(warnings.cbegin(), warnings.cend(), [&suffix](const QJsonValue& warning) {
        const QString text = warning.toString();
        return text.contains(QStringLiteral("reparse point")) && text.endsWith(suffix);
    });
}

}  // namespace

void TestOfflineProfileSource::backupOfflineProfiles_noHiveAndNoJunctionFromInsideAFolder() {
    // A hive and a junction one level down inside Documents, not at the profile root: the backup
    // copies the folder's own file, leaves out NTUSER.DAT and UsrClass.dat, and does not follow
    // the junction to a canary outside the offline volume.
    if (!processIsElevated()) {
        QSKIP("Attaching a virtual disk needs an elevated token; an elevated run proves it");
    }
    SAK_SKIP_UNLESS_REAL_HARDWARE_ALLOWED();
    QVERIFY(sak::app_paths::establishSessionTempDirectory().has_value());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const QByteArray canary_bytes("canary");
    QVERIFY(sak::test::createCanary(outside.path(), QStringLiteral("canary.txt"), canary_bytes));
    const auto detach = qScopeGuard([&dir] { detachVhdxIn(dir); });
    const auto volume = createLetterlessVolume(
        dir, QStringLiteral("nested.vhdx"), QStringLiteral("NTFS"), kRescueVhdxMegabytes);
    QVERIFY2(volume.has_value(), qPrintable(volume ? QString() : volume.error()));
    const QString user = qEnvironmentVariable("USERNAME").trimmed();
    QVERIFY(!user.isEmpty());
    const OfflineMountOps ops = sak::offlineInProcessMountOps();
    const QString document = QStringLiteral("sak-nested-%1.txt").arg(no_follow::randomToken());
    {
        const auto mounted = OfflineProfileSource::mountVolumeToRunDirectory(*volume, ops);
        QVERIFY2(mounted.has_value(), qPrintable(mounted ? QString() : mounted.error()));
        const auto unmount =
            qScopeGuard([&] { (void)OfflineProfileSource::unmountRunDirectory(*mounted, ops); });
        const QString planted = plantWindowsInstallation(*mounted, user, document);
        QVERIFY2(planted.isEmpty(), qPrintable(planted));
        const QString old = *mounted + QStringLiteral("\\Users\\") + user +
                            QStringLiteral("\\Documents\\Old");
        const QString nested = plantHivesAndJunctionIn(old, outside.path());
        QVERIFY2(nested.isEmpty(), qPrintable(nested));
    }

    AppActionRegistry registry;
    QVERIFY(sak::registerMutatingAppActionsInto(registry) > 0);
    QTemporaryDir backup;
    QVERIFY(backup.isValid());
    const AppActionResult backed_up =
        registry.invoke(QStringLiteral("backup_offline_profiles"),
                        QJsonObject{{QStringLiteral("destination_directory"), backup.path()},
                                    {QStringLiteral("source_volume"), *volume},
                                    {QStringLiteral("usernames"), QJsonArray{user}}});
    QVERIFY2(QFileInfo::exists(QDir(backup.path()).filePath(QStringLiteral("manifest.json"))),
             qPrintable(backed_up.message));
    const QStringList copied = fileNamesUnder(backup.path());
    QVERIFY2(copied.contains(QStringLiteral("keep.txt")), qPrintable(copied.join(u',')));
    QVERIFY2(copied.contains(document), qPrintable(copied.join(u',')));
    QVERIFY2(!copied.contains(QStringLiteral("NTUSER.DAT"), Qt::CaseInsensitive),
             qPrintable(copied.join(u',')));
    QVERIFY2(!copied.contains(QStringLiteral("UsrClass.dat"), Qt::CaseInsensitive),
             qPrintable(copied.join(u',')));
    QVERIFY2(!copied.contains(QStringLiteral("canary.txt")), qPrintable(copied.join(u',')));
    QVERIFY(sak::test::canaryIntact(outside.path(), QStringLiteral("canary.txt"), canary_bytes));
    // The junction is not followed, and the run says so instead of reporting a clean copy.
    QVERIFY2(!backed_up.success, qPrintable(backed_up.message));
    QVERIFY2(warnsOfRefusedLink(backed_up.data, QStringLiteral("/Old/Linked")),
             qPrintable(QJsonDocument(backed_up.data).toJson()));
}

QTEST_GUILESS_MAIN(TestOfflineProfileSource)
#include "test_offline_profile_source.moc"
