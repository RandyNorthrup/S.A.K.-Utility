// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_config_manager.cpp
/// @brief Unit tests for ConfigManager singleton -- load, save, defaults, retired settings

#include "sak/app_paths.h"
#include "sak/config_manager.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/portable_settings.h"
#include "sak/run_virtual_disks.h"

#include "../support/junction_fixture.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest/QtTest>
#include <QUuid>
#include <QVariant>

#include <expected>
#include <functional>
#include <memory>
#include <string>

#include <windows.h>

#include <aclapi.h>
#include <tlhelp32.h>

class ConfigManagerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void portableSettingsLiveInTheDataFolder();
    void noSourceWritesSettingsToTheRegistry();
    void dataRootHasNoSilentFallback();
    void runTempIsProcessWideAndProtected();
    void staleRunFoldersOfEitherLengthAreSwept();
    void aRunsMountFolderIsShortRecordedAndRemoved();
    void anUnrecordedMountFolderThatCannotBeRemovedIsReported();
    void anUnreadableMountFolderThatCannotBeRemovedIsReported();
    void aDiscardedMountFolderIsRemovedWithItsRecord();
    void aReplacedMountFoldersLockedRecordIsLogged();
    void aRemovedMountFoldersLockedRecordIsLogged();
    void aReleasedVirtualDiskUsesLockedRecordIsLogged();
    void aMountFolderIsLetGoOnlyWhileItIsTheOneMade();
    void aMountFolderIsNeverUsedForASecondMount();
    void staleMountFoldersAreThoseOfGoneRuns();
    void staleRunFoldersNeverFollowAJunction();
    void aDiskBelowTempIsStaleOnlyWhenItsRunIsGone();
    void theTempRootEndsOnlyAtASeparatorAndIgnoresCase();
    void aDiskFileIsResolvedThroughEveryLink();
    void theDiskSweepDetachesOnlyAGoneRunsVhdBelowTemp();
    void theDiskSweepJudgesADiskWhereItReallyIs();
    void theDiskSweepRefusesAFolderSwappedForAJunction();
    void theDiskSweepRefusesAFileSwappedForALink();
    void theAttachedDisksAreListedAsWindowsNamesThem();
    void noDiskIsAttachedOnlyWhileTheVirtualDiskDriverIsStopped();
    void aFileThatIsNotAVhdIsNotOpenedForDetach();
    void aVhdWindowsHasNotAttachedIsNotDetached();
    void theDiskSweepLeavesEveryDiskWhenWindowsCannotListThem();
    void theDiskSweepLeavesADiskWindowsWillNotDetach();
    void theDiskSweepLeavesWhatItCannotProveIsAGoneRunsFile();
    void aRunsVirtualDiskRecordKeepsItsDiskAttached();
    void aLiveRunsFolderKeepsItsUnrecordedDisk();
    void cleanup();

    // Singleton
    void instance_returnsSameObject();
    void configPath_isPortableAppLocal();

    // Basic get/set
    void setValue_getValue();
    void getValue_defaultValue();
    void contains_existingKey();
    void contains_nonExistentKey();
    void remove_key();

    // Defaults
    void resetToDefaultsForTesting_restoresValues();
    void removeRetiredKeys_dropsOnlyGoneSettings();
    void removeRetiredKeys_writesNothingWithoutThem();

    // Typed accessors -- image flasher
    void imageFlasherValidationMode_setGet();
    void imageFlasherBufferSize_setGet();
    void imageFlasherDefaults_doNotRecreateRetiredSystemDriveWarning();
    void themePreference_setGetAndUnknownReadsAsSystem();
    void webHostPrefersGpu_isOffUnlessStoredTrue();

    // Getter-side invariant enforcement (mirror setter invariants on read)
    void typedGetters_reclampOutOfRangeStoredValues();


    // Clear
    void clear_removesAllKeys();

    // B5 tail: settings-store health is checked, not silently ignored.
    void sync_reportsHealthy();
    void describeSettingsStatus_mapsErrors();
};

void ConfigManagerTests::cleanup() {
    // Reset to defaults after each test to avoid cross-contamination
    sak::ConfigManager::instance().resetToDefaultsForTesting();
}

// ============================================================================
// Singleton
// ============================================================================

void ConfigManagerTests::instance_returnsSameObject() {
    auto& a = sak::ConfigManager::instance();
    auto& b = sak::ConfigManager::instance();
    QCOMPARE(&a, &b);
}

void ConfigManagerTests::configPath_isPortableAppLocal() {
    const QString appDir = QDir::cleanPath(QCoreApplication::applicationDirPath());
    const QString configPath = QDir::cleanPath(sak::app_paths::configFilePath());
    // Portable branch: the whole path is fixed (appDir/data/config/Utility.ini). The old
    // startsWith+endsWith pair left the middle segment unconstrained.
    QCOMPARE(configPath, QDir::cleanPath(appDir + QStringLiteral("/data/config/Utility.ini")));
}

// ============================================================================
// Basic Key-Value Operations
// ============================================================================

void ConfigManagerTests::setValue_getValue() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.setValue("test/custom_key", 42);
    QCOMPARE(mgr.getValue("test/custom_key").toInt(), 42);
}

void ConfigManagerTests::getValue_defaultValue() {
    auto& mgr = sak::ConfigManager::instance();
    auto val = mgr.getValue("test/nonexistent_key_xyz", QVariant(999));
    QCOMPARE(val.toInt(), 999);
}

void ConfigManagerTests::contains_existingKey() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.setValue("test/exists", true);
    QVERIFY(mgr.contains("test/exists"));
}

void ConfigManagerTests::contains_nonExistentKey() {
    auto& mgr = sak::ConfigManager::instance();
    QVERIFY(!mgr.contains("test/definitely_not_here"));
}

void ConfigManagerTests::remove_key() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.setValue("test/to_remove", "value");
    QVERIFY(mgr.contains("test/to_remove"));
    mgr.remove("test/to_remove");
    QVERIFY(!mgr.contains("test/to_remove"));
}

// ============================================================================
// Defaults
// ============================================================================

void ConfigManagerTests::resetToDefaultsForTesting_restoresValues() {
    auto& mgr = sak::ConfigManager::instance();

    // Override a known default. Read the raw key: the getter's own fallback is also "system".
    mgr.setThemePreference(QStringLiteral("dark"));
    QCOMPARE(mgr.getValue("ui/theme").toString(), QStringLiteral("dark"));

    mgr.resetToDefaultsForTesting();

    QVERIFY(mgr.contains("ui/theme"));
    QCOMPARE(mgr.getValue("ui/theme").toString(), QStringLiteral("system"));
}

// Settings that are gone: the SettingsDialog nothing opened, User Migration's popup whose values
// no backup read, defaults nothing read, and a flag nothing set.
namespace {
const QStringList& retiredKeysForTest() {
    static const QStringList keys{QStringLiteral("image_flasher/show_system_drive_warning"),
                                  QStringLiteral("backup/thread_count"),
                                  QStringLiteral("backup/verify_md5"),
                                  QStringLiteral("backup/last_location"),
                                  QStringLiteral("organizer/preview_mode"),
                                  QStringLiteral("duplicate/minimum_file_size"),
                                  QStringLiteral("duplicate/keep_strategy"),
                                  QStringLiteral("ui/restore_window_geometry"),
                                  QStringLiteral("quick_actions/backup_location"),
                                  QStringLiteral("quick_actions/confirm_before_execute"),
                                  QStringLiteral("quick_actions/show_notifications"),
                                  QStringLiteral("quick_actions/enable_logging"),
                                  QStringLiteral("quick_actions/compress_backups")};
    return keys;
}
}  // namespace

// The real load path: a Utility.ini written by an older build still carries the retired keys;
// constructing the store (the app's first instance() call) drops them and keeps the rest. Runs
// before any test function, because cleanup() constructs the singleton after the first one.
void ConfigManagerTests::initTestCase() {
    {
        QSettings seed(sak::app_paths::configFilePath(), QSettings::IniFormat);
        for (const QString& key : retiredKeysForTest()) {
            seed.setValue(key, QStringLiteral("old"));
        }
        seed.setValue(QStringLiteral("ui/theme"), QStringLiteral("dark"));
        seed.sync();
        QCOMPARE(seed.status(), QSettings::NoError);
    }
    auto& mgr = sak::ConfigManager::instance();
    for (const QString& key : retiredKeysForTest()) {
        QVERIFY2(!mgr.contains(key), qPrintable(key));
    }
    QCOMPARE(mgr.getValue("ui/theme").toString(), QStringLiteral("dark"));
}

void ConfigManagerTests::removeRetiredKeys_dropsOnlyGoneSettings() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings store(dir.filePath(QStringLiteral("cfg.ini")), QSettings::IniFormat);
    for (const QString& key : retiredKeysForTest()) {
        store.setValue(key, 1);
    }
    store.setValue(QStringLiteral("image_flasher/buffer_size"), 2048);
    store.setValue(QStringLiteral("advsearch/max_results"), 50);
    store.setValue(QStringLiteral("future/unknown_feature"), 9001);

    sak::ConfigManager::removeRetiredKeys(store);

    QStringList left = store.allKeys();
    left.sort();
    QCOMPARE(left,
             (QStringList{QStringLiteral("advsearch/max_results"),
                          QStringLiteral("future/unknown_feature"),
                          QStringLiteral("image_flasher/buffer_size")}));
}

// A store with no retired keys is not rewritten: a comment line, which QSettings drops whenever
// it rewrites the file, survives.
void ConfigManagerTests::removeRetiredKeys_writesNothingWithoutThem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("cfg.ini"));
    {
        QSettings seed(path, QSettings::IniFormat);
        seed.setValue(QStringLiteral("ui/theme"), QStringLiteral("light"));
        seed.sync();
    }
    const QByteArray marker = QByteArrayLiteral("; sak-no-rewrite-marker\n");
    {
        QFile raw(path);
        QVERIFY(raw.open(QIODevice::Append));
        QCOMPARE(raw.write(marker), static_cast<qint64>(marker.size()));
    }
    QFile before_file(path);
    QVERIFY(before_file.open(QIODevice::ReadOnly));
    const QByteArray before = before_file.readAll();
    before_file.close();

    {
        QSettings store(path, QSettings::IniFormat);
        sak::ConfigManager::removeRetiredKeys(store);
        store.sync();
    }

    QFile after_file(path);
    QVERIFY(after_file.open(QIODevice::ReadOnly));
    QCOMPARE(after_file.readAll(), before);
}

// ============================================================================
// Typed Accessors -- Image Flasher
// ============================================================================

void ConfigManagerTests::imageFlasherValidationMode_setGet() {
    auto& mgr = sak::ConfigManager::instance();
    // "full" is BOTH the initialized default AND the value every unrecognized
    // stored string re-clamps to, so a "full" round trip is green against a getter
    // hard-wired to return "full" and against a no-op setter alike. Drive the other
    // two whitelisted modes, which survive only if the write and the whitelist
    // pass-through are both real, and pin the raw key.
    mgr.setImageFlasherValidationMode("quick");
    QCOMPARE(mgr.getImageFlasherValidationMode(), QString("quick"));
    QCOMPARE(mgr.getValue("image_flasher/validation_mode").toString(), QString("quick"));
    mgr.setImageFlasherValidationMode("none");
    QCOMPARE(mgr.getImageFlasherValidationMode(), QString("none"));
    QCOMPARE(mgr.getValue("image_flasher/validation_mode").toString(), QString("none"));
    mgr.setImageFlasherValidationMode("full");
    QCOMPARE(mgr.getImageFlasherValidationMode(), QString("full"));
}

// The one theme setting: "system" (follow Windows), "light" or "dark". An unknown stored value
// reads as the documented default and the setter refuses one instead of storing it.
void ConfigManagerTests::themePreference_setGetAndUnknownReadsAsSystem() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.setThemePreference(QStringLiteral("dark"));
    QCOMPARE(mgr.getThemePreference(), QStringLiteral("dark"));
    QCOMPARE(mgr.getValue("ui/theme").toString(), QStringLiteral("dark"));
    mgr.setThemePreference(QStringLiteral("purple"));
    QCOMPARE(mgr.getValue("ui/theme").toString(), QStringLiteral("dark"));
    mgr.setValue("ui/theme", QStringLiteral("purple"));
    QCOMPARE(mgr.getThemePreference(), QStringLiteral("system"));
    mgr.remove("ui/theme");
    QCOMPARE(mgr.getThemePreference(), QStringLiteral("system"));
    mgr.setThemePreference(QStringLiteral("light"));
    QCOMPARE(mgr.getThemePreference(), QStringLiteral("light"));
    mgr.setThemePreference(QStringLiteral("system"));
}

void ConfigManagerTests::webHostPrefersGpu_isOffUnlessStoredTrue() {
    // W-D12: software rendering unless the user turned the GPU on, kept in the portable INI.
    auto& mgr = sak::ConfigManager::instance();
    mgr.remove("web_host/prefer_gpu");
    QVERIFY(!mgr.getWebHostPrefersGpu());
    mgr.setWebHostPrefersGpu(true);
    QVERIFY(mgr.getWebHostPrefersGpu());
    QCOMPARE(mgr.getValue("web_host/prefer_gpu").toString(), QStringLiteral("true"));
    mgr.setValue("web_host/prefer_gpu", QStringLiteral("yes"));
    QVERIFY(!mgr.getWebHostPrefersGpu());
    mgr.setWebHostPrefersGpu(false);
    QVERIFY(!mgr.getWebHostPrefersGpu());
    mgr.remove("web_host/prefer_gpu");
}

void ConfigManagerTests::imageFlasherBufferSize_setGet() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.setImageFlasherBufferSize(256);
    QCOMPARE(mgr.getImageFlasherBufferSize(), 256);
    // 4096 was the old default, written to every install's settings as if it were megabytes. The
    // dialog cannot show it and the flasher refuses it, so it reads back as the real default.
    mgr.setValue("image_flasher/buffer_size", 4096);
    QCOMPARE(mgr.getImageFlasherBufferSize(), sak::kImageFlasherDefaultBufferMb);
}

// image_flasher/show_system_drive_warning was retired: the system-drive block is
// unconditional, so a switch that claimed to control it described protection the
// user could not actually turn off. Nothing may put it back -- a default for it
// would resurrect the control in every config file.
void ConfigManagerTests::imageFlasherDefaults_doNotRecreateRetiredSystemDriveWarning() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.resetToDefaultsForTesting();

    // The flasher defaults really did run (otherwise the absence below proves
    // nothing).
    // Existence alone lets the flasher defaults be written with the WRONG values:
    // every typed getter carries the same fallback, so a wrong stored value is
    // invisible through the getters, and the reclamp sibling only ever pins those
    // fallbacks. Pin the raw stored values (read with no getter-side default).
    QVERIFY(mgr.contains("image_flasher/show_large_drive_warning"));
    QCOMPARE(mgr.getValue("image_flasher/show_large_drive_warning").toBool(), true);
    QVERIFY(mgr.contains("image_flasher/large_drive_threshold"));
    QCOMPARE(mgr.getValue("image_flasher/large_drive_threshold").toInt(), 128);
    QVERIFY(mgr.contains("image_flasher/max_concurrent_writes"));
    QCOMPARE(mgr.getValue("image_flasher/max_concurrent_writes").toInt(), 1);
    QVERIFY(mgr.contains("image_flasher/unmount_on_completion"));
    QCOMPARE(mgr.getValue("image_flasher/unmount_on_completion").toBool(), true);
    QVERIFY(mgr.contains("image_flasher/validation_mode"));
    QCOMPARE(mgr.getValue("image_flasher/validation_mode").toString(), QString("full"));
    QVERIFY(mgr.contains("image_flasher/buffer_size"));
    // The default is a size in megabytes the settings dialog can show and the flasher accepts.
    // network_constants.h.
    QCOMPARE(mgr.getValue("image_flasher/buffer_size").toInt(), sak::kImageFlasherDefaultBufferMb);
    QCOMPARE(sak::kImageFlasherDefaultBufferMb, 64);
    QVERIFY(mgr.contains("image_flasher/enable_notifications"));
    QCOMPARE(mgr.getValue("image_flasher/enable_notifications").toBool(), true);

    QVERIFY(!mgr.contains("image_flasher/show_system_drive_warning"));
}

// ============================================================================
// Getter-side invariant enforcement
// ============================================================================

// A stored value can be out of range (older config, hand-edited INI, foreign
// writer) even though the setters reject bad input. The typed getters must
// re-clamp on read and hand back the default rather than the invalid value.
void ConfigManagerTests::typedGetters_reclampOutOfRangeStoredValues() {
    auto& mgr = sak::ConfigManager::instance();

    // Poke invalid values straight into the store, bypassing the setter guards.
    mgr.setValue("image_flasher/validation_mode", QString());
    QCOMPARE(mgr.getImageFlasherValidationMode(), QString("full"));
    // The mode guard is a WHITELIST (config_manager.cpp:49-55), not an emptiness
    // check: an unrecognized NON-EMPTY mode must also re-clamp, while a whitelisted
    // one passes through untouched. Empty-only coverage is green against a plain
    // nonEmptyOrDefault, which would let "bogus" reach the flasher.
    mgr.setValue("image_flasher/validation_mode", QStringLiteral("bogus"));
    QCOMPARE(mgr.getImageFlasherValidationMode(), QString("full"));
    mgr.setValue("image_flasher/validation_mode", QStringLiteral("quick"));
    QCOMPARE(mgr.getImageFlasherValidationMode(), QString("quick"));

    mgr.setValue("image_flasher/buffer_size", 0);
    // A non-positive buffer reclamps to the default.
    QCOMPARE(mgr.getImageFlasherBufferSize(), sak::kImageFlasherDefaultBufferMb);
    // The buffer guard has TWO arms: the magnitude cap (kMaxImageFlasherBufferSizeMb, the 512 MB
    // the settings dialog offers) is what stops an absurd allocation request from a hand-edited
    // INI. Bracket it: 512 is in range and passes through, 513 is over and reclamps.
    mgr.setValue("image_flasher/buffer_size", 512);
    QCOMPARE(mgr.getImageFlasherBufferSize(), 512);
    mgr.setValue("image_flasher/buffer_size", 513);
    QCOMPARE(mgr.getImageFlasherBufferSize(), sak::kImageFlasherDefaultBufferMb);

    mgr.setValue("image_flasher/large_drive_threshold", -10);
    QCOMPARE(mgr.getImageFlasherLargeDriveThreshold(), 128);

    mgr.setValue("image_flasher/max_concurrent_writes", 0);
    QCOMPARE(mgr.getImageFlasherMaxConcurrentWrites(), 1);
}

// ============================================================================
// Clear
// ============================================================================

void ConfigManagerTests::clear_removesAllKeys() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.resetToDefaultsForTesting();
    mgr.setValue("test/clear_me", "value");
    // A key in no group this build knows about. "Removes ALL keys" is otherwise
    // unfalsifiable: a clear that walks the groups it recognizes passes a probe
    // that lives inside one of them.
    mgr.setValue("foreign/unknown_feature", 9001);
    QVERIFY(mgr.contains("test/clear_me"));
    QVERIFY(mgr.contains("ui/theme"));
    QCOMPARE(mgr.storedSchemaVersion(), sak::ConfigManager::kCurrentSchemaVersion);

    mgr.clearForTesting();
    QVERIFY(!mgr.contains("test/clear_me"));
    QVERIFY(!mgr.contains("foreign/unknown_feature"));
    QVERIFY(!mgr.contains("ui/theme"));
    // The meta schema stamp goes too: resetToDefaultsForTesting() re-stamps it right after
    // the clear, and a stamp that survives leaves a newer-than-current store permanently
    // unhealthy across a reset.
    QCOMPARE(mgr.storedSchemaVersion(), sak::ConfigManager::kNoSchemaVersion);
}

// ============================================================================
// B5 tail: settings-store health
// ============================================================================

// A normal writable config syncs successfully and reports healthy; previously
// sync() ignored QSettings::status() entirely (a failed disk write looked ok).
void ConfigManagerTests::sync_reportsHealthy() {
    auto& mgr = sak::ConfigManager::instance();
    mgr.setValue("test/sync_probe", 7);
    QVERIFY(mgr.sync());
    QVERIFY(mgr.isHealthy());
}

// The status->message mapping used by sync()/init is well-formed: NoError is
// empty (no error to report); real errors carry a non-empty message.
void ConfigManagerTests::describeSettingsStatus_mapsErrors() {
    QVERIFY(sak::ConfigManager::describeSettingsStatus(QSettings::NoError).isEmpty());
    QCOMPARE(sak::ConfigManager::describeSettingsStatus(QSettings::AccessError),
             QStringLiteral("settings access error (permission denied or file locked)"));
    QCOMPARE(sak::ConfigManager::describeSettingsStatus(QSettings::FormatError),
             QStringLiteral("settings format error (config file is corrupt)"));
    // The post-switch arm (config_manager.cpp:256) is the one no other test reaches,
    // and its NON-emptiness is a fail-closed signal: the constructor treats an empty
    // describe() as "loaded clean" (:88-98) and then writes defaults over the store,
    // so a status this build does not enumerate must never read as healthy there.
    // QSettings::Status has enumerators 0/1/2 and no fixed underlying type, so 3 is
    // inside the enumeration's value range and the cast is well-defined.
    const QString unknown_status =
        sak::ConfigManager::describeSettingsStatus(static_cast<QSettings::Status>(3));
    QVERIFY(!unknown_status.isEmpty());
    QCOMPARE(unknown_status, QStringLiteral("unknown settings error"));
}

// A default-constructed QSettings writes HKEY_CURRENT_USER. UI state now goes to an INI file in
// the portable data folder, beside (not inside) the ConfigManager store.
void ConfigManagerTests::portableSettingsLiveInTheDataFolder() {
    const sak::PortableSettings settings;
    QCOMPARE(settings.format(), QSettings::IniFormat);
    QCOMPARE(QDir::cleanPath(settings.fileName()),
             QDir::cleanPath(sak::app_paths::uiStateFilePath()));
    QVERIFY(QDir::cleanPath(settings.fileName())
                .startsWith(QDir::cleanPath(sak::app_paths::dataRoot()) + QLatin1Char('/')));
    QVERIFY(QDir::cleanPath(settings.fileName()) !=
            QDir::cleanPath(sak::app_paths::configFilePath()));
}

void ConfigManagerTests::noSourceWritesSettingsToTheRegistry() {
    // "QSettings name;" (default format = registry) and QSettings("Org", "App") (always native,
    // i.e. registry). Reading another program's registry key by explicit path stays allowed.
    const QRegularExpression bare(QStringLiteral("\\bQSettings\\s+\\w+\\s*;"));
    const QRegularExpression org_app(
        QStringLiteral("\\bQSettings\\s+\\w+\\s*\\(\\s*\"[^\"]*\"\\s*,"));
    QStringList offenders;
    QDirIterator it(QStringLiteral(SAK_REPO_ROOT "/src"),
                    {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                    QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(file.readAll());
        if (bare.match(text).hasMatch() || org_app.match(text).hasMatch()) {
            offenders.append(path);
        }
    }
    QVERIFY2(offenders.isEmpty(), qPrintable(offenders.join(QLatin1Char('\n'))));
}

// The data root used to fall back silently to %LOCALAPPDATA% when data/ beside the exe was not
// writable, so a "portable" tool left its settings and logs on the host without saying so.
void ConfigManagerTests::dataRootHasNoSilentFallback() {
    const auto writable = [](const QString&) {
        return true;
    };
    const auto unwritable = [](const QString&) {
        return false;
    };
    const QString app = QStringLiteral("D:/Tools/SAK");
    const QString per_user = QStringLiteral("E:/PerUserData/SAK");
    const auto portable = sak::app_paths::decideDataRoot(false, app, per_user, writable);
    QVERIFY(portable.has_value());
    QCOMPARE(QDir::cleanPath(*portable), QStringLiteral("D:/Tools/SAK/data"));
    const auto refused = sak::app_paths::decideDataRoot(false, app, per_user, unwritable);
    QVERIFY2(!refused.has_value(), "an unwritable portable folder must not fall back");
    QVERIFY(refused.error().contains(QStringLiteral("not writable")));
    const auto packaged = sak::app_paths::decideDataRoot(true, app, per_user, unwritable);
    QVERIFY(packaged.has_value());
    QCOMPARE(*packaged, per_user);
    // Decided once: the same answer every time.
    QCOMPARE(sak::app_paths::dataRoot(), sak::app_paths::dataRoot());
}

// TMP and TEMP point at this run's own folder under data\temp for the whole process (owner,
// 2026-11-11), so QDir::tempPath() and every child land in the program's folder.
void ConfigManagerTests::runTempIsProcessWideAndProtected() {
    // The cases after this one make their own temporary folders, so the variables go back after.
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto established = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(established, qPrintable(established ? QString() : established.error()));
    const QString run = QDir::cleanPath(QDir::fromNativeSeparators(*established));
    QVERIFY(QRegularExpression(
                QStringLiteral("^run-%1-[0-9a-f]{8}$").arg(QCoreApplication::applicationPid()))
                .match(QFileInfo(run).fileName())
                .hasMatch());
    QVERIFY(run.startsWith(QDir::cleanPath(sak::app_paths::tempDirectory()) + QLatin1Char('/'),
                           Qt::CaseInsensitive));
    QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(qEnvironmentVariable("TEMP"))), run);
    QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(qEnvironmentVariable("TMP"))), run);
    QCOMPARE(QDir::cleanPath(QDir::tempPath()), run);
    const QProcessEnvironment child =
        sak::app_paths::withSessionTemp(QProcessEnvironment::systemEnvironment());
    QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(child.value(QStringLiteral("TEMP")))), run);
    // A second call keeps the same folder.
    QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(
                 sak::app_paths::establishSessionTempDirectory().value_or(QString()))),
             run);

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PACL dacl = nullptr;
    QCOMPARE(GetNamedSecurityInfoW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(run).utf16()),
                                   SE_FILE_OBJECT,
                                   DACL_SECURITY_INFORMATION,
                                   nullptr,
                                   nullptr,
                                   &dacl,
                                   nullptr,
                                   &descriptor),
             static_cast<DWORD>(ERROR_SUCCESS));
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    QVERIFY(GetSecurityDescriptorControl(descriptor, &control, &revision) != 0);
    LocalFree(descriptor);
    QVERIFY2((control & SE_DACL_PROTECTED) != 0, "the run folder inherits other accounts' access");

    QFile scratch(QDir(run).filePath(QStringLiteral("scratch.txt")));
    QVERIFY(scratch.open(QIODevice::WriteOnly));
    scratch.close();
    sak::app_paths::removeSessionTempDirectory();
    QVERIFY(!QDir(run).exists());
}

// Windows images are mounted in a folder of the run's own, directly in data\temp (short, for driver
// staging's paths): m and 4 hex digits, recorded in the run folder, removed with its record.
void ConfigManagerTests::aRunsMountFolderIsShortRecordedAndRemoved() {
    // Establishing points TMP and TEMP at the run folder; the folder goes at the end, they come
    // back.
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    const auto mount = sak::app_paths::createRunMountFolder();
    QVERIFY2(mount, qPrintable(mount ? QString() : mount.error()));
    const QFileInfo folder(*mount);
    QVERIFY2(
        QRegularExpression(QStringLiteral("^m[0-9a-f]{4}$")).match(folder.fileName()).hasMatch(),
        qPrintable(*mount));
    QCOMPARE(QDir::cleanPath(folder.absolutePath()),
             QDir::cleanPath(sak::app_paths::tempDirectory()));
    const QString record = QDir(*run).filePath(folder.fileName() + QStringLiteral(".mount"));
    QVERIFY(QFileInfo::exists(record));
    sak::app_paths::removeRunMountFolder(*mount);
    QVERIFY(!QFileInfo::exists(*mount));
    QVERIFY(!QFileInfo::exists(record));
    sak::app_paths::removeSessionTempDirectory();
}

namespace {

/// A file in @p folder, held open without sharing delete, so the folder cannot be removed while
/// the handle is open (what a program started from S.A.K. that kept a file there does).
HANDLE lockedFileIn(const QString& folder) {
    const std::wstring name =
        QDir::toNativeSeparators(QDir(folder).filePath(QStringLiteral("held.bin"))).toStdWString();
    return CreateFileW(name.c_str(),
                       GENERIC_WRITE,
                       FILE_SHARE_READ,
                       nullptr,
                       CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL,
                       nullptr);
}

/// createRunMountFolder made to fail at @p fault while a file in the folder it made is locked:
/// the error must say the folder stayed and where, and the folder must still be there (nothing
/// left silently). The lock then goes and the folder is removed by the case.
void checkLeftMountFolderIsReported(sak::app_paths::MountFolderFault fault,
                                    const QString& failure) {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    QString made;
    HANDLE locked = INVALID_HANDLE_VALUE;
    const auto restore = qScopeGuard([&] {
        sak::app_paths::setMountFolderFaultForTesting(sak::app_paths::MountFolderFault::None);
        if (locked != INVALID_HANDLE_VALUE) {
            CloseHandle(locked);
        }
        if (!made.isEmpty()) {
            (void)sak::no_follow::removeTree(made);
        }
        sak::app_paths::removeSessionTempDirectory();
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    sak::app_paths::setMountFolderFaultForTesting(fault, [&](const QString& folder) {
        made = folder;
        locked = lockedFileIn(folder);
    });
    const auto mount = sak::app_paths::createRunMountFolder();
    QVERIFY(!mount);
    QVERIFY2(locked != INVALID_HANDLE_VALUE, "the case could not lock a file in the new folder");
    QVERIFY2(mount.error().startsWith(failure), qPrintable(mount.error()));
    QVERIFY2(mount.error().contains(QStringLiteral("could not be removed")) &&
                 mount.error().contains(QDir::toNativeSeparators(made)),
             qPrintable(mount.error()));
    QVERIFY2(QFileInfo::exists(made), qPrintable(made));
}

/// Every log entry from now on, appended to the string the case reads afterwards.
class MemoryLogSink final : public sak::LogSink {
public:
    explicit MemoryLogSink(std::shared_ptr<std::string> text) : m_text(std::move(text)) {}
    [[nodiscard]] bool write(std::string_view entry) override {
        m_text->append(entry);
        return true;
    }
    [[nodiscard]] bool rotate() override { return true; }
    [[nodiscard]] std::filesystem::path location() const override { return "memory"; }

private:
    std::shared_ptr<std::string> m_text;
};

/// The log from now on, in memory; empty when the logger would not take the sink.
std::shared_ptr<std::string> logInMemory() {
    auto text = std::make_shared<std::string>();
    auto& log = sak::logger::instance();
    log.setConsoleOutput(false);
    return log.initialize(std::make_unique<MemoryLogSink>(text)).has_value() ? text : nullptr;
}

/// @p file held open without sharing delete, so it cannot be removed while the handle is open.
HANDLE lockedExistingFile(const QString& file) {
    const std::wstring name = QDir::toNativeSeparators(file).toStdWString();
    return CreateFileW(name.c_str(),
                       GENERIC_READ,
                       FILE_SHARE_READ,
                       nullptr,
                       OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL,
                       nullptr);
}

/// True when the log says the record @p record could not be removed, with its path.
bool loggedLeftRecord(const std::string& log, const QString& record) {
    const std::string path = QDir::toNativeSeparators(record).toStdString();
    for (std::string::size_type at = log.find("Could not remove the "); at != std::string::npos;
         at = log.find("Could not remove the ", at + 1)) {
        const auto end = log.find('\n', at);
        if (log.substr(at, end == std::string::npos ? std::string::npos : end - at).find(path) !=
            std::string::npos) {
            return true;
        }
    }
    return false;
}

/// True when @p folder is held open without sharing delete (S.A.K.'s no_follow hold).
bool folderIsHeld(const QString& folder) {
    const std::wstring name = QDir::toNativeSeparators(folder).toStdWString();
    const HANDLE handle = CreateFileW(name.c_str(),
                                      DELETE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr,
                                      OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                      nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_SHARING_VIOLATION;
    }
    CloseHandle(handle);
    return false;
}

}  // namespace

// The mount folder is held while it is empty and let go of for a mount (DISM cannot unmount from
// a folder S.A.K. holds open). Letting go of it, and the check right after the mount, are refused
// once the name no longer is the folder this run made: another folder put in its place, or a
// junction.
// A mount folder whose record could not be written is removed again; when something keeps it, the
// error says so and names the folder that stayed (no temporary folder is ever left silently).
void ConfigManagerTests::anUnrecordedMountFolderThatCannotBeRemovedIsReported() {
    checkLeftMountFolderIsReported(sak::app_paths::MountFolderFault::Record,
                                   QStringLiteral("Cannot record the mount folder"));
}

// The same for a mount folder whose identity could not be read (its record was written).
void ConfigManagerTests::anUnreadableMountFolderThatCannotBeRemovedIsReported() {
    checkLeftMountFolderIsReported(sak::app_paths::MountFolderFault::Identity,
                                   QStringLiteral("Cannot read the mount folder"));
}

// With nothing keeping it, a discarded mount folder goes, and so does its record: the error is
// the plain failure, with nothing reported left.
void ConfigManagerTests::aDiscardedMountFolderIsRemovedWithItsRecord() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    QString made;
    const auto restore = qScopeGuard([&] {
        sak::app_paths::setMountFolderFaultForTesting(sak::app_paths::MountFolderFault::None);
        sak::app_paths::removeSessionTempDirectory();
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    sak::app_paths::setMountFolderFaultForTesting(sak::app_paths::MountFolderFault::Identity,
                                                  [&made](const QString& folder) {
                                                      made = folder;
                                                  });
    const auto mount = sak::app_paths::createRunMountFolder();
    QVERIFY(!mount);
    QVERIFY2(!mount.error().contains(QStringLiteral("could not be removed")),
             qPrintable(mount.error()));
    QVERIFY(!made.isEmpty());
    QVERIFY2(!QFileInfo::exists(made), qPrintable(made));
    const QString record =
        QDir(*run).filePath(QFileInfo(made).fileName() + QStringLiteral(".mount"));
    QVERIFY2(!QFileInfo::exists(record), qPrintable(record));
}

// A record that cannot be removed is logged with its path, never left silently (the owner's rule:
// no temporary file stays unreported). Here: the old record of a mount folder that was replaced.
void ConfigManagerTests::aReplacedMountFoldersLockedRecordIsLogged() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    QStringList made;
    HANDLE locked = INVALID_HANDLE_VALUE;
    const auto restore = qScopeGuard([&] {
        if (locked != INVALID_HANDLE_VALUE) {
            CloseHandle(locked);
        }
        for (const QString& folder : made) {
            sak::app_paths::removeRunMountFolder(folder);
        }
        sak::app_paths::removeSessionTempDirectory();
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto log = logInMemory();
    QVERIFY(log);
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    const auto first = sak::app_paths::createRunMountFolder();
    QVERIFY2(first, qPrintable(first ? QString() : first.error()));
    made.append(*first);
    const QString record =
        QDir(*run).filePath(QFileInfo(*first).fileName() + QStringLiteral(".mount"));
    locked = lockedExistingFile(record);
    QVERIFY(locked != INVALID_HANDLE_VALUE);
    QVERIFY(sak::app_paths::releaseRunMountFolder(*first));
    const auto second = sak::app_paths::replaceRunMountFolder(*first);
    QVERIFY2(second, qPrintable(second ? QString() : second.error()));
    made.append(*second);
    QVERIFY(QFileInfo::exists(record));
    QVERIFY2(loggedLeftRecord(*log, record), log->c_str());
}

// The same for the record of a mount folder that was removed.
void ConfigManagerTests::aRemovedMountFoldersLockedRecordIsLogged() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    HANDLE locked = INVALID_HANDLE_VALUE;
    const auto restore = qScopeGuard([&] {
        if (locked != INVALID_HANDLE_VALUE) {
            CloseHandle(locked);
        }
        sak::app_paths::removeSessionTempDirectory();
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto log = logInMemory();
    QVERIFY(log);
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    const auto mount = sak::app_paths::createRunMountFolder();
    QVERIFY2(mount, qPrintable(mount ? QString() : mount.error()));
    const QString record =
        QDir(*run).filePath(QFileInfo(*mount).fileName() + QStringLiteral(".mount"));
    locked = lockedExistingFile(record);
    QVERIFY(locked != INVALID_HANDLE_VALUE);
    sak::app_paths::removeRunMountFolder(*mount);
    QVERIFY(!QFileInfo::exists(*mount));
    QVERIFY(QFileInfo::exists(record));
    QVERIFY2(loggedLeftRecord(*log, record), log->c_str());
}

// The same for the record of a virtual disk this run used, when the use is released.
void ConfigManagerTests::aReleasedVirtualDiskUsesLockedRecordIsLogged() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    HANDLE locked = INVALID_HANDLE_VALUE;
    const auto restore = qScopeGuard([&] {
        if (locked != INVALID_HANDLE_VALUE) {
            CloseHandle(locked);
        }
        sak::app_paths::removeSessionTempDirectory();
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto log = logInMemory();
    QVERIFY(log);
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    const QString entry = QStringLiteral("sak_uup_locked_record");
    const auto recorded = sak::app_paths::recordRunVirtualDiskUse(entry);
    QVERIFY2(recorded, qPrintable(recorded ? QString() : recorded.error()));
    const QString record = QDir(*run).filePath(entry + QStringLiteral(".vdisk"));
    locked = lockedExistingFile(record);
    QVERIFY(locked != INVALID_HANDLE_VALUE);
    sak::app_paths::releaseRunVirtualDiskUse(entry);
    QVERIFY(QFileInfo::exists(record));
    QVERIFY2(loggedLeftRecord(*log, record), log->c_str());
}

void ConfigManagerTests::aMountFolderIsLetGoOnlyWhileItIsTheOneMade() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const auto mount = sak::app_paths::createRunMountFolder();
    QVERIFY2(mount, qPrintable(mount ? QString() : mount.error()));
    const QString aside = *mount + QStringLiteral("-aside");
    const auto tidy = qScopeGuard([&] {
        sak::app_paths::removeRunMountFolder(*mount);
        (void)sak::no_follow::removeTree(aside);
    });
    QVERIFY(folderIsHeld(*mount));
    QVERIFY(sak::app_paths::releaseRunMountFolder(*mount));
    QVERIFY(!folderIsHeld(*mount));
    QVERIFY(sak::app_paths::checkRunMountFolder(*mount));

    // Another folder under the same name.
    QVERIFY(QDir().rename(*mount, aside));
    QVERIFY(QDir().mkdir(*mount));
    QVERIFY(!sak::app_paths::checkRunMountFolder(*mount));
    QVERIFY(!sak::app_paths::releaseRunMountFolder(*mount));
    // A junction under the same name.
    QVERIFY(QDir().rmdir(*mount));
    QVERIFY(sak::test::createJunction(*mount, outside.path()));
    QVERIFY(!sak::app_paths::checkRunMountFolder(*mount));
    QVERIFY(!sak::app_paths::releaseRunMountFolder(*mount));
    // The folder this run made, back under its name, passes again.
    QVERIFY(QDir().rmdir(*mount));
    QVERIFY(QDir().rename(aside, *mount));
    QVERIFY(sak::app_paths::releaseRunMountFolder(*mount));
    QVERIFY(sak::app_paths::checkRunMountFolder(*mount));
}

// A folder an image was mounted at is never used again: after the unmount it is removed with its
// record and a new one is made, held and recorded. A link under its name, or anything left in it,
// is refused and nothing is removed.
void ConfigManagerTests::aMountFolderIsNeverUsedForASecondMount() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY(run);
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const auto record = [&run](const QString& folder) {
        return QDir(*run).filePath(QFileInfo(folder).fileName() + QStringLiteral(".mount"));
    };
    const auto first = sak::app_paths::createRunMountFolder();
    QVERIFY2(first, qPrintable(first ? QString() : first.error()));
    QStringList made{*first};
    const auto tidy = qScopeGuard([&] {
        for (const QString& folder : made) {
            sak::app_paths::removeRunMountFolder(folder);
        }
    });
    QVERIFY(sak::app_paths::releaseRunMountFolder(*first));
    const auto second = sak::app_paths::replaceRunMountFolder(*first);
    QVERIFY2(second, qPrintable(second ? QString() : second.error()));
    made.append(*second);
    QVERIFY(*second != *first);
    QVERIFY(!QFileInfo::exists(*first));
    QVERIFY(!QFileInfo::exists(record(*first)));
    QVERIFY(QFileInfo::exists(record(*second)));
    QVERIFY(folderIsHeld(*second));

    // Something left in it: refused, nothing removed.
    QVERIFY(sak::app_paths::releaseRunMountFolder(*second));
    QFile left(QDir(*second).filePath(QStringLiteral("left")));
    QVERIFY(left.open(QIODevice::WriteOnly));
    left.close();
    QVERIFY(!sak::app_paths::replaceRunMountFolder(*second));
    QVERIFY(QFileInfo::exists(left.fileName()));
    QVERIFY(QFileInfo::exists(record(*second)));
    QVERIFY(QFile::remove(left.fileName()));
    // A junction under its name: refused, and what it points at is untouched.
    QVERIFY(QDir().rmdir(*second));
    QVERIFY(sak::test::createJunction(*second, outside.path()));
    QVERIFY(!sak::app_paths::replaceRunMountFolder(*second));
    QVERIFY(QFileInfo(*second).isJunction());
    QVERIFY(QDir().rmdir(*second));
    QVERIFY(QDir().mkdir(*second));
}

// A crash leaves a mount folder behind: the next start removes it when the run that recorded it
// is gone, or when no run records it; never a live run's, nor anything that is not one.
void ConfigManagerTests::staleMountFoldersAreThoseOfGoneRuns() {
    const auto alive = [](qint64 pid) {
        return pid == 200;
    };
    const QHash<QString, QString> owner_of{
        {QStringLiteral("m1111"), QStringLiteral("run-300-0123abcd")},
        {QStringLiteral("m2222"), QStringLiteral("run-200-0123abcd")},
        {QStringLiteral("m4444"), QStringLiteral("run-100-0123abcd")}};
    QCOMPARE(sak::app_paths::staleMountFolders({QStringLiteral("m1111"),
                                                QStringLiteral("m2222"),
                                                QStringLiteral("m3333"),
                                                QStringLiteral("m4444"),
                                                QStringLiteral("mzzzz"),
                                                QStringLiteral("media"),
                                                QStringLiteral("run-300-0123abcd")},
                                               owner_of,
                                               100,
                                               alive),
             (QStringList{QStringLiteral("m1111"), QStringLiteral("m3333")}));
}

// The startup sweep: run folders of processes that are gone go, 0.9.4's and 0.9.3's names alike.
void ConfigManagerTests::staleRunFoldersOfEitherLengthAreSwept() {
    const auto alive = [](qint64 pid) {
        return pid == 200;
    };
    // 0.9.4's run folders carry 8 hex digits (short, for DISM's paths), 0.9.3's 32: both are swept.
    const QString hex(32, QLatin1Char('a'));
    const QString short_hex(8, QLatin1Char('b'));
    QCOMPARE(sak::app_paths::staleSessionTempDirectories({QStringLiteral("session-100"),
                                                          QStringLiteral("session-200"),
                                                          QStringLiteral("session-300"),
                                                          QStringLiteral("run-300-") + hex,
                                                          QStringLiteral("run-301-") + short_hex,
                                                          QStringLiteral("run-302-abcdefghij"),
                                                          QStringLiteral("run-200-") + hex,
                                                          QStringLiteral("run-300-short"),
                                                          QStringLiteral("uup-build"),
                                                          QStringLiteral("session-x")},
                                                         100,
                                                         alive),
             (QStringList{QStringLiteral("session-300"),
                          QStringLiteral("run-300-") + hex,
                          QStringLiteral("run-301-") + short_hex}));
}

// A run folder left by a process that is gone is removed at the next start. One that is a junction
// (or holds one) is removed as the junction itself: what it points at is never touched, even when
// this runs as administrator (security brief 4a.1).
void ConfigManagerTests::staleRunFoldersNeverFollowAJunction() {
    QTemporaryDir outside;
    QVERIFY(outside.isValid());
    const QString canary = outside.filePath(QStringLiteral("canary"));
    const QByteArray canary_bytes = QByteArrayLiteral("must survive the cleanup");
    QVERIFY(sak::test::createCanary(canary, QStringLiteral("keep.txt"), canary_bytes));

    const QString temp = sak::app_paths::tempDirectory();
    QVERIFY(QDir().mkpath(temp));
    // Process ids are multiples of four, so these never name a running process.
    const QString hex(32, QLatin1Char('b'));
    const QString junction_session = QDir(temp).filePath(QStringLiteral("session-999999"));
    const QString junction_run = QDir(temp).filePath(QStringLiteral("run-999998-") + hex);
    const QString real_session = QDir(temp).filePath(QStringLiteral("session-999997"));
    QVERIFY(sak::test::createJunction(junction_session, canary));
    QVERIFY(sak::test::createJunction(junction_run, canary));
    QVERIFY(QDir().mkpath(real_session));
    QVERIFY(
        sak::test::createJunction(QDir(real_session).filePath(QStringLiteral("inner")), canary));

    QVERIFY(sak::app_paths::removeStaleSessionTempDirectories() >= 3);

    QVERIFY(sak::test::canaryIntact(canary, QStringLiteral("keep.txt"), canary_bytes));
    QVERIFY(!QFileInfo::exists(junction_session) && !QFileInfo(junction_session).isJunction());
    QVERIFY(!QFileInfo(junction_run).isJunction());
    QVERIFY(!QFileInfo::exists(real_session));
}

// ============================================================================
// A virtual disk a killed run left attached below data\temp (run_virtual_disks)
// ============================================================================

namespace {

namespace rvd = sak::run_virtual_disks;

bool writeDiskFile(const QString& path) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    const QByteArray bytes("vhd");
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

/// An attached disk's file as Windows lists it (GetAllAttachedVirtualDiskPhysicalPaths).
QString diskAt(const QString& file) {
    return QDir::toNativeSeparators(file);
}

/// A sweep over the disks whose files are @p disks; its detach only records the path it was given
/// in @p detached.
rvd::Sweep fakeSweep(const QStringList& disks,
                     QStringList* detached,
                     std::function<bool(const QString&)> gone) {
    rvd::Sweep sweep;
    sweep.gone = std::move(gone);
    sweep.list = [disks]() {
        return std::expected<QStringList, QString>(disks);
    };
    sweep.detach = [detached](const QString& path) -> std::expected<void, QString> {
        detached->append(sak::no_follow::comparablePath(path));
        return {};
    };
    return sweep;
}

}  // namespace

// Whose a disk is, by the entry in data\temp that holds its file: a run folder by its process, a
// workspace by the runs that recorded it. Stale only when every such run is gone, never this one.
void ConfigManagerTests::aDiskBelowTempIsStaleOnlyWhenItsRunIsGone() {
    const auto alive = [](qint64 pid) {
        return pid == 200;
    };
    const QHash<QString, QStringList> recorded_by{
        {QStringLiteral("sak_uup_dead"), {QStringLiteral("run-300-0123abcd")}},
        {QStringLiteral("sak_uup_live"),
         {QStringLiteral("run-300-0123abcd"), QStringLiteral("run-200-0123abcd")}},
        {QStringLiteral("sak_uup_mine"), {QStringLiteral("run-100-0123abcd")}}};
    const auto gone = [&](const QString& entry) {
        return sak::app_paths::entryOfGoneRun(entry, recorded_by, 100, alive);
    };
    QVERIFY(gone(QStringLiteral("sak_uup_dead")));
    QVERIFY(!gone(QStringLiteral("sak_uup_live")));  // one live run still records it
    QVERIFY(!gone(QStringLiteral("sak_uup_mine")));  // this run's
    QVERIFY(gone(QStringLiteral("sak_uup_none")));   // no run records it: its run is gone
    QVERIFY(gone(QStringLiteral("run-300-0123abcd")));
    QVERIFY(!gone(QStringLiteral("run-200-0123abcd")));
    QVERIFY(!gone(QStringLiteral("run-100-0123abcd")));
}

// data\temp's real path ends only at a separator ("temp2" is not below "temp"), and Windows paths
// ignore case.
void ConfigManagerTests::theTempRootEndsOnlyAtASeparatorAndIgnoresCase() {
    const QString root = QStringLiteral("C:\\S\\data\\temp");
    QCOMPARE(rvd::relativeBelow(QStringLiteral("C:\\S\\data\\temp\\sak_uup_x\\c\\3"), root),
             QStringLiteral("sak_uup_x\\c\\3"));
    QCOMPARE(rvd::relativeBelow(QStringLiteral("c:\\s\\DATA\\Temp\\x"), root), QStringLiteral("x"));
    QCOMPARE(rvd::relativeBelow(QStringLiteral("C:\\S\\data\\temp\\x"),
                                root + QStringLiteral("\\")),
             QStringLiteral("x"));
    QCOMPARE(rvd::relativeBelow(QStringLiteral("C:/S/data/temp/x/y"),
                                QStringLiteral("C:/S/data/temp")),
             QStringLiteral("x\\y"));
    QVERIFY(rvd::relativeBelow(QStringLiteral("C:\\S\\data\\temp2\\x"), root).isEmpty());
    QVERIFY(rvd::relativeBelow(QStringLiteral("C:\\S\\data\\temp"), root).isEmpty());
    QVERIFY(rvd::relativeBelow(QStringLiteral("C:\\S\\data\\tem"), root).isEmpty());
    QVERIFY(rvd::relativeBelow(QStringLiteral("D:\\S\\data\\temp\\x"), root).isEmpty());
    QVERIFY(rvd::relativeBelow(QString(), root).isEmpty());
    QVERIFY(rvd::relativeBelow(QStringLiteral("C:\\S\\data\\temp\\x"), QString()).isEmpty());
}

// A disk's file is judged where it really is: through a junction under data\temp that points
// elsewhere, it is outside data\temp.
void ConfigManagerTests::aDiskFileIsResolvedThroughEveryLink() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QString temp = base.filePath(QStringLiteral("temp"));
    const QString outside = base.filePath(QStringLiteral("outside"));
    QVERIFY(writeDiskFile(QDir(outside).filePath(QStringLiteral("user.vhd"))));
    QVERIFY(writeDiskFile(QDir(temp).filePath(QStringLiteral("in/x"))));
    QVERIFY(sak::test::createJunction(QDir(temp).filePath(QStringLiteral("jx")), outside));

    const QString real_root = sak::no_follow::resolvedPath(temp);
    QVERIFY(!real_root.isEmpty());
    const QString through =
        sak::no_follow::resolvedPath(QDir(temp).filePath(QStringLiteral("jx/user.vhd")));
    QCOMPARE(sak::no_follow::comparablePath(through),
             sak::no_follow::comparablePath(QDir(outside).filePath(QStringLiteral("user.vhd"))));
    QVERIFY(rvd::relativeBelow(through, real_root).isEmpty());
    QCOMPARE(rvd::relativeBelow(sak::no_follow::resolvedPath(
                                    QDir(temp).filePath(QStringLiteral("in/x"))),
                                real_root),
             QStringLiteral("in\\x"));
    QVERIFY(sak::no_follow::resolvedPath(base.filePath(QStringLiteral("missing"))).isEmpty());
}

// Only a disk whose file is below data\temp, of a run that is gone, is detached, and the result
// names it relative to data\temp. A live run's disk, one in a folder beside data\temp, one outside,
// and one reached through a junction that points outside are left.
void ConfigManagerTests::theDiskSweepDetachesOnlyAGoneRunsVhdBelowTemp() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QDir temp(base.filePath(QStringLiteral("temp")));
    const QDir outside(base.filePath(QStringLiteral("outside")));
    const QString gone_vhd = temp.filePath(QStringLiteral("sak_uup_gone/c/3"));
    const QString live_vhd = temp.filePath(QStringLiteral("sak_uup_live/c/3"));
    const QString beside = base.filePath(QStringLiteral("temp2/sak_uup_gone/c/3"));
    const QString user = outside.filePath(QStringLiteral("user.vhd"));
    for (const QString& file : {gone_vhd, live_vhd, beside, user}) {
        QVERIFY2(writeDiskFile(file), qPrintable(file));
    }
    QVERIFY(sak::test::createJunction(temp.filePath(QStringLiteral("jx")), outside.path()));
    auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY2(root, qPrintable(root ? QString() : root.error()));

    QStringList detached;
    const auto sweep =
        fakeSweep({diskAt(gone_vhd),
                   diskAt(live_vhd),
                   diskAt(beside),
                   diskAt(user),
                   diskAt(temp.filePath(QStringLiteral("jx/user.vhd")))},
                  &detached,
                  [](const QString& entry) { return entry != QStringLiteral("sak_uup_live"); });
    QCOMPARE(rvd::detachStaleDisks(*root, sweep),
             QStringList{QStringLiteral("sak_uup_gone\\c\\3")});
    QCOMPARE(detached, QStringList{sak::no_follow::comparablePath(gone_vhd)});
}

// A disk Windows names through a junction inside data\temp is judged, and detached, where its file
// really is (no_follow::resolvedPath): by its name alone it would be under "jy", which the strict
// descent refuses, and a gone run's disk would stay attached.
void ConfigManagerTests::theDiskSweepJudgesADiskWhereItReallyIs() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QDir temp(base.filePath(QStringLiteral("temp")));
    const QString real_vhd = temp.filePath(QStringLiteral("sak_uup_gone/c/3"));
    QVERIFY(writeDiskFile(real_vhd));
    QVERIFY(sak::test::createJunction(temp.filePath(QStringLiteral("jy")),
                                      temp.filePath(QStringLiteral("sak_uup_gone/c"))));
    auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY2(root, qPrintable(root ? QString() : root.error()));

    QStringList detached;
    const auto sweep = fakeSweep({diskAt(temp.filePath(QStringLiteral("jy/3")))},
                                 &detached,
                                 [](const QString& /*entry*/) { return true; });
    QCOMPARE(rvd::detachStaleDisks(*root, sweep),
             QStringList{QStringLiteral("sak_uup_gone\\c\\3")});
    QCOMPARE(detached, QStringList{sak::no_follow::comparablePath(real_vhd)});
}

// The folders from data\temp down to the file are opened strictly and held: a folder swapped for a
// junction after the file was judged (here, while the sweep asks whose it is) is refused.
void ConfigManagerTests::theDiskSweepRefusesAFolderSwappedForAJunction() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QDir temp(base.filePath(QStringLiteral("temp")));
    const QDir outside(base.filePath(QStringLiteral("outside")));
    const QString file = temp.filePath(QStringLiteral("sak_uup_swap/c/3"));
    QVERIFY(writeDiskFile(file));
    QVERIFY(writeDiskFile(outside.filePath(QStringLiteral("3"))));
    auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY2(root, qPrintable(root ? QString() : root.error()));

    QStringList detached;
    bool swapped = false;
    const QString folder = temp.filePath(QStringLiteral("sak_uup_swap/c"));
    const auto sweep = fakeSweep({diskAt(file)}, &detached, [&](const QString& /*entry*/) {
        swapped = QDir().rename(folder, folder + QStringLiteral("-real")) &&
                  sak::test::createJunction(folder, outside.path());
        return true;
    });
    QVERIFY(rvd::detachStaleDisks(*root, sweep).isEmpty());
    QVERIFY(swapped);
    QVERIFY(detached.isEmpty());
}

// The file itself must be an ordinary file when it is detached: swapped for a link, it is refused.
void ConfigManagerTests::theDiskSweepRefusesAFileSwappedForALink() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QDir temp(base.filePath(QStringLiteral("temp")));
    const QDir outside(base.filePath(QStringLiteral("outside")));
    const QString file = temp.filePath(QStringLiteral("sak_uup_leaf/c/3"));
    QVERIFY(writeDiskFile(file));
    QVERIFY(QDir().mkpath(outside.path()));
    auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY2(root, qPrintable(root ? QString() : root.error()));

    QStringList detached;
    bool swapped = false;
    const auto sweep = fakeSweep({diskAt(file)}, &detached, [&](const QString& /*entry*/) {
        swapped = QFile::remove(file) && sak::test::createJunction(file, outside.path());
        return true;
    });
    QVERIFY(rvd::detachStaleDisks(*root, sweep).isEmpty());
    QVERIFY(swapped);
    QVERIFY(detached.isEmpty());
}

namespace {

/// A fixed VHD at @p path: @p data_bytes of zeroes, then the 512-byte footer the VHD format
/// describes ("conectix", big-endian fields, a fixed disk, the one's complement checksum). Windows
/// opens it as a VHD; nothing attaches it, so detaching it is refused.
bool writeFixedVhd(const QString& path, qint64 data_bytes) {
    constexpr int kFooterBytes = 512;
    QByteArray footer(kFooterBytes, '\0');
    const auto put32 = [&footer](int offset, quint32 value) {
        qToBigEndian(value, footer.data() + offset);
    };
    const auto put64 = [&footer](int offset, quint64 value) {
        qToBigEndian(value, footer.data() + offset);
    };
    footer.replace(0, 8, "conectix");
    put32(8, 2);                                  // features: the reserved bit, always set
    put32(12, 0x00'01'00'00);                     // format version 1.0
    put64(16, ~quint64{0});                       // no dynamic header: a fixed disk
    footer.replace(28, 4, "sakt");                // creator application
    put32(32, 0x00'01'00'00);                     // creator version
    put32(36, 0x57'69'32'6B);                     // creator host "Wi2k"
    put64(40, static_cast<quint64>(data_bytes));  // original size
    put64(48, static_cast<quint64>(data_bytes));  // current size
    footer[56] = 0;                               // CHS geometry of 1 MiB: 30 cylinders,
    footer[57] = 30;                              // 4 heads, 17 sectors per track
    footer[58] = 4;
    footer[59] = 17;
    put32(60, 2);  // disk type: fixed
    footer.replace(68, 16, QUuid::createUuid().toRfc4122());
    quint32 sum = 0;
    for (const char byte : std::as_const(footer)) {
        sum += static_cast<quint8>(byte);
    }
    put32(64, ~sum);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QFile file(path);
    return file.open(QIODevice::WriteOnly) &&
           file.write(QByteArray(data_bytes, '\0')) == data_bytes &&
           file.write(footer) == kFooterBytes;
}

constexpr qint64 kVhdDataBytes = qint64{1024} * 1024;

}  // namespace

// Windows' list of attached virtual disks (GetAllAttachedVirtualDiskPhysicalPaths) is read, grown
// when Windows asks for more room, and split into the files behind the disks. A standard user may
// read it, and what is on it is this PC's: each name must be a whole path, and the VHD this test
// made and never attached is not on it.
void ConfigManagerTests::theAttachedDisksAreListedAsWindowsNamesThem() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QString vhd = base.filePath(QStringLiteral("sak_uup_list/c/3"));
    QVERIFY(writeFixedVhd(vhd, kVhdDataBytes));

    const auto files = rvd::attachedVirtualDiskFiles();
    QVERIFY2(files, qPrintable(files ? QString() : files.error()));
    for (const QString& file : *files) {
        QVERIFY2(!file.isEmpty(), "the list holds an empty name");
        QVERIFY2(QDir::isAbsolutePath(QDir::fromNativeSeparators(file)), qPrintable(file));
        QVERIFY2(sak::no_follow::comparablePath(file) != sak::no_follow::comparablePath(vhd),
                 qPrintable(file));
    }
}

// Windows starts its virtual disk driver at the first attach, and until then the list fails with
// ERROR_PATH_NOT_FOUND (GitHub's runner, 2026-11-28: "error 3", and every start's sweep warned).
// That failure is an empty list only while the driver is stopped; with the driver running, its
// state unknown, or any other failure, it is the error.
void ConfigManagerTests::noDiskIsAttachedOnlyWhileTheVirtualDiskDriverIsStopped() {
    const auto stopped = rvd::listFailure(ERROR_PATH_NOT_FOUND, true);
    QVERIFY2(stopped, qPrintable(stopped ? QString() : stopped.error()));
    QVERIFY(stopped->isEmpty());

    const QString path_error =
        QStringLiteral("Windows could not list the attached virtual disks (error 3)");
    const auto running = rvd::listFailure(ERROR_PATH_NOT_FOUND, false);
    QVERIFY(!running);
    QCOMPARE(running.error(), path_error);
    const auto unknown = rvd::listFailure(ERROR_PATH_NOT_FOUND, std::nullopt);
    QVERIFY(!unknown);
    QCOMPARE(unknown.error(), path_error);
    for (const std::uint32_t other :
         {std::uint32_t{ERROR_FILE_NOT_FOUND}, std::uint32_t{ERROR_ACCESS_DENIED}}) {
        const auto failed = rvd::listFailure(other, true);
        QVERIFY(!failed);
        QCOMPARE(failed.error(),
                 QStringLiteral("Windows could not list the attached virtual disks (error %1)")
                     .arg(other));
    }
}

// Only a VHD is opened for a detach (the converter's file has no extension, so the type is given):
// a file that is not one, and a file that is not there, are refused with Windows' error.
void ConfigManagerTests::aFileThatIsNotAVhdIsNotOpenedForDetach() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QString text = base.filePath(QStringLiteral("notes.txt"));
    QVERIFY(writeDiskFile(text));
    const QString opening = QStringLiteral(
        "Windows could not open it as a VHD, the only kind S.A.K.'s tools attach "
        "(error ");

    const auto not_a_vhd = rvd::detachVhd(text);
    QVERIFY(!not_a_vhd);
    QVERIFY2(not_a_vhd.error().startsWith(opening), qPrintable(not_a_vhd.error()));

    const auto missing = rvd::detachVhd(base.filePath(QStringLiteral("missing")));
    QVERIFY(!missing);
    QCOMPARE(missing.error(), opening + QStringLiteral("%1)").arg(ERROR_FILE_NOT_FOUND));
}

// A real VHD that nothing attached opens as a VHD, and Windows then refuses to detach it: the
// refusal is reported as the detach's, not the open's, and the file is left as it was.
void ConfigManagerTests::aVhdWindowsHasNotAttachedIsNotDetached() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QString vhd = base.filePath(QStringLiteral("sak_uup_gone/c/3"));
    QVERIFY(writeFixedVhd(vhd, kVhdDataBytes));
    const qint64 size = QFileInfo(vhd).size();

    const auto refused = rvd::detachVhd(vhd);
    QVERIFY(!refused);
    QVERIFY2(refused.error().startsWith(QStringLiteral("Windows could not detach it (error ")),
             qPrintable(refused.error()));
    QCOMPARE(QFileInfo(vhd).size(), size);
}

// When Windows cannot list the attached disks, nothing is detached and the start goes on; a sweep
// with nothing to list them finds nothing either.
void ConfigManagerTests::theDiskSweepLeavesEveryDiskWhenWindowsCannotListThem() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QDir temp(base.filePath(QStringLiteral("temp")));
    QVERIFY(writeDiskFile(temp.filePath(QStringLiteral("sak_uup_gone/c/3"))));
    auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY2(root, qPrintable(root ? QString() : root.error()));

    QStringList detached;
    bool listed = false;
    auto sweep = fakeSweep({}, &detached, [](const QString& /*entry*/) { return true; });
    sweep.list = [&listed]() -> std::expected<QStringList, QString> {
        listed = true;
        return std::unexpected(
            QStringLiteral("Windows could not list the attached virtual disks (error 5)"));
    };
    QVERIFY(rvd::detachStaleDisks(*root, sweep).isEmpty());
    QVERIFY(listed);
    QVERIFY(detached.isEmpty());

    sweep.list = nullptr;
    QVERIFY(rvd::detachStaleDisks(*root, sweep).isEmpty());
    QVERIFY(detached.isEmpty());
}

// A disk Windows will not detach is logged and left, and the sweep goes on to the next; only what
// was detached is returned. A disk whose file is directly in data\temp is that entry's own.
void ConfigManagerTests::theDiskSweepLeavesADiskWindowsWillNotDetach() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QDir temp(base.filePath(QStringLiteral("temp")));
    const QString stuck = temp.filePath(QStringLiteral("sak_uup_stuck/c/3"));
    const QString loose = temp.filePath(QStringLiteral("sak_loose.vhd"));
    QVERIFY(writeDiskFile(stuck));
    QVERIFY(writeDiskFile(loose));
    auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY2(root, qPrintable(root ? QString() : root.error()));

    QStringList entries;
    QStringList tried;
    rvd::Sweep sweep;
    sweep.gone = [&entries](const QString& entry) {
        entries.append(entry);
        return true;
    };
    sweep.list = [disks = QStringList{diskAt(stuck), diskAt(loose)}]() {
        return std::expected<QStringList, QString>(disks);
    };
    sweep.detach = [&tried, &stuck](const QString& path) -> std::expected<void, QString> {
        tried.append(sak::no_follow::comparablePath(path));
        if (sak::no_follow::comparablePath(path) == sak::no_follow::comparablePath(stuck)) {
            return std::unexpected(QStringLiteral("Windows could not detach it (error 32)"));
        }
        return {};
    };
    QCOMPARE(rvd::detachStaleDisks(*root, sweep), QStringList{QStringLiteral("sak_loose.vhd")});
    QCOMPARE(tried,
             (QStringList{sak::no_follow::comparablePath(stuck),
                          sak::no_follow::comparablePath(loose)}));
    QCOMPARE(entries,
             (QStringList{QStringLiteral("sak_uup_stuck"), QStringLiteral("sak_loose.vhd")}));
}

// A disk is detached only when the sweep is told its run is gone (no one to ask means it is kept)
// and only when its backing file is an ordinary file.
void ConfigManagerTests::theDiskSweepLeavesWhatItCannotProveIsAGoneRunsFile() {
    QTemporaryDir base;
    QVERIFY(base.isValid());
    const QDir temp(base.filePath(QStringLiteral("temp")));
    const QString file = temp.filePath(QStringLiteral("sak_uup_a/c/3"));
    const QString folder = temp.filePath(QStringLiteral("sak_uup_b/c/3"));
    QVERIFY(writeDiskFile(file));
    QVERIFY(QDir().mkpath(folder));
    auto root = sak::no_follow::HeldDirectory::open(temp.path());
    QVERIFY2(root, qPrintable(root ? QString() : root.error()));
    const auto every_run_gone = [](const QString& /*entry*/) {
        return true;
    };

    QStringList detached;
    QVERIFY(rvd::detachStaleDisks(*root, fakeSweep({diskAt(file)}, &detached, {})).isEmpty());
    QVERIFY(detached.isEmpty());

    QVERIFY(rvd::detachStaleDisks(*root, fakeSweep({diskAt(folder)}, &detached, every_run_gone))
                .isEmpty());
    QVERIFY(detached.isEmpty());

    // The same file, once its run is known to be gone, is detached: what kept it was the question.
    QCOMPARE(rvd::detachStaleDisks(*root, fakeSweep({diskAt(file)}, &detached, every_run_gone)),
             QStringList{QStringLiteral("sak_uup_a\\c\\3")});
    QCOMPARE(detached, QStringList{sak::no_follow::comparablePath(file)});
}

// The record in this run's folder ("<workspace>.vdisk") keeps this run's disk attached while the
// converter may hold it; a disk a gone run recorded, or one no run records, is detached.
void ConfigManagerTests::aRunsVirtualDiskRecordKeepsItsDiskAttached() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run, qPrintable(run ? QString() : run.error()));
    const QDir temp(sak::app_paths::tempDirectory());
    const QString mine = QStringLiteral("sak_uup_vdtest_mine");
    const QString dead = QStringLiteral("sak_uup_vdtest_dead");
    // Process ids are multiples of four, so this never names a running process.
    const QString dead_run = QStringLiteral("run-999996-0badf00d");
    const auto tidy = qScopeGuard([&] {
        sak::app_paths::releaseRunVirtualDiskUse(mine);
        (void)sak::no_follow::removeTree(QDir(*run).filePath(QStringLiteral("a")));
        for (const QString& name : {mine, dead, dead_run}) {
            (void)sak::no_follow::removeTree(temp.filePath(name));
        }
    });
    // A record is one plain name in the run folder, even where a path would land somewhere.
    QVERIFY(QDir(*run).mkpath(QStringLiteral("a")));
    for (const QString& name : {QStringLiteral("a\\b"),
                                QStringLiteral("a/b"),
                                QStringLiteral("."),
                                QStringLiteral(".."),
                                QString()}) {
        QVERIFY2(!sak::app_paths::recordRunVirtualDiskUse(name), qPrintable(name));
    }
    QVERIFY(sak::app_paths::recordRunVirtualDiskUse(mine));
    QVERIFY(sak::app_paths::recordRunVirtualDiskUse(mine));  // recorded twice is recorded
    const QString record = QDir(*run).filePath(mine + QStringLiteral(".vdisk"));
    QVERIFY(QFileInfo::exists(record));
    const QString mine_file = temp.filePath(mine + QStringLiteral("/c/3"));
    const QString dead_file = temp.filePath(dead + QStringLiteral("/c/3"));
    QVERIFY(writeDiskFile(mine_file));
    QVERIFY(writeDiskFile(dead_file));
    QVERIFY(writeDiskFile(
        temp.filePath(dead_run + QStringLiteral("/") + dead + QStringLiteral(".vdisk"))));

    QStringList detached;
    const auto sweep = fakeSweep({diskAt(mine_file), diskAt(dead_file)}, &detached, {});
    QCOMPARE(sak::app_paths::detachStaleRunVirtualDisks(sweep), 1);
    QCOMPARE(detached, QStringList{sak::no_follow::comparablePath(dead_file)});

    sak::app_paths::releaseRunVirtualDiskUse(mine);
    QVERIFY(!QFileInfo::exists(record));
    detached.clear();
    QCOMPARE(sak::app_paths::detachStaleRunVirtualDisks(sweep), 2);
    QVERIFY(detached.contains(sak::no_follow::comparablePath(mine_file)));
}

namespace {

/// The process that started this test (ctest, or the shell): alive while the test runs, and not
/// this process.
qint64 parentProcessId() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return -1;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    qint64 parent = -1;
    for (BOOL more = Process32FirstW(snapshot, &entry); more != FALSE;
         more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ProcessID == GetCurrentProcessId()) {
            parent = entry.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(snapshot);
    return parent;
}

bool processIsAlive(qint64 pid) {
    const HANDLE process =
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        return false;
    }
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(process, &code) != 0 && code == STILL_ACTIVE;
    CloseHandle(process);
    return alive;
}

}  // namespace

// The moment before a record exists: a live run's converter has attached its disk, in that run's
// own folder, and nothing records it yet. It is never detached, whatever the records say; the same
// disk in the folder of a run that is gone is.
void ConfigManagerTests::aLiveRunsFolderKeepsItsUnrecordedDisk() {
    const QByteArray original_tmp = qgetenv("TMP");
    const QByteArray original_temp = qgetenv("TEMP");
    const auto restore = qScopeGuard([&] {
        qputenv("TMP", original_tmp);
        qputenv("TEMP", original_temp);
    });
    QVERIFY(sak::app_paths::establishSessionTempDirectory());
    const qint64 live = parentProcessId();
    QVERIFY2(live > 0 && live != QCoreApplication::applicationPid() && processIsAlive(live),
             qPrintable(QString::number(live)));
    const QDir temp(sak::app_paths::tempDirectory());
    const QString live_run = QStringLiteral("run-%1-0badf00e").arg(live);
    // Process ids are multiples of four, so this never names a running process.
    const QString dead_run = QStringLiteral("run-999992-0badf00e");
    const auto tidy = qScopeGuard([&] {
        for (const QString& name : {live_run, dead_run}) {
            (void)sak::no_follow::removeTree(temp.filePath(name));
        }
    });
    const QString live_file = temp.filePath(live_run + QStringLiteral("/uup-iso/c/3"));
    const QString dead_file = temp.filePath(dead_run + QStringLiteral("/uup-iso/c/3"));
    QVERIFY(writeDiskFile(live_file));
    QVERIFY(writeDiskFile(dead_file));

    QStringList detached;
    const auto sweep = fakeSweep({diskAt(live_file), diskAt(dead_file)}, &detached, {});
    QCOMPARE(sak::app_paths::detachStaleRunVirtualDisks(sweep), 1);
    QCOMPARE(detached, QStringList{sak::no_follow::comparablePath(dead_file)});
}

QTEST_GUILESS_MAIN(ConfigManagerTests)
#include "test_config_manager.moc"
